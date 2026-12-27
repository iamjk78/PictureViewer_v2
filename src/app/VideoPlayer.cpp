#include "app/VideoPlayer.hpp"
#include "core/DisplayName.hpp"

#include "app/SettingsManager.hpp"

#include "core/DiagLog.hpp"
#include <QAudioOutput>
#include <QFileInfo>
#include <QMediaFormat>
#include <QMediaMetaData>
#include <QGraphicsScene>
#include <QGraphicsVideoItem>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMediaPlayer>
#include <QPushButton>
#include <QResizeEvent>
#include <QSlider>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QVideoFrame>
#include <QVideoSink>

namespace pictureviewer {

VideoPlayer::VideoPlayer(SettingsManager *settings, QWidget *parent)
    : QWidget(parent)
    , m_settings(settings)
{
    setFocusPolicy(Qt::StrongFocus);

    // ── Zvukový výstup ───────────────────────────────────────────────────────
    // Přežívá recreatePlayer(), aby se nastavená hlasitost neztrácela.
    m_audioOutput = new QAudioOutput(this);
    m_audioOutput->setVolume(m_settings->videoVolume() / 100.0f);
    auto *audioOutput = m_audioOutput;   // pro lambdu posuvníku hlasitosti níže

    // ── Video plocha: QGraphicsView + QGraphicsVideoItem ─────────────────────
    // QGraphicsVideoItem umožňuje zoom a posun myší přes standardní transformace.
    m_scene = new QGraphicsScene(this);

    m_view = new QGraphicsView(m_scene, this);
    m_view->setFrameShape(QFrame::NoFrame);
    // Jinak po kliknutí do videa spolkne šipky na posun (skrytými) posuvníky.
    m_view->setFocusPolicy(Qt::NoFocus);
    m_view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_view->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_view->setRenderHint(QPainter::Antialiasing, false);
    m_view->setRenderHint(QPainter::SmoothPixmapTransform, true);
    // Pro video je překreslení celého viewportu každý snímek efektivnější
    // než počítání minimálních dirty regionů.
    m_view->setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
    m_view->setDragMode(QGraphicsView::NoDrag);
    m_view->setBackgroundBrush(Qt::black);
    m_view->setInteractive(true);

    // Přehrávač i video item — od teď se pro každý soubor vyrábí znovu.
    recreatePlayer();

    // Debounce resize — layout se usadí asynchronně.
    m_resizeTimer = new QTimer(this);
    m_resizeTimer->setSingleShot(true);
    m_resizeTimer->setInterval(0);
    connect(m_resizeTimer, &QTimer::timeout, this, [this] {
        applyZoom();
        positionOverlay();
    });

    // Timeout pro poškozené/zaseknuté soubory — 15 s od playFile() do načtení
    // a dalších 15 s do prvního snímku.
    m_loadTimeoutTimer = new QTimer(this);
    m_loadTimeoutTimer->setSingleShot(true);
    m_loadTimeoutTimer->setInterval(15000);
    connect(m_loadTimeoutTimer, &QTimer::timeout, this, [this] {
        const bool withoutPicture = m_player->hasVideo();
        if (withoutPicture && m_player->playbackState() == QMediaPlayer::PausedState) {
            return;
        }
        m_bufferOverlay->hide();
        // stopPlayback() → stopped() → MainWindow přepíše status bar;
        // chybu proto emitovat až PO něm, aby zůstala viditelná.
        stopPlayback();
        const QString name = shownName(QFileInfo(m_currentPath).fileName());
        emit playbackError(
            withoutPicture
                ? tr("Obraz videa %1 se nepodařilo zobrazit — tento počítač jeho kodek "
                     "nejspíš nepodporuje.").arg(name)
                : tr("Video se nepodařilo načíst (%1) — soubor může být poškozený.").arg(name));
    });

    // ── Overlay pro stav bufferu ──────────────────────────────────────────────
    // Zobrazuje se přes m_view při načítání/stallování ze sítě.
    m_bufferOverlay = new QLabel(this);
    m_bufferOverlay->setAlignment(Qt::AlignCenter);
    m_bufferOverlay->setStyleSheet(
        "background-color: rgba(0,0,0,160);"
        "color: #ffffff;"
        "font-size: 16px;"
        "border-radius: 8px;"
        "padding: 8px 20px;");
    m_bufferOverlay->hide();

    // ── Ovládací tlačítka ────────────────────────────────────────────────────
    auto *stopBtn     = new QPushButton(QStringLiteral("⏹"), this);
    auto *seekBackBtn = new QPushButton(QStringLiteral("⏮ -10s"), this);
    m_playPauseBtn    = new QPushButton(QStringLiteral("⏸"), this);
    auto *seekFwdBtn  = new QPushButton(QStringLiteral("+10s ⏭"), this);

    // Tlačítka ani posuvníky nesmějí brát fokus: klávesy (Mezerník, šipky, Esc)
    // obsluhuje přehrávač a po kliknutí na tlačítko by Mezerník "stiskl" právě
    // jemu.
    for (QWidget *w : {static_cast<QWidget *>(stopBtn), static_cast<QWidget *>(seekBackBtn),
                       static_cast<QWidget *>(m_playPauseBtn), static_cast<QWidget *>(seekFwdBtn)}) {
        w->setFocusPolicy(Qt::NoFocus);
    }

    stopBtn->setToolTip(tr("Zastavit (Esc)"));
    seekBackBtn->setToolTip(tr("−10 s (klávesa ← posouvá o 10 % délky)"));
    m_playPauseBtn->setToolTip(tr("Přehrát / Pauza (Mezerník)"));
    seekFwdBtn->setToolTip(tr("+10 s (klávesa → posouvá o 10 % délky)"));

    // Seek slider
    m_seekSlider = new QSlider(Qt::Horizontal, this);
    m_seekSlider->setRange(0, 0);
    m_seekSlider->setFocusPolicy(Qt::NoFocus);
    m_seekSlider->setSingleStep(1000);
    m_seekSlider->setPageStep(10000);

    // Časový popis
    m_timeLabel = new QLabel(QStringLiteral("0:00 / 0:00"), this);
    m_timeLabel->setMinimumWidth(110);
    m_timeLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    // Hlasitost
    auto *volumeLabel = new QLabel(QStringLiteral("🔊"), this);
    m_volumeSlider    = new QSlider(Qt::Horizontal, this);
    m_volumeSlider->setFocusPolicy(Qt::NoFocus);
    m_volumeSlider->setRange(0, 100);
    m_volumeSlider->setValue(static_cast<int>(audioOutput->volume() * 100));
    m_volumeSlider->setMaximumWidth(80);
    m_volumeSlider->setToolTip(tr("Hlasitost"));

    auto *controlBar = new QWidget(this);
    auto *controls   = new QHBoxLayout(controlBar);
    controls->setContentsMargins(8, 4, 8, 4);
    controls->setSpacing(6);
    controls->addWidget(stopBtn);
    controls->addWidget(seekBackBtn);
    controls->addWidget(m_playPauseBtn);
    controls->addWidget(seekFwdBtn);
    controls->addWidget(m_seekSlider, 1);
    controls->addWidget(m_timeLabel);
    controls->addWidget(volumeLabel);
    controls->addWidget(m_volumeSlider);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_view, 1);
    layout->addWidget(controlBar);

