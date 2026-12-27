#pragma once

#include "core/DiagLog.hpp"
#include "core/FileNaming.hpp"
#include "core/ImageSaveFormat.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QTimer>

#include <filesystem>

#ifdef Q_OS_WIN
#include <io.h>
#else
#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace pictureviewer {

// Opakuje souborovou operaci, dokud neuspěje nebo nedojdou pokusy.
// Mezi pokusy zpracovává event loop (bez uživatelského vstupu) — na Windows
// uvolňuje Media Foundation handle videa asynchronně, takže rename/delete
// hned po zastavení přehrávání může selhat a o chvíli později uspět.
// Výchozí 8 × 250 ms = okno 2 sekundy.
template <typename Op>
bool tryWithRetry(Op op, int attempts = 8, int delayMs = 250)
{
    // Do logu jen pomalé nebo opakované operace (přes síť trvá i jeden pokus
    // desetiny sekundy, a UI je po tu dobu zablokované).
    QElapsedTimer timer;
    timer.start();
    auto report = [&](bool ok, int tries) {
        if (tries > 1 || timer.elapsed() >= 150) {
            diag::log(QStringLiteral("souborová operace: %1 po %2 pokusech, %3 ms (UI vlákno)")
                          .arg(ok ? QStringLiteral("OK") : QStringLiteral("SELHALA")).arg(tries).arg(timer.elapsed()));
        }
    };
    for (int i = 0; i < attempts; ++i) {
        if (op()) {
            report(true, i + 1);
            return true;
        }
        if (i + 1 < attempts) {
            QEventLoop loop;
            QTimer::singleShot(delayMs, &loop, &QEventLoop::quit);
            loop.exec(QEventLoop::ExcludeUserInputEvents);
        }
    }
    report(false, attempts);
    return false;
}

// Zkopíruje soubor přes případný existující cíl. Ten se nahradí až hotovou
// kopií, takže při plném disku nebo výpadku sítě zůstane, jaký byl.
inline bool replaceByCopy(const QString &from, const QString &to)
{
    const QString partial = to + QStringLiteral(".%1.part").arg(QCoreApplication::applicationPid());
    QFile::remove(partial);
    if (!QFile::copy(from, partial)) {
        QFile::remove(partial);
        return false;
    }
    std::error_code error;
    std::filesystem::rename(std::filesystem::path(partial.toStdU16String()),
                            std::filesystem::path(to.toStdU16String()), error);
    if (error) {
        QFile::remove(partial);
        return false;
    }
    return true;
}

// Přesun do koše. Windows umí u disku bez koše ohlásit úspěch, a soubor nechat.
inline bool trashFile(const QString &path)
{
    return QFile::moveToTrash(path) && !QFileInfo::exists(path);
}

// Přejmenuje bez kopírování a přepisování; čeká jen na soubor, který někdo drží.
inline filenaming::RenameResult renameWhenFree(const QString &from, const QString &to)
{
    auto result = filenaming::RenameResult::Busy;
    tryWithRetry([&] {
        result = filenaming::renameNoReplace(from, to);
        return result != filenaming::RenameResult::Busy;
    });
    if (result == filenaming::RenameResult::Failed) {
        diag::log(QStringLiteral("přesun souboru: SELHAL bez opakování (zámek, oprávnění nebo chybějící soubor)"));
    }
    return result;
}

// Zámek (Finder → Zamčeno), který smazání zdroje spolehlivě zablokuje.
inline bool isLockedAgainstDelete(const QString &path)
{
#ifdef Q_OS_MACOS
    struct stat info = {};
    return ::lstat(QFile::encodeName(path).constData(), &info) == 0
        && (info.st_flags & (UF_IMMUTABLE | UF_APPEND | SF_IMMUTABLE | SF_APPEND)) != 0;
#else
    Q_UNUSED(path)
    return false;
#endif
}

// Smaže NAŠI kopii, i když po zdroji zdědila zámek nebo ochranu proti zápisu.
inline void removeOwnCopy(const QString &path)
{
#ifdef Q_OS_MACOS
    ::lchflags(QFile::encodeName(path).constData(), 0);
#endif
    if (!QFile::remove(path)) {
        QFile::setPermissions(path, QFile::permissions(path) | QFileDevice::WriteOwner | QFileDevice::WriteUser);
        QFile::remove(path);
    }
}

