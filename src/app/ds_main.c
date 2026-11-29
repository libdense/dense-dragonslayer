/* dense-dragonslayer - the client's entry point: options, the window and
 * the frame loop, headless screenshots.
 *
 *   dense-dragonslayer [--config FILE | --state DIR] [--view NAME] [--camera X,Y,ZOOM]
 *                      [--size WxH] [--fullscreen] [--font auto|normal|large] [--gles]
 *                      [--no-vsync] [--hidden] [--no-tone] [--frames N --screenshot out.bmp]
 *
 * The client polls the worker's snapshot a few times a second and sends
 * commands as files; it runs with or without a worker. */
#define _GNU_SOURCE

#include "ds_app.h"

#include "../view/view_gl.h"
#include "../view/view_platform.h"
#include "../view/view_text.h"
#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DM_HIGH_DENSITY 1.5f
#define DM_IDLE_DELAY_MS 1u
#define DM_POLL_MS 250u
#define DM_POLL_PENDING_MS 80u
#define DM_IDLE_WAIT_MS 250u
#define DM_LIVELY_FRAMES 12   /* frames drawn at full rate after the last input: hover, release effects */
#define DM_MAX_FRAMES 1000000

typedef struct dm_options {
    const char *config;
    const char *state;
    const char *view;
    bool camera_given;
    double cam_x, cam_y, cam_zoom;
    int width, height;
    bool fullscreen;
    int font;
    bool gles;
    bool vsync;
    bool hidden;
    bool tone;
    int frames;
    const char *screenshot;
} dm_options;

static void dm_usage(FILE *f)
{
    fprintf(f, "dense-dragonslayer %s: the canvas for the pequalnp research worker\n\n", DS_VERSION_STRING);
    fprintf(f,
            "usage: dense-dragonslayer [options]\n"
            "  --config FILE                    settings (default config/dragonslayer.json when it exists); gives the state dir\n"
            "  --state DIR                      the worker's state directory (overrides the config)\n"
            "  --view NAME                      setup step pipeline rounds artifact agents controls relay metrics events alerts key overview\n"
            "  --camera X,Y,ZOOM                place the camera\n"
            "  --size WxH  --fullscreen  --font auto|normal|large  --gles  --no-vsync  --hidden  --no-tone\n"
            "  --frames N --screenshot out.bmp  render N frames, write the last, quit\n"
            "The worker is python3 -m dragonslayer run (see README.md).\n");
}

static int dm_parse(int argc, char **argv, dm_options *o)
{
    int i;
    memset(o, 0, sizeof(*o));
    o->width = 1600;
    o->height = 900;
    o->vsync = true;
    o->tone = true;
    for (i = 1; i < argc; ++i) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            dm_usage(stdout);
            exit(0);
        } else if (strcmp(a, "--version") == 0) {
            printf("dense-dragonslayer %s\n", DS_VERSION_STRING);
            exit(0);
        } else if (strcmp(a, "--fullscreen") == 0) {
            o->fullscreen = true;
        } else if (strcmp(a, "--gles") == 0) {
            o->gles = true;
        } else if (strcmp(a, "--no-vsync") == 0) {
            o->vsync = false;
        } else if (strcmp(a, "--hidden") == 0) {
            o->hidden = true;
        } else if (strcmp(a, "--no-tone") == 0) {
            o->tone = false;
        } else if (v == NULL) {
            fprintf(stderr, "dense-dragonslayer: %s needs a value (or is unknown)\n", a);
            return -1;
        } else {
            i++;
            if (strcmp(a, "--config") == 0) o->config = v;
            else if (strcmp(a, "--state") == 0) o->state = v;
            else if (strcmp(a, "--view") == 0) o->view = v;
            else if (strcmp(a, "--camera") == 0) {
                if (sscanf(v, "%lf,%lf,%lf", &o->cam_x, &o->cam_y, &o->cam_zoom) != 3) {
                    fprintf(stderr, "dense-dragonslayer: --camera takes X,Y,ZOOM\n");
                    return -1;
                }
                o->camera_given = true;
            } else if (strcmp(a, "--size") == 0) {
                if (sscanf(v, "%dx%d", &o->width, &o->height) != 2 || o->width < 320 || o->height < 240) {
                    fprintf(stderr, "dense-dragonslayer: --size takes WxH (at least 320x240)\n");
                    return -1;
                }
            } else if (strcmp(a, "--font") == 0) {
                o->font = strcmp(v, "large") == 0 ? 2 : (strcmp(v, "normal") == 0 ? 1 : 0);
            } else if (strcmp(a, "--frames") == 0) {
                char *end = NULL;
                long frames = strtol(v, &end, 10);
                if (v[0] == '\0' || end == NULL || *end != '\0' || frames < 1 || frames > DM_MAX_FRAMES) {
                    fprintf(stderr, "dense-dragonslayer: --frames takes a whole number from 1 to %d\n", DM_MAX_FRAMES);
                    return -1;
                }
                o->frames = (int)frames;
            } else if (strcmp(a, "--screenshot") == 0) {
                o->screenshot = v;
            } else {
                fprintf(stderr, "dense-dragonslayer: unknown option %s\n", a);
                return -1;
            }
        }
    }
    return 0;
}