    // Seek slider
    connect(m_seekSlider, &QSlider::sliderPressed,  this, [this] { m_dragging = true;  });
    connect(m_seekSlider, &QSlider::sliderReleased, this, [this] {
        m_dragging = false;
        m_player->setPosition(m_seekSlider->value());
    });

    // Klik do drážky (a krokování klávesami nad posuvníkem) posune jen posuvník —
    // přehrávání se musí přetočit taky. Hodnotu posuvník nastaví až po signálu,
    // proto se pozice čte odloženě. Tažení (SliderMove) řeší sliderReleased výše.
    connect(m_seekSlider, &QSlider::actionTriggered, this, [this](int action) {
        if (action == QAbstractSlider::SliderMove || action == QAbstractSlider::SliderNoAction) {
            return;
        }
        QTimer::singleShot(0, this, [this] {
            if (!m_dragging && m_player != nullptr) {
                m_player->setPosition(m_seekSlider->value());
            }
        });
    });

    // Hlasitost — uložení do settings
    connect(m_volumeSlider, &QSlider::valueChanged, this, [this, audioOutput](int v) {
        audioOutput->setVolume(v / 100.0f);
        m_settings->setVideoVolume(v);
    });

    // Tlačítka
    connect(m_playPauseBtn, &QPushButton::clicked, this, &VideoPlayer::onPlayPauseClicked);
    connect(stopBtn,        &QPushButton::clicked, this, &VideoPlayer::onStopClicked);
    connect(seekBackBtn,    &QPushButton::clicked, this, [this] {
        m_player->setPosition(qMax(0LL, m_player->position() - 10000));
    });
    connect(seekFwdBtn,     &QPushButton::clicked, this, [this] {
        m_player->setPosition(qMin(m_player->duration(), m_player->position() + 10000));
    });
}

