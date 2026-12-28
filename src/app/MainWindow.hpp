#pragma once

#include "core/FileStampIndex.hpp"
#include "app/ProfileManager.hpp"
#include "app/ToolbarStyle.hpp"
#include "core/CompanionFinder.hpp"
#include "core/ContentState.hpp"
#include "core/FolderNavigator.hpp"
#include "core/ImageCatalog.hpp"


#include "app/ThumbnailPanel.hpp"
#include <atomic>
#include <memory>

#include <QHash>
#include <QPointer>
#include <QSet>
#include <QKeyEvent>
#include <QLabel>
#include <QMainWindow>
#include <QRect>
#include <QStringList>
#include <QUrl>

#include <functional>
#include <memory>

class QAction;
class QActionGroup;
class QDockWidget;
class QCheckBox;
class QDragEnterEvent;
class QDropEvent;
class QGraphicsColorizeEffect;
class QMenu;
class QProgressBar;
class QProgressDialog;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QToolBar;
class QToolButton;

namespace pictureviewer {

class CategoryManager;
class DocumentView;
class ImageLoader;
class OfficeConverter;
class CloudDownloader;
class ImageView;
class FolderScanWorker;
class MetadataPanel;
class SettingsManager;
class SlideshowController;
class UpdateChecker;
class VideoPlayer;
class VideoThumbnailWorker;
struct MoveButtonInfo;

// Nastaví příznak na dobu platnosti objektu (i při výjimce / předčasném návratu).
struct ScopedFlag
{
    bool &flag;
    explicit ScopedFlag(bool &f) : flag(f) { flag = true; }
    ~ScopedFlag() { flag = false; }
    ScopedFlag(const ScopedFlag &) = delete;
    ScopedFlag &operator=(const ScopedFlag &) = delete;
};

// Popisek stavového řádku, který hlásí každý nový text (překryvné hlášení,
// úvodní nápověda, tlačítko ▼).
class StatusLabel : public QLabel
{
public:
    using QLabel::QLabel;

    std::function<void(const QString &)> onText;

    void setText(const QString &text)
    {
        QLabel::setText(text);
        if (onText) {
            onText(text);
        }
    }
};

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    // Přepínatelná rozložení UI (Nastavení → Vzhled aplikace)
    enum class UiLayout { Classic, Filmstrip, Immersive, Gallery, Pro };

    // Undo historie přesunů/mazání se ukládá po SKUPINÁCH: jedna skupina =
    // jedna uživatelská akce (aktivní soubor + jeho párové soubory). Undo vrací
    // celou skupinu jedním krokem. Pár = {cílová cesta, původní cesta}.
    using FileMovePair = QPair<QString, QString>;
    struct MoveGroup : QList<FileMovePair>
    {
        int sequence = 0;   // pořadí akce napříč oběma historiemi (viz onUndoLast)
    };

    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // Called when a file is opened from macOS Finder or command line
    void openFile(const QString &filePath);

    // true, pokud se při zavírání okna nepodařilo do limitu zastavit vlákna na
    // pozadí (typicky zaseknutá v síťovém čtení, které nejde přerušit). Aplikace
    // pak po návratu z event loopu skončí natvrdo, ne až po desítkách sekund.
    bool shutdownTimedOut() const { return m_shutdownTimedOut; }

