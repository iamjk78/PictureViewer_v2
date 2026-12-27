// Přesuny souborů: zamčený zdroj, obsazený cíl a přesun mezi svazky.

#include "GuiTestSupport.hpp"

#include "app/FileRetry.hpp"
#include "core/FileNaming.hpp"

#include <QProcess>

#ifdef Q_OS_MACOS
#include <sys/stat.h>
#include <sys/xattr.h>
#endif

using filenaming::RenameResult;

namespace {

void writeText(const QString &path, const QByteArray &text)
{
    QFile file(path);
    QVERIFY2(file.open(QIODevice::WriteOnly), qPrintable(path));
    QCOMPARE(file.write(text), text.size());
}

QByteArray readText(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<nelze otevřít>");
}

QStringList allNames(const QString &dir)
{
    QStringList names = QDir(dir).entryList(QDir::Files | QDir::Hidden | QDir::System, QDir::Name);
    names.removeIf([](const QString &name) { return name.startsWith(QLatin1String("._")); });   // atributy na exFAT
    return names;
}

#ifdef Q_OS_MACOS
void setLocked(const QString &path, bool locked)
{
    QCOMPARE(::lchflags(QFile::encodeName(path).constData(), locked ? UF_IMMUTABLE : 0), 0);
}

// Malý svazek v dočasném souboru; po skončení se odpojí.
class TestVolume
{
public:
    explicit TestVolume(const QString &fileSystem)
        : m_mount(m_dir.filePath("mount"))
    {
        const QString image = m_dir.filePath("volume.dmg");
        QDir().mkpath(m_mount);
        m_mounted = run({"create", "-size", "12m", "-fs", fileSystem, "-volname", "PVTEST", image})
            && run({"attach", "-nobrowse", "-mountpoint", m_mount, image});
    }
    ~TestVolume()
    {
        if (m_mounted) {
            run({"detach", "-force", m_mount});
        }
    }
    bool isMounted() const { return m_mounted; }
    QString filePath(const QString &name) const { return m_mount + QLatin1Char('/') + name; }
    QString path() const { return m_mount; }

private:
    static bool run(const QStringList &arguments)
    {
        QProcess process;
        process.start("/usr/bin/hdiutil", arguments);
        return process.waitForFinished(60000) && process.exitStatus() == QProcess::NormalExit
            && process.exitCode() == 0;
    }

    QTemporaryDir m_dir;
    QString m_mount;
    bool m_mounted = false;
};
#endif

} // namespace

class TestMovesLocked : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { setupTestConfig(); }
    void init() { removeTestConfig(); }
    void cleanupTestCase() { removeTestConfig(); }

    void existingTargetIsNeverOverwritten()
    {
        QTemporaryDir dir;
        const QString from = dir.filePath("a.jpg");
        const QString to = dir.filePath("b.jpg");
        writeText(from, "zdroj");
        writeText(to, "cizí");

        QCOMPARE(filenaming::renameNoReplace(from, to), RenameResult::TargetExists);
        QVERIFY(!moveFile(from, to));
        QVERIFY(!filenaming::renameFile(from, to));
        QCOMPARE(readText(from), QByteArray("zdroj"));
        QCOMPARE(readText(to), QByteArray("cizí"));
        QCOMPARE(allNames(dir.path()), QStringList({"a.jpg", "b.jpg"}));
    }

    void missingSourceLeavesNothingInTarget()
    {
        QTemporaryDir dir;
        QCOMPARE(filenaming::renameNoReplace(dir.filePath("neni"), dir.filePath("b")), RenameResult::Failed);
        QCOMPARE(allNames(dir.path()), QStringList());
    }

    void longUnicodePathMoves()
    {
        QTemporaryDir dir;
        QString folder = dir.path();
        for (int i = 0; i < 6; ++i) {
            folder += QStringLiteral("/Příliš žluťoučký kůň úpěl ďábelské ódy 日本 %1").arg(i);
        }
        QVERIFY(QDir().mkpath(folder));
        QVERIFY(folder.size() > 260);
        const QString from = folder + QStringLiteral("/š.jpg");
        const QString to = folder + QStringLiteral("/ž 📷.jpg");
        writeText(from, "obsah");
        QVERIFY(moveFile(from, to));
        QCOMPARE(readText(to), QByteArray("obsah"));
        QVERIFY(!QFile::exists(from));
    }

    void readOnlySourceCanBeRemoved()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("a.jpg");
        writeText(path, "x");
        QVERIFY(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::ReadUser));
        QVERIFY(removeMovedSource(path));
        QVERIFY(!QFile::exists(path));
    }

