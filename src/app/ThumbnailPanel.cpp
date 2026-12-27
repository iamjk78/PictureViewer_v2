#include "app/ThumbnailPanel.hpp"
#include "core/DisplayName.hpp"
#include "core/DiagLog.hpp"

#include "core/ImageFormats.hpp"
#include "core/SystemThumbnail.hpp"
#include "workers/ThumbnailWorker.hpp"

#include <QFileInfo>
#include <QGuiApplication>
#include <QHash>
#include <QIcon>
#include <QImage>
#include <QListWidgetItem>
#include <QPainter>
#include <QPixmap>
#include <QSize>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QKeyEvent>
#include <QResizeEvent>
#include <QScrollBar>
#include <QShowEvent>
#include <QThreadPool>
#include <QTimer>
#include <algorithm>

namespace {

constexpr int kHasThumbnailRole = Qt::UserRole + 1;   // má skutečnou miniaturu, ne zástupnou ikonu
constexpr int kReleasableRole = Qt::UserRole + 2;     // miniatura je v diskové cache, ikona jde uvolnit

constexpr int kThumbnailSize = 96;

// Ikony se drží do této vzdálenosti (v obrazovkách) od viditelné oblasti…
constexpr int kKeepScreens = 3;
// …a kolem aktuální položky: hlavní okno je ukazuje, než se obrázek dekóduje.
constexpr int kKeepAroundCurrent = 2;

class CenteredIconDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QVariant data = index.data(Qt::DecorationRole);
        if (data.isNull()) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }

        QIcon icon = qvariant_cast<QIcon>(data);
        // Požádat o pixmapu v menší velikosti (72px) a pak ji sami škálujeme
        // Tím zabráníme Qt v deformaci aspect ratio
        const int maxSize = option.decorationSize.width();
        QPixmap pixmap = icon.pixmap(maxSize);

        if (pixmap.isNull()) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }

        painter->fillRect(option.rect, option.palette.base());
        if (option.state & QStyle::State_Selected) {
            painter->fillRect(option.rect, option.palette.highlight());
        }

        if (pixmap.width() > maxSize || pixmap.height() > maxSize) {
            pixmap = pixmap.scaledToWidth(maxSize, Qt::SmoothTransformation);
            if (pixmap.height() > maxSize) {
                pixmap = pixmap.scaledToHeight(maxSize, Qt::SmoothTransformation);
            }
        }

        // Vycentrovat pixmapu v buňce
        QRect iconRect(QPoint(0, 0), pixmap.size());
        iconRect.moveCenter(option.rect.center());
        painter->drawPixmap(iconRect, pixmap);
    }
};

} // namespace

namespace pictureviewer {

ThumbnailPanel::ThumbnailPanel(QWidget *parent)
    : QListWidget(parent)
    , m_generation(0)
{
    setIconSize(QSize(kThumbnailSize, kThumbnailSize));
    setSortingEnabled(false);
    setMovement(QListWidget::Static);
    // Ctrl/Shift+klik umožňuje vybrat více položek pro hromadný přesun.
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setUniformItemSizes(true);  // Zpět povoleno - size hint zabraňuje přesahu
    setItemDelegate(new CenteredIconDelegate(this));
    setStyleSheet(
        "QListWidget { background-color: #2b2b2b; border: none; }"
        "QListWidget::item:selected { background-color: #0d6efd; }"
    );
    setDisplayMode(DisplayMode::Vertical);
    connect(this, &QListWidget::itemClicked, this, &ThumbnailPanel::onItemClicked);

    m_playIcon = style()->standardIcon(QStyle::SP_MediaPlay);
    m_thumbPool.setMaxThreadCount(kThumbnailThreads);
    m_largePool.setMaxThreadCount(2);
    m_claims = QSharedPointer<ThumbnailClaims>::create();

    // Zahřívání cache: jedno vlákno, nízká priorita, ať nebere výkon ani
    // pásmo tomu, co uživatel právě dělá.
    m_warmPool.setMaxThreadCount(1);
    m_warmPool.setThreadPriority(QThread::LowPriority);
    m_idleTimer = new QTimer(this);
    m_idleTimer->setSingleShot(true);
    connect(m_idleTimer, &QTimer::timeout, this, [this] {
        m_idleReady = true;
        maybeStartWarmup();
    });
    m_progressTimer = new QTimer(this);
    connect(m_progressTimer, &QTimer::timeout, this, &ThumbnailPanel::updateWarmupProgress);
    m_videoIdleTimer = new QTimer(this);
    m_videoIdleTimer->setSingleShot(true);
    connect(m_videoIdleTimer, &QTimer::timeout, this, [this] {
        m_videoIdleReady = true;
        maybeStartVideoWarmup();
    });

    // Přepočet potřebných miniatur se pouští s krátkým zpožděním a nejvýše
    // jednou za interval (viz scheduleThumbnailUpdate()) — při plynulém
    // posouvání tak vzniká práce průběžně, ale ne při každém pixelu.
    m_updateTimer = new QTimer(this);
    m_updateTimer->setSingleShot(true);
    m_updateTimer->setInterval(100);
    connect(m_updateTimer, &QTimer::timeout, this, &ThumbnailPanel::updateWantedThumbnails);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { scheduleThumbnailUpdate(); });
    connect(horizontalScrollBar(), &QScrollBar::valueChanged, this, [this] { scheduleThumbnailUpdate(); });
}

