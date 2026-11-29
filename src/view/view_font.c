/* dense-dragonslayer - TrueType faces and the glyph cache (see view_font.h). */
#include "view_font.h"

#include "view_font_data.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_ADVANCES_H

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VW_GLYPHS (VW_FONT_LAST - VW_FONT_FIRST + 1)
#define VW_CACHE_SLOTS 16384u /* power of two */
#define VW_CACHE_MAX_LOAD 12000u
#define VW_SHELVES_MAX 256
#define VW_GLYPH_PAD 1
#define VW_SHELF_SLACK 1.25f
#define VW_FT_UNITS 64
/* Coverage tuning (1 = FreeType's linear coverage, which matches how
 * Chromium on Linux draws this face on paper; above 1 thickens strokes). */
#define VW_FONT_GAMMA 1.0

typedef struct vw_shelf {
    int y, h, x;
} vw_shelf;

typedef struct vw_page {
    uint8_t *pixels;
    vw_shelf shelves[VW_SHELVES_MAX];
    int shelf_count;
    int bottom;          /* first row below the last shelf */
    uint32_t generation; /* bumped when the page is cleared */
    uint64_t last_used;  /* frame of the last glyph drawn from it */
    int dirty0, dirty1;  /* changed rows [dirty0, dirty1), empty when equal */
} vw_page;

typedef struct vw_slot {
    uint32_t key;      /* 0 = empty */
    uint32_t generation;
    vw_glyph glyph;
} vw_slot;

typedef struct vw_face_info {
    FT_Face ft;
    float advance[VW_GLYPHS];
    FT_UInt index[VW_GLYPHS];
    short kern[VW_GLYPHS][VW_GLYPHS]; /* font units */
    float upem;
    float ascent, descent;
} vw_face_info;

static struct {
    bool ready;
    FT_Library library;
    vw_face_info faces[VW_FACE_COUNT];
    vw_page pages[VW_ATLAS_PAGES];
    int current;
    vw_slot *slots;
    unsigned used;
    vw_font_evict_fn evict;
    uint8_t gamma[256];
    int rasterized;
    int resets;
} vw_cache;

static int vw_glyph_slot(unsigned char c)
{
    if (c < VW_FONT_FIRST || c > VW_FONT_LAST) {
        c = '?';
    }
    return c - VW_FONT_FIRST;
}

