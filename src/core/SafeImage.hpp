#pragma once

#include <QBuffer>
#include <QByteArray>
#include <QImageReader>
#include <QString>

namespace pictureviewer {

// SVG smí přes <image href> načíst libovolný soubor z disku (na Windows i ze
// sítě, což prozradí přihlašovací otisk). Vrátí kopii bez odkazů mimo samotný
// dokument; prázdný výsledek = neplatné, komprimované nebo po rozvinutí <use>
// příliš velké SVG.
QByteArray withoutExternalReferences(const QByteArray &svg);

// Nastaví čtečce soubor; SVG čte z očištěné kopie v paměti.
// buffer musí žít aspoň tak dlouho jako reader.
void setImageSource(QImageReader &reader, QBuffer &buffer, const QString &path);
// Totéž pro čtečku, která už zdroj (soubor path) má.
void sanitizeSvgSource(QImageReader &reader, QBuffer &buffer, const QString &path);

} // namespace pictureviewer
