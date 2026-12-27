// Neuložené úpravy obrázku, ukládání, hlášení ve stavovém řádku a úklid miniatur
// po smazaných souborech. Koš se nikde nepoužívá.

#include "GuiTestSupport.hpp"

#include "app/ThumbnailCacheManager.hpp"
#include "core/CzechPlural.hpp"

#include <QImageReader>
#include <QLineEdit>

#include <functional>

#ifdef Q_OS_MACOS
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

// Odpovídá na dialogy v daném pořadí; nečekaný zavře a zapíše.
class Answers
{
public:
    struct Step {
        QString button;
        std::function<void(QDialog *)> check = {};
    };

    explicit Answers(QList<Step> steps = {})
        : m_steps(std::move(steps))
    {
        QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this] { answer(); });
        m_timer.start(20);
    }

    QString problems() const
    {
        QStringList rest;
        for (const Step &step : m_steps) {
            rest.append(QStringLiteral("nepřišlo: ") + step.button);
        }
        return (m_unexpected + rest).join(QStringLiteral("; "));
    }

private:
    void answer()
    {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog || !dialog->isVisible() || qobject_cast<QProgressDialog *>(dialog)) {
            return;
        }
        if (!m_steps.isEmpty()) {
            for (QAbstractButton *button : dialog->findChildren<QAbstractButton *>()) {
                if (button->text().remove(QLatin1Char('&')) == m_steps.first().button) {
                    const Step step = m_steps.takeFirst();
                    if (step.check) {
                        step.check(dialog);
                    }
                    button->click();
                    return;
                }
            }
        }
        const auto *box = qobject_cast<QMessageBox *>(dialog);
        m_unexpected.append(QStringLiteral("nečekaný dialog: ")
                            + (box ? box->text() : dialog->windowTitle()));
        dialog->reject();
    }

    QTimer m_timer;
    QList<Step> m_steps;
    QStringList m_unexpected;
};

#define VERIFY_ANSWERS(answers) QVERIFY2((answers).problems().isEmpty(), qPrintable((answers).problems()))

const QString kYes = QStringLiteral("Yes");
const QString kNo = QStringLiteral("No");

bool openAndWait(MainWindow &window, const QString &file, int count)
{
    window.show();
    window.openFile(file);
    auto *panel = window.findChild<ThumbnailPanel *>();
    return QTest::qWaitFor([&] {
        const QAction *rotate = actionByToolTip(window, QStringLiteral("Otočit doprava"));
        return panel->count() == count && rotate->isEnabled()
               && !statusMentions(window, QStringLiteral("Načítám složku…"));
    }, 10000);
}

QSize shownSize(const MainWindow &window)
{
    return window.findChild<ImageView *>()->displayedImage().size();
}

void dropFolder(MainWindow &window, const QString &dir)
{
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(dir)});
    QDragEnterEvent enter(QPoint(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&window, &enter);
    QDropEvent drop(QPointF(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&window, &drop);
}

void showCapture(MainWindow &window)
{
    auto *view = window.findChild<ImageView *>();
    QImage capture(50, 40, QImage::Format_RGB32);
    capture.fill(Qt::red);
    view->setImage(capture);
    emit view->imageModified();
    emit view->detachedFromSourceFile();
}

QString cacheDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
           + QStringLiteral("/PictureViewerThumbs/Výchozí");
}

bool hasThumbnail(const QStringList &files)
{
    return std::any_of(files.cbegin(), files.cend(), [](const QString &f) { return QFile::exists(f); });
}

#ifdef Q_OS_MACOS
bool setLocked(const QString &path, bool locked)
{
    return ::chflags(QFile::encodeName(path).constData(), locked ? UF_IMMUTABLE : 0) == 0;
}
#endif

} // namespace

class TestGuiEdits : public QObject
{
    Q_OBJECT

private:
    QScopedPointer<QTemporaryDir> m_temp;
    QString m_dir;

