// pidi — a resizable, native PDF reader in the visual style of tivi/Timp.
// raylib for the window/UI/GPU; PDFium (pdf.c) for parse/render/text/search/forms.
// Borderless + resizable, cool graphite + blue, page canvas with async rasterised
// pages, outline/thumbnail/search panels, multi-mode layout, and Adobe-like keys.
#include "raylib.h"
#include "icon.h"

#include "pdf.h"
#include "view.h"
#include "raster.h"
#include "osdoc.h"
#include "config.h"
#include "singleinst.h"
#include "print.h"
#include "menubar.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#define GX_IMPLEMENTATION
#include "gx.h"

#define PIDI_VERSION "0.4.0"
#define OVERSAMPLE 2.0f
#define RENDER_CAP 3200

// ---------- palette (cool graphite + soft blue; lifted well off black) ----------
static const Color BG0    = {  40,  44,  52, 255 };
static const Color BG1    = {  29,  32,  39, 255 };
static const Color PANELC = {  36,  40,  48, 248 };
static const Color TXT    = { 236, 239, 244, 255 };
static const Color MUT    = { 150, 159, 173, 255 };
static const Color TRK    = {  66,  72,  84, 255 };
static const Color ACCENT = { 122, 178, 255, 255 };
static const Color PAGEBG = { 250, 248, 244, 255 };
static const Color WARN   = { 240, 112,  96, 255 };

enum { fBig = GX_SEMIBOLD, fUI = GX_REGULAR, fSmall = GX_REGULAR };
static bool g_shot = false;   // PIDI_SHOT: render offscreen into a PNG, touch nothing on disk

