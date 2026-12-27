#pragma once

#include <QCache>
#include <QHash>
#include <QImage>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QThreadPool>

#include <atomic>
#include <memory>

template <typename T>
class QFutureWatcher;

namespace pictureviewer {

// Asynchronní dekodér obrázků s RAM cache (LRU) a prefetchem.
//
// Cache je klíčovaná CESTOU — dotaz z UI vlákna tak nesahá na úložiště (stat()
// přes síť stojí desetiny sekundy). U záznamu je uložený otisk souboru
// (mtime + velikost) z okamžiku dekódování; při každém zásahu se na pozadí
// porovná s aktuálním stavem souboru a změněný soubor se zahodí a ohlásí
// signálem imageChangedOnDisk(). Cost je v kB dekódovaných dat; limit se řídí
// velikostí RAM (viz cacheLimitKb()).
//
// Použití: zavolat cachedImage() — při hitu zobrazit hned; při missu
// zavolat request() a výsledek přijde signálem imageReady().
class ImageLoader : public QObject
{
    Q_OBJECT

public:
    // Víc souběžných dekódování jen žere paměť (fotka 24 Mpx ≈ 92 MB, při
    // podržené šipce jedno na každé jádro). Ne méně než 3: čtení zaseknuté na
    // mrtvém síťovém disku drží své místo.
    static constexpr int kMaxConcurrentLoads = 4;

    // Limit cache pro danou velikost RAM: osmina, nejméně 512 MB (aktuální
    // fotka a sousedé v plném rozlišení), nejvýš 1,5 GB.
    static qsizetype cacheLimitKb(quint64 physicalMemoryBytes);

    explicit ImageLoader(QObject *parent = nullptr);
    ~ImageLoader();

    // Vrátí dekódovaný obrázek z cache, nebo null QImage při missu.
    // Zásah spustí na pozadí kontrolu, zda se soubor mezitím nezměnil.
    QImage cachedImage(const QString &path);

    // Asynchronně dekóduje soubor; po dokončení emituje imageReady().
    // No-op, pokud už dekódování stejné cesty běží.
    void request(const QString &path);

    // Tiché přednačtení do cache (bez imageReady pro UI — signál se emituje,
    // ale volající ho ignoruje díky kontrole aktuální cesty). Dokud běží jiné
    // dekódování (typicky právě zobrazovaný obrázek), přednačítání počká —
    // na pomalém úložišti by jinak soupeřilo o stejné spojení.
    // Cesty jsou od nejbližší; načítají se po jedné a obrázek, který by z cache
    // vytlačil zobrazovaný nebo bližšího souseda, se nenačte.
    void prefetch(const QStringList &paths);

    // Během čtení výpisu složky se nepřednačítá (soupeřilo by o stejné síťové
    // spojení); čekající přednačtení naváže po obnovení.
    void setPrefetchPaused(bool paused);

    // Uživatel přešel jinam: dosud nezahájená dekódování se přeskočí (znovu
    // vyžádaná cesta se samozřejmě dekóduje).
    void skipPending();

    // Soubor se přejmenoval, přesunul nebo přepsal — obrázek pod cestou neplatí.
    void invalidate(const QString &path);
    // Otisk, se kterým byl obrázek dekódován. Zná ho u obrázků v cache a u
    // naposledy vyžádaného, i když se do cache nevešel; jinak je prázdný.
    QString cachedStamp(const QString &path) const;

    // Zastaví doručování výsledků a ukončí čtení běžících dekódování.
    void shutdown();
    // Počká nejvýš ms; false = dekódování visí (typicky čtení ze sítě).
    bool waitForDone(int ms);

    // Otisk souboru: cesta + mtime + velikost (stat). Veřejné kvůli testům.
    static QString cacheKey(const QString &path);
    // Jen pro testy.
    void setCacheLimitForTesting(qsizetype kb) { m_cache.setMaxCost(kb); }

signals:
    void imageReady(const QString &path, const QImage &image);
    // true = právě běží (nebo přibylo) dekódování; false = žádné neběží.
    // Slouží k tomu, aby práce na pozadí (zahřívání cache miniatur) ustoupila,
    // dokud se prohlížený obrázek načítá — na pomalém úložišti by jinak
    // soupeřila o stejné spojení.
    void busyChanged(bool busy);
    // Soubor, který byl v cache, se na disku změnil; záznam je zahozen.
    void imageChangedOnDisk(const QString &path);

private:
    struct Entry {
        QImage image;
        QString stamp;   // cacheKey() v okamžiku dekódování
    };
    struct Decoded {
        QImage image;
        QString stamp;
        bool skipped = false;
        bool tooBig = false;   // přednačtení by se nevešlo vedle potřebnějších
    };
    struct Job {
        std::shared_ptr<std::atomic<bool>> skip;
        bool requested = false;   // čeká na něj UI (jinak přednačtení / opuštěné)
    };

    void startDecode(const QString &path, bool requested);
    void finishDecode(const QString &path, const Decoded &decoded);
    void store(const QString &path, const Decoded &decoded, bool requested);
    // Obrázky v cache, které path nesmí vytlačit: zobrazovaný a sousedé, kteří
    // jsou blíž. Od nejdůležitějšího.
    QStringList protectedFrom(const QString &path) const;
    // Kolik kB zbývá vedle chráněných obrázků.
    qsizetype budgetKb(const QStringList &protectedPaths) const;
    void validateAsync(const QString &path, const QString &stamp);
    void startPendingPrefetch();

    // Vlastní fond: ve společném by zobrazovaný obrázek čekal za vším ostatním.
    QThreadPool m_pool;
    QHash<QString, Job> m_inFlight;
    QCache<QString, Entry> m_cache;
    QSet<QString> m_validating;
    QString m_currentPath;           // co UI naposledy chtělo zobrazit
    QStringList m_neighbors;         // poslední prefetch(), od nejbližšího
    QStringList m_pendingPrefetch;   // z nich ještě nezačaté
    QString m_requestedPath;         // naposledy dekódovaný na vyžádání…
    QString m_requestedStamp;        // …a jeho otisk
    bool m_shuttingDown = false;
    bool m_prefetchPaused = false;
    QList<QFutureWatcher<Decoded>*> m_watchers;   // sledují běžící futures
    QList<QFutureWatcher<bool>*> m_validationWatchers;
};

} // namespace pictureviewer
