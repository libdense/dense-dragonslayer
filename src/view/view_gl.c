/* dense-dragonslayer - OpenGL batch renderer (see view_gl.h). */
#include "view_gl.h"

#include "view_font.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
#define VW_GLAPI __stdcall
#else
#define VW_GLAPI
#endif

typedef unsigned int GLenum;
typedef unsigned int GLuint;
typedef int GLint;
typedef int GLsizei;
typedef float GLfloat;
typedef char GLchar;
typedef unsigned char GLboolean;
typedef unsigned int GLbitfield;
typedef ptrdiff_t GLsizeiptr;
typedef ptrdiff_t GLintptr;

#define GL_FALSE 0
#define GL_TRIANGLES 0x0004
#define GL_SRC_ALPHA 0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_ONE 1
#define GL_BLEND 0x0BE2
#define GL_SCISSOR_TEST 0x0C11
#define GL_UNPACK_ALIGNMENT 0x0CF5
#define GL_PACK_ALIGNMENT 0x0D05
#define GL_TEXTURE_2D 0x0DE1
#define GL_UNSIGNED_BYTE 0x1401
#define GL_FLOAT 0x1406
#define GL_RED 0x1903
#define GL_RGBA 0x1908
#define GL_RGBA8 0x8058
#define GL_RENDERER 0x1F01
#define GL_NEAREST 0x2600
#define GL_LINEAR 0x2601
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_COLOR_BUFFER_BIT 0x00004000
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_R8 0x8229
#define GL_TEXTURE0 0x84C0
#define GL_TEXTURE1 0x84C1
#define GL_ARRAY_BUFFER 0x8892
#define GL_STREAM_DRAW 0x88E0
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82

#define VW_FLOATS_PER_VERTEX 12
#define VW_BATCH_VERTICES 49152 /* multiple of 6: whole quads */
#define VW_INFO_LOG_MAX 1024
#define VW_CLIP_DEPTH 16
#define VW_IMAGES 16
#define VW_LINE_EM 1.30f
#define VW_TEXT_MIN_PX 2.4f
#define VW_PI 3.14159265358979323846
#define VW_ARC_STEP_PX 2.5   /* chord length when flattening arcs */
#define VW_ARC_SEGMENTS_MAX 64

/* Fragment modes, passed in the vertex's extra.x. */
#define VW_MODE_FLAT 0.0f
#define VW_MODE_GLYPH 1.0f
#define VW_MODE_LINE 2.0f
#define VW_MODE_DISC 3.0f
#define VW_MODE_RECT 4.0f
#define VW_MODE_IMAGE 5.0f

#define VW_GL_FUNCTIONS(X)                                                                                         \
    X(void, glViewport, (GLint x, GLint y, GLsizei w, GLsizei h))                                                \
    X(void, glClearColor, (GLfloat r, GLfloat g, GLfloat b, GLfloat a))                                          \
    X(void, glClear, (GLbitfield mask))                                                                          \
    X(void, glEnable, (GLenum cap))                                                                              \
    X(void, glDisable, (GLenum cap))                                                                             \
    X(void, glBlendFunc, (GLenum s, GLenum d))                                                                   \
    X(void, glBlendFuncSeparate, (GLenum sc, GLenum dc, GLenum sa, GLenum da))                                   \
    X(void, glScissor, (GLint x, GLint y, GLsizei w, GLsizei h))                                                 \
    X(void, glGenVertexArrays, (GLsizei n, GLuint * arrays))                                                     \
    X(void, glBindVertexArray, (GLuint array))                                                                   \
    X(void, glDeleteVertexArrays, (GLsizei n, const GLuint *arrays))                                             \
    X(void, glGenBuffers, (GLsizei n, GLuint * buffers))                                                         \
    X(void, glBindBuffer, (GLenum target, GLuint buffer))                                                        \
    X(void, glDeleteBuffers, (GLsizei n, const GLuint *buffers))                                                 \
    X(void, glBufferData, (GLenum target, GLsizeiptr size, const void *data, GLenum usage))                      \
    X(void, glBufferSubData, (GLenum target, GLintptr offset, GLsizeiptr size, const void *data))                \
    X(void, glVertexAttribPointer, (GLuint i, GLint n, GLenum type, GLboolean norm, GLsizei stride, const void *p)) \
    X(void, glEnableVertexAttribArray, (GLuint index))                                                           \
    X(GLuint, glCreateShader, (GLenum type))                                                                     \
    X(void, glShaderSource, (GLuint s, GLsizei n, const GLchar *const *src, const GLint *len))                   \
    X(void, glCompileShader, (GLuint s))                                                                         \
    X(void, glGetShaderiv, (GLuint s, GLenum pname, GLint * out))                                                \
    X(void, glGetShaderInfoLog, (GLuint s, GLsizei cap, GLsizei * len, GLchar * log))                           \
    X(void, glDeleteShader, (GLuint s))                                                                          \
    X(GLuint, glCreateProgram, (void))                                                                           \
    X(void, glAttachShader, (GLuint p, GLuint s))                                                                \
    X(void, glLinkProgram, (GLuint p))                                                                           \
    X(void, glGetProgramiv, (GLuint p, GLenum pname, GLint * out))                                               \
    X(void, glGetProgramInfoLog, (GLuint p, GLsizei cap, GLsizei * len, GLchar * log))                          \
    X(void, glDeleteProgram, (GLuint p))                                                                         \
    X(void, glUseProgram, (GLuint p))                                                                            \
    X(GLint, glGetUniformLocation, (GLuint p, const GLchar *name))                                               \
    X(void, glUniform2f, (GLint loc, GLfloat a, GLfloat b))                                                      \
    X(void, glUniform1i, (GLint loc, GLint v))                                                                   \
    X(void, glBindAttribLocation, (GLuint p, GLuint index, const GLchar *name))                                  \
    X(void, glGenTextures, (GLsizei n, GLuint * textures))                                                       \
    X(void, glDeleteTextures, (GLsizei n, const GLuint *textures))                                               \
    X(void, glBindTexture, (GLenum target, GLuint texture))                                                      \
    X(void, glActiveTexture, (GLenum unit))                                                                      \
    X(void, glTexImage2D, (GLenum t, GLint l, GLint inner, GLsizei w, GLsizei h, GLint b, GLenum f, GLenum ty,  \
                           const void *data))                                                                    \
    X(void, glTexSubImage2D, (GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum ty,   \
                              const void *data))                                                                 \
    X(void, glTexParameteri, (GLenum target, GLenum pname, GLint value))                                         \
    X(void, glPixelStorei, (GLenum pname, GLint value))                                                          \
    X(void, glDrawArrays, (GLenum mode, GLint first, GLsizei count))                                             \
    X(void, glReadPixels, (GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum ty, void *data))            \
    X(void, glFinish, (void))                                                                                    \
    X(const unsigned char *, glGetString, (GLenum name))

