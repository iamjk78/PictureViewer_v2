// Testy úklidu dočasných a cache souborů: cache miniatur, snímky obrazovky,
// náhledy Office a diagnostické logy. Vše v dočasných složkách.

#include "GuiTestSupport.hpp"

#include <QtConcurrent>

#include "app/ScreenCapture.hpp"
#include "app/ThumbnailCacheManager.hpp"
#include "core/DiagLog.hpp"
#include "workers/ThumbnailWorker.hpp"

#include <QLockFile>
#include <QProcess>
#include <QSysInfo>

namespace {

bool makeFile(const QString &path, qint64 size, int ageDays = 0)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::ReadWrite) && file.resize(size)
           && (ageDays == 0
               || file.setFileTime(QDateTime::currentDateTime().addDays(-ageDays),
                                   QFileDevice::FileModificationTime));
}

} // namespace

class TestCache : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { setupTestConfig(); }
    void init() { removeTestConfig(); }
    void cleanupTestCase() { removeTestConfig(); }
    void cleanup() { ThumbnailCacheManager::setLimitsForTesting(0, 0, 0); }

    void eviction_removesLeastRecentlyUsedDownTo90Percent()
    {
        QTemporaryDir dir;
        QStringList files;
        for (int i = 0; i < 10; ++i) {   // 0 je nejstarší
            files << dir.filePath(QStringLiteral("ab/%1.thumb").arg(i));
            QVERIFY(makeFile(files.last(), 100, 20 - i));
        }
        QVERIFY(makeFile(dir.filePath("cizi.jpg"), 100, 100));
        ThumbnailCacheManager::setLimitsForTesting(1000, 0, 0);

        ThumbnailCacheManager::noteCacheHit(files.at(0));   // nejstarší se právě použil
        ThumbnailCacheManager::cleanupIfNeeded(dir.path());

        QVERIFY(QFile::exists(files.at(0)));
        QVERIFY(!QFile::exists(files.at(1)));
        QVERIFY(QFile::exists(files.at(2)));
        QCOMPARE(cachedThumbFiles(dir.path()), 9);
        QVERIFY(QFile::exists(dir.filePath("cizi.jpg")));
    }

    void hit_touchesOnlyFilesOlderThanOneDay()
    {
        QTemporaryDir dir;
        const QString old = dir.filePath("old.thumb");
        const QString recent = dir.filePath("recent.thumb");
        QVERIFY(makeFile(old, 1, 3));
        QVERIFY(makeFile(recent, 1));
        QFile file(recent);
        QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.setFileTime(QDateTime::currentDateTime().addSecs(-3600),
                                 QFileDevice::FileModificationTime));
        file.close();
        const QDateTime before = QFileInfo(recent).lastModified();

        ThumbnailCacheManager::noteCacheHit(old);
        ThumbnailCacheManager::noteCacheHit(recent);
        ThumbnailCacheManager::noteCacheHit(dir.filePath("missing.thumb"));

        QVERIFY(QFileInfo(old).lastModified() > QDateTime::currentDateTime().addSecs(-60));
        QCOMPARE(QFileInfo(recent).lastModified(), before);
        QVERIFY(!QFile::exists(dir.filePath("missing.thumb")));
    }

    void writes_enforceLimitDuringSession()
    {
        QTemporaryDir dir;
        ThumbnailCacheManager::setLimitsForTesting(1000, 500, 1);
        for (int i = 0; i < 20; ++i) {
            const QString file = dir.filePath(QStringLiteral("ab/%1.thumb").arg(i));
            QVERIFY(makeFile(file, 100, 30 - i));
            ThumbnailCacheManager::noteCacheWrite(dir.path(), file);
            QTest::qWait(3);
        }
        QTRY_VERIFY(ThumbnailCacheManager::usage(dir.path()).bytes <= 1400);
        QVERIFY(QFile::exists(dir.filePath("ab/19.thumb")));
    }

    void usageAndClear_runInBackground()
    {
        QTemporaryDir dir;
        QVERIFY(makeFile(dir.filePath("cache/ab/1.thumb"), 100));
        QVERIFY(makeFile(dir.filePath("cache/cd/2.thumb"), 50));
        const CacheUsage usage = ThumbnailCacheManager::usageAsync(dir.filePath("cache")).result();
        QCOMPARE(usage.bytes, qint64(150));
        QCOMPARE(usage.files, 2);
        QVERIFY(ThumbnailCacheManager::clearAsync(dir.filePath("cache")).result());
        QVERIFY(!QFileInfo::exists(dir.filePath("cache")));
    }

    void legacyLayout_removesOnlyPreProfileFolders()
    {
        QTemporaryDir dir;
        QTemporaryDir outside;
        const QString root = dir.filePath("PictureViewerThumbs");
        QVERIFY(makeFile(root + "/0a/x.thumb", 1));
        QVERIFY(makeFile(root + "/ab/x.thumb", 1));          // profil "ab"
        QVERIFY(makeFile(root + "/cd/x.thumb", 1));
        QVERIFY(makeFile(root + "/cd/notes.txt", 1));        // cizí obsah
        QVERIFY(makeFile(root + "/ef/sub/x.thumb", 1));      // podsložka
        QVERIFY(makeFile(root + "/abc/x.thumb", 1));         // jiný tvar jména
        QVERIFY(makeFile(root + "/Výchozí/0a/x.thumb", 1));
        QVERIFY(makeFile(outside.filePath("x.thumb"), 1));
#ifndef Q_OS_WIN
        QVERIFY(QFile::link(outside.path(), root + "/11"));
#endif

        QCOMPARE(ThumbnailCacheManager::removeLegacyLayout(root, {}), 0);
        QCOMPARE(ThumbnailCacheManager::removeLegacyLayout(root, {"Výchozí", "AB"}), 1);

        QVERIFY(!QFileInfo::exists(root + "/0a"));
        for (const char *kept : {"/ab/x.thumb", "/cd/x.thumb", "/cd/notes.txt", "/ef/sub/x.thumb",
                                 "/abc/x.thumb", "/Výchozí/0a/x.thumb"}) {
            QVERIFY2(QFile::exists(root + QString::fromUtf8(kept)), kept);
        }
        QVERIFY(QFile::exists(outside.filePath("x.thumb")));
    }

    // Klíče správce musí odpovídat tomu, co skutečně zapisují a čtou generátory.
    void removal_matchesImageWorkerKeys()
    {
        QTemporaryDir dir;
        const QString cache = dir.filePath("cache");
        const QString source = makeImagePaths(dir.path(), 1).first();
        ThumbnailWorker worker({source}, true, cache, QSharedPointer<WorkerControl>::create());
        worker.run();
        QCOMPARE(cachedThumbFiles(cache), 1);

        const QStringList thumbs = ThumbnailCacheManager::thumbnailFiles(cache, source);
        QVERIFY(QFile::remove(source));
        ThumbnailCacheManager::removeThumbnails(thumbs);

        QCOMPARE(cachedThumbFiles(cache), 0);
    }

    void removal_matchesVideoWorkerKeysAndListedStamp()
    {
        QTemporaryDir dir;
        const QString cache = dir.filePath("cache");
        const QString source = dir.filePath("clip.mp4");
        QVERIFY(makeFile(source, 10));
        // Otisk z výpisu složky se liší od skutečného — platí oba.
        auto stamps = QSharedPointer<FileStampIndex>::create();
        stamps->set(source, {123, 456});
        const QString listed =
            ThumbnailCacheManager::cacheFilePath(cache, source, {123, 456}, true);
        QDir().mkpath(QFileInfo(listed).absolutePath());
        QImage image(8, 8, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(listed, "JPG"));

        VideoThumbnailWorker worker(true, cache);
        worker.setFileStamps(stamps);
        QSignalSpy ready(&worker, &VideoThumbnailWorker::thumbnailReady);
        worker.retarget({source}, 1, 1);
        QCOMPARE(ready.count(), 1);   // generátor ji opravdu našel pod tímto klíčem

        ThumbnailCacheManager::removeThumbnails(
            ThumbnailCacheManager::thumbnailFiles(cache, source, stamps));
        QVERIFY(!QFile::exists(listed));
    }

    void screenshots_prunesGivenDirectoryOnly()
    {
        QTemporaryDir dir;
        QVERIFY(makeFile(dir.filePath("screenshot_old.png"), 1, 2));
        QVERIFY(makeFile(dir.filePath("screenshot_new.png"), 1));
        QVERIFY(makeFile(dir.filePath("other.png"), 1, 2));
        pruneOldScreenshots(dir.path());
        QVERIFY(!QFile::exists(dir.filePath("screenshot_old.png")));
        QVERIFY(QFile::exists(dir.filePath("screenshot_new.png")));
        QVERIFY(QFile::exists(dir.filePath("other.png")));
    }

    void office_removesDeadInstancesKeepsRunning()
    {
        QTemporaryDir dir;
        QProcess finished;
        finished.start(QCoreApplication::applicationFilePath(), {QStringLiteral("-functions")});
        QVERIFY(finished.waitForStarted());
        const qint64 deadPid = finished.processId();
        QVERIFY(finished.waitForFinished());
        // Zámek po spadlé instanci (formát QLockFile: PID, program, počítač).
        QFile stale(dir.filePath(QStringLiteral("instance-%1.lock").arg(deadPid)));
        QVERIFY(stale.open(QIODevice::WriteOnly));
        stale.write(QStringLiteral("%1\n%2\n%3\n")
                        .arg(deadPid)
                        .arg(QCoreApplication::applicationName(), QSysInfo::machineHostName())
                        .toUtf8());
        stale.close();
        const auto preview = [&dir](qint64 pid, const char *suffix) {
            return dir.filePath(QStringLiteral("pictureviewer-preview-%1-1.%2").arg(pid)
                                    .arg(QLatin1String(suffix)));
        };
        QVERIFY(makeFile(preview(deadPid, "pdf"), 1));
        QVERIFY(makeFile(preview(deadPid, "docx"), 1));

        const qint64 ownPid = QCoreApplication::applicationPid();
        QLockFile running(dir.filePath(QStringLiteral("instance-%1.lock").arg(ownPid)));
        running.setStaleLockTime(0);
        QVERIFY(running.tryLock());
        QVERIFY(makeFile(preview(ownPid, "pdf"), 1, 3));   // běžící i po dnech

        QVERIFY(makeFile(preview(999999999, "pdf"), 1));      // bez zámku, čerstvý
        QVERIFY(makeFile(preview(999999998, "pdf"), 1, 3));   // bez zámku, starý

        OfficeConverter::removeStaleFiles(dir.path());

        QVERIFY(!QFile::exists(preview(deadPid, "pdf")));
        QVERIFY(!QFile::exists(preview(deadPid, "docx")));
        QVERIFY(!QFile::exists(stale.fileName()));
        QVERIFY(QFile::exists(preview(ownPid, "pdf")));
        QVERIFY(QFile::exists(running.fileName()));
        QVERIFY(QFile::exists(preview(999999999, "pdf")));
        QVERIFY(!QFile::exists(preview(999999998, "pdf")));
    }

    void logs_stayWithinTotalBudget()
    {
        QTemporaryDir dir;
        const qint64 mb = 1024 * 1024;
        const auto log = [&dir](int i) {
            return dir.filePath(QStringLiteral("pictureviewer-2020010%1-000000-1.log").arg(i));
        };
        for (int i = 1; i <= 3; ++i) {
            QVERIFY(makeFile(log(i), 1));
        }
        QVERIFY(makeFile(log(4), 30 * mb));   // velký z dřívější verze
        QVERIFY(makeFile(log(5), 25 * mb));
        QVERIFY(makeFile(log(6), 9 * mb));

        diag::start(dir.path());
        diag::stop();

        QVERIFY(QFile::exists(log(6)));
        QVERIFY(QFile::exists(log(5)));
        for (int i = 1; i <= 4; ++i) {
            QVERIFY(!QFile::exists(log(i)));
        }
        QVERIFY(ThumbnailCacheManager::usage(dir.path()).bytes <= 50 * mb);
    }

    // Prázdná cache: první náhledy zakládají tytéž složky z více vláken najednou.
    void store_worksWhenSeveralThreadsCreateTheFolders()
    {
        QImage image(20, 20, QImage::Format_RGB32);
        image.fill(Qt::red);
        for (int round = 0; round < 30; ++round) {
            QTemporaryDir dir;
            const QString cache = dir.filePath("PictureViewerThumbs/Výchozí");
            QStringList files;
            for (int i = 0; i < 8; ++i) {
                files << cache + QStringLiteral("/%1/%2.thumb").arg(i, 2, 16, QLatin1Char('0')).arg(i);
            }
            QtConcurrent::blockingMap(files, [&](const QString &file) {
                ThumbnailCacheManager::store(cache, file, image);
            });
            QCOMPARE(cachedThumbFiles(cache), 8);
        }
    }
};

PV_GUI_TEST_MAIN(TestCache)
#include "gui_cache.moc"
