#include "core/MailMessage.hpp"

#include "core/TextDocument.hpp"

#include <QHash>
#include <QSet>
#include <QTimeZone>
#include <QtEndian>

// .msg je OLE Compound File ([MS-CFB]); vlastnosti zprávy jsou v proudech
// "__substg1.0_<id><typ>" ([MS-OXMSG]). Vstup je nedůvěryhodný — každý odkaz do
// souboru se ověřuje a řetězce sektorů mají pevnou mez.

namespace pictureviewer::mail {

namespace {

constexpr quint32 kEndOfChain = 0xFFFFFFFE;
constexpr quint32 kNoEntry = 0xFFFFFFFF;
constexpr int kMaxAttachments = 200;
constexpr int kMaxEntries = 20000;   // 200 příloh potřebuje zlomek

quint32 u32(const QByteArray &data, qsizetype offset)
{
    return offset >= 0 && offset + 4 <= data.size()
               ? qFromLittleEndian<quint32>(data.constData() + offset)
               : kNoEntry;
}

quint16 u16(const QByteArray &data, qsizetype offset)
{
    return offset >= 0 && offset + 2 <= data.size()
               ? qFromLittleEndian<quint16>(data.constData() + offset)
               : 0;
}

struct Entry {
    QString name;
    int type = 0;   // 1 složka, 2 proud, 5 kořen
    quint32 left = kNoEntry;
    quint32 right = kNoEntry;
    quint32 child = kNoEntry;
    quint32 start = kEndOfChain;
    quint32 size = 0;
};

class CompoundFile
{
public:
    explicit CompoundFile(const QByteArray &data)
        : m_data(data)
    {
    }

