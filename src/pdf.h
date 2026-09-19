#ifndef PIDI_PDF_H
#define PIDI_PDF_H

#include <stdbool.h>
#include <stdint.h>

// pdf.c — the PDFium engine wrapper. raylib never sees a PDFium type; this module
// owns the document, renders pages to RGBA, and exposes outline/links/text/search.
// All PDFium calls are serialized behind a global lock so the async raster thread
// and the main (UI) thread can both reach the same document safely.

typedef struct Pdf Pdf;

enum { PDF_OK = 0, PDF_NEED_PASSWORD = 1, PDF_ERROR = 2 };

typedef struct {
    int  level;          // 0 = top level
    int  page;           // destination page index (-1 if none)
    char title[256];     // UTF-8
} PdfOutlineItem;

typedef struct {
    bool valid;
    bool is_uri;         // true → uri valid; false → internal dest_page
    int  dest_page;
    char uri[1024];      // UTF-8 (external link target)
} PdfLink;

// ---- library lifecycle (call once) ----
void pdf_global_init(void);
void pdf_global_shutdown(void);

// ---- document lifecycle ----
Pdf *pdf_create(void);
void pdf_destroy(Pdf *p);

// Open `path`. `password` may be NULL. Returns PDF_OK / PDF_NEED_PASSWORD / PDF_ERROR.
// On PDF_NEED_PASSWORD the file bytes are retained, so a retry with the right
// password is cheap (no re-read).
int  pdf_open(Pdf *p, const char *path, const char *password);
void pdf_close(Pdf *p);
bool pdf_is_open(const Pdf *p);
const char *pdf_error(const Pdf *p);
const char *pdf_path(const Pdf *p);
const char *pdf_title(const Pdf *p);   // doc Title metadata, else file name

int  pdf_page_count(const Pdf *p);
// Page size in PDF points (1/72").  Safe for any index in range.
void pdf_page_size(const Pdf *p, int page, float *w, float *h);

// ---- document properties ----
// Everything the properties panel shows. Strings are UTF-8 and always
// NUL-terminated; a field the PDF doesn't carry comes back empty.
typedef struct {
    char title[256], author[256], subject[256], keywords[256];
    char creator[256], producer[256];
    char created[64], modified[64];   // "2024-01-15 10:30", or empty
    int  version;                     // file version x10 (17 = PDF 1.7), 0 = unknown
    int  pages;
    float page_w, page_h;             // first page, in points
    bool encrypted, has_forms, tagged;
    long long bytes;                  // file size
} PdfInfo;

// Fill `out` for the open document. Safe on a closed Pdf (yields a zeroed struct).
void pdf_info(Pdf *p, PdfInfo *out);

// Render `page` into `rgba` (caller-owned, out_w*out_h*4 bytes, RGBA8888).
// rotate ∈ {0,1,2,3} = 0/90/180/270 clockwise. Includes existing annotations.
bool pdf_render(Pdf *p, int page, int out_w, int out_h, int rotate, uint8_t *rgba);
// Same, but `rgba=false` yields BGRA byte order (for Win32 GDI / printing).
bool pdf_render_ex(Pdf *p, int page, int out_w, int out_h, int rotate, uint8_t *out, bool rgba);

// Flatten the document outline into `items` (up to cap). Returns the count.
int  pdf_outline(Pdf *p, PdfOutlineItem *items, int cap);

// Hit-test a link. (start_x,start_y,size_x,size_y,rotate) describe how the page is
// laid out in the same device space as (dev_x,dev_y) — i.e. the page's on-screen
// rect. Fills `out` and returns out->valid.
bool pdf_link_at(Pdf *p, int page,
                 int start_x, int start_y, int size_x, int size_y, int rotate,
                 int dev_x, int dev_y, PdfLink *out);

// device-space rect (screen px, relative to the start_x/start_y origin passed in)
typedef struct { float x, y, w, h; } PdfDRect;

