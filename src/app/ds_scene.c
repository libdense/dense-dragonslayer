/* dense-dragonslayer - the frame: the canvas and its plates, input routing,
 * and the HUD (top bar, bottom bar, the activity strip, the alert band).
 * The HUD rectangles of the last frame block the canvas; a left press on a live application plate goes to its controls;
 * any other press belongs to the canvas (drag pans; a press released in
 * place is a click). */
#include "ds_app.h"

#include "../view/view_gl.h"
#include "../view/view_platform.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define DS_HUD_GAP 2.0f
#define DS_HUD_RIM 4.0f
#define DS_HUD_TOP_H 34.0f
#define DS_HUD_BOTTOM_H 30.0f
#define DS_HUD_CONTROL_H 22.0f
#define DS_DRAG_PX 4.0f
#define DS_WHEEL_ZOOM 0.18
#define DS_WHEEL_PAN_PX 40.0
#define DS_KEY_PAN_PX 80.0
#define DS_KEY_ZOOM 1.25
#define DS_DOUBLE_ZOOM 1.6
#define DS_COVER_ZOOM 0.30
#define DS_FAR_AWAY (-1.0e9f)
#define DS_MARKS_MAX 20000.0
#define DS_MARK_MIN_PX 70.0
#define DS_PLATE_INSET 8.0f
#define DS_PLATE_HEAVY 2.6f
#define DS_PLATE_THIN 1.0f

static vw_input ds_hover_input;

static bool ds_in(vw_rect r, float x, float y)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static float ds_plate_scale(const ds_app *app, int plate)
{
    return vw_plates[plate].kind == VW_PLATE_APP ? app->hud_scale / app->ui_scale : 1.0f;
}

void ds_notice(ds_app *app, const char *text)
{
    (void)snprintf(app->notice, sizeof(app->notice), "%.199s", text);
    app->notice_until_ms = app->frame_ms + 3500u;
}

static void ds_overview(ds_app *app, bool animate)
{
    vw_canvas *c = &app->canvas;
    vw_canvas_overview(c, animate, app->frame_ms);
    c->entered = false;
    app->overview_fit = true;
    app->overview_top = c->top;
    app->overview_bottom = c->bottom;
}

void ds_scene_go(ds_app *app, vw_view view, bool animate)
{
    vw_canvas *c = &app->canvas;
    int plate = vw_canvas_plate_for_view(view);
    app->overview_fit = false;
    app->view = view;
    c->last_view = (int)view;
    if (plate < 0) return;
    vw_canvas_focus(c, plate, animate, app->frame_ms, ds_plate_scale(app, plate));
    c->entered = vw_plates[plate].kind == VW_PLATE_APP;
}

void ds_scene_init(ds_app *app, vw_view view, bool focus)
{
    vw_canvas *c = &app->canvas;
    memset(&ds_hover_input, 0, sizeof(ds_hover_input));
    c->hover = -1;
    c->press_plate = -1;
    c->fit_plate = -1;
    c->press_owner = -1;
    app->view = view;
    c->last_view = (int)view;
    c->pending_focus = focus ? 1 : (c->restored ? 0 : 2);
}

static void ds_scene_insets(ds_app *app)
{
    float s = app->hud_scale;
    vw_canvas *c = &app->canvas;
    if (c->top <= 0.0f) c->top = (DS_HUD_GAP + DS_HUD_RIM + DS_HUD_TOP_H + DS_HUD_RIM) * s;
    if (c->bottom <= 0.0f) c->bottom = (DS_HUD_GAP + DS_HUD_RIM + DS_HUD_BOTTOM_H + DS_HUD_RIM) * s;
}

/* ---------------------------------------------------------------------- */
/* Keys                                                                    */
/* ---------------------------------------------------------------------- */

bool ds_scene_keys(ds_app *app, const vw_input *in)
{
    static const vw_view numbered[9] = {VW_VIEW_STEP,     VW_VIEW_PIPELINE, VW_VIEW_ROUNDS,  VW_VIEW_ARTIFACT, VW_VIEW_AGENTS,
                                        VW_VIEW_CONTROLS, VW_VIEW_RELAY,    VW_VIEW_METRICS, VW_VIEW_EVENTS};
    vw_canvas *c = &app->canvas;
    int i;
    float cx = (float)c->width / 2.0f;
    float cy = c->top + ((float)c->height - c->top - c->bottom) / 2.0f;
    if (app->focus_editor != 0) return false; /* an editor has the keyboard */
    if (in->pressed[VW_KEY_F11]) {
        vw_platform_set_fullscreen(!vw_platform_fullscreen());
        return true;
    }
    if (in->pressed[VW_KEY_PLUS]) {
        vw_canvas_zoom_at(c, cx, cy, DS_KEY_ZOOM, true);
        return true;
    }
    if (in->pressed[VW_KEY_MINUS]) {
        vw_canvas_zoom_at(c, cx, cy, 1.0 / DS_KEY_ZOOM, true);
        return true;
    }
    for (i = 0; i < 8; ++i) {
        if (in->pressed[VW_KEY_1 + i]) {
            ds_scene_go(app, numbered[i], true);
            return true;
        }
    }
    if (in->pressed[VW_KEY_9]) {
        ds_scene_go(app, numbered[8], true);
        return true;
    }
    if (in->pressed[VW_KEY_0]) {
        ds_overview(app, true);
        return true;
    }
    if (in->pressed[VW_KEY_S]) {
        ds_scene_go(app, VW_VIEW_SETUP, true);
        return true;
    }
    if (in->pressed[VW_KEY_TAB]) {
        ds_scene_go(app, (vw_view)((app->view + 1) % VW_VIEW_COUNT), true);
        return true;
    }
    if (in->pressed[VW_KEY_SPACE]) {
        bool running = ds_effective_running(app);
        ds_send_keyed(app, running ? "pause" : "run", NULL,
                      running ? "pausing: the running action ends first (Stop ends it now)" : "running", "running", running ? 0 : 1);
        return true;
    }
    if (c->entered && app->view == VW_VIEW_ROUNDS && (in->pressed[VW_KEY_UP] || in->pressed[VW_KEY_DOWN])) {
        const ds_snapshot *s = app->snap;
        int step = in->pressed[VW_KEY_DOWN] ? -1 : 1; /* the newest round is at the top */
        int k;
        int at = -1;
        char fields[64];
        for (k = 0; k < s->round_count; ++k) {
            if (s->rounds[k].number == app->selected_round) at = k;
        }
        k = at < 0 ? (s->round_count > 0 ? s->round_count - 1 : -1) : at + step;
        if (k >= 0 && k < s->round_count) {
            app->selected_round = s->rounds[k].number;
            (void)snprintf(fields, sizeof(fields), "\"number\": %d", app->selected_round);
            ds_send(app, "select_round", fields, NULL);
        }
        return true;
    }
    if (c->entered) return false;
    if (in->pressed[VW_KEY_LEFT] || in->pressed[VW_KEY_RIGHT] || in->pressed[VW_KEY_UP] || in->pressed[VW_KEY_DOWN]) {
        double step = DS_KEY_PAN_PX / c->cam.zoom;
        if (in->pressed[VW_KEY_LEFT]) c->cam.x -= step;
        if (in->pressed[VW_KEY_RIGHT]) c->cam.x += step;
        if (in->pressed[VW_KEY_UP]) c->cam.y -= step;
        if (in->pressed[VW_KEY_DOWN]) c->cam.y += step;
        c->flying = false;
        c->zooming = false;
        c->moving = true;
        return true;
    }
    return false;
}

