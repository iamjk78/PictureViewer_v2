// Smoke test spuštění aplikace + end-to-end test mazání výběru náhledů.
//
// Běží s QT_QPA_PLATFORM=offscreen (nastaveno v CMakeLists.txt), takže funguje
// i na CI bez displeje — na macOS i na Windows.
//
// CO POKRÝVÁ: postaví skutečné MainWindow, zobrazí ho, zavře (což uloží
// rozložení oken) a celý cyklus zopakuje, takže druhé a třetí kolo startuje
// nad uloženým stavem. Odhalí hrubé pády při sestavení okna — výjimku
// v konstruktoru, dereferenci nullptr, chybějící prostředek.
//
// CO NEPOKRÝVÁ (ověřeno 2026-08-16): pád, kvůli kterému test vznikl —
// poškození QToolBarAreaLayout přesunem toolbaru po restoreState() ve verzích
// 0.29–0.31. Chybu jsme do kódu dočasně vrátili a test ji NEODHALIL, a to ani
// s offscreen platformou, ani se skutečnou. Ten pád závisí na podmínkách,
// které se v testovacím prostředí nesejdou (skutečná geometrie okna, obsah
// panelu náhledů, konkrétní uložené rozložení).
//
// Test tedy NENÍ pojistkou proti opakování té konkrétní chyby. Startovací
// cesta zůstává odkázaná na ruční ověření na obou platformách.

#include <QtTest>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThreadPool>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QPdfWriter>
#include <QRandomGenerator>
#include <QAbstractButton>
#include <QCheckBox>
#include <QDockWidget>
#include <QDropEvent>
#include <QKeyEvent>
#include <QMimeData>
#include <QToolBar>
#include <QComboBox>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QMessageBox>
#include <QProgressDialog>
#include <QLabel>
#include <QListWidget>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSignalSpy>
#include <QThread>
#include <QSettings>
#include <QStandardPaths>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTextBrowser>
#include <QTextDocument>
#include <QAbstractTextDocumentLayout>
#include <QTemporaryDir>

#include "ExifTestData.hpp"
#include "app/BatchProgress.hpp"
#include "app/DocumentView.hpp"
#include "app/OfficeConverter.hpp"
#include "app/ImageLoader.hpp"
#include "app/ImageView.hpp"
#include "app/FolderDeleteDialog.hpp"
#include "app/MainWindow.hpp"
#include "app/MoveDialogs.hpp"
#include "app/ProfileManager.hpp"
#include "app/SettingsManager.hpp"
#include "app/ResizeDialog.hpp"
#include "app/ThumbnailPanel.hpp"
#include "app/VideoPlayer.hpp"
#ifdef Q_OS_MACOS
#include "app/WebPreviewView.hpp"
#endif
#include "core/CloudFile.hpp"
#include "core/FileStampIndex.hpp"
#include "core/MailMessage.hpp"
#include "core/TextDocument.hpp"
#include "workers/FolderScanWorker.hpp"
#include "workers/VideoThumbnailWorker.hpp"

using namespace pictureviewer;

namespace {

void writeConfigForDelete()
{
    const QString cfgDir =
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    const QString profileCfg = cfgDir + "/profiles/Výchozí/config.ini";
    QDir().mkpath(QFileInfo(profileCfg).absolutePath());
    QSettings s(profileCfg, QSettings::IniFormat);
    s.setValue("FileHandling/enable_delete_image", false);
    s.setValue("FileHandling/enable_move_to_delete", true);
    s.setValue("FileHandling/ask_confirmation_delete", false);
    s.setValue("FileHandling/move_companion_files", false);
    s.setValue("Processing/enable_images", true);
    s.sync();
}

QStringList makeImages(const QString &dir, int count)
{
    QStringList names;
    for (int i = 1; i <= count; ++i) {
        const QString name = QStringLiteral("img_%1.jpg").arg(i);
        QImage img(16, 16, QImage::Format_RGB32);
        img.fill(Qt::blue);
        img.save(QDir(dir).filePath(name), "JPEG");
        names.append(name);
    }
    return names;
}

QStringList jpgNames(const QString &dir)
{
    return QDir(dir).entryList({QStringLiteral("*.jpg")}, QDir::Files, QDir::Name);
}

// Zapamatovaná poslední složka + zapnutý navigační toolbar (kvůli sondě).
void writeConfigForRestore(const QString &folder, bool remember)
{
    const QString cfgDir =
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    const QString profileCfg = cfgDir + "/profiles/Výchozí/config.ini";
    QDir().mkpath(QFileInfo(profileCfg).absolutePath());
    QSettings s(profileCfg, QSettings::IniFormat);
    s.setValue("General/remember_last_folder", remember);
    s.setValue("General/last_folder", folder);
    s.setValue("Navigation/toolbar_visible", true);
    s.setValue("FileHandling/enable_delete_image", false);
    s.setValue("FileHandling/enable_move_to_delete", false);
    s.sync();
}

bool statusMentions(const QWidget &window, const QString &needle)
{
    for (const QLabel *label : window.findChildren<QLabel *>()) {
        if (label->isVisible() && label->text().contains(needle)) {
            return true;
        }
    }
    return false;
}

QStringList makeImagePaths(const QString &dir, int count)
{
    QStringList paths;
    for (int i = 1; i <= count; ++i) {
        const QString path = QDir(dir).filePath(QStringLiteral("img_%1.jpg").arg(i, 4, 10, QLatin1Char('0')));
        QImage img(16, 16, QImage::Format_RGB32);
        img.fill(Qt::green);
        img.save(path, "JPEG");
        paths.append(path);
    }
    return paths;
}

int cachedThumbFiles(const QString &cacheDir)
{
    int n = 0;
    QDirIterator it(cacheDir, {QStringLiteral("*.thumb")}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        ++n;
    }
    return n;
}

// Za chvíli klikne v modálním QMessageBoxu na tlačítko s daným textem.
void clickMessageBoxButtonSoon(const QString &text, int delayMs)
{
    QTimer::singleShot(delayMs, [text] {
        for (QWidget *w : QApplication::topLevelWidgets()) {
            if (auto *box = qobject_cast<QMessageBox *>(w)) {
                for (QAbstractButton *b : box->buttons()) {
                    if (b->text() == text) {
                        b->click();
                        return;
                    }
                }
            }
        }
    });
}

// Za chvíli zruší otevřený QProgressDialog (jako klik na Zrušit).
void cancelProgressDialogSoon(int delayMs)
{
    QTimer::singleShot(delayMs, [] {
        for (QWidget *w : QApplication::topLevelWidgets()) {
            if (auto *pd = qobject_cast<QProgressDialog *>(w)) {
                pd->cancel();
                return;
            }
        }
    });
}

void writeConfigForBatch(bool companions)
{
    const QString cfgDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    const QString profileCfg = cfgDir + "/profiles/Výchozí/config.ini";
    QDir().mkpath(QFileInfo(profileCfg).absolutePath());
    QSettings s(profileCfg, QSettings::IniFormat);
    s.setValue("General/remember_last_folder", false);
    s.setValue("FileHandling/enable_delete_image", false);
    s.setValue("FileHandling/enable_move_to_delete", true);
    s.setValue("FileHandling/ask_confirmation_delete", false);
    s.setValue("FileHandling/move_companion_files", companions);
    s.setValue("Processing/enable_images", true);
    s.setValue("Processing/enable_videos", true);
    s.setValue("Sort/key", 0);
    s.setValue("Sort/ascending", true);
    s.sync();
}

// Za chvíli klikne v jakémkoli otevřeném dialogu na tlačítko s daným textem.
void clickDialogButtonSoon(const QString &text, int delayMs)
{
    QTimer::singleShot(delayMs, [text] {
        for (QWidget *w : QApplication::topLevelWidgets()) {
            if (auto *dialog = qobject_cast<QDialog *>(w); dialog && dialog->isVisible()) {
                for (auto *b : dialog->findChildren<QAbstractButton *>()) {
                    if (b->text() == text) {
                        b->click();
                        return;
                    }
                }
            }
        }
        QFAIL(qPrintable(QStringLiteral("chybí tlačítko ") + text));
    });
}

void saveColor(const QString &path, Qt::GlobalColor color, const QSize &size = QSize(64, 64))
{
    QImage image(size, QImage::Format_RGB32);
    image.fill(color);
    QVERIFY(image.save(path));
}

void writeDummy(const QString &path)
{
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("x");
}

QAction *actionByToolTip(const QWidget &window, const QString &text)
{
    for (QAction *action : window.findChildren<QAction *>()) {
        if (action->toolTip().contains(text)) {
            return action;
        }
    }
    return nullptr;
}

void setProfileValue(const QString &profile, const QString &key, const QVariant &value)
{
    const QString path = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
                         + "/profiles/" + profile + "/config.ini";
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSettings(path, QSettings::IniFormat).setValue(key, value);
}

int loadedThumbnails(const ThumbnailPanel &panel)
{
    int n = 0;
    for (int i = 0; i < panel.count(); ++i) {
        if (!panel.iconAt(i).isNull()) {
            ++n;
        }
    }
    return n;
}

} // namespace

// Smaže testovací konfiguraci. Pojistka proti smazání něčeho jiného: mazat jen
// cestu, kterou Qt v testovacím režimu skutečně označí.
void removeTestConfig()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.contains(QLatin1String("qttest"))
        && dir.contains(QLatin1String("PictureViewerGuiTest"))) {
        QDir(dir).removeRecursively();
    }
}

