// Akce se smí týkat jen souboru, který uživatel vidí nebo sám vybral: výběr
// náhledů, index během načítání složky, úpravy, historie „Vrátit“ a miniatury.
// Koš se nikde nepoužívá.

#include "GuiTestSupport.hpp"

#include "app/SlideshowController.hpp"
#include "app/ThumbnailCacheManager.hpp"
#include "app/UpdateChecker.hpp"
#include "core/ImageCatalog.hpp"

#include <QImageReader>
#include <QInputDialog>

#include <functional>
#include <optional>

#ifdef Q_OS_MACOS
#include <sys/stat.h>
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

void showCapture(MainWindow &window)
{
    auto *view = window.findChild<ImageView *>();
    QImage capture(50, 40, QImage::Format_RGB32);
    capture.fill(Qt::red);
    view->setImage(capture);
    emit view->imageModified();
    emit view->detachedFromSourceFile();
}

const QString kYes = QStringLiteral("Yes");
const QString kNo = QStringLiteral("No");
constexpr int kManyFiles = 1700;   // aspoň tři dávky po 500

QString pathAt(const ThumbnailPanel &panel, int row)
{
    const QListWidgetItem *item = panel.item(row);
    return item ? item->data(Qt::UserRole).toString() : QString();
}

QString currentPath(const ThumbnailPanel &panel) { return pathAt(panel, panel.currentRow()); }

void click(ThumbnailPanel &panel, int row, Qt::KeyboardModifiers modifiers = {})
{
    panel.scrollToItem(panel.item(row));
    QTest::mouseClick(panel.viewport(), Qt::LeftButton, modifiers,
                      panel.visualItemRect(panel.item(row)).center());
}

void rename(MainWindow &window, const QString &name)
{
    QTimer::singleShot(50, [name] {
        auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
        QVERIFY(dialog);
        dialog->setTextValue(name);
        dialog->accept();
    });
    QTest::keyClick(&window, Qt::Key_R);
}

void setModified(const QString &path, int year)
{
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadWrite));
    QVERIFY(file.setFileTime(QDateTime(QDate(year, 1, 1), QTime(1, 1)), QFileDevice::FileModificationTime));
}

} // namespace

class TestReview : public QObject
{
    Q_OBJECT

private:
    QScopedPointer<QTemporaryDir> m_temp;
    QString m_dir;

    QString at(const QString &name) const { return m_dir + QLatin1Char('/') + name; }
    QStringList files(const QString &dir) const { return QDir(dir).entryList(QDir::Files, QDir::Name); }
    QStringList files() const { return files(m_dir); }
    void makeWide(const QStringList &names)
    {
        for (const QString &name : names) {
            saveColor(at(name), Qt::red, QSize(64, 32));
        }
    }
    // Složka, která se načítá po víc dávkách. Vrací dávky v pořadí výpisu.
    QList<QStringList> makeMany(const QString &dir, const QString &suffix = {})
    {
        QDir().mkpath(dir);
        const QString first = dir + QStringLiteral("/f0000.jpg");
        QImage image(64, 32, QImage::Format_RGB32);
        image.fill(Qt::blue);
        image.save(first);
        for (int i = 1; i < kManyFiles; ++i) {
            QFile::copy(first, dir + QStringLiteral("/f%1.jpg").arg(i, 4, 10, QLatin1Char('0')));
        }
        if (!suffix.isEmpty()) {
            // Lichý soubor na začátku: Windows vypisují podle jména a hranice dávky
            // by jinak nikdy nerozdělila pár.
            writeDummy(dir + QStringLiteral("/a") + suffix);
            for (int i = 0; i < kManyFiles; ++i) {
                writeDummy(dir + QStringLiteral("/f%1").arg(i, 4, 10, QLatin1Char('0')) + suffix);
            }
        }
        QList<QStringList> batches;
        ImageCatalog().loadFolderStreaming(
            dir, false, true, true, true, {}, [&](const QStringList &batch) { batches.append(batch); },
            500, 60000);
        return batches;
    }

private slots:
    void initTestCase() { setupTestConfig(); }