void ThumbnailPanel::setDiskCache(bool enabled, const QString &cacheDir)
{
    m_diskCacheEnabled = enabled;
    m_diskCacheDir = cacheDir;
}

void ThumbnailPanel::setDisplayMode(DisplayMode mode)
{
    m_displayMode = mode;

    // Zrušit případné pevné rozměry z předchozího režimu
    setMinimumSize(0, 0);
    setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);

    switch (mode) {
    case DisplayMode::Vertical:
        setViewMode(QListWidget::ListMode);
        setFlow(QListWidget::TopToBottom);
        setWrapping(false);
        setResizeMode(QListWidget::Adjust);
        setSpacing(8);
        // Šířka je volná — uživatel ji táhne za pravý okraj docku.
        // Miniatury se přizpůsobí v resizeEvent.
        setMinimumWidth(32 + 24);
        setMaximumWidth(256 + 24);
        break;
    case DisplayMode::Horizontal:
        setViewMode(QListWidget::ListMode);
        setFlow(QListWidget::LeftToRight);
        setWrapping(false);
        setResizeMode(QListWidget::Adjust);
        setSpacing(8);
        setFixedHeight(kThumbnailSize + 24);
        break;
    case DisplayMode::Grid:
        setViewMode(QListWidget::IconMode);
        setFlow(QListWidget::LeftToRight);
        setWrapping(true);
        setResizeMode(QListWidget::Adjust);
        setSpacing(12);
        break;
    }
}

ThumbnailPanel::~ThumbnailPanel()
{
    // MainWindow::closeEvent() calls shutdown() + waitForWorkers() before Qt
    // destroys child widgets, so by the time we reach here the worker is
    // guaranteed to have stopped. The call below is a defensive fallback for
    // cases where ThumbnailPanel is used outside of MainWindow.
    shutdown();
}

void ThumbnailPanel::shutdown()
{
    m_shuttingDown = true;
    m_updateTimer->stop();
    m_idleTimer->stop();
    m_videoIdleTimer->stop();
    m_pendingThumbs.clear();
    m_largePending.clear();
    cancelActiveWorkers();
}

bool ThumbnailPanel::waitForWorkers(int ms)
{
    QElapsedTimer timer;
    timer.start();
    const bool thumbsDone = m_thumbPool.waitForDone(ms);
    const auto remaining = [&] { return static_cast<int>(qMax<qint64>(0, ms - timer.elapsed())); };
    const bool largeDone = m_largePool.waitForDone(remaining());
    const bool warmDone = m_warmPool.waitForDone(remaining());
    return thumbsDone && largeDone && warmDone;
}

void ThumbnailPanel::cancelActiveWorkers()
{
    if (m_activeCount > 0 || m_largeActive || m_warmControl) {
        diag::log(QStringLiteral("ThumbnailPanel: ruším workery — popředí %1, zahřívání %2")
                      .arg(m_activeCount)
                      .arg(m_warmControl ? QStringLiteral("běží") : QStringLiteral("neběží")));
    }
    // Workery se nijak neodpojují ani neukazují — jen se jim přes sdílené řízení
    // řekne, ať skončí. Jejich případná pozdní zpětná volání se v UI zahodí
    // podle generace (viz onForegroundWorkerFinished / onWarmWorkerFinished).
    m_foregroundControl->cancelled = true;
    m_foregroundControl = QSharedPointer<WorkerControl>::create();
    m_activeCount = 0;
    m_largeActive = false;
    if (m_warmControl) {
        m_warmControl->cancelled = true;
        m_warmControl.reset();
    }
    m_videoWarmupActive = false;
}

void ThumbnailPanel::loadImages(const QStringList &paths)
{
    if (m_shuttingDown) {
        return;
    }

    diag::log(QStringLiteral("ThumbnailPanel::loadImages: %1 položek (dosavadní generace %2, popředí %3, zahřívání %4)")
                  .arg(paths.size()).arg(m_generation).arg(m_activeCount)
                  .arg(m_warmControl ? QStringLiteral("běží") : QStringLiteral("neběží")));

    cancelActiveWorkers();
    m_pendingThumbs.clear();
    m_largePending.clear();
    m_claims = QSharedPointer<ThumbnailClaims>::create();   // nový seznam = nová evidence
    m_lastWantedVideos.clear();
    m_visibleVideos.clear();
    m_warmVideoTail.clear();
    m_warmPrepared = false;
    m_idleReady = false;
    m_videoIdleReady = false;
    m_videoTailPrepared = false;

    ++m_generation;
    m_pathToItem.clear();
    clear();
    m_imageItemCount = 0;
    m_videoItemCount = 0;
    m_warmSkipped = 0;
    m_videosHandled.clear();
    m_progressWasActive = false;
    diag::thumb().reset();
    m_doneCount = 0;
    m_statsTimer.start();

    addImageItems(paths);
    updateWarmupProgress();   // nový seznam → ukazatel průběhu se schová

    // Miniatury nejsou potřeba hned pro všechny — jen pro viditelné (viz
    // updateWantedThumbnails()). Rozložení se ustálí až v event loopě, proto
    // odloženě.
    scheduleThumbnailUpdate();
}

