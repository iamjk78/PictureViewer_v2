#pragma once

#include "core/FileStampIndex.hpp"
#include "core/ImageCatalog.hpp"

#include <QObject>
#include <QRunnable>
#include <QStringList>

#include <atomic>

namespace pictureviewer {

// Co a jak skenovat. Kopie hodnot z nastavení: worker NESMÍ držet ukazatel na
// SettingsManager — při přepnutí profilu se manager maže a běžící vlákno by
// četlo uvolněnou paměť.
struct FolderScanOptions {
    bool includePdf = true;
    QStringList documentExtensions;
    bool includeImages = true;
    bool includeVideos = false;
    SortKey sortKey = SortKey::Name;
    bool ascending = true;
};

class FolderScanWorker : public QObject, public QRunnable
{
    Q_OBJECT

public:
    // stamps: sem sken ukládá čas změny a velikost souborů z výpisu složky.
    FolderScanWorker(FolderScanOptions options, QString folderPath, int generation,
                     QSharedPointer<FileStampIndex> stamps, QObject *parent = nullptr);

    void cancel();
    void run() override;

    // Jen pro testy: zpomalí každou dávku (simulace pomalého úložiště).
    static void setStreamDelayForTesting(int msPerBatch);

signals:
    // Dílčí výsledek: soubory v pořadí, v jakém je vrací úložiště
    // (nesetříděné). Kompletní seřazený seznam přijde v scanComplete().
    void scanProgress(int generation, const QStringList &batch);
    // Podsložky z téhož výpisu, stejné jako FolderNavigator::subfolderNames()
    // (i prázdný seznam). Přijde jednou, těsně před scanComplete(); po zrušení
    // ani po chybě ne.
    void subfoldersFound(int generation, const QStringList &names);
    void scanComplete(int generation, const QStringList &paths);
    void scanError(int generation, const QString &error);
    void finished(int generation);

private:
    FolderScanOptions m_options;
    QString m_folderPath;
    QSharedPointer<FileStampIndex> m_stamps;
    int m_generation;
    std::atomic_bool m_cancelled;
};

} // namespace pictureviewer
