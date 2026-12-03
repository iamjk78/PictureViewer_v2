#pragma once

#include "core/CancellableRead.hpp"
#include <QStackedWidget>
#include <QTextBrowser>

class QLabel;
class QPushButton;
class QTableWidget;
class QTimer;

namespace pictureviewer {

class QuickLookView;
class WebPreviewView;

// QTextBrowser pro obsah z NEDŮVĚRYHODNÝCH souborů: nikdy nesahá na síť a
// z disku čte jen obrázky ze složky zobrazeného dokumentu (a jejích podsložek).
class SafeTextBrowser : public QTextBrowser
{
    Q_OBJECT

public:
    explicit SafeTextBrowser(QWidget *parent = nullptr);

    void setBaseDirectory(const QString &directory)
    {
        m_baseDirectory = directory;
        m_imagesLoaded = 0;
        m_pixelsLoaded = 0;
    }

    QVariant loadResource(int type, const QUrl &name) override;

private:
    QString m_baseDirectory;
    int m_imagesLoaded = 0;
    qint64 m_pixelsLoaded = 0;
};

// Zobrazení textových dokumentů (txt, md, html, csv) a hlášení o převodu
// kancelářských souborů. Soubor se přečte celý do paměti a hned zavře, takže
// jde (i na Windows) smazat, přejmenovat nebo přesunout.
class DocumentView : public QStackedWidget
{
    Q_OBJECT

public:
    explicit DocumentView(QWidget *parent = nullptr);

    // false = soubor nejde otevřít. Větší soubory se zobrazí až po krátké
    // prodlevě: sázení textu v Qt nejde přerušit, takže při rychlém listování
    // se nesmí vůbec začít.
    bool loadFile(const QString &path);
#ifdef Q_OS_MACOS
    // Kancelářský dokument přes systémový Quick Look.
    void showSystemPreview(const QString &path);
#endif
    // Hlášení místo obsahu (HTML).
    void showMessage(const QString &html);
    // Hlášení s tlačítkem pro akci, kterou musí potvrdit uživatel.
    void showPrompt(const QString &html, const QString &buttonText);
    void clear();

    // false = už není kam rolovat (volající přejde na další soubor).
    bool pageDown() { return scrollPage(true); }
    bool pageUp() { return scrollPage(false); }

signals:
    // Webový náhled odpovídá o konci stránky až dodatečně (pageDown/pageUp
    // mezitím vrátily true).
    void scrolledPastEnd(bool forward);
    // Stisk tlačítka z showPrompt().
    void promptAccepted();

private:
    // Přečtený (a u e-mailu už rozebraný) soubor, připravený k zobrazení.
    struct Content
    {
        bool ok = false;
        bool tooLarge = false;
        bool truncated = false;
        bool mail = false;
        QByteArray data;
        QString mailBody;
    };
    static Content read(const QString &path, const std::atomic<bool> &cancelled);
    bool present(const QString &path, const Content &content);
    bool render(const QString &path);
#ifdef Q_OS_MACOS
    void showWebPage(const QString &path);
#endif
    bool scrollPage(bool forward);

    SafeTextBrowser *m_text;
    QTableWidget *m_table;
    QWidget *m_prompt;
    QLabel *m_promptText;
    QPushButton *m_promptButton;
#ifdef Q_OS_MACOS
    QuickLookView *m_quickLook = nullptr;
    WebPreviewView *m_web = nullptr;
#endif
    QTimer *m_delay;
    QString m_pendingPath;
    CancelFlag m_readCancel;   // ukončí čtení opuštěného souboru
    int m_token = 0;   // zahazuje výsledek čtení opuštěného souboru
};

} // namespace pictureviewer
