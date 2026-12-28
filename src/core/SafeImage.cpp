#include "core/SafeImage.hpp"

#include <QHash>
#include <QList>
#include <QRegularExpression>
#include <QFile>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#ifdef Q_OS_WIN
#include <QtPlugin>
// Tady, aby se plugin přilinkoval do všeho, co přes setImageSource() čte obrázky.
Q_IMPORT_PLUGIN(HeifImagePlugin)
#endif

namespace pictureviewer {

namespace {

constexpr qint64 kMaxSvgBytes = 20 * 1024 * 1024;
// <use> umí z pár set bajtů udělat miliardy vykreslovaných prvků.
constexpr qint64 kMaxExpandedElements = 200'000;
constexpr int kMaxExpansionDepth = 500;

struct Node {
    QList<int> children;
    QString use;         // id, na které odkazuje <use>
    qint64 total = -1;   // počet prvků po rozvinutí; -2 = právě se počítá
};

qint64 expandedSize(QList<Node> &nodes, const QHash<QString, int> &ids, int index, int depth)
{
    if (depth > kMaxExpansionDepth) {
        return kMaxExpandedElements + 1;
    }
    if (nodes[index].total != -1) {
        return qMax<qint64>(0, nodes[index].total);   // cyklus se nepočítá
    }
    nodes[index].total = -2;
    qint64 total = 1;
    QList<int> parts = nodes[index].children;
    if (const int target = ids.value(nodes[index].use, -1); target >= 0) {
        parts.append(target);
    }
    for (const int part : std::as_const(parts)) {
        total += expandedSize(nodes, ids, part, depth + 1);
        if (total > kMaxExpandedElements) {
            total = kMaxExpandedElements + 1;
            break;
        }
    }
    nodes[index].total = total;
    return total;
}

// Odkaz uvnitř dokumentu, nebo vložený rastrový obrázek. Obsah data: se ověřuje
// podle hlavičky — vložené SVG by si mohlo odkazovat ven samo.
bool isLocalReference(QStringView value)
{
    const QStringView trimmed = value.trimmed();
    if (trimmed.startsWith(u'#')) {
        return true;
    }
    // Jen přesný tvar: jiné zápisy (procenta, parametry) by Qt mohlo číst jinak.
    static const QRegularExpression raster(QStringLiteral(
        "\\Adata:image/(?:png|jpe?g|gif);base64,([A-Za-z0-9+/=\\s]*+)\\z"));
    const QRegularExpressionMatch match = raster.match(trimmed.toString());
    if (!match.hasMatch()) {
        return false;
    }
    const QByteArray data = QByteArray::fromBase64(match.captured(1).toLatin1());
    return data.startsWith("\x89PNG") || data.startsWith("\xff\xd8\xff") || data.startsWith("GIF8");
}

} // namespace

QByteArray withoutExternalReferences(const QByteArray &svg)
{
    QXmlStreamReader xml(svg);
    xml.setNamespaceProcessing(false);   // xmlns i předpony se opíší, jak jsou

    QByteArray result;
    QXmlStreamWriter writer(&result);
    QList<Node> nodes;
    QList<int> open;
    QHash<QString, int> ids;
    while (!xml.atEnd()) {
        switch (xml.readNext()) {
        case QXmlStreamReader::StartElement:
            writer.writeStartElement(xml.qualifiedName().toString());
            if (open.size() >= kMaxExpansionDepth || nodes.size() >= kMaxExpandedElements) {
                return {};
            }
            if (!open.isEmpty()) {
                nodes[open.last()].children.append(static_cast<int>(nodes.size()));
            }
            open.append(static_cast<int>(nodes.size()));
            nodes.append(Node{});
            for (const QXmlStreamAttribute &attribute : xml.attributes()) {
                const QStringView name = attribute.qualifiedName();
                const bool isReference = name == QLatin1String("href")
                                         || name.endsWith(QLatin1String(":href"));
                if (name == QLatin1String("id") || name == QLatin1String("xml:id")) {
                    ids.insert(attribute.value().toString(), open.last());
                } else if (isReference && xml.qualifiedName().endsWith(QLatin1String("use"))
                           && attribute.value().trimmed().startsWith(u'#')) {
                    nodes[open.last()].use = attribute.value().trimmed().sliced(1).toString();
                }
                if (!isReference || isLocalReference(attribute.value())) {
                    writer.writeAttribute(name.toString(), attribute.value().toString());
                }
            }
            break;
        case QXmlStreamReader::EndElement:
            writer.writeEndElement();
            if (!open.isEmpty()) {
                open.removeLast();
            }
            break;
        case QXmlStreamReader::Characters:
            writer.writeCharacters(xml.text().toString());
            break;
        default:   // DTD (entity už jsou rozvinuté), komentáře, instrukce
            break;
        }
    }
    if (xml.hasError() || nodes.isEmpty()
        || expandedSize(nodes, ids, 0, 0) > kMaxExpandedElements) {
        return {};
    }
    return result;
}

void setImageSource(QImageReader &reader, QBuffer &buffer, const QString &path)
{
    reader.setFileName(path);
    sanitizeSvgSource(reader, buffer, path);
}

void sanitizeSvgSource(QImageReader &reader, QBuffer &buffer, const QString &path)
{
    // Podle obsahu, ne přípony: přejmenované SVG čte tentýž plugin.
    if (!reader.format().startsWith("svg")) {
        return;
    }
    QFile file(path);
    QByteArray svg;
    if (file.size() <= kMaxSvgBytes && file.open(QIODevice::ReadOnly)) {
        svg = withoutExternalReferences(file.readAll());
    }
    buffer.setData(svg);
    buffer.open(QIODevice::ReadOnly);
    reader.setDevice(&buffer);
    reader.setFormat("svg");
}

} // namespace pictureviewer
