// Dialog výchozích aplikací. Nastavení systému se nemění, používá se náhrada.

#include "GuiTestSupport.hpp"

#include "app/DefaultAppsDialog.hpp"

namespace {

class FakeApps : public DefaultApps
{
public:
    QHash<QString, QString> owner;
    QStringList calls;
    QString refused;

    static QString type(const QString &extension) { return extension == "jpeg" ? "jpg" : extension; }

    Current current(const QString &extension) const override
    {
        const QString name = owner.value(type(extension));
        return {name, name == "PictureViewer"};
    }
    void change(const QString &extension, bool thisApp, std::function<void(bool)> done) override
    {
        calls.append((thisApp ? "+" : "-") + extension);
        const bool ok = extension != refused;
        if (ok) {
            owner[type(extension)] = thisApp ? "PictureViewer" : "Náhled";
        }
        QTimer::singleShot(0, qApp, [done, ok] { done(ok); });
    }
};

QCheckBox *box(QWidget &dialog, const QString &text)
{
    for (QCheckBox *check : dialog.findChildren<QCheckBox *>()) {
        if (check->text() == text) {
            return check;
        }
    }
    return nullptr;
}

const QList<DefaultAppsDialog::Group> kGroups = {
    {"Obrázky", {{"JPEG", {"jpg", "jpeg"}}, {"PNG", {"png"}}, {"GIF", {"gif"}}}}};

} // namespace

class TestDefaultApps : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { setupTestConfig(); }
    void init() { removeTestConfig(); }
    void cleanupTestCase() { removeTestConfig(); }

    void changesOnlyWhatTheUserChanged()
    {
        auto apps = std::make_shared<FakeApps>();
        apps->owner = {{"jpg", "Náhled"}, {"png", "PictureViewer"}, {"gif", "Náhled"}};
        DefaultAppsDialog dialog(apps, kGroups, QString());
        QVERIFY(!box(dialog, "JPEG")->isChecked());
        QVERIFY(box(dialog, "PNG")->isChecked());
        box(dialog, "JPEG")->setChecked(true);
        box(dialog, "PNG")->setChecked(false);
        QSignalSpy accepted(&dialog, &QDialog::accepted);
        dialog.accept();
        QTRY_COMPARE(accepted.count(), 1);
        // jpeg je týž typ jako jpg, podruhé se nemění; GIF zůstal být
        QCOMPARE(apps->calls, (QStringList{"+jpg", "-png"}));
    }

    void refusedChangeIsReported()
    {
        auto apps = std::make_shared<FakeApps>();
        apps->owner = {{"jpg", "Náhled"}, {"png", "Náhled"}, {"gif", "Náhled"}};
        apps->refused = "png";
        DefaultAppsDialog dialog(apps, kGroups, QString());
        box(dialog, "PNG")->setChecked(true);
        box(dialog, "GIF")->setChecked(true);
        QString text;
        QTimer poll;
        connect(&poll, &QTimer::timeout, [&text] {
            if (auto *message = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                text = message->text();
                message->accept();
            }
        });
        poll.start(20);
        dialog.accept();
        QTRY_VERIFY(!text.isEmpty());
        QVERIFY(text.contains(".png"));
        QVERIFY(!text.contains(".gif"));
        QCOMPARE(apps->owner.value("gif"), QStringLiteral("PictureViewer"));
    }

#ifdef Q_OS_MACOS
    // Jen čtení: skutečné výchozí aplikace počítače test nemění.
    void systemReportsCurrentApp()
    {
        const DefaultApps::Current current = systemDefaultApps()->current("jpg");
        QVERIFY(!current.name.isEmpty());
        QVERIFY(!current.isThisApp);
    }

    void menuOffersTheDialog()
    {
        MainWindow window;
        bool found = false;
        for (QAction *action : window.findChildren<QAction *>()) {
            found = found || action->text() == QStringLiteral("Výchozí aplikace pro soubory…");
        }
        QVERIFY(found);
    }
#endif
};

PV_GUI_TEST_MAIN(TestDefaultApps)
#include "gui_default_apps.moc"
