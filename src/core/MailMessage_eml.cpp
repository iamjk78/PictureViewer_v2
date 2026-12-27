#include "core/MailMessage.hpp"

#include "core/TextDocument.hpp"

#include <QHash>
#include <QRegularExpression>

#include <cctype>

namespace pictureviewer::mail {

namespace {

// Meze proti úmyslně zacykleným / nafouknutým zprávám.
constexpr int kMaxDepth = 10;
constexpr int kMaxParts = 200;

struct Part {
    QHash<QByteArray, QByteArray> headers;   // klíče malými písmeny
    QByteArray body;
};

Part splitPart(const QByteArray &data)
{
    Part part;
    qsizetype position = 0;
    QByteArray name;
    while (position < data.size()) {
        qsizetype end = data.indexOf('\n', position);
        if (end < 0) {
            end = data.size();
        }
        const QByteArray line = data.mid(position, end - position);
        position = end + 1;
        if (line.isEmpty()) {
            break;
        }
        if ((line.startsWith(' ') || line.startsWith('\t')) && !name.isEmpty()) {
            part.headers[name] += ' ' + line.trimmed();
            continue;
        }
        const qsizetype colon = line.indexOf(':');
        if (colon <= 0) {
            name.clear();
            continue;
        }
        name = line.left(colon).trimmed().toLower();
        if (part.headers.contains(name)) {
            name.clear();   // platí první výskyt (Received apod. nás nezajímají)
            continue;
        }
        part.headers.insert(name, line.mid(colon + 1).trimmed());
    }
    part.body = data.mid(position);
    return part;
}

QByteArray decodeQuotedPrintable(const QByteArray &data, bool header)
{
    QByteArray result;
    result.reserve(data.size());
    for (qsizetype i = 0; i < data.size(); ++i) {
        const char c = data.at(i);
        if (header && c == '_') {
            result += ' ';
        } else if (c != '=') {
            result += c;
        } else if (i + 1 < data.size() && data.at(i + 1) == '\n') {
            ++i;   // měkké zalomení
        } else {
            const QByteArray hex = data.mid(i + 1, 2);
            // fromHex() neplatné znaky přeskakuje, proto kontrola každého zvlášť.
            if (hex.size() == 2 && std::isxdigit(static_cast<unsigned char>(hex.at(0)))
                && std::isxdigit(static_cast<unsigned char>(hex.at(1)))) {
                result += QByteArray::fromHex(hex);
                i += 2;
            } else {
                result += c;
            }
        }
    }
    return result;
}

// RFC 2047: =?charset?B|Q?text?=
QString decodeHeader(const QByteArray &value)
{
    static const QRegularExpression word(
        QStringLiteral("=\\?([^?\\s]+)\\?([bBqQ])\\?([^?]*)\\?="));
    // Latin-1 = bajty 1:1, takže pozice výrazu odpovídají původním datům.
    const QString raw = QString::fromLatin1(value);

    QString result;
    QByteArray pending;      // sousední slova téže sady se dekódují dohromady —
    QByteArray pendingSet;   // vícebajtový znak může být rozdělený mezi nimi
    auto flush = [&] {
        if (!pending.isEmpty()) {
            result += textdoc::decodeCharset(pending, pendingSet);
            pending.clear();
        }
    };
    qsizetype position = 0;
    auto matches = word.globalMatch(raw);
    while (matches.hasNext()) {
        const auto match = matches.next();
        const QByteArray between = value.mid(position, match.capturedStart() - position);
        const QByteArray charset = match.captured(1).section(u'*', 0, 0).toLatin1().toLower();
        if (!between.trimmed().isEmpty() || position == 0) {
            flush();
            result += textdoc::decodeText(between);
        } else if (charset != pendingSet) {
            flush();
        }
        pendingSet = charset;
        const QByteArray text = match.captured(3).toLatin1();
        pending += match.captured(2).compare(QLatin1String("b"), Qt::CaseInsensitive) == 0
                       ? QByteArray::fromBase64(text)
                       : decodeQuotedPrintable(text, true);
        position = match.capturedEnd();
    }
    flush();
    result += textdoc::decodeText(value.mid(position));
    return result;
}

// Parametr hlavičky (boundary, charset, filename…) včetně zápisu RFC 2231.
QString parameter(const QByteArray &header, const QByteArray &name)
{
    static const QRegularExpression pattern(
        QStringLiteral(";\\s*([\\w-]+)(\\*\\d+)?(\\*)?\\s*=\\s*(\"(?:\\\\.|[^\"\\\\])*+\"|[^;]*)"));
    QByteArray plain;
    QByteArray extended;
    bool isExtended = false;
    auto matches = pattern.globalMatch(QString::fromLatin1(header));
    while (matches.hasNext()) {
        const auto match = matches.next();
        if (match.captured(1).toLatin1().toLower() != name) {
            continue;
        }
        QByteArray value = match.captured(4).toLatin1().trimmed();
        if (value.size() >= 2 && value.startsWith('"') && value.endsWith('"')) {
            value = value.mid(1, value.size() - 2);
        }
        if (match.captured(2).isEmpty() && match.captured(3).isEmpty()) {
            plain = value;
        } else {
            extended += value;
            isExtended = isExtended || !match.captured(3).isEmpty();
        }
    }
    if (extended.isEmpty()) {
        return decodeHeader(plain);
    }
    if (!isExtended) {
        return textdoc::decodeText(extended);
    }
    const qsizetype first = extended.indexOf('\'');
    const qsizetype second = first < 0 ? -1 : extended.indexOf('\'', first + 1);
    if (second < 0) {
        return textdoc::decodeText(QByteArray::fromPercentEncoding(extended));
    }
    return textdoc::decodeCharset(QByteArray::fromPercentEncoding(extended.mid(second + 1)),
                                  extended.left(first).toLower());
}

struct Body {
    QString plain;
    QString html;