void ThumbnailPanel::addImageItems(const QStringList &paths)
{
    // Bez překreslování po každé položce — u tisíců souborů by to trvalo sekundy.
    setUpdatesEnabled(false);
    m_pathToItem.reserve(m_pathToItem.size() + static_cast<qsizetype>(paths.size()));
    for (const QString &path : paths) {
        auto *item = new QListWidgetItem();
        item->setToolTip(shownName(path.section('/', -1)));
        item->setData(Qt::UserRole, path);
        item->setTextAlignment(Qt::AlignCenter);
        item->setSizeHint(QSize(m_thumbSize, m_thumbSize));

        const QString suffix = QStringLiteral(".") + QFileInfo(path).suffix();
        item->setIcon(placeholderIcon(suffix));
        countItem(path, 1);

        addItem(item);
        m_pathToItem.insert(path, item);
    }
    setUpdatesEnabled(true);
}

QIcon ThumbnailPanel::placeholderIcon(const QString &suffix)
{
    if (isVideoFile(suffix)) {
        return m_playIcon;
    }
    return isViewableDocument(suffix) ? documentIcon(suffix) : QIcon();
}

QIcon ThumbnailPanel::documentIcon(const QString &suffix)
{
    const QString key = suffix.mid(1).toUpper();
    auto it = m_documentIcons.constFind(key);
    if (it != m_documentIcons.constEnd()) {
        return it.value();
    }
    QPixmap pixmap(72, 96);
    pixmap.fill(QColor(0xe8, 0xe8, 0xe8));
    QPainter painter(&pixmap);
    QFont font = painter.font();
    font.setPixelSize(17);
    font.setBold(true);
    painter.setFont(font);
    painter.setPen(QColor(0x30, 0x30, 0x30));
    painter.drawText(pixmap.rect(), Qt::AlignCenter, key);
    painter.end();
    return *m_documentIcons.insert(key, QIcon(pixmap));
}

void ThumbnailPanel::countItem(const QString &path, int delta)
{
    const QString suffix = QStringLiteral(".") + QFileInfo(path).suffix();
    if (isVideoFile(suffix)) {
        m_videoItemCount = qMax(0, m_videoItemCount + delta);
    } else if (!isOfficeFile(suffix) || hasSystemThumbnail(suffix)) {
        m_imageItemCount = qMax(0, m_imageItemCount + delta);
    }
}

QString ThumbnailPanel::warmupStateForTesting() const
{
    return QStringLiteral("idleReady=%1 videoIdleReady=%2 warmPrepared=%3 videoTailPrepared=%4 videoWarmupActive=%5 "
                          "active=%6 pending=%7 warmControl=%8 viewerBusy=%9 scanRunning=%10 diskCache=%11 visibleVideos=%12 tail=%13")
        .arg(m_idleReady).arg(m_videoIdleReady).arg(m_warmPrepared).arg(m_videoTailPrepared)
        .arg(m_videoWarmupActive).arg(m_activeCount).arg(m_pendingThumbs.size())
        .arg(!m_warmControl.isNull()).arg(m_viewerBusy).arg(m_scanRunning)
        .arg(m_diskCacheEnabled).arg(m_visibleVideos.size()).arg(m_warmVideoTail.size());
}

void ThumbnailPanel::setProgressTimingForTesting(int showDelayMs, int intervalMs)
{
    m_progressShowDelayMs = showDelayMs;
    m_progressIntervalMs = intervalMs;
}

void ThumbnailPanel::noteVideoHandled(int generation, const QString &path)
{
    if (generation != m_generation || path.isEmpty()) {
        return;
    }
    m_videosHandled.insert(path);
}

void ThumbnailPanel::updateWarmupProgress()
{
    WarmupProgress p;
    if (diskCacheUsable() && count() > 0 && !m_shuttingDown) {
        p.imagesActive = !m_warmControl.isNull();
        p.imagesTotal = m_imageItemCount;
        if (p.imagesActive) {
            p.imagesDone = qMin(p.imagesTotal, m_warmSkipped + m_warmControl->processed.load());
        }
        p.videosTotal = m_videoItemCount;
        p.videosDone = qMin(p.videosTotal, static_cast<int>(m_videosHandled.size()));
        p.videosActive = m_videoTailPrepared && p.videosDone < p.videosTotal;

        const bool imagesRunning = p.imagesActive && m_idleReady && !m_viewerBusy && !m_scanRunning;
        const bool videosRunning = p.videosActive && m_videoWarmupActive;
        p.paused = !imagesRunning && !videosRunning;
    }

    const bool active = p.imagesActive || p.videosActive;
    if (active && !m_progressWasActive) {
        m_progressActiveFor.start();
    }
    m_progressWasActive = active;
    // Krátké zahřívání (typicky vše už v cache) se neukazuje, ať ukazatel neblikne.
    p.visible = active && m_progressActiveFor.elapsed() >= m_progressShowDelayMs;
    if (!p.visible) {
        p = WarmupProgress{};
    }
    if (!active) {
        m_progressTimer->stop();
    }
    if (p != m_lastProgress) {
        m_lastProgress = p;
        emit warmupProgressChanged(p);
    }
}

