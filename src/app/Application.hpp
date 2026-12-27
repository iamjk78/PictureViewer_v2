#pragma once

#include <memory>
#include <QApplication>
#include <QString>

class QFileOpenEvent;

namespace pictureviewer {

class MainWindow;

// České popisky standardních tlačítek a dialogů Qt. false = překlad nenalezen.
bool installCzechQtTranslation(QCoreApplication &app);

// Custom QApplication that handles file open events (macOS, drag-drop)
class PictureViewerApplication : public QApplication
{
    Q_OBJECT

public:
    explicit PictureViewerApplication(int &argc, char **argv);

    void setMainWindow(MainWindow *window);
    void setStarting(bool starting) { m_isStarting = starting; }

protected:
    // Handle file open events (macOS: double-click, Open With, drag-drop)
    bool event(QEvent *event) override;

private:
    MainWindow *m_mainWindow = nullptr;
    // FileOpen event doručený dřív, než existuje MainWindow (viz setMainWindow).
    QString m_pendingOpenFile;
    bool m_isStarting = true;
};


class Application
{
public:
    Application(int &argc, char **argv);
    ~Application();

    int run();

private:
    std::unique_ptr<PictureViewerApplication> m_qtApplication;
    std::unique_ptr<MainWindow> m_mainWindow;
};

} // namespace pictureviewer