VideoPlayer::~VideoPlayer() = default;

void VideoPlayer::setSettingsManager(SettingsManager *settings)
{
    m_settings = settings;
    if (m_settings != nullptr) {
        // Převzít hlasitost nového profilu; setValue propíše i do audio výstupu
        // přes existující valueChanged connect.
        m_volumeSlider->setValue(m_settings->videoVolume());
    }
}

// ── recreatePlayer ────────────────────────────────────────────────────────────
// Každý přehrávaný soubor dostane ČERSTVÝ QMediaPlayer i QGraphicsVideoItem.
//
// Proč tak drasticky: macOS/AVFoundation backend recykluje jeden
// AVPlayerItemVideoOutput napříč změnami zdroje. Při rychlém střídání souborů
// se ho pokusí připojit k nové AVPlayerItem dřív, než se odpojil od staré, a
// -[AVPlayerItem addOutput:] vyhodí NSInvalidArgumentException, kterou Qt
// nechytá → celá aplikace spadne (EXC_CRASH v AVFVideoRendererControl::
// updateVideoFrame). Pouhé setSource(prázdné)/setVideoOutput(nullptr) nestačí,
// protože sahají pořád na TENTÝŽ video item, takže se pod ním recykluje i
// tentýž nativní output. Nový item = nový output = žádná kolize.
//
// Stejný recept už v projektu funguje ve VideoThumbnailWorker::discardPlayer().
void VideoPlayer::recreatePlayer()
{
    if (m_player != nullptr) {
        // disconnect MUSÍ být PŘED deleteLater — to jen odloží destrukci na
        // příští běh event loopy, takže by starý přehrávač mezitím stihl
        // emitovat do našich slotů už za nového videa.
        disconnect(m_player, nullptr, this, nullptr);
        m_player->stop();               // jinak by starý dohrával, než ho smaže event loop
#ifdef Q_OS_WIN
        // deleteLater() se nevyřídí ve vnořené smyčce událostí (tryWithRetry při
        // mazání / přesunu), takže by přehrávač do té doby držel soubor otevřený
        // (a zámek souboru brání rename / smazání). Jen Windows — na macOS se
        // setSource() na přehrávači před zničením záměrně nedělá (AVFoundation).
        m_player->setSource(QUrl());
#endif
        m_player->setVideoOutput(nullptr);
        m_player->deleteLater();
        m_player = nullptr;
    }
    if (m_videoItem != nullptr) {
        disconnect(m_videoItem, nullptr, this, nullptr);
        m_scene->removeItem(m_videoItem);   // vlastnictví přebíráme ze scény
        m_videoItem->deleteLater();
        m_videoItem = nullptr;
    }

    m_videoItem = new QGraphicsVideoItem();
    // Poměr stran drží applyZoom() velikostí položky — položka sama nepočítá
    // s otočením z metadat a video na výšku by ořízla.
    m_videoItem->setAspectRatioMode(Qt::IgnoreAspectRatio);
    m_scene->addItem(m_videoItem);

    m_player = new QMediaPlayer(this);
    m_player->setAudioOutput(m_audioOutput);
    m_player->setVideoOutput(m_videoItem);

    // Po získání nativní velikosti videa přizpůsobit pohled.
    connect(m_videoItem, &QGraphicsVideoItem::nativeSizeChanged,
            this, [this](const QSizeF &size) {
                if (size.isValid()) {
                    m_loadTimeoutTimer->stop();   // první snímek dorazil
                    applyZoom();
                }
            });

    // ── Signály přehrávače ───────────────────────────────────────────────────
    // Musí se napojit znovu při každém vytvoření — proto jsou tady, ne
    // v konstruktoru.
    connect(m_player, &QMediaPlayer::playbackStateChanged, this,
            [this](QMediaPlayer::PlaybackState s) {
                onPlaybackStateChanged(static_cast<int>(s));
            });
    connect(m_player, &QMediaPlayer::mediaStatusChanged, this,
            [this](QMediaPlayer::MediaStatus s) {
                onMediaStatusChanged(static_cast<int>(s));
            });
    connect(m_player, &QMediaPlayer::bufferProgressChanged, this,
            [this](float progress) {
                if (m_bufferOverlay->isVisible()) {
                    m_bufferOverlay->setText(
                        tr("Načítám…  %1 %").arg(qRound(progress * 100)));
                }
            });
    connect(m_player, &QMediaPlayer::positionChanged, this, &VideoPlayer::onPositionChanged);
    connect(m_player, &QMediaPlayer::durationChanged, this, &VideoPlayer::onDurationChanged);
    connect(m_player, &QMediaPlayer::errorOccurred, this,
            [this](QMediaPlayer::Error error, const QString &message) {
                diag::log(QStringLiteral("video %1: chyba %2: %3")
                              .arg(shownName(QFileInfo(m_currentPath).fileName()),
                                   QString::number(static_cast<int>(error)), message));
                // Nepodporovaný formát se opakováním nespraví.
                if (error != QMediaPlayer::FormatError && m_playAttempt < MaxPlayAttempts) {
                    m_playAttempt++;
                    m_manualLoop = true;
                    m_loadTimeoutTimer->stop();
                    m_bufferOverlay->hide();
                    // Hned, ne až při dalším pokusu: FFmpeg hlásí tutéž chybu
                    // mnohokrát za sebou a vyčerpal by všechny pokusy najednou.
                    // setSource() na starém přehrávači by ohlásil stopped() —
                    // hlavní okno by se vrátilo k obrázku a video hrálo skryté.
                    recreatePlayer();
                    emit playbackRetryStarted(m_playAttempt, MaxPlayAttempts);
                    QTimer::singleShot(RetryDelayMs, this, [this, generation = m_playGeneration] {
                        if (generation == m_playGeneration) {
                            retryPlayFile();
                        }
                    });
                } else {
                    m_playAttempt = 0;
                    m_loadTimeoutTimer->stop();
                    m_bufferOverlay->hide();
                    stopPlayback();
                    const QString name = QFileInfo(m_currentPath).fileName();
                    QString reason = message.isEmpty() ? tr("neznámá chyba") : message;
                    if (error == QMediaPlayer::FormatError) {
                        reason = tr("soubor je poškozený nebo má nepodporovaný formát.");
                    }
                    emit playbackError(tr("Video %1 se nepodařilo přehrát: %2")
                                           .arg(shownName(name), reason));
                }
            });

    // Metadata videa — backend je vydává postupně; posloucháme na obou místech.
    connect(m_player, &QMediaPlayer::metaDataChanged, this, &VideoPlayer::emitVideoMeta);
}

