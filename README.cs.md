# PictureViewer v2

*Česká verze — [English version](README.md)*

[![CI](https://github.com/iamjk78/PictureViewer_v2/actions/workflows/ci.yml/badge.svg)](https://github.com/iamjk78/PictureViewer_v2/actions/workflows/ci.yml)

Prohlížeč obrázků, videí a dokumentů pro **macOS** a **Windows** napsaný v C++20 / Qt6. Aktuální verze **0.37**.

## Funkce

- Procházení souborů ve složce — JPG, PNG, GIF, BMP, WEBP, TIFF, SVG a další
  formáty z nainstalovaných Qt image pluginů; HEIC a HEIF čte dekodér systému
  (Windows potřebují rozšíření HEIF Image Extension a HEVC Video Extensions
  z Microsoft Store)
- **Výchozí aplikace pro soubory** (macOS) — v Nastavení lze určit, které typy se
  poklepáním otevřou v PictureVieweru
- **Animované GIFy** přehrávané přes QMovie
- **Dokumenty** — Word, Excel a PowerPoint (na macOS přes Quick Look, na
  Windows přes nainstalovaný Microsoft Office, až po stisku tlačítka Zobrazit náhled), dále HTML, TXT, CSV, JSON, Markdown a uložené
  e-maily EML a MSG (bez Outlooku, přílohy se jen vypíšou) přímo v aplikaci; každý typ
  lze v Nastavení zapnout nebo vypnout. Na Windows se náhled Office souboru
  v panelu objeví až po jeho zobrazení a vydrží do dalšího načtení složky. Na macOS zobrazuje HTML systémový WebKit s vypnutými skripty
  a zablokovaným přístupem na síť. Dokumenty se nepárují se stejnojmennými soubory
- **Soubory jen v cloudu** (OneDrive, iCloud) se po zastavení na nich stáhnou na pozadí a
  zobrazí; místo náhledu mají značku mraku, aby se kvůli panelu nic nestahovalo
- Prohlížení PDF dokumentů s listováním stránek; **lišta PDF** s tlačítky ◀/▶,
  indikátorem strany, skokem na konkrétní stranu a snímkem stránky jako obrázku
- Přibližování a posun obrázků (zoom, pan) + **indikátor zoomu** ve stavovém řádku
- **Zmenšit / zvětšit na okno** — dva přepínače ve stavovém řádku určují, jak se
  obrázek zobrazí při načtení; vypnuté obojí zobrazí vše v originální velikosti
  (1:1). Ruční zoom volbu dočasně přebije. Per-profil, netýká se PDF ani videa
- **Otočení obrázku** o 90° (vizuální, klávesy `[`/`L` doleva, `]` doprava)
- **Ořez obrázku** — výběr oblasti myší, zobrazení se ořízne na vybranou část;
  oříznout jde i stránku PDF — z výřezu se stane samostatný obrázek, který lze
  otočit a uložit přes Uložit jako, původní dokument zůstane nedotčený
- **Snímek výřezu obrazovky** — funguje i mimo aplikaci a napříč všemi monitory;
  označte oblast myší a výřez se otevře v aplikaci (dočasně uložen do temp složky);
  ukončí přitom přehrávané video, slideshow i zobrazené PDF, aby byl vidět hned.
  macOS používá systémový `screencapture`, ostatní platformy vlastní overlay
- **Přizpůsobitelná šířka panelu náhledů** — táhněte pravý okraj panelu doleva/doprava;
  náhledy se automaticky přizpůsobí šířce; nastavení se pamatuje mezi spuštěními
- **Uložit / Uložit jako** — po ořezu nebo otočení se Uložit zeptá, jak upravený
  obrázek uložit: přednostně jako nový soubor, druhou volbou je přepsání originálu.
  Uložit jako nabídne název, formát (předvybraný je formát originálu) a cílovou
  složku (originál nebo oblíbená); u videa uloží beze změny kopii; snímek obrazovky
  se nabízí jako PNG s názvem podle času pořízení a při kolizi jména nabídne
  přepsání nebo přejmenování. Uložený obrázek neobsahuje údaje EXIF. Před
  zahozením neuložených úprav se aplikace zeptá
- **Vrácení zpět** — `Ctrl+Z` / `⌘Z` vrátí neuložené úpravy zobrazeného obrázku,
  bez nich vrací po jednom poslední přesuny, ať šly do
  vlastní složky, nebo do složky Delete; tlačítko Vrátit poslední soubor vrací
  soubory ze složky Delete
- **Nabídky** — všechny akce jsou i v nabídkách; co se na úzkém okně nevejde na
  lištu, je pod tlačítkem »
- **Obnovit složku** (F5) — znovu naskenuje složku a zobrazí přidané/odebrané soubory
- **Řazení na hlavní liště** — rozbalovací nabídka (název / datum / velikost, vzestupně/sestupně)
- **Drag & drop** složky nebo souboru do okna
- **Kontextové menu** — Zobrazit ve Finderu, kopírovat obrázek / cestu
- Slideshow s volitelným intervalem (1, 2, 3, 5, 10, 20 nebo 30 s) — tlačítko
  s rozbalovací nabídkou na liště
- Mazání a přejmenování souborů. Mazání je ve výchozím stavu vypnuté a zapíná se
  v Nastavení (do koše, nebo do složky Delete); na discích bez podpory koše (síťová
  SMB sdílení) aplikace nabídne trvalé smazání s potvrzením
- **Štítky** — až 5 barevných štítků na soubor; filtrování složky;
  správa (přejmenovat, změnit barvu, smazat) přes pravý klik
- **Oblíbené složky** — panel s barevnými tlačítky pro rychlé přepínání;
  max 10 složek, klik otevře složku, pravý klik odebere
- **Přesun do složky** — vlastní tlačítka pro tematické roztřídění souborů
  (název, barva, cílová složka); hromadný přesun přes výběr více souborů
  v náhledech (Ctrl/Shift+klik); ochrana proti přepsání při shodě jmen;
  přesun lze vrátit zpět (LIFO); tlačítka jsou per-profil
- **Párové soubory (obrázek/video)** — volitelné (per-profil): při přesunu nebo
  smazání souboru se přesune/smaže i jeho protějšek se stejným názvem ve stejné
  složce: k obrázku video a k videu obrázek (např. `123.jpg` + `123.mp4`); PDF a
  dokumenty se nikdy nepárují; při více
  nalezených párech dialog s volbou vše / jen aktivní / zrušit; vrácení zpět vrací
  celou skupinu najednou
- **Navigace mezi složkami** — čtyři tlačítka pro pohyb v adresářové
  struktuře: ◀/▶ na sousední složku (abecedně), ▲ o úroveň výše, ▼ do první
  podsložky; u tlačítek je vidět název cíle a počet složek daným směrem;
  interní složka „Delete“ je vyloučena; zjišťování struktury běží na pozadí
  jen když je panel zapnutý; při každém kliknutí se stav složky ověří znovu,
  takže mezitím smazaná/přejmenovaná složka nezpůsobí chybu
- **Nastavení a panely jsou per-profil a ukládají se okamžitě** — každá
  změna (panely, zpracování obrázků/videí/PDF, mazání, cache, řazení…) se
  zapíše do configu ihned, ne až při zavření aplikace; přežije i pád nebo
  vynucené ukončení. Po přepnutí profilu nebo návratu z celé obrazovky se vše
  (panely i nastavení) obnoví přesně podle aktivního profilu
- 5 přepínatelných rozložení UI (Klasický, Filmový pás, Imerzivní, Galerie, Pro)
- Asynchronní načítání obrázků s RAM cache + disková cache náhledů (nejvýš 1 GB, mažou se
  nejdéle nepoužité)
- **Náhledy na požádání** — generují se jen viditelné (a půl obrazovky kolem),
  takže otevření složky s tisíci soubory na pomalém nebo síťovém úložišti
  nečte všechno najednou. Po chvíli klidu se zbytek pomalu uloží do cache na
  pozadí (náhledy videí až po dlouhém klidu) a ustupuje tomu, co právě
  prohlížíš
- **Ukazatel ukládání do cache** — dokud se náhledy na pozadí ukládají do
  cache, ve stavovém řádku je vidět, kolik obrázků a (zvlášť) kolik videí je
  hotovo, s ukazatelem průběhu a poznámkou „pozastaveno“, když zahřívání čeká,
  až přestanete procházet; po dokončení zmizí
- **Postupné načítání složky** — při řazení podle jména se soubory ukazují,
  jak přicházejí, ne až po přečtení celé složky; během načítání je vidět počet
  a tlačítko Zrušit (nebo Esc)
- **Rychlé na síťovém úložišti** — na macOS se výpis složky čte ve velkých
  dávkách (`getattrlistbulk`, přes SMB několikanásobně rychleji) i s velikostmi
  a daty souborů, takže klíče cache náhledů nepotřebují dotaz přes síť na
  každý soubor; náhledy JPEG se berou z malého obrázku vloženého v EXIF
  (čte se jen prvních ~128 kB souboru; soubory bez použitelného vloženého obrázku
  se dekódují normálně); metadata obrázku a přednačítání sousedů už při
  procházení neblokují okno; zahřívání cache a přednačítání sousedů počká, až se
  dočte výpis složky, a ukončení nečeká na zaseknuté čtení ze sítě déle než 3 s
- **Lokální diagnostický log** — časování načítání složek, náhledů, zamrznutí okna
  a souborových operací se zapisuje do `~/Library/Logs/PictureViewer/` (macOS)
  nebo `%LOCALAPPDATA%\JiriKrejci\PictureViewer\logs` (Windows), jeden soubor
  na běh, uchovává se 10 nejnovějších. Nikam se neodesílá; otevřete ho přes
  *Nápověda → Zobrazit složku s logy*
- **Hromadné operace ukazují průběh** — mazání nebo přesun mnoha souborů
  najednou zobrazí okno s průběhem a Zrušit a upozorní, když se složka ještě
  načítá
- **Inline přehrávač videa** (Qt Multimedia, FFmpeg backend dodávaný s Qt) — přehrává přímo
  v okně aplikace na macOS i Windows, včetně kodeku AV1; podporované přípony: `.mp4`, `.mkv`, `.avi`, `.mov`, `.ts`, `.mpg`,
  `.mpeg`, `.webm`, `.wmv`, `.m4v`, `.flv`, `.f4v`, `.m2ts`, `.mts`, `.3gp`, `.3g2`,
  `.divx`, `.asf`; přehrávání v nekonečné smyčce; zoom (+/-), posun myší, celá obrazovka, posun šipkami,
  hlasitost, buffer overlay; metadata (velikost, rozlišení, délka, datový tok) i
  pořadí/celkový počet souborů ve složce ve stavovém řádku
- **Kontrola aktualizací** — Nápověda → Zkontrolovat aktualizace… hledá novější vydání na GitHubu
  (i potichu po startu). Na Windows aplikace stáhne instalátor, ověří SHA256 a nainstaluje ho;
  na macOS jen otevře stránku s vydáním, nový .dmg si stáhnete ručně
- **Pamatování velikosti okna** — každý profil obnoví svou polohu a velikost; při jiném rozlišení
  obrazovky se spustí v předvolené velikosti
- **Jednotný vzhled lišt a panelů** — vlastní barevné ikony, jednotná velikost tlačítek,
  bez orámování a oddělovacích čar; lišta PDF je vždy pod ostatními
- **Dokovací nabídka (macOS)** — pravý klik nebo dlouhý stisk ikony v Docku
  nabídne „Spustit další“, které otevře novou instanci i přes to, že už jedna běží
- Jednotkové testy jádra (Qt Test)

## Instalace

Hotová vydání najdete na stránce [Releases](https://github.com/iamjk78/PictureViewer_v2/releases):

- **Windows**: `PictureViewer-Setup.exe`, instalátor.
- **macOS**: `PictureViewer-<verze>-macOS-arm64.dmg`. Je sestavený jen pro Apple Silicon
  (Mac s Intelem: sestavte ze zdrojových kódů) a není podepsaný vývojářským certifikátem,
  takže macOS při prvním spuštění blokuje:
  - **macOS 15 (Sequoia) a novější**: zkuste aplikaci jednou otevřít; bude zablokována. Pak otevřete
    **Nastavení systému → Soukromí a zabezpečení**, u hlášky o PictureViewer klikněte na
    **Přesto otevřít** a potvrďte heslem správce.
  - **macOS 14**: klikněte pravým tlačítkem na aplikaci a zvolte **Otevřít**.

### Požadavky

- **macOS**: 14.4 nebo novější, Apple Silicon nebo Intel
- **Windows**: Windows 10 verze 1809 nebo novější, nebo Windows 11; 64bitový

## Buildování ze zdrojových kódů

### Požadavky

- **Qt 6.12.1 nebo novější** z oficiálního instalátoru Qt, s moduly **Qt PDF**,
  **Qt Multimedia** a **Qt Image Formats**
- **CMake 3.21** nebo novější ([cmake.org](https://cmake.org))
- **Kompilátor s C++20**: Xcode Command Line Tools na macOS; Visual Studio 2022 s úlohou
  „Desktop development with C++“ na Windows

Qt z Homebrew se hodí pro vývoj na macOS, ale nedokáže přehrát MKV, WebM, WMV, FLV a AVI.

### macOS

```bash
# Konfigurace; cestu nahraďte svou instalací Qt (např. ~/Qt/6.12.1/macos)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$HOME/Qt/6.12.1/macos"

# Build
cmake --build build --parallel

# Jednotkové testy
ctest --test-dir build --parallel 4 --output-on-failure

# Spuštění
./build/PictureViewer.app/Contents/MacOS/PictureViewer
```

### Windows

```powershell
git clone https://github.com/iamjk78/PictureViewer_v2.git
cd PictureViewer_v2

# Nahraďte C:\Qt\6.12.1 svou cestou k Qt instalaci
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_PREFIX_PATH="C:\Qt\6.12.1\msvc2022_64"

cmake --build build --config Release --parallel

# Jednotkové testy
ctest --test-dir build --build-config Release --parallel 4 --output-on-failure

# Spuštění
.\build\Release\PictureViewer.exe
```

Spustitelný soubor si nenese Qt DLL a pluginy. Chcete-li ho spustit mimo vývojové prostředí
Qt, zkopírujte je vedle něj pomocí `windeployqt`:

```powershell
C:\Qt\6.12.1\msvc2022_64\bin\windeployqt.exe --release --no-translations build\Release\PictureViewer.exe
```

---

## Ovládání

| Klávesa | Akce |
|---|---|
| `←` / `→` | Předchozí / další soubor; posun ±10 % (ve videu) |
| `Shift+←` / `Shift+→` | Předchozí / další soubor (ve videu) |
| `↑` / `↓` | První / poslední soubor; začátek / stop (ve videu) |
| `PageUp` / `PageDown` | Předchozí / následující stránka PDF |
| `S` | Spustit / zastavit slideshow |
| `F` | Celá obrazovka |
| `D` / `Delete` (na Macu i `⌫`) | Smazat nebo přesunout do složky Delete (je-li zapnuto) |
| `Ctrl+S` / `Ctrl+Shift+S` (`⌘S` / `⌘⇧S`) | Uložit / Uložit jako |
| `Ctrl+Z` (`⌘Z`) | Vrátit neuložené úpravy obrázku, jinak poslední přesun |
| `Ctrl+A` (`⌘A`) | Vybrat všechny náhledy |
| `R` | Přejmenovat soubor |
| `F5` | Znovu načíst složku |
| `[` / `L` , `]` | Otočit doleva / doprava |
| `G` | Spustit video |
| `Space` | Přehrát / pauza (ve videu) |
| `+` / `-`, `Ctrl` (`⌘`) `+` / `-` | Zoom (obrázky i video) |
| `0` / `Space` / `Ctrl+0` (`⌘0`) | Originální velikost |
| `Ctrl+O` (`⌘O` na macOS) | Otevřít soubor |
| `Ctrl+Shift+O` (`⌘⇧O` na macOS) | Otevřít složku |
| `Ctrl+T` (`⌘T` na macOS) | Zobrazit / skrýt panel náhledů |
| `Esc` | Zrušit ořez / konec celé obrazovky / zrušit načítání složky, jinak zavřít (s neuloženými úpravami se zeptá) |

Pravým tlačítkem nad obrázkem se otevře kontextové menu (Zobrazit ve Finderu,
kopírovat obrázek / cestu). Složku nebo soubor lze také přetáhnout do okna.

---

## Nastavení

Konfigurace je **per-profil** a ukládá se v:
- **macOS**: `~/Library/Preferences/JiriKrejci/PictureViewer/profiles/<profil>/config.ini`
- **Windows**: `%LOCALAPPDATA%\JiriKrejci\PictureViewer\profiles\<profil>\config.ini`

Menu Nastavení přistupuje k:
- Vzhled aplikace (5 rozložení UI)
- Řazení souborů (název / datum / velikost, vzestupně / sestupně)
- Zapamatování poslední složky (trvá-li její znovuotevření déle než 5 s — pomalé
  nebo síťové úložiště — aplikace to vzdá a spustí se bez složky)
- Režim mazání souborů
- Cache náhledů (povolen/zakázán, volba složky, aktuální velikost)
- Zpracování PDF

---

## Vývoj

Projekt je napsaný v C++20 s Qt6 frameworkem. Architektura:
- `src/app/` — GUI komponenty (Qt widgety)
- `src/core/` — logika bez GUI
- `src/workers/` — asynchronní úlohy (FolderScanWorker, ThumbnailWorker)
- `tests/` — jednotkové testy jádra (Qt Test), spustitelné přes `ctest`

---

## Licence

PictureViewer je vydán pod licencí MIT (viz [LICENSE](LICENSE)). Licence třetích stran
jsou v [licenses/](licenses/).

---

Máte otázky? Otevřete [issue](https://github.com/iamjk78/PictureViewer_v2/issues).
