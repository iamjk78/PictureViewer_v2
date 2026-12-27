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
#include <QHBoxLayout>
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

    m_categoriesToolbar->addWidget(new QLabel(tr("Filtr:")));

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
    QAction *oldContainerAction = nullptr;
    for (QAction *action : m_categoriesToolbar->actions()) {
        QWidget *widget = m_categoriesToolbar->widgetForAction(action);
        if (widget && widget->objectName() == "categoryButtonsContainer") {
            oldContainerAction = action;
            break;
        }
    }

    for (QPushButton *btn : m_categoryButtons) {
        btn->deleteLater();
    }
    m_categoryButtons.clear();

    if (oldContainerAction) {
        removeToolbarContainer(m_categoriesToolbar, oldContainerAction);
    }

    QWidget *newContainer = new QWidget(this);
    newContainer->setObjectName("categoryButtonsContainer");
    QHBoxLayout *layout = new QHBoxLayout(newContainer);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);

    QList<Category> allCategories = m_categoryManager->allCategories();

    for (const Category &cat : allCategories) {
        QPushButton *btn = new QPushButton(cat.name);
        btn->setCheckable(true);
        btn->setFlat(false);

        QString colorStr = cat.color.name();
        int lightness = cat.color.lightness();
        QString textColor = lightness > 128 ? "#000000" : "#FFFFFF";

        btn->setStyleSheet(QString(
            "QPushButton {"
            "  background-color: %1;"
            "  color: %2;"
            "  border: 2px solid #ccc;"
            "  border-radius: 4px;"
            "  padding: 2px 6px;"
            "  font-weight: bold;"
            "  font-size: 14px;"
            "  min-height: 30px;"
            "}"
            "QPushButton:checked, QPushButton:pressed {"
            "  border: 3px solid #333;"
            "}"
        ).arg(colorStr, textColor));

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

        layout->addWidget(btn);
        m_categoryButtons[cat.id] = btn;
    }

    layout->addStretch();

    QList<QAction*> actions = m_categoriesToolbar->actions();
    if (actions.size() >= 2) {
        m_categoriesToolbar->insertWidget(actions.at(1), newContainer);
    } else {
        addToolbarContent(m_categoriesToolbar, newContainer);
    }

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
    QAction *oldContainerAction = nullptr;
    for (QAction *action : m_categoriesToolbar->actions()) {
        QWidget *widget = m_categoriesToolbar->widgetForAction(action);
        if (widget && widget == m_filterButtonsContainer) {
            oldContainerAction = action;
            break;
        }
    }

    for (QPushButton *btn : m_categoryFilterButtons) {
        btn->deleteLater();
    }
    m_categoryFilterButtons.clear();

    if (oldContainerAction) {
        removeToolbarContainer(m_categoriesToolbar, oldContainerAction);
    }

    QWidget *newContainer = new QWidget(this);
    newContainer->setObjectName("filterButtonsContainer");
    QHBoxLayout *layout = new QHBoxLayout(newContainer);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);

    QList<Category> allCategories = m_categoryManager->categoriesUsedInPaths(m_unfilteredImagePaths);

    for (const Category &cat : allCategories) {
        QPushButton *btn = new QPushButton(cat.name);
        btn->setCheckable(true);
        btn->setFlat(false);
        btn->setToolTip(tr("Filtrovat podle: %1").arg(cat.name));

        QString colorStr = cat.color.name();
        int lightness = cat.color.lightness();
        QString textColor = lightness > 128 ? "#000000" : "#FFFFFF";

        btn->setStyleSheet(QString(
            "QPushButton {"
            "  background-color: %1;"
            "  color: %2;"
            "  border: 2px solid #ccc;"
            "  border-radius: 4px;"
            "  padding: 2px 6px;"
            "  font-weight: bold;"
            "  font-size: 14px;"
            "  min-height: 30px;"
            "}"
            "QPushButton:checked, QPushButton:pressed {"
            "  border: 3px solid #333;"
            "}"
        ).arg(colorStr, textColor));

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

        layout->addWidget(btn);
        m_categoryFilterButtons[cat.id] = btn;
    }

    layout->addStretch();

    // Kontejner patří na konec obsahu (za popisek „Filtr:"), ale VŽDY před
    // špendlík — addToolbarContent() to zajistí. (Dřív se sem hledala kotva
    // podle textu akce popisku, jenže ten je přidaný jako widget a jeho akce
    // má prázdný text, takže se nikdy nenašla a kontejner skončil až za
    // špendlíkem — ten pak vypadal posunutý doprostřed řádku.)
    m_filterButtonsContainer = newContainer;
    addToolbarContent(m_categoriesToolbar, newContainer);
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
