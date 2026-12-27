#include "app/ImageLoader.hpp"

#include "core/DiagLog.hpp"

#include "core/CancellableRead.hpp"
#include "core/CloudFile.hpp"
#include "core/SafeImage.hpp"
#include <QFile>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QImageReader>
#include <QtConcurrent>

#include <limits>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace pictureviewer {

namespace {

// Po opuštění souboru čtení selže, takže dekodér skončí dřív a neubírá spojení.
class CancellableFile : public QFile
{
public:
    CancellableFile(const QString &path, std::shared_ptr<std::atomic<bool>> cancelled)
        : QFile(path)
        , m_cancelled(std::move(cancelled))
    {
    }

    // Některé čtení bylo odmítnuto — dekodér JPEG/TIFF pak přesto vrátí obrázek,
    // jen useknutý, takže se výsledek nesmí použít.
    bool refused() const { return m_refused; }

protected:
    qint64 readData(char *data, qint64 maxSize) override
    {
        // Lepivé: po jednom odmítnutí už nic, i kdyby byl soubor znovu vyžádán.
        m_refused = m_refused || *m_cancelled;
        return m_refused ? -1 : QFile::readData(data, maxSize);
    }

private:
    std::shared_ptr<std::atomic<bool>> m_cancelled;
    bool m_refused = false;
};

// 0 = nepodařilo se zjistit.
quint64 physicalMemoryBytes()
{
#ifdef Q_OS_WIN
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    return GlobalMemoryStatusEx(&status) ? status.ullTotalPhys : 0;
#else
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long pageSize = sysconf(_SC_PAGESIZE);
    return pages > 0 && pageSize > 0 ? static_cast<quint64>(pages) * static_cast<quint64>(pageSize) : 0;
#endif
}

qsizetype costKb(qsizetype bytes)
{
    return qMax<qsizetype>(1, bytes / 1024);
}

// Velikost po dekódování podle hlavičky; 0 = formát ji neprozradí.
qsizetype decodedSizeKb(const QImageReader &reader)
{
    const QSize size = reader.size();
    if (!size.isValid()) {
        return 0;
    }
    const QImage::Format format = reader.imageFormat();
    const int bits = format == QImage::Format_Invalid ? 32 : QImage::toPixelFormat(format).bitsPerPixel();
    return costKb(static_cast<qsizetype>(size.width()) * size.height() * bits / 8);
}

} // namespace

ImageLoader::ImageLoader(QObject *parent)
    : QObject(parent)
    , m_cache(cacheLimitKb(physicalMemoryBytes()))
{
    m_pool.setMaxThreadCount(kMaxConcurrentLoads);
}

ImageLoader::~ImageLoader()
{
    // Čekat na všechny běžící futures. Lamdy ze QFutureWatcher mají guard
    // if (m_shuttingDown), ale destruktor se volá po shutdown() a přesto chceme
    // jistotu, že se žádná lambda nespustí s nyní neplatným objektem.
    for (QFutureWatcher<Decoded> *watcher : m_watchers) {
        watcher->waitForFinished();
        delete watcher;
    }
    m_watchers.clear();
    for (QFutureWatcher<bool> *watcher : m_validationWatchers) {
        watcher->waitForFinished();
        delete watcher;
    }
    m_validationWatchers.clear();
}

// static
qsizetype ImageLoader::cacheLimitKb(quint64 physicalMemoryBytes)
{
    constexpr quint64 kMinKb = 512 * 1024;
    constexpr quint64 kMaxKb = 1536 * 1024;
    return static_cast<qsizetype>(qBound(kMinKb, physicalMemoryBytes / 8 / 1024, kMaxKb));
}

// static
QString ImageLoader::cacheKey(const QString &path)
{
    const QFileInfo fileInfo(path);
    return path + QLatin1Char('|')
         + QString::number(fileInfo.lastModified().toSecsSinceEpoch())
         + QLatin1Char('|')
         + QString::number(fileInfo.size());
}

