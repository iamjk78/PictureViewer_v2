#include "core/TextDocument.hpp"

#include <QSet>
#include <QRegularExpression>
#include <QStringDecoder>

namespace pictureviewer::textdoc {

using namespace Qt::StringLiterals;

namespace {

// Horní polovina kódové stránky Windows-1250. Vlastní tabulka, protože
// QStringDecoder ji bez ICU neumí na všech platformách.
constexpr char16_t kCp1250High[128] = {
    0x20AC, 0xFFFD, 0x201A, 0xFFFD, 0x201E, 0x2026, 0x2020, 0x2021,
    0xFFFD, 0x2030, 0x0160, 0x2039, 0x015A, 0x0164, 0x017D, 0x0179,
    0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0xFFFD, 0x2122, 0x0161, 0x203A, 0x015B, 0x0165, 0x017E, 0x017A,
    0x00A0, 0x02C7, 0x02D8, 0x0141, 0x00A4, 0x0104, 0x00A6, 0x00A7,
    0x00A8, 0x00A9, 0x015E, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x017B,
    0x00B0, 0x00B1, 0x02DB, 0x0142, 0x00B4, 0x00B5, 0x00B6, 0x00B7,
    0x00B8, 0x0105, 0x015F, 0x00BB, 0x013D, 0x02DD, 0x013E, 0x017C,
    0x0154, 0x00C1, 0x00C2, 0x0102, 0x00C4, 0x0139, 0x0106, 0x00C7,
    0x010C, 0x00C9, 0x0118, 0x00CB, 0x011A, 0x00CD, 0x00CE, 0x010E,
    0x0110, 0x0143, 0x0147, 0x00D3, 0x00D4, 0x0150, 0x00D6, 0x00D7,
    0x0158, 0x016E, 0x00DA, 0x0170, 0x00DC, 0x00DD, 0x0162, 0x00DF,
    0x0155, 0x00E1, 0x00E2, 0x0103, 0x00E4, 0x013A, 0x0107, 0x00E7,
    0x010D, 0x00E9, 0x0119, 0x00EB, 0x011B, 0x00ED, 0x00EE, 0x010F,
    0x0111, 0x0144, 0x0148, 0x00F3, 0x00F4, 0x0151, 0x00F6, 0x00F7,
    0x0159, 0x016F, 0x00FA, 0x0171, 0x00FC, 0x00FD, 0x0163, 0x02D9,
};

constexpr char16_t kLatin2High[128] = {
    0x0080, 0x0081, 0x0082, 0x0083, 0x0084, 0x0085, 0x0086, 0x0087,
    0x0088, 0x0089, 0x008A, 0x008B, 0x008C, 0x008D, 0x008E, 0x008F,
    0x0090, 0x0091, 0x0092, 0x0093, 0x0094, 0x0095, 0x0096, 0x0097,
    0x0098, 0x0099, 0x009A, 0x009B, 0x009C, 0x009D, 0x009E, 0x009F,
    0x00A0, 0x0104, 0x02D8, 0x0141, 0x00A4, 0x013D, 0x015A, 0x00A7,
    0x00A8, 0x0160, 0x015E, 0x0164, 0x0179, 0x00AD, 0x017D, 0x017B,
    0x00B0, 0x0105, 0x02DB, 0x0142, 0x00B4, 0x013E, 0x015B, 0x02C7,
    0x00B8, 0x0161, 0x015F, 0x0165, 0x017A, 0x02DD, 0x017E, 0x017C,
    0x0154, 0x00C1, 0x00C2, 0x0102, 0x00C4, 0x0139, 0x0106, 0x00C7,
    0x010C, 0x00C9, 0x0118, 0x00CB, 0x011A, 0x00CD, 0x00CE, 0x010E,
    0x0110, 0x0143, 0x0147, 0x00D3, 0x00D4, 0x0150, 0x00D6, 0x00D7,
    0x0158, 0x016E, 0x00DA, 0x0170, 0x00DC, 0x00DD, 0x0162, 0x00DF,
    0x0155, 0x00E1, 0x00E2, 0x0103, 0x00E4, 0x013A, 0x0107, 0x00E7,
    0x010D, 0x00E9, 0x0119, 0x00EB, 0x011B, 0x00ED, 0x00EE, 0x010F,
    0x0111, 0x0144, 0x0148, 0x00F3, 0x00F4, 0x0151, 0x00F6, 0x00F7,
    0x0159, 0x016F, 0x00FA, 0x0171, 0x00FC, 0x00FD, 0x0163, 0x02D9,
};

constexpr char16_t kCp1252High[128] = {
    0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD,
    0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178,
    0x00A0, 0x00A1, 0x00A2, 0x00A3, 0x00A4, 0x00A5, 0x00A6, 0x00A7,
    0x00A8, 0x00A9, 0x00AA, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x00AF,
    0x00B0, 0x00B1, 0x00B2, 0x00B3, 0x00B4, 0x00B5, 0x00B6, 0x00B7,
    0x00B8, 0x00B9, 0x00BA, 0x00BB, 0x00BC, 0x00BD, 0x00BE, 0x00BF,
    0x00C0, 0x00C1, 0x00C2, 0x00C3, 0x00C4, 0x00C5, 0x00C6, 0x00C7,
    0x00C8, 0x00C9, 0x00CA, 0x00CB, 0x00CC, 0x00CD, 0x00CE, 0x00CF,
    0x00D0, 0x00D1, 0x00D2, 0x00D3, 0x00D4, 0x00D5, 0x00D6, 0x00D7,
    0x00D8, 0x00D9, 0x00DA, 0x00DB, 0x00DC, 0x00DD, 0x00DE, 0x00DF,
    0x00E0, 0x00E1, 0x00E2, 0x00E3, 0x00E4, 0x00E5, 0x00E6, 0x00E7,
    0x00E8, 0x00E9, 0x00EA, 0x00EB, 0x00EC, 0x00ED, 0x00EE, 0x00EF,
    0x00F0, 0x00F1, 0x00F2, 0x00F3, 0x00F4, 0x00F5, 0x00F6, 0x00F7,
    0x00F8, 0x00F9, 0x00FA, 0x00FB, 0x00FC, 0x00FD, 0x00FE, 0x00FF,
};

QString decodeSingleByte(const QByteArray &data, const char16_t *high)
{
    QString result;
    result.resize(data.size());
    for (qsizetype i = 0; i < data.size(); ++i) {
        const auto byte = static_cast<unsigned char>(data.at(i));
        result[i] = byte < 128 ? QChar(byte) : QChar(high[byte - 128]);
    }
    return result;
}

} // namespace

QString decodeCharset(const QByteArray &data, const QByteArray &charset)
{
    if (charset == "windows-1250" || charset == "cp1250") {
        return decodeSingleByte(data, kCp1250High);
    }
    if (charset == "iso-8859-2") {
        return decodeSingleByte(data, kLatin2High);
    }
    if (charset == "windows-1252" || charset == "iso-8859-1") {
        return decodeSingleByte(data, kCp1252High);
    }
    if (!charset.isEmpty() && charset != "us-ascii") {
        QStringDecoder decoder(charset.constData());   // UTF-*, s ICU i další
        if (decoder.isValid()) {
            return decoder.decode(data);
        }
    }
    return decodeText(data);
}

QString decodeText(const QByteArray &data)
{
    if (const auto encoding = QStringConverter::encodingForData(data)) {
        QStringDecoder decoder(*encoding);
        return decoder.decode(data);
    }

    // Stateless se nepoužívá záměrně: ořezaný soubor (limit velikosti) může
    // končit uprostřed vícebajtového znaku a to nesmí shodit detekci UTF-8.
    QStringDecoder utf8(QStringConverter::Utf8);
    const QString text = utf8.decode(data);
    if (!utf8.hasError()) {
        return text;
    }

    return decodeSingleByte(data, kCp1250High);
}

namespace {

QRegularExpressionMatch charsetDeclaration(const QByteArray &html)
{
    static const QRegularExpression declaration(
        QStringLiteral("(?:<meta[^>]+charset|<\\?xml[^>]+encoding)\\s*=\\s*[\"']?([\\w.:-]*)"),
        QRegularExpression::CaseInsensitiveOption);
    return declaration.match(QString::fromLatin1(html.left(16 * 1024)));
}

} // namespace

bool declaresCharset(const QByteArray &html)
{
    return QStringConverter::encodingForData(html) || charsetDeclaration(html).hasMatch();
}

QString decodeHtml(const QByteArray &html)
{
    QStringDecoder utf8(QStringConverter::Utf8);
    const QString text = utf8.decode(html);
    if (QStringConverter::encodingForData(html) || !utf8.hasError()) {
        return decodeText(html);
    }
    const QByteArray charset = charsetDeclaration(html).captured(1).toLatin1().toLower();
    // Deklarace je čitelná jako ASCII, takže UTF-16/32 (a po chybě výš ani UTF-8) platit nemůže.
    return charset.startsWith("utf") ? decodeText(html) : decodeCharset(html, charset);
}

QChar detectCsvDelimiter(const QString &text)
{
    int semicolons = 0;
    int commas = 0;
    int tabs = 0;
    int lines = 0;
    bool quoted = false;
    for (const QChar c : text) {
        if (c == u'"') {
            quoted = !quoted;
        } else if (!quoted) {
            if (c == u'\n') {
                if (semicolons + commas + tabs > 0 || ++lines >= 20) {
                    break;
                }
                continue;
            }
            semicolons += c == u';';
            commas += c == u',';
            tabs += c == u'\t';
        }
    }
    if (tabs > semicolons && tabs > commas) {
        return u'\t';
    }
    return semicolons >= commas && semicolons > 0 ? u';' : u',';
}

QList<QStringList> parseCsv(const QString &text, QChar delimiter, int maxRows)
{
    QList<QStringList> rows;
    QStringList row;
    QString cell;
    bool quoted = false;

    for (qsizetype i = 0; i < text.size() && rows.size() < maxRows; ++i) {
        const QChar c = text.at(i);
        if (quoted) {
            if (c != u'"') {
                cell += c;
            } else if (i + 1 < text.size() && text.at(i + 1) == u'"') {
                cell += c;
                ++i;
            } else {
                quoted = false;
            }
        } else if (c == u'"' && cell.isEmpty()) {
            quoted = true;
        } else if (c == delimiter) {
            row.append(cell);
            cell.clear();
        } else if (c == u'\n') {
            row.append(cell);
            cell.clear();
            rows.append(row);
            row.clear();
        } else if (c != u'\r') {
            cell += c;
        }
    }
    if (rows.size() < maxRows && (!cell.isEmpty() || !row.isEmpty())) {
        row.append(cell);
        rows.append(row);
    }
    return rows;
}

QString indentJson(const QString &json, qsizetype maxLength)
{
    // Hlubší zanoření se už neodsazuje — jinak by podvržený soubor plný závorek
    // narostl kvadraticky.
    constexpr int kMaxIndent = 40;

    QString result;
    int depth = 0;
    bool inString = false;
    bool escaped = false;
    bool opened = false;   // právě otevřená závorka: prázdné {} a [] nezalamovat
    auto newLine = [&] {
        result += u'\n';
        result += QString(qBound(0, depth, kMaxIndent) * 2, u' ');
    };

    for (qsizetype i = 0; i < json.size() && result.size() < maxLength; ++i) {
        const QChar c = json.at(i);
        if (inString) {
            result += c;
            inString = escaped || c != u'"';
            escaped = !escaped && c == u'\\';
            continue;
        }
        if (c.isSpace()) {
            continue;
        }
        const bool closing = c == u'}' || c == u']';
        if (closing) {
            --depth;
            if (!opened) {
                newLine();
            }
        } else if (opened) {
            newLine();
        }
        opened = false;
        result += c;
        if (c == u'{' || c == u'[') {
            ++depth;
            opened = true;
        } else if (c == u',') {
            newLine();
        } else if (c == u':') {
            result += u' ';
        } else if (c == u'"') {
            inString = true;
        }
    }
    return result;
}

namespace {

// <td colspan=60000> donutí Qt založit tolik sloupců. Prochází se celý text
// (ne jen rozpoznané značky), aby omezení nešlo obejít poškozeným zápisem.
QString limitCellSpans(const QString &html)
{
    constexpr int kMaxSpan = 50;
    constexpr int kMaxTotalSpan = 2000;
    static const QRegularExpression span(
        QStringLiteral("(?:col|row)span\\s*+=\\s*+(\"[^\"]*+\"|'[^']*+'|[^\\s>]*+)"),
        QRegularExpression::CaseInsensitiveOption);
    QString result;
    qsizetype copied = 0;
    int total = 0;
    for (auto it = span.globalMatch(html); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        QString value = match.captured(1);
        value.remove(u'"').remove(u'\'');
        bool ok = false;
        const int number = value.trimmed().toInt(&ok);
        if (ok && number >= 0 && number <= 1) {
            continue;
        }
        if (ok && number > 1 && number <= kMaxSpan && total + number <= kMaxTotalSpan) {
            total += number;
            continue;
        }
        result += QStringView(html).mid(copied, match.capturedStart() - copied);
        copied = match.capturedEnd();
    }
    result += QStringView(html).mid(copied);
    return result;
}

} // namespace

QString wrapLongLines(const QString &text, qsizetype maxLength)
{
    QString result;
    result.reserve(text.size() + text.size() / maxLength + 1);
    qsizetype start = 0;
    while (start < text.size()) {
        qsizetype end = text.indexOf(u'\n', start);
        end = end < 0 ? text.size() : end + 1;
        while (end - start > maxLength) {
            // Přednostně za mezerou, ať se nedělí slova.
            qsizetype cut = text.lastIndexOf(u' ', start + maxLength - 1) + 1;
            if (cut <= start + maxLength / 2) {
                cut = start + maxLength;
                if (text.at(cut - 1).isHighSurrogate()) {
                    --cut;
                }
            }
            result += QStringView(text).mid(start, cut - start);
            result += u'\n';
            start = cut;
        }
        result += QStringView(text).mid(start, end - start);
        start = end;
    }
    return result;
}

namespace {

// Qt založí pro tabulku mřížku řádky × sloupce, i když buňky chybí: pár kB
// značek tak umí zamrazit okno na desítky sekund.
constexpr qint64 kMaxGridCells = 20000;

qint64 tableGridCells(const QString &html, const QRegularExpression &tag)
{
    struct Table { qint64 rows = 1; qint64 columns = 0; qint64 widest = 0; };
    static const QRegularExpression span(
        QStringLiteral("colspan\\s*+=\\s*+[\"']?+(\\d{1,3})"), QRegularExpression::CaseInsensitiveOption);
    QList<Table> open;
    qint64 total = 0;
    for (auto it = tag.globalMatch(html); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        const bool closing = !match.capturedView(1).isEmpty();
        const QString name = match.captured(2).toLower();
        if (name == QLatin1String("table")) {
            if (!closing) {
                open.append(Table{});
            } else if (!open.isEmpty()) {
                const Table done = open.takeLast();
                total += done.rows * done.widest;
            }
        } else if (open.isEmpty() || closing) {
            continue;
        } else if (name == QLatin1String("tr")) {
            ++open.last().rows;
            open.last().columns = 0;
        } else if (name == QLatin1String("td") || name == QLatin1String("th")) {
            const auto spanned = span.match(match.captured(0));
            Table &table = open.last();
            table.columns += qMax(1, spanned.hasMatch() ? spanned.captured(1).toInt() : 1);
            table.widest = qMax(table.widest, table.columns);
        }
    }
    for (const Table &table : std::as_const(open)) {
        total += table.rows * table.widest;
    }
    return total;
}

} // namespace

bool hasHugeMarkdownTable(const QString &markdown)
{
    // Za řádkem s pomlčkami patří do tabulky všechny řádky až po prázdný,
    // i bez svislítek.
    static const QRegularExpression delimiter(QStringLiteral("\\A[\\s>]*+[\\s:|-]*-[\\s:|-]*\\z"));
    qint64 total = 0;
    qint64 columns = 0;   // 0 = mimo tabulku
    for (const QStringView line : QStringView(markdown).split(u'\n')) {
        if (line.trimmed().isEmpty()) {
            columns = 0;
        } else if (columns > 0) {
            total += columns;
        } else if (line.contains(u'|') && delimiter.matchView(line).hasMatch()) {
            columns = line.count(u'|') + 1;
            total += columns;
        }
        if (total > kMaxGridCells) {
            return true;
        }
    }
    return false;
}

QString limitTableNesting(const QString &html, int maxDepth)
{
    // Komentáře pryč a atributy v uvozovkách číst celé — falešné </table> v nich
    // by jinak počítadlo hloubky oklamalo.
    static const QRegularExpression comment(
        QStringLiteral("<!--.*?(?:-->|$)"), QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression tag(QStringLiteral(
        "<(/?)([a-zA-Z][a-zA-Z0-9]*+)(?:\"[^\"]*+\"|'[^']*+'|[^'\"<>]++)*+>"));
    QString input = html;
    input.remove(comment);
    input = limitCellSpans(input);
    if (tableGridCells(input, tag) > kMaxGridCells) {
        maxDepth = 0;   // všechny tabulky rozložit na prostý obsah
    }

    QString result;
    result.reserve(input.size());
    qsizetype copied = 0;
    int depth = 0;
    // Hluboké vnoření jiných prvků sazbu zdržuje také (desítky sekund). Značky
    // nad mezí se vypustí; <p> a <li> se nepočítají, zavírají se samy.
    // Počítá se každý prvek, který se musí zavřít (i neznámý — Qt ho vnoří také).
    static const QSet<QString> flat = {
        u"area"_s, u"base"_s, u"br"_s, u"col"_s, u"embed"_s, u"hr"_s, u"img"_s, u"input"_s,
        u"link"_s, u"meta"_s, u"source"_s, u"track"_s, u"wbr"_s, u"param"_s, u"p"_s, u"li"_s,
        u"tr"_s, u"td"_s, u"th"_s, u"thead"_s, u"tbody"_s, u"tfoot"_s, u"dt"_s, u"dd"_s,
        u"option"_s, u"optgroup"_s, u"colgroup"_s, u"caption"_s, u"table"_s, u"html"_s,
        u"head"_s, u"body"_s};
    constexpr int kMaxElementDepth = 40;
    int elements = 0;
    int dropped = 0;
    for (auto it = tag.globalMatch(input); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        const bool closing = !match.capturedView(1).isEmpty();
        const QString name = match.captured(2).toLower();
        const bool isTable = name == QLatin1String("table");
        if (isTable && !closing) {
            ++depth;
        }
        QString replacement;
        bool replace = false;
        if (depth > maxDepth) {
            if (isTable) {
                replacement = closing ? QStringLiteral("</div>") : QStringLiteral("<div>");
                replace = true;
            } else if (name == QLatin1String("tr") || name == QLatin1String("td")
                       || name == QLatin1String("th") || name == QLatin1String("tbody")
                       || name == QLatin1String("thead") || name == QLatin1String("tfoot")) {
                replacement = !closing && name == QLatin1String("tr") ? QStringLiteral("<br>")
                                                                      : QStringLiteral(" ");
                replace = true;
            }
        }
        if (isTable && closing && depth > 0) {
            --depth;
        }
        if (!flat.contains(name) && !match.capturedView(0).endsWith(u"/>")) {
            if (!closing && elements >= kMaxElementDepth) {
                ++dropped;
                replace = true;
            } else if (closing && dropped > 0) {
                --dropped;
                replace = true;
            } else {
                elements = closing ? qMax(0, elements - 1) : elements + 1;
            }
        }
        if (replace) {
            result += QStringView(input).mid(copied, match.capturedStart() - copied);
            result += replacement;
            copied = match.capturedEnd();
        }
    }
    result += QStringView(input).mid(copied);
    return result;
}

QString limitMarkdownHtml(const QString &markdown, int maxDepth)
{
    // Adresy v ostrých závorkách nejsou značky; bez závorek zůstanou odkazem.
    static const QRegularExpression autolink(QStringLiteral(
        "<((?:https?://|mailto:)[^\\s<>]++|[\\w.+-]++@[\\w.-]++)>"));
    QString text = markdown;
    text.replace(autolink, QStringLiteral("\\1"));
    if (limitTableNesting(text, maxDepth) == text) {
        return text;
    }

    // Za každé '<' v ukázkách kódu se vloží neviditelný znak: pro omezovač ani
    // pro sazbu to pak není značka — ani kdyby tu byl kód rozpoznán chybně.
    constexpr QChar kGuard(0x2060);
    const QString guarded = QStringLiteral("<") + kGuard;
    QString result;
    QString code;
    QString paragraph;
    auto appendCode = [&](QStringView part) {
        code += part;
        result += part.toString().replace(u'<', guarded);
    };
    auto flushParagraph = [&] {
        struct Run { qsizetype start; qsizetype length; };
        QList<Run> runs;
        for (qsizetype i = 0; i < paragraph.size(); ++i) {
            if (paragraph.at(i) == u'`') {
                const qsizetype start = i;
                while (i < paragraph.size() && paragraph.at(i) == u'`') {
                    ++i;
                }
                runs.append({start, i - start});
            }
        }
        qsizetype copied = 0;
        for (qsizetype r = 0; r < runs.size(); ++r) {
            qsizetype end = r + 1;
            while (end < runs.size() && runs.at(end).length != runs.at(r).length) {
                ++end;
            }
            if (end < runs.size()) {
                result += QStringView(paragraph).mid(copied, runs.at(r).start - copied);
                copied = runs.at(end).start;
                appendCode(QStringView(paragraph).mid(runs.at(r).start, copied - runs.at(r).start));
                r = end;
            }
        }
        result += QStringView(paragraph).mid(copied);
        paragraph.clear();
    };

    static const QRegularExpression fenceStart(
        QStringLiteral("\\A[ >]*+(?:(?:[-*+]|\\d{1,9}[.)])\\s++)?(```++|~~~++)"));
    QString fence;             // prázdné = mimo blok kódu
    bool afterBlank = true;    // odsazený kód začíná jen za prázdným řádkem
    for (qsizetype start = 0; start < text.size();) {
        qsizetype end = text.indexOf(u'\n', start);
        end = end < 0 ? text.size() : end + 1;
        const QStringView line = QStringView(text).mid(start, end - start);
        start = end;
        const QRegularExpressionMatch match = fenceStart.matchView(line);
        if (!fence.isEmpty()) {
            appendCode(line);
            if (match.hasMatch() && match.capturedView(1).startsWith(fence)
                && line.mid(match.capturedEnd()).trimmed().isEmpty()) {
                fence.clear();
            }
        } else if (match.hasMatch()
                   && !(match.capturedView(1).startsWith(u'`')
                        && line.mid(match.capturedEnd()).contains(u'`'))) {
            flushParagraph();
            fence = match.captured(1);
            appendCode(line);
        } else if (line.trimmed().isEmpty()) {
            flushParagraph();
            result += line;
            afterBlank = true;
            continue;
        } else if (afterBlank && (line.startsWith(QLatin1String("    ")) || line.startsWith(u'\t'))) {
            appendCode(line);
            continue;   // další odsazený řádek je pořád kód
        } else {
            paragraph += line;
        }
        afterBlank = false;
    }
    flushParagraph();

    // Neuzavřený komentář by jinak smazal zbytek dokumentu.
    const qsizetype open = result.lastIndexOf(QLatin1String("<!--"));
    if (open >= 0 && result.indexOf(QLatin1String("-->"), open) < 0) {
        result.insert(open + 1, kGuard);
    }
    result = limitTableNesting(result, maxDepth);
    // Kód s hrstkou značek nemůže sazbu zdržet ani po chybném rozpoznání — značka
    // se odstraní, aby se text dal z náhledu kopírovat beze změny.
    if (code.count(u'<') <= 40 && !code.contains(QLatin1String("<t"), Qt::CaseInsensitive)) {
        result.replace(guarded, QStringLiteral("<"));
    }
    return result;
}

QString stripScriptsAndStyles(const QString &html)
{
    QString result;
    qsizetype position = 0;
    while (position < html.size()) {
        qsizetype start = html.indexOf(u'<', position);
        QLatin1String end;
        while (start >= 0) {
            const QStringView tag = QStringView(html).mid(start, 7);
            if (tag.startsWith(QLatin1String("<script"), Qt::CaseInsensitive)) {
                end = QLatin1String("</script>");
                break;
            }
            if (tag.startsWith(QLatin1String("<style"), Qt::CaseInsensitive)) {
                end = QLatin1String("</style>");
                break;
            }
            start = html.indexOf(u'<', start + 1);
        }
        if (start < 0) {
            result += QStringView(html).mid(position);
            break;
        }
        result += QStringView(html).mid(position, start - position);
        const qsizetype close = html.indexOf(end, start, Qt::CaseInsensitive);
        if (close < 0) {
            break;   // neuzavřený blok — zbytek je skript/styl
        }
        position = close + end.size();
    }
    return result;
}

} // namespace pictureviewer::textdoc
