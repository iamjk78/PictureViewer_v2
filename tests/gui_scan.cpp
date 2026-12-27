// Testy skenu složky: průběžné dávky pro všechna řazení, výsledné pořadí,
// zrušení, chyby a podsložky z téhož výpisu.

#include "GuiTestSupport.hpp"

#include "core/BulkDirectoryLister.hpp"
#include "core/Collation.hpp"
#include "core/FolderNavigator.hpp"
#include "core/ImageCatalog.hpp"

#include <algorithm>
#include <stdexcept>
#include <vector>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

struct ScanLog {
    QStringList events;   // pořadí signálů: progress, subfolders, complete, error, finished
    QList<QStringList> batches;
    QStringList streamed;
    QStringList paths;
    QStringList subfolders;
};

// Spustí sken přímo v tomto vlákně; cancelOnFirstBatch = zrušit při první dávce.
ScanLog runScan(const QString &folder, SortKey key, bool cancelOnFirstBatch = false)
{
    FolderScanOptions options;
    options.sortKey = key;
    FolderScanWorker worker(options, folder, 7, QSharedPointer<FileStampIndex>::create());
    ScanLog log;
    QObject::connect(&worker, &FolderScanWorker::scanProgress, [&](int, const QStringList &batch) {
        log.events << "progress";
        log.batches << batch;
        log.streamed << batch;
        if (cancelOnFirstBatch) {
            worker.cancel();
        }
    });
    QObject::connect(&worker, &FolderScanWorker::subfoldersFound, [&](int generation, const QStringList &names) {
        QCOMPARE(generation, 7);
        log.events << "subfolders";
        log.subfolders = names;
    });
    QObject::connect(&worker, &FolderScanWorker::scanComplete, [&](int, const QStringList &paths) {
        log.events << "complete";
        log.paths = paths;
    });
    QObject::connect(&worker, &FolderScanWorker::scanError, [&] { log.events << "error"; });
    QObject::connect(&worker, &FolderScanWorker::finished, [&] { log.events << "finished"; });
    worker.run();
    return log;
}

void addSortKeyRows()
{
    QTest::addColumn<SortKey>("key");
    QTest::newRow("name") << SortKey::Name;
    QTest::newRow("date") << SortKey::Date;
    QTest::newRow("size") << SortKey::Size;
}

// První dvojice sousedů ve špatném pořadí podle přímého porovnání jmen
// (QCollator::compare), prázdné = v pořádku. Jména, která se liší jen
// velikostí písmen nebo nulami („a1“, „A1“, „a01“), mají stálé pořadí.
QString firstDisorder(const QString &folder, const QStringList &paths, SortKey key, bool ascending)
{
    QHash<QString, ListedFile> files;
    listFilesBulk(folder, [&](const ListedFile &file) {
        files.insert(QDir(folder).absoluteFilePath(file.name), file);
        return true;
    });
    if (files.size() != paths.size() || QSet<QString>(paths.begin(), paths.end()).size() != paths.size()) {
        return QStringLiteral("jiný počet souborů");
    }
    const QCollator collator = makeNaturalCollator();
    const auto lessThan = [&](const ListedFile &a, const ListedFile &b) {
        if (key == SortKey::Date) {
            const auto timeA = std::pair(a.mtimeSecs, a.mtimeNsecs);
            const auto timeB = std::pair(b.mtimeSecs, b.mtimeNsecs);
            if (timeA != timeB) {
                return timeA < timeB;
            }
        } else if (key == SortKey::Size && a.size != b.size) {
            return a.size < b.size;
        }
        const int order = collator.compare(a.name, b.name);
        return order != 0 ? order < 0 : a.name < b.name;
    };
    for (qsizetype i = 1; i < paths.size(); ++i) {
        const ListedFile previous = files.value(paths.at(i - 1));
        const ListedFile current = files.value(paths.at(i));
        if (current.name.isEmpty() || (ascending ? lessThan(current, previous) : lessThan(previous, current))) {
            return previous.name + QStringLiteral(" / ") + current.name;
        }
    }
    return {};
}

} // namespace