// ── Veřejné rozhraní ─────────────────────────────────────────────────────────

void VideoPlayer::playFile(const QString &path)
{
    ++m_playGeneration;
    m_playAttempt = 0;
    m_manualLoop  = false;
    m_currentPath  = path;
    m_rotationDeg  = 0;

    // Čerstvý přehrávač i video item pro KAŽDÝ soubor — viz recreatePlayer().
    // Bez toho aplikace při rychlém střídání videí padá uvnitř AVFoundation.
    recreatePlayer();

    m_videoItem->setRotation(0);
    resetZoom();
    m_player->setSource(QUrl::fromLocalFile(path));
    m_player->setLoops(QMediaPlayer::Infinite);
    m_player->play();
    m_playPauseBtn->setText(QStringLiteral("⏸"));
    m_loadTimeoutTimer->start();
    setFocus();
}

void VideoPlayer::stopPlayback()
{
    ++m_playGeneration;
    m_playAttempt = 0;
    m_loadTimeoutTimer->stop();
    // Přehrávač se zahodí celý — po zastavení nesmí zůstat živá AVFoundation
    // položka, ke které by displej-link ještě doručoval snímky (viz
    // recreatePlayer()). Nový, nečinný přehrávač je připravený na další soubor.
    recreatePlayer();
    emit stopped();
}

