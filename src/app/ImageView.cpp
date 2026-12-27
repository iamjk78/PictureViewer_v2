#include "app/ImageView.hpp"

#include <cmath>
#include <numbers>

#include "core/PdfHandler.hpp"

#include "core/SafeImage.hpp"
#include <QBrush>
#include <QContextMenuEvent>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QImageReader>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QMovie>
#include <QPainter>
#include <QPixmap>
#include <QResizeEvent>
#include <QRubberBand>
#include <QScrollBar>
#include <QSize>
#include <QTimer>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QtConcurrent>
#include <QTransform>
#include <QWheelEvent>

namespace {

constexpr double kZoomStep = 1.15;
constexpr double kZoomMin = 0.05;
constexpr int kPlaceholderWidth = 1200;
constexpr int kPlaceholderHeight = 800;

QPixmap createPlaceholderPixmap()
{
    QPixmap pixmap(kPlaceholderWidth, kPlaceholderHeight);
    pixmap.fill(QColor("#2f3640"));
    return pixmap;
}

} // namespace

namespace pictureviewer {

namespace {
// Menší PDF se otevře hned; větší se čte na pozadí, aby šlo listovat dál.
constexpr qint64 kImmediatePdfBytes = 1024 * 1024;
// Větší soubory se do paměti nenačítají.
constexpr qint64 kMaxBufferedBytes = 200 * 1024 * 1024;
} // namespace

ImageView::ImageView(QWidget *parent)
    : QGraphicsView(parent)
    , m_scene(new QGraphicsScene(this))
    , m_pixmapItem(m_scene->addPixmap(createPlaceholderPixmap()))
    , m_zoomLevel(1.0)
    , m_manuallyZoomed(false)
    , m_pdfHandler(std::make_unique<PdfHandler>())
    , m_currentPdfPage(0)
{
    setScene(m_scene);
    setDragMode(QGraphicsView::ScrollHandDrag);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setResizeAnchor(QGraphicsView::AnchorViewCenter);
    setBackgroundBrush(QBrush(QColor("#1e1e1e")));
    setFrameShape(QFrame::NoFrame);
    // Bilineární filtrování při škálování — bez něj jsou zmenšené obrázky
    // zubaté (nearest-neighbor) a zvětšené kostičkované.
    setRenderHints(QPainter::SmoothPixmapTransform | QPainter::Antialiasing);
    m_scene->setSceneRect(m_pixmapItem->boundingRect());

    // Debounce pro re-render PDF: renderovat až po ustálení zoomu,
    // ne při každém kroku kolečka myši.
    m_pdfRerenderTimer = new QTimer(this);
    m_pdfRerenderTimer->setSingleShot(true);
    m_pdfRerenderTimer->setInterval(250);
    connect(m_pdfRerenderTimer, &QTimer::timeout, this, &ImageView::rerenderPdfForZoom);

    // Vykreslení stránky běží na UI vlákně a nejde přerušit — u větších PDF se
    // proto počká, jestli uživatel nelistuje dál, a soubor se čte na pozadí.
    m_pdfFirstRenderTimer = new QTimer(this);
    m_pdfFirstRenderTimer->setSingleShot(true);
    m_pdfFirstRenderTimer->setInterval(250);
    connect(m_pdfFirstRenderTimer, &QTimer::timeout, this, &ImageView::readPendingPdf);

    fitToWindow();
}

ImageView::~ImageView()
{
    cancelPendingLoad();
    // Animace čte z členu m_movieData — musí zaniknout dřív než on.
    stopAnimation();
}

void ImageView::cancelPendingLoad()
{
    if (m_readCancel) {
        *m_readCancel = true;
        m_readCancel.reset();
    }
    m_pendingPdf.clear();
    m_readingAnimation = false;
    m_pdfFirstRenderTimer->stop();
}

void ImageView::readInBackground(const QString &path,
                                 std::function<void(const std::optional<QByteArray> &)> done)
{
    const CancelFlag cancel = makeCancelFlag();
    m_readCancel = cancel;
    auto *watcher = new QFutureWatcher<std::optional<QByteArray>>(this);
    connect(watcher, &QFutureWatcher<std::optional<QByteArray>>::finished, this,
            [watcher, cancel, done = std::move(done)] {
        watcher->deleteLater();
        if (!*cancel) {
            done(watcher->result());
        }
    });
    watcher->setFuture(QtConcurrent::run(ioPool(), [path, cancel] {
        return readUnlessCancelled(path, kMaxBufferedBytes + 1, *cancel);
    }));
}

void ImageView::clearImage()
{
    cancelPendingLoad();
    stopAnimation();
    if (m_cropMode) { exitCropMode(); }
    m_hasCrop = false;
    m_pdfHandler->unload();
    m_pdfRerenderTimer->stop();
    m_pixmapItem->setPixmap(createPlaceholderPixmap());
    m_image = {};
    m_scene->setSceneRect(m_pixmapItem->boundingRect());
    m_zoomLevel = 1.0;
    m_manuallyZoomed = false;
    m_hasContent = false;
    setTransform(QTransform());
    fitToWindow();
}

void ImageView::emitZoomChanged()
{
    // Zoom % má smysl jen pro obrázky (100 % = 1:1 pixel). U PDF se rozlišení
    // renderu přizpůsobuje zoomu, takže transform scale neodpovídá vizuálnímu
    // zvětšení; prázdný pohled žádný zoom nemá. V obou případech pošleme -1,
    // což indikátor ve status baru skryje.
    const bool meaningful = m_hasContent && !isPdfLoaded();
    emit zoomChanged(meaningful ? m_zoomLevel * 100.0 : -1.0);
}

bool ImageView::loadImage(const QString &path)
{
    // QImageReader s autoTransform aplikuje EXIF orientaci (fotky z mobilu);
    // prosté QPixmap(path) ji ignoruje.
    QBuffer buffer;
    QImageReader reader;
    setImageSource(reader, buffer, path);
    reader.setAutoTransform(true);
    return setImage(reader.read());
}

bool ImageView::setImage(const QImage &image)
{
    if (image.isNull()) {
        return false;
    }

    cancelPendingLoad();
    // Uvolnit případné PDF/GIF — jinak by PageDown/zoom re-render dál pracoval
    // se stránkami dokumentu nebo by pod statickým obrázkem běžela animace.
    stopAnimation();
    m_pdfHandler->unload();
    m_pdfRerenderTimer->stop();

    showImageReset(image);
    return true;
}

bool ImageView::loadAnimation(const QString &path)
{
    cancelPendingLoad();
    QFile file(path);
    const bool readable = file.size() <= kMaxBufferedBytes && file.open(QIODevice::ReadOnly);
    return playAnimation(readable ? file.readAll() : QByteArray());
}

void ImageView::requestAnimation(const QString &path)
{
    cancelPendingLoad();
    m_readingAnimation = true;
    readInBackground(path, [this, path](const std::optional<QByteArray> &data) {
        m_readingAnimation = false;
        const bool animated = data && data->size() <= kMaxBufferedBytes && playAnimation(*data);
        emit animationLoaded(path, animated);
    });
}

bool ImageView::playAnimation(const QByteArray &data)
{
    // Jen skutečný GIF: Qt pozná formát podle obsahu, takže přejmenované SVG by
    // se jinak vykreslilo bez očištění (viz core/SafeImage).
    if (!data.startsWith("GIF8")) {
        return false;
    }
    stopAnimation();
    // Stejně jako showImageReset: ořez z předchozího obrázku nesmí přežít (hasCrop()
    // by zůstalo true a "Kopírovat obrázek" by šlo větví pro výřez).
    if (m_cropMode) { exitCropMode(); }
    m_hasCrop = false;
    m_pdfHandler->unload();
    m_pdfRerenderTimer->stop();

    m_movieData.setData(data);
    m_movieData.open(QIODevice::ReadOnly);
    // Jednosnímkový GIF je obyčejný obrázek (jde otočit a oříznout).
    QImageReader probe(&m_movieData, "gif");
    const bool animated = !probe.read().isNull() && probe.canRead();
    m_movieData.seek(0);
    if (!animated) {
        stopAnimation();
        return false;
    }
    m_movie = new QMovie(&m_movieData, "gif", this);
    if (!m_movie->isValid()) {
        stopAnimation();
        return false;
    }

    // Každý snímek přemaluje pixmapu. Rozměry snímků jsou konstantní, takže
    // scénu a fit stačí nastavit jednou (níže z prvního snímku).
    connect(m_movie, &QMovie::frameChanged, this, [this] {
        m_pixmapItem->setPixmap(m_movie->currentPixmap());
    });

    m_image = {};
    m_movie->jumpToFrame(0);
    m_pixmapItem->setPixmap(m_movie->currentPixmap());
    m_scene->setSceneRect(m_pixmapItem->boundingRect());
    m_hasContent = true;
    m_zoomLevel = 1.0;
    m_manuallyZoomed = false;
    setTransform(QTransform());
    applyInitialFit();

    m_movie->start();
    return true;
}

void ImageView::stopAnimation()
{
    if (m_movie != nullptr) {
        m_movie->stop();
        delete m_movie;   // má parent this; delete ho korektně odpojí
        m_movie = nullptr;
    }
    m_movieData.close();
    m_movieData.setData(QByteArray());
}

void ImageView::showImageReset(const QImage &image)
{
    if (m_cropMode) { exitCropMode(); }
    m_hasCrop = false;
    m_pixmapItem->setPixmap(QPixmap::fromImage(image));
    m_image = image;
    m_scene->setSceneRect(m_pixmapItem->boundingRect());
    m_zoomLevel = 1.0;
    m_manuallyZoomed = false;
    m_hasContent = true;
    setTransform(QTransform());
    applyInitialFit();
}

void ImageView::fitToWindow()
{
    if (m_pixmapItem->pixmap().isNull()) {
        return;
    }

    fitInView(m_pixmapItem, Qt::KeepAspectRatio);
    m_zoomLevel = transform().m11();
    m_manuallyZoomed = false;
    emitZoomChanged();
}

void ImageView::setShrinkToFitEnabled(bool enabled)
{
    m_shrinkToFitEnabled = enabled;
    if (m_hasContent && !isPdfLoaded() && !m_manuallyZoomed) {
        applyInitialFit();
    }
}

void ImageView::setZoomToFitEnabled(bool enabled)
{
    m_zoomToFitEnabled = enabled;
    if (m_hasContent && !isPdfLoaded() && !m_manuallyZoomed) {
        applyInitialFit();
    }
}

void ImageView::applyInitialFit()
{
    if (m_pixmapItem->pixmap().isNull()) {
        return;
    }

    // Volba zmenšit/zvětšit na okno platí jen pro statické obrázky. Stránka PDF
    // se renderuje v rozlišení odvozeném z viewportu a devicePixelRatio, takže
    // "1:1 pixmapy" neznamená 1:1 dokumentu — na HiDPI displeji by se stránka
    // zobrazila dvojnásobně zvětšená. PDF proto vždy plné přizpůsobení oknu.
    if (isPdfLoaded()) {
        fitToWindow();
        return;
    }

    const QRectF pixmapRect = m_pixmapItem->boundingRect();
    // Velikost BEZ posuvníků: viewport()->size() závisí na tom, jestli se právě
    // posuvníky zobrazují, a ty zase závisí na zvoleném měřítku — na hraně (obrázek
    // se do okna "jen tak" nevejde) to vedlo k nekonečné smyčce resize ↔ posuvníky
    // ↔ přizpůsobení a UI vlákno se zaseklo na 100 % CPU.
    const QSize viewportSize = maximumViewportSize();
    if (pixmapRect.isEmpty() || viewportSize.isEmpty()) {
        fitToWindow();
        return;
    }

    const double fitScale = qMin(viewportSize.width() / pixmapRect.width(),
                                  viewportSize.height() / pixmapRect.height());

    double scale = 1.0;
    if (fitScale < 1.0) {
        scale = m_shrinkToFitEnabled ? fitScale : 1.0;
    } else if (fitScale > 1.0) {
        scale = m_zoomToFitEnabled ? fitScale : 1.0;
    }

    QTransform transform;
    transform.scale(scale, scale);
    setTransform(transform);
    centerOn(m_pixmapItem);
    m_zoomLevel = scale;
    m_manuallyZoomed = false;
    emitZoomChanged();
}

void ImageView::resetZoom()
{
    setTransform(QTransform());
    m_zoomLevel = 1.0;
    m_manuallyZoomed = true;
    emitZoomChanged();
}

void ImageView::zoomIn()
{
    applyZoom(kZoomStep);
}

void ImageView::zoomOut()
{
    applyZoom(1.0 / kZoomStep);
}

void ImageView::rotateBy(int degrees)
{
    // Otáčíme jen statické obrázky. U PDF by rotaci přepsal re-render při zoomu,
    // u GIFu další snímek — proto je tam neumožňujeme. Čistě vizuální (neukládá).
    if (!m_hasContent || isPdfLoaded() || m_movie != nullptr) {
        return;
    }
    const QPixmap current = m_pixmapItem->pixmap();
    if (current.isNull()) {
        return;
    }

    QTransform rotation;
    rotation.rotate(degrees);
    if (!m_image.isNull()) {
        m_image = m_image.transformed(rotation, Qt::SmoothTransformation);
        m_pixmapItem->setPixmap(QPixmap::fromImage(m_image));
    } else {
        m_pixmapItem->setPixmap(current.transformed(rotation, Qt::SmoothTransformation));
    }
    m_scene->setSceneRect(m_pixmapItem->boundingRect());
    setTransform(QTransform());
    applyInitialFit();
    emit imageModified();
}

void ImageView::rotateLeft()
{
    rotateBy(-90);
}

void ImageView::rotateRight()
{
    rotateBy(90);
}

QImage ImageView::displayedImage() const
{
    // Platí i pro PDF před prvním vykreslením — placeholder není obsah.
    if (!m_hasContent) {
        return {};
    }
    if (!m_image.isNull()) {
        return m_image;
    }
    const QPixmap pixmap = m_pixmapItem->pixmap();
    return pixmap.isNull() ? QImage() : pixmap.toImage();
}

// ── Crop mode ─────────────────────────────────────────────────────────────────

void ImageView::setCropMode(bool active)
{
    if (m_cropMode == active) {
        return;
    }
    m_cropMode = active;
    if (active) {
        setDragMode(QGraphicsView::NoDrag);
        viewport()->setCursor(Qt::CrossCursor);
    } else {
        setDragMode(QGraphicsView::ScrollHandDrag);
        viewport()->unsetCursor();
        if (m_rubberBand) {
            m_rubberBand->hide();
        }
    }
    emit cropModeChanged(active);
}

void ImageView::exitCropMode()
{
    m_cropMode = false;
    setDragMode(QGraphicsView::ScrollHandDrag);
    viewport()->unsetCursor();
    if (m_rubberBand) {
        m_rubberBand->hide();
    }
    emit cropModeChanged(false);
}

void ImageView::applyCropFromViewport(const QRect &viewportRect)
{
    // U GIFu by ořez hned přemaloval další snímek animace, přitom by zůstal
    // příznak "upraveno" a Uložit by originál přepsalo jednosnímkovým JPEGem
    // pod příponou .gif. Ořez animace proto neumožňujeme (stejně jako otočení,
    // viz rotateBy()). PDF naopak ořezat jde — viz konec funkce.
    if (m_movie != nullptr) {
        return;
    }

    const bool wasPdf = isPdfLoaded();

    // Viewport souřadnice → scene souřadnice → souřadnice pixmapy
    QPointF sceneTopLeft     = mapToScene(viewportRect.topLeft());
    QPointF sceneBottomRight = mapToScene(viewportRect.bottomRight());

    QPointF itemTopLeft     = m_pixmapItem->mapFromScene(sceneTopLeft);
    QPointF itemBottomRight = m_pixmapItem->mapFromScene(sceneBottomRight);

    QRectF itemRect = QRectF(itemTopLeft, itemBottomRight).normalized();
    itemRect = itemRect.intersected(m_pixmapItem->boundingRect());

    if (itemRect.width() < 2 || itemRect.height() < 2) {
        return;
    }

    QPixmap cropped = m_pixmapItem->pixmap().copy(itemRect.toRect());
    if (cropped.isNull()) {
        return;
    }

    if (!m_image.isNull()) {
        m_image = m_image.copy(itemRect.toRect());
    }
    m_pixmapItem->setPixmap(cropped);
    m_scene->setSceneRect(m_pixmapItem->boundingRect());
    m_hasCrop = true;

    // Výřez stránky PDF přestává být dokumentem — dokument uvolníme, jinak by
    // re-render při zoomu výřez zahodil a otočení by se kvůli pojistce
    // v rotateBy() tiše neprovedlo. Dál se s ním pracuje jako se snímkem
    // obrazovky: jde ho otočit a uložit jako obrázek.
    if (wasPdf) {
        m_pdfHandler->unload();
        m_pdfRerenderTimer->stop();
    }

    // Přizpůsobit výřez oknu
    fitInView(m_pixmapItem, Qt::KeepAspectRatio);
    // Skutečné měřítko po fitInView (jinak by ukazatel hlásil 100 % a další zoom
    // by se počítal od špatné hodnoty — stejná konvence jako applyInitialFit).
    m_zoomLevel = transform().m11();
    m_manuallyZoomed = false;
    emitZoomChanged();
    if (wasPdf) {
        emit detachedFromSourceFile();
    }
    emit imageModified();
}

void ImageView::contextMenuEvent(QContextMenuEvent *event)
{
    // V crop módu pravý klik cancel mode, nekontextové menu
    if (m_cropMode) {
        exitCropMode();
        event->accept();
        return;
    }
    emit contextMenuRequested(event->globalPos());
    event->accept();
}

void ImageView::keyPressEvent(QKeyEvent *event)
{
    switch (event->key()) {
    case Qt::Key_Plus:
    case Qt::Key_Equal:
        zoomIn();
        event->accept();
        return;
    case Qt::Key_Minus:
        zoomOut();
        event->accept();
        return;
    case Qt::Key_0:
    case Qt::Key_Space:
        resetZoom();
        event->accept();
        return;
    case Qt::Key_Escape:
        if (m_cropMode) {
            exitCropMode();
            event->accept();
            return;
        }
        event->ignore();
        return;
    default:
        event->ignore();
        return;
    }
}

void ImageView::resizeEvent(QResizeEvent *event)
{
    QGraphicsView::resizeEvent(event);

    if (!m_pixmapItem->pixmap().isNull() && !m_manuallyZoomed) {
        if (isPdfLoaded()) {
            fitToWindow();
            m_pdfRerenderTimer->start();   // přizpůsobit rozlišení nové velikosti okna
        } else {
            applyInitialFit();
        }
    }
}

void ImageView::wheelEvent(QWheelEvent *event)
{
    if (event->angleDelta().y() > 0) {
        zoomIn();
        event->accept();
        return;
    }

    if (event->angleDelta().y() < 0) {
        zoomOut();
        event->accept();
        return;
    }

    QGraphicsView::wheelEvent(event);
}

void ImageView::mousePressEvent(QMouseEvent *event)
{
    if (m_cropMode && event->button() == Qt::LeftButton) {
        m_cropOrigin = event->pos();
        if (!m_rubberBand) {
            m_rubberBand = new QRubberBand(QRubberBand::Rectangle, viewport());
        }
        m_rubberBand->setGeometry(QRect(m_cropOrigin, QSize()));
        m_rubberBand->show();
        event->accept();
        return;
    }

    if (event->button() == Qt::MiddleButton) {
        resetZoom();
        event->accept();
        return;
    }

    QGraphicsView::mousePressEvent(event);
}

void ImageView::mouseMoveEvent(QMouseEvent *event)
{
    if (m_cropMode && m_rubberBand && m_rubberBand->isVisible()) {
        m_rubberBand->setGeometry(QRect(m_cropOrigin, event->pos()).normalized());
        event->accept();
        return;
    }
    QGraphicsView::mouseMoveEvent(event);
}

void ImageView::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_cropMode && event->button() == Qt::LeftButton && m_rubberBand) {
        QRect selection = QRect(m_cropOrigin, event->pos()).normalized();
        m_rubberBand->hide();

        if (selection.width() > 5 && selection.height() > 5) {
            applyCropFromViewport(selection);
        }

        exitCropMode();
        event->accept();
        return;
    }
    QGraphicsView::mouseReleaseEvent(event);
}

