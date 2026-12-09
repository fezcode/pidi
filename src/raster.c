#include "raster.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
// raster.c needs only Win32 threading; suppress GDI/USER so their symbols
// (Rectangle, CloseWindow, ShowCursor, ...) don't collide with raylib's.
#define WIN32_LEAN_AND_MEAN
#define NOGDI
#define NOUSER
#include <windows.h>
#endif

// Shared across every open tab, so a slot is keyed by (owner, page). 24 slots
// cover the visible spread of one document plus a neighbour tab's last view.
#define CACHE_N 24

typedef struct {
    Pdf *owner;           // NULL = empty slot
    int  page;
    int  want_w, want_h, want_rot, want_tone;
    int  have_w, have_h, have_rot, have_tone;
    uint8_t *rgba;        // worker output (have dims); freed after GL upload
    bool needs_render;
    bool rendering;
    bool ready;           // rgba valid, not yet uploaded
    int  priority;
    unsigned long long used;
    Texture2D tex; bool tex_valid; int tex_w, tex_h;
} Slot;

static Slot s_slots[CACHE_N];
static unsigned long long s_clock;
static int s_tone = TONE_DAY;

#ifdef _WIN32
static CRITICAL_SECTION s_lock;
static CONDITION_VARIABLE s_cv;
static HANDLE s_thread;
static volatile LONG s_running;
#define RLOCK()   EnterCriticalSection(&s_lock)
#define RUNLOCK() LeaveCriticalSection(&s_lock)
#else
#define RLOCK()
#define RUNLOCK()
#endif

static int find_slot(Pdf *p, int page) {
    for (int i = 0; i < CACHE_N; i++) if (s_slots[i].owner == p && s_slots[i].page == page) return i;
    return -1;
}

// pick an empty slot, else the least-recently-used non-rendering slot. main thread.
static int alloc_slot(void) {
    for (int i = 0; i < CACHE_N; i++) if (!s_slots[i].owner) return i;
    int best = -1; unsigned long long oldest = ~0ull;
    for (int i = 0; i < CACHE_N; i++) {
        if (s_slots[i].rendering) continue;
        if (s_slots[i].used < oldest) { oldest = s_slots[i].used; best = i; }
    }
    return best;
}

static void slot_drop_gpu(Slot *s) {   // main thread only
    if (s->tex_valid) { UnloadTexture(s->tex); s->tex_valid = false; }
    free(s->rgba); s->rgba = NULL;
    s->ready = false;
}

