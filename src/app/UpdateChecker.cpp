#include "app/UpdateChecker.hpp"

#include <QUuid>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QVersionNumber>

namespace {

constexpr auto kLatestReleaseUrl =
    "https://api.github.com/repos/iamjk78/PictureViewer_v2/releases/latest";

constexpr int kApiTimeoutMs      = 15'000;
constexpr int kDownloadTimeoutMs = 5 * 60'000;

// Maximální velikost JSON odpovědi API (ochrana proti nesmyslně velké odpovědi).
constexpr qint64 kMaxApiResponseBytes = 1 * 1024 * 1024;

// Strop velikosti instalátoru — reálný má ~25 MB; výrazně větší stažení
// znamená chybu nebo podvrh a stahování se přeruší.
constexpr qint64 kMaxInstallerBytes = 200 * 1024 * 1024;

} // namespace

namespace pictureviewer {

UpdateChecker::UpdateChecker(QObject *parent)
    : QObject(parent)
    , m_nam(new QNetworkAccessManager(this))
{
}

// ── Porovnání verzí ───────────────────────────────────────────────────────────

bool UpdateChecker::isNewerVersion(const QString &remote, const QString &current)
{
    const QVersionNumber r = QVersionNumber::fromString(remote).normalized();
    const QVersionNumber c = QVersionNumber::fromString(current).normalized();
    if (r.isNull() || c.isNull()) {
        return false;   // neparsovatelná verze → nikdy nenabízet instalaci
    }
    return QVersionNumber::compare(r, c) > 0;
}

// ── Bezpečné HTTP GET ─────────────────────────────────────────────────────────

// ── Validace názvu instalátoru ────────────────────────────────────────────────
// Název přichází z JSON odpovědi GitHub API a používá se jako jméno souboru
// v dočasné složce. Bez kontroly by "..\\..\\evil.exe" zapsalo instalátor mimo
// ni. Útok sice předpokládá kompromitovaný repozitář, ale kontrola je levná.
bool UpdateChecker::isSafeInstallerName(const QString &name)
{
    if (name.isEmpty() || name.size() > 128) {
        return false;
    }
    if (!name.endsWith(QLatin1String(".exe"), Qt::CaseInsensitive)) {
        return false;
    }
    if (name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\'))
        || name.contains(QLatin1Char(':'))) {
        return false;
    }
    if (name.contains(QLatin1String(".."))) {
        return false;
    }
    // Poslední pojistka: název musí být čistá poslední komponenta cesty.
    if (QFileInfo(name).fileName() != name) {
        return false;
    }
    for (const QChar &c : name) {
        if (c.unicode() < 0x20) {
            return false;
        }
    }
    return true;
}

bool UpdateChecker::isAllowedHost(const QUrl &url)
{
    if (url.scheme() != QLatin1String("https")) {
        return false;
    }
    static const QStringList allowed = {
        QStringLiteral("api.github.com"),
        QStringLiteral("github.com"),
        QStringLiteral("objects.githubusercontent.com"),
        QStringLiteral("release-assets.githubusercontent.com"),
    };
    return allowed.contains(url.host().toLower());
}

QNetworkReply *UpdateChecker::startGet(const QUrl &url, int timeoutMs)
{
    QNetworkRequest request(url);
    request.setTransferTimeout(timeoutMs);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::UserVerifiedRedirectPolicy);
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("PictureViewer/")
                          + QCoreApplication::applicationVersion());

    QNetworkReply *reply = m_nam->get(request);
    connect(reply, &QNetworkReply::redirected, reply,
            [reply](const QUrl &target) {
                if (isAllowedHost(target)) {
                    emit reply->redirectAllowed();
                } else {
                    reply->abort();
                }
            });
    return reply;
}

// ── Kontrola aktualizací ──────────────────────────────────────────────────────

void UpdateChecker::checkForUpdates(bool silent)
{
    if (m_busy) {
        m_silentCheck = m_silentCheck && silent;
        return;
    }
    m_busy = true;
    m_silentCheck = silent;

    QNetworkReply *reply = startGet(QUrl(QString::fromLatin1(kLatestReleaseUrl)),
                                    kApiTimeoutMs);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        m_busy = false;
        onCheckFinished(reply, m_silentCheck);
    });
}

