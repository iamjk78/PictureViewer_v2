#include "app/OfficeConverter.hpp"

#include "core/DiagLog.hpp"
#include "core/TextDocument.hpp"

#include <QFutureWatcher>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>
#include <QtConcurrent>

namespace pictureviewer {

namespace {

constexpr int kTimeoutMs = 90000;
constexpr int kStartDelayMs = 400;

QString g_testProgram;

// "Word", "Excel" nebo "PowerPoint" podle přípony.
QString officeApplication(const QString &sourcePath)
{
    const QString suffix = QFileInfo(sourcePath).suffix().toLower();
    if (suffix.startsWith(QLatin1String("doc"))) {
        return QStringLiteral("Word");
    }
    if (suffix.startsWith(QLatin1String("xls"))) {
        return QStringLiteral("Excel");
    }
    return QStringLiteral("PowerPoint");
}

QString lockFileName(const QString &pid)
{
    return QStringLiteral("instance-%1.lock").arg(pid);
}

} // namespace

namespace {

enum class CopyResult { Done, Failed, Abandoned };

CopyResult copyUnlessAbandoned(const QString &source, const QString &target,
                               const std::atomic<bool> &abandoned)
{
    QFile in(source);
    QFile out(target);
    if (!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly)) {
        return CopyResult::Failed;
    }
    while (!abandoned) {
        const QByteArray chunk = in.read(256 * 1024);
        if (in.error() != QFileDevice::NoError || out.write(chunk) != chunk.size()) {
            return CopyResult::Failed;
        }
        if (chunk.isEmpty()) {
            return out.flush() ? CopyResult::Done : CopyResult::Failed;
        }
    }
    return CopyResult::Abandoned;
}

} // namespace

OfficeConverter::OfficeConverter(QObject *parent)
    : QObject(parent)
    , m_workDir(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation)
                + QStringLiteral("/PictureViewer/office-preview"))
    , m_timeout(new QTimer(this))
    , m_delay(new QTimer(this))
{
    QThreadPool::globalInstance()->start([dir = m_workDir] { removeStaleFiles(dir); });

    m_delay->setSingleShot(true);
    m_delay->setInterval(kStartDelayMs);
    connect(m_delay, &QTimer::timeout, this, &OfficeConverter::startNext);

    m_timeout->setSingleShot(true);
    m_timeout->setInterval(kTimeoutMs);
    connect(m_timeout, &QTimer::timeout, this, [this] {
        if (m_process != nullptr) {
            m_process->kill();   // → finished() s chybou
        }
    });
}

OfficeConverter::~OfficeConverter()
{
    *m_abandonCopy = true;
    if (m_process != nullptr) {
        disconnect(m_process, nullptr, this, nullptr);
        if (m_process->state() != QProcess::NotRunning) {
            // Zabitý PowerShell by nechal běžet skrytý Word/Excel a změněná
            // nastavení. Skript se nechá doběhnout i po zavření aplikace; jeho
            // soubory uklidí příští spuštění.
            m_process->setParent(nullptr);
            m_createdFiles.removeAll(m_runningCopy);
            m_createdFiles.removeAll(m_runningPdf);
        }
    }
    for (const QString &file : std::as_const(m_createdFiles)) {
        QFile::remove(file);
    }
}

void OfficeConverter::removeStaleFiles(const QString &workDir)
{
    const QDir dir(workDir);

    // Zámek jde získat jen po mrtvém procesu (Qt ověřuje PID i jméno programu).
    const QStringList locks = dir.entryList({lockFileName(QStringLiteral("*"))}, QDir::Files);
    for (const QString &name : locks) {
        QLockFile lock(dir.filePath(name));
        lock.setStaleLockTime(0);   // stáří samo o mrtvé instanci nic neříká
        if (!lock.tryLock()) {
            continue;
        }
        const QString pid = name.section(u'-', 1).section(u'.', 0, 0);
        const QStringList files = dir.entryList(
            {QStringLiteral("pictureviewer-preview-%1-*").arg(pid)}, QDir::Files);
        for (const QString &file : files) {
            QFile::remove(dir.filePath(file));
        }
    }   // destruktor získaný zámek uvolní a smaže

    static const QRegularExpression preview(QStringLiteral("^pictureviewer-preview-(\\d+)-"));
    const QDateTime limit = QDateTime::currentDateTime().addDays(-1);
    for (const QFileInfo &old : dir.entryInfoList(QDir::Files | QDir::Hidden)) {
        const auto match = preview.match(old.fileName());
        const bool locked = match.hasMatch() && dir.exists(lockFileName(match.captured(1)));
        if (!locked && !old.fileName().endsWith(QLatin1String(".lock")) && old.lastModified() < limit) {
            QFile::remove(old.absoluteFilePath());
        }
    }
}

void OfficeConverter::setProgramForTesting(const QString &program)
{
    g_testProgram = program;
}

bool OfficeConverter::isAvailable(const QString &sourcePath)
{
    if (!g_testProgram.isEmpty()) {
        return true;
    }
    const QString application = officeApplication(sourcePath);
#ifdef Q_OS_WIN
    const QSettings registration(
        QStringLiteral("HKEY_CLASSES_ROOT\\%1.Application").arg(application), QSettings::NativeFormat);
    return !registration.allKeys().isEmpty();
#else
    Q_UNUSED(application)
    return false;
#endif
}

QString OfficeConverter::cacheKey(const QString &sourcePath)
{
    const QFileInfo info(sourcePath);
    return QStringLiteral("%1|%2|%3")
        .arg(sourcePath)
        .arg(info.lastModified().toMSecsSinceEpoch())
        .arg(info.size());
}