static vw_view dm_view_named(const char *name, bool *overview)
{
    static const struct {
        const char *name;
        vw_view view;
    } names[] = {{"step", VW_VIEW_STEP},         {"pipeline", VW_VIEW_PIPELINE}, {"rounds", VW_VIEW_ROUNDS}, {"artifact", VW_VIEW_ARTIFACT},
                 {"agents", VW_VIEW_AGENTS},     {"models", VW_VIEW_AGENTS},     {"controls", VW_VIEW_CONTROLS}, {"relay", VW_VIEW_RELAY},
                 {"metrics", VW_VIEW_METRICS},   {"events", VW_VIEW_EVENTS},     {"log", VW_VIEW_EVENTS},    {"alerts", VW_VIEW_ALERTS},
                 {"key", VW_VIEW_KEY},           {"webchats", VW_VIEW_AGENTS},   {"local", VW_VIEW_AGENTS},
                 {"setup", VW_VIEW_SETUP}};
    size_t i;
    *overview = false;
    if (name == NULL) return VW_VIEW_STEP;
    if (strcmp(name, "overview") == 0) {
        *overview = true;
        return VW_VIEW_STEP;
    }
    for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        if (strcmp(names[i].name, name) == 0) return names[i].view;
    }
    fprintf(stderr, "dense-dragonslayer: unknown view '%s', showing the step\n", name);
    return VW_VIEW_STEP;
}

/* The state directory: --state, else the config file's state_dir, else
 * the package default. ~ is expanded. */
static void dm_expand(const char *path, char *out, size_t cap)
{
    const char *home = getenv("HOME");
    if (path[0] == '~' && (path[1] == '/' || path[1] == '\0') && home != NULL) (void)snprintf(out, cap, "%s%s", home, path + 1);
    else (void)snprintf(out, cap, "%s", path);
}

static void dm_state_dir(const dm_options *o, char *out, size_t cap)
{
    const char *config = o->config;
    FILE *f;
    long n;
    char *data;
    cJSON *root;
    if (o->state != NULL) {
        dm_expand(o->state, out, cap);
        return;
    }
    dm_expand("~/.local/state/dense-dragonslayer", out, cap);
    if (config == NULL) config = "config/dragonslayer.json";
    f = fopen(config, "rb");
    if (f == NULL) return;
    if (fseek(f, 0, SEEK_END) != 0 || (n = ftell(f)) < 0 || n > (1 << 20) || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return;
    }
    data = (char *)malloc((size_t)n + 1);
    if (data == NULL) {
        fclose(f);
        return;
    }
    if (fread(data, 1, (size_t)n, f) != (size_t)n) {
        free(data);
        fclose(f);
        return;
    }
    fclose(f);
    data[n] = '\0';
    root = cJSON_Parse(data);
    free(data);
    if (root != NULL) {
        const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "state_dir");
        if (cJSON_IsString(v) && v->valuestring != NULL && v->valuestring[0] != '\0') dm_expand(v->valuestring, out, cap);
        cJSON_Delete(root);
    }
}

