#include "app/Application.hpp"
#include "app/DockMenu.hpp"
#include "app/MainWindow.hpp"
#include "core/DiagLog.hpp"

#include <QEvent>
#include <QSysInfo>
#include <QFileOpenEvent>
#include <QImageReader>
#include <QLibraryInfo>
#include <QPainter>
#include <QPixmap>
#include <QProcess>
#include <QProxyStyle>
#include <QTimer>
#include <QTranslator>
#include <QDebug>
#include <QElapsedTimer>

#include <cstdlib>
#include <memory>

// On macOS 26 (Tahoe) the SF Symbol used for the QToolBarExtension (">>")
// button crashes inside NSImageSymbolRepProvider when QStyleSheetStyle is
// active. Override standardIcon so both extension-button variants return a
// plain drawn pixmap and never go through QAppleIconEngine.
namespace {
class ToolbarExtensionStyle : public QProxyStyle
{
public:
    using QProxyStyle::QProxyStyle;

    QIcon standardIcon(StandardPixmap sp,
                       const QStyleOption *opt = nullptr,
                       const QWidget *widget = nullptr) const override
    {
        if (sp == QStyle::SP_ToolBarHorizontalExtensionButton ||
            sp == QStyle::SP_ToolBarVerticalExtensionButton) {
            QPixmap pm(12, 12);
            pm.fill(Qt::transparent);
            QPainter p(&pm);
            p.setPen(Qt::black);
            p.setFont(QFont("Arial", 7, QFont::Bold));
            p.drawText(pm.rect(), Qt::AlignCenter, ">>");
            return QIcon(pm);
        }
        return QProxyStyle::standardIcon(sp, opt, widget);
    }
};
} // namespace

