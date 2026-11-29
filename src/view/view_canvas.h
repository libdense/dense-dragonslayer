/* dense-dragonslayer -
 * the canvas: one large world holding every plate, a camera that pans and
 * zooms smoothly over it, and the routing of input to the plate under the
 * cursor.
 *
 * The step sits in the middle with the pipeline and the metrics beneath
 * it; the controls, the agents and the web chat relay are on the left; the
 * rounds, the selected artifact, the log and the alerts on the right.
 *
 * World units are drawable pixels at zoom 1. Application plates hold an
 * existing view in a fixed local area of VW_APP_CONTENT_W x
 * VW_APP_CONTENT_H units; focusing one fits it to the window, at 1:1 on a
 * 1600 x 900 window. */
#ifndef VW_CANVAS_H
#define VW_CANVAS_H

#include "view_gl.h"
#include "view_platform.h"

#include <stdbool.h>
#include <stdint.h>

/* What the focused plate shows; key handling dispatches on it. Keys 1-9
 * fly to the first nine. */
typedef enum vw_view {
    VW_VIEW_STEP = 0,
    VW_VIEW_PIPELINE,
    VW_VIEW_ROUNDS,
    VW_VIEW_ARTIFACT,
    VW_VIEW_AGENTS,
    VW_VIEW_CONTROLS,
    VW_VIEW_RELAY,
    VW_VIEW_METRICS,
    VW_VIEW_EVENTS,
    VW_VIEW_ALERTS,
    VW_VIEW_KEY,
    VW_VIEW_SETUP,
    VW_VIEW_COUNT
} vw_view;

#define VW_APP_PLATE_W 1576.0f
#define VW_APP_PLATE_H 800.0f
#define VW_APP_CONTENT_X 28.0f
#define VW_APP_CONTENT_Y 70.0f
#define VW_APP_CONTENT_W 1520.0f
#define VW_APP_CONTENT_H 712.0f

typedef enum vw_plate_kind {
    VW_PLATE_APP = 0, /* an application view in a local area; drags go to its controls */
    VW_PLATE_DIAGRAM  /* a drawn plate in world units; drags pan the camera */
} vw_plate_kind;

typedef enum vw_plate_id {
    VW_PLATE_STEP = 0,
    VW_PLATE_PIPELINE,
    VW_PLATE_ROUNDS,
    VW_PLATE_ARTIFACT,
    VW_PLATE_AGENTS,
    VW_PLATE_CONTROLS,
    VW_PLATE_RELAY,
    VW_PLATE_METRICS,
    VW_PLATE_EVENTS,
    VW_PLATE_ALERTS,
    VW_PLATE_KEY,
    VW_PLATE_SETUP,
    VW_PLATE_COUNT
} vw_plate_id;

typedef struct vw_plate_def {
    vw_plate_id id;
    vw_plate_kind kind;
    vw_view view;        /* what this plate shows */
    const char *button;  /* bottom bar label */
    const char *tag;     /* header, left */
    const char *title;   /* header, center */
    const char *note;    /* header, right */
    vw_rect rect;        /* world */
} vw_plate_def;

extern const vw_plate_def vw_plates[VW_PLATE_COUNT];

typedef struct vw_camera {
    double x, y; /* world point at the window center */
    double zoom;
} vw_camera;

typedef struct vw_canvas {
    vw_camera cam;
    /* fly-to animation */
    bool flying;
    vw_camera fly_from, fly_to;
    /* the last focus: refit when the bars change size (a halt band appears)
     * while the camera still rests where the focus put it */
    vw_camera fit_cam;
    float fit_top, fit_bottom;
    int fit_plate;       /* -1 none */
    uint64_t fly_start_ms;
    double fly_ms;
    /* smooth wheel zoom about a fixed point */
    bool zooming;
    double zoom_target;
    double anchor_wx, anchor_wy;
    float anchor_sx, anchor_sy;
    /* dragging */
    bool pressed;        /* a button is held after a press the canvas owns */
    bool dragging;
    int drag_button;     /* 0 left, 1 middle, 2 right */
    float press_x, press_y;
    double press_cam_x, press_cam_y;
    int press_plate;
    bool click_release;  /* a press on a pan plate ended without moving */
    float release_x, release_y;
    /* focus */
    bool entered;        /* the focused plate takes the wheel and keys */
    int hover;           /* plate under the cursor, -1 none */
    int width, height;
    float top, bottom;   /* HUD insets in pixels, from the last frame */
    vw_rect hud[8];      /* HUD rectangles from the last frame (pixels) */
    int hud_count;
    bool over_hud;
    bool moving;         /* the camera moved this frame */
    uint64_t last_ms;
    bool initialized;
    bool restored;       /* the camera came from preferences */
    bool instant;        /* headless runs: camera moves land at once */
    int last_view;       /* app->view after the last frame: a change made by a view flies there */
    int pending_focus;   /* first frame: 1 focus app->view, 2 overview, 0 keep */
    int press_owner;     /* plate whose controls own the held left button, -1 none */
} vw_canvas;

/* Window pixels <-> world. */
void vw_canvas_world(const vw_canvas *canvas, float sx, float sy, double *wx, double *wy);
vw_xform vw_canvas_world_xform(const vw_canvas *canvas, bool snap);
/* The transform for a plate's local area (application plates: the
 * content area; others: the plate's world origin). */
vw_xform vw_canvas_plate_xform(const vw_canvas *canvas, int plate, bool snap);
vw_rect vw_canvas_plate_content(int plate);
/* Pixels of a plate's local point, for the fixture's click_local. */
void vw_canvas_local_to_screen(const vw_canvas *canvas, int plate, float lx, float ly, float *sx, float *sy);

/* Camera moves. animate false jumps. */
void vw_canvas_fit(vw_canvas *canvas, vw_rect world, bool animate, uint64_t now_ms, double max_zoom);
void vw_canvas_focus(vw_canvas *canvas, int plate, bool animate, uint64_t now_ms, float ui_scale);
void vw_canvas_overview(vw_canvas *canvas, bool animate, uint64_t now_ms);
void vw_canvas_zoom_at(vw_canvas *canvas, float sx, float sy, double factor, bool smooth);
/* Advances animations; returns true while the camera is moving. */
bool vw_canvas_step(vw_canvas *canvas, uint64_t now_ms);
vw_rect vw_canvas_world_bounds(void);
/* True for a finite camera inside the canvas's pan and zoom ranges. */
bool vw_canvas_camera_valid(double x, double y, double zoom);
int vw_canvas_plate_at(const vw_canvas *canvas, float sx, float sy);
int vw_canvas_plate_for_view(vw_view view);
/* Pixels of a plate's world rectangle. */
vw_rect vw_canvas_plate_screen(const vw_canvas *canvas, int plate);
bool vw_canvas_live(const vw_canvas *canvas, int plate, float ui_scale);

#define VW_ZOOM_MIN 0.012
#define VW_ZOOM_MAX 14.0
#define VW_LIVE_ZOOM 0.45

#endif
