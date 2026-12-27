#pragma once

#include <QString>

#include <functional>

namespace pictureviewer {

// Metadata souboru získaná přímo z výpisu složky (bez stat() na každý soubor).
struct ListedFile {
    QString name;
    qint64 size = 0;
    qint64 mtimeSecs = 0;
    qint64 mtimeNsecs = 0;   // zlomek sekundy — pořadí snímků ze série
};

// Výpis běžných souborů ve složce (bez skrytých). Callback vrací false =
// přerušit výpis.
//
// macOS: getattrlistbulk vrací stovky položek i s velikostí a časem změny na
// jedno volání; klasické readdir přes SMB dává jen ~9 položek na jednu
// síťovou odpověď a velikost/čas si pak žádá zvlášť. Ostatní platformy (a
// souborové systémy bez podpory getattrlistbulk) používají QDirIterator,
// který na Windows metadata dostává s výpisem také.
//
// Vrací false, když se složku nepodařilo otevřít nebo čtení selhalo (i uprostřed
// výpisu) — volající pak nesmí výsledek považovat za úplný.
//
// onSubfolder (nepovinné) dostane z téhož čtení jména viditelných podsložek,
// stejných jako QDir::Dirs | QDir::NoDotAndDotDot (včetně odkazů na složky).
bool listFilesBulk(const QString &directory,
                   const std::function<bool(const ListedFile &)> &onFile,
                   const std::function<void(const QString &)> &onSubfolder = {});

// Vynutí záložní cestu (QDirIterator) — pro testy.
void setBulkListingDisabledForTesting(bool disabled);

} // namespace pictureviewer