    bool isEmpty() const { return plain.isEmpty() && html.isEmpty(); }
    QString toHtml() const
    {
        return !html.isEmpty() || plain.isEmpty()
                   ? html
                   : QStringLiteral("<div style=\"white-space:pre-wrap\">%1</div>")
                         .arg(textdoc::wrapLongLines(plain).toHtmlEscaped());
    }
};

// Text pokračující za přílohou se připojí; z verzí téhož textu platí první.
void addBody(Body &body, const Body &next, bool alternative)
{
    if (alternative) {
        if (body.plain.isEmpty()) {
            body.plain = next.plain;
        }
        if (body.html.isEmpty()) {
            body.html = next.html;
        }
        return;
    }
    if (body.isEmpty()) {
        body = next;
    } else if (!next.isEmpty()) {
        if (!body.html.isEmpty() || !next.html.isEmpty()) {
            body.html = body.toHtml() + next.toHtml();
        }
        if (!next.plain.isEmpty()) {
            body.plain += (body.plain.isEmpty() ? QString() : QStringLiteral("\n")) + next.plain;
        }
    }
}

// hasBody: text zprávy už je známý, pojmenovaná textová část je tedy příloha.
Body readPart(const Part &part, MailMessage &message, int depth, int &parts, bool hasBody)
{
    if (depth > kMaxDepth || ++parts > kMaxParts) {
        return {};
    }
    const QByteArray contentType = part.headers.value("content-type", "text/plain");
    const QByteArray type = contentType.split(';').first().trimmed().toLower();

    if (type.startsWith("multipart/")) {
        const QByteArray delimiter = "--" + parameter(contentType, "boundary").toLatin1();
        if (delimiter.size() <= 2) {
            return {};
        }
        const bool alternative = type == "multipart/alternative";
        Body body;
        qsizetype position = part.body.indexOf(delimiter);
        while (position >= 0 && parts <= kMaxParts) {
            qsizetype start = part.body.indexOf('\n', position + delimiter.size());
            if (part.body.mid(position + delimiter.size(), 2) == "--" || start < 0) {
                break;
            }
            ++start;
            const qsizetype next = part.body.indexOf('\n' + delimiter, start - 1);
            const qsizetype end = next < 0 ? part.body.size() : qMax(start, next);
            addBody(body,
                    readPart(splitPart(part.body.mid(start, end - start)), message, depth + 1, parts,
                             hasBody || (!alternative && !body.isEmpty())),
                    alternative);
            position = next < 0 ? -1 : next + 1;
        }
        return body;
    }

    const QByteArray encoding = part.headers.value("content-transfer-encoding").toLower();
    const QByteArray content = encoding == "base64" ? QByteArray::fromBase64(part.body)
                               : encoding == "quoted-printable"
                                   ? decodeQuotedPrintable(part.body, false)
                                   : part.body;

    const QByteArray disposition = part.headers.value("content-disposition");
    QString name = parameter(disposition, "filename");
    if (name.isEmpty()) {
        name = parameter(contentType, "name");
    }
    const bool isText = type == "text/plain" || type == "text/html";
    if (disposition.toLower().startsWith("attachment") || !isText || (hasBody && !name.isEmpty())) {
        if (name.isEmpty() && type == "message/rfc822") {
            name = decodeHeader(splitPart(content).headers.value("subject")) + QStringLiteral(".eml");
        }
        if (!name.isEmpty()) {
            message.attachments.append({name, content.size()});
        }
        return {};
    }

    const QByteArray charset = parameter(contentType, "charset").toLatin1().toLower();
    if (type == "text/html") {
        return {{}, charset.isEmpty() ? textdoc::decodeHtml(content)
                                      : textdoc::decodeCharset(content, charset)};
    }
    return {textdoc::decodeCharset(content, charset), {}};
}

} // namespace

std::optional<MailMessage> parseEml(const QByteArray &data)
{
    QByteArray normalized = data;
    normalized.replace("\r\n", "\n");
    const Part root = splitPart(normalized);
    // Bez jediné obvyklé hlavičky to není e-mail.
    if (!root.headers.contains("from") && !root.headers.contains("subject")
        && !root.headers.contains("date") && !root.headers.contains("mime-version")) {
        return std::nullopt;
    }

    MailMessage message;
    message.subject = decodeHeader(root.headers.value("subject"));
    message.from = decodeHeader(root.headers.value("from"));
    message.to = decodeHeader(root.headers.value("to"));
    message.cc = decodeHeader(root.headers.value("cc"));
    message.date = decodeHeader(root.headers.value("date"));
    int parts = 0;
    const Body body = readPart(root, message, 0, parts, false);
    message.plainBody = body.plain;
    message.htmlBody = body.html;
    return message;
}

} // namespace pictureviewer::mail