void UpdateChecker::onCheckFinished(QNetworkReply *reply, bool silent)
{
    const int httpStatus =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

    // 404 = repozitář zatím nemá žádný release → žádná aktualizace, ne chyba.
    if (httpStatus == 404) {
        emit upToDate(silent);
        return;
    }
    if (reply->error() != QNetworkReply::NoError) {
        emit checkFailed(reply->errorString(), silent);
        return;
    }

    const QByteArray body = reply->read(kMaxApiResponseBytes);
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (!doc.isObject()) {
        emit checkFailed(tr("Neplatná odpověď serveru."), silent);
        return;
    }

    const QJsonObject release = doc.object();
    QString tag = release.value(QLatin1String("tag_name")).toString();
    if (tag.startsWith(QLatin1Char('v'))) {
        tag.remove(0, 1);
    }

    const QString current = QCoreApplication::applicationVersion();
    if (!isNewerVersion(tag, current)) {
        emit upToDate(silent);
        return;
    }

    // Najít assety: instalátor (.exe) a SHA256SUMS.txt.
    QUrl installerUrl;
    QUrl checksumsUrl;
    QString installerName;
    const QJsonArray assets = release.value(QLatin1String("assets")).toArray();
    for (const QJsonValue &v : assets) {
        const QJsonObject asset = v.toObject();
        const QString name = asset.value(QLatin1String("name")).toString();
        const QUrl url(asset.value(QLatin1String("browser_download_url")).toString());
        if (name.endsWith(QLatin1String(".exe"), Qt::CaseInsensitive)) {
            installerUrl  = url;
            installerName = name;
        } else if (name.compare(QLatin1String("SHA256SUMS.txt"),
                                Qt::CaseInsensitive) == 0) {
            checksumsUrl = url;
        }
    }

    // Otevírá se v prohlížeči, takže jen stránka na GitHubu.
    QUrl releasePage(release.value(QLatin1String("html_url")).toString());
    if (releasePage.scheme() != QLatin1String("https") || releasePage.host() != QLatin1String("github.com")) {
        releasePage = QUrl(QStringLiteral("https://github.com/iamjk78/PictureViewer_v2/releases"));
    }
    const QString notes = release.value(QLatin1String("body")).toString();

    emit updateAvailable(tag, notes, releasePage, installerUrl, checksumsUrl,
                         installerName, silent);
}

// ── Stažení a instalace ───────────────────────────────────────────────────────

void UpdateChecker::downloadAndInstall(const QUrl &installerUrl,
                                       const QUrl &checksumsUrl,
                                       const QString &installerName)
{
#ifndef Q_OS_WIN
    Q_UNUSED(installerUrl);
    Q_UNUSED(checksumsUrl);
    Q_UNUSED(installerName);
    emit installFailed(tr("Automatická instalace je podporována jen na Windows."));
    return;
#else
    if (m_busy) {
        return;
    }
    if (!isAllowedHost(installerUrl) || !isAllowedHost(checksumsUrl)) {
        emit installFailed(tr("Adresa ke stažení není důvěryhodná."));
        return;
    }
    if (!isSafeInstallerName(installerName)) {
        emit installFailed(tr("Neočekávaný název instalačního souboru."));
        return;
    }
    m_busy = true;
    m_pendingInstallerUrl  = installerUrl;
    m_pendingInstallerName = installerName;
    m_expectedSha256.clear();

    // Nejdřív malý checksum soubor, teprve pak velký instalátor.
    QNetworkReply *reply = startGet(checksumsUrl, kApiTimeoutMs);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        onChecksumsFinished(reply);
    });
#endif
}

void UpdateChecker::onChecksumsFinished(QNetworkReply *reply)
{
    if (reply->error() != QNetworkReply::NoError) {
        m_busy = false;
        emit installFailed(tr("Stažení kontrolního souboru selhalo: %1")
                               .arg(reply->errorString()));
        return;
    }

    // Formát řádku: "<sha256-hex>  <název souboru>"
    const QString text = QString::fromUtf8(reply->read(kMaxApiResponseBytes));
    const QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        const QStringList parts =
            line.trimmed().split(QRegularExpression(QStringLiteral("\\s+")));
        if (parts.size() >= 2 && parts.at(1) == m_pendingInstallerName
            && parts.at(0).size() == 64) {
            m_expectedSha256 = parts.at(0).toLower();
            break;
        }
    }

    if (m_expectedSha256.isEmpty()) {
        m_busy = false;
        emit installFailed(
            tr("Kontrolní součet pro %1 nebyl nalezen.").arg(m_pendingInstallerName));
        return;
    }

    // Otevřít cílový soubor předem — instalátor se streamuje na disk po
    // blocích a SHA256 se počítá průběžně, nic se nedrží celé v paměti.
    const QString tempRoot =
        QStandardPaths::writableLocation(QStandardPaths::TempLocation);
    // Dosud předvídatelná cesta (%TEMP%\PictureViewerUpdate) dovolovala procesu
    // téhož uživatele podvrhnout soubor mezi ověřením a spuštěním. Nově náhodná
    // složka jen pro vlastníka; zbytky po dřívějších aktualizacích se uklidí.
    const QDir tempDir(tempRoot);
    for (const QString &old : tempDir.entryList({QStringLiteral("PictureViewerUpdate*")},
                                                QDir::Dirs | QDir::NoDotAndDotDot)) {
        QDir(tempDir.filePath(old)).removeRecursively();
    }
    const QString dirPath = tempRoot + QStringLiteral("/PictureViewerUpdate-")
                          + QUuid::createUuid().toString(QUuid::WithoutBraces);
    QDir().mkpath(dirPath);
    QFile::setPermissions(dirPath, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

    m_installerFile = std::make_unique<QFile>(
        dirPath + QLatin1Char('/') + m_pendingInstallerName);
    if (!m_installerFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        m_installerFile.reset();
        m_busy = false;
        emit installFailed(tr("Nelze uložit instalátor do dočasné složky."));
        return;
    }
    m_installerHash =
        std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
    m_installerBytes  = 0;
    m_downloadAborted = false;

    QNetworkReply *dl = startGet(m_pendingInstallerUrl, kDownloadTimeoutMs);
    connect(dl, &QNetworkReply::downloadProgress,
            this, &UpdateChecker::downloadProgress);
    connect(dl, &QNetworkReply::readyRead, this, [this, dl] {
        drainInstallerReply(dl);
    });
    connect(dl, &QNetworkReply::finished, this, [this, dl] {
        dl->deleteLater();
        onInstallerFinished(dl);
    });
}

