#pragma once

#include <QByteArray>
#include <QWidget>

namespace pictureviewer {

// Náhled HTML souboru systémovým WebKitem (macOS). Soubory jsou NEDŮVĚRYHODNÉ:
// síť je zablokovaná, skripty se nespouštějí a stránka nesmí nikam přejít.
// Stránka se zpracovává v odděleném procesu, takže neblokuje aplikaci a
// zahozením zobrazení se načítání okamžitě ukončí.
class WebPreviewView : public QWidget
{
    Q_OBJECT

public:
    explicit WebPreviewView(QWidget *parent = nullptr);
    ~WebPreviewView() override;

    // false v testech bez obrazovky — nativní zobrazení tam nejde vložit.
    static bool isAvailable();

    // utf8: překódovaný obsah pro soubor bez uvedeného kódování (WebKit by ho
    // četl špatně); prázdné = WebKit čte soubor sám.
    void setFile(const QString &path, const QByteArray &utf8 = {});
    void clear();
    // Posune o obrazovku; když není kam, ozve se scrollRefused().
    void scrollPage(bool forward);

signals:
    void loaded();
    void failed(const QString &path);
    void scrollRefused(bool forward);

private:
    friend struct WebPreviewCallbacks;   // delegát WebKitu (jen v .mm)

    void startLoad();
    void discard();

    QString m_path;
    QByteArray m_utf8;
    quint64 m_request = 0;       // pozná odpovědi k už opuštěnému souboru
    bool m_loading = false;
    void *m_web = nullptr;       // WKWebView, pro každý soubor nový
    void *m_label = nullptr;     // „Načítám…“ přes zobrazení
    void *m_delegate = nullptr;
    void *m_navigation = nullptr;
};

} // namespace pictureviewer
