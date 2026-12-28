#include "app/CategoryDialogs.hpp"
#include "core/DisplayName.hpp"
#include "app/CategoryManager.hpp"
#include "app/HelpDialog.hpp"
#include "app/ImageLoader.hpp"
#include "app/ImageView.hpp"
#include "app/MainWindow.hpp"
#include "app/CloudDownloader.hpp"
#include "app/DefaultAppsDialog.hpp"
#include "app/DocumentView.hpp"
#include "app/MetadataPanel.hpp"
#include "app/OfficeConverter.hpp"
#include "app/ScreenCapture.hpp"
#include "app/SettingsManager.hpp"
#include "app/SlideshowController.hpp"
#include "app/ThumbnailCacheManager.hpp"
#include "app/ThumbnailPanel.hpp"
#include "app/UpdateChecker.hpp"
#include "app/VideoPlayer.hpp"
#include "core/ImageFormats.hpp"
#include "workers/FolderScanWorker.hpp"
#include "workers/VideoThumbnailWorker.hpp"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QSet>
#include <QComboBox>
#include <QCoreApplication>
#include <QDebug>
#include <QStandardPaths>
#include <QDir>
#include <QDialog>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsColorizeEffect>
#include <QMessageBox>
#include <QUrl>

#ifdef Q_OS_WIN
#include <windows.h>
#endif
#include <QActionGroup>
#include <QClipboard>
#include <QGuiApplication>
#include <QScreen>
#include <QCursor>
#include "core/DiagLog.hpp"
#include "core/ImageSaveFormat.hpp"
#include "core/CzechPlural.hpp"
#include "core/FileNaming.hpp"
#include <QDesktopServices>
#include <QElapsedTimer>
#include <QFuture>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEvent>
#include <QBuffer>
#include <QMimeData>
#include <QProcess>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QColorDialog>
#include <QLineEdit>
#include <QRandomGenerator>
#include <QStackedWidget>
#include <QStyle>
#include <QToolButton>
#include <QPushButton>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QProgressDialog>
#include <QSpinBox>
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>
#include <QWidget>
#include <QThreadPool>

namespace {

QString uiLayoutToString(pictureviewer::MainWindow::UiLayout layout)
{
    using UiLayout = pictureviewer::MainWindow::UiLayout;
    switch (layout) {
    case UiLayout::Filmstrip: return QStringLiteral("filmstrip");
    case UiLayout::Immersive: return QStringLiteral("immersive");
    case UiLayout::Gallery:   return QStringLiteral("gallery");
    case UiLayout::Pro:       return QStringLiteral("pro");
    case UiLayout::Classic:   break;
    }
    return QStringLiteral("classic");
}

} // anonymous namespace