// ---- text selection ----
int  pdf_text_count(Pdf *p, int page);
// nearest character index to a device point, or -1. (sx,sy,sw,sh,rotate) = page rect.
int  pdf_text_index_at(Pdf *p, int page, int sx, int sy, int sw, int sh, int rotate, int dx, int dy);
// like _at, but snaps to the closest character (never -1 if the page has text) —
// used for dragging a selection across line gaps / margins.
int  pdf_text_index_near(Pdf *p, int page, int sx, int sy, int sw, int sh, int rotate, int dx, int dy);
// highlight rects (device space) covering char range [a,b]; returns count (<= cap).
int  pdf_text_sel_rects(Pdf *p, int page, int a, int b,
                        int sx, int sy, int sw, int sh, int rotate, PdfDRect *out, int cap);
// extract char range [a,b] as UTF-8. Returns bytes written.
int  pdf_text_extract(Pdf *p, int page, int a, int b, char *out, int cap);

// ---- full-text search ----
void pdf_search_set(Pdf *p, const char *query, bool match_case, bool whole_word);
bool pdf_search_step(Pdf *p, int budget_pages);   // scan some pages; true when complete
int  pdf_search_count(Pdf *p);
bool pdf_search_get(Pdf *p, int i, int *page, int *start, int *count);
int  pdf_search_progress(Pdf *p);                 // pages scanned so far
void pdf_search_clear(Pdf *p);
// device-space highlight rects for match `i`; returns count (<= cap).
int  pdf_search_match_rects(Pdf *p, int i, int sx, int sy, int sw, int sh, int rotate, PdfDRect *out, int cap);

// ---- annotations (Phase C) ----
enum { MARKUP_HIGHLIGHT = 0, MARKUP_UNDERLINE = 1, MARKUP_STRIKEOUT = 2 };

// Text-markup annotation over char range [a,b] on `page`. rgb = 0xRRGGBB.
bool pdf_annot_markup(Pdf *p, int page, int a, int b, int markup, unsigned rgb);
// Freehand ink from device-space points (xy pairs). (sx..rotate) = page rect.
bool pdf_annot_ink(Pdf *p, int page, const float *dev_xy, int npts,
                   int sx, int sy, int sw, int sh, int rotate, unsigned rgb, float width);
// Sticky note at a device point carrying `text` (UTF-8).
bool pdf_annot_note(Pdf *p, int page, int sx, int sy, int sw, int sh, int rotate,
                    int dx, int dy, const char *text);
int  pdf_annot_count(Pdf *p, int page);
// Hit-test an annotation at a device point; returns its index on the page or -1.
int  pdf_annot_at(Pdf *p, int page, int sx, int sy, int sw, int sh, int rotate, int dx, int dy);
bool pdf_annot_delete(Pdf *p, int page, int index);

bool pdf_save(Pdf *p, const char *out_path);   // write full document (with edits)
bool pdf_is_dirty(Pdf *p);                      // unsaved annotation changes?

// Undo the most recent annotation creation (LIFO). Returns the affected page
// index (so the caller can re-rasterise it), or -1 if there's nothing to undo.
bool pdf_can_undo(Pdf *p);
int  pdf_undo(Pdf *p);

// ---- AcroForm filling (Phase D) ----
enum { PDF_FIELD_NONE = 0, PDF_FIELD_TEXT = 1, PDF_FIELD_BUTTON = 2 };
void pdf_form_init(Pdf *p);     // set up the form-fill environment (called on open)
bool pdf_has_forms(Pdf *p);
// Classify the form field under a device point: PDF_FIELD_*; fills value_out (UTF-8)
// with the field's current text (for PDF_FIELD_TEXT).
int  pdf_form_field_at(Pdf *p, int page, int sx, int sy, int sw, int sh, int rotate,
                       int dx, int dy, char *value_out, int valcap);
// Send a click (down+up) — toggles checkboxes/radios/buttons, focuses text fields.
void pdf_form_click(Pdf *p, int page, int sx, int sy, int sw, int sh, int rotate, int dx, int dy);
// Replace the currently-focused text field's contents.
bool pdf_form_set_text(Pdf *p, const char *utf8);

#endif