#define VW_DECLARE(ret, name, args)                                                                                \
    typedef ret(VW_GLAPI *name##_fn) args;                                                                       \
    static name##_fn vw_##name;
VW_GL_FUNCTIONS(VW_DECLARE)
#undef VW_DECLARE

typedef struct vw_irect {
    int x0, y0, x1, y1; /* pixels, x1/y1 exclusive */
} vw_irect;

typedef struct vw_image {
    GLuint texture;
    int width, height;
    bool used;
} vw_image;

static struct {
    GLuint program;
    GLuint vao;
    GLuint vbo;
    GLuint pages[VW_ATLAS_PAGES];
    GLint screen_loc;
    vw_image images[VW_IMAGES];
    int width;
    int height;
    int count;
    int bound_page;  /* atlas page the batch samples, -1 none */
    int bound_image; /* image the batch samples, -1 none */
    bool bound_smooth;
    vw_xform xform;
    bool moving;
    vw_irect clips[VW_CLIP_DEPTH + 1];
    int clip_depth;
    uint64_t frame;
    vw_gl_stats stats, last;
    int rasterized_at_begin, resets_at_begin;
    float vertices[VW_BATCH_VERTICES * VW_FLOATS_PER_VERTEX];
    char renderer[128];
} vw_gl;

vw_font vw_font_make(vw_face face, float size, float track)
{
    vw_font f;
    f.face = face;
    f.size = size;
    f.track = track;
    return f;
}

static const char *const vw_vertex_body =
    "in vec2 a_pos;\n"
    "in vec2 a_uv;\n"
    "in vec4 a_color;\n"
    "in vec4 a_extra;\n"
    "uniform vec2 u_screen;\n"
    "out vec2 v_uv;\n"
    "out vec4 v_color;\n"
    "out vec4 v_extra;\n"
    "void main() {\n"
    "    vec2 p = a_pos / u_screen * 2.0 - 1.0;\n"
    "    gl_Position = vec4(p.x, -p.y, 0.0, 1.0);\n"
    "    v_uv = a_uv;\n"
    "    v_color = a_color;\n"
    "    v_extra = a_extra;\n"
    "}\n";

/* Coverage per mode. Lines: uv = (along, across) in pixels, extra =
 * (mode, half width, length, caps). Discs: uv = offset from the center,
 * extra = (mode, radius, ring half width or 0). Rects: uv = pixels from
 * the rect origin, extra = (mode, width, height). */
static const char *const vw_fragment_body =
    "uniform sampler2D u_glyphs;\n"
    "uniform sampler2D u_image;\n"
    "in vec2 v_uv;\n"
    "in vec4 v_color;\n"
    "in vec4 v_extra;\n"
    "out vec4 o_color;\n"
    "float band(float d, float hw) {\n"
    "    if (hw >= 0.5) return clamp(hw + 0.5 - d, 0.0, 1.0);\n"
    "    return clamp(1.0 - d, 0.0, 1.0) * 2.0 * hw;\n"
    "}\n"
    "void main() {\n"
    "    float mode = v_extra.x;\n"
    "    vec4 c = v_color;\n"
    "    float a = 1.0;\n"
    "    if (mode < 0.5) {\n"
    "    } else if (mode < 1.5) {\n"
    "        a = texture(u_glyphs, v_uv).r;\n"
    "    } else if (mode < 2.5) {\n"
    "        a = band(abs(v_uv.y), v_extra.y);\n"
    "        if (v_extra.w > 0.5) a *= clamp(min(v_uv.x + 0.5, v_extra.z - v_uv.x + 0.5), 0.0, 1.0);\n"
    "    } else if (mode < 3.5) {\n"
    "        float d = length(v_uv);\n"
    "        if (v_extra.z > 0.0) a = band(abs(d - v_extra.y), v_extra.z);\n"
    "        else a = clamp(v_extra.y + 0.5 - d, 0.0, 1.0);\n"
    "    } else if (mode < 4.5) {\n"
    "        float ax = clamp(min(min(v_uv.x + 0.5, v_extra.y - v_uv.x + 0.5), v_extra.y), 0.0, 1.0);\n"
    "        float ay = clamp(min(min(v_uv.y + 0.5, v_extra.z - v_uv.y + 0.5), v_extra.z), 0.0, 1.0);\n"
    "        a = ax * ay;\n"
    "    } else {\n"
    "        c *= texture(u_image, v_uv);\n"
    "    }\n"
    "    o_color = vec4(c.rgb, c.a * a);\n"
    "}\n";

static GLuint vw_compile(GLenum type, const char *header, const char *body, char *err, size_t err_cap)
{
    const char *parts[2];
    GLint ok = 0;
    GLuint shader = vw_glCreateShader(type);
    parts[0] = header;
    parts[1] = body;
    vw_glShaderSource(shader, 2, parts, NULL);
    vw_glCompileShader(shader);
    vw_glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[VW_INFO_LOG_MAX];
        GLsizei len = 0;
        vw_glGetShaderInfoLog(shader, (GLsizei)sizeof(log), &len, log);
        (void)snprintf(err, err_cap, "shader compile failed: %.*s", (int)len, log);
        vw_glDeleteShader(shader);
        return 0;
    }
    return shader;
}

static void vw_flush(void);

static void vw_evict_hook(int page)
{
    if (vw_gl.bound_page == page && vw_gl.count > 0) {
        vw_flush();
    }
}

