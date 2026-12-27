#pragma once

#include "core/FileStampIndex.hpp"
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QVideoFrame>

class QMediaPlayer;
class QVideoSink;
class QTimer;
class QImage;

namespace pictureviewer {

class VideoThumbnailWorker : public QObject
{
    Q_OBJECT

public:
    static constexpr int ThumbnailSize = 192;
    static constexpr int kTailPauseMs = 8000;

    explicit VideoThumbnailWorker(bool diskCacheEnabled, QString diskCacheDir,
                                  QObject *parent = nullptr);
    ~VideoThumbnailWorker() override;

    // Nahradí frontu čekajících videí těmito (v pořadí priority) — panel náhledů
    // sem posílá viditelná videa a jejich okolí a při posunu seznam mění.
    // Prvních foregroundCount cest je "popředí" (viditelná videa): zpracují se
    // hned. Zbytek je "ocas" (zahřívání cache při plném klidu): po každé
    // skutečně generované miniatuře se počká kTailPauseMs a rozdělané video
    // z ocasu se ZRUŠÍ, jakmile ho nový seznam už nechce (uživatel se začal
    // něčím zabývat) — jedno video přes síť je desítky MB a 4–11 s čtení.
    // Ocas jen plní diskovou cache: hlásí videoHandled, thumbnailReady ne.
    // generation se vrátí beze změny v každém thumbnailReady — volající
    // (MainWindow) předá ThumbnailPanel::generation(), aby příjemce poznal a
    // zahodil doručení patřící k už nahrazenému (zastaralému) seznamu souborů.
    // Video, které se v rámci jedné generace nepovedlo, se znovu nezařadí —
    // jinak by se při každém posunu seznamu opakovaně otevíralo video, které
    // se nedá přehrát, a čekalo se na jeho timeout. Hotové se znovu vydá, jen
    // když je v popředí (panel mezitím jeho ikonu uvolnil).
    void retarget(const QStringList &paths, int generation, int foregroundCount);
    void cancel();

    // Pozastaví/obnoví zpracování fronty BEZ jejího zahození (na rozdíl od
    // cancel()). Slouží k vzájemnému vyloučení s VideoPlayerem: dva souběžně
    // pracující QMediaPlayery se na macOS/AVFoundation perou o teardown
    // AVPlayerItem a shazují aplikaci — viz komentář v suspend().
    void suspend();
    void resume();
    // Soubor se mezitím stáhl z cloudu — smí se zkusit znovu.
    void forget(const QString &path)
    {
        m_attempted.remove(path);
        m_succeeded.remove(path);
    }

    // Nastavení diskové cache se dá měnit za běhu (menu Nastavení → Cache
    // miniatur). Bez toho by generátor zůstal u hodnot z konstruktoru a psal
    // do staré složky i po jejím přenastavení nebo vypnutí cache.
    void setDiskCache(bool enabled, const QString &cacheDir);
    // Jen pro testy: zkrátí časový limit načtení videa (výchozí 15 s) — platí pro
    // workery vytvořené PO zavolání.
    static void setLoadTimeoutForTesting(int ms);
    // Otisky souborů z výpisu složky — klíč cache pak nepotřebuje stat().
    void setFileStamps(QSharedPointer<FileStampIndex> stamps) { m_stamps = std::move(stamps); }

signals:
    void thumbnailReady(int generation, const QString &path, const QImage &image);
    // Video je vyřízené (z cache, vygenerované, nebo neúspěšně) — pro ukazatel
    // průběhu; na rozdíl od thumbnailReady chodí i při neúspěchu.
    void videoHandled(int generation, const QString &path);

private slots:
    void processNext();
    void onMediaStatusChanged(int status);
    void onVideoFrameChanged(const QVideoFrame &frame);
    void onTimeout();
    void onSeekTimeout();
    void processNextIfIdle();

private:
    QString cacheFilePath(const QString &path) const;
    QImage loadFromCache(const QString &path) const;
    bool isCached(const QString &path) const;
    void noteCacheHit(const QString &cacheFile) const;
    void saveToCache(const QString &path, const QImage &image) const;
    bool cacheUsable() const { return m_diskCacheEnabled && !m_diskCacheDir.isEmpty(); }
    void finishCurrent(const QImage &image);
    // Přeruší rozpracované video BEZ vydání miniatury a zapomene, že se o ně
    // zkoušelo — zkusí se znovu, až bude zase klid.
    void abortCurrent();
    // Vytvoří nový QMediaPlayer/QVideoSink a připojí signály. Volá se z
    // konstruktoru a znovu z discardPlayer() — nikdy se nepokračuje se starým
    // přehrávačem po přerušení rozpracovaného videa.
    void setupPlayer();
    // Zahodí rozpracovaný přehrávač a vyrobí čistý nový (viz komentář uvnitř).
    void discardPlayer();
    void loadCurrent();

    enum class State { Idle, Loading, WaitingFrame };

    QMediaPlayer *m_player;
    QVideoSink   *m_sink;
    QTimer       *m_timeoutTimer;
    QTimer       *m_seekTimer;            // po skoku nepřišel snímek → vzít první
    bool          m_seekToSample = true;
    QStringList   m_queue;
    QSet<QString> m_foreground;   // prvních N z posledního retarget()
    bool          m_currentIsTail = false;
    bool          m_tailPauseActive = false;
    QTimer       *m_tailPauseTimer = nullptr;
    // V aktuální generaci: rozdělané a neúspěšné / úspěšně zpracované.
    QSet<QString> m_attempted;
    QSet<QString> m_succeeded;
    QString       m_currentPath;
    int           m_generation = 0;
    State         m_state      = State::Idle;
    bool          m_cancelled  = false;
    bool          m_suspended  = false;
    bool          m_diskCacheEnabled;
    QString       m_diskCacheDir;
    QSharedPointer<FileStampIndex> m_stamps;
};

} // namespace pictureviewer
