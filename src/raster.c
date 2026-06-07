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

#define CACHE_N 14

typedef struct {
    int  page;            // -1 = empty
    int  want_w, want_h, want_rot;
    int  have_w, have_h;
    uint8_t *rgba;        // worker output (have dims); freed after GL upload
    bool needs_render;
    bool rendering;
    bool ready;           // rgba valid, not yet uploaded
    int  priority;
    unsigned long long used;
    Texture2D tex; bool tex_valid; int tex_w, tex_h;
} Slot;

static Slot s_slots[CACHE_N];
static Pdf *s_pdf;
static unsigned long long s_clock;

#ifdef _WIN32
static CRITICAL_SECTION s_lock;
static CONDITION_VARIABLE s_cv;
static HANDLE s_thread;
static volatile LONG s_running;
#define RLOCK()   EnterCriticalSection(&s_lock)
#define RUNLOCK() LeaveCriticalSection(&s_lock)
#endif

static int find_slot(int page) {
    for (int i = 0; i < CACHE_N; i++) if (s_slots[i].page == page) return i;
    return -1;
}

// pick an empty slot, else the least-recently-used non-rendering slot. main thread.
static int alloc_slot(void) {
    for (int i = 0; i < CACHE_N; i++) if (s_slots[i].page < 0) return i;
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

#ifdef _WIN32
static DWORD WINAPI worker(LPVOID arg) {
    (void)arg;
    while (InterlockedCompareExchange(&s_running, 1, 1)) {
        RLOCK();
        int pick = -1, bestpri = 1 << 30;
        for (int i = 0; i < CACHE_N; i++) {
            if (s_slots[i].needs_render && !s_slots[i].rendering && s_slots[i].page >= 0) {
                if (s_slots[i].priority < bestpri) { bestpri = s_slots[i].priority; pick = i; }
            }
        }
        if (pick < 0) {
            SleepConditionVariableCS(&s_cv, &s_lock, 200);
            RUNLOCK();
            continue;
        }
        Slot *s = &s_slots[pick];
        int page = s->page, w = s->want_w, h = s->want_h, rot = s->want_rot;
        s->rendering = true; s->needs_render = false;
        RUNLOCK();

        uint8_t *buf = (uint8_t *)malloc((size_t)w * h * 4);
        bool ok = buf && pdf_render(s_pdf, page, w, h, rot, buf);

        RLOCK();
        // still the same page wanting the same dims? otherwise discard.
        if (ok && s->page == page && s->want_w == w && s->want_h == h && s->want_rot == rot) {
            free(s->rgba);
            s->rgba = buf; s->have_w = w; s->have_h = h;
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

void raster_init(Pdf *p) {
    s_pdf = p;
    for (int i = 0; i < CACHE_N; i++) { s_slots[i].page = -1; }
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
    for (int i = 0; i < CACHE_N; i++) { slot_drop_gpu(&s_slots[i]); s_slots[i].page = -1; }
#ifdef _WIN32
    RUNLOCK();
    DeleteCriticalSection(&s_lock);
#endif
}

void raster_clear(void) {
#ifdef _WIN32
    RLOCK();
    // wait out any in-flight render so the worker doesn't write a freed slot
    bool busy;
    do {
        busy = false;
        for (int i = 0; i < CACHE_N; i++) if (s_slots[i].rendering) busy = true;
        if (busy) { RUNLOCK(); Sleep(1); RLOCK(); }
    } while (busy);
#endif
    for (int i = 0; i < CACHE_N; i++) {
        slot_drop_gpu(&s_slots[i]);
        s_slots[i].page = -1; s_slots[i].needs_render = false; s_slots[i].ready = false;
    }
#ifdef _WIN32
    RUNLOCK();
#endif
}

void raster_begin_frame(void) { s_clock++; }

void raster_invalidate(int page) {
    RLOCK();
    int i = find_slot(page);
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
    if (page < 0 || w <= 0 || h <= 0) return;
    (void)p;
    RLOCK();
    int i = find_slot(page);
    if (i < 0) {
        i = alloc_slot();
        if (i < 0) { RUNLOCK(); return; }   // everything busy; skip this frame
        if (s_slots[i].page >= 0) slot_drop_gpu(&s_slots[i]);
        s_slots[i].page = page;
        s_slots[i].have_w = s_slots[i].have_h = 0;
        s_slots[i].needs_render = false;
        s_slots[i].ready = false;
    }
    Slot *s = &s_slots[i];
    s->used = s_clock;
    s->priority = priority;
    // need a render if dims/rotation differ from what we have/are-getting
    bool have_match = (s->have_w == w && s->have_h == h && s->ready) ||
                      (s->tex_valid && s->tex_w == w && s->tex_h == h && !s->ready && !s->needs_render && !s->rendering);
    if (!have_match && !(s->want_w == w && s->want_h == h && s->want_rot == (rotate & 3) && (s->rendering || s->needs_render))) {
        s->want_w = w; s->want_h = h; s->want_rot = rotate & 3;
        s->needs_render = true;
    }
    RUNLOCK();
#ifdef _WIN32
    WakeAllConditionVariable(&s_cv);
#endif
}

Texture2D *raster_get(int page) {
    RLOCK();
    int i = find_slot(page);
    if (i < 0) { RUNLOCK(); return NULL; }
    Slot *s = &s_slots[i];
    s->used = s_clock;
    if (s->ready && s->rgba) {
        // upload on the main thread
        if (s->tex_valid && s->tex_w == s->have_w && s->tex_h == s->have_h) {
            UpdateTexture(s->tex, s->rgba);
        } else {
            if (s->tex_valid) UnloadTexture(s->tex);
            Image im = { s->rgba, s->have_w, s->have_h, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8 };
            s->tex = LoadTextureFromImage(im);
            SetTextureFilter(s->tex, TEXTURE_FILTER_BILINEAR);
            s->tex_valid = true; s->tex_w = s->have_w; s->tex_h = s->have_h;
        }
        free(s->rgba); s->rgba = NULL; s->ready = false;
    }
    Texture2D *t = s->tex_valid ? &s->tex : NULL;
    RUNLOCK();
    return t;
}
