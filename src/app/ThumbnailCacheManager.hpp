#pragma once

#include "core/FileStampIndex.hpp"

#include <QFuture>
#include <QImage>
#include <QSharedPointer>
#include <QString>
#include <QStringList>

namespace pictureviewer {

struct CacheUsage {
    qint64 bytes = 0;
    int files = 0;
};

// Správa diskové cache náhledů (<kořen>/PictureViewerThumbs/<profil>/ab/<sha1>.thumb).
// Čas změny souboru náhledu = poslední použití (viz noteCacheHit).
class ThumbnailCacheManager
{
public:
    // Velikost a počet náhledů v cache; prochází celou složku.
    static CacheUsage usage(const QString &cacheDir);
    static QFuture<CacheUsage> usageAsync(const QString &cacheDir);
    static qint64 calculateCacheSize(const QString &cacheDir);

    // Smaže náhledy na pozadí, cizí soubory ve složce nechá; false = něco smazat nešlo.
    static QFuture<bool> clearAsync(const QString &cacheDir);

    // Při dosažení limitu (1 GB) smaže nejdéle nepoužité náhledy, dokud cache
    // neklesne na 90 % limitu. Prochází celou složku — nevolat z UI vlákna.
    static void cleanupIfNeeded(const QString &cacheDir);

    // Zapíše náhled do cache (z libovolného vlákna).
    static void store(const QString &cacheDir, const QString &cacheFile, const QImage &thumbnail);
    // Po načtení náhledu z cache (z libovolného vlákna).
    static void noteCacheHit(const QString &cacheFile);
    // Po zapsání náhledu (z libovolného vlákna). Jednou za čas spustí na pozadí
    // cleanupIfNeeded(), aby limit platil i během dlouhého běhu.
    static void noteCacheWrite(const QString &cacheDir, const QString &cacheFile);
    // Test: malý limit a okamžitá kontrola; nuly = výchozí hodnoty.
    static void setLimitsForTesting(qint64 limitBytes, qint64 checkEveryBytes, int minIntervalMs);

    static QString cacheFilePath(const QString &cacheDir, const QString &sourcePath,
                                 FileStamp stamp, bool video);
    // Soubory náhledů jednoho zdrojového souboru. Klíč obsahuje čas a velikost
    // zdroje, takže se musí zjistit PŘED jeho smazáním, přesunem nebo přepsáním
    // a smazat (removeThumbnails) až po úspěchu.
    static QStringList thumbnailFiles(const QString &cacheDir, const QString &sourcePath,
                                      const QSharedPointer<FileStampIndex> &stamps = {});
    static void removeThumbnails(const QStringList &thumbnailFiles);

    // Úklid rozložení z doby před profily: <kořen>/ab/*.thumb. rootDir je složka
    // PictureViewerThumbs; bez seznamu profilů nedělá nic. Vrací počet smazaných.
    static int removeLegacyLayout(const QString &rootDir, const QStringList &profiles);
};

} // namespace pictureviewer
