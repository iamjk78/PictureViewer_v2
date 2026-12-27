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
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace pictureviewer {

namespace {

struct ScannedFile {
    QString path;
    ListedFile file;
    // Klíč pro přirozené řazení se počítá až při prvním porovnání jmen: opakované
    // QCollator::compare() je výrazně dražší, ale řazení podle data s různými
    // časy jména neporovnává vůbec.
    mutable std::optional<QCollatorSortKey> nameKey;
};

void sortScannedFiles(std::vector<ScannedFile> &files, SortKey sortKey, bool ascending)
{
    // Přirozené locale-aware řazení (sdílený collator — viz core/Collation.hpp).
    const QCollator collator = makeNaturalCollator();
    const auto nameKey = [&collator](const ScannedFile &f) -> const QCollatorSortKey & {
        if (!f.nameKey) {
            f.nameKey = collator.sortKey(f.file.name);
        }
        return *f.nameKey;
    };

    // Strict-weak-ordering pro vzestupné řazení. Sestupné se získá prohozením
    // argumentů (lessThan(b, a)) — negace (!lessThan) by u shodných klíčů
    // porušila ostré uspořádání a vedla k UB ve std::sort.
    const auto lessThan = [&](const ScannedFile &a, const ScannedFile &b) {
        if (sortKey == SortKey::Date) {
            const auto timeA = std::pair(a.file.mtimeSecs, a.file.mtimeNsecs);
            const auto timeB = std::pair(b.file.mtimeSecs, b.file.mtimeNsecs);
            if (timeA != timeB) {
                return timeA < timeB;
            }
        } else if (sortKey == SortKey::Size && a.file.size != b.file.size) {
            return a.file.size < b.file.size;
        }
        return nameKey(a).compare(nameKey(b)) < 0;   // shodný klíč → podle názvu
    };

    std::sort(files.begin(), files.end(), [&](const ScannedFile &a, const ScannedFile &b) {
        return ascending ? lessThan(a, b) : lessThan(b, a);
    });
}

} // namespace

QStringList ImageCatalog::loadFolder(const QString &folderPath, bool includePdf,
                                     SortKey sortKey, bool ascending,
                                     bool includeImages, bool includeVideos,
                                     FileStampIndex *stamps,
                                     const std::function<bool()> &isCancelled) const
{
    return loadFolderStreaming(folderPath, includePdf, ascending, includeImages, includeVideos,
                               isCancelled, {}, 500, 300, stamps, sortKey);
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
                                              FileStampIndex *stamps,
                                              SortKey sortKey,
                                              QStringList *subfolders) const
{
    const QDir directory(folderPath);
    QElapsedTimer existsTimer;
    existsTimer.start();
    const bool folderExists = directory.exists();
    diag::log(QStringLiteral("výpis: kontrola existence složky %1 ms").arg(existsTimer.elapsed()));
    if (!folderExists) {
        throw std::runtime_error(QString("Cesta není složka: %1").arg(folderPath).toStdString());
    }

    std::function<void(const QString &)> onSubfolder;
    if (subfolders != nullptr) {
        onSubfolder = [subfolders](const QString &name) { subfolders->append(name); };
    }

    std::vector<ScannedFile> all;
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
        all.push_back({path, file, std::nullopt});
        if (!onBatch) {
            return true;
        }
        batch.append(path);
        if (batch.size() >= maxBatch || sinceFlush.elapsed() >= flushMs) {
            onBatch(batch);
            batch.clear();
            sinceFlush.restart();
        }
        return true;
    }, onSubfolder);
    if (cancelled) {
        return {};
    }
    if (!listed) {
        // Nečitelná složka (práva, odpojené úložiště) nebo chyba uprostřed výpisu:
        // bez výjimky by se zobrazila jako prázdná, resp. neúplná složka.
        throw std::runtime_error(
            QString("Složku se nepodařilo přečíst: %1").arg(folderPath).toStdString());
    }
    if (!batch.isEmpty() && !(isCancelled && isCancelled())) {
        onBatch(batch);
    }
    if (isCancelled && isCancelled()) {
        return {};
    }

    sortScannedFiles(all, sortKey, ascending);

    QStringList files;
    files.reserve(static_cast<qsizetype>(all.size()));
    for (const ScannedFile &scanned : all) {
        files.append(scanned.path);
    }
    return files;
}

} // namespace pictureviewer
