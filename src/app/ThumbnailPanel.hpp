#pragma once

#include "core/FileStampIndex.hpp"
#include "workers/ThumbnailWorker.hpp"
#include <QElapsedTimer>
#include <QHash>
#include <QListWidget>
#include <QPointer>
#include <QSet>
#include <QSharedPointer>
#include <QStringList>
#include <QThreadPool>

class QImage;
class QListWidgetItem;
class QShowEvent;
class QTimer;

namespace pictureviewer {

class ThumbnailClaims;

class ThumbnailPanel : public QListWidget
{
    Q_OBJECT

public:
    // Vertical   – sloupec v levém docku (klasické rozložení)
    // Horizontal – filmový pás ve spodním docku
    // Grid       – mřížka přes celé okno (režim Galerie)
    enum class DisplayMode { Vertical, Horizontal, Grid };

    explicit ThumbnailPanel(QWidget *parent = nullptr);
    ~ThumbnailPanel() override;

    void setDisplayMode(DisplayMode mode);
    DisplayMode displayMode() const { return m_displayMode; }

    // Konfigurace diskové cache miniatur; projeví se při dalším loadImages().
    void setDiskCache(bool enabled, const QString &cacheDir);
    // Otisky souborů z výpisu složky (předají se generátorům miniatur, aby
    // klíč cache nepotřeboval stat() přes síť).
    void setFileStamps(QSharedPointer<FileStampIndex> stamps) { m_stamps = std::move(stamps); }

    // Nahradí seznam položek. Miniatury se NEgenerují hned pro všechny —
    // panel si sám hlídá, které položky jsou vidět (plus okolí ve směru
    // posouvání), a generuje je jen pro ně (viz updateWantedThumbnails()).
    // Na pomalém/síťovém úložišti by jinak čtení miniatur celé složky trvalo
    // desítky minut a brzdilo i právě prohlížený obrázek.
    void loadImages(const QStringList &paths);
    // Přidá položky na konec (postupné načítání složky). Nemění generaci ani
    // nezahazuje rozdělanou práci — nové položky se jen zařadí mezi ostatní.
    void appendImages(const QStringList &paths);
    void setCurrentIndex(int index);
    void removeImage(int index);
    void updateImagePath(const QString &oldPath, const QString &newPath);
    QIcon iconAt(int index) const;   // náhled pro placeholder při async načítání

    // Indexy aktuálně vybraných položek (Ctrl/Shift+klik), setříděné vzestupně.
    QList<int> selectedIndices() const;
    // Totéž jako cesty — přenos výběru do znovu sestaveného seznamu.
    QStringList selectedPaths() const;
    void setSelectedPaths(const QStringList &paths);

    // Generace aktuálně zobrazeného seznamu (bump při každém loadImages()).
    // VideoThumbnailWorker si ji předá při enqueue() a posílá zpátky s každým
    // thumbnailReady — jinak by zastaralá/pozdě doručená miniatura z PŘEDCHOZÍHO
    // seznamu (např. po rychlém přepnutí filtru obrázky/videa/PDF) mohla sáhnout
    // na už smazanou QListWidgetItem a spadnout (SIGSEGV).
    int generation() const { return m_generation; }

    // Aktualizuje miniaturu videa (voláno z VideoThumbnailWorker přes MainWindow).
    // První stránka převedeného kancelářského dokumentu.
    void setDocumentThumbnail(const QString &path, const QImage &image);
    // Soubor se stáhl z cloudu — udělat miniaturu znovu.
    void refreshThumbnail(const QString &path);
    void setVideoThumbnail(int generation, const QString &path, const QImage &image);

    // Cancel the running worker and disconnect all its signals.
    // Must be called before QThreadPool::waitForDone() so the worker cannot
    // emit into a widget that is about to be destroyed.
    void shutdown();
    // Počká (nejvýš ms) na dokončení workerů ve vlastních fondech panelu. Fondy
    // nejsou globální, takže na ně waitForDone() globálního fondu nestačí; bez
    // tohohle by destruktor panelu čekal bez limitu na worker zaseknutý v
    // čtení ze sítě. Vrací false při vypršení limitu.
    bool waitForWorkers(int ms);
    // Zastaví generování miniatur a počká, až pustí čtené soubory (před
    // smazáním složky). Obnoví ho nové loadImages().
    bool releaseFiles(int ms)
    {
        cancelActiveWorkers();
        return waitForWorkers(ms);
    }

    // Prohlížeč právě načítá obrázek (true) / nic nenačítá (false). Dokud
    // načítá, zahřívání cache na pozadí stojí — na pomalém úložišti by
    // soupeřilo o stejné spojení a prohlížený obrázek by se načítal
    // násobně déle.
    void setViewerBusy(bool busy);
    // Dokud se čte výpis složky, zahřívání cache stojí — výpis i čtení souborů
    // jdou přes stejné síťové spojení a vzájemně by se zpomalovaly. Miniatury
    // viditelných položek se generují dál.
    void setScanRunning(bool running);