int vw_font_init(char *err, size_t err_cap)
{
    int f;
    int i;
    if (VW_FONT_DATA_FACES != VW_FACE_COUNT) {
        (void)snprintf(err, err_cap, "font data has %d faces, the renderer expects %d", VW_FONT_DATA_FACES, VW_FACE_COUNT);
        return -1;
    }
    memset(&vw_cache, 0, sizeof(vw_cache));
    if (FT_Init_FreeType(&vw_cache.library) != 0) {
        (void)snprintf(err, err_cap, "FreeType initialization failed");
        return -1;
    }
    for (f = 0; f < VW_FACE_COUNT; ++f) {
        const vw_font_data_face *data = &vw_font_data_faces[f];
        vw_face_info *info = &vw_cache.faces[f];
        size_t k;
        if (FT_New_Memory_Face(vw_cache.library, data->ttf, (FT_Long)data->ttf_size, 0, &info->ft) != 0) {
            (void)snprintf(err, err_cap, "FreeType cannot open the embedded face %s", data->name);
            vw_font_shutdown();
            return -1;
        }
        info->upem = (float)info->ft->units_per_EM;
        info->ascent = (float)info->ft->ascender / info->upem;
        info->descent = (float)-info->ft->descender / info->upem;
        for (i = 0; i < VW_GLYPHS; ++i) {
            FT_Fixed advance = 0;
            info->index[i] = FT_Get_Char_Index(info->ft, (FT_ULong)(i + VW_FONT_FIRST));
            if (info->index[i] == 0 || FT_Get_Advance(info->ft, info->index[i], FT_LOAD_NO_SCALE, &advance) != 0) {
                (void)snprintf(err, err_cap, "embedded face %s has no glyph for byte %d", data->name, i + VW_FONT_FIRST);
                vw_font_shutdown();
                return -1;
            }
            info->advance[i] = (float)advance / info->upem;
        }
        for (k = 0; k < data->kern_count; ++k) {
            const vw_font_kern_pair *pair = &data->kern[k];
            if (pair->left >= VW_FONT_FIRST && pair->left <= VW_FONT_LAST && pair->right >= VW_FONT_FIRST &&
                pair->right <= VW_FONT_LAST) {
                info->kern[pair->left - VW_FONT_FIRST][pair->right - VW_FONT_FIRST] = pair->value;
            }
        }
    }
    vw_cache.slots = calloc(VW_CACHE_SLOTS, sizeof(*vw_cache.slots));
    if (vw_cache.slots == NULL) {
        (void)snprintf(err, err_cap, "out of memory for the glyph cache");
        vw_font_shutdown();
        return -1;
    }
    for (i = 0; i < VW_ATLAS_PAGES; ++i) {
        vw_cache.pages[i].pixels = calloc((size_t)VW_ATLAS_SIZE * VW_ATLAS_SIZE, 1);
        if (vw_cache.pages[i].pixels == NULL) {
            (void)snprintf(err, err_cap, "out of memory for the glyph atlas");
            vw_font_shutdown();
            return -1;
        }
        vw_cache.pages[i].generation = 1;
    }
    for (i = 0; i < 256; ++i) {
        double v = pow((double)i / 255.0, 1.0 / VW_FONT_GAMMA);
        vw_cache.gamma[i] = (uint8_t)lround(v * 255.0);
    }
    vw_cache.ready = true;
    return 0;
}

void vw_font_shutdown(void)
{
    int i;
    for (i = 0; i < VW_FACE_COUNT; ++i) {
        if (vw_cache.faces[i].ft != NULL) {
            FT_Done_Face(vw_cache.faces[i].ft);
        }
    }
    if (vw_cache.library != NULL) {
        FT_Done_FreeType(vw_cache.library);
    }
    for (i = 0; i < VW_ATLAS_PAGES; ++i) {
        free(vw_cache.pages[i].pixels);
    }
    free(vw_cache.slots);
    memset(&vw_cache, 0, sizeof(vw_cache));
}

float vw_font_advance(vw_face face, unsigned char c)
{
    return vw_cache.faces[face].advance[vw_glyph_slot(c)];
}

float vw_font_kern(vw_face face, unsigned char left, unsigned char right)
{
    const vw_face_info *info = &vw_cache.faces[face];
    return (float)info->kern[vw_glyph_slot(left)][vw_glyph_slot(right)] / info->upem;
}

float vw_font_ascent(vw_face face)
{
    return vw_cache.faces[face].ascent;
}

float vw_font_descent(vw_face face)
{
    return vw_cache.faces[face].descent;
}

void vw_font_set_evict_hook(vw_font_evict_fn hook)
{
    vw_cache.evict = hook;
}

const uint8_t *vw_font_page_pixels(int page)
{
    return vw_cache.pages[page].pixels;
}

bool vw_font_page_dirty(int page, int *row0, int *row1)
{
    const vw_page *p = &vw_cache.pages[page];
    if (p->dirty1 <= p->dirty0) {
        return false;
    }
    *row0 = p->dirty0;
    *row1 = p->dirty1;
    return true;
}

void vw_font_page_clean(int page)
{
    vw_cache.pages[page].dirty0 = 0;
    vw_cache.pages[page].dirty1 = 0;
}

int vw_font_rasterized(void)
{
    return vw_cache.rasterized;
}

int vw_font_resets(void)
{
    return vw_cache.resets;
}

static void vw_page_mark(vw_page *p, int y0, int y1)
{
    if (p->dirty1 <= p->dirty0) {
        p->dirty0 = y0;
        p->dirty1 = y1;
        return;
    }
    if (y0 < p->dirty0) {
        p->dirty0 = y0;
    }
    if (y1 > p->dirty1) {
        p->dirty1 = y1;
    }
}