/* ---------------------------------------------------------------------- */
/* Input routing                                                           */
/* ---------------------------------------------------------------------- */

static bool ds_over_hud(const ds_app *app, float x, float y)
{
    const vw_canvas *c = &app->canvas;
    int i;
    for (i = 0; i < c->hud_count; ++i) {
        if (ds_in(c->hud[i], x, y)) return true;
    }
    if (app->ui.popup_id != 0 && (ds_in(app->ui.popup_box, x, y) || ds_in(app->ui.popup_anchor, x, y))) return true;
    return false;
}

static void ds_local_mouse(const vw_canvas *c, int plate, float sx, float sy, float *lx, float *ly)
{
    vw_xform x = vw_canvas_plate_xform(c, plate, !c->moving);
    *lx = (float)((sx - x.ox) / x.scale);
    *ly = (float)((sy - x.oy) / x.scale);
}

void ds_scene_input(ds_app *app, const vw_input *in)
{
    vw_canvas *c = &app->canvas;
    int under;
    int fp;
    bool routed_wheel = false;
    bool deliver = false;
    float mx = in->mouse_x;
    float my = in->mouse_y;
    c->width = in->width;
    c->height = in->height;
    ds_scene_insets(app);
    if (c->fit_plate >= 0 && !c->flying && !c->zooming &&
        (fabsf(c->top - c->fit_top) > 0.5f || fabsf(c->bottom - c->fit_bottom) > 0.5f)) {
        if (fabs(c->cam.x - c->fit_cam.x) < 1e-6 && fabs(c->cam.y - c->fit_cam.y) < 1e-6 && fabs(c->cam.zoom - c->fit_cam.zoom) < 1e-9) {
            vw_canvas_focus(c, c->fit_plate, false, app->frame_ms, ds_plate_scale(app, c->fit_plate));
        } else {
            c->fit_plate = -1;
        }
    }
    if (c->pending_focus != 0 && c->width > 0) {
        int plate = vw_canvas_plate_for_view(app->view);
        if (c->pending_focus == 1 && plate >= 0) {
            vw_canvas_focus(c, plate, false, app->frame_ms, ds_plate_scale(app, plate));
            c->entered = vw_plates[plate].kind == VW_PLATE_APP;
        } else if (c->pending_focus == 2) {
            ds_overview(app, false);
        }
        c->pending_focus = 0;
    }
    if (app->overview_fit && !c->flying && !c->zooming &&
        (fabsf(c->top - app->overview_top) > 0.5f || fabsf(c->bottom - app->overview_bottom) > 0.5f)) {
        ds_overview(app, false);
    }
    c->initialized = true;
    c->moving = vw_canvas_step(c, app->frame_ms);
    if ((int)app->view != c->last_view) {
        int plate = vw_canvas_plate_for_view(app->view);
        c->last_view = (int)app->view;
        if (plate >= 0) {
            vw_canvas_focus(c, plate, true, app->frame_ms, ds_plate_scale(app, plate));
            c->entered = vw_plates[plate].kind == VW_PLATE_APP;
        }
    }
    c->over_hud = ds_over_hud(app, mx, my);
    under = c->over_hud ? -1 : vw_canvas_plate_at(c, mx, my);
    c->hover = under;
    c->click_release = false;
    if (in->clicked && !c->over_hud && !app->ui.click_taken) {
        c->flying = false;
        c->zooming = false;
        if (under >= 0 && vw_plates[under].kind == VW_PLATE_APP && vw_canvas_live(c, under, app->ui_scale)) {
            app->view = vw_plates[under].view;
            c->last_view = (int)app->view;
            c->entered = true;
            c->press_owner = under;
            deliver = true;
        } else {
            c->pressed = true;
            c->drag_button = 0;
            c->dragging = false;
            c->press_x = mx;
            c->press_y = my;
            c->press_cam_x = c->cam.x;
            c->press_cam_y = c->cam.y;
            c->press_plate = under;
        }
    }
    if ((in->middle_clicked || in->right_clicked) && !c->over_hud && !c->pressed) {
        c->pressed = true;
        c->drag_button = in->middle_clicked ? 1 : 2;
        c->dragging = false;
        c->press_x = mx;
        c->press_y = my;
        c->press_cam_x = c->cam.x;
        c->press_cam_y = c->cam.y;
        c->press_plate = under;
        c->flying = false;
    }
    if (c->pressed || in->wheel != 0.0f) app->overview_fit = false;
    if (c->pressed) {
        bool held = c->drag_button == 0 ? in->mouse_down : (c->drag_button == 1 ? in->middle_down : in->right_down);
        float dx = mx - c->press_x;
        float dy = my - c->press_y;
        if (held || in->clicked) {
            if (!c->dragging && sqrtf(dx * dx + dy * dy) > DS_DRAG_PX * app->hud_scale) c->dragging = true;
            if (c->dragging) {
                c->cam.x = c->press_cam_x - dx / c->cam.zoom;
                c->cam.y = c->press_cam_y - dy / c->cam.zoom;
                c->flying = false;
                c->zooming = false;
                c->moving = true;
            }
        } else {
            if (!c->dragging && c->drag_button == 0) {
                int p = c->press_plate;
                if (p < 0) {
                    c->entered = false;
                } else if (vw_plates[p].kind == VW_PLATE_APP) {
                    ds_scene_go(app, vw_plates[p].view, true);
                } else {
                    c->click_release = true;
                    c->release_x = c->press_x;
                    c->release_y = c->press_y;
                    app->view = vw_plates[p].view;
                    c->last_view = (int)app->view;
                    c->entered = false;
                }
            }
            c->pressed = false;
            c->dragging = false;
        }
    }
    if (!in->mouse_down && !in->clicked) c->press_owner = -1;
    if (in->double_clicked && !c->over_hud && !deliver && !app->ui.click_taken) {
        if (under >= 0 && vw_plates[under].kind == VW_PLATE_DIAGRAM) {
            vw_canvas_focus(c, under, true, app->frame_ms, 1.0f);
        } else {
            vw_canvas_zoom_at(c, mx, my, DS_DOUBLE_ZOOM, true);
        }
        c->pressed = false;
        c->dragging = false;
    }
    fp = vw_canvas_plate_for_view(app->view);
    if (in->wheel != 0.0f && !c->over_hud && !app->ui.wheel_taken) {
        if (!in->ctrl && c->entered && fp >= 0 && under == fp && vw_plates[fp].kind == VW_PLATE_APP && vw_canvas_live(c, fp, app->ui_scale)) {
            routed_wheel = true;
        } else if (!in->ctrl && fp >= 0 && under == fp && (fp == VW_PLATE_EVENTS || fp == VW_PLATE_ALERTS)) {
            routed_wheel = true; /* the log scrolls under the wheel */
        } else {
            vw_canvas_zoom_at(c, mx, my, exp((double)in->wheel * DS_WHEEL_ZOOM), true);
        }
    }
    if (in->wheel_x != 0.0f && !c->over_hud && !(c->entered && fp >= 0 && under == fp && vw_plates[fp].kind == VW_PLATE_APP)) {
        c->cam.x += in->wheel_x * DS_WHEEL_PAN_PX / c->cam.zoom;
        c->moving = true;
    }
    memcpy(&app->focus_input, in, sizeof(*in));
    app->focus_input.clicked = false;
    app->focus_input.double_clicked = false;
    app->focus_input.released = false;
    app->focus_input.mouse_down = false;
    app->focus_input.middle_clicked = false;
    app->focus_input.right_clicked = false;
    app->focus_input.wheel = routed_wheel ? in->wheel : 0.0f;
    app->focus_input.wheel_x = 0.0f;
    app->focus_input.mouse_x = DS_FAR_AWAY;
    app->focus_input.mouse_y = DS_FAR_AWAY;
    if (fp >= 0) {
        bool owner = c->press_owner == fp;
        if (owner || (!c->over_hud && under == fp)) {
            ds_local_mouse(c, fp, mx, my, &app->focus_input.mouse_x, &app->focus_input.mouse_y);
        }
        if (vw_plates[fp].kind == VW_PLATE_APP) {
            app->focus_input.clicked = deliver;
            app->focus_input.double_clicked = deliver && in->double_clicked;
            app->focus_input.mouse_down = in->mouse_down && owner;
            app->focus_input.released = in->released && owner;
        } else if (c->click_release && c->press_plate == fp) {
            ds_local_mouse(c, fp, c->release_x, c->release_y, &app->focus_input.mouse_x, &app->focus_input.mouse_y);
            app->focus_input.clicked = true;
        }
    }
}