    QString at(const QString &name) const { return m_dir + QLatin1Char('/') + name; }
    QStringList files() const { return QDir(m_dir).entryList(QDir::Files, QDir::Name); }
    // a, b, c, d — na šířku; po otočení je zobrazený obrázek na výšku.
    void makeWideImages()
    {
        for (const char *name : {"a.png", "b.png", "c.png", "d.png"}) {
            saveColor(at(QString::fromLatin1(name)), Qt::blue, QSize(80, 40));
        }
    }

private slots:
    void initTestCase() { setupTestConfig(); }

    void init()
    {
        removeTestConfig();
        QVERIFY(cacheDir().contains(QLatin1String("PictureViewerGuiTest")));
        QDir(cacheDir()).removeRecursively();
        writeConfigForBatch(false);
        m_temp.reset(new QTemporaryDir);
        QVERIFY(m_temp->isValid());
        QVERIFY(QDir(m_temp->path()).mkdir(QStringLiteral("s")));
        m_dir = QFileInfo(m_temp->path()).canonicalFilePath() + QStringLiteral("/s");
    }

    void cleanup()
    {
#ifdef Q_OS_MACOS
        QDirIterator it(m_dir, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            setLocked(it.next(), false);
        }
#endif
        m_temp.reset();
    }

    void cleanupTestCase() { removeTestConfig(); }

    void plural_followsCzechGrammar()
    {
        const auto word = [](qint64 n) { return czechPlural(n, "1", "2-4", "5+"); };
        QCOMPARE(word(0), QStringLiteral("5+"));
        QCOMPARE(word(1), QStringLiteral("1"));
        QCOMPARE(word(2), QStringLiteral("2-4"));
        QCOMPARE(word(4), QStringLiteral("2-4"));
        QCOMPARE(word(5), QStringLiteral("5+"));
        QCOMPARE(word(22), QStringLiteral("5+"));
        QCOMPARE(word(101), QStringLiteral("5+"));
        QCOMPARE(fileCountText(1), QStringLiteral("1 soubor"));
        QCOMPARE(fileCountText(3), QStringLiteral("3 soubory"));
        QCOMPARE(fileCountText(12), QStringLiteral("12 souborů"));
    }

    void leaving_data()
    {
        QTest::addColumn<QString>("action");
        for (const char *action : {"right", "left", "last", "first", "click", "slideshow", "reload",
                                   "openFile", "drop", "deleteOthers", "playVideo", "images", "documents"}) {
            QTest::newRow(action) << QString::fromLatin1(action);
        }
    }

