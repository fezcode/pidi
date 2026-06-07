#include "view.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float fmaxf2(float a, float b) { return a > b ? a : b; }

void view_init(View *v) {
    memset(v, 0, sizeof(*v));
    v->mode = VIEW_CONTINUOUS;
    v->fit = FIT_WIDTH;
    v->zoom = 1.0f;
    v->gap = 16.0f;
    v->margin = 24.0f;
    v->dirty = true;
}

void view_free(View *v) {
    free(v->boxes); v->boxes = NULL; v->boxes_cap = 0;
}

void view_set_doc(View *v, int count, const float *pw, const float *ph) {
    v->count = count; v->pw = pw; v->ph = ph;
    v->scroll_x = v->scroll_y = 0;
    v->current = 0;
    if (count > v->boxes_cap) {
        free(v->boxes);
        v->boxes = (PageBox *)calloc((size_t)(count > 0 ? count : 1), sizeof(PageBox));
        v->boxes_cap = count;
    }
    v->dirty = true;
}

void view_set_mode(View *v, int mode)     { if (mode != v->mode) { v->mode = mode; v->dirty = true; } }
void view_set_rotate(View *v, int rotate) { v->rotate = rotate & 3; v->dirty = true; }
void view_set_fit(View *v, int fit)       { v->fit = fit; v->dirty = true; }
void view_set_zoom(View *v, float zoom)   { v->zoom = clampf(zoom, 0.1f, 12.0f); v->fit = FIT_NONE; v->dirty = true; }

void view_zoom_at(View *v, float factor, float focus_x, float focus_y) {
    // keep the content fraction under (focus_x,focus_y) stationary across the zoom
    float fx = (v->content_w > 0) ? (v->scroll_x + focus_x) / v->content_w : 0;
    float fy = (v->content_h > 0) ? (v->scroll_y + focus_y) / v->content_h : 0;
    float nz = clampf(v->zoom * factor, 0.1f, 12.0f);
    v->zoom = nz; v->fit = FIT_NONE; v->dirty = true;
    view_layout(v, v->vw, v->vh);                 // recompute content size at new zoom
    v->scroll_x = fx * v->content_w - focus_x;
    v->scroll_y = fy * v->content_h - focus_y;
    view_layout(v, v->vw, v->vh);                 // re-clamp scroll
}

static void disp_size(View *v, int i, float *w, float *h) {
    float pw = v->pw[i], ph = v->ph[i];
    if (v->rotate & 1) { float t = pw; pw = ph; ph = t; }
    *w = pw * v->zoom; *h = ph * v->zoom;
}

static void apply_fit(View *v) {
    if (v->fit == FIT_NONE || v->count <= 0 || v->vw <= 0) return;
    int c = (v->current >= 0 && v->current < v->count) ? v->current : 0;
    float pw = v->pw[c], ph = v->ph[c];
    if (v->rotate & 1) { float t = pw; pw = ph; ph = t; }
    if (pw <= 0 || ph <= 0) return;
    float pad = v->margin * 2;
    if (v->mode == VIEW_TWOUP) pw = pw * 2 + v->gap;   // fit a spread
    if (v->fit == FIT_WIDTH)      v->zoom = (v->vw - pad) / pw;
    else if (v->fit == FIT_PAGE)  v->zoom = fminf((v->vw - pad) / pw, (v->vh - pad) / ph);
    v->zoom = clampf(v->zoom, 0.1f, 12.0f);
}

