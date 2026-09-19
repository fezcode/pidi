// menubar.c — Hisashi OS Window Layer (hoswl) bridge. Contract in menubar.h.
//
// The whole menu tree is rebuilt as hoswl's line DSL from a MenubarState
// snapshot and pushed with one hoswl_set_menus() whenever the fingerprint of
// that snapshot moves (a few KB; cheaper than tracking per-item patches).
// Clicks come back as item ids through hoswl_poll() and are dispatched to
// main.c's callback from inside menubar_frame — the main thread, never a
// pipe thread.
//
// hoswl.h is a verbatim copy of Hisashi/sdk/hoswl/hoswl.h. Never edit the
// copy; fix upstream and re-vendor.
#define HOSWL_IMPLEMENTATION
#include "hoswl.h"
#include "menubar.h"
#include "view.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static hoswl_t  g_h;
static char     g_version[64];
static bool     g_enabled = true;
static uint32_t g_fp;          // fingerprint of the last published menu
static bool     g_published;   // g_fp is meaningful

void menubar_init(const char *app_version) {
    snprintf(g_version, sizeof g_version, "%s", app_version ? app_version : "");
}

void menubar_set_enabled(bool on) {
    g_enabled = on;
    if (!on && g_h.inited) { hoswl_shutdown(&g_h); g_published = false; }   // sends "bye" if connected
}

bool menubar_connected(void) { return hoswl_connected(&g_h) != 0; }

// FNV-1a over every field that shows up in the menu text.
static uint32_t fingerprint(const MenubarState *s) {
    uint32_t h = 2166136261u;
    #define FNV(b) (h = (h ^ (uint32_t)(unsigned char)(b)) * 16777619u)
    const int fields[] = { s->have_doc, s->can_undo, s->has_sel, s->aot, s->page_shadow,
                           s->fullscreen, s->maximized, s->outline_open, s->thumbs_open,
                           s->layout_mode, s->fit_mode, s->page_tone, s->tool, s->recent_count,
                           s->tab_count, s->tab_active };
    for (size_t i = 0; i < sizeof fields / sizeof fields[0]; i++) { FNV(fields[i]); FNV(fields[i] >> 8); }
    for (int i = 0; i < s->recent_count && i < PIDI_MAX_RECENT; i++) {
        for (const char *p = s->recent[i]; p && *p; p++) FNV(*p);
        FNV('\n');
    }
    for (int i = 0; i < s->tab_count && i < PIDI_MAX_TABS; i++) {
        for (const char *p = s->tabs[i]; p && *p; p++) FNV(*p);
        FNV('\n');
    }
    #undef FNV
    return h;
}

// Labels travel through the DSL, whose only separators are '|' and newlines;
// everything else (UTF-8 included) passes through and is JSON-escaped by hoswl.
static void dsl_label(char *out, size_t cap, const char *s) {
    size_t o = 0;
    for (; s && *s && o + 1 < cap; s++) out[o++] = (*s == '|' || *s == '\n' || *s == '\r') ? ' ' : *s;
    out[o] = 0;
}

static const char *file_name(const char *path) {
    const char *b = path;
    for (const char *q = path; *q; q++) if (*q == '\\' || *q == '/') b = q + 1;
    return *b ? b : path;
}

