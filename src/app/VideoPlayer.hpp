#pragma once

#include <QSize>
#include <QString>
#include <QWidget>

class QAudioOutput;
class QGraphicsScene;
class QGraphicsVideoItem;
class QGraphicsView;
class QKeyEvent;
class QLabel;
class QMediaPlayer;
class QPushButton;
class QResizeEvent;
class QSlider;
class QTimer;

namespace pictureviewer {

class SettingsManager;

struct VideoMeta {
    QString path;
    qint64  fileSizeBytes = 0;
    QSize   resolution;
    qint64  durationMs    = 0;
    // Pole níže závisí na backendu — na macOS (AVFoundation přes Qt) nejsou dostupná.
    QString videoCodec;
    int     videoBitRate  = 0;   // b/s
    double  frameRate     = 0.0; // fps
    QString audioCodec;
};

class VideoPlayer : public QWidget
{
    Q_OBJECT

public:
    explicit VideoPlayer(SettingsManager *settings, QWidget *parent = nullptr);
    ~VideoPlayer() override;

    // Při přepnutí profilu se SettingsManager znovu vytváří — bez aktualizace
    // ukazatele by zápis hlasitosti šel do uvolněné paměti (use-after-free).
    void setSettingsManager(SettingsManager *settings);

    // Spustí přehrávání souboru path (resetuje zoom na výchozí).
    void playFile(const QString &path);

    // Zastaví přehrávání a emituje stopped().
    void stopPlayback();

    // Zastaví přehrávání BEZ emitu stopped() — pro navigaci na jiný soubor.
    void stopQuietly();

    // Vrátí cestu aktuálně přehrávaného videa.
    QString currentPath() const { return m_currentPath; }

    // Vizuální rotace o 90° (nepíše do souboru).
    void rotateLeft();
    void rotateRight();

    // Hledá video se stejným názvem jako imagePath (jiná přípona, stejný adresář).
    static bool findVideoFile(const QString &imagePath, QString &outVideoPath);

signals:
    void stopped();
    void fullscreenToggleRequested();
    void videoMetadataReady(const pictureviewer::VideoMeta &meta);
    // Přehrávání selhalo (poškozený soubor, nepodporovaný kodek, timeout).
    void playbackError(const QString &message);
    // Zahájit pokus o opakované načtení videa (informace pro uživatele).
    void playbackRetryStarted(int attempt, int maxAttempts);

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void onPlayPauseClicked();
    void onStopClicked();
    void onPositionChanged(qint64 position);
    void onDurationChanged(qint64 duration);
    void onPlaybackStateChanged(int state);
    void onMediaStatusChanged(int status);
    void positionOverlay();
    void emitVideoMeta();
    void retryPlayFile();

    // Zoom: delta je absolutní přírůstek (kladný = zvětšit, záporný = zmenšit).
    void zoomBy(double delta);
    // Aplikuje m_zoomMultiplier na view (fit + škálování).
    void applyZoom();
    // Resets zoom to fit-to-window.
    void resetZoom();

    static QString formatTime(qint64 ms);

    // Zahodí stávající QMediaPlayer i QGraphicsVideoItem a vyrobí čerstvé.
    // Volá se z konstruktoru a před KAŽDÝM přehrávaným souborem — viz komentář
    // u implementace (jinak macOS/AVFoundation padá na addOutput:).
    void recreatePlayer();

    QString             m_currentPath;
    SettingsManager    *m_settings      = nullptr;
    QAudioOutput       *m_audioOutput   = nullptr;   // přežívá recreatePlayer()
    QMediaPlayer       *m_player        = nullptr;
    QGraphicsScene     *m_scene         = nullptr;
    QGraphicsView      *m_view          = nullptr;
    QGraphicsVideoItem *m_videoItem     = nullptr;
    QPushButton        *m_playPauseBtn  = nullptr;
    QSlider            *m_seekSlider    = nullptr;
    QSlider            *m_volumeSlider  = nullptr;
    QLabel             *m_timeLabel      = nullptr;
    QLabel             *m_bufferOverlay  = nullptr;   // překryv "Načítám… X %"
    QTimer             *m_resizeTimer    = nullptr;
    bool                m_dragging         = false;
    // Příznak pro stopQuietly() — potlačí emit stopped() v onPlaybackStateChanged.
    bool                m_stoppingQuietly  = false;

    // Zoom: 1.0 = přizpůsobeno oknu, >1 = zvětšeno, <1 = zmenšeno.
    double  m_zoomMultiplier = 1.0;
    // Po prvním stisku +/- je krok 5 %, každý další 10 %.
    bool    m_firstZoomOp    = true;
    // Vizuální rotace videa v násobcích 90°.
    int     m_rotationDeg    = 0;

    // Timeout pro případ zaseknutého/poškozeného souboru nebo chybějícího obrazu.
    QTimer *m_loadTimeoutTimer = nullptr;

    // Retry mechanismus pro případ selhání přehrávání
    int m_playAttempt = 0;
    // Opakovaný pokus nepoužívá QMediaPlayer::Infinite, ale po konci se spustí
    // znovu sám. FFmpeg se kvůli nekonečné smyčce přetáčí na začátek už během
    // hraní a u souborů, kde to nejde (FLV se zvukem začínajícím před obrazem),
    // hlásí chybu, i když jednorázově hrají v pořádku.
    bool m_manualLoop = false;
    // Zvyšuje se při každém playFile() / zastavení. Odložený opakovaný pokus si
    // ji zapamatuje a zahodí se, pokud mezitím uživatel video opustil — jinak by
    // retryPlayFile() po 250 ms oživil skryté přehrávání (se zvukem, na Windows
    // se zamčeným souborem) a nakonec hlásil chybu k videu, které už není vidět.
    int m_playGeneration = 0;
    static constexpr int MaxPlayAttempts = 3;
    static constexpr int RetryDelayMs = 250;
};

} // namespace pictureviewer