namespace pictureviewer {

MainWindow::UiLayout MainWindow::uiLayoutFromString(const QString &name)
{
    if (name == QLatin1String("filmstrip")) return UiLayout::Filmstrip;
    if (name == QLatin1String("immersive")) return UiLayout::Immersive;
    if (name == QLatin1String("gallery"))   return UiLayout::Gallery;
    if (name == QLatin1String("pro"))       return UiLayout::Pro;
    return UiLayout::Classic;
}

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_folderScanWorker(nullptr)
    , m_imageView(new ImageView(this))
    , m_settingsManager(createProfileAndSettings())
    , m_thumbnailPanel(new ThumbnailPanel(this))
    , m_thumbnailDock(nullptr)
    , m_statusLabel(new StatusLabel(this))
    , m_slideshowController(new SlideshowController(this))
    , m_openFolderAction(new QAction(tr("Otevřít složku…"), this))
    , m_openFileAction(new QAction(tr("Otevřít soubor…"), this))
    , m_previousImageAction(new QAction(tr("◀ Předchozí"), this))
    , m_nextImageAction(new QAction(tr("Další ▶"), this))
    , m_toggleSlideshowAction(new QAction(tr("▶ Slideshow (S)"), this))
    , m_fitToWindowAction(new QAction(tr("Přizpůsobit oknu"), this))
    , m_resetZoomAction(new QAction(tr("Originální velikost (1:1)"), this))
    , m_fullscreenAction(new QAction(tr("Celá obrazovka (F)"), this))
    , m_rememberLastFolderAction(new QAction(tr("Zapamatovat poslední složku"), this))
    , m_togglePanelAction(nullptr)
    , m_enableDeleteImageAction(new QAction(tr("Mazání souborů do koše"), this))
    , m_enableMoveToDeleteAction(new QAction(tr("Přesun souborů do složky Delete"), this))
    , m_askConfirmationAction(new QAction(tr("Ptát se na potvrzení"), this))
    , m_enablePdfProcessingAction(new QAction(tr("Zpracovávat PDF soubory"), this))
    , m_deleteFolderAction(new QAction(this))
    , m_deletePictureAction(new QAction(this))
    , m_renameImageAction(new QAction(this))
{
    // Inicializovat CategoryManager — databáze v adresáři aktivního profilu.
    // (ProfileManager a SettingsManager jsou již vytvořeny v init-listu.)
    m_categoryManager = std::make_unique<CategoryManager>(
        m_profileManager->dbPath(m_profileManager->activeProfile()));

    m_deleteFolderAction->setToolTip(tr("Smazat složku Delete"));
    connect(m_deleteFolderAction, &QAction::triggered, this, &MainWindow::onDeleteFolder);

    // Odlišné od m_deleteFolderAction výše (maže jen interní podsložku "Delete") —
    // tohle maže CELOU aktuálně otevřenou složku i s obsahem.
    m_deleteCurrentFolderAction = new QAction(QIcon(QStringLiteral(":/icons/icon_delete_permanently.png")), QString(), this);
    m_deleteCurrentFolderAction->setToolTip(tr("Smazat celou aktuální složku (do koše)"));
    connect(m_deleteCurrentFolderAction, &QAction::triggered, this, &MainWindow::onDeleteCurrentFolder);

    m_deletePictureAction->setToolTip(tr("Smazat soubor"));
    connect(m_deletePictureAction, &QAction::triggered, this, &MainWindow::deleteOrMoveCurrentImage);

    m_renameImageAction->setToolTip(tr("Přejmenovat soubor (R)"));
    m_renameImageAction->setShortcut(QKeySequence("R"));
    connect(m_renameImageAction, &QAction::triggered, this, &MainWindow::renameCurrentImage);

    setWindowTitle("PictureViewer v." + QCoreApplication::applicationVersion());
    resize(1200, 750);   // výchozí velikost; přepsána níže pokud rozlišení odpovídá
    setWindowIcon(QIcon(":/icons/eye_icon.ico"));
    setAcceptDrops(true);   // přetažení složky/souboru do okna

    // Centrální stack:
    //   index 0 = ImageView (obrázky)
    //   index 1 = VideoPlayer (přehrávání videa inline)
    // V režimu Galerie se dočasně přidá ThumbnailPanel jako index 2.
    m_centralStack = new QStackedWidget(this);
    m_videoPlayer  = new VideoPlayer(m_settingsManager.get(), this);
    m_centralStack->addWidget(m_imageView);
    m_centralStack->addWidget(m_videoPlayer);
    m_documentView = new DocumentView(this);
    m_centralStack->addWidget(m_documentView);
    connect(m_documentView, &DocumentView::scrolledPastEnd, this, [this](bool forward) {
        if (forward) {
            showNextImage();
        } else {
            showPreviousImage();
        }
    });
    setCentralWidget(m_centralStack);
    m_statusLabel->setTextFormat(Qt::PlainText);   // obsahuje názvy souborů

    m_cloudDownloader = new CloudDownloader(this);
    connect(m_cloudDownloader, &CloudDownloader::finished,
            this, &MainWindow::onCloudDownloadFinished);

    m_officeConverter = new OfficeConverter(this);
    connect(m_documentView, &DocumentView::promptAccepted,
            this, &MainWindow::startOfficePreview);
    connect(m_officeConverter, &OfficeConverter::converted,
            this, &MainWindow::onOfficeConverted);
    connect(m_officeConverter, &OfficeConverter::failed,
            this, &MainWindow::onOfficeConversionFailed);

    connect(m_videoPlayer, &VideoPlayer::stopped,
            this, &MainWindow::onVideoStopped);
    connect(m_videoPlayer, &VideoPlayer::playbackError,
            this, [this](const QString &message) {
                m_statusLabel->setText(message);
            });
    connect(m_videoPlayer, &VideoPlayer::playbackRetryStarted,
            this, [this](int attempt, int maxAttempts) {
                const QString name = QFileInfo(m_videoPlayer->currentPath()).fileName();
                m_statusLabel->setText(
                    tr("Video %1 se nepodařilo přehrát. Opakuji pokus %2/%3…")
                        .arg(shownName(name), QString::number(attempt), QString::number(maxAttempts)));
            });
    connect(m_videoPlayer, &VideoPlayer::fullscreenToggleRequested,
            this, &MainWindow::toggleFullscreen);
    connect(m_videoPlayer, &VideoPlayer::videoMetadataReady,
            this, [this](const VideoMeta &meta) {
                const QFileInfo fi(meta.path);
                const double mb = meta.fileSizeBytes / (1024.0 * 1024.0);
                QString text = tr("Přehrávám: %1   |   %2 MB")
                    .arg(shownName(fi.fileName()), QString::number(mb, 'f', 1));
                if (meta.resolution.isValid())
                    text += tr("   |   %1×%2")
                        .arg(meta.resolution.width())
                        .arg(meta.resolution.height());
                if (meta.durationMs > 0) {
                    const int s = static_cast<int>(meta.durationMs / 1000);
                    text += tr("   |   %1:%2")
                        .arg(s / 60)
                        .arg(s % 60, 2, 10, QChar('0'));
                }
                if (meta.fileSizeBytes > 0 && meta.durationMs > 0) {
                    const double mbitps = (meta.fileSizeBytes * 8.0)
                                          / (meta.durationMs / 1000.0)
                                          / 1'000'000.0;
                    text += tr("   |   %1 Mbit/s").arg(mbitps, 0, 'f', 1);
                }
                if (!meta.videoCodec.isEmpty())
                    text += tr("   |   %1").arg(meta.videoCodec);
                if (meta.videoBitRate > 0) {
                    if (meta.videoBitRate >= 1'000'000)
                        text += tr("   |   %1 Mb/s").arg(meta.videoBitRate / 1'000'000.0, 0, 'f', 1);
                    else
                        text += tr("   |   %1 kb/s").arg(meta.videoBitRate / 1000);
                }
                if (meta.frameRate > 0.0)
                    text += tr("   |   %1 fps").arg(meta.frameRate, 0, 'f', 2);
                // Pořadí/celkový počet — stejná informace jako u obrázků a PDF,
                // aby uživatel vždy věděl, kolikátý soubor ve složce prohlíží.
                if (!m_imagePaths.isEmpty()) {
                    text += tr("   |   %1 / %2")
                        .arg(m_currentIndex + 1)
                        .arg(m_imagePaths.size());
                }
                setFileStatus(text);
            });

    // Debounce spuštění videa — viz komentář u m_videoSwitchTimer v MainWindow.hpp.
    m_videoSwitchTimer = new QTimer(this);
    m_videoSwitchTimer->setSingleShot(true);
    m_videoSwitchTimer->setInterval(200);
    connect(m_videoSwitchTimer, &QTimer::timeout, this, [this] {
        // Bez stopQuietly() — playFile() si přehrávač stejně vyrábí odznova
        // (viz VideoPlayer::recreatePlayer()), takže by to byl jen zbytečný
        // druhý teardown navíc.
        m_videoPlayer->playFile(m_pendingVideoPath);
        // Přepnutí zdroje proběhlo — jakmile se přehrávání ustálí, můžou se
        // zase generovat náhledy (viz scheduleVideoThumbnailResume).
        scheduleVideoThumbnailResume();
    });

    // Časový limit obnovy poslední složky po startu (viz restoreLastFolder()).
    m_restoreWatchdog = new QTimer(this);
    m_restoreWatchdog->setSingleShot(true);
    connect(m_restoreWatchdog, &QTimer::timeout, this, &MainWindow::onRestoreTimeout);

    m_videoThumbResumeTimer = new QTimer(this);
    m_videoThumbResumeTimer->setSingleShot(true);
    m_videoThumbResumeTimer->setInterval(1200);
    connect(m_videoThumbResumeTimer, &QTimer::timeout, this, [this] {
        if (m_batchRunning) {
            m_videoThumbResumeTimer->start();   // zkusit po dávce
        } else if (m_videoThumbnailWorker != nullptr) {
            m_videoThumbnailWorker->resume();
        }
    });

    // VideoThumbnailWorker žije na hlavním vlákně — QMediaPlayer potřebuje event loop.
    m_videoThumbnailWorker = new VideoThumbnailWorker(
        m_settingsManager->thumbnailCacheEnabled(),
        m_settingsManager->effectiveThumbnailCacheDir(),
        this);
    connect(m_videoThumbnailWorker, &VideoThumbnailWorker::thumbnailReady,
            m_thumbnailPanel, &ThumbnailPanel::setVideoThumbnail);
    connect(m_videoThumbnailWorker, &VideoThumbnailWorker::videoHandled,
            m_thumbnailPanel, &ThumbnailPanel::noteVideoHandled);
    // Miniatury videí se generují jen pro to, co panel právě potřebuje
    // (viditelná videa a okolí). Přes this->m_videoThumbnailWorker, ne přes
    // zachycený ukazatel — worker se při přepnutí profilu vyrábí znovu.
    connect(m_thumbnailPanel, &ThumbnailPanel::videoThumbnailsWanted,
            this, [this](int generation, const QStringList &paths, int foregroundCount) {
                if (m_videoThumbnailWorker != nullptr) {
                    m_videoThumbnailWorker->retarget(paths, generation, foregroundCount);
                }
            });

    m_imageLoader = new ImageLoader(this);
    connect(m_imageLoader, &ImageLoader::imageReady, this, &MainWindow::onImageDecoded);
    connect(m_imageLoader, &ImageLoader::imageChangedOnDisk, this, &MainWindow::onImageChangedOnDisk);
    // Dokud se načítá prohlížený obrázek, zahřívání cache miniatur stojí.
    connect(m_imageLoader, &ImageLoader::busyChanged, m_thumbnailPanel, &ThumbnailPanel::setViewerBusy);
    connect(m_imageView, &ImageView::contextMenuRequested, this, &MainWindow::showImageContextMenu);
    const auto updateGridTarget = [this] {
        if (m_galleryGridActive) {
            updateCategoryButtonStates();
        }
    };
    connect(m_thumbnailPanel, &QListWidget::currentRowChanged, this, updateGridTarget);
    connect(m_thumbnailPanel, &QListWidget::itemSelectionChanged, this, updateGridTarget);
    connect(m_imageView, &ImageView::pdfLoaded, this, [this] { applyActionStates(); });
    connect(m_imageView, &ImageView::animationLoaded, this, &MainWindow::onAnimationLoaded);
    connect(m_imageView, &ImageView::pdfLoadFailed, this, &MainWindow::onPdfLoadFailed);

    m_thumbnailPanel->setDiskCache(m_settingsManager->thumbnailCacheEnabled(),
                                   m_settingsManager->effectiveThumbnailCacheDir());

    startStartupCleanups();

    connect(m_thumbnailPanel, &ThumbnailPanel::imageSelected, this, &MainWindow::navigateTo);
    connect(m_slideshowController, &SlideshowController::nextImageRequested, this, &MainWindow::showNextImage);
    setupDock();
    setupToolbar();
    // Přepínač panelu přidá každý z nich na konec hlavní lišty.
    QList<QAction *> panelToggles;
    setupFavoritesToolbar();
    panelToggles << m_mainToolbar->actions().constLast();
    setupCategoriesToolbar();
    panelToggles << m_mainToolbar->actions().constLast();
    setupMoveToolbar();
    panelToggles << m_mainToolbar->actions().constLast();
    setupFolderNavToolbar();
    panelToggles << m_mainToolbar->actions().constLast();
    setupPdfToolbar();

    // Až PO všech setup*Toolbar() voláních výše — ty do m_mainToolbar ještě
    // přidávají své přepínací akce (⭐ 🏷️ ➡️ 🧭), špendlík musí být poslední.
    addFullscreenPinAction(m_mainToolbar, QStringLiteral("main"), kMainToolbarIconSize);
    setupStatusBar();
    setupMenu(panelToggles);   // nabídky sdílejí akce z lišt
    setupOverlayToolbar();
    setupStatusOverlay();
    setupEmptyHint();

    // Výchozí stav — dokud se nenačte složka, není co zobrazit ani upravovat.
    // Bez tohohle zůstaly akce v implicitním (aktivním) stavu QAction.
    applyActionStates();

    // Sledování myši pro imerzivní režim (zobrazení plovoucího ovládání)
    m_imageView->viewport()->setMouseTracking(true);
    m_imageView->viewport()->installEventFilter(this);

    applyUiLayout(uiLayoutFromString(m_settingsManager->uiLayout()));

    // Obnovit velikost okna — ale jen pokud se rozlišení nezměnilo
    {
        const QByteArray savedGeom = m_settingsManager->windowGeometry();
        const QSize savedScreen    = m_settingsManager->savedScreenSize();
        const QSize currentScreen  = QGuiApplication::primaryScreen()->size();
        if (!savedGeom.isEmpty() && savedScreen == currentScreen) {
            restoreGeometry(savedGeom);
            // Starší verze uložily i celou obrazovku, ze které by nevedla cesta zpět.
            setWindowState(windowState() & ~Qt::WindowFullScreen);
        }
    }
    {
        const QByteArray savedState = m_settingsManager->windowState();
        if (!savedState.isEmpty()) {
            restoreState(savedState);
        }
    }

    // Každý toolbar musí být na vlastním řádku. Vynutit až ZDE, po
    // restoreState() — ten obnoví uložené rozdělení do řádků a přepsal by
    // jakékoli zlomy nastavené dřív. insertToolBarBreak(t) váže zlom přímo na
    // daný toolbar, na rozdíl od addToolBarBreak(), který ho jen připne na
    // konec tehdejšího seznamu.
    for (QToolBar *toolbar : {m_favoritesToolbar, m_categoriesToolbar, m_moveToolbar,
                              m_folderNavToolbar, m_pdfToolbar}) {
        insertToolBarBreak(toolbar);
    }

    // POZOR: po restoreState() se s toolbary NESMÍ hýbat — žádné addToolBar()
    // ani removeToolBar() pro změnu pořadí. Přesun toolbaru v layoutu právě
    // obnoveném z uloženého stavu nechá v QToolBarAreaLayout viset neplatnou
    // položku a aplikace spadne při výpočtu rozměrů okna
    // (QToolBarAreaLayoutInfo::sizeHint()). Odložení přes QTimer::singleShot()
    // to NEŘEŠÍ — jen posune pád za show(), takže se okno na chvíli ukáže
    // a teprve pak aplikace zmizí (tak se to projevilo na Windows v 0.31).
    //
    // Správné pořadí (PDF toolbar poslední) zajišťuje pořadí konstrukce
    // v setup*Toolbar() výše. Uložený stav ze starších verzí, který pořadí
    // přebíjel, se jednorázově zahodí migrací nastavení na verzi 3
    // (viz SettingsManager). Reprodukováno a ověřeno 2026-08-16.

    // restoreState() by mohlo (podle staré uložené geometrie okna) přepsat
    // viditelnost sekundárních toolbarů jinak, než odpovídá aktuálně
    // načtenému nastavení profilu — naše config hodnoty jsou zdroj pravdy,
    // proto je po restoreState() znovu vynutíme.
    m_mainToolbar->setVisible(m_uiLayout != UiLayout::Immersive);
    m_favoritesToolbar->setVisible(m_settingsManager->favoritesToolbarVisible());
    m_categoriesToolbar->setVisible(m_settingsManager->categoriesToolbarVisible());
    m_moveToolbar->setVisible(m_settingsManager->moveToolbarVisible());
    m_folderNavToolbar->setVisible(m_settingsManager->navigationToolbarVisible());
    if (!m_folderNavToolbar->isHidden()) {
        refreshFolderNavData();
    }

    m_statusLabel->onText = [this](const QString &text) { onStatusText(text); };
    updateEmptyHint();

    // Only restore last folder if no image file is being opened
    // This prevents race condition when opening image from Finder
    // Se souborem v argumentech se otevře ten, ne zapamatovaná složka.
    if (qApp->arguments().size() <= 1) {
        restoreLastFolder();
    }

    setupUpdateChecker();
    scheduleStartupUpdateCheck();
}

void MainWindow::startStartupCleanups()
{
    // Úklid cache náhledů a starých snímků. Na pozadí: procházení disku (cache
    // může ležet i na síti) by zdrželo start.
    QThreadPool::globalInstance()->start([dir = m_settingsManager->effectiveThumbnailCacheDir(),
                                          profiles = m_profileManager->profiles()] {
        ThumbnailCacheManager::cleanupIfNeeded(dir);
        ThumbnailCacheManager::removeLegacyLayout(QFileInfo(dir).absolutePath(), profiles);
        pruneOldScreenshots();
    });
}

void MainWindow::onStatusText(const QString &text)
{
    if (m_folderNavDownPending && !m_scanRunning) {
        refreshFolderNavDownButton();   // sken skončil bez výpisu (chyba, zrušení)
    }
    updateEmptyHint();
    showStatusOverlay(text);
}

// ── Souběh video náhledů a přehrávače ────────────────────────────────────────
// Generátor náhledů i VideoPlayer používají každý vlastní QMediaPlayer.
// Nebezpečné je jen OKNO PŘEPÍNÁNÍ ZDROJE (setSource/teardown AVPlayerItem) —
// tam se macOS/AVFoundation backend dostane do race condition a aplikace spadne
// na addOutput: (EXC_CRASH v AVFVideoRendererControl::updateVideoFrame).
// Ustálené přehrávání souběh snese, proto se náhledy jen pozastaví po dobu
// přepínání a po ustálení zase rozjedou. Trvalé pozastavení by ve složce jen
// s videi znamenalo, že se náhledy nevygenerují nikdy.
void MainWindow::suspendVideoThumbnails()
{
    m_videoThumbResumeTimer->stop();
    if (m_videoThumbnailWorker != nullptr) {
        m_videoThumbnailWorker->suspend();
    }
}

void MainWindow::scheduleVideoThumbnailResume()
{
    if (m_videoThumbnailWorker != nullptr) {
        m_videoThumbResumeTimer->start();
    }
}

// ── cancelAllWorkers ─────────────────────────────────────────────────────────
// Single choke-point for all background-task teardown.
// Safe to call multiple times (all branches are null-guarded).
void MainWindow::cancelAllWorkers()
{
    // Hard gate: set before anything else so every re-entrant call
    // to loadFolder() / onScanComplete() becomes a no-op immediately.
    m_shuttingDown = true;

    // Bump the generation counter so any cross-thread scanComplete / scanError
    // signals that are already queued in the event system are silently dropped
    // by the existing generation check in onScanComplete / onScanError.
    ++m_scanGeneration;

    if (m_folderScanWorker != nullptr) {
        m_folderScanWorker->cancel();
        // Sever connections from worker to this window; already-queued events
        // for these connections will be dropped by Qt when the connection is gone.
        disconnect(m_folderScanWorker, nullptr, this, nullptr);
        m_folderScanWorker = nullptr;
    }

    // Cancel + disconnect every signal from ThumbnailWorker to ThumbnailPanel.
    m_thumbnailPanel->shutdown();

    if (m_imageView != nullptr) {
        m_imageView->cancelPendingLoad();
    }
    if (m_documentView != nullptr) {
        m_documentView->clear();
    }
    if (m_officeConverter != nullptr) {
        m_officeConverter->cancelPending();
    }

    // Stop delivering decoded images; running decodes finish into the void.
    if (m_imageLoader != nullptr) {
        m_imageLoader->shutdown();
    }

    // Odložené spuštění videa a obnovení náhledů nesmí proběhnout po tomhle
    // bodu — timery jsou sice potomci okna, ale mezi closeEvent() a destrukcí
    // ještě běží event loop a stihly by sáhnout na rozebírané objekty.
    if (m_videoSwitchTimer != nullptr) {
        m_videoSwitchTimer->stop();
    }
    if (m_videoThumbResumeTimer != nullptr) {
        m_videoThumbResumeTimer->stop();
    }

    // Generátor video náhledů drží vlastní QMediaPlayer s asynchronními
    // AVFoundation callbacky — zastavit ho, dokud je okno ještě celé.
    if (m_videoThumbnailWorker != nullptr) {
        m_videoThumbnailWorker->cancel();
        disconnect(m_videoThumbnailWorker, nullptr, m_thumbnailPanel, nullptr);
    }

    // Přehrávané video zastavit rovněž — jinak by AVFoundation doručovalo
    // snímky do widgetu, který se právě rozebírá.
    if (m_videoPlayer != nullptr) {
        m_videoPlayer->stopQuietly();
    }
}

// ── closeEvent ────────────────────────────────────────────────────────────────
// Called while the Qt event loop is still live (user pressed ✕, Cmd+W, etc.).
// Running the shutdown here — before exec() returns — guarantees that:
//   1. Workers are cancelled and their signal connections severed.
//   2. waitForDone() blocks until every run() exits (workers only touch their
//      own members from this point; all signals into UI are disconnected).
//   3. processEvents() flushes any cross-thread signals that were already
//      posted before disconnect() ran; they are dropped because the connections
//      no longer exist and no new workers will be started.
// By the time exec() returns, the thread pool is completely idle.
void MainWindow::closeEvent(QCloseEvent *event)
{
    if (m_batchRunning) {
        // Dávka by běžela dál bez okna, kde ji jde sledovat a zrušit.
        m_statusLabel->setText(tr("Nejdřív počkejte na dokončení operace se soubory, nebo ji zrušte."));
        event->ignore();
        return;
    }
    if (!confirmDiscardEdits()) {
        event->ignore();
        return;
    }
    diag::log(QStringLiteral("closeEvent: zavírám okno"));
    // Viditelnost toolbarů (Oblíbené/Štítky/Přesun/Navigace) se ukládá ihned
    // při přepnutí tlačítka (viz jednotlivé toggle handlery) — není potřeba
    // ji ukládat znovu tady.

    // Uložit geometrii okna + stav doků + aktuální rozlišení obrazovky
    // (v celé obrazovce jsou lišty skryté — platí stav před ní).
    m_settingsManager->setWindowGeometry(m_isFullscreen ? m_savedGeometryBeforeFullscreen : saveGeometry());
    m_settingsManager->setWindowState(m_isFullscreen ? m_savedStateBeforeFullscreen : saveState());
    m_settingsManager->setSavedScreenSize(QGuiApplication::primaryScreen()->size());

    m_settingsManager->syncToDisk();

    cancelAllWorkers();
    // Vlákno zaseknuté v čtení ze sítě nejde přerušit; déle než pár sekund se
    // na něj nečeká (viz shutdownTimedOut()).
    // Jeden společný limit pro globální fond i vlastní fondy (miniatury, dekodér).
    QElapsedTimer shutdownTimer;
    shutdownTimer.start();
    const bool globalDone = QThreadPool::globalInstance()->waitForDone(3000);
    const bool panelDone = m_thumbnailPanel->waitForWorkers(
        static_cast<int>(qMax<qint64>(0, 3000 - shutdownTimer.elapsed())));
    const bool loaderDone = m_imageLoader->waitForDone(
        static_cast<int>(qMax<qint64>(0, 3000 - shutdownTimer.elapsed())));
    const bool ioDone = ioPool()->waitForDone(
        static_cast<int>(qMax<qint64>(0, 3000 - shutdownTimer.elapsed())));
    m_shutdownTimedOut = !(globalDone && panelDone && loaderDone && ioDone);
    diag::log(m_shutdownTimedOut
                  ? QStringLiteral("ukončení: vlákna na pozadí se do 3 s nezastavila (čtení ze sítě)")
                  : QStringLiteral("ukončení: vlákna na pozadí doběhla, zavírám čistě"));
    // NOTE: processEvents() is intentionally omitted here.
    // cancelAllWorkers() sets m_shuttingDown=true so any stale queued signals
    // that processEvents() would have delivered are dropped at their own entry
    // points (loadFolder / onScanComplete / loadImages) without starting new work.
    // Calling processEvents() inside closeEvent() is re-entrant and was the
    // root cause of new workers being spawned after waitForDone() returned.
    QMainWindow::closeEvent(event);
}

// ── ~MainWindow ───────────────────────────────────────────────────────────────
// Fallback safety net for paths that bypass closeEvent (e.g. programmatic
// QApplication::quit() from Cmd+Q on macOS, or unit-test teardown).
// cancelAllWorkers() is idempotent, waitForDone() returns immediately when
// the pool is already idle (the common path after closeEvent ran).
// Child QObjects are still alive here; Qt destroys them after this body returns.
MainWindow::~MainWindow()
{
    diag::log(QStringLiteral("~MainWindow: start"));
    cancelAllWorkers();
    if (m_shutdownTimedOut) {
        diag::log(QStringLiteral("~MainWindow: přeskakuji waitForDone (timeout již nastal), vlákna doběhnou sama"));
        return;   // vlákna ještě běží; proces se ukončí natvrdo v Application::run()
    }
    QThreadPool::globalInstance()->waitForDone();
    diag::log(QStringLiteral("~MainWindow: vlákna doběhla"));
}

void MainWindow::keyPressEvent(QKeyEvent *event)
{
    // Písmena platí jen sama: na macOS má ⌘D stejný text jako D a mazalo by.
    const bool command = event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier);
    const QString letter = command ? QString() : event->text().toLower();
#ifdef Q_OS_MACOS
    // Hlavní mazací klávesa na Macu posílá Backspace.
    const bool deleteKey = event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace;
#else
    const bool deleteKey = event->key() == Qt::Key_Delete;
#endif
    // Klávesy při přehrávání videa zpracovává VideoPlayer::keyPressEvent přímo
    // (má focus nastavený v playFile()). Sem se dostanou jen při prohlížení obrázků.
    if (m_centralStack->currentWidget() == m_videoPlayer) {
        // Mazání a přejmenování fungují i při přehrávání videa
        if (letter == QLatin1String("d")) {
            deleteOrMoveCurrentImage();
            event->accept();
            return;
        }
        if (letter == QLatin1String("r")) {
            renameCurrentImage();
            event->accept();
            return;
        }
        if (deleteKey && !command) {
            deleteOrMoveCurrentImage();
            event->accept();
            return;
        }
        // Auto-play režim (procházení povoleno):
        //   Shift+← / Shift+→ = předchozí / další soubor
        //   ← / →             = seek −10 s / +10 s ve VideoPlayeru
        // G-key režim (procházení zakázáno): šipky předány VideoPlayeru jako dřív.
        if (m_previousImageAction->isEnabled()) {
            const bool shift = event->modifiers() & Qt::ShiftModifier;
            if (shift && event->key() == Qt::Key_Left) {
                showPreviousImage();
                event->accept();
                return;
            }
            if (shift && event->key() == Qt::Key_Right) {
                showNextImage();
                event->accept();
                return;
            }
            if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right) {
                QCoreApplication::sendEvent(m_videoPlayer, event);
                event->accept();
                return;
            }
        }
        event->ignore();
        return;
    }

    // ── Normal image browsing ────────────────────────────────────────────────
    if (command && (event->key() == Qt::Key_Space || event->key() == Qt::Key_0
                    || event->key() == Qt::Key_F || deleteKey)) {
        QMainWindow::keyPressEvent(event);
        return;
    }
    if (deleteKey) {
        deleteOrMoveCurrentImage();
        event->accept();
        return;
    }
    switch (event->key()) {
    case Qt::Key_Space:
    case Qt::Key_0:
        m_imageView->resetZoom();
        event->accept();
        return;
    case Qt::Key_Left:
        showPreviousImage();
        event->accept();
        return;
    case Qt::Key_Right:
        showNextImage();
        event->accept();
        return;
    case Qt::Key_F:
        toggleFullscreen();
        event->accept();
        return;
    case Qt::Key_Plus:
    case Qt::Key_Equal:
    case Qt::Key_Minus:
        // Bez Ctrl/⌘ (to jsou zkratky akcí); při videu je zpracuje VideoPlayer.
        if (!command) {
            zoomShownContent(event->key() != Qt::Key_Minus);
        }
        event->accept();
        return;
    case Qt::Key_Escape:
        if (m_imageView->isCropMode()) {
            m_imageView->setCropMode(false);   // fokus má panel náhledů
        } else if (m_isFullscreen) {
            exitFullscreen();
        } else if (m_folderScanWorker != nullptr) {
            // Načítání složky běží — Esc ho přeruší (místo zavření aplikace).
            cancelScan();
        } else if (m_galleryGridActive
                   && m_centralStack->currentWidget() != m_thumbnailPanel) {
            // V režimu Galerie se Esc vrací z obrázku zpět do mřížky
            showGalleryGrid();
        } else {
            close();
        }
        event->accept();
        return;
    case Qt::Key_Up:
        navigateTo(0);
        event->accept();
        return;
    case Qt::Key_Down:
        navigateTo(m_imagePaths.size() - 1);
        event->accept();
        return;
    case Qt::Key_PageDown:
        // PDF page down
        if (m_centralStack->currentWidget() == m_documentView
                ? m_documentView->pageDown() : m_imageView->nextPage()) {
            event->accept();
            return;
        }
        // If not PDF or last page, go to next image
        showNextImage();
        event->accept();
        return;
    case Qt::Key_PageUp:
        // PDF page up
        if (m_centralStack->currentWidget() == m_documentView
                ? m_documentView->pageUp() : m_imageView->previousPage()) {
            event->accept();
            return;
        }
        // If not PDF or first page, go to previous image
        showPreviousImage();
        event->accept();
        return;
    default:
        // Handle 'g' and 'G' key for play video (only when images are shown)
        if (letter == QLatin1String("g")) {
            if (m_settingsManager->enableImages()) {
                onPlayVideo();
            }
            event->accept();
            return;
        }
        // Handle 's' and 'S' key for slideshow
        if (letter == QLatin1String("s")) {
            toggleSlideshow();
            event->accept();
            return;
        }
        // Handle 'd' and 'D' key for delete
        if (letter == QLatin1String("d")) {
            deleteOrMoveCurrentImage();
            event->accept();
            return;
        }
        // Handle 'r' and 'R' key for rename
        if (letter == QLatin1String("r")) {
            renameCurrentImage();
            event->accept();
            return;
        }
        // Otočení obrázku řeší QAction zkratky ([ / ] / L) v setupToolbar() —
        // fungují window-wide bez ohledu na to, co má zrovna focus.
        QMainWindow::keyPressEvent(event);
        return;
    }
}

