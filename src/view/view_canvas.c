/* dense-dragonslayer - canvas layout and camera (see view_canvas.h). */
#include "view_canvas.h"

#include <math.h>
#include <string.h>

/* The step in the middle, the pipeline and the metrics beneath it; the
 * controls, agents and relay to the left; rounds, artifact, log and alerts
 * to the right. */
#define VW_COL_LEFT (-1676.0f)
#define VW_COL_RIGHT 2500.0f
#define VW_ROW_TOP 0.0f
#define VW_ROW_STEP 900.0f
#define VW_ROW(i) (VW_ROW_TOP + (float)(i)*VW_ROW_STEP)
#define VW_CENTER_W 2400.0f
#define VW_STEP_H 1100.0f
#define VW_PIPELINE_Y 1200.0f
#define VW_PIPELINE_H 800.0f
#define VW_METRICS_Y 2100.0f
#define VW_METRICS_H 1000.0f
#define VW_FIT_PAD 8.0f
#define VW_FLY_MS 460.0
#define VW_ZOOM_TAU_MS 70.0
#define VW_ZOOM_SETTLE 1e-4
#define VW_FOCUS_SNAP_HIGH 1.06 /* fits within 6 percent of 1:1: use 1:1 */
#define VW_BOUNDS_MARGIN 6.0    /* the camera may wander this many world widths away */

const vw_plate_def vw_plates[VW_PLATE_COUNT] = {
    {VW_PLATE_STEP, VW_PLATE_DIAGRAM, VW_VIEW_STEP, "STEP", "DRAGONSLAYER / THE STEP", "THE STEP",
     "1 / the leased statement, its lease, its draft", {0.0f, 0.0f, VW_CENTER_W, VW_STEP_H}},
    {VW_PLATE_PIPELINE, VW_PLATE_DIAGRAM, VW_VIEW_PIPELINE, "PIPELINE", "DRAGONSLAYER / PIPELINE", "THE PIPELINE",
     "2 / plan, execute, check, verify, publish", {0.0f, VW_PIPELINE_Y, VW_CENTER_W, VW_PIPELINE_H}},
    {VW_PLATE_ROUNDS, VW_PLATE_APP, VW_VIEW_ROUNDS, "ROUNDS", "DRAGONSLAYER / ROUNDS", "THE ROUNDS",
     "3 / every round and what it established", {VW_COL_RIGHT, VW_ROW(0), VW_APP_PLATE_W, VW_APP_PLATE_H}},
    {VW_PLATE_ARTIFACT, VW_PLATE_APP, VW_VIEW_ARTIFACT, "ARTIFACT", "DRAGONSLAYER / ARTIFACT", "THE ARTIFACT",
     "4 / the selected round's file and evidence", {VW_COL_RIGHT, VW_ROW(1), VW_APP_PLATE_W, VW_APP_PLATE_H}},
    {VW_PLATE_AGENTS, VW_PLATE_APP, VW_VIEW_AGENTS, "AGENTS", "DRAGONSLAYER / AGENTS", "THE AGENTS",
     "5 / local and remote models, their roles and their numbers", {VW_COL_LEFT, VW_ROW(1), VW_APP_PLATE_W, VW_APP_PLATE_H}},
    {VW_PLATE_CONTROLS, VW_PLATE_APP, VW_VIEW_CONTROLS, "CONTROLS", "DRAGONSLAYER / CONTROLS", "CONTROLS",
     "6 / run, take, release, push, submit, archive", {VW_COL_LEFT, VW_ROW(0), VW_APP_PLATE_W, VW_APP_PLATE_H}},
    {VW_PLATE_RELAY, VW_PLATE_APP, VW_VIEW_RELAY, "RELAY", "DRAGONSLAYER / WEB CHAT RELAY", "THE RELAY",
     "7 / prompts for a web chat and their answers", {VW_COL_LEFT, VW_ROW(2), VW_APP_PLATE_W, VW_APP_PLATE_H}},
    {VW_PLATE_METRICS, VW_PLATE_DIAGRAM, VW_VIEW_METRICS, "METRICS", "DRAGONSLAYER / METRICS", "THE METRICS",
     "8 / rounds, checks, latencies, the GPU", {0.0f, VW_METRICS_Y, VW_CENTER_W, VW_METRICS_H}},
    {VW_PLATE_EVENTS, VW_PLATE_DIAGRAM, VW_VIEW_EVENTS, "EVENTS", "DRAGONSLAYER / EVENTS", "THE LOG",
     "9 / what the worker did, newest last", {VW_COL_RIGHT, VW_ROW(2), VW_APP_PLATE_W, VW_APP_PLATE_H}},
    {VW_PLATE_ALERTS, VW_PLATE_DIAGRAM, VW_VIEW_ALERTS, "ALERTS", "DRAGONSLAYER / ALERTS", "ALERTS",
     "checked proofs, pushes, lost leases, failures", {VW_COL_RIGHT, VW_ROW(3), VW_APP_PLATE_W, VW_APP_PLATE_H}},
    {VW_PLATE_KEY, VW_PLATE_DIAGRAM, VW_VIEW_KEY, "KEY", "DRAGONSLAYER / HOW TO READ", "KEY", "statuses, stages, moving around",
     {VW_COL_LEFT, VW_ROW(3), VW_APP_PLATE_W, VW_APP_PLATE_H}},
    {VW_PLATE_SETUP, VW_PLATE_APP, VW_VIEW_SETUP, "SETUP", "DRAGONSLAYER / SETUP", "SETUP",
     "S / your handle, the project, Lean and the models, checked", {VW_COL_LEFT, VW_ROW(-1), VW_APP_PLATE_W, VW_APP_PLATE_H}},
};

