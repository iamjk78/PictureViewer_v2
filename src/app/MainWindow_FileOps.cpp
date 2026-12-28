// MainWindow_FileOps.cpp — file/folder operations, image loading, saving, deleting
// QPushButton must be included BEFORE MainWindow.hpp to resolve the
// elaborated-type-specifier "class QPushButton*" in the MainWindow class body.
#include <QPushButton>
#include "core/DisplayName.hpp"
#include "app/MainWindow.hpp"

#include "app/BatchProgress.hpp"
#include "app/CategoryManager.hpp"
#include "app/FileRetry.hpp"
#include "app/FolderDeleteDialog.hpp"
#include "app/ImageLoader.hpp"
#include "app/ImageView.hpp"
#include "app/DocumentView.hpp"
#include "app/MetadataPanel.hpp"
#include "app/OfficeConverter.hpp"
#include "core/PdfHandler.hpp"
#include "app/ResizeDialog.hpp"
#include "app/SettingsManager.hpp"
#include "app/ThumbnailCacheManager.hpp"
#include "app/ThumbnailPanel.hpp"
#include "app/VideoPlayer.hpp"
#include "core/CompanionFinder.hpp"
#include "core/CzechPlural.hpp"
#include "core/DiagLog.hpp"
#include "core/FileNaming.hpp"
#include "core/FolderNavigator.hpp"
#include "core/ImageResize.hpp"
#include "core/ImageSaveFormat.hpp"
#include "core/ImageMetadataReader.hpp"
#include "core/CloudFile.hpp"
#include "app/CloudDownloader.hpp"
#include "core/ImageFormats.hpp"
#include "workers/FolderScanWorker.hpp"
#include "workers/VideoThumbnailWorker.hpp"

#include <QApplication>
#include <QGuiApplication>
#include <QAbstractButton>
#include <QBuffer>
#include <QDateTime>
#include <QDebug>
#include <QDialog>
#include <QDir>
#include <QImageReader>
#include <QStorageInfo>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEventLoop>
#include <QFile>
#include <QFutureWatcher>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QThreadPool>
#include <QTimer>
#include <QToolBar>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <optional>
#include <utility>
#include <QtConcurrent>

namespace {
// Rekurzivně zjistí, jestli složka obsahuje ALESPOŇ JEDEN soubor kdekoli ve
// svém podstromu (prázdné podsložky samy o sobě "prázdnost" neruší).
bool isSystemClutter(const QString &name)
{
    return name == QLatin1String(".DS_Store")
           || name.compare(QLatin1String("Thumbs.db"), Qt::CaseInsensitive) == 0
           || name.compare(QLatin1String("desktop.ini"), Qt::CaseInsensitive) == 0;
}

bool folderHasAnyFileRecursive(const QDir &dir)
{
    const QFileInfoList entries = dir.entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    for (const QFileInfo &entry : entries) {
        // Systémové smetí složku „nezaplňuje“, ostatní skryté soubory (.env,
        // .git) ano. Odkaz se počítá jako soubor, neprochází se.
        if (isSystemClutter(entry.fileName())) {
            continue;
        }
        if (entry.isDir() && !entry.isSymLink()) {
            if (folderHasAnyFileRecursive(QDir(entry.absoluteFilePath()))) {
                return true;
            }
        } else {
            return true;
        }
    }
    return false;
}
// Test hooks pro obnovu poslední složky (viz MainWindow::setRestoreHooksForTesting).
int g_restoreTimeoutOverrideMs = 0;
std::function<void(const QString &)> g_restoreProbeOverride;

// Sonda: provede na POZADÍ stejné čtení adresářů, které by pro navigační
// toolbar jinak proběhlo synchronně na hlavním vlákně. Výsledek se zahodí —
// jde jen o to zjistit, jestli úložiště odpovídá dost rychle.
void defaultRestoreProbe(const QString &folder)
{
    pictureviewer::FolderNavigator::siblings(folder);
}

bool hasTransparentPixels(const QImage &image)
{
    if (!image.hasAlphaChannel()) {
        return false;
    }
    for (int y = 0; y < image.height(); ++y) {
        // Po řádcích, ať se velký obrázek nepřevádí v paměti celý.
        const QImage row = image.copy(0, y, image.width(), 1).convertToFormat(QImage::Format_ARGB32);
        const auto *pixels = reinterpret_cast<const QRgb *>(row.constScanLine(0));
        if (std::any_of(pixels, pixels + row.width(), [](QRgb p) { return qAlpha(p) < 255; })) {
            return true;
        }
    }
    return false;
}

// Přípona nabídnutá v „Uložit jako“: formát originálu, pokud ho jde zapsat a
// obrázek o nic nepřijde; jinak PNG (průhlednost) nebo JPEG.
QString proposedSaveSuffix(const QString &originalPath, const QImage &image)
{
    const QByteArray format = pictureviewer::writableFormatForPath(originalPath);
    const bool storesAlpha = format == "png" || format == "webp" || format == "tif" || format == "tiff";
    if (!storesAlpha && hasTransparentPixels(image)) {
        return QStringLiteral("png");
    }
    return format.isEmpty() ? QStringLiteral("jpg") : QFileInfo(originalPath).suffix();
}

// Změna jen velikosti písmen jde oklikou přes dočasný název (viz renameFile);
// jinde se čeká jen na soubor, který někdo drží — zámek ani oprávnění čekáním nezmizí.
bool renameFileWhenFree(const QString &from, const QString &to)
{
    using namespace pictureviewer;
    if (QFileInfo(from) == QFileInfo(to)) {
        return tryWithRetry([&] { return filenaming::renameFile(from, to); });
    }
    return renameWhenFree(from, to) == filenaming::RenameResult::Ok;
}

// Index souboru v seznamu. Cesta se nemusí shodovat znak po znaku (symlink, jiná
// normalizace unicode v názvu) — pak se od položky from hledá podle jména.
int findFile(const QStringList &paths, const QString &path, int from = 0)
{
    const auto exact = paths.indexOf(path);
    if (exact >= 0 || path.isEmpty()) {
        return static_cast<int>(exact);
    }
    const QString name = QFileInfo(path).fileName();
    for (int i = from; i < paths.size(); ++i) {
        if (QFileInfo(paths.at(i)).fileName() == name) {
            return i;
        }
    }
    return -1;
}

// Prázdné = nechat název originálu; ve stejném formátu by s ním kolidoval.
QString proposedSaveBaseName(const QString &originalPath, const QString &suffix)
{
    const QFileInfo original(originalPath);
    if (original.suffix().compare(suffix, Qt::CaseInsensitive) != 0) {
        return {};
    }
    QString name;
    for (int n = 2; n < 1000; ++n) {
        name = QStringLiteral("%1 (%2)").arg(original.completeBaseName()).arg(n);
        if (!QFile::exists(original.absolutePath() + QLatin1Char('/') + name + QLatin1Char('.') + suffix)) {
            break;
        }
    }
    return name;
}
} // namespace

