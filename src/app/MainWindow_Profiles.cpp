// Přepínání a správa profilů aplikace.
//
// Každý profil má vlastní config.ini (SettingsManager) a categories.db
// (CategoryManager) v adresáři profiles/<jméno>/. ProfileManager spravuje
// seznam profilů a aktivní volbu v profiles.ini.

#include "app/MainWindow.hpp"
#include "core/DisplayName.hpp"

#include "app/CategoryManager.hpp"
#include "app/ImageView.hpp"
#include "app/SettingsManager.hpp"
#include "app/ThumbnailCacheManager.hpp"
#include "app/ThumbnailPanel.hpp"
#include "core/DiagLog.hpp"
#include "app/VideoPlayer.hpp"
#include "workers/FolderScanWorker.hpp"
#include "workers/VideoThumbnailWorker.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDataStream>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QScreen>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QToolBar>
#include <QVBoxLayout>

#include <algorithm>


namespace {

// Uložená geometrie okna se použije, jen když leží na některém připojeném
// monitoru a není to celá obrazovka. Formát viz QWidget::saveGeometry().
bool isRestorableGeometry(const QByteArray &geometry)
{
    QDataStream in(geometry);
    in.setVersion(QDataStream::Qt_4_0);
    quint32 magic = 0;
    quint16 major = 0;
    quint16 minor = 0;
    QRect frame;
    QRect normal;
    qint32 screenNumber = 0;
    quint8 maximized = 0;
    quint8 fullScreen = 0;
    in >> magic >> major >> minor >> frame >> normal >> screenNumber >> maximized >> fullScreen;
    if (in.status() != QDataStream::Ok || magic != 0x1D9D0CB || fullScreen != 0) {
        return false;
    }
    const QList<QScreen *> screens = QGuiApplication::screens();
    return std::any_of(screens.begin(), screens.end(), [&frame](const QScreen *screen) {
        const QRect visible = screen->availableGeometry().intersected(frame);
        return visible.width() >= 100 && visible.height() >= 50;   // jde okno chytit myší
    });
}

} // namespace

namespace pictureviewer {

// ── Inicializace z init-listu ─────────────────────────────────────────────────
// Vytvoří ProfileManager v adresáři config souboru, provede migraci staré ploché
// struktury a vrátí SettingsManager pro aktivní profil.
std::unique_ptr<SettingsManager> MainWindow::createProfileAndSettings()
{
    const QString appConfigDir =
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);

    m_profileManager = std::make_unique<ProfileManager>(appConfigDir);
    m_profileManager->migrateIfNeeded();

    // Při režimu pevného profilu přepnout na něj hned při startu.
    if (m_profileManager->startupMode() == ProfileManager::StartupMode::FixedProfile) {
        const QString fixed = m_profileManager->startupProfile();
        if (!fixed.isEmpty() && m_profileManager->profiles().contains(fixed)) {
            m_profileManager->setActiveProfile(fixed);
        }
    }

    const QString active = m_profileManager->activeProfile();
    return std::make_unique<SettingsManager>(m_profileManager->configPath(active), active);
}

// ── Menu ──────────────────────────────────────────────────────────────────────

void MainWindow::setupProfileMenu(QMenu *parentMenu)
{
    m_profileMenu = parentMenu;
    refreshProfileMenu();
}

void MainWindow::refreshProfileMenu()
{
    if (m_profileMenu == nullptr) {
        return;
    }
    m_profileMenu->clear();

    const QString active = m_profileManager->activeProfile();
    for (const QString &name : m_profileManager->profiles()) {
        QAction *a = m_profileMenu->addAction(name);
        a->setCheckable(true);
        a->setChecked(name == active);
        connect(a, &QAction::triggered, this, [this, name] { switchProfile(name); });
    }
    m_profileMenu->addSeparator();
    m_profileMenu->addAction(tr("Spravovat profily…"), this, &MainWindow::manageProfiles);
    m_profileMenu->addAction(tr("Nastavení spuštění…"), this, &MainWindow::showProfileStartupSettings);
}

// ── Přepnutí ────────────────────────────────────────────────────────────────