// ── Kontextové menu nad obrázkem ─────────────────────────────────────────────

void MainWindow::showImageContextMenu(const QPoint &globalPos)
{
    const bool hasFile = !m_imagePaths.isEmpty() && m_currentIndex >= 0
                         && m_currentIndex < m_imagePaths.size();
    const bool hasImage = !m_imageView->displayedImage().isNull();

    if (!hasFile && !hasImage) {
        return;
    }

    const QString currentPath = hasFile ? m_imagePaths.at(m_currentIndex) : QString();

    QMenu menu(this);

    if (hasFile) {
#ifdef Q_OS_WIN
        QAction *revealAction = menu.addAction(tr("Zobrazit v Průzkumníku"));
#else
        QAction *revealAction = menu.addAction(tr("Zobrazit ve Finderu"));
#endif
        connect(revealAction, &QAction::triggered, this, [currentPath] {
#if defined(Q_OS_MACOS)
            QProcess::startDetached("open", {"-R", currentPath});
#elif defined(Q_OS_WIN)
            // Plná cesta (jinak by se mohl spustit „explorer.exe“ z aktuální složky)
            // a uvozovky, aby čárka v názvu nerozbila parametr.
            QProcess explorer;
            explorer.setProgram(qEnvironmentVariable("SystemRoot") + QStringLiteral("/explorer.exe"));
            explorer.setNativeArguments(
                QStringLiteral("/select,\"%1\"").arg(QDir::toNativeSeparators(currentPath)));
            explorer.startDetached();
#else
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(currentPath).absolutePath()));
#endif
        });
    }

    menu.addAction(tr("Kopírovat obrázek"), this, &MainWindow::copyShownImage);

    if (hasFile) {
        QAction *copyPathAction = menu.addAction(tr("Kopírovat cestu k souboru"));
        connect(copyPathAction, &QAction::triggered, this, [currentPath] {
            QApplication::clipboard()->setText(QDir::toNativeSeparators(currentPath));
        });
    }

    menu.exec(globalPos);
}

