// Charakterizační testy operací, které mohou poškodit nebo ztratit soubory:
// přesun tlačítky a jeho vrácení, přejmenování, přepsání originálu, změna
// velikosti a složka Delete. Koš se nikde nepoužívá.

#include "GuiTestSupport.hpp"

#include "app/CategoryManager.hpp"

#include <QLineEdit>

#include <functional>

#ifdef Q_OS_MACOS
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

// Odpovídá na modální dialogy v pořadí, v jakém je test čeká. Dialog navíc
// zavře a zapíše, takže test nikdy nezůstane viset.
class DialogScript
{
public:
    struct Step {
        QString button;
        std::function<void(QWidget *)> prepare;
    };

    explicit DialogScript(QList<Step> steps = {})
        : m_steps(std::move(steps))
    {
        QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this] { answer(); });
        m_timer.start(20);
    }

    bool done() const { return m_steps.isEmpty() && m_unexpected.isEmpty(); }
    QString report() const
    {
        QStringList pending;
        for (const Step &step : m_steps) {
            pending.append(step.button);
        }
        return QStringLiteral("nečekané: [%1], nezodpovězené: [%2]")
            .arg(m_unexpected.join(QStringLiteral("; ")), pending.join(QStringLiteral("; ")));
    }
    // Texty hlášek (QMessageBox) nebo titulky ostatních dialogů, jak šly po sobě.
    QStringList seen() const { return m_seen; }

private:
    void answer()
    {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog || !dialog->isVisible() || qobject_cast<QProgressDialog *>(dialog)) {
            return;
        }
        auto *box = qobject_cast<QMessageBox *>(dialog);
        const QString text = box ? box->text() : dialog->windowTitle();
        if (!m_steps.isEmpty()) {
            for (QAbstractButton *button : dialog->findChildren<QAbstractButton *>()) {
                if (button->text().remove(QLatin1Char('&')) == m_steps.first().button) {
                    const Step step = m_steps.takeFirst();
                    m_seen.append(text);
                    if (step.prepare) {
                        step.prepare(dialog);
                    }
                    button->click();
                    return;
                }
            }
        }
        m_unexpected.append(text);
        dialog->done(QDialog::Rejected);
    }

    QTimer m_timer;
    QList<Step> m_steps;
    QStringList m_seen;
    QStringList m_unexpected;
};

// Soubor, který nejde přejmenovat ani přesunout (ale číst ano).
class Immovable
{
public:
    explicit Immovable(const QString &path)
#ifdef Q_OS_MACOS
        : m_path(QFile::encodeName(path))
    {
        m_locked = ::chflags(m_path.constData(), UF_IMMUTABLE) == 0;
    }
    ~Immovable() { ::chflags(m_path.constData(), 0); }
#else
        : m_file(path)
    {
#ifdef Q_OS_WIN
        // Otevřený soubor nejde na Windows přejmenovat.
        m_locked = m_file.open(QIODevice::ReadOnly);
#endif
    }
#endif
    bool locked() const { return m_locked; }

private:
#ifdef Q_OS_MACOS
    QByteArray m_path;
#else
    QFile m_file;
#endif
    bool m_locked = false;
};

QByteArray contents(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<soubor chybí>");
}

QByteArray writeRandom(const QString &path, int size = 4096)
{
    QByteArray data(size, Qt::Uninitialized);
    for (char &c : data) {
        c = static_cast<char>(QRandomGenerator::global()->bounded(256));
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size()) {
        return {};
    }
    return data;
}

QStringList filesIn(const QString &dir)
{
    return QDir(dir).entryList(QDir::Files | QDir::Hidden, QDir::Name);
}

// removeTestConfig() maže jen cestu s „qttest“, AppConfigLocation ji na macOS
// neobsahuje — bez tohoto by tlačítka a štítky přecházely mezi testy.
void removeOwnConfig()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.contains(QLatin1String("PictureViewerGuiTest_gui_fileops"))) {
        QDir(dir).removeRecursively();
    }
}

