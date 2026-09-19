#ifndef PIDI_RASTER_H
#define PIDI_RASTER_H

#include "raylib.h"
#include "pdf.h"
#include <stdbool.h>

// raster.c — asynchronous page rasteriser with an LRU texture cache. A worker
// thread renders requested pages (via pdf_render) to RGBA on the CPU; the main
// thread uploads ready buffers to GL textures and draws them. Pages that aren't
// ready yet simply return NULL (the caller draws a placeholder) until the worker
// catches up, so scrolling/zoom never blocks the UI thread.
//
// The cache is shared by every open tab: a slot is keyed by (document, page), so
// switching tabs doesn't throw away pages the other document already rendered.

// Page tone. PDFium always renders paper-white; the tone is applied to the
// pixels on the way into the cache, so it costs nothing per frame.
enum { TONE_DAY = 0, TONE_NIGHT = 1, TONE_SEPIA = 2, TONE_DIM = 3 };

void raster_init(void);
void raster_shutdown(void);

// Set the tone applied to newly rendered pages. Tone is part of a slot's key, so
// changing it re-renders lazily — the old texture keeps drawing until the new
// one lands (no flash, no explicit cache clear).
void raster_set_tone(int tone);
int  raster_tone(void);

// Begin a frame (advances the LRU clock). Call once per frame before requests.
void raster_begin_frame(void);

// Ask for `p`'s `page` rendered at w×h px (rotate 0..3). priority 0 = most
// urgent. Idempotent; re-requesting different dims triggers a re-render while
// the old texture keeps drawing.
void raster_request(Pdf *p, int page, int w, int h, int rotate, int priority);

// Return a ready texture for `p`'s `page` (uploading a fresh CPU buffer if
// needed), or NULL if nothing is rendered yet. The texture's own size may differ
// from the last request while a re-render is in flight — draw it scaled to the
// page rect.
Texture2D *raster_get(Pdf *p, int page);

// Drop every cached texture/buffer, for every document.
void raster_clear(void);

// Drop just this document's slots (e.g. when its tab closes, or it reopens).
void raster_drop_doc(Pdf *p);

// Force `p`'s `page` to re-render next request (e.g. after editing annotations).
void raster_invalidate(Pdf *p, int page);

#endif