    // Jen pro testy: přebije časový limit obnovy poslední složky a umožní
    // nahradit sondu (např. o uměle pomalou). Platí pro okna vytvořená PO
    // volání; prázdná sonda + limit 0 vrací výchozí chování.
    static void setRestoreHooksForTesting(int timeoutMs,
                                          std::function<void(const QString &)> probe);

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void changeEvent(QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private slots:
    void openFolderDialog();
    void openFileDialog();
    void onRememberLastFolderToggled(bool checked);
    void onEnableDeleteImageToggled(bool checked);
    void onEnableMoveToDeleteToggled(bool checked);
    void onAskConfirmationToggled(bool checked);
    void onEnablePdfProcessingToggled(bool checked);
    void onOfficeConverted(const QString &sourcePath, const QString &pdfPath);
    void onOfficeConversionFailed(const QString &sourcePath, const QString &error);
    void onEnableImagesToggled(bool checked);
    void onEnableVideosToggled(bool checked);
    void onRotateLeft();
    void onRotateRight();
    void onScanProgress(int generation, const QStringList &newPaths);
    void onScanComplete(int generation, const QStringList &paths);
    void onScanError(int generation, const QString &error);
    void onScanFinished(int generation);
    void onSubfoldersFound(int generation, const QStringList &names);
    void showPreviousImage();
    void showNextImage();
    void toggleSlideshow();
    void toggleFullscreen();
    void deleteOrMoveCurrentImage();
    void deleteImageToTrash(const QStringList &activeFiles);
    void moveImageToDeleteFolder(const QStringList &activeFiles);
    void renameCurrentImage();
    void onDeleteFolder();
    // Smaže CELOU aktuálně otevřenou složku (do koše) — jiná akce než
    // onDeleteFolder(), který maže jen interní podsložku "Delete". Je-li
    // složka prázdná (žádný soubor nikde v podstromu), smaže bez dotazu;
    // jinak zobrazí seznam obsahu a vyžádá potvrzení. Po smazání otevře
    // následující/předchozí sourozeneckou složku, jinak nadřazenou.
    void onDeleteCurrentFolder();
    void onImageDecoded(const QString &path, const QImage &image);
    void onPlayVideo();
    void onVideoStopped();
    // Tiše zastaví video, pokud právě běží. Vrací true, když běželo —
    // jediné místo pro „uvolni soubor před manipulací" logiku.
    bool stopVideoIfPlaying();
    // Windows: zobrazené PDF (QPdfDocument) a animovaný GIF (QMovie) drží soubor
    // otevřený bez FILE_SHARE_DELETE, takže ho nejde smazat, přesunout ani
    // přejmenovat. Před souborovou operací se proto uvolní. Vrací true, pokud
    // se zobrazení vyprázdnilo (volající ho po operaci znovu zobrazí).
    bool releaseDisplayedDocument();
    // Zastaví slideshow, pokud právě běží, a vrátí tlačítko/ikonu do klidového
    // stavu — samotné SlideshowController::stop() ikonu nepřepíná.
    void stopSlideshowIfRunning();
    void showImageContextMenu(const QPoint &globalPos);
    void onScreenshotCapture();   // zachytit výřez obrazovky a zobrazit ho v aplikaci

private:
    void cancelAllWorkers();   // cancel + disconnect every background task
    void loadFolder(const QString &requestedFolder);
    // Přeruší načítání složky (Esc / tlačítko Zrušit). Už načtené soubory
    // zůstanou zobrazené; seznam je pak neúplný a nesetříděný (F5 načte znovu).
    void cancelScan();
    // Společný úklid skenu, který neskončil výpisem.
    void resetScan();
    // Přerušený sken, jehož část už je v seznamu.
    void endPartialScan();
    // Sken, který ještě nic neukázal: návrat k seznamu a souboru před ním.
    void abandonScan(const QString &status);
    // Neuložené úpravy patří souboru, který v novém seznamu nebude.
    bool scanWouldDropEdits(const QStringList &listed) const;
    void hideScanProgress();
    void reloadCurrentFolder();   // znovu naskenovat (po změně řazení), zachovat obrázek
    void applyUiLayout(UiLayout layout);
    static UiLayout uiLayoutFromString(const QString &name);
    void displayPathEarly(const QString &path);   // zobrazení souboru před koncem skenu
    void prefetchNeighbors();
    void enterGalleryGrid();
    void leaveGalleryGrid();
    void showGalleryGrid();
    void setupOverlayToolbar();
    void positionOverlayToolbar();
    void showOverlayToolbar();
    void enterFullscreen();
    void exitFullscreen();
    // Obnoví poslední otevřenou složku — ale jen v časovém limitu
    // (kRestoreLastFolderTimeoutMs). Pomalé/síťové úložiště by jinak
    // zdrželo start aplikace o desítky sekund; po vypršení limitu se obnova
    // zruší a aplikace zůstane bez složky (nastavení "zapamatovat složku"
    // i uložená cesta zůstávají — uživatel ji otevře ručně).
    void restoreLastFolder();
    void startRestoreLoad(const QString &folder);
    void onRestoreTimeout();
    // Bez dotazu na neuložené úpravy; akce uživatele jdou přes navigateTo().
    void showImage(int index);
    // Přechod na soubor na přání uživatele: zeptá se na neuložené úpravy.
    void navigateTo(int index);
    // Zobrazení z výpisu složky: snímek obrazovky a úpravy souboru editedPath zůstanou.
    // Zachová i výběr více náhledů (selection, jinak ten současný).
    void showScannedImage(int index, const QString &editedPath, const QStringList &selection = {});
    void updateStatus(const QString &path);
    void onImageChangedOnDisk(const QString &path);
    // Nastaví m_scanRunning a dá vědět částem, které soupeří o síť (prefetch, zahřívání).
    void setScanRunning(bool running);
    void onWarmupProgress(const ThumbnailPanel::WarmupProgress &progress);
    void setupDock();
    // panelToggles: přepínače panelů z hlavní lišty v pořadí oblíbené, štítky,
    // přesun, navigace.
    void setupMenu(const QList<QAction *> &panelToggles);
    void setupThumbnailCacheMenu(QMenu *settingsMenu);
#ifdef Q_OS_MACOS
    void showDefaultAppsDialog();
#endif
    void clearThumbnailCache(QAction *clearAction);
    void startStartupCleanups();
    void copyShownImage();
    void zoomShownContent(bool zoomIn);
    void setupStatusBar();
    void setupToolbar();
    // Přidá na pravý konec toolbaru přepínatelné tlačítko špendlíku — je-li
    // aktivní, toolbar zůstane viditelný i v režimu celé obrazovky (enterFullscreen()
    // jej nemá skrýt). Stav se ukládá per-profil (toolbarId = klíč v SettingsManager).
    // Volat jako VŮBEC POSLEDNÍ akci přidanou do daného toolbaru (u m_mainToolbar
    // až po všech setup*Toolbar() voláních, protože ty do něj ještě přidávají
    // své přepínací akce).
    // buttonSize výchozí = kMainToolbarIconSize (ToolbarStyle.hpp); hlavní
    // toolbar si ho předává explicitně, sekundární používají tuto hodnotu.
    void addFullscreenPinAction(QToolBar *toolbar, const QString &toolbarId,
                                int buttonSize = kMainToolbarIconSize);
    // count = kolik souborů se maže — dialog u hromadného mazání musí říct
    // počet, jinak by tvrdil "tento obrázek" a uživatel by netušil, že jde o výběr.
    bool showDeleteConfirmationDialog(int count = 1);
    // Soubory, na které se akce (smazat / přesunout) vztahuje: výběr 2+ náhledů,
    // jinak aktuálně zobrazený soubor.
    QStringList selectedOrCurrentFiles() const;
    // Odebere soubor ze seznamu i panelu náhledů. showNext=false odloží
    // zobrazení dalšího souboru na volajícího (hromadné operace tak nedekódují
    // obrázek po každém odebrání) — volající pak zavolá showCurrentAfterRemoval().
    void removeImageFromList(int index, bool showNext = true);
    // Zobrazí soubor na (zaokrouhleném) indexu po sérii removeImageFromList(…, false).
    // editedPath: upravený soubor, o který šlo (viz editedFileIn) — zůstal-li
    // v seznamu, úpravy se nezahodí.
    void showCurrentAfterRemoval(int anchorIndex, const QString &editedPath);
    // Zobrazený soubor, pokud má neuložené úpravy a je mezi files.
    QString editedFileIn(const QStringList &files) const;
    struct BatchResult {
        int done = 0;
        QStringList failed;   // jména souborů
        bool canceled = false;
    };
    // Provede operaci s jedním souborem sady a zapíše výsledek (odebrání ze seznamu, počty).
    using ApplyToFile = std::function<void(const QString &path, const std::function<bool()> &operation)>;
    // Zpracuje sadu (soubor a jeho páry); false = ukončit celou dávku.
    using ProcessFileSet = std::function<bool(const QStringList &set, const ApplyToFile &apply)>;
    // Společná kostra hromadného mazání a přesunu: průběh se zrušením, páry,
    // odebírání ze seznamu a zobrazení dalšího souboru.
    // skipSetOfMissingFile: chybí-li na disku vybraný soubor, nechat být i jeho páry.
    BatchResult runFileBatch(const QStringList &files, const QString &title, const QString &verb,
                             bool skipSetOfMissingFile, const ProcessFileSet &processSet);
    // done bez tečky; doplní nepovedené soubory (jménem jen první) a přerušení.
    static QString batchResultText(const QString &done, const QStringList &failed, bool canceled);
    void updateConfirmationActionState();
    void disableImageBrowsing();
    void enableImageBrowsing();
    bool deleteFolderExists() const;
    void updateFavoritesMenu();   // obnovit menu oblíbených složek

    // ── Profily ────────────────────────────────────────────────────────────────
    void setupProfileMenu(QMenu *parentMenu);
    void switchProfile(const QString &profileName);
    void refreshProfileMenu();
    void manageProfiles();
    void showProfileStartupSettings();

    // ── Aktualizace ─────────────────────────────────────────────────────────
    void setupUpdateChecker();
    void scheduleStartupUpdateCheck();
    void onInstallerReady();
    void onUpdateAvailable(const QString &version, const QString &notes,
                           const QUrl &releasePageUrl, const QUrl &installerUrl,
                           const QUrl &checksumsUrl, const QString &installerName,
                           bool silent);
    UpdateChecker *m_updateChecker = nullptr;
    // Vytvoří ProfileManager, provede migraci a vrátí SettingsManager pro aktivní
    // profil. Volá se z member-initializer listu (proto vrací pointer).
    std::unique_ptr<SettingsManager> createProfileAndSettings();
    QMenu *m_profileMenu = nullptr;

    // ── Oblíbené složky toolbar ──────────────────────────────────────────────
    void setupFavoritesToolbar();          // vytvořit toolbar pro oblíbené složky
    void refreshFavoriteButtons();         // znovu vytvořit tlačítka oblíbených
    void onAddCurrentFolderToFavorites();  // přidat aktuální složku do oblíbených
    void onFavoriteRemove(const QString &folderPath);  // odebrat složku z oblíbených
    QString pickRandomUnusedFavoriteColor() const;     // vybrat barvu pro novou oblíbenou

    // ── PDF toolbar ──────────────────────────────────────────────────────────
    void setupPdfToolbar();
    void updatePdfToolbarVisibility(bool isPdf);
    void onPdfGoToPage();
    void onPdfScreenshot();

    // ── Kategorie ────────────────────────────────────────────────────────────
    void setupCategoriesToolbar();         // vytvořit toolbar pro kategorie
    void refreshCategoryButtons();         // znovu vytvořit tlačítka pro přiřazení
    void onCategoryButtonToggled(int categoryId);  // toggle přiřazení kategorie
    void updateCategoryButtonStates();     // aktualizovat stavy tlačítek podle obrázku
    void updateCategoryFilterButtons();    // znovu vytvořit tlačítka pro filtrování
    void onCategoryFilterToggled(int categoryId);  // toggle filtr kategorie
    void clearFilters();                  // vyčistit filtr
    void onCategoryRemoveAll();            // smazat všechny kategorie z obrázku
    void onCategoryFilterChanged();        // filtrování podle vybraných kategorií
    void onCategoryRename(int categoryId); // přejmenovat kategorii
    void onCategoryChangeColor(int categoryId); // změnit barvu kategorie
    void onCategoryDelete(int categoryId); // smazat kategorii

    // ── Přesun do složky (Move toolbar) ──────────────────────────────────────
    void setupMoveToolbar();
    void refreshMoveButtons();
    void onMoveButtonAdd();
    void onMoveButtonClicked(int moveButtonId);
    void onMoveButtonRename(int moveButtonId);
    void onMoveButtonChangeColor(int moveButtonId);
    void onMoveButtonChangeFolder(int moveButtonId);
    void onMoveButtonDelete(int moveButtonId);
    // Zjistí cílové cesty pro CELOU skupinu souborů (aktivní soubor + jeho páry)
    // v cílové složce tlačítka. Pokud kterýkoli z nich koliduje se stávajícím
    // souborem (i jen jeden z párů, klidně bez aktivního), zobrazí se JEDEN
    // konfliktní dialog za celou skupinu — buď se přejmenují všechny naráz
    // (stejný základ jména, vlastní přípona), nebo se akce zcela zruší. Žádné
    // další dotazy per-soubor. cancelled=true → nic se nemá přesouvat, vrací {}.
    // isBatch: true, když uživatel vybral víc souborů najednou — dialog pak
    // nabídne i "Zrušit vše" pro přerušení celé zbývající fronty (abortBatch=true).
    QStringList resolveGroupTargetPaths(const QStringList &filesInAction,
                                        const QString &targetFolder, bool isBatch,
                                        bool &cancelled, bool &abortBatch);
    // Provede samotný přesun (rename+retry) na už vyřešenou cílovou cestu
    // (viz resolveGroupTargetPaths). Úspěšný přesun zapíše do `group` (kvůli
    // skupinovému undo); vrací true při úspěchu.
    bool performSingleMove(const QString &filePath, const QString &targetPath, MoveGroup &group);
    void onUndoMove();
    void updateMoveUndoButtonState();
    // Nabídka Úpravy a Ctrl/⌘Z: vrátí neuložené úpravy obrázku, jinak poslední
    // akci, ať to byl přesun, nebo Delete.
    void onUndoLast();
    bool undoRevertsEdits() const;
    void updateUndoActionState();
    QAction *m_undoAction = nullptr;
    int m_lastUndoSequence = 0;
    QString pickRandomUnusedMoveColor() const;

    // Párové soubory (obrázek/video se stejným názvem). Vrátí seznam souborů,
    // se kterými se má akce provést (aktivní první + zvolené páry). cancelled=true,
    // pokud uživatel u 2+ párů zvolil Storno. Když je volba vypnutá nebo 0 párů,
    // vrátí jen {activeFile}. verb = "přesunout" / "smazat" pro text dialogu.
    // index: hotový index párů z paměti (viz CompanionIndex) — hromadné operace
    // ho sestaví jednou pro celou dávku. Bez něj se index sestaví z aktuálního
    // seznamu, je-li důvěryhodně úplný, jinak se páry hledají na disku.
    QStringList resolveCompanionSet(const QString &activeFile, const QString &verb,
                                    bool &cancelled, const CompanionIndex *index = nullptr,
                                    QSet<QString> *handled = nullptr);
    // Seznam souborů v aplikaci je úplný a aktuální natolik, že se z něj dají
    // brát páry bez dotazů na úložiště (viz CompanionIndex).
    bool companionListIsComplete(const QString &file) const;
    // Složka se ještě načítá — hromadná operace poběží nad neúplným seznamem a
    // soupeří se skenem o stejné spojení. Zeptá se, jestli přesto pokračovat.
    bool confirmBatchWhileLoading(const QString &verb, int count);
    bool m_scanRunning = false;              // sken složky ještě neskončil
    void onMoveCompanionToggled(bool checked);

    // Vrátí poslední skupinu z dané undo historie zpět na původní umístění
    // (sdíleno mezi ↩ Přesun a ♻ recyklace z Delete — logika je identická).
    // Nic nedělá, je-li historie prázdná; skupinu z historie odebere vždy,
    // kromě případu obsazeného původního umístění (pak ji ponechá k opakování).
    void undoLastGroup(QList<MoveGroup> &history, const QString &notFoundMessage);

    // ── Navigace mezi složkami (Folder nav toolbar) ──────────────────────────
    enum class FolderNavDirection { Left, Right, Up, Down };
    void setupFolderNavToolbar();
    void onToggleFolderNavToolbar();
    // Přepočítá stav všech čtyř tlačítek pro aktuální složku — jen pokud je
    // toolbar viditelný. Synchronně na hlavním vlákně (viz komentář u
    // implementace — čtení jmen podsložek i po síti je levné). Aktualizuje jen
    // ZOBRAZENÍ tlačítek (název/počet) — není zdrojem pravdy pro navigaci, ta
    // se vždy přepočítá čerstvě až v okamžiku kliknutí.
    void refreshFolderNavData();
    // Při kliknutí vždy nejdřív znovu zjistí aktuální stav adresářové
    // struktury (rychlé synchronní čtení) a teprve s čerstvým výsledkem
    // naviguje — tlačítko tak nikdy nepoužije zastaralou (např. mezitím
    // smazanou) cestu.
    void onFolderNavClicked(FolderNavDirection direction);
    void updateFolderNavButton(QPushButton *button, const QString &arrow, const FolderNavResult &result, bool loading);

    QToolBar *m_folderNavToolbar = nullptr;
    QPushButton *m_folderNavLeftButton = nullptr;
    QPushButton *m_folderNavRightButton = nullptr;
    QPushButton *m_folderNavUpButton = nullptr;
    QPushButton *m_folderNavDownButton = nullptr;

    // Jednorázová mezipaměť: klik na ◀/▶ i smazání celé složky (padne-li
    // volba na souseda) čtou obsah rodičovské složky PŘED přechodem na cíl a
    // loadFolder() na cíli hned poté spustí refreshFolderNavData() se
    // STEJNÝM rodičem — bez téhle mezipaměti by se na síťovém disku stejná
    // složka četla dvakrát. Ukládá se jen SEZNAM JMEN (výsledek I/O), NIKDY
    // hotový "před/po" výsledek — ten závisí na POZICI konkrétní složky
    // v seznamu, která se po přechodu na jiného souseda liší (viz
    // FolderNavigator::siblingsFromParentListing()). Platí jen do
    // nejbližšího refreshFolderNavData() (ten ji vždy spotřebuje/zneplatní);
    // m_cachedSiblingsParent prázdné = žádná platná mezipaměť. Neplatí jako
    // obecný zdroj pravdy — tím zůstává vždy čerstvé čtení při skutečném
    // kliknutí (viz onFolderNavClicked()).
    QString m_cachedSiblingsParent;
    QStringList m_cachedParentSubfolderNames;

    // Podsložky z posledního výpisu skenu — ▼ si otevřenou složku nečte sám.
    void refreshFolderNavDownButton();
    QStringList m_subfolderNames;
    QString m_subfolderNamesFolder;
    int m_subfolderNamesGeneration = -1;
    bool m_folderNavDownPending = false;   // ▼ čeká na výpis běžícího skenu

    // ── Postupné načítání složky ─────────────────────────────────────────
    // Soubory přicházejí po dávkách (viz FolderScanWorker::scanProgress).
    bool m_scanStreamed = false;        // v seznamu už je aspoň jedna dávka nové složky
    QStringList m_heldScanPaths;        // dávky, které čekají kvůli neuloženým úpravám
    bool m_listIncomplete = false;      // sken seznamu byl přerušen
    QString m_scanAutoShownPath;          // soubor zobrazený automaticky z první (neseřazené) dávky
    bool m_scanRequestedLocated = false;  // požadovaný soubor už je napojený na seznam
    int m_scanStreamedCount = 0;        // kolik souborů zatím přišlo
    QSet<QString> m_removedDuringScan;            // smazané / přesunuté za běhu skenu
    QHash<QString, QString> m_renamedDuringScan;  // přejmenované za běhu skenu (starý → nový)
    QString m_reloadedPath;              // soubor zobrazený už během načítání jeho složky (F5, otevření souboru)
    int m_indexBeforeScan = -1;          // m_currentIndex před displayPathEarly (pro zrušení skenu)
    QString m_folderBeforeScan;         // pro návrat při zrušení před první dávkou
    QWidget *m_scanProgressWidget = nullptr;   // "Načítám složku… N souborů [Zrušit]"
    QLabel *m_scanProgressLabel = nullptr;

    // ── Časový limit obnovy poslední složky po startu ────────────────────
    static constexpr int kRestoreLastFolderTimeoutMs = 5000;
    QTimer *m_restoreWatchdog = nullptr;
    // Zneplatňuje výsledek sondy, která doběhla po vypršení limitu (nebo po
    // novém pokusu o obnovu, např. při přepnutí profilu).
    int m_restoreToken = 0;
    bool m_restoreProbePending = false;
    // Generace skenu, který hlídá watchdog; -1 = žádný.
    int m_restoreScanGeneration = -1;

    QStringList m_imagePaths;     // obrázky po filtrování (pokud je filtr aktivní)
    QStringList m_unfilteredImagePaths;  // všechny obrázky bez filtru
    QString m_requestedFile;
    QString m_currentFolder;   // poslední načtená složka (pro reload při změně řazení)
    int m_currentIndex = -1;
    int m_lastPrefetchIndex = -1;   // pro detekci směru listování
    int m_scanGeneration = 0;
    QWidget *m_warmupWidget = nullptr;      // průběh ukládání miniatur do cache (status bar)
    QLabel *m_warmupLabel = nullptr;
    QProgressBar *m_warmupBar = nullptr;
    QSharedPointer<FileStampIndex> m_fileStamps;   // otisky souborů z posledního výpisu složky
    // Právě běží hromadná souborová operace (mazání / přesun). BatchProgress mezi
    // soubory volá processEvents(), takže by se sem mohly dostat další klávesy
    // a kliky — vnořená akce by pracovala s už zastaralým indexem a mohla by
    // zasáhnout jiný než vybraný soubor. Vstupy souborových akcí proto za běhu
    // dávky nic nedělají.
    bool m_batchRunning = false;
    QPointer<QProgressDialog> m_updateProgressDialog;   // dialog běžícího stahování aktualizace
    bool m_shutdownTimedOut = false;
    int m_statusToken = 0;   // zahazuje opožděná metadata z předchozího souboru
    // Totéž pro vlákno: metadata přeskočeného souboru se vůbec nečtou.
    std::shared_ptr<std::atomic<int>> m_latestStatus = std::make_shared<std::atomic<int>>(0);
    bool m_isFullscreen = false;
    // Geometrie okna před vstupem do fullscreenu — showNormal() po showFullScreen()
    // na macOS/Qt spolehlivě nevrací přesně stejnou pozici/velikost, proto se
    // ukládá a po exitFullscreen() se vynuceně obnoví.
    QRect m_geometryBeforeFullscreen;
    QByteArray m_savedGeometryBeforeFullscreen;   // pro uložení při zavření z celé obrazovky
    QByteArray m_savedStateBeforeFullscreen;
    contentstate::ContentKind m_kindBeforeVideo = contentstate::ContentKind::Image;   // co je pod videem z klávesy G
    bool m_maximizedBeforeFullscreen = false;
    bool m_shuttingDown = false;
    bool m_thumbnailDockWasVisible = true;   // stav panelu před vstupem do fullscreenu
    // Stav sekundárních toolbarů před vstupem do fullscreenu (viz enterFullscreen/exitFullscreen).
    bool m_favoritesToolbarWasVisible = false;
    bool m_categoriesToolbarWasVisible = false;
    bool m_moveToolbarWasVisible = false;
    bool m_folderNavToolbarWasVisible = false;
    QList<int> m_categoryFilterIds;   // vybrané kategorie pro filtrování
    QMap<int, QPushButton*> m_categoryButtons;  // mapa: categoryId → assignment button widget
    QMap<int, QPushButton*> m_categoryFilterButtons;  // mapa: categoryId → filter button widget
    FolderScanWorker *m_folderScanWorker;
    ImageLoader *m_imageLoader = nullptr;
    QString m_pendingDisplayPath;   // cesta, jejíž dekódování čeká na zobrazení
    ImageView *m_imageView;
    // Pozn.: m_profileManager MUSÍ být deklarován před m_settingsManager —
    // pořadí inicializace v konstruktoru odpovídá pořadí deklarace zde.
    std::unique_ptr<ProfileManager> m_profileManager;
    std::unique_ptr<SettingsManager> m_settingsManager;
    std::unique_ptr<CategoryManager> m_categoryManager;
    VideoPlayer *m_videoPlayer = nullptr;
    DocumentView *m_documentView = nullptr;
    OfficeConverter *m_officeConverter = nullptr;
    CloudDownloader *m_cloudDownloader = nullptr;
    VideoThumbnailWorker *m_videoThumbnailWorker = nullptr;
    ThumbnailPanel *m_thumbnailPanel;
    QDockWidget *m_thumbnailDock;
    UiLayout m_uiLayout = UiLayout::Classic;
    bool m_galleryGridActive = false;        // panel je v centrálním stacku (režim Galerie)
    QStackedWidget *m_centralStack = nullptr;
    QToolBar *m_mainToolbar = nullptr;
    // Toolbar → akce roztahovací mezery před špendlíkem.
    QHash<QToolBar*, QAction*> m_pinSpacerActions;
    QToolBar *m_favoritesToolbar = nullptr;    // Sekundární toolbar pro oblíbené složky
    QList<QPushButton*> m_favoriteButtons;     // dynamická tlačítka oblíbených složek
    QToolBar *m_categoriesToolbar = nullptr;   // Sekundární toolbar pro kategorie (skrytá/viditelná)
    QToolBar *m_moveToolbar = nullptr;         // Sekundární toolbar pro rychlý přesun do složky
    QMap<int, QPushButton*> m_moveButtons;     // mapa: moveButtonId → tlačítko
    QAction *m_moveUndoAction = nullptr;
    // Zásobník přesunutých souborů (přes Move toolbar), po skupinách (viz MoveGroup).
    QList<MoveGroup> m_moveHistory;
    // Strop obou historií (přesun i mazání). Vracet se o stovky kroků zpět
    // stejně nikdo nebude a bez stropu by seznam při hromadném třídění tisíců
    // souborů rostl donekonečna. Nejstarší záznamy se zahazují.
    static constexpr int kMaxUndoHistory = 200;
    void appendToHistory(QList<MoveGroup> &history, MoveGroup group);
    // Zahodí záznamy o souborech, které na místě přesunu už nejsou — „Vrátit“ by
    // jinak přesunulo jiný soubor, který jejich název mezitím dostal.
    void forgetUndoTargets(const std::function<bool(const QString &)> &gone);
    QToolBar *m_pdfToolbar = nullptr;          // Toolbar pro PDF — viditelný jen při PDF
    QDockWidget *m_metadataDock = nullptr;
    MetadataPanel *m_metadataPanel = nullptr;
    QWidget *m_overlayToolbar = nullptr;
    QTimer *m_overlayHideTimer = nullptr;
    // Debounce spuštění videa při navigaci šipkami — rychlé střídání
    // QMediaPlayer::setSource() na macOS/AVFoundation race-uje s asynchronním
    // zahazováním starého AVPlayerItem na pozadí a shazuje aplikaci (viz
    // showImage() v MainWindow_FileOps.cpp).
    QTimer *m_videoSwitchTimer = nullptr;
    QString m_pendingVideoPath;
    // Odložené obnovení generování video náhledů — každá další navigace ho
    // posune, takže se worker rozjede až po ustálení (viz .cpp).
    QTimer *m_videoThumbResumeTimer = nullptr;
    // Pozastaví generování video náhledů na dobu přepínání zdroje ve
    // VideoPlayeru a naplánuje jeho obnovení po ustálení.
    void suspendVideoThumbnails();
    void scheduleVideoThumbnailResume();
    QActionGroup *m_layoutActionGroup = nullptr;
    StatusLabel *m_statusLabel;
    void onStatusText(const QString &text);
    // Hlášení přes obsah, když stavový řádek není vidět.
    void setupStatusOverlay();
    void showStatusOverlay(const QString &text);
    void positionStatusOverlay();
    QLabel *m_statusOverlay = nullptr;
    QTimer *m_statusOverlayTimer = nullptr;
    // Nápověda uprostřed, dokud není nic otevřené.
    void setupEmptyHint();
    void updateEmptyHint();
    QWidget *m_emptyHint = nullptr;
    QLabel *m_zoomLabel = nullptr;    // indikátor zoomu vpravo ve status baru
    QWidget *m_fitControlsWidget = nullptr;       // kontejner obou checkboxů, vlevo od m_zoomLabel
    QCheckBox *m_shrinkToFitCheckBox = nullptr;
    QCheckBox *m_zoomToFitCheckBox = nullptr;
    QLabel *m_pdfPageLabel = nullptr; // indikátor "strana X / Y" v PDF toolbaru
    QToolButton *m_sortButton = nullptr; // dropdown tlačítko řazení v toolbaru

    void updateSortButtonText();
    void syncSortActions(); // aktualizuje popisek m_sortButton podle nastavení
    QToolButton *m_slideshowIntervalButton = nullptr; // dropdown tlačítko intervalu slideshow
    void updateSlideshowIntervalButtonText(); // aktualizuje popisek podle aktuálního intervalu
    SlideshowController *m_slideshowController;
    QAction *m_openFolderAction;
    QAction *m_openFileAction;
    QAction *m_previousImageAction;
    QAction *m_nextImageAction;
    QAction *m_toggleSlideshowAction;
    QAction *m_fitToWindowAction;
    QAction *m_resetZoomAction;
    QAction *m_fullscreenAction;
    QAction *m_rememberLastFolderAction;
    QAction *m_togglePanelAction;
    QAction *m_enableDeleteImageAction;
    QAction *m_enableMoveToDeleteAction;
    QAction *m_askConfirmationAction;
    QAction *m_moveCompanionAction = nullptr;
    QAction *m_enablePdfProcessingAction;
    QAction *m_enableImagesAction = nullptr;
    QAction *m_enableVideosAction = nullptr;
    QList<QAction *> m_documentTypeActions;   // data() = id typu
    QAction *m_deleteFolderAction;
    QAction *m_deleteCurrentFolderAction = nullptr;
    QAction *m_deletePictureAction;
    QAction *m_recycleAction = nullptr;
    // Zásobník smazaných souborů (do složky Delete), po skupinách (viz MoveGroup).
    QList<MoveGroup> m_deleteHistory;

    void onUndoDelete();
    void updateRecycleButtonState();
    QAction *m_renameImageAction;
    QAction *m_reloadFolderAction = nullptr;
    QAction *m_screenshotAction = nullptr;
    QAction *m_rotateLeftAction = nullptr;
    QAction *m_rotateRightAction = nullptr;
    QAction *m_cropAction = nullptr;
    QAction *m_resizeAction = nullptr;
    QAction *m_saveAction = nullptr;
    QAction *m_saveAsAction = nullptr;
    bool m_imageModified = false;
    QString m_shownStamp;   // otisk zobrazeného obrázku — kontrola před přepsáním
    // false (a hlášení) = soubor se od zobrazení na disku změnil.
    bool stillSameFile(const QString &path);
    // Opustí rozpracované načítání dokumentu, obrázku, stahování i převod.
    // Soubor, na který míří akce (v mřížce Galerie zvýrazněná položka).
    int targetIndex() const;
    // Dotaz na neuložené úpravy; false = uživatel je chce nechat. Nic nemění —
    // pro akce, které ještě nemusí proběhnout.
    bool askDiscardEdits();
    // Totéž a úpravy se hned považují za zahozené.
    bool confirmDiscardEdits();
    // Totéž a místo úprav se zobrazí původní soubor (akce, která na něm zůstává).
    bool revertEdits();
    // Dotaz před odebráním souborů: bez něj, je-li mezi nimi ten zobrazený.
    bool confirmLeavingEditsFor(const QStringList &files);
    bool m_askingDiscard = false;
    // true (a hlášení) = pod videem z klávesy G nebo nad snímkem není soubor,
    // se kterým by šlo pracovat.
    bool refuseWithoutFile();
    // true (a hlášení) = v okně je ještě obsah předchozí složky, ne té aktuální.
    bool refuseUnseenFolder();
    // Soubory miniatur v cache; zjistit PŘED smazáním nebo přepsáním souboru.
    QStringList cachedThumbnails(const QString &path) const;

    // ── Stavový řádek ────────────────────────────────────────────────────────
    // Výsledek hromadné operace zůstane aspoň kResultStatusMs; údaje o souboru
    // (setFileStatus) zatím počkají.
    static constexpr int kResultStatusMs = 4000;
    void showResultStatus(const QString &text);
    void setFileStatus(const QString &text);
    bool resultStatusHeld() const;
    QTimer *m_resultStatusTimer = nullptr;
    QString m_resultStatus;
    QString m_fileStatus;
    // Výsledky čtení na pozadí z ImageView.
    void onAnimationLoaded(const QString &path, bool animated);
    void onPdfLoadFailed(const QString &path);
    void cancelContentLoading();

    // ── Stav zobrazeného obsahu → stav akcí ──────────────────────────────────
    // Druh obsahu, který je právě vidět. Jediný zdroj pravdy pro stav VŠECH
    // akcí; dřív se odvozoval zvlášť na pěti místech z přípony souboru na
    // m_currentIndex, což se rozcházelo se skutečně zobrazeným obsahem
    // (snímek obrazovky nad videem, prázdná složka, snímek stránky PDF).
    contentstate::ContentKind m_contentKind = contentstate::ContentKind::None;
    // Procházení zamčené spuštěním videa klávesou G (viz disableImageBrowsing).
    bool m_browsingLocked = false;

    // Zobrazený obsah nemá vlastní soubor na disku (snímek obrazovky nebo
    // stránky PDF) — akce nad souborem by sáhly na cizí, neviditelný soubor.
    bool isCapture() const { return m_contentKind == contentstate::ContentKind::Capture; }

    // Přepne druh obsahu a hned promítne důsledky do celého UI.
    void setContentKind(contentstate::ContentKind kind);
    // Textový dokument zobrazí v DocumentView; kancelářský jako PDF (po převodu).
    contentstate::ContentKind showDocument(const QString &path);
    // Uživatel potvrdil náhled kancelářského dokumentu (Windows).
    void startOfficePreview();
    // Soubor jen v cloudu: hlášení a stažení na pozadí.
    contentstate::ContentKind showCloudDownload(const QString &path);
    void onCloudDownloadFinished(const QString &path, bool ok);
    // Uvede aplikaci do prázdného stavu (žádný zobrazitelný obsah) — zastaví
    // video i slideshow, vrátí centrální plochu na ImageView, uklidí PDF
    // toolbar a přepočítá stav akcí. Jediné místo pro „nemám co zobrazit".
    void showEmptyContent(const QString &message);
    // Odvodí stav všech akcí z m_contentKind a aplikuje ho. Volá se z KAŽDÉHO
    // přechodu mezi obsahy — jiné místo stav akcí měnit nemá.
    void applyActionStates();

    // ── Ukládání obrázku ─────────────────────────────────────────────────────
    void onSaveImage();
    void onSaveAsImage();
    void onResizeImage();
    // image: co zapsat (prázdný = to, co je zobrazené); quality: -1 = výchozí
    // kvalita formátu (JPEG 92).
    bool dropMissingFile(const QString &path, const QSet<QString> &beforeAnchor,
                         int &removedBeforeAnchor);
    bool saveImageToPath(const QString &targetPath, const QImage &image = QImage(),
                         int quality = -1);
    // Zobrazí dialog pro zadání názvu a výběr cílové složky. Kolizi jména
    // v cílové složce řeší smyčkou (Přepsat / Přejmenovat / Zrušit), takže
    // funkce vrátí buď volnou cestu, nebo prázdný řetězec při zrušení —
    // volající se už o kolizi starat nemusí.
    // defaultBaseName: přebije název odvozený z originalPath (prázdné =
    // původní chování). Používá se pro snímek obrazovky, který žádný
    // "originál" nemá — viz onSaveAsImage().
    // offerFormats: uživatel si vybere formát obrázku, proposedExtension je předvolený.
    QString runSaveAsDialog(const QString &originalPath, const QString &proposedExtension,
                            const QString &defaultBaseName = QString(), bool offerFormats = false);
};

} // namespace pictureviewer