QString profileDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
           + QStringLiteral("/profiles/Výchozí");
}

// Konfigurace s jedním tlačítkem přesunu; musí vzniknout dřív než okno.
void writeConfigWithMoveButton(const QString &target)
{
    writeConfigForBatch(true);
    SettingsManager settings(profileDir() + QStringLiteral("/config.ini"));
    QVERIFY(settings.addMoveButton(QStringLiteral("Cíl"), target, QStringLiteral("#336699")) >= 0);
    settings.setMoveToolbarVisible(true);
}

void tagFile(const QString &path)
{
    CategoryManager manager(profileDir() + QStringLiteral("/categories.db"));
    const Category category = manager.addCategory(QStringLiteral("Štítek"));
    QVERIFY(manager.assignCategory(path, category.id));
}

int tagCount(const QString &path)
{
    CategoryManager manager(profileDir() + QStringLiteral("/categories.db"));
    return static_cast<int>(manager.categoriesForImage(path).size());
}

QPushButton *moveButton(const QWidget &window)
{
    for (QPushButton *button : window.findChildren<QPushButton *>()) {
        if (button->text() == QStringLiteral("Cíl")) {
            return button;
        }
    }
    return nullptr;
}

bool openAndWait(MainWindow &window, const QString &file, int count)
{
    window.show();
    window.openFile(file);
    auto *panel = window.findChild<ThumbnailPanel *>();
    return QTest::qWaitFor([&] {
        return panel->count() == count
               && !statusMentions(window, QStringLiteral("Načítám složku…"));
    }, 10000);
}

bool shows(const QWidget &window, Qt::GlobalColor color)
{
    const auto *view = window.findChild<ImageView *>();
    const QImage image = view->displayedImage();
    // JPEG barvu nedrží přesně.
    const auto near = [](int a, int b) { return qAbs(a - b) < 40; };
    const QColor expected(color);
    if (image.width() < 6) {
        return false;
    }
    const QColor actual = image.pixelColor(5, 5);
    return near(actual.red(), expected.red()) && near(actual.green(), expected.green())
           && near(actual.blue(), expected.blue());
}

void selectRows(MainWindow &window, int count)
{
    auto *panel = window.findChild<ThumbnailPanel *>();
    panel->clearSelection();
    for (int row = 0; row < count; ++row) {
        panel->item(row)->setSelected(true);
    }
}

// Levá polovina červená, pravá modrá — po otočení doprava je červená nahoře.
void saveHalves(const QString &path)
{
    QImage image(64, 32, QImage::Format_RGB32);
    image.fill(Qt::blue);
    QPainter(&image).fillRect(0, 0, 32, 32, Qt::red);
    QVERIFY(image.save(path));
}

bool redIsAboveBlue(const QImage &image)
{
    double redY = 0, blueY = 0;
    int red = 0, blue = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QColor c = image.pixelColor(x, y);
            if (c.alpha() > 200 && c.red() > 200 && c.blue() < 60 && c.green() < 60) {
                redY += y;
                ++red;
            } else if (c.alpha() > 200 && c.blue() > 200 && c.red() < 60 && c.green() < 60) {
                blueY += y;
                ++blue;
            }
        }
    }
    return red > 0 && blue > 0 && redY / red + 2 < blueY / blue;
}

} // namespace

// Chyba v aplikaci: QFile::rename u zamčeného souboru zkusí kopii a smazání, a
// kopie zdědí zámek — po každém z osmi pokusů zůstane „jméno.XXXXXX“.
#ifdef Q_OS_MACOS
#define EXPECT_LOCKED_COPIES_LEFT() \
    QEXPECT_FAIL("", "zamčený soubor nechá po sobě zamčené kopie", Continue)
#else
#define EXPECT_LOCKED_COPIES_LEFT()
#endif

