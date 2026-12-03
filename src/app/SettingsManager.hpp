#pragma once

#include <functional>
#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QSize>
#include <QString>
#include <QStringList>

class QSettings;

namespace pictureviewer {

// Tlačítko rychlého přesunu do konkrétní složky (toolbar Přesun).
struct MoveButtonInfo {
    int id;
    QString name;
    QString color;    // hex, např. "#4ECDC4"
    QString folder;   // absolutní cesta k cílové složce
};

class SettingsManager
{
public:
    SettingsManager();
    // Pro profily: explicitní cesta k config.ini + název profilu.
    // profileName se připojí jako podsložka k effectiveThumbnailCacheDir(),
    // takže každý profil má vlastní cache miniatur.
    explicit SettingsManager(const QString &configFilePath,
                             const QString &profileName = QString());
    ~SettingsManager();

    // Returns the absolute path to config.ini (useful for diagnostics).
    static QString configFilePath();

    // ── General ──────────────────────────────────────────────────────────────
    QString lastFolder() const;
    bool rememberLastFolder() const;
    void clearLastFolder();
    void setLastFolder(const QString &folderPath);
    void setRememberLastFolder(bool enabled);

    // ── Updates ──────────────────────────────────────────────────────────────
    int updateCheckDelayMinutes() const;
    int updateCheckIntervalDays() const;
    QDateTime lastUpdateCheck() const;
    QString skippedUpdateVersion() const;
    void setUpdateCheckDelayMinutes(int minutes);
    void setUpdateCheckIntervalDays(int days);
    void setLastUpdateCheck(const QDateTime &dt);
    void setSkippedUpdateVersion(const QString &version);

    // ── File Handling ────────────────────────────────────────────────────────
    bool enableDeleteImage() const;
    void setEnableDeleteImage(bool enabled);
    bool enableMoveToDelete() const;
    void setEnableMoveToDelete(bool enabled);
    bool askConfirmationDelete() const;
    void setAskConfirmationDelete(bool enabled);
    // Při přesunu/smazání souboru přesunout/smazat i párové soubory (obrázek/video)
    // se stejným názvem ve stejné složce. Per-profil.
    bool moveCompanionFiles() const;
    void setMoveCompanionFiles(bool enabled);

    // ── Video Settings ───────────────────────────────────────────────────────
    // Hlasitost videa v rozsahu 0–100 (default 50).
    int videoVolume() const;
    void setVideoVolume(int volume);

    // ── Processing Settings ───────────────────────────────────────────────────
    bool enableImages() const;
    void setEnableImages(bool enabled);
    bool enableVideos() const;
    void setEnableVideos(bool enabled);

    // ── PDF Settings ─────────────────────────────────────────────────────────
    bool enablePdfProcessing() const;
    void setEnablePdfProcessing(bool enabled);

    // Typy dokumentů (id viz documentTypes()); výchozí je všechno zapnuté.
    bool documentTypeEnabled(const QString &id) const;
    void setDocumentTypeEnabled(const QString &id, bool enabled);
    QStringList enabledDocumentExtensions() const;

    // ── UI Settings ──────────────────────────────────────────────────────────
    // Layout values: "classic", "filmstrip", "immersive", "gallery", "pro"
    QString uiLayout() const;
    void setUiLayout(const QString &layout);

    // Výchozí přizpůsobení statického obrázku oknu při jeho načtení (ruční zoom/
    // mezerník to dočasně přebijí, dokud se nenačte další soubor).
    bool shrinkToFitEnabled() const;
    void setShrinkToFitEnabled(bool enabled);
    bool zoomToFitEnabled() const;
    void setZoomToFitEnabled(bool enabled);

    // ── Řazení souborů ───────────────────────────────────────────────────────
    // sortKey: 0 = název, 1 = datum, 2 = velikost (odpovídá ImageCatalog::SortKey)
    int sortKey() const;
    void setSortKey(int key);
    bool sortAscending() const;
    void setSortAscending(bool ascending);