QString OfficeConverter::cachedPdf(const QString &sourcePath) const
{
    return m_cache.value(cacheKey(sourcePath));
}

void OfficeConverter::request(const QString &sourcePath)
{
    if (sourcePath == m_running) {
        *m_abandonCopy = false;
        m_pending.clear();
        return;
    }
    *m_abandonCopy = true;
    m_pending = sourcePath;
    m_delay->start();
}

void OfficeConverter::cancelPending()
{
    m_delay->stop();
    m_pending.clear();
    *m_abandonCopy = true;
}

void OfficeConverter::startNext()
{
    if (m_process != nullptr || m_pending.isEmpty()) {
        return;
    }
    m_running = m_pending;
    m_pending.clear();
    m_runningKey = cacheKey(m_running);
    m_process = new QProcess(this);

    // Převádí se KOPIE: originál zůstane volný pro smazání/přesun a Office
    // vedle něj nevytváří zamykací soubory. Jméno musí být jedinečné i mezi
    // dokumenty otevřenými uživatelem — skripty ho podle něj adresují.
    const QString name = QStringLiteral("pictureviewer-preview-%1-%2")
                             .arg(QCoreApplication::applicationPid())
                             .arg(++m_jobCounter);
    const QString copy = m_workDir + u'/' + name + u'.' + QFileInfo(m_running).suffix().toLower();
    const QString pdf = m_workDir + u'/' + name + QStringLiteral(".pdf");
    m_runningCopy = copy;
    m_runningPdf = pdf;
    m_createdFiles << copy << pdf;

    const QString scriptName = QStringLiteral("convert.ps1");
    const QString script = m_workDir + u'/' + scriptName;
    // Po aktualizaci aplikace nesmí zůstat starý skript. Kopie z prostředků Qt je
    // jen pro čtení a takový soubor na Windows nejde smazat.
    QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner);
    QFile::remove(script);
    if (!QDir().mkpath(m_workDir) || !QFile::copy(QStringLiteral(":/office/") + scriptName, script)) {
        // Odloženě, aby volající nedostal signál ještě uvnitř tohoto volání.
        QTimer::singleShot(0, this, [this] { finish(false); });
        return;
    }

    if (!m_lock) {
        m_lock = std::make_unique<QLockFile>(
            m_workDir + u'/' + lockFileName(QString::number(QCoreApplication::applicationPid())));
        m_lock->setStaleLockTime(0);
        m_lock->tryLock();   // bez zámku chrání soubory jen jejich stáří
    }

    // Zdroj může být na pomalém síťovém disku — kopíruje se mimo UI vlákno
    // po částech, aby opuštěné kopírování nezabíralo spojení.
    m_abandonCopy = makeCancelFlag();
    auto *watcher = new QFutureWatcher<CopyResult>(this);
    connect(watcher, &QFutureWatcher<CopyResult>::finished, this, [this, watcher, copy, script, pdf] {
        watcher->deleteLater();
        const CopyResult result = watcher->result();
        if (*m_abandonCopy || result == CopyResult::Abandoned) {
            // Mezitím znovu vyžádaný dokument se zkopíruje znovu.
            if (!*m_abandonCopy) {
                m_pending = m_running;
            }
            QFile::remove(copy);
            m_process->deleteLater();
            m_process = nullptr;
            m_running.clear();
            startNext();
        } else if (result == CopyResult::Failed) {
            finish(false);
        } else {
            startProcess(copy, script, pdf);
        }
    });
    watcher->setFuture(QtConcurrent::run(ioPool(), [source = m_running, copy, abandon = m_abandonCopy] {
        return copyUnlessAbandoned(source, copy, *abandon);
    }));
}

void OfficeConverter::startProcess(const QString &copy, const QString &script, const QString &pdf)
{

    // Plná cesta: "powershell" bez ní by se mohl vzít z aktuální složky.
    QString program = qEnvironmentVariable("SystemRoot")
                      + QStringLiteral("/System32/WindowsPowerShell/v1.0/powershell.exe");
    QStringList arguments = {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
                             QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass"),
                             QStringLiteral("-File"), QDir::toNativeSeparators(script),
                             QDir::toNativeSeparators(copy), QDir::toNativeSeparators(pdf)};
    if (!g_testProgram.isEmpty()) {
        program = g_testProgram;
        arguments = {script, copy, pdf};
    }

    connect(m_process, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus status) {
        const QString error = textdoc::decodeText(m_process->readAllStandardError()).trimmed();
        if (!error.isEmpty()) {
            diag::log(QStringLiteral("Office: %1").arg(error));
        }
        finish(status == QProcess::NormalExit && exitCode == 0, error);
    });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {   // finished() pak nepřijde
            finish(false);
        }
    });
    m_process->setStandardOutputFile(QProcess::nullDevice());
    m_timeout->start();
    m_process->start(program, arguments);
}

void OfficeConverter::finish(bool success, const QString &error)
{
    if (m_process == nullptr) {
        return;
    }
    m_timeout->stop();
    m_process->deleteLater();
    m_process = nullptr;

    QFile::remove(m_runningCopy);
    const QString source = m_running;
    const QString pdf = m_runningPdf;
    m_running.clear();

    // Nestačí návratový kód — rozhoduje, zda PDF opravdu vzniklo.
    if (success && QFileInfo::exists(pdf)) {
        m_cache.insert(m_runningKey, pdf);
        emit converted(source, pdf);
    } else {
        diag::log(QStringLiteral("převod do PDF selhal: %1").arg(source));
        emit failed(source, error);
    }
    startNext();
}

} // namespace pictureviewer