// Jen „skutečné“ soubory, bez zbytků po nepodařeném přesunu (viz QEXPECT_FAIL).
QStringList mediaIn(const QString &dir)
{
    return QDir(dir).entryList({QStringLiteral("*.jpg"), QStringLiteral("*.mov")}, QDir::Files,
                               QDir::Name);
}

#define VERIFY_DIALOGS(script) QVERIFY2((script).done(), qPrintable((script).report()))

class TestGuiFileOps : public QObject
{
    Q_OBJECT

private:
    // Cesty musí být kanonické (/var → /private/var), aplikace je tak ukládá.
    QScopedPointer<QTemporaryDir> m_temp;
    QString m_src;
    QString m_dst;

    QString src(const QString &name) const { return m_src + QLatin1Char('/') + name; }
    QString dst(const QString &name) const { return m_dst + QLatin1Char('/') + name; }

private slots:
    void initTestCase() { setupTestConfig(); }

    void init()
    {
        removeOwnConfig();
        m_temp.reset(new QTemporaryDir);
        QVERIFY(m_temp->isValid());
        const QString root = QFileInfo(m_temp->path()).canonicalFilePath();
        QVERIFY(QDir(root).mkdir(QStringLiteral("zdroj")));
        QVERIFY(QDir(root).mkdir(QStringLiteral("cil")));
        m_src = root + QStringLiteral("/zdroj");
        m_dst = root + QStringLiteral("/cil");
    }

    void cleanup()
    {
#ifdef Q_OS_MACOS
        // Zamčené zbytky by dočasnou složku nedovolily smazat.
        QDirIterator it(m_temp->path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            ::chflags(QFile::encodeName(it.next()).constData(), 0);
        }
#endif
        m_temp.reset();
    }

    void cleanupTestCase() { removeOwnConfig(); }

    // Pár se nesmí rozpojit ani cestou tam, ani zpět; štítky jdou se souborem.
    void move_takesCompanionVideoAndUndoBringsBothBack()
    {
        writeConfigWithMoveButton(m_dst);
        saveColor(src("a.jpg"), Qt::red);
        const QByteArray video = writeRandom(src("a.mov"));
        saveColor(src("z.jpg"), Qt::blue);
        const QByteArray photo = contents(src("a.jpg"));
        tagFile(src("a.jpg"));

        DialogScript dialogs;
        MainWindow window;
        QVERIFY(openAndWait(window, src("a.jpg"), 3));
        QPushButton *button = moveButton(window);
        QVERIFY(button);
        QTRY_VERIFY(button->isEnabled());
        button->click();

        QCOMPARE(filesIn(m_dst), (QStringList{"a.jpg", "a.mov"}));
        QCOMPARE(filesIn(m_src), (QStringList{"z.jpg"}));
        QCOMPARE(tagCount(dst("a.jpg")), 1);
        QTRY_VERIFY(shows(window, Qt::blue));

        QAction *undo = actionByToolTip(window, QStringLiteral("Vrátit poslední přesunutý"));
        QVERIFY(undo && undo->isEnabled());
        undo->trigger();

        QCOMPARE(filesIn(m_dst), QStringList());
        QCOMPARE(contents(src("a.jpg")), photo);
        QCOMPARE(contents(src("a.mov")), video);
        QCOMPARE(tagCount(src("a.jpg")), 1);
        QTRY_VERIFY(shows(window, Qt::red));
        VERIFY_DIALOGS(dialogs);
        window.close();
    }

