/* dense-dragonslayer - the embedded TrueType faces: metrics, kerning, and a
 * cache of glyphs rasterized by FreeType into atlas pages.
 *
 * Layout uses unhinted design advances (em units), so a text's width does
 * not change with zoom. Glyph bitmaps are rasterized with light (vertical
 * only) hinting at the requested pixel size and a quarter-pixel horizontal
 * phase, like a browser on Linux. Only view_gl.c uses this module. */
#ifndef VW_FONT_H
#define VW_FONT_H

#include "view_gl.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VW_ATLAS_SIZE 2048
#define VW_ATLAS_PAGES 4
/* Sizes are cached in quarter pixels. */
#define VW_FONT_SIZE_STEPS 4
/* Glyphs larger than this are rasterized at it and scaled. */
#define VW_FONT_RASTER_MAX_PX 320
/* Horizontal subpixel phases below VW_FONT_PHASE_MAX_PX. */
#define VW_FONT_PHASES 4
#define VW_FONT_PHASE_MAX_PX 28

typedef struct vw_glyph {
    int page;
    int x, y;     /* in the page, pixels */
    int w, h;     /* 0 for blank glyphs (space) */
    int left;     /* bitmap origin relative to the pen, pixels */
    int top;      /* bitmap top above the baseline, pixels */
} vw_glyph;

int vw_font_init(char *err, size_t err_cap);
void vw_font_shutdown(void);

/* Metrics in em units. Non-printable bytes measure as '?'. */
float vw_font_advance(vw_face face, unsigned char c);
float vw_font_kern(vw_face face, unsigned char left, unsigned char right);
float vw_font_ascent(vw_face face);
float vw_font_descent(vw_face face);

/* The glyph for c at size_q quarter pixels and the given phase, or NULL
 * when it cannot be rasterized. Called by the renderer for every glyph it
 * draws; rasterizes on a miss. frame is the renderer's frame counter, used
 * to evict the least recently used page when the atlas is full. */
const vw_glyph *vw_font_glyph(vw_face face, unsigned char c, int size_q, int phase, uint64_t frame);

/* Called before a page is cleared, so the renderer can draw what it has
 * batched from that page. */
typedef void (*vw_font_evict_fn)(int page);
void vw_font_set_evict_hook(vw_font_evict_fn hook);

/* CPU copies of the atlas pages and the rows changed since the last
 * vw_font_page_clean, for upload. */
const uint8_t *vw_font_page_pixels(int page);
bool vw_font_page_dirty(int page, int *row0, int *row1);
void vw_font_page_clean(int page);

int vw_font_rasterized(void);   /* glyphs rasterized since init */
int vw_font_resets(void);       /* pages evicted since init */

#endif