static void vw_page_clear(int index)
{
    vw_page *p = &vw_cache.pages[index];
    if (vw_cache.evict != NULL) {
        vw_cache.evict(index);
    }
    memset(p->pixels, 0, (size_t)VW_ATLAS_SIZE * VW_ATLAS_SIZE);
    p->shelf_count = 0;
    p->bottom = 0;
    p->generation++;
    vw_page_mark(p, 0, VW_ATLAS_SIZE);
    vw_cache.resets++;
}

/* Finds room for a w x h box in page index; -1 when it is full. */
static int vw_page_alloc(int index, int w, int h, int *x, int *y)
{
    vw_page *p = &vw_cache.pages[index];
    int i;
    int best = -1;
    for (i = 0; i < p->shelf_count; ++i) {
        vw_shelf *s = &p->shelves[i];
        if (s->h >= h && (float)s->h <= (float)h * VW_SHELF_SLACK + 2.0f && s->x + w <= VW_ATLAS_SIZE) {
            if (best < 0 || s->h < p->shelves[best].h) {
                best = i;
            }
        }
    }
    if (best < 0) {
        if (p->bottom + h > VW_ATLAS_SIZE || p->shelf_count >= VW_SHELVES_MAX) {
            return -1;
        }
        best = p->shelf_count++;
        p->shelves[best].y = p->bottom;
        p->shelves[best].h = h;
        p->shelves[best].x = 0;
        p->bottom += h;
    }
    *x = p->shelves[best].x;
    *y = p->shelves[best].y;
    p->shelves[best].x += w;
    return 0;
}

/* Every cached glyph and page is dropped when the table gets crowded. */
static void vw_cache_reset(void)
{
    int i;
    memset(vw_cache.slots, 0, VW_CACHE_SLOTS * sizeof(*vw_cache.slots));
    vw_cache.used = 0;
    for (i = 0; i < VW_ATLAS_PAGES; ++i) {
        vw_page_clear(i);
    }
    vw_cache.current = 0;
}

static uint32_t vw_glyph_key(vw_face face, unsigned char c, int size_q, int phase)
{
    /* size_q < 2^18, phase < 4, slot < 128, face < 8; never 0 */
    return ((uint32_t)size_q << 14) | ((uint32_t)phase << 12) | ((uint32_t)vw_glyph_slot(c) << 4) | ((uint32_t)face << 1) | 1u;
}

static uint32_t vw_hash(uint32_t key)
{
    key ^= key >> 16;
    key *= 0x7feb352du;
    key ^= key >> 15;
    key *= 0x846ca68bu;
    key ^= key >> 16;
    return key;
}

