// MainWindow_Labels.cpp — category/label management (štítky)
// QPushButton must be included BEFORE MainWindow.hpp to satisfy the
// elaborated-type-specifier "class QPushButton*" in the MainWindow class body.
#include "app/ToolbarUtil.hpp"
#include <QPushButton>
#include "app/MainWindow.hpp"

#include "app/CategoryDialogs.hpp"
#include "app/CategoryManager.hpp"
#include "app/SettingsManager.hpp"
#include "app/ToolbarStyle.hpp"

#include <QColorDialog>
#include <QCursor>
#include <QIcon>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QToolBar>
#include <QToolButton>

namespace pictureviewer {

namespace {

// Zapnutý štítek: rámeček v barvě textu okna (kontrastní ve světlém i tmavém
// motivu) a podtržený název, aby stav nestál jen na barvě.
QString categoryButtonStyle(const QColor &color)
{
    return QStringLiteral(
        "QPushButton {"
        "  background-color: %1;"
        "  color: %2;"
        "  border: 3px solid rgba(128, 128, 128, 0.35);"
        "  border-radius: 4px;"
        "  padding: 2px 6px;"
        "  font-weight: bold;"
        "  font-size: 14px;"
        "  min-height: 30px;"
        "}"
        "QPushButton:focus { border-color: palette(highlight); }"
        "QPushButton:checked, QPushButton:pressed {"
        "  border-color: palette(window-text);"
        "  text-decoration: underline;"
        "}")
        .arg(color.name(), color.lightness() > 128 ? "#000000" : "#FFFFFF");
}

} // namespace

void MainWindow::setupCategoriesToolbar()
{
    m_categoriesToolbar = addToolBar(tr("Štítky"));
    m_categoriesToolbar->setObjectName("categoriesToolbar");
    m_categoriesToolbar->setMovable(false);

    const QString iconButtonStyle = secondaryToolbarStyle();

    QAction *newCatAction = m_categoriesToolbar->addAction(QStringLiteral("➕"));
    newCatAction->setToolTip(tr("Vytvořit nový štítek"));
    connect(newCatAction, &QAction::triggered, this, [this] {
        NewCategoryDialog dialog(this);
        if (dialog.exec() == QDialog::Accepted) {
            Category cat = m_categoryManager->addCategory(dialog.categoryName(), dialog.selectedColor());
            if (cat.id > 0) {
                refreshCategoryButtons();
                updateCategoryFilterButtons();
            } else if (!m_categoryManager->lastError().isEmpty()) {
                m_statusLabel->setText(tr("Chyba při vytváření štítku: %1")
                    .arg(m_categoryManager->lastError()));
            }
        }
    });
    if (auto *btn = qobject_cast<QToolButton *>(m_categoriesToolbar->widgetForAction(newCatAction))) {
        btn->setStyleSheet(iconButtonStyle);
    }

    auto *assignCaption = new QLabel(tr("Štítek:"));
    assignCaption->setContentsMargins(4, 0, 4, 0);
    m_categoriesToolbar->addWidget(assignCaption);
    m_categoriesToolbar->addSeparator();

    refreshCategoryButtons();

    m_categoriesToolbar->addSeparator();

    QAction *removeAllAction = m_categoriesToolbar->addAction(QStringLiteral("❌"));
    removeAllAction->setToolTip(tr("Odebrat všechny štítky z obrázku"));
    connect(removeAllAction, &QAction::triggered, this, &MainWindow::onCategoryRemoveAll);
    if (auto *btn = qobject_cast<QToolButton *>(m_categoriesToolbar->widgetForAction(removeAllAction))) {
        btn->setStyleSheet(iconButtonStyle);
    }

    m_categoriesToolbar->addSeparator();

    auto *filterCaption = new QLabel(tr("Filtr:"));
    filterCaption->setContentsMargins(12, 0, 4, 0);
    m_categoriesToolbar->addWidget(filterCaption);

    QAction *clearFiltersAction = m_categoriesToolbar->addAction(QStringLiteral("✕"));
    clearFiltersAction->setToolTip(tr("Odebrat všechny štítky z filtru"));
    connect(clearFiltersAction, &QAction::triggered, this, &MainWindow::clearFilters);
    if (auto *btn = qobject_cast<QToolButton *>(m_categoriesToolbar->widgetForAction(clearFiltersAction))) {
        btn->setStyleSheet(iconButtonStyle);
    }

    m_mainToolbar->addSeparator();
    QAction *toggleCategoriesAction = m_mainToolbar->addAction(
        QIcon(QStringLiteral(":/icons/icon_tags.png")), QString());
    toggleCategoriesAction->setToolTip(tr("Zobrazit/skrýt panel štítků"));
    // Přidáno až PO setupToolbar(), viz applyMainToolbarButtonSize().
    applyMainToolbarButtonSize(
        qobject_cast<QToolButton *>(m_mainToolbar->widgetForAction(toggleCategoriesAction)));
    connect(toggleCategoriesAction, &QAction::triggered, this, [this] {
        bool willBeVisible = !m_categoriesToolbar->isVisible();
        m_categoriesToolbar->setVisible(willBeVisible);
        m_settingsManager->setCategoriesToolbarVisible(willBeVisible);
        if (willBeVisible) {
            updateCategoryFilterButtons();
        }
    });

    addFullscreenPinAction(m_categoriesToolbar, QStringLiteral("categories"));

    bool wasVisible = m_settingsManager->categoriesToolbarVisible();
    m_categoriesToolbar->setVisible(wasVisible);
    m_categoriesToolbar->setStyleSheet(iconButtonStyle);
}

void MainWindow::onCategoryRemoveAll()
{
    const int target = targetIndex();
    if (target < 0 || target >= m_imagePaths.size() || isCapture()) {
        return;
    }

    QString imagePath = m_imagePaths.at(target);
    m_categoryManager->unassignAll(imagePath);
    updateStatus(imagePath);
    updateCategoryButtonStates();

    if (m_categoriesToolbar->isVisible()) {
        updateCategoryFilterButtons();
    }
}

void MainWindow::refreshCategoryButtons()
{
    m_categoryButtons.clear();

    QList<Category> allCategories = m_categoryManager->allCategories();

    for (const Category &cat : allCategories) {
        QPushButton *btn = new QPushButton(cat.name);
        btn->setCheckable(true);
        btn->setFlat(false);

        btn->setAccessibleName(tr("Štítek %1").arg(cat.name));
        btn->setStyleSheet(categoryButtonStyle(cat.color));

        btn->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(btn, &QWidget::customContextMenuRequested, this, [this, cat]() {
            QMenu menu;
            menu.addAction(tr("Přejmenovat"), this, [this, cat] { onCategoryRename(cat.id); });
            menu.addAction(tr("Změnit barvu"), this, [this, cat] { onCategoryChangeColor(cat.id); });
            menu.addSeparator();
            menu.addAction(tr("Odstranit"), this, [this, cat] { onCategoryDelete(cat.id); });
            menu.exec(QCursor::pos());
        });

        connect(btn, &QPushButton::clicked, this, [this, cat] {
            onCategoryButtonToggled(cat.id);
        });

        m_categoryButtons[cat.id] = btn;
    }

    // Pořadí podle databáze, ne podle id v mapě.
    QList<QPushButton *> buttons;
    for (const Category &cat : allCategories) {
        buttons.append(m_categoryButtons.value(cat.id));
    }
    replaceToolbarButtons(m_categoriesToolbar, QStringLiteral("assign"), buttons,
                          firstSeparator(m_categoriesToolbar));

    updateCategoryButtonStates();
}

void MainWindow::onCategoryButtonToggled(int categoryId)
{
    const int target = targetIndex();
    if (target < 0 || target >= m_imagePaths.size() || isCapture()) {
        return;
    }

    QString imagePath = m_imagePaths.at(target);
    QPushButton *btn = m_categoryButtons.value(categoryId);
    if (!btn) return;

    QList<Category> currentCategories = m_categoryManager->categoriesForImage(imagePath);
    bool isAssigned = false;
    for (const Category &cat : currentCategories) {
        if (cat.id == categoryId) {
            isAssigned = true;
            break;
        }
    }

    bool stored = true;
    if (isAssigned) {
        stored = m_categoryManager->unassignCategory(imagePath, categoryId);
    } else {
        if (currentCategories.size() >= 5) {
            QMessageBox::warning(this, tr("Upozornění"),
                tr("Nelze přiřadit více než 5 štítků jednomu obrázku."));
            btn->setChecked(false);
            return;
        }
        stored = m_categoryManager->assignCategory(imagePath, categoryId);
    }

    updateCategoryButtonStates();   // podle databáze, ne podle kliknutí
    updateStatus(imagePath);
    if (!stored) {
        QMessageBox::warning(this, tr("Chyba"),
            tr("Změnu štítku se nepodařilo uložit:\n%1").arg(m_categoryManager->lastError()));
        refreshCategoryButtons();
    }

    if (m_categoriesToolbar->isVisible()) {
        updateCategoryFilterButtons();
    }
}

void MainWindow::updateCategoryButtonStates()
{
    // isCapture(): index sice na platný soubor ukazuje, ale zobrazený snímek
    // obrazovky k němu nepatří — štítek by se přiřadil souboru, který uživatel
    // vůbec nevidí.
    const int target = targetIndex();
    if (target < 0 || target >= m_imagePaths.size() || isCapture()) {
        for (QPushButton *btn : m_categoryButtons) {
            btn->setChecked(false);
            btn->setEnabled(false);
        }
        return;
    }

    QString imagePath = m_imagePaths.at(target);
    QList<Category> currentCategories = m_categoryManager->categoriesForImage(imagePath);

    QSet<int> assignedIds;
    for (const Category &cat : currentCategories) {
        assignedIds.insert(cat.id);
    }

    for (auto it = m_categoryButtons.begin(); it != m_categoryButtons.end(); ++it) {
        QPushButton *btn = it.value();
        bool assigned = assignedIds.contains(it.key());
        btn->setChecked(assigned);
        btn->setEnabled(true);
    }
}

void MainWindow::updateCategoryFilterButtons()
{
    m_categoryFilterButtons.clear();

    QList<Category> allCategories = m_categoryManager->categoriesUsedInPaths(m_unfilteredImagePaths);

    for (const Category &cat : allCategories) {
        QPushButton *btn = new QPushButton(cat.name);
        btn->setCheckable(true);
        btn->setFlat(false);
        btn->setToolTip(tr("Filtrovat podle: %1").arg(cat.name));

        btn->setAccessibleName(tr("Filtr podle štítku %1").arg(cat.name));
        btn->setStyleSheet(categoryButtonStyle(cat.color));

        btn->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(btn, &QWidget::customContextMenuRequested, this, [this, cat]() {
            QMenu menu;
            menu.addAction(tr("Přejmenovat"), this, [this, cat] { onCategoryRename(cat.id); });
            menu.addAction(tr("Změnit barvu"), this, [this, cat] { onCategoryChangeColor(cat.id); });
            menu.addSeparator();
            menu.addAction(tr("Odstranit"), this, [this, cat] { onCategoryDelete(cat.id); });
            menu.exec(QCursor::pos());
        });

        connect(btn, &QPushButton::clicked, this, [this, cat] {
            onCategoryFilterToggled(cat.id);
        });

        if (m_categoryFilterIds.contains(cat.id)) {
            btn->setChecked(true);
        }

        m_categoryFilterButtons[cat.id] = btn;
    }

    QList<QPushButton *> buttons;
    for (const Category &cat : allCategories) {
        buttons.append(m_categoryFilterButtons.value(cat.id));
    }
    // Na konec obsahu (za popisek „Filtr:“), ale před mezeru se špendlíkem.
    replaceToolbarButtons(m_categoriesToolbar, QStringLiteral("filter"), buttons,
                          m_pinSpacerActions.value(m_categoriesToolbar));
}

void MainWindow::onCategoryFilterToggled(int categoryId)
{
    if (!confirmDiscardEdits()) {
        if (QPushButton *btn = m_categoryFilterButtons.value(categoryId)) {
            btn->setChecked(m_categoryFilterIds.contains(categoryId));
        }
        return;
    }
    if (m_categoryFilterIds.contains(categoryId)) {
        m_categoryFilterIds.removeAll(categoryId);
    } else {
        m_categoryFilterIds.append(categoryId);
    }

    onCategoryFilterChanged();
}

void MainWindow::clearFilters()
{
    if (!confirmDiscardEdits()) {
        return;
    }
    m_categoryFilterIds.clear();

    for (QPushButton *btn : m_categoryFilterButtons) {
        btn->setChecked(false);
    }

    onCategoryFilterChanged();
}

void MainWindow::onCategoryFilterChanged()
{
    if (!m_currentFolder.isEmpty()) {
        loadFolder(m_currentFolder);
    }
}

void MainWindow::onCategoryRename(int categoryId)
{
    QList<Category> allCategories = m_categoryManager->allCategories();
    Category currentCategory;
    bool found = false;

    for (const Category &cat : allCategories) {
        if (cat.id == categoryId) {
            currentCategory = cat;
            found = true;
            break;
        }
    }

    if (!found) {
        return;
    }

    bool ok;
    QString newName = QInputDialog::getText(this,
        tr("Přejmenovat štítek"),
        tr("Nové jméno:"),
        QLineEdit::Normal,
        currentCategory.name,
        &ok);

    if (!ok || newName.trimmed().isEmpty()) {
        return;
    }

    if (!m_categoryManager->updateCategory(categoryId, newName.trimmed(), QColor())) {
        QMessageBox::warning(this, tr("Chyba"),
            tr("Nelze přejmenovat štítek. Možná štítek s tímto jménem již existuje."));
        return;
    }

    refreshCategoryButtons();
    if (m_categoriesToolbar->isVisible()) {
        updateCategoryFilterButtons();
    }
}

void MainWindow::onCategoryChangeColor(int categoryId)
{
    QList<Category> allCategories = m_categoryManager->allCategories();
    Category currentCategory;
    bool found = false;

    for (const Category &cat : allCategories) {
        if (cat.id == categoryId) {
            currentCategory = cat;
            found = true;
            break;
        }
    }

    if (!found) {
        return;
    }

    QColor newColor = QColorDialog::getColor(currentCategory.color, this,
        tr("Vyberte novou barvu"));

    if (!newColor.isValid()) {
        return;
    }

    if (!m_categoryManager->updateCategory(categoryId, QString(), newColor)) {
        QMessageBox::warning(this, tr("Chyba"),
            tr("Nelze změnit barvu štítku."));
        return;
    }

    refreshCategoryButtons();
    if (m_categoriesToolbar->isVisible()) {
        updateCategoryFilterButtons();
    }
}

void MainWindow::onCategoryDelete(int categoryId)
{
    QList<Category> allCategories = m_categoryManager->allCategories();
    Category categoryToDelete;
    bool found = false;

    for (const Category &cat : allCategories) {
        if (cat.id == categoryId) {
            categoryToDelete = cat;
            found = true;
            break;
        }
    }

    if (!found) {
        return;
    }

    int result = QMessageBox::warning(this,
        tr("Potvrzení smazání"),
        tr("Opravdu chcete smazat štítek '%1'?\n"
           "Tím se odebere ze všech obrázků, které ho mají přiřazený.").arg(categoryToDelete.name),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);

    if (result != QMessageBox::Yes) {
        return;
    }

    m_categoryManager->deleteCategory(categoryId);
    if (!m_categoryManager->lastError().isEmpty()) {
        m_statusLabel->setText(tr("Chyba při mazání štítku: %1")
            .arg(m_categoryManager->lastError()));
        return;
    }

    refreshCategoryButtons();
    if (m_categoriesToolbar->isVisible()) {
        updateCategoryFilterButtons();
    }

    if (m_currentIndex >= 0 && m_currentIndex < m_imagePaths.size()) {
        updateCategoryButtonStates();
    }
    // Filtr podle smazaného štítku by skryl každý soubor a neměl by tlačítko.
    if (m_categoryFilterIds.removeAll(categoryId) > 0) {
        onCategoryFilterChanged();
    }
}

} // namespace pictureviewer