static const vw_input *ds_plate_hover(ds_app *app, int plate, const vw_input *in)
{
    vw_canvas *c = &app->canvas;
    ds_hover_input.width = in->width;
    ds_hover_input.height = in->height;
    ds_hover_input.pixel_ratio = in->pixel_ratio;
    ds_hover_input.ctrl = in->ctrl;
    ds_hover_input.shift = in->shift;
    ds_hover_input.mouse_x = DS_FAR_AWAY;
    ds_hover_input.mouse_y = DS_FAR_AWAY;
    if (c->hover == plate && !c->over_hud) ds_local_mouse(c, plate, in->mouse_x, in->mouse_y, &ds_hover_input.mouse_x, &ds_hover_input.mouse_y);
    return &ds_hover_input;
}

/* ---------------------------------------------------------------------- */
/* Canvas drawing                                                          */
/* ---------------------------------------------------------------------- */

static void ds_draw_marks(ds_app *app)
{
    vw_canvas *c = &app->canvas;
    double z = c->cam.zoom;
    double step = 1.0;
    double x0, y0, x1, y1;
    double fx, fy, nx, ny;
    long ix, iy;
    float arm;
    vw_color mark = vw_alpha(vw_pal.chord, 0.38f);
    if (!(z > 0.0) || !isfinite(c->cam.x) || !isfinite(c->cam.y)) return;
    while (step * z < DS_MARK_MIN_PX) step *= (fmod(log10(step), 1.0) < 0.15) ? 2.0 : 2.5;
    vw_canvas_world(c, 0.0f, 0.0f, &x0, &y0);
    vw_canvas_world(c, (float)c->width, (float)c->height, &x1, &y1);
    fx = floor(x0 / step);
    fy = floor(y0 / step);
    nx = floor(x1 / step) - fx + 1.0;
    ny = floor(y1 / step) - fy + 1.0;
    if (!(nx > 0.0 && ny > 0.0 && nx * ny <= DS_MARKS_MAX)) return;
    arm = (float)(3.5 * app->hud_scale / z);
    vw_gl_set_xform(vw_canvas_world_xform(c, !c->moving));
    for (ix = 0; ix < (long)nx; ++ix) {
        float gx = (float)((fx + (double)ix) * step);
        for (iy = 0; iy < (long)ny; ++iy) {
            float gy = (float)((fy + (double)iy) * step);
            vw_gl_line(gx - arm, gy, gx + arm, gy, 1.0f / (float)z, mark);
            vw_gl_line(gx, gy - arm, gx, gy + arm, 1.0f / (float)z, mark);
        }
    }
}

