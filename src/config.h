#ifndef PIDI_CONFIG_H
#define PIDI_CONFIG_H

#include <stdbool.h>

#define PIDI_MAX_RECENT 16
#define PIDI_PATH_CAP   1024

// Persisted per-user settings, stored in %APPDATA%\fezcode\pidi\config.ini.
typedef struct {
    int   win_x, win_y, win_w, win_h;
    bool  has_win;
    bool  always_on_top;

    int   layout_mode;   // 0 single · 1 continuous · 2 two-up (spread)
    int   fit_mode;      // 0 actual size · 1 fit-width · 2 fit-page
    bool  page_shadow;   // soft drop shadow behind each page
    bool  hisashi_menubar; // publish the menus to Hisashi's menubar (hoswl); harmless without Hisashi

    char  recent[PIDI_MAX_RECENT][PIDI_PATH_CAP];
    int   recent_count;
} Config;

void config_defaults(Config *c);
bool config_load(Config *c);
bool config_save(const Config *c);
// Insert path at the front of the recent list (dedup, cap at PIDI_MAX_RECENT).
void config_add_recent(Config *c, const char *path);

#endif
