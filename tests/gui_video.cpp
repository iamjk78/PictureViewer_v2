// Testy přehrávače videa nad skutečným multimediálním backendem. Vzorky jsou
// vložené v base64 (1 s, 64×36 bodů, červená plocha), nic se neinstaluje ani
// negeneruje. Běží jen s backendem FFmpeg — ten dekóduje i bez okna; AVFoundation
// (Qt z Homebrew) na platformě offscreen video vůbec nenačte.

#include "GuiTestSupport.hpp"

#include <QAudioOutput>
#include <QGraphicsScene>
#include <QGraphicsVideoItem>
#include <QGraphicsView>
#include <QMediaFormat>
#include <QMediaPlayer>
#include <QVideoFrame>
#include <QVideoSink>

namespace {

constexpr char kH264Mkv[] =
    "GkXfo6NChoEBQveBAULygQRC84EIQoKIbWF0cm9za2FCh4EEQoWBAhhTgGcBAAAAAAADGxFNm3TAv4REA7UTTbuLU6uEFUmp"
    "ZlOsgaFNu4tTq4QWVK5rU6yB7027jFOrhBJUw2dTrIIBjk27jFOrhBxTu2tTrIIC/+wBAAAAAAAAUwAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAFUmp"
    "Zsm/hHr4Om8q17GDD0JATYCMTGF2ZjYzLjEuMTAyV0GMTGF2ZjYzLjEuMTAyc6SQDf2THv79d78PQ4Mp5T4OUESJiECPQAAA"
    "AAAAFlSua0CZv4Q7dn/orgEAAAAAAACK14EBc8WIjeGe1m2Ck0ScgQAitZyDdW5kiIEAho9WX01QRUc0L0lTTy9BVkODgQEj"
    "44OEBfXhAOCQsIFAuoEkmoECVbCEVbmBAVXugQDsAQAAAAAAAAIAAGOirwFkAAr/4QAaZ2QACqxyBER/nwEQAAADABAAAAMB"
    "QPEiWEYBAAZo6EOPLIv9+PgAElTDZ0CBv4R1l53Ec3OfY8CAZ8iZRaOHRU5DT0RFUkSHjExhdmY2My4xLjEwMnNz1mPAi2PF"
    "iI3hntZtgpNEZ8ihRaOHRU5DT0RFUkSHlExhdmM2My4xLjEwMiBsaWJ4MjY0Z8ihRaOIRFVSQVRJT05Eh5MwMDowMDowMS4w"
    "MDAwMDAwMDAAH0O2dUDkv4R032Ju54EAo6yBAACAAAAAJGWIgQACP/7n4/wKaysRxL9NUCjN6bXcqLo1x7YozakvH3bhP6OT"
    "gQOEAAAAAAtBmgktiG///qfuQKORgQGQAAAAAAlBnhCHEEP/BfWjkYEAZAAAAAAJAZ4YJohv/w3oo5GBAMgAAAAACQGeGEaI"
    "b/8N6aORgQEsAAAAAAkBnhhmiG//DemjkYEB9AAAAAAJAZ4YrUhv/w3po5GBAlgAAAAACQGeGM1Ib/8N6aORgQK8AAAAAAkB"
    "nhjtSG//DeijkYEDIAAAAAAJAZ4ZDUhv/w3oHFO7a5e/hI529xi7j7OBALeK94EB8YICFfCBCQ==";

// Jediný klíčový snímek na začátku — po skoku dál už žádný obraz nepřijde.
constexpr char kSingleKeyframeTs[] =
    "R0AREABC8CUAAcEAAP8B/wAB/IAUSBIBBkZGbXBlZwlTZXJ2aWNlMDF3fEPK////////////////////////////////////////"
    "////////////////////////////////////////////////////////////////////////////////////////////////////"
    "//////////////////////////////////////////////////9HQAAQAACwDQABwQAAAAHwACqxBLL/////////////////////"
    "////////////////////////////////////////////////////////////////////////////////////////////////////"
    "////////////////////////////////////////////////////////////////////////////////////////////////////"
    "/0dQABAAArASAAHBAADhAPAAG+EA8AAVvU1W////////////////////////////////////////////////////////////////"
    "////////////////////////////////////////////////////////////////////////////////////////////////////"
    "////////////////////////////////////////////////////R0EAME9QAAB7DH4A////////////////////////////////"
    "////////////////////////////////////////////////////////////////AAAB4AAAgMAKMQALN/ERAAfYYQAAAAEJ8AAA"
    "AAFnZAAKrNlEf58BEAAAAwAQAAADAIDxIllgAAAAAWjr48siwAAAAWWIhAAU//7s2n4FNj3X58U0N7WUtbcrqaemJWAE7ZghquJQ"
    "K61HQQAxkAD/////////////////////////////////////////////////////////////////////////////////////////"
    "////////////////////////////////////////////////////////////////////////////////////////////////////"
    "/wAAAeAAAIDACjEAD/cREQAJiCkAAAABCfAAAAABQZokbEE//rU5WEdBADKSAP//////////////////////////////////////"
    "////////////////////////////////////////////////////////////////////////////////////////////////////"
    "//////////////////////////////////////////////////////8AAAHgAACAwAoxAA2XgREACzfxAAAAAQnwAAAAAUGeQniC"
    "PwQ9R0EAM5cA////////////////////////////////////////////////////////////////////////////////////////"
    "////////////////////////////////////////////////////////////////////////////////////////////////////"
    "////////////AAAB4AAAgIAFIQAL57kAAAABCfAAAAABAZ5hdEEPBfRHQQA0khAAASrUfgD/////////////////////////////"
    "////////////////////////////////////////////////////////////////////////////////////////////////////"
    "////////////////////////////////////////////////////////AAAB4AAAgMAKMQAPR0kRAA2XgQAAAAEJ8AAAAAEBnmNq"
    "QQ8F9UdBADWKAP//////////////////////////////////////////////////////////////////////////////////////"
    "////////////////////////////////////////////////////////////////////////////////////////////////AAAB"
    "4AAAgMAKMQAVtjERAA9HSQAAAAEJ8AAAAAFBmmhJqEFomUwIJf/+tTlZR0EANpAA////////////////////////////////////"
    "////////////////////////////////////////////////////////////////////////////////////////////////////"
    "//////////////////////////////////////////////////////8AAAHgAACAwAoxABNWoREAD/cRAAAAAQnwAAAAAUGehkUR"
    "LBH/BD1HQQA3lwD/////////////////////////////////////////////////////////////////////////////////////"
    "////////////////////////////////////////////////////////////////////////////////////////////////////"
    "//////////////8AAAHgAACAgAUhABGm2QAAAAEJ8AAAAAEBnqV0QQ8F9UdBADiSEAAB2px+AP//////////////////////////"
    "////////////////////////////////////////////////////////////////////////////////////////////////////"
    "//////////////////////////////////////////////////////////8AAAHgAACAwAoxABUGaREAE1ahAAAAAQnwAAAAAQGe"
    "p2pBDwX0R0EAOYoA////////////////////////////////////////////////////////////////////////////////////"
    "//////////////////////////////////////////////////////////////////////////////////////////////////8A"
    "AAHgAACAwAoxABnFiREAFQZpAAAAAQnwAAAAAUGaq0moQWyZTAgh//6qcrBHQQA6kAD/////////////////////////////////"
    "////////////////////////////////////////////////////////////////////////////////////////////////////"
    "/////////////////////////////////////////////////////////wAAAeAAAIDACjEAF2X5EQAVtjEAAAABCfAAAAABQZ7J"
    "RRUsEf8EPUdBADuSAP//////////////////////////////////////////////////////////////////////////////////"
    "////////////////////////////////////////////////////////////////////////////////////////////////////"
    "//////////8AAAHgAACAwAoxABkVwREAF2X5AAAAAQnwAAAAAQGe6mpBDwX0";

// Otočení o 90° v metadatech (video z telefonu na výšku).
constexpr char kRotatedMov[] =
    "AAAAFGZ0eXBxdCAgAAACAHF0ICAAAAAId2lkZQAAAKdtZGF0AAAAJGWIgQACP/7n4/wKaysRxL9NUCjN6bXcqLo1x7Yozakv"
    "H3bhPwAAAAtBmgktiG///qfuQAAAAAlBnhCHEEP/BfUAAAAJAZ4YJohv/w3oAAAACQGeGEaIb/8N6QAAAAkBnhhmiG//DekA"
    "AAAJAZ4YrUhv/w3pAAAACQGeGM1Ib/8N6QAAAAkBnhjtSG//DegAAAAJAZ4ZDUhv/w3oAAADYm1vb3YAAABsbXZoZAAAAAAA"
    "AAAAAAAAAAAAKAAAACgAAAEAAAEAAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAAAAAAQAAAAAAAAAAAAAAAAAAQAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAIAAALOdHJhawAAAFx0a2hkAAAAAwAAAAAAAAAAAAAAAQAAAAAAACgAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAD//wAAAAAAAAABAAAAAAAAAAAAAAAAAAAAAAAAQAAAAABAAAAAJAAAAAAAJGVkdHMAAAAcZWxzdAAAAAAA"
    "AAABAAAoAAAACAAAAQAAAAACRm1kaWEAAAAgbWRoZAAAAAAAAAAAAAAAAAAAKAAAACgAf/8AAAAAAC1oZGxyAAAAAG1obHJ2"
    "aWRlAAAAAAAAAAAAAAAADFZpZGVvSGFuZGxlcgAAAfFtaW5mAAAAFHZtaGQAAAABAAAAAAAAAAAAAAAsaGRscgAAAABkaGxy"
    "dXJsIAAAAAAAAAAAAAAAAAtEYXRhSGFuZGxlcgAAACRkaW5mAAAAHGRyZWYAAAAAAAAAAQAAAAx1cmwgAAAAAQAAAYVzdGJs"
    "AAAArXN0c2QAAAAAAAAAAQAAAJ1hdmMxAAAAAAAAAAEAAAAARkZNUAAAAgAAAAIAAEAAJABIAAAASAAAAAAAAAABFExhdmM2"
    "My4xLjEwMiBsaWJ4MjY0AAAAAAAAAAAAAAAAGP//AAAAN2F2Y0MBZAAK/+EAGmdkAAqscgREf58BEAAAAwAQAAADAUDxIlhG"
    "AQAGaOhDjyyL/fj4AAAAABBwYXNwAAAAAQAAAAEAAAAYc3R0cwAAAAAAAAABAAAACgAABAAAAAAUc3RzcwAAAAAAAAABAAAA"
    "AQAAADhjdHRzAAAAAAAAAAUAAAABAAAIAAAAAAEAACgAAAAAAQAAEAAAAAADAAAAAAAAAAQAAAQAAAAAHHN0c2MAAAAAAAAA"
    "AQAAAAEAAAAKAAAAAQAAADxzdHN6AAAAAAAAAAAAAAAKAAAAKAAAAA8AAAANAAAADQAAAA0AAAANAAAADQAAAA0AAAANAAAA"
    "DQAAABRzdGNvAAAAAAAAAAEAAAAkAAAAIHVkdGEAAAAYqXN3cgAMVcRMYXZmNjMuMS4xMDI=";

// Obraz začíná o 25 ms později než zvuk — na začátek se v něm nedá přetočit.
constexpr char kLateVideoFlv[] =
    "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";

constexpr char kAv1Webm[] =
    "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";

// Jen FFmpeg umí Matrosku; bez multimediálního pluginu je seznam prázdný.
bool hasFfmpegBackend()
{
    return QMediaFormat().supportedFileFormats(QMediaFormat::Decode).contains(QMediaFormat::Matroska);
}

// Barva bodu snímku. Softwarově dekódované 10bitové video (YUV420P10) umí Qt převést
// na QImage jen přes grafickou kartu, kterou platforma offscreen nemá.
QColor colorAt(QVideoFrame frame, int x, int y)
{
    if (frame.pixelFormat() != QVideoFrameFormat::Format_YUV420P10) {
        return frame.toImage().pixelColor(x, y);
    }
    if (!frame.map(QVideoFrame::ReadOnly)) {
        return {};
    }
    const auto sample = [&frame](int plane, int column, int row) {
        const uchar *line = frame.bits(plane) + row * frame.bytesPerLine(plane);
        return reinterpret_cast<const quint16 *>(line)[column] / 4.0;
    };
    const double luma = 1.164 * (sample(0, x, y) - 16);   // BT.709, omezený rozsah
    const double cb = sample(1, x / 2, y / 2) - 128;
    const double cr = sample(2, x / 2, y / 2) - 128;
    frame.unmap();
    const auto clamp = [](double v) { return qBound(0, qRound(v), 255); };
    return QColor(clamp(luma + 1.793 * cr), clamp(luma - 0.213 * cb - 0.533 * cr),
                  clamp(luma + 2.112 * cb));
}

} // namespace

