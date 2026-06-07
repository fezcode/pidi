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

// Render `page` into `rgba` (caller-owned, out_w*out_h*4 bytes, RGBA8888).
// rotate ∈ {0,1,2,3} = 0/90/180/270 clockwise. Includes existing annotations.
bool pdf_render(Pdf *p, int page, int out_w, int out_h, int rotate, uint8_t *rgba);

// Flatten the document outline into `items` (up to cap). Returns the count.
int  pdf_outline(Pdf *p, PdfOutlineItem *items, int cap);

// Hit-test a link. (start_x,start_y,size_x,size_y,rotate) describe how the page is
// laid out in the same device space as (dev_x,dev_y) — i.e. the page's on-screen
// rect. Fills `out` and returns out->valid.
bool pdf_link_at(Pdf *p, int page,
                 int start_x, int start_y, int size_x, int size_y, int rotate,
                 int dev_x, int dev_y, PdfLink *out);

#endif
