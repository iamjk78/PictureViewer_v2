#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QString>

#include <optional>

namespace pictureviewer::mail {

struct Attachment {
    QString name;
    qint64 size = 0;
};

// Obsah uložené e-mailové zprávy v rozsahu potřebném pro náhled.
struct MailMessage {
    QString subject;
    QString from;
    QString to;
    QString cc;
    QString date;
    QString plainBody;
    QString htmlBody;              // má přednost před plainBody
    QList<Attachment> attachments;
    bool rtfOnly = false;          // .msg s textem jen v komprimovaném RTF
};

// Zprávy ve formátu MIME (.eml).
std::optional<MailMessage> parseEml(const QByteArray &data);
// Zprávy Outlooku (.msg) — OLE Compound File s vlastnostmi MAPI.
std::optional<MailMessage> parseMsg(const QByteArray &data);

} // namespace pictureviewer::mail