void ThumbnailPanel::appendImages(const QStringList &paths)
{
    if (m_shuttingDown || paths.isEmpty()) {
        return;
    }
    addImageItems(paths);
    scheduleThumbnailUpdate();
}

void ThumbnailPanel::scheduleThumbnailUpdate()
{
    if (m_shuttingDown || m_updateTimer == nullptr) {
        return;
    }
    noteActivity();
    // Nerestartovat běžící timer: při souvislém posouvání se přepočet pustí
    // pravidelně každých ~100 ms, a poslední událost tak vždy dostane svůj
    // vlastní přepočet.
    if (!m_updateTimer->isActive()) {
        m_updateTimer->start();
    }
}

void ThumbnailPanel::updateWantedThumbnails()
{
    if (m_shuttingDown) {
        return;
    }

    struct Candidate {
        int row;
        bool visible;
    };
    QList<Candidate> images;
    QList<Candidate> videos;

    // Skrytý panel (dock zavřený, Galerie zrovna ukazuje obrázek…) nic
    // nepotřebuje — miniatury se dogenerují, až se zase zobrazí (showEvent).
    if (viewport()->isVisible() && count() > 0) {
        const QRect vp = viewport()->rect();
        // Okolí jen ve směru posouvání: ve sloupci/mřížce nahoru a dolů, ve
        // filmovém pásu doleva a doprava. Půl obrazovky stačí, aby při
        // pomalém posunu bylo co ukázat, a zbytečně se nečte víc.
        const bool horizontalStrip = displayMode() == DisplayMode::Horizontal;
        const QRect area = horizontalStrip
            ? vp.adjusted(-vp.width() / 2, 0, vp.width() / 2, 0)
            : vp.adjusted(0, -vp.height() / 2, 0, vp.height() / 2);
        const QRect keep = horizontalStrip
            ? vp.adjusted(-kKeepScreens * vp.width(), 0, kKeepScreens * vp.width(), 0)
            : vp.adjusted(0, -kKeepScreens * vp.height(), 0, kKeepScreens * vp.height());
        const bool canRelease = diskCacheUsable();
        const int current = currentRow();
        // Uvolnit až po průchodu: změna ikony zneplatní rozložení a visualItemRect()
        // by ho pak pro každou položku počítal celé znovu.
        QList<QListWidgetItem *> farItems;

        for (int row = 0; row < count(); ++row) {
            QListWidgetItem *it = item(row);
            const QRect r = visualItemRect(it);
            if (!r.intersects(area)) {
                if (canRelease && !r.intersects(keep) && qAbs(row - current) > kKeepAroundCurrent
                    && it->data(kReleasableRole).toBool()) {
                    farItems.append(it);
                }
                continue;
            }
            const QString path = it->data(Qt::UserRole).toString();
            const QString suffix = QStringLiteral(".") + QFileInfo(path).suffix();
            if (isOfficeFile(suffix) && !hasSystemThumbnail(suffix)) {
                continue;
            }
            const bool isVideo = isVideoFile(QStringLiteral(".") + QFileInfo(path).suffix());
            (isVideo ? videos : images).append({row, r.intersects(vp)});
        }
        for (QListWidgetItem *farItem : std::as_const(farItems)) {
            releaseThumbnail(farItem);
        }
    }

    // Střed viditelné oblasti — od něj se řadí priorita (nejdřív to, na co se
    // uživatel právě dívá).
    int minVisible = -1;
    int maxVisible = -1;
    for (const QList<Candidate> *list : {&images, &videos}) {
        for (const Candidate &c : *list) {
            if (c.visible) {
                minVisible = minVisible < 0 ? c.row : qMin(minVisible, c.row);
                maxVisible = qMax(maxVisible, c.row);
            }
        }
    }
    const int centerRow = minVisible >= 0 ? (minVisible + maxVisible) / 2 : currentRow();
    m_centerRow = qMax(0, centerRow);

    auto byPriority = [centerRow](const Candidate &a, const Candidate &b) {
        if (a.visible != b.visible) {
            return a.visible;   // viditelné před okolím
        }
        return qAbs(a.row - centerRow) < qAbs(b.row - centerRow);
    };
    std::sort(images.begin(), images.end(), byPriority);
    std::sort(videos.begin(), videos.end(), byPriority);

    m_pendingThumbs.clear();
    QStringList wantedLarge;
    for (const Candidate &c : images) {
        const QString path = item(c.row)->data(Qt::UserRole).toString();
        if (!m_claims->contains(path)) {
            m_pendingThumbs.append(path);
        } else if (m_largePending.removeOne(path)) {
            wantedLarge.append(path);
        }
    }
    for (const QString &path : std::as_const(m_largePending)) {
        m_claims->release(path);   // odjelo z dohledu dřív, než na něj došlo
    }
    m_largePending = wantedLarge;

    QStringList wantedVideos;
    for (const Candidate &c : videos) {
        // Hotové už generátor nepotřebuje; uvolněné mu vydá znovu z cache.
        if (!item(c.row)->data(kHasThumbnailRole).toBool()) {
            wantedVideos.append(item(c.row)->data(Qt::UserRole).toString());
        }
    }
    m_visibleVideos = wantedVideos;
    emitWantedVideos();

    dispatchThumbnails();
}