void MainWindow::copyShownImage()
{
    const QImage image = m_imageView->displayedImage();
    if (image.isNull()) {
        return;
    }
    // Screenshot nebo výřez: uložit jako JPEG soubor a vložit URL do schránky
    if (isCapture() || m_imageView->hasCrop()) {
        QString configDir = QFileInfo(SettingsManager::configFilePath()).absolutePath();
        QString tempPath  = configDir + "/picture.jpg";
        if (image.save(tempPath, "JPEG", 90)) {
            QMimeData *mimeData = new QMimeData();
            mimeData->setUrls({QUrl::fromLocalFile(tempPath)});
            QApplication::clipboard()->setMimeData(mimeData);
        }
    } else {
        QApplication::clipboard()->setImage(image);
    }
}

void MainWindow::zoomShownContent(bool zoomIn)
{
    if (m_centralStack->currentWidget() == m_videoPlayer) {
        QKeyEvent key(QEvent::KeyPress, zoomIn ? Qt::Key_Plus : Qt::Key_Minus, Qt::NoModifier);
        QCoreApplication::sendEvent(m_videoPlayer, &key);
    } else if (m_centralStack->currentWidget() == m_imageView) {
        if (zoomIn) {
            m_imageView->zoomIn();
        } else {
            m_imageView->zoomOut();
        }
    }
}

void MainWindow::onRememberLastFolderToggled(bool checked)
{
    m_settingsManager->setRememberLastFolder(checked);
    if (!checked) {
        m_settingsManager->clearLastFolder();
    } else if (!m_currentFolder.isEmpty()) {
        m_settingsManager->setLastFolder(m_currentFolder);
    }
}

void MainWindow::onEnableDeleteImageToggled(bool checked)
{
    if (checked && m_enableMoveToDeleteAction->isChecked()) {
        m_enableMoveToDeleteAction->blockSignals(true);
        m_enableMoveToDeleteAction->setChecked(false);
        m_enableMoveToDeleteAction->blockSignals(false);
        m_settingsManager->setEnableMoveToDelete(false);
    }
    m_settingsManager->setEnableDeleteImage(checked);
    updateConfirmationActionState();
}

void MainWindow::onEnableMoveToDeleteToggled(bool checked)
{
    if (checked && m_enableDeleteImageAction->isChecked()) {
        m_enableDeleteImageAction->blockSignals(true);
        m_enableDeleteImageAction->setChecked(false);
        m_enableDeleteImageAction->blockSignals(false);
        m_settingsManager->setEnableDeleteImage(false);
    }
    m_settingsManager->setEnableMoveToDelete(checked);
    updateConfirmationActionState();
}

void MainWindow::onAskConfirmationToggled(bool checked)
{
    m_settingsManager->setAskConfirmationDelete(checked);
}

void MainWindow::onMoveCompanionToggled(bool checked)
{
    m_settingsManager->setMoveCompanionFiles(checked);
}

void MainWindow::onEnablePdfProcessingToggled(bool checked)
{
    if (!m_currentFolder.isEmpty() && !confirmDiscardEdits()) {
        QSignalBlocker blocker(m_enablePdfProcessingAction);
        m_enablePdfProcessingAction->setChecked(!checked);
        return;
    }
    m_settingsManager->setEnablePdfProcessing(checked);

    if (!m_currentFolder.isEmpty()) {
        loadFolder(m_currentFolder);
    }
}

void MainWindow::onEnableImagesToggled(bool checked)
{
    if (!m_currentFolder.isEmpty() && !confirmDiscardEdits()) {
        QSignalBlocker blocker(m_enableImagesAction);
        m_enableImagesAction->setChecked(!checked);
        return;
    }
    m_settingsManager->setEnableImages(checked);

    if (!m_currentFolder.isEmpty()) {
        loadFolder(m_currentFolder);
    }
}

void MainWindow::onEnableVideosToggled(bool checked)
{
    if (!m_currentFolder.isEmpty() && !confirmDiscardEdits()) {
        QSignalBlocker blocker(m_enableVideosAction);
        m_enableVideosAction->setChecked(!checked);
        return;
    }
    m_settingsManager->setEnableVideos(checked);

    if (!m_currentFolder.isEmpty()) {
        loadFolder(m_currentFolder);
    }
}

void MainWindow::onRotateLeft()
{
    if (m_centralStack->currentWidget() == m_videoPlayer) {
        m_videoPlayer->rotateLeft();
    } else {
        m_imageView->rotateLeft();
    }
}

void MainWindow::onRotateRight()
{
    if (m_centralStack->currentWidget() == m_videoPlayer) {
        m_videoPlayer->rotateRight();
    } else {
        m_imageView->rotateRight();
    }
}

void MainWindow::updateConfirmationActionState()
{
    bool anyEnabled = m_enableDeleteImageAction->isChecked() || m_enableMoveToDeleteAction->isChecked();
    m_askConfirmationAction->setEnabled(anyEnabled);
}

