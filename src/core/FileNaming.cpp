#include "core/FileNaming.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace pictureviewer::filenaming {

namespace {

#ifdef Q_OS_WIN
// Předpona \\?\ ruší limit 260 znaků na cestu.
std::wstring extendedPath(const QString &path)
{
    const QString native = QDir::toNativeSeparators(QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
    if (native.startsWith(QLatin1String("\\\\?\\"))) {
        return native.toStdWString();
    }
    if (native.startsWith(QLatin1String("\\\\"))) {
        return (QStringLiteral("\\\\?\\UNC\\") + native.mid(2)).toStdWString();
    }
    return (QStringLiteral("\\\\?\\") + native).toStdWString();
}
#else
RenameResult resultFromErrno(int error)
{
    switch (error) {
    case EEXIST:
        return RenameResult::TargetExists;
    case EXDEV:
        return RenameResult::OtherVolume;
    case EBUSY:
    case EAGAIN:
    case EINTR:
    case ETXTBSY:
        return RenameResult::Busy;
    default:
        return RenameResult::Failed;
    }
}

// Pro svazky bez RENAME_EXCL (exFAT, některá síťová sdílení): název se nejdřív
// výhradně obsadí prázdným souborem a ten se pak přejmenováním nahradí.
RenameResult renameOverPlaceholder(const char *from, const char *to)
{
    struct stat source = {};
    if (::lstat(from, &source) != 0) {   // bez zdroje by v cíli zbyl prázdný soubor
        return resultFromErrno(errno);
    }
    const int placeholder = ::open(to, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
    if (placeholder < 0) {
        return resultFromErrno(errno);
    }
    ::close(placeholder);
    if (::rename(from, to) == 0) {
        return RenameResult::Ok;
    }
    const RenameResult result = resultFromErrno(errno);
    // Síť může ohlásit chybu i po provedeném přesunu — pak je v cíli jediný
    // exemplář dat, a ten se smazat nesmí.
    struct stat target = {};
    struct stat remaining = {};
    if (::lstat(from, &remaining) == 0 && ::lstat(to, &target) == 0 && target.st_size == 0) {
        ::unlink(to);
    }
    return result;
}
#endif

} // namespace

QStringList groupTargetPaths(const QStringList &files,
                             const QString &targetFolder,
                             const QString &newBaseName)
{
    QStringList targets;
    targets.reserve(files.size());

    const QDir dir(targetFolder);
    for (const QString &file : files) {
        // suffix(), ne completeSuffix() — u „dovolena.2024.01.jpg" je příponou
        // jen „jpg"; zbytek patří k názvu. Stejnou konvenci používá
        // CompanionFinder (completeBaseName), takže se skupina spáruje i po
        // přejmenování.
        const QString suffix = QFileInfo(file).suffix();
        const QString name = suffix.isEmpty() ? newBaseName
                                              : newBaseName + QLatin1Char('.') + suffix;
        targets.append(dir.filePath(name));
    }
    return targets;
}

QStringList groupTargetPaths(const QStringList &files, const QString &targetFolder)
{
    QStringList targets;
    targets.reserve(files.size());

    const QDir dir(targetFolder);
    for (const QString &file : files) {
        targets.append(dir.filePath(QFileInfo(file).fileName()));
    }
    return targets;
}

QString firstExistingTarget(const QStringList &targetPaths)
{
    for (const QString &path : targetPaths) {
        if (QFile::exists(path)) {
            return path;
        }
    }
    return {};
}

QString firstExistingTarget(const QStringList &targetPaths, const QStringList &sourcePaths)
{
    for (int i = 0; i < targetPaths.size(); ++i) {
        const QString &path = targetPaths.at(i);
        if (!QFile::exists(path)) {
            continue;
        }
        if (i < sourcePaths.size() && QFileInfo(sourcePaths.at(i)) == QFileInfo(path)) {
            continue;   // cíl je tentýž soubor (jen jiná velikost písmen)
        }
        return path;
    }
    return {};
}

bool isValidBaseName(const QString &name)
{
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String("..")) {
        return false;
    }
    for (const QChar c : name) {
        if (c == QLatin1Char('/') || c == QLatin1Char('\\') || c == QLatin1Char(':') || c.unicode() < 0x20) {
            return false;
        }
#ifdef Q_OS_WIN
        if (QStringLiteral("<>\"|?*").contains(c)) {
            return false;
        }
#endif
    }
#ifdef Q_OS_WIN
    if (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' '))) {
        return false;
    }
#endif
    return true;
}

RenameResult renameNoReplace(const QString &from, const QString &to)
{
#ifdef Q_OS_WIN
    // Bez MOVEFILE_REPLACE_EXISTING a MOVEFILE_COPY_ALLOWED.
    if (MoveFileExW(extendedPath(from).c_str(), extendedPath(to).c_str(), 0)) {
        return RenameResult::Ok;
    }
    switch (GetLastError()) {
    case ERROR_ALREADY_EXISTS:
    case ERROR_FILE_EXISTS:
        return RenameResult::TargetExists;
    case ERROR_NOT_SAME_DEVICE:
        return RenameResult::OtherVolume;
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
    case ERROR_ACCESS_DENIED:   // hlásí se i přechodně (antivirus, dobíhající smazání)
        return RenameResult::Busy;
    default:
        return RenameResult::Failed;
    }
#else
    const QByteArray source = QFile::encodeName(from);
    const QByteArray target = QFile::encodeName(to);
#ifdef Q_OS_MACOS
    if (::renamex_np(source.constData(), target.constData(), RENAME_EXCL) == 0) {
        return RenameResult::Ok;
    }
    if (errno != ENOTSUP && errno != EOPNOTSUPP && errno != ENOSYS && errno != EINVAL) {
        return resultFromErrno(errno);
    }
#endif
    return renameOverPlaceholder(source.constData(), target.constData());
#endif
}

bool renameFile(const QString &from, const QString &to)
{
    if (from != to && QFileInfo(from) == QFileInfo(to)) {
        // Jen velikost písmen: oklikou přes dočasný název v téže složce.
        const QString temp = from + QStringLiteral(".pv-rename-tmp");
        if (renameNoReplace(from, temp) != RenameResult::Ok) {
            return false;
        }
        if (renameNoReplace(temp, to) == RenameResult::Ok) {
            return true;
        }
        renameNoReplace(temp, from);   // vrátit původní stav
        return false;
    }
    return renameNoReplace(from, to) == RenameResult::Ok;
}

} // namespace pictureviewer::filenaming
