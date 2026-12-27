// MainWindow_Layout.cpp — layout switching, dock, fullscreen, overlay toolbar
// QPushButton must be included BEFORE MainWindow.hpp to resolve the
// elaborated-type-specifier "class QPushButton*" in the MainWindow class body.
#include "app/DocumentView.hpp"
#include <QPushButton>
#include "app/MainWindow.hpp"

#include "app/ImageView.hpp"
#include "app/MetadataPanel.hpp"
#include "app/ThumbnailPanel.hpp"

#include <QDockWidget>
#include <QHBoxLayout>
#include <QLabel>
#include <QVBoxLayout>
#include <QResizeEvent>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QCursor>
#include <QPainterPath>
#include <QWidget>

namespace pictureviewer {

void MainWindow::setupDock()
{
    auto *dock = new QDockWidget(tr("Náhledy"), this);
    dock->setObjectName(QStringLiteral("thumbnailDock"));
    dock->setWidget(m_thumbnailPanel);
    dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetClosable);
    addDockWidget(Qt::LeftDockWidgetArea, dock);
    m_thumbnailDock = dock;
    m_togglePanelAction = dock->toggleViewAction();
    m_togglePanelAction->setText(tr("Panel náhledů"));
    m_togglePanelAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+T")));

    m_metadataPanel = new MetadataPanel(this);
    m_metadataDock = new QDockWidget(tr("Informace"), this);
    m_metadataDock->setObjectName(QStringLiteral("metadataDock"));
    m_metadataDock->setWidget(m_metadataPanel);
    m_metadataDock->setFeatures(QDockWidget::DockWidgetMovable);
    addDockWidget(Qt::RightDockWidgetArea, m_metadataDock);
    m_metadataDock->hide();
}

void MainWindow::applyUiLayout(UiLayout layout)
{
    // Jiný vzhled mění obsah středu — video by hrálo dál skryté. (Návrat z celé
    // obrazovky volá se stejným vzhledem a video si obnoví sám.)
    if (layout != m_uiLayout) {
        stopVideoIfPlaying();
    }
    if (m_galleryGridActive) {
        leaveGalleryGrid();
    }

    m_uiLayout = layout;
    m_overlayToolbar->hide();

    switch (layout) {
    case UiLayout::Classic:
        m_thumbnailPanel->setDisplayMode(ThumbnailPanel::DisplayMode::Vertical);
        addDockWidget(Qt::LeftDockWidgetArea, m_thumbnailDock);
        m_thumbnailDock->show();
        m_metadataDock->hide();
        m_mainToolbar->show();
        statusBar()->show();
        break;

    case UiLayout::Filmstrip:
        m_thumbnailPanel->setDisplayMode(ThumbnailPanel::DisplayMode::Horizontal);
        addDockWidget(Qt::BottomDockWidgetArea, m_thumbnailDock);
        m_thumbnailDock->show();
        m_metadataDock->hide();
        m_mainToolbar->show();
        statusBar()->show();
        break;

    case UiLayout::Immersive:
        m_thumbnailDock->hide();
        m_metadataDock->hide();
        m_mainToolbar->hide();
        statusBar()->hide();
        break;

    case UiLayout::Gallery:
        m_metadataDock->hide();
        m_mainToolbar->show();
        statusBar()->show();
        enterGalleryGrid();
        break;

    case UiLayout::Pro:
        m_thumbnailPanel->setDisplayMode(ThumbnailPanel::DisplayMode::Horizontal);
        addDockWidget(Qt::BottomDockWidgetArea, m_thumbnailDock);
        m_thumbnailDock->show();
        m_metadataDock->show();
        m_mainToolbar->show();
        statusBar()->show();
        break;
    }
}

void MainWindow::enterGalleryGrid()
{
    if (m_galleryGridActive) {
        return;
    }
    m_thumbnailDock->hide();
    m_thumbnailDock->setWidget(nullptr);
    m_thumbnailPanel->setDisplayMode(ThumbnailPanel::DisplayMode::Grid);
    m_centralStack->addWidget(m_thumbnailPanel);
    m_centralStack->setCurrentWidget(m_thumbnailPanel);
    m_galleryGridActive = true;
    m_togglePanelAction->setEnabled(false);   // panel je teď uprostřed, dok je prázdný
}

void MainWindow::leaveGalleryGrid()
{
    if (!m_galleryGridActive) {
        return;
    }
    m_togglePanelAction->setEnabled(true);
    m_thumbnailDock->setWidget(m_thumbnailPanel);
    m_centralStack->removeWidget(m_thumbnailPanel);
    // Zobrazený dokument zůstává i v jiném vzhledu.
    m_centralStack->setCurrentWidget(m_contentKind == contentstate::ContentKind::Document
                                         ? static_cast<QWidget *>(m_documentView)
                                         : static_cast<QWidget *>(m_imageView));
    m_galleryGridActive = false;
}