class TestGuiVideo : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    std::unique_ptr<SettingsManager> m_settings;
    std::unique_ptr<VideoPlayer> m_player;

    QString sample(const QString &name, const QByteArray &base64)
    {
        const QString path = m_dir.filePath(name);
        QFile file(path);
        if (file.open(QIODevice::WriteOnly)) {
            file.write(QByteArray::fromBase64(base64));
        }
        return path;
    }

    QString corruptFile()
    {
        const QString path = m_dir.filePath(QStringLiteral("corrupt.mp4"));
        QFile file(path);
        if (file.open(QIODevice::WriteOnly)) {
            file.write(QByteArray(20000, '\x5a'));
        }
        return path;
    }

    // Přehrávač i položka se při každém souboru vyrábějí znovu — ptát se vždy znovu.
    QMediaPlayer *media() const { return m_player->findChildren<QMediaPlayer *>().last(); }
    QGraphicsVideoItem *item() const
    {
        for (QGraphicsItem *i : m_player->findChild<QGraphicsView *>()->scene()->items()) {
            if (auto *video = qgraphicsitem_cast<QGraphicsVideoItem *>(i)) {
                return video;
            }
        }
        return nullptr;
    }
    bool hasFrame() const { return item()->videoSink()->videoFrame().isValid(); }