void ThumbnailPanel::dispatchThumbnails()
{
    while (!m_shuttingDown && m_activeCount < kThumbnailThreads && !m_pendingThumbs.isEmpty()) {
        const QString path = m_pendingThumbs.takeFirst();
        if (itemForPath(path) == nullptr || !m_claims->claim(path)) {
            continue;   // mezitím smazáno, nebo už zpracováno
        }
        ++m_activeCount;
        startThumbnailWorker(path, false);
    }
    while (!m_shuttingDown && !m_largeActive && !m_largePending.isEmpty()) {
        const QString path = m_largePending.takeFirst();
        if (itemForPath(path) == nullptr || !m_claims->contains(path)) {
            continue;   // mezitím smazáno nebo přejmenováno
        }
        m_largeActive = true;
        startThumbnailWorker(path, true);
    }
}

void ThumbnailPanel::startThumbnailWorker(const QString &path, bool large)
{
    const int generation = m_generation;
    const quint64 workerId = ++m_nextWorkerId;
    // Worker je obyčejný QRunnable (pool ho sám smaže) a nic o něm si panel
    // nepamatuje — ani ukazatel, ani spojení. Výsledky vrací zpětnými
    // voláními z vlákna workeru, která je jen předají do UI vlákna;
    // QPointer zajistí, že se po zničení panelu nic nedoručí.
    auto *worker = new ThumbnailWorker(QStringList{path}, m_diskCacheEnabled, m_diskCacheDir,
                                       m_foregroundControl);
    worker->setFileStamps(m_stamps);
    QPointer<ThumbnailPanel> self(this);
    worker->setCallbacks(
        [self, generation](const QString &thumbPath, const QImage &image) {
            if (!self) {
                return;
            }
            QMetaObject::invokeMethod(self.data(), [self, generation, thumbPath, image] {
                if (self) {
                    self->onThumbnailReady(generation, thumbPath, image);
                }
            }, Qt::QueuedConnection);
        },
        [self, generation, workerId, path, large] {
            if (!self) {
                return;
            }
            QMetaObject::invokeMethod(self.data(), [self, generation, workerId, path, large] {
                if (self) {
                    self->onForegroundWorkerFinished(generation, workerId, path, large);
                }
            }, Qt::QueuedConnection);
        });
    if (!large) {
        worker->setPostponeLarge([self, generation](const QString &largePath) {
            if (!self) {
                return;
            }
            QMetaObject::invokeMethod(self.data(), [self, generation, largePath] {
                if (self) {
                    self->onLargeImagePostponed(generation, largePath);
                }
            }, Qt::QueuedConnection);
        });
    }
    diag::log(QStringLiteral("miniatura popředí START #%1 %2 (generace %3%4)")
                  .arg(workerId).arg(QFileInfo(path).fileName()).arg(generation)
                  .arg(large ? QStringLiteral(", velký obrázek") : QString()));
    (large ? m_largePool : m_thumbPool).start(worker);
}

void ThumbnailPanel::onLargeImagePostponed(int generation, const QString &path)
{
    if (generation != m_generation || m_shuttingDown || !m_claims->contains(path)
        || m_largePending.contains(path)) {
        return;
    }
    m_largePending.append(path);
    dispatchThumbnails();
}

void ThumbnailPanel::onForegroundWorkerFinished(int generation, quint64 workerId, const QString &path,
                                                bool large)
{
    diag::log(QStringLiteral("miniatura popředí HOTOVO #%1 %2 (generace volání %3, aktuální %4, položka v panelu: %5)")
                  .arg(workerId).arg(QFileInfo(path).fileName()).arg(generation).arg(m_generation)
                  .arg(itemForPath(path) != nullptr ? QStringLiteral("ano") : QStringLiteral("NE")));
    // Zpráva ze zrušené/nahrazené generace: počítadlo se při zrušení vynulovalo
    // (cancelActiveWorkers), takže se nic nesnižuje ani nedispatchuje.
    if (generation != m_generation) {
        return;
    }
    if (large) {
        m_largeActive = false;
    } else {
        m_activeCount = qMax(0, m_activeCount - 1);
        ++m_doneCount;
    }
    dispatchThumbnails();
    if (!foregroundBusy()) {
        diag::log(diag::thumbSummary(m_doneCount, m_statsTimer.elapsed()));
    }
    maybeStartWarmup();   // popředí dojelo — případně navázat zahříváním
    maybeStartVideoWarmup();   // dtto pro videa (sama si ohlídá všechny podmínky)
}