    void init()
    {
        removeTestConfig();
        writeConfigForBatch(/*companions=*/false);
        m_temp.reset(new QTemporaryDir);
        m_dir = QFileInfo(m_temp->path()).canonicalFilePath() + QStringLiteral("/slozka");
        QVERIFY(QDir().mkpath(m_dir));
    }

    void cleanup()
    {
        FolderScanWorker::setStreamDelayForTesting(0);
        BatchProgress::setStepDelayForTesting(0);
        m_temp.reset();
    }

    void cleanupTestCase() { removeTestConfig(); }

    // ── Výběr náhledů ────────────────────────────────────────────────────────

    void selection_navigationDropsCtrlSelection()
    {
        makeWide({"0.png", "1.png", "2.png", "3.png", "4.png"});
        MainWindow window;
        window.resize(1000, 900);
        QVERIFY(openAndWait(window, at("0.png"), 5));
        auto *panel = window.findChild<ThumbnailPanel *>();
        click(*panel, 1, Qt::ControlModifier);
        click(*panel, 3, Qt::ControlModifier);
        QCOMPARE(panel->selectedIndices(), (QList<int>{0, 1, 3}));

        QTest::keyClick(&window, Qt::Key_Right);
        QTest::keyClick(&window, Qt::Key_Right);
        QCOMPARE(panel->selectedIndices(), QList<int>{2});
        QTest::keyClick(&window, Qt::Key_D);
        QCOMPARE(files(), (QStringList{"0.png", "1.png", "3.png", "4.png"}));
        window.close();
    }

    void selection_streamedBatchDoesNotAddShownFiles()
    {
        makeMany(m_dir);
        FolderScanWorker::setStreamDelayForTesting(400);
        MainWindow window;
        window.show();
        dropFolder(window, m_dir);
        auto *panel = window.findChild<ThumbnailPanel *>();
        QTRY_VERIFY(panel->count() > 500);
        QTest::keyClick(&window, Qt::Key_Right);
        QTest::keyClick(&window, Qt::Key_Right);
        QCOMPARE(panel->selectedIndices(), QList<int>{2});

        QTest::keyClick(&window, Qt::Key_Escape);   // přerušit načítání
        QTest::keyClick(&window, Qt::Key_D);
        QCOMPARE(files().size(), kManyFiles - 1);
        window.close();
    }

    void selection_madeWhileLoadingSurvives()
    {
        makeMany(m_dir);
        FolderScanWorker::setStreamDelayForTesting(300);
        MainWindow window;
        window.show();
        dropFolder(window, m_dir);
        auto *panel = window.findChild<ThumbnailPanel *>();
        QTRY_VERIFY(panel->count() > 0);
        click(*panel, 1);
        click(*panel, 2, Qt::ControlModifier);
        QStringList selected = panel->selectedPaths();
        QCOMPARE(selected.size(), 2);
        selected.sort();

        QTRY_VERIFY_WITH_TIMEOUT(panel->count() == kManyFiles, 10000);
        QTRY_VERIFY(!statusMentions(window, QStringLiteral("Načítám složku…")));
        QStringList after = panel->selectedPaths();
        after.sort();
        QCOMPARE(after, selected);
        window.close();
    }

    void selection_inHiddenPanelIsIgnored()
    {
        makeWide({"0.png", "1.png", "2.png"});
        MainWindow window;
        QVERIFY(openAndWait(window, at("0.png"), 3));
        auto *panel = window.findChild<ThumbnailPanel *>();
        panel->selectAll();
        qobject_cast<QDockWidget *>(panel->parentWidget())->hide();
        QTest::keyClick(&window, Qt::Key_D);
        QCOMPARE(files(), (QStringList{"1.png", "2.png"}));
        window.close();
    }