    // Jen pro testy: zkrátí dobu klidu před zahájením zahřívání cache
    // (obrázky / videa) a škrcení mezi miniaturami (výchozí hodnoty jsou
    // voleny pro pomalé síťové úložiště, ne pro rychlé testy). videoIdleMs < 0
    // = stejné jako idleMs.
    void setWarmupTimingForTesting(int idleMs, int throttleMs, int videoIdleMs = -1);

    // Průběh ukládání miniatur do cache na pozadí (zahřívání). Zobrazuje se,
    // dokud zahřívání běží nebo je pozastavené; obrázky a videa mají každé
    // vlastní počet.
    struct WarmupProgress {
        bool visible = false;
        bool paused = false;
        bool imagesActive = false;
        int imagesDone = 0;
        int imagesTotal = 0;
        bool videosActive = false;
        int videosDone = 0;
        int videosTotal = 0;
        bool operator==(const WarmupProgress &) const = default;
    };
    // Video vyřízené generátorem videí (i neúspěšně) — počítá se do průběhu.
    void noteVideoHandled(int generation, const QString &path);
    // Jen pro testy: prodleva před zobrazením ukazatele a interval obnovy.
    void setProgressTimingForTesting(int showDelayMs, int intervalMs);
    // Jen pro testy / diagnostiku: stav řízení zahřívání jedním řetězcem.
    QString warmupStateForTesting() const;

    // Aktuální velikost miniatury v pixelech (= šířka docku − 24).
    // V Horizontal/Grid režimu vrací výchozí hodnotu.
    int thumbSize() const { return m_thumbSize; }

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    QSize sizeHint() const override;

signals:
    void warmupProgressChanged(const ThumbnailPanel::WarmupProgress &progress);
    void imageSelected(int index);
    // Videa, jejichž miniatury se mají generovat, seřazená podle priority
    // (VideoThumbnailWorker::retarget() jimi nahradí svou frontu): prvních
    // foregroundCount je viditelných (hned), zbytek je zahřívání cache při
    // plném klidu (pomalu, přerušitelně). Prázdný seznam = nic není potřeba.
    void videoThumbnailsWanted(int generation, const QStringList &paths, int foregroundCount);

private slots:
    void onItemClicked(QListWidgetItem *item);
    void onThumbnailReady(int generation, const QString &path, const QImage &image);
    void onForegroundWorkerFinished(int generation, quint64 workerId, const QString &path, bool large);
    void onLargeImagePostponed(int generation, const QString &path);
    void onWarmWorkerFinished(int generation, const QSharedPointer<WorkerControl> &control);

private:
    // Naplánuje (s krátkým zpožděním, nejvýše jednou za interval) přepočet
    // toho, pro které položky je třeba miniatura — po posunu, změně velikosti,
    // zobrazení panelu nebo načtení nového seznamu. Zároveň je to "uživatel
    // něco dělá" — zahřívání cache na pozadí se pozastaví.
    void scheduleThumbnailUpdate();
    // Vytvoří položky seznamu pro dané cesty (sdílí loadImages a appendImages).
    void addImageItems(const QStringList &paths);
    // Zjistí viditelné položky + okolí, přeuspořádá frontu čekajících miniatur
    // (nejdřív viditelné, od středu) a oznámí seznam potřebných videí.
    void updateWantedThumbnails();
    // Spustí další workery, dokud jich neběží kThumbnailThreads (a jeden velký).
    void dispatchThumbnails();
    void startThumbnailWorker(const QString &path, bool large);
    bool foregroundBusy() const
    {
        return m_activeCount != 0 || m_largeActive || !m_pendingThumbs.isEmpty() || !m_largePending.isEmpty();
    }
    bool diskCacheUsable() const { return m_diskCacheEnabled && !m_diskCacheDir.isEmpty(); }
    // Vrátí položce zástupnou ikonu; miniatura se při návratu načte z diskové cache.
    void releaseThumbnail(QListWidgetItem *item);
    void setThumbnail(const QString &path, const QImage &image, bool releasable);
    // Ikona, než se miniatura vygeneruje (obrázky a PDF žádnou nemají).
    QIcon placeholderIcon(const QString &suffix);
    // Zruší a odpojí všechny běžící workery (nový seznam / ukončení).
    void cancelActiveWorkers();
    void applyThumbSize(int size);

    // ── Zahřívání cache na pozadí ────────────────────────────────────────
    // Po chvíli klidu a když popředí nemá práci se pomalu projdou VŠECHNY
    // miniatury složky (od středu ven) a uloží do diskové cache — příště se
    // čtou rychle z ní. Nic z toho nezasahuje do panelu (žádné ikony v
    // paměti) a jakákoli aktivita uživatele to pozastaví.
    void noteActivity();
    void maybeStartWarmup();
    void maybeStartVideoWarmup();
    void emitWantedVideos();
    void updateWarmupProgress();
    void countItem(const QString &path, int delta);
    QIcon documentIcon(const QString &suffix);

