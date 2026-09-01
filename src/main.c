// pidi — a resizable, native PDF reader in the visual style of tivi/Timp.
// raylib for the window/UI/GPU; PDFium (pdf.c) for parse/render/text/search/forms.
// Borderless + resizable, warm-dark + gold, page canvas with async rasterised
// pages, outline/thumbnail/search panels, multi-mode layout, and Adobe-like keys.
#include "raylib.h"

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

#define PIDI_VERSION "0.2.2"
#define OVERSAMPLE 2.0f
#define RENDER_CAP 3200

// ---------- palette (tivi warm dark + gold) ----------
static const Color BG0    = {  18,  16,  13, 255 };
static const Color BG1    = {   8,   7,   5, 255 };
static const Color PANELC = {  24,  21,  17, 244 };
static const Color TXT    = { 236, 227, 207, 255 };
static const Color MUT    = { 150, 139, 114, 255 };
static const Color TRK    = {  60,  54,  42, 255 };
static const Color ACCENT = { 201, 164,  90, 255 };
static const Color PAGEBG = { 250, 248, 244, 255 };

static Font fBig, fUI, fSmall;

// ---------- helpers ----------
static Color alpha(Color c, unsigned char a) { c.a = a; return c; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static void scircle(float cx, float cy, float r, Color c) {
    int segs = (int)(r * 4.0f); if (segs < 48) segs = 48; if (segs > 256) segs = 256;
    DrawCircleSector((Vector2){ cx, cy }, r, 0, 360, segs, c);
}

static void draw_fit(Font f, const char *txt, Vector2 pos, float size, float sp, Color c, float maxw) {
    char buf[1024]; snprintf(buf, sizeof buf, "%s", txt);
    if (MeasureTextEx(f, buf, size, sp).x <= maxw) { DrawTextEx(f, buf, pos, size, sp, c); return; }
    for (int n = (int)strlen(buf); n > 1; n--) {
        buf[n - 1] = 0; char tmp[1032]; snprintf(tmp, sizeof tmp, "%s…", buf);
        if (MeasureTextEx(f, tmp, size, sp).x <= maxw) { DrawTextEx(f, tmp, pos, size, sp, c); return; }
    }
}

static float IT = 2.0f;   // icon stroke thickness

// ---------- vector icons ----------
static void ic_chev_left(float cx, float cy, float r, Color c) {
    DrawLineEx((Vector2){ cx + r * 0.4f, cy - r }, (Vector2){ cx - r * 0.4f, cy }, IT, c);
    DrawLineEx((Vector2){ cx - r * 0.4f, cy }, (Vector2){ cx + r * 0.4f, cy + r }, IT, c);
}
static void ic_chev_right(float cx, float cy, float r, Color c) {
    DrawLineEx((Vector2){ cx - r * 0.4f, cy - r }, (Vector2){ cx + r * 0.4f, cy }, IT, c);
    DrawLineEx((Vector2){ cx + r * 0.4f, cy }, (Vector2){ cx - r * 0.4f, cy + r }, IT, c);
}
static void ic_magnifier(float cx, float cy, float r, Color c) {
    DrawRing((Vector2){ cx - r * 0.2f, cy - r * 0.2f }, r * 0.55f, r * 0.55f + IT, 0, 360, 32, c);
    DrawLineEx((Vector2){ cx + r * 0.25f, cy + r * 0.25f }, (Vector2){ cx + r * 0.8f, cy + r * 0.8f }, IT + 0.4f, c);
}
static void ic_zoom_in(float cx, float cy, float r, Color c) {
    ic_magnifier(cx, cy, r, c);
    DrawLineEx((Vector2){ cx - r * 0.45f, cy - r * 0.2f }, (Vector2){ cx + r * 0.05f, cy - r * 0.2f }, IT, c);
    DrawLineEx((Vector2){ cx - r * 0.2f, cy - r * 0.45f }, (Vector2){ cx - r * 0.2f, cy + r * 0.05f }, IT, c);
}
static void ic_zoom_out(float cx, float cy, float r, Color c) {
    ic_magnifier(cx, cy, r, c);
    DrawLineEx((Vector2){ cx - r * 0.45f, cy - r * 0.2f }, (Vector2){ cx + r * 0.05f, cy - r * 0.2f }, IT, c);
}
static void ic_fit_width(float cx, float cy, float r, Color c) {
    DrawRectangleLinesEx((Rectangle){ cx - r, cy - r * 0.7f, 2 * r, r * 1.4f }, IT, alpha(c, 150));
    DrawLineEx((Vector2){ cx - r * 0.55f, cy }, (Vector2){ cx + r * 0.55f, cy }, IT, c);
    DrawTriangle((Vector2){ cx - r * 0.85f, cy }, (Vector2){ cx - r * 0.5f, cy - r * 0.3f }, (Vector2){ cx - r * 0.5f, cy + r * 0.3f }, c);
    DrawTriangle((Vector2){ cx + r * 0.85f, cy }, (Vector2){ cx + r * 0.5f, cy + r * 0.3f }, (Vector2){ cx + r * 0.5f, cy - r * 0.3f }, c);
}
static void ic_fit_page(float cx, float cy, float r, Color c) {
    DrawRectangleLinesEx((Rectangle){ cx - r * 0.72f, cy - r, r * 1.44f, 2 * r }, IT, alpha(c, 150));
    float k = r * 0.4f;
    DrawLineEx((Vector2){ cx - r * 0.4f, cy - r * 0.62f }, (Vector2){ cx - r * 0.4f + k, cy - r * 0.62f }, IT, c);
    DrawLineEx((Vector2){ cx + r * 0.4f, cy + r * 0.62f }, (Vector2){ cx + r * 0.4f - k, cy + r * 0.62f }, IT, c);
}
static void ic_rotate(float cx, float cy, float r, Color c) {
    DrawRing((Vector2){ cx, cy }, r * 0.7f, r * 0.7f + IT, -40, 210, 32, c);
    float a = -40 * DEG2RAD;
    Vector2 tip = { cx + cosf(a) * r * 0.7f, cy + sinf(a) * r * 0.7f };
    DrawTriangle((Vector2){ tip.x + r * 0.28f, tip.y }, (Vector2){ tip.x - r * 0.18f, tip.y - r * 0.28f }, (Vector2){ tip.x - r * 0.05f, tip.y + r * 0.3f }, c);
}
static void ic_list(float cx, float cy, float r, Color c) {
    for (int i = 0; i < 3; i++) {
        float yy = cy - r * 0.7f + i * r * 0.7f;
        DrawCircleV((Vector2){ cx - r * 0.86f, yy }, r * 0.13f, c);
        DrawLineEx((Vector2){ cx - r * 0.5f, yy }, (Vector2){ cx + r, yy }, IT, c);
    }
}
static void ic_grid(float cx, float cy, float r, Color c) {
    float s = r * 0.7f;
    for (int a = 0; a < 2; a++) for (int b = 0; b < 2; b++)
        DrawRectangleLinesEx((Rectangle){ cx - r + a * (s + r * 0.3f), cy - r + b * (s + r * 0.3f), s, s }, IT, c);
}
static void ic_gear(float cx, float cy, float r, Color c) {
    for (int k = 0; k < 8; k++) {
        float a = k * (PI / 4.0f);
        DrawLineEx((Vector2){ cx + cosf(a) * r * 0.5f, cy + sinf(a) * r * 0.5f },
                   (Vector2){ cx + cosf(a) * r * 1.02f, cy + sinf(a) * r * 1.02f }, r * 0.4f, c);
    }
    DrawRing((Vector2){ cx, cy }, r * 0.32f, r * 0.72f, 0, 360, 36, c);
}
static void ic_full(float cx, float cy, float r, Color c) {
    float k = r * 0.6f;
    DrawLineEx((Vector2){ cx - r, cy - r }, (Vector2){ cx - r + k, cy - r }, IT, c);
    DrawLineEx((Vector2){ cx - r, cy - r }, (Vector2){ cx - r, cy - r + k }, IT, c);
    DrawLineEx((Vector2){ cx + r, cy - r }, (Vector2){ cx + r - k, cy - r }, IT, c);
    DrawLineEx((Vector2){ cx + r, cy - r }, (Vector2){ cx + r, cy - r + k }, IT, c);
    DrawLineEx((Vector2){ cx - r, cy + r }, (Vector2){ cx - r + k, cy + r }, IT, c);
    DrawLineEx((Vector2){ cx - r, cy + r }, (Vector2){ cx - r, cy + r - k }, IT, c);
    DrawLineEx((Vector2){ cx + r, cy + r }, (Vector2){ cx + r - k, cy + r }, IT, c);
    DrawLineEx((Vector2){ cx + r, cy + r }, (Vector2){ cx + r, cy + r - k }, IT, c);
}
static void ic_ibeam(float cx, float cy, float r, Color c) {   // select tool (text caret)
    DrawLineEx((Vector2){ cx, cy - r }, (Vector2){ cx, cy + r }, IT, c);
    DrawLineEx((Vector2){ cx - r * 0.4f, cy - r }, (Vector2){ cx + r * 0.4f, cy - r }, IT, c);
    DrawLineEx((Vector2){ cx - r * 0.4f, cy + r }, (Vector2){ cx + r * 0.4f, cy + r }, IT, c);
}
static void ic_hand(float cx, float cy, float r, Color c) {    // hand / pan tool
    DrawRectangleRounded((Rectangle){ cx - r * 0.6f, cy - r * 0.1f, r * 1.2f, r * 1.0f }, 0.5f, 8, c);
    for (int i = 0; i < 4; i++) DrawRectangleRounded((Rectangle){ cx - r * 0.6f + i * r * 0.38f, cy - r * 0.7f, r * 0.26f, r * 0.7f }, 0.7f, 4, c);
    DrawRectangleRounded((Rectangle){ cx - r * 0.95f, cy - r * 0.1f, r * 0.3f, r * 0.7f }, 0.7f, 4, c); // thumb
}
static void ic_marker(float cx, float cy, float r, Color c) {  // highlighter
    DrawRectangleRounded((Rectangle){ cx - r * 0.2f, cy - r, r * 0.8f, r * 1.3f }, 0.3f, 6, c);
    DrawTriangle((Vector2){ cx - r * 0.2f, cy + r * 0.3f }, (Vector2){ cx - r, cy + r }, (Vector2){ cx + r * 0.1f, cy + r * 0.55f }, c);
    DrawLineEx((Vector2){ cx - r, cy + r }, (Vector2){ cx + r * 0.1f, cy + r }, IT + 1.0f, alpha(c, 150));
}
static void ic_pen(float cx, float cy, float r, Color c) {     // ink / pen
    DrawLineEx((Vector2){ cx - r * 0.8f, cy + r * 0.8f }, (Vector2){ cx + r * 0.6f, cy - r * 0.6f }, IT + 1.2f, c);
    DrawTriangle((Vector2){ cx - r, cy + r }, (Vector2){ cx - r * 0.8f, cy + r * 0.3f }, (Vector2){ cx - r * 0.3f, cy + r }, c);
}
static void ic_note(float cx, float cy, float r, Color c) {    // sticky note
    DrawRectangleRoundedLines((Rectangle){ cx - r, cy - r * 0.8f, r * 2, r * 1.6f }, 0.18f, 6, c);
    DrawLineEx((Vector2){ cx - r * 0.5f, cy - r * 0.2f }, (Vector2){ cx + r * 0.5f, cy - r * 0.2f }, IT, c);
    DrawLineEx((Vector2){ cx - r * 0.5f, cy + r * 0.25f }, (Vector2){ cx + r * 0.2f, cy + r * 0.25f }, IT, c);
}
static void ic_print(float cx, float cy, float r, Color c) {   // printer
    DrawRectangleRoundedLines((Rectangle){ cx - r, cy - r * 0.35f, r * 2, r * 1.05f }, 0.25f, 6, c);
    DrawRectangleLinesEx((Rectangle){ cx - r * 0.6f, cy - r, r * 1.2f, r * 0.7f }, IT, c);
    DrawRectangleLinesEx((Rectangle){ cx - r * 0.6f, cy + r * 0.45f, r * 1.2f, r * 0.6f }, IT, c);
    DrawCircleV((Vector2){ cx + r * 0.6f, cy + r * 0.02f }, 1.6f, c);
}

// ---------- global state ----------
static Pdf   *P;
static View   V;
static Config CFG;

static char g_file[1024];
static bool g_have_doc;

enum { PANEL_NONE = 0, PANEL_OUTLINE, PANEL_THUMBS, PANEL_SEARCH, PANEL_SETTINGS };
static int g_panel = PANEL_NONE;

static PdfOutlineItem g_outline[2048];
static int  g_outline_n;
static float g_outline_scroll;
static float g_thumb_scroll;

static char   g_osd[160]; static double g_osd_until;
static char   g_note[192]; static double g_note_until;

// go-to-page input
static bool g_goto_active; static char g_goto_buf[16];
// password modal
static bool g_pw_active; static char g_pw_buf[128]; static char g_pw_path[1024];

// tools + text selection
enum { TOOL_SELECT = 0, TOOL_HAND = 1, TOOL_HIGHLIGHT = 2, TOOL_INK = 3, TOOL_NOTE = 4 };
static int  g_tool = TOOL_SELECT;
static bool g_selecting, g_has_sel; static int g_sel_page, g_sel_a, g_sel_b;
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

// search
static bool g_search_focus, g_searching; static char g_search_query[256];
static bool g_search_case, g_search_word; static int g_search_cur = -1;

// window / resize (borderless, as in tivi)
static bool g_fullscreen; static int g_fs_x, g_fs_y, g_fs_w, g_fs_h;
static bool g_maximized; static int g_rs_x, g_rs_y, g_rs_w, g_rs_h;
static bool g_resizing; static int g_resize_edge; static float g_fixed_right, g_fixed_bottom;
static bool g_moving; static Vector2 g_move_grab;
static bool g_aot;

// unsaved-changes confirmation (before quitting OR opening another file)
enum { CONFIRM_QUIT = 0, CONFIRM_OPEN = 1, CONFIRM_CLOSE = 2 };
static bool g_quit, g_confirm, g_close_btn, g_prev_sc;
static int  g_confirm_action;
static char g_pending_path[1024];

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
static void run_search(void) {
    if (!g_have_doc) return;
    pdf_search_set(P, g_search_query, g_search_case, g_search_word);
    g_searching = (g_search_query[0] != 0);
    g_search_cur = -1;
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
    g_outline_scroll = 0;
}

static bool open_path(const char *path, const char *password) {
    int r = pdf_open(P, path, password);
    if (r == PDF_NEED_PASSWORD) {
        g_pw_active = true; g_pw_buf[0] = 0;
        snprintf(g_pw_path, sizeof g_pw_path, "%s", path);
        return false;
    }
    if (r != PDF_OK) { osd("Can't open: %s", pdf_error(P)); return false; }
    g_have_doc = true;
    snprintf(g_file, sizeof g_file, "%s", path);
    g_has_sel = false; g_selecting = false;
    g_searching = false; g_search_cur = -1; g_search_query[0] = 0; pdf_search_clear(P);
    raster_clear();
    // view borrows page-size arrays we own; rebuild them for the new document
    {
        static float *pw, *ph;
        int n = pdf_page_count(P);
        float *npw = (float *)malloc(sizeof(float) * (n > 0 ? n : 1));
        float *nph = (float *)malloc(sizeof(float) * (n > 0 ? n : 1));
        for (int i = 0; i < n; i++) pdf_page_size(P, i, &npw[i], &nph[i]);
        view_set_doc(&V, n, npw, nph);
        free(pw); free(ph); pw = npw; ph = nph;
    }
    V.mode = CFG.layout_mode; V.fit = CFG.fit_mode; V.dirty = true;
    refresh_outline();
    config_add_recent(&CFG, path);
    if (pdf_has_forms(P)) note("Fillable form — click a field to fill it");
    else note("Opened  %s", GetFileName(path));
    g_pw_active = false;
    return true;
}

// Close the current document (Ctrl+W / File > Close); the window stays open.
static void close_document(void) {
    if (!g_have_doc) return;
    pdf_close(P);
    g_have_doc = false; g_file[0] = 0;
    g_has_sel = false; g_selecting = false; g_inking = false; g_noteinput = false; g_forminput = false; g_ctx = false;
    g_searching = false; g_search_cur = -1; g_search_query[0] = 0;
    raster_clear();
    view_set_doc(&V, 0, NULL, NULL);
    refresh_outline();
    note("Closed");
}

// Close, but if the document has unsaved edits, ask first.
static void request_close(void) {
    if (!g_have_doc) return;
    if (pdf_is_dirty(P)) { g_confirm = true; g_confirm_action = CONFIRM_CLOSE; }
    else close_document();
}

// Open `path`, but if the current document has unsaved edits, ask first.
static void request_open(const char *path) {
    if (!path || !*path) return;
    if (g_have_doc && pdf_is_dirty(P)) {
        g_confirm = true; g_confirm_action = CONFIRM_OPEN;
        snprintf(g_pending_path, sizeof g_pending_path, "%s", path);
    } else open_path(path, NULL);
}

// Resolve the confirm modal. choice: 0 = save, 1 = discard, 2 = cancel.
static void confirm_do(int choice) {
    if (choice == 2) { g_confirm = false; return; }
    if (choice == 0 && !pdf_save(P, g_file)) { osd("Save failed"); return; }  // keep modal on failure
    if (choice == 0) osd("Saved");
    if (g_confirm_action == CONFIRM_QUIT) { g_quit = true; }
    else if (g_confirm_action == CONFIRM_CLOSE) { g_confirm = false; close_document(); }
    else { g_confirm = false; open_path(g_pending_path, NULL); }
}

static char g_pick[1024];
static void pick_cb(const char *path, void *ud) { (void)ud; if (!g_pick[0]) snprintf(g_pick, sizeof g_pick, "%s", path); }

static void open_dialog(void) {
    // single open for now (first file wins); multi-doc tabs come later
    g_pick[0] = 0;
    if (os_open_pdf_files(pick_cb, NULL) > 0 && g_pick[0]) request_open(g_pick);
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
static void act_undo(void)  { if (!g_have_doc) return; int pg = pdf_undo(P); if (pg >= 0) { raster_invalidate(pg); osd("Undo"); } else osd("Nothing to undo"); }
static void act_find(void)  { g_panel = PANEL_SEARCH; g_search_focus = true; }
static void act_toggle_panel(int panel) { g_panel = (g_panel == panel) ? PANEL_NONE : panel; }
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
        if (n >= 0 && n < CFG.recent_count) { char p[PIDI_PATH_CAP]; snprintf(p, sizeof p, "%s", CFG.recent[n]); request_open(p); }
        return;
    }
    bool doc = g_have_doc;
    #define IS(s) (strcmp(id, s) == 0)
    if      (IS("file.open"))       open_dialog();
    else if (IS("file.close"))      request_close();
    else if (IS("file.save"))       act_save(false);
    else if (IS("file.saveas"))     act_save(true);
    else if (IS("file.print"))      act_print();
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
"  --probe FILE     Print page count / title / page size (diagnostic)\n\n"
"View:\n"
"  Ctrl++ / Ctrl+-  Zoom in / out         Ctrl+0  Fit page\n"
"  Ctrl+1 Actual    Ctrl+2  Fit width     Ctrl+wheel  Zoom to cursor\n"
"  PageUp/Down Prev/next page   Home/End First/last   Arrows/Space Scroll\n"
"  Ctrl+L / F11 Fullscreen      O Outline  T Thumbnails  Esc Back\n\n"
"Read & annotate:\n"
"  Ctrl+F Find      F3 Next match         Ctrl+C  Copy selection\n"
"  V Select tool    H Hand tool           Tools: select/hand/highlight/pen/note\n"
"  Right-click a selection for Copy / Highlight / Underline / Strike / Search\n"
"  Click a form field to fill or toggle it\n"
"  Ctrl+S Save      Ctrl+Shift+S Save as  Ctrl+P  Print   Ctrl+W  Close\n\n"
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
    }

    if (!singleinst_acquire()) {
        bool sent = false;
        for (int i = 1; i < argn; i++) if (args[i][0] != '-' && singleinst_send_file(args[i])) sent = true;
        if (!sent) singleinst_send_focus();
        return 0;
    }
    singleinst_listen_start();

    config_load(&CFG);
    g_aot = CFG.always_on_top;
    menubar_init(PIDI_VERSION);
    menubar_set_enabled(CFG.hisashi_menubar);

    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_WINDOW_UNDECORATED | FLAG_MSAA_4X_HINT | FLAG_VSYNC_HINT);
    SetTraceLogLevel(LOG_WARNING);
    int initW = (CFG.has_win && CFG.win_w > 300) ? CFG.win_w : 1100;
    int initH = (CFG.has_win && CFG.win_h > 200) ? CFG.win_h : 800;
    InitWindow(initW, initH, "pidi");
    SetWindowMinSize(640, 480);
    SetTargetFPS(60);
    SetExitKey(0);

    void *hwnd = GetWindowHandle();
    os_round_window(hwnd, true);
    if (CFG.has_win) SetWindowPosition(CFG.win_x, CFG.win_y);
    if (g_aot) SetWindowState(FLAG_WINDOW_TOPMOST);

    // app/taskbar icon — gold rounded square + page mark
    {
        RenderTexture2D it = LoadRenderTexture(64, 64);
        BeginTextureMode(it); ClearBackground(BLANK);
        DrawRectangleRounded((Rectangle){ 6, 4, 52, 56 }, 0.25f, 16, ACCENT);
        DrawRectangleRounded((Rectangle){ 18, 16, 28, 8 }, 0.5f, 6, BG1);
        DrawRectangleRounded((Rectangle){ 18, 30, 28, 6 }, 0.5f, 6, BG1);
        DrawRectangleRounded((Rectangle){ 18, 42, 18, 6 }, 0.5f, 6, BG1);
        EndTextureMode();
        Image ico = LoadImageFromTexture(it.texture); ImageFlipVertical(&ico);
        SetWindowIcon(ico); UnloadImage(ico); UnloadRenderTexture(it);
    }

    // fonts (loaded large, drawn small + bilinear → crisp without an SS target)
    static int cps[680]; int cpc = 0;
    for (int c = 0x20; c <= 0x24F; c++) cps[cpc++] = c;
    static const int extra[] = { 0x2026, 0x2022, 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D };
    for (unsigned i = 0; i < sizeof extra / sizeof extra[0]; i++) cps[cpc++] = extra[i];
    fBig   = LoadFontEx("C:/Windows/Fonts/seguisb.ttf", 64, cps, cpc);
    fUI    = LoadFontEx("C:/Windows/Fonts/segoeui.ttf", 40, cps, cpc);
    fSmall = LoadFontEx("C:/Windows/Fonts/segoeui.ttf", 30, cps, cpc);
    if (fBig.texture.id == 0)   fBig = GetFontDefault();
    if (fUI.texture.id == 0)    fUI = GetFontDefault();
    if (fSmall.texture.id == 0) fSmall = GetFontDefault();
    SetTextureFilter(fBig.texture, TEXTURE_FILTER_BILINEAR);
    SetTextureFilter(fUI.texture, TEXTURE_FILTER_BILINEAR);
    SetTextureFilter(fSmall.texture, TEXTURE_FILTER_BILINEAR);

    pdf_global_init();
    P = pdf_create();
    view_init(&V);
    raster_init(P);

    // open files from argv
    for (int i = 1; i < argn; i++) if (args[i][0] != '-') { open_path(args[i], NULL); break; }

    int shot_frame = getenv("PIDI_SHOT") ? 90 : -1, frame = 0;
    double last_click_t = -1;
    // verification hook: PIDI_FIND=<text> runs a search on the opened doc
    { const char *tq = getenv("PIDI_FIND");
      if (tq && tq[0] && g_have_doc) { snprintf(g_search_query, sizeof g_search_query, "%s", tq); g_panel = PANEL_SEARCH; run_search(); } }
    { const char *tp = getenv("PIDI_PANEL");
      if (tp) { if (!strcmp(tp, "outline")) g_panel = PANEL_OUTLINE; else if (!strcmp(tp, "thumbs")) g_panel = PANEL_THUMBS; else if (!strcmp(tp, "settings")) g_panel = PANEL_SETTINGS; } }
    { const char *tc = getenv("PIDI_CTX");
      if (tc && g_have_doc) { g_sel_page = 0; g_sel_a = 70; g_sel_b = 210; g_has_sel = true; g_ctx = true; g_ctx_kind = 0; g_ctx_x = 360; g_ctx_y = 300; } }
    { const char *qc = getenv("PIDI_QC"); if (qc) { g_confirm = true; g_confirm_action = !strcmp(qc, "open") ? CONFIRM_OPEN : CONFIRM_QUIT; } }

    while (!g_quit) {
        double now = GetTime();
        int W = GetScreenWidth(), H = GetScreenHeight();
        Vector2 mp = GetMousePosition();
        float wheel = GetMouseWheelMove();

        // ---- forwarded files from a 2nd launch ----
        { char fwd[2048];
          while (singleinst_poll_file(fwd, sizeof fwd)) request_open(fwd);
          if (singleinst_poll_focus()) os_focus_window(hwnd); }

        // ---- Hisashi menubar: publish the current state, run any clicks ----
        { MenubarState ms = { 0 };
          ms.have_doc = g_have_doc; ms.can_undo = g_have_doc && pdf_can_undo(P); ms.has_sel = g_has_sel;
          ms.aot = g_aot; ms.page_shadow = CFG.page_shadow; ms.fullscreen = g_fullscreen; ms.maximized = g_maximized;
          ms.outline_open = g_panel == PANEL_OUTLINE; ms.thumbs_open = g_panel == PANEL_THUMBS;
          ms.layout_mode = V.mode; ms.fit_mode = V.fit; ms.tool = g_tool;
          ms.recent_count = CFG.recent_count;
          for (int i = 0; i < CFG.recent_count && i < PIDI_MAX_RECENT; i++) ms.recent[i] = CFG.recent[i];
          menubar_frame(&ms, menu_click); }

        // ---- drag & drop ----
        if (IsFileDropped()) {
            FilePathList d = LoadDroppedFiles();
            if (d.count > 0) request_open(d.paths[0]);
            UnloadDroppedFiles(d);
        }

        // ---- layout regions ----
        float TBH = 44, BBH = 60;
        bool panel_open = g_panel != PANEL_NONE;
        float panelW = panel_open ? (float)(W < 760 ? W - 80 : 330) : 0;
        float canvasX = 0, canvasY = TBH;
        float canvasW = W - panelW, canvasH = H - TBH - BBH;
        Rectangle panelR = { (float)W - panelW, TBH, panelW, (float)H - TBH - BBH };

        // top bar buttons
        Rectangle openR  = { 14, 9, 26, 26 };
        Rectangle closeR = { (float)W - 38, 10, 26, 26 };
        Rectangle maxR   = { (float)W - 72, 10, 26, 26 };
        Rectangle minR   = { (float)W - 106, 10, 26, 26 };
        Rectangle aotR   = { (float)W - 140, 10, 26, 26 };

        // bottom bar
        float by = (float)H - BBH / 2;
        Rectangle prevR = { 18, by - 16, 32, 32 };
        Rectangle pageR = { 56, by - 14, 96, 28 };     // page indicator (click → goto)
        Rectangle nextR = { 156, by - 16, 32, 32 };
        Rectangle zoutR = { 210, by - 16, 32, 32 };
        Rectangle zpctR = { 246, by - 14, 64, 28 };
        Rectangle zinR  = { 312, by - 16, 32, 32 };
        Rectangle fwR   = { 356, by - 16, 32, 32 };
        Rectangle fpR   = { 392, by - 16, 32, 32 };
        Rectangle rotR  = { 432, by - 16, 32, 32 };
        // right cluster
        float BS = 32, GAPB = 40, bx = (float)W - 18 - BS;
        Rectangle fullR = { bx, by - 16, BS, BS }; bx -= GAPB;
        Rectangle prtR  = { bx, by - 16, BS, BS }; bx -= GAPB;
        Rectangle setR  = { bx, by - 16, BS, BS }; bx -= GAPB;
        Rectangle srchR = { bx, by - 16, BS, BS }; bx -= GAPB;
        Rectangle thmR  = { bx, by - 16, BS, BS }; bx -= GAPB;
        Rectangle outR  = { bx, by - 16, BS, BS };
        float tbx = 476;
        Rectangle selR  = { tbx, by - 16, 30, 32 }; tbx += 34;
        Rectangle handR = { tbx, by - 16, 30, 32 }; tbx += 34;
        Rectangle hlR   = { tbx, by - 16, 30, 32 }; tbx += 34;
        Rectangle inkR  = { tbx, by - 16, 30, 32 }; tbx += 34;
        Rectangle noteRb = { tbx, by - 16, 30, 32 }; tbx += 40;
        Rectangle modeR = { tbx, by - 16, 64, 32 };     // layout-mode toggle
        Rectangle toolBtns[5] = { selR, handR, hlR, inkR, noteRb };

        bool over_canvas = mp.y > TBH && mp.y < H - BBH && mp.x < W - panelW;
        view_layout(&V, canvasW, canvasH);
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
                    Vector2 wp = GetWindowPosition(); g_fixed_right = wp.x + W; g_fixed_bottom = wp.y + H;
                }
            } else if (!over_canvas) SetMouseCursor(MOUSE_CURSOR_DEFAULT);
        }
        if (g_resizing) {
            if (IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
                Vector2 wp = GetWindowPosition();
                float gx = wp.x + mp.x, gy = wp.y + mp.y;
                int nx = (int)wp.x, ny = (int)wp.y, nw = W, nh = H;
                if (g_resize_edge & 2) nw = (int)mp.x;
                if (g_resize_edge & 8) nh = (int)mp.y;
                if (g_resize_edge & 1) { nx = (int)gx; nw = (int)(g_fixed_right - gx); }
                if (g_resize_edge & 4) { ny = (int)gy; nh = (int)(g_fixed_bottom - gy); }
                if (nw < 640) { if (g_resize_edge & 1) nx -= (640 - nw); nw = 640; }
                if (nh < 480) { if (g_resize_edge & 4) ny -= (480 - nh); nh = 480; }
                SetWindowSize(nw, nh);
                if (g_resize_edge & 5) SetWindowPosition(nx, ny);
            } else { g_resizing = false; SetMouseCursor(MOUSE_CURSOR_DEFAULT); }
        }

        // ---- window move (drag empty top bar) ----
        if (!g_resizing && !g_maximized && !g_fullscreen && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)
            && mp.y < TBH && mp.x > openR.x + 70 && mp.x < aotR.x - 8) { g_moving = true; g_move_grab = mp; }
        if (g_moving) {
            if (IsMouseButtonDown(MOUSE_BUTTON_LEFT)) { Vector2 wp = GetWindowPosition(); SetWindowPosition((int)(wp.x + mp.x - g_move_grab.x), (int)(wp.y + mp.y - g_move_grab.y)); }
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
            if (IsKeyPressed(KEY_ESCAPE)) g_pw_active = false;
        } else if (g_goto_active) {
            int ch; while ((ch = GetCharPressed())) { int n = (int)strlen(g_goto_buf); if (ch >= '0' && ch <= '9' && n < (int)sizeof g_goto_buf - 1) { g_goto_buf[n] = (char)ch; g_goto_buf[n + 1] = 0; } }
            if (IsKeyPressed(KEY_BACKSPACE)) { int n = (int)strlen(g_goto_buf); if (n) g_goto_buf[n - 1] = 0; }
            if (IsKeyPressed(KEY_ENTER)) { if (g_goto_buf[0]) { int pg = atoi(g_goto_buf) - 1; view_goto_page(&V, pg); } g_goto_active = false; }
            if (IsKeyPressed(KEY_ESCAPE)) g_goto_active = false;
        } else if (g_noteinput) {
            int ch; while ((ch = GetCharPressed())) { int n = (int)strlen(g_note_buf); if (ch >= 32 && n < (int)sizeof g_note_buf - 1) { g_note_buf[n] = (char)ch; g_note_buf[n + 1] = 0; } }
            if (IsKeyPressed(KEY_BACKSPACE)) { int n = (int)strlen(g_note_buf); if (n) g_note_buf[n - 1] = 0; }
            if (IsKeyPressed(KEY_ENTER)) {
                if (pdf_annot_note(P, g_note_page, (int)g_note_sx, (int)g_note_sy, (int)g_note_sw, (int)g_note_sh, V.rotate, g_note_dx, g_note_dy, g_note_buf)) { raster_invalidate(g_note_page); osd("Note added"); }
                g_noteinput = false;
            }
            if (IsKeyPressed(KEY_ESCAPE)) g_noteinput = false;
        } else if (g_forminput) {
            int ch; while ((ch = GetCharPressed())) { int n = (int)strlen(g_form_buf); if (ch >= 32 && n < (int)sizeof g_form_buf - 1) { g_form_buf[n] = (char)ch; g_form_buf[n + 1] = 0; } }
            if (IsKeyPressed(KEY_BACKSPACE)) { int n = (int)strlen(g_form_buf); if (n) g_form_buf[n - 1] = 0; }
            if (IsKeyPressed(KEY_ENTER)) { if (pdf_form_set_text(P, g_form_buf)) { raster_invalidate(g_form_page); osd("Field filled"); } g_forminput = false; }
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
            if (IsKeyPressed(KEY_PAGE_DOWN)) view_goto_page(&V, view_current_page(&V) + 1);
            if (IsKeyPressed(KEY_PAGE_UP))   view_goto_page(&V, view_current_page(&V) - 1);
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
        }

        // ---- clicks on chrome ----
        bool consumed = false;
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && !g_resizing && !g_moving && !g_pw_active && !g_confirm) {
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
          if ((g_close_btn || osEdge || altf4) && !g_confirm) { if (g_have_doc && pdf_is_dirty(P)) { g_confirm = true; g_confirm_action = CONFIRM_QUIT; } else g_quit = true; }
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
                        else if (hit == 1) { if (pdf_annot_markup(P, g_sel_page, g_sel_a, g_sel_b, MARKUP_HIGHLIGHT, g_markup_rgb)) { raster_invalidate(g_sel_page); osd("Highlighted"); g_has_sel = false; } }
                        else if (hit == 2) { if (pdf_annot_markup(P, g_sel_page, g_sel_a, g_sel_b, MARKUP_UNDERLINE, 0x2E6BE0)) { raster_invalidate(g_sel_page); osd("Underlined"); g_has_sel = false; } }
                        else if (hit == 3) { if (pdf_annot_markup(P, g_sel_page, g_sel_a, g_sel_b, MARKUP_STRIKEOUT, 0xD8402A)) { raster_invalidate(g_sel_page); osd("Struck out"); g_has_sel = false; } }
                        else if (hit == 4) { char sel[4096]; if (pdf_text_extract(P, g_sel_page, g_sel_a, g_sel_b, sel, sizeof sel) > 0) { snprintf(g_search_query, sizeof g_search_query, "%s", sel); g_panel = PANEL_SEARCH; run_search(); } }
                    } else if (hit == 0) { if (pdf_annot_delete(P, g_ctx_apage, g_ctx_aidx)) { raster_invalidate(g_ctx_apage); osd("Annotation deleted"); } }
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
                if (pdf_annot_markup(P, g_sel_page, g_sel_a, g_sel_b, MARKUP_HIGHLIGHT, g_markup_rgb)) { raster_invalidate(g_sel_page); osd("Highlighted"); }
                g_has_sel = false;
            } else if (g_inking) {
                if (g_ink_n >= 2) { float sx, sy, sw, sh; if (view_page_rect(&V, g_ink_page, &sx, &sy, &sw, &sh) && pdf_annot_ink(P, g_ink_page, g_ink_pts, g_ink_n, (int)(canvasX + sx), (int)(canvasY + sy), (int)sw, (int)sh, V.rotate, g_ink_rgb, 2.5f)) { raster_invalidate(g_ink_page); osd("Ink added"); } }
                g_inking = false; g_ink_n = 0;
            } else if (!g_panning && !g_has_sel && g_tool != TOOL_INK) {
                Rectangle pr; int pg = page_at(canvasX, canvasY, mp, &pr);
                if (pg >= 0) {
                    int handled = 0;
                    if (pdf_has_forms(P) && (g_tool == TOOL_SELECT || g_tool == TOOL_HAND)) {
                        char fv[1024]; int ft = pdf_form_field_at(P, pg, (int)pr.x, (int)pr.y, (int)pr.width, (int)pr.height, V.rotate, (int)mp.x, (int)mp.y, fv, sizeof fv);
                        if (ft == PDF_FIELD_TEXT) { pdf_form_click(P, pg, (int)pr.x, (int)pr.y, (int)pr.width, (int)pr.height, V.rotate, (int)mp.x, (int)mp.y); g_forminput = true; snprintf(g_form_buf, sizeof g_form_buf, "%s", fv); g_form_page = pg; g_form_dx = (int)mp.x; g_form_dy = (int)mp.y; handled = 1; }
                        else if (ft == PDF_FIELD_BUTTON) { pdf_form_click(P, pg, (int)pr.x, (int)pr.y, (int)pr.width, (int)pr.height, V.rotate, (int)mp.x, (int)mp.y); raster_invalidate(pg); osd("Field updated"); handled = 1; }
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
        if (g_have_doc) {
            int f, l; view_visible(&V, &f, &l);
            int lo = f - 1, hi = l + 1;
            if (lo < 0) lo = 0; if (hi >= pdf_page_count(P)) hi = pdf_page_count(P) - 1;
            for (int i = lo; i <= hi; i++) {
                float sx, sy, sw, sh; if (!view_page_rect(&V, i, &sx, &sy, &sw, &sh)) continue;
                int rw = (int)(sw * OVERSAMPLE), rh = (int)(sh * OVERSAMPLE);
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
                osd("%d match%s", cnt, cnt == 1 ? "" : "es");
            }
        }

        // ====== DRAW ======
        BeginDrawing();
        ClearBackground(BG1);

        // ---- page canvas ----
        BeginScissorMode(0, (int)TBH, (int)canvasW, (int)canvasH);
        if (!g_have_doc) {
            DrawRectangleGradientV(0, (int)TBH, (int)canvasW, (int)canvasH, BG0, BG1);
            DrawRectangleRounded((Rectangle){ canvasW / 2 - 50, TBH + canvasH / 2 - 86, 100, 116 }, 0.18f, 16, ACCENT);
            DrawRectangleRounded((Rectangle){ canvasW / 2 - 28, TBH + canvasH / 2 - 60, 56, 12 }, 0.5f, 6, BG1);
            DrawRectangleRounded((Rectangle){ canvasW / 2 - 28, TBH + canvasH / 2 - 36, 56, 10 }, 0.5f, 6, BG1);
            DrawRectangleRounded((Rectangle){ canvasW / 2 - 28, TBH + canvasH / 2 - 14, 34, 10 }, 0.5f, 6, BG1);
            const char *t1 = "Drop a PDF to begin";
            Vector2 m1 = MeasureTextEx(fBig, t1, 40, 0.3f);
            DrawTextEx(fBig, t1, (Vector2){ (canvasW - m1.x) / 2, TBH + canvasH / 2 + 50 }, 40, 0.3f, TXT);
            const char *t2 = "or press Ctrl+O / the + button to open";
            Vector2 m2 = MeasureTextEx(fSmall, t2, 19, 0.3f);
            DrawTextEx(fSmall, t2, (Vector2){ (canvasW - m2.x) / 2, TBH + canvasH / 2 + 102 }, 19, 0.3f, MUT);
        } else {
            int f, l; view_visible(&V, &f, &l);
            for (int i = f; i <= l; i++) {
                float sx, sy, sw, sh; if (!view_page_rect(&V, i, &sx, &sy, &sw, &sh)) continue;
                Rectangle r = { canvasX + sx, canvasY + sy, sw, sh };
                if (CFG.page_shadow) DrawRectangleRounded((Rectangle){ r.x + 3, r.y + 5, r.width, r.height }, 0.012f, 6, alpha(BLACK, 90));
                Texture2D *t = raster_get(i);
                if (t) DrawTexturePro(*t, (Rectangle){ 0, 0, (float)t->width, (float)t->height }, r, (Vector2){ 0, 0 }, 0, WHITE);
                else { DrawRectangleRec(r, PAGEBG); char pn[16]; snprintf(pn, sizeof pn, "%d", i + 1); Vector2 mw = MeasureTextEx(fSmall, pn, 20, 0); DrawTextEx(fSmall, pn, (Vector2){ r.x + r.width / 2 - mw.x / 2, r.y + r.height / 2 }, 20, 0, alpha(MUT, 120)); }
                // search match highlights (matches are page-sorted)
                int scnt = pdf_search_count(P);
                if (scnt > 0) {
                    PdfDRect hr[64];
                    for (int mI = 0; mI < scnt; mI++) {
                        int mpg; if (!pdf_search_get(P, mI, &mpg, NULL, NULL)) continue;
                        if (mpg < i) continue; if (mpg > i) break;
                        int nr = pdf_search_match_rects(P, mI, (int)r.x, (int)r.y, (int)r.width, (int)r.height, V.rotate, hr, 64);
                        Color hc = (mI == g_search_cur) ? (Color){ 255, 150, 40, 165 } : (Color){ 255, 219, 70, 95 };
                        for (int k = 0; k < nr; k++) DrawRectangleRec((Rectangle){ hr[k].x, hr[k].y, hr[k].w, hr[k].h }, hc);
                    }
                }
                // text selection highlight
                if (g_has_sel && g_sel_page == i) {
                    PdfDRect sr[256];
                    int nr = pdf_text_sel_rects(P, i, g_sel_a, g_sel_b, (int)r.x, (int)r.y, (int)r.width, (int)r.height, V.rotate, sr, 256);
                    for (int k = 0; k < nr; k++) DrawRectangleRec((Rectangle){ sr[k].x, sr[k].y, sr[k].w, sr[k].h }, (Color){ 80, 150, 235, 95 });
                }
            }
            // in-progress ink stroke
            if (g_inking && g_ink_n >= 2) {
                Color ic = { (unsigned char)((g_ink_rgb >> 16) & 0xff), (unsigned char)((g_ink_rgb >> 8) & 0xff), (unsigned char)(g_ink_rgb & 0xff), 255 };
                for (int k = 1; k < g_ink_n; k++) DrawLineEx((Vector2){ g_ink_pts[(k - 1) * 2], g_ink_pts[(k - 1) * 2 + 1] }, (Vector2){ g_ink_pts[k * 2], g_ink_pts[k * 2 + 1] }, 2.5f, ic);
            }
        }
        EndScissorMode();

        // ---- top bar ----
        DrawRectangleGradientV(0, 0, W, (int)TBH + 18, alpha(BG1, 235), alpha(BG1, 0));
        DrawRectangle(0, 0, W, (int)TBH, alpha(BG1, 220));
        DrawTextEx(fUI, "pidi", (Vector2){ openR.x + 38, 11 }, 24, 1.5f, ACCENT);
        if (g_have_doc) { char tt[600]; bool dty = pdf_is_dirty(P); snprintf(tt, sizeof tt, "%s%s", pdf_title(P), dty ? "  • unsaved" : ""); draw_fit(fSmall, tt, (Vector2){ openR.x + 110, 15 }, 18, 0.2f, dty ? alpha(ACCENT, 220) : MUT, W * 0.5f); }
        // open +
        Color co = CheckCollisionPointRec(mp, openR) ? TXT : MUT;
        DrawRing((Vector2){ openR.x + 13, openR.y + 13 }, 9, 11, 0, 360, 28, co);
        DrawLineEx((Vector2){ openR.x + 13, openR.y + 8 }, (Vector2){ openR.x + 13, openR.y + 18 }, IT, co);
        DrawLineEx((Vector2){ openR.x + 8, openR.y + 13 }, (Vector2){ openR.x + 18, openR.y + 13 }, IT, co);
        // aot pin
        Color cp = g_aot ? ACCENT : (CheckCollisionPointRec(mp, aotR) ? TXT : MUT);
        DrawLineEx((Vector2){ aotR.x + 5, aotR.y + 17 }, (Vector2){ aotR.x + 21, aotR.y + 17 }, IT, cp);
        DrawLineEx((Vector2){ aotR.x + 13, aotR.y + 7 }, (Vector2){ aotR.x + 13, aotR.y + 17 }, IT, cp);
        DrawCircleV((Vector2){ aotR.x + 13, aotR.y + 7 }, 3, cp);
        // min / max / close
        Color cmn = CheckCollisionPointRec(mp, minR) ? TXT : MUT;
        DrawLineEx((Vector2){ minR.x + 6, minR.y + 15 }, (Vector2){ minR.x + 20, minR.y + 15 }, IT, cmn);
        Color cmx = CheckCollisionPointRec(mp, maxR) ? TXT : MUT;
        DrawRectangleLinesEx((Rectangle){ maxR.x + 6, maxR.y + 6, 14, 14 }, 1.5f, cmx);
        Color ccl = CheckCollisionPointRec(mp, closeR) ? (Color){ 235, 110, 90, 255 } : MUT;
        DrawLineEx((Vector2){ closeR.x + 7, closeR.y + 7 }, (Vector2){ closeR.x + 19, closeR.y + 19 }, 1.8f, ccl);
        DrawLineEx((Vector2){ closeR.x + 19, closeR.y + 7 }, (Vector2){ closeR.x + 7, closeR.y + 19 }, 1.8f, ccl);

        // ---- bottom bar ----
        DrawRectangleGradientV(0, (int)(H - BBH - 16), W, 16, alpha(BG1, 0), alpha(BG1, 235));
        DrawRectangle(0, (int)(H - BBH), W, (int)BBH, alpha(BG1, 235));
        if (g_have_doc) {
            int npages = pdf_page_count(P);
            ic_chev_left(prevR.x + 16, prevR.y + 16, 8, CheckCollisionPointRec(mp, prevR) ? TXT : MUT);
            ic_chev_right(nextR.x + 16, nextR.y + 16, 8, CheckCollisionPointRec(mp, nextR) ? TXT : MUT);
            char pg[32];
            if (g_goto_active) snprintf(pg, sizeof pg, "%s|", g_goto_buf);
            else snprintf(pg, sizeof pg, "%d / %d", curPage + 1, npages);
            bool ph = CheckCollisionPointRec(mp, pageR) || g_goto_active;
            DrawRectangleRounded(pageR, 0.4f, 8, ph ? alpha(ACCENT, 40) : alpha(BG0, 180));
            Vector2 mw = MeasureTextEx(fSmall, pg, 17, 0.3f);
            DrawTextEx(fSmall, pg, (Vector2){ pageR.x + (pageR.width - mw.x) / 2, pageR.y + 5 }, 17, 0.3f, ph ? ACCENT : TXT);
            // zoom
            ic_zoom_out(zoutR.x + 16, zoutR.y + 16, 9, CheckCollisionPointRec(mp, zoutR) ? TXT : MUT);
            char zb[16]; snprintf(zb, sizeof zb, "%d%%", (int)(V.zoom * 100 + 0.5f));
            Vector2 zm = MeasureTextEx(fSmall, zb, 16, 0.3f);
            DrawTextEx(fSmall, zb, (Vector2){ zpctR.x + (zpctR.width - zm.x) / 2, zpctR.y + 6 }, 16, 0.3f, MUT);
            ic_zoom_in(zinR.x + 16, zinR.y + 16, 9, CheckCollisionPointRec(mp, zinR) ? TXT : MUT);
            ic_fit_width(fwR.x + 16, fwR.y + 16, 9, V.fit == FIT_WIDTH ? ACCENT : (CheckCollisionPointRec(mp, fwR) ? TXT : MUT));
            ic_fit_page(fpR.x + 16, fpR.y + 16, 9, V.fit == FIT_PAGE ? ACCENT : (CheckCollisionPointRec(mp, fpR) ? TXT : MUT));
            ic_rotate(rotR.x + 16, rotR.y + 16, 9, CheckCollisionPointRec(mp, rotR) ? TXT : MUT);
            // mode toggle
            bool mh = CheckCollisionPointRec(mp, modeR);
            DrawRectangleRoundedLines(modeR, 0.4f, 8, mh ? ACCENT : alpha(MUT, 120));
            const char *mn = V.mode == 0 ? "1 page" : V.mode == 1 ? "scroll" : "2-up";
            Vector2 mm = MeasureTextEx(fSmall, mn, 15, 0.2f);
            DrawTextEx(fSmall, mn, (Vector2){ modeR.x + (modeR.width - mm.x) / 2, modeR.y + 8 }, 15, 0.2f, mh ? ACCENT : MUT);
            // tool buttons (select / hand / highlight / pen / note)
            void (*ticons[5])(float, float, float, Color) = { ic_ibeam, ic_hand, ic_marker, ic_pen, ic_note };
            for (int ti = 0; ti < 5; ti++) {
                Rectangle tr2 = toolBtns[ti]; bool act = (g_tool == ti), hv = CheckCollisionPointRec(mp, tr2);
                if (act) DrawRectangleRounded(tr2, 0.3f, 6, alpha(ACCENT, 40));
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
            DrawRectangleRec(panelR, PANELC);
            DrawRectangle((int)panelR.x, (int)panelR.y, 1, (int)panelR.height, alpha(WHITE, 18));
            float px = panelR.x + 16, py = panelR.y + 14, iw = panelR.width - 30;
            const char *titles[] = { "", "OUTLINE", "THUMBNAILS", "SEARCH", "SETTINGS" };
            DrawTextEx(fSmall, titles[g_panel], (Vector2){ px, py }, 15, 2.5f, ACCENT);
            py += 34;
            BeginScissorMode((int)panelR.x, (int)py, (int)panelR.width, (int)(panelR.y + panelR.height - py));
            if (g_panel == PANEL_OUTLINE) {
                if (g_outline_n == 0) DrawTextEx(fSmall, "No outline in this PDF", (Vector2){ px, py + 6 }, 17, 0.2f, MUT);
                float y = py - g_outline_scroll;
                for (int i = 0; i < g_outline_n; i++) {
                    float rh = 30; Rectangle row = { panelR.x + 4, y, panelR.width - 8, rh - 2 };
                    if (y + rh > py - 2 && y < panelR.y + panelR.height) {
                        bool hov = CheckCollisionPointRec(mp, row) && CheckCollisionPointRec(mp, panelR);
                        if (hov) DrawRectangleRounded(row, 0.3f, 5, alpha(WHITE, 14));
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
                        if (i == curPage) DrawRectangleLinesEx((Rectangle){ tr.x - 3, tr.y - 3, tr.width + 6, tr.height + 6 }, 2, ACCENT);
                        // request + draw a small raster for the thumb
                        int rw = (int)tw, rh = (int)th;
                        raster_request(P, i, rw, rh, V.rotate, 500 + abs(i - curPage));
                        Texture2D *t = raster_get(i);
                        if (t) DrawTexturePro(*t, (Rectangle){ 0, 0, (float)t->width, (float)t->height }, tr, (Vector2){ 0, 0 }, 0, WHITE);
                        else DrawRectangleRec(tr, PAGEBG);
                        char pn[16]; snprintf(pn, sizeof pn, "%d", i + 1);
                        DrawTextEx(fSmall, pn, (Vector2){ tr.x + 4, tr.y + th + 2 }, 13, 0.2f, hov ? TXT : MUT);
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
                DrawRectangleRounded(fld, 0.3f, 8, BG1);
                DrawRectangleRoundedLines(fld, 0.3f, 8, g_search_focus ? alpha(ACCENT, 160) : alpha(MUT, 90));
                if (!hasq && !g_search_focus) DrawTextEx(fSmall, "Find in document…", (Vector2){ fld.x + 10, fld.y + 8 }, 16, 0.2f, alpha(MUT, 150));
                else { char shown[300]; snprintf(shown, sizeof shown, "%s%s", g_search_query, g_search_focus ? "|" : ""); draw_fit(fSmall, shown, (Vector2){ fld.x + 10, fld.y + 8 }, 16, 0.2f, TXT, hasq ? iw - 40 : iw - 16); }
                // clear (×) button
                bool overClr = false;
                if (hasq) {
                    overClr = CheckCollisionPointRec(mp, clrR) && CheckCollisionPointRec(mp, panelR);
                    Vector2 c0 = { clrR.x + 12, clrR.y + 12 }; Color cc = overClr ? TXT : alpha(MUT, 180);
                    DrawLineEx((Vector2){ c0.x - 5, c0.y - 5 }, (Vector2){ c0.x + 5, c0.y + 5 }, 2.0f, cc);
                    DrawLineEx((Vector2){ c0.x + 5, c0.y - 5 }, (Vector2){ c0.x - 5, c0.y + 5 }, 2.0f, cc);
                    if (overClr && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) { g_search_query[0] = 0; pdf_search_clear(P); g_search_cur = -1; g_searching = false; g_search_focus = true; consumed = true; }
                }
                if (fh && !overClr && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) { g_search_focus = true; consumed = true; }
                py += 44;
                int cnt = pdf_search_count(P);
                char info[80];
                if (g_searching) snprintf(info, sizeof info, "Searching…  %d", cnt);
                else if (g_search_query[0]) snprintf(info, sizeof info, "%d match%s", cnt, cnt == 1 ? "" : "es");
                else snprintf(info, sizeof info, "Type and press Enter");
                DrawTextEx(fSmall, info, (Vector2){ px, py + 4 }, 16, 0.2f, MUT);
                Rectangle pvR = { panelR.x + panelR.width - 90, py, 34, 28 }, nxR = { panelR.x + panelR.width - 48, py, 34, 28 };
                if (cnt > 0) {
                    DrawRectangleRoundedLines(pvR, 0.4f, 6, CheckCollisionPointRec(mp, pvR) ? ACCENT : alpha(MUT, 120));
                    DrawRectangleRoundedLines(nxR, 0.4f, 6, CheckCollisionPointRec(mp, nxR) ? ACCENT : alpha(MUT, 120));
                    ic_chev_left(pvR.x + 17, pvR.y + 14, 7, TXT); ic_chev_right(nxR.x + 17, nxR.y + 14, 7, TXT);
                    if (CheckCollisionPointRec(mp, pvR) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) { search_goto(-1); consumed = true; }
                    if (CheckCollisionPointRec(mp, nxR) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) { search_goto(1); consumed = true; }
                }
                if (g_search_cur >= 0) { char cc[40]; snprintf(cc, sizeof cc, "%d / %d", g_search_cur + 1, cnt); DrawTextEx(fSmall, cc, (Vector2){ px, py + 34 }, 15, 0.2f, ACCENT); }
                py += 70;
                const char *opts[2] = { "Match case", "Whole word" }; bool ov[2] = { g_search_case, g_search_word };
                for (int oi = 0; oi < 2; oi++) {
                    float yy = py + oi * 34; Rectangle row = { px - 4, yy - 4, iw + 8, 30 };
                    bool hov = CheckCollisionPointRec(mp, row) && CheckCollisionPointRec(mp, panelR);
                    DrawRectangleRounded((Rectangle){ px, yy, 18, 18 }, 0.25f, 4, ov[oi] ? ACCENT : TRK);
                    DrawTextEx(fSmall, opts[oi], (Vector2){ px + 28, yy }, 15, 0.2f, TXT);
                    if (hov && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) { if (oi == 0) g_search_case = !g_search_case; else g_search_word = !g_search_word; run_search(); consumed = true; }
                }
            } else if (g_panel == PANEL_SETTINGS) {
                const char *labels[3] = { "Always on top", "Page shadow", "Hisashi menubar" };
                bool st[3] = { g_aot, CFG.page_shadow, CFG.hisashi_menubar };
                for (int i = 0; i < 3; i++) {
                    float yy = py + i * 44;
                    Rectangle row = { px - 4, yy - 4, iw + 8, 38 };
                    bool hov = CheckCollisionPointRec(mp, row) && CheckCollisionPointRec(mp, panelR);
                    if (hov) DrawRectangleRounded(row, 0.3f, 6, alpha(WHITE, 10));
                    DrawTextEx(fSmall, labels[i], (Vector2){ px, yy + 4 }, 17, 0.2f, TXT);
                    float tx = panelR.x + panelR.width - 64;
                    DrawRectangleRounded((Rectangle){ tx, yy, 46, 24 }, 1, 8, st[i] ? ACCENT : TRK);
                    scircle(st[i] ? tx + 46 - 12 : tx + 12, yy + 12, 9, st[i] ? BG1 : alpha(TXT, 210));
                    if (hov && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                        if (i == 0) { g_aot = !g_aot; if (g_aot) SetWindowState(FLAG_WINDOW_TOPMOST); else ClearWindowState(FLAG_WINDOW_TOPMOST); }
                        else if (i == 1) CFG.page_shadow = !CFG.page_shadow;
                        else { CFG.hisashi_menubar = !CFG.hisashi_menubar; menubar_set_enabled(CFG.hisashi_menubar); }
                        consumed = true;
                    }
                    if (i == 2) {   // the menubar row carries a live status line
                        const char *status = !CFG.hisashi_menubar ? "off" : menubar_connected() ? "connected" : "waiting for Hisashi";
                        DrawTextEx(fSmall, status, (Vector2){ px, yy + 24 }, 12, 0.2f, alpha(MUT, 200));
                    }
                }
                DrawTextEx(fSmall, "pidi v" PIDI_VERSION "  ·  PDFium + raylib", (Vector2){ px, panelR.y + panelR.height - 30 }, 14, 0.2f, alpha(MUT, 200));
            }
            EndScissorMode();
        }

        // ---- OSD toast ----
        if (now < g_osd_until) {
            float k = clampf((float)((g_osd_until - now) / 0.4), 0, 1);
            Vector2 mw = MeasureTextEx(fUI, g_osd, 22, 0.3f);
            float ox = (canvasW - mw.x) / 2, oy = H - BBH - 64;
            DrawRectangleRounded((Rectangle){ ox - 18, oy - 9, mw.x + 36, 42 }, 0.5f, 10, alpha(BG1, (unsigned char)(200 * k)));
            DrawTextEx(fUI, g_osd, (Vector2){ ox, oy }, 22, 0.3f, alpha(TXT, (unsigned char)(255 * k)));
        }
        // ---- corner note ----
        if (now < g_note_until) {
            float k = clampf((float)((g_note_until - now) / 0.5), 0, 1);
            Vector2 mw = MeasureTextEx(fSmall, g_note, 17, 0.2f);
            float bw = mw.x + 38, bh = 46;
            float nx = (panel_open ? panelR.x : (float)W) - bw - 16, ny = TBH + 14;
            DrawRectangleRounded((Rectangle){ nx, ny, bw, bh }, 0.3f, 10, alpha(BG0, (unsigned char)(240 * k)));
            DrawRectangleRounded((Rectangle){ nx, ny + 8, 4, bh - 16 }, 1, 4, alpha(ACCENT, (unsigned char)(255 * k)));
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
            DrawRectangleRounded((Rectangle){ ctxR.x + 2, ctxR.y + 3, CW, chh }, 0.12f, 10, alpha(BLACK, 110));
            DrawRectangleRounded(ctxR, 0.12f, 10, alpha(BG0, 250));
            DrawRectangleRoundedLines(ctxR, 0.12f, 10, alpha(ACCENT, 90));
            for (int i = 0; i < cn; i++) {
                Rectangle row = { ctxR.x + 4, ctxR.y + CPAD + i * RH, CW - 8, RH };
                bool hv = CheckCollisionPointRec(mp, row);
                if (hv) DrawRectangleRounded(row, 0.3f, 6, alpha(WHITE, 16));
                Color tc = (g_ctx_kind == 1) ? (Color){ 235, 110, 90, 255 } : (hv ? ACCENT : TXT);
                DrawTextEx(fSmall, items[i], (Vector2){ row.x + 14, row.y + 7 }, 16, 0.2f, tc);
            }
        }

        // ---- sticky-note entry ----
        if (g_noteinput) {
            float bw = 320, bh = 122, bx = clampf((float)g_note_dx, 8, W - bw - 8), byy = clampf((float)g_note_dy, TBH + 8, H - bh - 8);
            DrawRectangleRounded((Rectangle){ bx, byy, bw, bh }, 0.08f, 10, PANELC);
            DrawRectangleRoundedLines((Rectangle){ bx, byy, bw, bh }, 0.08f, 10, alpha(ACCENT, 110));
            DrawTextEx(fUI, "Sticky note", (Vector2){ bx + 16, byy + 12 }, 18, 0.3f, ACCENT);
            Rectangle fld = { bx + 16, byy + 44, bw - 32, 34 };
            DrawRectangleRounded(fld, 0.3f, 8, BG1);
            char shown[300]; snprintf(shown, sizeof shown, "%s|", g_note_buf);
            draw_fit(fSmall, shown, (Vector2){ fld.x + 10, fld.y + 8 }, 16, 0.2f, TXT, fld.width - 16);
            DrawTextEx(fSmall, "Enter = add     Esc = cancel", (Vector2){ bx + 16, byy + 90 }, 13, 0.2f, MUT);
        }

        // ---- form-field entry ----
        if (g_forminput) {
            float bw = 360, bh = 122, bx = clampf((float)g_form_dx, 8, W - bw - 8), byy = clampf((float)g_form_dy, TBH + 8, H - bh - 8);
            DrawRectangleRounded((Rectangle){ bx, byy, bw, bh }, 0.08f, 10, PANELC);
            DrawRectangleRoundedLines((Rectangle){ bx, byy, bw, bh }, 0.08f, 10, alpha(ACCENT, 110));
            DrawTextEx(fUI, "Form field", (Vector2){ bx + 16, byy + 12 }, 18, 0.3f, ACCENT);
            Rectangle fld = { bx + 16, byy + 44, bw - 32, 34 };
            DrawRectangleRounded(fld, 0.3f, 8, BG1);
            char shown[1100]; snprintf(shown, sizeof shown, "%s|", g_form_buf);
            draw_fit(fSmall, shown, (Vector2){ fld.x + 10, fld.y + 8 }, 16, 0.2f, TXT, fld.width - 16);
            DrawTextEx(fSmall, "Enter = fill     Esc = cancel", (Vector2){ bx + 16, byy + 90 }, 13, 0.2f, MUT);
        }

        // ---- password modal ----
        if (g_pw_active) {
            DrawRectangle(0, 0, W, H, alpha(BLACK, 150));
            float mwid = 420, mh = 170, mx = (W - mwid) / 2, myy = (H - mh) / 2;
            DrawRectangleRounded((Rectangle){ mx, myy, mwid, mh }, 0.06f, 12, PANELC);
            DrawRectangleRoundedLines((Rectangle){ mx, myy, mwid, mh }, 0.06f, 12, alpha(ACCENT, 90));
            DrawTextEx(fUI, "Password required", (Vector2){ mx + 26, myy + 22 }, 22, 0.3f, TXT);
            DrawTextEx(fSmall, "This PDF is encrypted. Enter the password:", (Vector2){ mx + 26, myy + 58 }, 16, 0.2f, MUT);
            Rectangle fld = { mx + 26, myy + 88, mwid - 52, 34 };
            DrawRectangleRounded(fld, 0.3f, 8, BG1);
            DrawRectangleRoundedLines(fld, 0.3f, 8, alpha(ACCENT, 120));
            char masked[130]; int pn = (int)strlen(g_pw_buf); for (int i = 0; i < pn && i < 128; i++) masked[i] = '*'; masked[pn < 128 ? pn : 128] = 0;
            char shown[140]; snprintf(shown, sizeof shown, "%s|", masked);
            DrawTextEx(fSmall, shown, (Vector2){ fld.x + 10, fld.y + 7 }, 18, 0.2f, TXT);
            DrawTextEx(fSmall, "Enter = unlock      Esc = cancel", (Vector2){ mx + 26, myy + 134 }, 14, 0.2f, MUT);
        }

        // ---- unsaved-changes modal ----
        if (g_confirm) {
            DrawRectangle(0, 0, W, H, alpha(BLACK, 150));
            float mwid = 470, mhh = 184, mx = (W - mwid) / 2, myy = (H - mhh) / 2;
            DrawRectangleRounded((Rectangle){ mx, myy, mwid, mhh }, 0.06f, 12, PANELC);
            DrawRectangleRoundedLines((Rectangle){ mx, myy, mwid, mhh }, 0.06f, 12, alpha(ACCENT, 100));
            DrawTextEx(fUI, "Unsaved changes", (Vector2){ mx + 26, myy + 24 }, 24, 0.3f, TXT);
            const char *q = (g_confirm_action == CONFIRM_OPEN) ? "Save changes before opening another file?" : "Save changes before closing?";
            draw_fit(fSmall, q, (Vector2){ mx + 26, myy + 60 }, 16, 0.2f, MUT, mwid - 52);
            draw_fit(fSmall, GetFileName(g_file), (Vector2){ mx + 26, myy + 86 }, 16, 0.2f, alpha(TXT, 210), mwid - 52);
            bool hs = CheckCollisionPointRec(mp, qcSaveR), hd = CheckCollisionPointRec(mp, qcDontR), hc = CheckCollisionPointRec(mp, qcCancR);
            Color warn = { 235, 110, 90, 255 };
            DrawRectangleRounded(qcSaveR, 0.4f, 8, hs ? ACCENT : alpha(ACCENT, 185));
            Vector2 ms = MeasureTextEx(fSmall, "Save", 17, 0.2f);
            DrawTextEx(fSmall, "Save", (Vector2){ qcSaveR.x + (qcSaveR.width - ms.x) / 2, qcSaveR.y + 8 }, 17, 0.2f, BG1);
            DrawRectangleRoundedLines(qcDontR, 0.4f, 8, hd ? warn : alpha(MUT, 130));
            Vector2 md = MeasureTextEx(fSmall, "Don't save", 16, 0.2f);
            DrawTextEx(fSmall, "Don't save", (Vector2){ qcDontR.x + (qcDontR.width - md.x) / 2, qcDontR.y + 9 }, 16, 0.2f, hd ? warn : TXT);
            DrawRectangleRoundedLines(qcCancR, 0.4f, 8, hc ? ACCENT : alpha(MUT, 130));
            Vector2 mc = MeasureTextEx(fSmall, "Cancel", 16, 0.2f);
            DrawTextEx(fSmall, "Cancel", (Vector2){ qcCancR.x + (qcCancR.width - mc.x) / 2, qcCancR.y + 9 }, 16, 0.2f, hc ? ACCENT : TXT);
        }

        EndDrawing();
        frame++;
        if (shot_frame > 0 && frame == shot_frame) TakeScreenshot("pidi_shot.png");
        if (shot_frame > 0 && frame == shot_frame + 3) break;
    }

    // persist + cleanup
    CFG.always_on_top = g_aot; CFG.layout_mode = V.mode; CFG.fit_mode = V.fit;
    if (!g_maximized && !g_fullscreen) { Vector2 wp = GetWindowPosition(); CFG.win_x = (int)wp.x; CFG.win_y = (int)wp.y; CFG.win_w = GetScreenWidth(); CFG.win_h = GetScreenHeight(); CFG.has_win = true; }
    config_save(&CFG);

    menubar_shutdown();
    raster_shutdown();
    pdf_destroy(P);
    view_free(&V);
    pdf_global_shutdown();
    UnloadFont(fBig); UnloadFont(fUI); UnloadFont(fSmall);
    CloseWindow();
    return 0;
}