void ThumbnailPanel::onWarmWorkerFinished(int generation, const QSharedPointer<WorkerControl> &control)
{
    diag::log(QStringLiteral("zahřívání: dokončení dávky doručeno v UI (generace volání %1, aktuální %2)")
                  .arg(generation).arg(m_generation));
    if (control == m_warmControl && generation == m_generation) {
        m_warmControl.reset();
        updateWarmupProgress();
        maybeStartVideoWarmup();   // obrázky hotové — na řadě videa (pokud je klid)
    }
}

void ThumbnailPanel::setWarmupTimingForTesting(int idleMs, int throttleMs, int videoIdleMs)
{
    m_warmupIdleMs = idleMs;
    m_warmupThrottleMs = throttleMs;
    m_videoWarmupIdleMs = videoIdleMs >= 0 ? videoIdleMs : idleMs;
}

void ThumbnailPanel::setViewerBusy(bool busy)
{
    m_viewerBusy = busy;
    // Ať busy začíná, nebo končí, doba klidu se odměřuje znovu od teď.
    noteActivity();
}

void ThumbnailPanel::setScanRunning(bool running)
{
    m_scanRunning = running;
    noteActivity();   // po skončení skenu se klid odměřuje znovu od teď
}

void ThumbnailPanel::noteActivity()
{
    // Cokoli, co uživatel dělá, má přednost před zahříváním: pozastavit worker
    // na pozadí a videa vrátit jen na viditelná (rozdělané video z ocasu se
    // zruší). Klid se odměřuje znovu.
    if (m_idleTimer == nullptr || m_videoIdleTimer == nullptr) {
        return;
    }
    m_idleReady = false;
    m_videoIdleReady = false;
    if (m_warmControl) {
        m_warmControl->paused = true;
    }
    if (m_videoWarmupActive) {
        m_videoWarmupActive = false;
        emitWantedVideos();
    }
    m_idleTimer->start(m_warmupIdleMs);
    m_videoIdleTimer->start(m_videoWarmupIdleMs);
}

void ThumbnailPanel::maybeStartWarmup()
{
    if (m_shuttingDown || !m_idleReady || m_viewerBusy || m_scanRunning || count() == 0) {
        return;
    }
    // Popředí (viditelné miniatury) má přednost — zahřívání navazuje, až dojede.
    if (foregroundBusy()) {
        return;
    }

    if (m_warmPrepared) {
        // Už sestaveno dřív a přerušeno aktivitou uživatele — jen navázat.
        if (m_warmControl) {
            m_warmControl->paused = false;
        } else {
            // Obrázky jsou hotové a nic jiného videa nespustí (jejich časovač klidu
            // mohl vypršet, zatímco popředí ještě pracovalo) — zkusit je teď.
            maybeStartVideoWarmup();
        }
        return;
    }
    m_warmPrepared = true;

    // Bez použitelné diskové cache by zahřívání nemělo smysl (nic by se
    // neuložilo) a jen zbytečně četlo ze sítě.
    if (!diskCacheUsable()) {
        return;
    }

    // Od středu (kde uživatel je) směrem k okrajům. Viditelné obrázky už má
    // popředí (claims).
    QList<QPair<int, QString>> images;
    for (int row = 0; row < count(); ++row) {
        const QString path = item(row)->data(Qt::UserRole).toString();
        const QString suffix = QStringLiteral(".") + QFileInfo(path).suffix();
        if (!isVideoFile(suffix) && (!isOfficeFile(suffix) || hasSystemThumbnail(suffix))
            && !m_claims->contains(path)) {
            images.append({qAbs(row - m_centerRow), path});
        }
    }
    std::sort(images.begin(), images.end(),
              [](const QPair<int, QString> &a, const QPair<int, QString> &b) { return a.first < b.first; });
    QStringList remaining;
    for (const auto &entry : std::as_const(images)) {
        remaining.append(entry.second);
    }
    if (remaining.isEmpty()) {
        maybeStartVideoWarmup();   // není co zahřívat u obrázků — případně rovnou videa
        return;
    }

    m_warmControl = QSharedPointer<WorkerControl>::create();
    const QSharedPointer<WorkerControl> control = m_warmControl;
    auto *worker = new ThumbnailWorker(remaining, m_diskCacheEnabled, m_diskCacheDir, control);
    worker->setCacheOnly(m_claims, m_warmupThrottleMs);
    worker->setFileStamps(m_stamps);
    const int generation = m_generation;
    QPointer<ThumbnailPanel> self(this);
    worker->setCallbacks({}, [self, generation, control] {
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(self.data(), [self, generation, control] {
            if (self) {
                self->onWarmWorkerFinished(generation, control);
            }
        }, Qt::QueuedConnection);
    });
    m_warmSkipped = m_imageItemCount - static_cast<int>(remaining.size());
    m_warmPool.start(worker);
    m_progressTimer->start(m_progressIntervalMs);
    updateWarmupProgress();
}