class TestGuiStartup : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // Přesměrovat config/profily do testovacího umístění — test nesmí
        // sahat na skutečné nastavení uživatele ani ho přepsat.
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("PictureViewerTest"));
        QCoreApplication::setApplicationName(QStringLiteral("PictureViewerGuiTest"));
    }

    void startupSurvivesSavedWindowState()
    {
        // Zviditelnit všechny sekundární toolbary — uložené rozložení pak má
        // víc řádků, tedy blíž reálnému stavu, ve kterém se pády projevovaly.
        {
            const QString cfgDir =
                QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
            const QString profileCfg = cfgDir + "/profiles/Výchozí/config.ini";
            QDir().mkpath(QFileInfo(profileCfg).absolutePath());
            QSettings s(profileCfg, QSettings::IniFormat);
            s.setValue("Favorites/toolbar_visible", true);
            s.setValue("Categories/toolbar_visible", true);
            s.setValue("Move/toolbar_visible", true);
            s.setValue("Navigation/toolbar_visible", true);
            s.sync();
        }

        // Tři kola: druhé a třetí startují nad stavem uloženým tím předchozím —
        // právě takhle se projevil pád v 0.29–0.31 (poprvé aplikace naběhla,
        // podruhé už ne).
        for (int run = 1; run <= 3; ++run) {
            MainWindow window;
            window.show();
            // Layout se aktivuje během show(); průchody event loopou navíc
            // pokryjí i práci odloženou přes QTimer::singleShot().
            QTest::qWait(200);

            QVERIFY2(window.isVisible(),
                     qPrintable(QStringLiteral("okno není viditelné v %1. kole").arg(run)));

            // close() spustí closeEvent(), který uloží geometrii i stav oken.
            window.close();
            QTest::qWait(100);
        }
    }

    // Každý test začíná s čistou konfigurací. Dřív sdílely jeden config.ini a
    // writeConfigFor* přepisovaly jen část klíčů, takže výsledek závisel na pořadí
    // testů (a test spuštěný samostatně se choval jinak než v celé sadě).
    void init()
    {
        removeTestConfig();
    }

    void cleanupTestCase()
    {
        removeTestConfig();
    }

    // ── Hromadné mazání výběru náhledů ───────────────────────────────────────
    // Skutečné MainWindow nad složkou s obrázky. Režim "přesun do složky Delete"
    // místo koše — test tak nesahá do uživatelova koše a jde přesně ověřit,
    // kam soubory přistály. Klávesa jde na panel náhledů (tam má fokus po
    // Ctrl/Shift+kliku) — ověřuje tedy i to, že ji panel nepohltí.

    void deleteKeyRemovesAllSelectedThumbnails()
    {
        writeConfigForDelete();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        makeImages(dir.path(), 6);

        MainWindow window;
        window.show();
        window.openFile(QDir(dir.path()).filePath("img_1.jpg"));

        auto *panel = window.findChild<ThumbnailPanel *>();
        QVERIFY(panel != nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(panel->count(), 6, 5000);
        // Sken musí skončit — hromadné mazání za jeho běhu se ptá na potvrzení.
        QTRY_VERIFY_WITH_TIMEOUT(!statusMentions(window, QStringLiteral("Načítám složku…")), 5000);

        // Označit náhledy 2, 3 a 4 (indexy 1–3) — aktuální zůstává první.
        panel->clearSelection();
        for (int row : {1, 2, 3}) {
            panel->item(row)->setSelected(true);
        }
        QCOMPARE(panel->selectedIndices().size(), 3);

        QTest::keyClick(panel, Qt::Key_Delete);

        // Zbývají 1, 5, 6 — označené 2, 3, 4 odešly do složky Delete.
        QTRY_COMPARE_WITH_TIMEOUT(jpgNames(dir.path()),
                                  (QStringList{"img_1.jpg", "img_5.jpg", "img_6.jpg"}), 5000);
        QCOMPARE(jpgNames(QDir(dir.path()).filePath("Delete")),
                 (QStringList{"img_2.jpg", "img_3.jpg", "img_4.jpg"}));
        QCOMPARE(panel->count(), 3);

        window.close();
    }

    void deleteKeyWithoutSelectionRemovesOnlyCurrent()
    {
        writeConfigForDelete();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        makeImages(dir.path(), 4);

        MainWindow window;
        window.show();
        window.openFile(QDir(dir.path()).filePath("img_1.jpg"));

        auto *panel = window.findChild<ThumbnailPanel *>();
        QVERIFY(panel != nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(panel->count(), 4, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!statusMentions(window, QStringLiteral("Načítám složku…")), 5000);

        // Žádný vícenásobný výběr — smaže se jen zobrazený soubor (img_1),
        // ostatní zůstanou, ať je výběr jakýkoli.
        panel->clearSelection();
        QTest::keyClick(&window, Qt::Key_D);

        QTRY_COMPARE_WITH_TIMEOUT(jpgNames(dir.path()),
                                  (QStringList{"img_2.jpg", "img_3.jpg", "img_4.jpg"}), 5000);
        QCOMPARE(jpgNames(QDir(dir.path()).filePath("Delete")), (QStringList{"img_1.jpg"}));

        window.close();
    }

    // ── Dokumenty ────────────────────────────────────────────────────────────
    // Textový dokument se zobrazí v DocumentView, jde smazat klávesou D a po
    // přechodu na obrázek se centrální plocha vrátí zpět.
    void documents_areShownAndCanBeDeleted()
    {
        writeConfigForDelete();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        makeImages(dir.path(), 1);
        QFile csv(dir.filePath("a.csv"));
        QVERIFY(csv.open(QIODevice::WriteOnly));
        csv.write("x;y\n1;2\n");
        csv.close();

        MainWindow window;
        window.show();
        window.openFile(csv.fileName());

        auto *panel = window.findChild<ThumbnailPanel *>();
        auto *view = window.findChild<DocumentView *>();
        QVERIFY(panel != nullptr && view != nullptr);
        auto *stack = qobject_cast<QStackedWidget *>(window.centralWidget());
        QVERIFY(stack != nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(panel->count(), 2, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!statusMentions(window, QStringLiteral("Načítám složku…")), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(stack->currentWidget(), static_cast<QWidget *>(view), 5000);
        auto *table = view->findChild<QTableWidget *>();
        QCOMPARE(table->rowCount(), 2);
        QCOMPARE(table->columnCount(), 2);

        panel->clearSelection();
        QTest::keyClick(&window, Qt::Key_D);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(dir.filePath("a.csv")), 5000);
        QVERIFY(QFile::exists(dir.filePath("img_1.jpg")));
        QTRY_VERIFY_WITH_TIMEOUT(stack->currentWidget() != view, 5000);
        window.close();
    }

    // Obrázek, který se nepodaří načíst, nesmí nechat v zobrazení předchozí
    // (ten by šel „Uložit“ přes něj).
    void brokenImage_doesNotKeepPreviousPicture()
    {
        writeConfigForDelete();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        makeImages(dir.path(), 1);
        QFile broken(dir.filePath("zz.jpg"));
        QVERIFY(broken.open(QIODevice::WriteOnly));
        broken.write("toto neni obrazek");
        broken.close();

        MainWindow window;
        window.show();
        window.openFile(dir.filePath("img_1.jpg"));
        auto *view = window.findChild<ImageView *>();
        auto *panel = window.findChild<ThumbnailPanel *>();
        QTRY_COMPARE_WITH_TIMEOUT(panel->count(), 2, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!view->displayedImage().isNull(), 5000);
        window.openFile(broken.fileName());
        QTRY_VERIFY_WITH_TIMEOUT(statusMentions(window, QStringLiteral("Nepodařilo se načíst")), 5000);
        QVERIFY(view->displayedImage().isNull());
        window.close();
    }

    // Velký soubor se nezačne sázet hned — přepnutí na další ho zruší.
    void documentView_largeFileIsCancelledByNextOne()
    {
        QTemporaryDir dir;
        auto put = [&dir](const char *name, const QByteArray &data) {
            QFile f(dir.filePath(name));
            f.open(QIODevice::WriteOnly);
            f.write(data);
        };
        put("big.html", "<style>" + QByteArray(100000, ' ') + "</style><p>velky</p>"
                        "<script>x</script>" + QByteArray("<p>radek</p>").repeated(50000));
        put("small.txt", "maly");

        DocumentView view;
        auto *browser = view.findChild<SafeTextBrowser *>();
        QElapsedTimer timer;
        timer.start();
        QVERIFY(view.loadFile(dir.filePath("big.html")));
        QVERIFY(timer.elapsed() < 100);
        QVERIFY(view.loadFile(dir.filePath("small.txt")));
        QTest::qWait(500);
        QCOMPARE(browser->toPlainText(), QStringLiteral("maly"));

        // Když uživatel zůstane, soubor se zobrazí — zkrácený a bez skriptů.
        QVERIFY(view.loadFile(dir.filePath("big.html")));
        QTRY_VERIFY_WITH_TIMEOUT(browser->toPlainText().startsWith("velky"), 10000);
        QVERIFY(browser->toPlainText().contains(QStringLiteral("Zobrazen jen začátek")));
        QVERIFY(browser->toPlainText().size() < 200 * 1024);
    }

    // Velké PDF se vykreslí až po prodlevě a nesmí přepsat obsah zobrazený mezitím.
    void imageView_largePdfIsCancelledByNextContent()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("big.pdf");
        {
            QImage noise(900, 900, QImage::Format_RGB32);
            for (int y = 0; y < noise.height(); ++y) {
                auto *line = reinterpret_cast<QRgb *>(noise.scanLine(y));
                for (int x = 0; x < noise.width(); ++x) {
                    line[x] = QRandomGenerator::global()->generate() | 0xff000000;
                }
            }
            QPdfWriter writer(path);
            QPainter painter(&writer);
            painter.drawImage(0, 0, noise);
        }
        QVERIFY(QFileInfo(path).size() > 1024 * 1024);

        ImageView view;
        QVERIFY(view.loadPdf(path));
        QVERIFY(view.displayedImage().isNull());
        QTRY_VERIFY_WITH_TIMEOUT(!view.displayedImage().isNull(), 5000);

        QVERIFY(view.loadPdf(path));
        QImage other(10, 10, QImage::Format_RGB32);
        other.fill(Qt::red);
        view.setImage(other);
        QTest::qWait(500);
        QCOMPARE(view.displayedImage().size(), other.size());
    }

    // Dokument z cizího zdroje nesmí sáhnout na síť ani mimo svou složku.
    void documentView_blocksForeignResources()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir("doc"));
        makeImages(dir.path(), 1);                    // mimo složku dokumentu
        makeImages(dir.filePath("doc"), 1);           // vedle dokumentu

        SafeTextBrowser browser;
        browser.setBaseDirectory(dir.filePath("doc"));
        auto width = [&browser](const QString &url) {
            return browser.loadResource(QTextDocument::ImageResource, QUrl(url)).value<QImage>().width();
        };
        QVERIFY(width("img_1.jpg") > 1);
        QCOMPARE(width("../img_1.jpg"), 1);
        QCOMPARE(width("https://example.com/a.png"), 1);
        QCOMPARE(width("//server/share/a.png"), 1);
        QCOMPARE(width("file://server/share/a.png"), 1);
        QCOMPARE(width(QUrl::fromLocalFile(dir.filePath("img_1.jpg")).toString()), 1);
    }

    // Soubor jen v cloudu se nezačne číst; po stažení se zobrazí sám a když
    // stažení selže, řekne to.
    void cloudFile_isDownloadedThenShown()
    {
        writeConfigForDelete();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile txt(dir.filePath("a.txt"));
        QVERIFY(txt.open(QIODevice::WriteOnly));
        txt.write("obsah z cloudu");
        txt.close();

        // Stav „v cloudu“ se čte i z vláken miniatur.
        static std::atomic<bool> inCloud;
        inCloud = true;
        setCloudOnlyCheckForTesting([](const QString &p) { return inCloud && p.endsWith(".txt"); });
        auto reset = qScopeGuard([] { setCloudOnlyCheckForTesting({}); });

        MainWindow window;
        window.show();
        window.openFile(txt.fileName());
        auto *view = window.findChild<DocumentView *>();
        auto *browser = view->findChild<SafeTextBrowser *>();
        QTRY_VERIFY_WITH_TIMEOUT(browser->toPlainText().contains("Stahuji"), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(browser->toPlainText().contains("nepodařilo stáhnout"), 5000);
        QVERIFY(!browser->toPlainText().contains("obsah z cloudu"));

        window.openFile(txt.fileName());
        QTRY_VERIFY_WITH_TIMEOUT(browser->toPlainText().contains("Stahuji"), 5000);
        inCloud = false;   // „stažení“ proběhlo
        QTRY_COMPARE_WITH_TIMEOUT(browser->toPlainText(), QStringLiteral("obsah z cloudu"), 5000);
        window.close();
    }

#ifdef Q_OS_MACOS
    // HTML přes WebKit: nic ze sítě, velkou stránku přeruší další, posun po
    // obrazovkách. Potřebuje skutečnou obrazovku:
    //   QT_QPA_PLATFORM=cocoa build/tests/picture_viewer_gui_tests webPreview
    void webPreview_blocksNetworkAndSwitchesAtOnce()
    {
        if (!WebPreviewView::isAvailable()) {
            QSKIP("WebKit náhled potřebuje platformu cocoa");
        }
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QSignalSpy connections(&server, &QTcpServer::newConnection);
        const QByteArray url = "http://127.0.0.1:" + QByteArray::number(server.serverPort()) + "/x";

        QTemporaryDir dir;
        auto put = [&dir](const QString &name, const QByteArray &data) {
            QFile f(dir.filePath(name));
            f.open(QIODevice::WriteOnly);
            f.write(data);
        };
        put("žluť.html", "<meta http-equiv=refresh content='0;url=" + url + "'>"
                         "<link rel=preconnect href='" + url + "'><link rel=stylesheet href='" + url + "'>"
                         "<style>@import url(" + url + ");</style><img src='" + url + "'>"
                         "<iframe src='" + url + "'></iframe><script src='" + url + "'></script>"
                         + QByteArray("<p>řádek</p>").repeated(200));
        put("big.html", QByteArray("<meta charset=utf-8>")
                            + QByteArray("<table><tr><td><b>x</b></td></tr></table>").repeated(400000));

        DocumentView view;
        view.resize(600, 400);
        view.show();
        QVERIFY(view.loadFile(dir.filePath("žluť.html")));
        auto *web = view.findChild<WebPreviewView *>();
        QVERIFY(web != nullptr);
        QSignalSpy loaded(web, &WebPreviewView::loaded);
        QSignalSpy failed(web, &WebPreviewView::failed);
        QSignalSpy pastEnd(&view, &DocumentView::scrolledPastEnd);
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 10000);
        QTest::qWait(1500);
        QCOMPARE(connections.count(), 0);

        // Na začátku stránky nahoru není kam; dolů se posune.
        QVERIFY(view.pageUp());
        QTRY_COMPARE_WITH_TIMEOUT(pastEnd.count(), 1, 5000);
        QCOMPARE(pastEnd.takeFirst().at(0).toBool(), false);
        QVERIFY(view.pageDown());
        QTest::qWait(300);
        QCOMPARE(pastEnd.count(), 0);
        QVERIFY(view.pageUp());
        QTest::qWait(300);
        QCOMPARE(pastEnd.count(), 0);

        loaded.clear();
        QVERIFY(view.loadFile(dir.filePath("big.html")));
        QTest::qWait(700);
        QCOMPARE(loaded.count(), 0);
        QElapsedTimer timer;
        timer.start();
        QVERIFY(view.loadFile(dir.filePath("žluť.html")));
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 10000);
        QVERIFY2(timer.elapsed() < 2000, qPrintable(QString::number(timer.elapsed())));
        QCOMPARE(failed.count(), 0);
        QCOMPARE(connections.count(), 0);
    }