void MainWindow::showGalleryGrid()
{
    if (m_galleryGridActive) {
        m_centralStack->setCurrentWidget(m_thumbnailPanel);
    }
}

void MainWindow::setupOverlayToolbar()
{
    m_overlayToolbar = new QWidget(this);
    m_overlayToolbar->setObjectName("overlayToolbar");
    m_overlayToolbar->setStyleSheet(
        "#overlayToolbar { background-color: rgba(30, 30, 32, 220); border-radius: 22px; }"
        "QToolButton { color: #e8e6df; background: transparent; border: none;"
        "              font-size: 16px; padding: 4px 8px; }"
        "QToolButton:hover { color: #ffffff; background-color: rgba(255, 255, 255, 30);"
        "                    border-radius: 8px; }"
    );

    auto *layout = new QHBoxLayout(m_overlayToolbar);
    layout->setContentsMargins(16, 6, 16, 6);
    layout->setSpacing(6);

    const auto addButton = [this, layout](const QString &glyph, const QString &tooltip, auto slot) {
        auto *button = new QToolButton(m_overlayToolbar);
        button->setText(glyph);
        button->setToolTip(tooltip);
        connect(button, &QToolButton::clicked, this, slot);
        layout->addWidget(button);
    };

    addButton(QStringLiteral("◀"), tr("Předchozí"), &MainWindow::showPreviousImage);
    addButton(QStringLiteral("⏯"), tr("Slideshow"), &MainWindow::toggleSlideshow);
    addButton(QStringLiteral("▶"), tr("Další"), &MainWindow::showNextImage);
    addButton(QStringLiteral("⛶"), tr("Celá obrazovka"), &MainWindow::toggleFullscreen);
    addButton(QStringLiteral("✎"), tr("Přejmenovat"), &MainWindow::renameCurrentImage);
    addButton(QStringLiteral("🗑"), tr("Smazat"), &MainWindow::deleteOrMoveCurrentImage);

    m_overlayToolbar->hide();

    m_overlayHideTimer = new QTimer(this);
    m_overlayHideTimer->setSingleShot(true);
    m_overlayHideTimer->setInterval(2500);
    connect(m_overlayHideTimer, &QTimer::timeout, m_overlayToolbar, &QWidget::hide);

#ifdef Q_OS_MACOS
    // Quick Look a webový náhled jsou nativní pohledy: pohyb myši nad nimi do Qt
    // nedorazí a obyčejný widget by zůstal pod nimi. Lišta je proto také nativní
    // a poloha myši se nad dokumentem hlídá dotazem.
    m_overlayToolbar->setAttribute(Qt::WA_DontCreateNativeAncestors);
    m_overlayToolbar->setAttribute(Qt::WA_NativeWindow);
    auto *mouseWatch = new QTimer(this);
    mouseWatch->setInterval(200);
    connect(mouseWatch, &QTimer::timeout, this, [this, last = QPoint()]() mutable {
        const QPoint position = QCursor::pos();
        const bool moved = position != std::exchange(last, position);
        if (moved && m_uiLayout == UiLayout::Immersive && isActiveWindow()
            && m_centralStack->currentWidget() == m_documentView
            && m_documentView->rect().contains(m_documentView->mapFromGlobal(position))) {
            showOverlayToolbar();
        }
    });
    mouseWatch->start();
#endif
}

void MainWindow::positionOverlayToolbar()
{
    m_overlayToolbar->adjustSize();
    const int x = (width() - m_overlayToolbar->width()) / 2;
    const int y = height() - m_overlayToolbar->height() - 24;
    m_overlayToolbar->move(x, y);
#ifdef Q_OS_MACOS
    // Nativní pohled zaoblení ze stylu neprůhledně vyplní — rohy se oříznou maskou.
    QPainterPath outline;
    outline.addRoundedRect(m_overlayToolbar->rect(), 22, 22);
    m_overlayToolbar->setMask(QRegion(outline.toFillPolygon().toPolygon()));
#endif
}

void MainWindow::showOverlayToolbar()
{
    positionOverlayToolbar();
    m_overlayToolbar->show();
    m_overlayToolbar->raise();
    m_overlayHideTimer->start();
}

// ── Hlášení bez stavového řádku ──────────────────────────────────────────────

