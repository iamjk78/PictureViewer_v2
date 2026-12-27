#pragma once
#include <QLockFile>
#include <QString>
#include <QStringList>

#include <memory>

namespace pictureviewer {

class ProfileManager {
public:
    explicit ProfileManager(const QString &appConfigDir);

    enum class StartupMode { RememberLast, FixedProfile };

    // Přístup k profilům
    QStringList profiles() const;
    QString activeProfile() const;

    // Cesty pro aktivní nebo konkrétní profil
    QString configPath(const QString &profileName) const;
    QString dbPath(const QString &profileName) const;
    QString profileDir(const QString &profileName) const;

    // CRUD
    bool createProfile(const QString &name, bool copyFromActive = false);
    bool renameProfile(const QString &oldName, const QString &newName);
    bool deleteProfile(const QString &name);   // selže pokud je jediný
    bool duplicateProfile(const QString &srcName, const QString &newName);
    // false = profil už neexistuje.
    bool setActiveProfile(const QString &name);

    // Nastavení spuštění
    StartupMode startupMode() const { return m_startupMode; }
    QString startupProfile() const  { return m_startupProfile; }
    void setStartupMode(StartupMode mode);
    void setStartupProfile(const QString &name);

    QString lastError() const { return m_lastError; }

    // Veřejné kvůli předběžné validaci v dialogu správy profilů (a testům) —
    // název jde přímo do cesty adresáře profilu, viz implementace.
    bool nameIsValid(const QString &name) const;

    // Migrace ze staré ploché struktury (config.ini + categories.db → profiles/Výchozí/)
    void migrateIfNeeded();

    static constexpr const char *kDefaultProfileName = "Výchozí";

private:
    void load();
    void save();
    // Převezme z disku změny jiných spuštěných instancí.
    void refresh();
    // Značka „tento proces profil používá“ — jiná instance ho nesmaže ani nepřejmenuje.
    void markInUse();
    bool usedElsewhere(const QString &name) const;
    bool isPathInsideProfilesDir(const QString &path) const;
    // Patří jiný profil (než except) na stejný adresář? Disky ve Windows i macOS
    // nerozlišují velikost písmen ani skládání diakritiky.
    bool sharesDirectory(const QString &name, const QString &except = {}) const;
    bool copyDir(const QString &src, const QString &dst) const;

    QString     m_appConfigDir;
    QString     m_profilesIniPath;
    QString     m_profilesDir;
    QString     m_activeProfile;
    QStringList m_profiles;
    QString     m_lastError;
    StartupMode m_startupMode   = StartupMode::RememberLast;
    QString     m_startupProfile;
    std::unique_ptr<QLockFile> m_usage;
};

} // namespace pictureviewer
