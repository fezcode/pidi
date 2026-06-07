#ifndef PIDI_VIEW_H
#define PIDI_VIEW_H

#include <stdbool.h>

// view.c — pure viewport math. Given page sizes (in points), a zoom, a layout
// mode, rotation, and a scroll offset, it lays pages out in a content space and
// converts between content/screen. No PDFium, no raylib — fully testable.

enum { VIEW_SINGLE = 0, VIEW_CONTINUOUS = 1, VIEW_TWOUP = 2 };
enum { FIT_NONE = 0, FIT_WIDTH = 1, FIT_PAGE = 2 };

typedef struct { float x, y, w, h; } PageBox;   // content-space rect (logical px)

typedef struct {
    int   mode;
    int   fit;
    int   rotate;            // 0..3 = 0/90/180/270 cw
    float zoom;              // logical px per PDF point
    float scroll_x, scroll_y;

    int          count;
    const float *pw, *ph;    // borrowed page-size arrays (points)

    PageBox *boxes;          // per-page content rect (cap = count)
    int      boxes_cap;
    float    content_w, content_h;
    float    vw, vh;         // viewport the layout was computed for
    int      current;        // current page (drives single mode + indicator)

    float gap, margin;
    bool  dirty;
} View;

void view_init(View *v);
void view_free(View *v);
void view_set_doc(View *v, int count, const float *pw, const float *ph);

void view_set_mode(View *v, int mode);
void view_set_rotate(View *v, int rotate);   // absolute 0..3
void view_set_fit(View *v, int fit);
void view_set_zoom(View *v, float zoom);     // sets fit = NONE
void view_zoom_at(View *v, float factor, float focus_x, float focus_y);

// Recompute layout for the given viewport if anything changed. Call every frame.
void view_layout(View *v, float vw, float vh);

void view_scroll_by(View *v, float dx, float dy);
void view_goto_page(View *v, int page);      // align page to the top of the viewport
int  view_current_page(View *v);             // most-visible page (updates v->current)

// Visible page index range [first..last] inclusive (last < first → none).
void view_visible(View *v, int *first, int *last);

// Page rect in screen space (canvas-local: 0,0 = canvas top-left). Returns false
// if the page isn't laid out. Accounts for scroll + viewport centering.
bool view_page_rect(View *v, int page, float *sx, float *sy, float *sw, float *sh);

float view_max_scroll_y(View *v);

#endif
