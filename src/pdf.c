#include "pdf.h"

#include "fpdfview.h"
#include "fpdf_doc.h"
#include "fpdf_edit.h"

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

void pdf_close(Pdf *p) {
    if (!p) return;
    LOCK();
    if (p->doc) { FPDF_CloseDocument(p->doc); p->doc = NULL; }
    UNLOCK();
    free_sizes(p);
    p->page_count = 0;
    p->title[0] = 0;
    p->path[0] = 0;
}

void pdf_destroy(Pdf *p) {
    if (!p) return;
    pdf_close(p);
    free(p->data); p->data = NULL;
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

bool pdf_render(Pdf *p, int page, int out_w, int out_h, int rotate, uint8_t *rgba) {
    if (!p || !p->doc || out_w <= 0 || out_h <= 0 || !rgba) return false;
    if (page < 0 || page >= p->page_count) return false;
    bool ok = false;
    LOCK();
    FPDF_PAGE pg = FPDF_LoadPage(p->doc, page);
    if (pg) {
        FPDF_BITMAP bmp = FPDFBitmap_CreateEx(out_w, out_h, FPDFBitmap_BGRA, rgba, out_w * 4);
        if (bmp) {
            FPDFBitmap_FillRect(bmp, 0, 0, out_w, out_h, 0xFFFFFFFF);   // white page
            // FPDF_REVERSE_BYTE_ORDER makes the buffer come out RGBA (raylib-ready).
            int flags = FPDF_ANNOT | FPDF_REVERSE_BYTE_ORDER;
            FPDF_RenderPageBitmap(bmp, pg, 0, 0, out_w, out_h, rotate & 3, flags);
            FPDFBitmap_Destroy(bmp);
            ok = true;
        }
        FPDF_ClosePage(pg);
    }
    UNLOCK();
    return ok;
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
