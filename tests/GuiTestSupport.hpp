#pragma once

// Společný základ testů okna: pomocné funkce a spouštění. Nový test = nový soubor
// tests/gui_<téma>.cpp (CMake ho najde sám) zakončený:
//
//     PV_GUI_TEST_MAIN(TestNeco)
//     #include "gui_neco.moc"
//
// Třída musí v initTestCase() zavolat setupTestConfig() a v init() i
// cleanupTestCase() removeTestConfig().

#include <QtTest>

#include <QApplication>
#include <QMetaMethod>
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

inline void writeConfigForDelete()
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

inline QStringList makeImages(const QString &dir, int count)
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

inline QStringList jpgNames(const QString &dir)
{
    return QDir(dir).entryList({QStringLiteral("*.jpg")}, QDir::Files, QDir::Name);
}

// Zapamatovaná poslední složka + zapnutý navigační toolbar (kvůli sondě).
inline void writeConfigForRestore(const QString &folder, bool remember)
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

inline bool statusMentions(const QWidget &window, const QString &needle)
{
    for (const QLabel *label : window.findChildren<QLabel *>()) {
        if (label->isVisible() && label->text().contains(needle)) {
            return true;
        }
    }
    return false;
}

inline QStringList makeImagePaths(const QString &dir, int count)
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

inline int cachedThumbFiles(const QString &cacheDir)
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
inline void clickMessageBoxButtonSoon(const QString &text, int delayMs)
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
inline void cancelProgressDialogSoon(int delayMs)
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

inline void writeConfigForBatch(bool companions)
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
inline void clickDialogButtonSoon(const QString &text, int delayMs)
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

inline void saveColor(const QString &path, Qt::GlobalColor color, const QSize &size = QSize(64, 64))
{
    QImage image(size, QImage::Format_RGB32);
    image.fill(color);
    QVERIFY(image.save(path));
}

inline void writeDummy(const QString &path)
{
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("x");
}

inline QAction *actionByToolTip(const QWidget &window, const QString &text)
{
    for (QAction *action : window.findChildren<QAction *>()) {
        if (action->toolTip().contains(text)) {
            return action;
        }
    }
    return nullptr;
}

inline void setProfileValue(const QString &profile, const QString &key, const QVariant &value)
{
    const QString path = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
                         + "/profiles/" + profile + "/config.ini";
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSettings(path, QSettings::IniFormat).setValue(key, value);
}

inline int loadedThumbnails(const ThumbnailPanel &panel)
{
    int n = 0;
    for (int i = 0; i < panel.count(); ++i) {
        if (!panel.iconAt(i).isNull()) {
            ++n;
        }
    }
    return n;
}


// Smaže testovací konfiguraci a cache miniatur (hotové miniatury z minulého běhu
// mění pořadí událostí). Pojistka proti smazání něčeho jiného: jen cesty se
// jménem testovacího programu.
inline void removeTestConfig()
{
    for (const auto location : {QStandardPaths::AppConfigLocation, QStandardPaths::CacheLocation}) {
        const QString dir = QStandardPaths::writableLocation(location);
        if (dir.contains(QLatin1String("PictureViewerGuiTest"))) {
            QDir(dir).removeRecursively();
        }
    }
}

// Přetažení složky nebo souboru do okna. Bez předchozího DragEnter by se událost
// k oknu nedostala.
inline void dropFolder(MainWindow &window, const QString &path)
{
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    QDragEnterEvent enter(QPoint(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&window, &enter);
    QDropEvent drop(QPointF(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&window, &drop);
}

// Testovací umístění konfigurace, pro každý program a část vlastní — testy pak
// můžou běžet souběžně a nesahají na skutečné nastavení uživatele.
inline void setupTestConfig()
{
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName(QStringLiteral("PictureViewerTest"));
    QCoreApplication::setApplicationName(
        QStringLiteral("PictureViewerGuiTest_%1_%2")
            .arg(QFileInfo(QCoreApplication::applicationFilePath()).baseName(),
                 qEnvironmentVariable("PV_TEST_SHARD", QStringLiteral("0")).left(1)));
}

// Vlastní main místo QTEST_MAIN: aplikace s argumentem neobnovuje poslední složku
// (čeká soubor z Finderu), takže test spuštěný jménem by se choval jinak.
// PV_TEST_SHARD="2/4" spustí jen druhou čtvrtinu testů.
template <typename Test>
int runGuiTests(int argc, char *argv[])
{
    // Okna testů se nesmí ukázat na obrazovce, ani když se program spustí přímo.
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }
    int appArgc = 1;
    QApplication app(appArgc, argv);
    Test test;
    QStringList args;
    for (int i = 0; i < argc; ++i) {
        args.append(QString::fromLocal8Bit(argv[i]));
    }
    const QStringList shard = qEnvironmentVariable("PV_TEST_SHARD").split(QLatin1Char('/'));
    if (shard.size() == 2) {
        const QStringList reserved{"initTestCase", "cleanupTestCase", "init", "cleanup"};
        const QMetaObject *meta = test.metaObject();
        int index = 0;
        for (int i = meta->methodOffset(); i < meta->methodCount(); ++i) {
            const QMetaMethod method = meta->method(i);
            const QString name = QString::fromLatin1(method.name());
            if (method.methodType() != QMetaMethod::Slot || method.access() != QMetaMethod::Private
                || reserved.contains(name) || name.endsWith(QLatin1String("_data"))) {
                continue;
            }
            if (index++ % shard.at(1).toInt() == shard.at(0).toInt() - 1) {
                args.append(name);
            }
        }
    }
    return QTest::qExec(&test, args);
}

#define PV_GUI_TEST_MAIN(Test) \
    int main(int argc, char *argv[]) { return runGuiTests<Test>(argc, argv); }
