// Texty, které se mění podle počtu.

#include "GuiTestSupport.hpp"

namespace {

bool showsLabel(const QDialog &dialog, const QString &text)
{
    const QList<QLabel *> labels = dialog.findChildren<QLabel *>();
    return std::any_of(labels.begin(), labels.end(),
                       [&](const QLabel *label) { return label->text().contains(text); });
}

} // namespace

class TestTexts : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { setupTestConfig(); }
    void init() { removeTestConfig(); }
    void cleanupTestCase() { removeTestConfig(); }

    void folderDeleteDialogDeclinesItemCount_data()
    {
        QTest::addColumn<int>("count");
        QTest::addColumn<QString>("expected");
        QTest::newRow("1") << 1 << QStringLiteral("Obsahuje 1 položku:");
        QTest::newRow("3") << 3 << QStringLiteral("Obsahuje 3 položky:");
        QTest::newRow("5") << 5 << QStringLiteral("Obsahuje 5 položek:");
    }

    void folderDeleteDialogDeclinesItemCount()
    {
        QFETCH(int, count);
        QFETCH(QString, expected);
        const FolderDeleteConfirmDialog dialog(QStringLiteral("/tmp/x"),
                                               QStringList(count, QStringLiteral("a.jpg")));
        QVERIFY(showsLabel(dialog, expected));
    }

    void conflictDialogDeclinesPairCount_data()
    {
        QTest::addColumn<int>("count");
        QTest::addColumn<QString>("expected");
        QTest::newRow("1") << 1 << QStringLiteral("na 1 párový soubor,");
        QTest::newRow("2") << 2 << QStringLiteral("na 2 párové soubory,");
        QTest::newRow("5") << 5 << QStringLiteral("na 5 párových souborů,");
    }

    void conflictDialogDeclinesPairCount()
    {
        QFETCH(int, count);
        QFETCH(QString, expected);
        QTemporaryDir dir;
        const MoveConflictDialog dialog(dir.filePath("a.jpg"), dir.path(),
                                        QStringList(count, dir.filePath("a.mp4")));
        QVERIFY(showsLabel(dialog, expected));
    }
};

PV_GUI_TEST_MAIN(TestTexts)
#include "gui_texts.moc"
