#pragma once

#include "core/CancellableRead.hpp"
#include <QHash>
#include <QObject>
#include <QString>
#include <memory>

class QLockFile;
class QProcess;
class QTimer;

namespace pictureviewer {

// Převod kancelářských dokumentů do PDF přes nainstalovaný Microsoft Office
// (Windows, COM z PowerShellu). macOS ho nepoužívá — tam dokumenty zobrazuje
// Quick Look; třída se tam překládá jen kvůli testům. PDF žijí do ukončení
// aplikace, kopie zdrojového souboru se maže hned po převodu.
//
// Běží vždy nejvýš jeden převod (Office se ovládá jako jedna aplikace); z
// čekajících požadavků se provede jen ten poslední.
class OfficeConverter : public QObject
{
    Q_OBJECT

public:
    explicit OfficeConverter(QObject *parent = nullptr);
    ~OfficeConverter() override;

    // Je nainstalovaná aplikace Office pro tento typ souboru?
    static bool isAvailable(const QString &sourcePath);
    // Test: místo PowerShellu spustí zadaný program (prázdné = zpět).
    static void setProgramForTesting(const QString &program);

    // Smaže kopie a PDF po spadlých instancích. Soubory běžící instance (drží
    // zámek instance-<pid>.lock) nechá být; soubory bez zámku jen starší než den.
    static void removeStaleFiles(const QString &workDir);

    // Hotové PDF pro soubor v jeho aktuální podobě, jinak prázdný řetězec.
    QString cachedPdf(const QString &sourcePath) const;

    // Požádá o převod; odpoví signálem converted() nebo failed().
    void request(const QString &sourcePath);
    // Zahodí čekající požadavek. Převod, u kterého se ještě kopíruje zdroj, se
    // zruší; už spuštěný Office doběhne do cache.
    void cancelPending();

signals:
    void converted(const QString &sourcePath, const QString &pdfPath);
    // error: chybový výstup PowerShellu (může být prázdný).
    void failed(const QString &sourcePath, const QString &error);

private:
    void startNext();
    void startProcess(const QString &copy, const QString &script, const QString &pdf);
    void finish(bool success, const QString &error = {});
    static QString cacheKey(const QString &sourcePath);

    QString m_workDir;
    QHash<QString, QString> m_cache;   // klíč (cesta+čas+velikost) → PDF
    QString m_pending;
    QString m_running;
    QString m_runningKey;
    QString m_runningCopy;
    QString m_runningPdf;
    QStringList m_createdFiles;
    std::unique_ptr<QLockFile> m_lock;   // říká ostatním instancím, že soubory patří živému procesu
    QProcess *m_process = nullptr;   // nenulový = běží převod (i fáze kopírování)
    CancelFlag m_abandonCopy = makeCancelFlag();   // uživatel odešel dřív, než se spustil Office
    QTimer *m_timeout;
    QTimer *m_delay;   // rychlé prolistování nesmí spouštět Office pro každý soubor
    int m_jobCounter = 0;
};

} // namespace pictureviewer
