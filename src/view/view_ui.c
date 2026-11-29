/* dense-dragonslayer - drawing helpers (see view_ui.h). */
#include "view_ui.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define VW_TEXT_MAX 2048
#define VW_ELLIPSIS "..."

/* Sizes at scale 1, in layout units. */
#define VW_BODY_SIZE 14.0f
#define VW_MONO_SIZE 13.0f
#define VW_TITLE_SIZE 11.5f
#define VW_TITLE_TRACK 1.6f
#define VW_LABEL_SIZE 10.5f
#define VW_LABEL_TRACK 1.3f
#define VW_BUTTON_SIZE 12.0f
#define VW_BUTTON_TRACK 1.0f
#define VW_SMALL_SIZE 12.5f
#define VW_PAD 8.0f
#define VW_ROW_PAD 6.0f
#define VW_TAG_PAD 5.0f
#define VW_POPUP_ROWS_MAX 14

static vw_color vw_hex(unsigned hex)
{
    vw_color c;
    c.r = (float)((hex >> 16) & 0xff) / 255.0f;
    c.g = (float)((hex >> 8) & 0xff) / 255.0f;
    c.b = (float)(hex & 0xff) / 255.0f;
    c.a = 1.0f;
    return c;
}

#define VW_C(hex)                                                                                                  \
    {                                                                                                              \
        (float)(((hex) >> 16) & 0xff) / 255.0f, (float)(((hex) >> 8) & 0xff) / 255.0f, (float)((hex)&0xff) / 255.0f, \
            1.0f                                                                                                   \
    }

#define VW_INK 0x1c1a16
#define VW_PAPER 0xe9e2d2
#define VW_FAINT 0x9e9685
#define VW_GLOW 0xe1dac9
#define VW_CHORD 0x78746b
#define VW_SHADE 0xd6cdb8
#define VW_SAND 0xb9b095
#define VW_SAGE 0x557a68
#define VW_MOSS 0x2f4f45
#define VW_RUST 0xa34a3f
#define VW_UMBER 0x7d6a3e

const vw_palette vw_pal = {
    VW_C(VW_INK),   VW_C(VW_PAPER), VW_C(VW_FAINT), VW_C(VW_GLOW), VW_C(VW_CHORD), VW_C(VW_SHADE),
    VW_C(VW_SAND),  VW_C(VW_SAGE),  VW_C(VW_MOSS),  VW_C(VW_RUST), VW_C(VW_UMBER),
    VW_C(VW_INK),   /* background */
    VW_C(VW_PAPER), /* panel */
    VW_C(VW_GLOW),  /* panel_alt */
    VW_C(VW_SHADE), /* panel_hot */
    VW_C(VW_FAINT), /* border */
    VW_C(VW_INK),   /* text */
    VW_C(VW_CHORD), /* dim */
    VW_C(VW_MOSS),  /* accent */
    VW_C(VW_MOSS),  /* good */
    VW_C(VW_UMBER), /* warn */
    VW_C(VW_RUST),  /* bad */
    VW_C(VW_SAGE),  /* info */
    VW_C(VW_CHORD), /* edge */
};

vw_color vw_rgb(unsigned hex)
{
    return vw_hex(hex);
}

vw_color vw_alpha(vw_color c, float a)
{
    c.a = a;
    return c;
}