    // Na původním místě mezitím vznikl jiný soubor: nepřepsat, nerozdělit pár
    // a vrácení musí jít zopakovat.
    void moveUndo_occupiedOriginalPlaceOverwritesNothing()
    {
        writeConfigWithMoveButton(m_dst);
        saveColor(src("a.jpg"), Qt::red);
        const QByteArray video = writeRandom(src("a.mov"));
        saveColor(src("z.jpg"), Qt::blue);
        const QByteArray photo = contents(src("a.jpg"));

        MainWindow window;
        QVERIFY(openAndWait(window, src("a.jpg"), 3));
        QPushButton *button = moveButton(window);
        QVERIFY(button);
        QTRY_VERIFY(button->isEnabled());
        button->click();
        QCOMPARE(filesIn(m_dst), (QStringList{"a.jpg", "a.mov"}));

        const QByteArray occupant = writeRandom(src("a.jpg"), 100);
        QAction *undo = actionByToolTip(window, QStringLiteral("Vrátit poslední přesunutý"));
        {
            DialogScript dialogs({{QStringLiteral("OK"), {}}});
            undo->trigger();
            VERIFY_DIALOGS(dialogs);
            QVERIFY2(dialogs.seen().value(0).contains(QStringLiteral("soubor 'a.jpg' existuje")),
                     qPrintable(dialogs.seen().value(0)));
        }
        QCOMPARE(contents(src("a.jpg")), occupant);
        QCOMPARE(contents(dst("a.jpg")), photo);
        QCOMPARE(contents(dst("a.mov")), video);
        QVERIFY(!QFile::exists(src("a.mov")));
        QVERIFY(undo->isEnabled());

        QVERIFY(QFile::remove(src("a.jpg")));
        DialogScript dialogs;
        undo->trigger();
        QCOMPARE(contents(src("a.jpg")), photo);
        QCOMPARE(contents(src("a.mov")), video);
        VERIFY_DIALOGS(dialogs);
        window.close();
    }

    // Jeden zamčený soubor nesmí shodit dávku ani zůstat nepovšimnut.
    void moveBatch_lockedFileIsReportedAndOthersMove()
    {
        writeConfigWithMoveButton(m_dst);
        saveColor(src("a.jpg"), Qt::red);
        saveColor(src("b.jpg"), Qt::green);
        saveColor(src("c.jpg"), Qt::blue);
        const QByteArray locked = contents(src("b.jpg"));
        const Immovable lock(src("b.jpg"));
        if (!lock.locked()) {
            QSKIP("na tomto systému soubor nejde zamknout proti přesunu");
        }

        DialogScript dialogs;
        MainWindow window;
        QVERIFY(openAndWait(window, src("a.jpg"), 3));
        QPushButton *button = moveButton(window);
        QVERIFY(button);
        selectRows(window, 3);
        QTRY_VERIFY(button->isEnabled());
        button->click();

        QCOMPARE(mediaIn(m_dst), (QStringList{"a.jpg", "c.jpg"}));
        QCOMPARE(filesIn(m_src), (QStringList{"b.jpg"}));
        EXPECT_LOCKED_COPIES_LEFT();
        QCOMPARE(filesIn(m_dst), (QStringList{"a.jpg", "c.jpg"}));
        QCOMPARE(contents(src("b.jpg")), locked);
        QTRY_VERIFY(statusMentions(window, QStringLiteral(
            "Přesunuto 2 souborů do 'Cíl', 1 se nepodařilo přesunout.")));
        QCOMPARE(window.findChild<ThumbnailPanel *>()->count(), 1);
        VERIFY_DIALOGS(dialogs);
        window.close();
    }