void view_layout(View *v, float vw, float vh) {
    bool vp_changed = (vw != v->vw || vh != v->vh);
    v->vw = vw; v->vh = vh;
    if (!v->dirty && !vp_changed) return;
    if (v->count <= 0 || !v->boxes) { v->content_w = vw; v->content_h = vh; v->dirty = false; return; }

    apply_fit(v);

    float cursor = v->margin;
    float maxw = 0;

    if (v->mode == VIEW_SINGLE) {
        int c = (v->current >= 0 && v->current < v->count) ? v->current : 0;
        float w, h; disp_size(v, c, &w, &h);
        memset(v->boxes, 0, sizeof(PageBox) * (size_t)v->count);
        float lw = fmaxf2(vw, w + v->margin * 2);
        v->boxes[c] = (PageBox){ (lw - w) / 2, v->margin, w, h };
        v->content_w = lw;
        v->content_h = v->margin * 2 + h;
    } else if (v->mode == VIEW_TWOUP) {
        // first pass: widest spread
        for (int i = 0; i < v->count; i += 2) {
            float w0, h0; disp_size(v, i, &w0, &h0);
            float w1 = 0; if (i + 1 < v->count) { float h1; disp_size(v, i + 1, &w1, &h1); }
            float roww = w0 + (i + 1 < v->count ? v->gap + w1 : 0);
            if (roww > maxw) maxw = roww;
        }
        float lw = fmaxf2(vw, maxw + v->margin * 2);
        for (int i = 0; i < v->count; i += 2) {
            float w0, h0; disp_size(v, i, &w0, &h0);
            float w1 = 0, h1 = 0; if (i + 1 < v->count) disp_size(v, i + 1, &w1, &h1);
            float roww = w0 + (i + 1 < v->count ? v->gap + w1 : 0);
            float rowh = fmaxf2(h0, h1);
            float x0 = (lw - roww) / 2;
            v->boxes[i] = (PageBox){ x0, cursor + (rowh - h0) / 2, w0, h0 };
            if (i + 1 < v->count)
                v->boxes[i + 1] = (PageBox){ x0 + w0 + v->gap, cursor + (rowh - h1) / 2, w1, h1 };
            cursor += rowh + v->gap;
        }
        v->content_w = lw;
        v->content_h = cursor - v->gap + v->margin;
    } else { // CONTINUOUS
        for (int i = 0; i < v->count; i++) { float w, h; disp_size(v, i, &w, &h); if (w > maxw) maxw = w; }
        float lw = fmaxf2(vw, maxw + v->margin * 2);
        for (int i = 0; i < v->count; i++) {
            float w, h; disp_size(v, i, &w, &h);
            v->boxes[i] = (PageBox){ (lw - w) / 2, cursor, w, h };
            cursor += h + v->gap;
        }
        v->content_w = lw;
        v->content_h = cursor - v->gap + v->margin;
    }

    // clamp scroll
    v->scroll_y = clampf(v->scroll_y, 0, view_max_scroll_y(v));
    float maxsx = fmaxf2(0, v->content_w - vw);
    v->scroll_x = clampf(v->scroll_x, 0, maxsx);
    v->dirty = false;
}

float view_max_scroll_y(View *v) {
    return fmaxf2(0, v->content_h - v->vh);
}

void view_scroll_by(View *v, float dx, float dy) {
    v->scroll_x = clampf(v->scroll_x + dx, 0, fmaxf2(0, v->content_w - v->vw));
    v->scroll_y = clampf(v->scroll_y + dy, 0, view_max_scroll_y(v));
    // in single mode, scrolling past the page edge flips pages
    if (v->mode == VIEW_SINGLE) {
        if (dy > 0 && v->scroll_y >= view_max_scroll_y(v) - 0.5f && v->current < v->count - 1) {
            v->current++; v->scroll_y = 0; v->dirty = true;
        } else if (dy < 0 && v->scroll_y <= 0.5f && v->current > 0) {
            v->current--; v->dirty = true; view_layout(v, v->vw, v->vh);
            v->scroll_y = view_max_scroll_y(v);
        }
    }
}

void view_goto_page(View *v, int page) {
    if (page < 0) page = 0;
    if (page >= v->count) page = v->count - 1;
    v->current = page;
    if (v->mode == VIEW_SINGLE) { v->scroll_y = 0; v->dirty = true; return; }
    view_layout(v, v->vw, v->vh);
    if (v->boxes && page < v->count)
        v->scroll_y = clampf(v->boxes[page].y - v->margin, 0, view_max_scroll_y(v));
}

int view_current_page(View *v) {
    if (v->mode == VIEW_SINGLE || v->count <= 0) return v->current;
    // page whose box covers the content y a third of the way down the viewport
    float probe = v->scroll_y + v->vh * 0.33f;
    int best = v->current;
    for (int i = 0; i < v->count; i++) {
        PageBox b = v->boxes[i];
        if (b.h <= 0) continue;
        if (probe >= b.y && probe < b.y + b.h + v->gap) { best = i; break; }
        if (b.y > probe) { best = i; break; }
    }
    v->current = best;
    return best;
}

void view_visible(View *v, int *first, int *last) {
    *first = 1; *last = 0;
    if (v->count <= 0 || !v->boxes) return;
    if (v->mode == VIEW_SINGLE) { *first = *last = v->current; return; }
    float top = v->scroll_y, bot = v->scroll_y + v->vh;
    int f = -1, l = -1;
    for (int i = 0; i < v->count; i++) {
        PageBox b = v->boxes[i];
        if (b.h <= 0) continue;
        if (b.y + b.h < top || b.y > bot) continue;
        if (f < 0) f = i;
        l = i;
    }
    if (f < 0) { *first = 1; *last = 0; } else { *first = f; *last = l; }
}

bool view_page_rect(View *v, int page, float *sx, float *sy, float *sw, float *sh) {
    if (page < 0 || page >= v->count || !v->boxes) return false;
    PageBox b = v->boxes[page];
    if (b.w <= 0 || b.h <= 0) return false;
    float offx = (v->vw > v->content_w) ? (v->vw - v->content_w) / 2 : 0;
    if (sx) *sx = b.x - v->scroll_x + offx;
    if (sy) *sy = b.y - v->scroll_y;
    if (sw) *sw = b.w;
    if (sh) *sh = b.h;
    return true;
}
