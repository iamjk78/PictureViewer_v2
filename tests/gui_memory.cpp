// Paměť a cache: velikost a chování RAM cache obrázků, souběh dekódování,
// uvolňování ikon v panelu náhledů.
#include "GuiTestSupport.hpp"

#include "app/ThumbnailCacheManager.hpp"
#include "workers/ThumbnailWorker.hpp"

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

// Hotová miniatura videa v diskové cache — přehrávač pak není potřeba.
void seedVideoThumbnail(const QString &cacheDir, const QString &path, FileStamp stamp)
{
    const QString file = ThumbnailCacheManager::cacheFilePath(cacheDir, path, stamp, /*video=*/true);
    QDir().mkpath(QFileInfo(file).absolutePath());
    QImage image(192, 108, QImage::Format_RGB32);
    image.fill(Qt::red);
    QVERIFY(image.save(file, "JPG"));
}

} // namespace

class TestMemory : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { setupTestConfig(); }
    void init() { removeTestConfig(); }
    void cleanupTestCase() { removeTestConfig(); }

    void imageCache_limitFollowsPhysicalMemory()
    {
        constexpr quint64 GB = 1024ull * 1024 * 1024;
        QCOMPARE(ImageLoader::cacheLimitKb(0), 512 * 1024);   // nezjištěno
        QCOMPARE(ImageLoader::cacheLimitKb(2 * GB), 512 * 1024);
        QCOMPARE(ImageLoader::cacheLimitKb(8 * GB), 1024 * 1024);
        QCOMPARE(ImageLoader::cacheLimitKb(64 * GB), 1536 * 1024);
    }

    // Listování fotkami 24 Mpx: kromě první už musí být každá přednačtená, i na
    // počítači s nejmenším limitem.
    void imageCache_browsing24MpxHitsPrefetchedImages()
    {
        QTemporaryDir dir;
        QStringList paths;
        for (int i = 0; i < 8; ++i) {
            paths << dir.filePath(QStringLiteral("p%1.jpg").arg(i));
            saveColor(paths.last(), Qt::red, QSize(6000, 4000));
        }
        ImageLoader loader;
        loader.setCacheLimitForTesting(ImageLoader::cacheLimitKb(0));
        bool busy = false;
        connect(&loader, &ImageLoader::busyChanged, this, [&busy](bool b) { busy = b; });
        QSignalSpy ready(&loader, &ImageLoader::imageReady);
        int hits = 0;
        for (int i = 0; i < 6; ++i) {
            loader.skipPending();
            if (!loader.cachedImage(paths.at(i)).isNull()) {
                ++hits;
            } else {
                loader.request(paths.at(i));
            }
            loader.prefetch({paths.at(i + 1), paths.at(i + 2)});
            QTRY_VERIFY_WITH_TIMEOUT(!busy, 60000);
        }
        QVERIFY2(hits >= 5, qPrintable(QString::number(hits)));
        QCOMPARE(ready.count(), 8);   // nic se nedekódovalo dvakrát
    }

    void imageCache_prefetchNeverEvictsCurrentOrNearerNeighbor()
    {
        QTemporaryDir dir;
        QStringList paths;
        for (int i = 0; i < 3; ++i) {
            paths << dir.filePath(QStringLiteral("p%1.png").arg(i));
            saveColor(paths.last(), Qt::red, QSize(1000, 1000));   // 3,9 MB
        }
        ImageLoader loader;
        loader.setCacheLimitForTesting(9000);   // vejdou se dva
        QSignalSpy ready(&loader, &ImageLoader::imageReady);
        QSignalSpy busy(&loader, &ImageLoader::busyChanged);
        loader.request(paths.at(0));
        loader.prefetch({paths.at(1), paths.at(2)});
        QTRY_COMPARE_WITH_TIMEOUT(busy.count(), 6, 10000);   // tři zahájené, tři skončené
        QCOMPARE(ready.count(), 2);   // třetí se ani nedekódoval
        QVERIFY(loader.cachedStamp(paths.at(2)).isEmpty());
        QVERIFY(!loader.cachedStamp(paths.at(1)).isEmpty());
        QVERIFY(!loader.cachedImage(paths.at(0)).isNull());

        // Vynechané přednačtení nesmí spolknout skutečné vyžádání.
        loader.prefetch({paths.at(1), paths.at(2)});
        loader.request(paths.at(2));
        QTRY_VERIFY_WITH_TIMEOUT(ready.count() >= 3 && ready.last().at(0).toString() == paths.at(2), 10000);
        QVERIFY(!loader.cachedImage(paths.at(2)).isNull());
    }

    // Bez otisku by se před uložením nepoznalo, že soubor mezitím někdo změnil.
    void imageCache_stampIsKnownForImageLargerThanCache()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("big.png");
        saveColor(path, Qt::red, QSize(1000, 1000));
        ImageLoader loader;
        loader.setCacheLimitForTesting(1000);
        QString stampAtDelivery;
        connect(&loader, &ImageLoader::imageReady, this,
                [&](const QString &p) { stampAtDelivery = loader.cachedStamp(p); });
        loader.request(path);
        QTRY_COMPARE_WITH_TIMEOUT(stampAtDelivery, ImageLoader::cacheKey(path), 10000);
        QVERIFY(loader.cachedImage(path).isNull());
        loader.invalidate(path);
        QVERIFY(loader.cachedStamp(path).isEmpty());
    }