    bool open()
    {
        if (m_data.size() < 512
            || !m_data.startsWith(QByteArray("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8))) {
            return false;
        }
        const int shift = u16(m_data, 30);
        if (shift != 9 && shift != 12) {
            return false;
        }
        m_sectorSize = 1 << shift;

        // Umístění sektorů FAT: 109 položek v hlavičce, zbytek v řetězu DIFAT.
        QList<quint32> fatSectors;
        for (int i = 0; i < 109; ++i) {
            fatSectors.append(u32(m_data, 76 + i * 4));
        }
        quint32 difat = u32(m_data, 68);
        const qsizetype sectorCount = m_data.size() / m_sectorSize;
        for (qsizetype n = 0; difat < kEndOfChain && n < sectorCount; ++n) {
            const QByteArray block = sector(difat);
            for (int i = 0; i < m_sectorSize / 4 - 1; ++i) {
                fatSectors.append(u32(block, i * 4));
            }
            difat = u32(block, m_sectorSize - 4);
        }
        for (const quint32 id : std::as_const(fatSectors)) {
            if (id < kEndOfChain && m_fat.size() <= sectorCount) {
                appendTable(m_fat, sector(id));
            }
        }

        const QByteArray directory = chain(u32(m_data, 48));
        for (qsizetype offset = 0; offset + 128 <= directory.size() && m_entries.size() < kMaxEntries;
             offset += 128) {
            Entry entry;
            const int length = qMin<int>(u16(directory, offset + 64), 64);
            for (int i = 0; i + 2 < length; i += 2) {
                entry.name += QChar(u16(directory, offset + i));
            }
            entry.type = static_cast<unsigned char>(directory.at(offset + 66));
            entry.left = u32(directory, offset + 68);
            entry.right = u32(directory, offset + 72);
            entry.child = u32(directory, offset + 76);
            entry.start = u32(directory, offset + 116);
            entry.size = u32(directory, offset + 120);
            m_entries.append(entry);
        }
        if (m_entries.isEmpty() || m_entries.first().type != 5) {
            return false;
        }
        m_miniStream = chain(m_entries.first().start);
        appendTable(m_miniFat, chain(u32(m_data, 60)));
        return true;
    }

    const Entry &entry(int index) const { return m_entries.at(index); }

    // Položky uvnitř složky (v souboru uložené jako strom).
    QList<int> children(int index) const
    {
        QList<int> result;
        QList<quint32> stack{m_entries.at(index).child};
        QSet<quint32> seen;
        while (!stack.isEmpty()) {
            const quint32 id = stack.takeLast();
            if (id >= static_cast<quint32>(m_entries.size()) || seen.contains(id)) {
                continue;
            }
            seen.insert(id);
            result.append(static_cast<int>(id));
            stack.append(m_entries.at(id).left);
            stack.append(m_entries.at(id).right);
        }
        return result;
    }

    int find(int folder, const QString &name) const
    {
        // Rejstřík na složku: procházet strom při každém hledání je kvadratické.
        auto names = m_names.constFind(folder);
        if (names == m_names.constEnd()) {
            QHash<QString, int> index;
            for (const int id : children(folder)) {
                index.insert(m_entries.at(id).name.toCaseFolded(), id);
            }
            names = m_names.insert(folder, index);
        }
        return names->value(name.toCaseFolded(), -1);
    }

    // maxBytes: horní mez bez ohledu na to, co o sobě soubor tvrdí.
    QByteArray read(int index, qsizetype maxBytes) const
    {
        if (index < 0) {
            return {};
        }
        const Entry &e = m_entries.at(index);
        const qsizetype size = qMin(qMin<qsizetype>(e.size, m_data.size()), maxBytes);
        if (e.size >= u32(m_data, 56)) {
            return chain(e.start, size).left(size);
        }
        QByteArray result;
        quint32 id = e.start;
        while (id < static_cast<quint32>(m_miniFat.size()) && result.size() < size) {
            const QByteArray block = m_miniStream.mid(qsizetype(id) * 64, 64);
            if (block.isEmpty()) {
                break;   // za koncem: cyklus by jinak výsledek nikdy nezvětšil
            }
            result += block;
            id = m_miniFat.at(id);
        }
        return result.left(size);
    }

private:
    QByteArray sector(quint32 id) const
    {
        const qsizetype offset = (qsizetype(id) + 1) * m_sectorSize;
        return offset < m_data.size() ? m_data.mid(offset, m_sectorSize) : QByteArray();
    }

    QByteArray chain(quint32 id, qsizetype maxBytes = -1) const
    {
        if (maxBytes < 0) {
            maxBytes = m_data.size();
        }
        QByteArray result;
        // Délka omezená velikostí souboru a každý krok musí něco přidat —
        // cyklický řetěz tím skončí.
        while (id < static_cast<quint32>(m_fat.size()) && result.size() < maxBytes) {
            const QByteArray block = sector(id);
            if (block.isEmpty()) {
                break;
            }
            result += block;
            id = m_fat.at(id);
        }
        return result;
    }

    static void appendTable(QList<quint32> &table, const QByteArray &block)
    {
        for (qsizetype i = 0; i + 4 <= block.size(); i += 4) {
            table.append(u32(block, i));
        }
    }

    const QByteArray &m_data;
    int m_sectorSize = 512;
    QList<quint32> m_fat;
    QList<quint32> m_miniFat;
    QList<Entry> m_entries;
    QByteArray m_miniStream;
    mutable QHash<int, QHash<QString, int>> m_names;
};

// Meze čtených vlastností: soubor smí o velikostech tvrdit cokoli a stejná data
// může použít stokrát (jinak z pár MB vzniknou gigabajty).
constexpr qsizetype kMaxHeaderBytes = 64 * 1024;
constexpr qsizetype kMaxNameBytes = 1024;
constexpr qsizetype kMaxBodyBytes = 2 * 1024 * 1024;

QByteArray codePageName(quint32 codePage)
{
    switch (codePage) {
    case 65001: return "utf-8";
    case 28592: return "iso-8859-2";
    case 28591:
    case 1252:  return "windows-1252";
    case 1250:  return "windows-1250";
    default:    return {};
    }
}

// Hodnota pevné vlastnosti z "__properties_version1.0" (nejvyšší úroveň:
// 32 bajtů hlavičky, pak záznamy po 16 bajtech).
std::optional<quint64> fixedProperty(const QByteArray &properties, quint32 tag)
{
    for (qsizetype offset = 32; offset + 16 <= properties.size(); offset += 16) {
        if (u32(properties, offset) == tag) {
            return qFromLittleEndian<quint64>(properties.constData() + offset + 8);
        }
    }
    return std::nullopt;
}

QString stringProperty(const CompoundFile &file, int folder, const char *id,
                       const QByteArray &charset, qsizetype maxBytes = kMaxHeaderBytes)
{
    const QString prefix = QStringLiteral("__substg1.0_") + QLatin1String(id);
    const int unicode = file.find(folder, prefix + QStringLiteral("001F"));
    if (unicode >= 0) {
        const QByteArray data = file.read(unicode, maxBytes);
        QString text;
        for (qsizetype i = 0; i + 1 < data.size(); i += 2) {
            text += QChar(u16(data, i));
        }
        while (text.endsWith(QChar(u'\0'))) {
            text.chop(1);
        }
        return text;
    }
    QByteArray data = file.read(file.find(folder, prefix + QStringLiteral("001E")), maxBytes);
    while (data.endsWith('\0')) {
        data.chop(1);
    }
    return textdoc::decodeCharset(data, charset);
}

} // namespace

std::optional<MailMessage> parseMsg(const QByteArray &data)
{
    CompoundFile file(data);
    if (!file.open()) {
        return std::nullopt;
    }
    constexpr int root = 0;
    const int propertiesEntry = file.find(root, QStringLiteral("__properties_version1.0"));
    if (propertiesEntry < 0) {
        return std::nullopt;   // jiný OLE soubor (např. starý .doc)
    }
    const QByteArray properties = file.read(propertiesEntry, kMaxHeaderBytes);

    auto codePage = [&](quint32 tag) {
        return codePageName(static_cast<quint32>(fixedProperty(properties, tag).value_or(0)));
    };
    const QByteArray ansi = codePage(0x3FFD0003);       // PR_MESSAGE_CODEPAGE
    const QByteArray internet = codePage(0x3FDE0003);   // PR_INTERNET_CPID
    auto text = [&](const char *id) { return stringProperty(file, root, id, ansi); };

    MailMessage message;
    message.subject = text("0037");
    message.from = text("0C1A");
    QString address = text("5D01");
    if (address.isEmpty()) {
        address = text("0C1F");
    }
    // Interní adresy Exchange ("/O=…") čtenáři nic neřeknou.
    if (address.contains(u'@') && address != message.from) {
        message.from += QStringLiteral(" <%1>").arg(address);
    }
    message.to = text("0E04");
    message.cc = text("0E03");

    auto time = fixedProperty(properties, 0x00390040);   // odesláno
    if (!time) {
        time = fixedProperty(properties, 0x0E060040);    // doručeno
    }
    if (time) {
        // FILETIME: stovky nanosekund od 1. 1. 1601.
        const qint64 ms = static_cast<qint64>(*time / 10000) - 11644473600000LL;
        message.date = QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC)
                           .toLocalTime().toString(QStringLiteral("d. M. yyyy H:mm"));
    }

