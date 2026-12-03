#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QPair>
#include <QFileInfo>
#include <QImage>
#include <QFile>
#include <QImageWriter>
#include <QSaveFile>
#include <QString>

#include <optional>
#ifdef Q_OS_MACOS
#include <sys/attr.h>
#include <sys/xattr.h>
#include <unistd.h>
#endif

namespace pictureviewer {

// Formát, ve kterém se dá obrázek zapsat pod daný název (podle přípony), nebo
// prázdné pole, pokud ho Qt zapsat neumí (HEIC, GIF, …). Uložení pod názvem
// s příponou X musí vyrobit skutečný soubor formátu X — dřív se do .png nebo
// .webp zapisovala JPEG data.
inline QByteArray writableFormatForPath(const QString &path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg") || suffix == QLatin1String("jpe")) {
        return "jpeg";
    }
    const QByteArray format = suffix.toLatin1();
    return !format.isEmpty() && QImageWriter::supportedImageFormats().contains(format) ? format : QByteArray();
}

// Zapíše obrázek přes dočasný soubor a přejmenování, takže se na disku nikdy
// neobjeví rozepsaný (useknutý) soubor — při pádu, ukončení aplikace nebo
// plném disku zůstane původní obsah. Dva souběžní zapisovatelé téhož souboru
// si nepřekážejí (každý má vlastní dočasný soubor, vyhrává poslední rename).
// Vlastnosti, o které by výměna souboru přišla: datum vytvoření a na macOS
// rozšířené atributy (štítky a komentáře Finderu).
class FileExtras
{
public:
    explicit FileExtras(const QString &path)
        : m_created(QFileInfo(path).birthTime())
    {
#ifdef Q_OS_MACOS
        const QByteArray name = QFile::encodeName(path);
        QByteArray names(qMax<ssize_t>(0, listxattr(name.constData(), nullptr, 0, 0)), Qt::Uninitialized);
        names.resize(qMax<ssize_t>(0, listxattr(name.constData(), names.data(), names.size(), 0)));
        for (const QByteArray &attribute : names.split('\0')) {
            if (attribute.isEmpty()) {
                continue;
            }
            const ssize_t size = getxattr(name.constData(), attribute.constData(), nullptr, 0, 0, 0);
            if (size >= 0) {
                QByteArray value(size, Qt::Uninitialized);
                getxattr(name.constData(), attribute.constData(), value.data(), size, 0, 0);
                m_attributes.append({attribute, value});
            }
        }
#endif
    }

    void applyTo(const QString &path) const
    {
#ifdef Q_OS_MACOS
        const QByteArray name = QFile::encodeName(path);
        for (const auto &[attribute, value] : m_attributes) {
            setxattr(name.constData(), attribute.constData(), value.constData(), value.size(), 0, 0);
        }
        if (m_created.isValid()) {
            attrlist request = {};
            request.bitmapcount = ATTR_BIT_MAP_COUNT;
            request.commonattr = ATTR_CMN_CRTIME;
            timespec created = {static_cast<time_t>(m_created.toSecsSinceEpoch()), 0};
            setattrlist(name.constData(), &request, &created, sizeof(created), 0);
        }
#elif defined(Q_OS_WIN)
        QFile file(path);
        if (m_created.isValid() && file.open(QIODevice::ReadWrite)) {
            file.setFileTime(m_created, QFileDevice::FileBirthTime);
        }
#else
        Q_UNUSED(path)
#endif
    }

private:
    QDateTime m_created;
#ifdef Q_OS_MACOS
    QList<QPair<QByteArray, QByteArray>> m_attributes;
#endif
};

inline bool saveImageAtomically(const QImage &image, const QString &path,
                                const char *format, int quality = -1)
{
    const bool existed = QFile::exists(path);
    const std::optional<FileExtras> extras = existed ? std::optional<FileExtras>(path) : std::nullopt;
    QSaveFile file(path);
    // Sdílení, kde se dočasný soubor nedá vytvořit: přímý zápis jen u NOVÉHO
    // souboru — existující by při chybě zůstal zničený.
    file.setDirectWriteFallback(!existed);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    if (!image.save(&file, format, quality)) {
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        return false;
    }
    if (extras) {
        extras->applyTo(path);
    }
    return true;
}

} // namespace pictureviewer
