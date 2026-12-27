// MainWindow_Move.cpp — rychlý přesun obrázku/videa/PDF do vybrané složky
// přes vlastní tlačítka v toolbaru (viz CLAUDE.md / plán funkce "Přesun").
// QPushButton must be included BEFORE MainWindow.hpp to satisfy the
// elaborated-type-specifier "class QPushButton*" in the MainWindow class body.
#include "app/ToolbarUtil.hpp"
#include "core/DisplayName.hpp"
#include "core/DiagLog.hpp"
#include "app/ImageLoader.hpp"
#include <QPushButton>
#include "app/MainWindow.hpp"

#include "app/CategoryManager.hpp"
#include "app/FileRetry.hpp"
#include "app/MoveDialogs.hpp"
#include "app/PredefinedColors.hpp"
#include "app/SettingsManager.hpp"
#include "app/ThumbnailPanel.hpp"
#include "app/ToolbarStyle.hpp"
#include "core/CompanionFinder.hpp"
#include "core/CzechPlural.hpp"
#include "core/FileNaming.hpp"

#include <QColorDialog>
#include <QCursor>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QIcon>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QSet>
#include <QToolBar>
#include <QToolButton>

#include <optional>

namespace pictureviewer {

QString MainWindow::pickRandomUnusedMoveColor() const
{
    QStringList used;
    for (const MoveButtonInfo &btn : m_settingsManager->moveButtons()) {
        used.append(btn.color);
    }
    return pickRandomUnusedColor(used);
}

void MainWindow::setupMoveToolbar()
{
    m_moveToolbar = addToolBar(tr("Přesun"));
    m_moveToolbar->setObjectName("moveToolbar");
    m_moveToolbar->setMovable(false);

    const QString iconButtonStyle = secondaryToolbarStyle();

    QAction *addAction = m_moveToolbar->addAction(QStringLiteral("➕"));
    addAction->setToolTip(tr("Vytvořit nové tlačítko přesunu"));
    connect(addAction, &QAction::triggered, this, &MainWindow::onMoveButtonAdd);
    if (auto *btn = qobject_cast<QToolButton *>(m_moveToolbar->widgetForAction(addAction))) {
        btn->setStyleSheet(iconButtonStyle);
    }

    m_moveToolbar->addSeparator();

    refreshMoveButtons();

    m_moveToolbar->addSeparator();

    m_moveUndoAction = new QAction(QStringLiteral("↩"), this);
    m_moveUndoAction->setToolTip(tr("Vrátit poslední přesunutý soubor zpět"));
    m_moveUndoAction->setEnabled(false);
    connect(m_moveUndoAction, &QAction::triggered, this, &MainWindow::onUndoMove);
    m_moveToolbar->addAction(m_moveUndoAction);
    if (auto *btn = qobject_cast<QToolButton *>(m_moveToolbar->widgetForAction(m_moveUndoAction))) {
        btn->setStyleSheet(iconButtonStyle);
    }

    m_mainToolbar->addSeparator();
    QAction *toggleMoveAction = m_mainToolbar->addAction(
        QIcon(QStringLiteral(":/icons/icon_move_folder.png")), QString());
    toggleMoveAction->setToolTip(tr("Zobrazit/skrýt panel přesunů"));
    // Přidáno až PO setupToolbar(), viz applyMainToolbarButtonSize().
    applyMainToolbarButtonSize(
        qobject_cast<QToolButton *>(m_mainToolbar->widgetForAction(toggleMoveAction)));
    connect(toggleMoveAction, &QAction::triggered, this, [this] {
        m_moveToolbar->setVisible(!m_moveToolbar->isVisible());
        m_settingsManager->setMoveToolbarVisible(m_moveToolbar->isVisible());
    });

    addFullscreenPinAction(m_moveToolbar, QStringLiteral("move"));

    m_moveToolbar->setVisible(m_settingsManager->moveToolbarVisible());
    m_moveToolbar->setStyleSheet(iconButtonStyle);
}

void MainWindow::refreshMoveButtons()
{
    m_moveButtons.clear();

    const QList<MoveButtonInfo> buttons = m_settingsManager->moveButtons();

    for (const MoveButtonInfo &info : buttons) {
        QPushButton *btn = new QPushButton(info.name);
        btn->setFlat(false);
        btn->setToolTip(shownName(info.folder));
        btn->setAccessibleName(tr("Přesunout do: %1").arg(info.name));

        const QColor color(info.color.isEmpty() ? defaultItemColor() : info.color);
        const QString textColor = color.lightness() > 128 ? "#000000" : "#FFFFFF";

        btn->setStyleSheet(QString(
            "QPushButton {"
            "  background-color: %1;"
            "  color: %2;"
            "  border: 2px solid #ccc;"
            "  border-radius: 4px;"
            "  padding: 2px 8px;"
            "  font-weight: bold;"
            "  font-size: 14px;"
            "  min-height: 30px;"
            "}"
            "QPushButton:focus {"
            "  border-color: palette(highlight);"
            "}"
            "QPushButton:pressed {"
            "  border: 3px solid #333;"
            "}"
        ).arg(color.name(), textColor));

        const int id = info.id;
        connect(btn, &QPushButton::clicked, this, [this, id] {
            onMoveButtonClicked(id);
        });

        btn->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(btn, &QWidget::customContextMenuRequested, this, [this, id]() {
            QMenu menu;
            menu.addAction(tr("Přejmenovat"), this, [this, id] { onMoveButtonRename(id); });
            menu.addAction(tr("Změnit barvu"), this, [this, id] { onMoveButtonChangeColor(id); });
            menu.addAction(tr("Změnit cílovou složku"), this, [this, id] { onMoveButtonChangeFolder(id); });
            menu.addSeparator();
            menu.addAction(tr("Smazat"), this, [this, id] { onMoveButtonDelete(id); });
            menu.exec(QCursor::pos());
        });

        m_moveButtons[info.id] = btn;
    }

    // Pořadí podle nastavení, ne podle id v mapě.
    QList<QPushButton *> ordered;
    for (const MoveButtonInfo &info : buttons) {
        ordered.append(m_moveButtons.value(info.id));
    }
    replaceToolbarButtons(m_moveToolbar, QStringLiteral("move"), ordered,
                          firstSeparator(m_moveToolbar));
}

void MainWindow::onMoveButtonAdd()
{
    NewMoveButtonDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    QColor color = dialog.selectedColor();
    const QString colorHex = color.isValid() ? color.name() : pickRandomUnusedMoveColor();

    const int id = m_settingsManager->addMoveButton(dialog.buttonName(), dialog.selectedFolder(), colorHex);
    if (id < 0) {
        QMessageBox::warning(this, tr("Chyba"), tr("Nelze vytvořit tlačítko přesunu."));
        return;
    }
    refreshMoveButtons();
}

void MainWindow::onMoveButtonRename(int moveButtonId)
{
    const QList<MoveButtonInfo> buttons = m_settingsManager->moveButtons();
    QString currentName;
    for (const MoveButtonInfo &info : buttons) {
        if (info.id == moveButtonId) {
            currentName = info.name;
            break;
        }
    }

    bool ok = false;
    const QString newName = QInputDialog::getText(this, tr("Přejmenovat tlačítko"),
        tr("Nový název:"), QLineEdit::Normal, currentName, &ok);
    if (!ok || newName.trimmed().isEmpty()) {
        return;
    }

    m_settingsManager->renameMoveButton(moveButtonId, newName.trimmed());
    refreshMoveButtons();
}

void MainWindow::onMoveButtonChangeColor(int moveButtonId)
{
    const QList<MoveButtonInfo> buttons = m_settingsManager->moveButtons();
    QColor currentColor;
    for (const MoveButtonInfo &info : buttons) {
        if (info.id == moveButtonId) {
            currentColor = QColor(info.color);
            break;
        }
    }

    const QColor newColor = QColorDialog::getColor(currentColor, this, tr("Vyberte novou barvu"));
    if (!newColor.isValid()) {
        return;
    }

    m_settingsManager->setMoveButtonColor(moveButtonId, newColor.name());
    refreshMoveButtons();
}

void MainWindow::onMoveButtonChangeFolder(int moveButtonId)
{
    const QString folder = QFileDialog::getExistingDirectory(this, tr("Vybrat cílovou složku"));
    if (folder.isEmpty()) {
        return;
    }

    m_settingsManager->setMoveButtonFolder(moveButtonId, folder);
    refreshMoveButtons();
}

void MainWindow::onMoveButtonDelete(int moveButtonId)
{
    const QList<MoveButtonInfo> buttons = m_settingsManager->moveButtons();
    QString name;
    for (const MoveButtonInfo &info : buttons) {
        if (info.id == moveButtonId) {
            name = info.name;
            break;
        }
    }

    const int result = QMessageBox::question(this, tr("Smazat tlačítko"),
        tr("Opravdu chcete smazat tlačítko přesunu „%1“?\n"
           "Cílová složka ani přesunuté soubory nebudou dotčeny.").arg(shownName(name)),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (result != QMessageBox::Yes) {
        return;
    }

    m_settingsManager->removeMoveButton(moveButtonId);
    refreshMoveButtons();
}

QStringList MainWindow::resolveGroupTargetPaths(const QStringList &filesInAction,
                                                const QString &targetFolder, bool isBatch,
                                                bool &cancelled, bool &abortBatch)
{
    cancelled = false;
    abortBatch = false;

    if (!QDir(targetFolder).exists()) {
        if (!QDir().mkpath(targetFolder)) {
            m_statusLabel->setText(tr("Nelze vytvořit cílovou složku: %1").arg(targetFolder));
            cancelled = true;
            return {};
        }
    }
    if (!QFileInfo(targetFolder).isWritable()) {
        m_statusLabel->setText(tr("Cílová složka nemá práva pro zápis: %1").arg(targetFolder));
        cancelled = true;
        return {};
    }

    // Beze změny názvů — projde, pokud v cíli nic nekoliduje.
    const QStringList targets = filenaming::groupTargetPaths(filesInAction, targetFolder);
    if (filenaming::firstExistingTarget(targets).isEmpty()) {
        return targets;
    }

    const QString activeFile = filesInAction.first();
    const QStringList companionPaths = filesInAction.mid(1);

    while (true) {
        MoveConflictDialog conflictDialog(activeFile, targetFolder, companionPaths, isBatch, this);
        if (conflictDialog.exec() != QDialog::Accepted || !conflictDialog.renameConfirmed()) {
            cancelled = true;
            abortBatch = conflictDialog.abortBatch();
            return {};
        }

        // Nový základ názvu se použije na celou skupinu; každý soubor si
        // ponechá vlastní příponu, aby se dvojice dál párovala.
        QString newBase = conflictDialog.newFileName().trimmed();
        // Jen původní příponu odříznout — „foto.v2“ musí zůstat celé.
        const QString extension = QLatin1Char('.') + QFileInfo(activeFile).suffix();
        if (newBase.endsWith(extension, Qt::CaseInsensitive)) {
            newBase.chop(extension.size());
        }
        if (!filenaming::isValidBaseName(newBase)) {
            QMessageBox::warning(this, tr("Chyba"),
                tr("Název obsahuje nepovolené znaky (například / \\ : nebo samotné tečky)."));
            continue;
        }
        const QStringList candidateTargets =
            filenaming::groupTargetPaths(filesInAction, targetFolder, newBase);
        if (filenaming::firstExistingTarget(candidateTargets).isEmpty()) {
            return candidateTargets;
        }
        QMessageBox::warning(this, tr("Název stále koliduje"),
            tr("Zvolený název už také existuje (u aktivního nebo párového souboru)."
               " Zadejte jiný."));
        // Vrátit se na dialog znovu se stejnými daty (kolize se mezitím vyřeší jinak).
    }
}

bool MainWindow::performSingleMove(const QString &filePath, const QString &targetPath, MoveGroup &group)
{
    if (moveFile(filePath, targetPath)) {
        m_imageLoader->invalidate(filePath);
        m_imageLoader->invalidate(targetPath);
        if (m_categoryManager) {
            m_categoryManager->renameImagePath(filePath, targetPath);
        }
        group.append({targetPath, filePath});
        return true;
    }

    const QFileInfo fileInfo(filePath);
    QString reason;
    if (!QFile::exists(filePath)) {
        reason = tr("soubor již neexistuje");
    } else {
        reason = tr("soubor je zamčený, nebo v cíli není místo či oprávnění");
    }
    m_statusLabel->setText(tr("Nepodařilo se přesunout „%1“: %2").arg(shownName(fileInfo.fileName()), reason));
    return false;
}

bool MainWindow::companionListIsComplete(const QString &file) const
{
    // Bez dotazů na úložiště: jen porovnání textů cest.
    return !m_scanRunning && !m_listIncomplete
        && m_categoryFilterIds.isEmpty()              // filtr štítků = seznam je jen podmnožina
        && m_settingsManager->enableImages()
        && m_settingsManager->enableVideos()          // jinak by v seznamu chyběly páry-videa
        && !m_currentFolder.isEmpty()
        && QFileInfo(file).absolutePath() == QDir(m_currentFolder).absolutePath();
}

QStringList MainWindow::resolveCompanionSet(const QString &activeFile, const QString &verb,
                                            bool &cancelled, const CompanionIndex *index,
                                            QSet<QString> *handled)
{
    cancelled = false;
    QStringList result;
    result.append(activeFile);

    if (!m_settingsManager->moveCompanionFiles()) {
        return result;   // funkce vypnutá — jen aktivní soubor
    }

    QStringList companions;
    if (index != nullptr) {
        companions = index->companionsOf(activeFile);
    } else if (companionListIsComplete(activeFile)) {
        // Nulové dotazy na úložiště — na síťovém disku stojí findCompanions()
        // desítky síťových dotazů na soubor.
        companions = CompanionIndex::build(m_imagePaths).companionsOf(activeFile);
    } else {
        companions = CompanionFinder::findCompanions(activeFile);
    }
    // Co dávka už vyřídila (nebo uživatel stornoval), se znovu nebere. Ptát se
    // ale dál, i když z více párů zbyl jediný — uživatel o něm nerozhodl.
    const bool ambiguous = companions.size() > 1;
    if (handled != nullptr) {
        companions.removeIf([handled](const QString &c) { return handled->contains(c); });
    }
    if (companions.isEmpty()) {
        return result;                       // 0 párů → jen aktivní
    }
    if (!ambiguous) {
        result.append(companions);           // 1 pár → automaticky bez dotazu
        return result;
    }

    // 2+ párů → dotázat se uživatele.
    QStringList companionNames;
    for (const QString &c : companions) {
        companionNames.append(QFileInfo(c).fileName());
    }
    CompanionActionDialog dialog(QFileInfo(activeFile).fileName(), companionNames, verb,
                                 /*cancelByDefault=*/verb == tr("smazat"), this);
    dialog.exec();
    switch (dialog.choice()) {
    case CompanionActionDialog::Choice::All:
        result.append(companions);
        break;
    case CompanionActionDialog::Choice::ActiveOnly:
        break;                               // jen aktivní (result už obsahuje)
    case CompanionActionDialog::Choice::Cancel:
        cancelled = true;
        if (handled != nullptr) {
            handled->insert(activeFile);
            handled->unite(QSet<QString>(companions.begin(), companions.end()));
        }
        result.clear();
        break;
    }
    return result;
}

void MainWindow::onMoveButtonClicked(int moveButtonId)
{
    if (m_batchRunning) {
        return;
    }
    // Nad snímkem obrazovky ukazuje index na jiný soubor, než uživatel vidí.
    if (refuseWithoutFile()) {
        return;
    }

    const QList<MoveButtonInfo> buttons = m_settingsManager->moveButtons();
    MoveButtonInfo button;
    bool found = false;
    for (const MoveButtonInfo &info : buttons) {
        if (info.id == moveButtonId) {
            button = info;
            found = true;
            break;
        }
    }
    if (!found) {
        return;
    }

    const QStringList filesToMove = selectedOrCurrentFiles();
    const QString targetFolder = QFileInfo(button.folder).canonicalFilePath();
    if (!filesToMove.isEmpty() && !targetFolder.isEmpty()
        && targetFolder == QFileInfo(QFileInfo(filesToMove.first()).absolutePath()).canonicalFilePath()) {
        m_statusLabel->setText(tr("Soubory už ve složce „%1“ jsou.").arg(button.name));
        return;
    }
    if (filesToMove.size() > 1 && !confirmBatchWhileLoading(tr("přesunout"), static_cast<int>(filesToMove.size()))) {
        return;
    }
    if (!confirmLeavingEditsFor(filesToMove)) {
        return;
    }

    const BatchResult result = runFileBatch(
        filesToMove, tr("Přesun do složky"), tr("přesunout"), /*skipSetOfMissingFile=*/true,
        [&](const QStringList &set, const ApplyToFile &apply) {
            // Vyřeší cílové cesty pro CELOU skupinu (aktivní soubor + páry) najednou —
            // koliduje-li kterýkoli z nich, zobrazí se jeden dialog za celou skupinu
            // a přejmenování (stejný základ jména) se použije na všechny, aby si
            // zachovaly shodný název. Při dávkovém přesunu může uživatel navíc zvolit
            // "Zrušit vše" — pak se přeruší i zpracování zbývajících souborů.
            bool cancelled = false;
            bool abortBatch = false;
            const QStringList targets = resolveGroupTargetPaths(
                set, button.folder, filesToMove.size() > 1, cancelled, abortBatch);
            if (cancelled) {
                return !abortBatch;
            }
            MoveGroup group;
            for (qsizetype i = 0; i < set.size(); ++i) {
                apply(set.at(i), [&] { return performSingleMove(set.at(i), targets.at(i), group); });
            }
            if (!group.isEmpty()) {
                appendToHistory(m_moveHistory, group);
            }
            return true;
        });
    updateMoveUndoButtonState();
    // Neúspěch jediného souboru už i s důvodem ohlásil performSingleMove().
    if (result.done > 1 || result.canceled
        || (!result.failed.isEmpty() && result.done + result.failed.size() > 1)) {
        const QString message = czechPlural(result.done, tr("Přesunut %1 soubor do „%2“"),
                                            tr("Přesunuty %1 soubory do „%2“"),
                                            tr("Přesunuto %1 souborů do „%2“"))
                                    .arg(QString::number(result.done), button.name);
        showResultStatus(batchResultText(message, result.failed, result.canceled));
    }
}

void MainWindow::appendToHistory(QList<MoveGroup> &history, MoveGroup group)
{
    group.sequence = ++m_lastUndoSequence;
    history.append(group);
    while (history.size() > kMaxUndoHistory) {
        history.removeFirst();
    }
}

void MainWindow::forgetUndoTargets(const std::function<bool(const QString &)> &gone)
{
    for (QList<MoveGroup> *history : {&m_moveHistory, &m_deleteHistory}) {
        for (MoveGroup &group : *history) {
            group.removeIf([&gone](const FileMovePair &pair) { return gone(pair.first); });
        }
        history->removeIf([](const MoveGroup &group) { return group.isEmpty(); });
    }
    updateMoveUndoButtonState();
    updateRecycleButtonState();
}

void MainWindow::undoLastGroup(QList<MoveGroup> &history, const QString &notFoundMessage)
{
    if (history.isEmpty() || m_batchRunning) {
        return;
    }

    const MoveGroup group = history.last();
    diag::log(QStringLiteral("undoLastGroup: %1 souborů").arg(group.size()));

    // Nejdřív ověřit, že žádné z původních umístění není obsazené — jinak by
    // skupina zůstala rozpůlená. Chybějící cíle (smazané externě) přeskočíme.
    // Skupina se v tomto případě NEODEBÍRÁ z historie — uživatel může kolizi
    // vyřešit a undo zopakovat.
    for (const FileMovePair &pair : group) {
        const QString &movedPath    = pair.first;
        const QString &originalPath = pair.second;
        if (QFile::exists(movedPath) && QFile::exists(originalPath)) {
            QMessageBox::warning(this, tr("Nelze vrátit"),
                tr("V původním umístění již soubor „%1“ existuje.")
                    .arg(shownName(QFileInfo(originalPath).fileName())));
            return;
        }
    }

    if (!askDiscardEdits()) {
        return;
    }

    QString anyOriginal;
    QStringList failed;
    MoveGroup remaining;
    remaining.sequence = group.sequence;
    std::optional<ScopedFlag> batchFlag(std::in_place, m_batchRunning);
    for (const FileMovePair &pair : group) {
        const QString &movedPath    = pair.first;
        const QString &originalPath = pair.second;
        if (!QFile::exists(movedPath)) {
            continue;   // v cíli chybí (odstraněn externě) — přeskočit
        }
        QDir().mkpath(QFileInfo(originalPath).absolutePath());
        if (!QFile::exists(originalPath) && moveFile(movedPath, originalPath)) {
            if (m_categoryManager) {
                m_categoryManager->renameImagePath(movedPath, originalPath);
            }
            m_imageLoader->invalidate(movedPath);
            m_imageLoader->invalidate(originalPath);
            if (anyOriginal.isEmpty()) {
                anyOriginal = originalPath;   // zobrazit hlavní soubor, ne jeho pár
            }
        } else {
            remaining.append(pair);
            failed.append(QFileInfo(movedPath).fileName());
        }
    }

    batchFlag.reset();

    history.removeLast();
    if (!remaining.isEmpty()) {
        history.append(remaining);
    }
    updateMoveUndoButtonState();
    updateRecycleButtonState();

    if (!failed.isEmpty()) {
        m_statusLabel->setText(tr("Nepodařilo se vrátit: %1").arg(failed.join(QStringLiteral(", "))));
    }

    if (!anyOriginal.isEmpty()) {
        m_requestedFile = anyOriginal;
        m_imageModified = false;   // zahození už uživatel potvrdil
        loadFolder(QFileInfo(anyOriginal).absolutePath());
    } else if (failed.isEmpty()) {
        m_statusLabel->setText(notFoundMessage);
    }
}

void MainWindow::onUndoMove()
{
    if (m_batchRunning) {
        return;   // probíhá hromadná operace (na macOS jde menu i přes dialog průběhu)
    }
    undoLastGroup(m_moveHistory,
                  tr("Přesunuté soubory nenalezeny, byly zřejmě odstraněny externě."));
}

void MainWindow::updateMoveUndoButtonState()
{
    if (m_moveUndoAction) {
        m_moveUndoAction->setEnabled(!m_moveHistory.isEmpty());
    }
    updateUndoActionState();
}

void MainWindow::onUndoLast()
{
    if (m_batchRunning) {
        return;
    }
    if (undoRevertsEdits()) {
        revertEdits();
        return;
    }
    const int lastMove = m_moveHistory.isEmpty() ? 0 : m_moveHistory.last().sequence;
    const int lastDelete = m_deleteHistory.isEmpty() ? 0 : m_deleteHistory.last().sequence;
    if (lastDelete > lastMove) {
        onUndoDelete();
    } else {
        onUndoMove();
    }
}

bool MainWindow::undoRevertsEdits() const
{
    // Snímek nemá původní podobu a pod videem z klávesy G není úprava vidět.
    return m_imageModified && !isCapture() && !m_browsingLocked;
}

void MainWindow::updateUndoActionState()
{
    if (m_undoAction) {
        const bool edits = undoRevertsEdits();
        m_undoAction->setText(edits ? tr("Vrátit úpravy obrázku")
                                    : tr("Vrátit poslední přesun (i do Delete)"));
        m_undoAction->setEnabled(edits || !m_moveHistory.isEmpty() || !m_deleteHistory.isEmpty());
    }
}

} // namespace pictureviewer