static void ds_draw_region_labels(ds_app *app)
{
    static const struct {
        float x, y;
        const char *text;
    } labels[] = {
        {-1676.0f, -960.0f, "0  /  SETUP"},
        {-1676.0f, -60.0f, "I  /  CONTROLS, AGENTS AND THE RELAY"},
        {0.0f, -60.0f, "II  /  THE STEP"},
        {0.0f, 1140.0f, "III  /  THE PIPELINE"},
        {2500.0f, -60.0f, "IV  /  THE RECORD"},
        {0.0f, 2040.0f, "V  /  THE METRICS"},
    };
    vw_font f = vw_font_make(VW_FACE_SERIF_BOLD, 40.0f, 6.0f);
    double z = app->canvas.cam.zoom;
    float alpha = z <= 0.25 ? 0.85f : (z >= 0.6 ? 0.0f : (float)(0.85 * (0.6 - z) / 0.35));
    size_t i;
    if (alpha <= 0.0f) return;
    vw_gl_set_xform(vw_canvas_world_xform(&app->canvas, !app->canvas.moving));
    for (i = 0; i < sizeof(labels) / sizeof(labels[0]); ++i) {
        (void)vw_gl_text_base(labels[i].x, labels[i].y, labels[i].text, f, vw_alpha(vw_pal.faint, alpha));
    }
}

static void ds_plate_frame(ds_app *app, int plate)
{
    const vw_plate_def *p = &vw_plates[plate];
    vw_rect r = p->rect;
    vw_font tag = vw_font_make(VW_FACE_SERIF_BOLD, 12.5f, 1.1f);
    vw_font note = vw_font_make(VW_FACE_SERIF_ITALIC, 14.0f, 0.0f);
    vw_font title = vw_font_make(VW_FACE_SERIF, 26.0f, 26.0f * 0.16f);
    bool focused = (int)app->view == (int)p->view;
    char ver[64];
    vw_gl_set_xform(vw_canvas_world_xform(&app->canvas, !app->canvas.moving));
    vw_ui_plate(r, DS_PLATE_INSET, DS_PLATE_HEAVY, DS_PLATE_THIN);
    if (focused) {
        vw_gl_frame((vw_rect){r.x - 6.0f, r.y - 6.0f, r.w + 12.0f, r.h + 12.0f}, 2.0f,
                    app->canvas.entered ? vw_pal.sage : vw_alpha(vw_pal.sage, 0.55f));
    }
    (void)vw_gl_text_base(r.x + 30.0f, r.y + 40.0f, p->tag, tag, vw_pal.ink);
    (void)vw_gl_text_base(r.x + r.w - 30.0f - vw_gl_text_width(p->note, note), r.y + 40.0f, p->note, note, vw_pal.chord);
    (void)vw_gl_text_base(r.x + r.w / 2.0f - vw_gl_text_width(p->title, title) / 2.0f, r.y + 44.0f, p->title, title, vw_pal.ink);
    vw_gl_rect((vw_rect){r.x + 28.0f, r.y + 56.0f, r.w - 56.0f, 1.0f}, vw_pal.ink);
    (void)snprintf(ver, sizeof(ver), "DENSE DRAGONSLAYER / v%s", DS_VERSION_STRING);
    (void)vw_gl_text_base(r.x + 30.0f, r.y + r.h - 18.0f, ver, tag, vw_pal.chord);
}

static void ds_plate_cover(ds_app *app, int plate)
{
    const vw_plate_def *p = &vw_plates[plate];
    vw_rect r = p->rect;
    vw_font big = vw_font_make(VW_FACE_SERIF, 60.0f, 9.0f);
    vw_font sub = vw_font_make(VW_FACE_SERIF_ITALIC, 30.0f, 0.0f);
    char line[200];
    float tw = vw_gl_text_width(p->title, big);
    ds_plate_cover_line(app, plate, line, sizeof(line));
    vw_gl_set_xform(vw_canvas_world_xform(&app->canvas, !app->canvas.moving));
    (void)vw_gl_text(r.x + r.w / 2.0f - tw / 2.0f, r.y + r.h / 2.0f - 70.0f, p->title, big, vw_pal.ink);
    vw_gl_rect((vw_rect){r.x + r.w / 2.0f - tw / 2.0f, r.y + r.h / 2.0f + 4.0f, tw, 2.0f}, vw_pal.ink);
    (void)vw_gl_text(r.x + r.w / 2.0f - vw_gl_text_width(line, sub) / 2.0f, r.y + r.h / 2.0f + 24.0f, line, sub, vw_pal.chord);
}

