/* dense-dragonslayer - text wrapping and the saved
 * camera. No GL dependency. */
#ifndef VW_TEXT_H
#define VW_TEXT_H
#include <stdbool.h>
#include <stddef.h>
#define VW_TEXT_LIMIT (16u * 1024u * 1024u)
typedef struct vw_text_line { size_t start, length; } vw_text_line;
typedef struct vw_text_layout {
    vw_text_line *lines;
    int count;
    int columns;   /* the column count of vw_text_wrap */
    float width;   /* the width of vw_text_wrap_measured, 0 otherwise */
} vw_text_layout;
int vw_text_wrap(const char *text, int columns, vw_text_layout *layout);
/* Wraps proportional text to max_width using per-byte advances (kerning
 * only narrows a line, so lines never overflow). Breaks after spaces, and
 * inside words longer than a line. */
typedef float (*vw_advance_fn)(void *ctx, unsigned char c);
int vw_text_wrap_measured(const char *text, float max_width, vw_advance_fn advance, void *ctx, vw_text_layout *layout);
void vw_text_layout_free(vw_text_layout *layout);
/* The canvas camera, kept in XDG_CONFIG_HOME/dense-dragonslayer/camera.txt for the
 * next interactive session. Load returns 1 when restored, 0 when none is
 * saved, -1 with a useful error when the file cannot be used. */
int vw_camera_load(double *x, double *y, double *zoom, char *err, size_t cap);
int vw_camera_save(double x, double y, double zoom, char *err, size_t cap);
/* XDG_CONFIG_HOME/dense-dragonslayer (created when create is true). */
int vw_config_dir(char *out, size_t cap, bool create);
#endif
