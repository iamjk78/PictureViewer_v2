// Toolbary a status bar: fokus po kliknutí, texty akcí, přetečení do »,
// přístupné názvy, stav přepínačů a zpětná vazba oblíbených.

#include "GuiTestSupport.hpp"

#include "app/CategoryManager.hpp"

#include <QMenu>
#include <QMenuBar>
#include <QStatusBar>
#include <QStyleFactory>
#include <QToolButton>
#include <QWidgetAction>

namespace {

QString profileDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
           + QStringLiteral("/profiles/Výchozí");
}

// Konfigurace a štítky musí vzniknout dřív než okno.
void prepare(const QString &root, int favourites, int labels, int moves)
{
    writeConfigForBatch(true);
    SettingsManager settings(profileDir() + QStringLiteral("/config.ini"));
    for (int i = 1; i <= favourites; ++i) {
        const QString folder = QStringLiteral("%1/Oblíbená %2").arg(root).arg(i);
        QVERIFY(QDir().mkpath(folder));
        QVERIFY(settings.addFavoriteFolder(folder, QStringLiteral("#336699")));
    }
    for (int i = 1; i <= moves; ++i) {
        QVERIFY(settings.addMoveButton(QStringLiteral("Přesun %1").arg(i), root,
                                       QStringLiteral("#669933")) >= 0);
    }
    settings.setFavoritesToolbarVisible(true);
    settings.setCategoriesToolbarVisible(true);
    settings.setMoveToolbarVisible(true);
    CategoryManager manager(profileDir() + QStringLiteral("/categories.db"));
    for (int i = 1; i <= labels; ++i) {
        QVERIFY(manager.addCategory(QStringLiteral("Štítek číslo %1").arg(i), QColor(Qt::black)).id > 0);
    }
}

QPushButton *button(const QWidget &window, const QString &text)
{
    for (QPushButton *candidate : window.findChildren<QPushButton *>()) {
        if (candidate->text() == text) {
            return candidate;
        }
    }
    return nullptr;
}

QPushButton *filterButton(const QWidget &window, const QString &label)
{
    for (QPushButton *candidate : window.findChildren<QPushButton *>()) {
        if (candidate->accessibleName() == QStringLiteral("Filtr podle štítku ") + label) {
            return candidate;
        }
    }
    return nullptr;
}

QList<QAbstractButton *> chromeButtons(const MainWindow &window)
{
    QList<QAbstractButton *> buttons;
    for (const QToolBar *toolbar : window.findChildren<QToolBar *>()) {
        for (QAbstractButton *candidate : toolbar->findChildren<QAbstractButton *>()) {
            if (candidate->objectName() != QLatin1String("qt_toolbar_ext_button")) {
                buttons.append(candidate);
            }
        }
    }
    buttons.append(window.statusBar()->findChildren<QAbstractButton *>());
    return buttons;
}

bool hasLetter(const QString &text)
{
    return std::any_of(text.begin(), text.end(), [](QChar c) { return c.isLetter(); });
}

void collectMenuActions(const QMenu *menu, QList<QAction *> &out)
{
    for (QAction *action : menu->actions()) {
        if (action->isSeparator()) {
            continue;
        }
        out.append(action);
        if (action->menu() != nullptr) {
            collectMenuActions(action->menu(), out);
        }
    }
}

QPalette darkPalette()
{
    QPalette palette(QColor(45, 45, 45), QColor(30, 30, 30));
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) {
        palette.setColor(role, Qt::white);
    }
    return palette;
}

} // namespace

