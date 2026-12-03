#include "app/CloudDownloader.hpp"

#include "core/CloudFile.hpp"
#include "core/DiagLog.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTimer>

#include <thread>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace pictureviewer {

namespace {

// Rozběhnuté čtení z cloudu nejde přerušit, jen opustit — proto jich smí
// současně viset jen omezený počet.
constexpr int kMaxReaders = 2;
std::atomic<int> g_readers{0};

// Přečte celý soubor. Na Windows ho při tom jde přejmenovat i smazat.
bool readWhole(const QString &path, const std::atomic<bool> &cancelled)
{
    QByteArray buffer(1024 * 1024, Qt::Uninitialized);
#ifdef Q_OS_WIN
    const HANDLE handle = CreateFileW(
        reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(path).utf16()), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD count = 0;
    BOOL ok = TRUE;
    while (!cancelled
           && (ok = ReadFile(handle, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr))
           && count > 0) {
    }
    CloseHandle(handle);
    return ok != FALSE;
#else
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    qint64 count = 0;
    while (!cancelled && (count = file.read(buffer.data(), buffer.size())) > 0) {
    }
    return count >= 0;
#endif
}

} // namespace

CloudDownloader::CloudDownloader(QObject *parent)
    : QObject(parent)
    , m_delay(new QTimer(this))
    , m_poll(new QTimer(this))
{
    m_delay->setSingleShot(true);
    m_delay->setInterval(400);
    connect(m_delay, &QTimer::timeout, this, &CloudDownloader::start);
    m_poll->setInterval(200);
    connect(m_poll, &QTimer::timeout, this, &CloudDownloader::poll);
}

CloudDownloader::~CloudDownloader()
{
    cancel();
}

void CloudDownloader::request(const QString &path)
{
    cancel();
    m_path = path;
    m_delay->start();
}

void CloudDownloader::cancel()
{
    m_delay->stop();
    m_poll->stop();
    if (m_job) {
        m_job->cancelled = true;
        m_job.reset();
    }
    m_path.clear();
}

void CloudDownloader::start()
{
    if (g_readers >= kMaxReaders) {
        m_delay->start();   // počkat, až některé z opuštěných skončí
        return;
    }
    diag::log(QStringLiteral("cloud: stahuji %1").arg(QFileInfo(m_path).fileName()));
    m_job = std::make_shared<Job>();
    ++g_readers;
    // Vlastní vlákno, ne fond: čtení může viset a nesmí brzdit ostatní práci.
    std::thread([job = m_job, path = m_path] {
        job->result = readWhole(path, job->cancelled) ? 1 : -1;
        --g_readers;
    }).detach();
    m_poll->start();
}

void CloudDownloader::poll()
{
    if (!m_job || m_job->result == 0) {
        return;
    }
    const bool ok = m_job->result == 1 && !isCloudOnly(m_path);
    const QString path = m_path;
    diag::log(QStringLiteral("cloud: %1 %2")
                  .arg(QFileInfo(path).fileName(),
                       ok ? QStringLiteral("stažen") : QStringLiteral("se nepodařilo stáhnout")));
    cancel();
    emit finished(path, ok);
}

} // namespace pictureviewer