void VideoPlayer::stopQuietly()
{
    ++m_playGeneration;
    m_playAttempt = 0;
    m_loadTimeoutTimer->stop();
    m_stoppingQuietly = true;
    recreatePlayer();
    m_stoppingQuietly = false;
}

bool VideoPlayer::findVideoFile(const QString &imagePath, QString &outVideoPath)
{
    const QFileInfo imageFile(imagePath);
    const QString dir  = imageFile.absolutePath();
    const QString base = imageFile.completeBaseName();

    const QStringList exts = {
        QStringLiteral("mp4"), QStringLiteral("mkv"), QStringLiteral("avi"),
        QStringLiteral("mov"), QStringLiteral("ts"),  QStringLiteral("mpg"),
        QStringLiteral("webm"),QStringLiteral("wmv"), QStringLiteral("m4v")
    };
    for (const QString &ext : exts) {
        const QString candidate =
            dir + QStringLiteral("/") + base + QStringLiteral(".") + ext;
        if (QFileInfo::exists(candidate)) {
            outVideoPath = candidate;
            return true;
        }
    }
    return false;
}

// ── Klávesy ──────────────────────────────────────────────────────────────────

void VideoPlayer::keyPressEvent(QKeyEvent *event)
{
    const bool shift = event->modifiers() & Qt::ShiftModifier;

    switch (event->key()) {
    case Qt::Key_Space:
        onPlayPauseClicked();
        return;
    case Qt::Key_Escape:
        stopPlayback();
        return;
    case Qt::Key_Left:
        // Shift+← = přepnout na předchozí soubor, ne posun v čase — o to se
        // stará MainWindow::keyPressEvent(), ale jen když se k němu klávesa
        // vůbec dostane. Mimo fullscreen ji dřív zachytí zkratka akce
        // m_previousImageAction, takže sem nedorazí vůbec; ve fullscreenu je
        // ale toolbar s tou akcí skrytý a Qt zkratku skrytého widgetu
        // neaktivuje — klávesa dorazí až sem a nesmí se spotřebovat na seek.
        if (shift) {
            break;
        }
        m_player->setPosition(qMax(0LL, m_player->position() - m_player->duration() / 10));
        return;
    case Qt::Key_Right:
        if (shift) {   // viz komentář u Key_Left
            break;
        }
        m_player->setPosition(qMin(m_player->duration(), m_player->position() + m_player->duration() / 10));
        return;
    case Qt::Key_Up:
        m_player->setPosition(0);
        return;
    case Qt::Key_Down:
        stopPlayback();
        return;
    case Qt::Key_Plus:
    case Qt::Key_Equal: {
        const double step = m_firstZoomOp ? 0.05 : 0.10;
        m_firstZoomOp = false;
        zoomBy(step);
        return;
    }
    case Qt::Key_Minus: {
        const double step = m_firstZoomOp ? -0.05 : -0.10;
        m_firstZoomOp = false;
        zoomBy(step);
        return;
    }
    case Qt::Key_F:
        emit fullscreenToggleRequested();
        return;
    default:
        break;
    }
    QWidget::keyPressEvent(event);
}

// ── Resize ───────────────────────────────────────────────────────────────────

void VideoPlayer::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    // Layout se usadí asynchronně — applyZoom spustíme po dokončení.
    m_resizeTimer->start();
}

// ── Zoom ─────────────────────────────────────────────────────────────────────

void VideoPlayer::zoomBy(double delta)
{
    // Minimum 1.0 — video nikdy menší než okno. Maximum 8×.
    m_zoomMultiplier = qBound(1.0, m_zoomMultiplier + delta, 8.0);
    applyZoom();
}

