#ifndef PIDI_CONFIG_H
#define PIDI_CONFIG_H

#include <stdbool.h>

#define PIDI_MAX_RECENT 16
#define PIDI_MAX_TABS   12
#define PIDI_PATH_CAP   1024

// One entry in the recent list. Beyond the path it remembers where the reader
// was in that file, so reopening a long document lands where you left off.
typedef struct {
    char  path[PIDI_PATH_CAP];
    bool  has_pos;
    int   page;
    float zoom, scroll_y;
    int   fit;        // FIT_NONE / FIT_WIDTH / FIT_PAGE
    int   mode;       // VIEW_SINGLE / VIEW_CONTINUOUS / VIEW_TWOUP
} Recent;

// Persisted per-user settings, stored in %APPDATA%\fezcode\pidi\config.ini.
typedef struct {
    int   win_x, win_y, win_w, win_h;
    bool  has_win;
    bool  always_on_top;

    int   layout_mode;   // 0 single · 1 continuous · 2 two-up (spread)
    int   fit_mode;      // 0 actual size · 1 fit-width · 2 fit-page
    bool  page_shadow;   // soft drop shadow behind each page
    int   page_tone;     // TONE_DAY / TONE_NIGHT / TONE_SEPIA / TONE_DIM
    bool  resume;        // reopen documents at the page they were left on
    bool  hisashi_menubar; // publish the menus to Hisashi's menubar (hoswl); harmless without Hisashi

    Recent recent[PIDI_MAX_RECENT];
    int    recent_count;
} Config;

void config_defaults(Config *c);
bool config_load(Config *c);
bool config_save(const Config *c);
// Insert path at the front of the recent list (dedup, cap at PIDI_MAX_RECENT).
// A remembered reading position for that path survives the move.
void config_add_recent(Config *c, const char *path);

// Remember / recall where the reader was in `path`. config_get_pos returns false
// when that file has no stored position. Both are no-ops for an unknown path
// (positions are only kept for files that are in the recent list).
void config_set_pos(Config *c, const char *path, int page, float zoom, float scroll_y, int fit, int mode);
bool config_get_pos(const Config *c, const char *path, int *page, float *zoom, float *scroll_y, int *fit, int *mode);

#endif
