#pragma once

#include "core/CancellableRead.hpp"
#include <QBuffer>
#include <QGraphicsView>
#include <QImage>
#include <functional>
#include <memory>

class QGraphicsPixmapItem;
class QGraphicsScene;
class QContextMenuEvent;
class QKeyEvent;
class QMouseEvent;
class QMovie;
class QRubberBand;
class QSize;
class QString;
class QResizeEvent;
class QTimer;
class QWheelEvent;

namespace pictureviewer {

class PdfHandler;

class ImageView : public QGraphicsView
{
    Q_OBJECT

public:
    explicit ImageView(QWidget *parent = nullptr);
    ~ImageView();

    void clearImage();
    bool loadImage(const QString &path);
    bool setImage(const QImage &image);   // zobrazí už dekódovaný obrázek (cache/worker)
    // Větší soubory se nesmí číst na UI vlákně: GIF přes requestAnimation().
    static constexpr qint64 kImmediateGifBytes = 256 * 1024;
    bool loadAnimation(const QString &path);   // přehraje animovaný GIF přes QMovie
    // Přečte GIF na pozadí a ohlásí animationLoaded().
    void requestAnimation(const QString &path);
    // true = zobrazeno, nebo se větší soubor čte na pozadí (viz pdfLoadFailed()).
    bool loadPdf(const QString &path);
    // Uživatel přešel jinam: ukončí čtení na pozadí a jeho výsledek zahodí.
    void cancelPendingLoad();
    // Velké PDF nebo GIF se ještě čte.
    bool isLoadPending() const { return !m_pendingPdf.isEmpty() || m_readingAnimation; }
    void fitToWindow();
    void resetZoom();
    void zoomIn();
    void zoomOut();

    // Výchozí chování při automatickém přizpůsobení statického obrázku oknu
    // (při načtení souboru nebo při resize okna, pokud uživatel ručně nezoomoval).
    // Netýká se PDF. Když se aktuálně zobrazený obrázek nezoomoval ručně, změna
    // se na něj ihned promítne.
    void setShrinkToFitEnabled(bool enabled);
    void setZoomToFitEnabled(bool enabled);
    void rotateLeft();    // otočit zobrazený obrázek o 90° proti směru hodin
    void rotateRight();   // otočit zobrazený obrázek o 90° po směru hodin

    // PDF navigation
    bool nextPage();
    bool previousPage();
    bool goToPage(int pageIndex);    // 0-based; vrátí false pokud index mimo rozsah
    bool isPdfLoaded() const;
    int currentPdfPage() const;
    int pdfPageCount() const;
    void emitCurrentPdfPageInfo();   // re-emit current page info (for handlers connecting late)

    // Aktuálně zobrazený obrázek (full-res u obrázku, vyrenderovaná stránka u
    // PDF). Prázdný QImage, pokud není co zobrazit. Pro kopírování do schránky.
    QImage displayedImage() const;

    // Crop mode — uživatel označí oblast myší, zobrazení se ořízne (vizuálně).
    void setCropMode(bool active);
    bool isCropMode() const { return m_cropMode; }
    bool hasCrop() const { return m_hasCrop; }

signals:
    void pdfPageChanged(int page, int totalPages);
    void pdfLoadFailed(const QString &path);
    void pdfLoaded();   // na pozadí čtené PDF je zobrazené
    // false = není to animace (volající ji zobrazí jako obyčejný obrázek).
    void animationLoaded(const QString &path, bool animated);
    void contextMenuRequested(const QPoint &globalPos);   // pravý klik nad pohledem
    // Procento zvětšení obrázku (100.0 = 1:1). Záporná hodnota = skrýt
    // indikátor (PDF nebo prázdný pohled — tam zoom % nedává smysl).
    void zoomChanged(double percent);
    void cropModeChanged(bool active);   // emitováno při aktivaci/deaktivaci crop módu
    void imageModified();               // emitováno po otočení nebo ořezu obrázku
    // Zobrazený obsah přestal odpovídat načtenému souboru a stal se
    // samostatným rastrem — ořez stránky PDF. Dokument je v tu chvíli už
    // uvolněný, takže se s výřezem dá pracovat jako se snímkem obrazovky
    // (otočit ho, uložit jako obrázek), a ne jako s dokumentem.
    void detachedFromSourceFile();

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    void applyZoom(double factor);
    void rotateBy(int degrees);
    void stopAnimation();     // zastaví a uvolní případný běžící QMovie
    bool playAnimation(const QByteArray &data);
    void readInBackground(const QString &path,
                          std::function<void(const std::optional<QByteArray> &)> done);
    void readPendingPdf();
    void emitZoomChanged();   // odešle aktuální zoom % (nebo -1 pro skrytí)
    // Automatické počáteční přizpůsobení podle m_shrinkToFitEnabled/m_zoomToFitEnabled
    // (na rozdíl od fitToWindow(), které vždy vynutí plné přizpůsobení oběma směry).
    void applyInitialFit();
    void renderPdfPage(int pageIndex);
    void rerenderPdfForZoom();   // re-render po ustálení zoomu/resize (debounce)

    // Zobrazí dekódovaný obrázek a resetuje pohled (zoom 1:1 → fit).
    // Sdíleno mezi setImage() a renderPdfPage().
    void showImageReset(const QImage &image);
    // Výška renderu PDF stránky pro danou šířku se zachováním poměru stran;
    // fallback 4:3, pokud rozměr stránky není k dispozici. Sdíleno mezi
    // renderPdfPage() a rerenderPdfForZoom().
    QSize pdfRenderSize(int pageIndex, int targetWidth) const;

    void applyCropFromViewport(const QRect &viewportRect);
    void exitCropMode();   // deaktivuje crop mode a emituje signál

    QGraphicsScene *m_scene;
    QGraphicsPixmapItem *m_pixmapItem;
    // Zobrazený obrázek v původní bitové hloubce — pixmapa je jen 8bitová, a
    // ukládat se musí z tohoto. Prázdný u GIFu a zástupného obrázku.
    QImage m_image;
    double m_zoomLevel;
    bool m_manuallyZoomed;
    bool m_hasContent = false;   // je zobrazen skutečný obrázek (ne placeholder)?
    bool m_cropMode = false;
    bool m_hasCrop = false;
    bool m_shrinkToFitEnabled = true;
    bool m_zoomToFitEnabled = true;
    QRubberBand *m_rubberBand = nullptr;
    QPoint m_cropOrigin;
    std::unique_ptr<PdfHandler> m_pdfHandler;
    int m_currentPdfPage;
    QTimer *m_pdfRerenderTimer = nullptr;
    QTimer *m_pdfFirstRenderTimer = nullptr;   // odložené čtení velkého PDF
    QString m_pendingPdf;        // velké PDF, které se teprve čte
    bool m_readingAnimation = false;
    CancelFlag m_readCancel;     // k běžícímu čtení na pozadí
    QBuffer m_movieData;         // animace se přehrává z paměti
    QMovie *m_movie = nullptr;   // aktivní animovaný GIF (jinak nullptr)
};

} // namespace pictureviewer