// Dostane kopii z mezipaměti na disk. Selže jen při skutečné chybě zápisu —
// některá síťová sdílení synchronizaci neumějí.
inline bool syncToDisk(QFile &file)
{
#ifdef Q_OS_WIN
    return ::_commit(file.handle()) == 0;
#else
    return ::fsync(file.handle()) == 0 || errno == ENOTSUP || errno == EINVAL;
#endif
}

// Kopie se všemi vlastnostmi zdroje, zapsaná na disk a ověřená velikostí.
inline bool copyForMove(const QString &from, const QString &copyPath)
{
    const QFileInfo source(from);
    const qint64 size = source.size();
    const QDateTime modified = source.lastModified();
    const QDateTime created = source.birthTime();
    const FileExtras extras(from);   // štítky a komentáře Finderu kopie nepřenáší
    if (!QFile::copy(from, copyPath)) {
        return false;
    }
    // Soubor jen pro čtení by nešel otevřít pro nastavení času a synchronizaci.
    const QFileDevice::Permissions permissions = QFile::permissions(copyPath);
    const bool readOnly = !(permissions & QFileDevice::WriteUser);
    if (readOnly) {
        QFile::setPermissions(copyPath, permissions | QFileDevice::WriteOwner | QFileDevice::WriteUser);
    }
    extras.applyTo(copyPath);
    QFile copy(copyPath);
    if (!copy.open(QIODevice::ReadWrite)) {
        return false;
    }
    if (created.isValid()) {
        copy.setFileTime(created, QFileDevice::FileBirthTime);
    }
    copy.setFileTime(modified, QFileDevice::FileModificationTime);
    const bool synced = syncToDisk(copy);
    copy.close();
    if (readOnly) {
        QFile::setPermissions(copyPath, permissions);
    }
    // Zdroj se mohl během dlouhé kopie změnit — pak ho nejde smazat bez ztráty.
    const QFileInfo sourceNow(from);
    return synced && QFileInfo(copyPath).size() == size
        && sourceNow.size() == size && sourceNow.lastModified() == modified;
}

// Smaže zdroj po ověřené kopii. Windows nesmaže soubor jen pro čtení, příznak se
// proto na tu chvíli odebere.
inline bool removeMovedSource(const QString &path)
{
#ifdef Q_OS_WIN
    const QFileDevice::Permissions permissions = QFile::permissions(path);
    const bool readOnly = !(permissions & QFileDevice::WriteUser);
    if (readOnly) {
        QFile::setPermissions(path, permissions | QFileDevice::WriteOwner | QFileDevice::WriteUser);
    }
    const bool removed = tryWithRetry([&] { return QFile::remove(path); });
    if (readOnly && !removed) {
        QFile::setPermissions(path, permissions);
    }
    return removed;
#else
    return tryWithRetry([&] { return QFile::remove(path); });
#endif
}

// Přesun souboru; existující cíl nikdy nepřepíše. Mezi disky je to kopie
// a smazání zdroje: zachová čas změny (řazení podle data) a opakuje jen to
// smazání, ne celou kopii.
inline bool moveFile(const QString &from, const QString &to)
{
    using filenaming::RenameResult;
    const RenameResult renamed = renameWhenFree(from, to);
    if (renamed != RenameResult::OtherVolume) {
        return renamed == RenameResult::Ok;
    }
    if (QFileInfo::exists(to) || isLockedAgainstDelete(from)) {
        return false;   // nekopírovat zbytečně třeba gigabajty
    }
    // Pod konečným názvem se objeví až hotová kopie.
    const QString partial = QFileInfo(to).absolutePath()
        + QStringLiteral("/.pv-move-%1.part").arg(QCoreApplication::applicationPid());
    removeOwnCopy(partial);
    if (!copyForMove(from, partial) || renameWhenFree(partial, to) != RenameResult::Ok) {
        removeOwnCopy(partial);
        return false;
    }
    if (removeMovedSource(from)) {
        return true;
    }
    // Síť umí ohlásit chybu i po provedeném smazání a zdroj mohl smazat i někdo
    // jiný nebo odpojený disk — pak je kopie jediný dosažitelný exemplář.
    const QFileInfo remaining(from);
    if (!remaining.exists() && !remaining.isSymLink()) {
        return true;
    }
    if (remaining.size() == QFileInfo(to).size()) {
        removeOwnCopy(to);   // zdroj zůstal celý — nenechávat dva
    }
    return false;
}

} // namespace pictureviewer
