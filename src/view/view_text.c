#include "view_text.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

void vw_text_layout_free(vw_text_layout *layout)
{
    free(layout->lines);
    memset(layout, 0, sizeof(*layout));
}

int vw_text_wrap(const char *text, int columns, vw_text_layout *layout)
{
    size_t p = 0, n = strlen(text), capacity = 128;
    vw_text_line *lines;
    int count = 0;
    if (n > VW_TEXT_LIMIT) return -1;
    if (columns < 1) columns = 1;
    lines = malloc(capacity * sizeof(*lines));
    if (lines == NULL) return -1;
    do {
        size_t start = p, end = p, space = p;
        while (end < n && text[end] != '\n' && end - start < (size_t)columns) {
            if (text[end] == ' ' || text[end] == '\t') space = end;
            end++;
        }
        if (end < n && text[end] != '\n' && space > start) end = space + 1;
        if ((size_t)count == capacity) {
            vw_text_line *next;
            capacity *= 2;
            next = realloc(lines, capacity * sizeof(*lines));
            if (next == NULL) { free(lines); return -1; }
            lines = next;
        }
        lines[count++] = (vw_text_line){start, end - start};
        p = end;
        if (p < n && text[p] == '\n') p++;
    } while (p < n);
    vw_text_layout_free(layout);
    layout->lines = lines;
    layout->count = count;
    layout->columns = columns;
    return 0;
}

int vw_text_wrap_measured(const char *text, float max_width, vw_advance_fn advance, void *ctx, vw_text_layout *layout)
{
    size_t p = 0, n = strlen(text), capacity = 128;
    vw_text_line *lines;
    int count = 0;
    if (n > VW_TEXT_LIMIT) return -1;
    lines = malloc(capacity * sizeof(*lines));
    if (lines == NULL) return -1;
    do {
        size_t start = p, end = p, space = p;
        float w = 0.0f;
        while (end < n && text[end] != '\n') {
            float a = advance(ctx, (unsigned char)(text[end] == '\t' ? ' ' : text[end]));
            if (w + a > max_width && end > start) break;
            w += a;
            if (text[end] == ' ' || text[end] == '\t') space = end;
            end++;
        }
        if (end < n && text[end] != '\n' && space > start) end = space + 1;
        if ((size_t)count == capacity) {
            vw_text_line *next;
            capacity *= 2;
            next = realloc(lines, capacity * sizeof(*lines));
            if (next == NULL) { free(lines); return -1; }
            lines = next;
        }
        lines[count++] = (vw_text_line){start, end - start};
        p = end;
        if (p < n && text[p] == '\n') p++;
    } while (p < n);
    vw_text_layout_free(layout);
    layout->lines = lines;
    layout->count = count;
    layout->columns = 0;
    layout->width = max_width;
    return 0;
}

int vw_config_dir(char *out, size_t cap, bool create)
{
    const char *base = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    char fallback[2048];
    int n;
    if (base == NULL || base[0] != '/') {
        if (home == NULL || home[0] != '/') { errno = ENOENT; return -1; }
        n = snprintf(fallback, sizeof(fallback), "%s/.config", home);
        if (n < 0 || (size_t)n >= sizeof(fallback)) { errno = ENAMETOOLONG; return -1; }
        base = fallback;
    }
    n = snprintf(out, cap, "%s/dense-dragonslayer", base);
    if (n < 0 || (size_t)n >= cap) { errno = ENAMETOOLONG; return -1; }
    if (create) {
        size_t i;
        for (i = 1; out[i]; i++) {
            if (out[i] == '/') {
                out[i] = '\0';
                if (mkdir(out, 0700) != 0 && errno != EEXIST) { out[i] = '/'; return -1; }
                out[i] = '/';
            }
        }
        if (mkdir(out, 0700) != 0 && errno != EEXIST) return -1;
    }
    return 0;
}

int vw_camera_load(double *x, double *y, double *zoom, char *err, size_t cap)
{
    char dir[2048];
    char path[2200];
    FILE *f;
    int got;
    if (vw_config_dir(dir, sizeof(dir), false) != 0) return 0;
    (void)snprintf(path, sizeof(path), "%s/camera.txt", dir);
    f = fopen(path, "r");
    if (f == NULL) return 0;
    got = fscanf(f, "%lf %lf %lf", x, y, zoom);
    fclose(f);
    if (got != 3) {
        (void)snprintf(err, cap, "%s is damaged (expected three numbers)", path);
        return -1;
    }
    return 1;
}

int vw_camera_save(double x, double y, double zoom, char *err, size_t cap)
{
    char dir[2048];
    char path[2200];
    FILE *f;
    if (vw_config_dir(dir, sizeof(dir), true) != 0) {
        (void)snprintf(err, cap, "cannot create the dense-dragonslayer config folder: %s", strerror(errno));
        return -1;
    }
    (void)snprintf(path, sizeof(path), "%s/camera.txt", dir);
    f = fopen(path, "w");
    if (f == NULL) {
        (void)snprintf(err, cap, "%s: %s", path, strerror(errno));
        return -1;
    }
    (void)fprintf(f, "%.17g %.17g %.17g\n", x, y, zoom);
    fclose(f);
    return 0;
}
