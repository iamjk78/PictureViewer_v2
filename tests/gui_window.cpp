// Testy okna jako celku: nabídky a zkratky, hlášení bez stavového řádku,
// úvodní nápověda, geometrie profilů, potvrzování mazání a tlačítko ▼.

#include "GuiTestSupport.hpp"

#include "app/Application.hpp"
#include "app/ThumbnailCacheManager.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QTranslator>

namespace {

QAction *actionByText(const QObject &window, const QString &text)
{
    for (QAction *action : window.findChildren<QAction *>()) {
        if (action->text() == text) {
            return action;
        }
    }
    return nullptr;
}

QMenu *menuByTitle(MainWindow &window, const QString &title)
{
    for (QAction *action : window.menuBar()->actions()) {
        if (action->text() == title) {
            return action->menu();
        }
    }
    return nullptr;
}

QPushButton *navButton(const MainWindow &window, const QString &arrow)
{
    const auto *toolbar = window.findChild<QToolBar *>(QStringLiteral("folderNavToolbar"));
    for (QPushButton *button : toolbar->findChildren<QPushButton *>()) {
        if (button->text().startsWith(arrow)) {
            return button;
        }
    }
    return nullptr;
}

QWidget *overlay(const MainWindow &window)
{
    return window.findChild<QWidget *>(QStringLiteral("statusOverlay"));
}

QWidget *emptyHint(const MainWindow &window)
{
    return window.findChild<QWidget *>(QStringLiteral("emptyHint"));
}

ThumbnailPanel *openImages(MainWindow &window, const QTemporaryDir &dir, int count)
{
    makeImages(dir.path(), count);
    window.show();
    window.activateWindow();
    window.openFile(dir.filePath("img_1.jpg"));
    auto *panel = window.findChild<ThumbnailPanel *>();
    [&] { QTRY_COMPARE(panel->count(), count); }();
    QTest::qWait(200);
    return panel;
}

// Volitelné snímky pro kontrolu vzhledu: PV_GRAB_DIR=<složka>.
void grab(QWidget &widget, const QString &name)
{
    const QString dir = qEnvironmentVariable("PV_GRAB_DIR");
    if (!dir.isEmpty()) {
        widget.grab().save(QDir(dir).filePath(name + QStringLiteral(".png")));
    }
}

QPalette darkPalette()
{
    QPalette p(QColor("#2b2b2b"));
    p.setColor(QPalette::Base, QColor("#1e1e1e"));
    p.setColor(QPalette::WindowText, QColor("#e8e8e8"));
    p.setColor(QPalette::Text, QColor("#e8e8e8"));
    p.setColor(QPalette::ButtonText, QColor("#e8e8e8"));
    return p;
}

QString config()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
}

QVariant profileValue(const QString &profile, const QString &key)
{
    return QSettings(config() + "/profiles/" + profile + "/config.ini", QSettings::IniFormat).value(key);
}

void writeProfiles(const QStringList &names)
{
    QDir().mkpath(config());
    QSettings ini(config() + "/profiles.ini", QSettings::IniFormat);
    ini.setValue("General/active", names.first());
    ini.setValue("Profiles/names", names);
}

} // namespace

