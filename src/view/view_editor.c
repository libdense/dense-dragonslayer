/* dense-dragonslayer - a small text editor: one or many lines, undo, selection. */
#include "view_editor.h"
#include <stdlib.h>
#include <string.h>

void vw_editor_set(vw_editor *e, const char *text)
{
    size_t n = strlen(text);
    if (n > VW_EDIT_LIMIT) return;
    free(e->text); e->text = strdup(text);
    e->cursor = n; e->anchor = n; e->dirty = true; e->scroll = 0;
}
void vw_editor_free(vw_editor *e)
{
    int i;
    free(e->text);
    for (i = 0; i < e->undo_count; i++) free(e->undo[i]);
    vw_text_layout_free(&e->layout);
    memset(e, 0, sizeof(*e));
}
static void vw_edit_save(vw_editor *e)
{
    if (e->secret) return;
    if (e->undo_count == VW_UNDO_LIMIT) {
        free(e->undo[0]);
        memmove(e->undo, e->undo + 1, (VW_UNDO_LIMIT - 1) * sizeof(*e->undo));
        e->undo_count--;
    }
    e->undo[e->undo_count++] = strdup(e->text != NULL ? e->text : "");
}
static bool vw_edit_insert(vw_editor *e, const char *s)
{
    size_t a = e->anchor < e->cursor ? e->anchor : e->cursor;
    size_t b = e->anchor > e->cursor ? e->anchor : e->cursor;
    size_t n = strlen(e->text), add = strlen(s);
    char *next;
    if (n - (b - a) + add > VW_EDIT_LIMIT) return false;
    next = malloc(n - (b - a) + add + 1);
    if (next == NULL) return false;
    memcpy(next, e->text, a); memcpy(next + a, s, add);
    memcpy(next + a + add, e->text + b, n - b + 1);
    vw_edit_save(e); free(e->text); e->text = next;
    e->cursor = a + add; e->anchor = e->cursor; e->dirty = true;
    return true;
}
static size_t previous_char(const char *s, size_t p)
{
    if (p) p--;
    while (p && ((unsigned char)s[p] & 0xc0) == 0x80) p--;
    return p;
}
static size_t next_char(const char *s, size_t p)
{
    if (s[p]) p++;
    while (s[p] && ((unsigned char)s[p] & 0xc0) == 0x80) p++;
    return p;
}
bool vw_editor_input(vw_editor *e, const vw_input *in)
{
    bool changed = false; size_t n;
    if (e->text == NULL) vw_editor_set(e, "");
    n = strlen(e->text);
    if (in->ctrl && in->pressed[VW_KEY_A]) { e->anchor = 0; e->cursor = n; }
    if (in->ctrl && (in->pressed[VW_KEY_C] || in->pressed[VW_KEY_X]) && !e->secret) {
        size_t a = e->anchor < e->cursor ? e->anchor : e->cursor;
        size_t b = e->anchor > e->cursor ? e->anchor : e->cursor;
        char *s = malloc(b - a + 1);
        if (s != NULL) { memcpy(s, e->text + a, b - a); s[b - a] = '\0'; vw_platform_copy(s); free(s); }
        if (in->pressed[VW_KEY_X]) changed |= vw_edit_insert(e, "");
    }
    if (in->ctrl && in->pressed[VW_KEY_V]) {
        char *s = vw_platform_paste();
        if (s != NULL) {
            if (!e->multiline) { char *p; for (p = s; *p; p++) if (*p == '\n' || *p == '\r') *p = ' '; }
            changed |= vw_edit_insert(e, s); free(s);
        }
    }
    if (in->ctrl && in->pressed[VW_KEY_Z] && e->undo_count > 0) {
        char *s = e->undo[--e->undo_count];
        vw_editor_set(e, s); free(s); changed = true;
    }
    if (!in->ctrl && in->text[0]) changed |= vw_edit_insert(e, in->text);
    if (in->pressed[VW_KEY_RETURN] && e->multiline) changed |= vw_edit_insert(e, "\n");
    n = strlen(e->text);
    if (in->pressed[VW_KEY_BACKSPACE]) {
        if (e->cursor == e->anchor && e->cursor > 0) e->anchor = previous_char(e->text, e->anchor);
        changed |= vw_edit_insert(e, "");
    }
    if (in->pressed[VW_KEY_DELETE]) {
        if (e->cursor == e->anchor && e->cursor < n) e->anchor = next_char(e->text, e->anchor);
        changed |= vw_edit_insert(e, "");
    }
    if (in->pressed[VW_KEY_LEFT] && e->cursor > 0) e->cursor = previous_char(e->text, e->cursor);
    if (in->pressed[VW_KEY_RIGHT] && e->cursor < n) e->cursor = next_char(e->text, e->cursor);
    if (in->pressed[VW_KEY_HOME]) { while (e->cursor > 0 && e->text[e->cursor - 1] != '\n') e->cursor--; }
    if (in->pressed[VW_KEY_END]) { while (e->cursor < n && e->text[e->cursor] != '\n') e->cursor++; }
    if (in->pressed[VW_KEY_UP] || in->pressed[VW_KEY_DOWN]) {
        int i;
        for (i = 0; i < e->layout.count; i++) {
            vw_text_line line = e->layout.lines[i];
            if (e->cursor >= line.start && e->cursor <= line.start + line.length) {
                int j = i + (in->pressed[VW_KEY_UP] ? -1 : 1);
                size_t offset = e->cursor - line.start;
                if (j >= 0 && j < e->layout.count) {
                    vw_text_line next = e->layout.lines[j];
                    e->cursor = next.start + (offset < next.length ? offset : next.length);
                }
                break;
            }
        }
    }
    if (!in->shift && (in->pressed[VW_KEY_LEFT] || in->pressed[VW_KEY_RIGHT] ||
        in->pressed[VW_KEY_HOME] || in->pressed[VW_KEY_END] || in->pressed[VW_KEY_UP] || in->pressed[VW_KEY_DOWN]))
        e->anchor = e->cursor;
    return changed;
}
void vw_editor_draw(vw_editor *e, vw_ui *ui, vw_rect area, bool focused)
{
    int cols = (int)((area.w - ui->pad * 2) / ui->mono_ch), i;
    int visible = (int)((area.h - 6) / ui->mono_line);
    /* a one-line box can be lower than a line plus the inset: it still
     * shows its line, centred (before, it drew no text at all) */
    float top = visible >= 1 ? 3.0f : (area.h - ui->mono_line) / 2.0f;
    size_t a = e->anchor < e->cursor ? e->anchor : e->cursor;
    size_t b = e->anchor > e->cursor ? e->anchor : e->cursor;
    if (e->text == NULL) vw_editor_set(e, "");
    if (cols < 1) cols = 1;
    if (visible < 1) visible = 1;
    if (e->dirty || e->layout.columns != cols) {
        vw_text_wrap(e->text, cols, &e->layout); e->dirty = false;
    }
    if (focused && (ui->input->text[0] || ui->input->pressed[VW_KEY_RETURN] ||
        ui->input->pressed[VW_KEY_UP] || ui->input->pressed[VW_KEY_DOWN] ||
        ui->input->pressed[VW_KEY_LEFT] || ui->input->pressed[VW_KEY_RIGHT] || ui->input->ctrl)) {
        for (i = 0; i < e->layout.count; i++) if (e->cursor >= e->layout.lines[i].start &&
            e->cursor <= e->layout.lines[i].start + e->layout.lines[i].length) {
            if (i < e->scroll) e->scroll = i;
            if (i >= e->scroll + visible) e->scroll = i - visible + 1;
            break;
        }
    }
    if (vw_ui_hover(ui, area) && ui->input->wheel) e->scroll += ui->input->wheel > 0 ? -3 : 3;
    if (e->scroll > e->layout.count - visible) e->scroll = e->layout.count - visible;
    if (e->scroll < 0) e->scroll = 0;
    vw_gl_rect(area, focused ? vw_pal.paper : vw_pal.glow);
    vw_gl_frame(area, focused ? 1.6f * ui->scale : 1.0f, focused ? vw_pal.accent : vw_pal.ink);
    vw_gl_clip(area);
    for (i = e->scroll; i < e->layout.count && i < e->scroll + visible; i++) {
        vw_text_line line = e->layout.lines[i];
        float x = area.x + ui->pad, y = area.y + top + (i - e->scroll) * ui->mono_line;
        char *s = malloc(line.length + 1); size_t j;
        if (s == NULL) break;
        memcpy(s, e->text + line.start, line.length); s[line.length] = '\0';
        for (j = 0; j < line.length; j++) if (e->secret) s[j] = '*'; else if (s[j] == '\t') s[j] = ' ';
        if (a < line.start + line.length && b > line.start) {
            size_t left = a > line.start ? a - line.start : 0;
            size_t right = b < line.start + line.length ? b - line.start : line.length;
            vw_gl_rect((vw_rect){x + left * ui->mono_ch, y, (right - left) * ui->mono_ch, ui->mono_line}, vw_pal.panel_hot);
        }
        vw_gl_text(x, y, s, ui->mono, vw_pal.text); free(s);
        if (focused && e->cursor >= line.start && e->cursor <= line.start + line.length)
            vw_gl_rect((vw_rect){x + (e->cursor - line.start) * ui->mono_ch, y, 1.5f * ui->scale, ui->mono_line}, vw_pal.ink);
        if (focused && (ui->input->clicked || (e->dragging && ui->input->mouse_down)) && vw_ui_hover(ui, (vw_rect){area.x, y, area.w, ui->mono_line})) {
            int col = (int)((ui->input->mouse_x - x) / ui->mono_ch);
            if (col < 0) col = 0;
            if ((size_t)col > line.length) col = (int)line.length;
            e->cursor = line.start + (size_t)col;
            while (e->cursor > line.start && ((unsigned char)e->text[e->cursor] & 0xc0) == 0x80) e->cursor--;
            if (ui->input->clicked) {if (!ui->input->shift) e->anchor = e->cursor; e->dragging = true;}
        }
    }
    if (!ui->input->mouse_down) e->dragging = false;
    vw_gl_unclip();
}