namespace pictureviewer {

bool installCzechQtTranslation(QCoreApplication &app)
{
    // Vývojová instalace Qt, pak vedle aplikace (bundle / složka s exe), pak zdroje.
    const QStringList directories = {
        QLibraryInfo::path(QLibraryInfo::TranslationsPath),
        QCoreApplication::applicationDirPath() + QStringLiteral("/../Resources/translations"),
        QCoreApplication::applicationDirPath() + QStringLiteral("/translations"),
        QStringLiteral(":/i18n"),
    };
    auto translator = std::make_unique<QTranslator>();
    for (const QString &directory : directories) {
        if (translator->load(QStringLiteral("qtbase_cs"), directory)) {
            translator->setParent(&app);
            return app.installTranslator(translator.release());
        }
    }
    return false;
}

// PictureViewerApplication implementation
PictureViewerApplication::PictureViewerApplication(int &argc, char **argv)
    : QApplication(argc, argv)
{
    // Note: setApplicationName and setOrganizationName are called in Application::Application
}

void PictureViewerApplication::setMainWindow(MainWindow *window)
{
    m_mainWindow = window;

    // Soubor, jehož FileOpen event dorazil ještě před dokončením konstrukce
    // MainWindow (macOS umí událost doručit v libovolné vnořené event loopě),
    // otevřít teprve teď — dřív nebylo kam.
    if (m_mainWindow != nullptr && !m_pendingOpenFile.isEmpty()) {
        const QString path = m_pendingOpenFile;
        m_pendingOpenFile.clear();
        m_mainWindow->openFile(path);
    }
}

bool PictureViewerApplication::event(QEvent *event)
{
    // Handle file open events from macOS Finder
    if (event->type() == QEvent::FileOpen) {
        auto fileEvent = dynamic_cast<QFileOpenEvent *>(event);
        if (fileEvent) {
            const QString filePath = fileEvent->file();
            // During startup (right after launch), open in this instance
            if (m_isStarting) {
                if (m_mainWindow == nullptr) {
                    // MainWindow se ještě konstruuje — zapamatovat a otevřít
                    // v setMainWindow(). Bez toho by tu byla null dereference.
                    m_pendingOpenFile = filePath;
                    return true;
                }
                m_mainWindow->openFile(filePath);
                return true;
            }

            // App already running, spawn new instance
            QProcess::startDetached(qApp->applicationFilePath(), QStringList() << filePath);
            return true;
        }
    }

    return QApplication::event(event);
}


// Application implementation
Application::Application(int &argc, char **argv)
    : m_qtApplication(std::make_unique<PictureViewerApplication>(argc, argv))
{
    m_qtApplication->setApplicationName("PictureViewer");
    m_qtApplication->setApplicationVersion(QStringLiteral(PV_APP_VERSION));
    m_qtApplication->setOrganizationName("JiriKrejci");
    m_qtApplication->setOrganizationDomain("com.jk78");

    // Ochrana proti dekompresním bombám: malý soubor, který se rozbalí do
    // obřího rastru, dekodér odmítne. Globální limit pro všechna QImageReader
    // použití (ImageLoader, ThumbnailWorker, ImageView). 512 MB ≈ 128 Mpx
    // ARGB32 — pokryje i velká panoramata.
    QImageReader::setAllocationLimit(512);

    // Workaround for macOS 26 crash: NSImageSymbolRepProvider crashes when
    // QStyleSheetStyle requests the SF Symbol for the toolbar extension button.
    m_qtApplication->setStyle(new ToolbarExtensionStyle(m_qtApplication->style()));

    // Dokovací nabídka „Spustit další" — na ostatních platformách no-op.
    // QApplication (a tedy NSApp na macOS) už v tuto chvíli existuje.
    setupDockMenu();

    // Trvalý lokální log pro vyhodnocování výkonu (nikdy se neodesílá).
    diag::start(diag::defaultDirectory());
    diag::log(QStringLiteral("Qt %1, %2").arg(QLatin1String(qVersion()), QSysInfo::prettyProductName()));

    if (!installCzechQtTranslation(*m_qtApplication)) {
        diag::log(QStringLiteral("český překlad Qt (qtbase_cs) nenalezen"));
    }

    // Hlídač zamrznutí UI vlákna: tikne po 100 ms, větší mezera = UI bylo blokované.
    auto *stallTimer = new QTimer(m_qtApplication.get());
    stallTimer->setInterval(100);
    auto lastTick = std::make_shared<QElapsedTimer>();
    lastTick->start();
    QObject::connect(stallTimer, &QTimer::timeout, m_qtApplication.get(), [lastTick] {
        const qint64 gap = lastTick->restart();
        if (gap > 400) {
            diag::log(QStringLiteral("!!! UI VLÁKNO BYLO BLOKOVANÉ ~%1 ms").arg(gap - 100));
        }
    });
    stallTimer->start();

    m_mainWindow = std::make_unique<MainWindow>();
    m_qtApplication->setMainWindow(m_mainWindow.get());
}

Application::~Application() = default;

int Application::run()
{
    // Handle command-line arguments (e.g., open image passed from command line)
    const QStringList args = m_qtApplication->arguments();
    if (args.size() > 1) {
        const QString filePath = args.at(1);
        m_mainWindow->openFile(filePath);
    }

    m_mainWindow->show();
    // Mark that startup is complete - now FileOpen events should spawn new instances
    QTimer::singleShot(100, [this]() { m_qtApplication->setStarting(false); });
    const int exitCode = m_qtApplication->exec();
    if (m_mainWindow->shutdownTimedOut()) {
        // Vlákna zaseknutá v síťovém čtení nejdou zastavit a destruktory (fond
        // vláken, ImageLoader) by na ně čekaly desítky sekund. Nastavení je už
        // uložené v closeEvent().
        diag::log(QStringLiteral("ukončení: končím bez čekání na zaseknutá vlákna"));
        diag::stop();
        std::_Exit(exitCode);
    }
    return exitCode;
}

} // namespace pictureviewer
