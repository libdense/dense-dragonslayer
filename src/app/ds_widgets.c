/* dense-dragonslayer - plate widgets (see ds_widgets.h). */
#include "ds_widgets.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DW_DIFF_MAX_LINES 4000

static bool dw_in(vw_rect r, float x, float y)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

float dw_group_heading_font(float x, float y, float w, const char *text, vw_font font)
{
    float tw = vw_ui_caps(x, y, w, text, font, vw_pal.ink);
    float ly = y + vw_gl_line_height(font) * 0.62f;
    float dx;
    for (dx = x + tw + 12.0f; dx < x + w; dx += 4.0f) vw_gl_rect((vw_rect){dx, ly, 1.0f, 1.0f}, vw_pal.chord);
    return y + vw_gl_line_height(font) + 8.0f;
}

float dw_group_heading(vw_ui *ui, float x, float y, float w, const char *text)
{
    return dw_group_heading_font(x, y, w, text, ui->title);
}

bool dw_toggle_box(vw_ui *ui, vw_rect r, bool on, bool enabled)
{
    bool hot = enabled && vw_ui_hover(ui, r);
    const char *label = on ? "ON" : "OFF";
    float lh = vw_gl_line_height(ui->label);
    if (on) {
        vw_gl_rect(r, enabled ? vw_pal.moss : vw_pal.chord);
    } else {
        vw_gl_rect(r, hot ? vw_pal.shade : vw_pal.paper);
        vw_gl_frame(r, 1.0f, vw_pal.ink);
    }
    vw_ui_text_center(r.x + r.w / 2.0f, r.y + (r.h - lh) / 2.0f, r.w, label, ui->label, on ? vw_pal.paper : vw_pal.ink);
    return enabled && vw_ui_click(ui, r);
}

static void dw_arrow(vw_rect r, bool left, vw_color c)
{
    float cx = r.x + r.w / 2.0f;
    float cy = r.y + r.h / 2.0f;
    float s = r.h * 0.22f;
    if (left) vw_gl_triangle(cx + s * 0.7f, cy - s, cx + s * 0.7f, cy + s, cx - s * 0.7f, cy, c);
    else vw_gl_triangle(cx - s * 0.7f, cy - s, cx - s * 0.7f, cy + s, cx + s * 0.7f, cy, c);
}

int dw_stepper(vw_ui *ui, vw_rect r, const char *text, bool enabled)
{
    float b = r.h;
    vw_rect lb = {r.x, r.y, b, r.h};
    vw_rect rb = {r.x + r.w - b, r.y, b, r.h};
    float lh = vw_gl_line_height(ui->mono);
    int result = 0;
    vw_gl_rect(lb, vw_ui_hover(ui, lb) && enabled ? vw_pal.shade : vw_pal.paper);
    vw_gl_frame(lb, 1.0f, vw_pal.ink);
    dw_arrow(lb, true, enabled ? vw_pal.ink : vw_pal.faint);
    vw_gl_rect(rb, vw_ui_hover(ui, rb) && enabled ? vw_pal.shade : vw_pal.paper);
    vw_gl_frame(rb, 1.0f, vw_pal.ink);
    dw_arrow(rb, false, enabled ? vw_pal.ink : vw_pal.faint);
    vw_ui_text_center(r.x + r.w / 2.0f, r.y + (r.h - lh) / 2.0f, r.w - 2.0f * b - 8.0f, text, ui->mono, enabled ? vw_pal.ink : vw_pal.chord);
    if (enabled && vw_ui_click(ui, lb)) result = -1;
    if (enabled && vw_ui_click(ui, rb)) result = 1;
    return result;
}

bool dw_slider(vw_ui *ui, dw_widgets *w, int id, vw_rect r, double *t)
{
    const vw_input *in = ui->input;
    float ty = r.y + r.h / 2.0f;
    float kx;
    int i;
    double before = *t;
    vw_rect knob;
    if (in != NULL && in->clicked && !ui->click_taken && dw_in(r, in->mouse_x, in->mouse_y)) {
        w->drag_id = id;
        ui->click_taken = true;
    }
    if (w->drag_id == id && in != NULL) {
        if (!in->mouse_down && !in->clicked) {
            w->drag_id = 0;
        } else {
            double v = (in->mouse_x - r.x) / (r.w > 1.0f ? r.w : 1.0f);
            *t = v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
        }
    }
    vw_gl_rect((vw_rect){r.x, ty - 0.5f, r.w, 1.0f}, vw_pal.chord);
    for (i = 0; i <= 10; ++i) {
        float x = r.x + r.w * (float)i / 10.0f;
        vw_gl_rect((vw_rect){x, ty - (i % 5 == 0 ? 3.0f : 2.0f), 1.0f, i % 5 == 0 ? 6.0f : 4.0f}, vw_pal.faint);
    }
    kx = r.x + (float)(*t) * r.w;
    vw_gl_rect((vw_rect){r.x, ty - 1.0f, kx - r.x, 2.0f}, vw_pal.ink);
    knob = (vw_rect){kx - 3.0f, ty - 7.0f, 6.0f, 14.0f};
    vw_gl_rect(knob, w->drag_id == id || vw_ui_hover(ui, r) ? vw_pal.moss : vw_pal.ink);
    return *t != before;
}