void MainWindow::enterFullscreen()
{
    m_isFullscreen = true;
    // showNormal() po showFullScreen() na macOS/Qt nevrací spolehlivě přesně
    // stejnou pozici/velikost okna — uložit geometrii a po exitFullscreen()
    // ji vynuceně obnovit.
    m_geometryBeforeFullscreen = geometry();
    m_maximizedBeforeFullscreen = isMaximized();
    m_savedGeometryBeforeFullscreen = saveGeometry();
    m_savedStateBeforeFullscreen = saveState();

    // Zapamatovat viditelnost PŘED hide() — sekundární toolbary (Oblíbené,
    // Štítky, Přesun, Navigace) se musí po návratu z fullscreenu vrátit do
    // přesně stejného stavu, ne se ztratit.
    m_favoritesToolbarWasVisible  = m_favoritesToolbar->isVisible();
    m_categoriesToolbarWasVisible = m_categoriesToolbar->isVisible();
    m_moveToolbarWasVisible       = m_moveToolbar->isVisible();
    m_folderNavToolbarWasVisible  = m_folderNavToolbar->isVisible();

    menuBar()->hide();
    for (QToolBar *toolbar : findChildren<QToolBar *>()) {
        // Připnuté toolbary (📌) zůstávají viditelné i ve fullscreenu.
        if (toolbar->property("fullscreenPinned").toBool()) {
            continue;
        }
        toolbar->hide();
    }
    if (m_thumbnailDock != nullptr) {
        // Zapamatovat viditelnost PŘED hide() — hide() automaticky odškrtne
        // toggleViewAction, takže isChecked() by po hide() vrátilo false.
        m_thumbnailDockWasVisible = m_thumbnailDock->isVisible();
        m_thumbnailDock->hide();
    }
    statusBar()->hide();
    showFullScreen();
}

void MainWindow::exitFullscreen()
{
    m_isFullscreen = false;
    if (m_maximizedBeforeFullscreen) {
        showMaximized();
    } else if (isFullScreen()) {
        showNormal();
    }
    if (!m_maximizedBeforeFullscreen && m_geometryBeforeFullscreen.isValid()) {
        setGeometry(m_geometryBeforeFullscreen);
    }
    menuBar()->show();
    // Viditelnost hlavního toolbaru, docků a status baru řídí aktuální rozložení —
    // bezpodmínečné show() by např. v imerzivním režimu vrátilo chrome zpět.
    QWidget *const shown = m_centralStack->currentWidget();
    applyUiLayout(m_uiLayout);
    // applyUiLayout() panel náhledů ukáže i tomu, kdo ho měl skrytý.
    if (!m_thumbnailDockWasVisible && m_thumbnailDock != nullptr && !m_galleryGridActive) {
        m_thumbnailDock->hide();
    }
    // Rozložení Galerie přepne střed na mřížku náhledů — otevřený soubor by zmizel
    // a hrálo dál neviditelně (se zvukem) a stopVideoIfPlaying() by ho podle
    // viditelného widgetu už nezastavilo.
    if (shown != m_thumbnailPanel && m_centralStack->currentWidget() != shown) {
        m_centralStack->setCurrentWidget(shown);
    }

    // applyUiLayout() neřídí sekundární toolbary — vrátit je do stavu
    // zapamatovaného před vstupem do fullscreenu.
    m_favoritesToolbar->setVisible(m_favoritesToolbarWasVisible);
    m_categoriesToolbar->setVisible(m_categoriesToolbarWasVisible);
    m_moveToolbar->setVisible(m_moveToolbarWasVisible);
    m_folderNavToolbar->setVisible(m_folderNavToolbarWasVisible);
    // BEZ refreshFolderNavData() zde — hide() tlačítkům jejich popisky
    // nesmaže, takže po fullscreenu ukazují přesně to, co ukazovala předtím
    // (aktuální složka se během fullscreenu změnit nemůže, ten toolbar byl
    // celou dobu skrytý a nedostupný). Na síťovém disku to bylo znatelně
    // pomalé (naměřeno přes 20 s) a zbytečné — data zůstávají platná; pokud
    // by přece jen zastarala, onFolderNavClicked() si je před navigací vždy
    // ověří čerstvě.

    // PDF toolbar je řízený typem aktuálního souboru, ne uživatelem —
    // přepočítat znovu podle aktuálně zobrazeného souboru.
    updatePdfToolbarVisibility(m_imageView->isPdfLoaded());
}

void MainWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    // macOS: celou obrazovku lze opustit zeleným tlačítkem nebo gestem.
    if (event->type() == QEvent::WindowStateChange && m_isFullscreen
        && (static_cast<QWindowStateChangeEvent *>(event)->oldState() & Qt::WindowFullScreen)
        && !(windowState() & Qt::WindowFullScreen)) {
        QTimer::singleShot(0, this, [this] {
            if (m_isFullscreen && !isFullScreen()) {
                exitFullscreen();
            }
        });
    }
}

void MainWindow::toggleFullscreen()
{
    if (m_isFullscreen) {
        exitFullscreen();
    } else {
        enterFullscreen();
    }
}

void MainWindow::showPreviousImage()
{
    if (m_imagePaths.isEmpty()) {
        return;
    }

    const int nextIndex = (m_currentIndex - 1 + m_imagePaths.size()) % m_imagePaths.size();
    navigateTo(nextIndex);
}

void MainWindow::showNextImage()
{
    if (m_imagePaths.isEmpty()) {
        return;
    }

    const int nextIndex = (m_currentIndex + 1) % m_imagePaths.size();
    navigateTo(nextIndex);
}

void MainWindow::toggleSlideshow()
{
    // Klávesa S sem míří i při zakázaném tlačítku (není co promítat).
    if (!m_slideshowController->isRunning() && !m_toggleSlideshowAction->isEnabled()) {
        return;
    }
    if (!m_slideshowController->isRunning() && !revertEdits()) {
        return;
    }
    m_slideshowController->toggle();
    if (m_slideshowController->isRunning()) {
        m_toggleSlideshowAction->setIcon(QIcon(QStringLiteral(":/icons/icon_stop_slideshow.png")));
        m_toggleSlideshowAction->setToolTip(tr("Zastavit slideshow (S)"));
        return;
    }

    m_toggleSlideshowAction->setIcon(QIcon(QStringLiteral(":/icons/icon_play_slideshow.png")));
    m_toggleSlideshowAction->setToolTip(tr("Spustit slideshow (S)"));
}

void MainWindow::stopSlideshowIfRunning()
{
    if (!m_slideshowController->isRunning()) {
        return;
    }
    m_slideshowController->stop();
    m_toggleSlideshowAction->setIcon(QIcon(QStringLiteral(":/icons/icon_play_slideshow.png")));
    m_toggleSlideshowAction->setToolTip(tr("Spustit slideshow (S)"));
}

bool MainWindow::confirmBatchWhileLoading(const QString &verb, int count)
{
    if (!m_scanRunning) {
        return true;
    }
    QMessageBox box(QMessageBox::Warning, tr("Složka se ještě načítá"),
                    tr("Složka se ještě načítá – seznam souborů není úplný a na pomalém "
                       "úložišti bude tato operace výrazně pomalejší.\n\n"
                       "Opravdu chcete teď %1 %2?").arg(verb, fileCountText(count)),
                    QMessageBox::NoButton, this);
    QPushButton *proceed = box.addButton(tr("Pokračovat"), QMessageBox::AcceptRole);
    QPushButton *cancel = box.addButton(tr("Zrušit"), QMessageBox::RejectRole);
    box.setDefaultButton(cancel);
    box.exec();
    return box.clickedButton() == proceed;
}

bool MainWindow::showDeleteConfirmationDialog(int count)
{
    QString title;
    QString message;

    const QString files = fileCountText(count);

    if (m_settingsManager->enableDeleteImage()) {
        title = count > 1 ? tr("Smazat soubory") : tr("Smazat soubor");
        message = count > 1 ? tr("Opravdu chcete smazat %1?").arg(files)
                            : tr("Opravdu chcete smazat tento soubor?");
    } else if (m_settingsManager->enableMoveToDelete()) {
        title = count > 1 ? tr("Přesunout soubory") : tr("Přesunout soubor");
        message = count > 1 ? tr("Opravdu chcete přesunout %1 do složky Delete?").arg(files)
                            : tr("Opravdu chcete přesunout tento soubor do složky Delete?");
    } else {
        return false;
    }

    int result = QMessageBox::question(
        this,
        title,
        message,
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No
    );

    return result == QMessageBox::Yes;
}