void UpdateChecker::drainInstallerReply(QNetworkReply *reply)
{
    if (m_downloadAborted || !m_installerFile) {
        return;
    }

    const QByteArray chunk = reply->readAll();
    m_installerBytes += chunk.size();
    if (m_installerBytes > kMaxInstallerBytes) {
        m_downloadAborted = true;
        reply->abort();
        abortInstallerDownload(
            tr("Stahovaný soubor překročil povolenou velikost – instalace zrušena."));
        return;
    }

    m_installerHash->addData(chunk);
    if (m_installerFile->write(chunk) != chunk.size()) {
        m_downloadAborted = true;
        reply->abort();
        abortInstallerDownload(tr("Zápis instalátoru na disk selhal."));
    }
}

void UpdateChecker::abortInstallerDownload(const QString &error)
{
    if (m_installerFile) {
        m_installerFile->close();
        m_installerFile->remove();
        m_installerFile.reset();
    }
    m_installerHash.reset();
    m_busy = false;
    emit installFailed(error);
}

void UpdateChecker::onInstallerFinished(QNetworkReply *reply)
{
    if (m_downloadAborted) {
        // Chyba už byla ohlášena v drainInstallerReply.
        return;
    }

    if (reply->error() != QNetworkReply::NoError) {
        abortInstallerDownload(tr("Stažení instalátoru selhalo: %1")
                                   .arg(reply->errorString()));
        return;
    }

    // Dozapsat data, která dorazila mezi posledním readyRead a finished.
    drainInstallerReply(reply);
    if (m_downloadAborted || !m_installerFile) {
        return;
    }

    m_busy = false;
    m_installerFile->close();

    const QString actual =
        QString::fromLatin1(m_installerHash->result().toHex());
    m_installerHash.reset();
    if (actual != m_expectedSha256) {
        m_installerFile->remove();
        m_installerFile.reset();
        emit installFailed(
            tr("Ověření integrity staženého souboru selhalo – instalace zrušena."));
        return;
    }

    emit installerReady();
}

void UpdateChecker::launchInstaller()
{
    if (!m_installerFile) {
        return;
    }
    const QString exePath = m_installerFile->fileName();
    m_installerFile.reset();

    // Poslední ověření PŘÍMO nad souborem na disku těsně před spuštěním —
    // hash počítaný za stahování platí pro stažená data, ne pro to, co na disku
    // leží v okamžiku spuštění.
    QFile onDisk(exePath);
    QCryptographicHash diskHash(QCryptographicHash::Sha256);
    if (!onDisk.open(QIODevice::ReadOnly) || !diskHash.addData(&onDisk)
        || QString::fromLatin1(diskHash.result().toHex()) != m_expectedSha256) {
        onDisk.close();
        QFile::remove(exePath);
        emit installFailed(
            tr("Ověření integrity staženého souboru selhalo – instalace zrušena."));
        return;
    }
    onDisk.close();

    // /VERYSILENT = bez průvodce, /NORESTART = nikdy nerestartovat systém.
    // /AUTOSTART=1 = po dokončení instalace znovu spustit aplikaci; bez toho
    // zůstane po tiché aktualizaci zavřená, protože standardní položka
    // „spustit po instalaci" má v setup.iss příznak skipifsilent.
    // Instalátor přepíše soubory programu; uživatelská data v AppData zůstávají.
    const bool started = QProcess::startDetached(
        exePath, {QStringLiteral("/VERYSILENT"), QStringLiteral("/NORESTART"),
                  QStringLiteral("/AUTOSTART=1")});
    if (!started) {
        emit installFailed(tr("Instalátor se nepodařilo spustit."));
        return;
    }

    emit installerStarted();
}

} // namespace pictureviewer