void dw_ci_bar(vw_rect r, double pct, double lo, double hi, double range, double threshold, vw_color fill)
{
    float cx = r.x + r.w / 2.0f;
    float half = r.w / 2.0f;
    float cy = r.y + r.h / 2.0f;
    vw_gl_rect(r, vw_alpha(vw_pal.glow, 0.85f));
    vw_gl_frame(r, 1.0f, vw_pal.faint);
    if (range <= 0.0) range = 1.0;
    if (isfinite(threshold) && threshold > 0.0 && threshold < range) {
        float d = (float)(threshold / range) * half;
        vw_gl_line_dashed(cx + d, r.y, cx + d, r.y + r.h, 1.0f, 3.0f, 3.0f, vw_pal.chord);
        vw_gl_line_dashed(cx - d, r.y, cx - d, r.y + r.h, 1.0f, 3.0f, 3.0f, vw_pal.chord);
    }
    if (isfinite(pct)) {
        double c = pct > range ? range : (pct < -range ? -range : pct);
        float x = cx + (float)(c / range) * half;
        vw_rect bar = x >= cx ? (vw_rect){cx, r.y + r.h * 0.22f, x - cx, r.h * 0.56f} : (vw_rect){x, r.y + r.h * 0.22f, cx - x, r.h * 0.56f};
        vw_gl_rect(bar, fill);
    }
    if (isfinite(lo) && isfinite(hi)) {
        double a = lo < -range ? -range : (lo > range ? range : lo);
        double b = hi < -range ? -range : (hi > range ? range : hi);
        float xa = cx + (float)(a / range) * half;
        float xb = cx + (float)(b / range) * half;
        vw_gl_line(xa, cy, xb, cy, 1.4f, vw_pal.ink);
        vw_gl_line(xa, cy - r.h * 0.3f, xa, cy + r.h * 0.3f, 1.4f, vw_pal.ink);
        vw_gl_line(xb, cy - r.h * 0.3f, xb, cy + r.h * 0.3f, 1.4f, vw_pal.ink);
    }
    vw_gl_rect((vw_rect){cx - 0.5f, r.y, 1.0f, r.h}, vw_pal.ink);
}

int dw_text_view(vw_ui *ui, vw_rect area, const char *text, int *scroll, dw_text_mode mode, vw_font font)
{
    float lh = vw_gl_line_height(font) + 1.0f;
    float gutter = vw_gl_char_width(font) * 5.5f;
    int visible = (int)((area.h - 8.0f) / lh);
    int total = 1;
    int line = 0;
    const char *p;
    const char *start;
    char num[16];
    if (text == NULL) text = "";
    for (p = text; *p != '\0'; ++p) {
        if (*p == '\n') total++;
    }
    if (ui->input != NULL && ui->input->wheel != 0.0f && vw_ui_hover(ui, area) && !ui->wheel_taken) {
        *scroll -= (int)lroundf(ui->input->wheel * 3.0f);
        ui->wheel_taken = true;
    }
    if (*scroll > total - visible) *scroll = total - visible;
    if (*scroll < 0) *scroll = 0;
    vw_gl_rect(area, vw_pal.paper);
    vw_gl_frame(area, 1.0f, vw_pal.ink);
    vw_gl_rect((vw_rect){area.x + gutter, area.y, 1.0f, area.h}, vw_pal.faint);
    vw_gl_clip(area);
    start = text;
    for (p = text;; ++p) {
        if (*p == '\n' || *p == '\0') {
            if (line >= *scroll && line < *scroll + visible) {
                float y = area.y + 4.0f + (float)(line - *scroll) * lh;
                size_t n = (size_t)(p - start);
                vw_color c = vw_pal.ink;
                if (mode == DW_TEXT_DIFF && n > 0) {
                    if (start[0] == '+') {
                        vw_gl_rect((vw_rect){area.x + gutter + 1.0f, y - 1.0f, area.w - gutter - 2.0f, lh}, vw_alpha(vw_pal.sage, 0.28f));
                        c = vw_pal.moss;
                    } else if (start[0] == '-') {
                        vw_gl_rect((vw_rect){area.x + gutter + 1.0f, y - 1.0f, area.w - gutter - 2.0f, lh}, vw_alpha(vw_pal.rust, 0.18f));
                        c = vw_pal.rust;
                    }
                }
                (void)snprintf(num, sizeof(num), "%4d", line + 1);
                (void)vw_gl_text(area.x + 4.0f, y, num, font, vw_pal.chord);
                (void)vw_gl_text_n(area.x + gutter + 8.0f, y, start, n, font, c);
            }
            line++;
            if (*p == '\0') break;
            start = p + 1;
        }
    }
    vw_gl_unclip();
    if (total > visible) {
        float th = area.h * (float)visible / (float)total;
        float ty = area.y + (area.h - th) * (float)*scroll / (float)(total - visible > 0 ? total - visible : 1);
        vw_gl_rect((vw_rect){area.x + area.w - 5.0f, ty, 3.0f, th}, vw_pal.chord);
    }
    return total;
}

