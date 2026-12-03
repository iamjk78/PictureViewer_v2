#pragma once

#include <QByteArray>
#include <QFile>
#include <QString>
#include <QThreadPool>

#include <atomic>
#include <memory>
#include <optional>

namespace pictureviewer {

using CancelFlag = std::shared_ptr<std::atomic<bool>>;

inline CancelFlag makeCancelFlag() { return std::make_shared<std::atomic<bool>>(false); }

// Fond pro čtení souborů na pozadí. Čtení z mrtvého síťového disku nejde
// přerušit a nesmí vyčerpat globální fond, na kterém běží výpis složky.
// Záměrně se neruší: jeho destruktor by na zaseknuté čtení čekal.
inline QThreadPool *ioPool()
{
    static QThreadPool *pool = [] {
        auto *created = new QThreadPool;
        created->setMaxThreadCount(6);
        return created;
    }();
    return pool;
}

// Přečte nejvýš maxBytes ze začátku souboru po částech, aby šlo čtení ze sítě
// po opuštění souboru ukončit. Prázdné = zrušeno nebo chyba.
inline std::optional<QByteArray> readUnlessCancelled(const QString &path, qint64 maxBytes,
                                                     const std::atomic<bool> &cancelled)
{
    constexpr qint64 kChunk = 256 * 1024;
    QFile file(path);
    if (cancelled || !file.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }
    QByteArray data;
    while (data.size() < maxBytes) {
        const QByteArray chunk = file.read(qMin(kChunk, maxBytes - data.size()));
        if (cancelled || file.error() != QFileDevice::NoError) {
            return std::nullopt;
        }
        if (chunk.isEmpty()) {
            break;
        }
        data += chunk;
    }
    return data;
}

} // namespace pictureviewer