static int clamp255(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

// Recolour a rendered page in place, on the worker thread.
//
// NIGHT inverts *luminance* rather than each channel, so a blue heading stays
// blue instead of flipping to orange, then lands the result on pidi's warm
// near-black/parchment pair (paper -> BG0, ink -> TXT).
static void tone_apply(uint8_t *px, int w, int h, int tone) {
    if (tone == TONE_DAY || !px) return;
    size_t n = (size_t)w * (size_t)h;
    for (size_t i = 0; i < n; i++) {
        uint8_t *q = px + i * 4;
        int r = q[0], g = q[1], b = q[2];
        if (tone == TONE_NIGHT) {
            int y = (r * 299 + g * 587 + b * 114) / 1000;
            int d = 255 - 2 * y;                       // shift that inverts luminance
            r = clamp255(r + d); g = clamp255(g + d); b = clamp255(b + d);
            r = 18 + r * 218 / 255;                    // warm the inverted page
            g = 16 + g * 211 / 255;
            b = 13 + b * 196 / 255;
        } else if (tone == TONE_SEPIA) {
            int y = (r * 299 + g * 587 + b * 114) / 1000;
            r = 30 + y * 214 / 255;
            g = 22 + y * 196 / 255;
            b = 10 + y * 160 / 255;
        } else {   // TONE_DIM — same page, less glare
            r = r * 205 / 255; g = g * 198 / 255; b = b * 182 / 255;
        }
        q[0] = (uint8_t)clamp255(r);
        q[1] = (uint8_t)clamp255(g);
        q[2] = (uint8_t)clamp255(b);
    }
}

#ifdef _WIN32
static DWORD WINAPI worker(LPVOID arg) {
    (void)arg;
    while (InterlockedCompareExchange(&s_running, 1, 1)) {
        RLOCK();
        int pick = -1, bestpri = 1 << 30;
        for (int i = 0; i < CACHE_N; i++) {
            if (s_slots[i].needs_render && !s_slots[i].rendering && s_slots[i].owner) {
                if (s_slots[i].priority < bestpri) { bestpri = s_slots[i].priority; pick = i; }
            }
        }
        if (pick < 0) {
            SleepConditionVariableCS(&s_cv, &s_lock, 200);
            RUNLOCK();
            continue;
        }
        Slot *s = &s_slots[pick];
        Pdf *owner = s->owner;
        int page = s->page, w = s->want_w, h = s->want_h, rot = s->want_rot, tone = s->want_tone;
        s->rendering = true; s->needs_render = false;
        RUNLOCK();

        uint8_t *buf = (uint8_t *)malloc((size_t)w * h * 4);
        bool ok = buf && pdf_render(owner, page, w, h, rot, buf);
        if (ok) tone_apply(buf, w, h, tone);

        RLOCK();
        // still the same page wanting the same render? otherwise discard.
        if (ok && s->owner == owner && s->page == page &&
            s->want_w == w && s->want_h == h && s->want_rot == rot && s->want_tone == tone) {
            free(s->rgba);
            s->rgba = buf; s->have_w = w; s->have_h = h; s->have_rot = rot; s->have_tone = tone;
            s->ready = true;
        } else {
            free(buf);
        }
        s->rendering = false;
        RUNLOCK();
    }
    return 0;
}
#endif

void raster_init(void) {
    for (int i = 0; i < CACHE_N; i++) { s_slots[i].owner = NULL; s_slots[i].page = -1; }
#ifdef _WIN32
    InitializeCriticalSection(&s_lock);
    InitializeConditionVariable(&s_cv);
    s_running = 1;
    s_thread = CreateThread(NULL, 0, worker, NULL, 0, NULL);
#endif
}

void raster_shutdown(void) {
#ifdef _WIN32
    InterlockedExchange(&s_running, 0);
    WakeAllConditionVariable(&s_cv);
    if (s_thread) { WaitForSingleObject(s_thread, 2000); CloseHandle(s_thread); s_thread = NULL; }
    RLOCK();
#endif
    for (int i = 0; i < CACHE_N; i++) { slot_drop_gpu(&s_slots[i]); s_slots[i].owner = NULL; s_slots[i].page = -1; }
#ifdef _WIN32
    RUNLOCK();
    DeleteCriticalSection(&s_lock);
#endif
}

void raster_set_tone(int tone) {
    if (tone < TONE_DAY || tone > TONE_DIM) tone = TONE_DAY;
    RLOCK(); s_tone = tone; RUNLOCK();
#ifdef _WIN32
    WakeAllConditionVariable(&s_cv);
#endif
}

int raster_tone(void) { return s_tone; }

// Drop slots matching `owner`, or every slot when `owner` is NULL. Waits out any
// in-flight render first so the worker never writes into a slot we just freed.
static void drop_where(Pdf *owner) {
#ifdef _WIN32
    RLOCK();
    bool busy;
    do {
        busy = false;
        for (int i = 0; i < CACHE_N; i++)
            if (s_slots[i].rendering && (!owner || s_slots[i].owner == owner)) busy = true;
        if (busy) { RUNLOCK(); Sleep(1); RLOCK(); }
    } while (busy);
#endif
    for (int i = 0; i < CACHE_N; i++) {
        if (owner && s_slots[i].owner != owner) continue;
        slot_drop_gpu(&s_slots[i]);
        s_slots[i].owner = NULL; s_slots[i].page = -1;
        s_slots[i].needs_render = false; s_slots[i].ready = false;
    }
#ifdef _WIN32
    RUNLOCK();
#endif
}

void raster_clear(void)             { drop_where(NULL); }
void raster_drop_doc(Pdf *p)        { if (p) drop_where(p); }

void raster_begin_frame(void) { s_clock++; }

void raster_invalidate(Pdf *p, int page) {
    RLOCK();
    int i = find_slot(p, page);
    if (i >= 0 && !s_slots[i].rendering) {
        // force a re-render: drop GPU + mark dims unmet
        slot_drop_gpu(&s_slots[i]);
        s_slots[i].have_w = s_slots[i].have_h = 0;
        s_slots[i].tex_w = s_slots[i].tex_h = 0;
        s_slots[i].needs_render = false;   // next raster_request will re-request
    }
    RUNLOCK();
}

void raster_request(Pdf *p, int page, int w, int h, int rotate, int priority) {
    if (!p || page < 0 || w <= 0 || h <= 0) return;
    RLOCK();
    int i = find_slot(p, page);
    if (i < 0) {
        i = alloc_slot();
        if (i < 0) { RUNLOCK(); return; }   // everything busy; skip this frame
        if (s_slots[i].owner) slot_drop_gpu(&s_slots[i]);
        s_slots[i].owner = p;
        s_slots[i].page = page;
        s_slots[i].have_w = s_slots[i].have_h = 0;
        s_slots[i].needs_render = false;
        s_slots[i].ready = false;
    }
    Slot *s = &s_slots[i];
    int rot = rotate & 3, tone = s_tone;
    s->used = s_clock;
    s->priority = priority;
    // need a render if dims/rotation/tone differ from what we have (or are getting)
    bool have_match = (s->have_w == w && s->have_h == h && s->have_rot == rot &&
                       s->have_tone == tone && (s->ready || s->tex_valid));
    bool in_flight = (s->want_w == w && s->want_h == h && s->want_rot == rot &&
                      s->want_tone == tone && (s->rendering || s->needs_render));
    if (!have_match && !in_flight) {
        s->want_w = w; s->want_h = h; s->want_rot = rot; s->want_tone = tone;
        s->needs_render = true;
    }
    RUNLOCK();
#ifdef _WIN32
    WakeAllConditionVariable(&s_cv);
#endif
}

Texture2D *raster_get(Pdf *p, int page) {
    RLOCK();
    int i = find_slot(p, page);
    if (i < 0) { RUNLOCK(); return NULL; }
    Slot *s = &s_slots[i];
    s->used = s_clock;
    if (s->ready && s->rgba) {
        // upload on the main thread
        if (s->tex_valid && s->tex_w == s->have_w && s->tex_h == s->have_h) {
            UpdateTexture(s->tex, s->rgba);
            GenTextureMipmaps(&s->tex);
        } else {
            if (s->tex_valid) UnloadTexture(s->tex);
            Image im = { s->rgba, s->have_w, s->have_h, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8 };
            s->tex = LoadTextureFromImage(im);
            // Mipmapped: the same raster serves the canvas (2x down) and a thumbnail
            // (10x down); plain bilinear would alias badly on the small one.
            GenTextureMipmaps(&s->tex);
            SetTextureFilter(s->tex, TEXTURE_FILTER_TRILINEAR);
            s->tex_valid = true; s->tex_w = s->have_w; s->tex_h = s->have_h;
        }
        free(s->rgba); s->rgba = NULL; s->ready = false;
    }
    Texture2D *t = s->tex_valid ? &s->tex : NULL;
    RUNLOCK();
    return t;
}