    // „Ne“ = jediný dotaz a všechno zůstane, jak bylo.
    void leaving()
    {
        QFETCH(QString, action);
        makeWideImages();
        writeDummy(at("b.mp4"));
        MainWindow window;
        QVERIFY(openAndWait(window, at("b.png"), 5));
        auto *panel = window.findChild<ThumbnailPanel *>();
        const int row = panel->currentRow();
        const auto toggle = [&](const QString &text) {
            for (QAction *a : window.findChildren<QAction *>()) {
                if (a->text() == text) {
                    return a;
                }
            }
            return static_cast<QAction *>(nullptr);
        };
        QAction *images = toggle(QStringLiteral("Zpracovávat obrázky"));
        QAction *pdf = toggle(QStringLiteral("Zpracovávat PDF soubory"));
        QVERIFY(images && pdf);
        const bool pdfBefore = pdf->isChecked();

        actionByToolTip(window, QStringLiteral("Otočit doprava"))->trigger();
        QCOMPARE(shownSize(window), QSize(40, 80));

        auto answers = std::make_unique<Answers>(QList<Answers::Step>{{kNo}});
        if (action == "right") {
            QTest::keyClick(&window, Qt::Key_Right);
        } else if (action == "left") {
            QTest::keyClick(&window, Qt::Key_Left);
        } else if (action == "last") {
            QTest::keyClick(&window, Qt::Key_Down);
        } else if (action == "first") {
            QTest::keyClick(&window, Qt::Key_Up);
        } else if (action == "click") {
            const QRect rect = panel->visualItemRect(panel->item(0));
            QVERIFY(panel->viewport()->rect().contains(rect.center()));
            QTest::mouseClick(panel->viewport(), Qt::LeftButton, {}, rect.center());
        } else if (action == "slideshow") {
            QTest::keyClick(&window, Qt::Key_S);
            QVERIFY(actionByToolTip(window, QStringLiteral("Spustit slideshow")));
        } else if (action == "reload") {
            actionByToolTip(window, QStringLiteral("Znovu načíst složku"))->trigger();
        } else if (action == "openFile") {
            window.openFile(at("d.png"));
        } else if (action == "drop") {
            dropFolder(window, m_dir);
        } else if (action == "deleteOthers") {
            panel->clearSelection();
            panel->item(0)->setSelected(true);
            panel->item(panel->count() - 1)->setSelected(true);
            QTest::keyClick(&window, Qt::Key_D);
            QCOMPARE(files().size(), 5);
        } else if (action == "playVideo") {
            QTest::keyClick(&window, Qt::Key_G);
            QCOMPARE(window.findChild<QStackedWidget *>()->currentWidget(),
                     window.findChild<ImageView *>());
        } else if (action == "images") {
            images->trigger();
            QVERIFY(images->isChecked());
        } else if (action == "documents") {
            pdf->trigger();
            QCOMPARE(pdf->isChecked(), pdfBefore);
        }
        QTest::qWait(300);
        VERIFY_ANSWERS(*answers);
        answers.reset();   // zavření okna už má vlastní odpověď
        QCOMPARE(shownSize(window), QSize(40, 80));
        QCOMPARE(panel->currentRow(), row);
        QCOMPARE(panel->count(), 5);
        QVERIFY(actionByToolTip(window, QStringLiteral("přepsat originál"))->isEnabled());

        Answers closing({{kYes}});
        window.close();
        VERIFY_ANSWERS(closing);
    }