    // Kolize jména v cíli: zrušení nic nezmění, přejmenování nic nepřepíše —
    // ani když uživatel napíše další obsazené jméno.
    void moveCollision_neverOverwritesTheTargetFile()
    {
        writeConfigWithMoveButton(m_dst);
        saveColor(src("a.jpg"), Qt::red);
        const QByteArray video = writeRandom(src("a.mov"));
        saveColor(src("z.jpg"), Qt::blue);
        const QByteArray photo = contents(src("a.jpg"));
        const QByteArray existing = writeRandom(dst("a.jpg"), 100);
        const QByteArray taken = writeRandom(dst("obsazeno.mov"), 100);

        MainWindow window;
        QVERIFY(openAndWait(window, src("a.jpg"), 3));
        QPushButton *button = moveButton(window);
        QVERIFY(button);
        QTRY_VERIFY(button->isEnabled());
        {
            DialogScript dialogs({{QStringLiteral("Zrušit"), {}}});
            button->click();
            VERIFY_DIALOGS(dialogs);
        }
        QCOMPARE(filesIn(m_src), (QStringList{"a.jpg", "a.mov", "z.jpg"}));
        QCOMPARE(filesIn(m_dst), (QStringList{"a.jpg", "obsazeno.mov"}));
        QCOMPARE(contents(dst("a.jpg")), existing);

        const QString rename = QStringLiteral("Přejmenovat a přesunout vše");
        DialogScript dialogs({
            // Volné jméno pro obrázek, ale obsazené pro jeho video.
            {rename, [](QWidget *d) { d->findChild<QLineEdit *>()->setText("obsazeno"); }},
            {QStringLiteral("OK"), {}},
            {rename, {}},   // nabídnuté volné jméno
        });
        button->click();
        VERIFY_DIALOGS(dialogs);

        QCOMPARE(filesIn(m_dst),
                 (QStringList{"a (1).jpg", "a (1).mov", "a.jpg", "obsazeno.mov"}));
        QCOMPARE(contents(dst("a.jpg")), existing);
        QCOMPARE(contents(dst("obsazeno.mov")), taken);
        QCOMPARE(contents(dst("a (1).jpg")), photo);
        QCOMPARE(contents(dst("a (1).mov")), video);
        QCOMPARE(filesIn(m_src), (QStringList{"z.jpg"}));
        window.close();
    }

    // Pár se přejmenuje celý, nebo vůbec.
    void rename_takesCompanionAndRollsBackWhenItFails()
    {
        writeConfigForBatch(true);
        saveColor(src("a.jpg"), Qt::red);
        const QByteArray video = writeRandom(src("a.mov"));
        const QByteArray photo = contents(src("a.jpg"));
        const auto typeName = [](const QString &name) {
            return [name](QWidget *d) { d->findChild<QLineEdit *>()->setText(name); };
        };

        MainWindow window;
        QVERIFY(openAndWait(window, src("a.jpg"), 2));
        QAction *rename = actionByToolTip(window, QStringLiteral("Přejmenovat obrázek"));
        QVERIFY(rename);
        QTRY_VERIFY(rename->isEnabled());
        {
            DialogScript dialogs({{QStringLiteral("OK"), typeName("b")}});
            rename->trigger();
            VERIFY_DIALOGS(dialogs);
        }
        QCOMPARE(filesIn(m_src), (QStringList{"b.jpg", "b.mov"}));
        QCOMPARE(contents(src("b.jpg")), photo);
        QCOMPARE(contents(src("b.mov")), video);

        const Immovable lock(src("b.mov"));
        if (!lock.locked()) {
            QSKIP("na tomto systému soubor nejde zamknout proti přejmenování");
        }
        DialogScript dialogs({{QStringLiteral("OK"), typeName("c")}});
        rename->trigger();
        VERIFY_DIALOGS(dialogs);
        QCOMPARE(mediaIn(m_src), (QStringList{"b.jpg", "b.mov"}));
        QCOMPARE(contents(src("b.jpg")), photo);
        QCOMPARE(contents(src("b.mov")), video);
        EXPECT_LOCKED_COPIES_LEFT();
        QCOMPARE(filesIn(m_src), (QStringList{"b.jpg", "b.mov"}));
        QTRY_VERIFY(statusMentions(window, QStringLiteral("Nepodařilo se přejmenovat: b.mov")));
        window.close();
    }