static void ds_draw_plate(ds_app *app, int plate, const vw_input *in)
{
    vw_canvas *c = &app->canvas;
    const vw_plate_def *p = &vw_plates[plate];
    bool focused = (int)app->view == (int)p->view;
    const vw_input *input = focused ? &app->focus_input : ds_plate_hover(app, plate, in);
    const vw_input *saved = app->ui.input;
    vw_rect screen = vw_canvas_plate_screen(c, plate);
    if (screen.x > (float)c->width || screen.y > (float)c->height || screen.x + screen.w < 0.0f || screen.y + screen.h < 0.0f) return;
    ds_plate_frame(app, plate);
    if (p->kind == VW_PLATE_APP && c->cam.zoom < DS_COVER_ZOOM) {
        ds_plate_cover(app, plate);
        return;
    }
    vw_gl_set_xform(vw_canvas_plate_xform(c, plate, !c->moving));
    app->ui.input = input;
    if (p->kind == VW_PLATE_APP) {
        vw_rect area = {0.0f, 0.0f, VW_APP_CONTENT_W, VW_APP_CONTENT_H};
        vw_gl_clip(area);
        switch (p->view) {
        case VW_VIEW_ROUNDS: ds_plate_rounds(app, area); break;
        case VW_VIEW_ARTIFACT: ds_plate_artifact(app, area); break;
        case VW_VIEW_AGENTS: ds_plate_agents(app, area); break;
        case VW_VIEW_CONTROLS: ds_plate_controls(app, area); break;
        case VW_VIEW_RELAY: ds_plate_relay(app, area); break;
        case VW_VIEW_SETUP: ds_plate_setup(app, area); break;
        default: break;
        }
        vw_gl_unclip();
    } else {
        switch (p->view) {
        case VW_VIEW_STEP: ds_plate_step(app, input); break;
        case VW_VIEW_PIPELINE: ds_plate_pipeline(app, input); break;
        case VW_VIEW_METRICS: ds_plate_metrics(app, input); break;
        case VW_VIEW_EVENTS: ds_plate_events(app, input); break;
        case VW_VIEW_ALERTS: ds_plate_alerts(app, input); break;
        case VW_VIEW_KEY: ds_plate_key(app, input); break;
        default: break;
        }
    }
    app->ui.input = saved;
}

/* ---------------------------------------------------------------------- */
/* HUD                                                                     */
/* ---------------------------------------------------------------------- */

static void ds_hud_plate(vw_rect r, float s)
{
    vw_rect rim = {r.x - DS_HUD_RIM * s, r.y - DS_HUD_RIM * s, r.w + 2.0f * DS_HUD_RIM * s, r.h + 2.0f * DS_HUD_RIM * s};
    vw_rect inner = {r.x + 2.7f * s, r.y + 2.7f * s, r.w - 5.4f * s, r.h - 5.4f * s};
    vw_gl_rect(rim, vw_pal.paper);
    vw_gl_frame(rim, 1.0f, vw_pal.ink);
    vw_gl_frame(r, 1.3f * s, vw_pal.ink);
    vw_gl_frame(inner, 1.3f * s, vw_pal.ink);
}

static void ds_hud_block(ds_app *app, vw_rect r)
{
    vw_canvas *c = &app->canvas;
    float s = app->hud_scale;
    if (c->hud_count < (int)(sizeof(c->hud) / sizeof(c->hud[0]))) {
        c->hud[c->hud_count++] = (vw_rect){r.x - DS_HUD_RIM * s, r.y - DS_HUD_RIM * s, r.w + 2.0f * DS_HUD_RIM * s, r.h + 2.0f * DS_HUD_RIM * s};
    }
}

static float ds_hud_button(vw_ui *ui, float x, float y, float h, const char *label, bool active, bool *clicked)
{
    float w = vw_ui_caps_width(label, ui->button) + 1.6f * ui->pad;
    bool hit = vw_ui_button(ui, (vw_rect){x, y, w, h}, label, active);
    if (clicked != NULL) *clicked = hit;
    return w;
}

static void ds_clock(char *out, size_t cap, int seconds)
{
    if (seconds < 0) seconds = 0;
    if (seconds >= 3600) (void)snprintf(out, cap, "%dh%02dm", seconds / 3600, (seconds % 3600) / 60);
    else (void)snprintf(out, cap, "%02d:%02d", seconds / 60, seconds % 60);
}

