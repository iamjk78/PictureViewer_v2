#pragma once

#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

class QTimer;

namespace pictureviewer {

// Stáhne soubor z cloudu tím, že ho na pozadí přečte (stažení obstará systém).
// Vždy jen ten, na kterém uživatel stojí: nový požadavek nebo cancel() ten
// předchozí opustí. Začíná se až po krátké prodlevě, aby listování šipkami
// nestahovalo všechno, přes co se projde.
class CloudDownloader : public QObject
{
    Q_OBJECT

public:
    explicit CloudDownloader(QObject *parent = nullptr);
    ~CloudDownloader() override;

    void request(const QString &path);
    void cancel();

signals:
    // ok = obsah je teď v počítači.
    void finished(const QString &path, bool ok);

private:
    // Sdílí ho čtecí vlákno; to na žádný objekt Qt nesahá, takže smí přežít
    // i zavření aplikace, když čtení z cloudu visí.
    struct Job
    {
        std::atomic<bool> cancelled{false};
        std::atomic<int> result{0};   // 0 běží, 1 přečteno, -1 chyba
    };

    void start();
    void poll();

    QString m_path;
    std::shared_ptr<Job> m_job;
    QTimer *m_delay;
    QTimer *m_poll;
};

} // namespace pictureviewer
