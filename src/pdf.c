#include "pdf.h"

#include "fpdfview.h"
#include "fpdf_catalog.h"
#include "fpdf_doc.h"
#include "fpdf_edit.h"
#include "fpdf_text.h"
#include "fpdf_annot.h"
#include "fpdf_save.h"
#include "fpdf_formfill.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#endif

// ---- global PDFium lock (the library + every document call is serialized) ----
#ifdef _WIN32
static CRITICAL_SECTION g_lock;
static int g_lock_ready;
static void lock_init(void) { if (!g_lock_ready) { InitializeCriticalSection(&g_lock); g_lock_ready = 1; } }
#define LOCK()   EnterCriticalSection(&g_lock)
#define UNLOCK() LeaveCriticalSection(&g_lock)
#else
#define lock_init()
#define LOCK()
#define UNLOCK()
#endif

struct Pdf {
    FPDF_DOCUMENT doc;
    void        *data;        // file bytes (kept alive for the doc's lifetime)
    size_t       data_size;
    char         data_path[1024];   // which file `data` holds
    char         path[1024];
    char         title[512];
    char         error[256];
    int          page_count;
    float       *pw, *ph;     // per-page size cache (points)

    // cached loaded page + text page (for selection / search rect queries)
    int           tp_page;    // -1 = none
    FPDF_PAGE     tp_pageobj;
    FPDF_TEXTPAGE tp;

    // search state
    unsigned short *q;        // UTF-16LE query (NUL-terminated)
    int   s_flags, s_cursor;  // flags = FPDF_MATCHCASE|WHOLEWORD; cursor = next page
    struct { int page, start, count; } *matches;
    int   match_n, match_cap;

    bool  dirty;              // unsaved annotation edits

    // undo stack: page index of each created annotation (LIFO)
    int  *undo_pages;
    int   undo_n, undo_cap;

    // AcroForm fill environment
    FPDF_FORMHANDLE form;
    int             form_type;          // FORMTYPE_* (0 = none)
    FPDF_PAGE       form_pageobj;
    int             form_pageidx;
    struct FFIBox  *ffi;                 // FPDF_FORMFILLINFO + back-pointer (alloc'd)
};

// ---- helpers ----
static char *read_file(const char *path_utf8, size_t *out_size) {
#ifdef _WIN32
    int wn = MultiByteToWideChar(CP_UTF8, 0, path_utf8, -1, NULL, 0);
    if (wn <= 0) return NULL;
    wchar_t *wp = (wchar_t *)malloc((size_t)wn * sizeof(wchar_t));
    if (!wp) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, path_utf8, -1, wp, wn);
    FILE *f = _wfopen(wp, L"rb");
    free(wp);
#else
    FILE *f = fopen(path_utf8, "rb");
#endif
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0) { fclose(f); return NULL; }
    char *buf = (char *)malloc((size_t)n);
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1, (size_t)n, f);
    fclose(f);
    if (rd != (size_t)n) { free(buf); return NULL; }
    *out_size = (size_t)n;
    return buf;
}

// UTF-16LE (as PDFium returns) → UTF-8. `bytes` is the byte length incl. NUL.
static void utf16le_to_utf8(const unsigned short *src, char *out, int cap) {
#ifdef _WIN32
    int n = WideCharToMultiByte(CP_UTF8, 0, (const wchar_t *)src, -1, out, cap, NULL, NULL);
    if (n <= 0) out[0] = 0;
#else
    int i = 0;
    while (src[i] && i < cap - 1) { out[i] = (char)(src[i] & 0x7f); i++; }
    out[i] = 0;
#endif
}

// UTF-8 → UTF-16LE (malloc'd, NUL-terminated). Caller frees.
static unsigned short *utf8_to_utf16le(const char *s) {
#ifdef _WIN32
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    unsigned short *w = (unsigned short *)malloc((size_t)n * sizeof(unsigned short));
    if (!w) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, -1, (wchar_t *)w, n);
    return w;
#else
    int n = (int)strlen(s);
    unsigned short *w = (unsigned short *)malloc((size_t)(n + 1) * sizeof(unsigned short));
    if (!w) return NULL;
    for (int i = 0; i <= n; i++) w[i] = (unsigned char)s[i];
    return w;
#endif
}

static const char *base_name(const char *path) {
    const char *s = path, *b = path;
    for (; *s; s++) if (*s == '/' || *s == '\\') b = s + 1;
    return b;
}

// ---- library lifecycle ----
void pdf_global_init(void) {
    lock_init();
    FPDF_LIBRARY_CONFIG cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.version = 2;
    LOCK(); FPDF_InitLibraryWithConfig(&cfg); UNLOCK();
}
void pdf_global_shutdown(void) {
    LOCK(); FPDF_DestroyLibrary(); UNLOCK();
}

// ---- document lifecycle ----
Pdf *pdf_create(void) {
    Pdf *p = (Pdf *)calloc(1, sizeof(Pdf));
    return p;
}

static void free_sizes(Pdf *p) { free(p->pw); free(p->ph); p->pw = p->ph = NULL; }

// close the cached text page + page object. CALLER HOLDS THE LOCK.
static void close_textpage(Pdf *p) {
    if (p->tp) { FPDFText_ClosePage(p->tp); p->tp = NULL; }
    if (p->tp_pageobj) { FPDF_ClosePage(p->tp_pageobj); p->tp_pageobj = NULL; }
    p->tp_page = -1;
}

static void search_free(Pdf *p) {
    free(p->q); p->q = NULL;
    free(p->matches); p->matches = NULL;
    p->match_n = p->match_cap = 0;
    p->s_cursor = 0;
}

