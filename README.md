# MediaGallery

A high-performance, cross-platform media gallery app for **Windows**, **Linux**, and **macOS**.
Built with **C++20** and **Qt 6.8+**.

---

## Features

One sentence each - the full list, all keyboard shortcuts and where the app
stores its data are in **[FEATURES.md](FEATURES.md)**.

- **Media formats** - images (including RAW and HEIC), video, audio, PDF, text and source files, DOCX and HTML.
- **Audio player** - `Alt+A` turns the gallery into a player with shuffle, repeat and a 10-band equalizer.
- **Gallery** - grid view with adjustable tiles, fullscreen, random mode, and a **split view** for up to four files side by side with draggable panes.
- **Tags & categories** - your own categories and tags per file, stored in one compact file per folder next to the media, with filtering and search.
- **PDF viewer** - page thumbnails, search, text selection, and audio/video annotations played in place.
- **PDF page extraction** - pick pages from one or many PDFs and save them losslessly as a new file.
- **PDF editor** - notes, drawings, highlights, redaction, signature stamps, form filling, page reordering, text editing and **tracked changes** for your own annotations; export keeps the original content byte-for-byte wherever possible.
- **Image editor** - non-destructive crop, rotate, adjust and draw, with the same **tracked changes** as the PDF editor; the original file is never overwritten.
- **DOCX editor** - a loss-preserving Word editor: only what you touch is rewritten. Tables, pictures, contents list, tracked changes (shown and resolvable), spell checking, find & replace, and PDF export.
- **Text & source editor** - syntax colouring for 28 languages, folding, line numbers, indent guides, bracket matching, find & replace, an overview column and its own colour themes; plus a live HTML preview and a formatted Markdown view.
- **Tables** - `.csv` and `.tsv` open as an editable table with detected separator and header row, formulas (`=A1+B2`), filter and sorting; a DATEV booking batch (`EXTF`/`DTVF`) is recognised by its content, shows a file-header summary and debit/credit totals, and stays read-only.
- **Live transliteration** - type Latin, get Arabic, Hiragana or Katakana while you write.
- **Appearance** - every colour of the interface is adjustable, the editor has its own separate palette, and both can be exported and shared.
- **Desktop integration (Linux, macOS)** - an application menu entry (Linux) or an app in *Applications* (macOS) with its own icon, and *Open with* for supported files and folders.

---

## Build Instructions

### Requirements
- Qt 6.8 or newer (developed with Qt 6.11 and 6.12) with modules:
  `Core`, `Gui`, `Qml`, `Quick`, `QuickControls2`, `Multimedia`, `Pdf`, `Svg`
- **Optional**: ZLIB, to enable the **DOCX editor**. If absent, the app builds and runs normally, falls back to Qt's own `qCompress`/`qUncompress`, and only DOCX is disabled - every PDF feature (viewing, editing, page extraction, embedded media) stays fully available. DOCX files still appear in the gallery, but their tiles are greyed out and explain on hover why they cannot be opened
- **Optional**: Tesseract + Leptonica (via pkg-config) to enable **OCR for scanned PDFs**. If absent, the app builds and runs normally with OCR disabled
- **Optional**: Hunspell (via pkg-config) plus a dictionary, to enable **spell checking** in the DOCX editor. If either is missing, the feature stays off and the settings page says why
- CMake 3.21+
- C++20-capable compiler:
  - Windows: MSVC 2022
  - Linux: GCC 12+ / Clang 15+
  - macOS: Clang 15+

Without `-DCMAKE_BUILD_TYPE`, the project configures as **Release** (`-O3` plus
link-time optimisation); pass `-DCMAKE_BUILD_TYPE=Debug` for a debug build.
`cmake --preset ninja` uses the bundled `CMakePresets.json` and builds into its
own directory.

> [!NOTE]
> **Optional: OCR and spell checking - where to look for the language files**
>
> The install commands are under *Prerequisites* of each system. If you add Tesseract or Hunspell
> after building, configure and build again; language files only need a restart of the app.
>
> | | OCR (Tesseract) | Spell checking (Hunspell) |
> |---|---|---|
> | **Files** | `<language>.traineddata` | `<language>.aff` and `<language>.dic` |
> | **Arch Linux** | packages `tesseract-data-<language>` | packages `hunspell-<language>` |
> | **Debian / Ubuntu** | packages `tesseract-ocr-<language>` | packages `hunspell-<language>` |
> | **macOS** | English is included; all others: Homebrew `tesseract-lang` | not in Homebrew: search for "LibreOffice dictionaries" |
> | **Folder on Linux** | `/usr/share/tessdata` or `/usr/share/tesseract-ocr/5/tessdata` | `/usr/share/hunspell` |
> | **Folder on macOS** | `/usr/local/share/tessdata` | `/Library/Spelling` |
>
> On Apple Silicon, Homebrew stores the OCR files elsewhere. Link them once:
> `sudo mkdir -p /usr/local/share && sudo ln -s "$(brew --prefix)/share/tessdata" /usr/local/share/tessdata`

### Windows (vcpkg)

#### Prerequisites