    // „Ano“ pokračuje a dál už se neptá; bez úprav se neptá vůbec.
    void leaving_yesContinuesAndAsksOnlyOnce()
    {
        makeWideImages();
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 4));
        auto *panel = window.findChild<ThumbnailPanel *>();
        {
            Answers none;
            QTest::keyClick(&window, Qt::Key_Right);
            QTest::keyClick(&window, Qt::Key_Left);
            QTest::qWait(200);
            VERIFY_ANSWERS(none);
        }
        QAction *rotate = actionByToolTip(window, QStringLiteral("Otočit doprava"));
        QTRY_VERIFY(rotate->isEnabled());
        rotate->trigger();
        {
            Answers answers({{kYes}});
            QTest::keyClick(&window, Qt::Key_Right);
            QTest::keyClick(&window, Qt::Key_Right);
            QTest::qWait(200);
            VERIFY_ANSWERS(answers);
        }
        QCOMPARE(panel->currentRow(), 2);
        QTRY_COMPARE(shownSize(window), QSize(80, 40));

        // Slideshow začne z původního obrázku, ne ze zahozených úprav.
        rotate->trigger();
        Answers answers({{kYes}});
        QTest::keyClick(&window, Qt::Key_S);
        VERIFY_ANSWERS(answers);
        QTRY_COMPARE(shownSize(window), QSize(80, 40));
        QVERIFY(actionByToolTip(window, QStringLiteral("Zastavit slideshow")));
        window.close();
    }

    // Klik na náhled souboru, který je už zobrazený, úpravy nezahodí ani se neptá.
    void leaving_clickOnShownFileKeepsEdits()
    {
        makeWideImages();
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 4));
        auto *panel = window.findChild<ThumbnailPanel *>();
        actionByToolTip(window, QStringLiteral("Otočit doprava"))->trigger();
        {
            Answers none;
            QTest::mouseClick(panel->viewport(), Qt::LeftButton, {},
                              panel->visualItemRect(panel->item(0)).center());
            QTest::qWait(100);
            VERIFY_ANSWERS(none);
        }
        QCOMPARE(shownSize(window), QSize(40, 80));
        Answers closing({{kYes}});
        window.close();
        VERIFY_ANSWERS(closing);
    }

    void leaving_undoAsksBeforeTouchingFiles()
    {
        makeWideImages();
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 4));
        QTest::keyClick(&window, Qt::Key_D);
        QCOMPARE(files(), (QStringList{"b.png", "c.png", "d.png"}));
        QAction *rotate = actionByToolTip(window, QStringLiteral("Otočit doprava"));
        QTRY_VERIFY(rotate->isEnabled());
        rotate->trigger();
        QAction *undo = actionByToolTip(window, QStringLiteral("Vrátit poslední soubor"));
        {
            Answers answers({{kNo}});
            undo->trigger();
            VERIFY_ANSWERS(answers);
        }
        QCOMPARE(files(), (QStringList{"b.png", "c.png", "d.png"}));
        QCOMPARE(shownSize(window), QSize(40, 80));
        QVERIFY(undo->isEnabled());
        {
            Answers answers({{kYes}});
            undo->trigger();
            QTest::qWait(200);
            VERIFY_ANSWERS(answers);
        }
        QCOMPARE(files(), (QStringList{"a.png", "b.png", "c.png", "d.png"}));
        window.close();
    }

    void leaving_deletingTheEditedFileDoesNotAsk()
    {
        makeWideImages();
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 4));
        actionByToolTip(window, QStringLiteral("Otočit doprava"))->trigger();
        Answers none;
        QTest::keyClick(&window, Qt::Key_D);
        QTRY_COMPARE(shownSize(window), QSize(80, 40));
        QCOMPARE(files(), (QStringList{"b.png", "c.png", "d.png"}));
        window.close();
        VERIFY_ANSWERS(none);
    }

    // Upravený soubor se smazat nepodařilo, jiný ano: úpravy nesmí zmizet.
    void leaving_editsSurviveWhenTheFileCannotBeDeleted()
    {
#ifndef Q_OS_MACOS
        QSKIP("zámek souboru jen na macOS");
#else
        makeWideImages();
        QVERIFY(setLocked(at("b.png"), true));
        MainWindow window;
        QVERIFY(openAndWait(window, at("b.png"), 4));
        auto *panel = window.findChild<ThumbnailPanel *>();
        actionByToolTip(window, QStringLiteral("Otočit doprava"))->trigger();
        panel->clearSelection();
        panel->item(0)->setSelected(true);
        panel->item(1)->setSelected(true);
        {
            Answers none;
            QTest::keyClick(&window, Qt::Key_D);
            QTest::qWait(200);
            VERIFY_ANSWERS(none);
        }
        QCOMPARE(files(), (QStringList{"b.png", "c.png", "d.png"}));
        QCOMPARE(shownSize(window), QSize(40, 80));
        QCOMPARE(panel->currentRow(), 0);
        QVERIFY(statusMentions(window, QStringLiteral(
            "Přesunut do Delete 1 soubor, 1 se nepodařilo (b.png).")));
        Answers closing({{kYes}});
        window.close();
        VERIFY_ANSWERS(closing);
#endif
    }

    // Snímek pořízený během načítání složky nesmí zmizet s první dávkou.
    void scan_captureTakenWhileLoadingSurvives()
    {
        makeWideImages();
        MainWindow window;
        window.show();
        Answers none;
        dropFolder(window, m_dir);
        showCapture(window);
        QTRY_COMPARE(window.findChild<ThumbnailPanel *>()->count(), 4);
        QTest::qWait(300);
        QCOMPARE(shownSize(window), QSize(50, 40));
        VERIFY_ANSWERS(none);
        window.close();
    }

    void refusal_disabledDeletingSaysWhereToEnableIt()
    {
        setProfileValue(QStringLiteral("Výchozí"), QStringLiteral("FileHandling/enable_move_to_delete"), false);
        makeWideImages();
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 4));
        QTest::keyClick(&window, Qt::Key_D);
        QVERIFY(statusMentions(window, QStringLiteral("Nastavení → „Odstranění obrázku“")));
        QCOMPARE(files().size(), 4);

        showCapture(window);
        for (const Qt::Key key : {Qt::Key_D, Qt::Key_R}) {
            window.findChild<ThumbnailPanel *>()->setFocus();
            QMetaObject::invokeMethod(&window, key == Qt::Key_D ? "deleteOrMoveCurrentImage"
                                                                : "renameCurrentImage",
                                      Qt::DirectConnection);
            QVERIFY(statusMentions(window, QStringLiteral("snímek ještě není soubor")));
        }
        Answers closing({{kYes}});
        window.close();
        VERIFY_ANSWERS(closing);
    }

    void refusal_withoutAnyFile()
    {
        MainWindow window;
        window.show();
        QTest::keyClick(&window, Qt::Key_D);
        QVERIFY(statusMentions(window, QStringLiteral("Není otevřený žádný soubor.")));
        window.close();
    }

    // Enter v dialogu Uložit nesmí přepsat originál.
    void save_defaultsToSaveAsNotToOverwrite()
    {
        makeWideImages();
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 4));
        actionByToolTip(window, QStringLiteral("Otočit doprava"))->trigger();
        QString defaultText;
        {
            Answers answers({
                {QStringLiteral("Uložit jako…"),
                 [&](QDialog *d) {
                     defaultText = qobject_cast<QMessageBox *>(d)->defaultButton()->text();
                 }},
                {QStringLiteral("Stejné umístění jako originál")},
            });
            actionByToolTip(window, QStringLiteral("přepsat originál"))->trigger();
            VERIFY_ANSWERS(answers);
        }
        QCOMPARE(defaultText, QStringLiteral("Uložit jako…"));
        QCOMPARE(QImage(at("a.png")).size(), QSize(80, 40));
        QCOMPARE(QImage(at("a (2).png")).size(), QSize(40, 80));
        window.close();
    }

    void saveAs_proposesTheOriginalFormat_data()
    {
        QTest::addColumn<QString>("source");
        QTest::addColumn<bool>("transparent");
        QTest::addColumn<QString>("expected");
        QTest::newRow("png") << "x.png" << false << "x (2).png";
        QTest::newRow("png průhledné") << "x.png" << true << "x (2).png";
        QTest::newRow("webp") << "x.webp" << true << "x (2).webp";
        QTest::newRow("tiff") << "x.tif" << true << "x (2).tif";
        QTest::newRow("bmp") << "x.bmp" << false << "x (2).bmp";
        QTest::newRow("jpeg") << "x.jpeg" << false << "x (2).jpeg";
        QTest::newRow("svg průhledné") << "x.svg" << true << "x.png";
        QTest::newRow("svg plné") << "x.svg" << false << "x.jpg";
    }

    void saveAs_proposesTheOriginalFormat()
    {
        QFETCH(QString, source);
        QFETCH(bool, transparent);
        QFETCH(QString, expected);
        if (source.endsWith(QLatin1String(".svg"))) {
            QFile svg(at(source));
            QVERIFY(svg.open(QIODevice::WriteOnly));
            svg.write(QByteArray("<svg xmlns='http://www.w3.org/2000/svg' width='80' height='40'>"
                                 "<rect width='") + (transparent ? "40" : "80")
                      + "' height='40' fill='#0000ff'/></svg>");
        } else {
            QImage image(80, 40, transparent ? QImage::Format_ARGB32 : QImage::Format_RGB32);
            image.fill(transparent ? QColor(0, 0, 255, 0) : QColor(Qt::blue));
            if (!image.save(at(source))) {
                QSKIP("formát v tomto Qt není");
            }
        }
        MainWindow window;
        QVERIFY(openAndWait(window, at(source), 1));
        Answers answers({{QStringLiteral("Stejné umístění jako originál")}});
        actionByToolTip(window, QStringLiteral("Uložit jako nový soubor"))->trigger();
        VERIFY_ANSWERS(answers);
        QVERIFY2(QFile::exists(at(expected)), qPrintable(files().join(QLatin1Char(' '))));
        QImageReader reader(at(expected));
        reader.setDecideFormatFromContent(true);
        const QImage saved = reader.read();
        QCOMPARE(saved.size(), QSize(80, 40));
        QCOMPARE(saved.pixelColor(78, 20).alpha() < 255, transparent);
        window.close();
    }

    void saveAs_captureIsPng()
    {
        makeWideImages();
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 4));
        showCapture(window);
        Answers answers({{QStringLiteral("Stejné umístění jako originál")}});
        actionByToolTip(window, QStringLiteral("Uložit jako nový soubor"))->trigger();
        VERIFY_ANSWERS(answers);
        const QStringList saved = files().filter(QStringLiteral("Screenshot"));
        QCOMPARE(saved.size(), 1);
        QVERIFY(saved.first().endsWith(QLatin1String(".png")));
        window.close();
    }

    // Obrázek, který se nevejde do paměťové cache — ochrana platí i tak.
    void save_uncachedImageChangedOnDiskIsNotOverwritten()
    {
        saveColor(at("a.bmp"), Qt::blue, QSize(200, 100));
        MainWindow window;
        window.findChild<ImageLoader *>()->setCacheLimitForTesting(1);
        QVERIFY(openAndWait(window, at("a.bmp"), 1));
        QTRY_COMPARE(shownSize(window), QSize(200, 100));
        actionByToolTip(window, QStringLiteral("Otočit doprava"))->trigger();
        saveColor(at("a.bmp"), Qt::green, QSize(20, 10));
        {
            Answers answers({{QStringLiteral("Přepsat originál")}, {QStringLiteral("OK")}});
            actionByToolTip(window, QStringLiteral("přepsat originál"))->trigger();
            VERIFY_ANSWERS(answers);
        }
        QCOMPARE(QImageReader(at("a.bmp")).size(), QSize(20, 10));
        Answers closing({{kYes}});
        window.close();
        VERIFY_ANSWERS(closing);
    }

    // Nezměněný necachovaný obrázek přepsat jde.
    void save_uncachedImageCanBeOverwritten()
    {
        saveColor(at("a.bmp"), Qt::blue, QSize(200, 100));
        MainWindow window;
        window.findChild<ImageLoader *>()->setCacheLimitForTesting(1);
        QVERIFY(openAndWait(window, at("a.bmp"), 1));
        QTRY_COMPARE(shownSize(window), QSize(200, 100));
        actionByToolTip(window, QStringLiteral("Otočit doprava"))->trigger();
        Answers answers({{QStringLiteral("Přepsat originál")}});
        actionByToolTip(window, QStringLiteral("přepsat originál"))->trigger();
        VERIFY_ANSWERS(answers);
        QCOMPARE(QImageReader(at("a.bmp")).size(), QSize(100, 200));
        window.close();
    }

    // Ctrl/⌘Z vrací akce od poslední, ať šlo o přesun nebo o složku Delete.
    void undo_revertsWhateverCameLast()
    {
        const QString target = QFileInfo(m_temp->path()).canonicalFilePath() + QStringLiteral("/cil");
        QVERIFY(QDir().mkpath(target));
        {
            SettingsManager settings(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
                                     + QStringLiteral("/profiles/Výchozí/config.ini"));
            QVERIFY(settings.addMoveButton(QStringLiteral("Cíl"), target, QStringLiteral("#336699")) >= 0);
            settings.setMoveToolbarVisible(true);
        }
        makeWideImages();
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 4));
        QAction *undo = nullptr;
        for (QAction *action : window.findChildren<QAction *>()) {
            if (action->shortcut() == QKeySequence(QKeySequence::Undo)) {
                undo = action;
            }
        }
        QVERIFY(undo && !undo->isEnabled());
        const auto clickMove = [&] {
            for (QPushButton *button : window.findChildren<QPushButton *>()) {
                if (button->text() == QStringLiteral("Cíl")) {
                    QTRY_VERIFY(button->isEnabled());
                    button->click();
                    return;
                }
            }
            QFAIL("chybí tlačítko přesunu");
        };
        const auto settled = [&](int count) {
            return QTest::qWaitFor([&] {
                return window.findChild<ThumbnailPanel *>()->count() == count
                       && !statusMentions(window, QStringLiteral("Načítám složku…"));
            }, 5000);
        };

        clickMove();                               // a → cíl
        QTest::keyClick(&window, Qt::Key_D);       // b → Delete
        clickMove();                               // c → cíl
        QCOMPARE(files(), (QStringList{"d.png"}));
        QVERIFY(undo->isEnabled());

        undo->trigger();
        QCOMPARE(files(), (QStringList{"c.png", "d.png"}));
        QVERIFY(settled(2));
        undo->trigger();
        QCOMPARE(files(), (QStringList{"b.png", "c.png", "d.png"}));
        QVERIFY(settled(3));
        QVERIFY(!actionByToolTip(window, QStringLiteral("Vrátit poslední soubor"))->isEnabled());

        // Tlačítka na lištách dál vracejí jen svou historii.
        QTest::keyClick(&window, Qt::Key_D);
        QCOMPARE(files().size(), 2);
        actionByToolTip(window, QStringLiteral("Vrátit poslední přesunutý"))->trigger();
        QVERIFY(files().contains(QStringLiteral("a.png")));
        QVERIFY(settled(3));
        QVERIFY(undo->isEnabled());
        undo->trigger();
        QCOMPARE(files(), (QStringList{"a.png", "b.png", "c.png", "d.png"}));
        QVERIFY(settled(4));
        QVERIFY(!undo->isEnabled());
        window.close();
    }

    // Na macOS jde nabídka otevřít i přes dialog průběhu dávky.
    void batch_menuActionsAreIgnoredWhileRunning()
    {
        makeWideImages();
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 4));
        QTest::keyClick(&window, Qt::Key_D);   // ať je co vracet
        QAction *rotate = actionByToolTip(window, QStringLiteral("Otočit doprava"));
        QTRY_VERIFY(rotate->isEnabled());
        rotate->trigger();
        auto *panel = window.findChild<ThumbnailPanel *>();
        panel->item(0)->setSelected(true);
        panel->item(1)->setSelected(true);

        auto reset = qScopeGuard([] { BatchProgress::setStepDelayForTesting(0); });
        BatchProgress::setStepDelayForTesting(100);
        int triggered = 0;
        Answers none;
        QTimer::singleShot(20, &window, [&] {
            for (const char *name : {"přepsat originál", "Uložit jako nový soubor",
                                     "Změnit velikost a formát", "Přejmenovat obrázek",
                                     "Vrátit poslední soubor", "Smazat obrázek"}) {
                QAction *action = actionByToolTip(window, QString::fromUtf8(name));
                triggered += action && action->isEnabled() ? 1 : 0;
                action->trigger();
            }
        });
        QTest::keyClick(&window, Qt::Key_D);
        QCOMPARE(triggered, 6);
        VERIFY_ANSWERS(none);
        QCOMPARE(files(), (QStringList{"d.png"}));
        QCOMPARE(QDir(at("Delete")).entryList(QDir::Files, QDir::Name),
                 (QStringList{"a.png", "b.png", "c.png"}));
        window.close();
    }

    void thumbnails_disappearWithDeletedAndOverwrittenFiles()
    {
        makeWideImages();
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 4));
        const auto thumbs = [](const QString &path) {
            return ThumbnailCacheManager::thumbnailFiles(cacheDir(), path);
        };
        const QStringList deleted = thumbs(at("a.png"));
        const QStringList overwritten = thumbs(at("b.png"));
        QTRY_VERIFY_WITH_TIMEOUT(cachedThumbFiles(cacheDir()) == 4, 10000);
        QVERIFY(hasThumbnail(deleted) && hasThumbnail(overwritten));

        QTest::keyClick(&window, Qt::Key_D);
        QVERIFY(QFile::exists(at("Delete/a.png")));
        QVERIFY(!hasThumbnail(deleted));
        QVERIFY(hasThumbnail(overwritten));

        QAction *rotate = actionByToolTip(window, QStringLiteral("Otočit doprava"));
        QTRY_VERIFY(rotate->isEnabled());
        rotate->trigger();
        QTest::qWait(1100);   // otisk má přesnost na sekundy
        Answers answers({{QStringLiteral("Přepsat originál")}});
        actionByToolTip(window, QStringLiteral("přepsat originál"))->trigger();
        VERIFY_ANSWERS(answers);
        QCOMPARE(QImage(at("b.png")).size(), QSize(40, 80));
        QVERIFY(!hasThumbnail(overwritten));
        QTRY_VERIFY(hasThumbnail(thumbs(at("b.png"))));
        window.close();
    }

    // Výsledek dávky vydrží přes metadata i změnu výběru, pak se vrátí údaje o souboru.
    void status_resultStaysForAWhileThenFileInfoReturns()
    {
        makeWideImages();
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 4));
        auto *panel = window.findChild<ThumbnailPanel *>();
        panel->item(0)->setSelected(true);
        panel->item(1)->setSelected(true);
        QTest::keyClick(&window, Qt::Key_D);
        const QString result = QStringLiteral("Přesunuty do Delete 2 soubory.");
        QVERIFY(statusMentions(window, result));
        QTest::keyClick(&window, Qt::Key_Right);
        QTest::qWait(2500);
        QVERIFY(statusMentions(window, result));
        QTRY_VERIFY_WITH_TIMEOUT(statusMentions(window, QStringLiteral("80×40"))
                                     || statusMentions(window, QStringLiteral("80 × 40"))
                                     || statusMentions(window, QStringLiteral("80x40")), 5000);
        QVERIFY(statusMentions(window, QStringLiteral("d.png")));
        window.close();
    }

    void status_failedFilesAreNamed()
    {
#ifndef Q_OS_MACOS
        QSKIP("zámek souboru jen na macOS");
#else
        makeWideImages();
        saveColor(at("e.png"), Qt::blue);
        for (const char *name : {"a.png", "b.png", "c.png", "d.png"}) {
            QVERIFY(setLocked(at(QString::fromLatin1(name)), true));
        }
        MainWindow window;
        QVERIFY(openAndWait(window, at("e.png"), 5));
        window.findChild<ThumbnailPanel *>()->selectAll();
        QTest::keyClick(&window, Qt::Key_D);
        QVERIFY(statusMentions(window, QStringLiteral(
            "Přesunut do Delete 1 soubor, 4 se nepodařilo (a.png, b.png, c.png, …).")));
        window.close();
#endif
    }

    // Zamčený soubor: čekání by nepomohlo. Změna jen velikosti písmen projde.
    void rename_lockedFailsFastAndCaseOnlyWorks()
    {
        makeWideImages();
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 4));
        const auto type = [](const QString &name) {
            return [name](QDialog *d) { d->findChild<QLineEdit *>()->setText(name); };
        };
        {
            Answers answers({{QStringLiteral("OK"), type(QStringLiteral("A"))}});
            QMetaObject::invokeMethod(&window, "renameCurrentImage", Qt::DirectConnection);
            VERIFY_ANSWERS(answers);
            QVERIFY(files().contains(QStringLiteral("A.png")));
        }
#ifdef Q_OS_MACOS
        QVERIFY(setLocked(at("A.png"), true));
        QElapsedTimer timer;
        Answers answers({{QStringLiteral("OK"), [&](QDialog *d) { type("x")(d); timer.start(); }}});
        QMetaObject::invokeMethod(&window, "renameCurrentImage", Qt::DirectConnection);
        VERIFY_ANSWERS(answers);
        QVERIFY2(timer.elapsed() < 1200, qPrintable(QString::number(timer.elapsed())));
        QVERIFY(files().contains(QStringLiteral("A.png")));
#endif
        window.close();
    }
};

PV_GUI_TEST_MAIN(TestGuiEdits)
#include "gui_edits.moc"
