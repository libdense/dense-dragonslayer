/* dense-dragonslayer - plate widgets in the dense plates style: dotted group headings, ON/OFF boxes, steppers,
 * sliders, improvement bars with confidence whiskers, and a scrollable
 * monospaced text view that can show a line diff. */
#ifndef DS_WIDGETS_H
#define DS_WIDGETS_H

#include "../view/view_ui.h"

#include <stdbool.h>

typedef struct dw_widgets {
    int drag_id;  /* the slider the left button holds, 0 none */
    int hover_id; /* the row under the mouse this frame, 0 none */
} dw_widgets;

/* A dotted group heading like the setup screens; returns the y below. */
float dw_group_heading(vw_ui *ui, float x, float y, float w, const char *text);
float dw_group_heading_font(float x, float y, float w, const char *text, vw_font font);
/* ON / OFF box; true when clicked. */
bool dw_toggle_box(vw_ui *ui, vw_rect r, bool on, bool enabled);
/* < text >; returns -1, +1 or 0. */
int dw_stepper(vw_ui *ui, vw_rect r, const char *text, bool enabled);
/* A slider over t in 0..1; returns true while it changes t. */
bool dw_slider(vw_ui *ui, dw_widgets *w, int id, vw_rect r, double *t);

/* An improvement bar on a symmetric percent axis [-range, +range] around a
 * center line: the point estimate as a filled bar, the confidence interval
 * as a whisker, the threshold as dashed ticks either side. */
void dw_ci_bar(vw_rect r, double pct, double lo, double hi, double range, double threshold, vw_color fill);

/* Text kinds for the scrollable view. */
typedef enum dw_text_mode {
    DW_TEXT_PLAIN = 0,
    DW_TEXT_DIFF   /* lines starting with '+' are additions, '-' removals */
} dw_text_mode;

/* Draws text (newline separated) in a framed area with line numbers, from
 * line *scroll; the wheel over the area scrolls it. Returns the line count. */
int dw_text_view(vw_ui *ui, vw_rect area, const char *text, int *scroll, dw_text_mode mode, vw_font font);

/* Builds a line diff of a (old) and b (new) into out (lines prefixed
 * "  ", "- " or "+ "), at most cap bytes; returns the changed line count. */
int dw_line_diff(const char *a, const char *b, char *out, size_t cap);

/* Word-wrapped text in a font; returns the y below it. */
float dw_wrap(float x, float y, float w, const char *text, vw_font font, vw_color c, float line_gap);

#endif
