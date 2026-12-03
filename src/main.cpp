#include "app/Application.hpp"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

int main(int argc, char *argv[])
{
#ifdef Q_OS_WIN
    // Knihovny se nesmí hledat v aktuální složce (bývá to složka otevřeného souboru).
    SetDllDirectoryW(L"");
#endif
    pictureviewer::Application application(argc, argv);
    return application.run();
}