    message.plainBody = stringProperty(file, root, "1000", ansi, kMaxBodyBytes);
    const int html = file.find(root, QStringLiteral("__substg1.0_10130102"));
    message.htmlBody = html >= 0
                           ? textdoc::decodeCharset(file.read(html, kMaxBodyBytes), internet)
                           : stringProperty(file, root, "1013", ansi, kMaxBodyBytes);
    message.rtfOnly = message.plainBody.isEmpty() && message.htmlBody.isEmpty()
                      && file.find(root, QStringLiteral("__substg1.0_10090102")) >= 0;

    for (const int id : file.children(root)) {
        if (file.entry(id).type != 1
            || !file.entry(id).name.startsWith(QLatin1String("__attach_version1.0_"))
            || message.attachments.size() >= kMaxAttachments) {
            continue;
        }
        Attachment attachment;
        for (const char *property : {"3707", "3704", "3001"}) {
            attachment.name = stringProperty(file, id, property, ansi, kMaxNameBytes);
            if (!attachment.name.isEmpty()) {
                break;
            }
        }
        const int content = file.find(id, QStringLiteral("__substg1.0_37010102"));
        attachment.size = content >= 0 ? file.entry(content).size : 0;
        message.attachments.append(attachment);
    }
    return message;
}

} // namespace pictureviewer::mail
