#pragma once

#include <QWidget>

namespace pictureviewer {

// Systémový náhled souboru vložený do okna (macOS Quick Look). Zobrazuje
// kancelářské dokumenty bez převodu a bez ovládání Microsoft Office.
class QuickLookView : public QWidget
{
    Q_OBJECT

public:
    explicit QuickLookView(QWidget *parent = nullptr);
    ~QuickLookView() override;

    void setFile(const QString &path);
    void clear();

private:
    void *m_keyMonitor = nullptr;   // vrací klávesy oknu po kliknutí do náhledu
    void *m_preview = nullptr;   // QLPreviewView, vytváří se až při prvním použití
};

} // namespace pictureviewer