int vw_gl_init(vw_gl_proc_fn proc, bool gles, char *err, size_t err_cap)
{
    const char *header = gles ? "#version 300 es\nprecision mediump float;\n" : "#version 330 core\n";
    GLuint vs;
    GLuint fs;
    GLint ok = 0;
    int i;
    const unsigned char *name;

#define VW_LOAD(ret, fn, args)                                                                                     \
    {                                                                                                              \
        void *found = proc(#fn);                                                                                   \
        if (found == NULL) {                                                                                       \
            (void)snprintf(err, err_cap, "OpenGL function %s is unavailable", #fn);                               \
            return -1;                                                                                             \
        }                                                                                                          \
        memcpy(&vw_##fn, &found, sizeof(vw_##fn));                                                                 \
    }
    VW_GL_FUNCTIONS(VW_LOAD)
#undef VW_LOAD

    if (vw_font_init(err, err_cap) != 0) {
        return -1;
    }
    vw_font_set_evict_hook(vw_evict_hook);
    vs = vw_compile(GL_VERTEX_SHADER, header, vw_vertex_body, err, err_cap);
    if (vs == 0) {
        return -1;
    }
    fs = vw_compile(GL_FRAGMENT_SHADER, header, vw_fragment_body, err, err_cap);
    if (fs == 0) {
        vw_glDeleteShader(vs);
        return -1;
    }
    vw_gl.program = vw_glCreateProgram();
    vw_glAttachShader(vw_gl.program, vs);
    vw_glAttachShader(vw_gl.program, fs);
    vw_glBindAttribLocation(vw_gl.program, 0, "a_pos");
    vw_glBindAttribLocation(vw_gl.program, 1, "a_uv");
    vw_glBindAttribLocation(vw_gl.program, 2, "a_color");
    vw_glBindAttribLocation(vw_gl.program, 3, "a_extra");
    vw_glLinkProgram(vw_gl.program);
    vw_glDeleteShader(vs);
    vw_glDeleteShader(fs);
    vw_glGetProgramiv(vw_gl.program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[VW_INFO_LOG_MAX];
        GLsizei len = 0;
        vw_glGetProgramInfoLog(vw_gl.program, (GLsizei)sizeof(log), &len, log);
        (void)snprintf(err, err_cap, "shader link failed: %.*s", (int)len, log);
        return -1;
    }
    vw_glUseProgram(vw_gl.program);
    vw_gl.screen_loc = vw_glGetUniformLocation(vw_gl.program, "u_screen");
    vw_glUniform1i(vw_glGetUniformLocation(vw_gl.program, "u_glyphs"), 0);
    vw_glUniform1i(vw_glGetUniformLocation(vw_gl.program, "u_image"), 1);

    vw_glGenVertexArrays(1, &vw_gl.vao);
    vw_glBindVertexArray(vw_gl.vao);
    vw_glGenBuffers(1, &vw_gl.vbo);
    vw_glBindBuffer(GL_ARRAY_BUFFER, vw_gl.vbo);
    vw_glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(vw_gl.vertices), NULL, GL_STREAM_DRAW);
    for (i = 0; i < 4; ++i) {
        static const int sizes[4] = {2, 2, 4, 4};
        static const int offsets[4] = {0, 2, 4, 8};
        vw_glEnableVertexAttribArray((GLuint)i);
        vw_glVertexAttribPointer((GLuint)i, sizes[i], GL_FLOAT, GL_FALSE, VW_FLOATS_PER_VERTEX * (GLsizei)sizeof(float),
                                 (const void *)(offsets[i] * sizeof(float)));
    }

    vw_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    vw_glGenTextures(VW_ATLAS_PAGES, vw_gl.pages);
    for (i = 0; i < VW_ATLAS_PAGES; ++i) {
        vw_glBindTexture(GL_TEXTURE_2D, vw_gl.pages[i]);
        vw_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        vw_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        vw_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        vw_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        vw_glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, VW_ATLAS_SIZE, VW_ATLAS_SIZE, 0, GL_RED, GL_UNSIGNED_BYTE,
                        vw_font_page_pixels(i));
        vw_font_page_clean(i);
    }
    vw_gl.bound_page = -1;
    vw_gl.bound_image = -1;
    vw_glEnable(GL_BLEND);
    vw_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    name = vw_glGetString(GL_RENDERER);
    (void)snprintf(vw_gl.renderer, sizeof(vw_gl.renderer), "%s", name != NULL ? (const char *)name : "unknown");
    vw_gl.xform = vw_gl_identity();
    return 0;
}

void vw_gl_shutdown(void)
{
    int i;
    for (i = 0; i < VW_IMAGES; ++i) {
        vw_gl_image_delete(i);
    }
    if (vw_gl.pages[0] != 0) {
        vw_glDeleteTextures(VW_ATLAS_PAGES, vw_gl.pages);
    }
    if (vw_gl.vbo != 0) {
        vw_glDeleteBuffers(1, &vw_gl.vbo);
    }
    if (vw_gl.vao != 0) {
        vw_glDeleteVertexArrays(1, &vw_gl.vao);
    }
    if (vw_gl.program != 0) {
        vw_glDeleteProgram(vw_gl.program);
    }
    vw_font_shutdown();
    memset(vw_gl.pages, 0, sizeof(vw_gl.pages));
    vw_gl.vbo = 0;
    vw_gl.vao = 0;
    vw_gl.program = 0;
}

const char *vw_gl_renderer(void)
{
    return vw_gl.renderer;
}

vw_gl_stats vw_gl_last_stats(void)
{
    return vw_gl.last;
}

static void vw_upload_pages(void)
{
    int i;
    for (i = 0; i < VW_ATLAS_PAGES; ++i) {
        int row0 = 0;
        int row1 = 0;
        if (!vw_font_page_dirty(i, &row0, &row1)) {
            continue;
        }
        vw_glActiveTexture(GL_TEXTURE0);
        vw_glBindTexture(GL_TEXTURE_2D, vw_gl.pages[i]);
        vw_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, row0, VW_ATLAS_SIZE, row1 - row0, GL_RED, GL_UNSIGNED_BYTE,
                           vw_font_page_pixels(i) + (size_t)row0 * VW_ATLAS_SIZE);
        vw_font_page_clean(i);
    }
}

static void vw_flush(void)
{
    if (vw_gl.count == 0) {
        return;
    }
    vw_upload_pages();
    vw_glActiveTexture(GL_TEXTURE0);
    vw_glBindTexture(GL_TEXTURE_2D, vw_gl.bound_page >= 0 ? vw_gl.pages[vw_gl.bound_page] : vw_gl.pages[0]);
    vw_glActiveTexture(GL_TEXTURE1);
    if (vw_gl.bound_image >= 0 && vw_gl.images[vw_gl.bound_image].used) {
        GLint filter = vw_gl.bound_smooth ? GL_LINEAR : GL_NEAREST;
        vw_glBindTexture(GL_TEXTURE_2D, vw_gl.images[vw_gl.bound_image].texture);
        vw_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        vw_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    } else {
        vw_glBindTexture(GL_TEXTURE_2D, vw_gl.pages[0]);
    }
    vw_glBindBuffer(GL_ARRAY_BUFFER, vw_gl.vbo);
    vw_glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)((size_t)vw_gl.count * VW_FLOATS_PER_VERTEX * sizeof(float)),
                       vw_gl.vertices);
    vw_glDrawArrays(GL_TRIANGLES, 0, vw_gl.count);
    vw_gl.stats.draw_calls++;
    vw_gl.stats.vertices += vw_gl.count;
    vw_gl.count = 0;
}

static void vw_apply_scissor(void)
{
    const vw_irect *c = &vw_gl.clips[vw_gl.clip_depth];
    int w = c->x1 - c->x0;
    int h = c->y1 - c->y0;
    vw_glScissor(c->x0, vw_gl.height - c->y1, w > 0 ? w : 0, h > 0 ? h : 0);
}

