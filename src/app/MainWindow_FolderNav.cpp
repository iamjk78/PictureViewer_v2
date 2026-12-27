// MainWindow_FolderNav.cpp — toolbar pro rychlou navigaci mezi sourozeneckými
// složkami (doleva/doprava), do rodiče (nahoru) a do první podsložky (dolů).
// QPushButton must be included BEFORE MainWindow.hpp to satisfy the
// elaborated-type-specifier "class QPushButton*" in the MainWindow class body.
#include <QPushButton>
#include "core/DisplayName.hpp"
#include "app/MainWindow.hpp"

#include "app/SettingsManager.hpp"
#include "app/ToolbarStyle.hpp"
#include "core/FolderNavigator.hpp"

#include <QAction>
#include <QFileInfo>
#include <QIcon>
#include <QLabel>
#include <QToolBar>
#include <QToolButton>

namespace pictureviewer {

void MainWindow::setupFolderNavToolbar()
{
    m_folderNavToolbar = addToolBar(tr("Navigace mezi složkami"));
    m_folderNavToolbar->setObjectName("folderNavToolbar");
    m_folderNavToolbar->setMovable(false);

    const QString navButtonStyle = QStringLiteral(
        "QPushButton { border: 0.5px solid #ccc; border-radius: 4px; "
        "  padding: 3px 10px; font-size: 13px; background: transparent; } "
        "QPushButton:hover:enabled { background-color: rgba(0, 0, 0, 0.05); } "
        "QPushButton:disabled { color: #999; }");

    auto makeButton = [this, &navButtonStyle](FolderNavDirection direction) {
        auto *btn = new QPushButton();
        btn->setStyleSheet(navButtonStyle);
        connect(btn, &QPushButton::clicked, this, [this, direction] {
            onFolderNavClicked(direction);
        });
        return btn;
    };

    m_folderNavUpButton    = makeButton(FolderNavDirection::Up);
    m_folderNavLeftButton  = makeButton(FolderNavDirection::Left);
    m_folderNavRightButton = makeButton(FolderNavDirection::Right);
    m_folderNavDownButton  = makeButton(FolderNavDirection::Down);

    m_folderNavToolbar->addWidget(m_folderNavUpButton);
    m_folderNavToolbar->addSeparator();
    m_folderNavToolbar->addWidget(m_folderNavLeftButton);
    m_folderNavToolbar->addWidget(m_folderNavRightButton);
    m_folderNavToolbar->addSeparator();
    m_folderNavToolbar->addWidget(m_folderNavDownButton);

    // Výchozí (neaktivní) stav, dokud nejsou k dispozici data pro aktuální složku.
    updateFolderNavButton(m_folderNavUpButton,    QStringLiteral("▲"), {}, false);
    updateFolderNavButton(m_folderNavLeftButton,  QStringLiteral("◀"), {}, false);
    updateFolderNavButton(m_folderNavRightButton, QStringLiteral("▶"), {}, false);
    updateFolderNavButton(m_folderNavDownButton,  QStringLiteral("▼"), {}, false);

    m_mainToolbar->addSeparator();
    QAction *toggleNavAction = m_mainToolbar->addAction(
        QIcon(QStringLiteral(":/icons/icon_navigation.png")), QString());
    toggleNavAction->setToolTip(tr("Zobrazit/skrýt panel navigace mezi složkami"));
    connect(toggleNavAction, &QAction::triggered, this, &MainWindow::onToggleFolderNavToolbar);
    // Přidáno až PO setupToolbar(), viz applyMainToolbarButtonSize().
    applyMainToolbarButtonSize(
        qobject_cast<QToolButton *>(m_mainToolbar->widgetForAction(toggleNavAction)));

    addFullscreenPinAction(m_folderNavToolbar, QStringLiteral("folderNav"));

    // Viditelnost je per-profil (config.ini), stejně jako Oblíbené/Štítky/Přesun.
    const bool visible = m_settingsManager->navigationToolbarVisible();
    m_folderNavToolbar->setVisible(visible);
    if (visible) {
        refreshFolderNavData();
    }
}

void MainWindow::onToggleFolderNavToolbar()
{
    const bool willBeVisible = !m_folderNavToolbar->isVisible();
    m_folderNavToolbar->setVisible(willBeVisible);
    m_settingsManager->setNavigationToolbarVisible(willBeVisible);

    if (willBeVisible) {
        refreshFolderNavData();
    }
}

void MainWindow::refreshFolderNavData()
{
    // isHidden(), ne isVisible() — to druhé při volání z konstruktoru MainWindow
    // (před prvním show()) vrací false pro úplně všechny widgety bez ohledu na
    // setVisible(), protože závisí na viditelnosti celého řetězce rodičů.
    if (m_folderNavToolbar == nullptr || m_folderNavToolbar->isHidden()) {
        return;
    }

    if (m_currentFolder.isEmpty()) {
        // Žádná aktuální složka (např. po přepnutí na profil bez zapamatované
        // složky) — tlačítka musí zobrazit prázdný stav, ne si držet zastaralá
        // data z předchozího profilu/složky.
        updateFolderNavButton(m_folderNavUpButton,    QStringLiteral("▲"), {}, false);
        updateFolderNavButton(m_folderNavLeftButton,  QStringLiteral("◀"), {}, false);
        updateFolderNavButton(m_folderNavRightButton, QStringLiteral("▶"), {}, false);
        refreshFolderNavDownButton();
        return;
    }

    // "Nahoru" je triviální kontrola (existuje rodič?) bez čtení obsahu
    // adresáře — počítá se synchronně, žádný worker není potřeba.
    const FolderNavResult up = FolderNavigator::parentFolder(m_currentFolder);
    updateFolderNavButton(m_folderNavUpButton, QStringLiteral("▲"), up, false);

    // POZNÁMKA: doleva/doprava/dolů dřív běžely na pozadí (QThreadPool), ale na
    // některých síťových discích (SMB/AFP) čtení obsahu složky z vedlejšího
    // vlákna vracelo prázdný výsledek (tlačítka natrvalo zůstala zakázaná,
    // fungovalo jen "nahoru", které obsah nečte). Počítá se proto synchronně
    // na hlavním vlákně stejně jako "nahoru". Na síťovém disku to ale
    // znatelně trvá (naměřeno přes 20 s) — siblings() čte rodičovskou složku
    // jen JEDNOU pro oba směry (doleva i doprava), místo dvou samostatných
    // výpisů stejné složky.
    //
    // Pokud volající (klik ◀/▶ nebo smazání celé složky, viz onFolderNavClicked
    // a onDeleteCurrentFolder) tuhle rodičovskou složku už čerstvě přečetl
    // těsně před přechodem sem, nabídne SEZNAM JMEN přes m_cachedSiblingsParent
    // — ať se stejný adresář na síti nečte podruhé. Pozici aktuální složky
    // v tom seznamu (a tedy před/po) je ale nutné dopočítat vždy znovu —
    // závisí na TÉTO konkrétní složce, ne na tom, že je rodič stejný jako
    // u předchozího volání. Mezipaměť se vždy spotřebuje (zneplatní) tímto
    // voláním, ať už se využila, nebo ne.
    const QString parentPath = QFileInfo(m_currentFolder).absolutePath();
    const bool hasCachedNames = !m_cachedSiblingsParent.isEmpty()
        && m_cachedSiblingsParent == parentPath;
    const QStringList parentNames = hasCachedNames
        ? m_cachedParentSubfolderNames
        : FolderNavigator::subfolderNames(parentPath);
    const FolderNavSiblings sib =
        FolderNavigator::siblingsFromParentListing(m_currentFolder, parentNames);
    m_cachedSiblingsParent.clear();

    updateFolderNavButton(m_folderNavLeftButton,  QStringLiteral("◀"), sib.before, false);
    updateFolderNavButton(m_folderNavRightButton, QStringLiteral("▶"), sib.after, false);
    refreshFolderNavDownButton();
}

void MainWindow::refreshFolderNavDownButton()
{
    // Běžící sken teprve podsložky přinese (onSubfoldersFound).
    m_folderNavDownPending = m_scanRunning && m_subfolderNamesGeneration != m_scanGeneration;
    if (m_folderNavDownPending) {
        updateFolderNavButton(m_folderNavDownButton, QStringLiteral("▼"), {}, true);
        return;
    }
    // Po zrušeném nebo neúspěšném skenu výpis téhle složky není — přečíst ho.
    FolderNavResult down;
    if (!m_currentFolder.isEmpty()) {
        down = m_subfolderNamesFolder == m_currentFolder
            ? FolderNavigator::firstSubfolderFromListing(m_currentFolder, m_subfolderNames)
            : FolderNavigator::firstSubfolder(m_currentFolder);
    }
    updateFolderNavButton(m_folderNavDownButton, QStringLiteral("▼"), down, false);
}

void MainWindow::onSubfoldersFound(int generation, const QStringList &names)
{
    if (m_shuttingDown || generation != m_scanGeneration) {
        return;
    }
    m_subfolderNames = names;
    m_subfolderNamesFolder = m_currentFolder;
    m_subfolderNamesGeneration = generation;
    // I pro právě skrytou lištu (celá obrazovka): po návratu se znovu neobnovuje.
    refreshFolderNavDownButton();
}

void MainWindow::onFolderNavClicked(FolderNavDirection direction)
{
    if (m_currentFolder.isEmpty()) {
        return;
    }

    // Vždy znovu zjistit AKTUÁLNÍ stav adresářové struktury (rychlé
    // synchronní čtení) — tlačítko nesmí spoléhat na starý cache z poslední
    // async aktualizace, který může být zastaralý (např. sourozenecká
    // složka byla mezitím smazána).
    FolderNavResult fresh;
    switch (direction) {
    case FolderNavDirection::Left:
    case FolderNavDirection::Right: {
        // Přečte rodičovskou složku JEDNOU pro oba směry. Nová aktuální
        // složka po přechodu bude mít TOHOTO STEJNÉHO rodiče, takže se
        // seznam jmen (ne hotový výsledek — ten je vázaný na POZICI téhle
        // konkrétní složky, viz FolderNavigator.hpp) nabídne jako mezipaměť
        // pro refreshFolderNavData() uvnitř loadFolder() níž — jinak by na
        // síti četla stejný adresář znovu.
        const QString parentPath = QFileInfo(m_currentFolder).absolutePath();
        const QStringList parentNames = FolderNavigator::subfolderNames(parentPath);
        const FolderNavSiblings sib =
            FolderNavigator::siblingsFromParentListing(m_currentFolder, parentNames);
        fresh = (direction == FolderNavDirection::Left) ? sib.before : sib.after;
        if (fresh.available) {
            m_cachedSiblingsParent = parentPath;
            m_cachedParentSubfolderNames = parentNames;
        }
        break;
    }
    case FolderNavDirection::Up:    fresh = FolderNavigator::parentFolder(m_currentFolder);  break;
    case FolderNavDirection::Down:  fresh = FolderNavigator::firstSubfolder(m_currentFolder); break;
    }

    if (!fresh.available) {
        m_statusLabel->setText(tr("Tímto směrem už žádná složka není — aktualizuji seznam."));
        m_subfolderNamesFolder.clear();   // výpis ze skenu je zjevně zastaralý
        refreshFolderNavData();
        return;
    }

    // Stejný ověřený vzor jako u přepnutí profilu / mazání — zastavit
    // přehrávané video PŘED opuštěním aktuální složky.
    stopVideoIfPlaying();
    m_requestedFile.clear();
    loadFolder(fresh.path);
}

void MainWindow::updateFolderNavButton(QPushButton *button, const QString &arrow,
                                       const FolderNavResult &result, bool loading)
{
    if (button == nullptr) {
        return;
    }

    // Tlačítko slouží jen k ZOBRAZENÍ (název cílové složky / počet) —
    // skutečná navigace se v onFolderNavClicked() vždy přepočítá čerstvě,
    // takže tu žádnou cestu neukládáme.
    if (loading) {
        button->setText(arrow);
        button->setToolTip(tr("Zjišťuji adresářovou strukturu…"));
        button->setEnabled(false);
        return;
    }

    if (!result.available) {
        button->setText(arrow);
        button->setToolTip(tr("V tomto směru není žádná složka."));
        button->setEnabled(false);
        return;
    }

    button->setText(QStringLiteral("%1 %2 (%3)").arg(arrow, result.name).arg(result.count));
    button->setToolTip(shownName(result.path));
    button->setEnabled(true);
}

} // namespace pictureviewer
