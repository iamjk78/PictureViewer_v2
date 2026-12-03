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

} // namespace

ImageLoader::ImageLoader(QObject *parent)
    : QObject(parent)
    , m_cache(DefaultCacheLimitKb)
{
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
    if (const Entry *entry = m_cache.object(path)) {
        validateAsync(path, entry->stamp);
        return entry->image;
    }
    return {};
}

void ImageLoader::request(const QString &path)
{
    if (m_shuttingDown) {
        return;
    }
    if (m_inFlight.contains(path)) {
        if (const auto flag = m_skip.value(path)) {
            *flag = false;
        }
        return;
    }
    startDecode(path);
}

void ImageLoader::skipPending()
{
    m_pendingPrefetch.clear();
    for (const auto &flag : std::as_const(m_skip)) {
        *flag = true;
    }
}

void ImageLoader::prefetch(const QStringList &paths)
{
    if (m_shuttingDown) {
        return;
    }
    m_pendingPrefetch = paths;
    if (m_inFlight.isEmpty() && !m_prefetchPaused) {
        startPendingPrefetch();
    }
}

void ImageLoader::setPrefetchPaused(bool paused)
{
    m_prefetchPaused = paused;
    if (!paused && m_inFlight.isEmpty()) {
        startPendingPrefetch();
    }
}

void ImageLoader::startPendingPrefetch()
{
    if (m_prefetchPaused) {
        return;
    }
    const QStringList paths = std::exchange(m_pendingPrefetch, {});
    for (const QString &path : paths) {
        if (!m_inFlight.contains(path) && !m_cache.contains(path)) {
            startDecode(path);
        }
    }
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

void ImageLoader::startDecode(const QString &path)
{
    const bool wasIdle = m_inFlight.isEmpty();
    m_inFlight.insert(path);
    if (wasIdle) {
        emit busyChanged(true);
    }

    auto *watcher = new QFutureWatcher<Decoded>(nullptr);
    m_watchers.append(watcher);

    connect(watcher, &QFutureWatcher<Decoded>::finished, this, [this, watcher, path] {
        // Odebrat z aktivního seznamu — destruktor čekat nemusí
        m_watchers.removeAll(watcher);

        if (m_shuttingDown) {
            watcher->deleteLater();
            return;
        }

        m_inFlight.remove(path);
        const Decoded decoded = watcher->result();
        const auto flag = m_skip.take(path);
        if (decoded.skipped) {
            watcher->deleteLater();
            if (flag && !*flag) {
                startDecode(path);   // mezitím zase vyžádán
            } else if (m_inFlight.isEmpty()) {
                emit busyChanged(false);
                startPendingPrefetch();
            }
            return;
        }

        if (!decoded.image.isNull()) {
            const qsizetype costKb = qMax<qsizetype>(1, decoded.image.sizeInBytes() / 1024);
            m_cache.insert(path, new Entry{decoded.image, decoded.stamp}, costKb);
        }
        emit imageReady(path, decoded.image);
        watcher->deleteLater();

        if (m_inFlight.isEmpty()) {
            emit busyChanged(false);
            startPendingPrefetch();
        }
    });
    const auto skip = std::make_shared<std::atomic<bool>>(false);
    m_skip.insert(path, skip);
    watcher->setFuture(QtConcurrent::run(&m_pool, [path, skip]() -> Decoded {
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
    }));
}

} // namespace pictureviewer