void vw_gl_begin(int width, int height, vw_color clear)
{
    vw_gl.width = width;
    vw_gl.height = height;
    vw_gl.count = 0;
    vw_gl.frame++;
    memset(&vw_gl.stats, 0, sizeof(vw_gl.stats));
    vw_gl.rasterized_at_begin = vw_font_rasterized();
    vw_gl.resets_at_begin = vw_font_resets();
    vw_gl.xform = vw_gl_identity();
    vw_gl.clip_depth = 0;
    vw_gl.clips[0].x0 = 0;
    vw_gl.clips[0].y0 = 0;
    vw_gl.clips[0].x1 = width;
    vw_gl.clips[0].y1 = height;
    vw_glViewport(0, 0, width, height);
    vw_glDisable(GL_SCISSOR_TEST);
    vw_glClearColor(clear.r, clear.g, clear.b, 1.0f);
    vw_glClear(GL_COLOR_BUFFER_BIT);
    vw_glEnable(GL_SCISSOR_TEST);
    vw_apply_scissor();
    vw_glUseProgram(vw_gl.program);
    vw_glUniform2f(vw_gl.screen_loc, (float)width, (float)height);
    vw_glBindVertexArray(vw_gl.vao);
}

void vw_gl_flush(void)
{
    vw_flush();
}

void vw_gl_end(void)
{
    vw_flush();
    vw_gl.stats.glyphs_rasterized = vw_font_rasterized() - vw_gl.rasterized_at_begin;
    vw_gl.stats.atlas_resets = vw_font_resets() - vw_gl.resets_at_begin;
    vw_gl.last = vw_gl.stats;
}

vw_xform vw_gl_identity(void)
{
    vw_xform x;
    x.scale = 1.0;
    x.ox = 0.0;
    x.oy = 0.0;
    return x;
}

void vw_gl_set_xform(vw_xform xform)
{
    vw_gl.xform = xform;
}

vw_xform vw_gl_xform(void)
{
    return vw_gl.xform;
}

void vw_gl_set_motion(bool moving)
{
    vw_gl.moving = moving;
}

/* ---------------------------------------------------------------------- */
/* Vertices                                                                */
/* ---------------------------------------------------------------------- */

static float vw_px(float x)
{
    return (float)(x * vw_gl.xform.scale + vw_gl.xform.ox);
}

static float vw_py(float y)
{
    return (float)(y * vw_gl.xform.scale + vw_gl.xform.oy);
}

static float vw_ps(float d)
{
    return (float)(d * vw_gl.xform.scale);
}

/* True when the pixel box overlaps the current clip. */
static bool vw_box_visible(float x0, float y0, float x1, float y1)
{
    const vw_irect *c = &vw_gl.clips[vw_gl.clip_depth];
    return x1 >= (float)c->x0 && x0 <= (float)c->x1 && y1 >= (float)c->y0 && y0 <= (float)c->y1;
}

static void vw_need(int vertices)
{
    if (vw_gl.count + vertices > VW_BATCH_VERTICES) {
        vw_flush();
    }
}

static void vw_vertex(float x, float y, float u, float v, vw_color c, float mode, float p1, float p2, float p3)
{
    float *out = vw_gl.vertices + (size_t)vw_gl.count * VW_FLOATS_PER_VERTEX;
    out[0] = x;
    out[1] = y;
    out[2] = u;
    out[3] = v;
    out[4] = c.r;
    out[5] = c.g;
    out[6] = c.b;
    out[7] = c.a;
    out[8] = mode;
    out[9] = p1;
    out[10] = p2;
    out[11] = p3;
    vw_gl.count++;
}

/* A quad from four corners (in order around) with per-corner uv. */
static void vw_quad(const float *xy, const float *uv, vw_color c, float mode, float p1, float p2, float p3)
{
    static const int order[6] = {0, 1, 2, 0, 2, 3};
    int i;
    vw_need(6);
    for (i = 0; i < 6; ++i) {
        int k = order[i];
        vw_vertex(xy[2 * k], xy[2 * k + 1], uv[2 * k], uv[2 * k + 1], c, mode, p1, p2, p3);
    }
}

static void vw_use_page(int page)
{
    if (vw_gl.bound_page != page) {
        if (vw_gl.bound_page >= 0) {
            vw_flush();
        }
        vw_gl.bound_page = page;
    }
}

static void vw_use_image(int image, bool smooth)
{
    if (vw_gl.bound_image != image || vw_gl.bound_smooth != smooth) {
        if (vw_gl.bound_image >= 0) {
            vw_flush();
        }
        vw_gl.bound_image = image;
        vw_gl.bound_smooth = smooth;
    }
}

/* Pixel-space primitives. */

static void vw_rect_px(float x0, float y0, float x1, float y1, vw_color c)
{
    float xy[8];
    float uv[8];
    float w = x1 - x0;
    float h = y1 - y0;
    if (w <= 0.0f || h <= 0.0f || c.a <= 0.0f || !vw_box_visible(x0 - 1.0f, y0 - 1.0f, x1 + 1.0f, y1 + 1.0f)) {
        return;
    }
    xy[0] = x0 - 1.0f; xy[1] = y0 - 1.0f; uv[0] = -1.0f;    uv[1] = -1.0f;
    xy[2] = x1 + 1.0f; xy[3] = y0 - 1.0f; uv[2] = w + 1.0f; uv[3] = -1.0f;
    xy[4] = x1 + 1.0f; xy[5] = y1 + 1.0f; uv[4] = w + 1.0f; uv[5] = h + 1.0f;
    xy[6] = x0 - 1.0f; xy[7] = y1 + 1.0f; uv[6] = -1.0f;    uv[7] = h + 1.0f;
    vw_quad(xy, uv, c, VW_MODE_RECT, w, h, 0.0f);
}

/* hw: half width in pixels. caps: antialias the ends (butt caps). */
static void vw_line_px(float x0, float y0, float x1, float y1, float hw, bool caps, vw_color c)
{
    float dx = x1 - x0;
    float dy = y1 - y0;
    float len = sqrtf(dx * dx + dy * dy);
    float ux;
    float uy;
    float nx;
    float ny;
    float e = hw + 1.0f;
    float xy[8];
    float uv[8];
    float bx0;
    float by0;
    float bx1;
    float by1;
    if (len < 1e-4f || c.a <= 0.0f) {
        return;
    }
    bx0 = (x0 < x1 ? x0 : x1) - e;
    bx1 = (x0 > x1 ? x0 : x1) + e;
    by0 = (y0 < y1 ? y0 : y1) - e;
    by1 = (y0 > y1 ? y0 : y1) + e;
    if (!vw_box_visible(bx0, by0, bx1, by1)) {
        return;
    }
    ux = dx / len;
    uy = dy / len;
    nx = -uy;
    ny = ux;
    /* Corners run start-left, end-left, end-right, start-right. */
    xy[0] = x0 - ux * 1.0f + nx * e; xy[1] = y0 - uy * 1.0f + ny * e; uv[0] = -1.0f;      uv[1] = e;
    xy[2] = x1 + ux * 1.0f + nx * e; xy[3] = y1 + uy * 1.0f + ny * e; uv[2] = len + 1.0f; uv[3] = e;
    xy[4] = x1 + ux * 1.0f - nx * e; xy[5] = y1 + uy * 1.0f - ny * e; uv[4] = len + 1.0f; uv[5] = -e;
    xy[6] = x0 - ux * 1.0f - nx * e; xy[7] = y0 - uy * 1.0f - ny * e; uv[6] = -1.0f;      uv[7] = -e;
    vw_quad(xy, uv, c, VW_MODE_LINE, hw, len, caps ? 1.0f : 0.0f);
}