void VideoPlayer::applyZoom()
{
    if (!m_videoItem->nativeSize().isValid())
        return;

    // Zoom je vždy ≥ 1.0 — video nikdy menší než okno.
    // fitInView přesně přizpůsobí video oknu, scale() ho pak zvětší.
    // Otáčí se kolem STŘEDU videa a scéna odpovídá otočenému obdélníku — kolem
    // počátku (0,0) by po 90° leželo video v záporných souřadnicích mimo scénu
    // (posunuté / oříznuté).
    // nativeSize je rozměr PŘED otočením z metadat (videa z telefonu na výšku).
    QSizeF shown = m_videoItem->nativeSize();
    const QVideoFrame frame = m_videoItem->videoSink()->videoFrame();
    const int metaRotation = static_cast<int>(frame.surfaceFormat().rotation())
                             + static_cast<int>(frame.rotation());
    if (metaRotation % 180 != 0) {
        shown.transpose();
    }
    m_videoItem->setSize(shown);
    m_videoItem->setPos(0, 0);
    m_videoItem->setTransformOriginPoint(shown.width() / 2, shown.height() / 2);
    m_scene->setSceneRect(m_videoItem->sceneBoundingRect());
    m_view->fitInView(m_videoItem, Qt::KeepAspectRatio);
    if (m_zoomMultiplier > 1.0)
        m_view->scale(m_zoomMultiplier, m_zoomMultiplier);

    // Povolení posunu myší (ScrollHandDrag) pouze při zvětšení nad 100 %.
    m_view->setDragMode(m_zoomMultiplier > 1.005
                            ? QGraphicsView::ScrollHandDrag
                            : QGraphicsView::NoDrag);
}

void VideoPlayer::resetZoom()
{
    m_zoomMultiplier = 1.0;
    m_firstZoomOp    = true;
    m_view->setDragMode(QGraphicsView::NoDrag);
}

void VideoPlayer::rotateLeft()
{
    m_rotationDeg = (m_rotationDeg - 90 + 360) % 360;
    m_videoItem->setRotation(m_rotationDeg);
    applyZoom();
}

void VideoPlayer::rotateRight()
{
    m_rotationDeg = (m_rotationDeg + 90) % 360;
    m_videoItem->setRotation(m_rotationDeg);
    applyZoom();
}

// ── Privátní sloty ───────────────────────────────────────────────────────────

void VideoPlayer::onPlayPauseClicked()
{
    if (m_player->playbackState() == QMediaPlayer::PlayingState)
        m_player->pause();
    else
        m_player->play();
}

void VideoPlayer::onStopClicked()
{
    stopPlayback();
}

void VideoPlayer::onPlaybackStateChanged(int state)
{
    const auto s = static_cast<QMediaPlayer::PlaybackState>(state);
    switch (s) {
    case QMediaPlayer::PlayingState:
        m_playPauseBtn->setText(QStringLiteral("⏸"));
        break;
    case QMediaPlayer::PausedState:
        m_playPauseBtn->setText(QStringLiteral("▶"));
        break;
    case QMediaPlayer::StoppedState:
        if (m_manualLoop && m_player->duration() > 0
            && m_player->position() >= m_player->duration()) {
            // Čerstvý přehrávač: play() na tom dohraném by se přetáčel na začátek,
            // a to je právě to, co u těchto souborů nejde.
            QTimer::singleShot(0, this, [this, generation = m_playGeneration] {
                if (generation == m_playGeneration) {
                    recreatePlayer();
                    retryPlayFile();
                }
            });
            break;
        }
        m_loadTimeoutTimer->stop();
        m_player->setSource(QUrl());
        if (!m_stoppingQuietly) {
            emit stopped();
        }
        break;
    }
}

void VideoPlayer::onPositionChanged(qint64 position)
{
    if (!m_dragging)
        m_seekSlider->setValue(static_cast<int>(position));
    m_timeLabel->setText(
        formatTime(position) + QStringLiteral(" / ") + formatTime(m_player->duration()));
}

void VideoPlayer::onDurationChanged(qint64 duration)
{
    m_seekSlider->setRange(0, static_cast<int>(duration));
}