/* Lines of a text as offsets; returns the count. */
static int dw_lines(const char *t, const char **starts, int *lens, int max)
{
    int n = 0;
    const char *s = t;
    const char *p;
    for (p = t;; ++p) {
        if (*p == '\n' || *p == '\0') {
            if (n < max) {
                starts[n] = s;
                lens[n] = (int)(p - s);
                n++;
            }
            if (*p == '\0') break;
            s = p + 1;
        }
    }
    return n;
}

static bool dw_line_eq(const char *a, int la, const char *b, int lb)
{
    return la == lb && memcmp(a, b, (size_t)la) == 0;
}

int dw_line_diff(const char *a, const char *b, char *out, size_t cap)
{
    static const char *as[DW_DIFF_MAX_LINES];
    static const char *bs[DW_DIFF_MAX_LINES];
    static int al[DW_DIFF_MAX_LINES];
    static int bl[DW_DIFF_MAX_LINES];
    int na;
    int nb;
    int i;
    int j;
    int changed = 0;
    size_t used = 0;
    unsigned short *lcs;
    if (cap == 0) return 0;
    out[0] = '\0';
    if (a == NULL) a = "";
    if (b == NULL) b = "";
    na = dw_lines(a, as, al, DW_DIFF_MAX_LINES);
    nb = dw_lines(b, bs, bl, DW_DIFF_MAX_LINES);
    lcs = (unsigned short *)calloc((size_t)(na + 1) * (size_t)(nb + 1), sizeof(unsigned short));
    if (lcs == NULL) {
        (void)snprintf(out, cap, "(the files are too large to diff here)");
        return 0;
    }
#define DW_L(x, y) lcs[(size_t)(x) * (size_t)(nb + 1) + (size_t)(y)]
    for (i = na - 1; i >= 0; --i) {
        for (j = nb - 1; j >= 0; --j) {
            if (dw_line_eq(as[i], al[i], bs[j], bl[j])) DW_L(i, j) = (unsigned short)(DW_L(i + 1, j + 1) + 1);
            else DW_L(i, j) = DW_L(i + 1, j) > DW_L(i, j + 1) ? DW_L(i + 1, j) : DW_L(i, j + 1);
        }
    }
    i = 0;
    j = 0;
    while (i < na || j < nb) {
        const char *s;
        int l;
        char mark;
        if (i < na && j < nb && dw_line_eq(as[i], al[i], bs[j], bl[j])) {
            mark = ' ';
            s = as[i];
            l = al[i];
            i++;
            j++;
        } else if (j < nb && (i >= na || DW_L(i, j + 1) >= DW_L(i + 1, j))) {
            mark = '+';
            s = bs[j];
            l = bl[j];
            j++;
            changed++;
        } else {
            mark = '-';
            s = as[i];
            l = al[i];
            i++;
            changed++;
        }
        if (used + (size_t)l + 4 >= cap) break;
        out[used++] = mark;
        out[used++] = ' ';
        memcpy(out + used, s, (size_t)l);
        used += (size_t)l;
        out[used++] = '\n';
        out[used] = '\0';
    }
#undef DW_L
    free(lcs);
    return changed;
}

float dw_wrap(float x, float y, float w, const char *text, vw_font font, vw_color c, float line_gap)
{
    char line[512];
    size_t n = 0;
    const char *p = text;
    float lh = vw_gl_line_height(font) + line_gap;
    while (*p != '\0') {
        const char *word = p;
        size_t wl;
        while (*p != '\0' && *p != ' ' && *p != '\n') ++p;
        wl = (size_t)(p - word);
        if (n > 0 && (vw_gl_text_width_n(line, n, font) + vw_gl_text_width(" ", font) + vw_gl_text_width_n(word, wl, font) > w ||
                      n + wl + 2 >= sizeof(line))) {
            (void)vw_gl_text_n(x, y, line, n, font, c);
            y += lh;
            n = 0;
        }
        if (n > 0) line[n++] = ' ';
        if (wl > sizeof(line) - n - 1) wl = sizeof(line) - n - 1;
        memcpy(line + n, word, wl);
        n += wl;
        if (*p == '\n') {
            (void)vw_gl_text_n(x, y, line, n, font, c);
            y += lh;
            n = 0;
            ++p;
            continue;
        }
        if (*p == ' ') ++p;
    }
    if (n > 0) {
        (void)vw_gl_text_n(x, y, line, n, font, c);
        y += lh;
    }
    return y;
}