class TestGuiWindow : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { setupTestConfig(); }
    void init() { removeTestConfig(); }
    void cleanupTestCase() { removeTestConfig(); }

    // ── Tlačítko ▼ ──────────────────────────────────────────────────────────

    void downButton_waitsForTheScanListing()
    {
        setProfileValue("Výchozí", "Navigation/toolbar_visible", true);
        QTemporaryDir dir;
        makeImages(dir.path(), 2);
        QVERIFY(QDir(dir.path()).mkdir("sub"));
        MainWindow window;
        window.show();
        window.openFile(dir.filePath("img_1.jpg"));
        QPushButton *down = navButton(window, "▼");
        QVERIFY(down);
        // Otevřenou složku UI vlákno samo nevypisuje: ▼ čeká na sken.
        QVERIFY(!down->isEnabled());
        QTRY_VERIFY(down->isEnabled());
        QCOMPARE(down->text(), QStringLiteral("▼ sub (1)"));
        QCOMPARE(down->focusPolicy(), Qt::TabFocus);
    }

    void downButton_isNotStuckAfterCancel_data()
    {
        QTest::addColumn<bool>("afterFirstBatch");
        QTest::newRow("before the first batch") << false;
        QTest::newRow("after a batch") << true;
    }

    void downButton_isNotStuckAfterCancel()
    {
        QFETCH(bool, afterFirstBatch);
        setProfileValue("Výchozí", "Navigation/toolbar_visible", true);
        QTemporaryDir dir;
        makeImagePaths(dir.path(), 1300);
        QVERIFY(QDir(dir.path()).mkdir("sub"));
        auto reset = qScopeGuard([] { FolderScanWorker::setStreamDelayForTesting(0); });
        FolderScanWorker::setStreamDelayForTesting(1000);
        MainWindow window;
        window.show();
        window.openFile(dir.filePath("img_0001.jpg"));
        auto *panel = window.findChild<ThumbnailPanel *>();
        if (afterFirstBatch) {
            QTRY_VERIFY_WITH_TIMEOUT(panel->count() >= 500, 5000);
        }
        QTest::keyClick(&window, Qt::Key_Escape);
        QPushButton *down = navButton(window, "▼");
        QVERIFY(down);
        // Po zrušení před první dávkou se vrací k „žádné složce“.
        QCOMPARE(down->isEnabled(), afterFirstBatch);
        QVERIFY(!down->toolTip().contains(QStringLiteral("Zjišťuji")));
        QThreadPool::globalInstance()->waitForDone();
    }

    void downButton_isNotStuckAfterScanError()
    {
        setProfileValue("Výchozí", "Navigation/toolbar_visible", true);
        QTemporaryDir dir;
        MainWindow window;
        window.show();
        window.openFile(dir.filePath("missing/x.jpg"));
        QPushButton *down = navButton(window, "▼");
        QVERIFY(down);
        // Chybu hlásí sken i načítání souboru; která zůstane, záleží na pořadí.
        QTRY_VERIFY(statusMentions(window, QStringLiteral("Chyba při skenování"))
                    || statusMentions(window, QStringLiteral("Nepodařilo se načíst")));
        QTRY_VERIFY(!down->toolTip().contains(QStringLiteral("Zjišťuji")));
    }

    // ── Geometrie podle profilu ─────────────────────────────────────────────

    void switchingProfilesRestoresEachGeometry()
    {
        writeProfiles({"A", "B"});
        MainWindow window;
        window.show();
        window.setGeometry(40, 60, 620, 420);
        QTest::qWait(50);
        const QSize sizeA = window.size();
        actionByText(window, "B")->trigger();
        QCOMPARE(window.size(), sizeA);   // B žádnou geometrii nemá
        window.setGeometry(80, 90, 700, 500);
        QTest::qWait(50);
        const QSize sizeB = window.size();
        QVERIFY(sizeA != sizeB);
        actionByText(window, "A")->trigger();
        QTRY_COMPARE(window.size(), sizeA);
        actionByText(window, "B")->trigger();
        QTRY_COMPARE(window.size(), sizeB);
    }

    void switchingProfilesIgnoresOffScreenAndFullScreenGeometry_data()
    {
        QTest::addColumn<QRect>("frame");
        QTest::addColumn<bool>("fullScreen");
        QTest::newRow("off screen") << QRect(9000, 9000, 500, 400) << false;
        QTest::newRow("full screen") << QRect(0, 0, 500, 400) << true;
    }

    void switchingProfilesIgnoresOffScreenAndFullScreenGeometry()
    {
        QFETCH(QRect, frame);
        QFETCH(bool, fullScreen);
        writeProfiles({"A", "B"});
        QByteArray geometry;
        QDataStream out(&geometry, QIODevice::WriteOnly);
        out.setVersion(QDataStream::Qt_4_0);
        out << quint32(0x1D9D0CB) << quint16(3) << quint16(0) << frame << frame << qint32(0)
            << quint8(0) << quint8(fullScreen) << qint32(800) << frame;
        setProfileValue("B", "UI/window_geometry", geometry.toBase64());
        MainWindow window;
        window.show();
        window.setGeometry(40, 60, 620, 420);
        QTest::qWait(50);
        const QRect before = window.geometry();
        actionByText(window, "B")->trigger();
        QTest::qWait(50);
        QCOMPARE(window.geometry(), before);
        QVERIFY(!window.isFullScreen());
    }

    void switchingProfilesFromFullScreenKeepsWindowedGeometry()
    {
        writeProfiles({"A", "B"});
        MainWindow window;
        window.show();
        window.setGeometry(40, 60, 620, 420);
        QTest::qWait(50);
        const QSize size = window.size();
        QTest::keyClick(&window, Qt::Key_F);
        QVERIFY(window.isFullScreen());
        actionByText(window, "B")->trigger();
        QVERIFY(!window.isFullScreen());
        actionByText(window, "A")->trigger();
        QTRY_COMPARE(window.size(), size);
    }

    // ── Mazání ──────────────────────────────────────────────────────────────

    void enablingDeleteAlsoEnablesConfirmation()
    {
        setProfileValue("Výchozí", "FileHandling/enable_delete_image", false);
        setProfileValue("Výchozí", "FileHandling/ask_confirmation_delete", false);
        MainWindow window;
        QAction *enable = actionByText(window, "Mazání souborů do koše");
        QAction *ask = actionByText(window, "Ptát se na potvrzení");
        QVERIFY(enable && ask);
        QVERIFY(!ask->isChecked());
        enable->trigger();
        QVERIFY(ask->isChecked());
        QVERIFY(ask->isEnabled());
        ask->trigger();
        QVERIFY(!ask->isChecked());
    }

    void switchingProfilesKeepsStoredConfirmation()
    {
        writeProfiles({"A", "B"});
        setProfileValue("B", "FileHandling/enable_delete_image", true);
        setProfileValue("B", "FileHandling/ask_confirmation_delete", false);
        MainWindow window;
        window.show();
        actionByText(window, "B")->trigger();
        QVERIFY(!actionByText(window, "Ptát se na potvrzení")->isChecked());
        window.close();
        QCOMPARE(profileValue("B", "FileHandling/ask_confirmation_delete").toBool(), false);
    }

    void activeProfileCannotBeDeletedAndOtherAsksWithItsName()
    {
        writeProfiles({"A", "Druhý"});
        setProfileValue("Druhý", "General/remember_last_folder", false);
        MainWindow window;
        window.show();

        QStringList boxes;
        QTimer watcher;
        watcher.setInterval(20);
        connect(&watcher, &QTimer::timeout, this, [&boxes] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                boxes << box->text();
                if (auto *no = box->button(QMessageBox::No)) {
                    QCOMPARE(box->defaultButton(), qobject_cast<QPushButton *>(no));
                }
                box->done(box->button(QMessageBox::No) ? QMessageBox::No : QMessageBox::Ok);
            }
        });
        QTimer::singleShot(0, this, [&watcher] {
            QWidget *dialog = QApplication::activeModalWidget();
            QVERIFY(dialog);
            auto *list = dialog->findChild<QListWidget *>();
            QPushButton *remove = nullptr;
            for (QPushButton *button : dialog->findChildren<QPushButton *>()) {
                if (button->text() == QStringLiteral("Smazat")) {
                    remove = button;
                }
            }
            QVERIFY(list && remove);
            watcher.start();
            list->setCurrentRow(0);
            remove->click();   // aktivní
            list->setCurrentRow(1);
            remove->click();   // druhý, odpověď Ne
            watcher.stop();
            qobject_cast<QDialog *>(dialog)->reject();
        });
        actionByText(window, "Spravovat profily…")->trigger();

        QCOMPARE(boxes.size(), 2);
        QVERIFY2(boxes.at(0).contains("Aktivní profil nelze smazat"), qPrintable(boxes.at(0)));
        QVERIFY2(boxes.at(1).contains("Druhý"), qPrintable(boxes.at(1)));
        QCOMPARE(ProfileManager(config()).profiles(), (QStringList{"A", "Druhý"}));
    }

    // ── Nabídky a zkratky ───────────────────────────────────────────────────

    void menusOfferTheToolbarActions()
    {
        MainWindow window;
        const QHash<QString, QStringList> expected = {
            {"&Soubor", {"Otevřít složku…", "Otevřít soubor…", "Znovu načíst složku",
                         "Uložit…", "Uložit jako…", "Přejmenovat soubor",
                         "Změnit velikost a formát…", "Smazat soubor", "Vrátit poslední soubor",
                         "&Konec"}},
            {"Ú&pravy", {"Vrátit poslední přesun (i do Delete)", "Otočit doleva", "Otočit doprava",
                         "Ořez obrázku", "Kopírovat obrázek", "Vybrat všechny náhledy"}},
            {"&Zobrazení", {"Přizpůsobit oknu", "Originální velikost (1:1)", "Přiblížit", "Oddálit",
                            "Celá obrazovka (F)", "▶ Slideshow (S)", "Panel náhledů",
                            "Panel štítků", "Panel přesunu"}},
        };
        for (auto it = expected.begin(); it != expected.end(); ++it) {
            QMenu *menu = menuByTitle(window, it.key());
            QVERIFY2(menu, qPrintable(it.key()));
            QStringList texts;
            for (QAction *action : menu->actions()) {
                QVERIFY(action->isSeparator() || !action->text().isEmpty());
                texts << action->text();
            }
            for (const QString &text : it.value()) {
                QVERIFY2(texts.contains(text), qPrintable(it.key() + ": " + text));
            }
        }
        QCOMPARE(actionByText(window, "&Konec")->menuRole(), QAction::QuitRole);
        QCOMPARE(actionByText(window, "O programu")->menuRole(), QAction::AboutRole);
    }

    void panelMenuItemTogglesAndRemembersTheToolbar()
    {
        MainWindow window;
        window.show();
        auto *toolbar = window.findChild<QToolBar *>("categoriesToolbar");
        const bool visible = toolbar->isVisible();
        actionByText(window, "Panel štítků")->trigger();
        QCOMPARE(toolbar->isVisible(), !visible);
        window.close();
        MainWindow again;
        QCOMPARE(!again.findChild<QToolBar *>("categoriesToolbar")->isHidden(), !visible);
    }

    void shortcutsAreNotAmbiguous()
    {
        QTemporaryDir dir;
        MainWindow window;
        openImages(window, dir, 3);
        QHash<QString, QAction *> used;
        // QAction nejednoznačnost hlásí jen varováním.
        QTest::failOnWarning(QRegularExpression(QStringLiteral("Ambiguous shortcut")));
        for (QAction *action : window.findChildren<QAction *>()) {
            for (const QKeySequence &sequence : action->shortcuts()) {
                if (sequence.isEmpty()) {
                    continue;
                }
                const QString key = sequence.toString();
                QVERIFY2(!used.contains(key) || used.value(key) == action,
                         qPrintable(key + ": " + action->text()));
                used.insert(key, action);
            }
        }
        for (const QKeySequence &sequence : {QKeySequence(QKeySequence::ZoomIn),
                                             QKeySequence("Ctrl+="), QKeySequence("Ctrl+0"),
                                             QKeySequence("Ctrl+T")}) {
            QTest::keySequence(&window, sequence);
        }
    }

    void zoomKeys()
    {
        QTemporaryDir dir;
        MainWindow window;
        openImages(window, dir, 2);
        auto *view = window.findChild<ImageView *>();
        QTRY_VERIFY(!view->displayedImage().isNull());
        QTest::keyClick(&window, Qt::Key_0, Qt::ControlModifier);
        const double original = view->transform().m11();
        QCOMPARE(original, 1.0);
        QTest::keyClick(&window, Qt::Key_Plus);
        QVERIFY(view->transform().m11() > original);
        QTest::keyClick(&window, Qt::Key_Minus);
        QTest::keyClick(&window, Qt::Key_Minus);
        QVERIFY(view->transform().m11() < original);
        QTest::keyClick(&window, Qt::Key_0);
        QCOMPARE(view->transform().m11(), 1.0);
        QTest::keyClick(&window, Qt::Key_Equal, Qt::ControlModifier);
        QVERIFY(view->transform().m11() > 1.0);
        const double zoomed = view->transform().m11();
        QTest::keyClick(&window, Qt::Key_Minus, Qt::ControlModifier);
        QVERIFY(view->transform().m11() < zoomed);
    }

    void selectAllSelectsVisibleThumbnailsOnly()
    {
        QTemporaryDir dir;
        MainWindow window;
        ThumbnailPanel *panel = openImages(window, dir, 4);
        panel->setFocus();
        QTest::keyClick(panel, Qt::Key_A, Qt::ControlModifier);
        QCOMPARE(panel->selectedIndices().size(), 4);
        panel->clearSelection();
        actionByText(window, "Panel náhledů")->trigger();   // skrýt
        QTest::keyClick(&window, Qt::Key_A, Qt::ControlModifier);
        QVERIFY(panel->selectedIndices().size() < 4);
    }

    void shortcutsDoNothingWhileADialogTextFieldHasFocus()
    {
        QTemporaryDir dir;
        MainWindow window;
        ThumbnailPanel *panel = openImages(window, dir, 3);
        panel->clearSelection();
        QDialog dialog(&window);
        QLineEdit edit(&dialog);
        dialog.show();
        dialog.activateWindow();
        edit.setFocus();
        QTRY_VERIFY(edit.hasFocus());
        QTest::keyClicks(&edit, "dr+-");
        QTest::keyClick(&edit, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(&edit, Qt::Key_Backspace);
        QCOMPARE(edit.text(), QString());
        QVERIFY(panel->selectedIndices().size() < 3);
        QCOMPARE(jpgNames(dir.path()).size(), 3);
    }

#ifdef Q_OS_MACOS
    void backspaceDeletesLikeDelete()
    {
        writeConfigForDelete();
        QTemporaryDir dir;
        MainWindow window;
        openImages(window, dir, 3);
        QTest::keyClick(&window, Qt::Key_Backspace, Qt::ControlModifier);
        QCOMPARE(jpgNames(dir.path()).size(), 3);
        QTest::keyClick(&window, Qt::Key_Backspace);
        QTRY_COMPARE(jpgNames(dir.filePath("Delete")), QStringList{"img_1.jpg"});
    }
#endif

    void undoShortcutReturnsTheMovedFile()
    {
        QTemporaryDir dir;
        QTemporaryDir target;
        writeProfiles({"A"});
        SettingsManager(config() + "/profiles/A/config.ini", "A").addMoveButton("Cíl", target.path());
        MainWindow window;
        openImages(window, dir, 2);
        QAction *undo = actionByText(window, "Vrátit poslední přesun (i do Delete)");
        QPushButton *move = nullptr;
        for (QPushButton *button : window.findChildren<QPushButton *>()) {
            if (button->text() == "Cíl") {
                move = button;
            }
        }
        QVERIFY(move);
        move->click();   // lišta Přesun je skrytá, tlačítko přesto funguje
        QTRY_COMPARE(jpgNames(target.path()), QStringList{"img_1.jpg"});
        QVERIFY(undo->isEnabled());
        QTest::keyClick(&window, Qt::Key_Z, Qt::ControlModifier);
        QTRY_COMPARE(jpgNames(dir.path()).size(), 2);
    }

    // Esc zavírá aplikaci, ale s neuloženými úpravami se nejdřív zeptá — i z mřížky.
    void escapeAsksBeforeDiscardingEdits_data()
    {
        QTest::addColumn<QString>("layout");
        QTest::newRow("classic") << "classic";
        QTest::newRow("gallery grid") << "gallery";
    }

    void escapeAsksBeforeDiscardingEdits()
    {
        QFETCH(QString, layout);
        setProfileValue("Výchozí", "UI/layout", layout);
        QTemporaryDir dir;
        MainWindow window;
        openImages(window, dir, 2);
        auto *view = window.findChild<ImageView *>();
        QTRY_VERIFY(!view->displayedImage().isNull());
        view->rotateRight();
        QVERIFY(actionByText(window, "Uložit…")->isEnabled());
        if (layout == "gallery") {
            QTest::keyClick(&window, Qt::Key_Escape);   // do mřížky
            QVERIFY(window.isVisible());
        }
        clickMessageBoxButtonSoon(QStringLiteral("&No"), 100);
        QTest::keyClick(&window, Qt::Key_Escape);
        QVERIFY(window.isVisible());
        clickMessageBoxButtonSoon(QStringLiteral("&Yes"), 100);
        QTest::keyClick(&window, Qt::Key_Escape);
        QVERIFY(!window.isVisible());
    }

    void standardButtonsAreCzech()
    {
        QVERIFY(installCzechQtTranslation(*qApp));
        auto remove = qScopeGuard([] { qDeleteAll(qApp->findChildren<QTranslator *>()); });
        QMessageBox box(QMessageBox::Question, "t", "t",
                        QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);
        QCOMPARE(box.button(QMessageBox::Yes)->text(), QStringLiteral("&Ano"));
        QCOMPARE(box.button(QMessageBox::No)->text(), QStringLiteral("&Ne"));
        QCOMPARE(box.button(QMessageBox::Cancel)->text(), QStringLiteral("Zrušit"));
    }

    // ── Hlášení bez stavového řádku ─────────────────────────────────────────

    void resultsShowOverContentWhenTheStatusBarIsHidden()
    {
        QTemporaryDir dir;
        MainWindow window;
        window.resize(900, 600);
        openImages(window, dir, 2);
        QAction *addFavorite = actionByText(window, "[+ Přidat aktuální]");
        addFavorite->trigger();
        QVERIFY(!overlay(window)->isVisible());   // stavový řádek je vidět

        QTest::keyClick(&window, Qt::Key_F);
        QTest::qWait(100);
        QTest::keyClick(&window, Qt::Key_Right);   // jen popis souboru
        QVERIFY(!overlay(window)->isVisible());
        addFavorite->trigger();                    // „už v oblíbených je“
        QVERIFY(overlay(window)->isVisible());
        QVERIFY(overlay(window)->testAttribute(Qt::WA_TransparentForMouseEvents));
        grab(window, "overlay-fullscreen");
        QTest::keyClick(&window, Qt::Key_Right);   // popis souboru hlášení nepřepíše
        QVERIFY(qobject_cast<QLabel *>(overlay(window))->text().contains("oblíbených"));
        QTRY_VERIFY_WITH_TIMEOUT(!overlay(window)->isVisible(), 6000);
    }

    // ── Úvodní nápověda ─────────────────────────────────────────────────────

    void emptyHintOnlyWhileNothingIsLoaded_data()
    {
        QTest::addColumn<QString>("layout");
        QTest::newRow("classic") << "classic";
        QTest::newRow("immersive") << "immersive";
        QTest::newRow("gallery") << "gallery";
    }

    void emptyHintOnlyWhileNothingIsLoaded()
    {
        QFETCH(QString, layout);
        setProfileValue("Výchozí", "UI/layout", layout);
        QTemporaryDir dir;
        MainWindow window;
        window.resize(1000, 650);
        window.show();
        QTest::qWait(50);
        QVERIFY(emptyHint(window)->isVisible());
        const QPoint offset = emptyHint(window)->geometry().center()
                              - emptyHint(window)->parentWidget()->rect().center();
        QVERIFY(offset.manhattanLength() <= 2);
        grab(window, "empty-light-" + layout);
        const QPalette original = qApp->palette();
        qApp->setPalette(darkPalette());
        grab(window, "empty-dark-" + layout);
        qApp->setPalette(original);

        makeImages(dir.path(), 2);
        window.openFile(dir.filePath("img_1.jpg"));
        QVERIFY(!emptyHint(window)->isVisible());
        QTRY_COMPARE(window.findChild<ThumbnailPanel *>()->count(), 2);
        QVERIFY(!emptyHint(window)->isVisible());
    }

    void menuBarGrab()
    {
        QTemporaryDir dir;
        MainWindow window;
        window.resize(1000, 650);
        openImages(window, dir, 3);
        for (const QString title : {"&Soubor", "Ú&pravy", "&Zobrazení"}) {
            QMenu *menu = menuByTitle(window, title);
            menu->ensurePolished();
            menu->adjustSize();
            grab(*menu, "menu-" + QString(title).remove('&'));
        }
    }

    // ── Cache miniatur ──────────────────────────────────────────────────────

    void clearingTheCacheRunsInTheBackground()
    {
        QTemporaryDir cache;
        setProfileValue("Výchozí", "Cache/thumbnail_cache_root", cache.path());
        MainWindow window;
        window.show();
        const QString dir = SettingsManager(config() + "/profiles/Výchozí/config.ini", "Výchozí")
                                .effectiveThumbnailCacheDir();
        QVERIFY(QDir().mkpath(dir + "/ab"));
        writeDummy(dir + "/ab/x.thumb");
        QAction *clear = actionByText(window, "Vymazat cache…");
        clickMessageBoxButtonSoon(QStringLiteral("&Yes"), 300);
        clear->trigger();
        QVERIFY(!clear->isEnabled());
        QTRY_VERIFY(statusMentions(window, "byla vymazána"));
        QVERIFY(!QFile::exists(dir + "/ab/x.thumb"));
        QVERIFY(clear->isEnabled());
    }
};

PV_GUI_TEST_MAIN(TestGuiWindow)
#include "gui_window.moc"