bool vw_color_equal(vw_color a, vw_color b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

void vw_ui_rescale(vw_ui *ui, float scale)
{
    float s = scale > 0.0f ? scale : 1.0f;
    ui->scale = s;
    ui->font = vw_font_make(VW_FACE_SERIF, VW_BODY_SIZE * s, 0.0f);
    ui->italic = vw_font_make(VW_FACE_SERIF_ITALIC, VW_BODY_SIZE * s, 0.0f);
    ui->bold = vw_font_make(VW_FACE_SERIF_BOLD, VW_BODY_SIZE * s, 0.0f);
    ui->mono = vw_font_make(VW_FACE_MONO, VW_MONO_SIZE * s, 0.0f);
    ui->title = vw_font_make(VW_FACE_SERIF_BOLD, VW_TITLE_SIZE * s, VW_TITLE_TRACK * s);
    ui->label = vw_font_make(VW_FACE_SERIF_BOLD, VW_LABEL_SIZE * s, VW_LABEL_TRACK * s);
    ui->button = vw_font_make(VW_FACE_SERIF, VW_BUTTON_SIZE * s, VW_BUTTON_TRACK * s);
    ui->small = vw_font_make(VW_FACE_SERIF_ITALIC, VW_SMALL_SIZE * s, 0.0f);
    ui->line = vw_gl_line_height(ui->font);
    ui->ch = vw_gl_char_width(ui->font);
    ui->mono_line = vw_gl_line_height(ui->mono);
    ui->mono_ch = vw_gl_char_width(ui->mono);
    ui->pad = VW_PAD * s;
    ui->row = ui->line + VW_ROW_PAD * s;
}

void vw_ui_begin(vw_ui *ui, const vw_input *input, float scale)
{
    ui->input = input;
    vw_ui_rescale(ui, scale);
    ui->click_taken = false;
    ui->wheel_taken = false;
    ui->popup_seen = false;
    if (ui->popup_id != 0 && input->clicked) {
        float x = input->mouse_x;
        float y = input->mouse_y;
        vw_rect b = ui->popup_box;
        vw_rect a = ui->popup_anchor;
        ui->click_taken = true;
        if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) {
            float row_h = b.h / (float)(ui->popup_count < VW_POPUP_ROWS_MAX ? ui->popup_count : VW_POPUP_ROWS_MAX);
            int k = ui->popup_scroll + (int)((y - b.y) / row_h);
            if (k >= 0 && k < ui->popup_count) {
                ui->popup_result = k;
            }
        } else if (!(x >= a.x && x < a.x + a.w && y >= a.y && y < a.y + a.h)) {
            ui->popup_id = 0;
        } else {
            ui->popup_id = 0; /* the anchor toggles it closed */
        }
    }
    if (ui->popup_id != 0 && input->wheel != 0.0f) {
        vw_rect b = ui->popup_box;
        if (input->mouse_x >= b.x && input->mouse_x < b.x + b.w && input->mouse_y >= b.y && input->mouse_y < b.y + b.h) {
            int max_scroll = ui->popup_count - VW_POPUP_ROWS_MAX;
            ui->popup_scroll += input->wheel > 0.0f ? -1 : 1;
            if (ui->popup_scroll > max_scroll) ui->popup_scroll = max_scroll;
            if (ui->popup_scroll < 0) ui->popup_scroll = 0;
            ui->wheel_taken = true;
        }
    }
}

