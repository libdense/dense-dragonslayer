/* dense-dragonslayer - a small text editor: one or many lines, undo, selection. */
#ifndef VW_EDITOR_H
#define VW_EDITOR_H
#include "view_ui.h"
#include "view_text.h"
#define VW_EDIT_LIMIT (1024u * 1024u)
#define VW_UNDO_LIMIT 16
typedef struct vw_editor {
    char *text;
    size_t cursor, anchor;
    char *undo[VW_UNDO_LIMIT];
    int undo_count;
    int scroll;
    bool multiline, secret, dragging;
    vw_text_layout layout;
    bool dirty;
} vw_editor;
void vw_editor_set(vw_editor *e, const char *text);
void vw_editor_free(vw_editor *e);
bool vw_editor_input(vw_editor *e, const vw_input *in);
void vw_editor_draw(vw_editor *e, vw_ui *ui, vw_rect area, bool focused);
#endif
