#include "workers/ThumbnailWorker.hpp"

#include "core/DiagLog.hpp"
#include "core/ExifThumbnail.hpp"
#include "core/ImageSaveFormat.hpp"
#include "core/ImageFormats.hpp"
#include "core/CloudFile.hpp"
#include "core/MailMessage.hpp"
#include "core/SystemThumbnail.hpp"
#include "core/TextDocument.hpp"

#include "core/SafeImage.hpp"
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QTextDocument>
#include <QPdfDocument>
#include <QThread>

namespace pictureviewer {

ThumbnailWorker::ThumbnailWorker(QStringList paths, bool diskCacheEnabled, QString diskCacheDir,
                                 QSharedPointer<WorkerControl> control)
    : m_paths(std::move(paths))
    , m_control(std::move(control))
    , m_diskCacheEnabled(diskCacheEnabled)
    , m_diskCacheDir(std::move(diskCacheDir))
{
    // autoDelete zůstává true: pool worker smaže sám po doběhnutí run().
}

void ThumbnailWorker::setCacheOnly(QSharedPointer<ThumbnailClaims> claims, int throttleMs)
{
    m_cacheOnly = true;
    m_claims = std::move(claims);
    m_throttleMs = throttleMs;
}

void ThumbnailWorker::sleepInterruptible(int ms) const
{
    for (int slept = 0; slept < ms && !m_control->cancelled.load(); slept += 25) {
        QThread::msleep(static_cast<unsigned long>(qMin(25, ms - slept)));
    }
}

void ThumbnailWorker::run()
{
    QElapsedTimer warmTimer;
    warmTimer.start();
    int warmProcessed = 0;
    int warmGenerated = 0;
    if (m_cacheOnly) {
        diag::log(QStringLiteral("zahřátí cache: START, %1 souborů, škrcení %2 ms")
                      .arg(m_paths.size()).arg(m_throttleMs));
    }
    for (int batchStart = 0; batchStart < m_paths.size(); batchStart += BatchSize) {
        if (m_control->cancelled.load()) {
            if (m_cacheOnly) {
                diag::log(QStringLiteral("zahřátí cache: PŘERUŠENO po %1 souborech (vygenerováno %2)")
                              .arg(warmProcessed).arg(warmGenerated));
            }
            finish();
            return;
        }

        const int batchEnd = std::min(batchStart + BatchSize, static_cast<int>(m_paths.size()));
        for (int index = batchStart; index < batchEnd; ++index) {
            // Pozastavený worker čeká (uživatel právě listuje / posouvá).
            while (m_control->paused.load() && !m_control->cancelled.load()) {
                QThread::msleep(100);
            }
            if (m_control->cancelled.load()) {
                finish();
                return;
            }

            const QString &path = m_paths.at(index);

            if (m_cacheOnly) {
                // Popředí už tuhle miniaturu má (nebo ji právě dělá).
                if (m_claims && m_claims->contains(path)) {
                    m_control->processed.fetch_add(1);
                    continue;
                }
                bool generated = false;
                try {
                    generated = warmOne(path);
                } catch (...) {
                    diag::log(QStringLiteral("zahřátí cache: VÝJIMKA při generování %1").arg(QFileInfo(path).fileName()));
                    generated = false;
                }
                ++warmProcessed;
                m_control->processed.fetch_add(1);
                if (generated) {
                    ++warmGenerated;
                    sleepInterruptible(m_throttleMs);
                }
                if (warmProcessed % 100 == 0) {
                    diag::log(QStringLiteral("zahřátí cache: %1/%2 zpracováno, vygenerováno %3, %4 s")
                                  .arg(warmProcessed).arg(m_paths.size()).arg(warmGenerated)
                                  .arg(warmTimer.elapsed() / 1000));
                }
                continue;
            }

            // Jeden vadný soubor (např. std::bad_alloc u obřího rastru) nesmí
            // shodit celé vlákno z fondu — výjimka z QRunnable::run() nemá kdo
            // zachytit a skončila by v std::terminate. Miniatura se přeskočí.
            std::optional<QImage> thumbnail;
            try {
                thumbnail = loadThumbnail(path);
            } catch (...) {
                diag::log(QStringLiteral("miniatura: VÝJIMKA při generování %1").arg(QFileInfo(path).fileName()));
                thumbnail = QImage();
            }
            if (!thumbnail) {
                m_onPostponed(path);
            } else if (m_onThumbnail) {
                m_onThumbnail(path, *thumbnail);
            }
        }

        QThread::yieldCurrentThread();
    }

    if (m_cacheOnly) {
        diag::log(QStringLiteral("zahřátí cache: HOTOVO, %1 souborů, vygenerováno %2, %3 s")
                      .arg(warmProcessed).arg(warmGenerated).arg(warmTimer.elapsed() / 1000));
    }
    finish();
}

namespace {

QImage cloudThumbnail(const QString &suffix)
{
    QImage page(ThumbnailWorker::ThumbnailSize * 3 / 4, ThumbnailWorker::ThumbnailSize,
                QImage::Format_RGB32);
    page.fill(QColor(0xe8, 0xe8, 0xe8));
    QPainter painter(&page);
    painter.setRenderHint(QPainter::Antialiasing);

    QPainterPath cloud;
    cloud.setFillRule(Qt::WindingFill);
    const qreal w = page.width();
    const qreal h = page.height();
    cloud.addEllipse(QPointF(w * 0.36, h * 0.43), w * 0.16, w * 0.16);
    cloud.addEllipse(QPointF(w * 0.55, h * 0.38), w * 0.21, w * 0.21);
    cloud.addEllipse(QPointF(w * 0.70, h * 0.45), w * 0.14, w * 0.14);
    cloud.addRoundedRect(QRectF(w * 0.20, h * 0.42, w * 0.64, w * 0.19), w * 0.09, w * 0.09);
    painter.fillPath(cloud.simplified(), QColor(0x6b, 0x8c, 0xb8));

    QFont font = painter.font();
    font.setPixelSize(page.height() / 9);
    font.setBold(true);
    painter.setFont(font);
    painter.setPen(QColor(0x30, 0x30, 0x30));
    painter.drawText(QRect(0, page.height() * 2 / 3, page.width(), page.height() / 5),
                     Qt::AlignCenter, suffix.toUpper());
    return page;
}

} // namespace

// Cesta cache souboru: <dir>/ab/<sha1>.thumb
// Klíč obsahuje mtime a velikost — změna souboru = jiný klíč, stará položka
// přirozeně přestane dostávat hity. Dvě úrovně adresářů kvůli velkým složkám.
QString ThumbnailWorker::cacheFilePath(const QString &path) const
{
    // Otisk souboru z výpisu složky; bez něj stat() (přes síť desetiny sekundy).
    QElapsedTimer timer;
    timer.start();
    const FileStamp stamp = FileStampIndex::resolve(m_stamps, path);
    diag::thumb().keyNs += timer.nsecsElapsed();
    const QString keySource = path + QLatin1Char('|')
        + QString::number(stamp.mtimeSecs) + QLatin1Char('|')
        + QString::number(stamp.size) + QLatin1Char('|')
        + QString::number(ThumbnailSize);
    const QString hash = QString::fromLatin1(
        QCryptographicHash::hash(keySource.toUtf8(), QCryptographicHash::Sha1).toHex());
    return m_diskCacheDir + QLatin1Char('/') + hash.left(2) + QLatin1Char('/')
         + hash + QStringLiteral(".thumb");
}

std::optional<QImage> ThumbnailWorker::loadThumbnail(const QString &path) const
{
    QString cacheFile;
    if (m_diskCacheEnabled && !m_diskCacheDir.isEmpty()) {
        cacheFile = cacheFilePath(path);
        QElapsedTimer readTimer;
        readTimer.start();
        const QImage cached(cacheFile);   // formát se pozná z obsahu souboru
        diag::thumb().cacheReadNs += readTimer.nsecsElapsed();
        if (!cached.isNull()) {
            ++diag::thumb().hit;
            return cached;
        }
    }

    // Nestažený soubor: jen značka cloudu, do cache se neukládá.
    if (isCloudOnly(path)) {
        return cloudThumbnail(QFileInfo(path).suffix());
    }

    QElapsedTimer generateTimer;
    generateTimer.start();
    const std::optional<QImage> generated = generateThumbnail(path);
    diag::thumb().generateNs += generateTimer.nsecsElapsed();
    if (!generated) {
        return std::nullopt;
    }
    const QImage &thumbnail = *generated;
    if (thumbnail.isNull()) {
        ++diag::thumb().failed;
    } else {
        ++diag::thumb().generated;
    }

    if (!cacheFile.isEmpty() && !thumbnail.isNull()) {
        QDir().mkpath(QFileInfo(cacheFile).absolutePath());
        // JPEG pro fotky (10–20 kB), PNG jen při průhlednosti
        saveImageAtomically(thumbnail, cacheFile, thumbnail.hasAlphaChannel() ? "PNG" : "JPG", 90);
    }

    return thumbnail;
}

bool ThumbnailWorker::warmOne(const QString &path) const
{
    if (!m_diskCacheEnabled || m_diskCacheDir.isEmpty()) {
        return false;   // nemá se kam ukládat — zahřívání by nemělo smysl
    }
    const QString cacheFile = cacheFilePath(path);
    if (QFile::exists(cacheFile) || isCloudOnly(path)) {
        return false;
    }
    QElapsedTimer generateTimer;
    generateTimer.start();
    const QImage thumbnail = generateThumbnail(path).value_or(QImage());
    diag::thumb().generateNs += generateTimer.nsecsElapsed();
    if (thumbnail.isNull()) {
        ++diag::thumb().failed;
        return false;
    }
    ++diag::thumb().generated;
    QDir().mkpath(QFileInfo(cacheFile).absolutePath());
    saveImageAtomically(thumbnail, cacheFile, thumbnail.hasAlphaChannel() ? "PNG" : "JPG", 90);
    return true;
}

namespace {

// Převod cizího HTML na text nesmí nic načíst: <link rel=stylesheet> by jinak
// otevřel libovolný soubor, na Windows i na cizím serveru (únik přihlášení).
class OfflineDocument : public QTextDocument
{
protected:
    QVariant loadResource(int, const QUrl &) override { return QByteArray(""); }
};

// Miniatura textového dokumentu: začátek obsahu na bílé "stránce" a přípona.
QImage textThumbnail(const QString &path, const QString &suffix)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const bool isMail = isMailFile(suffix);
    // Miniatura nestojí za čtení velké zprávy: z EML stačí začátek, MSG se musí
    // číst celé, takže větší dostane jen ikonu.
    const bool isMsg = suffix.compare(QLatin1String(".msg"), Qt::CaseInsensitive) == 0;
    if (isMsg && file.size() > 2 * 1024 * 1024) {
        return {};
    }
    const bool isHtml = suffix.startsWith(QLatin1String(".htm"), Qt::CaseInsensitive);
    const QByteArray data = isMsg ? file.readAll()
                                  : file.read(isMail ? 64 * 1024 : isHtml ? 512 * 1024 : 4096);
    QString text;
    if (isMail) {
        const auto message = isMsg ? mail::parseMsg(data) : mail::parseEml(data);
        if (!message) {
            return {};
        }
        text = message->subject + QStringLiteral("\n\n") + message->from + QStringLiteral("\n\n")
               + message->plainBody;
    } else {
        text = isHtml ? textdoc::decodeHtml(data) : textdoc::decodeText(data);
    }
    if (isHtml) {
        OfflineDocument document;
        document.setHtml(textdoc::limitTableNesting(
            textdoc::stripScriptsAndStyles(text).left(20000), 8));
        text = document.toPlainText().trimmed();
    }