void ImageView::applyZoom(double factor)
{
    const double nextZoom = m_zoomLevel * factor;
    if (nextZoom < kZoomMin) {
        return;
    }

    scale(factor, factor);
    m_zoomLevel = nextZoom;
    m_manuallyZoomed = true;
    emitZoomChanged();

    if (isPdfLoaded()) {
        m_pdfRerenderTimer->start();
    }
}

bool ImageView::loadPdf(const QString &path)
{
    if (!m_pendingPdf.isEmpty() && path == m_pendingPdf) {
        return true;   // totéž PDF se už čte
    }
    cancelPendingLoad();
    stopAnimation();
    m_currentPdfPage = 0;
    if (QFileInfo(path).size() <= kImmediatePdfBytes) {
        if (!m_pdfHandler->load(path)) {
            return false;
        }
        renderPdfPage(0);
        return true;
    }

    // Pod novým souborem nesmí zůstat obrázek toho předchozího.
    if (m_cropMode) { exitCropMode(); }
    m_hasCrop = false;
    m_pdfHandler->unload();
    m_pdfRerenderTimer->stop();
    m_pixmapItem->setPixmap(createPlaceholderPixmap());
    m_image = {};
    m_scene->setSceneRect(m_pixmapItem->boundingRect());
    m_hasContent = false;
    m_pendingPdf = path;
    m_pdfFirstRenderTimer->start();
    return true;
}

