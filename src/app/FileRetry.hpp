#pragma once

#include "core/DiagLog.hpp"
#include "core/ImageSaveFormat.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QStorageInfo>
#include <QTimer>

#include <filesystem>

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

// Přesun souboru. Mezi disky je to kopie a smazání zdroje: zachová čas změny
// (řazení podle data) a opakuje jen to smazání, ne celou kopii.
inline bool moveFile(const QString &from, const QString &to)
{
    if (QStorageInfo(from).rootPath() == QStorageInfo(QFileInfo(to).absolutePath()).rootPath()) {
        return tryWithRetry([&] { return QFile::rename(from, to); });
    }
    const QFileInfo source(from);
    const QDateTime modified = source.lastModified();
    const QDateTime created = source.birthTime();
    const FileExtras extras(from);   // štítky a komentáře Finderu kopie nepřenáší
    if (!QFile::copy(from, to)) {
        return false;
    }
    extras.applyTo(to);
    QFile copy(to);
    if (copy.open(QIODevice::ReadWrite)) {
        if (created.isValid()) {
            copy.setFileTime(created, QFileDevice::FileBirthTime);
        }
        copy.setFileTime(modified, QFileDevice::FileModificationTime);
        copy.close();
    }
    if (tryWithRetry([&] { return QFile::remove(from); })) {
        return true;
    }
    QFile::remove(to);   // zdroj zůstal — nenechávat dva
    return false;
}

} // namespace pictureviewer