static void undo_push(Pdf *p, int page) {
    if (p->undo_n == p->undo_cap) {
        int nc = p->undo_cap ? p->undo_cap * 2 : 64;
        int *m = (int *)realloc(p->undo_pages, (size_t)nc * sizeof(int));
        if (!m) return;
        p->undo_pages = m; p->undo_cap = nc;
    }
    p->undo_pages[p->undo_n++] = page;
}

bool pdf_can_undo(Pdf *p) { return p && p->undo_n > 0; }

int pdf_undo(Pdf *p) {
    if (!p || !p->doc || p->undo_n == 0) return -1;
    int page = p->undo_pages[--p->undo_n];
    LOCK();
    FPDF_PAGE pg = FPDF_LoadPage(p->doc, page);
    if (pg) {
        int n = FPDFPage_GetAnnotCount(pg);
        if (n > 0) FPDFPage_RemoveAnnot(pg, n - 1);   // the most-recently appended annot
        FPDF_ClosePage(pg);
    }
    UNLOCK();
    return page;
}

// load (and cache) the text page for `page`. CALLER HOLDS THE LOCK. Returns tp or NULL.
static FPDF_TEXTPAGE ensure_textpage(Pdf *p, int page) {
    if (p->tp && p->tp_page == page) return p->tp;
    close_textpage(p);
    if (page < 0 || page >= p->page_count) return NULL;
    p->tp_pageobj = FPDF_LoadPage(p->doc, page);
    if (!p->tp_pageobj) return NULL;
    p->tp = FPDFText_LoadPage(p->tp_pageobj);
    p->tp_page = page;
    return p->tp;
}

void pdf_close(Pdf *p) {
    if (!p) return;
    LOCK();
    close_textpage(p);
    if (p->form_pageobj) { if (p->form) FORM_OnBeforeClosePage(p->form_pageobj, p->form); FPDF_ClosePage(p->form_pageobj); p->form_pageobj = NULL; }
    if (p->form) { FPDFDOC_ExitFormFillEnvironment(p->form); p->form = NULL; }
    free(p->ffi); p->ffi = NULL; p->form_type = 0; p->form_pageidx = -1;
    if (p->doc) { FPDF_CloseDocument(p->doc); p->doc = NULL; }
    UNLOCK();
    search_free(p);
    free_sizes(p);
    p->undo_n = 0;
    p->page_count = 0;
    p->title[0] = 0;
    p->path[0] = 0;
}

void pdf_destroy(Pdf *p) {
    if (!p) return;
    pdf_close(p);
    free(p->data); p->data = NULL;
    free(p->undo_pages); p->undo_pages = NULL;
    free(p);
}

static void cache_meta(Pdf *p) {
    p->page_count = FPDF_GetPageCount(p->doc);
    free_sizes(p);
    if (p->page_count > 0) {
        p->pw = (float *)malloc(sizeof(float) * (size_t)p->page_count);
        p->ph = (float *)malloc(sizeof(float) * (size_t)p->page_count);
        for (int i = 0; i < p->page_count; i++) {
            FS_SIZEF sz = { 612, 792 };
            FPDF_GetPageSizeByIndexF(p->doc, i, &sz);
            if (p->pw) p->pw[i] = sz.width;
            if (p->ph) p->ph[i] = sz.height;
        }
    }
    // title metadata, else file name
    unsigned short tbuf[512];
    unsigned long n = FPDF_GetMetaText(p->doc, "Title", tbuf, sizeof tbuf);
    if (n > 2) utf16le_to_utf8(tbuf, p->title, sizeof p->title);
    if (n <= 2 || p->title[0] == 0)
        snprintf(p->title, sizeof p->title, "%s", base_name(p->path));
}

int pdf_open(Pdf *p, const char *path, const char *password) {
    if (!p || !path) return PDF_ERROR;
    // close any current document (keep buffer if it's the same file)
    LOCK();
    if (p->doc) { FPDF_CloseDocument(p->doc); p->doc = NULL; }
    UNLOCK();
    free_sizes(p);

    snprintf(p->path, sizeof p->path, "%s", path);

    if (!p->data || strcmp(p->data_path, path) != 0) {
        free(p->data); p->data = NULL; p->data_size = 0;
        p->data = read_file(path, &p->data_size);
        if (!p->data) { snprintf(p->error, sizeof p->error, "cannot read file"); return PDF_ERROR; }
        snprintf(p->data_path, sizeof p->data_path, "%s", path);
    }

    LOCK();
    p->doc = FPDF_LoadMemDocument64(p->data, p->data_size, password ? password : "");
    unsigned long err = p->doc ? 0 : FPDF_GetLastError();
    UNLOCK();

    if (!p->doc) {
        if (err == FPDF_ERR_PASSWORD) { snprintf(p->error, sizeof p->error, "password required"); return PDF_NEED_PASSWORD; }
        snprintf(p->error, sizeof p->error, "cannot open PDF (error %lu)", err);
        free(p->data); p->data = NULL; p->data_size = 0; p->data_path[0] = 0;
        return PDF_ERROR;
    }

    LOCK(); cache_meta(p); UNLOCK();
    p->error[0] = 0;
    p->dirty = false;
    p->undo_n = 0;
    p->form_pageidx = -1;
    pdf_form_init(p);
    return PDF_OK;
}

bool pdf_is_open(const Pdf *p) { return p && p->doc != NULL; }
const char *pdf_error(const Pdf *p) { return p ? p->error : ""; }
const char *pdf_path(const Pdf *p) { return p ? p->path : ""; }
const char *pdf_title(const Pdf *p) { return p ? p->title : ""; }
int pdf_page_count(const Pdf *p) { return p ? p->page_count : 0; }

