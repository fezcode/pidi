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

void raster_init(Pdf *p);
void raster_shutdown(void);

// Begin a frame (advances the LRU clock). Call once per frame before requests.
void raster_begin_frame(void);

// Ask for `page` rendered at w×h px (rotate 0..3). priority 0 = most urgent.
// Idempotent; re-requesting different dims triggers a re-render while the old
// texture keeps drawing.
void raster_request(Pdf *p, int page, int w, int h, int rotate, int priority);

// Return a ready texture for `page` (uploading a fresh CPU buffer if needed), or
// NULL if nothing is rendered yet. The texture's own size may differ from the
// last request while a re-render is in flight — draw it scaled to the page rect.
Texture2D *raster_get(int page);

// Drop every cached texture/buffer (e.g. on document close).
void raster_clear(void);

// Force `page` to re-render next request (e.g. after editing its annotations).
void raster_invalidate(int page);

#endif
