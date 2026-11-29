/* dense-dragonslayer - immediate-mode drawing helpers on top of view_gl, in
 * the dense plates style: ink field, cream paper
 * plates with double rules, Dense Plate Serif with letterspaced capitals,
 * italic chord-colored notes. All sizes derive from the UI scale, so the
 * large setting scales the whole interface. */
#ifndef VW_UI_H
#define VW_UI_H

#include "view_gl.h"
#include "view_platform.h"

#include <stdbool.h>

/* The dense plates palette, and the roles the views use. */
typedef struct vw_palette {
    vw_color ink;
    vw_color paper;
    vw_color faint;
    vw_color glow;
    vw_color chord;
    vw_color shade;
    vw_color sand;
    vw_color sage;
    vw_color moss;
    vw_color rust;
    vw_color umber; /* sand, darkened so it reads as type on paper */

    vw_color background; /* the ink field around the plates */
    vw_color panel;      /* paper */
    vw_color panel_alt;  /* glow: header bands, alternate rows */
    vw_color panel_hot;  /* shade: hover and the active row */
    vw_color border;     /* faint: interior rules */
    vw_color text;       /* ink */
    vw_color dim;        /* chord; drawn italic by vw_ui_text */
    vw_color accent;     /* moss: focus and selection */
    vw_color good;       /* moss */
    vw_color warn;       /* umber */
    vw_color bad;        /* rust */
    vw_color info;       /* sage */
    vw_color edge;       /* chord: graph edges */
} vw_palette;

extern const vw_palette vw_pal;

#define VW_UI_OPTIONS_MAX 48
#define VW_UI_OPTION_CHARS 72

typedef struct vw_ui {
    const vw_input *input;
    float scale;   /* 1 normal, 1.5 large */
    vw_font font;  /* body: serif */
    vw_font italic;
    vw_font bold;
    vw_font mono;  /* editors, records, code */
    vw_font title; /* headings: bold letterspaced capitals */
    vw_font label; /* field and column labels: small bold letterspaced capitals */
    vw_font button;
    vw_font small; /* italic notes */
    float line;    /* body line height */
    float ch;      /* body mean character width */
    float mono_line;
    float mono_ch;
    float pad;
    float row;     /* table row height */
    bool click_taken;
    bool wheel_taken;
    /* One open select popup, drawn last by vw_ui_end. */
    int popup_id;
    int popup_current;
    int popup_result; /* chosen option for popup_id, -1 none */
    int popup_count;
    vw_rect popup_anchor;
    vw_rect popup_box;
    int popup_scroll;
    bool popup_seen; /* its select was drawn this frame */
    char popup_options[VW_UI_OPTIONS_MAX][VW_UI_OPTION_CHARS];
} vw_ui;

vw_color vw_rgb(unsigned hex);
vw_color vw_alpha(vw_color c, float a);
bool vw_color_equal(vw_color a, vw_color b);

/* scale: 1 or 1.5. Keeps the popup state across frames. */
void vw_ui_begin(vw_ui *ui, const vw_input *input, float scale);
/* Re-derives the fonts and metrics for another scale (the HUD draws at the
 * HUD scale, plates at the UI scale); input and popup state are kept. */
void vw_ui_rescale(vw_ui *ui, float scale);
/* Draws the open popup over everything and takes its clicks. Call with
 * the identity transform after all other drawing. */
void vw_ui_end(vw_ui *ui);
bool vw_ui_hover(const vw_ui *ui, vw_rect r);
/* True once per click inside r; later calls in the same frame see none. */
bool vw_ui_click(vw_ui *ui, vw_rect r);

void vw_ui_panel(vw_rect r, vw_color fill, vw_color border);
/* A paper plate with the double rule (heavy outer, thin inner). inset is
 * the outer rule's distance from r, in layout units. */
void vw_ui_plate(vw_rect r, float inset, float heavy, float thin);
/* Draws text cut to max_w with "..." when it does not fit; returns the
 * width drawn. Text in the dim color is set in italic. */
float vw_ui_text(const vw_ui *ui, float x, float y, float max_w, const char *text, vw_color c);
float vw_ui_text_font(float x, float y, float max_w, const char *text, vw_font font, vw_color c);
void vw_ui_text_right(const vw_ui *ui, float right, float y, const char *text, vw_color c);
void vw_ui_text_center(float cx, float y, float max_w, const char *text, vw_font font, vw_color c);
/* Letterspaced capitals (the text is upper-cased); returns the width. */
float vw_ui_caps(float x, float y, float max_w, const char *text, vw_font font, vw_color c);
float vw_ui_caps_width(const char *text, vw_font font);
/* vw_advance_fn for vw_text_wrap_measured; ctx points at a vw_font. */
float vw_ui_advance(void *font, unsigned char c);
/* A horizontal bar: fraction of r filled (clamped to 0..1), framed. */
void vw_ui_bar(vw_rect r, double fraction, vw_color fill, vw_color back);
/* A small bordered tag in capitals: returns its width. */
float vw_ui_tag(const vw_ui *ui, float x, float y, const char *text, vw_color fill, vw_color c);
/* A heading in letterspaced capitals with a rule under it; returns the y
 * below it. */
float vw_ui_heading(const vw_ui *ui, float x, float y, float w, const char *text);

/* Widgets. Buttons draw their label in capitals. */
bool vw_ui_button(vw_ui *ui, vw_rect r, const char *label, bool active);
/* A drop-down select. id must be unique and stable per control; returns
 * the chosen index (current when nothing was chosen this frame). */
int vw_ui_select(vw_ui *ui, int id, vw_rect r, const char *const *options, int count, int current, bool enabled);
/* A checkbox with its label; returns true on the frame it is toggled. */
bool vw_ui_check(vw_ui *ui, vw_rect r, const char *label, bool checked, bool enabled);

/* Tables: columns are given as widths in characters (0 = rest). */
#define VW_TABLE_MAX_COLUMNS 16
typedef struct vw_table {
    vw_rect area;
    int columns;
    float x[VW_TABLE_MAX_COLUMNS];
    float w[VW_TABLE_MAX_COLUMNS];
    float y;      /* next row top */
    int rows;     /* rows drawn */
    int skipped;  /* rows above the scroll offset */
    int hidden;   /* rows below the area */
    int scroll;   /* rows to skip */
} vw_table;

void vw_table_begin(const vw_ui *ui, vw_table *table, vw_rect area, const int *chars, int columns, int scroll);
void vw_table_header(const vw_ui *ui, vw_table *table, const char *const *titles);
/* Starts a row; returns false (and counts it) when the row is scrolled
 * out or below the area, in which case the caller skips its cells. */
bool vw_table_row(const vw_ui *ui, vw_table *table, vw_rect *row_rect);
void vw_table_cell(const vw_ui *ui, const vw_table *table, int column, const char *text, vw_color c);
/* Ends the table; draws "N more" when rows were cut. Returns the y below. */
float vw_table_end(const vw_ui *ui, vw_table *table);

#endif
