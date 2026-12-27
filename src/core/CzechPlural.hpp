#pragma once

#include <QLocale>
#include <QString>

namespace pictureviewer {

// Tvar podle počtu: 1 soubor, 2–4 soubory, 0 a 5+ souborů.
inline QString czechPlural(qint64 count, const QString &one, const QString &few, const QString &many)
{
    if (count == 1) {
        return one;
    }
    return count >= 2 && count <= 4 ? few : many;
}

// "1 soubor", "3 soubory", "1 250 souborů" (oddělovač tisíců podle systému).
inline QString fileCountText(qint64 count)
{
    return QLocale().toString(count) + QLatin1Char(' ')
           + czechPlural(count, QStringLiteral("soubor"), QStringLiteral("soubory"),
                         QStringLiteral("souborů"));
}

} // namespace pictureviewer