// Row syntax: " id|Label|Key|flags" — flags: d disabled, x checked, c checkable-off.
static void publish(const MenubarState *s) {
    static char text[16384];
    size_t o = 0;
    #define PUT(...) do { \
        int w_ = snprintf(text + o, sizeof text - o, __VA_ARGS__); \
        if (w_ < 0 || (size_t)w_ >= sizeof text - o) goto too_big; \
        o += (size_t)w_; \
    } while (0)
    #define RADIO(cond) ((cond) ? "x" : "c")
    const char *doc = s->have_doc ? "" : "d";   // rows that need an open document

    PUT("File\n");
    PUT(" file.open|Open…|Ctrl+O\n");
    if (s->recent_count > 0) {
        PUT(" file.recent|Open Recent|>\n");
        for (int i = 0; i < s->recent_count && i < PIDI_MAX_RECENT; i++) {
            char label[256];
            dsl_label(label, sizeof label, file_name(s->recent[i]));
            PUT("  recent.%d|%s\n", i, label);
        }
    }
    PUT(" -\n");
    PUT(" file.close|Close Tab|Ctrl+W|%s\n", doc);
    PUT(" -\n");
    PUT(" file.save|Save|Ctrl+S|%s\n", doc);
    PUT(" file.saveas|Save As…|Ctrl+Shift+S|%s\n", doc);
    PUT(" -\n");
    PUT(" file.props|Properties…|Ctrl+D|%s\n", doc);
    PUT(" file.print|Print…|Ctrl+P|%s\n", doc);
    PUT(" -\n");
    PUT(" file.quit|Quit|Alt+F4\n");

    PUT("Edit\n");
    PUT(" edit.undo|Undo|Ctrl+Z|%s\n", s->have_doc && s->can_undo ? "" : "d");
    PUT(" -\n");
    PUT(" edit.copy|Copy|Ctrl+C|%s\n", s->have_doc && s->has_sel ? "" : "d");
    PUT(" -\n");
    PUT(" edit.find|Find…|Ctrl+F\n");
    PUT(" edit.findnext|Find Next|F3|%s\n", doc);
    PUT(" edit.findprev|Find Previous|Shift+F3|%s\n", doc);

    PUT("View\n");
    PUT(" view.zoomin|Zoom In|Ctrl++|%s\n", doc);
    PUT(" view.zoomout|Zoom Out|Ctrl+-|%s\n", doc);
    PUT(" view.actual|Actual Size|Ctrl+1|%s\n", doc);
    PUT(" view.fitwidth|Fit Width|Ctrl+2|%s%s\n", doc, RADIO(s->fit_mode == FIT_WIDTH));
    PUT(" view.fitpage|Fit Page|Ctrl+0|%s%s\n", doc, RADIO(s->fit_mode == FIT_PAGE));
    PUT(" -\n");
    PUT(" view.single|Single Page||%s\n", RADIO(s->layout_mode == VIEW_SINGLE));
    PUT(" view.continuous|Continuous||%s\n", RADIO(s->layout_mode == VIEW_CONTINUOUS));
    PUT(" view.twoup|Two-Up||%s\n", RADIO(s->layout_mode == VIEW_TWOUP));
    PUT(" -\n");
    PUT(" view.rotate|Rotate Clockwise||%s\n", doc);
    PUT(" view.shadow|Page Shadow||%s\n", RADIO(s->page_shadow));
    PUT(" -\n");
    PUT(" view.tone|Page Tone|>\n");
    PUT("  view.tone.day|Day|N|%s\n",   RADIO(s->page_tone == 0));
    PUT("  view.tone.night|Night||%s\n", RADIO(s->page_tone == 1));
    PUT("  view.tone.sepia|Sepia||%s\n", RADIO(s->page_tone == 2));
    PUT("  view.tone.dim|Dim||%s\n",     RADIO(s->page_tone == 3));
    PUT(" -\n");
    PUT(" view.outline|Outline|O|%s\n", RADIO(s->outline_open));
    PUT(" view.thumbs|Thumbnails|T|%s\n", RADIO(s->thumbs_open));
    PUT(" -\n");
    PUT(" view.fullscreen|Full Screen|F11|%s\n", RADIO(s->fullscreen));

    PUT("Go\n");
    PUT(" go.prev|Previous Page|PgUp|%s\n", doc);
    PUT(" go.next|Next Page|PgDn|%s\n", doc);
    PUT(" -\n");
    PUT(" go.first|First Page|Home|%s\n", doc);
    PUT(" go.last|Last Page|End|%s\n", doc);
    PUT(" -\n");
    PUT(" go.page|Go to Page…||%s\n", doc);

    PUT("Tools\n");
    PUT(" tool.select|Select|V|%s\n", RADIO(s->tool == 0));
    PUT(" tool.hand|Hand|H|%s\n", RADIO(s->tool == 1));
    PUT(" tool.highlight|Highlight||%s\n", RADIO(s->tool == 2));
    PUT(" tool.pen|Pen||%s\n", RADIO(s->tool == 3));
    PUT(" tool.note|Note||%s\n", RADIO(s->tool == 4));
    PUT(" -\n");
    PUT(" tool.settings|Settings…\n");

    PUT("Window\n");
    PUT(" win.minimize|Minimize\n");
    PUT(" win.maximize|%s\n", s->maximized ? "Restore" : "Maximize");
    PUT(" win.aot|Always on Top||%s\n", RADIO(s->aot));
    if (s->tab_count > 1) {
        PUT(" -\n");
        PUT(" win.nexttab|Next Tab|Ctrl+Tab\n");
        PUT(" win.prevtab|Previous Tab|Ctrl+Shift+Tab\n");
        PUT(" -\n");
        for (int i = 0; i < s->tab_count && i < PIDI_MAX_TABS; i++) {
            char label[256];
            dsl_label(label, sizeof label, file_name(s->tabs[i]));
            PUT(" tab.%d|%s||%s\n", i, label, RADIO(i == s->tab_active));
        }
    }
    #undef RADIO
    #undef PUT

    if (hoswl_set_menus(&g_h, text) != 0) fprintf(stderr, "hoswl: menu rejected: %s\n", g_h.last_error);
    return;
too_big:
    fprintf(stderr, "hoswl: menu text too large, not published\n");
}

void menubar_frame(const MenubarState *s, void (*on_click)(const char *id)) {
    if (!g_enabled) {
        if (g_h.inited) hoswl_shutdown(&g_h);
        g_published = false;
        return;
    }
    if (!g_h.inited) {
        if (hoswl_init(&g_h, "com.fezcode.pidi", "pidi", g_version) != 0) return;
        g_published = false;
    }
    // hoswl_poll connects lazily (retrying every 2 s while Hisashi is absent)
    // and re-sends the cached menu on every reconnect by itself.
    const char *id;
    while ((id = hoswl_poll(&g_h)) != NULL) {
        char copy[HOSWL_ID_MAX];
        snprintf(copy, sizeof copy, "%s", id);   // the click may republish, which reuses the buffer
        on_click(copy);
        if (!g_h.inited) return;                 // the click switched the integration off
    }
    uint32_t fp = fingerprint(s);
    if (!g_published || fp != g_fp) {
        g_fp = fp; g_published = true;
        publish(s);
    }
}

void menubar_shutdown(void) {
    if (g_h.inited) hoswl_shutdown(&g_h);
    g_published = false;
}
