#include "core/CloudFile.hpp"

#include <QDir>
#include <QFile>

#ifdef Q_OS_WIN
#include <windows.h>
#elif defined(Q_OS_MACOS)
#include <sys/stat.h>
#endif

namespace pictureviewer {

namespace {
std::function<bool(const QString &)> g_testCheck;
}

void setCloudOnlyCheckForTesting(std::function<bool(const QString &)> check)
{
    g_testCheck = std::move(check);
}

bool isCloudOnly(const QString &path)
{
    if (g_testCheck) {
        return g_testCheck(path);
    }
#ifdef Q_OS_WIN
    // Síťové cesty vynechat: dotaz na atributy tam stojí čas a cloud tam není.
    if (path.startsWith(QLatin1String("//"))) {
        return false;
    }
    if (path.size() > 1 && path.at(1) == u':') {   // namapovaný síťový disk
        const wchar_t root[] = {static_cast<wchar_t>(path.at(0).unicode()), L':', L'\\', L'\0'};
        if (GetDriveTypeW(root) == DRIVE_REMOTE) {
            return false;
        }
    }
    const DWORD attributes = GetFileAttributesW(
        reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(path).utf16()));
    constexpr DWORD kRecallOnOpen = 0x00040000;
    constexpr DWORD kRecallOnDataAccess = 0x00400000;
    return attributes != INVALID_FILE_ATTRIBUTES
           && (attributes & (FILE_ATTRIBUTE_OFFLINE | kRecallOnOpen | kRecallOnDataAccess)) != 0;
#elif defined(Q_OS_MACOS)
    if (path.startsWith(QLatin1String("/Volumes/"))) {
        return false;
    }
    struct stat info {};
    return ::stat(QFile::encodeName(path).constData(), &info) == 0
           && (info.st_flags & SF_DATALESS) != 0;
#else
    Q_UNUSED(path)
    return false;
#endif
}

} // namespace pictureviewer