// ---------- helpers ----------
static Color alpha(Color c, unsigned char a) { c.a = a; return c; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

// Rounded rect by raylib-style roundness (0..1 of the shorter side), and its 1px outline.
static void rr(Rectangle r, float roundness, Color c) {
    gx_rrect(r, roundness * fminf(r.width, r.height) * 0.5f, c);
}
static void rr_line(Rectangle r, float roundness, Color c) {
    gx_rrect_line(r, roundness * fminf(r.width, r.height) * 0.5f, 1.0f, c);
}
// Text centred in a box, both ways (Segoe's caps sit a touch above the em centre).
static void text_center(int f, const char *t, Rectangle box, float size, float sp, Color c) {
    Vector2 m = gx_measure(f, t, size, sp);
    gx_text(f, t, (Vector2){ box.x + (box.width - m.x) / 2, box.y + (box.height - size) / 2 - size * 0.06f }, size, sp, c);
}
static void ic_cross(float cx, float cy, float k, float th, Color c) {
    gx_line_round((Vector2){ cx - k, cy - k }, (Vector2){ cx + k, cy + k }, th, c);
    gx_line_round((Vector2){ cx + k, cy - k }, (Vector2){ cx - k, cy + k }, th, c);
}
// Switch: the knob is inset evenly, so it stays concentric with the track's ends.
static void draw_toggle(float x, float y, bool on) {
    gx_rrect((Rectangle){ x, y, 44, 24 }, 12, on ? ACCENT : TRK);
    gx_circle(on ? x + 44 - 12 : x + 12, y + 12, 9, on ? BG1 : alpha(TXT, 215));
}
// A floating card: soft shadow, fill, hairline border — one radius for all three.
static void card(Rectangle r, float radius, Color border) {
    gx_shadow(r, radius, 28, 0, 8, alpha(BLACK, 120));
    gx_rrect_box(r, radius, alpha(PANELC, 255), 1.0f, border);
}
// UI scale: logical units -> device pixels (the monitor's DPI scale on Windows;
// PIDI_UI_SCALE overrides).
static float ui_scale(void) {
    static float forced = -1;
    if (forced < 0) { const char *e = getenv("PIDI_UI_SCALE"); forced = e ? (float)atof(e) : 0; }
    if (forced >= 0.5f) return forced > 4 ? 4 : forced;
#ifdef _WIN32
    float d = GetWindowScaleDPI().x;
    return d < 1 ? 1 : d > 4 ? 4 : d;
#else
    return 1.0f;
#endif
}

static void draw_fit(int f, const char *txt, Vector2 pos, float size, float sp, Color c, float maxw) {
    char buf[1024]; snprintf(buf, sizeof buf, "%s", txt);
    if (gx_measure(f, buf, size, sp).x <= maxw) { gx_text(f, buf, pos, size, sp, c); return; }
    for (int n = (int)strlen(buf); n > 1; n--) {
        while (n > 1 && ((unsigned char)buf[n - 1] & 0xC0) == 0x80) n--;   // never cut a UTF-8 sequence in half
        buf[n - 1] = 0; char tmp[1032]; snprintf(tmp, sizeof tmp, "%s…", buf);
        if (gx_measure(f, tmp, size, sp).x <= maxw) { gx_text(f, tmp, pos, size, sp, c); return; }
    }
}

static float IT = 2.0f;   // icon stroke thickness

// ---------- vector icons ----------
static void ic_chev_left(float cx, float cy, float r, Color c) {
    gx_line_round((Vector2){ cx + r * 0.4f, cy - r }, (Vector2){ cx - r * 0.4f, cy }, IT, c);
    gx_line_round((Vector2){ cx - r * 0.4f, cy }, (Vector2){ cx + r * 0.4f, cy + r }, IT, c);
}
static void ic_chev_right(float cx, float cy, float r, Color c) {
    gx_line_round((Vector2){ cx - r * 0.4f, cy - r }, (Vector2){ cx + r * 0.4f, cy }, IT, c);
    gx_line_round((Vector2){ cx + r * 0.4f, cy }, (Vector2){ cx - r * 0.4f, cy + r }, IT, c);
}
static void ic_magnifier(float cx, float cy, float r, Color c) {
    gx_arc(cx - r * 0.2f, cy - r * 0.2f, r * 0.55f, r * 0.55f + IT, 0, 360, c);
    gx_line_round((Vector2){ cx + r * 0.25f, cy + r * 0.25f }, (Vector2){ cx + r * 0.8f, cy + r * 0.8f }, IT + 0.4f, c);
}
static void ic_zoom_in(float cx, float cy, float r, Color c) {
    ic_magnifier(cx, cy, r, c);
    gx_line_round((Vector2){ cx - r * 0.45f, cy - r * 0.2f }, (Vector2){ cx + r * 0.05f, cy - r * 0.2f }, IT, c);
    gx_line_round((Vector2){ cx - r * 0.2f, cy - r * 0.45f }, (Vector2){ cx - r * 0.2f, cy + r * 0.05f }, IT, c);
}
static void ic_zoom_out(float cx, float cy, float r, Color c) {
    ic_magnifier(cx, cy, r, c);
    gx_line_round((Vector2){ cx - r * 0.45f, cy - r * 0.2f }, (Vector2){ cx + r * 0.05f, cy - r * 0.2f }, IT, c);
}
static void ic_fit_width(float cx, float cy, float r, Color c) {
    gx_rrect_line((Rectangle){ cx - r, cy - r * 0.7f, 2 * r, r * 1.4f }, 0, IT, alpha(c, 150));
    gx_line_round((Vector2){ cx - r * 0.55f, cy }, (Vector2){ cx + r * 0.55f, cy }, IT, c);
    gx_tri((Vector2){ cx - r * 0.85f, cy }, (Vector2){ cx - r * 0.5f, cy - r * 0.3f }, (Vector2){ cx - r * 0.5f, cy + r * 0.3f }, r * 0.08f, c);
    gx_tri((Vector2){ cx + r * 0.85f, cy }, (Vector2){ cx + r * 0.5f, cy + r * 0.3f }, (Vector2){ cx + r * 0.5f, cy - r * 0.3f }, r * 0.08f, c);
}
static void ic_fit_page(float cx, float cy, float r, Color c) {
    gx_rrect_line((Rectangle){ cx - r * 0.72f, cy - r, r * 1.44f, 2 * r }, 0, IT, alpha(c, 150));
    float k = r * 0.4f;
    gx_line_round((Vector2){ cx - r * 0.4f, cy - r * 0.62f }, (Vector2){ cx - r * 0.4f + k, cy - r * 0.62f }, IT, c);
    gx_line_round((Vector2){ cx + r * 0.4f, cy + r * 0.62f }, (Vector2){ cx + r * 0.4f - k, cy + r * 0.62f }, IT, c);
}
static void ic_rotate(float cx, float cy, float r, Color c) {
    gx_arc(cx, cy, r * 0.7f, r * 0.7f + IT, -40, 210, c);
    float a = -40 * DEG2RAD;
    Vector2 tip = { cx + cosf(a) * r * 0.7f, cy + sinf(a) * r * 0.7f };
    gx_tri((Vector2){ tip.x + r * 0.28f, tip.y }, (Vector2){ tip.x - r * 0.18f, tip.y - r * 0.28f }, (Vector2){ tip.x - r * 0.05f, tip.y + r * 0.3f }, r * 0.08f, c);
}
static void ic_list(float cx, float cy, float r, Color c) {
    for (int i = 0; i < 3; i++) {
        float yy = cy - r * 0.7f + i * r * 0.7f;
        gx_circle(cx - r * 0.86f, yy, r * 0.13f, c);
        gx_line_round((Vector2){ cx - r * 0.5f, yy }, (Vector2){ cx + r, yy }, IT, c);
    }
}
static void ic_grid(float cx, float cy, float r, Color c) {
    float s = r * 0.7f;
    for (int a = 0; a < 2; a++) for (int b = 0; b < 2; b++)
        gx_rrect_line((Rectangle){ cx - r + a * (s + r * 0.3f), cy - r + b * (s + r * 0.3f), s, s }, 0, IT, c);
}
static void ic_gear(float cx, float cy, float r, Color c) {
    for (int k = 0; k < 8; k++) {
        float a = k * (PI / 4.0f);
        gx_line((Vector2){ cx + cosf(a) * r * 0.5f, cy + sinf(a) * r * 0.5f }, (Vector2){ cx + cosf(a) * r * 1.02f, cy + sinf(a) * r * 1.02f }, r * 0.4f, c);
    }
    gx_arc(cx, cy, r * 0.32f, r * 0.72f, 0, 360, c);
}
static void ic_full(float cx, float cy, float r, Color c) {
    float k = r * 0.6f;
    gx_line_round((Vector2){ cx - r, cy - r }, (Vector2){ cx - r + k, cy - r }, IT, c);
    gx_line_round((Vector2){ cx - r, cy - r }, (Vector2){ cx - r, cy - r + k }, IT, c);
    gx_line_round((Vector2){ cx + r, cy - r }, (Vector2){ cx + r - k, cy - r }, IT, c);
    gx_line_round((Vector2){ cx + r, cy - r }, (Vector2){ cx + r, cy - r + k }, IT, c);
    gx_line_round((Vector2){ cx - r, cy + r }, (Vector2){ cx - r + k, cy + r }, IT, c);
    gx_line_round((Vector2){ cx - r, cy + r }, (Vector2){ cx - r, cy + r - k }, IT, c);
    gx_line_round((Vector2){ cx + r, cy + r }, (Vector2){ cx + r - k, cy + r }, IT, c);
    gx_line_round((Vector2){ cx + r, cy + r }, (Vector2){ cx + r, cy + r - k }, IT, c);
}
static void ic_ibeam(float cx, float cy, float r, Color c) {   // select tool (text caret)
    gx_line_round((Vector2){ cx, cy - r }, (Vector2){ cx, cy + r }, IT, c);
    gx_line_round((Vector2){ cx - r * 0.4f, cy - r }, (Vector2){ cx + r * 0.4f, cy - r }, IT, c);
    gx_line_round((Vector2){ cx - r * 0.4f, cy + r }, (Vector2){ cx + r * 0.4f, cy + r }, IT, c);
}
static void ic_hand(float cx, float cy, float r, Color c) {    // hand / pan tool
    rr((Rectangle){ cx - r * 0.6f, cy - r * 0.1f, r * 1.2f, r * 1.0f }, 0.5f, c);
    for (int i = 0; i < 4; i++) rr((Rectangle){ cx - r * 0.6f + i * r * 0.38f, cy - r * 0.7f, r * 0.26f, r * 0.7f }, 0.7f, c);
    rr((Rectangle){ cx - r * 0.95f, cy - r * 0.1f, r * 0.3f, r * 0.7f }, 0.7f, c); // thumb
}
static void ic_marker(float cx, float cy, float r, Color c) {  // highlighter
    rr((Rectangle){ cx - r * 0.2f, cy - r, r * 0.8f, r * 1.3f }, 0.3f, c);
    gx_tri((Vector2){ cx - r * 0.2f, cy + r * 0.3f }, (Vector2){ cx - r, cy + r }, (Vector2){ cx + r * 0.1f, cy + r * 0.55f }, r * 0.08f, c);
    gx_line_round((Vector2){ cx - r, cy + r }, (Vector2){ cx + r * 0.1f, cy + r }, IT + 1.0f, alpha(c, 150));
}
static void ic_pen(float cx, float cy, float r, Color c) {     // ink / pen
    gx_line_round((Vector2){ cx - r * 0.8f, cy + r * 0.8f }, (Vector2){ cx + r * 0.6f, cy - r * 0.6f }, IT + 1.2f, c);
    gx_tri((Vector2){ cx - r, cy + r }, (Vector2){ cx - r * 0.8f, cy + r * 0.3f }, (Vector2){ cx - r * 0.3f, cy + r }, r * 0.08f, c);
}
static void ic_note(float cx, float cy, float r, Color c) {    // sticky note
    rr_line((Rectangle){ cx - r, cy - r * 0.8f, r * 2, r * 1.6f }, 0.18f, c);
    gx_line_round((Vector2){ cx - r * 0.5f, cy - r * 0.2f }, (Vector2){ cx + r * 0.5f, cy - r * 0.2f }, IT, c);
    gx_line_round((Vector2){ cx - r * 0.5f, cy + r * 0.25f }, (Vector2){ cx + r * 0.2f, cy + r * 0.25f }, IT, c);
}
static void ic_print(float cx, float cy, float r, Color c) {   // printer
    rr_line((Rectangle){ cx - r, cy - r * 0.35f, r * 2, r * 1.05f }, 0.25f, c);
    gx_rrect_line((Rectangle){ cx - r * 0.6f, cy - r, r * 1.2f, r * 0.7f }, 0, IT, c);
    gx_rrect_line((Rectangle){ cx - r * 0.6f, cy + r * 0.45f, r * 1.2f, r * 0.6f }, 0, IT, c);
    gx_circle(cx + r * 0.6f, cy + r * 0.02f, 1.6f, c);
}

// ---------- open documents (tabs) ----------
#define MAX_TABS PIDI_MAX_TABS

// One open document. The window chrome, the tools and the panels are shared by
// every tab; this is the state that has to follow the active one.
typedef struct {
    Pdf   *pdf;
    View   view;
    bool   open;
    char   path[PIDI_PATH_CAP];
    float *pw, *ph;             // page-size arrays the view borrows (we own them)
    // text selection
    bool   has_sel; int sel_page, sel_a, sel_b;
    // search
    char   query[256]; bool scase, sword, searching; int scur;
    // panel scroll offsets
    float  outline_scroll, thumb_scroll, results_scroll;
    // reading position to restore on the first laid-out frame (see doc_apply_restore)
    bool   want_restore; int rs_page, rs_fit, rs_mode; float rs_zoom, rs_scroll;
} Doc;

static Doc g_docs[MAX_TABS];
static int g_ndocs = 1;         // always >= 1 — an empty pidi is one empty tab
static int g_active;

// The active document, under the short names the rest of this file reads. These
// are lvalues: `g_have_doc = true` and `sizeof g_file` both still do the right
// thing, so tabs didn't need a sweep through every call site.
#define DOC              (&g_docs[g_active])
#define P                (DOC->pdf)
#define V                (DOC->view)
#define g_file           (DOC->path)
#define g_have_doc       (DOC->open)
#define g_has_sel        (DOC->has_sel)
#define g_sel_page       (DOC->sel_page)
#define g_sel_a          (DOC->sel_a)
#define g_sel_b          (DOC->sel_b)
#define g_search_query   (DOC->query)
#define g_search_case    (DOC->scase)
#define g_search_word    (DOC->sword)
#define g_searching      (DOC->searching)
#define g_search_cur     (DOC->scur)
#define g_outline_scroll (DOC->outline_scroll)
#define g_thumb_scroll   (DOC->thumb_scroll)
#define g_results_scroll (DOC->results_scroll)

static Config CFG;

enum { PANEL_NONE = 0, PANEL_OUTLINE, PANEL_THUMBS, PANEL_SEARCH, PANEL_SETTINGS };
static int g_panel = PANEL_NONE;

// Outline is derived from the active document, so one buffer serves every tab —
// refresh_outline() rebuilds it whenever the active document changes.
static PdfOutlineItem g_outline[2048];
static int  g_outline_n;

// document properties modal
static bool g_props;

// Search-result snippets for the results list. Rebuilt when a search finishes or
// the active tab changes; extracting context per frame would hammer PDFium.
#define SNIP_MAX 400
static Pdf *g_snip_owner;
static char g_snip_q[256];
static int  g_snip_n;
static int  g_snip_page[SNIP_MAX];
static char g_snip_txt[SNIP_MAX][132];

static char   g_osd[160]; static double g_osd_until;
static char   g_note[192]; static double g_note_until;

// go-to-page input
static bool g_goto_active; static char g_goto_buf[16];
// password modal
static bool g_pw_active; static char g_pw_buf[128]; static char g_pw_path[1024];

// tools + text selection
enum { TOOL_SELECT = 0, TOOL_HAND = 1, TOOL_HIGHLIGHT = 2, TOOL_INK = 3, TOOL_NOTE = 4 };
static int  g_tool = TOOL_SELECT;
static bool g_selecting;
static unsigned g_markup_rgb = 0xFFE03C;   // highlighter yellow
static unsigned g_ink_rgb    = 0xE0402A;   // red pen

// freehand ink in progress
#define INK_MAX 4096
static bool  g_inking; static int g_ink_page, g_ink_n; static float g_ink_pts[INK_MAX * 2];

// sticky-note text entry
static bool g_noteinput; static char g_note_buf[256]; static int g_note_page, g_note_dx, g_note_dy;
static float g_note_sx, g_note_sy, g_note_sw, g_note_sh;

// form text-field entry
static bool g_forminput; static char g_form_buf[1024]; static int g_form_page, g_form_dx, g_form_dy;

// context menu
static bool  g_ctx; static float g_ctx_x, g_ctx_y; static int g_ctx_kind; // 0 = selection, 1 = annotation
static int   g_ctx_apage = -1, g_ctx_aidx = -1;

// search (the query, options and current match live on the document)
static bool g_search_focus;

// window / resize (borderless, as in tivi)
static bool g_fullscreen; static int g_fs_x, g_fs_y, g_fs_w, g_fs_h;
static bool g_maximized; static int g_rs_x, g_rs_y, g_rs_w, g_rs_h;
static bool g_resizing; static int g_resize_edge; static float g_fixed_right, g_fixed_bottom;
static bool g_moving; static Vector2 g_move_grab;
static bool g_aot;

// unsaved-changes confirmation (before quitting OR closing a tab)
enum { CONFIRM_QUIT = 0, CONFIRM_CLOSE = 1 };
static bool g_quit, g_confirm, g_close_btn, g_prev_sc;
static int  g_confirm_action;
static int  g_confirm_tab = -1;   // tab the CONFIRM_CLOSE applies to

// canvas drag-to-pan
static bool g_panning; static Vector2 g_pan_last; static bool g_press_in_canvas; static Vector2 g_press_pos;

static void osd(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vsnprintf(g_osd, sizeof g_osd, fmt, ap); va_end(ap);
    g_osd_until = GetTime() + 1.7;
}
static void note(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vsnprintf(g_note, sizeof g_note, fmt, ap); va_end(ap);
    g_note_until = GetTime() + 3.0;
}

// ---------- search / selection helpers ----------
static void snips_clear(void) { g_snip_n = 0; g_snip_owner = NULL; g_snip_q[0] = 0; }

// Pull a line of context around every match, once, when a search settles.
static void snips_build(void) {
    snips_clear();
    if (!g_have_doc) return;
    g_snip_owner = P;
    snprintf(g_snip_q, sizeof g_snip_q, "%s", g_search_query);
    int cnt = pdf_search_count(P);
    if (cnt > SNIP_MAX) cnt = SNIP_MAX;
    for (int i = 0; i < cnt; i++) {
        int pg, st, ct;
        if (!pdf_search_get(P, i, &pg, &st, &ct)) continue;
        int a = st - 30; if (a < 0) a = 0;
        char raw[420];
        pdf_text_extract(P, pg, a, st + ct + 46, raw, sizeof raw);
        // squash the PDF's line breaks and runs of spaces into single spaces
        char clean[118]; int w = 0;
        bool sp = false;
        for (int k = 0; raw[k] && w < (int)sizeof clean - 1; k++) {
            unsigned char ch = (unsigned char)raw[k];
            if (ch == '\r' || ch == '\n' || ch == '\t' || ch == ' ') { sp = true; continue; }
            if (sp && w) clean[w++] = ' ';
            sp = false;
            clean[w++] = (char)ch;
        }
        clean[w] = 0;
        g_snip_page[i] = pg;
        snprintf(g_snip_txt[i], sizeof g_snip_txt[i], "%s%s", a > 0 ? "\xE2\x80\xA6" : "", clean);
    }
    g_snip_n = cnt;
}

// True when the cached snippets no longer describe this document's search.
static bool snips_stale(void) {
    return g_snip_owner != P || strcmp(g_snip_q, g_search_query) != 0;
}

static void run_search(void) {
    if (!g_have_doc) return;
    pdf_search_set(P, g_search_query, g_search_case, g_search_word);
    g_searching = (g_search_query[0] != 0);
    g_search_cur = -1;
    snips_clear();
    if (!g_searching) pdf_search_clear(P);
}
static void search_goto(int dir) {
    int n = pdf_search_count(P); if (n <= 0) return;
    if (g_search_cur < 0) g_search_cur = (dir >= 0 ? 0 : n - 1);
    else g_search_cur = (g_search_cur + dir + n) % n;
    int pg; if (pdf_search_get(P, g_search_cur, &pg, NULL, NULL)) view_goto_page(&V, pg);
}
static void copy_selection(void) {
    if (!g_has_sel) return;
    static char buf[1 << 16];
    if (pdf_text_extract(P, g_sel_page, g_sel_a, g_sel_b, buf, sizeof buf) > 0) {
        SetClipboardText(buf); osd("Copied");
    }
}

// ---------- document open ----------
static void refresh_outline(void) {
    g_outline_n = g_have_doc ? pdf_outline(P, g_outline, 2048) : 0;
}

// Store where this document is being read, so reopening it resumes there.
static void doc_remember_pos(Doc *d) {
    if (!d->open || !d->path[0]) return;
    config_set_pos(&CFG, d->path, view_current_page(&d->view), d->view.zoom,
                   d->view.scroll_y, d->view.fit, d->view.mode);
}

// Note what config says about this file; the view can't act on it yet.
static void doc_arm_restore(Doc *d, const char *path) {
    d->want_restore = false;
    int pg = 0, fit = CFG.fit_mode, mode = CFG.layout_mode;
    float zm = 1, sy = 0;
    if (!CFG.resume || !config_get_pos(&CFG, path, &pg, &zm, &sy, &fit, &mode)) return;
    d->want_restore = true;
    d->rs_page = pg; d->rs_zoom = zm; d->rs_scroll = sy; d->rs_fit = fit; d->rs_mode = mode;
}

// Put the view back where the file was left. This has to wait for the first
// frame that lays the document out against the real canvas: until then the view
// has no viewport, so fit-width zoom — and every scroll offset derived from it —
// is meaningless. Zoom/fit/mode restore exactly; the fine scroll offset only
// applies when the layout matches the one it was captured in (same zoom),
// otherwise we settle for the top of the right page.
static void doc_apply_restore(Doc *d) {
    d->want_restore = false;
    if (d->view.vw <= 0 || d->view.vh <= 0) return;
    view_set_mode(&d->view, d->rs_mode);
    if (d->rs_fit == FIT_NONE) view_set_zoom(&d->view, d->rs_zoom);
    else                       view_set_fit(&d->view, d->rs_fit);
    view_layout(&d->view, d->view.vw, d->view.vh);
    view_goto_page(&d->view, d->rs_page);
    if (d->view.mode != VIEW_SINGLE && d->rs_zoom > 0 &&
        fabsf(d->view.zoom - d->rs_zoom) <= d->rs_zoom * 0.005f) {
        d->view.scroll_y = d->rs_scroll;
        view_layout(&d->view, d->view.vw, d->view.vh);   // re-clamp
    }
    if (d->rs_page > 0) note("Resumed on page %d", d->rs_page + 1);
}

static bool open_path(const char *path, const char *password) {
    Doc *d = DOC;
    int r = pdf_open(d->pdf, path, password);
    if (r == PDF_NEED_PASSWORD) {
        g_pw_active = true; g_pw_buf[0] = 0;
        snprintf(g_pw_path, sizeof g_pw_path, "%s", path);
        return false;
    }
    if (r != PDF_OK) { osd("Can't open: %s", pdf_error(d->pdf)); return false; }
    d->open = true;
    snprintf(d->path, sizeof d->path, "%s", path);
    d->has_sel = false; g_selecting = false;
    d->searching = false; d->scur = -1; d->query[0] = 0; pdf_search_clear(d->pdf);
    d->outline_scroll = d->thumb_scroll = d->results_scroll = 0;
    snips_clear();
    raster_drop_doc(d->pdf);
    // the view borrows page-size arrays we own; rebuild them for this document
    {
        int n = pdf_page_count(d->pdf);
        float *npw = (float *)malloc(sizeof(float) * (n > 0 ? n : 1));
        float *nph = (float *)malloc(sizeof(float) * (n > 0 ? n : 1));
        for (int i = 0; i < n; i++) pdf_page_size(d->pdf, i, &npw[i], &nph[i]);
        view_set_doc(&d->view, n, npw, nph);
        free(d->pw); free(d->ph); d->pw = npw; d->ph = nph;
    }
    d->view.mode = CFG.layout_mode; d->view.fit = CFG.fit_mode; d->view.dirty = true;
    refresh_outline();
    config_add_recent(&CFG, path);
    doc_arm_restore(d, path);
    if (pdf_has_forms(d->pdf)) note("Fillable form — click a field to fill it");
    else if (!d->want_restore || d->rs_page == 0) note("Opened  %s", GetFileName(path));
    g_pw_active = false;
    return true;
}

// ---------- tabs ----------
static void tab_activate(int i) {
    if (i < 0 || i >= g_ndocs || i == g_active) return;
    doc_remember_pos(DOC);
    g_active = i;
    g_selecting = false; g_inking = false; g_noteinput = false; g_forminput = false;
    g_ctx = false; g_search_focus = false;
    refresh_outline();
    snips_clear();
}

// Index of the tab showing `path`, or -1.
static int tab_with_path(const char *path) {
    for (int i = 0; i < g_ndocs; i++)
        if (g_docs[i].open && strcmp(g_docs[i].path, path) == 0) return i;
    return -1;
}

// Release a tab's document but keep the slot (used for close and for quitting).
static void doc_release(Doc *d) {
    doc_remember_pos(d);
    raster_drop_doc(d->pdf);
    if (d->pdf) pdf_close(d->pdf);
    d->open = false; d->path[0] = 0;
    d->has_sel = false; d->searching = false; d->scur = -1; d->query[0] = 0;
    d->outline_scroll = d->thumb_scroll = d->results_scroll = 0;
    view_set_doc(&d->view, 0, NULL, NULL);
    free(d->pw); free(d->ph); d->pw = d->ph = NULL;
}

// Close tab `i`. The last tab doesn't disappear — it empties, so the window
// always has somewhere to drop the next file.
static void tab_close(int i) {
    if (i < 0 || i >= g_ndocs) return;
    Doc *d = &g_docs[i];
    doc_release(d);
    if (g_ndocs == 1) { snips_clear(); refresh_outline(); note("Closed"); return; }

    pdf_destroy(d->pdf); d->pdf = NULL;
    view_free(&d->view);
    for (int k = i; k < g_ndocs - 1; k++) g_docs[k] = g_docs[k + 1];
    memset(&g_docs[g_ndocs - 1], 0, sizeof(Doc));
    g_ndocs--;
    if (g_active > i) g_active--;
    else if (g_active == i && g_active >= g_ndocs) g_active = g_ndocs - 1;
    g_selecting = false; g_inking = false; g_noteinput = false; g_forminput = false; g_ctx = false;
    refresh_outline();
    snips_clear();
}

// Close, but if the document has unsaved edits, ask first.
static void request_close_tab(int i) {
    if (i < 0 || i >= g_ndocs || !g_docs[i].open) return;
    if (pdf_is_dirty(g_docs[i].pdf)) {
        tab_activate(i);                       // show what the question is about
        g_confirm = true; g_confirm_action = CONFIRM_CLOSE; g_confirm_tab = i;
    } else tab_close(i);
}
static void request_close(void) { request_close_tab(g_active); }

// Open `path` in a tab: focus it if it's already open, reuse the active tab when
// it's empty, otherwise add one. Nothing is ever replaced, so no save prompt.
static void request_open(const char *path) {
    if (!path || !*path) return;
    int have = tab_with_path(path);
    if (have >= 0) { tab_activate(have); note("Already open"); return; }
    bool made_tab = false;
    if (g_have_doc) {
        if (g_ndocs >= MAX_TABS) { osd("%d tabs is the limit", MAX_TABS); return; }
        doc_remember_pos(DOC);
        int slot = g_ndocs++;
        Doc *d = &g_docs[slot];
        memset(d, 0, sizeof(*d));
        d->pdf = pdf_create();
        view_init(&d->view);
        g_active = slot;
        g_selecting = false; g_ctx = false; g_search_focus = false;
        made_tab = true;
    }
    // A file that won't open shouldn't leave its tab behind. If it's waiting on a
    // password the tab stays — cancelling that prompt cleans it up instead.
    if (!open_path(path, NULL) && made_tab && !g_pw_active) tab_close(g_active);
}

// Resolve the confirm modal. choice: 0 = save, 1 = discard, 2 = cancel.
static void confirm_do(int choice) {
    if (choice == 2) { g_confirm = false; g_confirm_tab = -1; return; }
    if (g_confirm_action == CONFIRM_CLOSE) {
        int t = (g_confirm_tab >= 0 && g_confirm_tab < g_ndocs) ? g_confirm_tab : g_active;
        if (choice == 0 && !pdf_save(g_docs[t].pdf, g_docs[t].path)) { osd("Save failed"); return; }
        if (choice == 0) osd("Saved");
        g_confirm = false; g_confirm_tab = -1;
        tab_close(t);
        return;
    }
    // CONFIRM_QUIT — save (or discard) every tab that still has edits
    if (choice == 0) {
        for (int i = 0; i < g_ndocs; i++) {
            if (!g_docs[i].open || !pdf_is_dirty(g_docs[i].pdf)) continue;
            if (!pdf_save(g_docs[i].pdf, g_docs[i].path)) { osd("Save failed"); return; }  // keep modal
        }
        osd("Saved");
    }
    g_quit = true;
}

// How many open tabs have unsaved edits (drives the quit prompt's wording).
static int dirty_tab_count(void) {
    int n = 0;
    for (int i = 0; i < g_ndocs; i++) if (g_docs[i].open && pdf_is_dirty(g_docs[i].pdf)) n++;
    return n;
}

// The open dialog is multi-select; each file gets its own tab.
static char g_pick[MAX_TABS][PIDI_PATH_CAP];
static int  g_pick_n;
static void pick_cb(const char *path, void *ud) {
    (void)ud;
    if (g_pick_n < MAX_TABS) snprintf(g_pick[g_pick_n++], PIDI_PATH_CAP, "%s", path);
}

static void open_dialog(void) {
    g_pick_n = 0;
    if (os_open_pdf_files(pick_cb, NULL) > 0)
        for (int i = 0; i < g_pick_n; i++) request_open(g_pick[i]);
}

// ---------- fullscreen / maximize (borderless, as in tivi) ----------
static void toggle_fullscreen(void) {
    void *hwnd = GetWindowHandle();
    if (!g_fullscreen) {
        Vector2 wp = GetWindowPosition();
        g_fs_x = (int)wp.x; g_fs_y = (int)wp.y; g_fs_w = GetScreenWidth(); g_fs_h = GetScreenHeight();
        int m = GetCurrentMonitor(); Vector2 mp = GetMonitorPosition(m);
        os_round_window(hwnd, false);
        SetWindowState(FLAG_WINDOW_TOPMOST);
        SetWindowPosition((int)mp.x - 1, (int)mp.y - 1);
        SetWindowSize(GetMonitorWidth(m) + 2, GetMonitorHeight(m) + 2);
        g_fullscreen = true;
    } else {
        if (!g_aot) ClearWindowState(FLAG_WINDOW_TOPMOST);
        SetWindowSize(g_fs_w, g_fs_h); SetWindowPosition(g_fs_x, g_fs_y);
        os_round_window(hwnd, true); g_fullscreen = false;
    }
}
static void toggle_maximize(void) {
    void *hwnd = GetWindowHandle();
    if (!g_maximized) {
        Vector2 wp = GetWindowPosition();
        g_rs_x = (int)wp.x; g_rs_y = (int)wp.y; g_rs_w = GetScreenWidth(); g_rs_h = GetScreenHeight();
        int x, y, w, h;
        if (os_work_area(hwnd, &x, &y, &w, &h)) { SetWindowPosition(x, y); SetWindowSize(w, h); }
        g_maximized = true; os_round_window(hwnd, false);
    } else {
        SetWindowSize(g_rs_w, g_rs_h); SetWindowPosition(g_rs_x, g_rs_y);
        g_maximized = false; os_round_window(hwnd, true);
    }
}

// ---------- actions (shared by the keyboard, the chrome buttons and the Hisashi menubar) ----------
static void act_zoom(float factor) { view_set_zoom(&V, V.zoom * factor); osd("Zoom %d%%", (int)(V.zoom * 100 + 0.5f)); }
static void act_fit(int fit)       { view_set_fit(&V, fit); osd(fit == FIT_PAGE ? "Fit page" : "Fit width"); }
static void act_actual_size(void)  { view_set_zoom(&V, 1.0f); osd("Actual size"); }
static void act_rotate(void)       { view_set_rotate(&V, (V.rotate + 1) & 3); osd("Rotated"); }
static void act_set_mode(int mode) {
    view_set_mode(&V, mode); CFG.layout_mode = V.mode;
    osd(V.mode == VIEW_SINGLE ? "Single page" : V.mode == VIEW_CONTINUOUS ? "Continuous" : "Two-up");
}
static void act_save(bool as_copy) {
    if (!g_have_doc) return;
    if (as_copy) { char out[1024]; if (os_save_pdf_file(GetFileName(g_file), out, sizeof out) && pdf_save(P, out)) osd("Saved a copy"); }
    else osd(pdf_save(P, g_file) ? "Saved" : "Save failed");
}
static void act_print(void) { if (g_have_doc) osd(print_document(P, view_current_page(&V)) ? "Sent to printer" : "Print cancelled"); }
static void act_undo(void)  { if (!g_have_doc) return; int pg = pdf_undo(P); if (pg >= 0) { raster_invalidate(P, pg); osd("Undo"); } else osd("Nothing to undo"); }
static void act_find(void)  { g_panel = PANEL_SEARCH; g_search_focus = true; }
static void act_toggle_panel(int panel) { g_panel = (g_panel == panel) ? PANEL_NONE : panel; }

static const char *tone_name(int t) {
    return t == TONE_NIGHT ? "Night" : t == TONE_SEPIA ? "Sepia" : t == TONE_DIM ? "Dim" : "Day";
}
// Tone is baked into the page cache, so the old pages keep drawing until the
// re-rendered ones land — no flash, nothing to clear.
static void act_set_tone(int tone) {
    if (tone < TONE_DAY || tone > TONE_DIM) tone = TONE_DAY;
    CFG.page_tone = tone;
    raster_set_tone(tone);
    osd("%s", tone_name(tone));
}
static void act_cycle_tone(void) { act_set_tone((CFG.page_tone + 1) % 4); }
// The properties card reads its metadata once, when it opens.
static PdfInfo g_pinfo;
static void act_props(void) {
    if (!g_have_doc) return;
    g_props = !g_props;
    if (g_props) pdf_info(P, &g_pinfo);
}
static void act_cycle_tab(int dir) {
    if (g_ndocs < 2) return;
    tab_activate((g_active + dir + g_ndocs) % g_ndocs);
}
static void act_toggle_aot(void) {
    g_aot = !g_aot;
    if (g_aot) SetWindowState(FLAG_WINDOW_TOPMOST); else ClearWindowState(FLAG_WINDOW_TOPMOST);
    osd(g_aot ? "Always on top" : "Always on top off");
}
static void act_set_tool(int tool) {
    static const char *tn[5] = { "Select", "Hand", "Highlight", "Pen", "Note" };
    g_tool = tool; osd("%s tool", tn[tool]);
}

// ---------- Hisashi menubar (hoswl) ----------
// Item ids are defined in menubar.c. Runs from the main loop (menubar_frame),
// so actions that pump their own modal loop (open/save dialogs, print) are fine.
static void menu_click(const char *id) {
    if (g_confirm || g_pw_active) return;   // a modal owns the input; Hisashi has already raised our window
    g_ctx = false;
    int n;
    if (sscanf(id, "recent.%d", &n) == 1) {
        if (n >= 0 && n < CFG.recent_count) { char p[PIDI_PATH_CAP]; snprintf(p, sizeof p, "%s", CFG.recent[n].path); request_open(p); }
        return;
    }
    if (sscanf(id, "tab.%d", &n) == 1) { tab_activate(n); return; }
    bool doc = g_have_doc;
    #define IS(s) (strcmp(id, s) == 0)
    if      (IS("file.open"))       open_dialog();
    else if (IS("file.close"))      request_close();
    else if (IS("file.save"))       act_save(false);
    else if (IS("file.saveas"))     act_save(true);
    else if (IS("file.print"))      act_print();
    else if (IS("file.props"))      act_props();
    else if (IS("file.quit"))       g_close_btn = true;   // same path as the x button: confirms unsaved edits
    else if (IS("edit.undo"))       act_undo();
    else if (IS("edit.copy"))       copy_selection();
    else if (IS("edit.find"))       act_find();
    else if (IS("edit.findnext"))   { if (doc) search_goto(1); }
    else if (IS("edit.findprev"))   { if (doc) search_goto(-1); }
    else if (IS("view.zoomin"))     act_zoom(1.15f);
    else if (IS("view.zoomout"))    act_zoom(1 / 1.15f);
    else if (IS("view.actual"))     act_actual_size();
    else if (IS("view.fitwidth"))   act_fit(FIT_WIDTH);
    else if (IS("view.fitpage"))    act_fit(FIT_PAGE);
    else if (IS("view.single"))     act_set_mode(VIEW_SINGLE);
    else if (IS("view.continuous")) act_set_mode(VIEW_CONTINUOUS);
    else if (IS("view.twoup"))      act_set_mode(VIEW_TWOUP);
    else if (IS("view.rotate"))     act_rotate();
    else if (IS("view.shadow"))     CFG.page_shadow = !CFG.page_shadow;
    else if (IS("view.tone.day"))   act_set_tone(TONE_DAY);
    else if (IS("view.tone.night")) act_set_tone(TONE_NIGHT);
    else if (IS("view.tone.sepia")) act_set_tone(TONE_SEPIA);
    else if (IS("view.tone.dim"))   act_set_tone(TONE_DIM);
    else if (IS("view.outline"))    act_toggle_panel(PANEL_OUTLINE);
    else if (IS("view.thumbs"))     act_toggle_panel(PANEL_THUMBS);
    else if (IS("view.fullscreen")) toggle_fullscreen();
    else if (IS("go.prev"))         { if (doc) view_goto_page(&V, view_current_page(&V) - 1); }
    else if (IS("go.next"))         { if (doc) view_goto_page(&V, view_current_page(&V) + 1); }
    else if (IS("go.first"))        { if (doc) view_goto_page(&V, 0); }
    else if (IS("go.last"))         { if (doc) view_goto_page(&V, pdf_page_count(P) - 1); }
    else if (IS("go.page"))         { if (doc) { g_goto_active = true; g_goto_buf[0] = 0; } }
    else if (IS("tool.select"))     act_set_tool(TOOL_SELECT);
    else if (IS("tool.hand"))       act_set_tool(TOOL_HAND);
    else if (IS("tool.highlight"))  act_set_tool(TOOL_HIGHLIGHT);
    else if (IS("tool.pen"))        act_set_tool(TOOL_INK);
    else if (IS("tool.note"))       act_set_tool(TOOL_NOTE);
    else if (IS("tool.settings"))   act_toggle_panel(PANEL_SETTINGS);
    else if (IS("win.minimize"))    MinimizeWindow();
    else if (IS("win.maximize"))    toggle_maximize();
    else if (IS("win.aot"))         act_toggle_aot();
    else if (IS("win.nexttab"))     act_cycle_tab(1);
    else if (IS("win.prevtab"))     act_cycle_tab(-1);
    #undef IS
}

// ---------- CLI ----------
static void print_help(void) {
    printf(
"pidi %s — a resizable, native PDF reader (tivi-style, PDFium-powered)\n\n"
"Usage: pidi [options] [files...]\n\n"
"Options:\n"
"  -h, --help       Show this help and exit\n"
"  -v, --version    Show version and exit\n"
"  --probe FILE     Print page count / title / page size (diagnostic)\n"
"  --info FILE      Print full document properties (title, author, dates, ...)\n\n"
"Several files on the command line open as several tabs (up to 12).\n\n"
"View:\n"
"  Ctrl++ / Ctrl+-  Zoom in / out         Ctrl+0  Fit page\n"
"  Ctrl+1 Actual    Ctrl+2  Fit width     Ctrl+wheel  Zoom to cursor\n"
"  PageUp/Down Prev/next page   Home/End First/last   Arrows/Space Scroll\n"
"  Ctrl+L / F11 Fullscreen      O Outline  T Thumbnails  Esc Back\n"
"  N  Page tone: Day / Night / Sepia / Dim\n\n"
"Tabs:\n"
"  Ctrl+O Open in a new tab     Ctrl+W  Close the current tab\n"
"  Ctrl+Tab / Ctrl+Shift+Tab    Next / previous tab\n"
"  Ctrl+PageDown / Ctrl+PageUp  Next / previous tab\n\n"
"Read & annotate:\n"
"  Ctrl+F Find      F3 Next match         Ctrl+C  Copy selection\n"
"  V Select tool    H Hand tool           Tools: select/hand/highlight/pen/note\n"
"  Right-click a selection for Copy / Highlight / Underline / Strike / Search\n"
"  Click a form field to fill or toggle it\n"
"  Ctrl+D Properties                      Ctrl+P  Print\n"
"  Ctrl+S Save      Ctrl+Shift+S Save as  Ctrl+Z  Undo\n\n"
"Documents reopen where you left off (Settings > Resume reading position).\n"
"Drag & drop PDFs onto the window to open them.\n"
"When Hisashi is running, the same menus appear in its menubar (Settings > Hisashi menubar).\n", PIDI_VERSION);
}

static int run_probe(const char *path) {
    pdf_global_init();
    Pdf *p = pdf_create();
    int r = pdf_open(p, path, NULL);
    if (r == PDF_NEED_PASSWORD) { printf("%s: encrypted (password required)\n", path); pdf_destroy(p); pdf_global_shutdown(); return 0; }
    if (r != PDF_OK) { printf("%s: cannot open (%s)\n", path, pdf_error(p)); pdf_destroy(p); pdf_global_shutdown(); return 1; }
    printf("%s\n  pages: %d\n  title: %s\n", path, pdf_page_count(p), pdf_title(p));
    float w, h; pdf_page_size(p, 0, &w, &h);
    printf("  page 1 size: %.0f x %.0f pt\n", w, h);
    pdf_destroy(p); pdf_global_shutdown();
    return 0;
}

// --info: the same properties the Ctrl+D panel shows, on stdout.
static int run_info(const char *path) {
    pdf_global_init();
    Pdf *p = pdf_create();
    int r = pdf_open(p, path, NULL);
    if (r == PDF_NEED_PASSWORD) { printf("%s: encrypted (password required)\n", path); pdf_destroy(p); pdf_global_shutdown(); return 0; }
    if (r != PDF_OK) { printf("%s: cannot open (%s)\n", path, pdf_error(p)); pdf_destroy(p); pdf_global_shutdown(); return 1; }
    PdfInfo in; pdf_info(p, &in);   // pdf_open already set up the form environment
    printf("%s\n", path);
    printf("  title:      %s\n", in.title);
    if (in.author[0])   printf("  author:     %s\n", in.author);
    if (in.subject[0])  printf("  subject:    %s\n", in.subject);
    if (in.keywords[0]) printf("  keywords:   %s\n", in.keywords);
    if (in.creator[0])  printf("  creator:    %s\n", in.creator);
    if (in.producer[0]) printf("  producer:   %s\n", in.producer);
    if (in.created[0])  printf("  created:    %s\n", in.created);
    if (in.modified[0]) printf("  modified:   %s\n", in.modified);
    printf("  pages:      %d\n", in.pages);
    printf("  page size:  %.0f x %.0f pt  (%.1f x %.1f in)\n", in.page_w, in.page_h, in.page_w / 72, in.page_h / 72);
    if (in.version) printf("  pdf:        %d.%d\n", in.version / 10, in.version % 10);
    printf("  size:       %.1f KB\n", in.bytes / 1024.0);
    printf("  encrypted:  %s\n", in.encrypted ? "yes" : "no");
    printf("  forms:      %s\n", in.has_forms ? "yes" : "no");
    printf("  tagged:     %s\n", in.tagged ? "yes" : "no");
    pdf_destroy(p); pdf_global_shutdown();
    return 0;
}

// ---------- find page under a screen point ----------
static int page_at(float canvasX, float canvasY, Vector2 mp, Rectangle *out) {
    int f, l; view_visible(&V, &f, &l);
    for (int i = f; i <= l; i++) {
        float sx, sy, sw, sh;
        if (!view_page_rect(&V, i, &sx, &sy, &sw, &sh)) continue;
        Rectangle r = { canvasX + sx, canvasY + sy, sw, sh };
        if (CheckCollisionPointRec(mp, r)) { if (out) *out = r; return i; }
    }
    return -1;
}

int main(int argc, char **argv) {
    int argn = 0;
    char **args = os_args_utf8(argc, argv, &argn);

    for (int i = 1; i < argn; i++) {
        if (!strcmp(args[i], "-h") || !strcmp(args[i], "--help"))    { os_console_attach(); print_help(); return 0; }
        if (!strcmp(args[i], "-v") || !strcmp(args[i], "--version")) { os_console_attach(); printf("pidi v%s\n", PIDI_VERSION); return 0; }
        if (!strcmp(args[i], "--probe")) { os_console_attach(); return (i + 1 < argn) ? run_probe(args[i + 1]) : (fprintf(stderr, "--probe needs a FILE\n"), 1); }
        if (!strcmp(args[i], "--info"))  { os_console_attach(); return (i + 1 < argn) ? run_info(args[i + 1])  : (fprintf(stderr, "--info needs a FILE\n"), 1); }
    }

    g_shot = getenv("PIDI_SHOT") != NULL;   // dev hook: offscreen capture, beside a running pidi
    if (!g_shot && !singleinst_acquire()) {
        bool sent = false;
        for (int i = 1; i < argn; i++) if (args[i][0] != '-' && singleinst_send_file(args[i])) sent = true;
        if (!sent) singleinst_send_focus();
        return 0;
    }
    if (!g_shot) singleinst_listen_start();

    config_load(&CFG);
    g_aot = CFG.always_on_top;
    menubar_init(PIDI_VERSION);
    menubar_set_enabled(CFG.hisashi_menubar && !g_shot);

    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_WINDOW_UNDECORATED | FLAG_VSYNC_HINT | (g_shot ? FLAG_WINDOW_HIDDEN : 0));
    SetTraceLogLevel(LOG_WARNING);
    int initW = (CFG.has_win && CFG.win_w > 300) ? CFG.win_w : 1100;
    int initH = (CFG.has_win && CFG.win_h > 200) ? CFG.win_h : 800;
    if (g_shot) { initW = 1100; initH = 800; const char *sz = getenv("PIDI_SHOT_SIZE"); if (sz) sscanf(sz, "%dx%d", &initW, &initH); }
    InitWindow(initW, initH, "pidi");
    float S = ui_scale();
    if (!(CFG.has_win && CFG.win_w > 300) && !g_shot && S != 1.0f) SetWindowSize((int)(1100 * S), (int)(800 * S));   // first run: default size in logical units
    SetWindowMinSize((int)(640 * S), (int)(480 * S));
    SetTargetFPS(60);
    SetExitKey(0);

    void *hwnd = GetWindowHandle();
    os_round_window(hwnd, true);
    if (CFG.has_win && !g_shot) SetWindowPosition(CFG.win_x, CFG.win_y);
    if (g_aot && !g_shot) SetWindowState(FLAG_WINDOW_TOPMOST);

    // Match the executable icon at title-bar, taskbar and Alt-Tab sizes.
    {
        static const int sizes[] = { 16, 24, 32, 48, 64 };
        Image icons[sizeof(sizes) / sizeof(sizes[0])];
        const int count = (int)(sizeof(sizes) / sizeof(sizes[0]));
        for (int i = 0; i < count; i++) {
            icons[i] = (Image){ MemAlloc(sizes[i] * sizes[i] * 4), sizes[i], sizes[i],
                                1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8 };
            icon_render_rgba(icons[i].data, sizes[i]);
        }
        SetWindowIcons(icons, count);
        for (int i = 0; i < count; i++) UnloadImage(icons[i]);
    }

    // Shapes and text are drawn at native resolution by gx (SDF shapes, a glyph
    // cache per pixel size) — nothing is stretched from an atlas.
    gx_init();
    { static const char *SB[] = { "C:/Windows/Fonts/seguisb.ttf", "C:/Windows/Fonts/segoeuib.ttf", "C:/Windows/Fonts/arialbd.ttf" };
      static const char *RG[] = { "C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/arial.ttf" };
      gx_font_face(GX_SEMIBOLD, SB, 3); gx_font_face(GX_REGULAR, RG, 2); }
    gx_set_scale(S);
    RenderTexture2D shot_rt = { 0 };

    pdf_global_init();
    g_ndocs = 1; g_active = 0;
    memset(&g_docs[0], 0, sizeof(Doc));
    g_docs[0].pdf = pdf_create();
    view_init(&g_docs[0].view);
    raster_init();
    raster_set_tone(CFG.page_tone);

    // open files from argv — one tab each
    for (int i = 1; i < argn; i++) if (args[i][0] != '-') request_open(args[i]);

    int shot_frame = getenv("PIDI_SHOT") ? 90 : -1, frame = 0;
    double last_click_t = -1;
    // verification hook: PIDI_FIND=<text> runs a search on the opened doc
    { const char *tq = getenv("PIDI_FIND");
      if (tq && tq[0] && g_have_doc) { snprintf(g_search_query, sizeof g_search_query, "%s", tq); g_panel = PANEL_SEARCH; run_search(); } }
    { const char *tp = getenv("PIDI_PANEL");
      if (tp) { if (!strcmp(tp, "outline")) g_panel = PANEL_OUTLINE; else if (!strcmp(tp, "thumbs")) g_panel = PANEL_THUMBS;
                else if (!strcmp(tp, "search")) g_panel = PANEL_SEARCH; else if (!strcmp(tp, "settings")) g_panel = PANEL_SETTINGS; } }
    { const char *tt = getenv("PIDI_TONE"); if (tt) act_set_tone(atoi(tt)); }
    { const char *tpr = getenv("PIDI_PROPS"); if (tpr && g_have_doc) act_props(); }
    { const char *tc = getenv("PIDI_CTX");
      if (tc && g_have_doc) { g_sel_page = 0; g_sel_a = 70; g_sel_b = 210; g_has_sel = true; g_ctx = true; g_ctx_kind = 0; g_ctx_x = 360; g_ctx_y = 300; } }
    { const char *qc = getenv("PIDI_QC"); if (qc) { g_confirm = true; g_confirm_action = !strcmp(qc, "close") ? CONFIRM_CLOSE : CONFIRM_QUIT; g_confirm_tab = g_active; } }

    while (!g_quit) {
        double now = GetTime();
        { float s2 = ui_scale(); if (s2 != S) { S = s2; SetWindowMinSize((int)(640 * S), (int)(480 * S)); } }
        gx_set_scale(S);
        float W = GetScreenWidth() / S, H = GetScreenHeight() / S;      // logical size; everything below lays out in these units
        Vector2 mp = GetMousePosition(); mp.x /= S; mp.y /= S;
        float wheel = GetMouseWheelMove();

        // ---- forwarded files from a 2nd launch ----
        { char fwd[2048];
          while (!g_shot && singleinst_poll_file(fwd, sizeof fwd)) request_open(fwd);
          if (!g_shot && singleinst_poll_focus()) os_focus_window(hwnd); }

        // ---- Hisashi menubar: publish the current state, run any clicks ----
        { MenubarState ms = { 0 };
          ms.have_doc = g_have_doc; ms.can_undo = g_have_doc && pdf_can_undo(P); ms.has_sel = g_has_sel;
          ms.aot = g_aot; ms.page_shadow = CFG.page_shadow; ms.fullscreen = g_fullscreen; ms.maximized = g_maximized;
          ms.outline_open = g_panel == PANEL_OUTLINE; ms.thumbs_open = g_panel == PANEL_THUMBS;
          ms.layout_mode = V.mode; ms.fit_mode = V.fit; ms.tool = g_tool; ms.page_tone = CFG.page_tone;
          ms.recent_count = CFG.recent_count;
          for (int i = 0; i < CFG.recent_count && i < PIDI_MAX_RECENT; i++) ms.recent[i] = CFG.recent[i].path;
          ms.tab_count = g_ndocs; ms.tab_active = g_active;
          for (int i = 0; i < g_ndocs && i < MAX_TABS; i++)
              ms.tabs[i] = g_docs[i].open ? g_docs[i].path : "Empty";
          menubar_frame(&ms, menu_click); }

        // ---- drag & drop ----
        if (IsFileDropped()) {
            FilePathList d = LoadDroppedFiles();
            for (unsigned di = 0; di < d.count; di++) request_open(d.paths[di]);
            UnloadDroppedFiles(d);
        }

        // ---- layout regions ----
        // The tab strip only exists once a second document is open, so a single
        // document keeps the bare two-bar chrome pidi has always had.
        float TBH = 44, TABH = (g_ndocs > 1 && !g_fullscreen) ? 32.0f : 0.0f, BBH = 60;
        float topH = TBH + TABH;
        bool panel_open = g_panel != PANEL_NONE;
        float panelW = panel_open ? (W < 760 ? W - 80 : 330) : 0;
        float canvasX = 0, canvasY = topH;
        float canvasW = W - panelW, canvasH = H - topH - BBH;
        Rectangle panelR = { W - panelW, topH, panelW, H - topH - BBH };

        // top bar buttons
        Rectangle openR  = { 14, 9, 26, 26 };
        Rectangle closeR = { W - 38, 10, 26, 26 };
        Rectangle maxR   = { W - 72, 10, 26, 26 };
        Rectangle minR   = { W - 106, 10, 26, 26 };
        Rectangle aotR   = { W - 140, 10, 26, 26 };

        // bottom bar
        float by = (float)H - BBH / 2;
        // Left side flows; when the window is too narrow for everything, the least
        // essential groups drop out (they stay on the keyboard and in the menus)
        // instead of sliding under the right-hand cluster.
        float BS = 32, GAPB = (W < 760) ? 36 : 40, bx = W - 18 - BS;
        Rectangle fullR = { bx, by - 16, BS, BS }; bx -= GAPB;
        Rectangle prtR  = { 0, 0, 0, 0 }; if (g_have_doc) { prtR = (Rectangle){ bx, by - 16, BS, BS }; bx -= GAPB; }   // no gap where Print would be
        Rectangle setR  = { bx, by - 16, BS, BS }; bx -= GAPB;
        Rectangle srchR = { bx, by - 16, BS, BS }; bx -= GAPB;
        Rectangle thmR  = { bx, by - 16, BS, BS }; bx -= GAPB;
        Rectangle outR  = { bx, by - 16, BS, BS };
        const float Z = 0;   // a zero rect: hidden, and never under the pointer
        Rectangle prevR = { 18, by - 16, 32, 32 };
        Rectangle pageR = { 56, by - 14, 96, 28 };     // page indicator (click → goto)
        Rectangle nextR = { 156, by - 16, 32, 32 };
        Rectangle zoutR = { 210, by - 16, 32, 32 };
        Rectangle zpctR = { 246, by - 14, 64, 28 };
        Rectangle zinR  = { 312, by - 16, 32, 32 };
        Rectangle fwR = { Z, Z, Z, Z }, fpR = fwR, rotR = fwR, selR = fwR, handR = fwR, hlR = fwR, inkR = fwR, noteRb = fwR, modeR = fwR;
        {
            float room = outR.x - 16 - 344;                 // what is left after nav + zoom
            const float wTools = 12 + 166, wFit = 12 + 68, wRot = 8 + 32, wMode = 12 + 64;
            bool sTools = false, sFit = false, sRot = false, sMode = false;
            if (room >= wTools) { sTools = true; room -= wTools; }
            if (room >= wFit)   { sFit = true;   room -= wFit; }
            if (room >= wRot)   { sRot = true;   room -= wRot; }
            if (room >= wMode)  { sMode = true;  room -= wMode; }
            float x = 344;
            if (sFit) { x += 12; fwR = (Rectangle){ x, by - 16, 32, 32 }; fpR = (Rectangle){ x + 36, by - 16, 32, 32 }; x += 68; }
            if (sRot) { x += 8; rotR = (Rectangle){ x, by - 16, 32, 32 }; x += 32; }
            if (sTools) {
                x += 12;
                selR  = (Rectangle){ x, by - 16, 30, 32 }; handR  = (Rectangle){ x + 34, by - 16, 30, 32 };
                hlR   = (Rectangle){ x + 68, by - 16, 30, 32 }; inkR = (Rectangle){ x + 102, by - 16, 30, 32 };
                noteRb = (Rectangle){ x + 136, by - 16, 30, 32 }; x += 166;
            }
            if (sMode) { x += 12; modeR = (Rectangle){ x, by - 16, 64, 32 }; }
        }
        Rectangle toolBtns[5] = { selR, handR, hlR, inkR, noteRb };

        // tab strip geometry (only laid out when the strip is showing)
        Rectangle tabR[MAX_TABS] = { { 0, 0, 0, 0 } }, tabXR[MAX_TABS] = { { 0, 0, 0, 0 } };
        if (TABH > 0) {
            float tabW = (W - 16) / g_ndocs;
            if (tabW > 210) tabW = 210;
            for (int i = 0; i < g_ndocs; i++) {
                tabR[i]  = (Rectangle){ 8 + i * tabW, TBH + 2, tabW - 3, TABH - 6 };
                tabXR[i] = (Rectangle){ tabR[i].x + tabR[i].width - 22, tabR[i].y + (tabR[i].height - 16) / 2, 16, 16 };
            }
        }

        bool over_canvas = mp.y > topH && mp.y < H - BBH && mp.x < W - panelW;
        view_layout(&V, canvasW, canvasH);
        if (g_have_doc && DOC->want_restore) doc_apply_restore(DOC);
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && (!panel_open || !CheckCollisionPointRec(mp, panelR))) g_search_focus = false;

        // ---- window resize (borderless edges) ----
        if (!g_maximized && !g_fullscreen && !g_resizing && !g_moving) {
            const float G = 6; int edge = 0;
            if (mp.x <= G) edge |= 1; if (mp.x >= W - G) edge |= 2;
            if (mp.y <= G) edge |= 4; if (mp.y >= H - G) edge |= 8;
            if (edge) {
                int cur = MOUSE_CURSOR_DEFAULT;
                if ((edge & 5) == 5 || (edge & 10) == 10) cur = MOUSE_CURSOR_RESIZE_NWSE;
                else if ((edge & 6) == 6 || (edge & 9) == 9) cur = MOUSE_CURSOR_RESIZE_NESW;
                else if (edge & 3) cur = MOUSE_CURSOR_RESIZE_EW; else cur = MOUSE_CURSOR_RESIZE_NS;
                SetMouseCursor(cur);
                if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                    g_resizing = true; g_resize_edge = edge;
                    Vector2 wp = GetWindowPosition(); g_fixed_right = wp.x + GetScreenWidth(); g_fixed_bottom = wp.y + GetScreenHeight();
                }
            } else if (!over_canvas) SetMouseCursor(MOUSE_CURSOR_DEFAULT);
        }
        if (g_resizing) {
            if (IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
                Vector2 wp = GetWindowPosition();
                float sgx = wp.x + mp.x * S, sgy = wp.y + mp.y * S;      // pointer in screen pixels
                int nx = (int)wp.x, ny = (int)wp.y, nw = GetScreenWidth(), nh = GetScreenHeight();
                int minW = (int)(640 * S), minH = (int)(480 * S);
                if (g_resize_edge & 2) nw = (int)(mp.x * S);
                if (g_resize_edge & 8) nh = (int)(mp.y * S);
                if (g_resize_edge & 1) { nx = (int)sgx; nw = (int)(g_fixed_right - sgx); }
                if (g_resize_edge & 4) { ny = (int)sgy; nh = (int)(g_fixed_bottom - sgy); }
                if (nw < minW) { if (g_resize_edge & 1) nx -= (minW - nw); nw = minW; }
                if (nh < minH) { if (g_resize_edge & 4) ny -= (minH - nh); nh = minH; }
                SetWindowSize(nw, nh);
                if (g_resize_edge & 5) SetWindowPosition(nx, ny);
            } else { g_resizing = false; SetMouseCursor(MOUSE_CURSOR_DEFAULT); }
        }

        // ---- window move (drag empty top bar) ----
        if (!g_resizing && !g_maximized && !g_fullscreen && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)
            && mp.y < TBH && mp.x > openR.x + 70 && mp.x < aotR.x - 8) { g_moving = true; g_move_grab = mp; }
        if (g_moving) {
            if (IsMouseButtonDown(MOUSE_BUTTON_LEFT)) { Vector2 wp = GetWindowPosition(); SetWindowPosition((int)(wp.x + (mp.x - g_move_grab.x) * S), (int)(wp.y + (mp.y - g_move_grab.y) * S)); }
            else g_moving = false;
        }

        // ---- modal: quit-confirm / password / goto consume keys first ----
        if (g_confirm) {
            if (IsKeyPressed(KEY_ENTER)) confirm_do(0);
            if (IsKeyPressed(KEY_ESCAPE)) confirm_do(2);
        } else if (g_pw_active) {
            int ch; while ((ch = GetCharPressed())) { int n = (int)strlen(g_pw_buf); if (ch >= 32 && n < (int)sizeof g_pw_buf - 1) { g_pw_buf[n] = (char)ch; g_pw_buf[n + 1] = 0; } }
            if (IsKeyPressed(KEY_BACKSPACE)) { int n = (int)strlen(g_pw_buf); if (n) g_pw_buf[n - 1] = 0; }
            if (IsKeyPressed(KEY_ENTER)) open_path(g_pw_path, g_pw_buf);
            // giving up on the password drops the tab that was opened for the file
            if (IsKeyPressed(KEY_ESCAPE)) { g_pw_active = false; if (!g_have_doc && g_ndocs > 1) tab_close(g_active); }
        } else if (g_props) {
            if (IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_ENTER)) g_props = false;
            if (IsKeyPressed(KEY_D) && (IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL))) g_props = false;
        } else if (g_goto_active) {
            int ch; while ((ch = GetCharPressed())) { int n = (int)strlen(g_goto_buf); if (ch >= '0' && ch <= '9' && n < (int)sizeof g_goto_buf - 1) { g_goto_buf[n] = (char)ch; g_goto_buf[n + 1] = 0; } }
            if (IsKeyPressed(KEY_BACKSPACE)) { int n = (int)strlen(g_goto_buf); if (n) g_goto_buf[n - 1] = 0; }
            if (IsKeyPressed(KEY_ENTER)) { if (g_goto_buf[0]) { int pg = atoi(g_goto_buf) - 1; view_goto_page(&V, pg); } g_goto_active = false; }
            if (IsKeyPressed(KEY_ESCAPE)) g_goto_active = false;
        } else if (g_noteinput) {
            int ch; while ((ch = GetCharPressed())) { int n = (int)strlen(g_note_buf); if (ch >= 32 && n < (int)sizeof g_note_buf - 1) { g_note_buf[n] = (char)ch; g_note_buf[n + 1] = 0; } }
            if (IsKeyPressed(KEY_BACKSPACE)) { int n = (int)strlen(g_note_buf); if (n) g_note_buf[n - 1] = 0; }
            if (IsKeyPressed(KEY_ENTER)) {
                if (pdf_annot_note(P, g_note_page, (int)g_note_sx, (int)g_note_sy, (int)g_note_sw, (int)g_note_sh, V.rotate, g_note_dx, g_note_dy, g_note_buf)) { raster_invalidate(P, g_note_page); osd("Note added"); }
                g_noteinput = false;
            }
            if (IsKeyPressed(KEY_ESCAPE)) g_noteinput = false;
        } else if (g_forminput) {
            int ch; while ((ch = GetCharPressed())) { int n = (int)strlen(g_form_buf); if (ch >= 32 && n < (int)sizeof g_form_buf - 1) { g_form_buf[n] = (char)ch; g_form_buf[n + 1] = 0; } }
            if (IsKeyPressed(KEY_BACKSPACE)) { int n = (int)strlen(g_form_buf); if (n) g_form_buf[n - 1] = 0; }
            if (IsKeyPressed(KEY_ENTER)) { if (pdf_form_set_text(P, g_form_buf)) { raster_invalidate(P, g_form_page); osd("Field filled"); } g_forminput = false; }
            if (IsKeyPressed(KEY_ESCAPE)) g_forminput = false;
        } else if (g_search_focus) {
            int ch; while ((ch = GetCharPressed())) { int n = (int)strlen(g_search_query); if (ch >= 32 && n < (int)sizeof g_search_query - 1) { g_search_query[n] = (char)ch; g_search_query[n + 1] = 0; } }
            if (IsKeyPressed(KEY_BACKSPACE)) { int n = (int)strlen(g_search_query); if (n) g_search_query[n - 1] = 0; }
            if (IsKeyPressed(KEY_ENTER)) { if (pdf_search_count(P) > 0 && g_search_query[0]) search_goto(IsKeyDown(KEY_LEFT_SHIFT) ? -1 : 1); else run_search(); }
            if (IsKeyPressed(KEY_ESCAPE)) g_search_focus = false;
        } else {
            // ---- keyboard (viewer) ----
            bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
            if (ctrl && IsKeyPressed(KEY_O)) open_dialog();
            if (ctrl && IsKeyPressed(KEY_W)) request_close();
            if (ctrl && IsKeyPressed(KEY_F)) act_find();
            if (ctrl && IsKeyPressed(KEY_C)) copy_selection();
            if (ctrl && IsKeyPressed(KEY_D)) act_props();
            if (ctrl && IsKeyPressed(KEY_TAB)) act_cycle_tab((IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT)) ? -1 : 1);
            if (!ctrl && IsKeyPressed(KEY_N)) act_cycle_tone();
            if (IsKeyPressed(KEY_F3)) search_goto(IsKeyDown(KEY_LEFT_SHIFT) ? -1 : 1);
            if (IsKeyPressed(KEY_V)) act_set_tool(TOOL_SELECT);
            if (IsKeyPressed(KEY_H)) act_set_tool(TOOL_HAND);
            if (ctrl && IsKeyPressed(KEY_S)) act_save(IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT));
            if (ctrl && IsKeyPressed(KEY_P)) act_print();
            if (ctrl && IsKeyPressed(KEY_Z)) act_undo();
            if (ctrl && (IsKeyPressed(KEY_EQUAL) || IsKeyPressed(KEY_KP_ADD)))      act_zoom(1.15f);
            if (ctrl && (IsKeyPressed(KEY_MINUS) || IsKeyPressed(KEY_KP_SUBTRACT))) act_zoom(1 / 1.15f);
            if (ctrl && IsKeyPressed(KEY_ZERO)) act_fit(FIT_PAGE);
            if (ctrl && IsKeyPressed(KEY_ONE))  act_actual_size();
            if (ctrl && IsKeyPressed(KEY_TWO))  act_fit(FIT_WIDTH);
            if (ctrl && IsKeyPressed(KEY_L))    toggle_fullscreen();
            if (IsKeyPressed(KEY_F11)) toggle_fullscreen();
            if (!ctrl && IsKeyPressed(KEY_O)) act_toggle_panel(PANEL_OUTLINE);
            if (!ctrl && IsKeyPressed(KEY_T)) act_toggle_panel(PANEL_THUMBS);
            if (IsKeyPressed(KEY_PAGE_DOWN)) { if (ctrl) act_cycle_tab(1);  else view_goto_page(&V, view_current_page(&V) + 1); }
            if (IsKeyPressed(KEY_PAGE_UP))   { if (ctrl) act_cycle_tab(-1); else view_goto_page(&V, view_current_page(&V) - 1); }
            if (IsKeyPressed(KEY_HOME)) view_goto_page(&V, 0);
            if (IsKeyPressed(KEY_END))  view_goto_page(&V, pdf_page_count(P) - 1);
            if (IsKeyDown(KEY_DOWN))  view_scroll_by(&V, 0,  900 * GetFrameTime());
            if (IsKeyDown(KEY_UP))    view_scroll_by(&V, 0, -900 * GetFrameTime());
            if (IsKeyPressed(KEY_SPACE)) view_scroll_by(&V, 0, canvasH * 0.9f);
            if (IsKeyPressed(KEY_ESCAPE)) { if (g_ctx) g_ctx = false; else if (g_panel != PANEL_NONE) g_panel = PANEL_NONE; else if (g_fullscreen) toggle_fullscreen(); }
        }

        // ---- mouse wheel: scroll, or Ctrl+wheel = zoom-to-cursor ----
        if (wheel != 0 && over_canvas && !g_pw_active) {
            bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
            if (ctrl) view_zoom_at(&V, wheel > 0 ? 1.12f : 1.0f / 1.12f, mp.x - canvasX, mp.y - canvasY);
            else if (IsKeyDown(KEY_LEFT_SHIFT)) view_scroll_by(&V, -wheel * 90, 0);
            else view_scroll_by(&V, 0, -wheel * 90);
        } else if (wheel != 0 && g_panel == PANEL_OUTLINE && CheckCollisionPointRec(mp, panelR)) {
            g_outline_scroll -= wheel * 48;
        } else if (wheel != 0 && g_panel == PANEL_THUMBS && CheckCollisionPointRec(mp, panelR)) {
            g_thumb_scroll -= wheel * 90;
        } else if (wheel != 0 && g_panel == PANEL_SEARCH && CheckCollisionPointRec(mp, panelR)) {
            g_results_scroll -= wheel * 60;
        }

        // ---- clicks on chrome ----
        bool consumed = false;
        // the properties card is modal — the next click anywhere dismisses it
        if (g_props && (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || IsMouseButtonPressed(MOUSE_BUTTON_RIGHT))) {
            g_props = false; consumed = true;
        }
        // ---- tab strip: click to switch, × or middle-click to close ----
        if (TABH > 0 && !consumed && !g_confirm && !g_pw_active) {
            for (int i = 0; i < g_ndocs; i++) {
                bool onTab = CheckCollisionPointRec(mp, tabR[i]);
                if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && CheckCollisionPointRec(mp, tabXR[i])) { request_close_tab(i); consumed = true; break; }
                if (IsMouseButtonPressed(MOUSE_BUTTON_MIDDLE) && onTab) { request_close_tab(i); consumed = true; break; }
                if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && onTab) { tab_activate(i); consumed = true; break; }
            }
        }
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && !consumed && !g_resizing && !g_moving && !g_pw_active && !g_confirm) {
            if (CheckCollisionPointRec(mp, closeR)) { g_close_btn = true; consumed = true; }
            else if (CheckCollisionPointRec(mp, minR)) { MinimizeWindow(); consumed = true; }
            else if (CheckCollisionPointRec(mp, maxR)) { toggle_maximize(); consumed = true; }
            else if (CheckCollisionPointRec(mp, aotR)) { act_toggle_aot(); consumed = true; }
            else if (CheckCollisionPointRec(mp, openR)) { open_dialog(); consumed = true; }
            else if (g_have_doc && CheckCollisionPointRec(mp, prevR)) { view_goto_page(&V, view_current_page(&V) - 1); consumed = true; }
            else if (g_have_doc && CheckCollisionPointRec(mp, nextR)) { view_goto_page(&V, view_current_page(&V) + 1); consumed = true; }
            else if (g_have_doc && CheckCollisionPointRec(mp, pageR)) { g_goto_active = true; g_goto_buf[0] = 0; consumed = true; }
            else if (CheckCollisionPointRec(mp, zoutR)) { act_zoom(1 / 1.15f); consumed = true; }
            else if (CheckCollisionPointRec(mp, zinR))  { act_zoom(1.15f); consumed = true; }
            else if (CheckCollisionPointRec(mp, fwR))   { act_fit(FIT_WIDTH); consumed = true; }
            else if (CheckCollisionPointRec(mp, fpR))   { act_fit(FIT_PAGE); consumed = true; }
            else if (CheckCollisionPointRec(mp, rotR))  { act_rotate(); consumed = true; }
            else if (CheckCollisionPointRec(mp, modeR)) { act_set_mode((V.mode + 1) % 3); consumed = true; }
            else if (CheckCollisionPointRec(mp, outR))  { act_toggle_panel(PANEL_OUTLINE); consumed = true; }
            else if (CheckCollisionPointRec(mp, thmR))  { act_toggle_panel(PANEL_THUMBS); consumed = true; }
            else if (CheckCollisionPointRec(mp, srchR)) { act_toggle_panel(PANEL_SEARCH); consumed = true; }
            else if (CheckCollisionPointRec(mp, setR))  { act_toggle_panel(PANEL_SETTINGS); consumed = true; }
            else if (g_have_doc && CheckCollisionPointRec(mp, prtR)) { act_print(); consumed = true; }
            else if (CheckCollisionPointRec(mp, fullR)) { toggle_fullscreen(); consumed = true; }
        }
        // tool buttons (separate block so it doesn't break the else-if chain above)
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && !consumed && !g_resizing && !g_moving && !g_pw_active && !g_confirm) {
            for (int ti = 0; ti < 5; ti++) if (CheckCollisionPointRec(mp, toolBtns[ti])) { act_set_tool(ti); consumed = true; break; }
        }

        // ---- unsaved-changes confirmation modal ----
        Rectangle qcSaveR = { 0 }, qcDontR = { 0 }, qcCancR = { 0 };
        if (g_confirm) {
            float mwid = 470, mhh = 184, mx = (W - mwid) / 2, myy = (H - mhh) / 2, bh3 = 34, byy3 = myy + mhh - bh3 - 18;
            qcSaveR = (Rectangle){ mx + mwid - 18 - 100, byy3, 100, bh3 };
            qcDontR = (Rectangle){ qcSaveR.x - 10 - 120, byy3, 120, bh3 };
            qcCancR = (Rectangle){ qcDontR.x - 10 - 90, byy3, 90, bh3 };
            if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                if (CheckCollisionPointRec(mp, qcSaveR)) confirm_do(0);
                else if (CheckCollisionPointRec(mp, qcDontR)) confirm_do(1);
                else if (CheckCollisionPointRec(mp, qcCancR)) confirm_do(2);
                consumed = true;
            }
        }

        // ---- close request (button / Alt+F4 / OS) -> confirm if unsaved ----
        { bool sc = WindowShouldClose();
          bool osEdge = sc && !g_prev_sc; g_prev_sc = sc;
          bool altf4 = IsKeyPressed(KEY_F4) && (IsKeyDown(KEY_LEFT_ALT) || IsKeyDown(KEY_RIGHT_ALT));
          if ((g_close_btn || osEdge || altf4) && !g_confirm) { if (dirty_tab_count() > 0) { g_confirm = true; g_confirm_action = CONFIRM_QUIT; g_confirm_tab = -1; } else g_quit = true; }
          g_close_btn = false; }

        // ---- context menu interaction (open menu eats clicks) ----
        if (g_ctx) {
            int cn = (g_ctx_kind == 0) ? 5 : 1;
            float CW = 204, RH = 30, CPAD = 6, chh = cn * RH + 2 * CPAD;
            if (g_ctx_x + CW > W) g_ctx_x = W - CW - 4;
            if (g_ctx_y + chh > H) g_ctx_y -= chh;
            if (g_ctx_x < 4) g_ctx_x = 4; if (g_ctx_y < 4) g_ctx_y = 4;
            Rectangle ctxR = { g_ctx_x, g_ctx_y, CW, chh };
            if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) {
                int hit = CheckCollisionPointRec(mp, ctxR) ? (int)((mp.y - (g_ctx_y + CPAD)) / RH) : -1;
                if (hit >= 0 && hit < cn) {
                    if (g_ctx_kind == 0) {
                        if (hit == 0) copy_selection();
                        else if (hit == 1) { if (pdf_annot_markup(P, g_sel_page, g_sel_a, g_sel_b, MARKUP_HIGHLIGHT, g_markup_rgb)) { raster_invalidate(P, g_sel_page); osd("Highlighted"); g_has_sel = false; } }
                        else if (hit == 2) { if (pdf_annot_markup(P, g_sel_page, g_sel_a, g_sel_b, MARKUP_UNDERLINE, 0x2E6BE0)) { raster_invalidate(P, g_sel_page); osd("Underlined"); g_has_sel = false; } }
                        else if (hit == 3) { if (pdf_annot_markup(P, g_sel_page, g_sel_a, g_sel_b, MARKUP_STRIKEOUT, 0xD8402A)) { raster_invalidate(P, g_sel_page); osd("Struck out"); g_has_sel = false; } }
                        else if (hit == 4) { char sel[4096]; if (pdf_text_extract(P, g_sel_page, g_sel_a, g_sel_b, sel, sizeof sel) > 0) { snprintf(g_search_query, sizeof g_search_query, "%s", sel); g_panel = PANEL_SEARCH; run_search(); } }
                    } else if (hit == 0) { if (pdf_annot_delete(P, g_ctx_apage, g_ctx_aidx)) { raster_invalidate(P, g_ctx_apage); osd("Annotation deleted"); } }
                }
                g_ctx = false; consumed = true;
            }
        }
        if (IsMouseButtonPressed(MOUSE_BUTTON_RIGHT) && over_canvas && g_have_doc && !g_ctx && !g_confirm) {
            if (g_has_sel) { g_ctx = true; g_ctx_kind = 0; g_ctx_x = mp.x; g_ctx_y = mp.y; }
            else {
                Rectangle pr; int pg = page_at(canvasX, canvasY, mp, &pr);
                if (pg >= 0) { int ai = pdf_annot_at(P, pg, (int)pr.x, (int)pr.y, (int)pr.width, (int)pr.height, V.rotate, (int)mp.x, (int)mp.y);
                    if (ai >= 0) { g_ctx = true; g_ctx_kind = 1; g_ctx_apage = pg; g_ctx_aidx = ai; g_ctx_x = mp.x; g_ctx_y = mp.y; } }
            }
        }

        // ---- middle-mouse pan (always available) ----
        static Vector2 g_mid_last;
        if (IsMouseButtonPressed(MOUSE_BUTTON_MIDDLE)) g_mid_last = mp;
        if (IsMouseButtonDown(MOUSE_BUTTON_MIDDLE) && over_canvas) { view_scroll_by(&V, g_mid_last.x - mp.x, g_mid_last.y - mp.y); g_mid_last = mp; }

        // ---- canvas left press (select / highlight / ink / note / pan / link) ----
        bool text_tool = (g_tool == TOOL_SELECT || g_tool == TOOL_HIGHLIGHT);
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && over_canvas && !consumed && g_have_doc && !g_ctx && !g_confirm) {
            g_press_in_canvas = true; g_press_pos = mp; g_pan_last = mp; g_panning = false; g_selecting = false; g_has_sel = false; g_inking = false;
            Rectangle pr; int pg = page_at(canvasX, canvasY, mp, &pr);
            if (text_tool && pg >= 0) {
                int idx = pdf_text_index_near(P, pg, (int)pr.x, (int)pr.y, (int)pr.width, (int)pr.height, V.rotate, (int)mp.x, (int)mp.y);
                if (idx >= 0) { g_selecting = true; g_sel_page = pg; g_sel_a = g_sel_b = idx; }
            } else if (g_tool == TOOL_INK && pg >= 0) {
                g_inking = true; g_ink_page = pg; g_ink_pts[0] = mp.x; g_ink_pts[1] = mp.y; g_ink_n = 1;
            } else if (g_tool == TOOL_NOTE && pg >= 0) {
                g_noteinput = true; g_note_buf[0] = 0; g_note_page = pg;
                g_note_sx = pr.x; g_note_sy = pr.y; g_note_sw = pr.width; g_note_sh = pr.height;
                g_note_dx = (int)mp.x; g_note_dy = (int)mp.y; g_press_in_canvas = false;
            }
        }
        if (g_press_in_canvas && IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
            bool moved = (fabsf(mp.x - g_press_pos.x) + fabsf(mp.y - g_press_pos.y)) > 4;
            if (g_selecting) {
                float sx, sy, sw, sh;
                if (view_page_rect(&V, g_sel_page, &sx, &sy, &sw, &sh)) {
                    int idx = pdf_text_index_near(P, g_sel_page, (int)(canvasX + sx), (int)(canvasY + sy), (int)sw, (int)sh, V.rotate, (int)mp.x, (int)mp.y);
                    if (idx >= 0 && idx != g_sel_a) { g_sel_b = idx; g_has_sel = true; }
                }
                SetMouseCursor(MOUSE_CURSOR_IBEAM);
            } else if (g_inking) {
                float lx = g_ink_pts[(g_ink_n - 1) * 2], ly = g_ink_pts[(g_ink_n - 1) * 2 + 1];
                if (g_ink_n < INK_MAX && fabsf(mp.x - lx) + fabsf(mp.y - ly) > 1.5f) { g_ink_pts[g_ink_n * 2] = mp.x; g_ink_pts[g_ink_n * 2 + 1] = mp.y; g_ink_n++; }
            } else if (g_tool == TOOL_HAND) {
                if (!g_panning && moved) g_panning = true;
                if (g_panning) { view_scroll_by(&V, g_pan_last.x - mp.x, g_pan_last.y - mp.y); g_pan_last = mp; SetMouseCursor(MOUSE_CURSOR_RESIZE_ALL); }
            }
        }
        if (IsMouseButtonReleased(MOUSE_BUTTON_LEFT) && g_press_in_canvas) {
            if (g_selecting && g_has_sel && g_tool == TOOL_HIGHLIGHT) {
                if (pdf_annot_markup(P, g_sel_page, g_sel_a, g_sel_b, MARKUP_HIGHLIGHT, g_markup_rgb)) { raster_invalidate(P, g_sel_page); osd("Highlighted"); }
                g_has_sel = false;
            } else if (g_inking) {
                if (g_ink_n >= 2) { float sx, sy, sw, sh; if (view_page_rect(&V, g_ink_page, &sx, &sy, &sw, &sh) && pdf_annot_ink(P, g_ink_page, g_ink_pts, g_ink_n, (int)(canvasX + sx), (int)(canvasY + sy), (int)sw, (int)sh, V.rotate, g_ink_rgb, 2.5f)) { raster_invalidate(P, g_ink_page); osd("Ink added"); } }
                g_inking = false; g_ink_n = 0;
            } else if (!g_panning && !g_has_sel && g_tool != TOOL_INK) {
                Rectangle pr; int pg = page_at(canvasX, canvasY, mp, &pr);
                if (pg >= 0) {
                    int handled = 0;
                    if (pdf_has_forms(P) && (g_tool == TOOL_SELECT || g_tool == TOOL_HAND)) {
                        char fv[1024]; int ft = pdf_form_field_at(P, pg, (int)pr.x, (int)pr.y, (int)pr.width, (int)pr.height, V.rotate, (int)mp.x, (int)mp.y, fv, sizeof fv);
                        if (ft == PDF_FIELD_TEXT) { pdf_form_click(P, pg, (int)pr.x, (int)pr.y, (int)pr.width, (int)pr.height, V.rotate, (int)mp.x, (int)mp.y); g_forminput = true; snprintf(g_form_buf, sizeof g_form_buf, "%s", fv); g_form_page = pg; g_form_dx = (int)mp.x; g_form_dy = (int)mp.y; handled = 1; }
                        else if (ft == PDF_FIELD_BUTTON) { pdf_form_click(P, pg, (int)pr.x, (int)pr.y, (int)pr.width, (int)pr.height, V.rotate, (int)mp.x, (int)mp.y); raster_invalidate(P, pg); osd("Field updated"); handled = 1; }
                    }
                    if (!handled) {
                        if (now - last_click_t < 0.32) { toggle_fullscreen(); last_click_t = -1; }
                        else { last_click_t = now; PdfLink lk; if (pdf_link_at(P, pg, (int)pr.x, (int)pr.y, (int)pr.width, (int)pr.height, V.rotate, (int)mp.x, (int)mp.y, &lk) && lk.valid) { if (lk.is_uri) { os_open_url(lk.uri); osd("Opening link…"); } else if (lk.dest_page >= 0) view_goto_page(&V, lk.dest_page); } }
                    }
                }
            }
            g_press_in_canvas = false; g_panning = false; g_selecting = false;
        }
        // idle canvas cursor cue
        { bool near_edge = (mp.x <= 6 || mp.x >= W - 6 || mp.y <= 6 || mp.y >= H - 6);
          if (over_canvas && !near_edge && !g_resizing && !g_panning && !g_moving && !IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
              int cur = MOUSE_CURSOR_IBEAM;
              if (g_tool == TOOL_HAND) cur = MOUSE_CURSOR_POINTING_HAND;
              else if (g_tool == TOOL_INK || g_tool == TOOL_NOTE) cur = MOUSE_CURSOR_CROSSHAIR;
              SetMouseCursor(cur);
          } }

        // ---- layout + raster requests ----
        view_layout(&V, canvasW, canvasH);
        int curPage = g_have_doc ? view_current_page(&V) : 0;
        raster_begin_frame();
        int rq_lo = 0, rq_hi = -1;   // pages the canvas asked for this frame
        if (g_have_doc) {
            int f, l; view_visible(&V, &f, &l);
            int lo = f - 1, hi = l + 1;
            if (lo < 0) lo = 0; if (hi >= pdf_page_count(P)) hi = pdf_page_count(P) - 1;
            rq_lo = lo; rq_hi = hi;
            for (int i = lo; i <= hi; i++) {
                float sx, sy, sw, sh; if (!view_page_rect(&V, i, &sx, &sy, &sw, &sh)) continue;
                int rw = (int)(sw * S * OVERSAMPLE), rh = (int)(sh * S * OVERSAMPLE);
                int mx = rw > rh ? rw : rh; if (mx > RENDER_CAP) { float k = RENDER_CAP / (float)mx; rw = (int)(rw * k); rh = (int)(rh * k); }
                if (rw < 1) rw = 1; if (rh < 1) rh = 1;
                raster_request(P, i, rw, rh, V.rotate, abs(i - curPage));
            }
        }

        // ---- incremental search ----
        if (g_searching) {
            if (pdf_search_step(P, 6)) {
                g_searching = false;
                int cnt = pdf_search_count(P);
                if (cnt > 0 && g_search_cur < 0) search_goto(1);
                snips_build();
                osd("%d match%s", cnt, cnt == 1 ? "" : "es");
            }
        } else if (g_panel == PANEL_SEARCH && g_have_doc && g_search_query[0] && snips_stale()) {
            snips_build();   // results survive a tab switch; their snippets don't
        }

        // ====== DRAW ======
        if (g_shot) {
            if (shot_rt.texture.width != GetScreenWidth() || shot_rt.texture.height != GetScreenHeight()) {
                if (shot_rt.id) UnloadRenderTexture(shot_rt);
                shot_rt = LoadRenderTexture(GetScreenWidth(), GetScreenHeight());
            }
            BeginTextureMode(shot_rt);
        } else BeginDrawing();
        ClearBackground(BG1);
        rlPushMatrix();
        rlScalef(S, S, 1.0f);

        // ---- page canvas ----
        gx_scissor((Rectangle){ 0, canvasY, canvasW, canvasH });
        if (!g_have_doc) {
            gx_grad_v((Rectangle){ 0, canvasY, canvasW, canvasH }, BG0, BG1);
            rr((Rectangle){ canvasW / 2 - 50, canvasY + canvasH / 2 - 86, 100, 116 }, 0.18f, ACCENT);
            rr((Rectangle){ canvasW / 2 - 28, canvasY + canvasH / 2 - 60, 56, 12 }, 0.5f, BG1);
            rr((Rectangle){ canvasW / 2 - 28, canvasY + canvasH / 2 - 36, 56, 10 }, 0.5f, BG1);
            rr((Rectangle){ canvasW / 2 - 28, canvasY + canvasH / 2 - 14, 34, 10 }, 0.5f, BG1);
            const char *t1 = "Drop a PDF to begin";
            Vector2 m1 = gx_measure(fBig, t1, 40, 0.3f);
            gx_text(fBig, t1, (Vector2){ (canvasW - m1.x) / 2, canvasY + canvasH / 2 + 50 }, 40, 0.3f, TXT);
            const char *t2 = "or press Ctrl+O / the + button to open";
            Vector2 m2 = gx_measure(fSmall, t2, 19, 0.3f);
            gx_text(fSmall, t2, (Vector2){ (canvasW - m2.x) / 2, canvasY + canvasH / 2 + 102 }, 19, 0.3f, MUT);
        } else {
            int f, l; view_visible(&V, &f, &l);
            for (int i = f; i <= l; i++) {
                float sx, sy, sw, sh; if (!view_page_rect(&V, i, &sx, &sy, &sw, &sh)) continue;
                Rectangle r = { canvasX + sx, canvasY + sy, sw, sh };
                { float x1 = roundf((r.x + r.width) * S) / S, y1 = roundf((r.y + r.height) * S) / S;   // whole device pixels: no smeared page edge
                  r.x = roundf(r.x * S) / S; r.y = roundf(r.y * S) / S; r.width = x1 - r.x; r.height = y1 - r.y; }
                if (CFG.page_shadow) gx_shadow(r, 2, 22, 0, 6, alpha(BLACK, 120));
                Texture2D *t = raster_get(P, i);
                if (t) DrawTexturePro(*t, (Rectangle){ 0, 0, (float)t->width, (float)t->height }, r, (Vector2){ 0, 0 }, 0, WHITE);
                else { gx_rect(r, PAGEBG); char pn[16]; snprintf(pn, sizeof pn, "%d", i + 1); Vector2 mw = gx_measure(fSmall, pn, 20, 0); gx_text(fSmall, pn, (Vector2){ r.x + r.width / 2 - mw.x / 2, r.y + r.height / 2 }, 20, 0, alpha(MUT, 120)); }
                // search match highlights (matches are page-sorted)
                int scnt = pdf_search_count(P);
                if (scnt > 0) {
                    PdfDRect hr[64];
                    for (int mI = 0; mI < scnt; mI++) {
                        int mpg; if (!pdf_search_get(P, mI, &mpg, NULL, NULL)) continue;
                        if (mpg < i) continue; if (mpg > i) break;
                        int nr = pdf_search_match_rects(P, mI, (int)r.x, (int)r.y, (int)r.width, (int)r.height, V.rotate, hr, 64);
                        Color hc = (mI == g_search_cur) ? (Color){ 255, 150, 40, 165 } : (Color){ 255, 219, 70, 95 };
                        for (int k = 0; k < nr; k++) gx_rect((Rectangle){ hr[k].x, hr[k].y, hr[k].w, hr[k].h }, hc);
                    }
                }
                // text selection highlight
                if (g_has_sel && g_sel_page == i) {
                    PdfDRect sr[256];
                    int nr = pdf_text_sel_rects(P, i, g_sel_a, g_sel_b, (int)r.x, (int)r.y, (int)r.width, (int)r.height, V.rotate, sr, 256);
                    for (int k = 0; k < nr; k++) gx_rect((Rectangle){ sr[k].x, sr[k].y, sr[k].w, sr[k].h }, (Color){ 80, 150, 235, 95 });
                }
            }
            // in-progress ink stroke
            if (g_inking && g_ink_n >= 2) {
                Color ic = { (unsigned char)((g_ink_rgb >> 16) & 0xff), (unsigned char)((g_ink_rgb >> 8) & 0xff), (unsigned char)(g_ink_rgb & 0xff), 255 };
                for (int k = 1; k < g_ink_n; k++) gx_line_round((Vector2){ g_ink_pts[(k - 1) * 2], g_ink_pts[(k - 1) * 2 + 1] }, (Vector2){ g_ink_pts[k * 2], g_ink_pts[k * 2 + 1] }, 2.5f, ic);
            }
        }
        gx_scissor_end();

        // ---- top bar ----
        gx_grad_v((Rectangle){ 0, 0, W, (int)TBH + 18 }, alpha(BG1, 235), alpha(BG1, 0));
        gx_rect((Rectangle){ 0, 0, W, TBH }, alpha(BG1, 220));
        gx_text(fUI, "pidi", (Vector2){ openR.x + 38, 11 }, 24, 1.5f, ACCENT);
        if (g_have_doc) { char tt[600]; bool dty = pdf_is_dirty(P); snprintf(tt, sizeof tt, "%s%s", pdf_title(P), dty ? "  • unsaved" : ""); draw_fit(fSmall, tt, (Vector2){ openR.x + 110, 15 }, 18, 0.2f, dty ? alpha(ACCENT, 220) : MUT, aotR.x - 20 - (openR.x + 110)); }
        { Rectangle tb[5] = { openR, aotR, minR, maxR, closeR };
          for (int i = 0; i < 5; i++) if (CheckCollisionPointRec(mp, tb[i]))
              gx_rrect((Rectangle){ tb[i].x - 3, tb[i].y - 3, tb[i].width + 6, tb[i].height + 6 }, 7, i == 4 ? (Color){ 226, 72, 64, 235 } : alpha(WHITE, 20)); }
        // open +
        Color co = CheckCollisionPointRec(mp, openR) ? TXT : MUT;
        gx_arc(openR.x + 13, openR.y + 13, 9, 11, 0, 360, co);
        gx_line_round((Vector2){ openR.x + 13, openR.y + 8 }, (Vector2){ openR.x + 13, openR.y + 18 }, IT, co);
        gx_line_round((Vector2){ openR.x + 8, openR.y + 13 }, (Vector2){ openR.x + 18, openR.y + 13 }, IT, co);
        // aot pin
        Color cp = g_aot ? ACCENT : (CheckCollisionPointRec(mp, aotR) ? TXT : MUT);
        gx_line_round((Vector2){ aotR.x + 5, aotR.y + 17 }, (Vector2){ aotR.x + 21, aotR.y + 17 }, IT, cp);
        gx_line_round((Vector2){ aotR.x + 13, aotR.y + 7 }, (Vector2){ aotR.x + 13, aotR.y + 17 }, IT, cp);
        gx_circle(aotR.x + 13, aotR.y + 7, 3, cp);
        // min / max / close
        Color cmn = CheckCollisionPointRec(mp, minR) ? TXT : MUT;
        gx_line_round((Vector2){ minR.x + 6, minR.y + 15 }, (Vector2){ minR.x + 20, minR.y + 15 }, IT, cmn);
        Color cmx = CheckCollisionPointRec(mp, maxR) ? TXT : MUT;
        if (g_maximized) {   // restore: two offset squares
            gx_rrect_line((Rectangle){ maxR.x + 9, maxR.y + 6, 11, 11 }, 1, 1.5f, alpha(cmx, 150));
            gx_rrect_box((Rectangle){ maxR.x + 6, maxR.y + 9, 11, 11 }, 1, alpha(BG1, 255), 1.5f, cmx);
        } else gx_rrect_line((Rectangle){ maxR.x + 6, maxR.y + 6, 14, 14 }, 1, 1.5f, cmx);
        Color ccl = CheckCollisionPointRec(mp, closeR) ? WHITE : MUT;
        gx_line_round((Vector2){ closeR.x + 7, closeR.y + 7 }, (Vector2){ closeR.x + 19, closeR.y + 19 }, 1.8f, ccl);
        gx_line_round((Vector2){ closeR.x + 19, closeR.y + 7 }, (Vector2){ closeR.x + 7, closeR.y + 19 }, 1.8f, ccl);

        // ---- tab strip ----
        if (TABH > 0) {
            gx_rect((Rectangle){ 0, TBH, W, TABH }, alpha(BG1, 220));
            gx_rect((Rectangle){ 0, (int)(TBH + TABH) - 1, W, 1 }, alpha(WHITE, 12));
            for (int i = 0; i < g_ndocs; i++) {
                Rectangle t = tabR[i];
                bool act = (i == g_active), hov = CheckCollisionPointRec(mp, t);
                bool dty = g_docs[i].open && pdf_is_dirty(g_docs[i].pdf);
                if (act)      rr(t, 0.28f, alpha(ACCENT, 34));
                else if (hov) rr(t, 0.28f, alpha(WHITE, 12));
                if (act) rr((Rectangle){ t.x + 8, t.y + t.height - 3, t.width - 16, 2 }, 1, ACCENT);
                const char *nm = g_docs[i].open ? GetFileName(g_docs[i].path) : "Empty";
                float room = t.width - 22 - (dty ? 12 : 0);
                draw_fit(fSmall, nm, (Vector2){ t.x + 11, t.y + 5 }, 15, 0.1f, act ? TXT : MUT, room > 10 ? room : 10);
                if (dty) gx_circle(t.x + t.width - 30, t.y + t.height / 2, 3, ACCENT);
                // close ×, shown on the active tab or under the pointer
                if (act || hov) {
                    bool hx = CheckCollisionPointRec(mp, tabXR[i]);
                    Vector2 c0 = { tabXR[i].x + 8, tabXR[i].y + 8 };
                    Color xc = hx ? WARN : alpha(MUT, 190);
                    if (hx) gx_circle(c0.x, c0.y, 8, alpha(WHITE, 16));
                    ic_cross(c0.x, c0.y, 4, 1.6f, xc);
                }
            }
        }

        // ---- bottom bar ----
        gx_grad_v((Rectangle){ 0, H - BBH - 16, W, 16 }, alpha(BG1, 0), alpha(BG1, 235));
        gx_rect((Rectangle){ 0, H - BBH, W, BBH }, alpha(BG1, 235));
        { Rectangle bb[17] = { prevR, nextR, zoutR, zinR, fwR, fpR, rotR, selR, handR, hlR, inkR, noteRb, outR, thmR, srchR, setR, fullR };   // hover plates
          for (int i = 0; i < 17; i++) if (bb[i].width > 0 && (g_have_doc || i >= 12) && CheckCollisionPointRec(mp, bb[i])) gx_rrect(bb[i], 8, alpha(WHITE, 16));
          if (prtR.width > 0 && CheckCollisionPointRec(mp, prtR)) gx_rrect(prtR, 8, alpha(WHITE, 16)); }
        if (g_have_doc) {
            int npages = pdf_page_count(P);
            ic_chev_left(prevR.x + 16, prevR.y + 16, 8, CheckCollisionPointRec(mp, prevR) ? TXT : MUT);
            ic_chev_right(nextR.x + 16, nextR.y + 16, 8, CheckCollisionPointRec(mp, nextR) ? TXT : MUT);
            char pg[32];
            if (g_goto_active) snprintf(pg, sizeof pg, "%s|", g_goto_buf);
            else snprintf(pg, sizeof pg, "%d / %d", curPage + 1, npages);
            bool ph = CheckCollisionPointRec(mp, pageR) || g_goto_active;
            rr(pageR, 0.4f, ph ? alpha(ACCENT, 40) : alpha(BG0, 180));
            text_center(fSmall, pg, pageR, 17, 0.3f, ph ? ACCENT : TXT);
            // zoom
            ic_zoom_out(zoutR.x + 16, zoutR.y + 16, 9, CheckCollisionPointRec(mp, zoutR) ? TXT : MUT);
            char zb[16]; snprintf(zb, sizeof zb, "%d%%", (int)(V.zoom * 100 + 0.5f));
            text_center(fSmall, zb, zpctR, 16, 0.3f, MUT);
            ic_zoom_in(zinR.x + 16, zinR.y + 16, 9, CheckCollisionPointRec(mp, zinR) ? TXT : MUT);
            if (fwR.width > 0) ic_fit_width(fwR.x + 16, fwR.y + 16, 9, V.fit == FIT_WIDTH ? ACCENT : (CheckCollisionPointRec(mp, fwR) ? TXT : MUT));
            if (fpR.width > 0) ic_fit_page(fpR.x + 16, fpR.y + 16, 9, V.fit == FIT_PAGE ? ACCENT : (CheckCollisionPointRec(mp, fpR) ? TXT : MUT));
            if (rotR.width > 0) ic_rotate(rotR.x + 16, rotR.y + 16, 9, CheckCollisionPointRec(mp, rotR) ? TXT : MUT);
            // mode toggle
            bool mh = CheckCollisionPointRec(mp, modeR);
            if (modeR.width > 0) rr_line(modeR, 0.4f, mh ? ACCENT : alpha(MUT, 120));
            const char *mn = V.mode == 0 ? "1 page" : V.mode == 1 ? "scroll" : "2-up";
            if (modeR.width > 0) text_center(fSmall, mn, modeR, 15, 0.2f, mh ? ACCENT : MUT);
            // tool buttons (select / hand / highlight / pen / note)
            void (*ticons[5])(float, float, float, Color) = { ic_ibeam, ic_hand, ic_marker, ic_pen, ic_note };
            for (int ti = 0; ti < 5; ti++) {
                Rectangle tr2 = toolBtns[ti]; if (tr2.width <= 0) continue; bool act = (g_tool == ti), hv = CheckCollisionPointRec(mp, tr2);
                if (act) gx_rrect(tr2, 8, alpha(ACCENT, 40));
                ticons[ti](tr2.x + 15, tr2.y + 16, 9, act ? ACCENT : (hv ? TXT : MUT));
            }
        }
        ic_list(outR.x + 16, outR.y + 16, 9, g_panel == PANEL_OUTLINE ? ACCENT : (CheckCollisionPointRec(mp, outR) ? TXT : MUT));
        ic_grid(thmR.x + 16, thmR.y + 16, 9, g_panel == PANEL_THUMBS ? ACCENT : (CheckCollisionPointRec(mp, thmR) ? TXT : MUT));
        ic_magnifier(srchR.x + 16, srchR.y + 16, 10, g_panel == PANEL_SEARCH ? ACCENT : (CheckCollisionPointRec(mp, srchR) ? TXT : MUT));
        ic_gear(setR.x + 16, setR.y + 16, 9, g_panel == PANEL_SETTINGS ? ACCENT : (CheckCollisionPointRec(mp, setR) ? TXT : MUT));
        if (g_have_doc) ic_print(prtR.x + 16, prtR.y + 16, 9, CheckCollisionPointRec(mp, prtR) ? TXT : MUT);
        ic_full(fullR.x + 16, fullR.y + 16, 9, CheckCollisionPointRec(mp, fullR) ? TXT : MUT);

        // ---- right panel ----
        if (panel_open) {
            gx_rect(panelR, PANELC);
            gx_rect((Rectangle){ panelR.x, panelR.y, 1, panelR.height }, alpha(WHITE, 18));
            float px = panelR.x + 16, py = panelR.y + 14, iw = panelR.width - 30;
            const char *titles[] = { "", "OUTLINE", "THUMBNAILS", "SEARCH", "SETTINGS" };
            gx_text(fSmall, titles[g_panel], (Vector2){ px, py }, 15, 2.5f, ACCENT);
            py += 34;
            gx_scissor((Rectangle){ panelR.x, py, panelR.width, panelR.y + panelR.height - py });
            if (g_panel == PANEL_OUTLINE) {
                if (g_outline_n == 0) gx_text(fSmall, "No outline in this PDF", (Vector2){ px, py + 6 }, 17, 0.2f, MUT);
                float y = py - g_outline_scroll;
                for (int i = 0; i < g_outline_n; i++) {
                    float rh = 30; Rectangle row = { panelR.x + 4, y, panelR.width - 8, rh - 2 };
                    if (y + rh > py - 2 && y < panelR.y + panelR.height) {
                        bool hov = CheckCollisionPointRec(mp, row) && CheckCollisionPointRec(mp, panelR);
                        if (hov) rr(row, 0.3f, alpha(WHITE, 14));
                        bool cur = (g_outline[i].page == curPage);
                        draw_fit(fSmall, g_outline[i].title, (Vector2){ px + g_outline[i].level * 14, y + 6 }, 16, 0.1f, cur ? ACCENT : alpha(TXT, 220), iw - g_outline[i].level * 14);
                        if (hov && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && g_outline[i].page >= 0) { view_goto_page(&V, g_outline[i].page); consumed = true; }
                    }
                    y += rh;
                }
                float maxsc = g_outline_n * 30 - (panelR.y + panelR.height - py);
                g_outline_scroll = clampf(g_outline_scroll, 0, maxsc > 0 ? maxsc : 0);
            } else if (g_panel == PANEL_THUMBS) {
                int n = pdf_page_count(P);
                float tw = panelR.width - 40, y = py - g_thumb_scroll;
                for (int i = 0; i < n; i++) {
                    float pw, ph; pdf_page_size(P, i, &pw, &ph);
                    float th = tw * (ph / (pw > 0 ? pw : 1));
                    if (th > 280) th = 280;
                    Rectangle tr = { panelR.x + (panelR.width - tw) / 2, y, tw, th };
                    if (y + th > py - 4 && y < panelR.y + panelR.height) {
                        bool hov = CheckCollisionPointRec(mp, tr) && CheckCollisionPointRec(mp, panelR);
                        if (i == curPage) gx_rrect_line((Rectangle){ tr.x - 3, tr.y - 3, tr.width + 6, tr.height + 6 }, 0, 2, ACCENT);
                        // request + draw a small raster for the thumb
                        // A page the canvas is already showing shares its (sharper) raster;
                        // asking for a second size would make the two requests fight.
                        int rw = (int)(tw * S), rh = (int)(th * S);
                        if (i < rq_lo || i > rq_hi) raster_request(P, i, rw, rh, V.rotate, 500 + abs(i - curPage));
                        Texture2D *t = raster_get(P, i);
                        if (t) DrawTexturePro(*t, (Rectangle){ 0, 0, (float)t->width, (float)t->height }, tr, (Vector2){ 0, 0 }, 0, WHITE);
                        else gx_rect(tr, PAGEBG);
                        char pn[16]; snprintf(pn, sizeof pn, "%d", i + 1);
                        gx_text(fSmall, pn, (Vector2){ tr.x + 4, tr.y + th + 2 }, 13, 0.2f, hov ? TXT : MUT);
                        if (hov && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) { view_goto_page(&V, i); consumed = true; }
                    }
                    y += th + 26;
                }
                float total = 0; for (int i = 0; i < n; i++) { float pw, ph; pdf_page_size(P, i, &pw, &ph); float th = tw * (ph / (pw > 0 ? pw : 1)); if (th > 280) th = 280; total += th + 26; }
                float maxsc = total - (panelR.y + panelR.height - py);
                g_thumb_scroll = clampf(g_thumb_scroll, 0, maxsc > 0 ? maxsc : 0);
            } else if (g_panel == PANEL_SEARCH) {
                Rectangle fld = { px, py, iw, 32 };
                bool fh = CheckCollisionPointRec(mp, fld) && CheckCollisionPointRec(mp, panelR);
                bool hasq = g_search_query[0] != 0;
                Rectangle clrR = { fld.x + fld.width - 28, fld.y + 4, 24, 24 };
                rr(fld, 0.3f, BG1);
                rr_line(fld, 0.3f, g_search_focus ? alpha(ACCENT, 160) : alpha(MUT, 90));
                if (!hasq && !g_search_focus) gx_text(fSmall, "Find in document…", (Vector2){ fld.x + 10, fld.y + 8 }, 16, 0.2f, alpha(MUT, 150));
                else { char shown[300]; snprintf(shown, sizeof shown, "%s%s", g_search_query, g_search_focus ? "|" : ""); draw_fit(fSmall, shown, (Vector2){ fld.x + 10, fld.y + 8 }, 16, 0.2f, TXT, hasq ? iw - 40 : iw - 16); }
                // clear (×) button
                bool overClr = false;
                if (hasq) {
                    overClr = CheckCollisionPointRec(mp, clrR) && CheckCollisionPointRec(mp, panelR);
                    Vector2 c0 = { clrR.x + 12, clrR.y + 12 }; Color cc = overClr ? TXT : alpha(MUT, 180);
                    ic_cross(c0.x, c0.y, 5, 1.6f, cc);
                    if (overClr && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) { g_search_query[0] = 0; pdf_search_clear(P); g_search_cur = -1; g_searching = false; g_search_focus = true; consumed = true; }
                }
                if (fh && !overClr && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) { g_search_focus = true; consumed = true; }
                py += 44;
                int cnt = pdf_search_count(P);
                char info[80];
                if (g_searching) snprintf(info, sizeof info, "Searching…  %d", cnt);
                else if (g_search_query[0]) snprintf(info, sizeof info, "%d match%s", cnt, cnt == 1 ? "" : "es");
                else snprintf(info, sizeof info, "Type and press Enter");
                gx_text(fSmall, info, (Vector2){ px, py + 4 }, 16, 0.2f, MUT);
                Rectangle pvR = { panelR.x + panelR.width - 90, py, 34, 28 }, nxR = { panelR.x + panelR.width - 48, py, 34, 28 };
                if (cnt > 0) {
                    rr_line(pvR, 0.4f, CheckCollisionPointRec(mp, pvR) ? ACCENT : alpha(MUT, 120));
                    rr_line(nxR, 0.4f, CheckCollisionPointRec(mp, nxR) ? ACCENT : alpha(MUT, 120));
                    ic_chev_left(pvR.x + 17, pvR.y + 14, 7, TXT); ic_chev_right(nxR.x + 17, nxR.y + 14, 7, TXT);
                    if (CheckCollisionPointRec(mp, pvR) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) { search_goto(-1); consumed = true; }
                    if (CheckCollisionPointRec(mp, nxR) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) { search_goto(1); consumed = true; }
                }
                if (g_search_cur >= 0) { char cc[40]; snprintf(cc, sizeof cc, "%d / %d", g_search_cur + 1, cnt); gx_text(fSmall, cc, (Vector2){ px, py + 34 }, 15, 0.2f, ACCENT); }
                py += 70;
                const char *opts[2] = { "Match case", "Whole word" }; bool ov[2] = { g_search_case, g_search_word };
                for (int oi = 0; oi < 2; oi++) {
                    float yy = py + oi * 34; Rectangle row = { px - 4, yy - 4, iw + 8, 30 };
                    bool hov = CheckCollisionPointRec(mp, row) && CheckCollisionPointRec(mp, panelR);
                    rr((Rectangle){ px, yy, 18, 18 }, 0.3f, ov[oi] ? ACCENT : TRK);
                    if (ov[oi]) { gx_line_round((Vector2){ px + 4.5f, yy + 9.5f }, (Vector2){ px + 7.8f, yy + 12.8f }, 1.8f, BG1);
                                  gx_line_round((Vector2){ px + 7.8f, yy + 12.8f }, (Vector2){ px + 13.5f, yy + 5.8f }, 1.8f, BG1); }
                    gx_text(fSmall, opts[oi], (Vector2){ px + 28, yy }, 15, 0.2f, TXT);
                    if (hov && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) { if (oi == 0) g_search_case = !g_search_case; else g_search_word = !g_search_word; run_search(); consumed = true; }
                }
                py += 76;
                // ---- results list: page number + a line of context per match ----
                gx_rect((Rectangle){ px, (int)py - 10, iw, 1 }, alpha(WHITE, 14));
                float listTop = py, listBot = panelR.y + panelR.height;
                const float RH = 46;
                if (g_snip_n == 0 && cnt > 0 && !g_searching)
                    gx_text(fSmall, "Collecting context…", (Vector2){ px, listTop + 6 }, 15, 0.2f, MUT);
                float ry = listTop - g_results_scroll;
                for (int i = 0; i < g_snip_n; i++) {
                    if (ry + RH > listTop - 2 && ry < listBot) {
                        Rectangle row = { panelR.x + 4, ry, panelR.width - 8, RH - 4 };
                        bool hov = CheckCollisionPointRec(mp, row) && CheckCollisionPointRec(mp, panelR);
                        bool cur = (i == g_search_cur);
                        if (cur)      rr(row, 0.2f, alpha(ACCENT, 30));
                        else if (hov) rr(row, 0.2f, alpha(WHITE, 12));
                        char pl[24]; snprintf(pl, sizeof pl, "p.%d", g_snip_page[i] + 1);
                        gx_text(fSmall, pl, (Vector2){ px, ry + 5 }, 13, 0.2f, cur ? ACCENT : alpha(MUT, 200));
                        draw_fit(fSmall, g_snip_txt[i], (Vector2){ px, ry + 21 }, 14, 0.1f, cur ? TXT : alpha(TXT, 200), iw);
                        if (hov && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                            g_search_cur = i;
                            int pg2; if (pdf_search_get(P, i, &pg2, NULL, NULL)) view_goto_page(&V, pg2);
                            consumed = true;
                        }
                    }
                    ry += RH;
                }
                float maxrs = g_snip_n * RH - (listBot - listTop);
                g_results_scroll = clampf(g_results_scroll, 0, maxrs > 0 ? maxrs : 0);
                if (g_snip_n >= SNIP_MAX)
                    gx_text(fSmall, "first 400 shown", (Vector2){ px, listBot - 18 }, 12, 0.2f, alpha(MUT, 170));
            } else if (g_panel == PANEL_SETTINGS) {
                const char *labels[4] = { "Always on top", "Page shadow", "Resume reading position", "Hisashi menubar" };
                bool st[4] = { g_aot, CFG.page_shadow, CFG.resume, CFG.hisashi_menubar };
                for (int i = 0; i < 4; i++) {
                    float yy = py + i * 44;
                    Rectangle row = { px - 4, yy - 4, iw + 8, 38 };
                    bool hov = CheckCollisionPointRec(mp, row) && CheckCollisionPointRec(mp, panelR);
                    if (hov) rr(row, 0.3f, alpha(WHITE, 10));
                    draw_fit(fSmall, labels[i], (Vector2){ px, yy + 4 }, 17, 0.2f, TXT, iw - 62);
                    draw_toggle(panelR.x + panelR.width - 16 - 44, yy + 1, st[i]);
                    if (hov && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                        if (i == 0) { g_aot = !g_aot; if (g_aot) SetWindowState(FLAG_WINDOW_TOPMOST); else ClearWindowState(FLAG_WINDOW_TOPMOST); }
                        else if (i == 1) CFG.page_shadow = !CFG.page_shadow;
                        else if (i == 2) CFG.resume = !CFG.resume;
                        else { CFG.hisashi_menubar = !CFG.hisashi_menubar; menubar_set_enabled(CFG.hisashi_menubar); }
                        consumed = true;
                    }
                    if (i == 3) {   // the menubar row carries a live status line
                        const char *status = !CFG.hisashi_menubar ? "off" : menubar_connected() ? "connected" : "waiting for Hisashi";
                        gx_text(fSmall, status, (Vector2){ px, yy + 24 }, 12, 0.2f, alpha(MUT, 200));
                    }
                }
                // ---- page tone ----
                float ty = py + 4 * 44 + 18;
                gx_text(fSmall, "PAGE TONE", (Vector2){ px, ty }, 13, 2.0f, ACCENT);
                ty += 24;
                float cw = (iw - 18) / 4;
                for (int t = 0; t < 4; t++) {
                    Rectangle chip = { px + t * (cw + 6), ty, cw, 28 };
                    bool sel = (CFG.page_tone == t), hov = CheckCollisionPointRec(mp, chip) && CheckCollisionPointRec(mp, panelR);
                    if (sel) rr(chip, 0.4f, alpha(ACCENT, 42));
                    rr_line(chip, 0.4f, sel ? ACCENT : alpha(MUT, hov ? 170 : 90));
                    const char *tn2 = tone_name(t);
                    text_center(fSmall, tn2, chip, 14, 0.2f, sel ? ACCENT : (hov ? TXT : MUT));
                    if (hov && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) { act_set_tone(t); consumed = true; }
                }
                gx_text(fSmall, "N cycles the tone", (Vector2){ px, ty + 34 }, 12, 0.2f, alpha(MUT, 190));
                // ---- document properties ----
                if (g_have_doc) {
                    Rectangle pb = { px, ty + 62, iw, 32 };
                    bool hov = CheckCollisionPointRec(mp, pb) && CheckCollisionPointRec(mp, panelR);
                    rr_line(pb, 0.35f, hov ? ACCENT : alpha(MUT, 110));
                    gx_text(fSmall, "Document properties", (Vector2){ pb.x + 12, pb.y + 8 }, 15, 0.2f, hov ? ACCENT : TXT);
                    gx_text(fSmall, "Ctrl+D", (Vector2){ pb.x + pb.width - 54, pb.y + 9 }, 13, 0.2f, alpha(MUT, 180));
                    if (hov && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) { act_props(); consumed = true; }
                }
                gx_text(fSmall, "pidi v" PIDI_VERSION "  ·  PDFium + raylib", (Vector2){ px, panelR.y + panelR.height - 30 }, 14, 0.2f, alpha(MUT, 200));
            }
            gx_scissor_end();
        }

        // ---- OSD toast ----
        if (now < g_osd_until) {
            float k = clampf((float)((g_osd_until - now) / 0.4), 0, 1);
            Vector2 mw = gx_measure(fUI, g_osd, 22, 0.3f);
            float ox = (canvasW - mw.x) / 2, oy = H - BBH - 64;
            rr((Rectangle){ ox - 18, oy - 9, mw.x + 36, 42 }, 0.5f, alpha(BG1, (unsigned char)(200 * k)));
            gx_text(fUI, g_osd, (Vector2){ ox, oy }, 22, 0.3f, alpha(TXT, (unsigned char)(255 * k)));
        }
        // ---- corner note ----
        if (now < g_note_until) {
            float k = clampf((float)((g_note_until - now) / 0.5), 0, 1);
            Vector2 mw = gx_measure(fSmall, g_note, 17, 0.2f);
            float bw = mw.x + 38, bh = 46;
            float nx = (panel_open ? panelR.x : (float)W) - bw - 16, ny = topH + 14;
            rr((Rectangle){ nx, ny, bw, bh }, 0.3f, alpha(BG0, (unsigned char)(240 * k)));
            rr((Rectangle){ nx, ny + 8, 4, bh - 16 }, 1, alpha(ACCENT, (unsigned char)(255 * k)));
            draw_fit(fSmall, g_note, (Vector2){ nx + 16, ny + (bh - mw.y) / 2 }, 17, 0.2f, alpha(TXT, (unsigned char)(255 * k)), bw - 28);
        }

        // ---- context menu ----
        if (g_ctx) {
            const char *selItems[5] = { "Copy", "Highlight", "Underline", "Strike out", "Search selection" };
            const char *annItems[1] = { "Delete annotation" };
            int cn = (g_ctx_kind == 0) ? 5 : 1;
            const char **items = (g_ctx_kind == 0) ? selItems : annItems;
            float CW = 204, RH = 30, CPAD = 6, chh = cn * RH + 2 * CPAD;
            Rectangle ctxR = { g_ctx_x, g_ctx_y, CW, chh };
            card(ctxR, 10, alpha(WHITE, 30));
            for (int i = 0; i < cn; i++) {
                Rectangle row = { ctxR.x + 4, ctxR.y + CPAD + i * RH, CW - 8, RH };
                bool hv = CheckCollisionPointRec(mp, row);
                if (hv) rr(row, 0.3f, alpha(WHITE, 16));
                Color tc = (g_ctx_kind == 1) ? WARN : (hv ? ACCENT : TXT);
                gx_text(fSmall, items[i], (Vector2){ row.x + 14, row.y + 7 }, 16, 0.2f, tc);
            }
        }

        // ---- sticky-note entry ----
        if (g_noteinput) {
            float bw = 320, bh = 122, bx = clampf((float)g_note_dx, 8, W - bw - 8), byy = clampf((float)g_note_dy, TBH + 8, H - bh - 8);
            card((Rectangle){ bx, byy, bw, bh }, 12, alpha(ACCENT, 110));
            gx_text(fUI, "Sticky note", (Vector2){ bx + 16, byy + 12 }, 18, 0.3f, ACCENT);
            Rectangle fld = { bx + 16, byy + 44, bw - 32, 34 };
            rr(fld, 0.3f, BG1);
            char shown[300]; snprintf(shown, sizeof shown, "%s|", g_note_buf);
            draw_fit(fSmall, shown, (Vector2){ fld.x + 10, fld.y + 8 }, 16, 0.2f, TXT, fld.width - 16);
            gx_text(fSmall, "Enter = add     Esc = cancel", (Vector2){ bx + 16, byy + 90 }, 13, 0.2f, MUT);
        }

        // ---- form-field entry ----
        if (g_forminput) {
            float bw = 360, bh = 122, bx = clampf((float)g_form_dx, 8, W - bw - 8), byy = clampf((float)g_form_dy, TBH + 8, H - bh - 8);
            card((Rectangle){ bx, byy, bw, bh }, 12, alpha(ACCENT, 110));
            gx_text(fUI, "Form field", (Vector2){ bx + 16, byy + 12 }, 18, 0.3f, ACCENT);
            Rectangle fld = { bx + 16, byy + 44, bw - 32, 34 };
            rr(fld, 0.3f, BG1);
            char shown[1100]; snprintf(shown, sizeof shown, "%s|", g_form_buf);
            draw_fit(fSmall, shown, (Vector2){ fld.x + 10, fld.y + 8 }, 16, 0.2f, TXT, fld.width - 16);
            gx_text(fSmall, "Enter = fill     Esc = cancel", (Vector2){ bx + 16, byy + 90 }, 13, 0.2f, MUT);
        }

        // ---- password modal ----
        if (g_pw_active) {
            gx_rect((Rectangle){ 0, 0, W, H }, alpha(BLACK, 150));
            float mwid = 420, mh = 170, mx = (W - mwid) / 2, myy = (H - mh) / 2;
            card((Rectangle){ mx, myy, mwid, mh }, 14, alpha(WHITE, 30));
            gx_text(fUI, "Password required", (Vector2){ mx + 26, myy + 22 }, 22, 0.3f, TXT);
            gx_text(fSmall, "This PDF is encrypted. Enter the password:", (Vector2){ mx + 26, myy + 58 }, 16, 0.2f, MUT);
            Rectangle fld = { mx + 26, myy + 88, mwid - 52, 34 };
            rr(fld, 0.3f, BG1);
            rr_line(fld, 0.3f, alpha(ACCENT, 120));
            char masked[130]; int pn = (int)strlen(g_pw_buf); for (int i = 0; i < pn && i < 128; i++) masked[i] = '*'; masked[pn < 128 ? pn : 128] = 0;
            char shown[140]; snprintf(shown, sizeof shown, "%s|", masked);
            gx_text(fSmall, shown, (Vector2){ fld.x + 10, fld.y + 7 }, 18, 0.2f, TXT);
            gx_text(fSmall, "Enter = unlock      Esc = cancel", (Vector2){ mx + 26, myy + 134 }, 14, 0.2f, MUT);
        }

        // ---- document properties ----
        if (g_props && g_have_doc) {
            gx_rect((Rectangle){ 0, 0, W, H }, alpha(BLACK, 150));
            const PdfInfo *pi = &g_pinfo;
            const char *lab[16]; char val[16][400]; int rn = 0;
            #define PROW(l, ...) do { if (rn < 16) { lab[rn] = (l); snprintf(val[rn], sizeof val[rn], __VA_ARGS__); rn++; } } while (0)
            PROW("Title", "%.300s", pi->title);
            if (pi->author[0])   PROW("Author",   "%.300s", pi->author);
            if (pi->subject[0])  PROW("Subject",  "%.300s", pi->subject);
            if (pi->keywords[0]) PROW("Keywords", "%.300s", pi->keywords);
            if (pi->created[0])  PROW("Created",  "%.60s", pi->created);
            if (pi->modified[0]) PROW("Modified", "%.60s", pi->modified);
            PROW("Pages", "%d", pi->pages);
            PROW("Page size", "%.0f \xC3\x97 %.0f pt   ·   %.1f \xC3\x97 %.1f in",
                 pi->page_w, pi->page_h, pi->page_w / 72.0f, pi->page_h / 72.0f);
            if (pi->version) PROW("PDF version", "%d.%d", pi->version / 10, pi->version % 10);
            PROW("File size", "%.1f KB", pi->bytes / 1024.0);
            if (pi->creator[0])  PROW("Creator",  "%.300s", pi->creator);
            if (pi->producer[0]) PROW("Producer", "%.300s", pi->producer);
            PROW("Security", "%s", pi->encrypted ? "Encrypted" : "None");
            if (pi->has_forms) PROW("Forms", "Fillable AcroForm");
            if (pi->tagged)    PROW("Tagged", "Yes (accessible structure)");
            PROW("File", "%.360s", g_file);
            #undef PROW

            const float rowh = 26, labw = 116;
            float cwid = W - 120; if (cwid > 620) cwid = 620; if (cwid < 360) cwid = 360;
            float chh = 74 + rn * rowh + 30;
            float cx = (W - cwid) / 2, cy = (H - chh) / 2; if (cy < 12) cy = 12;
            card((Rectangle){ cx, cy, cwid, chh }, 14, alpha(WHITE, 30));
            gx_text(fUI, "Document properties", (Vector2){ cx + 26, cy + 22 }, 22, 0.3f, TXT);
            gx_rect((Rectangle){ cx + 26, cy + 58, cwid - 52, 1 }, alpha(WHITE, 16));
            for (int i = 0; i < rn; i++) {
                float ry2 = cy + 74 + i * rowh;
                gx_text(fSmall, lab[i], (Vector2){ cx + 26, ry2 }, 15, 0.2f, alpha(MUT, 220));
                draw_fit(fSmall, val[i], (Vector2){ cx + 26 + labw, ry2 }, 15, 0.2f, TXT, cwid - 52 - labw);
            }
            gx_text(fSmall, "Esc or click to close", (Vector2){ cx + 26, cy + chh - 26 }, 13, 0.2f, alpha(MUT, 190));
        }

        // ---- unsaved-changes modal ----
        if (g_confirm) {
            gx_rect((Rectangle){ 0, 0, W, H }, alpha(BLACK, 150));
            float mwid = 470, mhh = 184, mx = (W - mwid) / 2, myy = (H - mhh) / 2;
            card((Rectangle){ mx, myy, mwid, mhh }, 14, alpha(WHITE, 30));
            gx_text(fUI, "Unsaved changes", (Vector2){ mx + 26, myy + 24 }, 24, 0.3f, TXT);
            int ndirty = dirty_tab_count();
            bool closing = (g_confirm_action == CONFIRM_CLOSE);
            const char *q = closing ? "Save changes before closing this tab?" : "Save changes before quitting?";
            draw_fit(fSmall, q, (Vector2){ mx + 26, myy + 60 }, 16, 0.2f, MUT, mwid - 52);
            char who[700];
            if (closing) {
                int ct = (g_confirm_tab >= 0 && g_confirm_tab < g_ndocs) ? g_confirm_tab : g_active;
                snprintf(who, sizeof who, "%s", GetFileName(g_docs[ct].path));
            } else if (ndirty > 1) {
                snprintf(who, sizeof who, "%d documents have unsaved edits", ndirty);
            } else {
                who[0] = 0;
                for (int i = 0; i < g_ndocs; i++)
                    if (g_docs[i].open && pdf_is_dirty(g_docs[i].pdf)) { snprintf(who, sizeof who, "%s", GetFileName(g_docs[i].path)); break; }
            }
            draw_fit(fSmall, who, (Vector2){ mx + 26, myy + 86 }, 16, 0.2f, alpha(TXT, 210), mwid - 52);
            bool hs = CheckCollisionPointRec(mp, qcSaveR), hd = CheckCollisionPointRec(mp, qcDontR), hc = CheckCollisionPointRec(mp, qcCancR);
            Color warn = WARN;
            const char *saveLbl = (!closing && ndirty > 1) ? "Save all" : "Save";
            rr(qcSaveR, 0.4f, hs ? ACCENT : alpha(ACCENT, 185));
            text_center(fSmall, saveLbl, qcSaveR, 17, 0.2f, BG1);
            rr_line(qcDontR, 0.4f, hd ? warn : alpha(MUT, 130));
            text_center(fSmall, "Don't save", qcDontR, 16, 0.2f, hd ? warn : TXT);
            rr_line(qcCancR, 0.4f, hc ? ACCENT : alpha(MUT, 130));
            text_center(fSmall, "Cancel", qcCancR, 16, 0.2f, hc ? ACCENT : TXT);
        }

        rlPopMatrix();
        if (g_shot) {
            EndTextureMode();
            if (frame + 1 == shot_frame) {
                Image si = LoadImageFromTexture(shot_rt.texture);
                ImageFlipVertical(&si);
                ImageFormat(&si, PIXELFORMAT_UNCOMPRESSED_R8G8B8);   // the target's alpha is blend residue, not coverage
                ExportImage(si, getenv("PIDI_SHOT_OUT") ? getenv("PIDI_SHOT_OUT") : "pidi_shot.png");
                UnloadImage(si);
            }
            BeginDrawing(); ClearBackground(BLACK); EndDrawing();   // keeps the frame clock and event pump going
        } else EndDrawing();
        frame++;
        if (shot_frame > 0 && frame == shot_frame + 3) break;
    }

    // persist + cleanup
    CFG.always_on_top = g_aot; CFG.layout_mode = V.mode; CFG.fit_mode = V.fit;
    for (int i = 0; i < g_ndocs; i++) doc_remember_pos(&g_docs[i]);   // every tab, not just the active one
    if (!g_maximized && !g_fullscreen) { Vector2 wp = GetWindowPosition(); CFG.win_x = (int)wp.x; CFG.win_y = (int)wp.y; CFG.win_w = GetScreenWidth(); CFG.win_h = GetScreenHeight(); CFG.has_win = true; }
    if (!g_shot) config_save(&CFG);

    menubar_shutdown();
    raster_shutdown();
    for (int i = 0; i < g_ndocs; i++) {
        pdf_destroy(g_docs[i].pdf); g_docs[i].pdf = NULL;
        view_free(&g_docs[i].view);
        free(g_docs[i].pw); free(g_docs[i].ph); g_docs[i].pw = g_docs[i].ph = NULL;
    }
    pdf_global_shutdown();
    if (shot_rt.id) UnloadRenderTexture(shot_rt);
    gx_shutdown();
    CloseWindow();
    return 0;
}