void MainWindow::switchProfile(const QString &profileName)
{
    if (m_batchRunning) {
        return;   // probíhá hromadná operace (na macOS jde menu i přes dialog průběhu)
    }
    if (profileName == m_profileManager->activeProfile()) {
        return;
    }
    if (!confirmDiscardEdits()) {
        return;
    }
    // V celé obrazovce platí stav před ní (stejně jako v closeEvent) — a musí se
    // vzít před jejím opuštěním, které je na macOS asynchronní.
    const QByteArray oldGeometry = m_isFullscreen ? m_savedGeometryBeforeFullscreen : saveGeometry();
    const QByteArray oldState = m_isFullscreen ? m_savedStateBeforeFullscreen : saveState();
    // Přepínání ve fullscreenu by smíchalo stav oken obou profilů.
    if (m_isFullscreen) {
        exitFullscreen();
    }
    diag::log(QStringLiteral("switchProfile: %1 → %2").arg(m_profileManager->activeProfile(), profileName));

    if (!m_profileManager->setActiveProfile(profileName)) {
        refreshProfileMenu();
        m_statusLabel->setText(tr("Profil „%1“ už neexistuje.").arg(profileName));
        return;
    }

    // Uložit stav okna aktuálního profilu.
    m_settingsManager->setWindowGeometry(oldGeometry);
    m_settingsManager->setWindowState(oldState);
    m_settingsManager->setSavedScreenSize(QGuiApplication::primaryScreen()->size());
    m_settingsManager->syncToDisk();

    // Zrušit probíhající skenování složky — nechceme výsledky starého profilu.
    // cancelAllWorkers() se NESMÍ použít: nastavuje shutdown příznak i na
    // ThumbnailPanel a ImageLoader, které pak odmítají novou práci.
    ++m_scanGeneration;
    if (m_folderScanWorker != nullptr) {
        m_folderScanWorker->cancel();
        disconnect(m_folderScanWorker, nullptr, this, nullptr);
        m_folderScanWorker = nullptr;
    }
    hideScanProgress();
    setScanRunning(false);
    m_scanStreamed = false;
    m_scanStreamedCount = 0;
    m_heldScanPaths.clear();

    // Zastavit případné přehrávání videa — starý profil končí a VideoPlayer
    // nesmí zůstat aktivním widgetem nad daty nového profilu.
    if (stopVideoIfPlaying()) {
        m_centralStack->setCurrentWidget(m_imageView);
    }

    // Znovu vytvořit SettingsManager (přiřazení uvolní ten starý).
    m_settingsManager = std::make_unique<SettingsManager>(
        m_profileManager->configPath(profileName), profileName);

    // VideoPlayer drží ukazatel na SettingsManager — bez aktualizace by další
    // změna hlasitosti zapisovala do právě uvolněné paměti.
    m_videoPlayer->setSettingsManager(m_settingsManager.get());

    // Znovu vytvořit CategoryManager (destruktor uzavře a odregistruje starou DB).
    m_categoryManager = std::make_unique<CategoryManager>(
        m_profileManager->dbPath(profileName));

    // Move buttons a historie přesunů jsou per-profil (viz SettingsManager) —
    // historie starého profilu už neodpovídá souborům nového profilu.
    m_moveHistory.clear();
    m_deleteHistory.clear();
    updateMoveUndoButtonState();
    updateRecycleButtonState();
    stopSlideshowIfRunning();
    m_requestedFile.clear();

    // Obnovit UI.
    m_imagePaths.clear();
    m_unfilteredImagePaths.clear();
    m_categoryFilterIds.clear();
    m_currentIndex = -1;
    m_currentFolder.clear();
    // showEmptyContent místo pouhého clearImage(): uklidí i druh obsahu a stav akcí.
    showEmptyContent(tr("Vyberte složku se soubory."));
    // loadImages({}) místo pouhého clear() — clear() by smazal položky, ale
    // ponechal by zastaralé ukazatele v interní mapě cesta→položka; loadImages()
    // uklidí obojí konzistentně (a bumpne generaci proti pozdě doručeným miniaturám).
    m_thumbnailPanel->loadImages({});
    refreshCategoryButtons();
    updateCategoryFilterButtons();
    refreshFavoriteButtons();
    updateFavoritesMenu();
    refreshMoveButtons();
    updateSortButtonText();
    applyUiLayout(uiLayoutFromString(m_settingsManager->uiLayout()));

    // Obnovit viditelnost toolbarů podle uloženého nastavení NOVÉHO profilu —
    // každý profil si pamatuje vlastní stav zapnutí/vypnutí.
    m_favoritesToolbar->setVisible(m_settingsManager->favoritesToolbarVisible());
    m_categoriesToolbar->setVisible(m_settingsManager->categoriesToolbarVisible());
    m_moveToolbar->setVisible(m_settingsManager->moveToolbarVisible());
    m_folderNavToolbar->setVisible(m_settingsManager->navigationToolbarVisible());
    if (m_folderNavToolbar->isVisible()) {
        refreshFolderNavData();
    }

    // Jen geometrie. Druhé restoreState() ani přesun toolbarů po něm ne —
    // padalo to (viz konstruktor).
    const QByteArray geometry = m_settingsManager->windowGeometry();
    if (isRestorableGeometry(geometry)) {
        restoreGeometry(geometry);
    }

    // Synchronizovat zaškrtávací volby v menu Nastavení s NOVÝM profilem —
    // bez tohoto zůstávaly (jen vizuálně i fakticky) hodnoty ze STARÉHO
    // profilu, dokud je uživatel ručně nepřepnul. m_currentFolder je teď
    // prázdné, takže případné side-effecty (rescan) v toggled handlerech
    // jsou no-op — bezpečné volat kdykoliv tady.
    for (QAction *action : findChildren<QAction *>()) {
        const QString name = action->objectName();
        const QString value = name.section(u':', 1);
        if (name.startsWith(QLatin1String("layout:"))) {
            action->setChecked(value == m_settingsManager->uiLayout());
        } else if (name.startsWith(QLatin1String("sortKey:"))) {
            action->setChecked(value.toInt() == m_settingsManager->sortKey());
        } else if (name.startsWith(QLatin1String("sortAsc:"))) {
            action->setChecked((value.toInt() == 1) == m_settingsManager->sortAscending());
        } else if (name.startsWith(QLatin1String("pin:"))) {
            action->setChecked(m_settingsManager->toolbarPinnedFullscreen(value));
        } else if (name == QLatin1String("diskCache")) {
            action->setChecked(m_settingsManager->thumbnailCacheEnabled());
        }
    }
    m_shrinkToFitCheckBox->setChecked(m_settingsManager->shrinkToFitEnabled());
    m_zoomToFitCheckBox->setChecked(m_settingsManager->zoomToFitEnabled());
    m_rememberLastFolderAction->setChecked(m_settingsManager->rememberLastFolder());
    m_enableDeleteImageAction->setChecked(m_settingsManager->enableDeleteImage());
    m_enableMoveToDeleteAction->setChecked(m_settingsManager->enableMoveToDelete());
    m_askConfirmationAction->setChecked(m_settingsManager->askConfirmationDelete());
    m_moveCompanionAction->setChecked(m_settingsManager->moveCompanionFiles());
    updateConfirmationActionState();
    m_enableImagesAction->setChecked(m_settingsManager->enableImages());
    m_enableVideosAction->setChecked(m_settingsManager->enableVideos());
    m_enablePdfProcessingAction->setChecked(m_settingsManager->enablePdfProcessing());
    for (QAction *action : std::as_const(m_documentTypeActions)) {
        action->setChecked(m_settingsManager->documentTypeEnabled(action->data().toString()));
    }

    // Aktualizovat cache miniatur pro nový profil
    m_thumbnailPanel->setDiskCache(m_settingsManager->thumbnailCacheEnabled(),
                                   m_settingsManager->effectiveThumbnailCacheDir());
    if (m_videoThumbnailWorker) {
        m_videoThumbnailWorker->cancel();
        // Náhledy starého profilu se už nesmí dostat do panelu nového.
        disconnect(m_videoThumbnailWorker, nullptr, m_thumbnailPanel, nullptr);
        // deleteLater(), ne delete — cancel() právě odeslal starý QMediaPlayer
        // do deleteLater() a AVFoundation k němu může mít rozpracované
        // asynchronní callbacky. Okamžitá destrukce rodiče by je strhla s sebou
        // uprostřed teardownu.
        m_videoThumbnailWorker->deleteLater();
        m_videoThumbnailWorker = new VideoThumbnailWorker(
            m_settingsManager->thumbnailCacheEnabled(),
            m_settingsManager->effectiveThumbnailCacheDir(),
            this);
        connect(m_videoThumbnailWorker, &VideoThumbnailWorker::thumbnailReady,
                m_thumbnailPanel, &ThumbnailPanel::setVideoThumbnail);
        connect(m_videoThumbnailWorker, &VideoThumbnailWorker::videoHandled,
                m_thumbnailPanel, &ThumbnailPanel::noteVideoHandled);
    }

    restoreLastFolder();

    refreshProfileMenu();
    m_statusLabel->setText(tr("Profil přepnut na: %1").arg(profileName));
}

