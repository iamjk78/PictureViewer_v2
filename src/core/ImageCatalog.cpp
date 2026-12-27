#include "core/ImageCatalog.hpp"

#include "core/BulkDirectoryLister.hpp"
#include "core/Collation.hpp"
#include "core/DiagLog.hpp"
#include "core/FileStampIndex.hpp"
#include "core/ImageFormats.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QString>
#include <algorithm>
#include <utility>

#include <stdexcept>

namespace pictureviewer {

QStringList ImageCatalog::loadFolder(const QString &folderPath, bool includePdf,
                                     SortKey sortKey, bool ascending,
                                     bool includeImages, bool includeVideos,
                                     FileStampIndex *stamps,
                                     const std::function<bool()> &isCancelled) const
{
    const QDir directory(folderPath);
    if (!directory.exists()) {
        throw std::runtime_error(QString("Cesta není složka: %1").arg(folderPath).toStdString());
    }

    // Velikost i čas změny dodá výpis; chybu a zrušení hlásí stejně jako
    // loadFolderStreaming().
    QList<ListedFile> supported;
    bool cancelled = false;
    const bool listed = listFilesBulk(directory.absolutePath(), [&](const ListedFile &file) {
        if (isCancelled && isCancelled()) {
            cancelled = true;
            return false;
        }
        if (isSupportedSuffix(QFileInfo(file.name).suffix(), includePdf, includeImages, includeVideos)) {
            supported.append(file);
            if (stamps != nullptr) {
                stamps->set(directory.absoluteFilePath(file.name), {file.mtimeSecs, file.size});
            }
        }
        return true;
    });
    if (cancelled) {
        return {};
    }
    if (!listed) {
        throw std::runtime_error(
            QString("Složku se nepodařilo přečíst: %1").arg(folderPath).toStdString());
    }

    // Přirozené locale-aware řazení (sdílený collator — viz core/Collation.hpp).
    const QCollator collator = makeNaturalCollator();

    // Strict-weak-ordering pro vzestupné řazení. Sestupné se získá prohozením
    // argumentů (lessThan(b, a)) — negace (!lessThan) by u shodných klíčů
    // porušila ostré uspořádání a vedla k UB ve std::sort.
    auto lessThan = [&](const ListedFile &a, const ListedFile &b) {
        if (sortKey == SortKey::Date) {
            const auto timeA = std::pair(a.mtimeSecs, a.mtimeNsecs);
            const auto timeB = std::pair(b.mtimeSecs, b.mtimeNsecs);
            if (timeA != timeB) {
                return timeA < timeB;
            }
        } else if (sortKey == SortKey::Size && a.size != b.size) {
            return a.size < b.size;
        }
        return collator.compare(a.name, b.name) < 0;   // shodný klíč → podle názvu
    };

    std::sort(supported.begin(), supported.end(), [&](const ListedFile &a, const ListedFile &b) {
        return ascending ? lessThan(a, b) : lessThan(b, a);
    });

    QStringList files;
    files.reserve(supported.size());
    for (const ListedFile &file : std::as_const(supported)) {
        files.append(directory.absoluteFilePath(file.name));
    }
    return files;
}

bool ImageCatalog::isSupportedSuffix(const QString &rawSuffix,
                                     bool includePdf,
                                     bool includeImages,
                                     bool includeVideos) const
{
    const QString suffix = QStringLiteral(".") + rawSuffix;

    if (includeImages && isSupportedImageExtension(suffix)) {
        return true;
    }

    if (includePdf && isSupportedDocumentExtension(suffix)) {
        return true;
    }

    if (m_documentExtensions.contains(suffix.toLower())) {
        return true;
    }

    if (includeVideos && isVideoFile(suffix)) {
        return true;
    }

    return false;
}

QStringList ImageCatalog::loadFolderStreaming(const QString &folderPath,
                                              bool includePdf,
                                              bool ascending,
                                              bool includeImages,
                                              bool includeVideos,
                                              const std::function<bool()> &isCancelled,
                                              const std::function<void(const QStringList &)> &onBatch,
                                              int maxBatch,
                                              int flushMs,
                                              FileStampIndex *stamps) const
{
    const QDir directory(folderPath);
    QElapsedTimer existsTimer;
    existsTimer.start();
    const bool folderExists = directory.exists();
    diag::log(QStringLiteral("výpis: kontrola existence složky %1 ms").arg(existsTimer.elapsed()));
    if (!folderExists) {
        throw std::runtime_error(QString("Cesta není složka: %1").arg(folderPath).toStdString());
    }

    QStringList all;
    QStringList batch;
    bool cancelled = false;
    QElapsedTimer sinceFlush;
    sinceFlush.start();

    // Typ, velikost i čas změny dodá samotný výpis — žádné stat() na soubor.
    const QString dirPath = directory.absolutePath();
    const bool listed = listFilesBulk(dirPath, [&](const ListedFile &file) {
        if (isCancelled && isCancelled()) {
            cancelled = true;
            return false;
        }
        if (!isSupportedSuffix(QFileInfo(file.name).suffix(), includePdf, includeImages, includeVideos)) {
            return true;
        }
        const QString path = directory.absoluteFilePath(file.name);
        if (stamps != nullptr) {
            stamps->set(path, {file.mtimeSecs, file.size});
        }
        all.append(path);
        batch.append(path);
        if (batch.size() >= maxBatch || sinceFlush.elapsed() >= flushMs) {
            if (onBatch) {
                onBatch(batch);
            }
            batch.clear();
            sinceFlush.restart();
        }
        return true;
    });
    if (cancelled) {
        return {};
    }
    if (!listed) {
        // Nečitelná složka (práva, odpojené úložiště) nebo chyba uprostřed výpisu:
        // bez výjimky by se zobrazila jako prázdná, resp. neúplná složka.
        throw std::runtime_error(
            QString("Složku se nepodařilo přečíst: %1").arg(folderPath).toStdString());
    }
    if (!batch.isEmpty() && onBatch && !(isCancelled && isCancelled())) {
        onBatch(batch);
    }
    if (isCancelled && isCancelled()) {
        return {};
    }

    const QCollator collator = makeNaturalCollator();
    std::sort(all.begin(), all.end(), [&](const QString &a, const QString &b) {
        const int cmp = collator.compare(QFileInfo(a).fileName(), QFileInfo(b).fileName());
        return ascending ? cmp < 0 : cmp > 0;
    });
    return all;
}

} // namespace pictureviewer