bool vw_ui_hover(const vw_ui *ui, vw_rect r)
{
    float x = ui->input->mouse_x;
    float y = ui->input->mouse_y;
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

bool vw_ui_click(vw_ui *ui, vw_rect r)
{
    if (ui->click_taken || !ui->input->clicked || !vw_ui_hover(ui, r)) {
        return false;
    }
    ui->click_taken = true;
    return true;
}

void vw_ui_panel(vw_rect r, vw_color fill, vw_color border)
{
    vw_gl_rect(r, fill);
    vw_gl_frame(r, 1.0f, border);
}

void vw_ui_plate(vw_rect r, float inset, float heavy, float thin)
{
    vw_rect outer = {r.x + inset, r.y + inset, r.w - 2.0f * inset, r.h - 2.0f * inset};
    float gap = inset * 0.66f;
    vw_rect inner = {outer.x + gap, outer.y + gap, outer.w - 2.0f * gap, outer.h - 2.0f * gap};
    vw_gl_rect(r, vw_pal.paper);
    vw_gl_frame(outer, heavy, vw_pal.ink);
    vw_gl_frame(inner, thin, vw_pal.ink);
}

/* The longest prefix of text that fits max_w with "..." appended. */
static size_t vw_fit_length(const char *text, size_t length, float max_w, vw_font font, bool *cut)
{
    float ell;
    size_t lo = 0;
    size_t hi = length;
    *cut = false;
    if (vw_gl_text_width_n(text, length, font) <= max_w) {
        return length;
    }
    *cut = true;
    ell = vw_gl_text_width(VW_ELLIPSIS, font);
    while (lo < hi) {
        size_t mid = (lo + hi + 1) / 2;
        if (vw_gl_text_width_n(text, mid, font) + ell <= max_w) {
            lo = mid;
        } else {
            hi = mid - 1;
        }
    }
    while (lo > 0 && text[lo - 1] == ' ') {
        lo--;
    }
    return lo;
}

float vw_ui_text_font(float x, float y, float max_w, const char *text, vw_font font, vw_color c)
{
    size_t length;
    size_t fit;
    bool cut = false;
    float w;
    if (text == NULL || max_w <= 0.0f) {
        return 0.0f;
    }
    length = strlen(text);
    fit = vw_fit_length(text, length, max_w, font, &cut);
    w = vw_gl_text_n(x, y, text, fit, font, c);
    if (cut) {
        if (font.track > 0.0f && fit > 0) {
            w += font.track;
        }
        w += vw_gl_text(x + w, y, VW_ELLIPSIS, font, c);
    }
    return w;
}

float vw_ui_text(const vw_ui *ui, float x, float y, float max_w, const char *text, vw_color c)
{
    vw_font font = vw_color_equal(c, vw_pal.dim) ? ui->italic : ui->font;
    return vw_ui_text_font(x, y, max_w, text, font, c);
}

void vw_ui_text_right(const vw_ui *ui, float right, float y, const char *text, vw_color c)
{
    vw_font font = vw_color_equal(c, vw_pal.dim) ? ui->italic : ui->font;
    (void)vw_gl_text(right - vw_gl_text_width(text, font), y, text, font, c);
}

void vw_ui_text_center(float cx, float y, float max_w, const char *text, vw_font font, vw_color c)
{
    float w = vw_gl_text_width(text, font);
    if (max_w > 0.0f && w > max_w) {
        (void)vw_ui_text_font(cx - max_w / 2.0f, y, max_w, text, font, c);
        return;
    }
    (void)vw_gl_text(cx - w / 2.0f, y, text, font, c);
}

static void vw_upper(const char *text, char *out, size_t cap)
{
    size_t i;
    for (i = 0; i + 1 < cap && text[i] != '\0'; ++i) {
        out[i] = (char)toupper((unsigned char)text[i]);
    }
    out[i] = '\0';
}

float vw_ui_caps(float x, float y, float max_w, const char *text, vw_font font, vw_color c)
{
    char upper[VW_TEXT_MAX];
    vw_upper(text, upper, sizeof(upper));
    return vw_ui_text_font(x, y, max_w, upper, font, c);
}

float vw_ui_caps_width(const char *text, vw_font font)
{
    char upper[VW_TEXT_MAX];
    vw_upper(text, upper, sizeof(upper));
    return vw_gl_text_width(upper, font);
}

float vw_ui_advance(void *font, unsigned char c)
{
    return vw_gl_glyph_advance(*(const vw_font *)font, c);
}

void vw_ui_bar(vw_rect r, double fraction, vw_color fill, vw_color back)
{
    vw_rect done = r;
    if (fraction < 0.0) {
        fraction = 0.0;
    }
    if (fraction > 1.0) {
        fraction = 1.0;
    }
    vw_gl_rect(r, back);
    done.w = (float)(r.w * fraction);
    vw_gl_rect(done, fill);
    vw_gl_frame(r, 1.0f, vw_pal.ink);
}

float vw_ui_tag(const vw_ui *ui, float x, float y, const char *text, vw_color fill, vw_color c)
{
    float pad = VW_TAG_PAD * ui->scale;
    float w = vw_ui_caps_width(text, ui->label) + 2.0f * pad;
    float h = ui->line - 2.0f * ui->scale;
    vw_rect r = {x, y + ui->scale, w, h};
    float ty = r.y + (h - vw_gl_line_height(ui->label)) / 2.0f;
    vw_gl_rect(r, vw_alpha(fill, fill.a < 0.3f ? fill.a : 0.3f));
    vw_gl_frame(r, 1.0f, c);
    (void)vw_ui_caps(x + pad, ty, w, text, ui->label, c);
    return w;
}

float vw_ui_heading(const vw_ui *ui, float x, float y, float w, const char *text)
{
    float h = vw_gl_line_height(ui->title);
    (void)vw_ui_caps(x, y, w, text, ui->title, vw_pal.ink);
    vw_gl_rect((vw_rect){x, y + h + 2.0f * ui->scale, w, 1.0f}, vw_pal.ink);
    return y + h + 2.0f * ui->scale + ui->pad;
}

bool vw_ui_button(vw_ui *ui, vw_rect r, const char *label, bool active)
{
    bool hover = vw_ui_hover(ui, r) && !ui->click_taken;
    vw_color fill = active ? vw_pal.ink : (hover ? vw_pal.shade : vw_pal.glow);
    vw_color ink = active ? vw_pal.paper : vw_pal.ink;
    float lh = vw_gl_line_height(ui->button);
    vw_gl_rect(r, fill);
    vw_gl_frame(r, 1.0f, vw_pal.ink);
    (void)vw_ui_caps(r.x + ui->pad * 0.75f, r.y + (r.h - lh) / 2.0f, r.w - ui->pad * 1.5f, label, ui->button, ink);
    return vw_ui_click(ui, r);
}

static vw_rect vw_to_pixels(vw_rect r)
{
    vw_xform x = vw_gl_xform();
    vw_rect p;
    p.x = (float)(r.x * x.scale + x.ox);
    p.y = (float)(r.y * x.scale + x.oy);
    p.w = (float)(r.w * x.scale);
    p.h = (float)(r.h * x.scale);
    return p;
}

int vw_ui_select(vw_ui *ui, int id, vw_rect r, const char *const *options, int count, int current, bool enabled)
{
    bool hover = enabled && vw_ui_hover(ui, r) && !ui->click_taken;
    vw_color ink = enabled ? vw_pal.ink : vw_pal.faint;
    float lh = vw_gl_line_height(ui->font);
    float caret = r.h * 0.22f;
    float cx = r.x + r.w - ui->pad - caret;
    float cy = r.y + r.h / 2.0f;
    int result = current;
    int i;
    vw_gl_rect(r, hover ? vw_pal.shade : vw_pal.glow);
    vw_gl_frame(r, 1.0f, ink);
    if (current >= 0 && current < count) {
        (void)vw_ui_text_font(r.x + ui->pad * 0.75f, r.y + (r.h - lh) / 2.0f, r.w - ui->pad * 2.0f - 2.0f * caret,
                              options[current], ui->font, ink);
    }
    vw_gl_triangle(cx - caret, cy - caret * 0.5f, cx + caret, cy - caret * 0.5f, cx, cy + caret * 0.6f, ink);
    if (ui->popup_id == id) {
        ui->popup_seen = true;
        if (ui->popup_result >= 0 && ui->popup_result < count) {
            result = ui->popup_result;
            ui->popup_id = 0;
            ui->popup_result = -1;
        } else {
            ui->popup_anchor = vw_to_pixels(r);
            ui->popup_count = count < VW_UI_OPTIONS_MAX ? count : VW_UI_OPTIONS_MAX;
            for (i = 0; i < ui->popup_count; ++i) {
                (void)snprintf(ui->popup_options[i], VW_UI_OPTION_CHARS, "%s", options[i]);
            }
            ui->popup_current = current;
        }
        return result;
    }
    if (enabled && count > 0 && vw_ui_click(ui, r)) {
        ui->popup_id = id;
        ui->popup_result = -1;
        ui->popup_anchor = vw_to_pixels(r);
        ui->popup_count = count < VW_UI_OPTIONS_MAX ? count : VW_UI_OPTIONS_MAX;
        for (i = 0; i < ui->popup_count; ++i) {
            (void)snprintf(ui->popup_options[i], VW_UI_OPTION_CHARS, "%s", options[i]);
        }
        ui->popup_current = current;
        ui->popup_scroll = current > VW_POPUP_ROWS_MAX / 2 ? current - VW_POPUP_ROWS_MAX / 2 : 0;
        if (ui->popup_scroll > ui->popup_count - VW_POPUP_ROWS_MAX) ui->popup_scroll = ui->popup_count - VW_POPUP_ROWS_MAX;
        if (ui->popup_scroll < 0) ui->popup_scroll = 0;
        ui->popup_box.w = 0.0f;
        ui->popup_seen = true;
    }
    return result;
}

void vw_ui_end(vw_ui *ui)
{
    vw_rect a = ui->popup_anchor;
    float row_h;
    float w = a.w;
    float h;
    int shown;
    int i;
    vw_xform saved = vw_gl_xform();
    if (ui->popup_id != 0 && !ui->popup_seen) {
        ui->popup_id = 0; /* its control is gone */
    }
    if (ui->popup_id == 0 || ui->popup_count == 0) {
        return;
    }
    vw_gl_set_xform(vw_gl_identity());
    row_h = vw_gl_line_height(ui->font) + 6.0f * ui->scale;
    shown = ui->popup_count < VW_POPUP_ROWS_MAX ? ui->popup_count : VW_POPUP_ROWS_MAX;
    for (i = 0; i < ui->popup_count; ++i) {
        float tw = vw_gl_text_width(ui->popup_options[i], ui->font) + 3.0f * ui->pad;
        if (tw > w) w = tw;
    }
    h = row_h * (float)shown;
    ui->popup_box.x = a.x;
    ui->popup_box.y = a.y + a.h + 2.0f;
    if (ui->popup_box.y + h > (float)ui->input->height - 4.0f && a.y - h - 2.0f > 4.0f) {
        ui->popup_box.y = a.y - h - 2.0f;
    }
    if (ui->popup_box.x + w > (float)ui->input->width - 4.0f) {
        ui->popup_box.x = (float)ui->input->width - 4.0f - w;
    }
    ui->popup_box.w = w;
    ui->popup_box.h = h;
    vw_gl_rect((vw_rect){ui->popup_box.x + 3.0f, ui->popup_box.y + 3.0f, w, h}, vw_alpha(vw_pal.ink, 0.25f));
    vw_gl_rect(ui->popup_box, vw_pal.paper);
    for (i = 0; i < shown; ++i) {
        int k = ui->popup_scroll + i;
        vw_rect row = {ui->popup_box.x, ui->popup_box.y + row_h * (float)i, w, row_h};
        bool hot = ui->input->mouse_x >= row.x && ui->input->mouse_x < row.x + row.w && ui->input->mouse_y >= row.y &&
                   ui->input->mouse_y < row.y + row.h;
        if (k == ui->popup_current) {
            vw_gl_rect(row, vw_pal.ink);
        } else if (hot) {
            vw_gl_rect(row, vw_pal.shade);
        }
        (void)vw_ui_text_font(row.x + ui->pad, row.y + 3.0f * ui->scale, w - 2.0f * ui->pad, ui->popup_options[k],
                              ui->font, k == ui->popup_current ? vw_pal.paper : vw_pal.ink);
    }
    if (ui->popup_count > shown) {
        float track = h * (float)shown / (float)ui->popup_count;
        float top = h * (float)ui->popup_scroll / (float)ui->popup_count;
        vw_gl_rect((vw_rect){ui->popup_box.x + w - 4.0f * ui->scale, ui->popup_box.y + top, 3.0f * ui->scale, track},
                   vw_pal.chord);
    }
    vw_gl_frame(ui->popup_box, 1.0f, vw_pal.ink);
    vw_gl_set_xform(saved);
}

bool vw_ui_check(vw_ui *ui, vw_rect r, const char *label, bool checked, bool enabled)
{
    float box = vw_gl_line_height(ui->font) * 0.72f;
    vw_rect b = {r.x, r.y + (r.h - box) / 2.0f, box, box};
    vw_color ink = enabled ? vw_pal.ink : vw_pal.faint;
    vw_gl_rect(b, vw_ui_hover(ui, r) && enabled ? vw_pal.shade : vw_pal.glow);
    vw_gl_frame(b, 1.0f, ink);
    if (checked) {
        vw_color mark = enabled ? vw_pal.moss : vw_pal.faint;
        vw_gl_line(b.x + box * 0.2f, b.y + box * 0.52f, b.x + box * 0.42f, b.y + box * 0.76f, 1.8f * ui->scale, mark);
        vw_gl_line(b.x + box * 0.42f, b.y + box * 0.76f, b.x + box * 0.82f, b.y + box * 0.24f, 1.8f * ui->scale, mark);
    }
    (void)vw_ui_text_font(b.x + box + ui->pad * 0.75f, r.y + (r.h - ui->line) / 2.0f, r.w - box - ui->pad, label,
                          ui->font, ink);
    return enabled && vw_ui_click(ui, r);
}

void vw_table_begin(const vw_ui *ui, vw_table *table, vw_rect area, const int *chars, int columns, int scroll)
{
    float x = area.x;
    int i;
    memset(table, 0, sizeof(*table));
    table->area = area;
    table->columns = columns > VW_TABLE_MAX_COLUMNS ? VW_TABLE_MAX_COLUMNS : columns;
    table->y = area.y;
    table->scroll = scroll > 0 ? scroll : 0;
    for (i = 0; i < table->columns; ++i) {
        float w = chars[i] > 0 ? (float)chars[i] * ui->ch : (area.x + area.w) - x;
        table->x[i] = x;
        table->w[i] = w;
        x += w + ui->ch;
    }
}

void vw_table_header(const vw_ui *ui, vw_table *table, const char *const *titles)
{
    vw_rect r;
    int i;
    float lh = vw_gl_line_height(ui->label);
    r.x = table->area.x;
    r.y = table->y;
    r.w = table->area.w;
    r.h = ui->row;
    vw_gl_rect(r, vw_pal.glow);
    for (i = 0; i < table->columns; ++i) {
        (void)vw_ui_caps(table->x[i] + 4.0f * ui->scale, table->y + (ui->row - lh) / 2.0f, table->w[i] - 2.0f,
                         titles[i], ui->label, vw_pal.chord);
    }
    vw_gl_rect((vw_rect){r.x, r.y + r.h - 1.0f, r.w, 1.0f}, vw_alpha(vw_pal.ink, 0.6f));
    table->y += ui->row;
}

bool vw_table_row(const vw_ui *ui, vw_table *table, vw_rect *row_rect)
{
    if (table->skipped < table->scroll) {
        table->skipped++;
        return false;
    }
    if (table->y + ui->row > table->area.y + table->area.h - ui->row) {
        table->hidden++;
        return false;
    }
    row_rect->x = table->area.x;
    row_rect->y = table->y;
    row_rect->w = table->area.w;
    row_rect->h = ui->row;
    if (table->rows % 2 == 1) {
        vw_gl_rect(*row_rect, vw_alpha(vw_pal.glow, 0.55f));
    }
    if (vw_ui_hover(ui, *row_rect)) {
        vw_gl_rect(*row_rect, vw_pal.shade);
    }
    vw_gl_rect((vw_rect){row_rect->x, row_rect->y + row_rect->h - 1.0f, row_rect->w, 1.0f}, vw_alpha(vw_pal.faint, 0.5f));
    table->rows++;
    table->y += ui->row;
    return true;
}

void vw_table_cell(const vw_ui *ui, const vw_table *table, int column, const char *text, vw_color c)
{
    if (column < 0 || column >= table->columns) {
        return;
    }
    (void)vw_ui_text(ui, table->x[column] + 4.0f * ui->scale, table->y - ui->row + (ui->row - ui->line) / 2.0f,
                     table->w[column] - 4.0f * ui->scale, text, c);
}

float vw_table_end(const vw_ui *ui, vw_table *table)
{
    if (table->hidden > 0 || table->skipped > 0) {
        char note[96];
        (void)snprintf(note, sizeof(note), "%d above, %d below (scroll)", table->skipped, table->hidden);
        (void)vw_ui_text(ui, table->area.x + 4.0f * ui->scale, table->y + 2.0f, table->area.w, note, vw_pal.dim);
        table->y += ui->row;
    }
    return table->y;
}