    // ── Oblíbené složky ──────────────────────────────────────────────────────
    // Max 10 složek. addFavoriteFolder vrátí false pokud je dosažen limit.
    QStringList favoriteFolders() const;
    QStringList favoriteFolderColors() const;
    bool addFavoriteFolder(const QString &folderPath, const QString &colorHex = QString());
    void removeFavoriteFolder(const QString &folderPath);
    bool isFavoriteFolder(const QString &folderPath) const;
    void setFavoriteFolderColor(const QString &folderPath, const QString &colorHex);

    // ── Oblíbené toolbar ─────────────────────────────────────────────────────
    bool favoritesToolbarVisible() const;
    void setFavoritesToolbarVisible(bool visible);

    // ── Kategorie toolbar ────────────────────────────────────────────────────
    // Pamatovat si, zda byl kategoriální toolbar viditelný při posledním vypnutí
    bool categoriesToolbarVisible() const;
    void setCategoriesToolbarVisible(bool visible);

    // ── Přesun do složky (Move buttons) ──────────────────────────────────────
    // Tlačítka jsou per-profil (uložena v config.ini aktivního profilu).
    QList<MoveButtonInfo> moveButtons() const;
    // Vrátí id nového tlačítka, nebo -1 při chybě (prázdný název/složka).
    int addMoveButton(const QString &name, const QString &folder, const QString &colorHex = QString());
    bool renameMoveButton(int id, const QString &newName);
    bool setMoveButtonColor(int id, const QString &colorHex);
    bool setMoveButtonFolder(int id, const QString &folder);
    bool removeMoveButton(int id);

    bool moveToolbarVisible() const;
    void setMoveToolbarVisible(bool visible);

    // ── Navigace mezi složkami toolbar ───────────────────────────────────────
    bool navigationToolbarVisible() const;
    void setNavigationToolbarVisible(bool visible);

    // ── Připnutí toolbaru pro fullscreen ─────────────────────────────────────
    // toolbarId: "main", "favorites", "categories", "move", "folderNav", "pdf".
    bool toolbarPinnedFullscreen(const QString &toolbarId) const;
    void setToolbarPinnedFullscreen(const QString &toolbarId, bool pinned);

    // ── Settings version ─────────────────────────────────────────────────────
    // Zvyšte kCurrentSettingsVersion při každé změně formátu nastavení
    // a přidejte migraci do SettingsManager konstruktoru.
    static constexpr int kCurrentSettingsVersion = 3;
    int settingsVersion() const;

    // ── Window geometry ───────────────────────────────────────────────────────
    QByteArray windowGeometry() const;
    void setWindowGeometry(const QByteArray &geometry);
    // Stav doků a toolbarů (QMainWindow::saveState / restoreState).
    QByteArray windowState() const;
    void setWindowState(const QByteArray &state);
    QSize savedScreenSize() const;
    void setSavedScreenSize(const QSize &size);

    // ── Persistence ──────────────────────────────────────────────────────────
    // Explicitly flush settings to disk (QSettings caches changes in memory)
    void syncToDisk() const;

    // ── Thumbnail Cache ──────────────────────────────────────────────────────
    bool thumbnailCacheEnabled() const;
    void setThumbnailCacheEnabled(bool enabled);
    // Uživatelem zvolený kořen cache (prázdné = systémový cache adresář)
    QString thumbnailCacheRoot() const;
    void setThumbnailCacheRoot(const QString &path);
    // Skutečný adresář s miniaturami: <kořen>/PictureViewerThumbs.
    // Podsložka záměrně — mazání cache nikdy nesmaže uživatelský adresář.
    QString effectiveThumbnailCacheDir() const;

private:
    void storeMoveButtons(const QList<MoveButtonInfo> &buttons);
    bool updateMoveButton(int id, const std::function<void(MoveButtonInfo &)> &change);
    QSettings *m_settings;
    QString    m_profileName;
};

} // namespace pictureviewer