QImage ImageLoader::cachedImage(const QString &path)
{
    m_currentPath = path;
    if (const Entry *entry = m_cache.object(path)) {
        validateAsync(path, entry->stamp);
        return entry->image;
    }
    return {};
}

void ImageLoader::invalidate(const QString &path)
{
    m_cache.remove(path);
    if (m_requestedPath == path) {
        m_requestedPath.clear();
        m_requestedStamp.clear();
    }
}

QString ImageLoader::cachedStamp(const QString &path) const
{
    if (const Entry *entry = m_cache.object(path)) {
        return entry->stamp;
    }
    return path == m_requestedPath ? m_requestedStamp : QString();
}

void ImageLoader::request(const QString &path)
{
    if (m_shuttingDown) {
        return;
    }
    m_currentPath = path;
    if (const auto job = m_inFlight.find(path); job != m_inFlight.end()) {
        *job->skip = false;
        job->requested = true;
        return;
    }
    startDecode(path, true);
}

void ImageLoader::skipPending()
{
    m_currentPath.clear();
    m_pendingPrefetch.clear();
    for (Job &job : m_inFlight) {
        *job.skip = true;
        job.requested = false;
    }
}

void ImageLoader::prefetch(const QStringList &paths)
{
    if (m_shuttingDown) {
        return;
    }
    m_neighbors = paths;
    m_pendingPrefetch = paths;
    startPendingPrefetch();
}

void ImageLoader::setPrefetchPaused(bool paused)
{
    m_prefetchPaused = paused;
    startPendingPrefetch();
}

void ImageLoader::startPendingPrefetch()
{
    // Po jednom: až když je bližší soused v cache, je jasné, kolik místa zbývá.
    while (!m_prefetchPaused && m_inFlight.isEmpty() && !m_pendingPrefetch.isEmpty()) {
        const QString path = m_pendingPrefetch.takeFirst();
        if (!m_cache.contains(path)) {
            startDecode(path, false);
        }
    }
}

QStringList ImageLoader::protectedFrom(const QString &path) const
{
    QStringList result;
    if (!m_currentPath.isEmpty() && m_currentPath != path) {
        result.append(m_currentPath);
    }
    for (const QString &neighbor : m_neighbors) {
        if (neighbor == path) {
            break;
        }
        if (!result.contains(neighbor)) {
            result.append(neighbor);
        }
    }
    return result;
}

qsizetype ImageLoader::budgetKb(const QStringList &protectedPaths) const
{
    qsizetype budget = m_cache.maxCost();
    for (const QString &path : protectedPaths) {
        if (const Entry *entry = m_cache.object(path)) {
            budget -= costKb(entry->image.sizeInBytes());
        }
    }
    return budget;
}

void ImageLoader::store(const QString &path, const Decoded &decoded, bool requested)
{
    const qsizetype cost = costKb(decoded.image.sizeInBytes());
    const QStringList protectedPaths = protectedFrom(path);
    if (!requested && cost > budgetKb(protectedPaths)) {
        return;
    }
    // QCache vyhazuje nejdéle nepoužité — chráněné proto označit za právě použité.
    for (auto it = protectedPaths.crbegin(); it != protectedPaths.crend(); ++it) {
        m_cache.object(*it);
    }
    m_cache.insert(path, new Entry{decoded.image, decoded.stamp}, cost);
}

void ImageLoader::shutdown()
{
    m_shuttingDown = true;
    skipPending();
}

bool ImageLoader::waitForDone(int ms)
{
    return m_pool.waitForDone(ms);
}