void ThumbnailPanel::maybeStartVideoWarmup()
{
    // Videa jsou zdaleka nejtěžší (desítky MB po síti na jednu miniaturu), proto
    // jen v PLNÉM klidu a až po obrázcích: klid ≥ kVideoWarmupIdleMs, nic
    // se nenačítá, popředí nemá práci a zahřívání obrázků skončilo.
    if (m_shuttingDown || !m_videoIdleReady || m_viewerBusy || m_scanRunning || count() == 0
        || m_videoWarmupActive) {
        return;
    }
    if (foregroundBusy() || !m_warmControl.isNull()) {
        return;
    }
    // Zahřívání obrázků se musí nejdřív vyhodnotit (maybeStartWarmup nastaví
    // m_warmPrepared) — jinak by videa mohla začít dřív než obrázky, když
    // časovač klidu videí vyprší před časovačem obrázků (na Windows mají
    // stejně dlouhé časovače nespolehlivé pořadí) a seznam videí by se sestavil
    // ještě bez viditelných položek.
    if (!m_warmPrepared) {
        return;
    }
    if (!diskCacheUsable()) {
        return;   // bez cache by generování videí nemělo smysl
    }

    if (!m_videoTailPrepared) {
        m_videoTailPrepared = true;
        QList<QPair<int, QString>> videos;
        for (int row = 0; row < count(); ++row) {
            const QString path = item(row)->data(Qt::UserRole).toString();
            if (isVideoFile(QStringLiteral(".") + QFileInfo(path).suffix())
                && !m_visibleVideos.contains(path)) {
                videos.append({qAbs(row - m_centerRow), path});
            }
        }
        std::sort(videos.begin(), videos.end(),
                  [](const QPair<int, QString> &a, const QPair<int, QString> &b) { return a.first < b.first; });
        m_warmVideoTail.clear();
        for (const auto &entry : std::as_const(videos)) {
            m_warmVideoTail.append(entry.second);
        }
    }
    m_videoWarmupActive = true;
    emitWantedVideos();
    m_progressTimer->start(m_progressIntervalMs);
    updateWarmupProgress();
}

void ThumbnailPanel::emitWantedVideos()
{
    QStringList wanted = m_visibleVideos;
    const int foreground = static_cast<int>(wanted.size());
    if (m_videoWarmupActive) {
        wanted += m_warmVideoTail;   // nízká priorita: až za viditelnými
    }
    if (wanted != m_lastWantedVideos) {
        m_lastWantedVideos = wanted;
        emit videoThumbnailsWanted(m_generation, wanted, foreground);
    }
}

QListWidgetItem *ThumbnailPanel::itemForPath(const QString &path) const
{
    return m_pathToItem.value(path);
}

void ThumbnailPanel::setCurrentIndex(int index)
{
    if (index >= 0 && index < count()) {
        scheduleThumbnailUpdate();   // uživatel listuje — zahřívání ustoupí
        // Výchozí příkaz by k aktuální položce nechal i dřívější výběr a akce by
        // zasáhla soubory, které uživatel už neprohlíží.
        setCurrentRow(index, QItemSelectionModel::ClearAndSelect);
        scrollToItem(item(index));
    }
}

QIcon ThumbnailPanel::iconAt(int index) const
{
    if (index >= 0 && index < count()) {
        return item(index)->icon();
    }
    return {};
}

void ThumbnailPanel::removeImage(int index)
{
    if (index >= 0 && index < count()) {
        const QString path = item(index)->data(Qt::UserRole).toString();
        diag::log(QStringLiteral("ThumbnailPanel::removeImage: %1 (index %2, zabráno workerem: %3, čeká ve frontě: %4)")
                      .arg(QFileInfo(path).fileName()).arg(index)
                      .arg(m_claims->contains(path) ? QStringLiteral("ano") : QStringLiteral("ne"))
                      .arg(m_pendingThumbs.contains(path) ? QStringLiteral("ano") : QStringLiteral("ne")));
        countItem(path, -1);
        // Pod touž cestou už může být jiná položka (přejmenování přes existující).
        if (itemForPath(path) == item(index)) {
            m_pathToItem.remove(path);
        }
        m_claims->release(path);
        delete takeItem(index);
    }
}

void ThumbnailPanel::updateImagePath(const QString &oldPath, const QString &newPath)
{
    if (QListWidgetItem *target = itemForPath(oldPath)) {
        target->setData(Qt::UserRole, newPath);
        target->setToolTip(shownName(newPath.section('/', -1)));
        m_pathToItem.remove(oldPath);
        m_pathToItem.insert(newPath, target);
        // Miniatura (nebo pokus o ni) patří k souboru, ne k jeho starému názvu.
        if (target->data(kHasThumbnailRole).toBool()) {
            m_claims->rename(oldPath, newPath);
        } else {
            // Rozdělaný výsledek přijde pod starým názvem a zahodí se — zkusit znovu.
            m_claims->release(oldPath);
            scheduleThumbnailUpdate();
        }
    }
}

