# pidi — a tivi-style PDF reader (design)

**Date:** 2026-06-08
**Status:** Approved (design); pending spec review
**Author:** Şamil Bülbül (with Claude)

## 1. Summary

`pidi` is a native, borderless, resizable PDF reader for Windows, written in C
with [raylib](https://www.raylib.com/) for the window/input/GPU/UI and
[PDFium](https://pdfium.googlesource.com/pdfium/) for all PDF parsing, rendering,
text, search, forms, and annotations. It is a visual and structural clone of
[`tivi`](../../../tivi) (which is itself styled after Timp): the same warm-dark +
gold palette, supersampled anti-aliased rendering, hand-drawn vector icons,
borderless DWM-rounded chrome, auto-hiding controls, slide-in side panels, and OSD
toasts.

The goal for v1 is **broad Adobe Reader feature parity**: not just viewing, but
text selection/search, markup/annotations saved back into the PDF, AcroForm
filling, printing, and password-protected documents.

PDFium is the FFmpeg-equivalent engine: it plays the role `player.c`/FFmpeg plays
in tivi — the heavy native library hidden behind a clean wrapper, while raylib owns
the exact same UI shell.

## 2. Goals & non-goals

### Goals (v1)
- Open and render any PDF PDFium supports, including password-protected files.
- Smooth viewing on large (300+ page) documents: continuous, single-page, and
  two-up (spread) layouts; zoom (in/out, fit-width, fit-page, actual size,
  zoom-to-cursor); rotate; fullscreen.
- Navigation: page next/prev, go-to-page, outline/TOC panel, thumbnails panel,
  internal + external hyperlinks, recent files, multi-document tabs.
- Text: drag-select, copy, select-all; full-text search with all-match
  highlighting, next/prev, match count, case / whole-word options.
- Markup/annotations saved into the PDF: highlight, underline, strikeout, freehand
  ink, sticky notes, shapes, free-text boxes; color/thickness; delete; annotations
  list panel; Save (incremental) and Save As (copy).
- AcroForm filling: text fields, checkboxes, radio buttons, combo/list boxes,
  push buttons; Tab navigation between fields; save filled form.
- Printing: native Win32 print dialog, render at printer DPI, GDI spool, page
  range, scale-to-fit, current/all pages.
- Polish: persistent config, single-instance file forwarding, Adobe-like keyboard
  shortcuts, `-h`/`-v`/`--probe`, banner README, Forge installer.

### Non-goals (v1)
- XFA dynamic forms (requires the XFA-enabled PDFium build; deferred to a later
  phase — AcroForms only in v1).
- Digital signature creation/validation, redaction, OCR, document comparison,
  export to non-PDF formats, read-aloud/TTS, cloud/Acrobat-account features.
- Cross-platform support (Windows-only, matching tivi's DWM/Win32/GDI integration).

## 3. Engine & licensing decision

**Engine: PDFium, BSD-3-Clause.** Chosen as the most permissively licensed of the
candidates (MuPDF is AGPLv3, Poppler is GPL) and simultaneously the most capable:
PDFium is the only one of the three exposing a first-class C API that covers
render + text + search + outline + links + AcroForm filling + annotations +
printing in a single library. A BSD engine matches the public-domain ethos of the
app itself.

**Build approach:** PDFium is impractical to compile from source (depot_tools / gn /
ninja / Chromium toolchain). pidi links **prebuilt PDFium binaries** from the
maintained `bblanchon/pdfium-binaries` BSD releases (`pdfium-win-x64`): `include/`
headers + `bin/pdfium.dll` + import lib. For the MinGW `gcc` toolchain (same as
tivi) a MinGW import lib is generated from the DLL with `gendef` + `dlltool`.

**Risk + mitigation:** the prebuilt DLL is MSVC/clang-built while pidi compiles
with mingw `gcc`. The PDFium API is `extern "C"` and x64 Windows has a single
calling convention, so C-level interop works (structs are passed by handle/pointer,
not by value in ways that would break layout). **Step 1 of implementation is a
link smoke-test** (`FPDF_InitLibrary` + load a page + `FPDF_GetPageCount`) to prove
the toolchain before any UI work. Fallback if linking fights us: build pidi with
MSVC `cl.exe` instead of gcc (raylib is available for MSVC).

## 4. Architecture

raylib owns the window, input, GPU rendering, and all UI. PDFium is hidden behind
a wrapper. Modules mirror tivi's separation of concerns:

| Module | Role | tivi analog |
|---|---|---|
| `main.c` | window, borderless chrome, UI shell, input, drawing, panels, OSD | `main.c` |
| `pdf.c/.h` | PDFium wrapper: load/close, password, page sizes, render→RGBA, text page access, search, outline, links, save | `player.c` |
| `pdf_annot.c/.h` | annotations: create/edit highlight·underline·strike·ink·note·shape·free-text, save | `subs.c` (peer) |
| `pdf_forms.c/.h` | AcroForm fill environment, widget draw, field input/navigation | — |
| `raster.c/.h` | async page-render worker thread + LRU texture cache | decode thread |
| `view.c/.h` | scroll/zoom/fit math, layouts (single·continuous·two-up), page↔screen transforms | — |
| `osdoc.c/.h` | Win32 open/save dialogs, DWM corners/shadow, UTF-8 args, GDI printing, work area, console attach | `osvideo.c` |
| `tabs.c/.h` | open-documents list (multi-doc tabs) | `playlist.c` |
| `config.c/.h` | `%APPDATA%\pidi\config.ini` — geometry, recents, view prefs | `viconfig.c` |
| `singleinst.c/.h` | single instance; forward files to running window | reused from tivi |

Module-boundary contracts:
- **`pdf`** owns a single `FPDF_DOCUMENT` plus its text pages, outline, and link
  info. It exposes: open(path, password), close, page count, page size, render a
  page to an RGBA buffer at a given scale+rotation, get a text page, search,
  enumerate outline, hit-test links, save. It knows nothing about raylib, the
  viewport, or threads.
- **`raster`** depends on `pdf` and `view`. It runs a worker thread that renders
  the pages `view` says are visible (plus a lookahead window) at the current zoom,
  hands back RGBA buffers, and maintains an LRU cache keyed by (page, zoom-bucket).
  The main thread uploads buffers to raylib textures. It knows nothing about UI
  layout beyond "which pages and at what scale."
- **`view`** is pure math: given page sizes, zoom, layout mode, rotation, and
  scroll offset, it computes each page's on-screen rectangle, the set of visible
  pages, and bidirectional page↔screen coordinate transforms. No PDFium, no raylib,
  no I/O — fully unit-testable.
- **`main`** wires input → view/pdf/raster, draws everything into tivi's
  supersampled render target, and renders panels/toolbars/OSD.

## 5. Data flow

1. A file arrives (CLI arg, drag-drop, open dialog, or forwarded from a second
   instance). `tabs` adds it; `pdf` opens it (prompting for a password on
   `FPDF_ERR_PASSWORD`).
2. `pdf` reports page count and per-page sizes. `view` lays pages out for the
   current mode and computes the visible set for the current scroll/zoom.
3. `raster` renders visible + lookahead pages on its worker thread; the main thread
   uploads results to textures and the cache serves subsequent frames.
4. Each frame, `main` draws cached page textures into their `view` rectangles
   inside the supersampled UI target, then overlays selection highlights, search
   highlights, annotations, form widgets, chrome, panels, and OSD; finally the
   target is bilinear-downscaled to the window (tivi's exact present path).
5. Input mutates `view` (scroll/zoom/rotate/layout), `pdf` (nav/search/select), or
   the annotation/form model; changes invalidate the relevant `raster` cache
   entries.

## 6. UI design (tivi chrome, document-mapped)

- **Top bar:** `pidi` wordmark + filename, `+` open button (left); document **tabs**
  when more than one doc is open; window controls — always-on-top pin, minimize,
  maximize, close (right). Borderless drag-to-move, edge/corner resize, DWM rounded
  corners + shadow (off when maximized/fullscreen).
- **Center canvas:** pages on the warm-dark background with soft page shadows;
  continuous vertical scroll by default; letterboxed/centered.
- **Bottom control bar (= tivi's transport bar):**
  - prev / next **page**; `12 / 340` page indicator (click to type a page number);
  - **zoom slider** in tivi's volume position, plus −/+ buttons and a zoom %;
  - fit-width / fit-page / actual-size toggles; view-mode toggle
    (single·continuous·two-up); rotate; fullscreen;
  - right-side **panel buttons**: outline, thumbnails, search, annotations, settings.
- **Right slide-in panels (= tivi's panels):**
  - **Outline/TOC** — nested, click to jump to destination.
  - **Thumbnails** — rendered page thumbs, click to jump, current page highlighted.
  - **Search** — query field, options (case / whole-word), result list + match
    count, next/prev navigation, in-page all-match highlighting.
  - **Annotations** — list of annotations with jump/delete.
  - **Settings** — view defaults, theme toggles (e.g. page-shadow on/off), about.
- **Markup tool rail** (appears when entering markup mode): select · hand · highlight
  · underline · strike · ink · note · shape · free-text, with a color/thickness
  picker.
- **OSD toasts** ("Copied", "Saved", "Page 12") and corner notifications — identical
  styling to tivi (supersampled rounded rects, gold accent tick).

All shapes, icons, and glyphs are drawn with raylib primitives into the 2×
supersampled `RenderTexture2D` and bilinear-downscaled, exactly as tivi does, so the
visual fidelity matches.

## 7. Feature phases (all in v1; this is the build order)

- **Phase 0 — Toolchain proof:** link prebuilt PDFium from mingw gcc; `--probe`
  prints page count / encryption / form type / has-text. Gates the engine risk.
- **Phase A — Core viewer:** open (dialog/drag-drop/CLI), password prompt, render,
  continuous·single·two-up layouts, smooth scroll + hand-drag, zoom (in/out,
  fit-width, fit-page, actual, Ctrl+wheel zoom-to-cursor), page nav + go-to, rotate,
  fullscreen, outline panel, thumbnails panel, recent files, tabs, internal + web
  links.
- **Phase B — Text:** drag-select, copy, select-all; full-text search (highlight
  all, next/prev, count, case / whole-word).
- **Phase C — Markup:** highlight/underline/strike over selection, freehand ink,
  sticky notes, shapes + free-text box, color palette, delete, annotations panel,
  Save (incremental) / Save As.
- **Phase D — Forms:** AcroForm render + fill (text/checkbox/radio/combo/list/
  button), Tab navigation, save filled form. (XFA deferred.)
- **Phase E — Printing:** Win32 print dialog → render at printer DPI → GDI spool;
  page range, scale-to-fit, current/all.
- **Phase F — Polish & packaging:** config persistence, single-instance forwarding,
  Adobe-like shortcuts, `-h`/`-v`/`--probe`, banner README, `bundle.ps1`,
  Forge `installer.ps1`.

## 8. Keyboard shortcuts (Adobe-like)

| Key | Action | Key | Action |
|---|---|---|---|
| Ctrl+O | Open | Ctrl+W | Close tab |
| Ctrl+F | Find | F3 / Shift+F3 | Next / prev match |
| Ctrl+C | Copy selection | Ctrl+A | Select all (page) |
| Ctrl++ / Ctrl+− | Zoom in / out | Ctrl+0 | Fit page |
| Ctrl+1 | Actual size | Ctrl+2 | Fit width |
| ← / → · PgUp/PgDn | Prev / next page | Home / End | First / last page |
| Space / Shift+Space | Scroll down / up | Ctrl+L / F11 | Fullscreen |
| Ctrl+P | Print | Ctrl+S | Save |
| Ctrl+Shift+S | Save As | Esc | Back / exit fullscreen / close panel |

## 9. Error handling

- Missing `pdfium.dll` at startup → clear, actionable message (don't crash).
- Encrypted document → password prompt; wrong password → retry; cancel → graceful
  toast and no open.
- Corrupt/failed page render → placeholder tile in the page rect; keep scrolling.
- Navigation clamped to valid page range; go-to out of range rejected with a toast.
- Save/print failure → OSD toast with the reason; original file untouched on
  incremental-save failure.
- Search with no results → "No matches" in the search panel.

## 10. Testing

- **`pidi --probe FILE`** (like tivi's `--probe`): writes page count, encryption
  state, form type (none/AcroForm/XFA), and has-extractable-text to a file —
  verifiable regardless of subsystem.
- **`PIDI_SHOT` env** triggers an auto-screenshot after N frames for visual
  verification (tivi's `TIVI_SHOT` pattern).
- **`view.c` is pure** and gets a small unit harness for the page-layout and
  page↔screen transform math (the part most prone to subtle off-by-one bugs).
- **Sample-PDF set** for manual verification: text-heavy, scanned-image,
  password-protected, AcroForm, outline+links, and a 300+ page document for scroll/
  zoom performance.

## 11. Build & packaging (mirrors tivi)

- **`build.ps1`:** MSYS2 mingw64 `gcc`; raylib via `pkg-config` (static); prebuilt
  PDFium headers + generated MinGW import lib; Win32 libs `-lgdi32 -lcomdlg32
  -lole32 -loleaut32 -luser32 -ldwmapi -lshell32 -lwinspool -lwinmm -lopengl32 -lm`;
  `-mwindows` GUI subsystem with console-attach for CLI modes; windres-embedded
  icon; incremental object build keyed on header changes.
- **`bundle.ps1`:** stage a standalone `dist\win-x64\` (pidi.exe + `pdfium.dll` +
  any raylib runtime DLLs).
- **`installer.ps1`:** package `dist\win-x64\` into a Windows `Setup.exe` via Forge.
- **Conventions:** git repo, `.gitignore`, public-domain `LICENSE`, README with a
  banner image — same as tivi.

## 12. Decisions / defaults (vetoable)

- Windows-only.
- Multi-document **tabs** (Adobe-style).
- Default view = continuous layout + fit-width.
- **Save** = incremental write-back to the file; **Save As** = copy.
- AcroForms in v1; **XFA deferred**.
- Engine = PDFium (BSD), linked from prebuilt binaries with a generated MinGW
  import lib; MSVC fallback if mingw linking fails.
