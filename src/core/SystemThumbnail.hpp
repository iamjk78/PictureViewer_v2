#pragma once

#include "core/ImageFormats.hpp"

#include <QImage>

namespace pictureviewer {

// Kancelářský soubor, jehož miniaturu umí dodat systém (zatím jen macOS Quick
// Look). Jinde vznikne miniatura až po otevření souboru.
inline bool hasSystemThumbnail(const QString &suffix)
{
#ifdef Q_OS_MACOS
    return isOfficeFile(suffix);
#else
    Q_UNUSED(suffix)
    return false;
#endif
}

#ifdef Q_OS_MACOS
// Miniatura od systému; delší strana nejvýš size. Blokuje — jen z pracovního
// vlákna. Prázdný obrázek = systém ji nedodal.
QImage systemThumbnail(const QString &path, int size);
#endif

} // namespace pictureviewer