    QImage page(ThumbnailWorker::ThumbnailSize * 3 / 4, ThumbnailWorker::ThumbnailSize,
                QImage::Format_RGB32);
    page.fill(Qt::white);
    QPainter painter(&page);
    QFont font = painter.font();
    font.setPixelSize(qMax(8, page.height() / 20));
    painter.setFont(font);
    painter.setPen(QColor(0x30, 0x30, 0x30));
    painter.drawText(page.rect().adjusted(6, 6, -6, -6),
                     Qt::AlignLeft | Qt::AlignTop | (isMail ? Qt::TextWordWrap : 0),
                     text.left(1200));

    font.setPixelSize(page.height() / 9);
    font.setBold(true);
    painter.setFont(font);
    const QRect badge(0, page.height() * 4 / 5, page.width(), page.height() / 5);
    painter.fillRect(badge, QColor(0x45, 0x55, 0x6b));
    painter.setPen(Qt::white);
    painter.drawText(badge, Qt::AlignCenter, suffix.mid(1).toUpper());
    return page;
}

// Od kolika bajtů po dekódování je obrázek „velký“ (asi 16 Mpx).
constexpr qint64 kLargeDecodeBytes = 64 * 1024 * 1024;
// Déle se na velký obrázek nečeká: čtení zaseknuté na mrtvém síťovém disku by
// jinak zastavilo i velké obrázky odjinud.
constexpr int kLargeSlotTimeoutMs = 5000;

// Dekodéry, které neumí zmenšené dekódování (PNG, HEIC, TIFF…), drží v paměti
// celý obrázek.
bool needsLargeDecode(const QImageReader &reader, const QSize &fullSize)
{
    if (!fullSize.isValid() || reader.supportsOption(QImageIOHandler::ScaledSize)) {
        return false;
    }
    const QImage::Format format = reader.imageFormat();
    const int bits = format == QImage::Format_Invalid ? 32 : QImage::toPixelFormat(format).bitsPerPixel();
    return static_cast<qint64>(fullSize.width()) * fullSize.height() * bits / 8 > kLargeDecodeBytes;
}

// Společné pro popředí i zahřívání cache.
QSemaphore &largeDecodeSlot()
{
    static QSemaphore slot(1);
    return slot;
}

} // namespace