private slots:
    void initTestCase()
    {
        setupTestConfig();
        if (!hasFfmpegBackend()) {
            QSKIP("Backend FFmpeg není k dispozici.");
        }
    }

    void init()
    {
        removeTestConfig();
        m_settings = std::make_unique<SettingsManager>();
        m_player = std::make_unique<VideoPlayer>(m_settings.get());
        m_player->findChild<QAudioOutput *>()->setMuted(true);
        m_player->resize(640, 420);
        m_player->show();
    }

    void cleanup()
    {
        m_player.reset();
        m_settings.reset();
    }

    void cleanupTestCase() { removeTestConfig(); }

    void playsAndLoopsMatroska()
    {
        QSignalSpy stopped(m_player.get(), &VideoPlayer::stopped);
        QSignalSpy errors(m_player.get(), &VideoPlayer::playbackError);
        m_player->playFile(sample(QStringLiteral("a.mkv"), kH264Mkv));

        QTRY_VERIFY_WITH_TIMEOUT(hasFrame(), 10000);
        const QImage image = item()->videoSink()->videoFrame().toImage();
        const QColor center = image.pixelColor(image.rect().center());
        QVERIFY2(center.red() > 180 && center.green() < 60 && center.blue() < 60,
                 qPrintable(center.name()));

        QTRY_VERIFY_WITH_TIMEOUT(media()->position() > 600, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(media()->position() < 400, 5000);
        QCOMPARE(media()->playbackState(), QMediaPlayer::PlayingState);
        QCOMPARE(stopped.count(), 0);
        QCOMPARE(errors.count(), 0);
    }

    // Video na výšku (otočení v metadatech) musí být vidět celé.
    void rotatedVideoFitsView()
    {
        m_player->playFile(sample(QStringLiteral("rot.mov"), kRotatedMov));
        QTRY_VERIFY_WITH_TIMEOUT(hasFrame(), 10000);
        QTest::qWait(100);

        // Skutečně vykreslená šířka: při oříznutí nahoře a dole by byl obraz širší.
        auto *view = m_player->findChild<QGraphicsView *>();
        const QImage grabbed = view->grab().toImage();
        int redPixels = 0;
        for (int x = 0; x < grabbed.width(); ++x) {
            redPixels += grabbed.pixelColor(x, grabbed.height() / 2).red() > 150 ? 1 : 0;
        }
        const double expected = grabbed.height() * 36.0 / 64.0;
        QVERIFY2(qAbs(redPixels - expected) < expected * 0.05,
                 qPrintable(QStringLiteral("%1, má být %2").arg(redPixels).arg(expected)));

        m_player->rotateRight();
        const QRect turned = view->mapFromScene(item()->sceneBoundingRect()).boundingRect();
        QVERIFY(turned.width() > turned.height());
        QVERIFY(turned.width() <= view->width() && turned.height() <= view->height());
    }

    // Nekonečná smyčka v Qt u tohoto souboru hlásí chybu, náhradní režim ho
    // musí přehrát i opakovat bez hlášení stopped().
    void fileThatCannotSeekToStartLoops()
    {
        QSignalSpy stopped(m_player.get(), &VideoPlayer::stopped);
        QSignalSpy errors(m_player.get(), &VideoPlayer::playbackError);
        QSignalSpy retries(m_player.get(), &VideoPlayer::playbackRetryStarted);
        m_player->playFile(sample(QStringLiteral("late.flv"), kLateVideoFlv));

        for (int round = 0; round < 2; ++round) {
            QTRY_VERIFY_WITH_TIMEOUT(hasFrame() && media()->position() > 600, 10000);
            QTRY_VERIFY_WITH_TIMEOUT(media()->position() < 400, 5000);
        }
        QTRY_VERIFY_WITH_TIMEOUT(hasFrame(), 5000);
        QCOMPARE(retries.count(), 1);
        QCOMPARE(stopped.count(), 0);
        QCOMPARE(errors.count(), 0);
    }

    // Vzorky z tests/video-samples: vlevo fialová, vpravo zelená. Vydaný balíček
    // má vlastní avcodec s dekodérem AV1; release.yml ho zkouší s PV_REQUIRE_AV1,
    // jinde se AV1 bez dekodéru přeskočí.
    void samplesShowCorrectPicture_data()
    {
        QTest::addColumn<QString>("path");
        const QDir dir(QFINDTESTDATA("video-samples"));
        const QStringList names = dir.entryList(QDir::Files);
        QVERIFY(!names.isEmpty());
        for (const QString &name : names) {
            QTest::newRow(qPrintable(name)) << dir.filePath(name);
        }
    }

    void samplesShowCorrectPicture()
    {
        QFETCH(QString, path);
        QSignalSpy errors(m_player.get(), &VideoPlayer::playbackError);
        m_player->playFile(path);
        const bool optional = QFileInfo(path).fileName().startsWith(QStringLiteral("av1"))
                              && !qEnvironmentVariableIsSet("PV_REQUIRE_AV1");
        const bool shown = QTest::qWaitFor([this] { return hasFrame(); }, optional ? 3000 : 10000);
        if (!shown && optional) {
            QSKIP("Použitý FFmpeg neumí AV1 dekódovat.");
        }
        QVERIFY2(shown, errors.isEmpty() ? "bez obrazu" : qPrintable(errors.first().first().toString()));

        const QVideoFrame frame = item()->videoSink()->videoFrame();
        QCOMPARE(frame.size(), QSize(320, 180));
        const auto isNear = [](const QColor &c, const QColor &expected) {
            return qAbs(c.red() - expected.red()) < 45 && qAbs(c.green() - expected.green()) < 45
                   && qAbs(c.blue() - expected.blue()) < 45;
        };
        const QColor left = colorAt(frame, 80, 90);
        const QColor right = colorAt(frame, 240, 90);
        QVERIFY2(isNear(left, QColor(200, 30, 150)), qPrintable(left.name()));
        QVERIFY2(isNear(right, QColor(30, 150, 50)), qPrintable(right.name()));
        QTRY_VERIFY_WITH_TIMEOUT(media()->position() > 300, 5000);
        QCOMPARE(errors.count(), 0);
    }

    // Bez dekodéru (AV1 bez podpory v hardwaru) hraje FFmpeg zvuk k černé ploše
    // a žádnou chybu neohlásí — musí ji ohlásit přehrávač. Hardware vypíná main().
    void missingVideoDecoderIsReported()
    {
        for (QTimer *timer : m_player->findChildren<QTimer *>(Qt::FindDirectChildrenOnly)) {
            if (timer->interval() == 15000) {
                timer->setInterval(700);
            }
        }
        QSignalSpy errors(m_player.get(), &VideoPlayer::playbackError);
        m_player->playFile(sample(QStringLiteral("av1.webm"), kAv1Webm));
        QTest::qWait(300);
        if (hasFrame()) {
            QSKIP("Tento FFmpeg umí AV1 dekódovat softwarově.");
        }
        QTRY_COMPARE_WITH_TIMEOUT(errors.count(), 1, 10000);
        QVERIFY2(errors.first().first().toString().contains(QStringLiteral("kodek")),
                 qPrintable(errors.first().first().toString()));
        QCOMPARE(media()->playbackState(), QMediaPlayer::StoppedState);
    }

    void corruptFileReportsOneError()
    {
        QSignalSpy errors(m_player.get(), &VideoPlayer::playbackError);
        QSignalSpy stopped(m_player.get(), &VideoPlayer::stopped);
        m_player->playFile(corruptFile());
        QTRY_COMPARE_WITH_TIMEOUT(errors.count(), 1, 20000);
        QTest::qWait(600);
        QCOMPARE(errors.count(), 1);
        QCOMPARE(stopped.count(), 1);
        QVERIFY(errors.first().first().toString().contains(QStringLiteral("corrupt.mp4")));
        QVERIFY(errors.first().first().toString().contains(QStringLiteral("poškozený")));
    }

    void stopQuietlyEmitsNothing()
    {
        QSignalSpy stopped(m_player.get(), &VideoPlayer::stopped);
        QSignalSpy errors(m_player.get(), &VideoPlayer::playbackError);
        const QString path = sample(QStringLiteral("a.mkv"), kH264Mkv);

        m_player->playFile(path);   // zastavení během načítání
        m_player->stopQuietly();
        m_player->playFile(path);
        QTRY_VERIFY_WITH_TIMEOUT(hasFrame(), 10000);
        m_player->stopQuietly();
        QTest::qWait(500);

        QCOMPARE(stopped.count(), 0);
        QCOMPARE(errors.count(), 0);
        QCOMPARE(media()->playbackState(), QMediaPlayer::StoppedState);
        QVERIFY(media()->source().isEmpty());
    }

    // Zastavení mezi chybou a odloženým opakováním nesmí video znovu oživit.
    void stopDuringRetryStaysStopped()
    {
        QSignalSpy retries(m_player.get(), &VideoPlayer::playbackRetryStarted);
        QSignalSpy stopped(m_player.get(), &VideoPlayer::stopped);
        m_player->playFile(sample(QStringLiteral("late.flv"), kLateVideoFlv));
        QTRY_COMPARE_WITH_TIMEOUT(retries.count(), 1, 10000);
        QCOMPARE(stopped.count(), 0);
        m_player->stopQuietly();
        QTest::qWait(700);
        QVERIFY(media()->source().isEmpty());
        QCOMPARE(media()->playbackState(), QMediaPlayer::StoppedState);
    }

    void thumbnailOfSingleKeyframeVideoDoesNotWaitForTheTimeout()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("one.ts");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QByteArray::fromBase64(kSingleKeyframeTs));
        file.close();
        VideoThumbnailWorker worker(false, {});
        QSignalSpy ready(&worker, &VideoThumbnailWorker::thumbnailReady);
        QSignalSpy handled(&worker, &VideoThumbnailWorker::videoHandled);
        worker.retarget({path}, 1, 1);
        QTRY_COMPARE_WITH_TIMEOUT(handled.count(), 1, 10000);   // limit načtení je 15 s
        QCOMPARE(ready.count(), 1);
        QVERIFY(ready.first().at(2).value<QImage>().pixelColor(5, 5).red() > 150);
    }

    void rapidSwitchingEndsWithLastFile()
    {
        const QStringList files{sample(QStringLiteral("a.mkv"), kH264Mkv), corruptFile(),
                                sample(QStringLiteral("rot.mov"), kRotatedMov),
                                sample(QStringLiteral("late.flv"), kLateVideoFlv)};
        const QString last = sample(QStringLiteral("last.mkv"), kH264Mkv);
        for (int i = 0; i < 40; ++i) {
            m_player->playFile(files.at(i % files.size()));
            QTest::qWait((i * 7) % 40);
        }
        QSignalSpy errors(m_player.get(), &VideoPlayer::playbackError);
        QSignalSpy stopped(m_player.get(), &VideoPlayer::stopped);
        m_player->playFile(last);
        QTRY_VERIFY_WITH_TIMEOUT(hasFrame(), 10000);
        QTest::qWait(500);

        QCOMPARE(m_player->currentPath(), last);
        QCOMPARE(m_player->findChildren<QMediaPlayer *>().size(), 1);
        QCOMPARE(media()->source(), QUrl::fromLocalFile(last));
        QCOMPARE(media()->playbackState(), QMediaPlayer::PlayingState);
        QCOMPARE(errors.count(), 0);
        QCOMPARE(stopped.count(), 0);
    }
};

int main(int argc, char *argv[])
{
    // S povoleným hardwarem vybírá Qt dekodéry jinak; release.yml zkouší obojí.
    if (!qEnvironmentVariableIsSet("PV_TEST_HW_DECODING")) {
        qputenv("QT_FFMPEG_DECODING_HW_DEVICE_TYPES", ",");
    }
    return runGuiTests<TestGuiVideo>(argc, argv);
}
#include "gui_video.moc"