void ImageView::readPendingPdf()
{
    const QString path = m_pendingPdf;
    if (path.isEmpty()) {
        return;
    }
    auto finish = [this, path](bool loaded) {
        m_pendingPdf.clear();
        if (loaded) {
            renderPdfPage(0);
            emit pdfLoaded();
        } else {
            emit pdfLoadFailed(path);
        }
    };
    // Obří PDF se do paměti nenačítá — otevře se přímo ze souboru.
    if (QFileInfo(path).size() > kMaxBufferedBytes) {
        finish(m_pdfHandler->load(path));
        return;
    }
    readInBackground(path, [this, finish](const std::optional<QByteArray> &data) {
        finish(data && m_pdfHandler->load(*data));
    });
}

void ImageView::renderPdfPage(int pageIndex)
{
    if (!m_pdfHandler->isLoaded() || pageIndex < 0 || pageIndex >= m_pdfHandler->pageCount()) {
        return;
    }

    // Rozlišení podle viewportu a DPI displeje (Retina = 2×), se zachováním
    // poměru stran stránky — fixní velikost by stránku deformovala a na
    // HiDPI displejích rozmazala.
    const qreal dpr = devicePixelRatioF();
    const int targetWidth = qMax(600, static_cast<int>(viewport()->width() * dpr));

    QImage image = m_pdfHandler->renderPage(pageIndex, pdfRenderSize(pageIndex, targetWidth));
    if (image.isNull()) {
        // Poškozená stránka: jinak by zůstal vidět předchozí obsah a listování
        // by se přes ni nedostalo dál.
        image = QImage(targetWidth, qRound(targetWidth * std::numbers::sqrt2), QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        QFont font = painter.font();
        font.setPixelSize(qMax(12, targetWidth / 30));
        painter.setFont(font);
        painter.setPen(Qt::darkGray);
        painter.drawText(image.rect(), Qt::AlignCenter, tr("Tuto stránku nelze zobrazit."));
    }

    showImageReset(image);

    m_currentPdfPage = pageIndex;
    emit pdfPageChanged(pageIndex + 1, m_pdfHandler->pageCount());
}

QSize ImageView::pdfRenderSize(int pageIndex, int targetWidth) const
{
    const QSizeF pageSize = m_pdfHandler->pageSize(pageIndex);
    QSize size;
    if (pageSize.isValid() && pageSize.width() > 0) {
        size = QSize(targetWidth, qRound(targetWidth * pageSize.height() / pageSize.width()));
    } else {
        // Fallback, když rozměr stránky není dostupný — výchozí poměr 4:3.
        size = QSize(targetWidth, qRound(targetWidth * 4.0 / 3.0));
    }
    // Strop na počet pixelů: šířka je omezená, výška ne — úzká dlouhá stránka
    // (nebo podvržený soubor) by při šířce 8192 dala gigabajty na jednu kopii a
    // render běží na UI vlákně (OOM / zamrznutí). Zmenšují se obě strany poměrně.
    constexpr qint64 kMaxPixels = 64LL * 1000 * 1000;
    const qint64 pixels = static_cast<qint64>(size.width()) * size.height();
    if (pixels > kMaxPixels) {
        const double factor = std::sqrt(static_cast<double>(kMaxPixels) / static_cast<double>(pixels));
        size = QSize(qMax(1, qRound(size.width() * factor)), qMax(1, qRound(size.height() * factor)));
    }
    return size;
}

void ImageView::rerenderPdfForZoom()
{
    if (!isPdfLoaded() || !m_hasContent || m_pixmapItem->pixmap().isNull()) {
        return;
    }

    const qreal dpr = devicePixelRatioF();
    const qreal scale = transform().m11();
    const int currentWidth = m_pixmapItem->pixmap().width();

    // Cílová šířka: 1 pixel pixmapy = 1 fyzický pixel displeje při aktuálním zoomu
    qreal desiredWidth = qBound(600.0, currentWidth * scale * dpr, 8192.0);
    if (qAbs(desiredWidth / currentWidth - 1.0) < 0.2) {
        return;   // rozdíl pod 20 % — re-render by nepřinesl viditelné zlepšení
    }

    const QSize renderSize = pdfRenderSize(m_currentPdfPage, static_cast<int>(desiredWidth));
    if (renderSize.width() == currentWidth) {
        return;   // strop pixelů — větší rozlišení už nejde, zbytečně se nerenderuje znovu
    }
    const QImage image = m_pdfHandler->renderPage(m_currentPdfPage, renderSize);
    if (image.isNull()) {
        return;
    }

    // Vyměnit pixmapu při zachování vizuální velikosti a středu pohledu
    const QPointF oldCenter = mapToScene(viewport()->rect().center());
    const qreal ratio = static_cast<qreal>(image.width()) / currentWidth;

    m_pixmapItem->setPixmap(QPixmap::fromImage(image));
    m_image = image;
    m_scene->setSceneRect(m_pixmapItem->boundingRect());

    const qreal newScale = scale / ratio;
    setTransform(QTransform::fromScale(newScale, newScale));
    m_zoomLevel = newScale;
    centerOn(oldCenter * ratio);
}

bool ImageView::nextPage()
{
    if (!isPdfLoaded()) {
        return false;
    }

    if (m_currentPdfPage + 1 >= m_pdfHandler->pageCount()) {
        return false;
    }

    renderPdfPage(m_currentPdfPage + 1);
    return true;
}

bool ImageView::previousPage()
{
    if (!isPdfLoaded()) {
        return false;
    }

    if (m_currentPdfPage == 0) {
        return false;
    }

    renderPdfPage(m_currentPdfPage - 1);
    return true;
}

bool ImageView::goToPage(int pageIndex)
{
    if (!isPdfLoaded()) {
        return false;
    }
    if (pageIndex < 0 || pageIndex >= m_pdfHandler->pageCount()) {
        return false;
    }
    renderPdfPage(pageIndex);
    return true;
}

bool ImageView::isPdfLoaded() const
{
    return m_pdfHandler && m_pdfHandler->isLoaded();
}

int ImageView::currentPdfPage() const
{
    return m_pdfHandler ? m_currentPdfPage : -1;
}

int ImageView::pdfPageCount() const
{
    return m_pdfHandler ? m_pdfHandler->pageCount() : 0;
}

void ImageView::emitCurrentPdfPageInfo()
{
    if (isPdfLoaded()) {
        emit pdfPageChanged(m_currentPdfPage + 1, m_pdfHandler->pageCount());
    }
}

} // namespace pictureviewer