static float ds_hud_top(ds_app *app, const vw_input *in)
{
    vw_ui *ui = &app->ui;
    const ds_snapshot *s = app->snap;
    float sc = app->hud_scale;
    float W = (float)in->width;
    vw_rect bar = {(DS_HUD_GAP + DS_HUD_RIM) * sc, (DS_HUD_GAP + DS_HUD_RIM) * sc, 0.0f, DS_HUD_TOP_H * sc};
    float ch = DS_HUD_CONTROL_H * sc;
    float cy;
    float x;
    float right;
    float lh;
    bool hit = false;
    char text[400];
    vw_font brand = vw_font_make(VW_FACE_SERIF_BOLD, 13.0f * sc, 1.5f * sc);
    vw_font brand_i = vw_font_make(VW_FACE_SERIF_ITALIC, 13.0f * sc, 0.0f);
    bar.w = W - 2.0f * bar.x;
    ds_hud_plate(bar, sc);
    ds_hud_block(app, bar);
    cy = bar.y + (bar.h - ch) / 2.0f;
    lh = vw_gl_line_height(brand);
    x = bar.x + 12.0f * sc;
    x += vw_gl_text(x, bar.y + (bar.h - lh) / 2.0f, "DENSE DRAGONSLAYER", brand, vw_pal.ink);
    x += vw_gl_text(x, bar.y + (bar.h - lh) / 2.0f, " / v" DS_VERSION_STRING, brand_i, vw_pal.ink) + 12.0f * sc;
    right = bar.x + bar.w - 8.0f * sc;
    {
        float w = vw_ui_caps_width("Overview", ui->button) + 1.6f * ui->pad;
        right -= w;
        (void)ds_hud_button(ui, right, cy, ch, "Overview", false, &hit);
        if (hit) ds_overview(app, true);
        right -= 6.0f * sc;
    }
    {
        float w;
        vw_rect chip;
        if (!s->loaded) (void)snprintf(text, sizeof(text), "no worker snapshot");
        else if (s->stale) (void)snprintf(text, sizeof(text), "worker silent for %.0f s / %s", s->age_s, s->step.held ? s->step.id : "no step");
        else (void)snprintf(text, sizeof(text), "%s / %s / %s", s->mode, s->step.held ? s->step.id : "no step",
                            s->step.held ? s->step.state : (s->running ? "running" : "paused"));
        w = vw_ui_caps_width(text, ui->label) + 26.0f * sc;
        if (w > 420.0f * sc) w = 420.0f * sc;
        chip = (vw_rect){x, cy, w, ch};
        vw_gl_rect(chip, vw_ui_hover(ui, chip) ? vw_pal.shade : vw_pal.glow);
        vw_gl_frame(chip, 1.0f, vw_pal.ink);
        vw_gl_disc(chip.x + 10.0f * sc, chip.y + ch / 2.0f, 3.5f * sc, s->stale || !s->loaded ? vw_pal.rust : ds_mode_color(s->mode));
        (void)vw_ui_caps(chip.x + 19.0f * sc, chip.y + (ch - vw_gl_line_height(ui->label)) / 2.0f, w - 24.0f * sc, text, ui->label, vw_pal.ink);
        if (vw_ui_click(ui, chip)) ds_scene_go(app, VW_VIEW_STEP, true);
        x += w + 8.0f * sc;
    }
    if (s->loaded && !s->stale && s->setup.present && s->setup.checked) {
        /* the first time the worker says the setup is not done, the canvas
         * flies to Setup once (unless --view or --camera chose the view) */
        if (app->setup_autofly) {
            app->setup_autofly = false;
            if (!s->setup.ready) ds_scene_go(app, VW_VIEW_SETUP, true);
        }
        if (!s->setup.ready) {
            float w;
            vw_rect chip;
            (void)snprintf(text, sizeof(text), "setup needed");
            w = vw_ui_caps_width(text, ui->label) + 26.0f * sc;
            chip = (vw_rect){x, cy, w, ch};
            vw_gl_rect(chip, vw_ui_hover(ui, chip) ? vw_pal.shade : vw_alpha(vw_pal.rust, 0.16f));
            vw_gl_frame(chip, 1.0f, vw_pal.rust);
            vw_gl_disc(chip.x + 10.0f * sc, chip.y + ch / 2.0f, 3.5f * sc, vw_pal.rust);
            (void)vw_ui_caps(chip.x + 19.0f * sc, chip.y + (ch - vw_gl_line_height(ui->label)) / 2.0f, w - 24.0f * sc, text, ui->label, vw_pal.ink);
            if (vw_ui_click(ui, chip)) ds_scene_go(app, VW_VIEW_SETUP, true);
            x += w + 8.0f * sc;
        }
    }
    {
        /* commands the worker has not finished: sent and unanswered, or
         * queued for the end of the running action */
        int waiting = app->pending_count > s->queued_count ? app->pending_count : s->queued_count;
        if (waiting > 0) {
            float w;
            vw_rect chip;
            (void)snprintf(text, sizeof(text), "%d waiting", waiting);
            w = vw_ui_caps_width(text, ui->label) + 26.0f * sc;
            chip = (vw_rect){x, cy, w, ch};
            vw_gl_rect(chip, vw_alpha(vw_pal.umber, 0.18f));
            vw_gl_frame(chip, 1.0f, vw_pal.umber);
            vw_gl_disc(chip.x + 10.0f * sc, chip.y + ch / 2.0f, 3.5f * sc, vw_pal.umber);
            (void)vw_ui_caps(chip.x + 19.0f * sc, chip.y + (ch - vw_gl_line_height(ui->label)) / 2.0f, w - 24.0f * sc, text, ui->label, vw_pal.ink);
            x += w + 8.0f * sc;
        }
    }
    {
        bool running = ds_effective_running(app);
        x += ds_hud_button(ui, x, cy, ch, ds_run_label(app), running, &hit) + 4.0f * sc;
        if (hit) {
            ds_send_keyed(app, running ? "pause" : "run", NULL,
                          running ? "pausing: the running action ends first (Stop ends it now)" : "running: rounds, and a step when none is held",
                          "running", running ? 0 : 1);
        }
    }
    if (!s->step.held) {
        x += ds_hud_button(ui, x, cy, ch, "Take step", s->want_step, &hit) + 4.0f * sc;
        if (hit) ds_send(app, "take_step", "\"hard\": false", "asking the desk for a step");
        x += ds_hud_button(ui, x, cy, ch, "Hard", false, &hit) + 4.0f * sc;
        if (hit) ds_send(app, "take_step", "\"hard\": true", "asking the desk for an open problem");
    } else {
        x += ds_hud_button(ui, x, cy, ch, "Stop", false, &hit) + 4.0f * sc;
        if (hit) ds_send(app, "stop", NULL, "stopping: the running model call, check or command ends now");
        if (strcmp(s->step.state, "checked") == 0) {
            x += ds_hud_button(ui, x, cy, ch, "Push to fork", true, &hit) + 4.0f * sc;
            if (hit) ds_send(app, "push", NULL, "pushing the checked proof to the fork");
        } else if (strcmp(s->step.state, "pushed") == 0) {
            x += ds_hud_button(ui, x, cy, ch, "Mark submitted", true, &hit) + 4.0f * sc;
            if (hit) ds_send(app, "mark_submitted", NULL, "telling the desk the pull request is open");
        }
    }
    if (s->step.held) {
        char lease[24];
        char total[24];
        vw_rect pb;
        double frac = s->step.lease_seconds_left / 1200.0;
        ds_clock(lease, sizeof(lease), s->step.lease_seconds_left);
        ds_clock(total, sizeof(total), s->step.total_seconds_left);
        (void)snprintf(text, sizeof(text), "LEASE %s / %s LEFT OF 6H", lease, total);
        x += 6.0f * sc;
        pb = (vw_rect){x, cy + ch / 2.0f - 4.0f * sc, 70.0f * sc, 8.0f * sc};
        vw_ui_bar(pb, frac, s->step.lease_seconds_left < 300 ? vw_pal.rust : vw_pal.moss, vw_pal.glow);
        x += pb.w + 6.0f * sc;
        x += vw_ui_caps(x, cy + (ch - vw_gl_line_height(ui->label)) / 2.0f, 260.0f * sc, text, ui->label,
                        s->step.lease_seconds_left < 300 ? vw_pal.rust : vw_pal.ink) + 10.0f * sc;
    }
    x += 6.0f * sc;
    if (right - x > 160.0f * sc) {
        vw_color color = vw_pal.chord;
        if (!s->loaded) {
            (void)snprintf(text, sizeof(text), "start the worker: python3 -m dragonslayer run (state %.200s)", app->state_dir);
            color = vw_pal.rust;
        } else if (strcmp(s->mode, "error") == 0 && s->error[0] != '\0') {
            (void)snprintf(text, sizeof(text), "%.390s", s->error);
            color = vw_pal.rust;
        } else if (s->activity[0] != '\0') {
            (void)snprintf(text, sizeof(text), "%.390s", s->activity);
        } else {
            (void)snprintf(text, sizeof(text), "%.390s", s->status);
        }
        (void)vw_ui_text_font(x, bar.y + (bar.h - vw_gl_line_height(ui->small)) / 2.0f, right - x - 8.0f * sc, text, ui->small, color);
    }
    return bar.y + bar.h + DS_HUD_RIM * sc;
}