QString MainWindow::runSaveAsDialog(const QString &originalPath, const QString &proposedExtension,
                                    const QString &defaultBaseName, bool offerFormats)
{
    // Snímek pořízený bez otevřené složky žádný originál nemá — nabídnout
    // systémovou složku Obrázky, ne pracovní adresář procesu.
    const QString origDir = originalPath.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)
        : QFileInfo(originalPath).absolutePath();
    const QString origBase = defaultBaseName.isEmpty()
        ? QFileInfo(originalPath).completeBaseName()
        : defaultBaseName;

    QDialog dlg(this);
    dlg.setWindowTitle(tr("Uložit jako"));
    dlg.setMinimumWidth(460);

    auto *layout = new QVBoxLayout(&dlg);

    // Název souboru
    auto *nameLabel = new QLabel(tr("Název souboru:"), &dlg);
    layout->addWidget(nameLabel);
    auto *nameEdit = new QLineEdit(origBase, &dlg);
    layout->addWidget(nameEdit);

    QComboBox *formatCombo = nullptr;
    if (offerFormats) {
        layout->addWidget(new QLabel(tr("Formát:"), &dlg));
        formatCombo = new QComboBox(&dlg);
        formatCombo->setAccessibleName(tr("Formát"));
        QSet<QByteArray> offered;
        for (const QString &extension : {proposedExtension, QStringLiteral("jpg"), QStringLiteral("png"),
                                         QStringLiteral("webp"), QStringLiteral("tiff"), QStringLiteral("bmp")}) {
            QByteArray format = writableFormatForPath(QStringLiteral("x.") + extension);
            if (format == "tif") {
                format = "tiff";
            }
            if (!format.isEmpty() && !offered.contains(format)) {
                offered.insert(format);
                formatCombo->addItem(QString::fromLatin1(format).toUpper(), extension);
            }
        }
        layout->addWidget(formatCombo);
    }

    layout->addSpacing(8);

    // Destinace
    auto *destLabel = new QLabel(tr("Uložit do:"), &dlg);
    layout->addWidget(destLabel);

    QString selectedDir;

    auto makeDestButton = [&](const QString &label, const QString &dir) {
        auto *btn = new QPushButton(label, &dlg);
        btn->setToolTip(dir);
        connect(btn, &QPushButton::clicked, &dlg, [&dlg, &selectedDir, dir]() {
            selectedDir = dir;
            dlg.accept();
        });
        layout->addWidget(btn);
    };

    makeDestButton(originalPath.isEmpty() ? tr("Složka Obrázky")
                                          : tr("Stejné umístění jako originál"),
                   origDir);

    // Oblíbené složky
    const QStringList favorites = m_settingsManager->favoriteFolders();
    for (const QString &fav : favorites) {
        makeDestButton(QDir(fav).dirName(), fav);
    }

    layout->addSpacing(8);

    // Zrušit
    auto *btnCancel = new QPushButton(tr("Zrušit"), &dlg);
    connect(btnCancel, &QPushButton::clicked, &dlg, &QDialog::reject);
    layout->addWidget(btnCancel);

    if (dlg.exec() != QDialog::Accepted || selectedDir.isEmpty()) {
        return {};
    }
    const QString targetExtension = formatCombo != nullptr ? formatCombo->currentData().toString()
                                                           : proposedExtension;

    // Sestavit cílovou cestu — odstranit případnou příponu ze vstupu, pokud
    // odpovídá cílové (jinak jde o tečku jako součást názvu, ne příponu —
    // stejná konvence jako u přejmenování, viz completeBaseName()).
    QString baseName = nameEdit->text().trimmed();
    if (baseName.isEmpty()) {
        baseName = origBase;
    }

    // Kolize jména v cílové složce: nabídnout přepsání, nebo přejmenování na
    // místě (bez nutnosti projít celý dialog znovu) — dokud nevznikne volná
    // cesta, nebo uživatel nezruší.
    while (true) {
        const QFileInfo typed(baseName);
        if (typed.suffix().compare(targetExtension, Qt::CaseInsensitive) == 0) {
            baseName = typed.completeBaseName();
        }

        if (!filenaming::isValidBaseName(baseName)) {
            QMessageBox::warning(this, tr("Chyba"),
                tr("Název obsahuje nepovolené znaky (například / \\ : nebo samotné tečky)."));
            bool again = false;
            const QString fixed = QInputDialog::getText(
                this, tr("Přejmenovat"), tr("Nový název:"), QLineEdit::Normal, origBase, &again);
            if (!again || fixed.trimmed().isEmpty()) {
                return {};
            }
            baseName = fixed.trimmed();
            continue;
        }

        const QString targetName = baseName + QStringLiteral(".") + targetExtension;
        const QString targetPath = QDir(selectedDir).filePath(targetName);

        if (!QFile::exists(targetPath)) {
            return targetPath;
        }

        QMessageBox box(this);
        box.setWindowTitle(tr("Soubor existuje"));
        box.setText(tr("Soubor „%1“ již existuje.").arg(targetName));
        box.setIcon(QMessageBox::Question);
        QPushButton *btnOverwrite = box.addButton(tr("Přepsat"), QMessageBox::AcceptRole);
        QPushButton *btnRename    = box.addButton(tr("Přejmenovat"), QMessageBox::ActionRole);
        box.addButton(tr("Zrušit"), QMessageBox::RejectRole);
        box.setDefaultButton(btnRename);
        box.exec();

        if (box.clickedButton() == btnOverwrite) {
            return targetPath;
        }
        if (box.clickedButton() != btnRename) {
            return {};   // Zrušit
        }

        bool ok = false;
        const QString newName = QInputDialog::getText(
            this, tr("Přejmenovat"), tr("Nový název:"),
            QLineEdit::Normal, baseName, &ok);
        if (!ok || newName.trimmed().isEmpty()) {
            return {};   // Zrušeno i z dialogu přejmenování
        }
        baseName = newName.trimmed();
        // Smyčka pokračuje — s novým baseName se cílová cesta přepočítá
        // a ověří znovu na začátku.
    }
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_centralStack && event->type() == QEvent::Resize) {
        updateEmptyHint();   // zůstane uprostřed
    }
    if (m_uiLayout == UiLayout::Immersive
        && m_centralStack->currentWidget() == m_imageView
        && watched == m_imageView->viewport()
        && event->type() == QEvent::MouseMove) {
        showOverlayToolbar();
    }

    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::setupMenu(const QList<QAction *> &panelToggles)
{
    QMenu *fileMenu = menuBar()->addMenu(tr("&Soubor"));
    m_openFolderAction->setShortcut(QKeySequence("Ctrl+Shift+O"));
    m_openFileAction->setShortcut(QKeySequence::Open);
    connect(m_openFolderAction, &QAction::triggered, this, &MainWindow::openFolderDialog);
    connect(m_openFileAction, &QAction::triggered, this, &MainWindow::openFileDialog);
    fileMenu->addAction(m_openFolderAction);
    fileMenu->addAction(m_openFileAction);
    fileMenu->addAction(m_reloadFolderAction);

    // ── Oblíbené složky ──────────────────────────────────────────────────────
    QMenu *favoritesMenu = fileMenu->addMenu(tr("⭐ Oblíbené"));
    QAction *addFavAction = favoritesMenu->addAction(tr("[+ Přidat aktuální]"));
    connect(addFavAction, &QAction::triggered, this, &MainWindow::onAddCurrentFolderToFavorites);
    favoritesMenu->addSeparator();
    updateFavoritesMenu();

    fileMenu->addSeparator();
    m_saveAction->setShortcut(QKeySequence::Save);
    // QKeySequence::SaveAs je na Windows prázdná.
    m_saveAsAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+S")));
    fileMenu->addActions({m_saveAction, m_saveAsAction, m_renameImageAction, m_resizeAction});
    fileMenu->addSeparator();
    fileMenu->addActions({m_deletePictureAction, m_deleteFolderAction,
                          m_deleteCurrentFolderAction, m_recycleAction});
    fileMenu->addSeparator();
    QAction *quitAction = fileMenu->addAction(tr("&Konec"), QKeySequence::Quit, this, &QWidget::close);
    quitAction->setMenuRole(QAction::QuitRole);

    // ── Úpravy ────────────────────────────────────────────────────────────────
    QMenu *editMenu = menuBar()->addMenu(tr("Ú&pravy"));
    m_undoAction = editMenu->addAction(QString(), this,
                                       &MainWindow::onUndoLast);
    m_undoAction->setShortcut(QKeySequence::Undo);
    updateUndoActionState();
    editMenu->addSeparator();
    editMenu->addActions({m_rotateLeftAction, m_rotateRightAction, m_cropAction});
    editMenu->addSeparator();
    QAction *copyAction = editMenu->addAction(tr("Kopírovat obrázek"), this, &MainWindow::copyShownImage);
    connect(editMenu, &QMenu::aboutToShow, this, [this, copyAction] {
        copyAction->setEnabled(!m_imageView->displayedImage().isNull());
    });
    QAction *selectAllAction = editMenu->addAction(tr("Vybrat všechny náhledy"));
    selectAllAction->setShortcut(QKeySequence::SelectAll);
    connect(selectAllAction, &QAction::triggered, this, [this] {
        // Jen viditelný výběr: skrytý by pak D / Delete smazalo celý naslepo.
        if (!m_browsingLocked && m_thumbnailPanel->isVisible()) {
            m_thumbnailPanel->selectAll();
        }
    });

    // ── Zobrazení ─────────────────────────────────────────────────────────────
    QMenu *viewMenu = menuBar()->addMenu(tr("&Zobrazení"));
    connect(m_fitToWindowAction, &QAction::triggered, m_imageView, &ImageView::fitToWindow);
    connect(m_resetZoomAction, &QAction::triggered, m_imageView, &ImageView::resetZoom);
    connect(m_fullscreenAction, &QAction::triggered, this, &MainWindow::toggleFullscreen);
    m_resetZoomAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+0")));

    QAction *zoomInAction = new QAction(tr("Přiblížit"), this);
    QList<QKeySequence> zoomInKeys = QKeySequence::keyBindings(QKeySequence::ZoomIn);
    // Bez Shiftu; dvakrát stejná zkratka by byla nejednoznačná.
    if (!zoomInKeys.contains(QKeySequence(QStringLiteral("Ctrl+=")))) {
        zoomInKeys << QKeySequence(QStringLiteral("Ctrl+="));
    }
    zoomInAction->setShortcuts(zoomInKeys);
    connect(zoomInAction, &QAction::triggered, this, [this] { zoomShownContent(true); });
    QAction *zoomOutAction = new QAction(tr("Oddálit"), this);
    zoomOutAction->setShortcuts(QKeySequence::ZoomOut);
    connect(zoomOutAction, &QAction::triggered, this, [this] { zoomShownContent(false); });

    viewMenu->addActions({m_fitToWindowAction, m_resetZoomAction, zoomInAction, zoomOutAction});
    viewMenu->addSeparator();
    viewMenu->addActions({m_fullscreenAction, m_toggleSlideshowAction});
    viewMenu->addSeparator();
    viewMenu->addAction(m_togglePanelAction);

    const QList<QPair<QString, QToolBar *>> panels = {
        {tr("Panel oblíbených složek"), m_favoritesToolbar},
        {tr("Panel štítků"), m_categoriesToolbar},
        {tr("Panel přesunu"), m_moveToolbar},
        {tr("Panel navigace mezi složkami"), m_folderNavToolbar},
    };
    QList<QPair<QAction *, QToolBar *>> panelActions;
    for (qsizetype i = 0; i < panels.size(); ++i) {
        QAction *action = viewMenu->addAction(panels.at(i).first);
        action->setCheckable(true);
        action->setChecked(!panels.at(i).second->isHidden());
        connect(action, &QAction::triggered, panelToggles.at(i), &QAction::trigger);
        panelActions.append({action, panels.at(i).second});
    }
    connect(viewMenu, &QMenu::aboutToShow, this, [this, panelActions] {
        for (const auto &[action, toolbar] : panelActions) {
            action->setChecked(!toolbar->isHidden());
            // V celé obrazovce se lišty po návratu stejně obnoví do stavu před ní.
            action->setEnabled(!m_isFullscreen);
        }
    });

    // Zkratky musí platit i se skrytou lištou a nabídkou (celá obrazovka).
    addActions({m_saveAction, m_saveAsAction, m_undoAction, selectAllAction,
                m_resetZoomAction, zoomInAction, zoomOutAction});

    // ── Profily ──────────────────────────────────────────────────────────────
    setupProfileMenu(menuBar()->addMenu(tr("&Profily")));

    QMenu *settingsMenu = menuBar()->addMenu(tr("&Nastavení"));

    // ── Vzhled aplikace ───────────────────────────────────────────────────────
    QMenu *layoutMenu = settingsMenu->addMenu(tr("Vzhled aplikace"));
    m_layoutActionGroup = new QActionGroup(this);
    m_layoutActionGroup->setExclusive(true);

    const struct { UiLayout layout; QString label; } layouts[] = {
        { UiLayout::Classic,   tr("Klasický") },
        { UiLayout::Filmstrip, tr("Filmový pás") },
        { UiLayout::Immersive, tr("Imerzivní") },
        { UiLayout::Gallery,   tr("Galerie") },
        { UiLayout::Pro,       tr("Pro režim") },
    };
    const UiLayout savedLayout = uiLayoutFromString(m_settingsManager->uiLayout());
    for (const auto &entry : layouts) {
        QAction *action = layoutMenu->addAction(entry.label);
        action->setCheckable(true);
        action->setChecked(entry.layout == savedLayout);
        action->setObjectName(QStringLiteral("layout:") + uiLayoutToString(entry.layout));
        m_layoutActionGroup->addAction(action);
        const UiLayout layout = entry.layout;
        connect(action, &QAction::triggered, this, [this, layout] {
            applyUiLayout(layout);
            m_settingsManager->setUiLayout(uiLayoutToString(layout));
        });
    }

    // Řazení souborů je přesunuto do hlavního toolbaru (dropdown tlačítko).

    settingsMenu->addSeparator();

    m_rememberLastFolderAction->setCheckable(true);
    m_rememberLastFolderAction->setChecked(m_settingsManager->rememberLastFolder());
    connect(m_rememberLastFolderAction, &QAction::toggled, this, &MainWindow::onRememberLastFolderToggled);
    settingsMenu->addAction(m_rememberLastFolderAction);
    settingsMenu->addSeparator();

    m_enableDeleteImageAction->setCheckable(true);
    m_enableDeleteImageAction->setChecked(m_settingsManager->enableDeleteImage());
    connect(m_enableDeleteImageAction, &QAction::toggled, this, &MainWindow::onEnableDeleteImageToggled);
    settingsMenu->addAction(m_enableDeleteImageAction);
    // Zapnutí mazání uživatelem zapne i potvrzování (jde hned zase vypnout).
    // triggered, ne toggled: přepnutí profilu nesmí jeho nastavení měnit.
    connect(m_enableDeleteImageAction, &QAction::triggered, this, [this](bool checked) {
        if (checked) {
            m_askConfirmationAction->setChecked(true);
        }
    });

    m_enableMoveToDeleteAction->setCheckable(true);
    m_enableMoveToDeleteAction->setChecked(m_settingsManager->enableMoveToDelete());
    connect(m_enableMoveToDeleteAction, &QAction::toggled, this, &MainWindow::onEnableMoveToDeleteToggled);
    settingsMenu->addAction(m_enableMoveToDeleteAction);

    m_askConfirmationAction->setCheckable(true);
    m_askConfirmationAction->setChecked(m_settingsManager->askConfirmationDelete());
    connect(m_askConfirmationAction, &QAction::toggled, this, &MainWindow::onAskConfirmationToggled);
    settingsMenu->addAction(m_askConfirmationAction);

    m_moveCompanionAction = new QAction(tr("Přesouvat/mazat i párové soubory (obrázek/video)"), this);
    m_moveCompanionAction->setCheckable(true);
    m_moveCompanionAction->setChecked(m_settingsManager->moveCompanionFiles());
    connect(m_moveCompanionAction, &QAction::toggled, this, &MainWindow::onMoveCompanionToggled);
    settingsMenu->addAction(m_moveCompanionAction);

    settingsMenu->addSeparator();

    setupThumbnailCacheMenu(settingsMenu);

    settingsMenu->addSeparator();

    m_enableImagesAction = new QAction(tr("Zpracovávat obrázky"), this);
    m_enableImagesAction->setCheckable(true);
    m_enableImagesAction->setChecked(m_settingsManager->enableImages());
    connect(m_enableImagesAction, &QAction::toggled, this, &MainWindow::onEnableImagesToggled);
    settingsMenu->addAction(m_enableImagesAction);

    m_enableVideosAction = new QAction(tr("Zpracovávat videa"), this);
    m_enableVideosAction->setCheckable(true);
    m_enableVideosAction->setChecked(m_settingsManager->enableVideos());
    connect(m_enableVideosAction, &QAction::toggled, this, &MainWindow::onEnableVideosToggled);
    settingsMenu->addAction(m_enableVideosAction);

    m_enablePdfProcessingAction->setCheckable(true);
    m_enablePdfProcessingAction->setChecked(m_settingsManager->enablePdfProcessing());
    connect(m_enablePdfProcessingAction, &QAction::toggled, this, &MainWindow::onEnablePdfProcessingToggled);
    settingsMenu->addAction(m_enablePdfProcessingAction);

    QMenu *documentsMenu = settingsMenu->addMenu(tr("Dokumenty"));
    for (const DocumentType &type : documentTypes()) {
        const QString id = QLatin1String(type.id);
        QAction *action = documentsMenu->addAction(tr(type.label));
        action->setData(id);
        action->setCheckable(true);
        action->setChecked(m_settingsManager->documentTypeEnabled(id));
        connect(action, &QAction::toggled, this, [this, id, action](bool checked) {
            if (!m_currentFolder.isEmpty() && !confirmDiscardEdits()) {
                QSignalBlocker blocker(action);
                action->setChecked(!checked);
                return;
            }
            m_settingsManager->setDocumentTypeEnabled(id, checked);
            if (!m_currentFolder.isEmpty()) {
                loadFolder(m_currentFolder);
            }
        });
        m_documentTypeActions.append(action);
    }

#ifdef Q_OS_MACOS
    // Windows výchozí program změnit nedovolí, tam ho volí jen uživatel v Nastavení systému.
    settingsMenu->addSeparator();
    settingsMenu->addAction(tr("Výchozí aplikace pro soubory…"), this,
                            &MainWindow::showDefaultAppsDialog)
        ->setMenuRole(QAction::NoRole);
#endif

    updateConfirmationActionState();

    // ── Nápověda ──────────────────────────────────────────────────────────────
    // POZOR: Při přidání nových funkcí nebo zkratek aktualizuj HelpDialog.cpp!
    QMenu *helpMenu = menuBar()->addMenu(tr("&Nápověda"));
    helpMenu->addAction(tr("O programu"), this, [this] { HelpDialog::showAbout(this); })
        ->setMenuRole(QAction::AboutRole);
    helpMenu->addAction(tr("Přehled tlačítek lišt"), this, [this] { HelpDialog::showToolbarGuide(this); });
    helpMenu->addSeparator();
    helpMenu->addAction(tr("Podporované formáty"),   this, [this] { HelpDialog::showFormats(this);   });
    helpMenu->addAction(tr("Klávesové zkratky"),     this, [this] { HelpDialog::showShortcuts(this); });
    helpMenu->addSeparator();
    helpMenu->addAction(tr("Co je nového"),          this, [this] { HelpDialog::showWhatsNew(this);  });
    helpMenu->addSeparator();
    helpMenu->addAction(tr("Zobrazit složku s logy"), this, [] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(diag::defaultDirectory()));
    });
    helpMenu->addSeparator();
    helpMenu->addAction(tr("Zkontrolovat aktualizace…"), this, [this] {
        if (m_updateProgressDialog) {
            // Aktualizace se už stahuje.
            m_updateProgressDialog->show();
            m_updateProgressDialog->raise();
        } else if (m_updateChecker != nullptr) {
            m_statusLabel->setText(tr("Kontroluji aktualizace…"));
            m_updateChecker->checkForUpdates(/*silent=*/false);
        }
    });
}