    void selection_gridUsesHighlightedItem()
    {
        setProfileValue(QStringLiteral("Výchozí"), QStringLiteral("UI/layout"),
                        QStringLiteral("gallery"));
        makeWide({"0.png", "1.png", "2.png"});
        MainWindow window;
        window.resize(1000, 900);
        QVERIFY(openAndWait(window, at("0.png"), 3));
        auto *panel = window.findChild<ThumbnailPanel *>();
        QTest::keyClick(&window, Qt::Key_Escape);   // zpět do mřížky
        QVERIFY(panel->isVisible());
        click(*panel, 2, Qt::ControlModifier);
        click(*panel, 0, Qt::ControlModifier);   // odznačit, zůstává ale „aktuální“
        QCOMPARE(panel->selectedIndices(), QList<int>{2});
        QCOMPARE(panel->currentRow(), 0);
        QTest::keyClick(&window, Qt::Key_D);
        QCOMPARE(files(), (QStringList{"0.png", "1.png"}));
        window.close();
    }

    // ── Zobrazený soubor a index během načítání ──────────────────────────────

    void scan_laterBatchDoesNotRedirectActions_data()
    {
        QTest::addColumn<QString>("how");
        for (const char *how : {"arrow", "click", "slideshow", "delete"}) {
            QTest::newRow(how) << QString::fromLatin1(how);
        }
    }

    // Soubor vyžádaný z Finderu dorazí až ve druhé dávce, uživatel je mezitím jinde.
    void scan_laterBatchDoesNotRedirectActions()
    {
        QFETCH(QString, how);
        const QList<QStringList> batches = makeMany(m_dir);
        QVERIFY(batches.size() >= 3);
        const QString requested = batches.at(1).at(100);
        FolderScanWorker::setStreamDelayForTesting(700);
        MainWindow window;
        window.show();
        window.openFile(requested);
        auto *panel = window.findChild<ThumbnailPanel *>();
        QTRY_VERIFY(panel->count() > 0);

        if (how == QLatin1String("click")) {
            click(*panel, 1);
        } else if (how == QLatin1String("slideshow")) {
            emit window.findChild<SlideshowController *>()->nextImageRequested();
        } else {
            QTest::keyClick(&window, Qt::Key_Right);
        }
        QAction *rotate = actionByToolTip(window, QStringLiteral("Otočit doprava"));
        if (how == QLatin1String("delete")) {
            QTRY_VERIFY(rotate->isEnabled());
            QTest::keyClick(&window, Qt::Key_D);
        }
        QTRY_VERIFY(rotate->isEnabled());
        const QString shown = currentPath(*panel);
        QVERIFY(!shown.isEmpty() && shown != requested);
        rotate->trigger();
        QCOMPARE(shownSize(window), QSize(32, 64));

        const int total = static_cast<int>(files().size());
        QTRY_VERIFY(panel->count() > 900);
        QCOMPARE(currentPath(*panel), shown);
        QTRY_VERIFY_WITH_TIMEOUT(panel->count() == total
                                 && !statusMentions(window, QStringLiteral("Načítám složku…")), 10000);
        QCOMPARE(currentPath(*panel), shown);
        QCOMPARE(shownSize(window), QSize(32, 64));

        QTest::keyClick(&window, Qt::Key_D);
        QVERIFY(QFile::exists(requested));
        QVERIFY(!QFile::exists(shown));
        window.close();
    }

    void scan_editedFileOfPreviousFolder_data()
    {
        QTest::addColumn<bool>("requestFile");   // jinak jen složka
        QTest::addColumn<bool>("leave");
        QTest::newRow("folder, stay") << false << false;
        QTest::newRow("folder, leave") << false << true;
        QTest::newRow("file, stay") << true << false;
        QTest::newRow("file, leave") << true << true;
    }