#endif

    // Statický GIF je obyčejný obrázek, animovaný se přehrává.
    void imageView_tellsStaticGifFromAnimated()
    {
        QTemporaryDir dir;
        const QByteArray header("GIF89a\x01\x00\x01\x00\x80\x00\x00\x00\x00\x00\xff\xff\xff", 19);
        const QByteArray frame("\x21\xf9\x04\x00\x0a\x00\x00\x00\x2c\x00\x00\x00\x00\x01\x00\x01\x00\x00"
                               "\x02\x02\x44\x01\x00", 23);
        auto write = [&](const char *name, const QByteArray &data) {
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(data);
        };
        write("one.gif", header + frame + ";");
        write("two.gif", header + frame + frame + ";");
        ImageView view;
        QVERIFY(!view.loadAnimation(dir.filePath("one.gif")));
        QVERIFY(view.loadAnimation(dir.filePath("two.gif")));
    }

    // Ukládá se z obrázku v původní hloubce, ne z 8bitové pixmapy.
    void imageView_keeps16bitDepthThroughRotation()
    {
        QImage source(8, 4, QImage::Format_RGBA64);
        source.fill(QColor::fromRgba64(1234, 2345, 3456));
        ImageView view;
        QVERIFY(view.setImage(source));
        view.rotateRight();
        const QImage shown = view.displayedImage();
        QCOMPARE(shown.size(), QSize(4, 8));
        QCOMPARE(shown.depth(), 64);
        QCOMPARE(shown.pixelColor(0, 0).rgba64().red(), quint16(1234));
    }

    // Velký soubor se čte na pozadí; mezitím opuštěný se už nezobrazí.
    void documentView_loadsLargeFileInBackgroundAndDropsAbandonedOne()
    {
        QTemporaryDir dir;
        QFile file(dir.filePath("big.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QByteArray("radek\n").repeated(20000));
        file.close();
        DocumentView view;
        auto *text = view.findChild<QTextBrowser *>();
        QVERIFY(view.loadFile(file.fileName()));
        QTRY_VERIFY_WITH_TIMEOUT(text->toPlainText().startsWith("radek"), 5000);
        QVERIFY(view.loadFile(file.fileName()));
        view.showMessage(QStringLiteral("jine"));
        QTest::qWait(700);
        QCOMPARE(text->toPlainText(), QStringLiteral("jine"));
    }

    // Akce se spustí až tlačítkem; další hlášení tlačítko schová.
    void documentView_promptWaitsForTheButton()
    {
        DocumentView view;
        view.resize(400, 300);
        view.show();
        QSignalSpy accepted(&view, &DocumentView::promptAccepted);
        view.showPrompt(QStringLiteral("<p>x</p>"), QStringLiteral("Zobrazit náhled"));
        auto *button = view.findChild<QPushButton *>();
        QVERIFY(button != nullptr && button->isVisible());
        QCOMPARE(accepted.count(), 0);
        QTest::mouseClick(button, Qt::LeftButton);
        QCOMPARE(accepted.count(), 1);
        view.showMessage(QStringLiteral("<p>y</p>"));
        QVERIFY(!button->isVisible());
    }

#ifndef Q_OS_WIN
    // Řetězec převodu s náhradním skriptem místo PowerShellu — ověřuje frontu,
    // cache a chybu, ne samotný Office.
    void officeConverter_cachesResultAndReportsFailure()
    {
        QTemporaryDir bin, files;
        QFile script(bin.filePath("fake-office"));
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("#!/bin/sh\n"
                     "case \"$2\" in *.docx) echo pdf > \"$3\";; *) exit 1;; esac\n");
        script.close();
        script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        OfficeConverter::setProgramForTesting(script.fileName());
        auto reset = qScopeGuard([] { OfficeConverter::setProgramForTesting({}); });

        for (const char *name : {"ok.docx", "bad.xlsx"}) {
            QFile f(files.filePath(name));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("x");
        }
        OfficeConverter converter;
        QSignalSpy converted(&converter, &OfficeConverter::converted);
        QSignalSpy failed(&converter, &OfficeConverter::failed);

        converter.request(files.filePath("ok.docx"));
        QTRY_COMPARE_WITH_TIMEOUT(converted.count(), 1, 10000);
        QVERIFY(QFile::exists(converter.cachedPdf(files.filePath("ok.docx"))));

        converter.request(files.filePath("bad.xlsx"));
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 10000);
        QVERIFY(converter.cachedPdf(files.filePath("bad.xlsx")).isEmpty());
    }
#endif

    // ── Časový limit obnovy poslední složky ──────────────────────────────────
    void restoreLastFolder_opensFolderWhenStorageIsFast()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        makeImages(dir.path(), 3);
        writeConfigForRestore(dir.path(), true);
        auto reset = qScopeGuard([] {
            MainWindow::setRestoreHooksForTesting(0, {});
            writeConfigForRestore(QString(), false);
        });

        MainWindow::setRestoreHooksForTesting(0, {});   // výchozí sonda i limit
        MainWindow window;
        window.show();

        auto *panel = window.findChild<ThumbnailPanel *>();
        QVERIFY(panel != nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(panel->count(), 3, 5000);
        QVERIFY(!statusMentions(window, QStringLiteral("trvalo déle než")));
        window.close();
    }

    // Složka se otevře bez zadaného souboru (např. obnova poslední složky):
    // po dokončení načítání musí být zobrazený PRVNÍ soubor podle jména, ne ten,
    // který z úložiště přišel jako první (dávky jdou v pořadí úložiště).
    void openFolder_showsTheFirstFileByNameNotByStorageOrder()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        makeImages(dir.path(), 40);   // img_1 … img_40 — první podle jména
        writeConfigForRestore(dir.path(), true);
        auto reset = qScopeGuard([] {
            MainWindow::setRestoreHooksForTesting(0, {});
            writeConfigForRestore(QString(), false);
        });
        MainWindow::setRestoreHooksForTesting(0, {});
        MainWindow window;
        window.show();

        auto *panel = window.findChild<ThumbnailPanel *>();
        QVERIFY(panel != nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(panel->count(), 40, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!statusMentions(window, QStringLiteral("Načítám složku…")), 5000);
        QCOMPARE(panel->item(0)->data(Qt::UserRole).toString().section('/', -1), QStringLiteral("img_1.jpg"));
        QCOMPARE(panel->currentRow(), 0);
        window.close();
    }

    void restoreLastFolder_givesUpWhenStorageIsSlow()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        makeImages(dir.path(), 3);
        writeConfigForRestore(dir.path(), true);
        auto reset = qScopeGuard([] {
            MainWindow::setRestoreHooksForTesting(0, {});
            writeConfigForRestore(QString(), false);
        });

        // Pomalé úložiště: sonda spí 1,5 s, limit je 300 ms.
        MainWindow::setRestoreHooksForTesting(300, [](const QString &) {
            QThread::msleep(1500);
        });
        MainWindow window;
        window.show();

        auto *panel = window.findChild<ThumbnailPanel *>();
        QVERIFY(panel != nullptr);

        // Limit vypršel → aplikace je bez složky a řekla proč.
        QTRY_VERIFY_WITH_TIMEOUT(statusMentions(window, QStringLiteral("trvalo déle než")), 3000);
        QCOMPARE(panel->count(), 0);

        // Sonda doběhne až POTOM — její pozdní výsledek nesmí složku otevřít.
        QTest::qWait(2000);
        QCOMPARE(panel->count(), 0);
        window.close();
    }

    void restoreLastFolder_doesNothingWhenRememberingIsOff()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        makeImages(dir.path(), 3);
        writeConfigForRestore(dir.path(), false);
        auto reset = qScopeGuard([] { writeConfigForRestore(QString(), false); });

        MainWindow window;
        window.show();
        auto *panel = window.findChild<ThumbnailPanel *>();
        QVERIFY(panel != nullptr);
        QTest::qWait(500);
        QCOMPARE(panel->count(), 0);
        window.close();
    }
    // ── Líné generování miniatur ─────────────────────────────────────────────
    // Samostatný panel (bez okna) — cílem je chování "jen pro viditelné".

    // ── ImageLoader: cache podle cesty, změna souboru se pozná na pozadí ─────
    void imageLoader_hitDoesNotBlockAndDetectsChangedFile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = QDir(dir.path()).filePath("a.png");
        QImage first(16, 16, QImage::Format_RGB32);
        first.fill(Qt::red);
        QVERIFY(first.save(path, "PNG"));

        ImageLoader loader;
        QSignalSpy ready(&loader, &ImageLoader::imageReady);
        QSignalSpy changed(&loader, &ImageLoader::imageChangedOnDisk);
        loader.request(path);
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, 5000);

        // Zásah vrací starý obrázek OKAMŽITĚ (bez čekání na kontrolu disku)…
        QCOMPARE(loader.cachedImage(path).size(), QSize(16, 16));
        QTest::qWait(200);   // doběhne kontrola z prvního zásahu (soubor je beze změny)
        QCOMPARE(changed.count(), 0);

        // …a mezitím se soubor změní (jiné rozměry i velikost).
        QImage second(32, 32, QImage::Format_RGB32);
        second.fill(Qt::blue);
        QVERIFY(second.save(path, "PNG"));

        // Další zásah spustí kontrolu na pozadí; změněný soubor se ohlásí
        // a zahodí z cache.
        QVERIFY(!loader.cachedImage(path).isNull());
        QTRY_COMPARE_WITH_TIMEOUT(changed.count(), 1, 5000);
        QVERIFY(loader.cachedImage(path).isNull());

        loader.request(path);
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 2, 5000);
        QCOMPARE(loader.cachedImage(path).size(), QSize(32, 32));
    }

    void imageLoader_unchangedFileIsNotReportedAsChanged()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QStringList paths = makeImagePaths(dir.path(), 1);

        ImageLoader loader;
        QSignalSpy ready(&loader, &ImageLoader::imageReady);
        QSignalSpy changed(&loader, &ImageLoader::imageChangedOnDisk);
        loader.request(paths.at(0));
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, 5000);
        for (int i = 0; i < 3; ++i) {
            QVERIFY(!loader.cachedImage(paths.at(0)).isNull());
            QTest::qWait(150);
        }
        QCOMPARE(changed.count(), 0);
    }

    // Připravené soubory, které dřív zamrazily okno na desítky sekund.
    void hostileInput_wideTablesLongLinesAndMailQuotes()
    {
        QElapsedTimer timer;
        timer.start();
        QTextDocument document;
        document.setHtml(textdoc::limitTableNesting(
            QStringLiteral("<table><tr><td colspan=60000>a</td></tr></table>").repeated(500)
                + QStringLiteral("<table><tr><td COLSPAN = '&#54;0000' rowspan=\"60000\">a</td></tr></table>")
                      .repeated(500),
            8));
        document.documentLayout()->documentSize();
        QVERIFY2(timer.restart() < 5000, "tabulky");

        const QString line = textdoc::wrapLongLines(QString(1024 * 1024, u'x'));
        QCOMPARE(QString(line).remove(u'\n').size(), 1024 * 1024);
        document.setPlainText(line);
        document.documentLayout()->documentSize();
        QVERIFY2(timer.restart() < 5000, "dlouhý řádek");
        QCOMPARE(textdoc::wrapLongLines(QStringLiteral("a\nbb ccc\n"), 4),
                 QStringLiteral("a\nbb \nccc\n"));

        QByteArray eml = "Content-Type: multipart/mixed; boundary=b\r\n\r\n";
        for (int i = 0; i < 199; ++i) {
            eml += "--b\r\nContent-Type: text/plain; name=\"" + QByteArray(180, '\\') + "\r\n\r\nx\r\n";
        }
        mail::parseEml(eml + "--b--\r\n");
        QVERIFY2(timer.elapsed() < 2000, "parametr hlavičky");
    }

    // Dekodér JPEG vrátí po přerušeném čtení useknutý obrázek — ten se nesmí
    // dostat do cache (uložení by jím přepsalo originál).
    void imageLoader_neverCachesCancelledDecode()
    {
        QTemporaryDir dir;
        QImage noise(5000, 4000, QImage::Format_RGB32);
        for (int y = 0; y < noise.height(); ++y) {
            QRgb *line = reinterpret_cast<QRgb *>(noise.scanLine(y));
            QRandomGenerator::global()->fillRange(line, noise.width());
        }
        const QString path = dir.filePath("noise.jpg");
        QVERIFY(noise.save(path, "JPEG", 95));
        const QImage full = QImage(path).convertToFormat(QImage::Format_RGB32);
        const int last = full.height() - 1;

        for (const int delayMs : {1, 5, 10, 20, 40, 80}) {
            ImageLoader loader;
            QSignalSpy ready(&loader, &ImageLoader::imageReady);
            loader.request(path);
            QTest::qSleep(delayMs);
            loader.skipPending();
            QVERIFY(loader.waitForDone(10000));
            QTest::qWait(50);
            const QImage cached = loader.cachedImage(path).convertToFormat(QImage::Format_RGB32);
            if (!cached.isNull()) {
                QVERIFY2(cached.copy(0, last, full.width(), 1) == full.copy(0, last, full.width(), 1),
                         qPrintable(QStringLiteral("useknutý po %1 ms").arg(delayMs)));
            }
            // Nové vyžádání musí vždy dát celý obrázek.
            loader.request(path);
            QTRY_VERIFY_WITH_TIMEOUT(!loader.cachedImage(path).isNull(), 10000);
        }
    }

    // SVG vydávané za GIF se nesmí vykreslit mimo očištěnou cestu; větší
    // animace se čte na pozadí a opuštěná se už nespustí.
    void imageView_animationReadsOnlyRealGifs()
    {
        QTemporaryDir dir;
        QFile svg(dir.filePath("fake.gif"));
        QVERIFY(svg.open(QIODevice::WriteOnly));
        svg.write("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"4\" height=\"4\"/>");
        svg.close();
        ImageView view;
        QSignalSpy loaded(&view, &ImageView::animationLoaded);
        QVERIFY(!view.loadAnimation(svg.fileName()));

        view.requestAnimation(svg.fileName());
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 5000);
        QCOMPARE(loaded.takeFirst().at(1).toBool(), false);
        view.requestAnimation(svg.fileName());
        view.clearImage();
        QTest::qWait(300);
        QCOMPARE(loaded.count(), 0);
    }

    // Nový výpis složky během dekódování a Esc nesmí nechat miniaturu jako
    // hotový obrázek (šla by uložit přes originál).
    void window_cancelledFolderLoadDoesNotKeepThumbnailAsImage()
    {
        writeConfigForDelete();
        QTemporaryDir dir;
        makeImages(dir.path(), 8);
        QImage big(6000, 6000, QImage::Format_RGB32);
        big.fill(Qt::red);
        // Poslední v řadě; otevírá se prostřední soubor, aby se nepřednačetl.
        QVERIFY(big.save(dir.filePath("zz_big.jpg"), "JPEG"));

        MainWindow window;
        window.resize(1000, 2400);   // celý panel viditelný = vzniknou všechny miniatury
        window.show();
        window.openFile(dir.filePath("img_4.jpg"));
        auto *view = window.findChild<ImageView *>();
        auto *panel = window.findChild<ThumbnailPanel *>();
        QTRY_COMPARE_WITH_TIMEOUT(panel->count(), 9, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!view->displayedImage().isNull(), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!panel->iconAt(8).isNull(), 20000);

        QTest::keyClick(&window, Qt::Key_Down);   // poslední obrázek
        // Scénář dává smysl, jen dokud je zobrazená jen miniatura.
        QVERIFY(!view->displayedImage().isNull());
        QCOMPARE(view->displayedImage().width(), 192);

        QAction *videos = nullptr;
        for (QAction *action : window.findChildren<QAction *>()) {
            if (action->text() == QStringLiteral("Zpracovávat videa")) {
                videos = action;
            }
        }
        QVERIFY(videos);
        videos->trigger();                        // nový výpis téže složky
        // Miniatura nesmí zůstat jako zobrazený obrázek.
        QVERIFY(view->displayedImage().isNull() || view->displayedImage().size() == big.size());
        QTest::keyClick(&window, Qt::Key_Escape); // a hned zrušit

        QTRY_COMPARE_WITH_TIMEOUT(view->displayedImage().size(), big.size(), 20000);
        videos->trigger();                        // vrátit nastavení
        window.close();
    }

    void imageLoader_prefetchWaitsForTheDisplayedImage()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QStringList paths = makeImagePaths(dir.path(), 3);
        // Zobrazovaný obrázek je velký (dekóduje se výrazně déle než drobné sousedy).
        QImage big(4000, 4000, QImage::Format_RGB32);
        for (int y = 0; y < big.height(); ++y) {
            QRgb *line = reinterpret_cast<QRgb *>(big.scanLine(y));
            for (int x = 0; x < big.width(); ++x) {
                line[x] = qRgb(x & 255, y & 255, (x * y) & 255);
            }
        }
        const QString bigPath = QDir(dir.path()).filePath("big.png");
        QVERIFY(big.save(bigPath, "PNG"));

        ImageLoader loader;
        QSignalSpy ready(&loader, &ImageLoader::imageReady);
        loader.request(bigPath);
        loader.prefetch({paths.at(1), paths.at(2)});

        // Přednačítání naváže až po zobrazovaném obrázku, ne souběžně s ním.
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 3, 10000);
        QCOMPARE(ready.at(0).at(0).toString(), bigPath);
        QVERIFY(!loader.cachedImage(paths.at(1)).isNull());
        QVERIFY(!loader.cachedImage(paths.at(2)).isNull());
    }

    // Klíč diskové cache miniatur se bere z otisků výpisu složky, ne ze stat()
    // (přes síť desetiny sekundy na každou miniaturu). Umělý otisk se proto
    // musí objevit v názvu souboru v cache.
    void thumbnails_cacheKeyUsesStampsFromTheListing()
    {
        QTemporaryDir dir, cache;
        QVERIFY(dir.isValid() && cache.isValid());
        const QStringList paths = makeImagePaths(dir.path(), 3);

        auto stamps = QSharedPointer<pictureviewer::FileStampIndex>::create();
        stamps->set(paths.at(0), {1234, 5678});

        ThumbnailPanel panel;
        panel.setDiskCache(true, cache.path());
        panel.setFileStamps(stamps);
        panel.resize(220, 480);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.loadImages(paths);
        QTRY_VERIFY_WITH_TIMEOUT(!panel.iconAt(0).isNull(), 5000);

        auto cacheFor = [&](const QString &path, qint64 mtime, qint64 size) {
            const QString source = QStringLiteral("%1|%2|%3|192").arg(path).arg(mtime).arg(size);
            const QString hash = QString::fromLatin1(
                QCryptographicHash::hash(source.toUtf8(), QCryptographicHash::Sha1).toHex());
            return QDir(cache.path()).filePath(hash.left(2) + "/" + hash + ".thumb");
        };
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(cacheFor(paths.at(0), 1234, 5678)), 5000);

        // Soubor bez otisku v indexu spadne na stat().
        const QFileInfo real(paths.at(1));
        QTRY_VERIFY_WITH_TIMEOUT(
            QFile::exists(cacheFor(paths.at(1), real.lastModified().toSecsSinceEpoch(), real.size())), 5000);
    }

    // Miniatura JPEG se bere z EXIF hlavičky (celý soubor se nečte): hlavní
    // snímek je tu jednobarevný černý, miniatura v EXIF má barevné kvadranty —
    // barvy v miniatuře i její rozměr (bez zvětšení na 192) dokazují původ.
    void thumbnails_jpegUsesTheEmbeddedExifThumbnail()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage black(640, 480, QImage::Format_RGB32);
        black.fill(Qt::black);
        const QString path = QDir(dir.path()).filePath("exif.jpg");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(exiftest::jpegWithExifThumb(black, exiftest::quadrantImage(160, 120), 1));
        file.close();

        ThumbnailPanel panel;
        panel.resize(220, 480);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.loadImages({path});
        QTRY_VERIFY_WITH_TIMEOUT(!panel.iconAt(0).isNull(), 5000);
        const QImage icon = panel.iconAt(0).pixmap(QSize(400, 400)).toImage();
        QCOMPARE(icon.height(), 120);
        QVERIFY(icon.pixelColor(10, 10).red() > 128);                       // vlevo nahoře červená
        QVERIFY(icon.pixelColor(icon.width() - 10, 10).green() > 128);      // vpravo nahoře zelená
    }

    void thumbnails_areGeneratedOnlyForVisibleItems()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QStringList paths = makeImagePaths(dir.path(), 300);

        ThumbnailPanel panel;
        panel.resize(220, 480);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.loadImages(paths);

        // Nahoře (viditelné) se miniatury objeví…
        QTRY_VERIFY_WITH_TIMEOUT(!panel.iconAt(0).isNull(), 5000);
        QTest::qWait(800);   // ať se dokončí i okolí

        // …ale ne pro celou složku: dřív se generovalo všech 300 hned.
        const int loaded = loadedThumbnails(panel);
        QVERIFY2(loaded < 60, qPrintable(QStringLiteral("načteno %1 z 300").arg(loaded)));
        QVERIFY(panel.iconAt(299).isNull());
        QVERIFY(panel.iconAt(150).isNull());
    }

    void thumbnails_followTheScrollPosition()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QStringList paths = makeImagePaths(dir.path(), 300);

        ThumbnailPanel panel;
        panel.resize(220, 480);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.loadImages(paths);
        QTRY_VERIFY_WITH_TIMEOUT(!panel.iconAt(0).isNull(), 5000);

        // Skok na konec seznamu: miniatury se dogenerují tam, kde uživatel je,
        // a prostředek seznamu, který přeskočil, zůstane nedotčený.
        panel.setCurrentIndex(299);
        QTRY_VERIFY_WITH_TIMEOUT(!panel.iconAt(299).isNull(), 5000);
        QVERIFY(panel.iconAt(150).isNull());
    }

    void thumbnails_hiddenPanelDoesNoWork()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QStringList paths = makeImagePaths(dir.path(), 40);

        ThumbnailPanel panel;   // záměrně NEzobrazený (jako zavřený dock)
        panel.resize(220, 480);
        panel.loadImages(paths);
        QTest::qWait(600);
        QCOMPARE(loadedThumbnails(panel), 0);

        // Po zobrazení se dogenerují.
        panel.show();
        QTRY_VERIFY_WITH_TIMEOUT(!panel.iconAt(0).isNull(), 5000);
    }

    void thumbnails_requestOnlyVisibleVideos()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        // 3 videa nahoře a 3 na úplném konci dlouhého seznamu.
        QStringList paths;
        for (int i = 0; i < 3; ++i) {
            paths << QDir(dir.path()).filePath(QStringLiteral("a_clip%1.mp4").arg(i));
        }
        paths << makeImagePaths(dir.path(), 200);
        for (int i = 0; i < 3; ++i) {
            paths << QDir(dir.path()).filePath(QStringLiteral("z_clip%1.mp4").arg(i));
        }
        for (const QString &p : paths) {
            if (p.endsWith(".mp4")) {
                QFile f(p);
                QVERIFY(f.open(QIODevice::WriteOnly));   // obsah nevadí, panel jen čte název
            }
        }

        ThumbnailPanel panel;
        panel.resize(220, 480);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        QSignalSpy spy(&panel, &ThumbnailPanel::videoThumbnailsWanted);
        panel.loadImages(paths);

        QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 5000);
        const QStringList wanted = spy.last().at(1).toStringList();
        // Videa nahoře ano, videa 200 položek níž ne — a žádný obrázek mezi nimi.
        QVERIFY(wanted.contains(paths.first()));
        for (const QString &p : wanted) {
            QVERIFY2(p.endsWith(".mp4"), qPrintable(p));
            QVERIFY2(!p.contains("z_clip"), qPrintable(p));
        }
    }

    void thumbnails_replacingTheListMidFlightIsSafe()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QStringList paths = makeImagePaths(dir.path(), 120);

        ThumbnailPanel panel;
        panel.resize(220, 480);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        // Rychlé střídání seznamů (jako přepínání složek/filtrů) — rozpracované
        // workery starého seznamu se nesmí dotknout nového.
        for (int i = 0; i < 6; ++i) {
            panel.loadImages(i % 2 == 0 ? paths : paths.mid(40));
            QTest::qWait(30);
        }
        panel.loadImages(paths);
        QTRY_VERIFY_WITH_TIMEOUT(!panel.iconAt(0).isNull(), 5000);
        panel.shutdown();   // po něm už žádná práce nesmí vzniknout
        QTest::qWait(300);
    }
    // ── Zahřívání cache na pozadí ────────────────────────────────────────────
    void warmup_cachesTheWholeFolderWithoutHoldingIcons()
    {
        QTemporaryDir dir, cache;
        QVERIFY(dir.isValid() && cache.isValid());
        const QStringList paths = makeImagePaths(dir.path(), 80);

        ThumbnailPanel panel;
        panel.setDiskCache(true, cache.path());
        panel.setWarmupTimingForTesting(100, 0);
        panel.resize(220, 480);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.loadImages(paths);

        // Postupně se do cache dostanou VŠECHNY miniatury složky, i ty, které
        // nikdo nikdy neviděl…
        QTRY_COMPARE_WITH_TIMEOUT(cachedThumbFiles(cache.path()), 80, 15000);
        // …ale panel kvůli tomu nedrží ikony celé složky (paměť): vzdálené
        // položky ikonu nemají.
        QVERIFY(panel.iconAt(79).isNull());
        QVERIFY(panel.iconAt(40).isNull());
        QVERIFY(loadedThumbnails(panel) < 60);
    }

    void warmup_pausesWhileTheUserIsActive()
    {
        QTemporaryDir dir, cache;
        QVERIFY(dir.isValid() && cache.isValid());
        const QStringList paths = makeImagePaths(dir.path(), 60);

        ThumbnailPanel panel;
        panel.setDiskCache(true, cache.path());
        panel.setWarmupTimingForTesting(100, 40);   // pomalé, ať je co přerušit
        panel.resize(220, 480);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.loadImages(paths);

        // Počkat, až zahřívání rozběhne (víc než jen viditelné položky)…
        QTRY_VERIFY_WITH_TIMEOUT(cachedThumbFiles(cache.path()) >= 12, 10000);
        QVERIFY(cachedThumbFiles(cache.path()) < 60);

        // …a pak uživatel "něco dělá" (stále ta samá pozice, takže popředí
        // nemá co nového — případný přírůstek v cache jde jen z pozadí).
        QTest::qWait(150);   // nechat doběhnout rozdělanou miniaturu
        const int before = cachedThumbFiles(cache.path());
        for (int i = 0; i < 16; ++i) {
            panel.setCurrentIndex(0);
            QTest::qWait(50);
        }
        const int during = cachedThumbFiles(cache.path());
        QVERIFY2(during <= before + 2,
                 qPrintable(QStringLiteral("během aktivity přibylo %1 souborů").arg(during - before)));

        // Po klidu zahřívání naváže a dokončí.
        QTRY_COMPARE_WITH_TIMEOUT(cachedThumbFiles(cache.path()), 60, 15000);
    }
    void warmup_addsOtherVideosOnlyWhenIdle()
    {
        QTemporaryDir dir, cache;
        QVERIFY(dir.isValid() && cache.isValid());
        QStringList paths;
        paths << QDir(dir.path()).filePath("a_clip.mp4");
        paths << makeImagePaths(dir.path(), 200);
        paths << QDir(dir.path()).filePath("z_clip.mp4");
        for (const QString &p : {paths.first(), paths.last()}) {
            QFile f(p);
            QVERIFY(f.open(QIODevice::WriteOnly));
        }

        ThumbnailPanel panel;
        panel.setDiskCache(true, cache.path());
        panel.setWarmupTimingForTesting(150, 0);
        panel.resize(220, 480);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        QSignalSpy spy(&panel, &ThumbnailPanel::videoThumbnailsWanted);
        panel.loadImages(paths);

        auto lastHasFarVideo = [&spy] {
            return !spy.isEmpty() && spy.last().at(1).toStringList().join('|').contains("z_clip");
        };

        // Nejdřív jen viditelné video, vzdálené ne…
        QTRY_VERIFY_WITH_TIMEOUT(!spy.isEmpty(), 5000);
        QVERIFY(!spy.first().at(1).toStringList().join('|').contains("z_clip"));
        // …v klidu se za něj přidá i zbytek (nízká priorita)…
        QTRY_VERIFY_WITH_TIMEOUT(lastHasFarVideo(), 8000);
        // …a jakmile uživatel něco udělá, zase jen viditelná.
        panel.setCurrentIndex(0);
        QTRY_VERIFY_WITH_TIMEOUT(!lastHasFarVideo(), 3000);
    }
    void warmup_waitsWhileViewerLoadsAnImage()
    {
        QTemporaryDir dir, cache;
        QVERIFY(dir.isValid() && cache.isValid());
        const QStringList paths = makeImagePaths(dir.path(), 40);

        ThumbnailPanel panel;
        panel.setDiskCache(true, cache.path());
        panel.setWarmupTimingForTesting(100, 0);
        panel.resize(220, 480);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.setViewerBusy(true);   // právě se načítá prohlížený obrázek
        panel.loadImages(paths);

        // I po uplynutí doby klidu zahřívání nezačne: prohlížení má přednost.
        QTest::qWait(1200);
        const int whileBusy = cachedThumbFiles(cache.path());
        QVERIFY2(whileBusy < 40, qPrintable(QStringLiteral("zahřáto %1 i přes busy").arg(whileBusy)));

        // Až prohlížeč skončí, po klidu naváže a dokončí.
        panel.setViewerBusy(false);
        QTRY_COMPARE_WITH_TIMEOUT(cachedThumbFiles(cache.path()), 40, 10000);
    }

    void warmup_videosComeOnlyAfterImagesAreCached()
    {
        QTemporaryDir dir, cache;
        QVERIFY(dir.isValid() && cache.isValid());
        QStringList paths;
        paths << QDir(dir.path()).filePath("a_clip.mp4");
        paths << makeImagePaths(dir.path(), 60);
        paths << QDir(dir.path()).filePath("z_clip.mp4");
        for (const QString &p : {paths.first(), paths.last()}) {
            QFile f(p);
            QVERIFY(f.open(QIODevice::WriteOnly));
        }

        ThumbnailPanel panel;
        panel.setDiskCache(true, cache.path());
        panel.setWarmupTimingForTesting(100, 20);   // obrázky trvají ~1 s
        panel.resize(220, 480);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        QSignalSpy spy(&panel, &ThumbnailPanel::videoThumbnailsWanted);
        panel.loadImages(paths);

        // Vzdálené video se objeví až POTÉ, co jsou v cache všechny obrázky…
        QTRY_VERIFY_WITH_TIMEOUT(
            !spy.isEmpty() && spy.last().at(1).toStringList().join('|').contains("z_clip"), 15000);
        QCOMPARE(cachedThumbFiles(cache.path()), 60);
        // …a viditelné video je v popředí (jedno), vzdálené v ocasu.
        QCOMPARE(spy.last().at(2).toInt(), 1);
    }
    // ── Postupné načítání složky ─────────────────────────────────────────────
    // Zpomalení "úložiště": worker po každé dávce (500 souborů) počká.

    void scan_showsPartialResultsBeforeTheScanFinishes()
    {
        writeConfigForRestore(QString(), false);   // bez obnovy složky, řazení podle jména
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        makeImagePaths(dir.path(), 1300);
        auto reset = qScopeGuard([] { FolderScanWorker::setStreamDelayForTesting(0); });
        FolderScanWorker::setStreamDelayForTesting(700);

        MainWindow window;
        window.show();
        window.openFile(QDir(dir.path()).filePath("img_0001.jpg"));

        auto *panel = window.findChild<ThumbnailPanel *>();
        QVERIFY(panel != nullptr);

        // Po první dávce je už co ukázat, i když sken ještě neskončil…
        QTRY_VERIFY_WITH_TIMEOUT(panel->count() >= 500, 5000);
        QVERIFY2(panel->count() < 1300, "seznam už je kompletní — dávky se neukázaly postupně");
        QVERIFY(statusMentions(window, QStringLiteral("Načítám složku")));

        // …a nakonec je seznam kompletní, seřazený podle jména, ukazatel zmizí.
        QTRY_COMPARE_WITH_TIMEOUT(panel->count(), 1300, 10000);
        // Dávky přicházejí v pořadí úložiště (nesetříděné); seřazený seznam
        // přijde až s dokončením skenu.
        const QString base = QDir(QFileInfo(dir.path()).canonicalFilePath()).filePath("img_%1.jpg");
        QTRY_COMPARE_WITH_TIMEOUT(panel->item(0)->data(Qt::UserRole).toString(),
                                  base.arg(1, 4, 10, QLatin1Char('0')), 10000);
        QCOMPARE(panel->item(1299)->data(Qt::UserRole).toString(),
                 base.arg(1300, 4, 10, QLatin1Char('0')));
        QTRY_VERIFY_WITH_TIMEOUT(!statusMentions(window, QStringLiteral("Načítám složku…")), 3000);
        window.close();
    }

    // Výpis složky a zahřívání cache jdou přes stejné síťové spojení — dokud
    // výpis běží, zahřívání stojí; po jeho skončení naváže.
    void warmup_waitsUntilTheScanIsFinished()
    {
        QTemporaryDir dir, cache;
        QVERIFY(dir.isValid() && cache.isValid());
        const QStringList paths = makeImagePaths(dir.path(), 80);

        ThumbnailPanel panel;
        panel.setDiskCache(true, cache.path());
        panel.setWarmupTimingForTesting(100, 0);
        panel.resize(220, 480);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.setScanRunning(true);
        panel.loadImages(paths);

        QTRY_VERIFY_WITH_TIMEOUT(!panel.iconAt(0).isNull(), 5000);
        QTest::qWait(1500);   // dost dlouho, aby se jinak rozběhlo zahřívání
        QVERIFY(cachedThumbFiles(cache.path()) < 80);

        panel.setScanRunning(false);
        QTRY_COMPARE_WITH_TIMEOUT(cachedThumbFiles(cache.path()), 80, 15000);
    }

    // Ukazatel ukládání miniatur do cache: běží → viditelný s rostoucím počtem
    // obrázků, po dokončení se schová.
    void warmupProgress_showsImagesWhileRunningAndHidesWhenDone()
    {
        QTemporaryDir dir, cache;
        QVERIFY(dir.isValid() && cache.isValid());
        const QStringList paths = makeImagePaths(dir.path(), 60);

        ThumbnailPanel panel;
        panel.setDiskCache(true, cache.path());
        panel.setWarmupTimingForTesting(100, 30);
        panel.setProgressTimingForTesting(0, 50);
        QList<ThumbnailPanel::WarmupProgress> seen;
        connect(&panel, &ThumbnailPanel::warmupProgressChanged, this,
                [&seen](const ThumbnailPanel::WarmupProgress &p) { seen.append(p); });
        panel.resize(220, 480);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.loadImages(paths);

        QTRY_VERIFY_WITH_TIMEOUT(!seen.isEmpty() && seen.last().visible && seen.last().imagesDone > 0, 10000);
        QCOMPARE(seen.last().imagesTotal, 60);
        QVERIFY(seen.last().imagesActive);
        QVERIFY(!seen.last().videosActive);   // žádná videa → žádné číslo pro videa
        QVERIFY(seen.last().imagesDone < 60);

        QTRY_COMPARE_WITH_TIMEOUT(cachedThumbFiles(cache.path()), 60, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!seen.last().visible, 5000);
        int lastDone = 0;                     // počet nikdy neklesá
        for (const auto &p : std::as_const(seen)) {
            if (p.visible) {
                QVERIFY(p.imagesDone >= lastDone);
                lastDone = p.imagesDone;
            }
        }
    }

    void warmupProgress_isNotShownWhenEverythingIsAlreadyCached()
    {
        QTemporaryDir dir, cache;
        QVERIFY(dir.isValid() && cache.isValid());
        const QStringList paths = makeImagePaths(dir.path(), 30);
        {   // první průchod naplní cache
            ThumbnailPanel first;
            first.setDiskCache(true, cache.path());
            first.setWarmupTimingForTesting(50, 0);
            first.resize(220, 480);
            first.show();
            QVERIFY(QTest::qWaitForWindowExposed(&first));
            first.loadImages(paths);
            QTRY_COMPARE_WITH_TIMEOUT(cachedThumbFiles(cache.path()), 30, 10000);
        }

        ThumbnailPanel panel;
        panel.setDiskCache(true, cache.path());
        panel.setWarmupTimingForTesting(50, 0);
        panel.setProgressTimingForTesting(1000, 50);   // výchozí prodleva: krátké zahřívání se neukáže
        bool everVisible = false;
        connect(&panel, &ThumbnailPanel::warmupProgressChanged, this,
                [&everVisible](const ThumbnailPanel::WarmupProgress &p) { everVisible |= p.visible; });
        panel.resize(220, 480);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.loadImages(paths);
        QTest::qWait(1500);
        QVERIFY(!everVisible);
    }

    void warmupProgress_countsVideosSeparatelyAndShowsPause()
    {
        QTemporaryDir dir, cache;
        QVERIFY(dir.isValid() && cache.isValid());
        QStringList paths = makeImagePaths(dir.path(), 5);
        for (const char *name : {"a.mp4", "b.mp4"}) {   // obsah nevadí, videa generuje jiný worker
            const QString path = QDir(dir.path()).filePath(QString::fromLatin1(name));
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            paths.append(path);
        }

        ThumbnailPanel panel;
        panel.setDiskCache(true, cache.path());
        panel.setWarmupTimingForTesting(50, 0, 150);
        panel.setProgressTimingForTesting(0, 50);
        ThumbnailPanel::WarmupProgress last;
        connect(&panel, &ThumbnailPanel::warmupProgressChanged, this,
                [&last](const ThumbnailPanel::WarmupProgress &p) { last = p; });
        panel.resize(220, 480);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.loadImages(paths);

        // Videa běží po obrázcích a mají vlastní počet (vyřízená hlásí generátor videí).
        QTRY_VERIFY2_WITH_TIMEOUT(last.visible && last.videosActive,
            qPrintable(QStringLiteral("visible=%1 paused=%2 images=%3 %4/%5 videos=%6 %7/%8 položek=%9")
                           .arg(last.visible).arg(last.paused).arg(last.imagesActive)
                           .arg(last.imagesDone).arg(last.imagesTotal).arg(last.videosActive)
                           .arg(last.videosDone).arg(last.videosTotal).arg(panel.count())
                           + QLatin1Char(' ') + panel.warmupStateForTesting()),
            30000);
        QCOMPARE(last.videosTotal, 2);
        QCOMPARE(last.videosDone, 0);
        QVERIFY(!last.paused);

        panel.noteVideoHandled(panel.generation(), paths.at(5));
        QTRY_COMPARE_WITH_TIMEOUT(last.videosDone, 1, 3000);
        QVERIFY(last.visible);

        // Prohlížeč něco načítá → zahřívání stojí a ukazatel to říká.
        panel.setViewerBusy(true);
        QTRY_VERIFY_WITH_TIMEOUT(last.paused, 3000);
        QVERIFY(last.visible);
        panel.setViewerBusy(false);

        panel.noteVideoHandled(panel.generation(), paths.at(6));
        QTRY_VERIFY_WITH_TIMEOUT(!last.visible, 3000);   // všechno hotovo → schová se
    }

    // Přizpůsobení obrázku oknu se nesmí zacyklit: změna zobrazení posuvníků mění
    // viewport → resizeEvent → nové přizpůsobení → posuvníky… Při určité
    // kombinaci velikosti okna a obrázku to dřív držel UI vlákno na 100 % CPU.
    void imageView_fitDoesNotLoopForAnyWindowSize()
    {
        QStringList bad;
        // Kombinace, která smyčku spustila při vývoji (4080×2296 v okně 1443×807).
        {
            QImage img(4080, 2296, QImage::Format_RGB32);
            img.fill(Qt::gray);
            pictureviewer::ImageView view;
            view.resize(1443, 807);
            view.show();
            QSignalSpy zoom(&view, &pictureviewer::ImageView::zoomChanged);
            view.setImage(img);
            QTest::qWait(300);
            QVERIFY2(zoom.count() < 20, qPrintable(QStringLiteral("%1 změn").arg(zoom.count())));
        }
        const QList<QSize> images = {{2256, 4000}, {4000, 2256}, {4080, 2296}, {1404, 1384}, {2944, 2208}, {900, 900}};
        for (const QSize &imageSize : images) {
            QImage img(imageSize, QImage::Format_RGB32);
            img.fill(Qt::gray);
            for (int width = 500; width <= 1500; width += 101) {
                for (int height = 400; height <= 1000; height += 67) {
                    pictureviewer::ImageView view;
                    view.resize(width, height);
                    view.show();
                    QSignalSpy zoom(&view, &pictureviewer::ImageView::zoomChanged);
                    view.setImage(img);
                    QTest::qWait(15);
                    const int afterSettle = zoom.count();
                    QTest::qWait(30);
                    if (zoom.count() - afterSettle > 3 || afterSettle > 40) {
                        bad << QStringLiteral("%1x%2 v okně %3x%4: %5 změn").arg(imageSize.width()).arg(imageSize.height())
                                   .arg(width).arg(height).arg(zoom.count());
                    }
                }
            }
        }
        QVERIFY2(bad.isEmpty(), qPrintable(bad.mid(0, 10).join("; ")));
    }

    // Vlastní fondy panelu nejsou globální — zavření okna na ně musí čekat
    // s limitem. Nečinný panel: hotovo hned; panel s bezprostředně rozjetými
    // workery: do limitu doběhnou (obrázky v testu jsou malé).
    void thumbnails_waitForWorkersReturnsWhenIdleAndAfterBurst()
    {
        QTemporaryDir dir, cache;
        QVERIFY(dir.isValid() && cache.isValid());
        const QStringList paths = makeImagePaths(dir.path(), 40);

        ThumbnailPanel panel;
        panel.setDiskCache(true, cache.path());
        panel.resize(220, 480);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        QVERIFY(panel.waitForWorkers(1000));   // nic neběží

        panel.loadImages(paths);
        QTRY_VERIFY_WITH_TIMEOUT(!panel.iconAt(0).isNull(), 5000);
        panel.shutdown();
        QVERIFY(panel.waitForWorkers(5000));
    }

    // Otevření souboru z JINÉ složky: do první dávky se zobrazuje soubor z nové
    // složky, ale index patří staré. D v tu chvíli nesmí smazat soubor staré
    // složky, který uživatel nevidí.
    void deleteWhileAnotherFolderIsOpening_doesNotTouchTheOldFolder()
    {
        writeConfigForDelete();
        QTemporaryDir oldDir, newDir;
        QVERIFY(oldDir.isValid() && newDir.isValid());
        makeImages(oldDir.path(), 3);
        makeImages(newDir.path(), 3);

        MainWindow window;
        window.show();
        window.openFile(QDir(oldDir.path()).filePath("img_1.jpg"));
        auto *panel = window.findChild<ThumbnailPanel *>();
        QVERIFY(panel != nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(panel->count(), 3, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!statusMentions(window, QStringLiteral("Načítám složku…")), 5000);

        // Hned (bez zpracování výsledku skenu) stisknout D.
        window.openFile(QDir(newDir.path()).filePath("img_2.jpg"));
        QTest::keyClick(&window, Qt::Key_D);

        QCOMPARE(jpgNames(oldDir.path()), (QStringList{"img_1.jpg", "img_2.jpg", "img_3.jpg"}));
        QVERIFY(!QDir(oldDir.path()).exists("Delete"));
        window.close();
    }

    // Reentrance: BatchProgress::step() mezi soubory volá processEvents(), takže
    // by se uprostřed hromadného mazání mohla zpracovat další klávesa D. Vnořené
    // mazání by pracovalo s už zastaralým indexem a smazalo by další, nevybraný
    // soubor. Za běhu dávky se souborové akce musí ignorovat.
    void batch_keysPressedDuringTheBatchAreIgnored()
    {
        writeConfigForDelete();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        makeImages(dir.path(), 8);
        auto reset = qScopeGuard([] { BatchProgress::setStepDelayForTesting(0); });
        BatchProgress::setStepDelayForTesting(120);

        MainWindow window;
        window.show();
        window.openFile(QDir(dir.path()).filePath("img_1.jpg"));
        auto *panel = window.findChild<ThumbnailPanel *>();
        QVERIFY(panel != nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(panel->count(), 8, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!statusMentions(window, QStringLiteral("Načítám složku…")), 5000);

        panel->clearSelection();
        for (int row : {1, 2}) {
            panel->item(row)->setSelected(true);
        }
        // Klávesa D přijde v druhém kroku dávky (v processEvents() uvnitř step()),
        // kdy z výběru zbyl jediný soubor — vnořené mazání by sáhlo na "aktuální"
        // (img_1), který vybraný není.
        QTimer::singleShot(170, &window, [&window] { QTest::keyClick(&window, Qt::Key_D); });
        QTest::keyClick(panel, Qt::Key_Delete);

        QTRY_COMPARE_WITH_TIMEOUT(panel->count(), 6, 5000);
        QTest::qWait(300);   // dojedou případné vnořené operace
        // Přesunuly se právě 2 označené soubory, nic navíc.
        QCOMPARE(jpgNames(QDir(dir.path()).filePath("Delete")),
                 (QStringList{"img_2.jpg", "img_3.jpg"}));
        QCOMPARE(jpgNames(dir.path()),
                 (QStringList{"img_1.jpg", "img_4.jpg", "img_5.jpg", "img_6.jpg", "img_7.jpg", "img_8.jpg"}));
        window.close();
    }

    // Stavový automat generátoru miniatur videí: rychlé opakované retarget()
    // (posouvání seznamu) nesmí video "ztratit" ani vyřídit dvakrát. POZOR: je to
    // kontrola účetnictví, ne důkaz opravy souběhu odložených a přímých volání
    // processNext() — ten vzniká až při miniaturách čtených z cache, které tu
    // nejsou (test bez ochrany v processNext() také prochází).
    void resizeDialog_fieldsSliderAndFormatStayInSync()
    {
        ResizeDialog dlg(QSize(4000, 3000), QStringLiteral("png"), true);
        auto spins = dlg.findChildren<QSpinBox *>();
        QCOMPARE(spins.size(), 2);
        QSpinBox *width = spins.at(0);
        QSpinBox *height = spins.at(1);
        auto *slider = dlg.findChildren<QSlider *>().at(0);

        slider->setValue(50);
        QCOMPARE(dlg.targetSize(), QSize(2000, 1500));

        width->setValue(1000);                       // poměr stran se drží
        QCOMPARE(height->value(), 750);
        QCOMPARE(slider->value(), 25);
        height->setValue(300);
        QCOMPARE(width->value(), 400);

        // Stejný formát: přepsání originálu je na výběr; jiný formát: jen nový soubor.
        auto button = [&](const QString &text) {
            for (QPushButton *b : dlg.findChildren<QPushButton *>()) {
                if (b->text().startsWith(text)) {
                    return b;
                }
            }
            return static_cast<QPushButton *>(nullptr);
        };
        dlg.show();
        QVERIFY(dlg.keepsFormat());
        QVERIFY(button(QStringLiteral("Přepsat"))->isVisible());
        auto *combo = dlg.findChild<QComboBox *>();
        combo->setCurrentIndex(1);
        QVERIFY(!dlg.keepsFormat());
        QVERIFY(!button(QStringLiteral("Přepsat"))->isVisible());

        // Příliš velký výsledek zablokuje ukládání.
        combo->setCurrentIndex(0);
        width->setValue(30000);
        QVERIFY(!button(QStringLiteral("Uložit"))->isEnabled());
    }

    void videoWorker_everyVideoIsHandledOnceDespiteRepeatedRetargeting()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QStringList paths;
        for (int i = 1; i <= 4; ++i) {
            const QString path = QDir(dir.path()).filePath(QStringLiteral("v%1.mp4").arg(i));
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));   // prázdný soubor — přehrávač ho odmítne
            paths.append(path);
        }

        VideoThumbnailWorker::setLoadTimeoutForTesting(600);   // prázdná videa jen čekají na timeout
        const auto restoreTimeout = qScopeGuard([] { VideoThumbnailWorker::setLoadTimeoutForTesting(15000); });
        VideoThumbnailWorker worker(false, QString());
        QSignalSpy handled(&worker, &VideoThumbnailWorker::videoHandled);
        worker.retarget(paths, 1, 4);
        worker.retarget(paths, 1, 4);
        QTest::qWait(10);
        worker.retarget(paths.mid(1), 1, 3);
        worker.retarget(paths, 1, 4);

        QTRY_VERIFY_WITH_TIMEOUT(handled.count() >= 4, 90000);
        QTest::qWait(500);   // případné duplicity by dorazily
        QSet<QString> seen;
        for (const auto &args : handled) {
            seen.insert(args.at(1).toString());
        }
        QCOMPARE(handled.count(), 4);
        QCOMPARE(seen.size(), 4);
    }

    void imageLoader_prefetchWaitsWhilePaused()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QStringList paths = makeImagePaths(dir.path(), 2);

        ImageLoader loader;
        QSignalSpy ready(&loader, &ImageLoader::imageReady);
        loader.setPrefetchPaused(true);
        loader.prefetch(paths);
        QTest::qWait(400);
        QCOMPARE(ready.count(), 0);

        loader.setPrefetchPaused(false);
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 2, 5000);
    }

    // Vlákno zaseknuté v (síťovém) čtení nejde přerušit — zavření okna na něj
    // nesmí čekat celou dobu, jen omezený limit.
    void shutdown_doesNotWaitForStuckWorkersForever()
    {
        writeConfigForRestore(QString(), false);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        makeImagePaths(dir.path(), 600);
        auto reset = qScopeGuard([] { FolderScanWorker::setStreamDelayForTesting(0); });
        FolderScanWorker::setStreamDelayForTesting(7000);   // první dávka „visí“ 7 s

        MainWindow window;
        window.show();
        window.openFile(QDir(dir.path()).filePath("img_0001.jpg"));
        auto *panel = window.findChild<ThumbnailPanel *>();
        QVERIFY(panel != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(panel->count() >= 500, 5000);

        QElapsedTimer timer;
        timer.start();
        window.close();
        QVERIFY2(timer.elapsed() < 5500, qPrintable(QStringLiteral("zavření trvalo %1 ms").arg(timer.elapsed())));
        QVERIFY(window.shutdownTimedOut());

        // Zaseknuté vlákno doběhne samo — ať neovlivní další testy.
        QThreadPool::globalInstance()->waitForDone(15000);
    }

    void scan_escapeCancelsTheScanInsteadOfClosingTheApp()
    {
        writeConfigForRestore(QString(), false);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        makeImagePaths(dir.path(), 1300);
        auto reset = qScopeGuard([] { FolderScanWorker::setStreamDelayForTesting(0); });
        FolderScanWorker::setStreamDelayForTesting(1000);

        MainWindow window;
        window.show();
        window.openFile(QDir(dir.path()).filePath("img_0001.jpg"));

        auto *panel = window.findChild<ThumbnailPanel *>();
        QVERIFY(panel != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(panel->count() >= 500, 5000);

        QTest::keyClick(&window, Qt::Key_Escape);

        // Načítání se přerušilo (okno zůstalo otevřené) a seznam už neroste.
        QVERIFY(window.isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(statusMentions(window, QStringLiteral("zrušeno")), 3000);
        const int atCancel = panel->count();
        QTest::qWait(2500);   // dost času, aby dorazily zbylé dávky, kdyby se nezrušily
        QCOMPARE(panel->count(), atCancel);
        QVERIFY(atCancel < 1300);
        QVERIFY(window.isVisible());
    }

    // Dvě rychlá přepnutí složky a Esc: seznam zůstal z první, tak musí zůstat
    // i aktuální složka — jinak by F5 a mazání složky pracovaly s jinou.
    void scan_cancelAfterTwoQuickSwitchesReturnsToTheShownFolder()
    {
        writeConfigForRestore(QString(), false);
        QTemporaryDir root;
        for (const QString name : {"A", "B", "C"}) {
            QVERIFY(QDir(root.path()).mkdir(name));
        }
        makeImages(root.filePath("A"), 3);
        makeImages(root.filePath("B"), 4);
        makeImages(root.filePath("C"), 5);
        MainWindow window;
        window.show();
        window.openFile(root.filePath("A/img_1.jpg"));
        auto *panel = window.findChild<ThumbnailPanel *>();
        QTRY_COMPARE(panel->count(), 3);
        QTest::qWait(300);

        for (const QString name : {"B", "C"}) {
            QMimeData mime;
            mime.setUrls({QUrl::fromLocalFile(root.filePath(name))});
            QDropEvent drop(QPointF(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&window, &drop);
        }
        QTest::keyClick(&window, Qt::Key_Escape);
        QVERIFY(statusMentions(window, QStringLiteral("zrušeno")) || panel->count() == 3);
        QTest::keyClick(&window, Qt::Key_F5);
        QTest::qWait(500);
        QCOMPARE(panel->count(), 3);
        window.close();
    }

    // Nečitelné PDF nesmí zastavit listování ani nechat na ploše předchozí obrázek.
    void brokenPdf_doesNotBlockBrowsing()
    {
        writeConfigForBatch(false);
        QTemporaryDir dir;
        saveColor(dir.filePath("a.jpg"), Qt::red);
        saveColor(dir.filePath("b.jpg"), Qt::green);
        writeDummy(dir.filePath("c.pdf"));
        saveColor(dir.filePath("d.jpg"), Qt::blue);
        MainWindow window;
        window.show();
        window.openFile(dir.filePath("b.jpg"));
        auto *panel = window.findChild<ThumbnailPanel *>();
        auto *view = window.findChild<ImageView *>();
        QTRY_COMPARE(panel->count(), 4);
        QTRY_COMPARE(panel->currentRow(), 1);
        QTest::qWait(300);
        QTest::keyClick(&window, Qt::Key_Right);
        QCOMPARE(panel->currentRow(), 2);
        QVERIFY(view->displayedImage().isNull());
        QTest::qWait(200);
        QVERIFY(statusMentions(window, "Nepodařilo se načíst"));
        QTest::keyClick(&window, Qt::Key_Right);
        QCOMPARE(panel->currentRow(), 3);
        window.close();
    }

    // Výsledek hromadné operace nesmí hned přepsat metadata dalšího souboru.
    void status_batchResultStaysVisible()
    {
        writeConfigForDelete();
        QTemporaryDir dir;
        makeImages(dir.path(), 5);
        MainWindow window;
        window.show();
        window.openFile(dir.filePath("img_1.jpg"));
        auto *panel = window.findChild<ThumbnailPanel *>();
        QTRY_COMPARE(panel->count(), 5);
        QTest::qWait(300);
        panel->item(0)->setSelected(true);
        panel->item(1)->setSelected(true);
        QTest::keyClick(&window, Qt::Key_D);
        QTest::qWait(400);
        QVERIFY(statusMentions(window, "Přesunuto do Delete 2"));
        window.close();
    }

    // Úprava provedená během F5 na pomalém úložišti se nesmí zahodit.
    void scan_editMadeDuringReloadSurvives()
    {
        writeConfigForBatch(false);
        QTemporaryDir dir;
        saveColor(dir.filePath("a.png"), Qt::red, QSize(80, 40));
        saveColor(dir.filePath("b.png"), Qt::red, QSize(80, 40));
        MainWindow window;
        window.show();
        window.openFile(dir.filePath("a.png"));
        auto *view = window.findChild<ImageView *>();
        auto *panel = window.findChild<ThumbnailPanel *>();
        QTRY_COMPARE(panel->count(), 2);
        QTRY_COMPARE(view->displayedImage().size(), QSize(80, 40));
        QTest::qWait(300);
        actionByToolTip(window, "Znovu načíst složku")->trigger();
        view->rotateLeft();
        QTest::qWait(500);
        QCOMPARE(view->displayedImage().size(), QSize(40, 80));
        QCOMPARE(panel->currentRow(), 0);
        clickMessageBoxButtonSoon("&Yes", 200);
        window.close();
    }

    // Esc během krátké prodlevy před dalším videem: nic nesmí začít hrát skrytě.
    void video_escapeBeforeTheNextOneStartsReallyStops()
    {
        writeConfigForBatch(false);
        QTemporaryDir dir;
        writeDummy(dir.filePath("1.mp4"));
        writeDummy(dir.filePath("2.mp4"));
        MainWindow window;
        window.show();
        window.openFile(dir.filePath("1.mp4"));
        QTRY_COMPARE(window.findChild<ThumbnailPanel *>()->count(), 2);
        QTest::qWait(50);
        auto *player = window.findChild<VideoPlayer *>();
        QMetaObject::invokeMethod(&window, "showNextImage", Qt::DirectConnection);
        player->stopPlayback();
        QSignalSpy retries(player, &VideoPlayer::playbackRetryStarted);
        QSignalSpy errors(player, &VideoPlayer::playbackError);
        QTest::qWait(500);
        QCOMPARE(retries.count() + errors.count(), 0);   // o přehrání se nic nepokusilo
        window.close();
    }

    void thumbnails_renameWhileGeneratingIsRetried()
    {
        QTemporaryDir dir;
        saveColor(dir.filePath("a.png"), Qt::red);
        ThumbnailPanel panel;
        panel.resize(300, 400);
        panel.show();
        panel.loadImages({dir.filePath("a.png")});
        QTest::qWait(0);
        QVERIFY(QFile::rename(dir.filePath("a.png"), dir.filePath("b.png")));
        panel.updateImagePath(dir.filePath("a.png"), dir.filePath("b.png"));
        QTRY_VERIFY_WITH_TIMEOUT(!panel.iconAt(0).isNull(), 5000);
    }

    void scan_appendImagesKeepsWhatWasAlreadyThere()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QStringList paths = makeImagePaths(dir.path(), 120);

        ThumbnailPanel panel;
        panel.resize(220, 480);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.loadImages(paths.mid(0, 60));
        QTRY_VERIFY_WITH_TIMEOUT(!panel.iconAt(0).isNull(), 5000);
        const int generation = panel.generation();

        panel.appendImages(paths.mid(60));
        QCOMPARE(panel.count(), 120);
        QCOMPARE(panel.generation(), generation);   // přidání neruší rozdělanou práci
        QVERIFY(!panel.iconAt(0).isNull());          // dosavadní miniatura zůstala
        QCOMPARE(panel.item(119)->data(Qt::UserRole).toString(), paths.last());
    }
    // ── Hromadné operace: páry z paměti, průběh se zrušením, varování ─────────
    void batch_deleteMovesPairsTogether()
    {
        writeConfigForBatch(/*companions*/ true);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        // 30 samotných obrázků nahoře (a_*) a 6 dvojic obrázek+video dole (z_*),
        // ať videa nejsou vidět a nespouští generátor miniatur.
        for (int i = 1; i <= 30; ++i) {
            QImage img(16, 16, QImage::Format_RGB32);
            img.fill(Qt::red);
            img.save(QDir(dir.path()).filePath(QStringLiteral("a_%1.jpg").arg(i, 2, 10, QLatin1Char('0'))), "JPEG");
        }
        for (int i = 1; i <= 6; ++i) {
            QImage img(16, 16, QImage::Format_RGB32);
            img.fill(Qt::blue);
            img.save(QDir(dir.path()).filePath(QStringLiteral("z_%1.jpg").arg(i)), "JPEG");
            QFile f(QDir(dir.path()).filePath(QStringLiteral("z_%1.mp4").arg(i)));
            QVERIFY(f.open(QIODevice::WriteOnly));
        }

        MainWindow window;
        window.show();
        window.openFile(QDir(dir.path()).filePath("a_01.jpg"));
        auto *panel = window.findChild<ThumbnailPanel *>();
        QVERIFY(panel != nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(panel->count(), 42, 8000);
        QTRY_VERIFY_WITH_TIMEOUT(!statusMentions(window, QStringLiteral("Načítám složku…")), 5000);

        // Označit tři z dvojic (jejich .jpg) — s nimi se musí přesunout i videa.
        panel->clearSelection();
        int selected = 0;
        for (int row = 0; row < panel->count(); ++row) {
            const QString name = QFileInfo(panel->item(row)->data(Qt::UserRole).toString()).fileName();
            if (name == "z_1.jpg" || name == "z_2.jpg" || name == "z_3.jpg") {
                panel->item(row)->setSelected(true);
                ++selected;
            }
        }
        QCOMPARE(selected, 3);
        QTest::keyClick(panel, Qt::Key_Delete);

        const QString deleted = QDir(dir.path()).filePath("Delete");
        QTRY_COMPARE_WITH_TIMEOUT(QDir(deleted).entryList(QDir::Files, QDir::Name),
            (QStringList{"z_1.jpg", "z_1.mp4", "z_2.jpg", "z_2.mp4", "z_3.jpg", "z_3.mp4"}), 8000);
        // ostatní dvojice zůstaly
        QVERIFY(QFile::exists(QDir(dir.path()).filePath("z_4.mp4")));
        QVERIFY(QFile::exists(QDir(dir.path()).filePath("z_4.jpg")));
        window.close();
    }

    // „Uložit jako“ uloží obrázek, nad kterým se otevřelo — ne ten, který mezitím
    // pod dialogem zobrazilo něco jiného.
    void saveAs_savesThePictureItWasOpenedOn()
    {
        writeConfigForBatch(false);
        QTemporaryDir dir;
        saveColor(dir.filePath("a.png"), Qt::blue);
        saveColor(dir.filePath("b.png"), Qt::red);
        MainWindow window;
        window.show();
        window.openFile(dir.filePath("a.png"));
        auto *panel = window.findChild<ThumbnailPanel *>();
        QTRY_COMPARE(panel->count(), 2);
        QAction *saveAs = actionByToolTip(window, QStringLiteral("Uložit jako nový soubor"));
        QTRY_VERIFY(saveAs->isEnabled());
        QTest::qWait(200);
        QTimer::singleShot(200, &window, [&window] {
            QMetaObject::invokeMethod(&window, "showNextImage", Qt::DirectConnection);
        });
        clickDialogButtonSoon(QStringLiteral("Stejné umístění jako originál"), 700);
        saveAs->trigger();
        const QImage saved(dir.filePath("a.jpg"));
        QVERIFY(!saved.isNull());
        QVERIFY(saved.pixelColor(5, 5).blue() > 200);
        window.close();
    }

    // Storno platí pro celou sadu, i když jsou páry také označené.
    void batch_cancelledSetStaysWhole()
    {
        writeConfigForBatch(true);
        QTemporaryDir dir;
        saveColor(dir.filePath("IMG.jpg"), Qt::blue);
        writeDummy(dir.filePath("IMG.mov"));
        writeDummy(dir.filePath("IMG.mp4"));
        saveColor(dir.filePath("z.jpg"), Qt::red);
        MainWindow window;
        window.show();
        window.openFile(dir.filePath("z.jpg"));
        auto *panel = window.findChild<ThumbnailPanel *>();
        QTRY_COMPARE(panel->count(), 4);
        QTest::qWait(300);
        panel->clearSelection();
        for (int i = 0; i < 3; ++i) {
            panel->item(i)->setSelected(true);
        }
        clickDialogButtonSoon(QStringLiteral("Storno"), 300);
        QTest::keyClick(panel, Qt::Key_D);
        QTest::qWait(200);
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files).size(), 4);
        window.close();
    }

    // Už přesunutý pár se nesmí hlásit jako kolize jména.
    void batch_movedPairIsNotTakenAgain()
    {
        writeConfigForBatch(true);
        QTemporaryDir dir;
        saveColor(dir.filePath("IMG.jpg"), Qt::blue);
        writeDummy(dir.filePath("IMG.mov"));
        saveColor(dir.filePath("IMG.png"), Qt::blue);
        saveColor(dir.filePath("z.jpg"), Qt::red);
        MainWindow window;
        window.show();
        window.openFile(dir.filePath("z.jpg"));
        auto *panel = window.findChild<ThumbnailPanel *>();
        QTRY_COMPARE(panel->count(), 4);
        QTest::qWait(300);
        panel->clearSelection();
        for (int i = 0; i < 3; ++i) {
            panel->item(i)->setSelected(true);
        }
        QTest::keyClick(panel, Qt::Key_D);
        QTest::qWait(200);
        QCOMPARE(QDir(dir.filePath("Delete")).entryList(QDir::Files, QDir::Name),
                 (QStringList{"IMG.jpg", "IMG.mov", "IMG.png"}));
        window.close();
    }

    // Sken prázdné složky doběhne pod potvrzovacím dialogem (dřív pád).
    void delete_survivesScanFinishingUnderTheDialog()
    {
        writeConfigForDelete();
        setProfileValue("Výchozí", "FileHandling/ask_confirmation_delete", true);
        QTemporaryDir dir;
        QTemporaryDir empty;
        makeImages(dir.path(), 3);
        MainWindow window;
        window.show();
        window.openFile(dir.filePath("img_1.jpg"));
        auto *panel = window.findChild<ThumbnailPanel *>();
        QTRY_COMPARE(panel->count(), 3);
        QTest::qWait(300);
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(empty.path())});
        QDropEvent drop(QPointF(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&window, &drop);
        clickMessageBoxButtonSoon(QStringLiteral("&Yes"), 500);
        QTest::keyClick(&window, Qt::Key_D);
        QTest::qWait(100);
        QVERIFY(window.isVisible());
        window.close();
    }

    // Mazání z mřížky Galerie: maže zvýrazněný soubor a v mřížce zůstane.
    void gallery_deleteStaysInTheGrid()
    {
        writeConfigForDelete();
        setProfileValue("Výchozí", "UI/layout", "gallery");
        QTemporaryDir dir;
        makeImages(dir.path(), 6);
        MainWindow window;
        window.show();
        window.openFile(dir.filePath("img_1.jpg"));
        auto *panel = window.findChild<ThumbnailPanel *>();
        QTRY_COMPARE(panel->count(), 6);
        QTest::qWait(300);
        auto *stack = qobject_cast<QStackedWidget *>(panel->parentWidget());
        QVERIFY(stack != nullptr);
        QTest::keyClick(&window, Qt::Key_Escape);   // z obrázku do mřížky
        QCOMPARE(stack->currentWidget(), panel);
        panel->setCurrentRow(4);
        QTest::keyClick(&window, Qt::Key_D);
        QTest::qWait(200);
        QCOMPARE(jpgNames(dir.filePath("Delete")), QStringList{"img_5.jpg"});
        QCOMPARE(stack->currentWidget(), panel);
        QCOMPARE(panel->currentRow(), 4);
        window.close();
    }

    // ⌘D / Ctrl+D není D.
    void keys_lettersWithModifiersDoNothing()
    {
        writeConfigForDelete();
        QTemporaryDir dir;
        makeImages(dir.path(), 2);
        MainWindow window;
        window.show();
        window.openFile(dir.filePath("img_1.jpg"));
        QTRY_COMPARE(window.findChild<ThumbnailPanel *>()->count(), 2);
        QTest::qWait(200);
        for (const auto modifier : {Qt::ControlModifier, Qt::MetaModifier, Qt::AltModifier}) {
            QKeyEvent press(QEvent::KeyPress, Qt::Key_D, modifier, QStringLiteral("d"));
            QCoreApplication::sendEvent(&window, &press);
        }
        QCOMPARE(jpgNames(dir.path()).size(), 2);
        window.close();
    }

    // Video puštěné nad snímkem obrazovky by z něj po návratu udělalo „obrázek“
    // a Uložit by přepsalo cizí originál.
    void capture_videoCannotTurnItIntoTheOriginal()
    {
        writeConfigForBatch(false);
        QTemporaryDir dir;
        saveColor(dir.filePath("a.png"), Qt::blue);
        writeDummy(dir.filePath("a.mp4"));
        MainWindow window;
        window.show();
        window.openFile(dir.filePath("a.png"));
        auto *view = window.findChild<ImageView *>();
        QTRY_COMPARE(view->displayedImage().size(), QSize(64, 64));
        QTest::qWait(300);
        QImage capture(50, 40, QImage::Format_RGB32);
        capture.fill(Qt::red);
        view->setImage(capture);
        emit view->imageModified();
        emit view->detachedFromSourceFile();
        QAction *save = actionByToolTip(window, QStringLiteral("přepsat originál"));
        QVERIFY(!save->isEnabled());
        QTest::keyClick(&window, Qt::Key_G);
        QTest::qWait(100);
        QCOMPARE(window.findChild<QStackedWidget *>()->currentWidget(), view);
        window.findChild<VideoPlayer *>()->stopPlayback();
        QVERIFY(!save->isEnabled());
        emit view->detachedFromSourceFile();
        clickMessageBoxButtonSoon(QStringLiteral("&Yes"), 200);
        window.close();
    }

    void fullscreen_quittingKeepsTheNormalLayout()
    {
        {
            MainWindow window;
            window.show();
            QTest::qWait(100);
            QTest::keyClick(&window, Qt::Key_F);
            QTRY_VERIFY(window.isFullScreen());
            window.close();
        }
        MainWindow window;
        window.show();
        QTest::qWait(100);
        QVERIFY(!window.isFullScreen());
        QVERIFY(window.findChild<QToolBar *>("mainToolbar")->isVisible());
        QVERIFY(window.findChild<QDockWidget *>("thumbnailDock")->isVisible());
        window.close();
    }

    void profiles_switchUpdatesOptionsAndRefusesDeletedOnes()
    {
        const QString config = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        QDir().mkpath(config);
        {
            QSettings profiles(config + "/profiles.ini", QSettings::IniFormat);
            profiles.setValue("Profiles/names", QStringList{"A", "B", "C"});
            profiles.setValue("General/active", "A");
        }
        // Smazání souboru nestačí — QSettings si ho v rámci procesu pamatuje.
        auto forgetProfiles = qScopeGuard([config] {
            QSettings(config + "/profiles.ini", QSettings::IniFormat).clear();
        });
        setProfileValue("A", "View/shrink_to_fit_enabled", true);
        setProfileValue("B", "View/shrink_to_fit_enabled", false);
        setProfileValue("C", "View/shrink_to_fit_enabled", true);
        MainWindow window;
        window.show();
        auto trigger = [&window](const QString &name) {
            for (QAction *action : window.findChildren<QAction *>()) {
                if (action->text() == name) {
                    action->trigger();
                    return;
                }
            }
            QFAIL("chybí profil v nabídce");
        };
        auto *shrink = window.findChildren<QCheckBox *>().first();
        QVERIFY(shrink->isChecked());
        trigger("B");
        QVERIFY(!shrink->isChecked());

        QVERIFY(ProfileManager(config).deleteProfile("C"));   // jiné okno aplikace
        trigger("C");
        QVERIFY(!QFile::exists(config + "/profiles/C"));
        QVERIFY(statusMentions(window, "už neexistuje"));
        window.close();
    }

    void favourites_twoInstancesKeepBothFolders()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("config.ini");
        SettingsManager first(path);
        SettingsManager second(path);
        first.favoriteFolders();
        second.favoriteFolders();
        QVERIFY(first.addFavoriteFolder("/one", "#111111"));
        QVERIFY(second.addFavoriteFolder("/two", "#222222"));
        SettingsManager check(path);
        QCOMPARE(check.favoriteFolders(), (QStringList{"/one", "/two"}));
        QCOMPARE(check.favoriteFolderColors(), (QStringList{"#111111", "#222222"}));
    }

    void folderDeleteDialog_enterDoesNotDelete()
    {
        FolderDeleteConfirmDialog dialog("/x", {"a.jpg"});
        dialog.show();
        QTest::keyClick(&dialog, Qt::Key_Return);
        QVERIFY(!dialog.isVisible());
        QVERIFY(!dialog.confirmed());
        CompanionActionDialog companions("a.jpg", {"a.mov", "a.mp4"}, "smazat", /*cancelByDefault=*/true);
        companions.show();
        QTest::keyClick(&companions, Qt::Key_Return);
        QCOMPARE(companions.choice(), CompanionActionDialog::Choice::Cancel);
    }

    // Poškozená stránka PDF nesmí zastavit listování.
    void pdf_brokenPageDoesNotBlockPaging()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("broken.pdf");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QByteArray pdf("%PDF-1.4\n");
        QList<qsizetype> offsets;
        for (const char *object : {"<</Type/Catalog/Pages 2 0 R>>",
                                   "<</Type/Pages/Count 3/Kids[3 0 R 9 0 R 4 0 R]>>",
                                   "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 200]>>",
                                   "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 200]>>"}) {
            offsets.append(pdf.size());
            pdf += QByteArray::number(offsets.size()) + " 0 obj" + object + "endobj\n";
        }
        const qsizetype xref = pdf.size();
        pdf += "xref\n0 5\n0000000000 65535 f \n";
        for (const qsizetype offset : offsets) {
            pdf += QByteArray::number(offset).rightJustified(10, '0') + " 00000 n \n";
        }
        pdf += "trailer<</Size 5/Root 1 0 R>>\nstartxref\n" + QByteArray::number(xref) + "\n%%EOF";
        file.write(pdf);
        file.close();

        ImageView view;
        view.resize(400, 400);
        QVERIFY(view.loadPdf(path));
        QCOMPARE(view.pdfPageCount(), 3);
        QVERIFY(view.nextPage());
        QCOMPARE(view.currentPdfPage(), 1);
        QVERIFY(view.nextPage());
        QCOMPARE(view.currentPdfPage(), 2);
    }

    void batch_cancelStopsTheOperationHalfway()
    {
        writeConfigForBatch(false);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        makeImagePaths(dir.path(), 40);
        auto reset = qScopeGuard([] { BatchProgress::setStepDelayForTesting(0); });

        MainWindow window;
        window.show();
        window.openFile(QDir(dir.path()).filePath("img_0001.jpg"));
        auto *panel = window.findChild<ThumbnailPanel *>();
        QVERIFY(panel != nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(panel->count(), 40, 8000);
        QTRY_VERIFY_WITH_TIMEOUT(!statusMentions(window, QStringLiteral("Načítám složku…")), 5000);

        panel->clearSelection();
        for (int row = 0; row < 30; ++row) {
            panel->item(row)->setSelected(true);
        }
        BatchProgress::setStepDelayForTesting(120);   // pomalé úložiště
        cancelProgressDialogSoon(700);                // uživatel klikne na Zrušit
        QTest::keyClick(panel, Qt::Key_Delete);

        const QString deleted = QDir(dir.path()).filePath("Delete");
        const int moved = QDir(deleted).entryList(QDir::Files).size();
        QVERIFY2(moved > 0 && moved < 30,
                 qPrintable(QStringLiteral("přesunuto %1 z 30").arg(moved)));
        QCOMPARE(QDir(dir.path()).entryList({"*.jpg"}, QDir::Files).size(), 40 - moved);
        QVERIFY(statusMentions(window, QStringLiteral("Přerušeno")));
        window.close();
    }

    void batch_warnsWhileTheFolderIsStillLoading()
    {
        writeConfigForBatch(false);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        makeImagePaths(dir.path(), 1300);
        auto reset = qScopeGuard([] { FolderScanWorker::setStreamDelayForTesting(0); });
        FolderScanWorker::setStreamDelayForTesting(1500);

        MainWindow window;
        window.show();
        window.openFile(QDir(dir.path()).filePath("img_0001.jpg"));
        auto *panel = window.findChild<ThumbnailPanel *>();
        QVERIFY(panel != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(panel->count() >= 500, 6000);
        QVERIFY(statusMentions(window, QStringLiteral("Načítám složku")));   // načítání ještě běží

        QMetaObject::invokeMethod(panel, "imageSelected", Q_ARG(int, 0));   // aktuální soubor
        auto selectTwo = [&] {
            panel->clearSelection();
            panel->item(0)->setSelected(true);
            panel->item(1)->setSelected(true);
        };
        const QString deleted = QDir(dir.path()).filePath("Delete");

        // Zrušit → nic se nesmaže.
        selectTwo();
        clickMessageBoxButtonSoon(QStringLiteral("Zrušit"), 300);
        QTest::keyClick(panel, Qt::Key_Delete);
        QVERIFY(!QDir(deleted).exists() || QDir(deleted).entryList(QDir::Files).isEmpty());
        QCOMPARE(QDir(dir.path()).entryList({"*.jpg"}, QDir::Files).size(), 1300);

        // Pokračovat → smaže se.
        selectTwo();
        clickMessageBoxButtonSoon(QStringLiteral("Pokračovat"), 300);
        QTest::keyClick(panel, Qt::Key_Delete);
        QTRY_COMPARE_WITH_TIMEOUT(QDir(deleted).entryList(QDir::Files).size(), 2, 5000);
        window.close();
    }
    // Důkaz, že se páry berou ze seznamu v aplikaci, ne z disku (na síťovém
    // úložišti stál dotaz na disk ~30 síťových volání na soubor): video, které
    // se na disku objevilo AŽ PO dokončení načtení, seznam nezná, takže se s
    // obrázkem nepřesune. Je to vědomý kompromis — F5 seznam obnoví.
    void batch_pairsComeFromTheListNotFromTheDisk()
    {
        writeConfigForBatch(/*companions*/ true);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        makeImagePaths(dir.path(), 5);

        MainWindow window;
        window.show();
        window.openFile(QDir(dir.path()).filePath("img_0001.jpg"));
        auto *panel = window.findChild<ThumbnailPanel *>();
        QVERIFY(panel != nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(panel->count(), 5, 8000);
        QTRY_VERIFY_WITH_TIMEOUT(!statusMentions(window, QStringLiteral("Načítám složku…")), 5000);

        // "Nové" video k img_0001 přibude na disk až teď.
        QFile late(QDir(dir.path()).filePath("img_0001.mp4"));
        QVERIFY(late.open(QIODevice::WriteOnly));
        late.close();

        QMetaObject::invokeMethod(panel, "imageSelected", Q_ARG(int, 0));
        panel->clearSelection();
        panel->item(0)->setSelected(true);
        panel->item(1)->setSelected(true);
        QTest::keyClick(panel, Qt::Key_Delete);

        const QString deleted = QDir(dir.path()).filePath("Delete");
        QTRY_COMPARE_WITH_TIMEOUT(QDir(deleted).entryList(QDir::Files, QDir::Name),
                                  (QStringList{"img_0001.jpg", "img_0002.jpg"}), 5000);
        QVERIFY(QFile::exists(QDir(dir.path()).filePath("img_0001.mp4")));   // pár z disku se nehledal
        window.close();
    }
};

// Vlastní main místo QTEST_MAIN: aplikace s argumentem neobnovuje poslední složku
// (čeká soubor z Finderu), takže test spuštěný jménem by se choval jinak.
int main(int argc, char *argv[])
{
    int appArgc = 1;
    QApplication app(appArgc, argv);
    TestGuiStartup test;
    return QTest::qExec(&test, argc, argv);
}
#include "test_gui_startup.moc"