#ifdef Q_OS_MACOS
void MainWindow::showDefaultAppsDialog()
{
    using Group = DefaultAppsDialog::Group;
    // Jen typy, které aplikace právě zpracovává — ostatní by po poklepání neotevřela.
    QList<Group> groups;
    if (m_settingsManager->enableImages()) {
        groups.append(Group{tr("Obrázky"), {
            {tr("JPEG"), {"jpg", "jpeg"}}, {tr("PNG"), {"png"}}, {tr("HEIC"), {"heic", "heif"}},
            {tr("GIF"), {"gif"}}, {tr("WebP"), {"webp"}}, {tr("TIFF"), {"tif", "tiff"}},
            {tr("BMP"), {"bmp"}}, {tr("SVG"), {"svg"}}}});
    }
    if (m_settingsManager->enableVideos()) {
        groups.append(Group{tr("Videa"), {
            {tr("MP4"), {"mp4", "m4v"}}, {tr("MOV"), {"mov"}}, {tr("MKV"), {"mkv"}},
            {tr("AVI"), {"avi"}}, {tr("WebM"), {"webm"}}, {tr("WMV"), {"wmv"}},
            {tr("MPEG"), {"mpg", "mpeg"}}}});
    }
    if (m_settingsManager->enablePdfProcessing()) {
        groups.append(Group{tr("Dokumenty"), {{tr("PDF"), {"pdf"}}}});
    }
    const bool allShown = groups.size() == 3;
    DefaultAppsDialog dialog(systemDefaultApps(), groups,
        allShown ? QString()
                 : tr("Další typy se tu objeví, až v nabídce Nastavení zapnete jejich zpracování."),
        this);
    dialog.exec();
}
#endif

// ── Cache náhledů ─────────────────────────────────────────────────────────────

void MainWindow::setupThumbnailCacheMenu(QMenu *settingsMenu)
{
    QMenu *cacheMenu = settingsMenu->addMenu(tr("Cache náhledů"));

    // Zobrazit velikost cache
    QAction *cacheSizeAction = cacheMenu->addAction(tr("Aktuální velikost cache: …"));
    cacheSizeAction->setEnabled(false);
    connect(cacheMenu, &QMenu::aboutToShow, this, [this, cacheSizeAction] {
        const QString cacheDir = m_settingsManager->effectiveThumbnailCacheDir();
        cacheSizeAction->setText(tr("Aktuální velikost cache: …"));
        ThumbnailCacheManager::usageAsync(cacheDir).then(this, [this, cacheSizeAction, cacheDir](CacheUsage usage) {
            // Mezitím přepnutý profil má jinou cache.
            if (cacheDir == m_settingsManager->effectiveThumbnailCacheDir()) {
                cacheSizeAction->setText(tr("Aktuální velikost cache: %1 MB")
                    .arg(QString::number(usage.bytes / (1024.0 * 1024.0), 'f', 1)));
            }
        });
    });

    cacheMenu->addSeparator();

    QAction *cacheEnabledAction = cacheMenu->addAction(tr("Používat diskovou cache"));
    cacheEnabledAction->setObjectName(QStringLiteral("diskCache"));   // viz switchProfile()
    cacheEnabledAction->setCheckable(true);
    cacheEnabledAction->setChecked(m_settingsManager->thumbnailCacheEnabled());
    connect(cacheEnabledAction, &QAction::toggled, this, [this](bool checked) {
        m_settingsManager->setThumbnailCacheEnabled(checked);
        m_thumbnailPanel->setDiskCache(checked,
                                       m_settingsManager->effectiveThumbnailCacheDir());
        if (m_videoThumbnailWorker) {
            m_videoThumbnailWorker->setDiskCache(
                checked, m_settingsManager->effectiveThumbnailCacheDir());
        }
    });

    cacheMenu->addAction(tr("Vybrat složku pro cache…"), this, [this] {
        const QString folder = QFileDialog::getExistingDirectory(
            this, tr("Vybrat složku pro cache náhledů"),
            m_settingsManager->thumbnailCacheRoot());
        if (folder.isEmpty()) {
            return;
        }
        m_settingsManager->setThumbnailCacheRoot(folder);
        m_thumbnailPanel->setDiskCache(m_settingsManager->thumbnailCacheEnabled(),
                                       m_settingsManager->effectiveThumbnailCacheDir());
        if (m_videoThumbnailWorker) {
            m_videoThumbnailWorker->setDiskCache(
                m_settingsManager->thumbnailCacheEnabled(),
                m_settingsManager->effectiveThumbnailCacheDir());
        }
        m_statusLabel->setText(tr("Cache náhledů: %1")
                                   .arg(m_settingsManager->effectiveThumbnailCacheDir()));
    });

    QAction *clearAction = cacheMenu->addAction(tr("Vymazat cache…"));
    connect(clearAction, &QAction::triggered, this, [this, clearAction] {
        clearThumbnailCache(clearAction);
    });
}