void pdf_page_size(const Pdf *p, int page, float *w, float *h) {
    float dw = 612, dh = 792;
    if (p && p->pw && p->ph && page >= 0 && page < p->page_count) { dw = p->pw[page]; dh = p->ph[page]; }
    if (w) *w = dw;
    if (h) *h = dh;
}

// CALLER HOLDS THE LOCK. Copy one metadata string into `out` (empty if absent).
static void meta_str(Pdf *p, const char *key, char *out, int cap) {
    out[0] = 0;
    unsigned short buf[512];
    unsigned long n = FPDF_GetMetaText(p->doc, key, buf, sizeof buf);
    if (n > 2) utf16le_to_utf8(buf, out, cap);
}

// PDF dates look like "D:20240115103000+01'00'". Render the part we can trust
// as "2024-01-15 10:30"; anything shorter or malformed passes through verbatim.
static void meta_date(Pdf *p, const char *key, char *out, int cap) {
    char raw[64];
    meta_str(p, key, raw, sizeof raw);
    out[0] = 0;
    const char *d = raw;
    if (d[0] == 'D' && d[1] == ':') d += 2;
    int n = 0; while (d[n] >= '0' && d[n] <= '9') n++;
    if (n < 8) { snprintf(out, cap, "%s", raw); return; }
    if (n >= 12) snprintf(out, cap, "%.4s-%.2s-%.2s %.2s:%.2s", d, d + 4, d + 6, d + 8, d + 10);
    else         snprintf(out, cap, "%.4s-%.2s-%.2s", d, d + 4, d + 6);
}

void pdf_info(Pdf *p, PdfInfo *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!p || !p->doc) return;

    out->pages = p->page_count;
    out->bytes = (long long)p->data_size;
    out->has_forms = (p->form_type != FORMTYPE_NONE);
    pdf_page_size(p, 0, &out->page_w, &out->page_h);

    LOCK();
    meta_str(p, "Title",    out->title,    sizeof out->title);
    meta_str(p, "Author",   out->author,   sizeof out->author);
    meta_str(p, "Subject",  out->subject,  sizeof out->subject);
    meta_str(p, "Keywords", out->keywords, sizeof out->keywords);
    meta_str(p, "Creator",  out->creator,  sizeof out->creator);
    meta_str(p, "Producer", out->producer, sizeof out->producer);
    meta_date(p, "CreationDate", out->created,  sizeof out->created);
    meta_date(p, "ModDate",      out->modified, sizeof out->modified);

    int ver = 0;
    if (FPDF_GetFileVersion(p->doc, &ver)) out->version = ver;
    // a security handler means the file carries encryption, password or not
    out->encrypted = (FPDF_GetSecurityHandlerRevision(p->doc) >= 0);
    out->tagged = (FPDFCatalog_IsTagged(p->doc) != 0);
    UNLOCK();

    // fall back to the file name, exactly as pdf_title does
    if (out->title[0] == 0) snprintf(out->title, sizeof out->title, "%s", base_name(p->path));
}

bool pdf_render_ex(Pdf *p, int page, int out_w, int out_h, int rotate, uint8_t *out, bool rgba) {
    if (!p || !p->doc || out_w <= 0 || out_h <= 0 || !out) return false;
    if (page < 0 || page >= p->page_count) return false;
    bool ok = false;
    LOCK();
    FPDF_PAGE pg = FPDF_LoadPage(p->doc, page);
    if (pg) {
        FPDF_BITMAP bmp = FPDFBitmap_CreateEx(out_w, out_h, FPDFBitmap_BGRA, out, out_w * 4);
        if (bmp) {
            FPDFBitmap_FillRect(bmp, 0, 0, out_w, out_h, 0xFFFFFFFF);   // white page
            // FPDF_REVERSE_BYTE_ORDER yields RGBA (raylib); without it, BGRA (GDI).
            int flags = FPDF_ANNOT | (rgba ? FPDF_REVERSE_BYTE_ORDER : 0);
            FPDF_RenderPageBitmap(bmp, pg, 0, 0, out_w, out_h, rotate & 3, flags);
            FPDFBitmap_Destroy(bmp);
            ok = true;
        }
        FPDF_ClosePage(pg);
    }
    UNLOCK();
    return ok;
}

bool pdf_render(Pdf *p, int page, int out_w, int out_h, int rotate, uint8_t *rgba) {
    return pdf_render_ex(p, page, out_w, out_h, rotate, rgba, true);
}

// ---- outline ----
typedef struct { PdfOutlineItem *items; int cap; int n; } OutlineCtx;

static void outline_walk(Pdf *p, FPDF_BOOKMARK bm, int level, OutlineCtx *ctx) {
    while (bm && ctx->n < ctx->cap && level < 12) {
        PdfOutlineItem *it = &ctx->items[ctx->n];
        it->level = level;
        it->page = -1;

        unsigned short tbuf[256];
        unsigned long tn = FPDFBookmark_GetTitle(bm, tbuf, sizeof tbuf);
        if (tn > 2) utf16le_to_utf8(tbuf, it->title, sizeof it->title);
        else it->title[0] = 0;

        FPDF_DEST dest = FPDFBookmark_GetDest(p->doc, bm);
        if (!dest) {
            FPDF_ACTION act = FPDFBookmark_GetAction(bm);
            if (act) dest = FPDFAction_GetDest(p->doc, act);
        }
        if (dest) it->page = (int)FPDFDest_GetDestPageIndex(p->doc, dest);

        if (it->title[0]) ctx->n++;

        FPDF_BOOKMARK child = FPDFBookmark_GetFirstChild(p->doc, bm);
        if (child) outline_walk(p, child, level + 1, ctx);

        bm = FPDFBookmark_GetNextSibling(p->doc, bm);
    }
}