static void dm_put_u16(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)(v & 255u);
    p[1] = (unsigned char)((v >> 8) & 255u);
}

static void dm_put_u32(unsigned char *p, unsigned long v)
{
    p[0] = (unsigned char)(v & 255u);
    p[1] = (unsigned char)((v >> 8) & 255u);
    p[2] = (unsigned char)((v >> 16) & 255u);
    p[3] = (unsigned char)((v >> 24) & 255u);
}

static int dm_screenshot(const char *path, int width, int height)
{
    unsigned char header[54];
    size_t row_bytes = ((size_t)width * 3 + 3) & ~(size_t)3;
    uint8_t *rgba = (uint8_t *)malloc((size_t)width * ((size_t)height + 1u) * 4u);
    unsigned char *row = (unsigned char *)calloc(row_bytes, 1);
    FILE *f;
    int y;
    int rc = 0;
    if (rgba == NULL || row == NULL || vw_gl_read_rgba(width, height, rgba) != 0) {
        free(rgba);
        free(row);
        return -1;
    }
    f = fopen(path, "wb");
    if (f == NULL) {
        free(rgba);
        free(row);
        return -1;
    }
    memset(header, 0, sizeof(header));
    header[0] = 'B';
    header[1] = 'M';
    dm_put_u32(header + 2, (unsigned long)(sizeof(header) + row_bytes * (size_t)height));
    dm_put_u32(header + 10, sizeof(header));
    dm_put_u32(header + 14, 40);
    dm_put_u32(header + 18, (unsigned long)width);
    dm_put_u32(header + 22, (unsigned long)height);
    dm_put_u16(header + 26, 1);
    dm_put_u16(header + 28, 24);
    dm_put_u32(header + 34, (unsigned long)(row_bytes * (size_t)height));
    if (fwrite(header, 1, sizeof(header), f) != sizeof(header)) rc = -1;
    for (y = height - 1; y >= 0 && rc == 0; --y) {
        const uint8_t *src = rgba + (size_t)y * (size_t)width * 4u;
        int x;
        for (x = 0; x < width; ++x) {
            row[x * 3 + 0] = src[x * 4 + 2];
            row[x * 3 + 1] = src[x * 4 + 1];
            row[x * 3 + 2] = src[x * 4 + 0];
        }
        if (fwrite(row, 1, row_bytes, f) != row_bytes) rc = -1;
    }
    if (fclose(f) != 0) rc = -1;
    free(rgba);
    free(row);
    return rc;
}

static void dm_poll(ds_app *app)
{
    char err[512];
    int rc;
    /* faster while a command waits for its answer */
    uint64_t every = app->pending_count > 0 ? DM_POLL_PENDING_MS : DM_POLL_MS;
    if (app->frame_ms - app->last_poll_ms < every && app->last_poll_ms != 0) return;
    app->last_poll_ms = app->frame_ms;
    rc = ds_state_load(app->snap, app->state_dir, err, sizeof(err));
    if (rc == 0) {
        int i;
        int newest = 0;
        for (i = 0; i < app->snap->alert_count; ++i) {
            const ds_alert *a = &app->snap->alerts[i];
            if (a->id > newest) newest = a->id;
            if (app->seen_generation != 0 && a->id > app->last_alert_id && !a->acknowledged && a->level == 4 && app->tone) {
                (void)vw_platform_beep();
            }
        }
        if (app->seen_generation == 0 || newest > app->last_alert_id) app->last_alert_id = newest;
        app->seen_generation = app->snap->generation;
        ds_pending_resolve(app);
    }
    ds_pending_age(app);
}