static int vw_rasterize(vw_face face, unsigned char c, int size_q, int phase, vw_glyph *out)
{
    vw_face_info *info = &vw_cache.faces[face];
    FT_GlyphSlot slot;
    FT_Bitmap *bitmap;
    int x = 0;
    int y = 0;
    int row;
    int attempt;
    memset(out, 0, sizeof(*out));
    if (FT_Set_Char_Size(info->ft, 0, (FT_F26Dot6)((size_q * VW_FT_UNITS) / VW_FONT_SIZE_STEPS), 72, 72) != 0) {
        return -1;
    }
    if (FT_Load_Glyph(info->ft, info->index[vw_glyph_slot(c)], FT_LOAD_TARGET_LIGHT | FT_LOAD_NO_BITMAP) != 0) {
        return -1;
    }
    slot = info->ft->glyph;
    if (slot->format == FT_GLYPH_FORMAT_OUTLINE && phase > 0) {
        FT_Outline_Translate(&slot->outline, (FT_Pos)(phase * VW_FT_UNITS / VW_FONT_PHASES), 0);
    }
    if (FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL) != 0) {
        return -1;
    }
    bitmap = &slot->bitmap;
    out->left = slot->bitmap_left;
    out->top = slot->bitmap_top;
    out->w = (int)bitmap->width;
    out->h = (int)bitmap->rows;
    vw_cache.rasterized++;
    if (out->w == 0 || out->h == 0) {
        out->w = 0;
        out->h = 0;
        return 0;
    }
    if (out->w + 2 * VW_GLYPH_PAD > VW_ATLAS_SIZE || out->h + 2 * VW_GLYPH_PAD > VW_ATLAS_SIZE) {
        return -1;
    }
    /* Current page, then the others, then evict the least recently used. */
    for (attempt = 0; attempt <= VW_ATLAS_PAGES; ++attempt) {
        int page = vw_cache.current;
        if (attempt == VW_ATLAS_PAGES) {
            int i;
            page = 0;
            for (i = 1; i < VW_ATLAS_PAGES; ++i) {
                if (vw_cache.pages[i].last_used < vw_cache.pages[page].last_used) {
                    page = i;
                }
            }
            vw_page_clear(page);
        } else {
            page = (vw_cache.current + attempt) % VW_ATLAS_PAGES;
        }
        if (vw_page_alloc(page, out->w + 2 * VW_GLYPH_PAD, out->h + 2 * VW_GLYPH_PAD, &x, &y) == 0) {
            vw_cache.current = page;
            out->page = page;
            break;
        }
    }
    if (attempt > VW_ATLAS_PAGES) {
        return -1;
    }
    out->x = x + VW_GLYPH_PAD;
    out->y = y + VW_GLYPH_PAD;
    for (row = 0; row < out->h; ++row) {
        const unsigned char *src = bitmap->buffer + (ptrdiff_t)row * bitmap->pitch;
        uint8_t *dst = vw_cache.pages[out->page].pixels + (size_t)(out->y + row) * VW_ATLAS_SIZE + (size_t)out->x;
        int col;
        for (col = 0; col < out->w; ++col) {
            dst[col] = vw_cache.gamma[src[col]];
        }
    }
    vw_page_mark(&vw_cache.pages[out->page], out->y, out->y + out->h);
    return 0;
}

const vw_glyph *vw_font_glyph(vw_face face, unsigned char c, int size_q, int phase, uint64_t frame)
{
    uint32_t key;
    uint32_t i;
    vw_slot *slot = NULL;
    if (!vw_cache.ready || face < 0 || face >= VW_FACE_COUNT || size_q <= 0) {
        return NULL;
    }
    key = vw_glyph_key(face, c, size_q, phase);
    for (i = vw_hash(key) & (VW_CACHE_SLOTS - 1u);; i = (i + 1u) & (VW_CACHE_SLOTS - 1u)) {
        vw_slot *s = &vw_cache.slots[i];
        if (s->key == key) {
            slot = s;
            break;
        }
        if (s->key == 0) {
            break;
        }
    }
    if (slot != NULL) {
        vw_page *page = &vw_cache.pages[slot->glyph.page];
        if (slot->glyph.w == 0 || slot->generation == page->generation) {
            page->last_used = frame;
            return &slot->glyph;
        }
    } else {
        if (vw_cache.used >= VW_CACHE_MAX_LOAD) {
            vw_cache_reset();
        }
        for (i = vw_hash(key) & (VW_CACHE_SLOTS - 1u); vw_cache.slots[i].key != 0; i = (i + 1u) & (VW_CACHE_SLOTS - 1u)) {
        }
        slot = &vw_cache.slots[i];
        slot->key = key;
        vw_cache.used++;
    }
    if (vw_rasterize(face, c, size_q, phase, &slot->glyph) != 0) {
        memset(&slot->glyph, 0, sizeof(slot->glyph));
        slot->generation = 0;
        return NULL;
    }
    slot->generation = vw_cache.pages[slot->glyph.page].generation;
    vw_cache.pages[slot->glyph.page].last_used = frame;
    return &slot->glyph;
}