int pdf_outline(Pdf *p, PdfOutlineItem *items, int cap) {
    if (!p || !p->doc || !items || cap <= 0) return 0;
    OutlineCtx ctx = { items, cap, 0 };
    LOCK();
    FPDF_BOOKMARK first = FPDFBookmark_GetFirstChild(p->doc, NULL);
    if (first) outline_walk(p, first, 0, &ctx);
    UNLOCK();
    return ctx.n;
}

// ---- links ----
bool pdf_link_at(Pdf *p, int page,
                 int start_x, int start_y, int size_x, int size_y, int rotate,
                 int dev_x, int dev_y, PdfLink *out) {
    if (out) { out->valid = false; out->is_uri = false; out->dest_page = -1; out->uri[0] = 0; }
    if (!p || !p->doc || !out || page < 0 || page >= p->page_count) return false;
    bool found = false;
    LOCK();
    FPDF_PAGE pg = FPDF_LoadPage(p->doc, page);
    if (pg) {
        double px = 0, py = 0;
        FPDF_DeviceToPage(pg, start_x, start_y, size_x, size_y, rotate & 3, dev_x, dev_y, &px, &py);
        FPDF_LINK link = FPDFLink_GetLinkAtPoint(pg, px, py);
        if (link) {
            FPDF_DEST dest = FPDFLink_GetDest(p->doc, link);
            FPDF_ACTION act = dest ? NULL : FPDFLink_GetAction(link);
            if (!dest && act && FPDFAction_GetType(act) == PDFACTION_GOTO)
                dest = FPDFAction_GetDest(p->doc, act);
            if (dest) {
                out->valid = true; out->is_uri = false;
                out->dest_page = (int)FPDFDest_GetDestPageIndex(p->doc, dest);
                found = true;
            } else if (act && FPDFAction_GetType(act) == PDFACTION_URI) {
                unsigned long n = FPDFAction_GetURIPath(p->doc, act, out->uri, sizeof out->uri);
                if (n > 1) { out->valid = true; out->is_uri = true; found = true; }
            }
        }
        FPDF_ClosePage(pg);
    }
    UNLOCK();
    return found;
}

// ---- text selection ----
// CALLER HOLDS THE LOCK; converts a char range to device-space rects.
static int rects_device(Pdf *p, int start, int count,
                        int sx, int sy, int sw, int sh, int rotate, PdfDRect *out, int cap) {
    int nr = FPDFText_CountRects(p->tp, start, count), m = 0;
    for (int i = 0; i < nr && m < cap; i++) {
        double l, t, r, b; FPDFText_GetRect(p->tp, i, &l, &t, &r, &b);
        int x0, y0, x1, y1;
        FPDF_PageToDevice(p->tp_pageobj, sx, sy, sw, sh, rotate & 3, l, t, &x0, &y0);
        FPDF_PageToDevice(p->tp_pageobj, sx, sy, sw, sh, rotate & 3, r, b, &x1, &y1);
        out[m].x = (float)(x0 < x1 ? x0 : x1);
        out[m].y = (float)(y0 < y1 ? y0 : y1);
        out[m].w = (float)abs(x1 - x0);
        out[m].h = (float)abs(y1 - y0);
        m++;
    }
    return m;
}

int pdf_text_count(Pdf *p, int page) {
    if (!p || !p->doc) return 0;
    LOCK();
    FPDF_TEXTPAGE tp = ensure_textpage(p, page);
    int n = tp ? FPDFText_CountChars(tp) : 0;
    UNLOCK();
    return n;
}

int pdf_text_index_at(Pdf *p, int page, int sx, int sy, int sw, int sh, int rotate, int dx, int dy) {
    if (!p || !p->doc) return -1;
    int idx = -1;
    LOCK();
    FPDF_TEXTPAGE tp = ensure_textpage(p, page);
    if (tp) {
        double px = 0, py = 0;
        FPDF_DeviceToPage(p->tp_pageobj, sx, sy, sw, sh, rotate & 3, dx, dy, &px, &py);
        float ppw = (page >= 0 && page < p->page_count && p->pw) ? p->pw[page] : 612;
        float pph = (page >= 0 && page < p->page_count && p->ph) ? p->ph[page] : 792;
        double tolx = 6.0 * (ppw / (sw > 0 ? sw : 1));
        double toly = 6.0 * (pph / (sh > 0 ? sh : 1));
        idx = FPDFText_GetCharIndexAtPos(tp, px, py, tolx, toly);
    }
    UNLOCK();
    return idx;
}

int pdf_text_sel_rects(Pdf *p, int page, int a, int b,
                       int sx, int sy, int sw, int sh, int rotate, PdfDRect *out, int cap) {
    if (!p || !p->doc || !out || cap <= 0) return 0;
    int start = a < b ? a : b, count = abs(a - b) + 1;
    if (start < 0) start = 0;
    int m = 0;
    LOCK();
    FPDF_TEXTPAGE tp = ensure_textpage(p, page);
    if (tp) {
        int total = FPDFText_CountChars(tp);
        if (start > total) start = total;
        if (start + count > total) count = total - start;
        if (count > 0) m = rects_device(p, start, count, sx, sy, sw, sh, rotate, out, cap);
    }
    UNLOCK();
    return m;
}