#ifdef Q_OS_UNIX
    // Roura bez konce = čtení zaseknuté na mrtvém disku. Zápis do ní jde otevřít bez
    // čekání, jen když ji má načítání otevřenou — tak se spočítají běžící.
    void imageLoader_limitsConcurrentLoadsButSurvivesStuckOnes()
    {
        QTemporaryDir dir;
        const QString good = dir.filePath("good.png");
        saveColor(good, Qt::red);
        QStringList stuck;
        for (int i = 0; i < 6; ++i) {
            stuck << dir.filePath(QStringLiteral("stuck%1.png").arg(i));
            QCOMPARE(mkfifo(QFile::encodeName(stuck.last()).constData(), 0600), 0);
        }
        // Zaseknutí až za hlavičkou: během jejího čtení drží Qt zámek společný pro
        // všechny QImageReadery. QFile čte po 16 kB.
        QImage noise(300, 300, QImage::Format_RGB32);
        QRandomGenerator(1).fillRange(reinterpret_cast<quint32 *>(noise.bits()), 300 * 300);
        QByteArray start;
        QBuffer buffer(&start);
        QVERIFY(noise.save(&buffer, "PNG"));
        QVERIFY(start.size() > 40000);
        start.truncate(20000);
        QHash<QString, int> writers;
        const auto countRunning = [&] {
            for (const QString &path : std::as_const(stuck)) {
                if (!writers.contains(path)) {
                    const int fd = ::open(QFile::encodeName(path).constData(), O_WRONLY | O_NONBLOCK);
                    if (fd >= 0) {
                        ::fcntl(fd, F_SETFL, 0);   // zápis už čekat smí
                        (void)!::write(fd, start.constData(), start.size());
                        writers.insert(path, fd);
                    }
                }
            }
            return static_cast<int>(writers.size());
        };

        ImageLoader loader;
        // Zavření rour čtení ukončí; na zbylé pak dojde. I po neúspěchu testu,
        // jinak by destruktor loaderu čekal navždy.
        const auto unblock = qScopeGuard([&] {
            QElapsedTimer timer;
            timer.start();
            while (!loader.waitForDone(20) && timer.elapsed() < 10000) {
                countRunning();
                for (int &fd : writers) {
                    if (fd >= 0) {
                        ::close(std::exchange(fd, -1));
                    }
                }
            }
        });
        QSignalSpy ready(&loader, &ImageLoader::imageReady);
        for (int i = 0; i < 3; ++i) {
            loader.request(stuck.at(i));
        }
        QTRY_COMPARE_WITH_TIMEOUT(countRunning(), 3, 5000);
        loader.request(good);   // čtvrté místo zbývá
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, 5000);
        QCOMPARE(ready.first().at(0).toString(), good);

        for (int i = 3; i < 6; ++i) {
            loader.request(stuck.at(i));
        }
        QTRY_COMPARE_WITH_TIMEOUT(countRunning(), 4, 5000);
        QTest::qWait(300);
        QCOMPARE(countRunning(), 4);
    }

    // Velký obrázek bez zmenšeného dekódování jde jen jeden naráz: ostatní velké
    // čekají, malé ne, a čekání nezdrží ukončení.
    void largeThumbnails_waitWithoutBlockingSmallOnesOrShutdown()
    {
        QTemporaryDir dir;
        const QString large = dir.filePath("large.png");
        saveColor(large, Qt::red, QSize(5000, 4000));
        QFile source(large);
        QVERIFY(source.open(QIODevice::ReadOnly));
        const QByteArray data = source.readAll();
        constexpr qsizetype kFirstPart = 20000;   // QFile čte po 16 kB: hlavička projde, zbytek vázne
        QVERIFY(data.size() > 2 * kFirstPart);
        QStringList paths{large};
        for (int i = 0; i < 3; ++i) {   // víc, než má panel vláken
            paths << dir.filePath(QStringLiteral("large%1.png").arg(i));
            QVERIFY(QFile::copy(large, paths.last()));
        }
        paths += makeImagePaths(dir.path(), 6);

        // První velký se zasekne uprostřed čtení.
        const QString pipe = dir.filePath("pipe.png");
        QCOMPARE(mkfifo(QFile::encodeName(pipe).constData(), 0600), 0);
        int fd = ::open(QFile::encodeName(pipe).constData(), O_RDWR);
        QVERIFY(fd >= 0);
        std::atomic<bool> pipeDone{false};
        QImage pipeThumbnail;
        QThreadPool pool;
        const auto finishPipe = [&] {
            for (qsizetype written = kFirstPart; fd >= 0 && written < data.size();) {
                const ssize_t n = ::write(fd, data.constData() + written, data.size() - written);
                if (n <= 0) {
                    break;
                }
                written += n;
            }
            if (fd >= 0) {
                ::close(std::exchange(fd, -1));   // konec souboru
            }
        };
        const auto cleanup = qScopeGuard([&] {
            finishPipe();
            pool.waitForDone(20000);
        });
        auto *holder = new ThumbnailWorker({pipe}, false, {}, QSharedPointer<WorkerControl>::create());
        holder->setCallbacks([&](const QString &, const QImage &image) { pipeThumbnail = image; },
                             [&] { pipeDone = true; });
        pool.start(holder);
        QCOMPARE(::write(fd, data.constData(), kFirstPart), ssize_t(kFirstPart));
        QTest::qWait(300);

        {
            ThumbnailPanel panel;
            panel.resize(220, 1600);
            panel.show();
            panel.loadImages(paths);
            QTRY_VERIFY_WITH_TIMEOUT(loadedThumbnails(panel) >= 6, 4000);
            QTest::qWait(1000);
            QCOMPARE(loadedThumbnails(panel), 6);
            QVERIFY(panel.iconAt(0).isNull());
            QVERIFY(!pipeDone);
            QElapsedTimer timer;
            timer.start();
            panel.shutdown();
            QVERIFY(panel.waitForWorkers(2000));
            QVERIFY2(timer.elapsed() < 1000, qPrintable(QString::number(timer.elapsed())));
        }

        // Po uvolnění se dočká zaseknutý i další velký.
        ThumbnailPanel panel;
        panel.resize(220, 1200);
        panel.show();
        panel.loadImages({large});
        finishPipe();
        QTRY_VERIFY_WITH_TIMEOUT(pipeDone, 20000);
        QVERIFY(!pipeThumbnail.isNull());
        QTRY_VERIFY_WITH_TIMEOUT(!panel.iconAt(0).isNull(), 20000);
    }
