# PictureViewer v2

*Česká verze — [English version](README.md)*

[![CI](https://github.com/iamjk78/PictureViewer_v2/actions/workflows/ci.yml/badge.svg)](https://github.com/iamjk78/PictureViewer_v2/actions/workflows/ci.yml)

Multiplatformní prohlížeč obrázků a PDF napsaný v C++20 / Qt6. Aktuální verze **0.35**.

## Funkce

- Procházení obrázků ve složce — seznam formátů se odvozuje z nainstalovaných
  Qt pluginů (JPG, PNG, GIF, BMP, WEBP, TIFF a podle prostředí i HEIC, HEIF,
  SVG, JP2…)
- **Animované GIFy** přehrávané přes QMovie
- **Dokumenty** — Word, Excel a PowerPoint (na macOS přes Quick Look, na
  Windows přes nainstalovaný Microsoft Office, až po stisku tlačítka Zobrazit náhled), dále HTML, TXT, CSV, JSON, Markdown a uložené
  e-maily EML a MSG (bez Outlooku, přílohy se jen vypíšou) přímo v aplikaci; každý typ
  lze v Nastavení zapnout nebo vypnout. Na Windows se miniatura Office souboru
  objeví po zobrazení náhledu a vydrží do dalšího načtení složky. Na macOS zobrazuje HTML systémový WebKit s vypnutými skripty
  a zablokovaným přístupem na síť. Dokumenty se nepárují se stejnojmennými soubory
- **Soubory jen v cloudu** (OneDrive, iCloud) se po zastavení na nich stáhnou na pozadí a
  zobrazí; místo miniatury mají značku mraku, aby se kvůli panelu nic nestahovalo
- Prohlížení PDF dokumentů s listováním stránek; **PDF toolbar** s tlačítky ◀/▶,
  indikátorem strany, skokem na konkrétní stranu a snímkem stránky jako JPEG
- Přibližování a posun obrázků (zoom, pan) + **indikátor zoomu** ve status baru
- **Zmenšit / zvětšit na okno** — dva přepínače ve status baru určují, jak se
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
  miniatury se automaticky přizpůsobí šířce; nastavení se pamatuje mezi spuštěními
- **Uložit / Uložit jako** — uložení upraveného obrázku (ořez, otočení) jako JPEG;
  Uložit nabídne přepsání originálu nebo přejmenování; Uložit jako otevře dialog
  pro výběr názvu a cílové složky (originál nebo oblíbená); snímek obrazovky
  dostane navržený název podle času pořízení a při kolizi jména nabídne
  přepsání nebo přejmenování na místě
- **Vrátit poslední soubor** — vrácení souborů přesunutých do Delete zpět do
  původní složky (LIFO — nejnovější jako první)
- **Obnovit složku** (F5) — znovu naskenuje složku a zobrazí přidané/odebrané soubory
- **Řazení v toolbaru** — rozbalovací nabídka (název / datum / velikost, vzestupně/sestupně)
- **Drag & drop** složky nebo souboru do okna
- **Kontextové menu** — Zobrazit ve Finderu, kopírovat obrázek / cestu
- Slideshow s volitelným intervalem (1, 2, 3, 5, 10, 20 nebo 30 s) — tlačítko
  s rozbalovací nabídkou v toolbaru
- Mazání a přejmenování souborů; na discích bez podpory koše (síťová SMB sdílení)
  aplikace nabídne trvalé smazání s potvrzením
- **Štítky obrázků** — až 5 barevných štítků na obrázek; filtrování složky;
  správa (přejmenovat, změnit barvu, smazat) přes pravý klik
- **Oblíbené složky** — toolbar s barevnými tlačítky pro rychlé přepínání;
  max 10 složek, klik otevře složku, pravý klik odebere
- **Přesun do složky** — vlastní tlačítka pro tematické roztřídění souborů
  (název, barva, cílová složka); hromadný přesun přes výběr více souborů
  v náhledech (Ctrl/Shift+klik); ochrana proti přepsání při shodě jmen;
  přesun lze vrátit zpět (LIFO); tlačítka jsou per-profil
- **Párové soubory (obrázek/video)** — volitelné (per-profil): při přesunu nebo
  smazání souboru se přesunou/smažou i ostatní obrázky a videa se stejným názvem
  ve stejné složce (např. `123.jpg` + `123.mp4`); PDF se nikdy nepáruje; při více
  nalezených párech dialog s volbou vše / jen aktivní / storno; vrácení zpět vrací
  celou skupinu najednou
- **Navigace mezi složkami** — čtyři tlačítka pro pohyb v adresářové
  struktuře: ◀/▶ na sousední složku (abecedně), ▲ o úroveň výše, ▼ do první
  podsložky; u tlačítek je vidět název cíle a počet složek daným směrem;
  interní složka „Delete" je vyloučena; zjišťování struktury běží na pozadí
  jen když je panel zapnutý; při každém kliknutí se stav složky ověří znovu,
  takže mezitím smazaná/přejmenovaná složka nezpůsobí chybu
- **Nastavení a toolbary jsou per-profil a ukládají se okamžitě** — každá
  změna (toolbary, zpracování obrázků/videí/PDF, mazání, cache, řazení…) se
  zapíše do configu ihned, ne až při zavření aplikace; přežije i pád nebo
  vynucené ukončení. Po přepnutí profilu nebo návratu z fullscreenu se vše
  (toolbary i nastavení) obnoví přesně podle aktivního profilu
- 5 přepínatelných rozložení UI (Klasický, Filmový pás, Imerzivní, Galerie, Pro)
- Asynchronní načítání obrázků s RAM cache + disková cache náhledů (auto-úklid)
- **Miniatury na požádání** — generují se jen viditelné (a půl obrazovky kolem),
  takže otevření složky s tisíci soubory na pomalém nebo síťovém úložišti
  nečte všechno najednou. Po chvíli klidu se zbytek pomalu uloží do cache na
  pozadí (miniatury videí až po dlouhém klidu) a ustupuje tomu, co právě
  prohlížíš
- **Ukazatel ukládání do cache** — dokud se miniatury na pozadí ukládají do
  cache, ve stavovém řádku je vidět, kolik obrázků a (zvlášť) kolik videí je
  hotovo, s ukazatelem průběhu a poznámkou „pozastaveno“, když zahřívání čeká,
  až přestaneš procházet; po dokončení zmizí
- **Postupné načítání složky** — při řazení podle jména se soubory ukazují,
  jak přicházejí, ne až po přečtení celé složky; během načítání je vidět počet
  a tlačítko Zrušit (nebo Esc)
- **Rychlé na síťovém úložišti** — na macOS se výpis složky čte ve velkých
  dávkách (`getattrlistbulk`, přes SMB několikanásobně rychleji) i s velikostmi
  a daty souborů, takže klíče cache miniatur nepotřebují dotaz přes síť na
  každý soubor; miniatury JPEG se berou z malého náhledu vloženého v EXIF
  (čte se jen prvních ~128 kB souboru; soubory bez použitelného náhledu se
  dekódují normálně); metadata obrázku a přednačítání sousedů už při
  procházení neblokují okno; zahřívání cache a přednačítání sousedů počká, až se
  dočte výpis složky, a ukončení nečeká na zaseknuté čtení ze sítě déle než 3 s
- **Lokální diagnostický log** — časování načítání složek, miniatur, zamrznutí okna
  a souborových operací se zapisuje do `~/Library/Logs/PictureViewer/` (macOS)
  nebo `%LOCALAPPDATA%\JiriKrejci\PictureViewer\logs` (Windows), jeden soubor
  na běh, uchovává se 10 nejnovějších. Nikam se neodesílá; otevřeš ho přes
  *Nápověda → Zobrazit složku s logy*
- **Hromadné operace ukazují průběh** — mazání nebo přesun mnoha souborů
  najednou zobrazí okno s průběhem a Zrušit a upozorní, když se složka ještě
  načítá
- **Inline přehrávač videa** (Qt Multimedia) — MP4, MKV, MOV, WebM a další přímo v okně aplikace;
  přehrávání v nekonečné smyčce; zoom (+/-), posun myší, fullscreen, posun šipkami,
  hlasitost, buffer overlay; metadata (velikost, rozlišení, délka, datový tok) i
  pořadí/celkový počet souborů ve složce ve status baru
- **Automatické aktualizace** — Nápověda → Zkontrolovat aktualizace… stáhne nové
  vydání z GitHubu, ověří SHA256 a na Windows rovnou nainstaluje
- **Pamatování velikosti okna** — obnoví polohu a velikost; při jiném rozlišení
  obrazovky se spustí v předvolené velikosti
- **Jednotný vzhled toolbarů** — vlastní barevné ikony, jednotná velikost tlačítek,
  bez orámování a oddělovacích čar; PDF toolbar je vždy pod ostatními
- **Dokovací nabídka (macOS)** — pravý klik nebo dlouhý stisk ikony v Docku
  nabídne „Spustit další“, které otevře novou instanci i přes to, že už jedna běží
- Jednotkové testy jádra (Qt Test)

## Buildování

### Požadavky

Všechny platformy:
- **CMake** 3.21+ ([cmake.org](https://cmake.org))
- **Qt 6.5+** ([qt.io](https://www.qt.io/download))

### macOS

```bash
# Instalace Qt (přes Homebrew)
brew install qt

# Build
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . --parallel

# Spuštění
./PictureViewer.app/Contents/MacOS/PictureViewer

# Jednotkové testy
ctest --output-on-failure
```

**Poznámka**: Pokud máš Qt nainstalovanou na jinou cestu, použij:
```bash
cmake .. -DCMAKE_PREFIX_PATH=/path/to/Qt/6.5.3 -DCMAKE_BUILD_TYPE=Release
```

### Windows

#### 1. Instalace závislostí

**Visual Studio 2022** (Community Edition je free)
- Stáhni z [microsoft.com](https://visualstudio.microsoft.com)
- Při instalaci vyber "Desktop development with C++"

**CMake**
- Stáhni z [cmake.org](https://cmake.org)
- Instaluj běžným .exe installerem

**Qt 6.5.3+**
- Stáhni Qt Online Installer z [qt.io](https://www.qt.io/download)
- Spusť instalátor
- Vyber: Qt → 6.5.3 (nebo novější) → MSVC 2022 64-bit
- Zapamatuj si instalační cestu (např. `C:\Qt\6.5.3`)

#### 2. Build v PowerShellu nebo cmd

```powershell
git clone https://github.com/iamjk78/PictureViewer_v2.git
cd PictureViewer_v2
mkdir build
cd build

# Nahraď C:\Qt\6.5.3 svou cestou k Qt instalaci
cmake .. -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_PREFIX_PATH="C:\Qt\6.5.3\msvc2019_64" `
  -DCMAKE_BUILD_TYPE=Release

cmake --build . --config Release --parallel
```

#### 3. Spuštění

```powershell
.\Release\PictureViewer.exe
```

---

## Ovládání

| Klávesa | Akce |
|---|---|
| `←` / `→` | Předchozí / další obrázek; posun ±10 % (ve videu) |
| `Shift+←` / `Shift+→` | Předchozí / další soubor (ve videu) |
| `↑` / `↓` | První / poslední obrázek; začátek / stop (ve videu) |
| `PageUp` / `PageDown` | Předchozí / následující stránka PDF |
| `S` | Spustit / zastavit slideshow |
| `F` | Celá obrazovka |
| `D` / `Delete` | Smazat nebo přesunout do Delete |
| `R` | Přejmenovat soubor |
| `F5` | Znovu načíst složku |
| `[` / `L` , `]` | Otočit doleva / doprava |
| `G` | Spustit video |
| `Space` | Přehrát / pauza (ve videu) |
| `+` / `-` | Zoom (obrázky i video) |
| `0` / `Space` | Originální velikost / přizpůsobit oknu |
| `Esc` | Zrušit ořez / konec fullscreenu / zrušit načítání složky, jinak zavřít |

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

Máš otázky? Otevři [issue](https://github.com/iamjk78/PictureViewer_v2/issues).
