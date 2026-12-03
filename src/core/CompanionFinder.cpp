#include "core/CompanionFinder.hpp"

#include "core/Collation.hpp"
#include "core/ImageFormats.hpp"

#include "core/CloudFile.hpp"
#include <QFile>
#include <QDir>
#include <QFileInfo>

#ifdef Q_OS_WIN
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace pictureviewer {

namespace {

// Skutečný název souboru na disku (velikost písmen). Složka se záměrně
// nepřekládá — viz komentář u volání.
QString realFileName(const QFileInfo &candidate)
{
#ifdef Q_OS_WIN
    // Na Windows canonicalFilePath() velikost písmen neopraví; FindFirstFile
    // vrací název tak, jak je uložený v souborovém systému.
    WIN32_FIND_DATAW data;
    const QString native = QDir::toNativeSeparators(candidate.absoluteFilePath());
    HANDLE handle = FindFirstFileW(reinterpret_cast<const wchar_t *>(native.utf16()), &data);
    if (handle != INVALID_HANDLE_VALUE) {
        FindClose(handle);
        return QString::fromWCharArray(data.cFileName);
    }
    return candidate.fileName();
#else
    // canonicalFilePath() rozbaluje i symbolický odkaz v POSLEDNÍM segmentu: pár
    // "IMG_1.mov" → odkaz na "IMG_2.jpg" by vrátil cizí soubor (a hromadné
    // mazání / přesun by zasáhlo cizí fotku). Výsledek se přijme jen pokud se od
    // kandidáta liší nanejvýš velikostí písmen, jinak platí název kandidáta.
    const QString real = QFileInfo(candidate.canonicalFilePath()).fileName();
    return real.compare(candidate.fileName(), Qt::CaseInsensitive) == 0 ? real : candidate.fileName();
#endif
}

} // namespace


namespace {

// ".ts" je přenosový proud videa i TypeScript — párovat (a tedy mazat) se smí
// jen video, které každých 188 bajtů začíná značkou 0x47.
bool isSourceCode(const QFileInfo &info)
{
    if (info.suffix().compare(QLatin1String("ts"), Qt::CaseInsensitive) != 0) {
        return false;
    }
    if (isCloudOnly(info.filePath())) {
        return true;   // nelze ověřit, tak raději nepárovat
    }
    QFile file(info.filePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return true;
    }
    const QByteArray head = file.read(189);
    return !head.startsWith('\x47') || (head.size() > 188 && head.at(188) != '\x47');
}

} // namespace

QStringList CompanionFinder::findCompanions(const QString &filePath)
{
    const QFileInfo sourceInfo(filePath);
    const QString sourceSuffix = QStringLiteral(".") + sourceInfo.suffix();

    // PDF ani dokumenty se nikdy nepárují — ani jako zdroj, ani jako cíl.
    if (isPdfFile(sourceSuffix) || isViewableDocument(sourceSuffix)) {
        return {};
    }

    const QString base = sourceInfo.completeBaseName();
    const QDir dir = sourceInfo.absoluteDir();

    // Množina možných přípon párů (obrázek/video) je předem známá — místo
    // výpisu CELÉ složky (QDir::entryInfoList, O(počet souborů ve složce))
    // stačí ověřit existenci pár desítek konkrétních kandidátních cest
    // (O(počet přípon), konstantní). Výpis celé složky se volal při KAŽDÉM
    // mazání/přejmenování/přesunu se zapnutým párováním — ve velké nebo
    // síťové složce byl citelně pomalý.
    const QStringList candidateExtensions = supportedImageExtensions() + supportedVideoExtensions();

    QStringList companions;
    for (const QString &ext : candidateExtensions) {
        // Stejná přípona jako zdroj by dala IDENTICKÝ název souboru (stejný
        // základ + stejná přípona = stejný soubor) — nemůže jít o pár, jen
        // o zdroj sám; přeskočit bez zbytečného stat().
        // Pár je jen obrázek k videu. Dva obrázky téhož názvu (foto.jpg a
        // foto.png) jsou samostatné soubory — export nesmí smazat originál.
        if (isVideoFile(ext) == isVideoFile(sourceSuffix)) {
            continue;
        }
        // Na souborových systémech rozlišujících velikost písmen (Linux, APFS
        // case-sensitive) leží pár i jako "IMG.MOV"; na ostatních obě varianty
        // dají tentýž soubor a duplicitu odfiltruje contains().
        for (const QString &variant : {ext, ext.toUpper()}) {
            const QFileInfo candidate(dir.filePath(base + variant));
            if (candidate.exists() && candidate.isFile() && !isSourceCode(candidate)) {
                // Skutečný NÁZEV souboru na disku — na case-insensitive systému
                // souborů (macOS/Windows) najde exists() soubor i přes kandidátní
                // cestu s "vymyšleným" velikostí písmen (základ zdroje + přípona ze
                // seznamu). Složka ale zůstává v podobě, v jaké ji dostal zdroj:
                // canonicalFilePath() by přeložil symbolické odkazy (/var →
                // /private/var) a cesta by pak neodpovídala seznamu v aplikaci, takže
                // by se pár nenašel přes m_imagePaths.indexOf().
                const QString path = dir.absoluteFilePath(realFileName(candidate));
                if (!companions.contains(path) && path != sourceInfo.absoluteFilePath()) {
                    companions.append(path);
                }
            }
        }
    }

    // Locale-aware řazení (sdílený collator — viz core/Collation.hpp).
    const QCollator collator = makeNaturalCollator();
    std::sort(companions.begin(), companions.end(),
              [&collator](const QString &a, const QString &b) {
                  return collator.compare(a, b) < 0;
              });

    return companions;
}

namespace {

QString indexKey(const QFileInfo &info)
{
    return info.absolutePath() + QLatin1Char('\n') + info.completeBaseName().toLower();
}

bool isPairableSuffix(const QString &suffix)
{
    const QString dotted = QStringLiteral(".") + suffix;
    return isSupportedImageExtension(dotted) || isVideoFile(dotted);
}

} // namespace

CompanionIndex CompanionIndex::build(const QStringList &knownFiles)
{
    CompanionIndex index;
    for (const QString &path : knownFiles) {
        const QFileInfo info(path);   // jen rozbor řetězce, na úložiště se nesahá
        if (!isPairableSuffix(info.suffix())) {
            continue;   // PDF a ostatní se nepáruje
        }
        index.m_byKey[indexKey(info)].append(path);
    }
    return index;
}

QStringList CompanionIndex::companionsOf(const QString &filePath) const
{
    const QFileInfo source(filePath);
    const QString sourceSuffix = QStringLiteral(".") + source.suffix();

    // PDF ani dokumenty se nikdy nepárují — ani jako zdroj, ani jako cíl.
    if (isPdfFile(sourceSuffix) || isViewableDocument(sourceSuffix)) {
        return {};
    }

    QStringList companions;
    for (const QString &candidate : m_byKey.value(indexKey(source))) {
        // Jen obrázek ↔ video (stejná logika jako findCompanions()).
        if (isVideoFile(QStringLiteral(".") + QFileInfo(candidate).suffix())
            == isVideoFile(sourceSuffix)) {
            continue;
        }
        if (isSourceCode(QFileInfo(candidate))) {
            continue;
        }
        companions.append(candidate);
    }

    const QCollator collator = makeNaturalCollator();
    std::sort(companions.begin(), companions.end(),
              [&collator](const QString &a, const QString &b) {
                  return collator.compare(a, b) < 0;
              });
    return companions;
}

} // namespace pictureviewer