#endif

    // Prohlédnutí celé složky nesmí nechat v paměti ikony všech souborů; po
    // návratu se miniatury vrátí z diskové cache, i když originály už nejsou.
    void icons_areReleasedFarAwayAndRestoredFromDiskCache()
    {
        QTemporaryDir dir, cache;
        QStringList paths = makeImagePaths(dir.path(), 3000);
        const QString video = dir.filePath("clip.mp4");
        const QString text = dir.filePath("note.txt");
        const QString memoryOnly = dir.filePath("img_0012.jpg");
        writeDummy(video);
        writeDummy(text);
        paths.insert(10, video);
        paths.insert(11, text);
        const int memoryRow = static_cast<int>(paths.indexOf(memoryOnly));
        auto stamps = QSharedPointer<FileStampIndex>::create();
        for (const QString &path : std::as_const(paths)) {
            stamps->set(path, {1234, 5678});
        }
        seedVideoThumbnail(cache.path(), video, {1234, 5678});

        VideoThumbnailWorker videoWorker(true, cache.path());
        videoWorker.setFileStamps(stamps);
        ThumbnailPanel panel;
        connect(&panel, &ThumbnailPanel::videoThumbnailsWanted, &videoWorker,
                [&](int generation, const QStringList &wanted, int foreground) {
                    videoWorker.retarget(wanted, generation, foreground);
                });
        connect(&videoWorker, &VideoThumbnailWorker::thumbnailReady, &panel, &ThumbnailPanel::setVideoThumbnail);
        panel.setDisplayMode(ThumbnailPanel::DisplayMode::Grid);
        panel.setDiskCache(true, cache.path());
        panel.setFileStamps(stamps);
        panel.resize(900, 900);
        panel.show();
        panel.loadImages(paths);
        const qint64 playIcon = panel.iconAt(10).cacheKey();
        const qint64 textIcon = panel.iconAt(11).cacheKey();
        panel.setCurrentIndex(0);
        const auto hasThumbnail = [&](int row, qint64 placeholder) {
            return !panel.iconAt(row).isNull() && panel.iconAt(row).cacheKey() != placeholder;
        };
        const auto allRestored = [&] {
            return hasThumbnail(10, playIcon) && hasThumbnail(11, textIcon) && hasThumbnail(20, 0)
                   && hasThumbnail(memoryRow, 0);
        };
        QTRY_VERIFY_WITH_TIMEOUT(allRestored(), 10000);
        // Tak se nastavuje náhled z Office na Windows; na disku není.
        QImage page(100, 140, QImage::Format_RGB32);
        page.fill(Qt::white);
        panel.setDocumentThumbnail(memoryOnly, page);
        const qint64 memoryIcon = panel.iconAt(memoryRow).cacheKey();

        QScrollBar *bar = panel.verticalScrollBar();
        int perScreen = 0;
        for (int row = 0; row < panel.count(); ++row) {
            perScreen += panel.visualItemRect(panel.item(row)).intersects(panel.viewport()->rect());
        }
        const auto allVisibleLoaded = [&] {
            for (int row = 0; row < panel.count(); ++row) {
                if (panel.visualItemRect(panel.item(row)).intersects(panel.viewport()->rect())
                    && panel.iconAt(row).isNull()) {
                    return false;
                }
            }
            return true;
        };
        int most = 0;
        for (int value = 0; value < bar->maximum(); value += bar->pageStep()) {
            bar->setValue(value);
            QTRY_VERIFY_WITH_TIMEOUT(allVisibleLoaded(), 10000);
            most = qMax(most, loadedThumbnails(panel));
        }
        bar->setValue(bar->maximum());
        QTRY_VERIFY_WITH_TIMEOUT(allVisibleLoaded(), 10000);
        QTest::qWait(300);
        // Viditelná a 3 obrazovky na každou stranu, plus nedoběhlý přepočet.
        QVERIFY2(most <= 10 * perScreen,
                 qPrintable(QStringLiteral("%1 ikon, %2 na obrazovku").arg(most).arg(perScreen)));

        QVERIFY(!panel.iconAt(0).isNull());   // aktuální položka
        QCOMPARE(panel.iconAt(memoryRow).cacheKey(), memoryIcon);
        QVERIFY(panel.iconAt(20).isNull());
        QCOMPARE(panel.iconAt(10).cacheKey(), playIcon);
        QCOMPARE(panel.iconAt(11).cacheKey(), textIcon);

        for (const QString &path : std::as_const(paths)) {
            QFile::remove(path);
        }
        bar->setValue(0);
        QTRY_VERIFY_WITH_TIMEOUT(allRestored(), 10000);
        panel.shutdown();
        QVERIFY(panel.waitForWorkers(5000));
    }

    void icons_areKeptWithoutDiskCache()
    {
        QTemporaryDir dir;
        ThumbnailPanel panel;
        panel.setDiskCache(false, {});
        panel.resize(220, 300);
        panel.show();
        panel.loadImages(makeImagePaths(dir.path(), 200));
        QTRY_VERIFY_WITH_TIMEOUT(!panel.iconAt(0).isNull() && !panel.iconAt(1).isNull(), 5000);
        panel.setCurrentIndex(199);
        QTRY_VERIFY_WITH_TIMEOUT(!panel.iconAt(199).isNull(), 5000);
        QTest::qWait(300);
        QVERIFY(!panel.iconAt(0).isNull());
    }

    // Zahřívání na pozadí jen plní cache; miniaturu dostane až viditelné video.
    void videoWorker_tailOnlyReportsHandled()
    {
        QTemporaryDir dir, cache;
        QStringList paths;
        auto stamps = QSharedPointer<FileStampIndex>::create();
        for (int i = 0; i < 4; ++i) {
            paths << dir.filePath(QStringLiteral("v%1.mp4").arg(i));
            stamps->set(paths.last(), {1, 2});
            seedVideoThumbnail(cache.path(), paths.last(), {1, 2});
        }
        VideoThumbnailWorker worker(true, cache.path());
        worker.setFileStamps(stamps);
        QSignalSpy ready(&worker, &VideoThumbnailWorker::thumbnailReady);
        QSignalSpy handled(&worker, &VideoThumbnailWorker::videoHandled);
        worker.retarget(paths, 1, 1);
        QTRY_COMPARE_WITH_TIMEOUT(handled.count(), 4, 5000);
        QCOMPARE(ready.count(), 1);
        QCOMPARE(ready.first().at(1).toString(), paths.at(0));

        worker.retarget(paths, 1, 0);   // hotový ocas se neprochází znovu
        QTest::qWait(100);
        QCOMPARE(handled.count(), 4);
        worker.retarget({paths.at(3), paths.at(3)}, 1, 1);   // uživatel k němu dojel
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 2, 5000);
        QTest::qWait(100);
        QCOMPARE(ready.count(), 2);
        QCOMPARE(ready.last().at(1).toString(), paths.at(3));
    }

    // Úklid cache maže nejdéle nepoužité — čtení i zahřívání proto musí čas
    // použití obnovit a zápis se musí započítat do limitu.
    void diskCache_workersReportHitsAndWrites()
    {
        QTemporaryDir dir, cache;
        const QStringList images = makeImagePaths(dir.path(), 2);
        const QString video = dir.filePath("v.mp4");
        const QString tail = dir.filePath("tail.mp4");
        auto stamps = QSharedPointer<FileStampIndex>::create();
        for (const QString &path : QStringList{video, tail} + images) {
            stamps->set(path, {1, 2});
        }
        const auto run = [&](const QString &path, bool cacheOnly) {
            auto *worker = new ThumbnailWorker({path}, true, cache.path(), QSharedPointer<WorkerControl>::create());
            worker->setFileStamps(stamps);
            if (cacheOnly) {
                worker->setCacheOnly({}, 0);
            }
            QThreadPool pool;
            pool.start(worker);
            pool.waitForDone();
        };
        run(images.at(0), false);
        run(images.at(1), true);
        seedVideoThumbnail(cache.path(), video, {1, 2});
        seedVideoThumbnail(cache.path(), tail, {1, 2});

        const QDateTime old = QDateTime::currentDateTime().addDays(-10);
        QStringList files;
        for (const QString &path : {images.at(0), images.at(1), video, tail}) {
            files << ThumbnailCacheManager::cacheFilePath(cache.path(), path, {1, 2}, path.endsWith(".mp4"));
            QFile file(files.last());
            QVERIFY(file.open(QIODevice::ReadWrite | QIODevice::ExistingOnly));
            QVERIFY(file.setFileTime(old, QFileDevice::FileModificationTime));
        }
        run(images.at(0), false);
        run(images.at(1), true);
        VideoThumbnailWorker worker(true, cache.path());
        worker.setFileStamps(stamps);
        worker.retarget({video, tail}, 1, 1);
        for (const QString &file : std::as_const(files)) {
            QTRY_VERIFY2_WITH_TIMEOUT(QFileInfo(file).lastModified() > old.addDays(1), qPrintable(file), 5000);
        }

        for (const bool cacheOnly : {false, true}) {   // zápis spustí úklid
            const auto restore = qScopeGuard([] { ThumbnailCacheManager::setLimitsForTesting(0, 0, 0); });
            ThumbnailCacheManager::setLimitsForTesting(1, 1, 1);
            QFile::remove(files.at(cacheOnly));
            run(images.at(cacheOnly), cacheOnly);
            QTRY_COMPARE_WITH_TIMEOUT(cachedThumbFiles(cache.path()), 0, 5000);
        }
    }

    void panel_removalIsFastInLargeFolder()
    {
        QStringList paths;
        for (int i = 0; i < 20000; ++i) {
            paths << QStringLiteral("/nonexistent/f%1.jpg").arg(i);
        }
        ThumbnailPanel panel;
        panel.loadImages(paths);
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < 200; ++i) {
            panel.removeImage(10000);
        }
        const qint64 ms = timer.elapsed();   // dřív 500 ms i na nezatíženém stroji
        QVERIFY2(ms < 200, qPrintable(QStringLiteral("200 řádků: %1 ms").arg(ms)));
    }

    // Pozdě doručená miniatura nesmí sáhnout na smazanou položku ani minout
    // přejmenovanou.
    void panel_lateThumbnailsFindTheRightItem()
    {
        QImage image(64, 64, QImage::Format_RGB32);
        image.fill(Qt::red);
        ThumbnailPanel panel;
        panel.loadImages({"/x/a.mp4", "/x/b.mp4", "/x/c.mp4", "/x/d.mp4"});
        const qint64 placeholder = panel.iconAt(0).cacheKey();
        const int generation = panel.generation();

        panel.updateImagePath("/x/a.mp4", "/x/b.mp4");   // přes existující položku
        panel.removeImage(1);                            // ta původní „b“
        panel.setVideoThumbnail(generation, "/x/a.mp4", image);
        QCOMPARE(panel.iconAt(0).cacheKey(), placeholder);
        panel.setVideoThumbnail(generation, "/x/b.mp4", image);
        QVERIFY(panel.iconAt(0).cacheKey() != placeholder);

        panel.removeImage(1);   // „c“
        panel.setVideoThumbnail(generation, "/x/c.mp4", image);
        QCOMPARE(panel.iconAt(1).cacheKey(), placeholder);
        panel.appendImages({"/x/e.mp4"});
        panel.setVideoThumbnail(generation, "/x/e.mp4", image);
        QVERIFY(panel.iconAt(2).cacheKey() != placeholder);
        QCOMPARE(panel.iconAt(1).cacheKey(), placeholder);
        panel.loadImages({});
        panel.setVideoThumbnail(panel.generation(), "/x/b.mp4", image);
        QCOMPARE(panel.count(), 0);
    }
};

PV_GUI_TEST_MAIN(TestMemory)
#include "gui_memory.moc"