/* Whether the next frame should come at once (something moves or waits
 * for an answer) or the loop may sleep until input or the next poll. */
static bool dm_lively(ds_app *app, const vw_input *in)
{
    int i;
    if (in->events || in->mouse_down || in->middle_down || in->right_down) return true;
    if (app->canvas.moving || app->pending_count > 0 || ds_editor_focus(app)) return true;
    if (app->notice[0] != '\0' && app->frame_ms < app->notice_until_ms + 200u) return true;
    for (i = 0; i < app->snap->alert_count; ++i) {
        if (app->snap->alerts[i].level == 4 && !app->snap->alerts[i].acknowledged) return true; /* the pulse */
    }
    return false;
}

int main(int argc, char **argv)
{
    static ds_app app;
    static ds_snapshot snap;
    dm_options o;
    vw_window_options wo;
    vw_input input;
    char err[512];
    bool overview = false;
    vw_view view;
    int frames = 0;
    int rc = 0;
    if (dm_parse(argc, argv, &o) != 0) {
        dm_usage(stderr);
        return 2;
    }
    dm_state_dir(&o, app.state_dir, sizeof(app.state_dir));
    app.snap = &snap;
    app.tone = o.tone && o.frames == 0;
    app.headless = o.frames > 0;
    memset(&wo, 0, sizeof(wo));
    wo.title = "dense-dragonslayer " DS_VERSION_STRING;
    wo.width = o.width;
    wo.height = o.height;
    wo.gles = o.gles;
    wo.hidden = o.hidden;
    wo.vsync = o.vsync;
    wo.fullscreen = o.fullscreen;
    if (vw_platform_open(&wo, err, sizeof(err)) != 0) {
        fprintf(stderr, "dense-dragonslayer: %s\n", err);
        return 1;
    }
    if (vw_gl_init(vw_platform_gl_proc, wo.gles, err, sizeof(err)) != 0) {
        fprintf(stderr, "dense-dragonslayer: %s\n", err);
        vw_platform_close();
        return 1;
    }
    app.ui_scale = 1.0f;
    app.hud_scale = 1.0f;
    view = dm_view_named(o.view, &overview);
    /* the agents plate's tabs by name: --view webchats, --view local */
    if (o.view != NULL && strcmp(o.view, "webchats") == 0) app.agents_tab = 1;
    if (o.view != NULL && strcmp(o.view, "local") == 0) app.agents_tab = 2;
    app.canvas.instant = o.frames > 0;
    vw_editor_set(&app.add_id, "");
    vw_editor_set(&app.chat_model, "");
    vw_editor_set(&app.log_query, "");
    vw_editor_set(&app.session_prompts, "");
    app.log_follow = true;
    app.setup_hover = -1;
    app.setup_autofly = o.view == NULL && !o.camera_given && o.frames == 0;
    {
        int k;
        for (k = 0; k < DS_SETUP_FIELDS_MAX; ++k) vw_editor_set(&app.setup_edit[k], "");
    }
    vw_editor_set(&app.hf_repo, "");
    vw_editor_set(&app.pull_id, "");
    vw_editor_set(&app.pull_ctx, "16384");
    app.pull_roles[1] = true; /* a new local model starts as an executor */
    vw_editor_set(&app.add_model, "");
    vw_editor_set(&app.add_url, "");
    vw_editor_set(&app.add_key, "");
    vw_editor_set(&app.note, "");
    vw_editor_set(&app.relay_answer, "");
    if (o.camera_given) {
        app.canvas.cam.x = o.cam_x;
        app.canvas.cam.y = o.cam_y;
        app.canvas.cam.zoom = o.cam_zoom;
        app.canvas.restored = true;
        ds_scene_init(&app, view, false);
    } else if (o.view == NULL && o.frames == 0) {
        double x, y, z;
        char cerr[256];
        if (vw_camera_load(&x, &y, &z, cerr, sizeof(cerr)) == 1 && vw_canvas_camera_valid(x, y, z)) {
            app.canvas.cam.x = x;
            app.canvas.cam.y = y;
            app.canvas.cam.zoom = z;
            app.canvas.restored = true;
            ds_scene_init(&app, view, false);
        } else {
            ds_scene_init(&app, view, true);
        }
    } else {
        ds_scene_init(&app, view, !overview);
    }
    memset(&input, 0, sizeof(input));
    while (!app.quit) {
        bool last = false;
        app.frame_ms = vw_platform_ms();
        vw_platform_poll(&input);
        if (o.font == 2) {
            app.ui_scale = 1.5f;
            app.hud_scale = 1.5f;
        } else if (o.font == 0 && input.pixel_ratio >= DM_HIGH_DENSITY) {
            app.ui_scale = 1.0f;
            app.hud_scale = input.pixel_ratio;
        } else {
            app.ui_scale = 1.0f;
            app.hud_scale = 1.0f;
        }
        dm_poll(&app);
        vw_ui_begin(&app.ui, &input, app.ui_scale);
        if (input.width > 0 && input.height > 0) ds_scene_input(&app, &input);
        if (input.quit || (input.pressed[VW_KEY_Q] && !app.canvas.entered && !ds_editor_focus(&app))) app.quit = true;
        if (input.pressed[VW_KEY_ESCAPE] && app.log_window_open) {
            /* Esc closes the floating event window first */
            app.log_window_open = false;
        } else if (input.pressed[VW_KEY_ESCAPE] && app.canvas.entered && !ds_editor_focus(&app)) {
            app.canvas.entered = false;
        } else {
            (void)ds_scene_keys(&app, &input);
        }
        if (input.width > 0 && input.height > 0) {
            ds_draw_frame(&app, &input);
            frames++;
        }
        if (o.frames > 0 && frames >= o.frames) last = true;
        if (last && o.screenshot != NULL && input.width > 0) {
            if (dm_screenshot(o.screenshot, input.width, input.height) != 0) {
                fprintf(stderr, "dense-dragonslayer: cannot write %s\n", o.screenshot);
                rc = 1;
            }
        }
        vw_platform_swap();
        if (last) app.quit = true;
        if (o.frames == 0 && !dm_lively(&app, &input)) {
            /* idle: about four frames a second, woken at once by input */
            if (app.lively_frames > 0) app.lively_frames--;
            else vw_platform_wait(DM_IDLE_WAIT_MS);
        } else {
            app.lively_frames = DM_LIVELY_FRAMES;
            if (!o.vsync) vw_platform_delay(DM_IDLE_DELAY_MS);
        }
    }
    if (o.frames == 0) {
        char cerr[256];
        (void)vw_camera_save(app.canvas.cam.x, app.canvas.cam.y, app.canvas.cam.zoom, cerr, sizeof(cerr));
    }
    vw_editor_free(&app.add_id);
    vw_editor_free(&app.add_model);
    vw_editor_free(&app.add_url);
    vw_editor_free(&app.add_key);
    vw_editor_free(&app.note);
    vw_editor_free(&app.relay_answer);
    vw_editor_free(&app.chat_model);
    vw_editor_free(&app.log_query);
    {
        int k;
        for (k = 0; k < DS_SETUP_FIELDS_MAX; ++k) vw_editor_free(&app.setup_edit[k]);
    }
    vw_editor_free(&app.session_prompts);
    vw_editor_free(&app.hf_repo);
    vw_editor_free(&app.pull_id);
    vw_editor_free(&app.pull_ctx);
    ds_state_free(&snap);
    vw_gl_shutdown();
    vw_platform_close();
    return rc;
}