static void ds_hud_bottom(ds_app *app, const vw_input *in)
{
    static const vw_view order[] = {VW_VIEW_SETUP, VW_VIEW_STEP,    VW_VIEW_PIPELINE, VW_VIEW_ROUNDS, VW_VIEW_ARTIFACT, VW_VIEW_AGENTS,
                                    VW_VIEW_CONTROLS, VW_VIEW_RELAY, VW_VIEW_METRICS, VW_VIEW_EVENTS, VW_VIEW_ALERTS,  VW_VIEW_KEY};
    vw_ui *ui = &app->ui;
    float s = app->hud_scale;
    float W = (float)in->width;
    float H = (float)in->height;
    float bh = DS_HUD_CONTROL_H * s;
    vw_rect bar = {(DS_HUD_GAP + DS_HUD_RIM) * s, 0.0f, 0.0f, DS_HUD_BOTTOM_H * s};
    float x;
    float y;
    float right;
    size_t i;
    bool hit = false;
    int shown;
    char text[400];
    bar.y = H - (DS_HUD_GAP + DS_HUD_RIM) * s - bar.h;
    bar.w = W - 2.0f * bar.x;
    ds_hud_plate(bar, s);
    ds_hud_block(app, bar);
    y = bar.y + (bar.h - bh) / 2.0f;
    x = bar.x + 10.0f * s;
    x += vw_ui_caps(x, bar.y + (bar.h - vw_gl_line_height(ui->label)) / 2.0f, 80.0f * s, "Go to", ui->label, vw_pal.chord) + 8.0f * s;
    right = bar.x + bar.w - 8.0f * s;
    {
        float zw = bh;
        (void)snprintf(text, sizeof(text), "%.0f%%", app->canvas.cam.zoom * 100.0);
        right -= zw;
        if (vw_ui_button(ui, (vw_rect){right, y, zw, bh}, "+", false)) {
            vw_canvas_zoom_at(&app->canvas, W / 2.0f, app->canvas.top + (H - app->canvas.top - app->canvas.bottom) / 2.0f, 1.35, true);
        }
        right -= zw + 4.0f * s;
        if (vw_ui_button(ui, (vw_rect){right, y, zw, bh}, "-", false)) {
            vw_canvas_zoom_at(&app->canvas, W / 2.0f, app->canvas.top + (H - app->canvas.top - app->canvas.bottom) / 2.0f, 1.0 / 1.35, true);
        }
        right -= 6.0f * s + vw_gl_text_width(text, ui->small);
        (void)vw_gl_text(right, bar.y + (bar.h - vw_gl_line_height(ui->small)) / 2.0f, text, ui->small, vw_pal.chord);
        right -= 10.0f * s;
    }
    {
        int center = vw_canvas_plate_at(&app->canvas, W / 2.0f, app->canvas.top + (H - app->canvas.top - app->canvas.bottom) / 2.0f);
        shown = app->canvas.entered ? (int)app->view : (center >= 0 ? (int)vw_plates[center].view : -1);
    }
    for (i = 0; i < sizeof(order) / sizeof(order[0]); ++i) {
        int plate = vw_canvas_plate_for_view(order[i]);
        const char *label = vw_plates[plate].button;
        float w = vw_ui_caps_width(label, ui->button) + 1.6f * ui->pad;
        if (x + w > right) break;
        (void)ds_hud_button(ui, x, y, bh, label, shown == (int)order[i], &hit);
        if (hit) ds_scene_go(app, order[i], true);
        x += w + 4.0f * s;
    }
    if (app->notice[0] != '\0' && app->frame_ms < app->notice_until_ms) {
        (void)snprintf(text, sizeof(text), "%s", app->notice);
    } else {
        (void)snprintf(text, sizeof(text), "%s", app->canvas.entered ? "wheel: scroll / ctrl+wheel: zoom / Esc: leave plate"
                                                                     : "drag: pan / wheel: zoom / click: open / space: run or pause");
    }
    if (right - x > 120.0f * s) {
        float tw = vw_gl_text_width(text, ui->small);
        float tx = right - tw;
        if (tx < x + 8.0f * s) tx = x + 8.0f * s;
        (void)vw_ui_text_font(tx, bar.y + (bar.h - vw_gl_line_height(ui->small)) / 2.0f, right - tx, text, ui->small, vw_pal.chord);
    }
}

