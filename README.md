# PictureViewer v2

*English version — [česká verze](README.cs.md)*

[![CI](https://github.com/iamjk78/PictureViewer_v2/actions/workflows/ci.yml/badge.svg)](https://github.com/iamjk78/PictureViewer_v2/actions/workflows/ci.yml)

A fast, no-nonsense image, video and document viewer written in C++20 / Qt6 for **macOS** and
**Windows**. Current version **0.37**.

> **Note on language:** the application's user interface and built-in help are in
> **Czech** — it is primarily a tool for Czech users. This README, commit messages
> and release notes are in English.

## Features

- Browse files in a folder — JPG, PNG, GIF, BMP, WEBP, TIFF, SVG and other formats
  provided by the installed Qt image plugins; HEIC and HEIF use the system
  decoder (Windows needs HEIF Image Extension and HEVC Video Extensions from the
  Microsoft Store)
- **Default app for files** (macOS) — choose in Settings which file types open in
  PictureViewer when double-clicked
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
  ◀/▶ buttons, a page indicator, jump-to-page and capture of a page as an image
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
- **Save / Save as** — after a crop or rotation, Save asks how to store the edited
  image: as a new file by default, overwriting the original as the second choice.
  Save as offers a name, a format (the original one preselected) and a target folder
  (the original's or a favourite); for video it stores an unchanged copy; a screen
  capture is offered as PNG with a name based on the capture time, and a name clash
  offers overwrite or rename. Saved images carry no EXIF data. The app asks before
  discarding unsaved edits
- **Undo** — `Ctrl+Z` / `⌘Z` discards unsaved edits of the shown image; without any,
  it takes back the latest moves one by one, whether they
  went to a custom folder or to the Delete folder; the restore button brings back
  files from the Delete folder
- **Menus** — every action is also in the menus; whatever does not fit on a toolbar
  in a narrow window is under the » button
- **Reload folder** (F5) — rescans the folder and picks up added/removed files
- **Sorting** — dropdown in the toolbar (name / date / size, ascending/descending)
- **Drag & drop** a folder or file onto the window
- **Context menu** — reveal in Finder, copy image / path
- Slideshow with a selectable interval (1, 2, 3, 5, 10, 20 or 30 s) via a
  toolbar dropdown
- Deleting and renaming files. Deleting is disabled by default and is enabled in
  the Settings menu (to the trash, or to a Delete folder); on volumes without trash
  support (typically SMB network shares) the app offers permanent deletion with an
  explicit confirmation
- **Image labels** — up to 5 colour labels per image; filter the folder by them;
  rename, recolour or delete a label from the right-click menu
- **Favourite folders** — a toolbar of colour buttons for quick switching;
  up to 10 folders, click to open, right-click to remove
- **Move to folder** — user-defined buttons for sorting files by topic (name,
  colour, target folder); bulk move via multi-selection in the thumbnail panel
  (Ctrl/Shift+click); never overwrites on a name clash; moves can be undone
  (LIFO); buttons are per-profile
- **Companion files (image/video)** — optional, per-profile: moving or deleting a
  file also moves/deletes its counterpart with the same base name in the same
  folder – the video for an image and vice versa (e.g. `123.jpg` + `123.mp4`); PDFs
  and documents are never paired; with several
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
  (at most 1 GB, least recently used thumbnails removed first)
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
- **Inline video player** (Qt Multimedia, FFmpeg backend supplied with Qt) — played
  in the app window on both macOS and Windows, AV1 included; supported extensions: `.mp4`, `.mkv`, `.avi`, `.mov`, `.ts`,
  `.mpg`, `.mpeg`, `.webm`, `.wmv`, `.m4v`, `.flv`, `.f4v`, `.m2ts`, `.mts`, `.3gp`,
  `.3g2`, `.divx`, `.asf`; loops until stopped; zoom (+/-), mouse pan, fullscreen,
  arrow-key seeking, volume, buffering overlay; metadata (size, resolution,
  duration, bitrate) and the file's position in the folder in the status bar
- **Update check** — Help → Check for updates looks for a newer release on GitHub
  (also quietly after startup). On Windows the app downloads the installer, verifies
  its SHA256 and installs it; on macOS it only opens the release page, where you
  download the new .dmg yourself
- **Window geometry is remembered** — each profile restores its own position and size; falls back to
  the default size when the screen resolution differs
- **Consistent toolbar look** — custom colour icons, uniform button size, no
  borders or separator lines; the PDF toolbar always sits below the others
- **Dock menu (macOS)** — right-click or long-press the Dock icon for
  "Spustit další" (Launch another), which starts a new instance even while
  one is already running
- Unit tests for the core (Qt Test)

## Installation

Pre-built releases are on the [Releases page](https://github.com/iamjk78/PictureViewer_v2/releases):

- **Windows**: `PictureViewer-Setup.exe`, the installer.
- **macOS**: `PictureViewer-<version>-macOS-arm64.dmg`. It is built for Apple Silicon
  only (Intel Macs: build from source) and is not signed with a developer certificate,
  so macOS blocks the first launch:
  - **macOS 15 (Sequoia) and newer**: try to open the app once; it gets blocked. Then open
    **System Settings → Privacy & Security**, click **Open Anyway** next to the message
    about PictureViewer and confirm with your administrator password.
  - **macOS 14**: right-click the app and choose **Open**.

### Requirements

- **macOS**: 14.4 or newer, Apple Silicon or Intel
- **Windows**: Windows 10 version 1809 or newer, or Windows 11; 64-bit

## Building from source

### Requirements

- **Qt 6.12.1 or newer** from the official Qt installer, with the modules **Qt PDF**,
  **Qt Multimedia** and **Qt Image Formats**
- **CMake 3.21** or newer ([cmake.org](https://cmake.org))
- **C++20 compiler**: Xcode Command Line Tools on macOS; Visual Studio 2022 with the
  "Desktop development with C++" workload on Windows

Homebrew Qt works for development on macOS, but it cannot play MKV, WebM, WMV, FLV
and AVI files.

### macOS

```bash
# Configure; replace the path with your Qt installation (e.g. ~/Qt/6.12.1/macos)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$HOME/Qt/6.12.1/macos"

# Build
cmake --build build --parallel

# Unit tests
ctest --test-dir build --parallel 4 --output-on-failure

# Run
./build/PictureViewer.app/Contents/MacOS/PictureViewer
```

### Windows

```powershell
git clone https://github.com/iamjk78/PictureViewer_v2.git
cd PictureViewer_v2

# Replace C:\Qt\6.12.1 with your Qt installation path
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_PREFIX_PATH="C:\Qt\6.12.1\msvc2022_64"

cmake --build build --config Release --parallel

# Unit tests
ctest --test-dir build --build-config Release --parallel 4 --output-on-failure

# Run
.\build\Release\PictureViewer.exe
```

The executable does not carry the Qt DLLs and plugins with it. To run it outside the
Qt development environment, copy them next to it with `windeployqt`:

```powershell
C:\Qt\6.12.1\msvc2022_64\bin\windeployqt.exe --release --no-translations build\Release\PictureViewer.exe
```

---

## Controls

| Key | Action |
|---|---|
| `←` / `→` | Previous / next file; seek ±10 % (in video) |
| `Shift+←` / `Shift+→` | Previous / next file (in video) |
| `↑` / `↓` | First / last file; restart / stop (in video) |
| `PageUp` / `PageDown` | Previous / next PDF page |
| `S` | Start / stop slideshow |
| `F` | Fullscreen |
| `D` / `Delete` (also `⌫` on Mac) | Delete or move to the Delete folder (if enabled) |
| `Ctrl+S` / `Ctrl+Shift+S` (`⌘S` / `⌘⇧S`) | Save / Save as |
| `Ctrl+Z` (`⌘Z`) | Discard unsaved image edits, otherwise undo the last move |
| `Ctrl+A` (`⌘A`) | Select all thumbnails |
| `R` | Rename file |
| `F5` | Reload folder |
| `[` / `L` , `]` | Rotate left / right |
| `G` | Play video |
| `Space` | Play / pause (in video) |
| `+` / `-`, `Ctrl` (`⌘`) `+` / `-` | Zoom (images and video) |
| `0` / `Space` / `Ctrl+0` (`⌘0`) | Original size |
| `Ctrl+O` (`⌘O` on macOS) | Open file |
| `Ctrl+Shift+O` (`⌘⇧O` on macOS) | Open folder |
| `Ctrl+T` (`⌘T` on macOS) | Show / hide the thumbnail panel |
| `Esc` | Cancel crop / leave fullscreen / cancel folder loading, otherwise close (asks if there are unsaved edits) |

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

## Licence

PictureViewer is released under the MIT licence (see [LICENSE](LICENSE)). Third-party
licences are in [licenses/](licenses/).

---

Questions? Open an [issue](https://github.com/iamjk78/PictureViewer_v2/issues).