static void vw_disc_px(float cx, float cy, float r, float ring_hw, vw_color c)
{
    float e = r + ring_hw + 1.5f;
    float xy[8];
    float uv[8];
    if (r <= 0.0f || c.a <= 0.0f || !vw_box_visible(cx - e, cy - e, cx + e, cy + e)) {
        return;
    }
    xy[0] = cx - e; xy[1] = cy - e; uv[0] = -e; uv[1] = -e;
    xy[2] = cx + e; xy[3] = cy - e; uv[2] = e;  uv[3] = -e;
    xy[4] = cx + e; xy[5] = cy + e; uv[4] = e;  uv[5] = e;
    xy[6] = cx - e; xy[7] = cy + e; uv[6] = -e; uv[7] = e;
    vw_quad(xy, uv, c, VW_MODE_DISC, r, ring_hw, 0.0f);
}

static float vw_hw(float thickness)
{
    float px = vw_ps(thickness);
    if (px < VW_GL_HAIRLINE_PX) {
        px = VW_GL_HAIRLINE_PX;
    }
    return px * 0.5f;
}

/* ---------------------------------------------------------------------- */
/* Shapes                                                                  */
/* ---------------------------------------------------------------------- */

void vw_gl_rect(vw_rect r, vw_color c)
{
    vw_rect_px(vw_px(r.x), vw_py(r.y), vw_px(r.x + r.w), vw_py(r.y + r.h), c);
}

void vw_gl_frame(vw_rect r, float t, vw_color c)
{
    float x0 = vw_px(r.x);
    float y0 = vw_py(r.y);
    float x1 = vw_px(r.x + r.w);
    float y1 = vw_py(r.y + r.h);
    float p = vw_ps(t);
    if (p < VW_GL_HAIRLINE_PX) {
        p = VW_GL_HAIRLINE_PX;
    }
    if (x1 - x0 <= 2.0f * p || y1 - y0 <= 2.0f * p) {
        vw_rect_px(x0, y0, x1, y1, c);
        return;
    }
    vw_rect_px(x0, y0, x1, y0 + p, c);
    vw_rect_px(x0, y1 - p, x1, y1, c);
    vw_rect_px(x0, y0 + p, x0 + p, y1 - p, c);
    vw_rect_px(x1 - p, y0 + p, x1, y1 - p, c);
}

/* Dashes along a pixel segment, the pattern offset by phase pixels. */
static float vw_dash_px(float x0, float y0, float x1, float y1, float hw, float dash, float gap, float phase,
                        vw_color c)
{
    float dx = x1 - x0;
    float dy = y1 - y0;
    float len = sqrtf(dx * dx + dy * dy);
    float period = dash + gap;
    float t;
    if (len < 1e-4f) {
        return phase;
    }
    if (period <= 0.0f || dash <= 0.0f || dash < 0.75f) {
        vw_line_px(x0, y0, x1, y1, hw, true, c);
        return phase;
    }
    t = -fmodf(phase, period);
    while (t < len) {
        float a = t < 0.0f ? 0.0f : t;
        float b = t + dash > len ? len : t + dash;
        if (b > a) {
            vw_line_px(x0 + dx * a / len, y0 + dy * a / len, x0 + dx * b / len, y0 + dy * b / len, hw, true, c);
        }
        t += period;
    }
    return phase + len;
}

void vw_gl_line(float x0, float y0, float x1, float y1, float thickness, vw_color c)
{
    vw_line_px(vw_px(x0), vw_py(y0), vw_px(x1), vw_py(y1), vw_hw(thickness), true, c);
}

void vw_gl_line_dashed(float x0, float y0, float x1, float y1, float thickness, float dash, float gap, vw_color c)
{
    (void)vw_dash_px(vw_px(x0), vw_py(y0), vw_px(x1), vw_py(y1), vw_hw(thickness), vw_ps(dash), vw_ps(gap), 0.0f, c);
}

void vw_gl_frame_dashed(vw_rect r, float thickness, float dash, float gap, vw_color c)
{
    float x0 = vw_px(r.x);
    float y0 = vw_py(r.y);
    float x1 = vw_px(r.x + r.w);
    float y1 = vw_py(r.y + r.h);
    float hw = vw_hw(thickness);
    float d = vw_ps(dash);
    float g = vw_ps(gap);
    float phase = 0.0f;
    phase = vw_dash_px(x0, y0, x1, y0, hw, d, g, phase, c);
    phase = vw_dash_px(x1, y0, x1, y1, hw, d, g, phase, c);
    phase = vw_dash_px(x1, y1, x0, y1, hw, d, g, phase, c);
    (void)vw_dash_px(x0, y1, x0, y0, hw, d, g, phase, c);
}

void vw_gl_disc(float cx, float cy, float radius, vw_color c)
{
    vw_disc_px(vw_px(cx), vw_py(cy), vw_ps(radius), 0.0f, c);
}

void vw_gl_ring(float cx, float cy, float radius, float thickness, vw_color c)
{
    vw_disc_px(vw_px(cx), vw_py(cy), vw_ps(radius), vw_hw(thickness), c);
}

void vw_gl_ring_dashed(float cx, float cy, float radius, float thickness, float dash, float gap, vw_color c)
{
    float r = vw_ps(radius);
    float px = vw_px(cx);
    float py = vw_py(cy);
    int segments = (int)(2.0 * VW_PI * r / VW_ARC_STEP_PX);
    float phase = 0.0f;
    int i;
    if (segments < 16) segments = 16;
    if (segments > 720) segments = 720;
    for (i = 0; i < segments; ++i) {
        double a0 = 2.0 * VW_PI * i / segments;
        double a1 = 2.0 * VW_PI * (i + 1) / segments;
        phase = vw_dash_px(px + r * (float)cos(a0), py + r * (float)sin(a0), px + r * (float)cos(a1),
                           py + r * (float)sin(a1), vw_hw(thickness), vw_ps(dash), vw_ps(gap), phase, c);
    }
}