void ImageLoader::validateAsync(const QString &path, const QString &stamp)
{
    if (m_shuttingDown || m_validating.contains(path)) {
        return;
    }
    m_validating.insert(path);

    auto *watcher = new QFutureWatcher<bool>(nullptr);
    m_validationWatchers.append(watcher);
    connect(watcher, &QFutureWatcher<bool>::finished, this, [this, watcher, path, stamp] {
        m_validationWatchers.removeAll(watcher);
        watcher->deleteLater();
        if (m_shuttingDown) {
            return;
        }
        m_validating.remove(path);
        if (watcher->result()) {
            return;
        }
        const Entry *entry = m_cache.object(path);
        if (entry != nullptr && entry->stamp == stamp) {
            m_cache.remove(path);
            diag::log(QStringLiteral("obrázek se změnil na disku, zahazuji z cache: %1").arg(path));
            emit imageChangedOnDisk(path);
        }
    });
    watcher->setFuture(QtConcurrent::run(ioPool(), [path, stamp] { return cacheKey(path) == stamp; }));
}

void ImageLoader::startDecode(const QString &path, bool requested)
{
    const bool wasIdle = m_inFlight.isEmpty();
    const auto skip = std::make_shared<std::atomic<bool>>(false);
    m_inFlight.insert(path, Job{skip, requested});
    if (wasIdle) {
        emit busyChanged(true);
    }

    auto *watcher = new QFutureWatcher<Decoded>(nullptr);
    m_watchers.append(watcher);

    connect(watcher, &QFutureWatcher<Decoded>::finished, this, [this, watcher, path] {
        // Odebrat z aktivního seznamu — destruktor čekat nemusí
        m_watchers.removeAll(watcher);
        watcher->deleteLater();
        if (!m_shuttingDown) {
            finishDecode(path, watcher->result());
        }
    });
    const qsizetype budget = requested ? std::numeric_limits<qsizetype>::max()
                                       : budgetKb(protectedFrom(path));
    // Zobrazovaný obrázek předběhne ve frontě přednačítání.
    watcher->setFuture(QtConcurrent::task([path, skip, budget]() -> Decoded {
        // Otisk se bere PŘED dekódováním — změna během čtení se pak projeví
        // při další validaci, ne tichým uložením nového otisku ke starým datům.
        QElapsedTimer timer;
        timer.start();
        Decoded result;
        if (*skip) {
            result.skipped = true;
            return result;
        }
        result.stamp = cacheKey(path);
        if (isCloudOnly(path)) {
            return result;
        }
        CancellableFile file(path, skip);
        QBuffer buffer;
        QImageReader reader;
        if (file.open(QIODevice::ReadOnly)) {
            reader.setDevice(&file);   // formát napoví přípona souboru
            sanitizeSvgSource(reader, buffer, path);
            reader.setAutoTransform(true);   // EXIF orientace
            if (decodedSizeKb(reader) > budget) {
                result.tooBig = true;
                return result;
            }
            result.image = reader.read();
            // Po chybě čtení (výpadek sítě) vrátí JPEG/TIFF také useknutý
            // obrázek — nesmí se zobrazit ani uložit do cache.
            if (file.error() != QFileDevice::NoError) {
                result.image = {};
            }
        }
        if (file.refused() || (*skip && result.image.isNull())) {
            result.skipped = true;
            return result;
        }
        diag::log(QStringLiteral("dekódování obrázku %1: %2 ms, výsledek %3x%4")
                      .arg(QFileInfo(path).fileName())
                      .arg(timer.elapsed())
                      .arg(result.image.width()).arg(result.image.height()));
        return result;
    }).onThreadPool(m_pool).withPriority(requested ? 1 : 0).spawn());
}

void ImageLoader::finishDecode(const QString &path, const Decoded &decoded)
{
    const Job job = m_inFlight.take(path);
    if (decoded.skipped || decoded.tooBig) {
        // Přednačtení vynechané kvůli místu si mezitím mohlo vyžádat UI, přeskočené taky.
        if (job.requested) {
            startDecode(path, true);
        }
    } else {
        if (job.requested) {
            m_requestedPath = path;
            m_requestedStamp = decoded.image.isNull() ? QString() : decoded.stamp;
        }
        if (!decoded.image.isNull()) {
            store(path, decoded, job.requested);
        }
        emit imageReady(path, decoded.image);
    }

    if (m_inFlight.isEmpty()) {
        emit busyChanged(false);
        startPendingPrefetch();
    }
}

} // namespace pictureviewer