Visual Studio 2022 with the *Desktop development with C++* workload, Git, CMake and
[vcpkg](https://github.com/microsoft/vcpkg). Then install the libraries:

```bash
vcpkg install qtbase qtdeclarative "qtmultimedia[qml]" qtsvg "qtwebengine[core,pdf]" zlib --triplet x64-windows
```

`qtwebengine[core,pdf]` builds only the Qt PDF module, not the browser engine. vcpkg
compiles Qt from source, so the first run takes a long time.

#### Clone
```bash
git clone https://github.com/Gewinkh/MediaGallery.git
cd MediaGallery
```

#### Build
```bash
cmake -B build -DCMAKE_TOOLCHAIN_FILE=<vcpkg_root>/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release --parallel 2
```

#### Start

```bash
.\build\Release\MediaGallery.exe
```

---

### Linux

#### Prerequisites

Arch Linux:

```bash
sudo pacman -S --needed git cmake gcc make pkgconf qt6-base qt6-declarative qt6-multimedia qt6-svg qt6-webengine zlib
# optional: OCR and spell checking (English)
sudo pacman -S --needed tesseract tesseract-data-eng leptonica hunspell hunspell-en_us
```

Debian 13 or newer, Ubuntu 26.04 or newer (older releases ship a Qt below 6.8):

```bash
sudo apt install git cmake g++ make pkgconf qt6-base-dev qt6-declarative-dev qt6-multimedia-dev qt6-pdf-dev qt6-svg-dev zlib1g-dev \
  qml6-module-qtquick-controls qml6-module-qtquick-layouts qml6-module-qtquick-dialogs \
  qml6-module-qtquick-shapes qml6-module-qtquick-window qml6-module-qtquick-pdf qml6-module-qtmultimedia
# optional: OCR and spell checking (English)
sudo apt install tesseract-ocr libtesseract-dev libleptonica-dev libhunspell-dev hunspell-en-us
```

On Arch the Qt PDF module is part of `qt6-webengine`.

#### Clone
```bash
git clone https://github.com/Gewinkh/MediaGallery.git
cd MediaGallery
```

#### Build

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
```

#### Install

```bash
sudo cmake --install build
```

#### Start

```bash
./build/MediaGallery
```

Installs the program, a desktop entry and the app icon under `/usr/local` (set
`-DCMAKE_INSTALL_PREFIX` when configuring to choose another place). MediaGallery
then appears in the application menu and under *Open with* for its file types and
for folders. Some desktops pick up the new entry only after
`sudo update-desktop-database /usr/local/share/applications`. If the icon does not
show up, log out and in again; refreshing the icon cache is optional and needs `-t`
there: `sudo gtk-update-icon-cache -f -t /usr/local/share/icons/hicolor`.

To update, build again and install again - the new files replace the old ones.
Use the same build folder you installed from, and restart the app afterwards:

```bash
git pull
cmake --build build --parallel 2
sudo cmake --install build
```

Settings and the files next to your media are not touched. To remove the
installed files again: `sudo xargs rm < build/install_manifest.txt`.

---

### macOS

#### Prerequisites

The Xcode Command Line Tools (compiler and Git) and Homebrew, then:

```bash
xcode-select --install   # only if not installed yet
brew install cmake ninja pkgconf qt
# optional: OCR and spell checking
brew install tesseract hunspell
```

#### Clone
```bash
git clone https://github.com/Gewinkh/MediaGallery.git
cd MediaGallery
```

#### Build

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
```

#### Install

```bash
cmake --install build
```

#### Start

```bash
open build/MediaGallery.app
```

Copies `MediaGallery.app` to `/Applications` (set `-DCMAKE_INSTALL_PREFIX` when configuring to
choose another place). Finder then lists MediaGallery under *Open With* for images, audio, video,
PDF, Word and text files and for folders, and you can drop a file or folder on its Dock icon. It
never replaces the app that already opens a file type by default; choose it under *Get Info ▸ Open
with ▸ Change All* if you want it there.

---

## Changelog

### Latest

- **Fix**: **Ctrl+R in tables**: The shortcut now switches CSV, TSV, DATEV and `.txt` files opened as tables between table view and raw text, just as it already does for HTML and Markdown.
- **Fix**: **Renaming and deleting open files**: Open files no longer lose edits or reappear under their old names. Saved files close automatically; files with unsaved changes or an ongoing save or export are left untouched, with the status line identifying them. This also applies to folders, multiple files, notes, `Ctrl+Z` and `Ctrl+Y`. Renaming through the title bar keeps the file open.
- **Improvement**: **Renaming in the title bar**: On Linux and macOS, renaming an open file no longer causes a reload or flicker. The page, zoom, scroll position, search, undo history and video playback are preserved. `Enter` confirms the name and restores the previous view; `Esc` cancels. The name field and tag row are no longer cut off.

---

## Issues

Known limitations, open bugs and what is not built yet:
**[LIMITATIONS.md](LIMITATIONS.md)**.

---

## License

MediaGallery is licensed under the MIT License. See `LICENSE` for details.

The MIT License covers MediaGallery's own source code only. Qt and every other
third-party component remain under their own licenses; they are listed, with
their sources and the obligations a binary distribution would carry, in
**[THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md)**.