    // Jiný program soubor mezitím přepsal — „Uložit“ ho nesmí zničit.
    void save_isRefusedWhenFileChangedOnDisk()
    {
        writeConfigForBatch(false);
        saveHalves(src("a.png"));

        MainWindow window;
        QVERIFY(openAndWait(window, src("a.png"), 1));
        QAction *rotate = actionByToolTip(window, QStringLiteral("Otočit doprava"));
        QAction *save = actionByToolTip(window, QStringLiteral("Uložit upravenou kopii"));
        QTRY_VERIFY(rotate->isEnabled());
        rotate->trigger();
        QTRY_VERIFY(save->isEnabled());

        saveColor(src("a.png"), Qt::green, QSize(200, 150));
        QFile file(src("a.png"));
        QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.setFileTime(QDateTime::currentDateTime().addSecs(60),
                                 QFileDevice::FileModificationTime));
        file.close();
        const QByteArray changed = contents(src("a.png"));

        DialogScript dialogs({{QStringLiteral("Ano"), {}}, {QStringLiteral("OK"), {}}});
        save->trigger();
        VERIFY_DIALOGS(dialogs);
        QVERIFY2(dialogs.seen().value(1).contains(QStringLiteral("na disku změnil")),
                 qPrintable(dialogs.seen().value(1)));
        QCOMPARE(contents(src("a.png")), changed);
        QCOMPARE(filesIn(m_src), (QStringList{"a.png"}));

