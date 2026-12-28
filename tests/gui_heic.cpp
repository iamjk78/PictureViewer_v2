// HEIC přes dekodér systému: macOS plugin Qt, Windows core/HeifImagePlugin_win.cpp.

#include "GuiTestSupport.hpp"

#include <QColorSpace>
#include <QImageReader>

#include "core/ImageFormats.hpp"
#include "core/ImageMetadataReader.hpp"
#include "core/SafeImage.hpp"

namespace {

QImage readImage(const QString &path)
{
    QBuffer buffer;
    QImageReader reader;
    setImageSource(reader, buffer, path);
    reader.setAutoTransform(true);
    return reader.read();
}

bool isPurple(const QColor &c) { return c.red() > 150 && c.green() < 90 && c.blue() > 100; }
bool isGreen(const QColor &c) { return c.red() < 90 && c.green() > 110 && c.blue() < 110; }

} // namespace

class TestHeic : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { setupTestConfig(); }
    void init() { removeTestConfig(); }
    void cleanupTestCase() { removeTestConfig(); }

    void extensionsAreSupported()
    {
        QVERIFY(isSupportedImageExtension(QStringLiteral(".heic")));
        QVERIFY(isSupportedImageExtension(QStringLiteral(".HEIF")));
    }

    // plain: vlevo fialová, vpravo zelená. rotated: totéž s otočením o 90° doprava
    // uloženým jen v hlavičce, takže fialová patří nahoru — a otočit se smí jen jednou.
    void heif_isDecoded()
    {
        const QDir dir(QFINDTESTDATA("image-samples"));
        const QImage plain = readImage(dir.filePath("plain.heic"));
#ifdef Q_OS_WIN
        if (plain.isNull()) {
            QSKIP("Windows na tomto počítači nemají rozšíření HEIF/HEVC.");
        }
#endif
        QCOMPARE(plain.size(), QSize(128, 64));
        QVERIFY(isPurple(plain.pixelColor(20, 32)));
        QVERIFY(isGreen(plain.pixelColor(108, 32)));

        const QImage rotated = readImage(dir.filePath("rotated.heic"));
        QCOMPARE(rotated.size(), QSize(64, 128));
        QVERIFY(isPurple(rotated.pixelColor(32, 20)));
        QVERIFY(isGreen(rotated.pixelColor(32, 108)));

        const ImageInfo info = ImageMetadataReader().read(dir.filePath("rotated.heic"));
        QCOMPARE(QSize(info.width, info.height), QSize(64, 128));
    }

    // Přenosem z telefonu vznikají i JPEGy s příponou .heic.
    void jpegNamedHeicIsStillRead()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("foto.heic");
        QImage image(40, 30, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(path, "JPEG"));
        QCOMPARE(readImage(path).size(), QSize(40, 30));
    }

    void damagedHeicShowsMessage()
    {
        QTemporaryDir dir;
        QFile source(QDir(QFINDTESTDATA("image-samples")).filePath("plain.heic"));
        QVERIFY(source.open(QIODevice::ReadOnly));
        QFile damaged(dir.filePath("a.heic"));
        QVERIFY(damaged.open(QIODevice::WriteOnly));
        damaged.write(source.read(60));
        damaged.close();

        writeConfigForDelete();
        MainWindow window;
        window.show();
        window.openFile(damaged.fileName());
        QTRY_VERIFY(statusMentions(window, QStringLiteral("Nepodařilo se načíst")));
#ifdef Q_OS_WIN
        auto *view = window.findChild<DocumentView *>();
        QVERIFY(view->isVisible());
        QVERIFY(view->findChild<QTextBrowser *>()->toPlainText().contains("HEVC Video Extensions"));
#endif
        window.close();
    }
};

PV_GUI_TEST_MAIN(TestHeic)
#include "gui_heic.moc"
