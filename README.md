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
- **Resizable, borderless window** — drag any edge/corner to resize, drag the top
  bar to move, double‑click or `F11` for fullscreen, maximize, always‑on‑top.
  Win11 DWM rounded corners + drop shadow; the page is centered and the layout is
  fully fluid.
- **Layouts & zoom** — continuous scroll, single page, or two‑up spreads;
  fit‑width / fit‑page / actual‑size, Ctrl+wheel zoom‑to‑cursor, rotate.
- **Navigate** — page next/prev, click‑to‑type go‑to, an **Outline / TOC** panel,
  a **Thumbnails** panel, internal + external hyperlinks, recent files.
- **Text** — drag‑select and **copy** (Ctrl+C), plus full‑text **search** with
  all‑match highlighting, next/prev, match count, case / whole‑word.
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
| Ctrl+O | Open | Ctrl+F | Find |
| Ctrl++ / Ctrl+− | Zoom in / out | F3 / Shift+F3 | Next / prev match |
| Ctrl+0 | Fit page | Ctrl+C | Copy selection |
| Ctrl+1 | Actual size | Ctrl+S / Ctrl+Shift+S | Save / Save as |
| Ctrl+2 | Fit width | Ctrl+P | Print |
| Ctrl+W | Close document | | |
| PgUp / PgDn | Prev / next page | Home / End | First / last page |
| ↑ / ↓ · Space | Scroll | Ctrl+L / F11 | Fullscreen |
| V / H | Select / hand tool | O / T | Outline / thumbnails |
| Esc | Back / close | dbl‑click | Fullscreen |

## Configuration

`config.ini` lives in `%APPDATA%\fezcode\pidi\`. Persisted: window geometry, recent files,
layout mode, fit mode, page‑shadow, always‑on‑top, and the Hisashi‑menubar switch
(`hisashi_menubar=1`, on by default — harmless when Hisashi isn't running).

## Command line

```
pidi [files...]      Open a PDF
pidi -h | --help     Show help
pidi -v | --version  Show version
pidi --probe FILE    Print page count / title / size (diagnostic)
```

## Project layout

```
src/
  main.c        window, borderless chrome, UI, panels, tools, input, drawing
  pdf.c         PDFium engine — open/render/text/search/outline/links/annots/forms/save
  view.c        layout math — single/continuous/two-up, zoom, page<->screen transforms
  raster.c      async page rasteriser + LRU texture cache (worker thread)
  print.c       Win32 GDI printing
  osdoc.c       native dialogs, DWM corners/shadow, UTF-8 args, console
  config.c      persistent %APPDATA% settings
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

The editable icon design lives in `tools/make-icon.py`. Run
`python tools/make-icon.py` with Python, Pillow and a C compiler (`gcc`, or set
`CC`) to regenerate the SVG, PNG and multi-resolution Windows ICO assets.
The same generated C renderer supplies the runtime window icon, with no external image dependency.