#ifdef Q_OS_WIN
    void readOnlyFlagReturnsWhenRemovalFails()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("a.jpg");
        writeText(path, "x");
        QVERIFY(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::ReadUser));
        QFile holder(path);
        QVERIFY(holder.open(QIODevice::ReadOnly));
        QVERIFY(!removeMovedSource(path));
        QVERIFY(!(QFile::permissions(path) & QFileDevice::WriteUser));
        holder.close();
        QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }

    void openFileIsRetriedUntilReleased()
    {
        QTemporaryDir dir;
        const QString from = dir.filePath("a.mp4");
        const QString to = dir.filePath("b.mp4");
        writeText(from, "video");
        QFile holder(from);
        QVERIFY(holder.open(QIODevice::ReadOnly));
        QCOMPARE(filenaming::renameNoReplace(from, to), RenameResult::Busy);
        QTimer::singleShot(400, &holder, [&] { holder.close(); });
        QVERIFY(moveFile(from, to));
        QCOMPARE(readText(to), QByteArray("video"));
    }
#endif

#ifdef Q_OS_MACOS
    void lockedFileStaysAndLeavesNoCopies()
    {
        QTemporaryDir source;
        QTemporaryDir target;
        const QString from = source.filePath("a.jpg");
        writeText(from, "zdroj");
        setLocked(from, true);
        const auto unlock = qScopeGuard([&] { setLocked(from, false); });

        QElapsedTimer timer;
        timer.start();
        QVERIFY(!moveFile(from, target.filePath("a.jpg")));
        QVERIFY2(timer.elapsed() < 1000, "na zámek nemá smysl čekat");
        QVERIFY(!filenaming::renameFile(from, source.filePath("b.jpg")));
        QVERIFY(!filenaming::renameFile(from, source.filePath("A.jpg")));   // jen velikost písmen

        QCOMPARE(allNames(target.path()), QStringList());
        QCOMPARE(allNames(source.path()), QStringList{"a.jpg"});
        QCOMPARE(readText(from), QByteArray("zdroj"));
    }

    void failedSourceRemoval_data()
    {
        QTest::addColumn<bool>("sourceVanishes");
        QTest::newRow("source stays") << false;
        QTest::newRow("source vanishes") << true;   // síť ohlásí chybu, i když smazala
    }

    // Aspoň jeden exemplář musí vždy zůstat — a jen jeden, je-li zdroj celý.
    void failedSourceRemoval()
    {
        QFETCH(bool, sourceVanishes);
        TestVolume volume(QStringLiteral("APFS"));
        if (!volume.isMounted()) {
            QSKIP("druhý svazek se nepodařilo připojit");
        }
        QTemporaryDir dir;
        const QString from = dir.filePath("a.jpg");
        const QString to = volume.filePath("a.jpg");
        writeText(from, "jediný");
        const QByteArray folder = QFile::encodeName(dir.path());
        ::chmod(folder.constData(), 0555);   // smazat zdroj nejde
        const auto unlock = qScopeGuard([&] { ::chmod(folder.constData(), 0755); });
        QTimer timer;
        timer.setSingleShot(true);
        connect(&timer, &QTimer::timeout, this, [&] {
            ::chmod(folder.constData(), 0755);
            QFile::remove(from);
            ::chmod(folder.constData(), 0555);
        });
        if (sourceVanishes) {
            timer.start(300);
        }
        QCOMPARE(moveFile(from, to), sourceVanishes);
        QCOMPARE(QFile::exists(from), !sourceVanishes);
        QCOMPARE(QFile::exists(to), sourceVanishes);
        QCOMPARE(readText(sourceVanishes ? to : from), QByteArray("jediný"));
    }

    void ownLockedCopyIsRemoved()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("kopie.jpg");
        writeText(path, "x");
        setLocked(path, true);
        removeOwnCopy(path);
        QVERIFY(!QFile::exists(path));
    }

    void otherVolume_data()
    {
        QTest::addColumn<QString>("fileSystem");
        QTest::newRow("APFS") << "APFS";
        QTest::newRow("exFAT") << "ExFAT";   // neumí RENAME_EXCL
    }

    void otherVolume()
    {
        QFETCH(QString, fileSystem);
        TestVolume volume(fileSystem);
        if (!volume.isMounted()) {
            QSKIP("druhý svazek se nepodařilo připojit");
        }
        const QStringList initial = allNames(volume.path());
        QTemporaryDir dir;
        const QString from = dir.filePath("a.jpg");
        const QString to = volume.filePath("a.jpg");
        const QByteArray content(3 * 1024 * 1024, 'x');
        const QDateTime modified(QDate(2020, 5, 4), QTime(10, 20, 30));
        writeText(from, content);
        {
            QFile file(from);
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(file.setFileTime(modified, QFileDevice::FileModificationTime));
        }
        QCOMPARE(::setxattr(QFile::encodeName(from).constData(), "cz.test", "abc", 3, 0, 0), 0);
        QVERIFY(QFile::setPermissions(from, QFileDevice::ReadOwner));   // jen pro čtení

        QCOMPARE(filenaming::renameNoReplace(from, to), RenameResult::OtherVolume);
        QCOMPARE(allNames(volume.path()), initial);

        // Obsazený cíl.
        writeText(to, "cizí");
        QVERIFY(!moveFile(from, to));
        QCOMPARE(readText(to), QByteArray("cizí"));
        QVERIFY(QFile::exists(from));
        QVERIFY(QFile::remove(to));

        // Zamčený zdroj.
        setLocked(from, true);
        QVERIFY(!moveFile(from, to));
        setLocked(from, false);
        QCOMPARE(allNames(volume.path()), initial);

        // Zdroj, který nejde smazat (složka jen pro čtení): kopie se uklidí.
        QVERIFY(QFile::setPermissions(dir.path(), QFileDevice::ReadOwner | QFileDevice::ExeOwner));
        const bool moved = moveFile(from, to);
        QVERIFY(QFile::setPermissions(dir.path(), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        QVERIFY(!moved);
        QCOMPARE(allNames(volume.path()), initial);
        QCOMPARE(readText(from), content);

        // Úspěch.
        QVERIFY(moveFile(from, to));
        QVERIFY(!QFile::exists(from));
        QCOMPARE(readText(to), content);
        QCOMPARE(QFileInfo(to).lastModified(), modified);
        char value[8] = {};
        QCOMPARE(::getxattr(QFile::encodeName(to).constData(), "cz.test", value, sizeof(value), 0, 0), ssize_t(3));
        QCOMPARE(allNames(volume.path()), QStringList(initial) << "a.jpg");

        // Přesun a obsazený cíl v rámci druhého svazku (na exFAT náhradní cesta).
        const QString inside = volume.filePath("b.jpg");
        writeText(inside, "cizí");
        QCOMPARE(filenaming::renameNoReplace(to, inside), RenameResult::TargetExists);
        QCOMPARE(readText(inside), QByteArray("cizí"));
        QVERIFY(QFile::remove(inside));
        QCOMPARE(filenaming::renameNoReplace(to, volume.filePath("neni/b.jpg")), RenameResult::Failed);
        QVERIFY(moveFile(to, inside));
        QVERIFY(filenaming::renameFile(inside, volume.filePath("B.jpg")));
        QCOMPARE(allNames(volume.path()), QStringList(initial) << "B.jpg");
        QCOMPARE(readText(inside), content);
    }
#endif
};

PV_GUI_TEST_MAIN(TestMovesLocked)
#include "gui_moves_locked.moc"