        window.close();
    }

    // Uloží se otočené body, štítek zůstane a miniatura se obnoví.
    void save_writesRotatedPixelsKeepsTagAndRefreshesThumbnail()
    {
        writeConfigForBatch(false);
        saveHalves(src("a.png"));
        tagFile(src("a.png"));

        MainWindow window;
        QVERIFY(openAndWait(window, src("a.png"), 1));
        auto *panel = window.findChild<ThumbnailPanel *>();
        QTRY_VERIFY(!panel->iconAt(0).isNull());
        QAction *rotate = actionByToolTip(window, QStringLiteral("Otočit doprava"));
        QAction *save = actionByToolTip(window, QStringLiteral("Uložit upravenou kopii"));
        QTRY_VERIFY(rotate->isEnabled());
        rotate->trigger();
        QTRY_VERIFY(save->isEnabled());

        DialogScript dialogs({{QStringLiteral("Ano"), {}}});
        save->trigger();
        VERIFY_DIALOGS(dialogs);

        const QImage saved(src("a.png"));
        QCOMPARE(saved.size(), QSize(32, 64));
        QCOMPARE(saved.pixelColor(16, 8), QColor(Qt::red));
        QCOMPARE(saved.pixelColor(16, 56), QColor(Qt::blue));
        QCOMPARE(filesIn(m_src), (QStringList{"a.png"}));
        QCOMPARE(tagCount(src("a.png")), 1);
        QTRY_VERIFY(redIsAboveBlue(panel->iconAt(0).pixmap(192, 192).toImage()));
        QVERIFY(!save->isEnabled());
        window.close();
    }

    // „Uložit jako nový soubor“ z dialogu velikosti nechá originál být.
    void resize_toNewFileLeavesOriginalUntouched()
    {
        writeConfigForBatch(false);
        saveHalves(src("a.png"));
        const QByteArray original = contents(src("a.png"));

        MainWindow window;
        QVERIFY(openAndWait(window, src("a.png"), 1));
        QAction *resize = actionByToolTip(window, QStringLiteral("Změnit velikost a formát"));
        QTRY_VERIFY(resize->isEnabled());

        DialogScript dialogs({
            {QStringLiteral("Uložit jako nový soubor…"),
             [](QWidget *d) { d->findChild<QSlider *>()->setValue(50); }},
            {QStringLiteral("Stejné umístění jako originál"), {}},
        });
        resize->trigger();
        VERIFY_DIALOGS(dialogs);

        QCOMPARE(filesIn(m_src), (QStringList{"a.png", "a_32x16.png"}));
        QCOMPARE(contents(src("a.png")), original);
        QCOMPARE(QImage(src("a_32x16.png")).size(), QSize(32, 16));
        window.close();
    }

    // Vrácení ze složky Delete dá přesně tytéž bajty a starší stejnojmenný
    // soubor v Delete nechá být.
    void deleteFolder_undoRestoresBytes()
    {
        writeConfigForBatch(true);
        saveColor(src("a.jpg"), Qt::red);
        const QByteArray video = writeRandom(src("a.mov"), 100000);
        saveColor(src("z.jpg"), Qt::blue);
        const QByteArray photo = contents(src("a.jpg"));
        QVERIFY(QDir(m_src).mkdir(QStringLiteral("Delete")));
        const QByteArray older = writeRandom(src("Delete/a.jpg"), 100);

        DialogScript dialogs;
        MainWindow window;
        QVERIFY(openAndWait(window, src("a.jpg"), 3));
        QAction *undo = actionByToolTip(window, QStringLiteral("Vrátit poslední soubor"));
        QVERIFY(undo);
        QTest::keyClick(&window, Qt::Key_D);

        QCOMPARE(filesIn(m_src), (QStringList{"z.jpg"}));
        QCOMPARE(filesIn(src("Delete")), (QStringList{"a (2).jpg", "a (2).mov", "a.jpg"}));
        QVERIFY(undo->isEnabled());
        undo->trigger();

        QCOMPARE(contents(src("a.jpg")), photo);
        QCOMPARE(contents(src("a.mov")), video);
        QCOMPARE(filesIn(src("Delete")), (QStringList{"a.jpg"}));
        QCOMPARE(contents(src("Delete/a.jpg")), older);
        QTRY_VERIFY(shows(window, Qt::red));
        VERIFY_DIALOGS(dialogs);
        window.close();
    }

    // Čtyři souběžné seznamy v config.ini se po smazání prostředního tlačítka
    // nesmí rozjet — jinak by tlačítko přesouvalo do cizí složky.
    void moveButtons_stayAlignedAfterRemovingTheMiddleOne()
    {
        const QString path = src("config.ini");
        const QStringList names{"Krajina, hory", "Rodina", "Práce \"2024\""};
        const QStringList folders{dst("a, b"), dst("rodina"), dst("práce")};
        const QStringList colors{"#112233", "#445566", "#778899"};
        QList<int> ids;
        {
            SettingsManager settings(path);
            for (int i = 0; i < 3; ++i) {
                ids.append(settings.addMoveButton(names.at(i), folders.at(i), colors.at(i)));
            }
            QVERIFY(settings.removeMoveButton(ids.at(1)));
        }
        {
            SettingsManager settings(path);
            const QList<MoveButtonInfo> buttons = settings.moveButtons();
            QCOMPARE(buttons.size(), 2);
            for (int i = 0; i < 2; ++i) {
                const int source = i == 0 ? 0 : 2;
                QCOMPARE(buttons.at(i).id, ids.at(source));
                QCOMPARE(buttons.at(i).name, names.at(source));
                QCOMPARE(buttons.at(i).folder, folders.at(source));
                QCOMPARE(buttons.at(i).color, colors.at(source));
            }
            // Jediný zbylý prvek se v INI ukládá jinak než seznam.
            QVERIFY(settings.removeMoveButton(ids.at(0)));
        }
        SettingsManager settings(path);
        const QList<MoveButtonInfo> buttons = settings.moveButtons();
        QCOMPARE(buttons.size(), 1);
        QCOMPARE(buttons.at(0).name, names.at(2));
        QCOMPARE(buttons.at(0).folder, folders.at(2));
        QCOMPARE(buttons.at(0).color, colors.at(2));
        QVERIFY(!ids.contains(settings.addMoveButton("Nové", m_dst)));
    }
};

PV_GUI_TEST_MAIN(TestGuiFileOps)
#include "gui_fileops.moc"