void vw_gl_triangle(float x0, float y0, float x1, float y1, float x2, float y2, vw_color c)
{
    float ax = vw_px(x0), ay = vw_py(y0);
    float bx = vw_px(x1), by = vw_py(y1);
    float cx = vw_px(x2), cy = vw_py(y2);
    float minx = ax < bx ? (ax < cx ? ax : cx) : (bx < cx ? bx : cx);
    float maxx = ax > bx ? (ax > cx ? ax : cx) : (bx > cx ? bx : cx);
    float miny = ay < by ? (ay < cy ? ay : cy) : (by < cy ? by : cy);
    float maxy = ay > by ? (ay > cy ? ay : cy) : (by > cy ? by : cy);
    if (c.a <= 0.0f || !vw_box_visible(minx - 1.0f, miny - 1.0f, maxx + 1.0f, maxy + 1.0f)) {
        return;
    }
    vw_need(3);
    vw_vertex(ax, ay, 0.0f, 0.0f, c, VW_MODE_FLAT, 0.0f, 0.0f, 0.0f);
    vw_vertex(bx, by, 0.0f, 0.0f, c, VW_MODE_FLAT, 0.0f, 0.0f, 0.0f);
    vw_vertex(cx, cy, 0.0f, 0.0f, c, VW_MODE_FLAT, 0.0f, 0.0f, 0.0f);
    /* Hairline edges smooth the stair steps. */
    if (maxx - minx > 1.5f || maxy - miny > 1.5f) {
        vw_line_px(ax, ay, bx, by, 0.35f, false, c);
        vw_line_px(bx, by, cx, cy, 0.35f, false, c);
        vw_line_px(cx, cy, ax, ay, 0.35f, false, c);
    }
}

/* Flattens a polyline with rounded corners into pixel points. */
static int vw_round_path(const float *xy, int n, float radius_px, float *out, int cap)
{
    int count = 0;
    int i;
    if (n < 2) {
        return 0;
    }
#define VW_PUT(px_, py_)                                                                                           \
    do {                                                                                                           \
        if (count < cap) {                                                                                         \
            out[2 * count] = (px_);                                                                                \
            out[2 * count + 1] = (py_);                                                                            \
            count++;                                                                                               \
        }                                                                                                          \
    } while (0)
    VW_PUT(vw_px(xy[0]), vw_py(xy[1]));
    for (i = 1; i < n - 1; ++i) {
        float px = vw_px(xy[2 * i]), py = vw_py(xy[2 * i + 1]);
        float ax = vw_px(xy[2 * i - 2]), ay = vw_py(xy[2 * i - 1]);
        float bx = vw_px(xy[2 * i + 2]), by = vw_py(xy[2 * i + 3]);
        float d1x = ax - px, d1y = ay - py, d2x = bx - px, d2y = by - py;
        float l1 = sqrtf(d1x * d1x + d1y * d1y), l2 = sqrtf(d2x * d2x + d2y * d2y);
        double cosang;
        double half;
        double tdist;
        float r = radius_px;
        if (l1 < 1e-3f || l2 < 1e-3f || r <= 0.5f) {
            VW_PUT(px, py);
            continue;
        }
        d1x /= l1; d1y /= l1; d2x /= l2; d2y /= l2;
        cosang = d1x * d2x + d1y * d2y;
        if (cosang < -0.9999 || cosang > 0.9999) {
            VW_PUT(px, py);
            continue;
        }
        half = acos(cosang) / 2.0;
        tdist = r / tan(half);
        if (tdist > l1 / 2.0 || tdist > l2 / 2.0) {
            double m = (l1 < l2 ? l1 : l2) / 2.0;
            tdist = m;
            r = (float)(m * tan(half));
        }
        {
            /* tangent points and arc center (canvas arcTo) */
            float t1x = px + d1x * (float)tdist, t1y = py + d1y * (float)tdist;
            float t2x = px + d2x * (float)tdist, t2y = py + d2y * (float)tdist;
            float bisx = d1x + d2x, bisy = d1y + d2y;
            float bl = sqrtf(bisx * bisx + bisy * bisy);
            double cdist = r / sin(half);
            float ccx = px + bisx / bl * (float)cdist, ccy = py + bisy / bl * (float)cdist;
            double a0 = atan2(t1y - ccy, t1x - ccx), a1 = atan2(t2y - ccy, t2x - ccx);
            double sweep = a1 - a0;
            int steps;
            int k;
            while (sweep > VW_PI) sweep -= 2.0 * VW_PI;
            while (sweep < -VW_PI) sweep += 2.0 * VW_PI;
            steps = (int)(fabs(sweep) * r / VW_ARC_STEP_PX) + 1;
            if (steps > VW_ARC_SEGMENTS_MAX) steps = VW_ARC_SEGMENTS_MAX;
            VW_PUT(t1x, t1y);
            for (k = 1; k < steps; ++k) {
                double a = a0 + sweep * k / steps;
                VW_PUT(ccx + r * (float)cos(a), ccy + r * (float)sin(a));
            }
            VW_PUT(t2x, t2y);
        }
    }
    VW_PUT(vw_px(xy[2 * (n - 1)]), vw_py(xy[2 * (n - 1) + 1]));
#undef VW_PUT
    return count;
}

#define VW_PATH_MAX 2048

void vw_gl_polyline(const float *xy, int n, float thickness, float radius, float dash, float gap, vw_color c)
{
    static float pts[VW_PATH_MAX * 2];
    int count = vw_round_path(xy, n, vw_ps(radius), pts, VW_PATH_MAX);
    float hw = vw_hw(thickness);
    float d = vw_ps(dash);
    float g = vw_ps(gap);
    float phase = 0.0f;
    int i;
    for (i = 0; i + 1 < count; ++i) {
        float x0 = pts[2 * i], y0 = pts[2 * i + 1], x1 = pts[2 * i + 2], y1 = pts[2 * i + 3];
        if (dash > 0.0f && gap > 0.0f) {
            phase = vw_dash_px(x0, y0, x1, y1, hw, d, g, phase, c);
        } else {
            /* Extend interior joints by the half width so corners close. */
            float dx = x1 - x0, dy = y1 - y0, l = sqrtf(dx * dx + dy * dy);
            float ex = l > 0.0f ? dx / l * hw : 0.0f, ey = l > 0.0f ? dy / l * hw : 0.0f;
            float sx = i > 0 ? x0 - ex : x0, sy = i > 0 ? y0 - ey : y0;
            float tx = i + 2 < count ? x1 + ex : x1, ty = i + 2 < count ? y1 + ey : y1;
            vw_line_px(sx, sy, tx, ty, hw, true, c);
        }
    }
}

