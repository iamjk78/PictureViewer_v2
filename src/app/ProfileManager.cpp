#include "app/ProfileManager.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>

namespace {

constexpr auto kActiveKey        = "General/active";
constexpr auto kNamesKey         = "Profiles/names";
constexpr auto kStartupModeKey   = "Startup/mode";
constexpr auto kStartupProfileKey= "Startup/profile";

constexpr int  kMaxNameLength   = 50;
const QString  kInvalidChars    = QStringLiteral("/\\:*?\"<>|");

} // namespace

namespace pictureviewer {

ProfileManager::ProfileManager(const QString &appConfigDir)
    : m_appConfigDir(appConfigDir)
{
    m_profilesIniPath = m_appConfigDir + QStringLiteral("/profiles.ini");
    m_profilesDir     = m_appConfigDir + QStringLiteral("/profiles");
    load();
    markInUse();
}

// ── Přístup ────────────────────────────────────────────────────────────────

QStringList ProfileManager::profiles() const
{
    return m_profiles;
}

QString ProfileManager::activeProfile() const
{
    return m_activeProfile;
}

QString ProfileManager::profileDir(const QString &profileName) const
{
    return m_profilesDir + QStringLiteral("/") + profileName + QStringLiteral("/");
}

QString ProfileManager::configPath(const QString &profileName) const
{
    return profileDir(profileName) + QStringLiteral("config.ini");
}

QString ProfileManager::dbPath(const QString &profileName) const
{
    return profileDir(profileName) + QStringLiteral("categories.db");
}

// ── Načtení / uložení ────────────────────────────────────────────────────────

void ProfileManager::load()
{
    if (!QFile::exists(m_profilesIniPath)) {
        // První spuštění — inicializovat s výchozím profilem.
        m_profiles = {QString::fromUtf8(kDefaultProfileName)};
        m_activeProfile = QString::fromUtf8(kDefaultProfileName);
        QDir().mkpath(profileDir(m_activeProfile));
        save();
        return;
    }

    QSettings ini(m_profilesIniPath, QSettings::IniFormat);
    m_activeProfile = ini.value(kActiveKey).toString();
    m_profiles      = ini.value(kNamesKey).toStringList();

    const QString modeStr = ini.value(kStartupModeKey, QStringLiteral("remember_last")).toString();
    m_startupMode    = (modeStr == QLatin1String("fixed")) ? StartupMode::FixedProfile
                                                           : StartupMode::RememberLast;
    m_startupProfile = ini.value(kStartupProfileKey).toString();

    // Sanity — nikdy nezůstat bez profilu.
    if (m_profiles.isEmpty()) {
        m_profiles = {QString::fromUtf8(kDefaultProfileName)};
    }
    if (m_activeProfile.isEmpty() || !m_profiles.contains(m_activeProfile)) {
        m_activeProfile = m_profiles.first();
    }

    // Zajistit, že adresář aktivního profilu existuje.
    QDir().mkpath(profileDir(m_activeProfile));
}

void ProfileManager::save()
{
    QDir().mkpath(QFileInfo(m_profilesIniPath).absolutePath());
    QSettings ini(m_profilesIniPath, QSettings::IniFormat);
    ini.setValue(kActiveKey, m_activeProfile);
    ini.setValue(kNamesKey, m_profiles);
    ini.setValue(kStartupModeKey,
                 m_startupMode == StartupMode::FixedProfile
                     ? QStringLiteral("fixed")
                     : QStringLiteral("remember_last"));
    ini.setValue(kStartupProfileKey, m_startupProfile);
    ini.sync();
}

void ProfileManager::refresh()
{
    QSettings ini(m_profilesIniPath, QSettings::IniFormat);
    const QStringList names = ini.value(kNamesKey).toStringList();
    if (names.isEmpty()) {
        return;
    }
    m_profiles = names;
    if (!m_profiles.contains(m_activeProfile)) {
        m_profiles.append(m_activeProfile);
    }
    m_startupMode = ini.value(kStartupModeKey).toString() == QLatin1String("fixed")
                        ? StartupMode::FixedProfile : StartupMode::RememberLast;
    m_startupProfile = ini.value(kStartupProfileKey).toString();
}

void ProfileManager::markInUse()
{
    m_usage.reset();
    m_usage = std::make_unique<QLockFile>(
        profileDir(m_activeProfile)
        + QStringLiteral("in-use-%1.lock").arg(QCoreApplication::applicationPid()));
    m_usage->setStaleLockTime(0);
    m_usage->tryLock(0);
}

bool ProfileManager::usedElsewhere(const QString &name) const
{
    const QString own = QStringLiteral("in-use-%1.lock").arg(QCoreApplication::applicationPid());
    const QDir dir(profileDir(name));
    for (const QString &file : dir.entryList({QStringLiteral("in-use-*.lock")}, QDir::Files)) {
        if (file == own) {
            continue;
        }
        QLockFile lock(dir.filePath(file));
        lock.setStaleLockTime(0);
        if (!lock.tryLock(0)) {   // zámek skončeného procesu se převezme a smaže
            return true;
        }
    }
    return false;
}

// ── Migrace ──────────────────────────────────────────────────────────────────

void ProfileManager::migrateIfNeeded()
{
    // Migrujeme jen pokud profiles.ini ještě neexistuje (tj. úplně první start
    // s touto verzí) a zároveň existuje stará plochá struktura.
    if (QFile::exists(m_profilesIniPath)) {
        // Profiles už existují — pokud i tak leží stará plochá data vedle,
        // nemigrujeme (mohlo by přepsat profil). Konec.
        // Nicméně load() už proběhl v konstruktoru; nic neděláme.
    }

    const QString oldConfig = m_appConfigDir + QStringLiteral("/config.ini");
    const QString oldDb     = m_appConfigDir + QStringLiteral("/categories.db");

    const bool hasOldConfig = QFile::exists(oldConfig);
    const bool hasOldDb     = QFile::exists(oldDb);

    if (!hasOldConfig && !hasOldDb) {
        return;   // není co migrovat
    }

    const QString target = QString::fromUtf8(kDefaultProfileName);
    QDir().mkpath(profileDir(target));

    if (hasOldConfig) {
        const QString dst = configPath(target);
        if (!QFile::exists(dst)) {
            QFile::rename(oldConfig, dst);
        }
    }
    if (hasOldDb) {
        const QString dst = dbPath(target);
        if (!QFile::exists(dst)) {
            QFile::rename(oldDb, dst);
        }
    }

    // Ujistit se, že výchozí profil je v seznamu a uložit stav.
    if (!m_profiles.contains(target)) {
        m_profiles.prepend(target);
    }
    if (m_activeProfile.isEmpty()) {
        m_activeProfile = target;
    }
    save();
}

// ── Validace ──────────────────────────────────────────────────────────────────

bool ProfileManager::nameIsValid(const QString &name) const
{
    if (name.isEmpty()) {
        return false;
    }
    if (name.length() > kMaxNameLength) {
        return false;
    }
    // Název jde přímo do cesty adresáře profilu — "." a ".." by ukazovaly mimo
    // něj (profileDir("..") se rozvine na nadřazený adresář a deleteProfile()
    // by pak rekurzivně smazal celou konfiguraci aplikace).
    if (name == QLatin1String(".") || name == QLatin1String("..")) {
        return false;
    }
    // Windows: název končící tečkou nebo mezerou se při vytváření souboru tiše
    // ořízne, takže by adresář profilu neodpovídal uloženému jménu.
    if (name != name.trimmed() || name.endsWith(QLatin1Char('.'))) {
        return false;
    }
    for (const QChar &c : name) {
        if (kInvalidChars.contains(c)) {
            return false;
        }
        // Řídicí znaky (včetně NUL) v názvu adresáře.
        if (c.unicode() < 0x20) {
            return false;
        }
    }
    return true;
}

// Obrana do hloubky: ověří, že cesta adresáře profilu skutečně leží uvnitř
// m_profilesDir. Chrání destruktivní operace i proti názvu, který by se do
// seznamu profilů dostal jinudy než přes nameIsValid() (např. ručně upravený
// profiles.ini po aktualizaci ze starší verze).
bool ProfileManager::isPathInsideProfilesDir(const QString &path) const
{
    const QString base = QDir(m_profilesDir).absolutePath();
    const QString target = QDir(path).absolutePath();
    return target != base && target.startsWith(base + QLatin1Char('/'));
}

bool ProfileManager::sharesDirectory(const QString &name, const QString &except) const
{
    auto folded = [](const QString &s) {
        return s.normalized(QString::NormalizationForm_C).toCaseFolded();
    };
    const QString wanted = folded(name);
    for (const QString &profile : m_profiles) {
        if (profile != except && folded(profile) == wanted) {
            return true;
        }
    }
    return false;
}

// ── Kopírování adresáře ────────────────────────────────────────────────────────

bool ProfileManager::copyDir(const QString &src, const QString &dst) const
{
    QDir srcDir(src);
    if (!srcDir.exists()) {
        return false;
    }
    QDir().mkpath(dst);

    const QFileInfoList entries =
        srcDir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
    for (const QFileInfo &fi : entries) {
        const QString target = dst + QStringLiteral("/") + fi.fileName();
        if (fi.isDir()) {
            if (!copyDir(fi.absoluteFilePath(), target)) {
                return false;
            }
        } else if (!fi.fileName().startsWith(QLatin1String("in-use-"))) {
            QFile::remove(target);   // přepsat, pokud existuje
            if (!QFile::copy(fi.absoluteFilePath(), target)) {
                return false;
            }
        }
    }
    return true;
}

// ── CRUD ──────────────────────────────────────────────────────────────────────

bool ProfileManager::createProfile(const QString &name, bool copyFromActive)
{
    m_lastError.clear();
    refresh();

    if (!nameIsValid(name)) {
        m_lastError = QStringLiteral("Neplatný název profilu.");
        return false;
    }
    if (sharesDirectory(name)) {
        m_lastError = QStringLiteral("Profil s tímto názvem již existuje.");
        return false;
    }

    const QString dir = profileDir(name);
    if (!QDir().mkpath(dir)) {
        m_lastError = QStringLiteral("Nelze vytvořit adresář profilu.");
        return false;
    }

    if (copyFromActive && !m_activeProfile.isEmpty()) {
        if (!copyDir(profileDir(m_activeProfile), dir)) {
            m_lastError = QStringLiteral("Nelze zkopírovat data z aktivního profilu.");
            return false;
        }
    }

    m_profiles.append(name);
    save();
    return true;
}

bool ProfileManager::renameProfile(const QString &oldName, const QString &newName)
{
    m_lastError.clear();
    refresh();

    if (!m_profiles.contains(oldName)) {
        m_lastError = QStringLiteral("Profil neexistuje.");
        return false;
    }
    if (oldName == newName) {
        return true;
    }
    if (!nameIsValid(newName)) {
        m_lastError = QStringLiteral("Neplatný název profilu.");
        return false;
    }
    // Kolize vzniklá ve starší verzi: přejmenování složky by vzalo data i
    // druhému profilu.
    if (sharesDirectory(oldName, oldName)) {
        m_lastError = QStringLiteral("Profil sdílí složku s jiným profilem lišícím se jen "
                                     "velikostí písmen, přejmenovat ho nelze.");
        return false;
    }
    if (sharesDirectory(newName, oldName)) {
        m_lastError = QStringLiteral("Profil s tímto názvem již existuje.");
        return false;
    }

    if (usedElsewhere(oldName)) {
        m_lastError = QStringLiteral("Profil právě používá jiné spuštěné okno aplikace.");
        return false;
    }

    const QString oldDir = m_profilesDir + QStringLiteral("/") + oldName;
    const QString newDir = m_profilesDir + QStringLiteral("/") + newName;
    if (QDir(oldDir).exists()) {
        if (!QDir().rename(oldDir, newDir)) {
            m_lastError = QStringLiteral("Nelze přejmenovat adresář profilu.");
            return false;
        }
    } else {
        QDir().mkpath(newDir);
    }

    const int idx = m_profiles.indexOf(oldName);
    m_profiles[idx] = newName;
    if (m_startupProfile == oldName) {
        m_startupProfile = newName;
    }
    if (m_activeProfile == oldName) {
        m_activeProfile = newName;
    }
    save();
    return true;
}

bool ProfileManager::deleteProfile(const QString &name)
{
    m_lastError.clear();
    refresh();

    if (m_profiles.size() == 1) {
        m_lastError = QStringLiteral("Nelze smazat poslední profil.");
        return false;
    }
    if (!m_profiles.contains(name)) {
        m_lastError = QStringLiteral("Profil neexistuje.");
        return false;
    }

    if (usedElsewhere(name)) {
        m_lastError = QStringLiteral("Profil právě používá jiné spuštěné okno aplikace.");
        return false;
    }

    const QString dir = m_profilesDir + QStringLiteral("/") + name;
    if (!isPathInsideProfilesDir(dir)) {
        m_lastError = QStringLiteral("Neplatná cesta profilu — smazání zrušeno.");
        return false;
    }
    // Kolize vzniklá ve starší verzi: adresář patří i jinému profilu — jen
    // odebrat ze seznamu.
    // Nesmazaná data by zdědil nový profil se stejným názvem.
    if (!sharesDirectory(name, name) && !QDir(dir).removeRecursively()) {
        m_lastError = QStringLiteral("Data profilu se nepodařilo smazat celá.");
        return false;
    }

    m_profiles.removeAll(name);

    if (m_activeProfile == name) {
        m_activeProfile = m_profiles.first();
        QDir().mkpath(profileDir(m_activeProfile));
    }
    save();
    return true;
}

bool ProfileManager::duplicateProfile(const QString &srcName, const QString &newName)
{
    m_lastError.clear();
    refresh();

    if (!m_profiles.contains(srcName)) {
        m_lastError = QStringLiteral("Zdrojový profil neexistuje.");
        return false;
    }
    if (!nameIsValid(newName)) {
        m_lastError = QStringLiteral("Neplatný název profilu.");
        return false;
    }
    if (sharesDirectory(newName)) {
        m_lastError = QStringLiteral("Profil s tímto názvem již existuje.");
        return false;
    }

    const QString dst = profileDir(newName);
    QDir().mkpath(dst);
    if (!copyDir(profileDir(srcName), dst)) {
        m_lastError = QStringLiteral("Nelze zkopírovat data profilu.");
        return false;
    }

    m_profiles.append(newName);
    save();
    return true;
}

bool ProfileManager::setActiveProfile(const QString &name)
{
    refresh();
    if (!m_profiles.contains(name)) {
        return false;   // smazalo ho jiné okno aplikace
    }
    m_activeProfile = name;
    QDir().mkpath(profileDir(m_activeProfile));
    markInUse();
    save();
    return true;
}

void ProfileManager::setStartupMode(StartupMode mode)
{
    refresh();
    m_startupMode = mode;
    save();
}

void ProfileManager::setStartupProfile(const QString &name)
{
    refresh();
    m_startupProfile = name;
    save();
}

} // namespace pictureviewer
