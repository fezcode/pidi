# pidi

A small, native, **resizable** PDF reader written in C with
[raylib](https://www.raylib.com/) — styled after [tivi](../tivi)/[Timp](../Timp),
powered by [PDFium](https://pdfium.googlesource.com/pdfium/) (BSD) for parsing,
rendering, text, search, forms and annotations. Adobe-Reader-class features
wrapped in a borderless, warm Hi‑Fi interface.

<p align="center">
  <img src="examples/banner.png" alt="pidi — reading the PIML specification" width="720"/>
</p>

## Features

- **Renders everything** — text, vector and image content go through PDFium, so
  any PDF it supports opens crisply, including **password‑protected** files.
- **Tabs** — up to 12 documents open at once. `Ctrl+O`, drag‑and‑drop and a second
  launch all add a tab instead of replacing what you were reading; `Ctrl+Tab`
  cycles, the × or a middle‑click closes. The strip only appears once a second
  document is open.
- **Resizable, borderless window** — drag any edge/corner to resize, drag the top
  bar to move, double‑click or `F11` for fullscreen, maximize, always‑on‑top.
  Win11 DWM rounded corners + drop shadow; the page is centered and the layout is
  fully fluid.
- **Layouts & zoom** — continuous scroll, single page, or two‑up spreads;
  fit‑width / fit‑page / actual‑size, Ctrl+wheel zoom‑to‑cursor, rotate.
- **Page tone** — **Day / Night / Sepia / Dim** (`N` cycles). Night inverts
  *luminance* rather than each channel, so a blue heading stays blue instead of
  flipping to orange, and paper lands on the same warm near‑black as the chrome.
  The tone is baked into the page cache, so it costs nothing per frame.
- **Resume where you left off** — each recent file remembers its page, zoom, fit
  and layout; reopening a long document returns to it. Off via
  Settings → *Resume reading position*.
- **Navigate** — page next/prev, click‑to‑type go‑to, an **Outline / TOC** panel,
  a **Thumbnails** panel, internal + external hyperlinks, recent files.
- **Text** — drag‑select and **copy** (Ctrl+C), plus full‑text **search** with
  all‑match highlighting, next/prev, match count, case / whole‑word, and a
  **results list** giving the page and a line of context for every hit — click one
  to jump to it.
- **Document properties** (`Ctrl+D`) — title, author, subject, keywords, creation
  and modification dates, page count and size, PDF version, file size, and whether
  the file is encrypted, fillable or tagged.
- **Markup** — highlight, underline, strikeout, freehand ink, sticky notes; a
  styled right‑click context menu on a selection; **saved back into the PDF**.
- **Forms** — fill AcroForm text fields, toggle checkboxes / radios / buttons,
  and save the filled form.
- **Print** — the native Windows print dialog, rendered at up to 300 DPI and
  fit‑to‑page.
- **System integration** — single‑instance (a second launch hands its file to the
  running window), persistent settings, drag‑and‑drop.
- **Hisashi menubar** — while [Hisashi](../hisashi) is running, pidi's
  File / Edit / View / Go / Tools / Window menus appear in its macOS‑style menubar
  (the [hoswl](../hisashi/docs/hoswl-protocol.md) protocol), with live checkmarks
  and greyed‑out rows. Switch it off under Settings → *Hisashi menubar*.

## Building

### Dependencies (MSYS2 / MinGW‑w64)

```powershell
pacman -S mingw-w64-x86_64-gcc mingw-w64-x86_64-pkgconf mingw-w64-x86_64-raylib
.\tools\fetch-pdfium.ps1      # downloads prebuilt PDFium + builds a MinGW import lib
```

### Build

```powershell
.\build.ps1
.\build\pidi.exe "C:\path\to\document.pdf"
```

`build.ps1` compiles `src/*.c`, links raylib (static) and the prebuilt PDFium
(`vendor\pdfium`), and copies `pdfium.dll` next to `build\pidi.exe`.

### Standalone build

```powershell
.\bundle.ps1        # → dist\win-x64\  (pidi.exe + pdfium.dll + every DLL it needs)
```

| Script | Does |
| --- | --- |
| `build.ps1`     | Compiles + links `build\pidi.exe`. |
| `bundle.ps1`    | Stages a standalone `dist\win-x64\` (exe + DLLs). |
| `installer.ps1` | Packages `dist\win-x64\` into a Windows `Setup.exe` via [Forge](../Forge). |

## Usage

- **Open**: drag a PDF onto the window, click **`+`** (top‑left), or press `Ctrl+O`.
- **Select text**: drag with the **select** tool; **right‑click** for Copy /
  Highlight / Underline / Strike out / Search.
- **Annotate**: pick the **highlight**, **pen** or **note** tool from the bottom bar.
- **Fill a form**: click a field (text fields open an entry box; checkboxes toggle).
- **Save** your edits with `Ctrl+S` (or `Ctrl+Shift+S` for a copy).

### Keyboard

| Key | Action | Key | Action |
| --- | --- | --- | --- |
| Ctrl+O | Open in a new tab | Ctrl+F | Find |
| Ctrl++ / Ctrl+− | Zoom in / out | F3 / Shift+F3 | Next / prev match |
| Ctrl+0 | Fit page | Ctrl+C | Copy selection |
| Ctrl+1 | Actual size | Ctrl+S / Ctrl+Shift+S | Save / Save as |
| Ctrl+2 | Fit width | Ctrl+P | Print |
| Ctrl+W | Close tab | Ctrl+D | Document properties |
| Ctrl+Tab / Ctrl+Shift+Tab | Next / prev tab | Ctrl+PgDn / Ctrl+PgUp | Next / prev tab |
| PgUp / PgDn | Prev / next page | Home / End | First / last page |
| ↑ / ↓ · Space | Scroll | Ctrl+L / F11 | Fullscreen |
| V / H | Select / hand tool | O / T | Outline / thumbnails |
| N | Page tone | Ctrl+Z | Undo |
| Esc | Back / close | dbl‑click | Fullscreen |

## Configuration

`config.ini` lives in `%APPDATA%\fezcode\pidi\`. Persisted: window geometry, recent files,
layout mode, fit mode, page‑shadow, page tone (`page_tone=0..3`), always‑on‑top, the
resume switch (`resume=1`), and the Hisashi‑menubar switch (`hisashi_menubar=1`, on by
default — harmless when Hisashi isn't running).

Each `recent=` line may be followed by a `recentpos=<page> <zoom> <scroll> <fit> <mode>`
line holding that file's reading position. Configs written by older versions simply
don't have them and open at page 1.

## Command line

```
pidi [files...]      Open PDFs — one tab each, up to 12
pidi -h | --help     Show help
pidi -v | --version  Show version
pidi --probe FILE    Print page count / title / size (diagnostic)
pidi --info FILE     Print full document properties (title, author, dates, …)
```

The CLI modes borrow the console they were launched from, and honour redirection —
`pidi --info doc.pdf > props.txt` works.

## Project layout

```
src/
  main.c        window, borderless chrome, tabs, UI, panels, tools, input, drawing
  pdf.c         PDFium engine — open/render/text/search/outline/links/annots/forms/properties/save
  view.c        layout math — single/continuous/two-up, zoom, page<->screen transforms
  raster.c      async page rasteriser + LRU texture cache, keyed per document; page tone
  print.c       Win32 GDI printing
  osdoc.c       native dialogs, DWM corners/shadow, UTF-8 args, console
  config.c      persistent %APPDATA% settings + per-file reading positions
  singleinst.c  single-instance (forward files to the running window)
  menubar.c     Hisashi menubar bridge (hoswl) — publishes the menus, dispatches clicks
  hoswl.h       vendored Hisashi OS Window Layer client (copy of Hisashi/sdk/hoswl — never edited here)
vendor/pdfium   prebuilt PDFium (fetched by tools\fetch-pdfium.ps1)
```

## Credits

- **raylib** — window, input, GPU rendering (zlib).
- **PDFium** — PDF parsing / render / text / forms / annotations (BSD 3‑Clause).
- Visual design after **tivi** / **Timp** by Şamil Bülbül.

All code written for this project is released into the public domain.

## Application icon

The approved transparent artwork is `assets/icon-master.png`. Run `python tools/make-icon.py` with Python and Pillow to regenerate the PNG sizes, Windows ICO and raster-backed SVG wrapper. Generated assets are committed; normal builds do not require Python.
`src/icon.h` embeds matching raster frames for the runtime window icon.