class TestScan : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { setupTestConfig(); }
    void init() { removeTestConfig(); }
    void cleanupTestCase() { removeTestConfig(); }

    // Řazení podle data a velikosti dřív neukázalo nic až do konce výpisu.
    void firstBatchArrivesBeforeCompletion_data() { addSortKeyRows(); }
    void firstBatchArrivesBeforeCompletion()
    {
        QFETCH(SortKey, key);
        QTemporaryDir dir;
        for (int i = 0; i < 1100; ++i) {
            writeDummy(dir.filePath(QStringLiteral("f%1.jpg").arg(i)));
        }
        const ScanLog log = runScan(dir.path(), key);
        QVERIFY(log.batches.size() >= 3);
        QVERIFY(log.batches.first().size() <= 500);
        QCOMPARE(log.events.mid(log.batches.size()), QStringList({"subfolders", "complete", "finished"}));

        QStringList streamed = log.streamed;
        QStringList paths = log.paths;
        QCOMPARE(paths.size(), 1100);
        streamed.sort();
        paths.sort();
        QCOMPARE(streamed, paths);
    }

    void orderMatchesDirectComparison_data() { addSortKeyRows(); }
    void orderMatchesDirectComparison()
    {
        QFETCH(SortKey, key);
        const QString alphabet = QStringLiteral("aAbBzZ0012 9_-.()ěĚéčß'&+,;[]日ñ€");
        QRandomGenerator random(42);
        for (int round = 0; round < 3; ++round) {
            QTemporaryDir dir;
            for (int i = 0; i < 400; ++i) {
                QString name = QStringLiteral("x");   // ne tečka na začátku = skrytý soubor
                for (int n = random.bounded(1, 8); n > 0; --n) {
                    name += alphabet.at(random.bounded(static_cast<int>(alphabet.size())));
                }
                QFile file(dir.filePath(name + (random.bounded(2) ? ".jpg" : ".PNG")));
                QVERIFY(file.open(QIODevice::WriteOnly));
                file.write(QByteArray(random.bounded(4), 'x'));   // málo hodnot = hodně shod
                file.flush();
                QVERIFY(file.setFileTime(QDateTime::fromMSecsSinceEpoch(1'700'000'000'000 + 250 * random.bounded(8)),
                                         QFileDevice::FileModificationTime));
            }
            for (const bool ascending : {true, false}) {
                const QStringList paths = ImageCatalog().loadFolder(dir.path(), true, key, ascending);
                QVERIFY(paths.size() > 300);
                QCOMPARE(firstDisorder(dir.path(), paths, key, ascending), QString());
            }
        }
    }

    void cancelStopsTheScanForEverySortKey_data() { addSortKeyRows(); }
    void cancelStopsTheScanForEverySortKey()
    {
        QFETCH(SortKey, key);
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkdir("sub"));
        for (int i = 0; i < 1100; ++i) {
            writeDummy(dir.filePath(QStringLiteral("f%1.jpg").arg(i)));
        }
        QCOMPARE(runScan(dir.path(), key, /*cancelOnFirstBatch*/ true).events,
                 QStringList({"progress", "finished"}));

        // Zrušení se kontroluje při každém souboru, ne až po dávce.
        int checks = 0;
        const QStringList paths = ImageCatalog().loadFolder(dir.path(), true, key, true, true, false, nullptr,
                                                            [&] { return ++checks >= 3; });
        QVERIFY(paths.isEmpty());
        QCOMPARE(checks, 3);
    }

    void missingFolderIsReportedAsError_data() { addSortKeyRows(); }
    void missingFolderIsReportedAsError()
    {
        QFETCH(SortKey, key);
        QTemporaryDir dir;
        QCOMPARE(runScan(dir.filePath("neexistuje"), key).events, QStringList({"error", "finished"}));
    }

    void unreadableFolderIsReportedAsError_data()
    {
        QTest::addColumn<SortKey>("key");
        QTest::addColumn<bool>("disableBulk");
        for (const bool disabled : {false, true}) {
            const QByteArray way = disabled ? " fallback" : " bulk";
            QTest::newRow("name" + way) << SortKey::Name << disabled;
            QTest::newRow("date" + way) << SortKey::Date << disabled;
        }
    }
    void unreadableFolderIsReportedAsError()
    {
#ifdef Q_OS_UNIX
        if (::geteuid() == 0) {
            QSKIP("root ignoruje práva");
        }
        QFETCH(SortKey, key);
        QFETCH(bool, disableBulk);
        setBulkListingDisabledForTesting(disableBulk);
        const auto reset = qScopeGuard([] { setBulkListingDisabledForTesting(false); });
        QTemporaryDir dir;
        const QString locked = dir.filePath("locked");
        QVERIFY(QDir().mkdir(locked));
        QVERIFY(QFile::setPermissions(locked, QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        const auto restore = qScopeGuard([&] {
            QFile::setPermissions(locked, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        });
        QCOMPARE(runScan(locked, key).events, QStringList({"error", "finished"}));
#else
        QSKIP("práva složky se ve Windows takhle odebrat nedají");
#endif
    }

    // Podsložky ze skenu musí být přesně ty, které vrací FolderNavigator.
    void subfoldersMatchFolderNavigator_data()
    {
        QTest::addColumn<bool>("disableBulk");
        QTest::newRow("bulk") << false;
        QTest::newRow("fallback") << true;
    }
    void subfoldersMatchFolderNavigator()
    {
        QFETCH(bool, disableBulk);
        setBulkListingDisabledForTesting(disableBulk);
        const auto reset = qScopeGuard([] { setBulkListingDisabledForTesting(false); });

        QTemporaryDir dir;
        const QDir root(dir.path());
        for (const char *name : {"img10", "img2", "a1", "a01", "a001", "Žluťoučký", "zebra", "Balík.app",
                                 "DELETE", "fotky.jpg", ".hidden"}) {
            QVERIFY(root.mkdir(QString::fromUtf8(name)));
        }
        writeDummy(root.filePath("a.jpg"));
        writeDummy(root.filePath("bez pripony"));
        QStringList expectedFiles{root.absoluteFilePath("a.jpg")};
#ifdef Q_OS_UNIX
        QVERIFY(root.mkdir("noaccess"));
        QVERIFY(QFile::setPermissions(root.filePath("noaccess"), QFileDevice::Permissions{}));
        const auto restore = qScopeGuard([&] {
            QFile::setPermissions(root.filePath("noaccess"),
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        });
        QVERIFY(QFile::link(root.filePath("img2"), root.filePath("dirlink")));
        QVERIFY(QFile::link(root.filePath(".hidden"), root.filePath("link to hidden")));
        QVERIFY(QFile::link(root.filePath("a.jpg"), root.filePath("filelink.jpg")));
        QVERIFY(QFile::link(root.filePath("missing"), root.filePath("broken")));
        QVERIFY(QFile::link(root.filePath("img2"), root.filePath(".hidden link")));
        QVERIFY(::mkfifo(QFile::encodeName(root.filePath("pipe")).constData(), 0600) == 0);
        expectedFiles << root.absoluteFilePath("filelink.jpg");
#endif
#ifdef Q_OS_MACOS
        QVERIFY(root.mkdir("flagged"));
        QVERIFY(::chflags(QFile::encodeName(root.filePath("flagged")).constData(), UF_HIDDEN) == 0);
        QVERIFY(QFile::link(root.filePath("flagged"), root.filePath("link to flagged")));
#endif

        const QStringList expected = FolderNavigator::subfolderNames(dir.path());
        for (const SortKey key : {SortKey::Name, SortKey::Date}) {
            const ScanLog log = runScan(dir.path(), key);
            QCOMPARE(log.events.count("subfolders"), 1);
            QCOMPARE(log.subfolders, expected);
            QStringList files = log.paths;
            files.sort();
            QCOMPARE(files, expectedFiles);
        }
        QVERIFY(expected.contains("a001"));
        QVERIFY(expected.indexOf("a1") < expected.indexOf("img2"));   // „.hidden“ je ve Windows vidět
        QVERIFY(!expected.contains("DELETE"));
        QVERIFY(expected.indexOf("img2") < expected.indexOf("img10"));

        const FolderNavResult direct = FolderNavigator::firstSubfolder(dir.path());
        const FolderNavResult listed = FolderNavigator::firstSubfolderFromListing(dir.path(), expected);
        QCOMPARE(listed.name, direct.name);
        QCOMPARE(listed.path, direct.path);
        QCOMPARE(listed.count, direct.count);
        QCOMPARE(listed.available, direct.available);
    }

    void folderWithoutSubfoldersReportsEmptyList()
    {
        QTemporaryDir dir;
        const ScanLog log = runScan(dir.path(), SortKey::Name);
        QCOMPARE(log.events, QStringList({"subfolders", "complete", "finished"}));
        QVERIFY(log.subfolders.isEmpty());
        QVERIFY(!FolderNavigator::firstSubfolderFromListing(dir.path(), log.subfolders).available);
    }
};

PV_GUI_TEST_MAIN(TestScan)
#include "gui_scan.moc"