int pdf_text_extract(Pdf *p, int page, int a, int b, char *out, int cap) {
    if (!p || !p->doc || !out || cap <= 0) { if (out && cap) out[0] = 0; return 0; }
    int start = a < b ? a : b, count = abs(a - b) + 1;
    if (start < 0) start = 0;
    out[0] = 0;
    LOCK();
    FPDF_TEXTPAGE tp = ensure_textpage(p, page);
    if (tp) {
        int total = FPDFText_CountChars(tp);
        if (start > total) start = total;
        if (start + count > total) count = total - start;
        if (count > 0) {
            unsigned short *buf = (unsigned short *)malloc((size_t)(count + 1) * sizeof(unsigned short));
            if (buf) {
                FPDFText_GetText(tp, start, count, buf);
                utf16le_to_utf8(buf, out, cap);
                free(buf);
            }
        }
    }
    UNLOCK();
    return (int)strlen(out);
}

// ---- full-text search ----
void pdf_search_clear(Pdf *p) {
    if (!p) return;
    LOCK(); search_free(p); UNLOCK();
}

void pdf_search_set(Pdf *p, const char *query, bool match_case, bool whole_word) {
    if (!p) return;
    LOCK();
    search_free(p);
    if (query && query[0]) {
        p->q = utf8_to_utf16le(query);
        p->s_flags = (match_case ? FPDF_MATCHCASE : 0) | (whole_word ? FPDF_MATCHWHOLEWORD : 0);
        p->s_cursor = 0;
    }
    UNLOCK();
}

static void match_push(Pdf *p, int page, int start, int count) {
    if (p->match_n == p->match_cap) {
        int nc = p->match_cap ? p->match_cap * 2 : 256;
        void *m = realloc(p->matches, (size_t)nc * sizeof(*p->matches));
        if (!m) return;
        p->matches = m; p->match_cap = nc;
    }
    p->matches[p->match_n].page = page;
    p->matches[p->match_n].start = start;
    p->matches[p->match_n].count = count;
    p->match_n++;
}

bool pdf_search_step(Pdf *p, int budget_pages) {
    if (!p || !p->doc || !p->q || !p->q[0]) return true;
    LOCK();
    int done_pages = 0;
    while (p->s_cursor < p->page_count && done_pages < budget_pages) {
        FPDF_TEXTPAGE tp = ensure_textpage(p, p->s_cursor);
        if (tp) {
            FPDF_SCHHANDLE sh = FPDFText_FindStart(tp, p->q, (unsigned long)p->s_flags, 0);
            while (FPDFText_FindNext(sh)) {
                int idx = FPDFText_GetSchResultIndex(sh);
                int cnt = FPDFText_GetSchCount(sh);
                if (cnt > 0) match_push(p, p->s_cursor, idx, cnt);
            }
            FPDFText_FindClose(sh);
        }
        p->s_cursor++; done_pages++;
    }
    bool done = p->s_cursor >= p->page_count;
    UNLOCK();
    return done;
}

int pdf_search_count(Pdf *p) { return p ? p->match_n : 0; }
int pdf_search_progress(Pdf *p) { return p ? p->s_cursor : 0; }

bool pdf_search_get(Pdf *p, int i, int *page, int *start, int *count) {
    if (!p || i < 0 || i >= p->match_n) return false;
    if (page) *page = p->matches[i].page;
    if (start) *start = p->matches[i].start;
    if (count) *count = p->matches[i].count;
    return true;
}

int pdf_search_match_rects(Pdf *p, int i, int sx, int sy, int sw, int sh, int rotate, PdfDRect *out, int cap) {
    if (!p || !p->doc || i < 0 || i >= p->match_n || !out || cap <= 0) return 0;
    int page = p->matches[i].page, start = p->matches[i].start, count = p->matches[i].count;
    int m = 0;
    LOCK();
    FPDF_TEXTPAGE tp = ensure_textpage(p, page);
    if (tp) m = rects_device(p, start, count, sx, sy, sw, sh, rotate, out, cap);
    UNLOCK();
    return m;
}

int pdf_text_index_near(Pdf *p, int page, int sx, int sy, int sw, int sh, int rotate, int dx, int dy) {
    if (!p || !p->doc) return -1;
    int idx = -1;
    LOCK();
    FPDF_TEXTPAGE tp = ensure_textpage(p, page);
    if (tp) {
        double px = 0, py = 0;
        FPDF_DeviceToPage(p->tp_pageobj, sx, sy, sw, sh, rotate & 3, dx, dy, &px, &py);
        float ppw = (page >= 0 && page < p->page_count && p->pw) ? p->pw[page] : 612;
        float pph = (page >= 0 && page < p->page_count && p->ph) ? p->ph[page] : 792;
        idx = FPDFText_GetCharIndexAtPos(tp, px, py, 8.0 * (ppw / (sw > 0 ? sw : 1)), 8.0 * (pph / (sh > 0 ? sh : 1)));
        if (idx < 0) {   // snap to the closest glyph
            int n = FPDFText_CountChars(tp); double best = 1e30; int bi = -1;
            for (int i = 0; i < n; i++) {
                double l, r, b, t; FPDFText_GetCharBox(tp, i, &l, &r, &b, &t);
                double cx = (l + r) * 0.5, cy = (t + b) * 0.5, dd = (cx - px) * (cx - px) + (cy - py) * (cy - py);
                if (dd < best) { best = dd; bi = i; }
            }
            idx = bi;
        }
    }
    UNLOCK();
    return idx;
}

// ---- annotations ----
bool pdf_is_dirty(Pdf *p) { return p && p->dirty; }