void MainWindow::setupStatusOverlay()
{
    m_statusOverlay = new QLabel(this);
    m_statusOverlay->setObjectName(QStringLiteral("statusOverlay"));
    m_statusOverlay->setTextFormat(Qt::PlainText);   // obsahuje názvy souborů
    m_statusOverlay->setWordWrap(true);
    m_statusOverlay->setAlignment(Qt::AlignCenter);
    m_statusOverlay->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_statusOverlay->setStyleSheet(QStringLiteral(
        "background-color: rgba(30, 30, 32, 220); color: #e8e6df; border-radius: 10px;"
        "padding: 8px 14px; font-size: 14px;"));
#ifdef Q_OS_MACOS
    // Nad nativními náhledy dokumentů, stejně jako plovoucí lišta.
    m_statusOverlay->setAttribute(Qt::WA_DontCreateNativeAncestors);
    m_statusOverlay->setAttribute(Qt::WA_NativeWindow);
#endif
    m_statusOverlay->hide();

    m_statusOverlayTimer = new QTimer(this);
    m_statusOverlayTimer->setSingleShot(true);
    m_statusOverlayTimer->setInterval(4000);
    connect(m_statusOverlayTimer, &QTimer::timeout, m_statusOverlay, &QWidget::hide);
}

void MainWindow::showStatusOverlay(const QString &text)
{
    // Jen když stavový řádek není vidět (celá obrazovka, imerzivní vzhled).
    // Vynechá se popis zobrazeného souboru (údaje oddělené „   |   “), průběh
    // (končí „…“) a přehrávání — zbytek jsou výsledky a chyby akcí.
    if (!isVisible() || !statusBar()->isHidden() || text.isEmpty()
        || text.contains(QLatin1String("   |   ")) || text.endsWith(QStringLiteral("…"))
        || text.startsWith(QStringLiteral("Přehráv"))) {
        return;
    }
    m_statusOverlay->setText(text);
    positionStatusOverlay();
    m_statusOverlay->show();
    m_statusOverlay->raise();
    m_statusOverlayTimer->start();
}

void MainWindow::positionStatusOverlay()
{
    const QRect area = m_centralStack->geometry();
    m_statusOverlay->ensurePolished();
    const int textWidth = m_statusOverlay->fontMetrics().horizontalAdvance(m_statusOverlay->text());
    const int width = qBound(100, textWidth + 40, qMax(100, qMin(640, area.width() - 32)));
    m_statusOverlay->resize(width, m_statusOverlay->heightForWidth(width));
    m_statusOverlay->move(area.center().x() - width / 2, area.top() + 16);
#ifdef Q_OS_MACOS
    QPainterPath outline;
    outline.addRoundedRect(m_statusOverlay->rect(), 10, 10);
    m_statusOverlay->setMask(QRegion(outline.toFillPolygon().toPolygon()));
#endif
}

// ── Úvodní nápověda ──────────────────────────────────────────────────────────

void MainWindow::setupEmptyHint()
{
    m_emptyHint = new QWidget(m_centralStack);
    m_emptyHint->setObjectName(QStringLiteral("emptyHint"));
    auto *layout = new QVBoxLayout(m_emptyHint);
    layout->setSpacing(12);
    auto *text = new QLabel(tr("Otevřete složku nebo obrázek, nebo je sem přetáhněte."), m_emptyHint);
    text->setAlignment(Qt::AlignCenter);
    // Plocha obrázku i mřížka jsou tmavé v obou motivech.
    text->setStyleSheet(QStringLiteral("color: #d6d6d6;"));
    layout->addWidget(text);
    auto *button = new QPushButton(tr("Otevřít složku…"), m_emptyHint);
    button->setFocusPolicy(Qt::TabFocus);
    connect(button, &QPushButton::clicked, m_openFolderAction, &QAction::trigger);
    layout->addWidget(button, 0, Qt::AlignHCenter);

    m_centralStack->installEventFilter(this);
    connect(m_centralStack, &QStackedWidget::currentChanged, this, [this] { updateEmptyHint(); });
}

void MainWindow::updateEmptyHint()
{
    if (m_emptyHint == nullptr) {
        return;
    }
    const bool nothingLoaded = m_currentFolder.isEmpty() && m_imagePaths.isEmpty()
        && m_contentKind == contentstate::ContentKind::None
        && !m_scanRunning && !m_restoreProbePending;
    m_emptyHint->setVisible(nothingLoaded);
    if (nothingLoaded) {
        m_emptyHint->adjustSize();
        m_emptyHint->move(m_centralStack->rect().center() - m_emptyHint->rect().center());
        m_emptyHint->raise();
    }
}

void MainWindow::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    if (m_statusOverlay != nullptr && m_statusOverlay->isVisible()) {
        positionStatusOverlay();
    }
    if (m_overlayToolbar != nullptr && m_overlayToolbar->isVisible()) {
        positionOverlayToolbar();
    }
}

} // namespace pictureviewer