namespace pictureviewer {

void MainWindow::setRestoreHooksForTesting(int timeoutMs,
                                           std::function<void(const QString &)> probe)
{
    g_restoreTimeoutOverrideMs = timeoutMs;
    g_restoreProbeOverride = std::move(probe);
}

void MainWindow::openFolderDialog()
{
    const QString folder = QFileDialog::getExistingDirectory(this, tr("Otevřít složku"));
    if (!folder.isEmpty() && confirmDiscardEdits()) {
        m_requestedFile.clear();
        loadFolder(folder);
    }
}

void MainWindow::openFileDialog()
{
    const QString path = QFileDialog::getOpenFileName(
        this,
        tr("Otevřít soubor"),
        QString(),
        tr("Podporované soubory (*.jpg *.jpeg *.png *.gif *.bmp *.webp *.tiff *.tif *.heic *.heif"
           " *.svg *.doc *.docx *.xls *.xlsx *.ppt *.pptx *.htm *.html *.txt *.csv *.json *.md"
           " *.eml *.msg"
           " *.pdf *.mp4 *.mkv *.avi *.mov *.ts *.mpg *.webm *.wmv *.m4v);;"
           "Obrázky (*.jpg *.jpeg *.png *.gif *.bmp *.webp *.tiff *.tif *.heic *.heif *.svg);;"
           "Videa (*.mp4 *.mkv *.avi *.mov *.ts *.mpg *.webm *.wmv *.m4v);;"
           "PDF (*.pdf);;"
           "Všechny soubory (*)")
    );
    if (!path.isEmpty() && confirmDiscardEdits()) {
        m_requestedFile = path;
        loadFolder(QFileInfo(path).absolutePath());
    }
}

void MainWindow::openFile(const QString &filePath)
{
    // Ptát se dřív, než se sáhne na m_requestedFile — může ho potřebovat běžící sken.
    if (filePath.isEmpty() || m_batchRunning || !confirmDiscardEdits()) {
        return;
    }

    QString cleanPath = filePath;
    if (cleanPath.startsWith("file://")) {
        cleanPath = QUrl(cleanPath).toLocalFile();
    }

    const QString canonical = QFileInfo(cleanPath).canonicalFilePath();
    m_requestedFile = canonical.isEmpty() ? cleanPath : canonical;
    loadFolder(QFileInfo(m_requestedFile).absolutePath());
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (!event->mimeData()->hasUrls()) {
        return;
    }
    for (const QUrl &url : event->mimeData()->urls()) {
        if (!url.isLocalFile()) {
            continue;
        }
        const QFileInfo info(url.toLocalFile());
        const QString suf = "." + info.suffix();
        if (info.isDir() || isSupportedFileExtension(suf) || isVideoFile(suf)) {
            event->acceptProposedAction();
            return;
        }
    }
}

void MainWindow::dropEvent(QDropEvent *event)
{
    if (!event->mimeData()->hasUrls()) {
        return;
    }
    for (const QUrl &url : event->mimeData()->urls()) {
        if (!url.isLocalFile()) {
            continue;
        }
        const QString localPath = url.toLocalFile();
        const QFileInfo info(localPath);
        if (info.isDir()) {
            if (confirmDiscardEdits()) {
                m_requestedFile.clear();
                loadFolder(localPath);
            }
            event->acceptProposedAction();
            return;
        }
        const QString suf2 = "." + info.suffix();
        if (isSupportedFileExtension(suf2) || isVideoFile(suf2)) {
            openFile(localPath);
            event->acceptProposedAction();
            return;
        }
    }
}

void MainWindow::hideScanProgress()
{
    if (m_scanProgressWidget != nullptr) {
        m_scanProgressWidget->hide();
    }
}

void MainWindow::onWarmupProgress(const ThumbnailPanel::WarmupProgress &progress)
{
    if (!progress.visible) {
        m_warmupWidget->hide();
        return;
    }
    const QLocale locale;
    QStringList parts;
    int done = 0;
    int total = 0;
    if (progress.imagesActive) {
        parts << tr("obrázky %1 / %2").arg(locale.toString(progress.imagesDone),
                                          locale.toString(progress.imagesTotal));
        done += progress.imagesDone;
        total += progress.imagesTotal;
    }
    if (progress.videosActive) {
        parts << tr("videa %1 / %2").arg(locale.toString(progress.videosDone),
                                        locale.toString(progress.videosTotal));
        done += progress.videosDone;
        total += progress.videosTotal;
    }
    QString text = tr("Cache náhledů: %1").arg(parts.join(QStringLiteral(" · ")));
    if (progress.paused) {
        text += tr(" (pozastaveno)");
    }
    m_warmupLabel->setText(text);
    m_warmupBar->setValue(total > 0 ? static_cast<int>(1000LL * done / total) : 0);
    m_warmupWidget->show();
}

void MainWindow::setScanRunning(bool running)
{
    m_scanRunning = running;
    m_thumbnailPanel->setScanRunning(running);
    if (m_imageLoader != nullptr) {
        m_imageLoader->setPrefetchPaused(running);
    }
}

void MainWindow::onScanProgress(int generation, const QStringList &newPaths)
{
    diag::ScopedTimer timer(QStringLiteral("onScanProgress: dávka %1 souborů (UI)").arg(newPaths.size()), 50);
    if (m_shuttingDown || generation != m_scanGeneration || newPaths.isEmpty()) {
        return;
    }

    // První dávka obnovené poslední složky = složka se otevírá, aplikace je
    // použitelná — limit na obnovu už není potřeba.
    if (generation == m_restoreScanGeneration) {
        m_restoreWatchdog->stop();
        m_restoreScanGeneration = -1;
    }

    m_scanStreamedCount += static_cast<int>(newPaths.size());
    m_scanProgressLabel->setText(
        tr("⏳ Načítám složku… %1").arg(fileCountText(m_scanStreamedCount)));

    // S aktivním filtrem štítků se seznam ukáže až na konci (filtr se dělá
    // nad kompletním výsledkem) — tady se jen počítá průběh.
    if (!m_categoryFilterIds.isEmpty()) {
        return;
    }

    // Upravený soubor z předchozího seznamu: ptát se uprostřed načítání nejde,
    // nová složka se proto ukáže až na konci (viz onScanComplete).
    const bool firstBatch = !m_scanStreamed;
    if (firstBatch && m_imageModified && !isCapture() && m_currentIndex >= 0) {
        m_heldScanPaths += newPaths;
        return;
    }
    const QStringList batch = std::exchange(m_heldScanPaths, {}) + newPaths;
    m_scanStreamed = true;

    if (firstBatch) {
        // Dávka nahradí případný seznam předchozí složky.
        m_imagePaths = batch;
        m_unfilteredImagePaths = batch;
        m_currentIndex = -1;
        m_thumbnailPanel->loadImages(m_imagePaths);
    } else {
        m_imagePaths += batch;
        m_unfilteredImagePaths += batch;
        m_thumbnailPanel->appendImages(batch);
    }

    if (m_requestedFile.isEmpty()) {
        // Nic zvenku nezadáno — ukázat první nalezený soubor.
        if (firstBatch) {
            showScannedImage(0, QString());
            // Dávky jdou v pořadí úložiště, ne podle jména — tenhle soubor je jen
            // náhodný "první nalezený". Po seřazení na něm zůstat NEMÁ smysl,
            // pokud ho uživatel mezitím nevybral (viz onScanComplete).
            m_scanAutoShownPath = m_currentIndex >= 0 && m_currentIndex < m_imagePaths.size()
                ? m_imagePaths.at(m_currentIndex) : QString();
            return;
        }
    } else if (!m_scanRequestedLocated) {
        // Požadovaný soubor se zobrazuje už přes displayPathEarly(); jakmile ho
        // dávka přinese, napojit ho na seznam (aktuální index, akce jako
        // mazání či přejmenování), ať s ním jde pracovat před koncem načítání.
        const int idx = findFile(m_imagePaths, m_requestedFile,
                                 static_cast<int>(m_imagePaths.size() - batch.size()));
        if (idx >= 0) {
            m_scanRequestedLocated = true;
            if (m_reloadedPath == m_requestedFile) {
                m_reloadedPath = m_imagePaths.at(idx);   // může být zapsaná jinak
            }
            showScannedImage(idx, m_reloadedPath);
            return;
        }
    }
    applyActionStates();
}

void MainWindow::cancelScan()
{
    if (m_folderScanWorker == nullptr) {
        return;
    }
    // Úpravy souboru z rušené složky by zmizely s ní (F5 se vrací k témuž souboru).
    if (!m_scanStreamed && m_imageModified && !isCapture() && m_currentIndex < 0
        && m_imagePaths.value(m_indexBeforeScan) != m_reloadedPath) {
        const int generation = m_scanGeneration;
        if (!askDiscardEdits() || generation != m_scanGeneration || m_folderScanWorker == nullptr) {
            return;
        }
        m_imageModified = false;
    }
    // Zvýšená generace zajistí, že pozdě doručený výsledek se zahodí; worker
    // sám přestane číst při dalším souboru.
    ++m_scanGeneration;
    m_folderScanWorker->cancel();
    disconnect(m_folderScanWorker, nullptr, this, nullptr);
    m_folderScanWorker = nullptr;

    if (!m_scanStreamed) {
        abandonScan(tr("Načítání složky zrušeno."));
    } else {
        const int count = m_scanStreamedCount;
        endPartialScan();
        m_statusLabel->setText(
            tr("Načítání zrušeno – seznam obsahuje %1 (není úplný ani seřazený, F5 načte složku znovu).")
                .arg(fileCountText(count)));
    }
}

void MainWindow::resetScan()
{
    m_restoreScanGeneration = -1;
    m_restoreWatchdog->stop();
    hideScanProgress();
    setScanRunning(false);
    m_requestedFile.clear();
    m_heldScanPaths.clear();
    m_scanStreamed = false;
    m_scanStreamedCount = 0;
}

void MainWindow::endPartialScan()
{
    resetScan();
    m_listIncomplete = true;
}

void MainWindow::abandonScan(const QString &status)
{
    // S filtrem štítků nebo neuloženými úpravami se průběžně jen počítá,
    // zobrazená je pořád původní složka.
    resetScan();
    m_currentFolder = m_folderBeforeScan;
    refreshFolderNavData();
    // Po displayPathEarly je v okně soubor z opuštěné složky — vrátit ten původní.
    const int index = m_currentIndex >= 0 ? m_currentIndex : m_indexBeforeScan;
    const QString path = m_imagePaths.value(index);
    const QString editedPath = m_currentIndex >= 0 ? path : m_reloadedPath;
    if (!path.isEmpty() && (!m_imageModified || isCapture() || path == editedPath)) {
        showScannedImage(index, editedPath);
    }
    m_statusLabel->setText(status);
}

void MainWindow::onScanComplete(int generation, const QStringList &scannedPaths)
{
    diag::ScopedTimer timer(QStringLiteral("onScanComplete: %1 souborů (UI)").arg(scannedPaths.size()), 50);
    if (m_shuttingDown || generation != m_scanGeneration) {
        return;
    }

    // Hromadnou operaci nebo přejmenování lze udělat i za běhu skenu (aplikace se
    // jen zeptá). Výpis ze skenu je ale starší než ony — smazané / přesunuté
    // soubory by se v seznamu znovu objevily a přejmenované by měly starý název.
    QStringList paths = scannedPaths;
    if (!m_removedDuringScan.isEmpty() || !m_renamedDuringScan.isEmpty()) {
        QStringList adjusted;
        adjusted.reserve(paths.size());
        QSet<QString> added;
        for (const QString &p : std::as_const(paths)) {
            const QString current = m_renamedDuringScan.value(p, p);
            if (!m_removedDuringScan.contains(current) && !added.contains(current)) {
                added.insert(current);
                adjusted.append(current);
            }
        }
        paths = adjusted;
        const auto requestedRenamed = m_renamedDuringScan.constFind(m_requestedFile);
        if (requestedRenamed != m_renamedDuringScan.cend()) {
            m_requestedFile = requestedRenamed.value();
        }
    }

    // Zobrazí se jen soubory skenované složky s vybranými štítky, v jejím pořadí —
    // databáze štítků zná i cizí a už neexistující.
    QStringList listed = paths;
    if (!m_categoryFilterIds.isEmpty()) {
        const QStringList tagged = m_categoryManager->imagePathsWithAllCategories(m_categoryFilterIds);
        const QSet<QString> taggedSet(tagged.begin(), tagged.end());
        listed.removeIf([&taggedSet](const QString &p) { return !taggedSet.contains(p); });
    }

    if (m_imageModified && scanWouldDropEdits(listed)) {
        if (m_batchRunning || QApplication::activeModalWidget() != nullptr) {
            // Uživatel právě rozhoduje o něčem jiném (třeba ukládá).
            QTimer::singleShot(100, this, [this, generation, scannedPaths] {
                onScanComplete(generation, scannedPaths);
            });
            return;
        }
        m_restoreWatchdog->stop();
        const bool leave = confirmDiscardEdits();
        if (m_shuttingDown || generation != m_scanGeneration) {
            return;
        }
        if (!leave) {
            abandonScan(tr("Úpravy zůstaly, otevírání složky bylo zrušeno."));
            return;
        }
    }

    m_removedDuringScan.clear();
    m_renamedDuringScan.clear();
    m_heldScanPaths.clear();
    m_listIncomplete = false;
    hideScanProgress();
    setScanRunning(false);
    // Při postupném načítání se už nějaký soubor zobrazuje (a uživatel mohl
    // listovat) — po seřazení zůstat na něm, ne skočit na první.
    // Výjimka: zobrazený soubor vybrala sama aplikace jako "první nalezený" z
    // neseřazené dávky a uživatel od něj neodešel — tehdy se má po seřazení
    // ukázat skutečně první soubor podle jména, ne ten náhodný.
    // Bez postupného zobrazení je to soubor předchozího seznamu (změna filtru).
    const QString shownBeforeSort = m_imagePaths.value(m_currentIndex);
    const bool staysOnShown = m_scanStreamed
        ? shownBeforeSort != m_scanAutoShownPath || m_imageModified
        : (m_requestedFile.isEmpty() || m_imageModified) && listed.contains(shownBeforeSort);
    if (!shownBeforeSort.isEmpty() && staysOnShown) {
        m_requestedFile = shownBeforeSort;
    }
    // Seznam se sestaví znovu, výběr udělaný během načítání ale platí dál.
    const QStringList selection = m_scanStreamed ? m_thumbnailPanel->selectedPaths() : QStringList();
    m_scanAutoShownPath.clear();
    m_scanStreamed = false;
    m_scanRequestedLocated = false;
    m_scanStreamedCount = 0;

    // Sken obnovené poslední složky doběhl v limitu — watchdog už není třeba.
    if (generation == m_restoreScanGeneration) {
        m_restoreWatchdog->stop();
        m_restoreScanGeneration = -1;
    }

    if (paths.isEmpty()) {
        m_imagePaths.clear();
        m_unfilteredImagePaths.clear();
        m_currentIndex = -1;
        m_requestedFile.clear();
        // loadImages({}), ne clear(): clear() nezvýší generaci ani nezruší workery
        // předchozí složky a v panelu by zůstala zastaralá evidence.
        m_thumbnailPanel->loadImages({});
        if (m_videoThumbnailWorker) {
            m_videoThumbnailWorker->cancel();
        }
        showEmptyContent(tr("Ve složce nebyly nalezeny žádné podporované soubory."));
        return;
    }

    m_unfilteredImagePaths = paths;

    if (m_categoriesToolbar->isVisible()) {
        updateCategoryFilterButtons();
    }

    m_imagePaths = listed;

    {
        diag::ScopedTimer panelTimer(QStringLiteral("onScanComplete: thumbnailPanel->loadImages (UI)"), 50);
        m_thumbnailPanel->loadImages(m_imagePaths);
    }

    // Miniatury videí se negenerují pro všechna videa najednou — panel náhledů
    // si po načtení seznamu sám řekne o ta viditelná (videoThumbnailsWanted).
    // Tady jen zahodit případnou práci nad předchozím seznamem.
    if (m_videoThumbnailWorker) {
        m_videoThumbnailWorker->cancel();
    }

    // Index se hledá v m_imagePaths — v seznamu, který se opravdu zobrazuje.
    // S aktivním filtrem štítků je to jiný (užší) seznam než `paths` ze skenu;
    // index z `paths` by ukazoval na jiný soubor, než který se měl zobrazit.
    int index = 0;
    if (m_requestedFile.isEmpty() && m_imageModified) {
        m_requestedFile = m_reloadedPath;   // odmítnuté opuštění úprav ho mezitím smazalo
    }
    if (!m_requestedFile.isEmpty()) {
        const int requestedIndex = findFile(m_imagePaths, m_requestedFile);
        if (requestedIndex >= 0) {
            index = requestedIndex;
            if (m_reloadedPath == m_requestedFile) {
                m_reloadedPath = m_imagePaths.at(index);   // může být zapsaná jinak
            }
        }
        m_requestedFile.clear();
    }

    // Prázdný filtrovaný seznam: není co zobrazit (a showImage(0) by tiše skončil
    // a nechal m_currentIndex ze starého seznamu).
    if (m_imagePaths.isEmpty()) {
        m_currentIndex = -1;
        showEmptyContent(tr("Žádný soubor neodpovídá zvolenému filtru štítků."));
    } else {
        showScannedImage(index, shownBeforeSort.isEmpty() ? m_reloadedPath : shownBeforeSort, selection);
    }

    if (m_rememberLastFolderAction->isChecked()) {
        m_settingsManager->setLastFolder(QFileInfo(paths.first()).absolutePath());
    }
}

void MainWindow::onScanError(int generation, const QString &error)
{
    if (generation == m_scanGeneration) {
        if (generation == m_restoreScanGeneration) {
            m_restoreWatchdog->stop();
            m_restoreScanGeneration = -1;
        }
        const QString status = tr("Chyba při skenování: %1").arg(error);
        if (m_scanStreamed) {
            endPartialScan();
            m_statusLabel->setText(status);
        } else {
            abandonScan(status);
        }
    }
}

void MainWindow::onScanFinished(int generation)
{
    if (generation != m_scanGeneration || m_folderScanWorker == nullptr) {
        return;
    }

    m_folderScanWorker = nullptr;
}

void MainWindow::reloadCurrentFolder()
{
    if (m_currentFolder.isEmpty() || !confirmDiscardEdits()) {
        return;
    }
    if (m_currentIndex >= 0 && m_currentIndex < m_imagePaths.size()) {
        m_requestedFile = m_imagePaths.at(m_currentIndex);
    }
    loadFolder(m_currentFolder);
}

void MainWindow::loadFolder(const QString &requestedFolder)
{
    // Přetažená složka může končit lomítkem; cesty se dál porovnávají jako text.
    const QString folderPath = QDir::cleanPath(requestedFolder);
    if (m_shuttingDown || m_batchRunning) {
        return;
    }
    if (!confirmDiscardEdits()) {
        m_requestedFile.clear();
        return;
    }

    diag::markFolderStart(folderPath);
    // Rozběhnuté načítání, které ještě nic neukázalo, není kam se vracet —
    // v okně je pořád seznam ze složky před ním.
    const bool previousScanUnseen = m_scanRunning && !m_scanStreamed;
    if (!previousScanUnseen) {
        m_folderBeforeScan = m_currentFolder;
    }
    m_scanAutoShownPath.clear();
    m_removedDuringScan.clear();
    m_renamedDuringScan.clear();
    m_scanStreamed = false;
    m_scanRequestedLocated = false;
    m_scanStreamedCount = 0;
    m_heldScanPaths.clear();
    setScanRunning(true);
    m_scanProgressLabel->setText(tr("⏳ Načítám složku…"));
    m_scanProgressWidget->show();
    m_currentFolder = folderPath;
    ++m_scanGeneration;
    if (m_reloadFolderAction) m_reloadFolderAction->setEnabled(true);
    m_statusLabel->setText(tr("Načítám složku…"));

    // Navigace mezi složkami nezávisí na skenu obrázků (ImageCatalog) — je to
    // čistě informace o adresářové struktuře, proto se aktualizuje hned tady.
    {
        diag::ScopedTimer navTimer(QStringLiteral("loadFolder: refreshFolderNavData (UI)"), 50);
        refreshFolderNavData();
    }

    // Obnovení téhož souboru (F5, změna filtru) nechá obsah, jak je. Jinak
    // rozdělané načítání a video z předchozího místa skončí hned, ne až po skenu.
    const bool reloadingShown = m_currentIndex >= 0 && m_currentIndex < m_imagePaths.size()
                                && m_requestedFile == m_imagePaths.at(m_currentIndex);
    m_reloadedPath = m_requestedFile;
    m_lastPrefetchIndex = -1;
    if (!reloadingShown) {
        // Nedočtený obsah se nesmí vydávat za hotový: pod ním je jen miniatura
        // nebo zástupný obrázek, které by šly uložit přes originál.
        const bool incomplete = !m_pendingDisplayPath.isEmpty() || m_imageView->isLoadPending();
        if (stopVideoIfPlaying()) {
            scheduleVideoThumbnailResume();
        }
        cancelContentLoading();
        if (incomplete) {
            m_imageView->clearImage();
            setContentKind(contentstate::ContentKind::None);
        }
    }

    // Kam se vrátit, když se načítání přeruší nebo selže.
    if (m_currentIndex >= 0) {
        m_indexBeforeScan = m_currentIndex;
    }
    if (!m_requestedFile.isEmpty()) {
        if (!reloadingShown) {
            displayPathEarly(m_requestedFile);
        }
        // Zobrazuje se soubor z NOVÉ složky, ale m_imagePaths/m_currentIndex jsou
        // do první dávky ještě ze staré. Index zneplatnit, jinak by D / přesun /
        // přejmenování zasáhly soubor staré složky, který uživatel nevidí.
        m_currentIndex = -1;
        applyActionStates();
    }

    if (m_folderScanWorker != nullptr) {
        m_folderScanWorker->cancel();
        m_folderScanWorker = nullptr;
    }

    // Nový výpis = nové otisky (staré patřily jiné složce / stavu disku).
    m_fileStamps = QSharedPointer<FileStampIndex>::create();
    m_thumbnailPanel->setFileStamps(m_fileStamps);
    if (m_videoThumbnailWorker != nullptr) {
        m_videoThumbnailWorker->setFileStamps(m_fileStamps);
    }

    FolderScanOptions options;
    options.includePdf = m_settingsManager->enablePdfProcessing();
    options.documentExtensions = m_settingsManager->enabledDocumentExtensions();
    options.includeImages = m_settingsManager->enableImages();
    options.includeVideos = m_settingsManager->enableVideos();
    options.sortKey = static_cast<SortKey>(m_settingsManager->sortKey());
    options.ascending = m_settingsManager->sortAscending();
    auto *worker = new FolderScanWorker(std::move(options), folderPath, m_scanGeneration,
                                        m_fileStamps, nullptr);
    connect(worker, &FolderScanWorker::scanProgress, this, &MainWindow::onScanProgress);
    connect(worker, &FolderScanWorker::subfoldersFound, this, &MainWindow::onSubfoldersFound);
    connect(worker, &FolderScanWorker::scanComplete, this, &MainWindow::onScanComplete);
    connect(worker, &FolderScanWorker::scanError, this, &MainWindow::onScanError);
    connect(worker, &FolderScanWorker::finished, this, &MainWindow::onScanFinished);
    connect(worker, &FolderScanWorker::finished, worker, &FolderScanWorker::deleteLater);
    m_folderScanWorker = worker;
    QThreadPool::globalInstance()->start(worker);
}

void MainWindow::restoreLastFolder()
{
    diag::log(QStringLiteral("restoreLastFolder: start"));
    // Nový pokus zneplatní případný předchozí (přepnutí profilu za běhu).
    const int token = ++m_restoreToken;
    m_restoreProbePending = false;
    m_restoreScanGeneration = -1;
    m_restoreWatchdog->stop();

    if (!m_settingsManager->rememberLastFolder()) {
        diag::log(QStringLiteral("restoreLastFolder: vypnuto v nastavení"));
        return;
    }

    const QString lastFolder = m_settingsManager->lastFolder();
    if (lastFolder.isEmpty()) {
        diag::log(QStringLiteral("restoreLastFolder: žádná uložená složka"));
        return;
    }

    // Limit běží od teď a pokrývá sondu i sken složky dohromady.
    const int timeoutMs = g_restoreTimeoutOverrideMs > 0 ? g_restoreTimeoutOverrideMs
                                                         : kRestoreLastFolderTimeoutMs;
    m_restoreWatchdog->start(timeoutMs);

    // Bez viditelného navigačního toolbaru se na hlavním vlákně nic dalšího
    // nečte (sken běží na pozadí) — sonda není potřeba.
    if (m_folderNavToolbar == nullptr || m_folderNavToolbar->isHidden()) {
        startRestoreLoad(lastFolder);
        return;
    }

    // loadFolder() čte sousední složky pro navigační toolbar SYNCHRONNĚ na
    // hlavním vlákně — na pomalém úložišti to blokuje celou aplikaci (okno se
    // ani neukáže) a timer by ani neměl kdy vyprchat. Proto se totéž čtení
    // nejdřív vyzkouší na pozadí: doběhne-li v limitu, je následné čtení
    // v loadFolder() rychlé; jinak se obnova zruší, aniž by se hlavní vlákno
    // zablokovalo.
    m_restoreProbePending = true;
    m_statusLabel->setText(tr("Otevírám poslední složku…"));
    auto *watcher = new QFutureWatcher<void>(this);
    connect(watcher, &QFutureWatcher<void>::finished, this, [this, watcher, token, lastFolder] {
        watcher->deleteLater();
        if (m_shuttingDown || token != m_restoreToken) {
            return;   // limit mezitím vypršel, nebo běží novější pokus
        }
        m_restoreProbePending = false;
        if (!m_currentFolder.isEmpty()) {
            // Mezitím se otevřela jiná složka (např. soubor z Finderu) —
            // ta má přednost, obnova už není potřeba.
            m_restoreWatchdog->stop();
            return;
        }
        startRestoreLoad(lastFolder);
    });
    const auto probe = g_restoreProbeOverride ? g_restoreProbeOverride : defaultRestoreProbe;
    watcher->setFuture(QtConcurrent::run(probe, lastFolder));
}

void MainWindow::startRestoreLoad(const QString &folder)
{
    loadFolder(folder);
    // Od teď hlídá limit sken téhle složky — dokončí-li se včas
    // (onScanComplete/onScanError), watchdog se zastaví.
    m_restoreScanGeneration = m_scanGeneration;
}

void MainWindow::onRestoreTimeout()
{
    diag::log(QStringLiteral("restoreLastFolder: VYPRŠEL časový limit (sonda čeká: %1)")
                  .arg(m_restoreProbePending ? QStringLiteral("ano") : QStringLiteral("ne")));
    if (m_shuttingDown) {
        return;
    }

    if (m_restoreProbePending) {
        // Úložiště neodpovědělo v limitu. Sonda dál doběhne na pozadí, její
        // výsledek se kvůli změněnému tokenu zahodí.
        ++m_restoreToken;
        m_restoreProbePending = false;
    } else if (m_restoreScanGeneration >= 0 && m_restoreScanGeneration == m_scanGeneration) {
        // Sken poslední složky pořád běží — zrušit ho a vrátit se do stavu
        // "bez složky". Zvýšená generace zajistí, že pozdě doručený výsledek
        // skenu onScanComplete() zahodí.
        ++m_scanGeneration;
        if (m_folderScanWorker != nullptr) {
            m_folderScanWorker->cancel();
            disconnect(m_folderScanWorker, nullptr, this, nullptr);
            m_folderScanWorker = nullptr;
        }
        m_currentFolder.clear();
        m_requestedFile.clear();
        hideScanProgress();
        setScanRunning(false);
        if (m_reloadFolderAction) {
            m_reloadFolderAction->setEnabled(false);
        }
        refreshFolderNavData();
    } else {
        return;   // nic k přerušení — dokončeno, nebo mezitím otevřena jiná složka
    }

    m_restoreScanGeneration = -1;
    m_statusLabel->setText(
        tr("Otevření poslední složky trvalo déle než %1 s (pomalé úložiště) – "
           "aplikace se spustila bez složky. Otevřete ji ručně.")
            .arg((g_restoreTimeoutOverrideMs > 0 ? g_restoreTimeoutOverrideMs
                                                  : kRestoreLastFolderTimeoutMs) / 1000));
}

void MainWindow::navigateTo(int index)
{
    const QString path = m_imagePaths.value(index);
    if (path.isEmpty() || m_batchRunning) {   // slideshow by dávce měnila zobrazený soubor
        return;
    }
    if (m_imageModified && !isCapture() && index == m_currentIndex) {
        // Soubor už je zobrazený i s úpravami (klik na jeho náhled, jediný ve složce).
        if (m_galleryGridActive) {
            m_centralStack->setCurrentWidget(m_imageView);
        }
        return;
    }
    // Klik už v panelu přesunul výběr; šipky ne — tam se na výběr nesahá.
    const bool panelMoved = m_thumbnailPanel->currentRow() == index;
    if (!confirmDiscardEdits()) {
        if (panelMoved) {
            m_thumbnailPanel->setCurrentIndex(m_currentIndex);
        }
        return;
    }
    // Pod dotazem mohl doběhnout sken a pořadí změnit.
    showImage(static_cast<int>(m_imagePaths.indexOf(path)));
}

bool MainWindow::scanWouldDropEdits(const QStringList &listed) const
{
    if (isCapture()) {
        return listed.isEmpty();
    }
    return m_currentIndex >= 0 ? !listed.contains(m_imagePaths.value(m_currentIndex))
                               : findFile(listed, m_reloadedPath) < 0;
}

void MainWindow::showScannedImage(int index, const QString &editedPath, const QStringList &selection)
{
    const QStringList selected = selection.isEmpty() ? m_thumbnailPanel->selectedPaths() : selection;
    // Sken běží na pozadí, takže se na úpravy neptá — nechá je být. Snímek
    // obrazovky k žádnému souboru nepatří, zůstává vždy.
    if (m_imageModified && (isCapture() || m_imagePaths.at(index) == editedPath)) {
        m_currentIndex = index;
        m_thumbnailPanel->setCurrentIndex(index);
        applyActionStates();
    } else {
        showImage(index);
    }
    if (selected.size() > 1) {
        m_thumbnailPanel->setSelectedPaths(selected);   // udělal ho uživatel, sken ho nesmí zrušit
    }
}

void MainWindow::showImage(int index)
{
    diag::ScopedTimer timer(QStringLiteral("showImage(%1) (UI)").arg(index), 50);
    const QStringList imagePaths = m_imagePaths;
    if (index < 0 || index >= imagePaths.size()) {
        return;
    }

    const QString path = imagePaths.at(index);
    const QString suffix = "." + QFileInfo(path).suffix();
    // Od teď platí index: další úpravy patří tomuto souboru a dávka ze skenu už
    // nesmí přeskočit na ten původně vyžádaný.
    m_reloadedPath.clear();
    if (m_scanStreamed) {
        m_requestedFile.clear();
    }
    m_imageLoader->skipPending();
    // Nestažený soubor z cloudu se nesmí začít číst, ať je jakéhokoli typu.
    m_cloudDownloader->cancel();
    m_officeConverter->cancelPending();
    const bool cloudOnly = isCloudOnly(path);
    const bool isPdf   = !cloudOnly && isPdfFile(suffix);
    const bool isVideo = !cloudOnly && isVideoFile(suffix);
    const bool isGif   = !cloudOnly
                         && QFileInfo(path).suffix().compare("gif", Qt::CaseInsensitive) == 0;

    // Zrušit případné odložené spuštění videa z předchozí navigace — pokud
    // mezitím cílem přestalo být video, nesmí se přehrát se zpožděním.
    m_videoSwitchTimer->stop();
    // Totéž pro odložené zobrazení dokumentu — i při přechodu na video.
    m_documentView->clear();

    if (isVideo) {
        // Generátor náhledů musí umlknout DŘÍV, než začne hrát VideoPlayer —
        // viz suspendVideoThumbnails().
        suspendVideoThumbnails();
        m_pendingDisplayPath.clear();   // dobíhající dekódování nesmí pod video
        // ImageView pod videem by jinak ukazoval předchozí obrázek (po Esc se pak
        // vrátí, zatímco index míří na video, a "Kopírovat obrázek" zkopíruje ten starý).
        m_imageView->clearImage();
        m_currentIndex = index;
        m_thumbnailPanel->setCurrentIndex(index);
        // Auto-play videa NEZAKAZUJE procházení — šipky a tlačítka zůstávají funkční.
        m_centralStack->setCurrentWidget(m_videoPlayer);
        updateStatus(path);
        m_imageModified = false;
        setContentKind(contentstate::ContentKind::Video);
        // Debounce — viz komentář u m_videoSwitchTimer v MainWindow.hpp. Rychlé
        // prolétnutí šipkami přes více videí tak skutečně přehraje jen to, na
        // kterém se navigace ustálí.
        m_pendingVideoPath = path;
        m_videoSwitchTimer->start();
        return;
    }

    // Přechod z videa (auto-play) zpět na obrázek/PDF. Bezpodmínečně —
    // dřív to bylo podmíněné stavem tlačítka „předchozí", takže při zamčeném
    // procházení (video spuštěné klávesou G) zůstal v centrální ploše
    // zastavený přehrávač a nově načtený obrázek nebyl vidět.
    if (m_centralStack->currentWidget() == m_videoPlayer) {
        m_videoPlayer->stopQuietly();
        m_centralStack->setCurrentWidget(m_imageView);
    }
    // Žádné video už nehraje — náhledy se můžou dogenerovat, jakmile se
    // navigace ustálí (odloženo, aby rychlé střídání obrázek/video worker
    // zbytečně nerozjíždělo a zase nezahazovalo).
    scheduleVideoThumbnailResume();

    contentstate::ContentKind kind = contentstate::ContentKind::Image;

    if (cloudOnly) {
        m_pendingDisplayPath.clear();
        m_imageView->clearImage();
        kind = showCloudDownload(path);
    } else if (isViewableDocument(suffix)) {
        m_pendingDisplayPath.clear();
        // Pod dokumentem nesmí zůstat předchozí obrázek ("Kopírovat obrázek").
        m_imageView->clearImage();
        kind = showDocument(path);
    } else if (isPdf) {
        m_pendingDisplayPath.clear();
        // Nečitelné PDF zůstává aktuálním souborem (jako poškozený obrázek), jinak
        // by se přes něj nedalo listovat a pod chybou by visel předchozí obrázek.
        if (m_imageView->loadPdf(path)) {
            kind = contentstate::ContentKind::Pdf;
        } else {
            m_imageView->clearImage();
            kind = contentstate::ContentKind::None;
        }
    } else if (isGif && QFileInfo(path).size() <= ImageView::kImmediateGifBytes
               && m_imageView->loadAnimation(path)) {
        // Jen skutečně běžící animace je AnimatedGif — statický GIF jde níž jako
        // obyčejný obrázek (jde ho otočit i oříznout).
        m_pendingDisplayPath.clear();
        kind = contentstate::ContentKind::AnimatedGif;
    } else {
        const QImage cached = m_imageLoader->cachedImage(path);
        if (!cached.isNull()) {
            m_pendingDisplayPath.clear();
            m_imageView->setImage(cached);
        } else {
            m_pendingDisplayPath = path;
            const QIcon placeholder = m_thumbnailPanel->iconAt(index);
            if (!placeholder.isNull()) {
                m_imageView->setImage(placeholder.pixmap(QSize(192, 192)).toImage());
            } else {
                m_imageView->clearImage();   // nenechat pod novým souborem ten předchozí
            }
            if (isGif && QFileInfo(path).size() > ImageView::kImmediateGifBytes) {
                m_imageView->requestAnimation(path);   // viz onAnimationLoaded()
            } else {
                m_imageLoader->request(path);
            }
        }
    }

    m_currentIndex = index;
    m_shownStamp = m_pendingDisplayPath.isEmpty() ? m_imageLoader->cachedStamp(path) : QString();
    m_thumbnailPanel->setCurrentIndex(index);
    updateStatus(path);
    if (kind == contentstate::ContentKind::None) {
        setFileStatus(tr("Nepodařilo se načíst soubor: %1").arg(path));
    }
    m_imageModified = false;
    setContentKind(kind);

    disconnect(m_imageView, &ImageView::pdfPageChanged, this, nullptr);
    if (kind == contentstate::ContentKind::Pdf) {
        connect(m_imageView, &ImageView::pdfPageChanged, this, [this, path](int page, int totalPages) {
            setFileStatus(
                tr("%1   |   Stránka %2 z %3   |   PDF   |   %4 / %5")
                    .arg(shownName(QFileInfo(path).fileName()), QString::number(page),
                         QString::number(totalPages), QString::number(m_currentIndex + 1),
                         QString::number(m_imagePaths.size()))
            );
            if (m_pdfPageLabel) {
                m_pdfPageLabel->setText(tr("  %1 / %2  ").arg(page).arg(totalPages));
            }
        });
        m_imageView->emitCurrentPdfPageInfo();
    }

    if (m_galleryGridActive && m_centralStack->currentWidget() != m_documentView) {
        m_centralStack->setCurrentWidget(m_imageView);
    }

    prefetchNeighbors();
}

contentstate::ContentKind MainWindow::showDocument(const QString &path)
{
    m_centralStack->setCurrentWidget(m_documentView);

    if (isTextDocumentFile("." + QFileInfo(path).suffix())) {
        if (!m_documentView->loadFile(path)) {
            m_documentView->showMessage(tr("<p>Soubor se nepodařilo otevřít.</p>"));
        }
        return contentstate::ContentKind::Document;
    }

#ifdef Q_OS_MACOS
    m_documentView->showSystemPreview(path);
    return contentstate::ContentKind::Document;
#else
    const QString pdf = m_officeConverter->cachedPdf(path);
    if (!pdf.isEmpty() && m_imageView->loadPdf(pdf)) {
        m_centralStack->setCurrentWidget(m_imageView);
        return contentstate::ContentKind::Pdf;
    }
    if (!OfficeConverter::isAvailable(path)) {
        m_documentView->showMessage(
            tr("<h3>%1</h3><p>Pro zobrazení dokumentů Word, Excel a PowerPoint je potřeba "
               "nainstalovaný <b>Microsoft Office</b>.</p>")
                .arg(QFileInfo(path).fileName().toHtmlEscaped()));
    } else {
        // Jen na vyžádání: Office otevírá soubor naplno (bez chráněného
        // zobrazení), samotné listování to dělat nesmí.
        m_documentView->showPrompt(
            tr("<h3>%1</h3><p>Náhled otevře dokument v nainstalovaném Microsoft Office."
               "<br>Spouštějte ho jen u souborů, kterým důvěřujete.</p>")
                .arg(QFileInfo(path).fileName().toHtmlEscaped()),
            tr("Zobrazit náhled"));
    }
    return contentstate::ContentKind::Document;
#endif
}

void MainWindow::startOfficePreview()
{
    if (m_currentIndex < 0 || m_currentIndex >= m_imagePaths.size()) {
        return;
    }
    const QString path = m_imagePaths.at(m_currentIndex);
    m_documentView->showMessage(
        tr("<p>Připravuji náhled dokumentu %1…</p>")
            .arg(QFileInfo(path).fileName().toHtmlEscaped()));
    m_officeConverter->request(path);
}

contentstate::ContentKind MainWindow::showCloudDownload(const QString &path)
{
    m_centralStack->setCurrentWidget(m_documentView);
    m_documentView->showMessage(
        tr("<h3>%1</h3><p>Soubor je jen v cloudu. Stahuji ho…</p>")
            .arg(QFileInfo(path).fileName().toHtmlEscaped()));
    m_cloudDownloader->request(path);
    // Jako dokument: jde smazat, přesunout i přejmenovat, ne upravovat.
    return contentstate::ContentKind::Document;
}

void MainWindow::onCloudDownloadFinished(const QString &path, bool ok)
{
    const bool stillShown = m_currentIndex >= 0 && m_currentIndex < m_imagePaths.size()
                            && m_imagePaths.at(m_currentIndex) == path
                            && m_centralStack->currentWidget() == m_documentView;
    if (ok) {
        m_thumbnailPanel->refreshThumbnail(path);
        if (m_videoThumbnailWorker != nullptr) {
            m_videoThumbnailWorker->forget(path);
        }
        if (stillShown) {
            showImage(m_currentIndex);
        }
    } else if (stillShown) {
        m_documentView->showMessage(
            tr("<h3>%1</h3><p>Soubor se z cloudu nepodařilo stáhnout.</p><p>Zkontrolujte, že "
               "běží aplikace cloudové služby (např. OneDrive) a jste připojeni k internetu. "
               "Nový pokus proběhne, když se na soubor vrátíte.</p>")
                .arg(QFileInfo(path).fileName().toHtmlEscaped()));
    }
}

void MainWindow::onOfficeConverted(const QString &sourcePath, const QString &pdfPath)
{
    PdfHandler pdf;
    if (pdf.load(pdfPath)) {
        const QSizeF page = pdf.pageSize(0);
        if (page.isValid()) {
            m_thumbnailPanel->setDocumentThumbnail(
                sourcePath, pdf.renderPage(0, page.scaled(192, 192, Qt::KeepAspectRatio).toSize()));
        }
    }

    // Jen pokud uživatel na dokumentu pořád stojí; showImage() si PDF vezme z cache.
    // Změnil-li se zdroj během převodu, cache ho nezná a vrátí se tlačítko náhledu.
    if (m_contentKind == contentstate::ContentKind::Document && m_currentIndex >= 0
        && m_currentIndex < m_imagePaths.size() && m_imagePaths.at(m_currentIndex) == sourcePath) {
        showImage(m_currentIndex);
    }
}

void MainWindow::onOfficeConversionFailed(const QString &sourcePath, const QString &error)
{
    if (m_contentKind == contentstate::ContentKind::Document && m_currentIndex >= 0
        && m_currentIndex < m_imagePaths.size() && m_imagePaths.at(m_currentIndex) == sourcePath) {
        QString message = tr("<p>Dokument %1 se nepodařilo převést k zobrazení.</p>")
                              .arg(QFileInfo(sourcePath).fileName().toHtmlEscaped());
        if (!error.isEmpty()) {
            message += QStringLiteral("<p><small>%1</small></p>").arg(error.left(600).toHtmlEscaped());
        }
        m_documentView->showMessage(message);
    }
}

void MainWindow::displayPathEarly(const QString &path)
{
    const QString suffix = "." + QFileInfo(path).suffix();
    // Předchozí dokument nebo video nesmí zůstat vidět.
    m_centralStack->setCurrentWidget(m_imageView);
    // Dokument, video, GIF (jinak by se uložil do cache jako statický) a
    // nestažený soubor zobrazí až showImage() po skenu.
    if (isViewableDocument(suffix) || isVideoFile(suffix) || isCloudOnly(path)
        || suffix.compare(QLatin1String(".gif"), Qt::CaseInsensitive) == 0) {
        m_imageView->clearImage();
        return;
    }
    if (isPdfFile(suffix)) {
        if (m_settingsManager->enablePdfProcessing()) {
            m_imageView->loadPdf(path);
        }
        return;
    }

    const QImage cached = m_imageLoader->cachedImage(path);
    if (!cached.isNull()) {
        m_shownStamp = m_imageLoader->cachedStamp(path);
        m_imageView->setImage(cached);
        return;
    }
    m_pendingDisplayPath = path;
    m_imageLoader->request(path);
}

void MainWindow::prefetchNeighbors()
{
    if (m_imagePaths.size() < 2 || m_currentIndex < 0) {
        return;
    }

    int direction = 1;   // první soubor ve složce → čeká se listování vpřed
    const int size = m_imagePaths.size();
    if (m_lastPrefetchIndex >= 0 && m_lastPrefetchIndex != m_currentIndex) {
        const int step = m_currentIndex - m_lastPrefetchIndex;
        direction = step > 0 ? 1 : -1;
        if (size > 2 && qAbs(step) == size - 1) {
            direction = -direction;   // přechod přes konec seznamu
        }
    }
    m_lastPrefetchIndex = m_currentIndex;

    QStringList neighbors;

    auto worthPrefetching = [](const QString &path) {
        const QString suffix = "." + QFileInfo(path).suffix();
        const bool isGif = QFileInfo(path).suffix().compare("gif", Qt::CaseInsensitive) == 0;
        return !isPdfFile(suffix) && !isViewableDocument(suffix) && !isGif && !isVideoFile(suffix);
    };

    // Jen nejbližší sousedé ve směru procházení — dál se na pomalém úložišti
    // nevyplatí (přednačtení soupeří o spojení s právě zobrazovaným obrázkem).
    for (int i = 1; i <= 2; ++i) {
        int idx = m_currentIndex + (direction > 0 ? i : -i);
        idx = ((idx % size) + size) % size;
        if (worthPrefetching(m_imagePaths.at(idx))) {
            neighbors.append(m_imagePaths.at(idx));
        }
    }

    m_imageLoader->prefetch(neighbors);
}

void MainWindow::onImageChangedOnDisk(const QString &path)
{
    // Rozpracované (neuložené) úpravy se nesmí přepsat verzí z disku.
    if (m_imageModified || m_currentIndex < 0 || m_currentIndex >= m_imagePaths.size()
        || m_imagePaths.at(m_currentIndex) != path) {
        return;
    }
    if (m_fileStamps) {
        m_fileStamps->remove(path);   // dřív než miniatura — jinak by se našla ta stará
    }
    m_thumbnailPanel->refreshThumbnail(path);
    showImage(m_currentIndex);
}

void MainWindow::onImageDecoded(const QString &path, const QImage &image)
{
    diag::ScopedTimer timer(QStringLiteral("onImageDecoded (UI)"), 50);
    if (path != m_pendingDisplayPath) {
        return;
    }
    m_pendingDisplayPath.clear();

    if (image.isNull()) {
        // Jinak by zůstala miniatura nebo předchozí fotka a „Uložit“ či změna
        // velikosti by ji zapsaly přes tento soubor.
        m_imageView->clearImage();
        setContentKind(contentstate::ContentKind::None);
        setFileStatus(tr("Nepodařilo se načíst soubor: %1").arg(path));
#ifdef Q_OS_WIN
        const QString suffix = QFileInfo(path).suffix().toLower();
        // V mřížce náhledů (galerie) se hláška do popředí netlačí.
        if ((suffix == QLatin1String("heic") || suffix == QLatin1String("heif"))
            && m_centralStack->currentWidget() == m_imageView) {
            m_centralStack->setCurrentWidget(m_documentView);
            m_documentView->showMessage(
                tr("<h3>%1</h3><p>Obrázek HEIC se nepodařilo zobrazit.</p><p>Windows k tomu "
                   "potřebují dvě rozšíření z Microsoft Store: <b>HEIF Image Extension</b> "
                   "a <b>HEVC Video Extensions</b>. Po instalaci spusťte aplikaci znovu. Pokud je "
                   "už máte, soubor je nejspíš poškozený.</p>")
                    .arg(QFileInfo(path).fileName().toHtmlEscaped()));
        }
#endif
        return;
    }
    m_shownStamp = m_imageLoader->cachedStamp(path);
    m_imageView->setImage(image);
    applyActionStates();
}

void MainWindow::onAnimationLoaded(const QString &path, bool animated)
{
    if (path != m_pendingDisplayPath) {
        return;
    }
    if (!animated) {
        m_imageLoader->request(path);
        return;
    }
    m_pendingDisplayPath.clear();
    m_shownStamp.clear();
    setContentKind(contentstate::ContentKind::AnimatedGif);
}

void MainWindow::onPdfLoadFailed(const QString &path)
{
    if (m_contentKind == contentstate::ContentKind::Pdf) {
        setContentKind(contentstate::ContentKind::None);
    }
    // U převedeného dokumentu je path dočasné PDF — hlásit jméno dokumentu.
    const bool known = m_currentIndex >= 0 && m_currentIndex < m_imagePaths.size();
    setFileStatus(tr("Nepodařilo se načíst soubor: %1")
                      .arg(known ? m_imagePaths.at(m_currentIndex) : path));
}

int MainWindow::targetIndex() const
{
    // V mřížce Galerie uživatel míří na zvýrazněnou položku, ne na naposledy otevřenou.
    const bool inGrid = m_galleryGridActive && m_centralStack->currentWidget() == m_thumbnailPanel;
    if (!inGrid) {
        return m_currentIndex;
    }
    // Ctrl+klik umí aktuální položku odznačit — platí jen zvýrazněné.
    const QList<int> selected = m_thumbnailPanel->selectedIndices();
    return selected.contains(m_thumbnailPanel->currentRow()) ? m_thumbnailPanel->currentRow()
                                                             : selected.value(0, -1);
}

bool MainWindow::askDiscardEdits()
{
    if (!m_imageModified) {
        return true;
    }
    if (m_askingDiscard) {
        return false;   // soubor otevřený z Finderu, zatímco už dotaz visí
    }
    ScopedFlag asking(m_askingDiscard);
    stopSlideshowIfRunning();   // další snímek by se pod dotazem ptal znovu
    return QMessageBox::question(this, tr("Neuložené úpravy"),
               tr("Zobrazený obrázek má neuložené úpravy. Zahodit je?"),
               QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
}

bool MainWindow::confirmDiscardEdits()
{
    if (!askDiscardEdits()) {
        return false;
    }
    m_imageModified = false;
    return true;
}

bool MainWindow::revertEdits()
{
    if (!m_imageModified) {
        return true;
    }
    if (!askDiscardEdits()) {
        return false;
    }
    if (m_currentIndex >= 0) {
        showImage(m_currentIndex);
    } else {   // soubor zobrazený ještě před výpisem jeho složky
        m_imageModified = false;
        displayPathEarly(m_reloadedPath);
        applyActionStates();
    }
    return true;
}

bool MainWindow::confirmLeavingEditsFor(const QStringList &files)
{
    // O zobrazeném souboru uživatel rozhodl samotnou akcí.
    return files.contains(m_imagePaths.value(m_currentIndex)) || askDiscardEdits();
}

bool MainWindow::stillSameFile(const QString &path)
{
    if (!m_shownStamp.isEmpty() && ImageLoader::cacheKey(path) == m_shownStamp) {
        return true;
    }
    const QString name = shownName(QFileInfo(path).fileName());
    const bool unknown = m_shownStamp.isEmpty();
    m_imageLoader->invalidate(path);
    QMessageBox::warning(this, tr("Nelze přepsat"),
        unknown
            ? tr("Nelze ověřit, zda se soubor %1 od zobrazení na disku nezměnil. Použijte "
                 "Uložit jako, nebo ho zobrazte znovu.").arg(name)
            : tr("Soubor %1 se od zobrazení na disku změnil. Použijte Uložit jako, nebo ho "
                 "zobrazte znovu.").arg(name));
    return false;
}

bool MainWindow::resultStatusHeld() const
{
    return m_resultStatusTimer != nullptr && m_resultStatusTimer->isActive()
           && m_statusLabel->text() == m_resultStatus;
}

void MainWindow::setFileStatus(const QString &text)
{
    m_fileStatus = text;
    if (!resultStatusHeld()) {
        m_statusLabel->setText(text);
    }
}

void MainWindow::showResultStatus(const QString &text)
{
    if (m_resultStatusTimer == nullptr) {
        m_resultStatusTimer = new QTimer(this);
        m_resultStatusTimer->setSingleShot(true);
        m_resultStatusTimer->setInterval(kResultStatusMs);
        connect(m_resultStatusTimer, &QTimer::timeout, this, [this] {
            // Novější hlášení (načítání složky, chyba) nepřepisovat.
            if (m_statusLabel->text() == m_resultStatus && !m_fileStatus.isEmpty()) {
                m_statusLabel->setText(m_fileStatus);
            }
        });
    }
    m_resultStatus = text;
    m_statusLabel->setText(text);
    m_resultStatusTimer->start();
}

QStringList MainWindow::cachedThumbnails(const QString &path) const
{
    return ThumbnailCacheManager::thumbnailFiles(
        m_settingsManager->effectiveThumbnailCacheDir(), path, m_fileStamps);
}

bool MainWindow::refuseWithoutFile()
{
    if (m_browsingLocked) {
        m_statusLabel->setText(tr("Při přehrávání videa k obrázku to nejde – nejdřív video zastavte (Esc)."));
        return true;
    }
    if (isCapture()) {
        m_statusLabel->setText(tr("Zobrazený snímek ještě není soubor – nejdřív ho uložte přes Uložit jako."));
        return true;
    }
    if (m_currentIndex < 0 || m_currentIndex >= m_imagePaths.size()) {
        m_statusLabel->setText(m_scanRunning ? tr("Složka se ještě načítá, zkuste to za chvíli.")
                                             : tr("Není otevřený žádný soubor."));
        return true;
    }
    return false;
}

void MainWindow::updateStatus(const QString &path)
{
    // Štítky jsou v paměti — vypíšou se hned. Metadata (rozměry) vyžadují
    // otevřít soubor, což přes síť trvá; čtou se proto na pozadí a stavový
    // řádek se o ně doplní, až dorazí.
    QString categoryStr;
    if (m_categoryManager) {
        QList<Category> cats = m_categoryManager->categoriesForImage(path);
        QStringList catNames;
        for (int i = 0; i < qMin(3, cats.size()); ++i) {
            catNames.append(cats[i].name);
        }
        if (cats.size() > 3) {
            catNames.append("…");
        }
        if (!catNames.isEmpty()) {
            categoryStr = tr("   |   Štítky: ") + catNames.join(", ");
        }
    }

    const QString fileName = path.section('/', -1);
    const int position = m_currentIndex + 1;
    const int total = static_cast<int>(m_imagePaths.size());
    const QString basicText = tr("%1   |   %2 / %3%4")
                                  .arg(fileName, QString::number(position), QString::number(total), categoryStr);
    setFileStatus(basicText);

    const int token = ++m_statusToken;
    *m_latestStatus = token;
    auto *watcher = new QFutureWatcher<std::optional<ImageInfo>>(this);
    connect(watcher, &QFutureWatcher<std::optional<ImageInfo>>::finished, this,
            [this, watcher, token, basicText, position, total, categoryStr] {
        watcher->deleteLater();
        if (token != m_statusToken) {
            return;   // mezitím se zobrazil jiný soubor
        }
        const std::optional<ImageInfo> info = watcher->result();
        if (!info) {
            if (m_metadataPanel != nullptr) {
                m_metadataPanel->clearMetadata();
            }
            return;
        }
        if (m_metadataPanel != nullptr) {
            m_metadataPanel->setMetadata(*info);
        }
        // PDF a video mají vlastní text (stránka, délka).
        if (m_contentKind == contentstate::ContentKind::Pdf
            || m_contentKind == contentstate::ContentKind::Video) {
            return;
        }
        // Jiné hlášení (chyba, přejmenování…) nepřepsat; výsledek hromadné operace
        // hlídá setFileStatus().
        if (m_fileStatus != basicText
            || (m_statusLabel->text() != basicText && !resultStatusHeld())) {
            return;
        }
        setFileStatus(
            tr("%1   |   %2   |   %3   |   %4 kB   |   %5 / %6%7")
                .arg(info->path.section('/', -1), info->dimensionsString(), info->format,
                     QString::number(info->fileSizeKb(), 'f', 1), QString::number(position),
                     QString::number(total), categoryStr));
    });
    watcher->setFuture(QtConcurrent::run(ioPool(), 
        [path, token, latest = m_latestStatus]() -> std::optional<ImageInfo> {
        if (*latest != token || isCloudOnly(path)) {
            return std::nullopt;
        }
        try {
            return ImageMetadataReader().read(path);
        } catch (const std::exception &e) {
            diag::log(QStringLiteral("metadata: nepodařilo se přečíst %1: %2")
                          .arg(shownName(QFileInfo(path).fileName()), QString::fromUtf8(e.what())));
            return std::nullopt;
        }
    }));
}

QStringList MainWindow::selectedOrCurrentFiles() const
{
    // Výběr 2+ náhledů (Ctrl/Shift+klik) má přednost — ta nenavigují, takže
    // výběr může obsahovat jiné soubory než ten zobrazený. Jinak jen aktuální.
    // Skrytý panel (celá obrazovka) výběr neukazuje, tam platí jen zobrazený soubor.
    const QList<int> selected = m_thumbnailPanel->isVisible() ? m_thumbnailPanel->selectedIndices()
                                                              : QList<int>();
    QStringList files;
    if (selected.size() > 1) {
        for (int idx : selected) {
            if (idx >= 0 && idx < m_imagePaths.size()) {
                files.append(m_imagePaths.at(idx));
            }
        }
    }
    if (files.size() < 2) {
        files.clear();
        // V mřížce je vidět jen zvýraznění, ne naposledy otevřený soubor.
        const int index = targetIndex();
        if (index >= 0 && index < m_imagePaths.size()) {
            files.append(m_imagePaths.at(index));
        }
    }
    return files;
}

void MainWindow::deleteOrMoveCurrentImage()
{
    if (m_batchRunning) {
        return;
    }
    // Klávesy D / Delete míří sem přes keyPressEvent PŘÍMO, mimo QAction, takže
    // zakázané tlačítko nechrání. Pod videem z klávesy G i nad snímkem obrazovky
    // ukazuje index na soubor, který uživatel nevidí.
    if (refuseWithoutFile()) {
        return;
    }

    bool deleteEnabled = m_settingsManager->enableDeleteImage();
    bool moveEnabled = m_settingsManager->enableMoveToDelete();

    if (!deleteEnabled && !moveEnabled) {
        m_statusLabel->setText(
            tr("Mazání je vypnuté. Zapnete ho v nabídce Nastavení → „%1“ nebo „%2“.")
                .arg(m_enableDeleteImageAction->text(), m_enableMoveToDeleteAction->text()));
        return;
    }

    // Seznam se určí PŘED potvrzením a předá se dál — dialog i samotné mazání
    // tak pracují s přesně stejnou sadou souborů.
    const QStringList files = selectedOrCurrentFiles();
    if (files.isEmpty()) {
        return;
    }

    // Hromadná operace nad ještě nedokončeným načítáním složky: upozornit.
    if (files.size() > 1 && !confirmBatchWhileLoading(tr("smazat"), static_cast<int>(files.size()))) {
        return;
    }

    // Na Windows se video drží v paměti — zastavit jej PŘED pokusem o přesunutí/smazání
    // aby se soubor odemčil a dal se manipulovat.
    stopVideoIfPlaying();

    bool shouldAskConfirmation = m_settingsManager->askConfirmationDelete();
    if (shouldAskConfirmation) {
        if (!showDeleteConfirmationDialog(static_cast<int>(files.size()))) {
            return;
        }
    }
    if (!confirmLeavingEditsFor(files)) {
        return;
    }

    if (deleteEnabled) {
        deleteImageToTrash(files);
    } else if (moveEnabled) {
        moveImageToDeleteFolder(files);
    }
}

QString MainWindow::batchResultText(const QString &done, const QStringList &failed, bool canceled)
{
    QString text = done;
    if (!failed.isEmpty()) {
        constexpr int kNamedFiles = 3;
        QStringList names;
        for (const QString &name : failed.mid(0, kNamedFiles)) {
            names.append(shownName(name));
        }
        if (failed.size() > kNamedFiles) {
            names.append(QStringLiteral("…"));
        }
        const QString count = czechPlural(failed.size(), tr(", %1 se nepodařil (%2)"),
                                          tr(", %1 se nepodařily (%2)"), tr(", %1 se nepodařilo (%2)"));
        text += count.arg(QString::number(failed.size()), names.join(QStringLiteral(", ")));
    }
    text += QLatin1Char('.');
    if (canceled) {
        text += tr(" Přerušeno uživatelem.");
    }
    return text;
}

MainWindow::BatchResult MainWindow::runFileBatch(const QStringList &files, const QString &title,
                                                 const QString &verb, bool skipSetOfMissingFile,
                                                 const ProcessFileSet &processSet)
{
    BatchResult result;
    const int anchorIndex = qBound(0, targetIndex(), static_cast<int>(m_imagePaths.size()));   // sken pod dialogem mohl index zneplatnit
    // Po dávce se zobrazí soubor, který následoval za aktuálním — odebrané
    // soubory PŘED aktuálním posouvají indexy, takže se počítají.
    const QSet<QString> beforeAnchor(m_imagePaths.begin(),
                                     m_imagePaths.begin() + anchorIndex);
    int removedBeforeAnchor = 0;
    const QString editedPath = editedFileIn(files);
    bool removedAny = false;
    // Soubor už vyřízený jako pár předchozího souboru přeskočit, je-li i ve výběru.
    QSet<QString> handled;
    // Páry z paměti, sestavené jednou pro celou dávku (viz CompanionIndex).
    std::optional<CompanionIndex> companionIndex;
    if (!files.isEmpty() && companionListIsComplete(files.first())) {
        companionIndex = CompanionIndex::build(m_imagePaths);
    }
    ScopedFlag batchFlag(m_batchRunning);
    const bool documentReleased = releaseDisplayedDocument();
    BatchProgress progress(this, title, static_cast<int>(files.size()));

    const ApplyToFile apply = [&](const QString &path, const std::function<bool()> &operation) {
        if (!QFile::exists(path)) {
            removedAny |= dropMissingFile(path, beforeAnchor, removedBeforeAnchor);
            return;
        }
        // Zastavit i video případně auto-přehrané předchozím odebráním — na
        // Windows by zůstalo zamčené a operace by selhala.
        stopVideoIfPlaying();
        if (!operation()) {
            result.failed.append(QFileInfo(path).fileName());
            return;
        }
        ++result.done;
        // Pár mimo zobrazený seznam (filtr) se jen zpracuje na disku.
        const int index = static_cast<int>(m_imagePaths.indexOf(path));
        if (index >= 0) {
            if (beforeAnchor.contains(path)) {
                ++removedBeforeAnchor;
            }
            removeImageFromList(index, /*showNext=*/false);
            removedAny = true;
        }
    };

    int stepNumber = 0;
    for (const QString &file : files) {
        if (!progress.step(stepNumber++, QFileInfo(file).fileName())) {
            break;   // uživatel zrušil — co už je hotové, zůstává
        }
        if (handled.contains(file)) {
            continue;
        }
        if (skipSetOfMissingFile && !QFile::exists(file)) {
            removedAny |= dropMissingFile(file, beforeAnchor, removedBeforeAnchor);
            continue;
        }
        bool cancelled = false;
        const QStringList set = resolveCompanionSet(file, verb, cancelled,
                                                    companionIndex ? &*companionIndex : nullptr,
                                                    &handled);
        if (cancelled) {
            continue;   // storno pro celou sadu
        }
        handled.unite(QSet<QString>(set.begin(), set.end()));
        if (!processSet(set, apply)) {
            break;
        }
    }

    if (removedAny) {
        showCurrentAfterRemoval(anchorIndex - removedBeforeAnchor, editedPath);
    } else if (documentReleased && m_currentIndex >= 0 && m_currentIndex < m_imagePaths.size()) {
        showImage(m_currentIndex);   // nic se neodebralo — vrátit zobrazení PDF / GIF
    }
    result.canceled = progress.canceled();
    diag::log(QStringLiteral("%1: hotovo — %2, selhalo %3%4")
                  .arg(title).arg(result.done).arg(result.failed.size())
                  .arg(result.canceled ? QStringLiteral(", přerušeno uživatelem") : QString()));
    return result;
}

void MainWindow::deleteImageToTrash(const QStringList &activeFiles)
{
    diag::ScopedTimer timer(QStringLiteral("mazání do koše: %1 souborů (UI)").arg(activeFiles.size()));
    if (activeFiles.isEmpty()) {
        return;
    }

    // Disk bez koše (síťový) selže u každého souboru — na trvalé smazání se ptát
    // jen jednou. Pokud ale koš aspoň jednou fungoval, je selhání vlastností toho
    // souboru (zamčený apod.) a trvale se nemaže nic.
    bool trashWorks = false;
    bool permanentDeleteAsked = false;
    bool permanentDeleteAllowed = false;
    const auto remove = [&](const QString &filePath) {
        const QStringList thumbs = cachedThumbnails(filePath);
        // Po svolení k trvalému smazání (disk bez koše) stačí méně pokusů.
        bool removed = tryWithRetry([&] { return trashFile(filePath); },
                                    permanentDeleteAllowed && !trashWorks ? 3 : 8);
        trashWorks = trashWorks || removed;
        if (!removed && !trashWorks) {
            if (!permanentDeleteAsked) {
                permanentDeleteAsked = true;
                permanentDeleteAllowed = QMessageBox::question(
                    this, QString(),
                    tr("Soubor „%1“ se nepodařilo přesunout do koše (například síťový disk "
                       "bez koše nebo soubor otevřený v jiném programu).\n\nSmazat ho TRVALE, "
                       "bez možnosti obnovy? Platí i pro další soubory, u kterých koš selže.")
                        .arg(shownName(QFileInfo(filePath).fileName())),
                    QMessageBox::Yes | QMessageBox::No,
                    QMessageBox::No) == QMessageBox::Yes;
            }
            if (permanentDeleteAllowed) {
                removed = QFile::remove(filePath);
                // V koši si soubor štítky nechává (pro obnovení).
                if (removed && m_categoryManager) {
                    m_categoryManager->unassignAll(filePath);
                }
            }
        }
        if (removed) {
            ThumbnailCacheManager::removeThumbnails(thumbs);
            forgetUndoTargets([&filePath](const QString &path) { return path == filePath; });
        } else {
            m_statusLabel->setText(tr("Nepodařilo se odstranit soubor: %1").arg(filePath));
        }
        return removed;
    };

    // Koš nemá undo — jen smazat každý soubor sady.
    const BatchResult result = runFileBatch(
        activeFiles, tr("Mazání souborů"), tr("smazat"), /*skipSetOfMissingFile=*/false,
        [&](const QStringList &set, const ApplyToFile &apply) {
            for (const QString &filePath : set) {
                apply(filePath, [&] { return remove(filePath); });
            }
            return true;
        });
    if (activeFiles.size() > 1) {
        const QString message = czechPlural(result.done, tr("Smazán %1 soubor"), tr("Smazány %1 soubory"),
                                            tr("Smazáno %1 souborů")).arg(result.done);
        showResultStatus(batchResultText(message, result.failed, result.canceled));
    }
}

void MainWindow::moveImageToDeleteFolder(const QStringList &activeFiles)
{
    diag::ScopedTimer timer(QStringLiteral("přesun do Delete: %1 souborů (UI)").arg(activeFiles.size()));
    if (activeFiles.isEmpty()) {
        return;
    }

    // Všechny soubory (i páry) jsou ve stejné složce → stejná složka Delete.
    const QString folderPath = QFileInfo(activeFiles.first()).absolutePath();
    const QString deleteFolderPath = folderPath + QLatin1Char('/') + QStringLiteral("Delete");   // '/' i na Windows — cesty v aplikaci a v DB mají lomítka

    QDir deleteFolder(deleteFolderPath);
    if (!deleteFolder.exists()) {
        if (!QDir(folderPath).mkdir(QStringLiteral("Delete"))) {
            m_statusLabel->setText(tr("Nepodařilo se vytvořit složku Delete."));
            return;
        }
    }

    // JEDNA skupina za celou uživatelskou akci — undo (♻) pak vrátí celou
    // dávku najednou, ne po jednom souboru.
    MoveGroup group;
    const auto move = [&](const QString &filePath, const QString &newPath) {
        const QStringList thumbs = cachedThumbnails(filePath);
        if (moveFile(filePath, newPath)) {
            ThumbnailCacheManager::removeThumbnails(thumbs);
            if (m_categoryManager) {
                m_categoryManager->renameImagePath(filePath, newPath);
            }
            group.append({newPath, filePath});
            return true;
        }
        QString reason;
        if (!QFile::exists(filePath)) {
            reason = tr("soubor již neexistuje");
        } else if (QFile::exists(newPath)) {
            reason = tr("cílové umístění už existuje");
        } else if (!QFileInfo(folderPath).isWritable()) {
            reason = tr("složka nemá práva pro zápis");
        } else {
            reason = tr("soubor je stále zamčený – zavřete video a zkuste to znovu");
        }
        m_statusLabel->setText(tr("Nepodařilo se přesunout soubor do Delete: %1").arg(reason));
        return false;
    };

    const BatchResult result = runFileBatch(
        activeFiles, tr("Přesun do složky Delete"), tr("smazat"), /*skipSetOfMissingFile=*/false,
        [&](const QStringList &set, const ApplyToFile &apply) {
            // Stejné jméno už v Delete je → celá sada dostane společné číslo, ať
            // zůstane párem a nic se nepřepíše.
            QStringList targets = filenaming::groupTargetPaths(set, deleteFolderPath);
            for (int n = 2; !filenaming::firstExistingTarget(targets).isEmpty() && n < 1000; ++n) {
                targets = filenaming::groupTargetPaths(
                    set, deleteFolderPath,
                    QStringLiteral("%1 (%2)").arg(QFileInfo(set.first()).completeBaseName()).arg(n));
            }
            for (qsizetype i = 0; i < set.size(); ++i) {
                apply(set.at(i), [&] { return move(set.at(i), targets.at(i)); });
            }
            return true;
        });
    if (!group.isEmpty()) {
        appendToHistory(m_deleteHistory, group);
        updateRecycleButtonState();
    }
    if (activeFiles.size() > 1) {
        const QString message = czechPlural(result.done, tr("Přesunut do Delete %1 soubor"),
                                            tr("Přesunuty do Delete %1 soubory"),
                                            tr("Přesunuto do Delete %1 souborů")).arg(result.done);
        showResultStatus(batchResultText(message, result.failed, result.canceled));
    }
}

void MainWindow::renameCurrentImage()
{
    if (m_batchRunning) {
        return;
    }
    // Stejná pojistka jako u mazání — klávesa R jde sem mimo QAction.
    if (refuseWithoutFile()) {
        return;
    }

    const int target = targetIndex();
    if (target < 0 || target >= m_imagePaths.size()) {
        return;
    }
    const QString currentPath = m_imagePaths.at(target);
    const QFileInfo fileInfo(currentPath);

    // completeBaseName(), ne baseName() — baseName() vrací text po PRVNÍ tečku,
    // zatímco suffix() po POSLEDNÍ. U "dovolena.2024.01.jpg" by dvojice
    // ("dovolena", "jpg") při složení zahodila prostřední část názvu. Stejnou
    // konvenci používá i CompanionFinder pro párování souborů.
    const QString baseName = fileInfo.completeBaseName();

    bool ok = false;
    const QString newBaseName = QInputDialog::getText(
        this,
        tr("Přejmenování souboru"),
        tr("Nový název:"),
        QLineEdit::Normal,
        baseName,
        &ok
    );

    if (!ok || newBaseName.isEmpty() || newBaseName == baseName) {
        return;
    }
    if (!filenaming::isValidBaseName(newBaseName)) {
        QMessageBox::warning(this, tr("Chyba"),
            tr("Název obsahuje nepovolené znaky (například / \\ : nebo samotné tečky)."));
        return;
    }

    // Při zapnutém párování (Nastavení → Přesouvat/mazat i párové soubory)
    // musí přejmenování postihnout celou skupinu (obrázek + jeho video se
    // stejným základem jména) — jinak by po přejmenování jen aktivního
    // souboru pár osiřel a přestal se párovat.
    bool cancelled = false;
    const QStringList filesToRename = resolveCompanionSet(currentPath, tr("přejmenovat"), cancelled);
    if (cancelled) {
        return;
    }

    const QString folderPath = fileInfo.absolutePath();

    // Cílové cesty pro CELOU skupinu a kontrola kolizí PŘEDEM — kolize
    // kteréhokoli souboru přeruší operaci ještě před prvním přejmenováním,
    // aby skupina nezůstala rozpůlená.
    const QStringList targetPaths =
        filenaming::groupTargetPaths(filesToRename, folderPath, newBaseName);
    const QString collision = filenaming::firstExistingTarget(targetPaths, filesToRename);
    if (!collision.isEmpty()) {
        // U aktivního souboru je to prostá kolize jména; u párového souboru
        // (video k obrázku apod.) by bez upřesnění hláška zmínila jinou
        // příponu, než jakou uživatel psal do dialogu — matoucí bez
        // vysvětlení, že jde o párový soubor.
        const QString collisionName = QFileInfo(collision).fileName();
        const bool isActiveFile =
            targetPaths.indexOf(collision) == filesToRename.indexOf(currentPath);
        QMessageBox::warning(this, tr("Chyba"),
            isActiveFile
                ? tr("Soubor „%1“ již existuje.").arg(shownName(collisionName))
                : tr("Nelze přejmenovat: párový soubor „%1“ už existuje.").arg(shownName(collisionName)));
        return;
    }

    // Přehrávané video drží soubor zamčený — zastavit, přejmenovat a spustit
    // znovu z nové cesty.
    // Cesta HRAJÍCÍHO videa: u videa spuštěného klávesou G je aktuálním souborem
    // obrázek a video je jeho pár — po přejmenování se má pustit ono, ne obrázek.
    const QString playingPath = m_videoPlayer->currentPath();
    const bool videoWasPlaying = stopVideoIfPlaying();
    // Rozběhnuté dekódování by se dokončilo pod starým názvem.
    const bool imageLoading = filesToRename.contains(m_pendingDisplayPath);
    const bool documentReleased = releaseDisplayedDocument();

    QStringList failed;

    // Skupina se přejmenuje celá, nebo vůbec: po neúspěchu se hotové vrátí.
    QList<int> done;
    {
        ScopedFlag batchFlag(m_batchRunning);
        for (int i = 0; i < filesToRename.size(); ++i) {
            if (renameFileWhenFree(filesToRename.at(i), targetPaths.at(i))) {
                done.append(i);
                continue;
            }
            failed.append(QFileInfo(filesToRename.at(i)).fileName());
            for (int j = static_cast<int>(done.size()) - 1; j >= 0; --j) {
                const int index = done.at(j);
                if (filenaming::renameFile(targetPaths.at(index), filesToRename.at(index))) {
                    done.removeAt(j);
                }
            }
            break;
        }
    }

    for (const int i : std::as_const(done)) {
        const QString &oldPath = filesToRename.at(i);
        const QString &newPath = targetPaths.at(i);
        m_imageLoader->invalidate(oldPath);
        m_imageLoader->invalidate(newPath);
        // Pod kterýmkoli z obou názvů mohl být jiný soubor — jeho otisk ani
        // miniatura se nesmí přenést na tento.
        if (m_fileStamps) {
            m_fileStamps->remove(oldPath);
            m_fileStamps->remove(newPath);
        }
        ThumbnailCacheManager::removeThumbnails(cachedThumbnails(newPath));
        if (m_videoThumbnailWorker != nullptr) {
            m_videoThumbnailWorker->forget(oldPath);
            m_videoThumbnailWorker->forget(newPath);
        }
        forgetUndoTargets([&newPath](const QString &path) { return path == newPath; });
        // „Vrátit“ musí najít soubor pod novým názvem.
        for (QList<MoveGroup> *history : {&m_moveHistory, &m_deleteHistory}) {
            for (MoveGroup &group : *history) {
                for (FileMovePair &pair : group) {
                    if (pair.first == oldPath) {
                        pair.first = newPath;
                    }
                }
            }
        }
        if (m_categoryManager) {
            m_categoryManager->renameImagePath(oldPath, newPath);
        }
        const int idx = m_imagePaths.indexOf(oldPath);
        if (idx >= 0) {
            m_imagePaths[idx] = newPath;
        }
        if (m_scanRunning) {
            // Výpis zná soubor pod názvem ze začátku — řetěz a→b→c vede z a i b na c.
            for (QString &renamedTo : m_renamedDuringScan) {
                if (renamedTo == oldPath) {
                    renamedTo = newPath;
                }
            }
            m_renamedDuringScan.insert(oldPath, newPath);
            m_removedDuringScan.remove(newPath);
        }
        m_thumbnailPanel->updateImagePath(oldPath, newPath);
        if (oldPath == currentPath) {
            // Přejmenování obsah nemění — kontrola před přepsáním musí
            // dál hledět na novou cestu.
            if (m_shownStamp.startsWith(oldPath + QLatin1Char('|'))) {
                m_shownStamp.replace(0, oldPath.size(), newPath);
            }
            updateStatus(newPath);
        }
    }

    if (failed.isEmpty()) {
        m_statusLabel->setText(
            tr("Přejmenováno na „%1“.").arg(shownName(QFileInfo(targetPaths.first()).fileName())));
    } else {
        m_statusLabel->setText(
            tr("Nepodařilo se přejmenovat: %1").arg(failed.join(QStringLiteral(", "))));
    }

    if (videoWasPlaying) {
        QString pathToPlay = playingPath;
        const int playedIndex = filesToRename.indexOf(playingPath);
        if (playedIndex >= 0 && done.contains(playedIndex)) {
            pathToPlay = targetPaths.at(playedIndex);
        }
        m_videoPlayer->playFile(pathToPlay);
    } else if ((documentReleased || imageLoading) && m_currentIndex >= 0 && m_currentIndex < m_imagePaths.size()) {
        showImage(m_currentIndex);   // znovu zobrazit už pod novým názvem
    }
}

bool MainWindow::refuseUnseenFolder()
{
    if (!m_scanRunning || m_scanStreamed) {
        return false;
    }
    m_statusLabel->setText(tr("Složka se ještě načítá, zkuste to za chvíli."));
    return true;
}

void MainWindow::onDeleteFolder()
{
    if (m_batchRunning) {
        return;   // probíhá hromadná operace (na macOS jde menu i přes dialog průběhu)
    }
    if (refuseUnseenFolder()) {
        return;
    }
    // Složka Delete se smaže i když je aktuální složka prázdná (m_imagePaths.isEmpty()).
    // Použijeme m_currentFolder místo odvozování cesty z m_imagePaths.
    if (m_currentFolder.isEmpty()) {
        return;
    }

    const QString deleteFolderPath = m_currentFolder + "/Delete";

    QDir deleteFolder(deleteFolderPath);
    if (!deleteFolder.exists()) {
        QMessageBox::information(
            this,
            QString(),
            tr("Složka Delete neexistuje, nemohu ji smazat")
        );
        return;
    }

    // Odkaz místo složky: smazal by se obsah úplně jiného místa.
    if (QFileInfo(deleteFolderPath).isSymLink() || QFileInfo(deleteFolderPath).isJunction()) {
        QMessageBox::warning(this, QString(),
            tr("„Delete“ je odkaz na jinou složku, aplikace ji nesmaže."));
        return;
    }

    QFileInfoList entries = deleteFolder.entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System
    );
    entries.removeIf([](const QFileInfo &entry) { return isSystemClutter(entry.fileName()); });

    if (entries.isEmpty()) {
        if (deleteFolder.removeRecursively()) {
            QMessageBox::information(
                this,
                QString(),
                tr("Složka Delete neobsahovala soubory, smazal jsem ji")
            );
        } else {
            m_statusLabel->setText(tr("Nepodařilo se smazat složku Delete."));
        }
        return;
    }

    int fileCount = 0;
    int dirCount = 0;

    for (const QFileInfo &entry : entries) {
        if (entry.isDir()) {
            dirCount++;
        } else {
            fileCount++;
        }
    }

    int result = QMessageBox::question(
        this,
        QString(),
        tr("Složka Delete obsahuje %1 a %2. Přesunout ji do koše?")
            .arg(fileCountText(fileCount),
                 czechPlural(dirCount, tr("%1 složku"), tr("%1 složky"), tr("%1 složek"))
                     .arg(dirCount)),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No
    );

    if (result == QMessageBox::Yes) {
        bool removed = tryWithRetry([&] { return trashFile(deleteFolderPath); });
        if (!removed
            && QMessageBox::question(this, QString(),
                   tr("Složku Delete se nepodařilo přesunout do koše.\n\nSmazat ji TRVALE, "
                      "bez možnosti obnovy?"),
                   QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes) {
            removed = deleteFolder.removeRecursively();
        }
        if (removed) {
            m_statusLabel->setText(tr("Složka Delete byla smazána."));
            const QString deleteFolderPrefix = deleteFolderPath + "/";
            forgetUndoTargets([&](const QString &path) { return path.startsWith(deleteFolderPrefix); });
        } else {
            m_statusLabel->setText(tr("Nepodařilo se smazat složku Delete."));
        }
    }
}

void MainWindow::onDeleteCurrentFolder()
{
    if (m_currentFolder.isEmpty() || m_batchRunning || refuseUnseenFolder()) {
        return;
    }

    const QString folderToDelete = m_currentFolder;
    QDir dir(folderToDelete);
    if (!dir.exists()) {
        m_statusLabel->setText(tr("Složka „%1“ už neexistuje nebo není dostupná.").arg(shownName(folderToDelete)));
        return;
    }

    // Cíl navigace po smazání se musí zjistit PŘED smazáním — potřebuje ještě
    // existující adresářovou strukturu (sourozence i rodiče). Čte rodičovskou
    // složku jednou pro oba směry.
    const QString parentPath = QFileInfo(folderToDelete).absolutePath();
    const QStringList parentNames = FolderNavigator::subfolderNames(parentPath);
    const FolderNavSiblings sib =
        FolderNavigator::siblingsFromParentListing(folderToDelete, parentNames);
    FolderNavResult next = sib.after;
    if (!next.available) {
        next = sib.before;
    }
    bool nextIsSibling = false;
    if (next.available) {
        nextIsSibling = true;
    } else {
        next = FolderNavigator::parentFolder(folderToDelete);
    }

    // Celý disk ani domovskou složku (a nic nad ní) smazat nejde.
    const QString canonical = QFileInfo(folderToDelete).canonicalFilePath();
    const QString home = QFileInfo(QDir::homePath()).canonicalFilePath();
    if (canonical.isEmpty() || QDir(canonical).isRoot()
        || canonical == QStorageInfo(canonical).rootPath()
        || (home + QLatin1Char('/')).startsWith(canonical + QLatin1Char('/'), Qt::CaseInsensitive)) {
        QMessageBox::warning(this, tr("Smazat složku"),
            tr("Celý disk ani domovskou složku aplikace nemaže."));
        return;
    }

    if (folderHasAnyFileRecursive(dir)) {
        const QFileInfoList topLevel = dir.entryInfoList(
            QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
            QDir::Name | QDir::DirsFirst);
        QStringList entryNames;
        entryNames.reserve(topLevel.size());
        for (const QFileInfo &info : topLevel) {
            entryNames.append(info.isDir() ? tr("📁 %1").arg(info.fileName()) : info.fileName());
        }

        FolderDeleteConfirmDialog dialog(folderToDelete, entryNames, this);
        if (dialog.exec() != QDialog::Accepted || !dialog.confirmed()) {
            return;
        }
    }

    // Snímek obrazovky do složky nepatří, jeho ztrátu uživatel nepotvrdil.
    if (isCapture() && !askDiscardEdits()) {
        return;
    }

    // Jen zobrazené soubory a otisky z výpisu — složka se znovu nečte.
    QStringList thumbs;
    const QString cacheDir = m_settingsManager->effectiveThumbnailCacheDir();
    const QString folderPrefix = folderToDelete + QLatin1Char('/');
    QSet<QString> listed(m_unfilteredImagePaths.cbegin(), m_unfilteredImagePaths.cend());
    listed.unite(QSet<QString>(m_imagePaths.cbegin(), m_imagePaths.cend()));
    for (const QString &path : std::as_const(listed)) {
        if (path.startsWith(folderPrefix)) {
            thumbs.append(ThumbnailCacheManager::cacheFilePath(
                cacheDir, path, FileStampIndex::resolve(m_fileStamps, path),
                isVideoFile(QLatin1Char('.') + QFileInfo(path).suffix())));
        }
    }

    stopVideoIfPlaying();
    releaseDisplayedDocument();   // otevřený soubor by na Windows složku zamkl
#ifdef Q_OS_WIN
    // Totéž čtení na pozadí (miniatury, přednačítání): složka by nešla do koše
    // a aplikace by kvůli vlastním souborům nabízela trvalé smazání.
    cancelContentLoading();
    suspendVideoThumbnails();
    QElapsedTimer releaseTimer;
    releaseTimer.start();
    m_thumbnailPanel->releaseFiles(2000);
    m_imageLoader->waitForDone(static_cast<int>(qMax<qint64>(0, 2000 - releaseTimer.elapsed())));
#endif

    bool permanently = false;
    if (!tryWithRetry([&] { return trashFile(folderToDelete); })) {
        permanently = true;
        // Typicky síťový disk bez koše, ale i zamčený soubor uvnitř — důvod
        // nezjistíme, proto ho netvrdit.
        const int result = QMessageBox::question(
            this, QString(),
            tr("Složku „%1“ se nepodařilo přesunout do koše (například síťový disk bez koše "
               "nebo soubor otevřený v jiném programu).\n\nSmazat ji TRVALE se vším obsahem, "
               "bez možnosti obnovy?").arg(shownName(QFileInfo(folderToDelete).fileName())),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (result != QMessageBox::Yes || !QDir(folderToDelete).removeRecursively()) {
            m_statusLabel->setText(result == QMessageBox::Yes
                ? tr("Složku „%1“ se nepodařilo smazat celou – část obsahu už může být pryč.")
                      .arg(shownName(folderToDelete))
                : tr("Složka „%1“ zůstala.").arg(shownName(folderToDelete)));
#ifdef Q_OS_WIN
            // Obnovit zastavené načítání (a po částečném smazání i výpis).
            const QString status = m_statusLabel->text();
            reloadCurrentFolder();
            QMessageBox::warning(this, tr("Smazat složku"), status);
#endif
            return;
        }
    }

    ThumbnailCacheManager::removeThumbnails(thumbs);
    forgetUndoTargets([&](const QString &path) { return path.startsWith(folderPrefix); });
    m_imageModified = false;   // smazáno i s obrázkem
    const QString deletedName = QFileInfo(folderToDelete).fileName();
    if (permanently && m_categoryManager) {
        m_categoryManager->unassignFolder(folderToDelete);
    }

    if (next.available && QDir(next.path).exists()) {
        if (nextIsSibling) {
            // Soused je ve STEJNÉM rodiči, jehož seznam jmen už máme — nabídnout
            // ho refreshFolderNavData() uvnitř loadFolder(), ať se na síti stejná
            // složka nečte podruhé.
            m_cachedSiblingsParent = parentPath;
            m_cachedParentSubfolderNames = parentNames;
            m_cachedParentSubfolderNames.removeAll(deletedName);
        }
        loadFolder(next.path);
        m_statusLabel->setText(tr("Složka „%1“ byla smazána.").arg(shownName(deletedName)));
        return;
    }

    // Není kam navigovat (žádný sourozenec ani rodič) — vyprázdnit stav
    // stejným způsobem jako při přepnutí na profil bez zapamatované složky.
    m_imagePaths.clear();
    m_unfilteredImagePaths.clear();
    m_categoryFilterIds.clear();
    m_currentIndex = -1;
    m_currentFolder.clear();
    m_imageView->clearImage();
    m_thumbnailPanel->loadImages({});
    updateCategoryFilterButtons();
    refreshFolderNavData();
    m_statusLabel->setText(tr("Složka „%1“ byla smazána. Žádná další složka k zobrazení.").arg(shownName(deletedName)));
}

bool MainWindow::releaseDisplayedDocument()
{
#ifdef Q_OS_WIN
    // Pustí rozpracované video a do konce operace nezačne další.
    suspendVideoThumbnails();
    scheduleVideoThumbnailResume();
    if (m_contentKind == contentstate::ContentKind::Pdf
        || m_contentKind == contentstate::ContentKind::AnimatedGif) {
        m_imageView->clearImage();
        return true;
    }
#endif
    return false;
}

bool MainWindow::stopVideoIfPlaying()
{
    // I čekající (odložené) spuštění — jinak by se video rozehrálo po přepnutí
    // složky či vzhledu skryté, se zvukem.
    m_videoSwitchTimer->stop();
    if (m_centralStack->currentWidget() != m_videoPlayer) {
        return false;
    }
    m_videoPlayer->stopQuietly();
    // stopQuietly() signál stopped nevyšle, takže zámek procházení po videu
    // spuštěném klávesou G (viz disableImageBrowsing) by zůstal napořád —
    // aplikace by se uzamkla (např. po D, snímku obrazovky nebo přepnutí profilu).
    if (m_browsingLocked) {
        enableImageBrowsing();
    }
    return true;
}

void MainWindow::removeImageFromList(int index, bool showNext)
{
    if (index < 0 || index >= m_imagePaths.size()) {
        return;
    }

    // Zastavit video, pokud se právě přehrává — aby se video nezastavilo až později
    stopVideoIfPlaying();

    if (m_scanRunning) {
        m_removedDuringScan.insert(m_imagePaths.at(index));
    }
    m_imagePaths.removeAt(index);
    m_thumbnailPanel->removeImage(index);

    if (m_imagePaths.isEmpty()) {
        m_currentIndex = -1;
        showEmptyContent(tr("Ve složce nebyly nalezeny žádné podporované soubory."));
        return;
    }

    if (!showNext) {
        return;   // hromadná operace — zobrazení dořeší showCurrentAfterRemoval()
    }

    int nextIndex = index;
    if (nextIndex >= m_imagePaths.size()) {
        nextIndex = m_imagePaths.size() - 1;
    }
    showImage(nextIndex);
}

QString MainWindow::editedFileIn(const QStringList &files) const
{
    const QString shown = m_imagePaths.value(m_currentIndex);
    return m_imageModified && files.contains(shown) ? shown : QString();
}

void MainWindow::showCurrentAfterRemoval(int anchorIndex, const QString &editedPath)
{
    if (m_imagePaths.isEmpty()) {
        return;   // prázdný stav už nastavil removeImageFromList
    }
    const bool inGrid = m_galleryGridActive && m_centralStack->currentWidget() == m_thumbnailPanel;
    const int index = qBound(0, anchorIndex, static_cast<int>(m_imagePaths.size()) - 1);
    const int editedIndex = static_cast<int>(m_imagePaths.indexOf(editedPath));
    if (editedIndex >= 0) {
        // Upravený soubor se odebrat nepodařilo — úpravy zůstávají, jen se přečísluje.
        m_currentIndex = editedIndex;
        m_thumbnailPanel->setCurrentIndex(inGrid ? index : editedIndex);
        updateStatus(editedPath);
        applyActionStates();
        return;
    }
    showImage(index);
    if (inGrid) {
        // Mazání z mřížky v ní zůstává; video by pod ní hrálo neviditelně.
        stopVideoIfPlaying();
        showGalleryGrid();
    }
}

// Soubor zmizel z disku mimo aplikaci: jen ho odebrat ze seznamu. Nedostupná
// složka (vypadlá síť) neznamená, že soubory nejsou.
bool MainWindow::dropMissingFile(const QString &path, const QSet<QString> &beforeAnchor,
                                 int &removedBeforeAnchor)
{
    const int index = static_cast<int>(m_imagePaths.indexOf(path));
    if (index < 0 || !QFileInfo(path).dir().exists()) {
        return false;
    }
    if (beforeAnchor.contains(path)) {
        ++removedBeforeAnchor;
    }
    removeImageFromList(index, /*showNext=*/false);
    return true;
}

void MainWindow::onUndoDelete()
{
    if (m_batchRunning) {
        return;   // probíhá hromadná operace (na macOS jde menu i přes dialog průběhu)
    }
    undoLastGroup(m_deleteHistory,
                  tr("Soubory ve složce Delete nenalezeny, byly zřejmě odstraněny externě."));
}

void MainWindow::updateRecycleButtonState()
{
    if (m_recycleAction) {
        m_recycleAction->setEnabled(!m_deleteHistory.isEmpty());
    }
    updateUndoActionState();
}

void MainWindow::cancelContentLoading()
{
    m_imageView->cancelPendingLoad();
    m_documentView->clear();
    m_cloudDownloader->cancel();
    m_officeConverter->cancelPending();
    m_imageLoader->skipPending();
    m_pendingDisplayPath.clear();
}

void MainWindow::showEmptyContent(const QString &message)
{
    // Prázdný stav musí zrušit VŠECHNO, co po předchozím obsahu zůstalo —
    // dřív se volalo jen clearImage(), takže při přechodu do prázdné složky
    // hrálo video dál, PDF toolbar zůstal viset se starými čísly stránek a
    // Uložit jako zůstalo aktivní jako mrtvé tlačítko.
    stopSlideshowIfRunning();
    if (stopVideoIfPlaying()) {
        scheduleVideoThumbnailResume();
    }
    cancelContentLoading();
    m_centralStack->setCurrentWidget(m_imageView);
    m_imageView->clearImage();
    m_imageModified = false;
    *m_latestStatus = ++m_statusToken;   // metadata posledního souboru už sem nepatří
    if (m_metadataPanel != nullptr) {
        m_metadataPanel->clearMetadata();
    }
    setFileStatus(message);
    setContentKind(contentstate::ContentKind::None);
}

void MainWindow::setContentKind(contentstate::ContentKind kind)
{
    m_contentKind = kind;
    if (kind != contentstate::ContentKind::Document
        && m_centralStack->currentWidget() == m_documentView) {
        m_documentView->clear();
        m_centralStack->setCurrentWidget(m_imageView);
    }
    applyActionStates();
}

void MainWindow::applyActionStates()
{
    contentstate::ContentStatus status;
    status.kind           = m_contentKind;
    status.modified       = m_imageModified;
    status.hasCurrentFile = m_currentIndex >= 0 && m_currentIndex < m_imagePaths.size();
    status.hasFiles       = !m_imagePaths.isEmpty();
    status.browsingLocked = m_browsingLocked;
    // Dokud se čeká na dekódování, ImageView ukazuje jen náhled z panelu.
    status.contentLoading = !m_pendingDisplayPath.isEmpty() || m_imageView->isLoadPending();

    const contentstate::ActionStates s = contentstate::deriveActionStates(status);

    if (m_previousImageAction)  m_previousImageAction->setEnabled(s.previous);
    if (m_nextImageAction)      m_nextImageAction->setEnabled(s.next);
    if (m_toggleSlideshowAction) m_toggleSlideshowAction->setEnabled(s.slideshow);
    if (m_rotateLeftAction)     m_rotateLeftAction->setEnabled(s.rotate);
    if (m_rotateRightAction)    m_rotateRightAction->setEnabled(s.rotate);
    if (m_cropAction)           m_cropAction->setEnabled(s.crop);
    if (m_saveAction)           m_saveAction->setEnabled(s.save);
    if (m_saveAsAction)         m_saveAsAction->setEnabled(s.saveAs);
    if (m_resizeAction)         m_resizeAction->setEnabled(s.resize);
    if (m_deletePictureAction)  m_deletePictureAction->setEnabled(s.deleteFile);
    if (m_renameImageAction)    m_renameImageAction->setEnabled(s.rename);

    // Tlačítka přesunu a štítků žijí v sekundárních toolbarech a jsou to
    // widgety, ne akce — stav se jim ale odvozuje ze stejné pravdy.
    for (QPushButton *btn : m_moveButtons) {
        btn->setEnabled(s.moveToFolder);
    }
    updateCategoryButtonStates();
    updateUndoActionState();

    updatePdfToolbarVisibility(s.pdfToolbar);
    if (m_fitControlsWidget) {
        m_fitControlsWidget->setVisible(s.fitControls);
    }
    if (!s.fitControls && m_zoomLabel) {
        m_zoomLabel->hide();
    }
}

bool MainWindow::saveImageToPath(const QString &targetPath, const QImage &image, int quality)
{
    const QImage img = image.isNull() ? m_imageView->displayedImage() : image;
    if (img.isNull()) {
        return false;
    }
    // Soubor musí mít formát, který říká jeho přípona (dřív se do .png, .webp
    // apod. zapisovala JPEG data). Formát, který Qt zapsat neumí (HEIC, GIF),
    // originál NEPŘEPÍŠE — nabídne se uložení jako JPEG/PNG.
    const QByteArray format = writableFormatForPath(targetPath);
    if (format.isEmpty()) {
        QMessageBox::warning(this, tr("Nelze uložit"),
            tr("Formát souboru %1 aplikace zapisovat neumí, originál zůstal beze změny. "
               "Použijte Uložit jako a vyberte jiný formát.").arg(shownName(QFileInfo(targetPath).fileName())));
        return false;
    }
    if (QFile::exists(targetPath) && QImageReader(targetPath).imageCount() > 1) {
        QMessageBox::warning(this, tr("Nelze uložit"),
            tr("Soubor %1 má více stránek nebo snímků a přepsáním by se ztratily. "
               "Použijte Uložit jako.").arg(shownName(QFileInfo(targetPath).fileName())));
        return false;
    }
    // U PNG by „kvalita“ 92 znamenala skoro žádnou kompresi.
    const int encoderQuality = format == "jpeg" ? (quality >= 0 ? quality : 92)
                               : format == "webp" ? quality : -1;
    // Dřívější podoba souboru nemá v cache zůstat; klíč se zjistí z ještě starého souboru.
    const bool existed = QFile::exists(targetPath);
    const QStringList thumbs = existed ? cachedThumbnails(targetPath) : QStringList();
    // Zápis přes dočasný soubor: při chybě (plný disk, přerušení) originál zůstane.
    if (!saveImageAtomically(format == "jpeg" ? flattenedOnWhite(img) : img, targetPath,
                             format.constData(), encoderQuality)) {
        QMessageBox::critical(this, tr("Chyba ukládání"),
            tr("Soubor se nepodařilo uložit:\n%1").arg(shownName(targetPath)));
        return false;
    }
    if (!existed) {
        forgetUndoTargets([&targetPath](const QString &path) { return path == targetPath; });
    }
    m_imageLoader->invalidate(targetPath);
    if (m_fileStamps) {
        m_fileStamps->remove(targetPath);
    }
    ThumbnailCacheManager::removeThumbnails(thumbs);
    m_thumbnailPanel->refreshThumbnail(targetPath);
    return true;
}

void MainWindow::onSaveImage()
{
    if (m_batchRunning) {
        return;   // na macOS jde nabídka i přes dialog průběhu
    }
    if (m_currentIndex < 0 || m_currentIndex >= m_imagePaths.size()) {
        return;
    }
    // Obranná pojistka — tlačítko je pro snímek vždy neaktivní (viz
    // deriveActionStates), ale "přepsat" cestu z m_imagePaths by u snímku
    // přepsalo cizí, náhodně otevřený soubor. Radši nikdy.
    if (isCapture()) {
        return;
    }
    stopSlideshowIfRunning();
    const QString currentPath = m_imagePaths.at(m_currentIndex);
    const QString fileName    = QFileInfo(currentPath).fileName();
    // Pod dialogy se může zobrazit jiný soubor — uloží se to, co bylo vidět teď.
    const QImage image = m_imageView->displayedImage();

    QMessageBox msgBox(this);
    msgBox.setWindowTitle(tr("Uložit"));
    msgBox.setText(tr("Jak chcete upravený obrázek uložit?"));
    msgBox.setInformativeText(
        tr("%1\n\nPřepsáním se ztratí údaje o fotografii (datum pořízení, poloha GPS).")
            .arg(shownName(fileName)));
    msgBox.setIcon(QMessageBox::Question);
    QPushButton *saveAsButton = msgBox.addButton(tr("Uložit jako…"), QMessageBox::AcceptRole);
    QPushButton *overwriteButton =
        msgBox.addButton(tr("Přepsat originál"), QMessageBox::DestructiveRole);
    msgBox.addButton(tr("Zrušit"), QMessageBox::RejectRole);
    msgBox.setDefaultButton(saveAsButton);
    msgBox.exec();

    // Během dialogu běží smyčka událostí — mohlo se zobrazit něco jiného.
    if (!m_imageModified || !m_pendingDisplayPath.isEmpty() || m_currentIndex < 0
        || m_currentIndex >= m_imagePaths.size() || m_imagePaths.at(m_currentIndex) != currentPath) {
        m_statusLabel->setText(tr("Obrázek se mezitím změnil – neuloženo."));
        return;
    }

    if (msgBox.clickedButton() == overwriteButton) {
        if (stillSameFile(currentPath) && saveImageToPath(currentPath, image)) {
            m_shownStamp = ImageLoader::cacheKey(currentPath);
            m_imageModified = false;
            applyActionStates();
        }
    } else if (msgBox.clickedButton() == saveAsButton) {
        const QString suffix = proposedSaveSuffix(currentPath, image);
        const QString targetPath =
            runSaveAsDialog(currentPath, suffix, proposedSaveBaseName(currentPath, suffix),
                            /*offerFormats=*/true);
        if (!targetPath.isEmpty() && !image.isNull() && saveImageToPath(targetPath, image)) {
            const QString targetDir = QFileInfo(targetPath).absolutePath();
            m_requestedFile = targetPath;
            m_imageModified = false;   // uloženo / smazáno
            loadFolder(targetDir);
        }
    }
}

void MainWindow::onSaveAsImage()
{
    if (m_batchRunning) {
        return;
    }
    const bool hasCurrentFile = m_currentIndex >= 0 && m_currentIndex < m_imagePaths.size();
    // Snímek jde uložit i BEZ otevřené složky (hned po startu aplikace) —
    // dřív se tu skončilo na chybějícím indexu a snímek nešel uložit vůbec.
    if (!hasCurrentFile && !isCapture()) {
        return;
    }
    stopSlideshowIfRunning();
    // Pod dialogem se může zobrazit jiný soubor — uloží se to, co bylo vidět teď.
    const QImage image = m_imageView->displayedImage();
    const QString currentPath = hasCurrentFile ? m_imagePaths.at(m_currentIndex) : QString();
    const QFileInfo currentInfo(currentPath);
    const QString suffix = QStringLiteral(".") + currentInfo.suffix();

    // !isCapture() — snímek se dá pořídit i nad přehrávaným videem (viz
    // onScreenshotCapture()); m_currentIndex pak dál ukazuje na cestu videa,
    // i když ImageView zobrazuje snímek. Bez téhle výjimky by se tu znovu
    // zkopíroval PŮVODNÍ VIDEOSOUBOR pod novým jménem místo uložení toho,
    // co je doopravdy zobrazené.
    if (!isCapture() && isVideoFile(suffix)) {
        // Video se neupravuje — Uložit jako je tu čistá duplikace souboru pod
        // novým názvem, ne re-enkódování přes ImageView (to u videa nic
        // nezobrazuje, viz deriveActionStates).
        const QString targetPath = runSaveAsDialog(currentPath, currentInfo.suffix());
        if (targetPath.isEmpty()) {
            return;
        }
        if (QFileInfo(targetPath) == currentInfo) {
            return;   // uložit sám do sebe = nic k dělání
        }
        const QStringList thumbs = QFile::exists(targetPath) ? cachedThumbnails(targetPath) : QStringList();
        if (!replaceByCopy(currentPath, targetPath)) {
            QMessageBox::critical(this, tr("Chyba ukládání"),
                tr("Soubor se nepodařilo uložit:\n%1").arg(shownName(targetPath)));
            return;
        }
        ThumbnailCacheManager::removeThumbnails(thumbs);
        m_requestedFile = targetPath;
        m_imageModified = false;   // uloženo / smazáno
        loadFolder(QFileInfo(targetPath).absolutePath());
        return;
    }

    // Snímek nemá žádný smysluplný "původní název" — currentPath je jen cesta
    // naposledy navigovaného souboru (viz komentář výše), ne soubor snímku.
    // Navrhnout místo toho název podle typu a času pořízení. ':' se v názvu
    // vynechává — na Windows je v souborech zakázaný znak.
    const QString outputSuffix = isCapture() ? QStringLiteral("png")
                                             : proposedSaveSuffix(currentPath, image);
    const QString defaultBaseName = isCapture()
        ? tr("Snímek %1").arg(
              QDateTime::currentDateTime().toString(QStringLiteral("HH-mm dd.MM.yyyy")))
        : proposedSaveBaseName(currentPath, outputSuffix);

    const QString targetPath = runSaveAsDialog(currentPath, outputSuffix, defaultBaseName,
                                               /*offerFormats=*/true);
    if (!targetPath.isEmpty() && !image.isNull() && saveImageToPath(targetPath, image)) {
        const QString targetDir = QFileInfo(targetPath).absolutePath();
        m_requestedFile = targetPath;
        m_imageModified = false;   // uloženo / smazáno
        loadFolder(targetDir);
    }
}

void MainWindow::onResizeImage()
{
    if (m_batchRunning) {
        return;
    }
    const QImage displayed = m_imageView->displayedImage();
    if (displayed.isNull()) {
        return;
    }
    const bool hasCurrentFile = m_currentIndex >= 0 && m_currentIndex < m_imagePaths.size();
    const bool capture = isCapture();
    if (!hasCurrentFile && !capture) {
        return;
    }
    stopSlideshowIfRunning();
    const QString currentPath = hasCurrentFile ? m_imagePaths.at(m_currentIndex) : QString();
    const QString displayedStamp = m_shownStamp;

    // "Beze změny formátu" (a tím i přepsání originálu) je jen pro soubor, jehož
    // formát umíme zapsat — HEIC apod. by se přepsal jiným formátem.
    const QString sameSuffix = capture || writableFormatForPath(currentPath).isEmpty()
        ? QString() : QFileInfo(currentPath).suffix();

    ResizeDialog dlg(displayed.size(), sameSuffix, !capture, this);
    if (dlg.exec() != QDialog::Accepted) {
        return;
    }

    const QSize size = dlg.targetSize();
    const QString suffix = dlg.outputSuffix();
    QString targetPath;
    if (dlg.overwriteRequested()) {
        const bool confirmed = QMessageBox::question(
            this, tr("Přepsat originál"),
            tr("Přepsat soubor %1 obrázkem o rozměru %2 × %3 px?\n\nPřepsáním se ztratí údaje "
               "o fotografii (datum pořízení, poloha GPS).")
                .arg(shownName(QFileInfo(currentPath).fileName()), QString::number(size.width()),
                     QString::number(size.height())),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
        // Během dialogů běží smyčka událostí — mohlo se zobrazit něco jiného.
        if (!confirmed || !m_pendingDisplayPath.isEmpty() || m_currentIndex < 0
            || m_currentIndex >= m_imagePaths.size()
            || m_imagePaths.at(m_currentIndex) != currentPath) {
            return;
        }
        // Změněný soubor se pod dialogem mohl znovu načíst — displayed je pak starší než on.
        if (m_shownStamp != displayedStamp) {
            QMessageBox::warning(this, tr("Nelze přepsat"),
                tr("Soubor %1 se mezitím na disku změnil a zobrazil se znovu. Zkontrolujte ho "
                   "a změnu velikosti zopakujte.").arg(shownName(QFileInfo(currentPath).fileName())));
            return;
        }
        if (!stillSameFile(currentPath)) {
            return;
        }
        targetPath = currentPath;
    } else {
        const QString baseName = capture
            ? tr("Snímek %1").arg(
                  QDateTime::currentDateTime().toString(QStringLiteral("HH-mm dd.MM.yyyy")))
            : QStringLiteral("%1_%2x%3").arg(QFileInfo(currentPath).completeBaseName())
                  .arg(size.width()).arg(size.height());
        targetPath = runSaveAsDialog(currentPath, suffix, baseName);
        if (targetPath.isEmpty()) {
            return;
        }
    }

    QImage result;
    {
        QGuiApplication::setOverrideCursor(Qt::WaitCursor);
        result = resizedImage(displayed, size);
        if (writableFormatForPath(targetPath) == "jpeg") {
            result = flattenedOnWhite(result);
        }
        QGuiApplication::restoreOverrideCursor();
    }
    if (result.isNull()) {
        QMessageBox::critical(this, tr("Chyba"),
            tr("Obrázek se nepodařilo zmenšit/zvětšit na %1 × %2 px (nedostatek paměti?).")
                .arg(size.width()).arg(size.height()));
        return;
    }
    if (!saveImageToPath(targetPath, result, dlg.quality())) {
        return;
    }
    m_requestedFile = targetPath;
    m_imageModified = false;   // uloženo / smazáno
    loadFolder(QFileInfo(targetPath).absolutePath());
}

} // namespace pictureviewer