class TestToolbars : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { setupTestConfig(); }
    void init() { removeTestConfig(); }
    void cleanupTestCase() { removeTestConfig(); }

    void clickDoesNotTakeFocus()
    {
        QTemporaryDir dir;
        prepare(dir.path(), 1, 1, 1);
        makeImages(dir.path(), 2);
        MainWindow window;
        window.show();
        window.openFile(dir.filePath("img_1.jpg"));
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = window.findChild<ImageView *>();
        QTRY_VERIFY(!view->displayedImage().isNull());

        for (QAbstractButton *candidate : chromeButtons(window)) {
            QVERIFY2(!(candidate->focusPolicy() & Qt::ClickFocus),
                     qPrintable(candidate->text() + ' ' + candidate->toolTip()));
        }
        // Start ani přepnutí obsahu nesmí nechat fokus na tlačítku.
        QVERIFY(!qobject_cast<QAbstractButton *>(QApplication::focusWidget()));

        QPushButton *label = button(window, QStringLiteral("Štítek číslo 1"));
        QVERIFY(label);
        QTRY_VERIFY(label->isEnabled() && label->isVisible());
        view->setFocus();
        QTest::mouseClick(label, Qt::LeftButton);
        QCOMPARE(QApplication::focusWidget(), view);

        // Po přestavění tlačítek (nové prvky) platí totéž.
        actionByToolTip(window, "Přidat aktuální složku do oblíbených")->trigger();
        QPushButton *added = button(window, QFileInfo(dir.path()).fileName());
        QVERIFY(added);
        QCOMPARE(added->focusPolicy(), Qt::TabFocus);
    }

    void actionsHaveText()
    {
        MainWindow window;
        QList<QAction *> actions;
        for (QAction *top : window.menuBar()->actions()) {
            collectMenuActions(top->menu(), actions);
        }
        for (const QToolBar *toolbar : window.findChildren<QToolBar *>()) {
            for (QAction *action : toolbar->actions()) {
                if (!action->isSeparator() && !qobject_cast<QWidgetAction *>(action)) {
                    actions.append(action);
                }
            }
        }
        for (const QAction *action : actions) {
            QVERIFY2(!action->text().isEmpty(), qPrintable(action->toolTip()));
        }
        // Hlavní toolbar zůstává jen ikonový.
        auto *open = actionByToolTip(window, "Otevřít složku");
        auto *main = window.findChild<QToolBar *>("mainToolbar");
        auto *openButton = qobject_cast<QToolButton *>(main->widgetForAction(open));
        QCOMPARE(openButton->toolButtonStyle(), Qt::ToolButtonIconOnly);
    }

    void buttonsThatDoNotFitStayReachable()
    {
        QTemporaryDir dir;
        prepare(dir.path(), 10, 10, 10);
        makeImages(dir.path(), 1);
        CategoryManager manager(profileDir() + QStringLiteral("/categories.db"));
        for (const Category &category : manager.allCategories().mid(0, 5)) {
            QVERIFY(manager.assignCategory(QFileInfo(dir.filePath("img_1.jpg")).canonicalFilePath(),
                                           category.id));
        }
        MainWindow window;
        window.resize(800, 600);
        window.show();
        window.openFile(dir.filePath("img_1.jpg"));
        // Filtr nabízí jen přiřazené štítky (první z nich podle abecedy je „1“).
        QTRY_VERIFY(filterButton(window, "Štítek číslo 1"));
        QCOMPARE(window.width(), 800);

        for (const auto &[name, first, last] :
             {std::tuple{"favoritesToolbar", "Oblíbená 1", "Oblíbená 10"},
              std::tuple{"moveToolbar", "Přesun 1", "Přesun 10"},
              std::tuple{"categoriesToolbar", "Štítek číslo 1", "Štítek číslo 9"}}) {
            auto *toolbar = window.findChild<QToolBar *>(name);
            auto *extension = toolbar->findChild<QToolButton *>("qt_toolbar_ext_button");
            QTRY_VERIFY2(extension->isVisible(), name);
            QVERIFY2(button(window, first)->isVisible(), name);
            QVERIFY2(!button(window, last)->isVisible(), name);
            QTest::mouseClick(extension, Qt::LeftButton);
            QTRY_VERIFY2(button(window, last)->isVisible(), name);
            for (QPushButton *candidate : toolbar->findChildren<QPushButton *>()) {
                if (!candidate->isVisible()) {
                    continue;
                }
                QVERIFY2(toolbar->rect().contains(candidate->geometry()), qPrintable(candidate->text()));
                QVERIFY2(candidate->width() >= candidate->minimumSizeHint().width(),
                         qPrintable(candidate->text()));
            }
            QTest::mouseClick(extension, Qt::LeftButton);
        }
    }

    void controlsHaveAccessibleNames()
    {
        QTemporaryDir dir;
        prepare(dir.path(), 1, 1, 1);
        MainWindow window;
        for (const QAbstractButton *candidate : chromeButtons(window)) {
            // Šipky navigace složek mění text za běhu: pevný název by zastaral.
            if (candidate->parentWidget()->objectName() == QLatin1String("folderNavToolbar")
                && qobject_cast<const QPushButton *>(candidate)) {
                QVERIFY(candidate->accessibleName().isEmpty());
                continue;
            }
            const QString name = candidate->accessibleName().isEmpty() ? candidate->text()
                                                                       : candidate->accessibleName();
            QVERIFY2(hasLetter(name), qPrintable(candidate->text() + ' ' + candidate->toolTip()));
        }
        QCOMPARE(button(window, "Oblíbená 1")->accessibleName(), QStringLiteral("Oblíbená složka Oblíbená 1"));
    }

    void fitCheckBoxesAreLabelledAndDoNotWidenWindow()
    {
        MainWindow window;
        const auto boxes = window.findChildren<QCheckBox *>();
        QCOMPARE(boxes.at(0)->text(), QStringLiteral("Zmenšit na okno"));
        QCOMPARE(boxes.at(1)->text(), QStringLiteral("Zvětšit na okno"));
        window.resize(800, 600);
        window.show();
        boxes.at(0)->parentWidget()->show();
        window.statusBar()->findChildren<QLabel *>().first()->setText(QString(200, QLatin1Char('x')));
        QTest::qWait(50);
        QCOMPARE(window.width(), 800);
        for (const QCheckBox *box : {boxes.at(0), boxes.at(1)}) {
            QVERIFY2(box->width() >= box->sizeHint().width(), qPrintable(box->text()));
        }
        qInfo() << "minimum width" << window.minimumSizeHint().width()
                << window.statusBar()->minimumSizeHint().width();
        QVERIFY(window.statusBar()->minimumSizeHint().width() < 500);
    }

    void checkedStateIsVisible()
    {
        QTemporaryDir dir;
        prepare(dir.path(), 0, 1, 0);
        makeImages(dir.path(), 1);
        const QPalette original = QApplication::palette();
        const auto restore = qScopeGuard([original] { QApplication::setPalette(original); });
        for (const QPalette &palette : {original, darkPalette()}) {
            QApplication::setPalette(palette);
            MainWindow window;
            window.show();
            window.openFile(dir.filePath("img_1.jpg"));
            QPushButton *label = button(window, "Štítek číslo 1");
            QTRY_VERIFY(label && label->isEnabled() && label->isVisible());
            auto *main = window.findChild<QToolBar *>("mainToolbar");
            QAction *cropAction = actionByToolTip(window, "Ořez obrázku");
            QWidget *crop = main->widgetForAction(cropAction);
            QTRY_VERIFY(cropAction->isEnabled());
            const QImage cropOff = crop->grab().toImage();
            cropAction->setChecked(true);
            QVERIFY(crop->grab().toImage() != cropOff);

            // Rámeček zapnutého štítku musí být proti pozadí okna dobře vidět.
            label->setChecked(true);
            const QImage on = label->grab().toImage();
            const int border = on.pixelColor(on.width() / 2, qRound(on.devicePixelRatio())).lightness();
            const int background = QApplication::palette().color(QPalette::Window).lightness();
            QVERIFY2(qAbs(border - background) > 150, qPrintable(QString::number(border)));
        }
    }

    void favouritesReportWhatHappened()
    {
        QTemporaryDir dir;
        prepare(dir.path(), 9, 0, 0);
        QVERIFY(QDir(dir.path()).mkpath("desátá"));
        QVERIFY(QDir(dir.path()).mkpath("jedenáctá"));
        makeImages(dir.filePath("desátá"), 1);
        makeImages(dir.filePath("jedenáctá"), 1);
        MainWindow window;
        window.show();
        QAction *add = actionByToolTip(window, "Přidat aktuální složku do oblíbených");

        window.openFile(dir.filePath("desátá/img_1.jpg"));
        QTRY_VERIFY(!window.findChild<ImageView *>()->displayedImage().isNull());
        add->trigger();
        QVERIFY(statusMentions(window, "„desátá“ přidána do oblíbených"));
        QVERIFY(statusMentions(window, "10 z 10"));
        add->trigger();
        QVERIFY(statusMentions(window, "už v oblíbených je"));

        window.openFile(dir.filePath("jedenáctá/img_1.jpg"));
        QTRY_VERIFY(statusMentions(window, "img_1.jpg"));
        clickMessageBoxButtonSoon("OK", 200);
        add->trigger();
        QVERIFY(statusMentions(window, "maximálně 10"));

        // Odebrání přes kontextovou nabídku tlačítka.
        QTimer::singleShot(200, [] {
            if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                menu->actions().first()->trigger();
                menu->close();
            }
        });
        emit button(window, "desátá")->customContextMenuRequested(QPoint());
        QVERIFY(statusMentions(window, "„desátá“ odebrána z oblíbených"));
        // Přestavění nesmí nechat v toolbaru stará tlačítka.
        QTRY_COMPARE(window.findChild<QToolBar *>("favoritesToolbar")->findChildren<QPushButton *>().size(), 9);
    }
};

PV_GUI_TEST_MAIN(TestToolbars)
#include "gui_toolbars.moc"