// ── Správa profilů ─────────────────────────────────────────────────────────

void MainWindow::manageProfiles()
{
    if (m_batchRunning) {
        return;   // probíhá hromadná operace (na macOS jde menu i přes dialog průběhu)
    }
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Správa profilů"));
    dialog.resize(360, 320);

    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(tr("Profily:"), &dialog));

    auto *list = new QListWidget(&dialog);
    layout->addWidget(list);

    auto fillList = [&]() {
        list->clear();
        const QString active = m_profileManager->activeProfile();
        for (const QString &name : m_profileManager->profiles()) {
            QString label = name;
            if (name == active) {
                label += tr("  (aktivní)");
            }
            auto *item = new QListWidgetItem(label, list);
            item->setData(Qt::UserRole, name);
        }
    };
    fillList();

    auto selectedName = [&]() -> QString {
        QListWidgetItem *item = list->currentItem();
        return item ? item->data(Qt::UserRole).toString() : QString();
    };

    auto showError = [&](const QString &fallback) {
        const QString err = m_profileManager->lastError();
        QMessageBox::warning(&dialog, tr("Chyba"),
                             err.isEmpty() ? fallback : err);
    };

    auto *buttonRow = new QHBoxLayout();
    auto *newBtn       = new QPushButton(tr("Nový"), &dialog);
    auto *renameBtn    = new QPushButton(tr("Přejmenovat"), &dialog);
    auto *duplicateBtn = new QPushButton(tr("Duplikovat"), &dialog);
    auto *deleteBtn    = new QPushButton(tr("Smazat"), &dialog);
    buttonRow->addWidget(newBtn);
    buttonRow->addWidget(renameBtn);
    buttonRow->addWidget(duplicateBtn);
    buttonRow->addWidget(deleteBtn);
    layout->addLayout(buttonRow);

    auto *closeBox = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(closeBox, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(closeBox);

    connect(newBtn, &QPushButton::clicked, &dialog, [&] {
        bool ok = false;
        const QString name = QInputDialog::getText(
            &dialog, tr("Nový profil"), tr("Název profilu:"),
            QLineEdit::Normal, QString(), &ok);
        if (!ok || name.isEmpty()) {
            return;
        }
        if (m_profileManager->createProfile(name.trimmed(), /*copyFromActive=*/false)) {
            fillList();
            refreshProfileMenu();
        } else {
            showError(tr("Nelze vytvořit profil."));
        }
    });

    auto thumbnailCacheOf = [this](const QString &name) {
        return SettingsManager(m_profileManager->configPath(name), name).effectiveThumbnailCacheDir();
    };

    connect(renameBtn, &QPushButton::clicked, &dialog, [&] {
        const QString old = selectedName();
        if (old.isEmpty()) {
            return;
        }
        // Aktivní profil má otevřené nastavení i databázi štítků v jeho složce:
        // na Windows by přejmenování složky selhalo, na macOS by aplikace dál
        // zapisovala do staré cesty a vznikl by osiřelý profil.
        if (old == m_profileManager->activeProfile()) {
            showError(tr("Aktivní profil nelze přejmenovat – nejdřív přepněte na jiný profil."));
            return;
        }
        bool ok = false;
        const QString name = QInputDialog::getText(
            &dialog, tr("Přejmenovat profil"), tr("Nový název:"),
            QLineEdit::Normal, old, &ok);
        if (!ok || name.isEmpty()) {
            return;
        }
        const QString oldCache = thumbnailCacheOf(old);
        if (m_profileManager->renameProfile(old, name.trimmed())) {
            const QString newCache = thumbnailCacheOf(name.trimmed());
            if (!QFileInfo::exists(newCache)) {
                QDir().rename(oldCache, newCache);
            }
            fillList();
            refreshProfileMenu();
        } else {
            showError(tr("Nelze přejmenovat profil."));
        }
    });

    connect(duplicateBtn, &QPushButton::clicked, &dialog, [&] {
        const QString src = selectedName();
        if (src.isEmpty()) {
            return;
        }
        bool ok = false;
        const QString name = QInputDialog::getText(
            &dialog, tr("Duplikovat profil"), tr("Název kopie:"),
            QLineEdit::Normal, src + tr(" (kopie)"), &ok);
        if (!ok || name.isEmpty()) {
            return;
        }
        if (m_profileManager->duplicateProfile(src, name.trimmed())) {
            fillList();
            refreshProfileMenu();
        } else {
            showError(tr("Nelze duplikovat profil."));
        }
    });

    connect(deleteBtn, &QPushButton::clicked, &dialog, [&] {
        const QString name = selectedName();
        if (name.isEmpty()) {
            return;
        }
        // Aktivní profil má otevřenou databázi štítků i nastavení — smazání jeho
        // složky by na Windows selhalo (a výsledek se ignoroval) a obnova stavu
        // po smazání duplikovala switchProfile() a opakovaně na něco zapomínala
        // (zrušení skenu, cache miniatur). Nejdřív se tedy musí přepnout jinam.
        if (name == m_profileManager->activeProfile()) {
            showError(tr("Aktivní profil nelze smazat – nejdřív přepněte na jiný profil."));
            return;
        }
        const auto reply = QMessageBox::question(
            &dialog, tr("Smazat profil"),
            tr("Opravdu smazat profil „%1“ a všechna jeho data?").arg(shownName(name)),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (reply != QMessageBox::Yes) {
            return;
        }
        const QString cacheDir = thumbnailCacheOf(name);
        if (m_profileManager->deleteProfile(name)) {
            // Složku může sdílet profil lišící se jen velikostí písmen.
            const bool shared = m_profileManager->profiles().contains(name, Qt::CaseInsensitive);
            if (!shared && cacheDir.endsWith(QStringLiteral("/PictureViewerThumbs/") + name)) {
                ThumbnailCacheManager::clearAsync(cacheDir);
            }
            fillList();
            refreshProfileMenu();
        } else {
            showError(tr("Nelze smazat profil."));
        }
    });

    dialog.exec();
}

// ── Nastavení spuštění profilu ────────────────────────────────────────────────

void MainWindow::showProfileStartupSettings()
{
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Nastavení spuštění profilu"));
    dialog.setMinimumWidth(380);

    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(
        tr("Který profil se má aktivovat při spuštění aplikace?"), &dialog));
    layout->addSpacing(8);

    auto *rememberRadio = new QRadioButton(
        tr("Zapamatovat poslední použitý profil"), &dialog);
    auto *fixedRadio = new QRadioButton(
        tr("Vždy spustit s profilem:"), &dialog);

    const bool isFixed =
        (m_profileManager->startupMode() == ProfileManager::StartupMode::FixedProfile);
    rememberRadio->setChecked(!isFixed);
    fixedRadio->setChecked(isFixed);

    layout->addWidget(rememberRadio);

    auto *fixedRow = new QHBoxLayout();
    fixedRow->setContentsMargins(24, 0, 0, 0);
    fixedRow->addWidget(fixedRadio);
    auto *profileCombo = new QComboBox(&dialog);
    for (const QString &name : m_profileManager->profiles()) {
        profileCombo->addItem(name);
    }
    const QString currentFixed = m_profileManager->startupProfile();
    const QString preselect = (!currentFixed.isEmpty()
                               && m_profileManager->profiles().contains(currentFixed))
                              ? currentFixed
                              : m_profileManager->activeProfile();
    profileCombo->setCurrentIndex(profileCombo->findText(preselect));
    profileCombo->setEnabled(isFixed);
    fixedRow->addWidget(profileCombo, 1);
    layout->addLayout(fixedRow);

    connect(fixedRadio, &QRadioButton::toggled, profileCombo, &QComboBox::setEnabled);

    layout->addSpacing(12);
    auto *buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    if (rememberRadio->isChecked()) {
        m_profileManager->setStartupMode(ProfileManager::StartupMode::RememberLast);
    } else {
        m_profileManager->setStartupMode(ProfileManager::StartupMode::FixedProfile);
        m_profileManager->setStartupProfile(profileCombo->currentText());
    }
}

} // namespace pictureviewer