void ThumbnailPanel::keyPressEvent(QKeyEvent *event)
{
    // Klávesy patří hlavnímu oknu (procházení, G, F, D, posun stránky), i když
    // má panel po kliknutí fokus. Jen mřížka Galerie se klávesami sama prochází.
    if (m_displayMode == DisplayMode::Grid) {
        switch (event->key()) {
        case Qt::Key_Left:
        case Qt::Key_Right:
        case Qt::Key_Up:
        case Qt::Key_Down:
        case Qt::Key_Home:
        case Qt::Key_End:
        case Qt::Key_PageUp:
        case Qt::Key_PageDown:
            QListWidget::keyPressEvent(event);
            return;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            if (currentItem() != nullptr) {
                onItemClicked(currentItem());
            }
            return;
        default:
            break;
        }
    }
    event->ignore();
}

void ThumbnailPanel::onItemClicked(QListWidgetItem *item)
{
    // Ctrl/Shift+klik jen rozšiřuje výběr (pro hromadný přesun) — nenavigovat,
    // aby se neresetoval zbytek výběru přes setCurrentIndex() z showImage().
    if (QGuiApplication::keyboardModifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) {
        return;
    }
    emit imageSelected(row(item));
}

QList<int> ThumbnailPanel::selectedIndices() const
{
    QList<int> result;
    for (QListWidgetItem *item : selectedItems()) {
        result.append(row(item));
    }
    std::sort(result.begin(), result.end());
    return result;
}

QStringList ThumbnailPanel::selectedPaths() const
{
    QStringList result;
    for (const QListWidgetItem *item : selectedItems()) {
        result.append(item->data(Qt::UserRole).toString());
    }
    return result;
}

void ThumbnailPanel::setSelectedPaths(const QStringList &paths)
{
    clearSelection();
    for (const QString &path : paths) {
        if (QListWidgetItem *item = itemForPath(path)) {
            item->setSelected(true);
        }
    }
}

void ThumbnailPanel::onThumbnailReady(int generation, const QString &path, const QImage &image)
{
    if (generation != m_generation || path.isEmpty() || image.isNull()) {
        return;
    }

    setThumbnail(path, image, diskCacheUsable());
}

void ThumbnailPanel::setThumbnail(const QString &path, const QImage &image, bool releasable)
{
    if (QListWidgetItem *target = itemForPath(path)) {
        target->setIcon(QIcon(QPixmap::fromImage(image)));
        target->setData(kHasThumbnailRole, true);
        target->setData(kReleasableRole, releasable);
    }
}

void ThumbnailPanel::releaseThumbnail(QListWidgetItem *item)
{
    const QString path = item->data(Qt::UserRole).toString();
    item->setIcon(placeholderIcon(QStringLiteral(".") + QFileInfo(path).suffix()));
    item->setData(kHasThumbnailRole, false);
    item->setData(kReleasableRole, false);
    m_claims->release(path);
}

void ThumbnailPanel::refreshThumbnail(const QString &path)
{
    QListWidgetItem *target = itemForPath(path);
    if (target == nullptr) {
        return;
    }
    if (isVideoFile(QStringLiteral(".") + QFileInfo(path).suffix())) {
        target->setData(kHasThumbnailRole, false);
        m_lastWantedVideos.clear();
        scheduleThumbnailUpdate();
        return;
    }
    m_claims->release(path);
    m_pendingThumbs.removeAll(path);
    m_largePending.removeAll(path);
    m_pendingThumbs.prepend(path);
    dispatchThumbnails();
}

void ThumbnailPanel::setDocumentThumbnail(const QString &path, const QImage &image)
{
    if (image.isNull()) {
        return;
    }
    setThumbnail(path, image, false);   // existuje jen v paměti
}

void ThumbnailPanel::setVideoThumbnail(int generation, const QString &path, const QImage &image)
{
    if (generation != m_generation || image.isNull()) {
        return;
    }
    setThumbnail(path, image, diskCacheUsable());
}

void ThumbnailPanel::applyThumbSize(int size)
{
    m_thumbSize = size;
    setIconSize(QSize(size, size));
    for (int i = 0; i < count(); ++i) {
        item(i)->setSizeHint(QSize(size, size));
    }
}

void ThumbnailPanel::resizeEvent(QResizeEvent *event)
{
    QListWidget::resizeEvent(event);
    if (m_displayMode == DisplayMode::Vertical) {
        const int newSize = qBound(32, width() - 24, 256);
        if (newSize != m_thumbSize) {
            applyThumbSize(newSize);
        }
    }
    scheduleThumbnailUpdate();   // jiná velikost = jiná sada viditelných položek
}

void ThumbnailPanel::showEvent(QShowEvent *event)
{
    QListWidget::showEvent(event);
    scheduleThumbnailUpdate();   // panel byl skrytý — dogenerovat, co je teď vidět
}

QSize ThumbnailPanel::sizeHint() const
{
    if (m_displayMode == DisplayMode::Vertical) {
        return QSize(m_thumbSize + 24, 200);
    }
    return QListWidget::sizeHint();
}

} // namespace pictureviewer