/* The strip above the bottom bar: what the worker is doing right now. */
static float ds_hud_activity(ds_app *app, const vw_input *in)
{
    vw_ui *ui = &app->ui;
    const ds_snapshot *s = app->snap;
    float sc = app->hud_scale;
    float bh = DS_HUD_CONTROL_H * sc;
    vw_rect bar;
    float x;
    char text[600];
    char clock[24];
    bool busy = s->loaded && !s->stale && (s->round.active || s->activity[0] != '\0');
    if (!busy) return 0.0f;
    bar = (vw_rect){(DS_HUD_GAP + DS_HUD_RIM) * sc, 0.0f, 900.0f * sc, bh + 10.0f * sc};
    if (bar.w > (float)in->width - 2.0f * bar.x) bar.w = (float)in->width - 2.0f * bar.x;
    bar.y = (float)in->height - app->canvas.bottom - bar.h - DS_HUD_RIM * sc - 4.0f * sc;
    ds_hud_plate(bar, sc);
    ds_hud_block(app, bar);
    x = bar.x + 10.0f * sc;
    if (s->round.active) {
        ds_clock(clock, sizeof(clock), s->round.elapsed_s);
        (void)snprintf(text, sizeof(text), "ROUND %d %s %s", s->round.number, s->round.mode, clock);
    } else {
        (void)snprintf(text, sizeof(text), "%s", s->mode);
    }
    x += vw_ui_caps(x, bar.y + (bar.h - vw_gl_line_height(ui->label)) / 2.0f, 220.0f * sc, text, ui->label, vw_pal.ink) + 10.0f * sc;
    (void)snprintf(text, sizeof(text), "%.290s%s%.290s", s->activity[0] ? s->activity : "", s->activity[0] && s->round.active ? " / " : "",
                   s->round.active ? s->round.objective : "");
    (void)vw_ui_text_font(x, bar.y + (bar.h - vw_gl_line_height(ui->small)) / 2.0f, bar.x + bar.w - x - 8.0f * sc, text, ui->small, vw_pal.ink);
    return bar.h + 2.0f * DS_HUD_RIM * sc + 6.0f * sc;
}

/* The alert band under the top bar: the newest unacknowledged alert. */
static float ds_hud_alert(ds_app *app, const vw_input *in, float top)
{
    vw_ui *ui = &app->ui;
    const ds_snapshot *s = app->snap;
    float sc = app->hud_scale;
    float bh = DS_HUD_CONTROL_H * sc;
    const ds_alert *a = NULL;
    vw_rect bar;
    float x;
    float pulse;
    bool hit = false;
    char text[520];
    char fields[64];
    int i;
    for (i = s->alert_count - 1; i >= 0; --i) {
        if (!s->alerts[i].acknowledged) {
            a = &s->alerts[i];
            break;
        }
    }
    if (a == NULL) return 0.0f;
    pulse = a->level == 4 ? 0.55f + 0.45f * (float)fabs(sin((double)app->frame_ms / 420.0)) : 1.0f;
    bar = (vw_rect){(DS_HUD_GAP + DS_HUD_RIM) * sc, top + 2.0f * sc, (float)in->width - 2.0f * (DS_HUD_GAP + DS_HUD_RIM) * sc, bh + 12.0f * sc};
    vw_gl_rect(bar, a->level == 4 ? vw_alpha(vw_pal.moss, 0.45f * pulse) : (a->level == 3 ? vw_alpha(vw_pal.rust, 0.4f) : vw_alpha(vw_pal.umber, 0.35f)));
    vw_gl_frame(bar, 2.0f * sc, a->level == 4 ? vw_alpha(vw_pal.moss, pulse) : (a->level == 3 ? vw_pal.rust : vw_pal.umber));
    ds_hud_block(app, bar);
    x = bar.x + 10.0f * sc;
    (void)snprintf(text, sizeof(text), "%s", a->level == 4 ? "ALERT" : (a->level == 3 ? "FAILURE" : "NOTE"));
    x += vw_ui_caps(x, bar.y + (bar.h - vw_gl_line_height(ui->label)) / 2.0f, 100.0f * sc, text, ui->label, vw_pal.paper) + 10.0f * sc;
    {
        float bw = vw_ui_caps_width("Acknowledge", ui->button) + 1.6f * ui->pad;
        float bx = bar.x + bar.w - bw - 8.0f * sc;
        (void)ds_hud_button(ui, bx, bar.y + (bar.h - bh) / 2.0f, bh, "Acknowledge", false, &hit);
        if (hit) {
            (void)snprintf(fields, sizeof(fields), "\"id\": %d", a->id);
            ds_send(app, "ack_alert", fields, NULL);
        }
        if (a->kind[0] != '\0' && strcmp(a->kind, "pushed") == 0 && s->publish.pr_hint != NULL) {
            float cw = vw_ui_caps_width("Copy PR command", ui->button) + 1.6f * ui->pad;
            bx -= cw + 6.0f * sc;
            (void)ds_hud_button(ui, bx, bar.y + (bar.h - bh) / 2.0f, bh, "Copy PR command", false, &hit);
            if (hit) {
                (void)vw_platform_copy(s->publish.pr_hint);
                ds_notice(app, "the gh pr create command is on the clipboard");
            }
        }
        (void)snprintf(text, sizeof(text), "%s  %s", a->time, a->text);
        (void)vw_ui_text_font(x, bar.y + (bar.h - vw_gl_line_height(ui->font)) / 2.0f, bx - x - 10.0f * sc, text, ui->font, vw_pal.paper);
    }
    return bar.h + 4.0f * sc;
}

void ds_draw_frame(ds_app *app, const vw_input *in)
{
    vw_canvas *c = &app->canvas;
    const vw_input *screen = app->ui.input;
    int i;
    float top;
    vw_gl_begin(in->width, in->height, vw_pal.background);
    vw_gl_set_motion(c->moving || c->flying || c->zooming);
    ds_draw_marks(app);
    ds_draw_region_labels(app);
    for (i = 0; i < VW_PLATE_COUNT; ++i) ds_draw_plate(app, i, in);
    vw_gl_set_xform(vw_gl_identity());
    vw_gl_set_motion(false);
    app->ui.input = screen;
    vw_ui_rescale(&app->ui, app->hud_scale);
    c->hud_count = 0;
    top = ds_hud_top(app, in);
    top += ds_hud_alert(app, in, top);
    c->top = top;
    ds_hud_bottom(app, in);
    c->bottom = (DS_HUD_GAP + DS_HUD_RIM) * app->hud_scale + DS_HUD_BOTTOM_H * app->hud_scale + DS_HUD_RIM * app->hud_scale;
    c->bottom += ds_hud_activity(app, in);
    vw_ui_end(&app->ui);
    vw_gl_flush();
    vw_gl_end();
}