static double vw_clampd(double v, double lo, double hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

vw_rect vw_canvas_world_bounds(void)
{
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    int i;
    for (i = 0; i < VW_PLATE_COUNT; ++i) {
        vw_rect r = vw_plates[i].rect;
        if (r.x < x0) x0 = r.x;
        if (r.y < y0) y0 = r.y;
        if (r.x + r.w > x1) x1 = r.x + r.w;
        if (r.y + r.h > y1) y1 = r.y + r.h;
    }
    return (vw_rect){x0, y0, x1 - x0, y1 - y0};
}

void vw_canvas_world(const vw_canvas *canvas, float sx, float sy, double *wx, double *wy)
{
    *wx = canvas->cam.x + ((double)sx - canvas->width / 2.0) / canvas->cam.zoom;
    *wy = canvas->cam.y + ((double)sy - canvas->height / 2.0) / canvas->cam.zoom;
}

static vw_xform vw_xform_for(const vw_canvas *canvas, double origin_x, double origin_y, bool snap)
{
    vw_xform x;
    x.scale = canvas->cam.zoom;
    x.ox = canvas->width / 2.0 + (origin_x - canvas->cam.x) * canvas->cam.zoom;
    x.oy = canvas->height / 2.0 + (origin_y - canvas->cam.y) * canvas->cam.zoom;
    if (snap) {
        x.ox = floor(x.ox + 0.5);
        x.oy = floor(x.oy + 0.5);
    }
    return x;
}

vw_xform vw_canvas_world_xform(const vw_canvas *canvas, bool snap)
{
    return vw_xform_for(canvas, 0.0, 0.0, snap);
}

vw_rect vw_canvas_plate_content(int plate)
{
    const vw_plate_def *p = &vw_plates[plate];
    if (p->kind == VW_PLATE_APP) {
        return (vw_rect){p->rect.x + VW_APP_CONTENT_X, p->rect.y + VW_APP_CONTENT_Y, VW_APP_CONTENT_W, VW_APP_CONTENT_H};
    }
    return p->rect;
}

vw_xform vw_canvas_plate_xform(const vw_canvas *canvas, int plate, bool snap)
{
    vw_rect c = vw_canvas_plate_content(plate);
    return vw_xform_for(canvas, c.x, c.y, snap);
}

void vw_canvas_local_to_screen(const vw_canvas *canvas, int plate, float lx, float ly, float *sx, float *sy)
{
    vw_xform x = vw_canvas_plate_xform(canvas, plate, !canvas->moving);
    *sx = (float)(lx * x.scale + x.ox);
    *sy = (float)(ly * x.scale + x.oy);
}

vw_rect vw_canvas_plate_screen(const vw_canvas *canvas, int plate)
{
    vw_xform x = vw_canvas_world_xform(canvas, !canvas->moving);
    vw_rect r = vw_plates[plate].rect;
    return (vw_rect){(float)(r.x * x.scale + x.ox), (float)(r.y * x.scale + x.oy), (float)(r.w * x.scale),
                     (float)(r.h * x.scale)};
}

int vw_canvas_plate_at(const vw_canvas *canvas, float sx, float sy)
{
    double wx;
    double wy;
    int i;
    vw_canvas_world(canvas, sx, sy, &wx, &wy);
    for (i = 0; i < VW_PLATE_COUNT; ++i) {
        vw_rect r = vw_plates[i].rect;
        if (wx >= r.x && wx < r.x + r.w && wy >= r.y && wy < r.y + r.h) {
            return i;
        }
    }
    return -1;
}

int vw_canvas_plate_for_view(vw_view view)
{
    int i;
    for (i = 0; i < VW_PLATE_COUNT; ++i) {
        if (vw_plates[i].view == view) {
            return i;
        }
    }
    return -1;
}

bool vw_canvas_live(const vw_canvas *canvas, int plate, float ui_scale)
{
    if (plate < 0 || plate >= VW_PLATE_COUNT) {
        return false;
    }
    if (vw_plates[plate].kind != VW_PLATE_APP) {
        return true; /* diagrams take clicks at any zoom; drags still pan */
    }
    return canvas->cam.zoom * (ui_scale > 0.0f ? ui_scale : 1.0f) >= VW_LIVE_ZOOM;
}

static void vw_clamp_camera(vw_camera *cam)
{
    vw_rect b = vw_canvas_world_bounds();
    double mx = b.w * VW_BOUNDS_MARGIN;
    double my = b.h * VW_BOUNDS_MARGIN;
    cam->zoom = vw_clampd(cam->zoom, VW_ZOOM_MIN, VW_ZOOM_MAX);
    cam->x = vw_clampd(cam->x, b.x - mx, b.x + b.w + mx);
    cam->y = vw_clampd(cam->y, b.y - my, b.y + b.h + my);
}

bool vw_canvas_camera_valid(double x, double y, double zoom)
{
    vw_rect b = vw_canvas_world_bounds();
    double mx = b.w * VW_BOUNDS_MARGIN;
    double my = b.h * VW_BOUNDS_MARGIN;
    return isfinite(x) && isfinite(y) && isfinite(zoom) && zoom >= VW_ZOOM_MIN && zoom <= VW_ZOOM_MAX &&
           x >= b.x - mx && x <= b.x + b.w + mx && y >= b.y - my && y <= b.y + b.h + my;
}

static vw_camera vw_fit_camera(const vw_canvas *canvas, vw_rect r, double max_zoom)
{
    vw_camera cam;
    double aw = canvas->width - 2.0 * VW_FIT_PAD;
    double ah = canvas->height - canvas->top - canvas->bottom - 2.0 * VW_FIT_PAD;
    double z;
    double sxc;
    double syc;
    if (aw < 80.0) aw = 80.0;
    if (ah < 80.0) ah = 80.0;
    z = fmin(aw / r.w, ah / r.h);
    if (z > max_zoom) z = max_zoom;
    z = vw_clampd(z, VW_ZOOM_MIN, VW_ZOOM_MAX);
    sxc = canvas->width / 2.0;
    syc = canvas->top + VW_FIT_PAD + ah / 2.0;
    cam.zoom = z;
    cam.x = r.x + r.w / 2.0 - (sxc - canvas->width / 2.0) / z;
    cam.y = r.y + r.h / 2.0 - (syc - canvas->height / 2.0) / z;
    return cam;
}

static void vw_move_to(vw_canvas *canvas, vw_camera target, bool animate, uint64_t now_ms)
{
    vw_clamp_camera(&target);
    canvas->zooming = false;
    if (!animate || !canvas->initialized || canvas->instant) {
        canvas->cam = target;
        canvas->flying = false;
        canvas->moving = true;
        return;
    }
    canvas->fly_from = canvas->cam;
    canvas->fly_to = target;
    canvas->fly_start_ms = now_ms;
    canvas->fly_ms = VW_FLY_MS;
    canvas->flying = true;
}

void vw_canvas_fit(vw_canvas *canvas, vw_rect world, bool animate, uint64_t now_ms, double max_zoom)
{
    vw_move_to(canvas, vw_fit_camera(canvas, world, max_zoom), animate, now_ms);
}

void vw_canvas_focus(vw_canvas *canvas, int plate, bool animate, uint64_t now_ms, float ui_scale)
{
    vw_camera cam;
    double one = ui_scale > 1.0f ? ui_scale : 1.0;
    if (plate < 0 || plate >= VW_PLATE_COUNT) {
        return;
    }
    cam = vw_fit_camera(canvas, vw_plates[plate].rect, vw_plates[plate].kind == VW_PLATE_APP ? one : 2.0);
    if (vw_plates[plate].kind == VW_PLATE_APP && cam.zoom >= one / VW_FOCUS_SNAP_HIGH && cam.zoom < one) {
        /* close to 1:1 and the plate nearly fits: 1:1 keeps rules and text crisp */
        vw_rect r = vw_plates[plate].rect;
        double syc = canvas->top + (canvas->height - canvas->top - canvas->bottom) / 2.0;
        cam.zoom = one;
        cam.x = r.x + r.w / 2.0;
        cam.y = r.y + r.h / 2.0 - (syc - canvas->height / 2.0) / one;
    }
    vw_move_to(canvas, cam, animate, now_ms);
    canvas->fit_cam = canvas->flying ? canvas->fly_to : canvas->cam;
    canvas->fit_top = canvas->top;
    canvas->fit_bottom = canvas->bottom;
    canvas->fit_plate = plate;
}

void vw_canvas_overview(vw_canvas *canvas, bool animate, uint64_t now_ms)
{
    vw_canvas_fit(canvas, vw_canvas_world_bounds(), animate, now_ms, 1.0);
}

void vw_canvas_zoom_at(vw_canvas *canvas, float sx, float sy, double factor, bool smooth)
{
    double wx;
    double wy;
    canvas->flying = false;
    if (!smooth || canvas->instant) {
        vw_canvas_world(canvas, sx, sy, &wx, &wy);
        canvas->cam.zoom = vw_clampd(canvas->cam.zoom * factor, VW_ZOOM_MIN, VW_ZOOM_MAX);
        canvas->cam.x = wx - ((double)sx - canvas->width / 2.0) / canvas->cam.zoom;
        canvas->cam.y = wy - ((double)sy - canvas->height / 2.0) / canvas->cam.zoom;
        vw_clamp_camera(&canvas->cam);
        canvas->zooming = false;
        canvas->moving = true;
        return;
    }
    if (!canvas->zooming) {
        canvas->zoom_target = canvas->cam.zoom;
    }
    canvas->zoom_target = vw_clampd(canvas->zoom_target * factor, VW_ZOOM_MIN, VW_ZOOM_MAX);
    canvas->anchor_sx = sx;
    canvas->anchor_sy = sy;
    vw_canvas_world(canvas, sx, sy, &canvas->anchor_wx, &canvas->anchor_wy);
    canvas->zooming = true;
}

bool vw_canvas_step(vw_canvas *canvas, uint64_t now_ms)
{
    bool moved = false;
    double dt = canvas->last_ms > 0 && now_ms > canvas->last_ms ? (double)(now_ms - canvas->last_ms) : 16.0;
    if (dt > 100.0) dt = 100.0;
    canvas->last_ms = now_ms;
    if (canvas->flying) {
        double t = (double)(now_ms - canvas->fly_start_ms) / canvas->fly_ms;
        double k;
        if (t >= 1.0 || canvas->fly_ms <= 0.0) t = 1.0;
        k = 1.0 - pow(1.0 - t, 3.0);
        canvas->cam.zoom = exp(log(canvas->fly_from.zoom) + (log(canvas->fly_to.zoom) - log(canvas->fly_from.zoom)) * k);
        canvas->cam.x = canvas->fly_from.x + (canvas->fly_to.x - canvas->fly_from.x) * k;
        canvas->cam.y = canvas->fly_from.y + (canvas->fly_to.y - canvas->fly_from.y) * k;
        if (t >= 1.0) {
            canvas->cam = canvas->fly_to;
            canvas->flying = false;
        }
        moved = true;
    }
    if (canvas->zooming) {
        double lz = log(canvas->cam.zoom);
        double lt = log(canvas->zoom_target);
        double a = 1.0 - exp(-dt / VW_ZOOM_TAU_MS);
        double nz = exp(lz + (lt - lz) * a);
        if (fabs(lt - log(nz)) < VW_ZOOM_SETTLE) {
            nz = canvas->zoom_target;
            canvas->zooming = false;
        }
        canvas->cam.zoom = nz;
        canvas->cam.x = canvas->anchor_wx - ((double)canvas->anchor_sx - canvas->width / 2.0) / nz;
        canvas->cam.y = canvas->anchor_wy - ((double)canvas->anchor_sy - canvas->height / 2.0) / nz;
        vw_clamp_camera(&canvas->cam);
        moved = true;
    }
    return moved;
}
