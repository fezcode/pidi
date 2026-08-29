#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#endif

// Config home: %APPDATA%\fezcode\pidi\config.ini — one Fezcode-owned tree for
// every app in the suite. macOS mirrors it at
// ~/Library/Application Support/fezcode/pidi/, other Unix at ~/.config/fezcode/pidi/.
static void cfg_path(char *out, int cap) {
#ifdef _WIN32
    const char *appdata = getenv("APPDATA");
    if (appdata && *appdata) {
        char dir[512];
        snprintf(dir, sizeof(dir), "%s\\fezcode", appdata);
        CreateDirectoryA(dir, NULL);                 // parent first — no mkdir -p on Win32
        snprintf(dir, sizeof(dir), "%s\\fezcode\\pidi", appdata);
        CreateDirectoryA(dir, NULL);
        snprintf(out, cap, "%s\\config.ini", dir);
    } else snprintf(out, cap, "config.ini");
#else
    char base[512];
  #ifdef __APPLE__
    const char *home = getenv("HOME");
    if (!home || !*home) { snprintf(out, cap, "config.ini"); return; }
    snprintf(base, sizeof(base), "%s/Library/Application Support", home);
  #else
    const char *xdg  = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    if (xdg && *xdg)        snprintf(base, sizeof(base), "%s", xdg);
    else if (home && *home) snprintf(base, sizeof(base), "%s/.config", home);
    else { snprintf(out, cap, "config.ini"); return; }
  #endif
    char dir[600];
    snprintf(dir, sizeof(dir), "%s/fezcode", base);      mkdir(dir, 0755);
    snprintf(dir, sizeof(dir), "%s/fezcode/pidi", base); mkdir(dir, 0755);
    snprintf(out, cap, "%s/config.ini", dir);
#endif
}

void config_defaults(Config *c) {
    memset(c, 0, sizeof(*c));
    c->always_on_top = false;
    c->layout_mode = 1;     // continuous
    c->fit_mode    = 1;     // fit-width
    c->page_shadow = true;
    c->hisashi_menubar = true;
    c->has_win = false;
}

void config_add_recent(Config *c, const char *path) {
    if (!path || !*path) return;
    // remove an existing copy
    int w = 0;
    char tmp[PIDI_MAX_RECENT][PIDI_PATH_CAP];
    snprintf(tmp[w++], PIDI_PATH_CAP, "%s", path);
    for (int i = 0; i < c->recent_count && w < PIDI_MAX_RECENT; i++) {
        if (strcmp(c->recent[i], path) == 0) continue;
        snprintf(tmp[w++], PIDI_PATH_CAP, "%s", c->recent[i]);
    }
    c->recent_count = w;
    memcpy(c->recent, tmp, sizeof(char[PIDI_PATH_CAP]) * (size_t)w);
}

bool config_load(Config *c) {
    config_defaults(c);
    char path[600]; cfg_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char line[PIDI_PATH_CAP + 32];
    while (fgets(line, sizeof(line), f)) {
        // recent paths: keep everything after the first '=' verbatim (may contain spaces)
        if (strncmp(line, "recent=", 7) == 0) {
            char *v = line + 7;
            size_t n = strlen(v);
            while (n && (v[n - 1] == '\n' || v[n - 1] == '\r')) v[--n] = 0;
            if (n && c->recent_count < PIDI_MAX_RECENT)
                snprintf(c->recent[c->recent_count++], PIDI_PATH_CAP, "%s", v);
            continue;
        }
        char key[64]; int iv;
        if (sscanf(line, " %63[^= ] = %d", key, &iv) == 2) {
            if      (!strcmp(key, "always_on_top")) c->always_on_top = iv != 0;
            else if (!strcmp(key, "layout_mode"))   c->layout_mode = iv;
            else if (!strcmp(key, "fit_mode"))      c->fit_mode = iv;
            else if (!strcmp(key, "page_shadow"))   c->page_shadow = iv != 0;
            else if (!strcmp(key, "hisashi_menubar")) c->hisashi_menubar = iv != 0;
            else if (!strcmp(key, "win_x")) { c->win_x = iv; c->has_win = true; }
            else if (!strcmp(key, "win_y")) c->win_y = iv;
            else if (!strcmp(key, "win_w")) c->win_w = iv;
            else if (!strcmp(key, "win_h")) c->win_h = iv;
        }
    }
    fclose(f);
    return true;
}

bool config_save(const Config *c) {
    char path[600]; cfg_path(path, sizeof(path));
    FILE *f = fopen(path, "w");
    if (!f) return false;
    fprintf(f, "# pidi settings\n");
    fprintf(f, "always_on_top=%d\n", c->always_on_top ? 1 : 0);
    fprintf(f, "layout_mode=%d\n", c->layout_mode);
    fprintf(f, "fit_mode=%d\n", c->fit_mode);
    fprintf(f, "page_shadow=%d\n", c->page_shadow ? 1 : 0);
    fprintf(f, "hisashi_menubar=%d\n", c->hisashi_menubar ? 1 : 0);
    if (c->has_win) {
        fprintf(f, "win_x=%d\n", c->win_x);
        fprintf(f, "win_y=%d\n", c->win_y);
        fprintf(f, "win_w=%d\n", c->win_w);
        fprintf(f, "win_h=%d\n", c->win_h);
    }
    for (int i = 0; i < c->recent_count; i++)
        fprintf(f, "recent=%s\n", c->recent[i]);
    fclose(f);
    return true;
}
