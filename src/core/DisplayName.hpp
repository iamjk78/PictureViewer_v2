#pragma once

#include <QString>

namespace pictureviewer {

// Název souboru do textu dialogu nebo popisku. Qt text se značkami vysází jako
// HTML — na macOS smí název obsahovat < a >, takže by se dal zneužít.
inline QString shownName(QString name)
{
    name.replace(u'<', u'‹');
    name.replace(u'>', u'›');
    return name;
}

} // namespace pictureviewer