/* ---------------------------------------------------------------------- */
/* Text                                                                    */
/* ---------------------------------------------------------------------- */

static unsigned char vw_printable(unsigned char c)
{
    return c >= 32 && c <= 126 ? c : (unsigned char)'?';
}

float vw_gl_line_height(vw_font font)
{
    return roundf(font.size * VW_LINE_EM);
}

float vw_gl_ascent(vw_font font)
{
    return font.size * vw_font_ascent(font.face);
}

static float vw_baseline_offset(vw_font font)
{
    float content = font.size * (vw_font_ascent(font.face) + vw_font_descent(font.face));
    return (vw_gl_line_height(font) - content) * 0.5f + font.size * vw_font_ascent(font.face);
}

float vw_gl_baseline(vw_font font)
{
    return vw_baseline_offset(font);
}

float vw_gl_char_width(vw_font font)
{
    static float mean[VW_FACE_COUNT];
    if (mean[font.face] == 0.0f) {
        float sum = 0.0f;
        unsigned char c;
        for (c = 'a'; c <= 'z'; ++c) {
            sum += vw_font_advance(font.face, c);
        }
        mean[font.face] = sum / 26.0f;
    }
    return mean[font.face] * font.size + font.track;
}

float vw_gl_text_width_n(const char *text, size_t length, vw_font font)
{
    float w = 0.0f;
    unsigned char prev = 0;
    size_t i;
    for (i = 0; i < length && text[i] != '\0'; ++i) {
        unsigned char c = vw_printable((unsigned char)text[i]);
        if (prev != 0) {
            w += vw_font_kern(font.face, prev, c) * font.size + font.track;
        }
        w += vw_font_advance(font.face, c) * font.size;
        prev = c;
    }
    return w;
}

float vw_gl_glyph_advance(vw_font font, unsigned char c)
{
    return vw_font_advance(font.face, vw_printable(c)) * font.size + font.track;
}

float vw_gl_text_width(const char *text, vw_font font)
{
    return vw_gl_text_width_n(text, (size_t)-1, font);
}

/* Raster size in quarter pixels for a target pixel size: exact at rest,
 * a ladder of about 6 percent steps while the camera moves. */
static int vw_raster_size(float px)
{
    double q;
    if (px > VW_FONT_RASTER_MAX_PX) {
        px = VW_FONT_RASTER_MAX_PX;
    }
    if (vw_gl.moving && px > 12.0f) {
        double step = 12.0;
        q = pow(2.0, round(log2(px) * step) / step);
        return (int)lround(q * VW_FONT_SIZE_STEPS);
    }
    if (vw_gl.moving) {
        return (int)lround(round(px * 2.0) / 2.0 * VW_FONT_SIZE_STEPS);
    }
    return (int)lround(px * VW_FONT_SIZE_STEPS);
}

/* Draws one run. dir 0 runs right; dir 1 runs up (rotated 90 degrees
 * counter-clockwise about (x, baseline)). */
static float vw_text_run(float x, float baseline, const char *text, size_t length, vw_font font, vw_color c, int dir)
{
    float size_px = vw_ps(font.size);
    float pen = 0.0f;
    unsigned char prev = 0;
    int size_q;
    float k;
    float ox;
    float oy;
    size_t i;
    bool draw = size_px >= VW_TEXT_MIN_PX && c.a > 0.0f;
    if (draw) {
        float asc = size_px * vw_font_ascent(font.face) * 1.2f;
        float desc = size_px * vw_font_descent(font.face) * 1.2f;
        float bx = vw_px(x);
        float by = vw_py(baseline);
        if (dir == 0) {
            float w = vw_ps(vw_gl_text_width_n(text, length, font));
            draw = vw_box_visible(bx - size_px, by - asc, bx + w + size_px, by + desc);
        } else {
            float w = vw_ps(vw_gl_text_width_n(text, length, font));
            draw = vw_box_visible(bx - asc, by - w - size_px, bx + desc, by + size_px);
        }
    }
    if (!draw) {
        return vw_gl_text_width_n(text, length, font);
    }
    size_q = vw_raster_size(size_px);
    k = size_px / ((float)size_q / VW_FONT_SIZE_STEPS);
    if (k > 0.995f && k < 1.005f) {
        k = 1.0f;
    }
    ox = vw_px(x);
    oy = vw_py(baseline);
    for (i = 0; i < length && text[i] != '\0'; ++i) {
        unsigned char ch = vw_printable((unsigned char)text[i]);
        const vw_glyph *g;
        float gx;
        int phase = 0;
        float base_px;
        if (prev != 0) {
            pen += vw_font_kern(font.face, prev, ch) * font.size + font.track;
        }
        prev = ch;
        gx = (dir == 0 ? ox : oy) + (dir == 0 ? 1.0f : -1.0f) * vw_ps(pen);
        pen += vw_font_advance(font.face, ch) * font.size;
        if (ch == ' ') {
            continue;
        }
        base_px = dir == 0 ? floorf(gx) : ceilf(gx);
        if (k == 1.0f && size_px < VW_FONT_PHASE_MAX_PX) {
            float frac = dir == 0 ? gx - base_px : base_px - gx;
            phase = (int)floorf(frac * VW_FONT_PHASES + 0.5f);
            if (phase >= VW_FONT_PHASES) {
                phase = 0;
                base_px += dir == 0 ? 1.0f : -1.0f;
            }
        } else if (k == 1.0f) {
            base_px = roundf(gx);
        }
        g = vw_font_glyph(font.face, ch, size_q, phase, vw_gl.frame);
        if (g == NULL || g->w == 0) {
            continue;
        }
        vw_use_page(g->page);
        {
            float u0 = (float)g->x / VW_ATLAS_SIZE;
            float v0 = (float)g->y / VW_ATLAS_SIZE;
            float u1 = (float)(g->x + g->w) / VW_ATLAS_SIZE;
            float v1 = (float)(g->y + g->h) / VW_ATLAS_SIZE;
            float xy[8];
            float uv[8];
            uv[0] = u0; uv[1] = v0; uv[2] = u1; uv[3] = v0; uv[4] = u1; uv[5] = v1; uv[6] = u0; uv[7] = v1;
            if (dir == 0) {
                float bl = k == 1.0f ? roundf(oy) : oy;
                float gx0 = k == 1.0f ? base_px + (float)g->left : gx + (float)g->left * k;
                float gy0 = bl - (float)g->top * k;
                float gx1 = gx0 + (float)g->w * k;
                float gy1 = gy0 + (float)g->h * k;
                xy[0] = gx0; xy[1] = gy0; xy[2] = gx1; xy[3] = gy0; xy[4] = gx1; xy[5] = gy1; xy[6] = gx0; xy[7] = gy1;
            } else {
                /* rotated: glyph x runs up the screen, glyph up runs left */
                float bl = k == 1.0f ? roundf(ox) : ox;
                float gy0 = k == 1.0f ? base_px - (float)g->left : gx - (float)g->left * k;
                float gxl = bl - (float)g->top * k;
                float w = (float)g->w * k;
                float h = (float)g->h * k;
                xy[0] = gxl;     xy[1] = gy0;
                xy[2] = gxl;     xy[3] = gy0 - w;
                xy[4] = gxl + h; xy[5] = gy0 - w;
                xy[6] = gxl + h; xy[7] = gy0;
            }
            vw_quad(xy, uv, c, VW_MODE_GLYPH, 0.0f, 0.0f, 0.0f);
            vw_gl.stats.glyphs_drawn++;
        }
    }
    return pen;
}

