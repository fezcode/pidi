#ifndef PIDI_MENUBAR_H
#define PIDI_MENUBAR_H

#include <stdbool.h>
#include "config.h"   // PIDI_MAX_RECENT

// menubar.c — Hisashi OS Window Layer (hoswl) bridge.
//
// Publishes pidi's menus (File / Edit / View / Go / Tools / Window) to Hisashi's
// macOS-style menubar over the named pipe \\.\pipe\hoswl and hands the ids the
// user clicks back to main.c. Never blocks: while Hisashi isn't running it
// retries a connect every 2 s and everything else is a no-op.
// Protocol: Hisashi/docs/hoswl-protocol.md · client: src/hoswl.h (vendored copy
// of Hisashi/sdk/hoswl/hoswl.h — never edit it here, fix upstream).

// Everything that changes what the bar shows. main.c fills one per frame; the
// menu is republished only when it differs from the last one sent.
typedef struct {
    bool have_doc, can_undo, has_sel;
    bool aot, page_shadow, fullscreen, maximized;
    bool outline_open, thumbs_open;
    int  layout_mode;                     // VIEW_SINGLE / VIEW_CONTINUOUS / VIEW_TWOUP
    int  fit_mode;                        // FIT_NONE / FIT_WIDTH / FIT_PAGE
    int  page_tone;                       // TONE_DAY / TONE_NIGHT / TONE_SEPIA / TONE_DIM
    int  tool;                            // 0 select · 1 hand · 2 highlight · 3 pen · 4 note
    int  recent_count;
    const char *recent[PIDI_MAX_RECENT];  // full paths; the bar shows the file names
    int  tab_count, tab_active;           // open documents; the Window menu lists them
    const char *tabs[PIDI_MAX_TABS];      // full paths; the bar shows the file names
} MenubarState;

void menubar_init(const char *app_version);   // once, before the first menubar_frame
void menubar_set_enabled(bool on);            // the "Hisashi menubar" setting; off disconnects
bool menubar_connected(void);

// Once per frame from the main loop: connect / republish when needed, and call
// on_click(id) for every item Hisashi reports clicked. Ids are the ones listed
// in menubar.c ("file.open", "view.zoomin", "recent.<n>", ...). Callbacks run
// right here on the main thread, never from inside the pipe code.
void menubar_frame(const MenubarState *st, void (*on_click)(const char *id));
void menubar_shutdown(void);

#endif