    void scan_editedFileOfPreviousFolder()
    {
        QFETCH(bool, requestFile);
        QFETCH(bool, leave);
        makeWide({"a.png", "b.png"});
        const QString other = m_temp->path() + QStringLiteral("/jina");
        const QString requested = QFileInfo(makeMany(other).at(1).at(100)).canonicalFilePath();
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 2));
        auto *panel = window.findChild<ThumbnailPanel *>();

        Answers answers({{leave ? kYes : kNo}});
        FolderScanWorker::setStreamDelayForTesting(100);
        if (requestFile) {
            window.openFile(requested);
            QTest::keyClick(&window, Qt::Key_Right);   // ještě v seznamu původní složky
        } else {
            dropFolder(window, QFileInfo(other).canonicalFilePath());
        }
        QAction *rotate = actionByToolTip(window, QStringLiteral("Otočit doprava"));
        QTRY_VERIFY(rotate->isEnabled());
        rotate->trigger();
        QCOMPARE(shownSize(window), QSize(32, 64));

        QTRY_VERIFY_WITH_TIMEOUT(answers.problems().isEmpty(), 5000);
        QTest::qWait(300);
        VERIFY_ANSWERS(answers);
        if (leave) {
            QCOMPARE(panel->count(), kManyFiles);
            QCOMPARE(shownSize(window), QSize(64, 32));
            if (requestFile) {
                QCOMPARE(currentPath(*panel), requested);
            }
        } else {
            QCOMPARE(panel->count(), 2);
            QCOMPARE(currentPath(*panel), at("a.png"));
            QCOMPARE(shownSize(window), QSize(32, 64));
            QTest::keyClick(&window, Qt::Key_D);
            QCOMPARE(files(), QStringList{"b.png"});
        }
        window.close();
    }

    // Prázdná složka se maže bez dotazu; než se ukáže, je v okně ještě ta předchozí.
    void scan_folderNotShownYetIsNotDeleted()
    {
        makeWide({"a.png"});
        const QString empty = m_temp->path() + QStringLiteral("/prazdna");
        QVERIFY(QDir().mkpath(empty + "/Delete"));
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 1));
        Answers none;
        dropFolder(window, empty);
        actionByToolTip(window, QStringLiteral("Smazat složku Delete"))->trigger();
        actionByToolTip(window, QStringLiteral("Smazat celou aktuální složku"))->trigger();
        VERIFY_ANSWERS(none);
        QVERIFY(QFileInfo::exists(empty + "/Delete"));
        window.close();
    }

    void scan_captureIsNotLostInEmptyFolder()
    {
        makeWide({"a.png"});
        const QString empty = m_temp->path() + QStringLiteral("/prazdna");
        QVERIFY(QDir().mkpath(empty));
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 1));
        Answers answers({{kNo}, {kYes}});
        dropFolder(window, empty);
        showCapture(window);
        QTest::qWait(500);
        QCOMPARE(shownSize(window), QSize(50, 40));
        window.close();
        VERIFY_ANSWERS(answers);
    }

    void scan_cancelAsksBeforeDroppingEdits()
    {
        makeWide({"a.png"});
        const QString other = m_temp->path() + QStringLiteral("/jina");
        QVERIFY(QDir().mkpath(other));
        saveColor(other + "/x.png", Qt::green, QSize(64, 32));
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 1));
        auto *loader = window.findChild<ImageLoader *>();
        const QString requested = QFileInfo(other).canonicalFilePath() + "/x.png";
        loader->request(requested);
        QTRY_VERIFY(!loader->cachedImage(requested).isNull());

        Answers answers({{kNo}});
        window.openFile(requested);   // zobrazí se hned, z cache
        actionByToolTip(window, QStringLiteral("Otočit doprava"))->trigger();
        QCOMPARE(shownSize(window), QSize(32, 64));
        QTest::keyClick(&window, Qt::Key_Escape);
        QTest::qWait(300);
        VERIFY_ANSWERS(answers);
        QCOMPARE(shownSize(window), QSize(32, 64));
        QCOMPARE(currentPath(*window.findChild<ThumbnailPanel *>()), requested);
        QTest::keyClick(&window, Qt::Key_D);
        window.close();
    }

    void scan_cancelledListIsNotTrustedForPairs()
    {
        writeConfigForBatch(/*companions=*/true);
        const QList<QStringList> batches = makeMany(m_dir, QStringLiteral(".mp4"));
        const auto video = [](QString path) { return path.replace(QLatin1String(".jpg"), QLatin1String(".mp4")); };
        QString picture;
        for (const QString &path : batches.constFirst()) {
            if (path.endsWith(QLatin1String(".jpg")) && !batches.constFirst().contains(video(path))) {
                picture = path;
                break;
            }
        }
        QVERIFY(!picture.isEmpty());
        FolderScanWorker::setStreamDelayForTesting(700);
        MainWindow window;
        window.show();
        window.openFile(picture);
        auto *panel = window.findChild<ThumbnailPanel *>();
        QTRY_VERIFY(panel->count() > 0 && currentPath(*panel) == picture);
        QTest::keyClick(&window, Qt::Key_Escape);
        QTest::keyClick(&window, Qt::Key_D);
        QVERIFY(!QFile::exists(picture));
        QVERIFY(!QFile::exists(video(picture)));
        window.close();
    }

    // ── Miniatury a ukládání ─────────────────────────────────────────────────

    void rename_reusedNameDoesNotShowOldThumbnail_data()
    {
        QTest::addColumn<bool>("sameStamp");
        QTest::newRow("different time") << false;
        QTest::newRow("same time and size") << true;
    }

    void rename_reusedNameDoesNotShowOldThumbnail()
    {
        QFETCH(bool, sameStamp);
        saveColor(at("a.png"), Qt::red);
        saveColor(at("c.png"), Qt::green);
        for (int i = 0; i < 150; ++i) {
            saveColor(at(QStringLiteral("z%1.png").arg(i, 3, 10, QLatin1Char('0'))), Qt::blue);
        }
        QCOMPARE(QFileInfo(at("a.png")).size(), QFileInfo(at("c.png")).size());
        setModified(at("a.png"), 2020);
        setModified(at("c.png"), sameStamp ? 2020 : 2021);
        MainWindow window;
        window.resize(1000, 500);
        QVERIFY(openAndWait(window, at("a.png"), 152));
        auto *panel = window.findChild<ThumbnailPanel *>();
        const auto color = [&](const QString &name) {
            for (int i = 0; i < panel->count(); ++i) {
                if (pathAt(*panel, i) == at(name)) {
                    const QIcon icon = panel->iconAt(i);
                    return icon.isNull() ? QColor() : icon.pixmap(64).toImage().pixelColor(20, 20);
                }
            }
            return QColor();
        };
        const auto isGreen = [](const QColor &c) { return c.isValid() && c.green() > 200 && c.red() < 50; };
        QTRY_VERIFY(color("a.png").red() > 200);
        QTRY_VERIFY(isGreen(color("c.png")));

        rename(window, QStringLiteral("x"));
        QTest::keyClick(&window, Qt::Key_Right);
        QTRY_VERIFY(actionByToolTip(window, QStringLiteral("Otočit doprava"))->isEnabled());
        rename(window, QStringLiteral("a"));
        QCOMPARE(QImage(at("a.png")).pixelColor(1, 1), QColor(Qt::green));

        QTest::keyClick(&window, Qt::Key_Down);   // daleko: ikona se uvolní
        QTRY_VERIFY(!color("a.png").isValid());
        QTest::keyClick(&window, Qt::Key_Up);
        QTRY_VERIFY(color("a.png").isValid());
        QVERIFY(isGreen(color("a.png")));
        window.close();
    }

    void rename_whileLoadingKeepsTheImageSavable()
    {
        makeWide({"a.png"});
        QImage noise(5000, 4000, QImage::Format_RGB32);
        QRandomGenerator(1).fillRange(reinterpret_cast<quint32 *>(noise.bits()),
                                      noise.sizeInBytes() / 4);
        QVERIFY(noise.save(at("b.png"), "PNG", 90));
        MainWindow window;
        window.show();
        window.openFile(at("a.png"));
        auto *panel = window.findChild<ThumbnailPanel *>();
        QTRY_COMPARE(panel->count(), 2);
        window.findChild<ImageLoader *>()->invalidate(at("b.png"));
        QTest::keyClick(&window, Qt::Key_Right);
        QAction *rotate = actionByToolTip(window, QStringLiteral("Otočit doprava"));
        QVERIFY(!rotate->isEnabled());   // ještě se dekóduje
        rename(window, QStringLiteral("c"));
        QTRY_VERIFY_WITH_TIMEOUT(rotate->isEnabled(), 15000);
        QCOMPARE(shownSize(window), QSize(5000, 4000));
        rotate->trigger();
        Answers answers({{QStringLiteral("Přepsat originál")}});
        actionByToolTip(window, QStringLiteral("přepsat originál"))->trigger();
        VERIFY_ANSWERS(answers);
        QCOMPARE(QImageReader(at("c.png")).size(), QSize(4000, 5000));
        window.close();
    }

    void resize_doesNotOverwriteFileReloadedUnderTheDialog()
    {
        makeWide({"a.png", "b.png"});
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 2));
        QTest::keyClick(&window, Qt::Key_Right);
        QTest::qWait(200);
        saveColor(at("a.png"), Qt::green, QSize(640, 320));
        QByteArray newer;
        {
            QFile file(at("a.png"));
            QVERIFY(file.open(QIODevice::ReadOnly));
            newer = file.readAll();
        }

        // Až po chvíli: kontrola na pozadí mezitím změněný soubor znovu načte.
        std::optional<Answers> answers;
        QTimer::singleShot(800, &window, [&] {
            answers.emplace(QList<Answers::Step>{{QStringLiteral("Přepsat originál")}, {kYes},
                                                 {QStringLiteral("OK")}});
        });
        QTest::keyClick(&window, Qt::Key_Left);   // ještě starý obrázek z paměti
        QAction *resize = actionByToolTip(window, QStringLiteral("Změnit velikost a formát"));
        QVERIFY(resize->isEnabled());
        resize->trigger();
        VERIFY_ANSWERS(*answers);
        QFile file(at("a.png"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), newer);
        window.close();
    }

    void cache_clearKeepsForeignFiles()
    {
        QTemporaryDir photos;
        QVERIFY(QDir(photos.path()).mkpath(QStringLiteral("ab")));
        for (const char *name : {"photo.jpg", "my.thumb", "ab/photo.jpg", "ab/1.thumb"}) {
            writeDummy(photos.filePath(QString::fromLatin1(name)));
        }
#ifdef Q_OS_WIN
        const QString cache = photos.path();
#else
        const QString cache = at("profil");
        QVERIFY(QFile::link(photos.path(), cache));
        QTemporaryDir outside;
        writeDummy(outside.filePath("2.thumb"));
        QVERIFY(QFile::link(outside.path(), photos.filePath("cd")));
#endif
        QCOMPARE(ThumbnailCacheManager::usage(cache).files, 1);
        QVERIFY(ThumbnailCacheManager::clearAsync(cache).result());
        QVERIFY(!QFile::exists(photos.filePath("ab/1.thumb")));
        QVERIFY(QFile::exists(photos.filePath("photo.jpg")));
        QVERIFY(QFile::exists(photos.filePath("my.thumb")));
        QVERIFY(QFile::exists(photos.filePath("ab/photo.jpg")));
#ifndef Q_OS_WIN
        QVERIFY(QFile::exists(outside.filePath("2.thumb")));
#endif
    }

    // ── Zavření okna během dávky ─────────────────────────────────────────────

    void close_waitsForRunningBatch()
    {
        makeWide({"0.png", "1.png", "2.png", "3.png", "4.png", "5.png"});
        MainWindow window;
        QVERIFY(openAndWait(window, at("0.png"), 6));
        window.findChild<ThumbnailPanel *>()->selectAll();
        BatchProgress::setStepDelayForTesting(100);
        bool closed = true;
        bool visible = false;
        QTimer::singleShot(150, &window, [&] {
            closed = window.close();
            visible = window.isVisible();
            cancelProgressDialogSoon(0);
        });
        QTest::keyClick(&window, Qt::Key_D);
        QVERIFY(!closed);
        QVERIFY(visible);
        QVERIFY(!files().isEmpty());   // zrušit šlo i po pokusu o zavření
        QVERIFY(window.close());
        QVERIFY(!window.isVisible());
    }