bool pdf_annot_markup(Pdf *p, int page, int a, int b, int markup, unsigned rgb) {
    if (!p || !p->doc) return false;
    int start = a < b ? a : b, count = abs(a - b) + 1; if (start < 0) start = 0;
    bool ok = false;
    LOCK();
    FPDF_TEXTPAGE tp = ensure_textpage(p, page);
    if (tp) {
        int total = FPDFText_CountChars(tp);
        if (start > total) start = total;
        if (start + count > total) count = total - start;
        int sub = markup == MARKUP_UNDERLINE ? FPDF_ANNOT_UNDERLINE : markup == MARKUP_STRIKEOUT ? FPDF_ANNOT_STRIKEOUT : FPDF_ANNOT_HIGHLIGHT;
        int nr = count > 0 ? FPDFText_CountRects(tp, start, count) : 0;
        if (nr > 0) {
            FPDF_ANNOTATION an = FPDFPage_CreateAnnot(p->tp_pageobj, sub);
            if (an) {
                FPDFAnnot_SetColor(an, FPDFANNOT_COLORTYPE_Color, (rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff, 255);
                double minl = 1e30, minb = 1e30, maxr = -1e30, maxt = -1e30;
                for (int i = 0; i < nr; i++) {
                    double l, t, r, b2; FPDFText_GetRect(tp, i, &l, &t, &r, &b2);
                    FS_QUADPOINTSF q = { (float)l, (float)t, (float)r, (float)t, (float)l, (float)b2, (float)r, (float)b2 };
                    FPDFAnnot_AppendAttachmentPoints(an, &q);
                    if (l < minl) minl = l; if (r > maxr) maxr = r; if (b2 < minb) minb = b2; if (t > maxt) maxt = t;
                }
                FS_RECTF rc = { (float)minl, (float)maxt, (float)maxr, (float)minb };
                FPDFAnnot_SetRect(an, &rc);
                FPDFPage_CloseAnnot(an);
                p->dirty = true; ok = true; undo_push(p, page);
            }
        }
    }
    UNLOCK();
    return ok;
}

bool pdf_annot_ink(Pdf *p, int page, const float *dev_xy, int npts,
                   int sx, int sy, int sw, int sh, int rotate, unsigned rgb, float width) {
    if (!p || !p->doc || npts < 2 || !dev_xy) return false;
    bool ok = false;
    LOCK();
    ensure_textpage(p, page);
    if (p->tp_pageobj) {
        FPDF_ANNOTATION an = FPDFPage_CreateAnnot(p->tp_pageobj, FPDF_ANNOT_INK);
        if (an) {
            FPDFAnnot_SetColor(an, FPDFANNOT_COLORTYPE_Color, (rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff, 255);
            FPDFAnnot_SetBorder(an, 0, 0, width);
            FS_POINTF *pts = (FS_POINTF *)malloc(sizeof(FS_POINTF) * (size_t)npts);
            double minx = 1e30, miny = 1e30, maxx = -1e30, maxy = -1e30;
            for (int i = 0; i < npts; i++) {
                double px, py; FPDF_DeviceToPage(p->tp_pageobj, sx, sy, sw, sh, rotate & 3, (int)dev_xy[i * 2], (int)dev_xy[i * 2 + 1], &px, &py);
                pts[i].x = (float)px; pts[i].y = (float)py;
                if (px < minx) minx = px; if (px > maxx) maxx = px; if (py < miny) miny = py; if (py > maxy) maxy = py;
            }
            FPDFAnnot_AddInkStroke(an, pts, (size_t)npts);
            free(pts);
            FS_RECTF rc = { (float)(minx - width), (float)(maxy + width), (float)(maxx + width), (float)(miny - width) };
            FPDFAnnot_SetRect(an, &rc);
            FPDFPage_CloseAnnot(an);
            p->dirty = true; ok = true; undo_push(p, page);
        }
    }
    UNLOCK();
    return ok;
}

bool pdf_annot_note(Pdf *p, int page, int sx, int sy, int sw, int sh, int rotate, int dx, int dy, const char *text) {
    if (!p || !p->doc) return false;
    bool ok = false;
    LOCK();
    ensure_textpage(p, page);
    if (p->tp_pageobj) {
        double px, py; FPDF_DeviceToPage(p->tp_pageobj, sx, sy, sw, sh, rotate & 3, dx, dy, &px, &py);
        FPDF_ANNOTATION an = FPDFPage_CreateAnnot(p->tp_pageobj, FPDF_ANNOT_TEXT);
        if (an) {
            FS_RECTF rc = { (float)px, (float)(py + 20), (float)(px + 20), (float)py };
            FPDFAnnot_SetRect(an, &rc);
            FPDFAnnot_SetColor(an, FPDFANNOT_COLORTYPE_Color, 230, 180, 60, 255);
            unsigned short *w = utf8_to_utf16le(text ? text : "");
            if (w) { FPDFAnnot_SetStringValue(an, "Contents", w); free(w); }
            FPDFPage_CloseAnnot(an);
            p->dirty = true; ok = true; undo_push(p, page);
        }
    }
    UNLOCK();
    return ok;
}

int pdf_annot_count(Pdf *p, int page) {
    if (!p || !p->doc) return 0;
    LOCK();
    FPDF_PAGE pg = FPDF_LoadPage(p->doc, page);
    int n = pg ? FPDFPage_GetAnnotCount(pg) : 0;
    if (pg) FPDF_ClosePage(pg);
    UNLOCK();
    return n;
}

int pdf_annot_at(Pdf *p, int page, int sx, int sy, int sw, int sh, int rotate, int dx, int dy) {
    if (!p || !p->doc) return -1;
    int found = -1;
    LOCK();
    FPDF_PAGE pg = FPDF_LoadPage(p->doc, page);
    if (pg) {
        double px, py; FPDF_DeviceToPage(pg, sx, sy, sw, sh, rotate & 3, dx, dy, &px, &py);
        int n = FPDFPage_GetAnnotCount(pg);
        for (int i = n - 1; i >= 0 && found < 0; i--) {
            FPDF_ANNOTATION an = FPDFPage_GetAnnot(pg, i);
            if (an) {
                FS_RECTF rc;
                if (FPDFAnnot_GetRect(an, &rc)) {
                    double l = rc.left < rc.right ? rc.left : rc.right, r = rc.left < rc.right ? rc.right : rc.left;
                    double b = rc.bottom < rc.top ? rc.bottom : rc.top, t = rc.bottom < rc.top ? rc.top : rc.bottom;
                    if (px >= l && px <= r && py >= b && py <= t) found = i;
                }
                FPDFPage_CloseAnnot(an);
            }
        }
        FPDF_ClosePage(pg);
    }
    UNLOCK();
    return found;
}

bool pdf_annot_delete(Pdf *p, int page, int index) {
    if (!p || !p->doc || index < 0) return false;
    bool ok = false;
    LOCK();
    FPDF_PAGE pg = FPDF_LoadPage(p->doc, page);
    if (pg) { ok = FPDFPage_RemoveAnnot(pg, index); if (ok) { p->dirty = true; p->undo_n = 0; } FPDF_ClosePage(pg); }
    UNLOCK();
    return ok;
}

// FPDF_FILEWRITE adapter that streams to a FILE*.
typedef struct { FPDF_FILEWRITE base; FILE *f; } FileWriter;
static int fw_write_block(FPDF_FILEWRITE *pThis, const void *data, unsigned long size) {
    FileWriter *w = (FileWriter *)pThis;
    return fwrite(data, 1, size, w->f) == size;
}

bool pdf_save(Pdf *p, const char *out_path) {
    if (!p || !p->doc || !out_path) return false;
#ifdef _WIN32
    int wn = MultiByteToWideChar(CP_UTF8, 0, out_path, -1, NULL, 0);
    if (wn <= 0) return false;
    wchar_t *wp = (wchar_t *)malloc((size_t)wn * sizeof(wchar_t));
    if (!wp) return false;
    MultiByteToWideChar(CP_UTF8, 0, out_path, -1, wp, wn);
    FILE *f = _wfopen(wp, L"wb");
    free(wp);
#else
    FILE *f = fopen(out_path, "wb");
#endif
    if (!f) return false;
    FileWriter w; memset(&w, 0, sizeof w);
    w.base.version = 1; w.base.WriteBlock = fw_write_block; w.f = f;
    LOCK();
    FPDF_BOOL ok = FPDF_SaveAsCopy(p->doc, &w.base, FPDF_NO_INCREMENTAL);
    UNLOCK();
    fclose(f);
    if (ok) p->dirty = false;
    return ok != 0;
}

// ---- AcroForm fill environment ----
struct FFIBox { FPDF_FORMFILLINFO base; Pdf *pdf; };

static void ffi_invalidate(FPDF_FORMFILLINFO *t, FPDF_PAGE pg, double l, double tp, double r, double b) { (void)t;(void)pg;(void)l;(void)tp;(void)r;(void)b; }
static void ffi_outsel(FPDF_FORMFILLINFO *t, FPDF_PAGE pg, double l, double tp, double r, double b) { (void)t;(void)pg;(void)l;(void)tp;(void)r;(void)b; }
static void ffi_setcursor(FPDF_FORMFILLINFO *t, int c) { (void)t;(void)c; }
static int  ffi_settimer(FPDF_FORMFILLINFO *t, int e, TimerCallback cb) { (void)t;(void)e;(void)cb; return 0; }
static void ffi_killtimer(FPDF_FORMFILLINFO *t, int id) { (void)t;(void)id; }
static FPDF_SYSTEMTIME ffi_time(FPDF_FORMFILLINFO *t) { (void)t; FPDF_SYSTEMTIME s; memset(&s, 0, sizeof s); return s; }
static void ffi_onchange(FPDF_FORMFILLINFO *t) { (void)t; }
static FPDF_PAGE ffi_getpage(FPDF_FORMFILLINFO *t, FPDF_DOCUMENT d, int i) {
    struct FFIBox *b = (struct FFIBox *)t;
    if (b->pdf && b->pdf->form_pageobj && b->pdf->form_pageidx == i) return b->pdf->form_pageobj;
    (void)d; return NULL;
}
static FPDF_PAGE ffi_getcurpage(FPDF_FORMFILLINFO *t, FPDF_DOCUMENT d) { struct FFIBox *b = (struct FFIBox *)t; (void)d; return b->pdf ? b->pdf->form_pageobj : NULL; }
static int  ffi_getrotation(FPDF_FORMFILLINFO *t, FPDF_PAGE pg) { (void)t;(void)pg; return 0; }
static void ffi_execaction(FPDF_FORMFILLINFO *t, FPDF_BYTESTRING a) { (void)t;(void)a; }
static void ffi_settextfocus(FPDF_FORMFILLINFO *t, FPDF_WIDESTRING v, FPDF_DWORD vl, FPDF_BOOL f) { (void)t;(void)v;(void)vl;(void)f; }
static void ffi_dourl(FPDF_FORMFILLINFO *t, FPDF_BYTESTRING u) { (void)t;(void)u; }
static void ffi_dogoto(FPDF_FORMFILLINFO *t, int i, int z, float *a, int n) { (void)t;(void)i;(void)z;(void)a;(void)n; }

void pdf_form_init(Pdf *p) {
    if (!p || !p->doc || p->form) return;
    LOCK();
    int ft = FPDF_GetFormType(p->doc);
    if (ft != FORMTYPE_NONE) {
        struct FFIBox *b = (struct FFIBox *)calloc(1, sizeof(struct FFIBox));
        if (b) {
            b->pdf = p;
            b->base.version = 2;
            b->base.FFI_Invalidate = ffi_invalidate;
            b->base.FFI_OutputSelectedRect = ffi_outsel;
            b->base.FFI_SetCursor = ffi_setcursor;
            b->base.FFI_SetTimer = ffi_settimer;
            b->base.FFI_KillTimer = ffi_killtimer;
            b->base.FFI_GetLocalTime = ffi_time;
            b->base.FFI_OnChange = ffi_onchange;
            b->base.FFI_GetPage = ffi_getpage;
            b->base.FFI_GetCurrentPage = ffi_getcurpage;
            b->base.FFI_GetRotation = ffi_getrotation;
            b->base.FFI_ExecuteNamedAction = ffi_execaction;
            b->base.FFI_SetTextFieldFocus = ffi_settextfocus;
            b->base.FFI_DoURIAction = ffi_dourl;
            b->base.FFI_DoGoToAction = ffi_dogoto;
            p->form = FPDFDOC_InitFormFillEnvironment(p->doc, &b->base);
            if (p->form) {
                p->ffi = b; p->form_type = ft;
                FPDF_SetFormFieldHighlightColor(p->form, 0, 0x3366CC);
                FPDF_SetFormFieldHighlightAlpha(p->form, 45);
                FORM_DoDocumentJSAction(p->form);
                FORM_DoDocumentOpenAction(p->form);
            } else free(b);
        }
    }
    UNLOCK();
}

bool pdf_has_forms(Pdf *p) { return p && p->form_type != FORMTYPE_NONE; }

// CALLER HOLDS THE LOCK. Loads the interaction page with FORM_OnAfterLoadPage.
static void ensure_form_page(Pdf *p, int page) {
    if (!p->form) return;
    if (p->form_pageobj && p->form_pageidx == page) return;
    if (p->form_pageobj) { FORM_OnBeforeClosePage(p->form_pageobj, p->form); FPDF_ClosePage(p->form_pageobj); p->form_pageobj = NULL; }
    p->form_pageobj = FPDF_LoadPage(p->doc, page);
    if (p->form_pageobj) { FORM_OnAfterLoadPage(p->form_pageobj, p->form); p->form_pageidx = page; }
}

int pdf_form_field_at(Pdf *p, int page, int sx, int sy, int sw, int sh, int rotate, int dx, int dy, char *value_out, int valcap) {
    if (value_out && valcap) value_out[0] = 0;
    if (!p || !p->form) return PDF_FIELD_NONE;
    int kind = PDF_FIELD_NONE;
    LOCK();
    ensure_form_page(p, page);
    if (p->form_pageobj) {
        double px, py; FPDF_DeviceToPage(p->form_pageobj, sx, sy, sw, sh, rotate & 3, dx, dy, &px, &py);
        FS_POINTF pt = { (float)px, (float)py };
        FPDF_ANNOTATION an = FPDFAnnot_GetFormFieldAtPoint(p->form, p->form_pageobj, &pt);
        if (an) {
            int ft = FPDFAnnot_GetFormFieldType(p->form, an);
            if (ft == FPDF_FORMFIELD_TEXTFIELD || ft == FPDF_FORMFIELD_COMBOBOX) {
                kind = PDF_FIELD_TEXT;
                if (value_out && valcap) {
                    unsigned short buf[1024];
                    unsigned long n = FPDFAnnot_GetFormFieldValue(p->form, an, buf, sizeof buf);
                    if (n > 2) utf16le_to_utf8(buf, value_out, valcap);
                }
            } else if (ft == FPDF_FORMFIELD_CHECKBOX || ft == FPDF_FORMFIELD_RADIOBUTTON ||
                       ft == FPDF_FORMFIELD_PUSHBUTTON || ft == FPDF_FORMFIELD_LISTBOX) {
                kind = PDF_FIELD_BUTTON;
            }
            FPDFPage_CloseAnnot(an);
        }
    }
    UNLOCK();
    return kind;
}

void pdf_form_click(Pdf *p, int page, int sx, int sy, int sw, int sh, int rotate, int dx, int dy) {
    if (!p || !p->form) return;
    LOCK();
    ensure_form_page(p, page);
    if (p->form_pageobj) {
        double px, py; FPDF_DeviceToPage(p->form_pageobj, sx, sy, sw, sh, rotate & 3, dx, dy, &px, &py);
        FORM_OnLButtonDown(p->form, p->form_pageobj, 0, px, py);
        FORM_OnLButtonUp(p->form, p->form_pageobj, 0, px, py);
        p->dirty = true;
    }
    UNLOCK();
}

bool pdf_form_set_text(Pdf *p, const char *utf8) {
    if (!p || !p->form || !p->form_pageobj) return false;
    unsigned short *w = utf8_to_utf16le(utf8 ? utf8 : "");
    if (!w) return false;
    LOCK();
    FORM_SelectAllText(p->form, p->form_pageobj);
    FORM_ReplaceSelection(p->form, p->form_pageobj, w);
    FORM_ForceToKillFocus(p->form);
    p->dirty = true;
    UNLOCK();
    free(w);
    return true;
}