    static constexpr int kWarmupIdleMs = 5000;        // klid před zahřátím obrázků
    static constexpr int kVideoWarmupIdleMs = 30000;  // "plný klid" před zahřátím videí
    static constexpr int kWarmupThrottleMs = 150;     // pauza po vygenerované miniatuře
    int m_warmupIdleMs = kWarmupIdleMs;
    int m_videoWarmupIdleMs = kVideoWarmupIdleMs;
    int m_warmupThrottleMs = kWarmupThrottleMs;
    QTimer *m_videoIdleTimer = nullptr;
    bool m_videoIdleReady = false;
    bool m_videoTailPrepared = false;
    bool m_viewerBusy = false;
    bool m_scanRunning = false;
    // Průběh zahřívání (viz WarmupProgress).
    QTimer *m_progressTimer = nullptr;
    int m_progressShowDelayMs = 1000;   // krátké zahřívání (vše už v cache) se neukazuje
    int m_progressIntervalMs = 500;
    QElapsedTimer m_progressActiveFor;
    bool m_progressWasActive = false;
    WarmupProgress m_lastProgress;
    int m_imageItemCount = 0;
    int m_videoItemCount = 0;
    int m_warmSkipped = 0;              // obrázky, které worker nedostal (už je měl popředí)
    QSet<QString> m_videosHandled;
    QThreadPool m_warmPool;                         // 1 vlákno, nízká priorita
    // Řízení workeru na pozadí (zrušení / pozastavení / průběh). Sdílený
    // vlastník s workerem — žádný raw ukazatel na objekt, který by mohl být
    // už smazaný. Prázdné = zahřívání neběží.
    QSharedPointer<WorkerControl> m_warmControl;
    QTimer *m_idleTimer = nullptr;
    bool m_idleReady = false;      // uplynula doba klidu
    bool m_warmPrepared = false;   // pro aktuální seznam už byly seznamy sestaveny a worker spuštěn
    bool m_videoWarmupActive = false;   // videa z ocasu se právě mají generovat
    QStringList m_visibleVideos;   // videa bez miniatury z posledního přepočtu (viditelná + okolí)
    QStringList m_warmVideoTail;   // ostatní videa složky, až za nimi
    int m_centerRow = 0;

    static constexpr int kThumbnailThreads = 3;
    QThreadPool m_thumbPool;
    // Počet právě běžících popředních workerů a sdílené řízení jejich generace.
    // (Dřív QSet raw ukazatelů + disconnect/deleteLater — viz komentář u
    // WorkerControl; opakované pády kvůli ukazateli na smazaný worker.)
    int m_activeCount = 0;
    // Velké obrázky (viz ThumbnailWorker::setPostponeLarge) jdou po jednom
    // vlastním fondem. Druhé vlákno je jen pro nový seznam, když předchozí
    // vlákno ještě visí ve čtení.
    QThreadPool m_largePool;
    QStringList m_largePending;    // zabrané (claims), nejdůležitější první
    bool m_largeActive = false;
    QSharedPointer<WorkerControl> m_foregroundControl = QSharedPointer<WorkerControl>::create();
    quint64 m_nextWorkerId = 0;   // jen pro log
    // Cesty, pro které se už miniatura spustila / vygenerovala v této generaci
    // (včetně neúspěšných — jinak by se vadný soubor zkoušel dokola). Sdílené
    // s workerem na pozadí, ať nedělá znovu, co popředí už udělalo.
    QSharedPointer<ThumbnailClaims> m_claims;
    QStringList m_pendingThumbs;   // fronta čekajících, nejdůležitější první
    QStringList m_lastWantedVideos;
    QTimer *m_updateTimer = nullptr;
    int m_generation;
    QHash<QString, QIcon> m_documentIcons;   // podle přípony
    QIcon m_playIcon;   // placeholder videa; QStyle::standardIcon je drahé, vyrábí se jednou
    bool m_shuttingDown = false;
    DisplayMode m_displayMode = DisplayMode::Vertical;
    int m_thumbSize = 96;
    bool m_diskCacheEnabled = true;
    QString m_diskCacheDir;
    QSharedPointer<FileStampIndex> m_stamps;
    int m_doneCount = 0;                 // miniatury dokončené v popředí od posledního loadImages
    QElapsedTimer m_statsTimer;
    // Položka podle cesty. Klíč je vždy aktuální cesta položky (UserRole) a
    // záznam se odebírá spolu s položkou, takže asynchronně doručená miniatura
    // nemůže sáhnout na smazanou. Ne QPersistentModelIndex: jeden na položku
    // stál při smazání řádku desítky ms (50 000 položek).
    QHash<QString, QListWidgetItem *> m_pathToItem;
    // nullptr = neexistuje / už smazaná.
    QListWidgetItem *itemForPath(const QString &path) const;
};

} // namespace pictureviewer
