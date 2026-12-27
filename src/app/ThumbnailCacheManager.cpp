#include "app/ThumbnailCacheManager.hpp"

#include "core/DiagLog.hpp"

#include "core/ImageSaveFormat.hpp"

#include "workers/ThumbnailWorker.hpp"
#include "workers/VideoThumbnailWorker.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSet>
#include <QThreadPool>
#include <QtConcurrent>
#include <algorithm>
#include <atomic>

namespace pictureviewer {

namespace {

constexpr qint64 kCacheLimitBytes = 1024LL * 1024 * 1024;
constexpr qint64 kCheckEveryBytes = 50LL * 1024 * 1024;
constexpr int kMinCheckIntervalMs = 5 * 60 * 1000;

std::atomic<qint64> g_limitBytes{kCacheLimitBytes};
std::atomic<qint64> g_checkEveryBytes{kCheckEveryBytes};
std::atomic<int> g_minIntervalMs{kMinCheckIntervalMs};
std::atomic<qint64> g_writtenBytes{0};
QMutex g_scheduleMutex;
QElapsedTimer g_lastCheck;   // chráněno g_scheduleMutex
QMutex g_removalMutex;       // úklid a mazání cache neběží současně

} // namespace

namespace {

bool isLink(const QFileInfo &info)
{
    return info.isSymLink() || info.isJunction();
}

// Vlastní náhledy <cacheDir>/ab/*.thumb a nic jiného: kořen volí uživatel a složka
// cache může být i odkaz jinam.
QFileInfoList thumbnailsIn(const QString &cacheDir)
{
    QFileInfoList result;
    const QFileInfoList shards = QDir(cacheDir).entryInfoList(
        {QStringLiteral("[0-9a-f][0-9a-f]")}, QDir::Dirs | QDir::NoSymLinks);
    for (const QFileInfo &shard : shards) {
        if (!isLink(shard)) {
            result += QDir(shard.absoluteFilePath()).entryInfoList(
                {QStringLiteral("*.thumb")}, QDir::Files | QDir::NoSymLinks);
        }
    }
    return result;
}

} // namespace

CacheUsage ThumbnailCacheManager::usage(const QString &cacheDir)
{
    CacheUsage result;
    for (const QFileInfo &file : thumbnailsIn(cacheDir)) {
        result.bytes += file.size();
        ++result.files;
    }
    return result;
}

QFuture<CacheUsage> ThumbnailCacheManager::usageAsync(const QString &cacheDir)
{
    return QtConcurrent::run([cacheDir] { return usage(cacheDir); });
}

qint64 ThumbnailCacheManager::calculateCacheSize(const QString &cacheDir)
{
    return usage(cacheDir).bytes;
}

QFuture<bool> ThumbnailCacheManager::clearAsync(const QString &cacheDir)
{
    return QtConcurrent::run([cacheDir] {
        QMutexLocker lock(&g_removalMutex);
        bool ok = true;
        QSet<QString> shards;
        for (const QFileInfo &file : thumbnailsIn(cacheDir)) {
            ok = QFile::remove(file.absoluteFilePath()) && ok;
            shards.insert(file.absolutePath());
        }
        for (const QString &shard : std::as_const(shards)) {
            QDir().rmdir(shard);   // jen prázdnou
        }
        if (!isLink(QFileInfo(cacheDir))) {
            QDir().rmdir(cacheDir);
        }
        return ok;
    });
}

void ThumbnailCacheManager::cleanupIfNeeded(const QString &cacheDir)
{
    if (!QDir(cacheDir).exists()) {
        return;
    }
    QMutexLocker lock(&g_removalMutex);

    struct CacheFile {
        QString path;
        qint64 size;
        qint64 lastUsed;
    };
    QList<CacheFile> files;
    qint64 totalSize = 0;
    for (const QFileInfo &info : thumbnailsIn(cacheDir)) {
        files.append({info.absoluteFilePath(), info.size(), info.lastModified().toSecsSinceEpoch()});
        totalSize += info.size();
    }

    const qint64 limit = g_limitBytes;
    if (totalSize < limit) {
        return;
    }
    std::sort(files.begin(), files.end(), [](const CacheFile &a, const CacheFile &b) {
        return a.lastUsed < b.lastUsed;
    });
    // Rezerva pod limitem, ať úklid neběží pořád.
    const qint64 targetSize = limit * 90 / 100;
    for (const CacheFile &f : std::as_const(files)) {
        if (totalSize <= targetSize) {
            break;
        }
        if (QFile::remove(f.path)) {
            totalSize -= f.size;
        }
    }
}

void ThumbnailCacheManager::store(const QString &cacheDir, const QString &cacheFile,
                                  const QImage &thumbnail)
{
    const QString folder = QFileInfo(cacheFile).absolutePath();
    // Podruhé: společnou nadřazenou složku mohlo ve stejné chvíli zakládat jiné
    // vlákno a ve Windows pak jedno z volání selže.
    if (!QDir().mkpath(folder) && !QDir().mkpath(folder)) {
        diag::log(QStringLiteral("cache náhledů: nejde založit složku %1").arg(folder));
        return;
    }
    // JPEG pro fotky (10–20 kB), PNG jen při průhlednosti
    if (saveImageAtomically(thumbnail, cacheFile, thumbnail.hasAlphaChannel() ? "PNG" : "JPG", 90)) {
        noteCacheWrite(cacheDir, cacheFile);
    } else {
        diag::log(QStringLiteral("cache náhledů: zápis selhal %1").arg(cacheFile));
    }
}

void ThumbnailCacheManager::noteCacheHit(const QString &cacheFile)
{
    // Přepisovat čas nejvýš jednou denně — jinak by každé zobrazení zapisovalo.
    const QDateTime now = QDateTime::currentDateTime();
    if (QFileInfo(cacheFile).lastModified() >= now.addDays(-1)) {
        return;
    }
    QFile file(cacheFile);
    if (file.open(QIODevice::ReadWrite | QIODevice::ExistingOnly)) {
        file.setFileTime(now, QFileDevice::FileModificationTime);
    }
}

void ThumbnailCacheManager::noteCacheWrite(const QString &cacheDir, const QString &cacheFile)
{
    const qint64 size = QFileInfo(cacheFile).size();
    if (g_writtenBytes.fetch_add(size) + size < g_checkEveryBytes) {
        return;
    }
    QMutexLocker lock(&g_scheduleMutex);
    if (g_writtenBytes < g_checkEveryBytes
        || (g_lastCheck.isValid() && g_lastCheck.elapsed() < g_minIntervalMs)) {
        return;
    }
    g_lastCheck.start();
    g_writtenBytes = 0;
    QThreadPool::globalInstance()->start([cacheDir] { cleanupIfNeeded(cacheDir); });
}

void ThumbnailCacheManager::setLimitsForTesting(qint64 limitBytes, qint64 checkEveryBytes,
                                                int minIntervalMs)
{
    QMutexLocker lock(&g_scheduleMutex);
    g_limitBytes = limitBytes > 0 ? limitBytes : kCacheLimitBytes;
    g_checkEveryBytes = checkEveryBytes > 0 ? checkEveryBytes : kCheckEveryBytes;
    g_minIntervalMs = minIntervalMs > 0 ? minIntervalMs : kMinCheckIntervalMs;
    g_writtenBytes = 0;
    g_lastCheck.invalidate();
}

QString ThumbnailCacheManager::cacheFilePath(const QString &cacheDir, const QString &sourcePath,
                                             FileStamp stamp, bool video)
{
    const QString keySource = sourcePath + QLatin1Char('|')
        + QString::number(stamp.mtimeSecs) + QLatin1Char('|')
        + QString::number(stamp.size) + QLatin1Char('|')
        + (video ? QStringLiteral("video|") + QString::number(VideoThumbnailWorker::ThumbnailSize)
                 : QString::number(ThumbnailWorker::ThumbnailSize));
    const QString hash = QString::fromLatin1(
        QCryptographicHash::hash(keySource.toUtf8(), QCryptographicHash::Sha1).toHex());
    return cacheDir + QLatin1Char('/') + hash.left(2) + QLatin1Char('/')
         + hash + QStringLiteral(".thumb");
}

QStringList ThumbnailCacheManager::thumbnailFiles(const QString &cacheDir, const QString &sourcePath,
                                                  const QSharedPointer<FileStampIndex> &stamps)
{
    // Otisk z výpisu složky i ze současného stavu — liší se, když se soubor mezitím změnil.
    const FileStamp listed = FileStampIndex::resolve(stamps, sourcePath);
    const FileStamp current = FileStampIndex::resolve({}, sourcePath);
    QStringList files;
    for (const FileStamp &stamp : {listed, current}) {
        for (const bool video : {false, true}) {
            files.append(cacheFilePath(cacheDir, sourcePath, stamp, video));
        }
    }
    files.removeDuplicates();
    return files;
}

void ThumbnailCacheManager::removeThumbnails(const QStringList &thumbnailFiles)
{
    for (const QString &file : thumbnailFiles) {
        QFile::remove(file);
    }
}

int ThumbnailCacheManager::removeLegacyLayout(const QString &rootDir, const QStringList &profiles)
{
    if (profiles.isEmpty()) {
        return 0;
    }
    static const QRegularExpression shardName(QRegularExpression::anchoredPattern(
        QStringLiteral("[0-9a-f]{2}")));
    const QDir root(rootDir);
    int removed = 0;
    const QStringList names = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
    for (const QString &name : names) {
        // Profil se může jmenovat třeba "ab".
        if (!shardName.match(name).hasMatch() || profiles.contains(name, Qt::CaseInsensitive)) {
            continue;
        }
        const QFileInfoList entries = QDir(root.filePath(name)).entryInfoList(
            QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
        const bool onlyThumbs = std::all_of(entries.cbegin(), entries.cend(), [](const QFileInfo &e) {
            return e.isFile() && !e.isSymLink() && e.fileName().endsWith(QLatin1String(".thumb"));
        });
        if (!onlyThumbs) {
            continue;
        }
        for (const QFileInfo &entry : entries) {
            removed += QFile::remove(entry.absoluteFilePath()) ? 1 : 0;
        }
        root.rmdir(name);
    }
    return removed;
}

} // namespace pictureviewer