void VideoPlayer::emitVideoMeta()
{
    if (m_currentPath.isEmpty())
        return;
    const QMediaMetaData md = m_player->metaData();
    VideoMeta vm;
    vm.path          = m_currentPath;
    vm.fileSizeBytes = QFileInfo(m_currentPath).size();
    vm.resolution    = md.value(QMediaMetaData::Resolution).toSize();
    vm.durationMs    = md.value(QMediaMetaData::Duration).toLongLong();
    // Tato pole závisí na backendu — na macOS/AVFoundation nejsou dostupná přes Qt.
    // FFmpeg u kodeků mimo výčet Qt (WMV2, FLV1…) hlásí „Unspecified“.
    const QVariant videoCodec = md.value(QMediaMetaData::VideoCodec);
    if (videoCodec.value<QMediaFormat::VideoCodec>() != QMediaFormat::VideoCodec::Unspecified) {
        vm.videoCodec = videoCodec.toString();
    }
    vm.videoBitRate  = md.value(QMediaMetaData::VideoBitRate).toInt();
    vm.frameRate     = md.value(QMediaMetaData::VideoFrameRate).toDouble();
    const QVariant audioCodec = md.value(QMediaMetaData::AudioCodec);
    if (audioCodec.value<QMediaFormat::AudioCodec>() != QMediaFormat::AudioCodec::Unspecified) {
        vm.audioCodec = audioCodec.toString();
    }
    emit videoMetadataReady(vm);
}

void VideoPlayer::onMediaStatusChanged(int status)
{
    const auto s = static_cast<QMediaPlayer::MediaStatus>(status);
    switch (s) {
    case QMediaPlayer::BufferingMedia:
    case QMediaPlayer::StalledMedia: {
        const int pct = qRound(m_player->bufferProgress() * 100);
        m_bufferOverlay->setText(tr("Načítám…  %1 %").arg(pct));
        m_bufferOverlay->adjustSize();
        positionOverlay();
        m_bufferOverlay->show();
        m_bufferOverlay->raise();
        break;
    }
    case QMediaPlayer::LoadedMedia:
    case QMediaPlayer::BufferedMedia:
        // Kodek, který neumí dekódovat (AV1 bez podpory v hardwaru), FFmpeg
        // neohlásí jako chybu: hraje zvuk a obraz zůstane černý. Čeká se proto
        // až na první snímek.
        if (m_player->hasVideo() && !m_videoItem->nativeSize().isValid()) {
            m_loadTimeoutTimer->start();
        } else {
            m_loadTimeoutTimer->stop();
        }
        m_bufferOverlay->hide();
        emitVideoMeta();
        break;
    default:
        m_bufferOverlay->hide();
        break;
    }
}

void VideoPlayer::positionOverlay()
{
    // Vycentrovat overlay přes oblast videa (m_view).
    const QPoint viewPos = m_view->mapTo(this, QPoint(0, 0));
    const int x = viewPos.x() + (m_view->width()  - m_bufferOverlay->width())  / 2;
    const int y = viewPos.y() + (m_view->height() - m_bufferOverlay->height()) / 2;
    m_bufferOverlay->move(x, y);
}

void VideoPlayer::retryPlayFile()
{
    if (m_currentPath.isEmpty()) {
        return;
    }
    m_videoItem->setRotation(m_rotationDeg);
    m_player->setSource(QUrl::fromLocalFile(m_currentPath));
    m_player->play();   // smyčku řeší m_manualLoop
    m_loadTimeoutTimer->start();
}

// ── Pomocné ──────────────────────────────────────────────────────────────────

QString VideoPlayer::formatTime(qint64 ms)
{
    if (ms < 0) ms = 0;
    const int totalSec = static_cast<int>(ms / 1000);
    const int hours    = totalSec / 3600;
    const int minutes  = (totalSec % 3600) / 60;
    const int seconds  = totalSec % 60;
    if (hours > 0)
        return QString::asprintf("%d:%02d:%02d", hours, minutes, seconds);
    return QString::asprintf("%d:%02d", minutes, seconds);
}

} // namespace pictureviewer