#ifdef Q_OS_MACOS
    void installer_waitsForRunningBatch()
    {
        makeWide({"0.png", "1.png", "2.png"});
        MainWindow window;
        QVERIFY(openAndWait(window, at("0.png"), 3));
        actionByToolTip(window, QStringLiteral("Otočit doprava"))->trigger();
        // Zamčený upravený soubor v okně zůstane, instalátor se na něj musí zeptat.
        const QByteArray locked = QFile::encodeName(at("0.png"));
        QCOMPARE(::chflags(locked.constData(), UF_IMMUTABLE), 0);
        const auto unlock = qScopeGuard([&] { ::chflags(locked.constData(), 0); });
        window.findChild<ThumbnailPanel *>()->selectAll();

        BatchProgress::setStepDelayForTesting(100);
        QStringList left;
        Answers answers({{kNo, [&](QDialog *) { left = files(); }}, {kYes}});
        QTimer::singleShot(50, &window, [&] {
            emit window.findChild<UpdateChecker *>()->installerReady();
        });
        QTest::keyClick(&window, Qt::Key_D);
        QTRY_COMPARE(left, QStringList{"0.png"});   // ptá se až po dávce
        QVERIFY(window.close());
        VERIFY_ANSWERS(answers);
    }
#endif

    // ── Vrátit ───────────────────────────────────────────────────────────────

    void undo_doesNotMoveFileThatTookTheName()
    {
        const QString target = QFileInfo(m_temp->path()).canonicalFilePath() + QStringLiteral("/cil");
        QVERIFY(QDir().mkpath(target));
        saveColor(target + "/b.png", Qt::green);
        {
            SettingsManager settings(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
                                     + QStringLiteral("/profiles/Výchozí/config.ini"));
            QVERIFY(settings.addMoveButton(QStringLiteral("Cíl"), target, QStringLiteral("#336699")) >= 0);
            settings.setMoveToolbarVisible(true);
        }
        makeWide({"a.png", "z.png"});
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 2));
        for (QPushButton *button : window.findChildren<QPushButton *>()) {
            if (button->text() == QStringLiteral("Cíl")) {
                button->click();
            }
        }
        QVERIFY(QFile::exists(target + "/a.png"));
        QVERIFY(QFile::remove(target + "/a.png"));   // smazáno mimo aplikaci

        QVERIFY(openAndWait(window, target + "/b.png", 1));
        rename(window, QStringLiteral("a"));
        QCOMPARE(files(target), QStringList{"a.png"});
        QAction *undo = actionByToolTip(window, QStringLiteral("Vrátit poslední přesunutý"));
        QVERIFY(!undo->isEnabled());
        QTest::keySequence(&window, QKeySequence(QKeySequence::Undo));
        QCOMPARE(files(target), QStringList{"a.png"});
        QCOMPARE(files(), QStringList{"z.png"});
        window.close();
    }

    void undo_revertsEditsFirst()
    {
        makeWide({"a.png", "b.png"});
        MainWindow window;
        QVERIFY(openAndWait(window, at("a.png"), 2));
        QTest::keyClick(&window, Qt::Key_D);
        QCOMPARE(files(), QStringList{"b.png"});
        QAction *undo = nullptr;
        for (QAction *action : window.findChildren<QAction *>()) {
            if (action->shortcut() == QKeySequence(QKeySequence::Undo)) {
                undo = action;
            }
        }
        QVERIFY(undo);
        QCOMPARE(undo->text(), QStringLiteral("Vrátit poslední přesun (i do Delete)"));
        QAction *rotate = actionByToolTip(window, QStringLiteral("Otočit doprava"));
        QTRY_VERIFY(rotate->isEnabled());
        rotate->trigger();
        QCOMPARE(undo->text(), QStringLiteral("Vrátit úpravy obrázku"));

        Answers answers({{kNo}, {kYes}});
        undo->trigger();
        QCOMPARE(shownSize(window), QSize(32, 64));
        undo->trigger();
        QTRY_COMPARE(shownSize(window), QSize(64, 32));
        VERIFY_ANSWERS(answers);
        QCOMPARE(files(), QStringList{"b.png"});

        QCOMPARE(undo->text(), QStringLiteral("Vrátit poslední přesun (i do Delete)"));
        undo->trigger();
        QCOMPARE(files(), (QStringList{"a.png", "b.png"}));
        window.close();
    }
};

PV_GUI_TEST_MAIN(TestReview)
#include "gui_review.moc"