float vw_gl_text_n(float x, float y, const char *text, size_t length, vw_font font, vw_color c)
{
    return vw_text_run(x, y + vw_baseline_offset(font), text, length, font, c, 0);
}

float vw_gl_text(float x, float y, const char *text, vw_font font, vw_color c)
{
    return vw_text_run(x, y + vw_baseline_offset(font), text, (size_t)-1, font, c, 0);
}

float vw_gl_text_base(float x, float baseline, const char *text, vw_font font, vw_color c)
{
    return vw_text_run(x, baseline, text, (size_t)-1, font, c, 0);
}

float vw_gl_text_up(float x, float y, const char *text, vw_font font, vw_color c)
{
    return vw_text_run(x, y, text, (size_t)-1, font, c, 1);
}

/* ---------------------------------------------------------------------- */
/* Images                                                                  */
/* ---------------------------------------------------------------------- */

int vw_gl_image_new(void)
{
    int i;
    for (i = 0; i < VW_IMAGES; ++i) {
        if (!vw_gl.images[i].used) {
            vw_gl.images[i].used = true;
            vw_gl.images[i].width = 0;
            vw_gl.images[i].height = 0;
            vw_glGenTextures(1, &vw_gl.images[i].texture);
            vw_glBindTexture(GL_TEXTURE_2D, vw_gl.images[i].texture);
            vw_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            vw_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            vw_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            vw_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            return i;
        }
    }
    return -1;
}

void vw_gl_image_set(int id, const uint8_t *rgba, int width, int height)
{
    vw_image *image;
    if (id < 0 || id >= VW_IMAGES || !vw_gl.images[id].used || width <= 0 || height <= 0) {
        return;
    }
    if (vw_gl.bound_image == id) {
        vw_flush();
    }
    image = &vw_gl.images[id];
    vw_glActiveTexture(GL_TEXTURE1);
    vw_glBindTexture(GL_TEXTURE_2D, image->texture);
    if (image->width != width || image->height != height) {
        vw_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        image->width = width;
        image->height = height;
    } else {
        vw_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    }
    vw_glActiveTexture(GL_TEXTURE0);
}

void vw_gl_image(int id, vw_rect dst, bool smooth, vw_color tint)
{
    float x0 = vw_px(dst.x), y0 = vw_py(dst.y), x1 = vw_px(dst.x + dst.w), y1 = vw_py(dst.y + dst.h);
    float xy[8];
    float uv[8];
    if (id < 0 || id >= VW_IMAGES || !vw_gl.images[id].used || vw_gl.images[id].width == 0 ||
        !vw_box_visible(x0, y0, x1, y1)) {
        return;
    }
    vw_use_image(id, smooth);
    xy[0] = x0; xy[1] = y0; uv[0] = 0.0f; uv[1] = 0.0f;
    xy[2] = x1; xy[3] = y0; uv[2] = 1.0f; uv[3] = 0.0f;
    xy[4] = x1; xy[5] = y1; uv[4] = 1.0f; uv[5] = 1.0f;
    xy[6] = x0; xy[7] = y1; uv[6] = 0.0f; uv[7] = 1.0f;
    vw_quad(xy, uv, tint, VW_MODE_IMAGE, 0.0f, 0.0f, 0.0f);
}

void vw_gl_image_delete(int id)
{
    if (id < 0 || id >= VW_IMAGES || !vw_gl.images[id].used) {
        return;
    }
    if (vw_gl.bound_image == id) {
        vw_flush();
        vw_gl.bound_image = -1;
    }
    vw_glDeleteTextures(1, &vw_gl.images[id].texture);
    memset(&vw_gl.images[id], 0, sizeof(vw_gl.images[id]));
}

/* ---------------------------------------------------------------------- */
/* Clipping and readback                                                   */
/* ---------------------------------------------------------------------- */

void vw_gl_clip(vw_rect r)
{
    const vw_irect *top = &vw_gl.clips[vw_gl.clip_depth];
    vw_irect next;
    if (vw_gl.clip_depth >= VW_CLIP_DEPTH) {
        return;
    }
    next.x0 = (int)floorf(vw_px(r.x));
    next.y0 = (int)floorf(vw_py(r.y));
    next.x1 = (int)ceilf(vw_px(r.x + r.w));
    next.y1 = (int)ceilf(vw_py(r.y + r.h));
    if (next.x0 < top->x0) next.x0 = top->x0;
    if (next.y0 < top->y0) next.y0 = top->y0;
    if (next.x1 > top->x1) next.x1 = top->x1;
    if (next.y1 > top->y1) next.y1 = top->y1;
    if (next.x1 < next.x0) next.x1 = next.x0;
    if (next.y1 < next.y0) next.y1 = next.y0;
    vw_flush();
    vw_gl.clips[++vw_gl.clip_depth] = next;
    vw_apply_scissor();
}

void vw_gl_unclip(void)
{
    if (vw_gl.clip_depth == 0) {
        return;
    }
    vw_flush();
    vw_gl.clip_depth--;
    vw_apply_scissor();
}

bool vw_gl_visible(vw_rect r)
{
    return vw_box_visible(vw_px(r.x), vw_py(r.y), vw_px(r.x + r.w), vw_py(r.y + r.h));
}

int vw_gl_read_rgba(int width, int height, uint8_t *out)
{
    int y;
    size_t row = (size_t)width * 4;
    uint8_t *scratch = out + (size_t)height * row; /* caller provides one spare row */
    vw_glFinish();
    vw_glPixelStorei(GL_PACK_ALIGNMENT, 1);
    vw_glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, out);
    for (y = 0; y < height / 2; ++y) {
        uint8_t *a = out + (size_t)y * row;
        uint8_t *b = out + (size_t)(height - 1 - y) * row;
        memcpy(scratch, a, row);
        memcpy(a, b, row);
        memcpy(b, scratch, row);
    }
    return 0;
}