// Počítání i mazání běží na pozadí; po zavření okna se pokračování zahodí
// (kontext this). Akce je po tu dobu vypnutá, ať se mazání nespustí dvakrát.
void MainWindow::clearThumbnailCache(QAction *clearAction)
{
    const QString cacheDir = m_settingsManager->effectiveThumbnailCacheDir();
    clearAction->setEnabled(false);
    m_statusLabel->setText(tr("Zjišťuji velikost cache náhledů…"));
    ThumbnailCacheManager::usageAsync(cacheDir).then(this, [this, clearAction, cacheDir](CacheUsage usage) {
        clearAction->setEnabled(true);
        // Zavírání, hromadná operace nebo jiný profil: dotaz už nedává smysl.
        if (m_shuttingDown || m_batchRunning
            || cacheDir != m_settingsManager->effectiveThumbnailCacheDir()) {
            return;
        }
        if (usage.files == 0) {
            m_statusLabel->setText(tr("Cache je prázdná, není co mazat."));
            QMessageBox::information(this, QString(), tr("Cache je prázdná, není co mazat."));
            return;
        }
        const int result = QMessageBox::question(
            this,
            tr("Vymazat cache náhledů"),
            tr("Smazat %1 (%2 MB) ze složky\n%3?")
                .arg(fileCountText(usage.files))
                .arg(QString::number(usage.bytes / (1024.0 * 1024.0), 'f', 1))
                .arg(cacheDir),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (result != QMessageBox::Yes) {
            m_statusLabel->setText(tr("Cache náhledů zůstala."));
            return;
        }
        clearAction->setEnabled(false);
        m_statusLabel->setText(tr("Mažu cache náhledů…"));
        ThumbnailCacheManager::clearAsync(cacheDir).then(this, [this, clearAction](bool ok) {
            clearAction->setEnabled(true);
            m_statusLabel->setText(ok ? tr("Cache náhledů byla vymazána.")
                                      : tr("Cache se nepodařilo úplně vymazat."));
        });
    });
}

// ── Aktualizace ───────────────────────────────────────────────────────────────

void MainWindow::setupUpdateChecker()
{
    m_updateChecker = new UpdateChecker(this);

    connect(m_updateChecker, &UpdateChecker::updateAvailable,
            this, &MainWindow::onUpdateAvailable);

    connect(m_updateChecker, &UpdateChecker::upToDate, this, [this](bool silent) {
        m_settingsManager->setLastUpdateCheck(QDateTime::currentDateTime());
        if (!silent) {
            QMessageBox::information(
                this, tr("Aktualizace"),
                tr("Máte nejnovější verzi (%1).")
                    .arg(QCoreApplication::applicationVersion()));
            m_statusLabel->setText(tr("Aplikace je aktuální."));
        }
    });

    connect(m_updateChecker, &UpdateChecker::checkFailed,
            this, [this](const QString &error, bool silent) {
        if (!silent) {
            QMessageBox::warning(this, tr("Aktualizace"),
                                 tr("Kontrola aktualizací selhala:\n%1").arg(error));
            m_statusLabel->setText(tr("Kontrola aktualizací selhala."));
        }
    });

    connect(m_updateChecker, &UpdateChecker::installFailed,
            this, [this](const QString &error) {
        QMessageBox::warning(this, tr("Aktualizace"), error);
    });

    connect(m_updateChecker, &UpdateChecker::installerReady, this, &MainWindow::onInstallerReady);

    connect(m_updateChecker, &UpdateChecker::installerStarted, this, [this] {
        // Instalátor běží — ukončit aplikaci, aby mohl přepsat soubory.
        close();
    });
}

void MainWindow::onInstallerReady()
{
    if (m_batchRunning) {
        // Instalátor aplikaci zavírá, uprostřed operace se soubory to nejde.
        QTimer::singleShot(200, this, &MainWindow::onInstallerReady);
        return;
    }
    // Na neuložené úpravy se ptát dřív, než instalátor začne aplikaci zavírat.
    if (confirmDiscardEdits()) {
        m_updateChecker->launchInstaller();
    } else {
        if (m_updateProgressDialog) {
            m_updateProgressDialog->close();
        }
        m_statusLabel->setText(tr("Aktualizace odložena. Spustíte ji znovu z nabídky Nápověda."));
    }
}

void MainWindow::scheduleStartupUpdateCheck()
{
    // Automatická kontrola po startu (výchozí odklad 1 minuta), ale jen když
    // od poslední uplynul interval — GitHub se tedy neptá při každém spuštění.
    // Najde-li novou verzi, zobrazí se dialog s nabídkou aktualizace;
    // „nalezeno nic" ani chyba sítě uživatele neruší (viz setupUpdateChecker).
    const QDateTime last = m_settingsManager->lastUpdateCheck();
    const int intervalDays = m_settingsManager->updateCheckIntervalDays();
    if (last.isValid() && last.daysTo(QDateTime::currentDateTime()) < intervalDays) {
        return;
    }
    const int delayMs = m_settingsManager->updateCheckDelayMinutes() * 60'000;
    QTimer::singleShot(delayMs, this, [this] {
        if (m_updateChecker != nullptr && !m_updateChecker->isBusy()) {
            m_updateChecker->checkForUpdates(/*silent=*/true);
        }
    });
}

void MainWindow::onUpdateAvailable(const QString &version, const QString &notes,
                                   const QUrl &releasePageUrl,
                                   const QUrl &installerUrl,
                                   const QUrl &checksumsUrl,
                                   const QString &installerName, bool silent)
{
    m_settingsManager->setLastUpdateCheck(QDateTime::currentDateTime());

    // Verzi označenou „přeskočit" automatická kontrola nepřipomíná; ruční
    // (Nápověda → Zkontrolovat aktualizace…) ji ukáže vždy.
    if (silent && version == m_settingsManager->skippedUpdateVersion()) {
        return;
    }

    // Automatická kontrola po startu zobrazuje STEJNÝ dialog jako ruční —
    // dřív jen napsala hlášku do status baru, kterou první navigace mezi
    // soubory přepsala, takže se o nové verzi uživatel prakticky nedozvěděl.
    QMessageBox box(this);
    box.setWindowTitle(tr("Dostupná aktualizace"));
    box.setIcon(QMessageBox::Information);
    box.setTextFormat(Qt::PlainText);   // číslo verze přichází ze sítě
    box.setText(tr("Je dostupná verze %1 (máte %2).")
                    .arg(version, QCoreApplication::applicationVersion()));
    if (!notes.trimmed().isEmpty()) {
        box.setDetailedText(notes);
    }

#ifdef Q_OS_WIN
    const bool canAutoInstall = installerUrl.isValid() && checksumsUrl.isValid();
#else
    const bool canAutoInstall = false;
#endif

    QPushButton *installBtn = nullptr;
    QPushButton *openPageBtn = nullptr;
    if (canAutoInstall) {
        installBtn = box.addButton(tr("Stáhnout a nainstalovat"),
                                   QMessageBox::AcceptRole);
    } else {
        openPageBtn = box.addButton(tr("Otevřít stránku s vydáním"),
                                    QMessageBox::AcceptRole);
    }
    QPushButton *skipBtn  = box.addButton(tr("Přeskočit tuto verzi"),
                                          QMessageBox::DestructiveRole);
    QPushButton *laterBtn = box.addButton(tr("Později"), QMessageBox::RejectRole);
    box.setDefaultButton(laterBtn);
    box.exec();

    if (box.clickedButton() == skipBtn) {
        m_settingsManager->setSkippedUpdateVersion(version);
        return;
    }
    if (openPageBtn != nullptr && box.clickedButton() == openPageBtn) {
        QDesktopServices::openUrl(releasePageUrl);
        return;
    }
    if (installBtn == nullptr || box.clickedButton() != installBtn) {
        return;
    }

    // Stažení s progress dialogem. Dialog nezavírá stahování při Cancel —
    // pouze se skryje (zrušení běžícího QNetworkReply řeší destrukce checkeru).
    // Už běžící stahování: jen ukázat jeho dialog. Dřív vznikl při každém pokusu
    // nový dialog (nikdy se nemazal), staré dostávaly signály dál a druhý pokus
    // se tiše vzdal, takže dialog visel bez průběhu.
    if (m_updateProgressDialog) {
        m_updateProgressDialog->show();
        m_updateProgressDialog->raise();
        return;
    }
    auto *progress = new QProgressDialog(
        tr("Stahuji aktualizaci…"), tr("Skrýt"), 0, 100, this);
    progress->setAttribute(Qt::WA_DeleteOnClose);
    m_updateProgressDialog = progress;
    progress->setWindowModality(Qt::WindowModal);
    progress->setMinimumDuration(0);
    progress->setAutoClose(true);

    connect(m_updateChecker, &UpdateChecker::downloadProgress, progress,
            [progress](qint64 received, qint64 total) {
                // setValue() by skrytý dialog zase otevřelo.
                if (total > 0 && progress->isVisible()) {
                    progress->setMaximum(100);
                    progress->setValue(
                        static_cast<int>(received * 100 / total));
                }
            });
    connect(m_updateChecker, &UpdateChecker::installFailed,
            progress, &QProgressDialog::close);
    connect(m_updateChecker, &UpdateChecker::installerStarted,
            progress, &QProgressDialog::close);

    progress->show();
    m_updateChecker->downloadAndInstall(installerUrl, checksumsUrl, installerName);
}

} // namespace pictureviewer
