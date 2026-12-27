#include "workers/VideoThumbnailWorker.hpp"

#include "app/ThumbnailCacheManager.hpp"
#include "core/CancellableRead.hpp"
#include "core/DiagLog.hpp"
#include "core/ImageSaveFormat.hpp"

#include "core/CloudFile.hpp"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QMediaPlayer>
#include <QTimer>
#include <QUrl>
#include <QVideoFrame>
#include <QVideoSink>

namespace pictureviewer {

namespace {
constexpr int kSeekTimeoutMs = 3000;
int g_loadTimeoutMs = 15000;   // jak dlouho se čeká na načtení jednoho videa
}

void VideoThumbnailWorker::setLoadTimeoutForTesting(int ms)
{
    g_loadTimeoutMs = ms;
}

VideoThumbnailWorker::VideoThumbnailWorker(bool diskCacheEnabled, QString diskCacheDir,
                                           QObject *parent)
    : QObject(parent)
    , m_timeoutTimer(new QTimer(this))
    , m_seekTimer(new QTimer(this))
    , m_diskCacheEnabled(diskCacheEnabled)
    , m_diskCacheDir(std::move(diskCacheDir))
{
    setupPlayer();

    m_timeoutTimer->setSingleShot(true);
    m_timeoutTimer->setInterval(g_loadTimeoutMs);
    connect(m_timeoutTimer, &QTimer::timeout, this, &VideoThumbnailWorker::onTimeout);
    m_seekTimer->setSingleShot(true);
    m_seekTimer->setInterval(kSeekTimeoutMs);
    connect(m_seekTimer, &QTimer::timeout, this, &VideoThumbnailWorker::onSeekTimeout);

    m_tailPauseTimer = new QTimer(this);
    m_tailPauseTimer->setSingleShot(true);
    m_tailPauseTimer->setInterval(kTailPauseMs);
    connect(m_tailPauseTimer, &QTimer::timeout, this, [this] {
        m_tailPauseActive = false;
        processNextIfIdle();
    });
}

VideoThumbnailWorker::~VideoThumbnailWorker() = default;

void VideoThumbnailWorker::setupPlayer()
{
    m_player = new QMediaPlayer(this);
    m_sink = new QVideoSink(this);
    m_player->setVideoSink(m_sink);

    connect(m_player, &QMediaPlayer::mediaStatusChanged,
            this, &VideoThumbnailWorker::onMediaStatusChanged);
    connect(m_sink, &QVideoSink::videoFrameChanged,
            this, &VideoThumbnailWorker::onVideoFrameChanged);
}

void VideoThumbnailWorker::retarget(const QStringList &paths, int generation, int foregroundCount)
{
    diag::log(QStringLiteral("video miniatury: retarget — %1 cest, popředí %2, generace %3→%4")
                  .arg(paths.size()).arg(foregroundCount).arg(m_generation).arg(generation));
    if (generation != m_generation) {
        m_attempted.clear();   // nový seznam souborů — dosavadní paměť neplatí
        m_succeeded.clear();
        m_tailPauseActive = false;
        m_tailPauseTimer->stop();
    }
    m_cancelled = false;   // reset po cancel() – bez toho processNext() hned vrátí
    m_generation = generation;

    m_foreground.clear();
    for (int i = 0; i < qMin(foregroundCount, static_cast<int>(paths.size())); ++i) {
        m_foreground.insert(paths.at(i));
    }

    // Rozdělané video z ocasu, které nový seznam už nechce (uživatel se začal
    // něčím zabývat), se zruší — dojíždět ho by zbytečně zatěžovalo síť.
    if (m_state != State::Idle && m_currentIsTail && !paths.contains(m_currentPath)) {
        abortCurrent();
    }

    // Rozdělané video z ocasu se mezitím stalo viditelným — výsledek vydat.
    if (m_foreground.contains(m_currentPath)) {
        m_currentIsTail = false;
    }

    m_queue.clear();
    QSet<QString> queued;   // viditelné video bývá i v ocasu
    for (const QString &path : paths) {
        const bool done = m_succeeded.contains(path) && !m_foreground.contains(path);
        if (path != m_currentPath && !done && !m_attempted.contains(path) && !queued.contains(path)) {
            queued.insert(path);
            m_queue.append(path);
        }
    }
    if (m_state == State::Idle) {
        processNext();
    }
}

void VideoThumbnailWorker::abortCurrent()
{
    m_timeoutTimer->stop();
    m_attempted.remove(m_currentPath);   // zkusí se znovu, až bude klid
    m_currentPath.clear();
    m_currentIsTail = false;
    m_state = State::Idle;
    discardPlayer();
}

void VideoThumbnailWorker::processNextIfIdle()
{
    if (m_state == State::Idle) {
        processNext();
    }
}

void VideoThumbnailWorker::cancel()
{
    diag::log(QStringLiteral("video miniatury: cancel (fronta %1, rozpracováno: %2)")
                  .arg(m_queue.size()).arg(m_currentPath.isEmpty() ? QStringLiteral("ne") : QFileInfo(m_currentPath).fileName()));
    m_cancelled = true;
    m_timeoutTimer->stop();
    m_tailPauseTimer->stop();
    m_tailPauseActive = false;
    m_queue.clear();
    m_attempted.clear();
    m_succeeded.clear();
    m_currentPath.clear();
    if (m_state != State::Idle) {
        m_state = State::Idle;
        discardPlayer();
    }
}

void VideoThumbnailWorker::discardPlayer()
{
    // Zahodit CELÝ přehrávač a video sink, ne jen stop()/setSource(prázdné url).
    // AVFoundation backend doručuje videoFrameChanged asynchronně přes
    // CVDisplayLink na hlavní vlákno i PO stop()/setSource() — starý frame
    // tak může dorazit AŽ PO startu dalšího videa (retarget() zavolané hned
    // po cancel()) a mylně se přiřadit k m_currentPath/m_generation už
    // NOVÉHO videa (stejné m_state hodnoty se cyklicky opakují pro každé
    // video, takže je nelze rozlišit jinak).
    // disconnect() je NUTNÝ a musí být PŘED deleteLater() — deleteLater()
    // samo o sobě odpojení odloží až do skutečné destrukce objektu (příští
    // běh event loopy), takže by mezitím starý přehrávač mohl ještě stihnout
    // emitovat signál do našich slotů.
    disconnect(m_player, nullptr, this, nullptr);
    disconnect(m_sink, nullptr, this, nullptr);
#ifdef Q_OS_WIN
    // deleteLater() by handle souboru uvolnil až po přesunu, který na něj čeká.
    m_player->stop();
    m_player->setSource(QUrl());
#endif
    m_player->deleteLater();
    m_sink->deleteLater();
    setupPlayer();
}

void VideoThumbnailWorker::suspend()
{
    if (m_suspended) {
        return;
    }
    diag::log(QStringLiteral("video miniatury: suspend (stav %1, rozpracováno: %2)")
                  .arg(static_cast<int>(m_state))
                  .arg(m_currentPath.isEmpty() ? QStringLiteral("ne") : QFileInfo(m_currentPath).fileName()));
    m_suspended = true;

    if (m_state == State::Idle) {
        return;
    }

    // Rozpracované video vrátit na začátek fronty — po resume() se dogeneruje.
    if (!m_currentPath.isEmpty()) {
        m_attempted.remove(m_currentPath);   // nedokončené — po resume() se zkusí znovu
        m_queue.prepend(m_currentPath);
        m_currentPath.clear();
    }
    m_timeoutTimer->stop();
    m_state = State::Idle;
    // Přehrávač musí zmizet celý, ne jen stop(): smyslem suspendu je, aby
    // souběžně s VideoPlayerem nežila ŽÁDNÁ naše AVFoundation položka.
    discardPlayer();
}

void VideoThumbnailWorker::setDiskCache(bool enabled, const QString &cacheDir)
{
    m_diskCacheEnabled = enabled;
    m_diskCacheDir = cacheDir;
}

void VideoThumbnailWorker::resume()
{
    if (!m_suspended) {
        return;
    }
    diag::log(QStringLiteral("video miniatury: resume (fronta %1)").arg(m_queue.size()));
    m_suspended = false;

    if (!m_cancelled && m_state == State::Idle && !m_queue.isEmpty()) {
        QMetaObject::invokeMethod(this, &VideoThumbnailWorker::processNext,
                                  Qt::QueuedConnection);
    }
}

void VideoThumbnailWorker::processNext()
{
    // Odložená volání (z cache, resume, finishCurrent) a přímé volání z
    // retarget() se mohou potkat: kdyby se druhé spustilo, zatímco video už se
    // načítá, přepsalo by m_currentPath a zavolalo setSource na stejném
    // přehrávači — rozdělané video by zůstalo bez miniatury a bez videoHandled.
    if (m_state != State::Idle) {
        return;
    }
    if (m_cancelled || m_queue.isEmpty()) {
        m_state = State::Idle;
        return;
    }

    // Miniatura z cache se vydává I BĚHEM SUSPENDU — je to čisté čtení souboru
    // z disku, QMediaPlayer se nedotýká, takže s přehrávaným videem kolidovat
    // nemůže. Suspend blokuje jen dekódování videa níže. (Dřív tudy neprošlo
    // nic a ve složce s videi, kde se hned spustí přehrávání, se hotové
    // miniatury nezobrazily, dokud se přehrávání nezastavilo.)
    // Po jedné za průchod event loopou, ať se UI nezasekne u velké složky.
    // Videu z ocasu stačí, že miniatura v cache je.
    const bool isTail = !m_foreground.contains(m_queue.first());
    if (isTail && !cacheUsable()) {
        m_queue.removeFirst();   // cache mezitím vypnutá, nebylo by kam ukládat
        QMetaObject::invokeMethod(this, &VideoThumbnailWorker::processNext,
                                  Qt::QueuedConnection);
        return;
    }
    const QImage cached = isTail ? QImage() : loadFromCache(m_queue.first());
    if (!cached.isNull() || (isTail && isCached(m_queue.first()))) {
        const QString path = m_queue.takeFirst();
        m_succeeded.insert(path);
        if (!isTail) {
            emit thumbnailReady(m_generation, path, cached);
        }
        emit videoHandled(m_generation, path);
        QMetaObject::invokeMethod(this, &VideoThumbnailWorker::processNext,
                                  Qt::QueuedConnection);
        return;
    }

    // Nestažené video z cloudu se kvůli miniatuře nestahuje.
    if (isCloudOnly(m_queue.first())) {
        const QString path = m_queue.takeFirst();
        m_attempted.insert(path);
        emit videoHandled(m_generation, path);
        QMetaObject::invokeMethod(this, &VideoThumbnailWorker::processNext,
                                  Qt::QueuedConnection);
        return;
    }

    // Zbytek už vyžaduje dekódování videa přes QMediaPlayer — to za suspendu
    // nesmí běžet. Fronta zůstává, resume() naváže na stejném místě.
    if (m_suspended) {
        m_state = State::Idle;
        return;
    }

    // Po vygenerované miniatuře z ocasu (zahřívání cache) pauza — video se čte
    // po síti celé a nechceme zahltit spojení jedním za druhým. Videa z
    // popředí (viditelná) pauzu nemají.
    if (m_tailPauseActive && isTail) {
        m_state = State::Idle;
        return;
    }

    m_currentPath = m_queue.takeFirst();
    m_currentIsTail = isTail;
    m_attempted.insert(m_currentPath);
    m_seekToSample = true;
    loadCurrent();
}

void VideoThumbnailWorker::loadCurrent()
{
    m_seekTimer->stop();
    m_state = State::Loading;
    m_player->setSource(QUrl::fromLocalFile(m_currentPath));
    m_player->play();
    m_timeoutTimer->start();
}

// Za posledním klíčovým snímkem (TS s jediným) po skoku žádný obraz nepřijde —
// načíst znovu a vzít první snímek, ať fronta nečeká celý časový limit.
void VideoThumbnailWorker::onSeekTimeout()
{
    if (m_state != State::WaitingFrame) {
        return;
    }
    m_seekToSample = false;
    discardPlayer();
    loadCurrent();
}

void VideoThumbnailWorker::onMediaStatusChanged(int rawStatus)
{
    if (m_state != State::Loading) {
        return;
    }

    const auto status = static_cast<QMediaPlayer::MediaStatus>(rawStatus);
    if (status == QMediaPlayer::LoadedMedia
        || status == QMediaPlayer::BufferedMedia
        || status == QMediaPlayer::BufferingMedia) {

        const qint64 dur = m_player->duration();
        m_state = State::WaitingFrame;
        if (dur > 0 && m_seekToSample) {
            m_seekTimer->start();
            m_player->setPosition(dur / 10);
        }
    } else if (status == QMediaPlayer::InvalidMedia
               || status == QMediaPlayer::NoMedia) {
        m_timeoutTimer->stop();
        finishCurrent(QImage{});
    }
}

void VideoThumbnailWorker::onVideoFrameChanged(const QVideoFrame &frame)
{
    if (m_state != State::WaitingFrame || !frame.isValid()) {
        return;
    }

    m_timeoutTimer->stop();
    m_state = State::Idle;

    QImage image = frame.toImage();
    if (image.isNull()) {
        m_player->stop();
        finishCurrent(QImage{});
        return;
    }

    if (image.width() > ThumbnailSize || image.height() > ThumbnailSize) {
        image = image.scaled(ThumbnailSize, ThumbnailSize,
                             Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }

    m_player->stop();
    saveToCache(m_currentPath, image);
    finishCurrent(image);
}

void VideoThumbnailWorker::onTimeout()
{
    if (m_state == State::Idle) {
        return;   // video mezitím skončilo / bylo zrušeno
    }
    m_player->stop();
    m_state = State::Idle;
    finishCurrent(QImage{});
}

void VideoThumbnailWorker::finishCurrent(const QImage &image)
{
    // Idle PŘED setSource(QUrl()) — změna zdroje emituje mediaStatusChanged(NoMedia)
    // synchronně a bez toho by se onMediaStatusChanged rekurzivně vrátil sem.
    m_state = State::Idle;
    m_player->stop();
    // Uvolnit handle souboru — na Windows by jinak poslední zpracované video
    // zůstalo zamčené a nešlo by přesunout do Delete ani smazat.
    m_player->setSource(QUrl());

    diag::log(QStringLiteral("video miniatura %1: %2, zbývá ve frontě %3")
                  .arg(QFileInfo(m_currentPath).fileName(),
                       image.isNull() ? QStringLiteral("SELHALA") : QStringLiteral("hotovo"))
                  .arg(m_queue.size()));
    if (!image.isNull()) {
        m_attempted.remove(m_currentPath);
        m_succeeded.insert(m_currentPath);
        if (!m_currentIsTail) {
            emit thumbnailReady(m_generation, m_currentPath, image);
        }
    }
    emit videoHandled(m_generation, m_currentPath);
    m_currentPath.clear();
    if (m_currentIsTail) {
        m_currentIsTail = false;
        m_tailPauseActive = true;
        m_tailPauseTimer->start();
    }
    QMetaObject::invokeMethod(this, &VideoThumbnailWorker::processNext,
                              Qt::QueuedConnection);
}

QString VideoThumbnailWorker::cacheFilePath(const QString &path) const
{
    // Běží na UI vlákně — otisk z výpisu složky ušetří stat() přes síť.
    const FileStamp stamp = FileStampIndex::resolve(m_stamps, path);
    return ThumbnailCacheManager::cacheFilePath(m_diskCacheDir, path, stamp, /*video=*/true);
}

bool VideoThumbnailWorker::isCached(const QString &path) const
{
    const QString cacheFile = cacheFilePath(path);
    if (!QFile::exists(cacheFile)) {
        return false;
    }
    noteCacheHit(cacheFile);
    return true;
}

void VideoThumbnailWorker::noteCacheHit(const QString &cacheFile) const
{
    // Tenhle worker žije v UI vlákně.
    ioPool()->start([cacheFile] { ThumbnailCacheManager::noteCacheHit(cacheFile); });
}

QImage VideoThumbnailWorker::loadFromCache(const QString &path) const
{
    if (!cacheUsable()) {
        return {};
    }
    const QString cacheFile = cacheFilePath(path);
    const QImage image(cacheFile);
    if (!image.isNull()) {
        noteCacheHit(cacheFile);
    }
    return image;
}

void VideoThumbnailWorker::saveToCache(const QString &path, const QImage &image) const
{
    if (!cacheUsable() || image.isNull()) {
        return;
    }
    const QString cf = cacheFilePath(path);
    QDir().mkpath(QFileInfo(cf).absolutePath());
    if (saveImageAtomically(image, cf, "JPG", 90)) {
        ThumbnailCacheManager::noteCacheWrite(m_diskCacheDir, cf);
    }
}

} // namespace pictureviewer
