# PictureViewer v2

*English version — [česká verze](README.cs.md)*

[![CI](https://github.com/iamjk78/PictureViewer_v2/actions/workflows/ci.yml/badge.svg)](https://github.com/iamjk78/PictureViewer_v2/actions/workflows/ci.yml)

A fast, no-nonsense image and PDF viewer written in C++20 / Qt6 for **macOS** and
**Windows**. Current version **0.35**.

> **Note on language:** the application's user interface and built-in help are in
> **Czech** — it is primarily a tool for Czech users. This README, commit messages
> and release notes are in English.

## Features

- Browse images in a folder — the supported format list is derived from the
  installed Qt plugins (JPG, PNG, GIF, BMP, WEBP, TIFF and, depending on the
  environment, HEIC, HEIF, SVG, JP2…)
- **Animated GIFs** played through QMovie
- **Documents** — Word, Excel and PowerPoint (Quick Look on macOS; on Windows
  rendered through an installed Microsoft Office, only after you press the preview
  button), plus HTML, TXT, CSV, JSON, Markdown and
  saved e-mails (EML, Outlook MSG; no Outlook needed, attachments are only listed),
  all built in; each type can be
  switched on or off in Settings. On Windows, Office thumbnails
  appear after a file is previewed and last until the folder is reloaded. On macOS, HTML files are rendered by the system
  WebKit with scripts disabled and all network access blocked. Documents are never
  paired with companion files
- **Cloud-only files** (OneDrive, iCloud) are downloaded in the background once you stop
  on them and then shown; their thumbnails show a cloud instead of triggering downloads
- View PDF documents with page navigation; a dedicated **PDF toolbar** with
  ◀/▶ buttons, a page indicator, jump-to-page and page-to-JPEG capture
- Zoom and pan, plus a **zoom indicator** in the status bar
- **Shrink / enlarge to window** — two toggles in the status bar decide how an
  image is displayed when loaded; with both off everything is shown at its
  original size (1:1). Manual zoom temporarily overrides the choice. The setting
  is per-profile and does not apply to PDFs or video
- **Rotate image** by 90° (visual only; `[`/`L` left, `]` right)
- **Crop** — select an area with the mouse and the view is cropped to it; PDF
  pages can be cropped too, turning the selection into a standalone image that
  can be rotated and stored via Save as, leaving the document untouched
- **Screen region capture** — works outside the application and across all
  monitors; select an area and the capture opens in the app (stored temporarily);
  stops any playing video, slideshow or displayed PDF so the capture is visible
  right away. macOS uses the system `screencapture`, other platforms a custom
  overlay
- **Resizable thumbnail panel** — drag its right edge; thumbnails scale
  automatically and the width is remembered between runs
- **Save / Save as** — store an edited image (crop, rotation) as JPEG; Save
  offers overwriting the original or renaming, Save as opens a dialog for the
  name and target folder; a screen capture gets a suggested name based on
  capture time, and a name clash offers overwrite or rename in place
- **Restore last file** — moves files sent to the Delete folder back where they
  came from (LIFO — most recent first)
- **Reload folder** (F5) — rescans the folder and picks up added/removed files
- **Sorting** — dropdown in the toolbar (name / date / size, ascending/descending)
- **Drag & drop** a folder or file onto the window
- **Context menu** — reveal in Finder, copy image / path
- Slideshow with a selectable interval (1, 2, 3, 5, 10, 20 or 30 s) via a
  toolbar dropdown
- Deleting and renaming files; on volumes without trash support (typically SMB
  network shares) the app offers permanent deletion with an explicit confirmation
- **Image labels** — up to 5 colour labels per image; filter the folder by them;
  rename, recolour or delete a label from the right-click menu
- **Favourite folders** — a toolbar of colour buttons for quick switching;
  up to 10 folders, click to open, right-click to remove
- **Move to folder** — user-defined buttons for sorting files by topic (name,
  colour, target folder); bulk move via multi-selection in the thumbnail panel
  (Ctrl/Shift+click); never overwrites on a name clash; moves can be undone
  (LIFO); buttons are per-profile
- **Companion files (image/video)** — optional, per-profile: moving or deleting a
  file also moves/deletes other images and videos sharing its base name in the
  same folder (e.g. `123.jpg` + `123.mp4`); PDFs are never paired; with several
  matches a dialog offers all / active only / cancel; undo restores the whole
  group at once
- **Folder navigation** — four buttons for moving around the directory tree:
  ◀/▶ to the alphabetically previous/next sibling, ▲ one level up, ▼ into the
  first subfolder; each button shows the target name and how many folders lie in
  that direction; the internal "Delete" folder is excluded; the structure is
  probed only while the panel is enabled and re-checked on every click, so a
  folder deleted or renamed in the meantime causes no error
- **Settings and toolbars are per-profile and saved immediately** — every change
  (toolbars, image/video/PDF processing, deletion, cache, sorting…) is written to
  the config right away rather than on exit, so it survives a crash or a forced
  quit. Switching profiles or leaving fullscreen restores everything exactly as
  the active profile has it
- 5 switchable UI layouts (Classic, Filmstrip, Immersive, Gallery, Pro)
- Asynchronous image loading with a RAM cache plus a disk thumbnail cache
  (auto-pruned)
- **Thumbnails on demand** — only the visible ones (plus half a screen around
  them) are generated, so opening a folder with thousands of files on slow or
  network storage doesn't read them all at once. After a moment of idle time the
  rest are cached slowly in the background (video thumbnails only after a long
  idle), and the background work yields to whatever you're viewing
- **Cache progress indicator** — while thumbnails are being saved to the cache
  in the background, the status bar shows how many images and (separately) how
  many videos are done, with a progress bar and a "paused" note when the work
  is waiting for you to stop browsing; it disappears when finished
- **Progressive folder loading** — with name sorting, files appear as the
  listing arrives instead of after the whole folder has been read; a progress
  counter and a Cancel button (or Esc) are shown while it runs
- **Fast on network storage** — on macOS the folder listing comes in large
  chunks (`getattrlistbulk`, several times faster over SMB) together with file
  sizes and dates, so thumbnail cache keys need no per-file network round trip;
  JPEG thumbnails are taken from the small preview embedded in the EXIF header
  (only the first ~128 kB of the file is read; files without a usable preview
  fall back to a normal decode); image metadata and neighbour prefetching no
  longer block the window while browsing; cache warm-up and neighbour
  prefetching wait until the folder listing is finished, and quitting doesn't
  wait more than 3 s for reads stuck on the network
- **Local diagnostic log** — timings of folder loading, thumbnails, UI stalls
  and file operations are written to `~/Library/Logs/PictureViewer/` (macOS) or
  `%LOCALAPPDATA%\JiriKrejci\PictureViewer\logs` (Windows), one file per run,
  the 10 newest kept. It never leaves your machine; open it via
  *Help → Show log folder*
- **Batch operations show progress** — deleting or moving many files at once
  shows a progress dialog with Cancel, and warns if the folder is still loading
- **Inline video player** (Qt Multimedia) — MP4, MKV, MOV, WebM and more, played
  in the app window; loops until stopped; zoom (+/-), mouse pan, fullscreen,
  arrow-key seeking, volume, buffering overlay; metadata (size, resolution,
  duration, bitrate) and the file's position in the folder in the status bar
- **Automatic updates** — Help → Check for updates downloads a new release from
  GitHub, verifies its SHA256 and on Windows installs it directly
- **Window geometry is remembered** — restores position and size; falls back to
  the default size when the screen resolution differs
- **Consistent toolbar look** — custom colour icons, uniform button size, no
  borders or separator lines; the PDF toolbar always sits below the others
- **Dock menu (macOS)** — right-click or long-press the Dock icon for
  "Spustit další" (Launch another), which starts a new instance even while
  one is already running
- Unit tests for the core (Qt Test)

## Building

### Requirements

All platforms:
- **CMake** 3.21+ ([cmake.org](https://cmake.org))
- **Qt 6.5+** ([qt.io](https://www.qt.io/download))

### macOS

```bash
# Install Qt (via Homebrew)
brew install qt

# Build
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . --parallel

# Run
./PictureViewer.app/Contents/MacOS/PictureViewer

# Unit tests
ctest --output-on-failure
```

**Note**: if Qt is installed elsewhere, point CMake at it:
```bash
cmake .. -DCMAKE_PREFIX_PATH=/path/to/Qt/6.5.3 -DCMAKE_BUILD_TYPE=Release
```

### Windows

#### 1. Install dependencies

**Visual Studio 2022** (the Community Edition is free)
- Download from [microsoft.com](https://visualstudio.microsoft.com)
- Select "Desktop development with C++" during installation

**CMake**
- Download from [cmake.org](https://cmake.org)
- Install with the regular .exe installer

**Qt 6.5.3+**
- Download the Qt Online Installer from [qt.io](https://www.qt.io/download)
- Run it and select: Qt → 6.5.3 (or newer) → MSVC 2022 64-bit
- Note the installation path (e.g. `C:\Qt\6.5.3`)

#### 2. Build in PowerShell or cmd

```powershell
git clone https://github.com/iamjk78/PictureViewer_v2.git
cd PictureViewer_v2
mkdir build
cd build

# Replace C:\Qt\6.5.3 with your Qt installation path
cmake .. -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_PREFIX_PATH="C:\Qt\6.5.3\msvc2019_64" `
  -DCMAKE_BUILD_TYPE=Release

cmake --build . --config Release --parallel
```

#### 3. Run

```powershell
.\Release\PictureViewer.exe
```

---

## Controls

| Key | Action |
|---|---|
| `←` / `→` | Previous / next image; seek ±10 % (in video) |
| `Shift+←` / `Shift+→` | Previous / next file (in video) |
| `↑` / `↓` | First / last image; restart / stop (in video) |
| `PageUp` / `PageDown` | Previous / next PDF page |
| `S` | Start / stop slideshow |
| `F` | Fullscreen |
| `D` / `Delete` | Delete or move to the Delete folder |
| `R` | Rename file |
| `F5` | Reload folder |
| `[` / `L` , `]` | Rotate left / right |
| `G` | Play video |
| `Space` | Play / pause (in video) |
| `+` / `-` | Zoom (images and video) |
| `0` / `Space` | Original size / fit to window |
| `Esc` | Cancel crop / leave fullscreen / cancel folder loading, otherwise close |

Right-clicking an image opens a context menu (reveal in Finder, copy image /
path). Folders and files can also be dropped onto the window.

---

## Settings

The configuration is **per-profile** and lives in:
- **macOS**: `~/Library/Preferences/JiriKrejci/PictureViewer/profiles/<profile>/config.ini`
- **Windows**: `%LOCALAPPDATA%\JiriKrejci\PictureViewer\profiles\<profile>\config.ini`

The Settings menu covers:
- Application appearance (5 UI layouts)
- File sorting (name / date / size, ascending / descending)
- Remembering the last folder (if reopening it takes more than 5 seconds — slow or
  network storage — the app gives up and starts without a folder)
- File deletion mode
- Thumbnail cache (enable/disable, folder, current size)
- PDF processing

---

## Development

Written in C++20 with the Qt6 framework. Layout:
- `src/app/` — GUI components (Qt widgets)
- `src/core/` — GUI-free logic
- `src/workers/` — asynchronous tasks (FolderScanWorker, ThumbnailWorker)
- `tests/` — unit tests for the core (Qt Test), run via `ctest`

---

Questions? Open an [issue](https://github.com/iamjk78/PictureViewer_v2/issues).
