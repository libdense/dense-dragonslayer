/* dense-dragonslayer - OpenGL batch renderer: antialiased rectangles, lines,
 * discs, rings, triangles, images and TrueType text, in one shader and
 * one buffer.
 *
 * Coordinates are layout units. A transform maps them to drawable pixels
 * (pixel = layout * scale + offset); the canvas sets it per plate, the HUD
 * uses the identity. Edges are antialiased analytically in the fragment
 * shader, so lines and frames stay smooth at every zoom, and text is
 * rasterized by FreeType at the exact on-screen pixel size (view_font.c),
 * so it stays sharp at every zoom.
 *
 * The GL subset is declared in view_gl.c and every entry point is loaded
 * through the platform layer (SDL_GL_GetProcAddress), so the viewer needs no
 * GL headers or loader library. Works on desktop OpenGL 3.3 core and on
 * OpenGL ES 3.0. */
#ifndef VW_GL_H
#define VW_GL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct vw_color {
    float r;
    float g;
    float b;
    float a;
} vw_color;

typedef struct vw_rect {
    float x;
    float y;
    float w;
    float h;
} vw_rect;

/* The embedded faces (view_font_data.h, in this order). */
typedef enum vw_face {
    VW_FACE_SERIF = 0,
    VW_FACE_SERIF_BOLD,
    VW_FACE_SERIF_ITALIC,
    VW_FACE_MONO,
    VW_FACE_MONO_BOLD,
    VW_FACE_COUNT
} vw_face;

/* A face at a size, both in layout units. track is extra space after
 * every glyph but the last (letter spacing). */
typedef struct vw_font {
    vw_face face;
    float size;
    float track;
} vw_font;

vw_font vw_font_make(vw_face face, float size, float track);

/* Layout to pixels: pixel = layout * scale + (ox, oy). */
typedef struct vw_xform {
    double scale;
    double ox;
    double oy;
} vw_xform;

typedef void *(*vw_gl_proc_fn)(const char *name);

/* Loads GL and FreeType, builds the shader and the glyph atlas. gles
 * selects the OpenGL ES 3.0 shader dialect. Returns 0, or -1 with a
 * message in err. */
int vw_gl_init(vw_gl_proc_fn proc, bool gles, char *err, size_t err_cap);
void vw_gl_shutdown(void);
const char *vw_gl_renderer(void);

/* One frame: begin, draw, end (which flushes). The transform is the
 * identity after begin. */
void vw_gl_begin(int width, int height, vw_color clear);
void vw_gl_end(void);
/* Draws everything batched so far (the recorder's hide-UI capture point). */
void vw_gl_flush(void);
void vw_gl_set_xform(vw_xform xform);
vw_xform vw_gl_xform(void);
vw_xform vw_gl_identity(void);
/* While the camera moves, text sizes snap to a coarser ladder so the glyph
 * cache does not rasterize every in-between size; at rest every size is
 * exact. */
void vw_gl_set_motion(bool moving);

/* Line widths never fall below this many pixels, so rules stay visible
 * when zoomed out. */
#define VW_GL_HAIRLINE_PX 0.6f

void vw_gl_rect(vw_rect r, vw_color c);
/* A frame of the given thickness inside r. */
void vw_gl_frame(vw_rect r, float thickness, vw_color c);
/* A dashed frame on r's edges (dash and gap in layout units). */
void vw_gl_frame_dashed(vw_rect r, float thickness, float dash, float gap, vw_color c);
/* Straight line with butt caps. */
void vw_gl_line(float x0, float y0, float x1, float y1, float thickness, vw_color c);
/* Dashed line; the pattern restarts at (x0, y0). */
void vw_gl_line_dashed(float x0, float y0, float x1, float y1, float thickness, float dash, float gap, vw_color c);
/* Polyline through n points with corners rounded to radius (0 = sharp).
 * dash/gap 0 draws it solid. */
void vw_gl_polyline(const float *xy, int n, float thickness, float radius, float dash, float gap, vw_color c);
void vw_gl_disc(float cx, float cy, float radius, vw_color c);
void vw_gl_ring(float cx, float cy, float radius, float thickness, vw_color c);
/* Ring drawn as dashes along its circumference. */
void vw_gl_ring_dashed(float cx, float cy, float radius, float thickness, float dash, float gap, vw_color c);
void vw_gl_triangle(float x0, float y0, float x1, float y1, float x2, float y2, vw_color c);

/* Text. y is the top of the line box (vw_gl_line_height tall); the
 * baseline variant takes the baseline, as a 2D canvas does. Both return
 * the advance width in layout units. Bytes outside printable ASCII draw as
 * '?'. Text smaller than about 2.4 pixels is not drawn (the width is still
 * returned). */
float vw_gl_text(float x, float y, const char *text, vw_font font, vw_color c);
float vw_gl_text_n(float x, float y, const char *text, size_t length, vw_font font, vw_color c);
float vw_gl_text_base(float x, float baseline, const char *text, vw_font font, vw_color c);
/* Text running upward (rotated 90 degrees counter-clockwise), starting at
 * (x, baseline_x) where the baseline is the vertical line x. */
float vw_gl_text_up(float x, float y, const char *text, vw_font font, vw_color c);
float vw_gl_text_width(const char *text, vw_font font);
/* One byte's advance plus the letter spacing (no kerning). */
float vw_gl_glyph_advance(vw_font font, unsigned char c);
float vw_gl_text_width_n(const char *text, size_t length, vw_font font);
float vw_gl_line_height(vw_font font);
float vw_gl_ascent(vw_font font);
/* Distance from the top of the line box to the baseline. */
float vw_gl_baseline(vw_font font);
/* Mean advance of the lowercase letters (exact for the mono faces). */
float vw_gl_char_width(vw_font font);

/* RGBA images (factor matrices, dense dot layers). Returns an id >= 0, or
 * -1 when every slot is in use. */
int vw_gl_image_new(void);
void vw_gl_image_set(int id, const uint8_t *rgba, int width, int height);
void vw_gl_image(int id, vw_rect dst, bool smooth, vw_color tint);
void vw_gl_image_delete(int id);

/* Clips drawing to r (intersected with the current clip) until the
 * matching vw_gl_unclip. Nests up to 16 deep. */
void vw_gl_clip(vw_rect r);
void vw_gl_unclip(void);
/* True when any part of r (layout units) is inside the current clip. */
bool vw_gl_visible(vw_rect r);
/* Reads the finished frame as top-down RGBA rows. */
int vw_gl_read_rgba(int width, int height, uint8_t *out);

/* Counters for the last frame, for --report and the tests. */
typedef struct vw_gl_stats {
    int draw_calls;
    int vertices;
    int glyphs_drawn;
    int glyphs_rasterized;
    int atlas_resets;
} vw_gl_stats;
vw_gl_stats vw_gl_last_stats(void);

#endif