bool ThumbnailWorker::waitForLargeSlot(QSemaphoreReleaser &slot) const
{
    constexpr int kStepMs = 25;
    for (int waited = 0; waited < kLargeSlotTimeoutMs && !m_control->cancelled.load();) {
        if (m_control->paused.load()) {
            QThread::msleep(kStepMs);   // zahřívání ustupuje popředí
        } else if (largeDecodeSlot().tryAcquire(1, kStepMs)) {
            slot = QSemaphoreReleaser(largeDecodeSlot());
            return true;
        } else {
            waited += kStepMs;
        }
    }
    return !m_control->cancelled.load();
}

std::optional<QImage> ThumbnailWorker::generateThumbnail(const QString &path) const
{
    const QString suffix = "." + QFileInfo(path).suffix();

#ifdef Q_OS_MACOS
    if (isOfficeFile(suffix)) {
        return systemThumbnail(path, ThumbnailSize);
    }
#endif

    if (isTextDocumentFile(suffix)) {
        return textThumbnail(path, suffix);
    }

    if (isPdfFile(suffix)) {
        QPdfDocument doc;
        doc.load(path);
        if (doc.pageCount() <= 0) {
            return QImage();
        }
        const QSizeF pageSize = doc.pagePointSize(0);
        QSize renderSize(ThumbnailSize, ThumbnailSize);
        if (pageSize.isValid() && pageSize.width() > 0) {
            renderSize = (pageSize.width() > pageSize.height())
                ? QSize(ThumbnailSize, qRound(ThumbnailSize * pageSize.height() / pageSize.width()))
                : QSize(qRound(ThumbnailSize * pageSize.width() / pageSize.height()), ThumbnailSize);
        }
        const QImage rendered = doc.render(0, renderSize);
        if (rendered.isNull()) {
            return QImage();
        }
        QImage white(rendered.size(), QImage::Format_RGB32);
        white.fill(Qt::white);
        QPainter painter(&white);
        painter.drawImage(0, 0, rendered);
        painter.end();
        return white;
    }

    // JPEG s vloženou EXIF miniaturou: stačí přečíst začátek souboru (desítky kB
    // místo několika MB — na síťovém disku rozhodující).
    if (suffix.compare(QLatin1String(".jpg"), Qt::CaseInsensitive) == 0
        || suffix.compare(QLatin1String(".jpeg"), Qt::CaseInsensitive) == 0) {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
            const QImage exifThumb = extractExifThumbnail(file.read(kExifHeaderBytes));
            if (!exifThumb.isNull()) {
                ++diag::thumb().exifUsed;
                return exifThumb.width() > ThumbnailSize || exifThumb.height() > ThumbnailSize
                    ? exifThumb.scaled(ThumbnailSize, ThumbnailSize, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                    : exifThumb;
            }
        }
    }

    QBuffer buffer;
    QImageReader reader;
    setImageSource(reader, buffer, path);
    reader.setAutoTransform(true);   // EXIF orientace

    // Zmenšené dekódování: u JPEG dekodér čte výrazně méně dat a je ~8× rychlejší
    // než dekódování plného rozlišení a následné zmenšení.
    const QSize fullSize = reader.size();
    if (fullSize.isValid() && !fullSize.isEmpty()) {
        reader.setScaledSize(
            fullSize.scaled(ThumbnailSize, ThumbnailSize, Qt::KeepAspectRatio));
    }

    QSemaphoreReleaser largeSlot;
    if (needsLargeDecode(reader, fullSize)) {
        if (m_onPostponed) {
            return std::nullopt;
        }
        if (!waitForLargeSlot(largeSlot)) {
            return QImage();
        }
    }

    QImage image = reader.read();
    if (image.isNull()) {
        return QImage();
    }

    if (image.width() > ThumbnailSize || image.height() > ThumbnailSize) {
        image = image.scaled(ThumbnailSize, ThumbnailSize,
                             Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    return image;
}

} // namespace pictureviewer
