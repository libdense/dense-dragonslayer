/* dense-dragonslayer - the plates: what each one draws from the snapshot
 * and which commands its controls send. Diagram plates draw in world
 * units; application plates in their local content area. */
#include "ds_app.h"

#include "../view/view_gl.h"
#include "../view/view_platform.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <regex.h>
#include <string.h>

#define DP_EDIT_ADD_ID 1
#define DP_EDIT_ADD_MODEL 2
#define DP_EDIT_ADD_URL 3
#define DP_EDIT_ADD_KEY 4
#define DP_EDIT_NOTE 5
#define DP_EDIT_RELAY 6
#define DP_EDIT_CHAT_MODEL 7
#define DP_EDIT_HF_REPO 8
#define DP_EDIT_PULL_ID 9
#define DP_EDIT_PULL_CTX 10
#define DP_EDIT_LOG 11
#define DP_EDIT_SESSION 12
#define DP_EDIT_SETUP 40 /* DP_EDIT_SETUP + i: the editor of Setup field i */

static const char *const dp_providers[] = {"ollama", "openai", "anthropic", "browser", "relay"};
static const char *const dp_reasons[] = {"other", "out_of_time", "missing_lemma", "hypothesis_too_weak", "statement_seems_false",
                                         "does_not_elaborate", "reduced"};

vw_color ds_status_color(const char *status)
{
    if (status == NULL) return vw_pal.chord;
    if (strcmp(status, "test exited 0") == 0 || strcmp(status, "helper checked") == 0 || strcmp(status, "candidate checked") == 0) return vw_pal.moss;
    if (strcmp(status, "draft changed") == 0) return vw_pal.sage;
    if (strcmp(status, "draft unchanged") == 0 || strcmp(status, "missing artifact") == 0) return vw_pal.umber;
    if (strstr(status, "failed") != NULL || strstr(status, "rejected") != NULL) return vw_pal.rust;
    return vw_pal.chord;
}

vw_color ds_mode_color(const char *mode)
{
    if (mode == NULL) return vw_pal.chord;
    if (strcmp(mode, "working") == 0 || strcmp(mode, "checked") == 0 || strcmp(mode, "pushed") == 0) return vw_pal.moss;
    if (strcmp(mode, "checking") == 0 || strcmp(mode, "verifying") == 0) return vw_pal.sage;
    if (strcmp(mode, "error") == 0 || strcmp(mode, "stopped") == 0) return vw_pal.rust;
    if (strcmp(mode, "waiting") == 0 || strcmp(mode, "paused") == 0) return vw_pal.umber;
    return vw_pal.chord;
}

static void dp_clock(char *out, size_t cap, int seconds)
{
    if (seconds < 0) seconds = 0;
    if (seconds >= 3600) (void)snprintf(out, cap, "%dh%02dm", seconds / 3600, (seconds % 3600) / 60);
    else (void)snprintf(out, cap, "%02d:%02d", seconds / 60, seconds % 60);
}

static float dp_label_value(vw_ui *ui, float x, float y, float lw, float w, const char *label, const char *value, vw_color c)
{
    (void)vw_ui_caps(x, y + 2.0f, lw, label, ui->label, vw_pal.chord);
    (void)vw_ui_text(ui, x + lw, y, w - lw, value, c);
    return y + ui->line + 2.0f;
}

/* ---------------------------------------------------------------------- */
/* Editors                                                                 */
/* ---------------------------------------------------------------------- */

bool ds_editor_focus(ds_app *app)
{
    return app->focus_editor != 0;
}

static vw_editor *dp_editor(ds_app *app, int id)
{
    switch (id) {
    case DP_EDIT_ADD_ID: return &app->add_id;
    case DP_EDIT_ADD_MODEL: return &app->add_model;
    case DP_EDIT_ADD_URL: return &app->add_url;
    case DP_EDIT_ADD_KEY: return &app->add_key;
    case DP_EDIT_NOTE: return &app->note;
    case DP_EDIT_RELAY: return &app->relay_answer;
    case DP_EDIT_CHAT_MODEL: return &app->chat_model;
    case DP_EDIT_HF_REPO: return &app->hf_repo;
    case DP_EDIT_PULL_ID: return &app->pull_id;
    case DP_EDIT_PULL_CTX: return &app->pull_ctx;
    case DP_EDIT_LOG: return &app->log_query;
    case DP_EDIT_SESSION: return &app->session_prompts;
    default:
        if (id >= DP_EDIT_SETUP && id < DP_EDIT_SETUP + DS_SETUP_FIELDS_MAX) return &app->setup_edit[id - DP_EDIT_SETUP];
        return NULL;
    }
}

static void dp_focus(ds_app *app, int id)
{
    if (app->focus_editor == id) return;
    app->focus_editor = id;
    vw_platform_text_input(id != 0);
}

/* An editor box; takes the keyboard when clicked. */
static void dp_edit_box(ds_app *app, int id, vw_rect box, bool multiline)
{
    vw_ui *ui = &app->ui;
    vw_editor *e = dp_editor(app, id);
    bool focused = app->focus_editor == id;
    if (e == NULL) return;
    e->multiline = multiline;
    if (ui->input != NULL && ui->input->clicked) {
        bool inside = vw_ui_hover(ui, box);
        if (inside && !focused) dp_focus(app, id);
        else if (!inside && focused) dp_focus(app, 0);
        focused = app->focus_editor == id;
    }
    if (focused && ui->input != NULL) {
        if (ui->input->pressed[VW_KEY_ESCAPE]) dp_focus(app, 0);
        else (void)vw_editor_input(e, ui->input);
    }
    vw_editor_draw(e, ui, box, app->focus_editor == id);
}

static const char *dp_edit_text(const vw_editor *e)
{
    return e->text != NULL ? e->text : "";
}

/* ---------------------------------------------------------------------- */
/* Cover lines                                                             */
/* ---------------------------------------------------------------------- */

void ds_plate_cover_line(ds_app *app, int plate, char *out, size_t cap)
{
    const ds_snapshot *s = app->snap;
    switch (vw_plates[plate].view) {
    case VW_VIEW_ROUNDS: (void)snprintf(out, cap, "%d rounds", s->rounds_total); break;
    case VW_VIEW_ARTIFACT: (void)snprintf(out, cap, s->selected.present ? "round %d" : "select a round", s->selected.number); break;
    case VW_VIEW_AGENTS: (void)snprintf(out, cap, "%d models", s->agent_count); break;
    case VW_VIEW_CONTROLS: (void)snprintf(out, cap, "%s", s->running ? "running" : "paused"); break;
    case VW_VIEW_RELAY: (void)snprintf(out, cap, s->relay.pending ? "a request waits for an answer" : "no request pending"); break;
    case VW_VIEW_SETUP: {
        int bad = 0;
        int i;
        for (i = 0; i < s->setup.check_count; ++i) bad += strcmp(s->setup.checks[i].state, "bad") == 0;
        if (!s->setup.present || !s->setup.checked) (void)snprintf(out, cap, "checking");
        else if (s->setup.ready) (void)snprintf(out, cap, "ready");
        else (void)snprintf(out, cap, "%d to do", bad > 0 ? bad : 1);
        break;
    }
    default: (void)snprintf(out, cap, "%s", s->mode); break;
    }
}

/* ---------------------------------------------------------------------- */
/* The step                                                                */
/* ---------------------------------------------------------------------- */

void ds_plate_step(ds_app *app, const vw_input *in)
{
    const ds_snapshot *s = app->snap;
    const ds_step *st = &s->step;
    vw_font h1 = vw_font_make(VW_FACE_SERIF_BOLD, 34.0f, 2.0f);
    vw_font body = vw_font_make(VW_FACE_SERIF, 18.0f, 0.0f);
    vw_font italic = vw_font_make(VW_FACE_SERIF_ITALIC, 18.0f, 0.0f);
    vw_font mono = vw_font_make(VW_FACE_MONO, 15.0f, 0.0f);
    vw_font small = vw_font_make(VW_FACE_MONO, 12.5f, 0.0f);
    vw_font label = vw_font_make(VW_FACE_SERIF_BOLD, 13.0f, 1.5f);
    float x = 40.0f;
    float y = 90.0f;
    float left_w = 1340.0f;
    float rx = 1440.0f;
    float rw = 920.0f;
    char text[600];
    (void)in;
    if (!st->held) {
        (void)vw_gl_text(x, y, s->loaded ? "NO STEP HELD" : "NO WORKER", h1, vw_pal.ink);
        y += 60.0f;
        if (!s->loaded) {
            (void)snprintf(text, sizeof(text), "No snapshot in %.400s. Start the worker: python3 -m dragonslayer run --config config/dragonslayer.json", app->state_dir);
            y = dw_wrap(x, y, left_w + rw, text, italic, vw_pal.rust, 4.0f) + 20.0f;
            return;
        }
        (void)snprintf(text, sizeof(text), "%s", s->status);
        y = dw_wrap(x, y, left_w, text, italic, vw_pal.chord, 4.0f) + 24.0f;
        y = dw_group_heading_font(x, y, left_w, "WHAT HAPPENS WHEN YOU PRESS RUN OR TAKE STEP", label);
        y = dw_wrap(x, y, left_w,
                    "The worker asks https://pequalnp.com/desk/next for one step, writes its skeleton with the exact statement, builds the "
                    "project modules it imports, and then runs rounds: the planner picks an experiment (a Python trial, a Lean helper or an "
                    "edit of the candidate), the executor writes it in the sandboxed workspace, and the host checks what it established. "
                    "A candidate that Lean accepts goes through the project's own checker and the verifier models before it is announced "
                    "here as checked; the push to the fork and the pull request are yours to trigger.",
                    body, vw_pal.ink, 5.0f) + 24.0f;
        y = dw_group_heading_font(x, y, left_w, "THE HOST", label);
        (void)snprintf(text, sizeof(text), "Lean: %s", s->preflight_lean ? s->preflight_lean_detail : "NOT USABLE; see the events");
        (void)vw_gl_text(x, y, text, mono, s->preflight_lean ? vw_pal.ink : vw_pal.rust);
        y += 24.0f;
        (void)snprintf(text, sizeof(text), "Sandbox: %s", s->preflight_sandbox);
        (void)vw_gl_text(x, y, text, mono, vw_pal.ink);
        y += 24.0f;
        (void)snprintf(text, sizeof(text), "Scheduler: %s", s->preflight_sched);
        (void)vw_gl_text(x, y, text, mono, vw_pal.ink);
        y += 24.0f;
        (void)snprintf(text, sizeof(text), "git %s / gh %s / node %s (the project's checker runs locally when node is installed)",
                       s->preflight_git ? "yes" : "NO", s->preflight_gh ? "yes" : "NO", s->preflight_node ? "yes" : "no");
        (void)vw_gl_text(x, y, text, mono, vw_pal.ink);
        y += 24.0f;
        (void)snprintf(text, sizeof(text), "Handle %s / fork %s / upstream %s", s->handle, s->fork, s->upstream);
        (void)vw_gl_text(x, y, text, mono, vw_pal.chord);
        y += 24.0f;
        (void)snprintf(text, sizeof(text), "Checkout %s", s->repo);
        (void)vw_gl_text(x, y, text, mono, vw_pal.chord);
        (void)vw_gl_text(rx, 90.0f, "TOTALS SO FAR", label, vw_pal.chord);
        (void)snprintf(text, sizeof(text), "%ld steps taken / %ld rounds / %ld proofs checked / %ld pushed / %ld released",
                       s->metrics.steps_taken, s->metrics.rounds_total, s->metrics.proofs_checked, s->metrics.proofs_pushed, s->metrics.steps_released);
        (void)dw_wrap(rx, 118.0f, rw, text, body, vw_pal.ink, 4.0f);
        return;
    }
    (void)snprintf(text, sizeof(text), "%s", st->id);
    x += vw_gl_text(x, y, text, h1, vw_pal.ink) + 16.0f;
    if (st->hard) x += vw_ui_tag(&app->ui, x, y + 10.0f, "HARD", vw_pal.rust, vw_pal.paper) + 8.0f;
    x += vw_ui_tag(&app->ui, x, y + 10.0f, st->state, strcmp(st->state, "checked") == 0 || strcmp(st->state, "pushed") == 0 ? vw_pal.moss : vw_pal.sage, vw_pal.paper) + 8.0f;
    (void)vw_gl_text(x, y + 8.0f, st->title, italic, vw_pal.chord);
    x = 40.0f;
    y += 54.0f;
    {
        char lease[24];
        char total[24];
        vw_rect pb = {x, y + 4.0f, 240.0f, 12.0f};
        dp_clock(lease, sizeof(lease), st->lease_seconds_left);
        dp_clock(total, sizeof(total), st->total_seconds_left);
        vw_ui_bar(pb, st->lease_seconds_left / 1200.0, st->lease_seconds_left < 300 ? vw_pal.rust : vw_pal.moss, vw_pal.glow);
        (void)snprintf(text, sizeof(text), "lease %s left (renewed every 10 minutes, last %s), %s of the six hours left, %d rounds, %d candidate checks",
                       lease, st->last_beat[0] ? st->last_beat + 11 : "never", total, st->rounds, st->candidate_checks);
        (void)vw_gl_text(x + pb.w + 12.0f, y, text, body, vw_pal.ink);
        y += 34.0f;
    }
    y = dw_group_heading_font(x, y, left_w, "THE STATEMENT TO PROVE, EXACTLY", label);
    (void)snprintf(text, sizeof(text), "theorem %s :", st->module);
    (void)vw_gl_text(x, y, text, mono, vw_pal.chord);
    y += 22.0f;
    y = dw_wrap(x + 20.0f, y, left_w - 20.0f, st->statement != NULL ? st->statement : "", mono, vw_pal.ink, 3.0f) + 8.0f;
    (void)snprintf(text, sizeof(text), "file %s / imports Mathlib %s", st->file, st->imports);
    (void)vw_gl_text(x, y, text, small, vw_pal.chord);
    y += 26.0f;
    if (st->unlocks[0] != '\0') {
        y = dw_group_heading_font(x, y, left_w, "WHY THE ATTACK NEEDS IT", label);
        y = dw_wrap(x, y, left_w, st->unlocks, body, vw_pal.ink, 4.0f) + 10.0f;
    }
    if (st->context != NULL && st->context[0] != '\0') {
        y = dw_group_heading_font(x, y, left_w, "KNOWN", label);
        y = dw_wrap(x, y, left_w, st->context, body, vw_pal.ink, 4.0f) + 10.0f;
    }
    if (st->sketch != NULL && st->sketch[0] != '\0' && y < 900.0f) {
        y = dw_group_heading_font(x, y, left_w, "SKETCH FROM A FLEET THINKER", label);
        y = dw_wrap(x, y, left_w, st->sketch, body, vw_pal.ink, 4.0f) + 10.0f;
    }
    if (st->refutation != NULL && st->refutation[0] != '\0' && y < 950.0f) {
        y = dw_group_heading_font(x, y, left_w, "WHAT A COUNTEREXAMPLE WOULD LOOK LIKE", label);
        y = dw_wrap(x, y, left_w, st->refutation, body, vw_pal.ink, 4.0f) + 10.0f;
    }
    if (st->dead != NULL && st->dead[0] != '\0' && y < 1000.0f) {
        y = dw_group_heading_font(x, y, left_w, "FAILED BEFORE (THE DESK'S DEAD ENDS)", label);
        y = dw_wrap(x, y, left_w, st->dead, italic, vw_pal.chord, 4.0f);
    }
    /* the right column: the draft and the last feedback */
    y = 144.0f;
    y = dw_group_heading_font(rx, y, rw, "THE DRAFT (Candidate.lean)", label);
    {
        const char *src = st->candidate != NULL ? st->candidate : "";
        int lines = 0;
        const char *p = src;
        vw_gl_clip((vw_rect){rx, y, rw, 560.0f});
        while (*p != '\0' && lines < 36) {
            const char *nl = strchr(p, '\n');
            size_t n = nl != NULL ? (size_t)(nl - p) : strlen(p);
            if (n > 110) n = 110;
            {
                const char *hit = strstr(p, "sorry");
                bool bad = hit != NULL && (nl == NULL || hit < nl);
                (void)vw_gl_text_n(rx, y, p, n, small, bad ? vw_pal.rust : vw_pal.ink);
            }
            y += 15.5f;
            lines++;
            if (nl == NULL) break;
            p = nl + 1;
        }
        vw_gl_unclip();
        if (*p != '\0') (void)vw_gl_text(rx, y, "...", small, vw_pal.chord);
        y += 24.0f;
    }
    y = dw_group_heading_font(rx, y, rw, "THE LAST CANDIDATE CHECK", label);
    (void)dw_wrap(rx, y, rw, st->feedback != NULL && st->feedback[0] != '\0' ? st->feedback : "none yet", small,
                  strncmp(st->feedback != NULL ? st->feedback : "", "candidate checked", 17) == 0 ? vw_pal.moss : vw_pal.ink, 2.0f);
}

/* ---------------------------------------------------------------------- */
/* The pipeline                                                            */
/* ---------------------------------------------------------------------- */

static void dp_arrow(float x0, float x1, float y)
{
    vw_gl_line(x0, y, x1 - 10.0f, y, 2.0f, vw_pal.ink);
    vw_gl_triangle(x1 - 12.0f, y - 7.0f, x1, y, x1 - 12.0f, y + 7.0f, vw_pal.ink);
}

static int dp_stage_of(const ds_snapshot *s)
{
    if (!s->step.held) return -1;
    if (strcmp(s->step.state, "checked") == 0 || strcmp(s->step.state, "pushed") == 0) return 4;
    if (strcmp(s->mode, "verifying") == 0) return 3;
    if (strcmp(s->mode, "checking") == 0) return 2;
    if (strncmp(s->activity, "planning", 8) == 0) return 0;
    if (s->round.active) return 1;
    return 0;
}

static void dp_role_models(const ds_snapshot *s, const char *role, char *out, size_t cap)
{
    int i;
    out[0] = '\0';
    for (i = 0; i < s->agent_count; ++i) {
        const ds_agent *a = &s->agents[i];
        if (!a->enabled || strstr(a->roles, role) == NULL) continue;
        if (out[0] != '\0') strncat(out, ", ", cap - strlen(out) - 1);
        strncat(out, a->id, cap - strlen(out) - 1);
        if (!a->available) strncat(out, " (unavailable)", cap - strlen(out) - 1);
    }
    if (out[0] == '\0') (void)snprintf(out, cap, "none enabled");
}

void ds_plate_pipeline(ds_app *app, const vw_input *in)
{
    static const char *const names[5] = {"PLAN", "EXECUTE", "CHECK", "VERIFY", "PUBLISH"};
    static const char *const help[5] = {
        "the planner model reads the step, the draft, the last feedback, the notes and the recent rounds and chooses a Python trial, a Lean helper or a candidate edit",
        "the executor model writes the artifact through write / read / shell / lean actions; shell and python run offline under Landlock in the job workspace",
        "deterministic: a trial is rerun alone in a fresh sandbox; a helper is compiled and its axioms audited; a changed candidate is built with the exact statement and audited",
        "a candidate Lean accepted is run through the project's own checker (tools/check-lean.mjs) and read by the verifier models (remote API, web chat relay, or local)",
        "a checked proof is announced; you push the one-file branch to the fork, open the pull request by hand, and mark it submitted; the zip is in the archive",
    };
    const ds_snapshot *s = app->snap;
    const ds_metrics *m = &s->metrics;
    vw_font title = vw_font_make(VW_FACE_SERIF_BOLD, 22.0f, 2.5f);
    vw_font body = vw_font_make(VW_FACE_SERIF, 15.5f, 0.0f);
    vw_font label = vw_font_make(VW_FACE_SERIF_BOLD, 12.5f, 1.4f);
    vw_font mono = vw_font_make(VW_FACE_MONO, 14.0f, 0.0f);
    float base_y = 0.0f;
    float x0 = 60.0f;
    float bw = 420.0f;
    float gap = 50.0f;
    float by = base_y + 110.0f;
    float bh = 300.0f;
    int active = dp_stage_of(s);
    int i;
    char text[400];
    (void)in;
    for (i = 0; i < 5; ++i) {
        float bx = x0 + (float)i * (bw + gap);
        vw_rect box = {bx, by, bw, bh};
        bool on = i == active;
        float y;
        vw_gl_rect(box, on ? vw_alpha(vw_pal.sage, 0.22f) : vw_pal.glow);
        vw_gl_frame(box, on ? 3.0f : 1.4f, on ? vw_pal.moss : vw_pal.ink);
        (void)vw_gl_text(bx + 18.0f, by + 14.0f, names[i], title, vw_pal.ink);
        y = dw_wrap(bx + 18.0f, by + 50.0f, bw - 36.0f, help[i], body, vw_pal.ink, 3.0f) + 10.0f;
        vw_gl_rect((vw_rect){bx + 18.0f, y, bw - 36.0f, 1.0f}, vw_pal.faint);
        y += 8.0f;
        switch (i) {
        case 0:
            dp_role_models(s, "planner", text, sizeof(text));
            y = dw_wrap(bx + 18.0f, y, bw - 36.0f, text, mono, vw_pal.chord, 2.0f);
            (void)snprintf(text, sizeof(text), "%d plans this step", s->step.held ? s->step.rounds + (s->round.active ? 1 : 0) : 0);
            (void)vw_gl_text(bx + 18.0f, y + 4.0f, text, mono, vw_pal.ink);
            break;
        case 1:
            dp_role_models(s, "executor", text, sizeof(text));
            y = dw_wrap(bx + 18.0f, y, bw - 36.0f, text, mono, vw_pal.chord, 2.0f);
            if (s->round.active) {
                (void)snprintf(text, sizeof(text), "round %d %s -> %s", s->round.number, s->round.mode, s->round.artifact);
                (void)vw_gl_text(bx + 18.0f, y + 4.0f, text, mono, vw_pal.ink);
            }
            break;
        case 2:
            (void)snprintf(text, sizeof(text), "trials %d pass / %d fail", m->count_python_pass, m->count_python_fail);
            (void)vw_gl_text(bx + 18.0f, y, text, mono, vw_pal.ink);
            (void)snprintf(text, sizeof(text), "helpers %d checked / %d failed", m->count_helper_pass, m->count_helper_fail);
            (void)vw_gl_text(bx + 18.0f, y + 20.0f, text, mono, vw_pal.ink);
            (void)snprintf(text, sizeof(text), "candidate drafts %d changed / %d unchanged", m->count_cand_changed, m->count_cand_unchanged);
            (void)vw_gl_text(bx + 18.0f, y + 40.0f, text, mono, vw_pal.ink);
            (void)snprintf(text, sizeof(text), "Lean checks p50 %.0f s / p95 %.0f s / p99 %.0f s (%d)", m->check_p50, m->check_p95, m->check_p99, m->checks);
            (void)vw_gl_text(bx + 18.0f, y + 60.0f, text, mono, vw_pal.chord);
            break;
        case 3:
            dp_role_models(s, "verifier", text, sizeof(text));
            y = dw_wrap(bx + 18.0f, y, bw - 36.0f, text, mono, vw_pal.chord, 2.0f) + 4.0f;
            if (s->verification.present) {
                int k;
                (void)snprintf(text, sizeof(text), "%s: local %s; project checker %s", s->verification.accepted ? "ACCEPTED" : "NOT ACCEPTED",
                               s->verification.local_status, s->verification.upstream_ran ? (s->verification.upstream_passed ? "accepted" : "refused") : "skipped");
                y = dw_wrap(bx + 18.0f, y, bw - 36.0f, text, mono, s->verification.accepted ? vw_pal.moss : vw_pal.rust, 2.0f);
                for (k = 0; k < s->verification.verdict_count && k < 4; ++k) {
                    (void)snprintf(text, sizeof(text), "%s: %s", s->verification.verdicts[k].model, s->verification.verdicts[k].verdict);
                    (void)vw_gl_text(bx + 18.0f, y + 2.0f, text, mono, strcmp(s->verification.verdicts[k].verdict, "pass") == 0 ? vw_pal.moss : vw_pal.umber);
                    y += 18.0f;
                }
            }
            break;
        default:
            if (s->publish.branch[0] != '\0' && s->step.held) {
                (void)snprintf(text, sizeof(text), "branch %s", s->publish.branch);
                (void)vw_gl_text(bx + 18.0f, y, text, mono, vw_pal.ink);
                (void)snprintf(text, sizeof(text), "commit %.12s %s", s->publish.commit[0] ? s->publish.commit : "(none)",
                               s->publish.pushed_at[0] ? "pushed" : "not pushed");
                (void)vw_gl_text(bx + 18.0f, y + 20.0f, text, mono, s->publish.pushed_at[0] ? vw_pal.moss : vw_pal.ink);
                (void)snprintf(text, sizeof(text), "%s", s->publish.submitted_at[0] ? "submitted to the desk" : "pull request: yours to open (Controls)");
                (void)vw_gl_text(bx + 18.0f, y + 40.0f, text, mono, vw_pal.chord);
            }
            (void)snprintf(text, sizeof(text), "proofs checked %ld / pushed %ld", m->proofs_checked, m->proofs_pushed);
            (void)vw_gl_text(bx + 18.0f, y + 64.0f, text, mono, vw_pal.chord);
            break;
        }
        if (i < 4) dp_arrow(bx + bw + 6.0f, bx + bw + gap - 6.0f, by + bh / 2.0f);
    }
    /* the current round under the boxes */
    {
        float y = by + bh + 40.0f;
        (void)vw_gl_text(x0, y, "THE CURRENT ROUND", label, vw_pal.chord);
        y += 22.0f;
        if (s->round.active) {
            char clock[24];
            dp_clock(clock, sizeof(clock), s->round.elapsed_s);
            (void)snprintf(text, sizeof(text), "round %d, %s, %s running / objective: %s", s->round.number, s->round.mode, clock, s->round.objective);
            y = dw_wrap(x0, y, 2280.0f, text, body, vw_pal.ink, 3.0f) + 4.0f;
            (void)snprintf(text, sizeof(text), "the check it must pass: %s", s->round.check);
            y = dw_wrap(x0, y, 2280.0f, text, body, vw_pal.chord, 3.0f);
        } else {
            (void)vw_gl_text(x0, y, s->step.held ? (s->running ? "between rounds" : "paused") : "no step held", body, vw_pal.chord);
            y += 24.0f;
        }
    }
}

/* ---------------------------------------------------------------------- */
/* The metrics                                                             */
/* ---------------------------------------------------------------------- */

void ds_plate_metrics(ds_app *app, const vw_input *in)
{
    const ds_snapshot *s = app->snap;
    const ds_metrics *m = &s->metrics;
    vw_font label = vw_font_make(VW_FACE_SERIF_BOLD, 13.0f, 1.5f);
    vw_font mono = vw_font_make(VW_FACE_MONO, 15.0f, 0.0f);
    vw_font body = vw_font_make(VW_FACE_SERIF, 17.0f, 0.0f);
    float base_y = 0.0f;
    float x = 60.0f;
    float y = base_y + 90.0f;
    float col2 = 1300.0f;
    char text[400];
    char clock[24];
    int i;
    (void)in;
    y = dw_group_heading_font(x, y, 1160.0f, "ROUNDS AND CHECKS (SECONDS, THIS SESSION)", label);
    (void)vw_gl_text(x, y, "measure            p50      p95      p99    n", mono, vw_pal.chord);
    y += 22.0f;
    (void)snprintf(text, sizeof(text), "round            %6.0f   %6.0f   %6.0f  %4d", m->round_p50, m->round_p95, m->round_p99, m->session_rounds);
    (void)vw_gl_text(x, y, text, mono, vw_pal.ink);
    y += 22.0f;
    (void)snprintf(text, sizeof(text), "lean check       %6.0f   %6.0f   %6.0f  %4d", m->check_p50, m->check_p95, m->check_p99, m->checks);
    (void)vw_gl_text(x, y, text, mono, vw_pal.ink);
    y += 30.0f;
    dp_clock(clock, sizeof(clock), m->uptime_s);
    (void)snprintf(text, sizeof(text), "%.1f rounds per hour over %s of uptime; this step: trials %d/%d, helpers %d/%d, drafts %d changed, %d unchanged, %d other",
                   m->rounds_per_hour, clock, m->count_python_pass, m->count_python_pass + m->count_python_fail, m->count_helper_pass,
                   m->count_helper_pass + m->count_helper_fail, m->count_cand_changed, m->count_cand_unchanged, m->count_other);
    y = dw_wrap(x, y, 1160.0f, text, body, vw_pal.ink, 3.0f) + 18.0f;
    y = dw_group_heading_font(x, y, 1160.0f, "THE MODELS (LATENCY SECONDS, TOKENS, COST)", label);
    (void)vw_gl_text(x, y, "model              calls  err     p50     p95     p99      tokens in/out      usd", mono, vw_pal.chord);
    y += 22.0f;
    for (i = 0; i < s->agent_count && y < base_y + 1100.0f; ++i) {
        const ds_agent *a = &s->agents[i];
        (void)snprintf(text, sizeof(text), "%-18.18s %5d %4d %7.1f %7.1f %7.1f  %9ld/%-9ld %7.3f", a->id, a->calls, a->errors, a->p50, a->p95, a->p99,
                       a->tokens_in, a->tokens_out, a->cost_usd);
        (void)vw_gl_text(x, y, text, mono, a->enabled ? (a->available ? vw_pal.ink : vw_pal.rust) : vw_pal.chord);
        y += 22.0f;
    }
    /* the host */
    y = base_y + 90.0f;
    y = dw_group_heading_font(col2, y, 1040.0f, "THE GPU", label);
    if (m->gpu_present) {
        vw_rect bar = {col2, y + 4.0f, 400.0f, 14.0f};
        (void)snprintf(text, sizeof(text), "%s, %.0f C", m->gpu_name, m->gpu_temp);
        (void)vw_gl_text(col2, y, text, body, vw_pal.ink);
        y += 28.0f;
        bar.y = y + 4.0f;
        vw_ui_bar(bar, m->gpu_util / 100.0, vw_pal.moss, vw_pal.glow);
        (void)snprintf(text, sizeof(text), "utilization %.0f%%", m->gpu_util);
        (void)vw_gl_text(col2 + 416.0f, y, text, mono, vw_pal.ink);
        y += 26.0f;
        bar.y = y + 4.0f;
        vw_ui_bar(bar, m->gpu_mem_total > 0.0 ? m->gpu_mem_used / m->gpu_mem_total : 0.0, vw_pal.sage, vw_pal.glow);
        (void)snprintf(text, sizeof(text), "memory %.0f / %.0f MiB", m->gpu_mem_used, m->gpu_mem_total);
        (void)vw_gl_text(col2 + 416.0f, y, text, mono, vw_pal.ink);
        y += 30.0f;
    } else {
        (void)vw_gl_text(col2, y, "nvidia-smi is not available to the worker", body, vw_pal.chord);
        y += 30.0f;
    }
    (void)snprintf(text, sizeof(text), "loaded in Ollama: %s", m->ollama_loaded[0] ? m->ollama_loaded : "nothing");
    y = dw_wrap(col2, y, 1040.0f, text, mono, vw_pal.ink, 2.0f) + 6.0f;
    (void)snprintf(text, sizeof(text), "load average %.2f / GPU model switches %d", m->load, m->gpu_switches);
    (void)vw_gl_text(col2, y, text, mono, vw_pal.chord);
    y += 36.0f;
    y = dw_group_heading_font(col2, y, 1040.0f, "THE SCHEDULER", label);
    (void)snprintf(text, sizeof(text), "%s", m->sched_engine[0] ? m->sched_engine : "unknown");
    y = dw_wrap(col2, y, 1040.0f, text, mono, vw_pal.ink, 2.0f) + 4.0f;
    (void)snprintf(text, sizeof(text), "remote call tokens left this hour: %d", m->remote_tokens);
    (void)vw_gl_text(col2, y, text, mono, vw_pal.ink);
    y += 36.0f;
    y = dw_group_heading_font(col2, y, 1040.0f, "TOTALS SINCE THE STATE DIRECTORY WAS MADE", label);
    (void)snprintf(text, sizeof(text), "steps taken %ld / rounds %ld / proofs checked %ld / pushed %ld / steps released %ld",
                   m->steps_taken, m->rounds_total, m->proofs_checked, m->proofs_pushed, m->steps_released);
    (void)dw_wrap(col2, y, 1040.0f, text, body, vw_pal.ink, 3.0f);
    /* the round strip: one block per round, a row per mode, colored by status */
    {
        static const char *const modes[3] = {"python", "lean", "candidate"};
        float sx = 60.0f;
        float sy = base_y + 560.0f;
        float sw = 2280.0f;
        float cell = s->round_count > 0 ? sw / (float)(s->round_count > 60 ? s->round_count : 60) : sw / 60.0f;
        int row;
        sy = dw_group_heading_font(sx, sy, sw, "THE ROUND STRIP (ONE BLOCK PER ROUND, OLDEST LEFT; GREEN PASSED, RED FAILED, BLUE-GREY A CHANGED DRAFT)", label);
        for (row = 0; row < 3; ++row) {
            float ry = sy + (float)row * 40.0f;
            (void)vw_gl_text(sx, ry + 4.0f, modes[row], mono, vw_pal.chord);
            vw_gl_rect((vw_rect){sx + 110.0f, ry + 16.0f, sw - 110.0f, 1.0f}, vw_pal.faint);
            for (i = 0; i < s->round_count; ++i) {
                const ds_round *r = &s->rounds[i];
                if (strcmp(r->mode, modes[row]) != 0) continue;
                vw_gl_rect((vw_rect){sx + 110.0f + (float)i * cell, ry, cell > 3.0f ? cell - 1.5f : cell, 32.0f}, ds_status_color(r->status));
            }
        }
        sy += 3.0f * 40.0f + 10.0f;
        (void)snprintf(text, sizeof(text), "%d rounds shown of %d on this step", s->round_count, s->rounds_total);
        (void)vw_gl_text(sx, sy, text, mono, vw_pal.chord);
    }
}

/* ---------------------------------------------------------------------- */
/* The log, the alerts, the key                                            */
/* ---------------------------------------------------------------------- */

/* ---------------------------------------------------------------------- */
/* The log: search (plain, fuzzy or regex, case on or off), level filters,
 * the whole-history search the worker runs, a scrollbar, and a floating
 * window with the whole of one event.                                      */

#define DL_X 40.0f
#define DL_TOP 80.0f
#define DL_LIST_Y 156.0f
#define DL_LIST_BOTTOM 758.0f
#define DL_W 1496.0f
#define DL_LH 22.0f
#define DL_BAR_W 12.0f
#define DL_SPANS 48

typedef struct dl_search {
    const char *query;
    int mode;           /* 0 plain, 1 fuzzy, 2 regex */
    bool cs;
    bool regex_ok;
    const regex_t *re;  /* compiled once per query, not copied */
} dl_search;

static char dl_fold(char c, bool cs)
{
    return cs ? c : (char)tolower((unsigned char)c);
}

/* Spans of text that the query matches: plain, every occurrence; fuzzy, the
 * characters of the query in order; regex, every match. Returns the count
 * (0: no match). A query of "" matches with no spans (-1). */
static int dl_match(const dl_search *q, const char *text, int *starts, int *lens, int max)
{
    size_t qn = strlen(q->query);
    int n = 0;
    if (qn == 0) return -1;
    if (q->mode == 2) {
        regmatch_t m;
        const char *p = text;
        int flags = 0;
        if (!q->regex_ok) return -1;
        while (n < max && regexec(q->re, p, 1, &m, flags) == 0) {
            starts[n] = (int)(p - text) + (int)m.rm_so;
            lens[n] = (int)(m.rm_eo - m.rm_so);
            n++;
            if (m.rm_eo <= 0 || p[m.rm_eo] == '\0') break;
            p += m.rm_eo;
            flags = REG_NOTBOL;
        }
        return n;
    }
    if (q->mode == 1) {
        size_t at = 0;
        size_t k;
        for (k = 0; k < qn; ++k) {
            char want = dl_fold(q->query[k], q->cs);
            while (text[at] != '\0' && dl_fold(text[at], q->cs) != want) ++at;
            if (text[at] == '\0') return 0;
            if (n < max) {
                if (n > 0 && starts[n - 1] + lens[n - 1] == (int)at) lens[n - 1]++;
                else {
                    starts[n] = (int)at;
                    lens[n] = 1;
                    n++;
                }
            }
            ++at;
        }
        return n > 0 ? n : 1;
    }
    {
        const char *p = text;
        while (*p != '\0' && n < max) {
            size_t k = 0;
            while (k < qn && p[k] != '\0' && dl_fold(p[k], q->cs) == dl_fold(q->query[k], q->cs)) ++k;
            if (k == qn) {
                starts[n] = (int)(p - text);
                lens[n] = (int)qn;
                n++;
                p += qn;
            } else {
                ++p;
            }
        }
        return n;
    }
}

/* Columns (code points) in the first bytes of a UTF-8 string. */
static int dl_cols(const char *text, int bytes)
{
    int i;
    int cols = 0;
    for (i = 0; i < bytes && text[i] != '\0'; ++i) {
        if (((unsigned char)text[i] & 0xc0) != 0x80) cols++;
    }
    return cols;
}

/* One row: the time, then the event on one line (its line breaks shown as " / "). */
static void dl_row_text(const ds_event *e, char *out, size_t cap)
{
    size_t n = 0;
    const char *p;
    if (strlen(e->time) >= 19) n = (size_t)snprintf(out, cap, "%.5s %.8s  ", e->time + 5, e->time + 11);
    else n = (size_t)snprintf(out, cap, "%s  ", e->time);
    if (n >= cap) n = cap - 1;
    for (p = e->text; *p != '\0' && n + 4 < cap; ++p) {
        if (*p == '\n') {
            out[n++] = ' ';
            out[n++] = '/';
            out[n++] = ' ';
        } else {
            out[n++] = *p;
        }
    }
    out[n] = '\0';
}

static bool dl_level_shown(const ds_app *app, int level)
{
    return app->log_levels == 0 || (app->log_levels & (1u << (unsigned)level)) != 0;
}

static void dl_window(ds_app *app, const vw_input *in)
{
    vw_ui *ui = &app->ui;
    vw_rect win = {168.0f, 104.0f, 1240.0f, 640.0f};
    vw_rect body = {win.x + 20.0f, win.y + 56.0f, win.w - 40.0f, win.h - 76.0f};
    vw_font mono = vw_font_make(VW_FACE_MONO, 14.0f, 0.0f);
    vw_font label = ui->label;
    static const char *const names[5] = {"info", "good", "warn", "bad", "alert"};
    static const vw_color *const lc[5] = {&vw_pal.ink, &vw_pal.moss, &vw_pal.umber, &vw_pal.rust, &vw_pal.moss};
    const ds_event *e = &app->log_window;
    char head[200];
    float end_y;
    float height;
    int level = e->level >= 0 && e->level < 5 ? e->level : 0;
    /* the shadow and the frame: it floats over the list */
    vw_gl_rect((vw_rect){win.x + 8.0f, win.y + 10.0f, win.w, win.h}, vw_alpha(vw_pal.ink, 0.25f));
    vw_gl_rect(win, vw_pal.paper);
    vw_gl_frame(win, 2.0f, vw_pal.ink);
    vw_gl_rect((vw_rect){win.x, win.y, 8.0f, win.h}, *lc[level]);
    (void)snprintf(head, sizeof(head), "event %d   %s   %s%s%s%s", e->seq, e->time, names[level], e->step[0] ? "   step " : "", e->step,
                   e->history ? "   (an earlier session)" : "");
    (void)vw_ui_caps(win.x + 22.0f, win.y + 18.0f, win.w - 260.0f, head, label, vw_pal.ink);
    {
        vw_rect x_box = {win.x + win.w - 44.0f, win.y + 12.0f, 32.0f, 30.0f};
        vw_rect copy_box = {win.x + win.w - 140.0f, win.y + 12.0f, 86.0f, 30.0f};
        bool hot = vw_ui_hover(ui, x_box);
        vw_gl_rect(x_box, hot ? vw_pal.rust : vw_pal.paper);
        vw_gl_frame(x_box, 1.2f, vw_pal.ink);
        vw_gl_line(x_box.x + 9.0f, x_box.y + 8.0f, x_box.x + x_box.w - 9.0f, x_box.y + x_box.h - 8.0f, 2.0f, hot ? vw_pal.paper : vw_pal.ink);
        vw_gl_line(x_box.x + x_box.w - 9.0f, x_box.y + 8.0f, x_box.x + 9.0f, x_box.y + x_box.h - 8.0f, 2.0f, hot ? vw_pal.paper : vw_pal.ink);
        if (vw_ui_click(ui, x_box)) {
            app->log_window_open = false;
            return;
        }
        if (vw_ui_button(ui, copy_box, "Copy", false)) {
            ds_notice(app, vw_platform_copy(e->text) == 0 ? "the event's text is on the clipboard" : "could not reach the clipboard");
        }
    }
    vw_gl_line(win.x + 16.0f, win.y + 50.0f, win.x + win.w - 16.0f, win.y + 50.0f, 1.0f, vw_pal.chord);
    if (in != NULL && in->wheel != 0.0f && vw_ui_hover(ui, win)) app->log_window_scroll -= in->wheel * 3.0f * (vw_gl_line_height(mono) + 2.0f);
    if (app->log_window_scroll < 0.0f) app->log_window_scroll = 0.0f;
    vw_gl_clip(body);
    end_y = dw_wrap(body.x, body.y - app->log_window_scroll, body.w - 16.0f, e->text, mono, vw_pal.text, 2.0f);
    vw_gl_unclip();
    height = end_y + app->log_window_scroll - body.y;
    if (height > body.h) {
        float track = body.h;
        float thumb = fmaxf(30.0f, track * body.h / height);
        float top = (track - thumb) * fminf(1.0f, app->log_window_scroll / (height - body.h));
        if (app->log_window_scroll > height - body.h) app->log_window_scroll = height - body.h;
        vw_gl_rect((vw_rect){body.x + body.w - 8.0f, body.y, 6.0f, track}, vw_pal.panel_hot);
        vw_gl_rect((vw_rect){body.x + body.w - 8.0f, body.y + top, 6.0f, thumb}, vw_pal.chord);
    } else {
        app->log_window_scroll = 0.0f;
    }
}

void ds_plate_events(ds_app *app, const vw_input *in)
{
    const ds_snapshot *s = app->snap;
    vw_ui *ui = &app->ui;
    vw_font mono = vw_font_make(VW_FACE_MONO, 14.0f, 0.0f);
    float cw = vw_gl_char_width(mono);
    static const vw_color *const lc[5] = {&vw_pal.ink, &vw_pal.moss, &vw_pal.umber, &vw_pal.rust, &vw_pal.moss};
    static const char *const level_names[5] = {"Info", "Good", "Warn", "Bad", "Alert"};
    static int shown[DS_LOG_FOUND_MAX > DS_EVENTS_MAX ? DS_LOG_FOUND_MAX : DS_EVENTS_MAX];
    static char re_query[304];
    static bool re_case;
    static bool re_ready;
    static bool re_ok;
    static regex_t re;
    static char re_error[160];
    const ds_event *list = app->log_history ? s->log_found.items : s->events;
    int count = app->log_history ? s->log_found.count : s->event_count;
    int shown_count = 0;
    int rows = (int)((DL_LIST_BOTTOM - DL_LIST_Y) / DL_LH);
    int i;
    float x = DL_X;
    float y = DL_TOP;
    float h = 26.0f;
    dl_search q;
    char text[DS_EVENT_TEXT + 64];
    bool window_was_open = app->log_window_open;
    /* the floating window takes the clicks: one outside it closes it */
    if (app->log_window_open && in != NULL && in->clicked &&
        !vw_ui_hover(ui, (vw_rect){168.0f, 104.0f, 1240.0f, 640.0f})) {
        app->log_window_open = false;
    }

    /* the search row */
    dp_edit_box(app, DP_EDIT_LOG, (vw_rect){x, y, 520.0f, h}, false);
    x += 530.0f;
    {
        struct { const char *label; bool on; int what; } t[3] = {
            {"Case", app->log_case, 0}, {"Fuzzy", app->log_mode == 1, 1}, {"Regex", app->log_mode == 2, 2}};
        int k;
        for (k = 0; k < 3; ++k) {
            float bw = vw_ui_caps_width(t[k].label, ui->button) + 1.6f * ui->pad;
            if (vw_ui_button(ui, (vw_rect){x, y, bw, h}, t[k].label, t[k].on) && !window_was_open) {
                if (t[k].what == 0) app->log_case = !app->log_case;
                else app->log_mode = app->log_mode == t[k].what ? 0 : t[k].what;
            }
            x += bw + 6.0f;
        }
        x += 14.0f;
        for (k = 0; k < 5; ++k) {
            float bw = vw_ui_caps_width(level_names[k], ui->button) + 1.6f * ui->pad;
            bool on = (app->log_levels & (1u << (unsigned)k)) != 0;
            if (vw_ui_button(ui, (vw_rect){x, y, bw, h}, level_names[k], on) && !window_was_open) app->log_levels ^= 1u << (unsigned)k;
            x += bw + 4.0f;
        }
        x += 14.0f;
        {
            float bw = vw_ui_caps_width("Clear", ui->button) + 1.6f * ui->pad;
            if (vw_ui_button(ui, (vw_rect){x, y, bw, h}, "Clear", false) && !window_was_open) {
                vw_editor_set(&app->log_query, "");
                app->log_levels = 0;
                app->log_mode = 0;
                app->log_case = false;
                app->log_history = false;
                app->log_follow = true;
                dp_focus(app, 0);
            }
            x += bw + 6.0f;
        }
        {
            const char *label = app->log_history ? "Back to recent" : "Search the whole log";
            float bw = vw_ui_caps_width(label, ui->button) + 1.6f * ui->pad;
            if (vw_ui_button(ui, (vw_rect){DL_X + DL_W - bw, y, bw, h}, label, app->log_history) && !window_was_open) {
                if (app->log_history) {
                    app->log_history = false;
                    ds_send(app, "log_search_clear", NULL, NULL);
                } else {
                    static const char *const lv[5] = {"info", "good", "warn", "bad", "alert"};
                    char levels[80] = "";
                    char *qq = ds_json_quote_alloc(dp_edit_text(&app->log_query));
                    char fields[900];
                    int k2;
                    for (k2 = 0; k2 < 5; ++k2) {
                        if ((app->log_levels & (1u << (unsigned)k2)) == 0) continue;
                        (void)snprintf(levels + strlen(levels), sizeof(levels) - strlen(levels), "%s\"%s\"", levels[0] ? ", " : "", lv[k2]);
                    }
                    if (qq != NULL) {
                        (void)snprintf(fields, sizeof(fields), "\"query\": %s, \"case\": %s, \"mode\": \"%s\", \"levels\": [%s]", qq,
                                       app->log_case ? "true" : "false", app->log_mode == 1 ? "fuzzy" : (app->log_mode == 2 ? "regex" : "plain"), levels);
                        ds_send(app, "log_search", fields, "the worker searches the whole log file (events.jsonl), newest first");
                        app->log_history = true;
                        app->log_follow = false;
                        app->log_top = 0.0f;
                    }
                    free(qq);
                }
            }
        }
    }
    y += h + 10.0f;

    /* the query */
    q.query = dp_edit_text(&app->log_query);
    q.mode = app->log_mode;
    q.cs = app->log_case;
    q.regex_ok = false;
    q.re = NULL;
    if (q.mode == 2 && q.query[0] != '\0') {
        if (!re_ready || re_case != q.cs || strcmp(re_query, q.query) != 0) {
            int rc;
            if (re_ready && re_ok) regfree(&re);
            rc = regcomp(&re, q.query, REG_EXTENDED | (q.cs ? 0 : REG_ICASE));
            re_ok = rc == 0;
            re_error[0] = '\0';
            if (!re_ok) (void)regerror(rc, &re, re_error, sizeof(re_error));
            (void)snprintf(re_query, sizeof(re_query), "%s", q.query);
            re_case = q.cs;
            re_ready = true;
        }
        q.regex_ok = re_ok;
        q.re = &re;
    }
    for (i = 0; i < count; ++i) {
        int st[1];
        int ln[1];
        if (!dl_level_shown(app, list[i].level)) continue;
        if (q.query[0] != '\0' && !(q.mode == 2 && !q.regex_ok) && dl_match(&q, list[i].text, st, ln, 1) == 0) continue;
        shown[shown_count++] = i;
    }

    /* the status line */
    if (app->log_history) {
        const ds_log_found *f = &s->log_found;
        if (!f->present) (void)snprintf(text, sizeof(text), "searching the whole log...");
        else if (f->error[0] != '\0') (void)snprintf(text, sizeof(text), "the search failed: %s", f->error);
        else (void)snprintf(text, sizeof(text), "the whole log: %d match%s for \"%s\" (%s%s) in %.0f events%s, at %s", f->count, f->count == 1 ? "" : "es",
                            f->query, f->mode, f->case_sensitive ? ", case" : "", f->scanned, f->complete ? "" : "; the newest 300 shown",
                            strlen(f->time) > 11 ? f->time + 11 : f->time);
        (void)vw_ui_text_font(DL_X, y, DL_W, text, vw_font_make(VW_FACE_SERIF_ITALIC, 15.0f, 0.0f), f->error[0] ? vw_pal.rust : vw_pal.chord);
    } else if (q.mode == 2 && q.query[0] != '\0' && !q.regex_ok) {
        (void)snprintf(text, sizeof(text), "not a regular expression: %s (all lines shown)", re_error);
        (void)vw_ui_text_font(DL_X, y, DL_W, text, vw_font_make(VW_FACE_SERIF_ITALIC, 15.0f, 0.0f), vw_pal.rust);
    } else {
        (void)snprintf(text, sizeof(text), "%d of the last %d events%s; click a line for all of it; Search the whole log looks through every session",
                       shown_count, count, q.query[0] || app->log_levels ? " match" : "");
        (void)vw_ui_text_font(DL_X, y, DL_W, text, vw_font_make(VW_FACE_SERIF_ITALIC, 15.0f, 0.0f), vw_pal.chord);
    }

    /* scrolling: the wheel, the scrollbar, and keeping to the newest line */
    {
        float max_top = (float)(shown_count > rows ? shown_count - rows : 0);
        vw_rect track = {DL_X + DL_W - DL_BAR_W, DL_LIST_Y, DL_BAR_W, DL_LIST_BOTTOM - DL_LIST_Y};
        float thumb_h = shown_count > rows ? fmaxf(28.0f, track.h * (float)rows / (float)shown_count) : track.h;
        float thumb_y;
        if (in != NULL && in->wheel != 0.0f && !app->log_window_open) {
            app->log_top -= in->wheel * 3.0f;
            app->log_follow = false;
        }
        if (app->log_follow) app->log_top = max_top;
        if (app->log_top > max_top) app->log_top = max_top;
        if (app->log_top < 0.0f) app->log_top = 0.0f;
        thumb_y = track.y + (max_top > 0.0f ? (track.h - thumb_h) * app->log_top / max_top : 0.0f);
        if (in != NULL && !app->log_window_open) {
            vw_rect thumb = {track.x, thumb_y, track.w, thumb_h};
            if (in->clicked && vw_ui_hover(ui, thumb)) {
                app->log_dragging = true;
                app->log_drag_dy = in->mouse_y - thumb_y;
            } else if (in->clicked && vw_ui_hover(ui, track) && max_top > 0.0f) {
                /* a click on the track pages toward it */
                app->log_top += (in->mouse_y < thumb_y ? -1.0f : 1.0f) * (float)(rows - 1);
                app->log_follow = false;
            }
            if (app->log_dragging) {
                if (!in->mouse_down) app->log_dragging = false;
                else if (max_top > 0.0f) {
                    float t = (in->mouse_y - app->log_drag_dy - track.y) / (track.h - thumb_h);
                    app->log_top = fmaxf(0.0f, fminf(1.0f, t)) * max_top;
                    app->log_follow = false;
                }
            }
            if (app->log_top > max_top) app->log_top = max_top;
            if (app->log_top < 0.0f) app->log_top = 0.0f;
            if (app->log_top >= max_top - 0.5f && !app->log_history) app->log_follow = true;
            thumb_y = track.y + (max_top > 0.0f ? (track.h - thumb_h) * app->log_top / max_top : 0.0f);
        }
        vw_gl_rect(track, vw_pal.panel_hot);
        vw_gl_frame(track, 1.0f, vw_pal.chord);
        vw_gl_rect((vw_rect){track.x + 2.0f, thumb_y + 2.0f, track.w - 4.0f, thumb_h - 4.0f},
                   app->log_dragging ? vw_pal.ink : vw_pal.chord);
    }

    /* the rows */
    vw_gl_clip((vw_rect){DL_X - 4.0f, DL_LIST_Y, DL_W - DL_BAR_W, DL_LIST_BOTTOM - DL_LIST_Y});
    {
        int first = (int)app->log_top;
        float ry = DL_LIST_Y;
        float row_w = DL_W - DL_BAR_W - 10.0f;
        int max_cols = (int)((row_w - 14.0f) / cw);
        for (i = first; i < shown_count && i < first + rows; ++i) {
            const ds_event *e = &list[shown[i]];
            vw_rect row = {DL_X - 4.0f, ry, row_w + 4.0f, DL_LH};
            int level = e->level >= 0 && e->level < 5 ? e->level : 0;
            bool hot = !app->log_window_open && vw_ui_hover(ui, row);
            int st[DL_SPANS];
            int ln[DL_SPANS];
            int spans;
            int k;
            if (hot) vw_gl_rect(row, vw_alpha(vw_pal.chord, 0.18f));
            vw_gl_rect((vw_rect){DL_X - 4.0f, ry + 4.0f, 3.0f, DL_LH - 8.0f}, *lc[level]);
            dl_row_text(e, text, sizeof(text));
            spans = q.query[0] != '\0' ? dl_match(&q, text, st, ln, DL_SPANS) : 0;
            for (k = 0; k < spans; ++k) {
                int c0 = dl_cols(text, st[k]);
                int c1 = dl_cols(text, st[k] + ln[k]);
                if (c0 >= max_cols) break;
                if (c1 > max_cols) c1 = max_cols;
                vw_gl_rect((vw_rect){DL_X + 6.0f + (float)c0 * cw, ry + 2.0f, (float)(c1 - c0) * cw, DL_LH - 4.0f}, vw_alpha(vw_pal.umber, 0.35f));
            }
            (void)vw_ui_text_font(DL_X + 6.0f, ry + 2.0f, row_w - 12.0f, text, mono,
                                  e->history && level != 3 ? vw_pal.chord : *lc[level]);
            if (hot && in != NULL && in->clicked && !window_was_open && !app->log_dragging) {
                app->log_window = *e;
                app->log_window_open = true;
                app->log_window_scroll = 0.0f;
                dp_focus(app, 0);
            }
            ry += DL_LH;
        }
        if (shown_count == 0) {
            (void)vw_gl_text(DL_X, DL_LIST_Y + 4.0f, count == 0 ? "nothing yet" : "no line matches",
                             vw_font_make(VW_FACE_SERIF_ITALIC, 16.0f, 0.0f), vw_pal.chord);
        }
    }
    vw_gl_unclip();
    if (app->log_window_open) dl_window(app, in);
}

void ds_plate_alerts(ds_app *app, const vw_input *in)
{
    const ds_snapshot *s = app->snap;
    vw_ui *ui = &app->ui;
    vw_font body = vw_font_make(VW_FACE_SERIF, 16.0f, 0.0f);
    vw_font mono = vw_font_make(VW_FACE_MONO, 13.0f, 0.0f);
    float x = 40.0f;
    float y = 80.0f;
    int i;
    char text[520];
    (void)in;
    if (s->alert_count == 0) {
        (void)vw_gl_text(x, y, "no alerts yet: a checked proof, a push, a lost lease or a failure appears here and in the band under the top bar",
                         vw_font_make(VW_FACE_SERIF_ITALIC, 16.0f, 0.0f), vw_pal.chord);
        return;
    }
    for (i = s->alert_count - 1; i >= 0 && y < 80.0f + 660.0f; --i) {
        const ds_alert *a = &s->alerts[i];
        vw_color c = a->level == 4 ? vw_pal.moss : (a->level == 3 ? vw_pal.rust : vw_pal.umber);
        vw_rect row = {x, y, 1500.0f, 50.0f};
        float ny;
        if (!a->acknowledged) vw_gl_rect(row, vw_alpha(c, 0.12f));
        vw_gl_rect((vw_rect){x, y + 6.0f, 6.0f, 38.0f}, c);
        (void)snprintf(text, sizeof(text), "%s  %s", a->time, a->acknowledged ? "seen" : "NEW");
        (void)vw_gl_text(x + 16.0f, y + 4.0f, text, mono, vw_pal.chord);
        ny = dw_wrap(x + 16.0f, y + 20.0f, 1300.0f, a->text, body, vw_pal.ink, 2.0f);
        if (!a->acknowledged) {
            char fields[48];
            if (vw_ui_button(ui, (vw_rect){x + 1340.0f, y + 8.0f, 150.0f, 26.0f}, "Acknowledge", false)) {
                (void)snprintf(fields, sizeof(fields), "\"id\": %d", a->id);
                ds_send(app, "ack_alert", fields, NULL);
            }
        }
        y = (ny > y + 50.0f ? ny : y + 50.0f) + 10.0f;
    }
}

void ds_plate_key(ds_app *app, const vw_input *in)
{
    static const struct {
        const char *status;
        const char *meaning;
    } rows[] = {
        {"test exited 0", "a Python trial, rerun alone in a fresh sandbox, exited 0: it establishes only what its own checks compared"},
        {"test failed", "the rerun exited nonzero or timed out"},
        {"helper checked", "a Lean helper (theorem research_result) compiled and depends on no axiom beyond propext, Classical.choice, Quot.sound"},
        {"helper failed / rejected", "Lean refused it, or the plain-file precheck did (a forbidden word, a #, a double quote)"},
        {"draft changed", "the candidate was edited this round; the host checked it right after (see the step's last check)"},
        {"draft unchanged", "a candidate round left the file as it was"},
        {"candidate checked", "the candidate built with the exact statement and passed the axiom audit; then the independent checks ran"},
    };
    vw_font body = vw_font_make(VW_FACE_SERIF, 15.5f, 0.0f);
    vw_font mono = vw_font_make(VW_FACE_MONO, 14.0f, 0.0f);
    vw_font label = vw_font_make(VW_FACE_SERIF_BOLD, 13.0f, 1.5f);
    float x = 40.0f;
    float y = 80.0f;
    size_t i;
    (void)app;
    (void)in;
    y = dw_group_heading_font(x, y, 1500.0f, "ROUND STATUSES", label);
    for (i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i) {
        vw_gl_rect((vw_rect){x, y + 4.0f, 10.0f, 14.0f}, ds_status_color(rows[i].status));
        (void)vw_gl_text(x + 20.0f, y, rows[i].status, mono, vw_pal.ink);
        y = dw_wrap(x + 260.0f, y, 1230.0f, rows[i].meaning, body, vw_pal.ink, 2.0f) + 6.0f;
    }
    y += 10.0f;
    y = dw_group_heading_font(x, y, 1500.0f, "MOVING AROUND", label);
    (void)dw_wrap(x, y, 1500.0f,
                  "Drag the ink field to pan, wheel to zoom, click a plate to open it, double-click a diagram to fit it. Keys 1 to 9 fly to the "
                  "plates, S to Setup, 0 to the overview, Tab to the next, Space runs or pauses the worker, Esc leaves a plate, F11 toggles fullscreen. "
                  "In the rounds plate the arrow keys walk the rounds. Every control sends a command file into the state directory; the "
                  "worker answers through the snapshot, so a click shows its effect within a couple of seconds.",
                  body, vw_pal.ink, 3.0f);
}

/* ---------------------------------------------------------------------- */
/* Rounds and the artifact                                                 */
/* ---------------------------------------------------------------------- */

void ds_plate_rounds(ds_app *app, vw_rect area)
{
    vw_ui *ui = &app->ui;
    const ds_snapshot *s = app->snap;
    static const int chars[] = {7, 11, 20, 12, 12, 6, 44, 0};
    static const char *const titles[] = {"round", "mode", "status", "planner", "executor", "secs", "objective", "evidence"};
    vw_table t;
    vw_rect row;
    float x = area.x + ui->pad;
    float y = area.y + ui->pad;
    int i;
    char text[160];
    (void)snprintf(text, sizeof(text), "%d rounds on %s%s; click a round to open it in the artifact plate", s->rounds_total,
                   s->step.held ? s->step.id : "no step", s->rounds_total > s->round_count ? " (the oldest are in the job directory)" : "");
    (void)vw_ui_text(ui, x, y + 3.0f, area.w - 2.0f * ui->pad, text, vw_pal.chord);
    y += ui->row + 4.0f;
    if (ui->input != NULL && ui->input->wheel != 0.0f && vw_ui_hover(ui, (vw_rect){area.x, y, area.w, area.h - y}) && !ui->wheel_taken) {
        app->rounds_scroll -= (int)lroundf(ui->input->wheel * 3.0f);
        ui->wheel_taken = true;
    }
    if (app->rounds_scroll < 0) app->rounds_scroll = 0;
    if (app->rounds_scroll > s->round_count - 1) app->rounds_scroll = s->round_count > 0 ? s->round_count - 1 : 0;
    vw_table_begin(ui, &t, (vw_rect){x, y, area.w - 2.0f * ui->pad, area.h - (y - area.y) - ui->pad}, chars, 8, app->rounds_scroll);
    vw_table_header(ui, &t, titles);
    for (i = s->round_count - 1; i >= 0; --i) {
        const ds_round *r = &s->rounds[i];
        if (!vw_table_row(ui, &t, &row)) continue;
        if (r->number == app->selected_round) vw_gl_rect(row, vw_alpha(vw_pal.sage, 0.35f));
        if (vw_ui_click(ui, row)) {
            char fields[48];
            app->selected_round = r->number;
            (void)snprintf(fields, sizeof(fields), "\"number\": %d", r->number);
            ds_send(app, "select_round", fields, NULL);
        }
        (void)snprintf(text, sizeof(text), "%d", r->number);
        vw_table_cell(ui, &t, 0, text, vw_pal.ink);
        vw_table_cell(ui, &t, 1, r->mode, vw_pal.ink);
        vw_gl_rect((vw_rect){t.x[2] - 11.0f, row.y + 5.0f, 6.0f, row.h - 10.0f}, ds_status_color(r->status));
        vw_table_cell(ui, &t, 2, r->status, vw_pal.ink);
        vw_table_cell(ui, &t, 3, r->planner, vw_pal.chord);
        vw_table_cell(ui, &t, 4, r->executor, vw_pal.chord);
        (void)snprintf(text, sizeof(text), "%.0f", r->elapsed_s);
        vw_table_cell(ui, &t, 5, text, vw_pal.ink);
        vw_table_cell(ui, &t, 6, r->objective, vw_pal.ink);
        vw_table_cell(ui, &t, 7, r->evidence, vw_pal.chord);
    }
    (void)vw_table_end(ui, &t);
}

void ds_plate_artifact(ds_app *app, vw_rect area)
{
    static const char *const tabs[DS_TAB_COUNT] = {"Source", "Evidence", "Candidate", "Notes"};
    vw_ui *ui = &app->ui;
    const ds_snapshot *s = app->snap;
    const ds_selected *sel = &s->selected;
    float x = area.x + ui->pad;
    float y = area.y + ui->pad;
    float w = area.w - 2.0f * ui->pad;
    int i;
    char text[400];
    for (i = 0; i < DS_TAB_COUNT; ++i) {
        float bw = vw_ui_caps_width(tabs[i], ui->button) + 1.6f * ui->pad;
        if (vw_ui_button(ui, (vw_rect){x, y, bw, ui->row - 4.0f}, tabs[i], app->art_tab == i)) {
            app->art_tab = i;
            app->art_scroll = 0;
        }
        x += bw + 6.0f;
    }
    if (sel->present) {
        (void)snprintf(text, sizeof(text), "round %d %s %s -> %s", sel->number, sel->mode, sel->status, sel->artifact);
    } else {
        (void)snprintf(text, sizeof(text), "no round selected (click one in the rounds plate)");
    }
    (void)vw_ui_text(ui, x + 10.0f, y + 3.0f, area.x + area.w - x - 20.0f, text, vw_pal.chord);
    if (sel->present && app->art_tab == DS_TAB_SOURCE) {
        float bw = vw_ui_caps_width("Copy", ui->button) + 1.6f * ui->pad;
        if (vw_ui_button(ui, (vw_rect){area.x + area.w - ui->pad - bw, y, bw, ui->row - 4.0f}, "Copy", false)) {
            (void)vw_platform_copy(sel->source != NULL ? sel->source : "");
            ds_notice(app, "the artifact is on the clipboard");
        }
    }
    x = area.x + ui->pad;
    y += ui->row + 4.0f;
    {
        vw_rect box = {x, y, w, area.h - (y - area.y) - ui->pad};
        const char *body = "";
        char *joined = NULL;
        switch (app->art_tab) {
        case DS_TAB_SOURCE:
            body = sel->present ? (sel->source != NULL && sel->source[0] ? sel->source : "(the file is missing or empty)") : "";
            break;
        case DS_TAB_EVIDENCE:
            if (sel->present) {
                size_t n = 64 + strlen(sel->objective ? sel->objective : "") + strlen(sel->check ? sel->check : "") +
                           strlen(sel->evidence ? sel->evidence : "") + strlen(sel->claim ? sel->claim : "");
                joined = (char *)malloc(n);
                if (joined != NULL) {
                    (void)snprintf(joined, n, "OBJECTIVE\n%s\n\nCHECK\n%s\n\n%s%s%sOUTCOME %s\n%s\n", sel->objective ? sel->objective : "",
                                   sel->check ? sel->check : "", sel->claim && sel->claim[0] ? "CLAIM\n" : "", sel->claim && sel->claim[0] ? sel->claim : "",
                                   sel->claim && sel->claim[0] ? "\n\n" : "", sel->status, sel->evidence ? sel->evidence : "");
                    body = joined;
                }
            }
            break;
        case DS_TAB_CANDIDATE:
            body = s->step.held ? (s->step.candidate != NULL ? s->step.candidate : "") : "no step held";
            break;
        default:
            body = s->step.held ? (s->step.notes != NULL && s->step.notes[0] ? s->step.notes : "(notes.md is empty)") : "no step held";
            break;
        }
        (void)dw_text_view(ui, box, body, &app->art_scroll, DW_TEXT_PLAIN, ui->mono);
        free(joined);
    }
}

/* ---------------------------------------------------------------------- */
/* The agents                                                              */
/* ---------------------------------------------------------------------- */

/* A pending marker: the command was sent and the worker has not answered. */
static void dp_pending_mark(const vw_ui *ui, vw_rect r)
{
    vw_gl_frame((vw_rect){r.x - 2.0f, r.y - 2.0f, r.w + 4.0f, r.h + 4.0f}, 1.5f * ui->scale, vw_pal.umber);
    vw_gl_disc(r.x + r.w - 1.0f, r.y + 1.0f, 2.6f * ui->scale, vw_pal.umber);
}

static void dp_role_toggle(ds_app *app, const ds_agent *a, const char *role, const char *letter, vw_rect r)
{
    vw_ui *ui = &app->ui;
    char key[96];
    char fields[200];
    int want = 0;
    bool pending;
    bool on;
    bool hot = vw_ui_hover(ui, r);
    (void)snprintf(key, sizeof(key), "role:%s:%s", a->id, role);
    pending = ds_pending_value(app, key, &want);
    on = pending ? want != 0 : strstr(a->roles, role) != NULL;
    vw_gl_rect(r, on ? vw_pal.moss : (hot ? vw_pal.panel_hot : vw_pal.paper));
    vw_gl_frame(r, 1.0f, on ? vw_pal.moss : vw_pal.ink);
    vw_ui_text_center(r.x + r.w / 2.0f, r.y + (r.h - vw_gl_line_height(ui->label)) / 2.0f, r.w, letter, ui->label, on ? vw_pal.paper : vw_pal.ink);
    if (pending) dp_pending_mark(ui, r);
    if (vw_ui_click(ui, r)) {
        /* one role on or off, applied by the worker to its current list:
         * quick clicks on P then E both stand */
        (void)snprintf(fields, sizeof(fields), "\"id\": \"%s\", \"role\": \"%s\", \"on\": %s", a->id, role, on ? "false" : "true");
        ds_send_keyed(app, "model_set", fields, NULL, key, on ? 0 : 1);
    }
}

static void dp_agents_table(ds_app *app, vw_rect area, float top)
{
    vw_ui *ui = &app->ui;
    const ds_snapshot *s = app->snap;
    static const int chars[] = {13, 10, 36, 5, 12, 7, 5, 13, 14, 0};
    static const char *const titles[] = {"model id", "provider", "model", "on", "P E V F", "calls", "err", "p50 / p95 s", "tokens in/out", "availability / last error"};
    vw_table t;
    vw_rect row;
    float x = area.x + ui->pad;
    float y = top;
    float w = area.w - 2.0f * ui->pad;
    int i;
    char text[600];
    vw_table_begin(ui, &t, (vw_rect){x, y, w, ui->row * (float)(s->agent_count + 2)}, chars, 10, 0);
    vw_table_header(ui, &t, titles);
    for (i = 0; i < s->agent_count; ++i) {
        const ds_agent *a = &s->agents[i];
        float bx;
        float bw;
        if (!vw_table_row(ui, &t, &row)) continue;
        if (a->busy) vw_gl_rect(row, vw_alpha(vw_pal.sage, 0.25f));
        vw_table_cell(ui, &t, 0, a->id, a->available ? vw_pal.ink : vw_pal.chord);
        vw_table_cell(ui, &t, 1, a->provider, vw_pal.ink);
        if (a->site[0] != '\0') {
            (void)snprintf(text, sizeof(text), "%s%s%s", a->site, a->chat_model[0] ? ": " : "", a->chat_model);
            vw_table_cell(ui, &t, 2, text, vw_pal.ink);
        } else {
            vw_table_cell(ui, &t, 2, a->model, vw_pal.ink);
        }
        {
            char key[96];
            int want = 0;
            bool pending;
            bool on;
            vw_rect box = {t.x[3], row.y + 3.0f, fminf(44.0f * ui->scale, t.w[3] - 6.0f), row.h - 6.0f};
            (void)snprintf(key, sizeof(key), "enabled:%s", a->id);
            pending = ds_pending_value(app, key, &want);
            on = pending ? want != 0 : a->enabled;
            if (dw_toggle_box(ui, box, on, true)) {
                (void)snprintf(text, sizeof(text), "\"id\": \"%s\", \"enabled\": %s", a->id, on ? "false" : "true");
                ds_send_keyed(app, "model_set", text, on ? "model off: no new calls go to it" : "model on: the worker checks its availability", key, on ? 0 : 1);
            }
            if (pending) dp_pending_mark(ui, box);
        }
        bx = t.x[4];
        bw = (t.w[4] - 12.0f) / 4.0f;
        dp_role_toggle(app, a, "planner", "P", (vw_rect){bx, row.y + 3.0f, bw - 2.0f, row.h - 6.0f});
        dp_role_toggle(app, a, "executor", "E", (vw_rect){bx + bw, row.y + 3.0f, bw - 2.0f, row.h - 6.0f});
        dp_role_toggle(app, a, "verifier", "V", (vw_rect){bx + 2.0f * bw, row.y + 3.0f, bw - 2.0f, row.h - 6.0f});
        dp_role_toggle(app, a, "finalizer", "F", (vw_rect){bx + 3.0f * bw, row.y + 3.0f, bw - 2.0f, row.h - 6.0f});
        (void)snprintf(text, sizeof(text), "%d", a->calls);
        vw_table_cell(ui, &t, 5, text, vw_pal.ink);
        (void)snprintf(text, sizeof(text), "%d", a->errors);
        vw_table_cell(ui, &t, 6, text, a->errors > 0 ? vw_pal.rust : vw_pal.ink);
        (void)snprintf(text, sizeof(text), "%.1f / %.1f", a->p50, a->p95);
        vw_table_cell(ui, &t, 7, text, vw_pal.ink);
        (void)snprintf(text, sizeof(text), "%ld/%ld", a->tokens_in, a->tokens_out);
        vw_table_cell(ui, &t, 8, text, vw_pal.chord);
        if (!a->available) vw_table_cell(ui, &t, 9, a->why, vw_pal.rust);
        else vw_table_cell(ui, &t, 9, a->last_error[0] ? a->last_error : (a->busy ? "busy" : "ready"), a->last_error[0] ? vw_pal.umber : vw_pal.moss);
    }
    y = vw_table_end(ui, &t) + 8.0f;
    (void)vw_ui_text(ui, x, y, w, "P planner, E executor, V verifier, F finalizer; lower priority numbers are tried first; a disabled model keeps its numbers",
                     vw_pal.chord);
    y += ui->line + 8.0f;
    y = dw_group_heading(ui, x, y, w, "ADD A MODEL");
    {
        float cw = (w - 3.0f * 12.0f) / 4.0f;
        float h = ui->row - 4.0f;
        int before = app->provider_choice;
        (void)vw_ui_caps(x, y, cw, "provider", ui->label, vw_pal.chord);
        (void)vw_ui_caps(x + cw + 12.0f, y, cw, "id (letters, digits, - _ .)", ui->label, vw_pal.chord);
        (void)vw_ui_caps(x + 2.0f * (cw + 12.0f), y, cw, app->provider_choice == 3 ? "site (claude, chatgpt, venice)" : "model name", ui->label, vw_pal.chord);
        (void)vw_ui_caps(x + 3.0f * (cw + 12.0f), y, cw, app->provider_choice == 3 ? "chat model label (optional)" : "base url / key env", ui->label, vw_pal.chord);
        y += ui->line;
        app->provider_choice = vw_ui_select(ui, 701, (vw_rect){x, y, cw, h}, dp_providers, 5, app->provider_choice, true);
        if (app->provider_choice != before && app->add_url.text != NULL && app->add_url.text[0] == '\0') {
            vw_editor_set(&app->add_url, app->provider_choice == 0 ? "http://127.0.0.1:11434" :
                                         (app->provider_choice == 1 ? "https://api.venice.ai/api/v1" :
                                          (app->provider_choice == 2 ? "https://api.anthropic.com" : "")));
        }
        dp_edit_box(app, DP_EDIT_ADD_ID, (vw_rect){x + cw + 12.0f, y, cw, h}, false);
        dp_edit_box(app, DP_EDIT_ADD_MODEL, (vw_rect){x + 2.0f * (cw + 12.0f), y, cw, h}, false);
        dp_edit_box(app, DP_EDIT_ADD_URL, (vw_rect){x + 3.0f * (cw + 12.0f), y, cw, h}, false);
        y += h + 8.0f;
        dp_edit_box(app, DP_EDIT_ADD_KEY, (vw_rect){x + 3.0f * (cw + 12.0f), y, cw, h}, false);
        (void)vw_ui_text(ui, x + 2.0f * (cw + 12.0f), y + 2.0f, cw, "key env var (openai, anthropic):", vw_pal.chord);
        {
            float bw = vw_ui_caps_width("Add as planner+verifier", ui->button) + 1.6f * ui->pad;
            float bw2 = vw_ui_caps_width("Add as executor", ui->button) + 1.6f * ui->pad;
            float bw3 = vw_ui_caps_width("Add as verifier", ui->button) + 1.6f * ui->pad;
            const char *roles_text = NULL;
            if (vw_ui_button(ui, (vw_rect){x, y, bw, h}, "Add as planner+verifier", false)) roles_text = "\"planner\", \"verifier\"";
            if (vw_ui_button(ui, (vw_rect){x + bw + 8.0f, y, bw2, h}, "Add as executor", false)) roles_text = "\"executor\"";
            if (vw_ui_button(ui, (vw_rect){x + bw + bw2 + 16.0f, y, bw3, h}, "Add as verifier", false)) roles_text = "\"verifier\", \"finalizer\"";
            if (roles_text != NULL) {
                char *qid = ds_json_quote_alloc(dp_edit_text(&app->add_id));
                char *qmodel = ds_json_quote_alloc(dp_edit_text(&app->add_model));
                char *qurl = ds_json_quote_alloc(dp_edit_text(&app->add_url));
                char *qkey = ds_json_quote_alloc(dp_edit_text(&app->add_key));
                if (qid != NULL && qmodel != NULL && qurl != NULL && qkey != NULL) {
                    if (dp_edit_text(&app->add_id)[0] == '\0' || dp_edit_text(&app->add_model)[0] == '\0') {
                        ds_notice(app, "an id and a model name are needed");
                    } else {
                        if (app->provider_choice == 3) {
                            (void)snprintf(text, sizeof(text), "\"id\": %s, \"provider\": \"browser\", \"model\": %s, \"site\": %s, \"chat_model\": %s, \"roles\": [%s], \"enabled\": true",
                                           qid, qmodel, qmodel, qurl, roles_text);
                        } else {
                            (void)snprintf(text, sizeof(text), "\"id\": %s, \"provider\": \"%s\", \"model\": %s, \"base_url\": %s, \"api_key_env\": %s, \"roles\": [%s], \"enabled\": true",
                                           qid, dp_providers[app->provider_choice], qmodel, qurl, qkey, roles_text);
                        }
                        ds_send(app, "model_add", text, "model added; the worker checks its availability");
                    }
                }
                free(qid);
                free(qmodel);
                free(qurl);
                free(qkey);
            }
        }
        y += h + 10.0f;
    }
    y = dw_group_heading(ui, x, y, w, "WHAT THE ENDPOINTS HAVE");
    {
        float bw = vw_ui_caps_width("Ask Ollama", ui->button) + 1.6f * ui->pad;
        float bw2 = vw_ui_caps_width("Ask the API endpoints", ui->button) + 1.6f * ui->pad;
        if (vw_ui_button(ui, (vw_rect){x, y, bw, ui->row - 4.0f}, "Ask Ollama", false)) ds_send(app, "discover_ollama", NULL, "asking Ollama for its models");
        if (vw_ui_button(ui, (vw_rect){x + bw + 8.0f, y, bw2, ui->row - 4.0f}, "Ask the API endpoints", false)) {
            ds_send(app, "discover_endpoints", NULL, "asking every OpenAI-compatible endpoint in the table (venice.ai, ...) for its models");
        }
        (void)vw_ui_text(ui, x + bw + bw2 + 20.0f, y + 2.0f, w - bw - bw2 - 20.0f,
                         s->discovered_count > 0 ? "Add registers a model with one role; edit its roles in the table" :
                                                   "lists the models an endpoint serves, with an Add button each (the list of venice.ai changes often)",
                         vw_pal.chord);
        y += ui->row + 2.0f;
        for (i = 0; i < s->discovered_count && y < area.y + area.h - ui->row; ++i) {
            const ds_discovered *d = &s->discovered[i];
            float bw3 = vw_ui_caps_width("Add", ui->button) + 1.6f * ui->pad;
            if (d->size > 0) (void)snprintf(text, sizeof(text), "%s  %.1f GB  %s %s%s", d->name, (double)d->size / 1e9, d->family, d->parameters, d->known ? "  (registered)" : "");
            else (void)snprintf(text, sizeof(text), "%s  %s %s%s", d->name, d->family, d->parameters, d->known ? "  (registered)" : "");
            (void)vw_ui_text(ui, x + bw3 + 10.0f, y + 2.0f, w - bw3 - 10.0f, text, d->known ? vw_pal.chord : vw_pal.ink);
            if (!d->known && vw_ui_button(ui, (vw_rect){x, y, bw3, ui->row - 6.0f}, "Add", false)) {
                /* the names come from a remote endpoint: every field is JSON
                 * quoted, and the id keeps only what a model id may hold */
                char id[64];
                size_t k;
                size_t n = 0;
                const char *role = strcmp(d->provider, "ollama") == 0 ? "executor" : "verifier";
                char *q_id, *q_provider, *q_model, *q_url, *q_key;
                for (k = 0; d->name[k] != '\0' && n < sizeof(id) - 1; ++k) {
                    char c = d->name[k];
                    bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
                    id[n++] = plain ? c : '-';
                }
                id[n] = '\0';
                q_id = ds_json_quote_alloc(id);
                q_provider = ds_json_quote_alloc(d->provider);
                q_model = ds_json_quote_alloc(d->name);
                q_url = ds_json_quote_alloc(d->base_url);
                q_key = ds_json_quote_alloc(d->api_key_env);
                if (q_id != NULL && q_provider != NULL && q_model != NULL && q_url != NULL && q_key != NULL) {
                    size_t cap = strlen(q_id) + strlen(q_provider) + strlen(q_model) + strlen(q_url) + strlen(q_key) + 160;
                    char *fields = (char *)malloc(cap);
                    if (fields != NULL) {
                        (void)snprintf(fields, cap, "\"id\": %s, \"provider\": %s, \"model\": %s, \"base_url\": %s, \"api_key_env\": %s, \"roles\": [\"%s\"], \"enabled\": true",
                                       q_id, q_provider, q_model, q_url, q_key, role);
                        ds_send(app, "model_add", fields,
                                strcmp(role, "executor") == 0 ? "model added as an executor; set its roles in the table" : "model added as a verifier; set its roles in the table");
                        free(fields);
                    }
                }
                free(q_id);
                free(q_provider);
                free(q_model);
                free(q_url);
                free(q_key);
            }
            y += ui->row - 2.0f;
        }
    }
}

/* The web chats: the browser, and the chat model each browser agent picks
 * in its site's model menu before a chat. */
static void dp_agents_web(ds_app *app, vw_rect area, float top)
{
    vw_ui *ui = &app->ui;
    const ds_snapshot *s = app->snap;
    float x = area.x + ui->pad;
    float y = top;
    float w = area.w - 2.0f * ui->pad;
    float h = ui->row - 4.0f;
    char text[600];
    int i;
    const ds_agent *chosen = NULL;
    y = dw_group_heading(ui, x, y, w, "THE BROWSER");
    {
        const ds_browser *b = &s->browser;
        float bx = x;
        float bw = vw_ui_caps_width("Open browser", ui->button) + 1.6f * ui->pad;
        static const char *const sites[3] = {"claude", "chatgpt", "venice"};
        int k;
        if (vw_ui_button(ui, (vw_rect){bx, y, bw, h}, "Open browser", b->reachable)) ds_send(app, "browser_open", NULL, "starting the browser; sign in to the web chats in its window");
        bx += bw + 8.0f;
        for (k = 0; k < 3; ++k) {
            char label[32];
            (void)snprintf(label, sizeof(label), "Probe %s", sites[k]);
            bw = vw_ui_caps_width(label, ui->button) + 1.6f * ui->pad;
            if (vw_ui_button(ui, (vw_rect){bx, y, bw, h}, label, false)) {
                (void)snprintf(text, sizeof(text), "\"site\": \"%s\"", sites[k]);
                ds_send(app, "browser_probe", text, "opening the site in the browser and reading the page; sends nothing");
            }
            bx += bw + 6.0f;
        }
        (void)snprintf(text, sizeof(text), "%s via CDP %s: %s%s%s; %d calls", b->backend[0] ? b->backend : "chromium", b->cdp,
                       b->reachable ? "running" : "not running (starts on first use)", b->display[0] ? ", display " : "", b->display, b->calls);
        (void)vw_ui_text(ui, bx + 6.0f, y + 2.0f, w - (bx - x) - 6.0f, text, b->reachable ? vw_pal.moss : vw_pal.chord);
        y += h + 6.0f;
        if (b->probe_summary[0] != '\0') {
            y = dw_wrap(x, y, w, b->probe_summary, ui->small, b->probe_ok ? vw_pal.moss : vw_pal.umber, 2.0f) + 2.0f;
        }
        if (b->last_error[0] != '\0') {
            y = dw_wrap(x, y, w, b->last_error, ui->small, vw_pal.rust, 2.0f) + 2.0f;
        }
        (void)vw_ui_text(ui, x, y, w, "a browser model (provider browser, site claude/chatgpt/venice) types the prompt into the signed-in web chat and reads the reply; selectors are in config/browser-sites.json",
                         vw_pal.chord);
        y += ui->line + 8.0f;
    }
    y = dw_group_heading(ui, x, y, w, "THE MODEL EACH WEB CHAT USES");
    (void)vw_ui_text(ui, x, y, w, "a browser agent selects its chat model in the site's model menu before every chat; empty is the site's default. List models reads the menu (sends nothing).",
                     vw_pal.chord);
    y += ui->line + 6.0f;
    for (i = 0; i < s->agent_count; ++i) {
        if (strcmp(s->agents[i].provider, "browser") != 0) continue;
        if (chosen == NULL) chosen = &s->agents[i];
        if (strcmp(s->agents[i].id, app->chat_agent) == 0) chosen = &s->agents[i];
    }
    if (chosen == NULL) {
        (void)vw_ui_text(ui, x, y, w, "no browser agents: add one in the Models tab (provider browser, site claude, chatgpt or venice)", vw_pal.umber);
        return;
    }
    if (strcmp(chosen->id, app->chat_agent) != 0) {
        /* a new selection: the editors start from that agent's values */
        char n[16];
        (void)snprintf(app->chat_agent, sizeof(app->chat_agent), "%s", chosen->id);
        vw_editor_set(&app->chat_model, chosen->chat_model);
        (void)snprintf(n, sizeof(n), "%d", chosen->session_prompts > 0 ? chosen->session_prompts : s->browser.session_prompts);
        vw_editor_set(&app->session_prompts, n);
    }
    for (i = 0; i < s->agent_count; ++i) {
        const ds_agent *a = &s->agents[i];
        bool selected;
        float bw;
        char key[96];
        if (strcmp(a->provider, "browser") != 0) continue;
        selected = a == chosen;
        bw = fmaxf(vw_ui_caps_width(a->id, ui->button) + 1.6f * ui->pad, 150.0f * ui->scale);
        if (vw_ui_button(ui, (vw_rect){x, y, bw, h}, a->id, selected) && !selected) {
            char n[16];
            (void)snprintf(app->chat_agent, sizeof(app->chat_agent), "%s", a->id);
            vw_editor_set(&app->chat_model, a->chat_model);
            (void)snprintf(n, sizeof(n), "%d", a->session_prompts > 0 ? a->session_prompts : s->browser.session_prompts);
            vw_editor_set(&app->session_prompts, n);
            dp_focus(app, 0);
        }
        (void)snprintf(key, sizeof(key), "chat_model:%s", a->id);
        (void)snprintf(text, sizeof(text), "%s: %s%s%s", a->site, a->chat_model[0] ? a->chat_model : "the site's default model",
                       a->enabled ? "" : "  (off)", ds_pending_value(app, key, NULL) ? "  (changing)" : "");
        (void)vw_ui_text(ui, x + bw + 10.0f, y + 2.0f, w * 0.40f, text, a->chat_model[0] ? vw_pal.ink : vw_pal.chord);
        {
            /* the conversation it continues, and a way to end it */
            const ds_session *open_chat = NULL;
            int limit = a->session_prompts > 0 ? a->session_prompts : s->browser.session_prompts;
            int k;
            float nx = x + bw + 10.0f + w * 0.40f + 10.0f;
            float nw = vw_ui_caps_width("New chat", ui->button) + 1.6f * ui->pad;
            for (k = 0; k < s->browser.session_count; ++k) {
                if (strcmp(s->browser.sessions[k].agent, a->id) == 0) open_chat = &s->browser.sessions[k];
            }
            if (open_chat != NULL) {
                (void)snprintf(text, sizeof(text), "chat %d/%d%s%s", open_chat->count, open_chat->limit > 0 ? open_chat->limit : limit,
                               open_chat->step[0] ? " in " : "", open_chat->step);
            } else if (limit <= 1) {
                (void)snprintf(text, sizeof(text), "a new chat every prompt");
            } else {
                (void)snprintf(text, sizeof(text), "no chat open; up to %d prompts per chat", limit);
            }
            (void)vw_ui_text(ui, nx, y + 2.0f, w * 0.24f, text, open_chat != NULL ? vw_pal.moss : vw_pal.chord);
            if (open_chat != NULL && vw_ui_button(ui, (vw_rect){nx + w * 0.24f + 6.0f, y, nw, h}, "New chat", false)) {
                char *q = ds_json_quote_alloc(a->id);
                if (q != NULL) {
                    (void)snprintf(text, sizeof(text), "\"id\": %s", q);
                    ds_send(app, "browser_new_chat", text, "the next prompt starts a new chat");
                    free(q);
                }
            }
        }
        {
            char label[48];
            float lw;
            (void)snprintf(label, sizeof(label), "List models on %s", a->site);
            lw = vw_ui_caps_width(label, ui->button) + 1.6f * ui->pad;
            if (vw_ui_button(ui, (vw_rect){x + w - lw, y, lw, h}, label, false)) {
                char *q = ds_json_quote_alloc(a->site);
                if (q != NULL) {
                    (void)snprintf(text, sizeof(text), "\"site\": %s", q);
                    ds_send(app, "browser_models", text, "opening the site and reading its model menu; sends nothing");
                    free(q);
                }
            }
        }
        y += h + 4.0f;
    }
    y += 6.0f;
    {
        /* prompts one conversation takes before a new chat starts */
        int limit = chosen->session_prompts > 0 ? chosen->session_prompts : s->browser.session_prompts;
        float bw = vw_ui_caps_width("Set", ui->button) + 1.6f * ui->pad;
        float bw2 = vw_ui_caps_width("Use the default", ui->button) + 1.6f * ui->pad;
        (void)snprintf(text, sizeof(text), "prompts per chat for %s: now %d%s (1: a new chat every prompt)", chosen->id, limit,
                       chosen->session_prompts > 0 ? "" : ", the browser's default");
        (void)vw_ui_caps(x, y, w, text, ui->label, vw_pal.chord);
        y += ui->line;
        dp_edit_box(app, DP_EDIT_SESSION, (vw_rect){x, y, 110.0f * ui->scale, h}, false);
        if (vw_ui_button(ui, (vw_rect){x + 110.0f * ui->scale + 8.0f, y, bw, h}, "Set", false)) {
            long n = strtol(dp_edit_text(&app->session_prompts), NULL, 10);
            if (n < 1 || n > 200) {
                ds_notice(app, "prompts per chat: a number from 1 to 200");
            } else {
                char *qid = ds_json_quote_alloc(chosen->id);
                if (qid != NULL) {
                    (void)snprintf(text, sizeof(text), "\"id\": %s, \"session_prompts\": %ld", qid, n);
                    ds_send(app, "model_set", text, "from the next chat");
                    free(qid);
                }
            }
        }
        if (vw_ui_button(ui, (vw_rect){x + 110.0f * ui->scale + bw + 16.0f, y, bw2, h}, "Use the default", false)) {
            char *qid = ds_json_quote_alloc(chosen->id);
            if (qid != NULL) {
                (void)snprintf(text, sizeof(text), "\"id\": %s, \"session_prompts\": 0", qid);
                ds_send(app, "model_set", text, "the browser's default (browser.session_prompts) from the next chat");
                free(qid);
            }
        }
        y += h + 10.0f;
    }
    (void)snprintf(text, sizeof(text), "chat model for %s (the label as the %s menu shows it)", chosen->id, chosen->site);
    (void)vw_ui_caps(x, y, w, text, ui->label, vw_pal.chord);
    y += ui->line;
    {
        float ew = w * 0.45f;
        float bw = vw_ui_caps_width("Set", ui->button) + 1.6f * ui->pad;
        float bw2 = vw_ui_caps_width("Use the site's default", ui->button) + 1.6f * ui->pad;
        const char *label = NULL;
        bool clear = false;
        dp_edit_box(app, DP_EDIT_CHAT_MODEL, (vw_rect){x, y, ew, h}, false);
        if (vw_ui_button(ui, (vw_rect){x + ew + 8.0f, y, bw, h}, "Set", false)) label = dp_edit_text(&app->chat_model);
        if (vw_ui_button(ui, (vw_rect){x + ew + bw + 16.0f, y, bw2, h}, "Use the site's default", false)) clear = true;
        y += h + 8.0f;
        /* what the site's menu offered when last listed: one click sets it */
        {
            const ds_site_models *m = NULL;
            int k;
            for (k = 0; k < s->browser.site_models_count; ++k) {
                if (strcmp(s->browser.site_models[k].site, chosen->site) == 0) m = &s->browser.site_models[k];
            }
            if (m == NULL || m->count == 0) {
                (void)snprintf(text, sizeof(text), "no model list for %s yet: List models on %s reads it from the signed-in page", chosen->site, chosen->site);
                (void)vw_ui_text(ui, x, y, w, text, vw_pal.chord);
                y += ui->line;
            } else {
                float cx = x;
                (void)snprintf(text, sizeof(text), "the %s menu at %s%s%s:", chosen->site, m->time[0] ? m->time + (strlen(m->time) > 11 ? 11 : 0) : "?",
                               m->current[0] ? ", showing " : "", m->current);
                (void)vw_ui_text(ui, x, y, w, text, vw_pal.chord);
                y += ui->line + 2.0f;
                for (k = 0; k < m->count && y < area.y + area.h - h; ++k) {
                    float cw = vw_ui_caps_width(m->models[k], ui->button) + 1.6f * ui->pad;
                    bool current = strcmp(m->models[k], chosen->chat_model) == 0;
                    if (cx + cw > x + w) {
                        cx = x;
                        y += h + 4.0f;
                        if (y >= area.y + area.h - h) break;
                    }
                    if (vw_ui_button(ui, (vw_rect){cx, y, cw, h}, m->models[k], current) && !current) {
                        label = m->models[k];
                        vw_editor_set(&app->chat_model, m->models[k]);
                    }
                    cx += cw + 6.0f;
                }
                y += h + 6.0f;
            }
        }
        if (label != NULL || clear) {
            char *qid = ds_json_quote_alloc(chosen->id);
            char *qlabel = ds_json_quote_alloc(clear ? "" : label);
            char key[96];
            if (qid != NULL && qlabel != NULL) {
                (void)snprintf(key, sizeof(key), "chat_model:%s", chosen->id);
                (void)snprintf(text, sizeof(text), "\"id\": %s, \"chat_model\": %s", qid, qlabel);
                ds_send_keyed(app, "model_set", text, clear ? "the site's default model from the next chat" : "this chat model from the next chat (Probe checks it can be selected)",
                              key, 1);
                if (clear) vw_editor_set(&app->chat_model, "");
            }
            free(qid);
            free(qlabel);
        }
    }
}

/* Local models: Hugging Face GGUF repositories pulled into Ollama. */
static void dp_letter_toggle(vw_ui *ui, vw_rect r, const char *letter, bool *on)
{
    bool hot = vw_ui_hover(ui, r);
    vw_gl_rect(r, *on ? vw_pal.moss : (hot ? vw_pal.panel_hot : vw_pal.paper));
    vw_gl_frame(r, 1.0f, *on ? vw_pal.moss : vw_pal.ink);
    vw_ui_text_center(r.x + r.w / 2.0f, r.y + (r.h - vw_gl_line_height(ui->label)) / 2.0f, r.w, letter, ui->label, *on ? vw_pal.paper : vw_pal.ink);
    if (vw_ui_click(ui, r)) *on = !*on;
}

static void dp_send_pull(ds_app *app, const char *name, const char *id)
{
    static const char *const roles[4] = {"planner", "executor", "verifier", "finalizer"};
    char roles_text[120] = "";
    char fields[900];
    char *qname = ds_json_quote_alloc(name);
    char *qid = ds_json_quote_alloc(id != NULL ? id : "");
    long ctx = strtol(dp_edit_text(&app->pull_ctx), NULL, 10);
    int k;
    for (k = 0; k < 4; ++k) {
        if (!app->pull_roles[k]) continue;
        (void)snprintf(roles_text + strlen(roles_text), sizeof(roles_text) - strlen(roles_text), "%s\"%s\"", roles_text[0] ? ", " : "", roles[k]);
    }
    if (roles_text[0] == '\0') {
        ds_notice(app, "pick at least one role for the new model (P E V F)");
    } else if (qname != NULL && qid != NULL) {
        (void)snprintf(fields, sizeof(fields), "\"name\": %s, \"id\": %s, \"roles\": [%s], \"num_ctx\": %ld", qname, qid, roles_text, ctx > 0 ? ctx : 0L);
        ds_send(app, "ollama_pull", fields, "Ollama is pulling the model; the progress is below (a large file takes a while)");
    }
    free(qname);
    free(qid);
}

static void dp_agents_local(ds_app *app, vw_rect area, float top)
{
    vw_ui *ui = &app->ui;
    const ds_snapshot *s = app->snap;
    const ds_metrics *mt = &s->metrics;
    float x = area.x + ui->pad;
    float y = top;
    float w = area.w - 2.0f * ui->pad;
    float h = ui->row - 4.0f;
    char text[700];
    int i;
    y = dw_group_heading(ui, x, y, w, "A LOCAL MODEL FROM HUGGING FACE");
    y = dw_wrap(x, y, w, "Ollama pulls a GGUF repository from Hugging Face by name (hf.co/user/repo:QUANT). Paste a repository, user/repo or its URL, and list its quantizations; or type an Ollama name (qwen2.5-coder:14b, hf.co/...) and pull it as it is. The pulled model is registered with the roles, context and id below.",
                ui->small, vw_pal.chord, 2.0f) + 6.0f;
    {
        float ew = w * 0.52f;
        float bw = vw_ui_caps_width("List quantizations", ui->button) + 1.6f * ui->pad;
        float bw2 = vw_ui_caps_width("Pull this name", ui->button) + 1.6f * ui->pad;
        dp_edit_box(app, DP_EDIT_HF_REPO, (vw_rect){x, y, ew, h}, false);
        if (vw_ui_button(ui, (vw_rect){x + ew + 8.0f, y, bw, h}, "List quantizations", false)) {
            char *q = ds_json_quote_alloc(dp_edit_text(&app->hf_repo));
            if (dp_edit_text(&app->hf_repo)[0] == '\0') ds_notice(app, "paste a Hugging Face repository first, for example bartowski/Qwen2.5-Coder-14B-Instruct-GGUF");
            else if (q != NULL) {
                (void)snprintf(text, sizeof(text), "\"repo\": %s", q);
                ds_send(app, "hf_files", text, "asking Hugging Face for the repository's GGUF files");
            }
            free(q);
        }
        if (vw_ui_button(ui, (vw_rect){x + ew + bw + 16.0f, y, bw2, h}, "Pull this name", false)) {
            if (dp_edit_text(&app->hf_repo)[0] == '\0') ds_notice(app, "type an Ollama model name first");
            else dp_send_pull(app, dp_edit_text(&app->hf_repo), dp_edit_text(&app->pull_id));
        }
        y += h + 8.0f;
    }
    {
        static const char *const letters[4] = {"P", "E", "V", "F"};
        float lx = x;
        float tw = 30.0f * ui->scale;
        int k;
        (void)vw_ui_caps(lx, y + 4.0f, 120.0f * ui->scale, "roles", ui->label, vw_pal.chord);
        lx += 70.0f * ui->scale;
        for (k = 0; k < 4; ++k) {
            dp_letter_toggle(ui, (vw_rect){lx, y, tw, h}, letters[k], &app->pull_roles[k]);
            lx += tw + 4.0f;
        }
        lx += 18.0f;
        (void)vw_ui_caps(lx, y + 4.0f, 120.0f * ui->scale, "context", ui->label, vw_pal.chord);
        lx += 80.0f * ui->scale;
        dp_edit_box(app, DP_EDIT_PULL_CTX, (vw_rect){lx, y, 110.0f * ui->scale, h}, false);
        lx += 110.0f * ui->scale + 18.0f;
        (void)vw_ui_caps(lx, y + 4.0f, 120.0f * ui->scale, "id", ui->label, vw_pal.chord);
        lx += 34.0f * ui->scale;
        dp_edit_box(app, DP_EDIT_PULL_ID, (vw_rect){lx, y, 260.0f * ui->scale, h}, false);
        lx += 260.0f * ui->scale + 12.0f;
        if (mt->gpu_present) {
            (void)snprintf(text, sizeof(text), "empty id: derived from the name. GPU %s, %.1f GB", mt->gpu_name, mt->gpu_mem_total * 1048576.0 / 1e9);
        } else {
            (void)snprintf(text, sizeof(text), "empty id: derived from the name");
        }
        (void)vw_ui_text(ui, lx, y + 2.0f, x + w - lx, text, vw_pal.chord);
        y += h + 10.0f;
    }
    if (s->pull_count > 0) {
        y = dw_group_heading(ui, x, y, w, "PULLS");
        for (i = s->pull_count - 1; i >= 0; --i) {
            const ds_pull *p = &s->pulls[i];
            bool active = !p->done && p->error[0] == '\0' && strcmp(p->status, "cancelled") != 0;
            float bar = w * 0.25f;
            (void)vw_ui_text(ui, x, y + 2.0f, w * 0.42f, p->name, vw_pal.ink);
            vw_ui_bar((vw_rect){x + w * 0.43f, y + 6.0f, bar, h - 12.0f}, p->done ? 1.0 : p->fraction, p->error[0] ? vw_pal.rust : vw_pal.moss, vw_pal.panel_hot);
            if (p->error[0] != '\0') (void)snprintf(text, sizeof(text), "%.200s", p->error);
            else if (p->total > 0) (void)snprintf(text, sizeof(text), "%s  %.2f / %.2f GB  %.0f s", p->done ? "done, registered" : p->status, p->completed / 1e9, p->total / 1e9, p->elapsed_s);
            else (void)snprintf(text, sizeof(text), "%s  %.0f s", p->done ? "done, registered" : p->status, p->elapsed_s);
            (void)vw_ui_text(ui, x + w * 0.43f + bar + 10.0f, y + 2.0f, w * 0.32f - 90.0f, text, p->error[0] ? vw_pal.rust : (p->done ? vw_pal.moss : vw_pal.ink));
            if (active) {
                float cw = vw_ui_caps_width("Cancel", ui->button) + 1.6f * ui->pad;
                if (vw_ui_button(ui, (vw_rect){x + w - cw, y, cw, h}, "Cancel", false)) {
                    char *q = ds_json_quote_alloc(p->name);
                    if (q != NULL) {
                        (void)snprintf(text, sizeof(text), "\"name\": %s", q);
                        ds_send(app, "ollama_pull_cancel", text, "cancelling; Ollama keeps the part it has and resumes it next time");
                        free(q);
                    }
                }
            }
            y += h + 4.0f;
        }
        y += 6.0f;
    }
    if (s->hub.repo[0] != '\0') {
        static const int chars[] = {10, 9, 62, 26, 0, 0};
        static const char *const titles[] = {"quant", "size", "ollama name", "id", "note", ""};
        vw_table t;
        vw_rect row;
        (void)snprintf(text, sizeof(text), "%s, listed at %s%s", s->hub.repo, s->hub.time[0] ? s->hub.time + (strlen(s->hub.time) > 11 ? 11 : 0) : "?",
                       s->hub.projector ? " (it also has a vision projector file, not pulled)" : "");
        y = dw_group_heading(ui, x, y, w, text);
        if (s->hub.error[0] != '\0') {
            y = dw_wrap(x, y, w, s->hub.error, ui->small, vw_pal.rust, 2.0f) + 4.0f;
        }
        if (s->hub.count > 0) {
            int rows = (int)((area.y + area.h - y) / ui->row) - 1;
            vw_table_begin(ui, &t, (vw_rect){x, y, w, ui->row * (float)(rows > 1 ? rows : 1)}, chars, 6, 0);
            vw_table_header(ui, &t, titles);
            for (i = 0; i < s->hub.count; ++i) {
                const ds_hub_file *f = &s->hub.files[i];
                if (!vw_table_row(ui, &t, &row)) continue;
                vw_table_cell(ui, &t, 0, f->quant[0] ? f->quant : "?", vw_pal.ink);
                (void)snprintf(text, sizeof(text), "%.1f GB", f->size / 1e9);
                vw_table_cell(ui, &t, 1, text, vw_pal.ink);
                vw_table_cell(ui, &t, 2, f->name, vw_pal.ink);
                vw_table_cell(ui, &t, 3, f->id, vw_pal.chord);
                vw_table_cell(ui, &t, 4, f->note, strstr(f->note, "CPU") != NULL || !f->pullable ? vw_pal.umber : vw_pal.chord);
                if (f->pullable) {
                    float pw = vw_ui_caps_width("Pull", ui->button) + 1.6f * ui->pad;
                    if (vw_ui_button(ui, (vw_rect){row.x + row.w - pw - 2.0f, row.y + 2.0f, pw, row.h - 4.0f}, "Pull", false)) {
                        dp_send_pull(app, f->name, dp_edit_text(&app->pull_id)[0] ? dp_edit_text(&app->pull_id) : f->id);
                    }
                }
            }
            (void)vw_table_end(ui, &t);
        }
    }
}

/* ---------------------------------------------------------------------- */
/* Setup: the settings a new installation needs (config.SETUP_FIELDS, from
 * the worker) and the checks with their fixes and action buttons.          */

static const char *dp_setup_action_label(const char *action)
{
    if (strcmp(action, "setup_identity") == 0) return "Fill from the GitHub CLI";
    if (strcmp(action, "setup_fork") == 0) return "Create the fork";
    if (strcmp(action, "setup_clone") == 0) return "Clone the project";
    if (strcmp(action, "setup_cache") == 0) return "Fetch the Mathlib cache";
    return NULL;
}

static const char *dp_setup_action_notice(const char *action)
{
    if (strcmp(action, "setup_identity") == 0) return "asking gh for your login and noreply address";
    if (strcmp(action, "setup_fork") == 0) return "creating your fork on GitHub with gh (nothing is pushed)";
    if (strcmp(action, "setup_clone") == 0) return "cloning the project, then fetching the Mathlib cache: several minutes; the top line says what runs";
    if (strcmp(action, "setup_cache") == 0) return "fetching the Mathlib cache: several minutes and a few GB";
    return "";
}

/* What a field holds here: the editor's text, a changed bool or choice, or the worker's value. */
static const char *dp_setup_value(ds_app *app, int i)
{
    const ds_setup_field *f = &app->snap->setup.fields[i];
    if (strcmp(f->kind, "text") == 0 || strcmp(f->kind, "int") == 0) return dp_edit_text(&app->setup_edit[i]);
    if (app->setup_local[i][0] != '\0') return app->setup_local[i];
    return f->value;
}

static bool dp_setup_dirty(ds_app *app, int i)
{
    return strcmp(dp_setup_value(app, i), app->snap->setup.fields[i].value) != 0;
}

static void dp_setup_save(ds_app *app)
{
    const ds_setup *u = &app->snap->setup;
    size_t cap = 256;
    char *fields;
    char *values;
    int i;
    int n = 0;
    for (i = 0; i < u->field_count; ++i) cap += strlen(dp_setup_value(app, i)) * 6 + 80;
    values = (char *)malloc(cap);
    fields = (char *)malloc(cap + 32);
    if (values == NULL || fields == NULL) {
        free(values);
        free(fields);
        return;
    }
    values[0] = '\0';
    for (i = 0; i < u->field_count; ++i) {
        const ds_setup_field *f = &u->fields[i];
        const char *v = dp_setup_value(app, i);
        char *qk;
        char *qv = NULL;
        bool number = false;
        if (!dp_setup_dirty(app, i)) continue;
        if (strcmp(f->kind, "int") == 0) {
            const char *p = v;
            number = *p != '\0';
            if (*p == '-') ++p;
            for (; *p != '\0'; ++p) {
                if (*p < '0' || *p > '9') number = false;
            }
        }
        qk = ds_json_quote_alloc(f->key);
        if (!(strcmp(f->kind, "bool") == 0 || number)) qv = ds_json_quote_alloc(v);
        if (qk != NULL) {
            (void)snprintf(values + strlen(values), cap - strlen(values), "%s%s: %s", n ? ", " : "", qk, qv != NULL ? qv : v);
            n++;
        }
        free(qk);
        free(qv);
    }
    if (n > 0) {
        char notice[DS_PATH + 64];
        (void)snprintf(fields, cap + 32, "\"values\": {%s}", values);
        (void)snprintf(notice, sizeof(notice), "saving %d setting%s to %s", n, n == 1 ? "" : "s", u->config_path);
        ds_send(app, "config_set", fields, notice); /* a changed toggle stays until the worker shows it */
    }
    free(values);
    free(fields);
}

void ds_plate_setup(ds_app *app, vw_rect area)
{
    vw_ui *ui = &app->ui;
    const ds_snapshot *s = app->snap;
    const ds_setup *u = &s->setup;
    float x = area.x + ui->pad;
    float y = area.y + ui->pad;
    float w = area.w - 2.0f * ui->pad;
    float h = ui->row - 4.0f;
    float lw = w * 0.50f;
    float rx = x + lw + 28.0f * ui->scale;
    float rw = x + w - rx;
    float label_w = 200.0f * ui->scale;
    char text[1200];
    const char *group = "";
    int i;
    int dirty = 0;
    int todo = 0;
    int hover = -1;
    if (!s->loaded || s->stale) {
        y = dw_group_heading(ui, x, y, w, "THE WORKER IS NOT RUNNING");
        y = dw_wrap(x, y, w, "Start it in a terminal: bash scripts/start-worker.sh (the first time, it writes config/dragonslayer.json and config/models.json from the examples). Setup fills in here once it answers.",
                    ui->font, vw_pal.ink, 3.0f);
        return;
    }
    if (!u->present) {
        (void)vw_ui_text(ui, x, y, w, "this worker is older than the canvas and has no Setup: stop it and start it again from this tree", vw_pal.rust);
        return;
    }
    for (i = 0; i < u->check_count; ++i) {
        if (strcmp(u->checks[i].state, "bad") == 0) todo++;
    }
    /* the banner */
    {
        vw_rect band = {x, y, w, h + 8.0f};
        bool ready = u->ready;
        vw_gl_rect(band, vw_alpha(ready ? vw_pal.moss : vw_pal.rust, 0.14f));
        vw_gl_frame(band, 1.0f, ready ? vw_pal.moss : vw_pal.rust);
        if (!u->checked) (void)snprintf(text, sizeof(text), "CHECKING THE SETUP...");
        else if (ready) (void)snprintf(text, sizeof(text), "READY: the worker can take steps (Run)");
        else (void)snprintf(text, sizeof(text), "SETUP NEEDED: %d to do before the first step", todo > 0 ? todo : 1);
        (void)vw_ui_caps(x + 12.0f, y + 8.0f, w * 0.45f, text, ui->label, ready ? vw_pal.moss : vw_pal.rust);
        (void)snprintf(text, sizeof(text), "%s%s%s", u->task[0] ? u->task : "settings in ", u->task[0] ? "" : u->config_path,
                       u->pending[0] ? "" : "");
        (void)vw_ui_text(ui, x + w * 0.45f, y + 6.0f, w * 0.55f - 12.0f, text, u->task[0] ? vw_pal.umber : vw_pal.chord);
        y += band.h + 12.0f;
    }
    {
        float top = y;
        /* the settings, grouped; the editors follow the worker's values until edited */
        for (i = 0; i < u->field_count; ++i) {
            const ds_setup_field *f = &u->fields[i];
            bool editable = strcmp(f->kind, "text") == 0 || strcmp(f->kind, "int") == 0;
            vw_rect row;
            float cx = x + label_w;
            float cw = lw - label_w - 90.0f * ui->scale;
            if (app->setup_local[i][0] != '\0' && strcmp(app->setup_local[i], f->value) == 0) app->setup_local[i][0] = '\0';
            if (editable && strcmp(app->setup_synced[i], f->value) != 0) {
                if (strcmp(dp_edit_text(&app->setup_edit[i]), app->setup_synced[i]) == 0 && app->focus_editor != DP_EDIT_SETUP + i) {
                    vw_editor_set(&app->setup_edit[i], f->value);
                }
                (void)snprintf(app->setup_synced[i], sizeof(app->setup_synced[i]), "%s", f->value);
            }
            if (strcmp(group, f->group) != 0) {
                char head[48];
                size_t k;
                if (group[0] != '\0') y += 8.0f;
                group = f->group;
                for (k = 0; k + 1 < sizeof(head) && group[k] != '\0'; ++k) head[k] = (char)toupper((unsigned char)group[k]);
                head[k] = '\0';
                y = dw_group_heading(ui, x, y, lw, head) + 2.0f;
            }
            row = (vw_rect){x, y, lw, h};
            if (vw_ui_hover(ui, row)) hover = i;
            (void)vw_ui_caps(x, y + 5.0f, label_w - 8.0f, f->label, ui->label, dp_setup_dirty(app, i) ? vw_pal.umber : vw_pal.chord);
            if (editable) {
                dp_edit_box(app, DP_EDIT_SETUP + i, (vw_rect){cx, y, cw, h}, false);
                if (dp_edit_text(&app->setup_edit[i])[0] == '\0' && f->shown[0] != '\0' && app->focus_editor != DP_EDIT_SETUP + i) {
                    (void)snprintf(text, sizeof(text), "%s (from the handle)", f->shown);
                    (void)vw_ui_text(ui, cx + 8.0f, y + 2.0f, cw - 16.0f, text, vw_pal.chord);
                }
            } else if (strcmp(f->kind, "bool") == 0) {
                bool on = strcmp(dp_setup_value(app, i), "true") == 0;
                if (dw_toggle_box(ui, (vw_rect){cx, y + 2.0f, 44.0f * ui->scale, h - 4.0f}, on, true)) {
                    (void)snprintf(app->setup_local[i], sizeof(app->setup_local[i]), "%s", on ? "false" : "true");
                }
            } else {
                float bx = cx;
                int k;
                for (k = 0; k < f->choice_count; ++k) {
                    float bw = vw_ui_caps_width(f->choices[k], ui->button) + 1.6f * ui->pad;
                    bool active = strcmp(dp_setup_value(app, i), f->choices[k]) == 0;
                    if (vw_ui_button(ui, (vw_rect){bx, y, bw, h}, f->choices[k], active) && !active) {
                        (void)snprintf(app->setup_local[i], sizeof(app->setup_local[i]), "%s", f->choices[k]);
                    }
                    bx += bw + 4.0f;
                }
            }
            if (strcmp(f->applies, "now") != 0) {
                (void)vw_ui_text_font(cx + cw + 8.0f, y + 4.0f, 86.0f * ui->scale, f->applies, ui->small, vw_pal.chord);
            }
            if (dp_setup_dirty(app, i)) dirty++;
            y += h + 4.0f;
        }
        if (hover < 0 && app->focus_editor >= DP_EDIT_SETUP && app->focus_editor < DP_EDIT_SETUP + u->field_count) hover = app->focus_editor - DP_EDIT_SETUP;
        app->setup_hover = hover;
        y += 6.0f;
        {
            float bw = vw_ui_caps_width("Saved", ui->button) + 2.0f * ui->pad;
            float bw2 = vw_ui_caps_width("Revert", ui->button) + 1.6f * ui->pad;
            if (vw_ui_button(ui, (vw_rect){x, y, bw, h}, dirty ? "Save" : "Saved", dirty > 0) && dirty > 0) {
                dp_setup_save(app);
                dp_focus(app, 0);
            }
            if (dirty > 0 && vw_ui_button(ui, (vw_rect){x + bw + 8.0f, y, bw2, h}, "Revert", false)) {
                for (i = 0; i < u->field_count; ++i) {
                    app->setup_local[i][0] = '\0';
                    vw_editor_set(&app->setup_edit[i], u->fields[i].value);
                }
                dp_focus(app, 0);
            }
            if (dirty > 0) (void)snprintf(text, sizeof(text), "%d changed: Save writes them to %s", dirty, u->config_path);
            else if (u->pending[0] != '\0') (void)snprintf(text, sizeof(text), "saved; %s apply after the step in hand", u->pending);
            else (void)snprintf(text, sizeof(text), "hover a setting for what it does");
            (void)vw_ui_text(ui, x + bw + bw2 + 20.0f, y + 2.0f, lw - bw - bw2 - 20.0f, text, dirty ? vw_pal.umber : vw_pal.chord);
            y += h + 8.0f;
        }
        if (hover >= 0) {
            const ds_setup_field *f = &u->fields[hover];
            (void)snprintf(text, sizeof(text), "%s: %s%s%s.", f->label, f->help, strcmp(f->applies, "now") ? "; applies at the " : "",
                           strcmp(f->applies, "now") ? f->applies : "");
            (void)dw_wrap(x, y, lw, text, ui->small, vw_pal.ink, 2.0f);
        }
        y = top;
    }
    /* the checks */
    {
        float bw = vw_ui_caps_width("Check again", ui->button) + 1.6f * ui->pad;
        (void)snprintf(text, sizeof(text), "CHECKS%s%s", u->time[0] ? " AT " : "", u->time[0] ? (strlen(u->time) > 11 ? u->time + 11 : u->time) : "");
        y = dw_group_heading(ui, rx, y, rw - bw - 10.0f, text);
        if (vw_ui_button(ui, (vw_rect){rx + rw - bw, y - ui->line - 2.0f, bw, h}, "Check again", false)) {
            ds_send(app, "setup_check", NULL, "checking: gh, the fork, the clone, Lean, the models");
        }
        y += 4.0f;
        for (i = 0; i < u->check_count && y < area.y + area.h - ui->line; ++i) {
            const ds_setup_check *k = &u->checks[i];
            const vw_color *c = strcmp(k->state, "ok") == 0 ? &vw_pal.moss : (strcmp(k->state, "bad") == 0 ? &vw_pal.rust : &vw_pal.umber);
            const char *action = k->action[0] ? dp_setup_action_label(k->action) : NULL;
            float aw = action != NULL ? vw_ui_caps_width(action, ui->button) + 1.6f * ui->pad : 0.0f;
            vw_gl_disc(rx + 6.0f, y + 9.0f, 5.0f * ui->scale, *c);
            (void)vw_ui_caps(rx + 20.0f, y + 2.0f, 180.0f * ui->scale, k->label, ui->label, vw_pal.ink);
            if (action != NULL && strcmp(k->state, "ok") != 0) {
                if (vw_ui_button(ui, (vw_rect){rx + rw - aw, y - 2.0f, aw, h}, action, false)) {
                    ds_send(app, k->action, NULL, dp_setup_action_notice(k->action));
                }
            }
            y = dw_wrap(rx + 20.0f + 180.0f * ui->scale, y, rw - 20.0f - 180.0f * ui->scale - (aw > 0.0f ? aw + 10.0f : 0.0f), k->text,
                        ui->small, strcmp(k->state, "ok") == 0 ? vw_pal.ink : *c, 2.0f);
            if (k->fix[0] != '\0' && strcmp(k->state, "ok") != 0) {
                y = dw_wrap(rx + 20.0f + 180.0f * ui->scale, y, rw - 20.0f - 180.0f * ui->scale, k->fix, ui->small, vw_pal.chord, 2.0f);
            }
            y += 8.0f;
        }
        if (u->check_count == 0) {
            (void)vw_ui_text(ui, rx, y, rw, u->checked ? "no checks" : "the worker is checking (gh, the clone, Lean, the models)", vw_pal.chord);
        } else if (y < area.y + area.h - 4.0f * ui->line) {
            y = dw_group_heading(ui, rx, y + 10.0f, rw, "NEXT") + 2.0f;
            (void)dw_wrap(rx, y, rw,
                          u->ready ? "Press Run (top bar, or Space): the worker takes a step from the desk and starts rounds. A proof that Lean and "
                                     "the verifiers accept is announced; the push, the pull request and Mark submitted stay with you (Controls)."
                                   : "Work down the red items: each says what is wrong, and the button beside it does the fix. A yellow item works "
                                     "with a limit. Settings marked next step apply when the worker takes its next step; Check again after a fix.",
                          ui->small, vw_pal.ink, 2.0f);
        }
    }
}

void ds_plate_agents(ds_app *app, vw_rect area)
{
    vw_ui *ui = &app->ui;
    static const char *const tabs[3] = {"Models", "Web chats", "Local models"};
    float x = area.x + ui->pad;
    float y = area.y + ui->pad;
    float h = ui->row - 4.0f;
    int k;
    for (k = 0; k < 3; ++k) {
        float bw = vw_ui_caps_width(tabs[k], ui->button) + 2.4f * ui->pad;
        if (vw_ui_button(ui, (vw_rect){x, y, bw, h}, tabs[k], app->agents_tab == k) && app->agents_tab != k) {
            app->agents_tab = k;
            dp_focus(app, 0);
        }
        x += bw + 6.0f;
    }
    y += h + 10.0f;
    if (app->agents_tab == 1) dp_agents_web(app, area, y);
    else if (app->agents_tab == 2) dp_agents_local(app, area, y);
    else dp_agents_table(app, area, y);
}

/* ---------------------------------------------------------------------- */
/* The controls                                                            */
/* ---------------------------------------------------------------------- */

void ds_plate_controls(ds_app *app, vw_rect area)
{
    vw_ui *ui = &app->ui;
    const ds_snapshot *s = app->snap;
    float x = area.x + ui->pad;
    float y = area.y + ui->pad;
    float w = area.w - 2.0f * ui->pad;
    float h = ui->row - 4.0f;
    float col = w / 2.0f - 12.0f;
    float bx;
    char text[700];
    y = dw_group_heading(ui, x, y, col, "THE WORKER");
    bx = x;
    {
        bool running = ds_effective_running(app);
        const char *label = ds_run_label(app);
        float bw = vw_ui_caps_width(label, ui->button) + 1.6f * ui->pad;
        vw_rect rb = {bx, y, bw, h};
        if (vw_ui_button(ui, rb, label, running)) {
            ds_send_keyed(app, running ? "pause" : "run", NULL,
                          running ? "pausing: the running action ends first (Stop round ends it now)" : "running", "running", running ? 0 : 1);
        }
        if (ds_pending_value(app, "running", NULL) || (!s->running && ds_worker_busy(s))) dp_pending_mark(ui, rb);
        bx += bw + 6.0f;
        bw = vw_ui_caps_width("Stop round", ui->button) + 1.6f * ui->pad;
        if (vw_ui_button(ui, (vw_rect){bx, y, bw, h}, "Stop round", false)) {
            ds_send(app, "stop", NULL, "stopping: the running model call, check or command ends now");
        }
        bx += bw + 6.0f;
        bw = vw_ui_caps_width("Take step", ui->button) + 1.6f * ui->pad;
        if (vw_ui_button(ui, (vw_rect){bx, y, bw, h}, "Take step", s->want_step)) ds_send(app, "take_step", "\"hard\": false", "asking the desk for a step");
        bx += bw + 6.0f;
        bw = vw_ui_caps_width("Take a hard one", ui->button) + 1.6f * ui->pad;
        if (vw_ui_button(ui, (vw_rect){bx, y, bw, h}, "Take a hard one", false)) ds_send(app, "take_step", "\"hard\": true", "asking the desk for an open problem");
    }
    y += h + 6.0f;
    (void)snprintf(text, sizeof(text), "%s / %s", s->loaded ? s->mode : "no snapshot", s->status);
    y = dw_wrap(x, y, col, text, ui->small, vw_pal.chord, 2.0f) + 10.0f;
    y = dw_group_heading(ui, x, y, col, "THE STEP");
    if (s->step.held) {
        float sw = 220.0f * ui->scale;
        float bw = vw_ui_caps_width("Release", ui->button) + 1.6f * ui->pad;
        (void)snprintf(text, sizeof(text), "%s (%s), %d rounds; give it back with the reason that fits:", s->step.id, s->step.state, s->step.rounds);
        y = dw_wrap(x, y, col, text, ui->font, vw_pal.ink, 2.0f) + 4.0f;
        app->release_choice = vw_ui_select(ui, 702, (vw_rect){x, y, sw, h}, dp_reasons, 7, app->release_choice, true);
        if (vw_ui_button(ui, (vw_rect){x + sw + 8.0f, y, bw, h}, "Release", false)) {
            (void)snprintf(text, sizeof(text), "\"reason\": \"%s\"", dp_reasons[app->release_choice]);
            ds_send(app, "release", text, "releasing the step; its work is archived");
        }
        bx = x + sw + bw + 16.0f;
        bw = vw_ui_caps_width("Write zip now", ui->button) + 1.6f * ui->pad;
        if (vw_ui_button(ui, (vw_rect){bx, y, bw, h}, "Write zip now", false)) ds_send(app, "zip", NULL, "writing the step's zip into the archive");
        y += h + 6.0f;
        (void)vw_ui_text(ui, x, y, col, "other and out_of_time keep the step away from this handle for an hour; missing_lemma asks the desk for smaller steps",
                         vw_pal.chord);
        y += ui->line + 8.0f;
    } else {
        (void)vw_ui_text(ui, x, y, col, "no step is held", vw_pal.chord);
        y += ui->line + 8.0f;
    }
    y = dw_group_heading(ui, x, y, col, "THE PROOF");
    if (s->step.held && (strcmp(s->step.state, "checked") == 0 || strcmp(s->step.state, "pushed") == 0)) {
        float bw;
        (void)snprintf(text, sizeof(text), "%s was checked locally at %s. Branch %s%s%s.", s->step.id, s->step.checked_at,
                       s->publish.branch, s->publish.pushed_at[0] ? ", pushed at " : " not pushed yet", s->publish.pushed_at[0] ? s->publish.pushed_at : "");
        y = dw_wrap(x, y, col, text, ui->font, vw_pal.moss, 2.0f) + 4.0f;
        bx = x;
        bw = vw_ui_caps_width("Push to fork", ui->button) + 1.6f * ui->pad;
        if (vw_ui_button(ui, (vw_rect){bx, y, bw, h}, "Push to fork", strcmp(s->step.state, "checked") == 0)) ds_send(app, "push", NULL, "pushing the one-file branch");
        bx += bw + 6.0f;
        bw = vw_ui_caps_width("Copy PR command", ui->button) + 1.6f * ui->pad;
        if (vw_ui_button(ui, (vw_rect){bx, y, bw, h}, "Copy PR command", false)) {
            (void)vw_platform_copy(s->publish.pr_hint != NULL ? s->publish.pr_hint : "");
            ds_notice(app, "the gh pr create command is on the clipboard");
        }
        bx += bw + 6.0f;
        bw = vw_ui_caps_width("Mark submitted", ui->button) + 1.6f * ui->pad;
        if (vw_ui_button(ui, (vw_rect){bx, y, bw, h}, "Mark submitted", strcmp(s->step.state, "pushed") == 0)) {
            ds_send(app, "mark_submitted", NULL, "telling the desk the pull request is open; the step is archived");
        }
        y += h + 6.0f;
        y = dw_wrap(x, y, col, s->publish.pr_hint != NULL ? s->publish.pr_hint : "", ui->mono, vw_pal.ink, 2.0f) + 4.0f;
        (void)vw_ui_text(ui, x, y, col, "open the pull request in a terminal with that command, then mark it submitted", vw_pal.chord);
        y += ui->line + 8.0f;
    } else {
        (void)vw_ui_text(ui, x, y, col, "nothing checked yet; a checked proof lights the band under the top bar and this group", vw_pal.chord);
        y += ui->line + 8.0f;
    }
    y = dw_group_heading(ui, x, y, col, "A NOTE FOR THE PLANNER (GOES INTO EVERY FOLLOWING PLAN)");
    {
        vw_rect box = {x, y, col - 90.0f * ui->scale, 3.0f * ui->mono_line + 8.0f};
        if (!app->editors_loaded) {
            vw_editor_set(&app->note, s->operator_note);
            app->editors_loaded = true;
        }
        dp_edit_box(app, DP_EDIT_NOTE, box, true);
        if (vw_ui_button(ui, (vw_rect){x + col - 80.0f * ui->scale, y, 80.0f * ui->scale, h}, "Apply", false)) {
            char *q = ds_json_quote_alloc(dp_edit_text(&app->note));
            if (q != NULL) {
                (void)snprintf(text, sizeof(text), "\"text\": %.600s", q);
                ds_send(app, "note", text, "the note goes into the next plans");
                free(q);
            }
        }
        y += box.h + 12.0f;
    }
    /* the right column: the host */
    x = area.x + ui->pad + col + 24.0f;
    y = area.y + ui->pad;
    y = dw_group_heading(ui, x, y, col, "THE HOST");
    (void)snprintf(text, sizeof(text), "handle %s", s->handle);
    y = dp_label_value(ui, x, y, 90.0f, col, "GitHub", s->handle, vw_pal.ink);
    y = dp_label_value(ui, x, y, 90.0f, col, "fork", s->fork, vw_pal.ink);
    y = dp_label_value(ui, x, y, 90.0f, col, "upstream", s->upstream, vw_pal.ink);
    y = dp_label_value(ui, x, y, 90.0f, col, "desk", s->desk, vw_pal.ink);
    y = dp_label_value(ui, x, y, 90.0f, col, "checkout", s->repo, vw_pal.ink);
    {
        /* the clone follows upstream main before each new step; this does it now */
        float bw = vw_ui_caps_width("Update the clone from upstream", ui->button) + 1.6f * ui->pad;
        if (vw_ui_button(ui, (vw_rect){x + 90.0f * ui->scale, y, bw, ui->row - 4.0f}, "Update the clone from upstream", false)) {
            ds_send(app, "repo_sync", NULL, "fast-forwarding the project clone to upstream main between actions (the log says what it did)");
        }
        y += ui->row + 2.0f;
    }
    y = dp_label_value(ui, x, y, 90.0f, col, "state", s->state_dir[0] ? s->state_dir : app->state_dir, vw_pal.ink);
    y = dp_label_value(ui, x, y, 90.0f, col, "lean", s->preflight_lean ? s->preflight_lean_detail : "not usable", s->preflight_lean ? vw_pal.ink : vw_pal.rust);
    y = dp_label_value(ui, x, y, 90.0f, col, "sandbox", s->preflight_sandbox, strstr(s->preflight_sandbox, "network none") != NULL ? vw_pal.ink : vw_pal.umber);
    y = dp_label_value(ui, x, y, 90.0f, col, "sched", s->preflight_sched, vw_pal.ink);
    (void)snprintf(text, sizeof(text), "git %s, gh %s, node %s", s->preflight_git ? "yes" : "no", s->preflight_gh ? "yes" : "no", s->preflight_node ? "yes" : "no");
    y = dp_label_value(ui, x, y, 90.0f, col, "tools", text, vw_pal.ink);
    y += 8.0f;
    y = dw_group_heading(ui, x, y, col, "WHAT THE WORKER NEVER DOES ON ITS OWN");
    (void)dw_wrap(x, y, col,
                  "It does not push, does not open the pull request, and does not tell the desk 'submitted'. A checked proof waits for you: push "
                  "from here, run the gh command, then mark it submitted. Releasing a step with a reason is also yours, except the six-hour "
                  "ceiling (released as out_of_time) and a lease the desk ended (archived as lost). With publish.auto_push on, the push happens by itself.",
                  ui->font, vw_pal.ink, 2.0f);
}

/* ---------------------------------------------------------------------- */
/* The relay                                                               */
/* ---------------------------------------------------------------------- */

void ds_plate_relay(ds_app *app, vw_rect area)
{
    vw_ui *ui = &app->ui;
    const ds_snapshot *s = app->snap;
    const ds_relay *r = &s->relay;
    float x = area.x + ui->pad;
    float y = area.y + ui->pad;
    float w = area.w - 2.0f * ui->pad;
    float h = ui->row - 4.0f;
    char text[600];
    int i;
    if (!r->pending) {
        (void)vw_ui_text(ui, x, y, w, "no web chat request is pending", vw_pal.ink);
        y += ui->line + 6.0f;
        y = dw_wrap(x, y, w,
                    "A model with provider relay (the registry's web-chat entry, enabled as a verifier by default) makes the worker write its prompt "
                    "here instead of calling an API. Copy it, paste it into claude.ai, chatgpt.com or venice.ai, copy the answer, paste it below "
                    "and send it. A verifier answers with one JSON object {\"verdict\": \"pass\"|\"concern\", \"notes\": \"...\"}; the worker also "
                    "accepts a corrected file in \"file\" and checks it again. The request and answer files live in the relay directory, so a "
                    "script can answer too (python3 -m dragonslayer relay answer ID FILE).",
                    ui->font, vw_pal.ink, 2.0f) + 10.0f;
        (void)snprintf(text, sizeof(text), "relay directory: %s", r->directory);
        (void)vw_ui_text(ui, x, y, w, text, vw_pal.chord);
        y += ui->line + 10.0f;
        if (r->history_count > 0) {
            y = dw_group_heading(ui, x, y, w, "RECENT REQUESTS");
            for (i = r->history_count - 1; i >= 0; --i) {
                (void)vw_ui_text(ui, x, y, w, r->history[i], vw_pal.chord);
                y += ui->line;
            }
        }
        return;
    }
    (void)snprintf(text, sizeof(text), "request %s for the %s role (model %s, round %d, since %s)", r->id, r->role, r->model, r->round, r->created);
    (void)vw_ui_text(ui, x, y + 2.0f, w - 360.0f * ui->scale, text, vw_pal.ink);
    {
        float bx = x + w;
        float bw = vw_ui_caps_width("Cancel request", ui->button) + 1.6f * ui->pad;
        bx -= bw;
        if (vw_ui_button(ui, (vw_rect){bx, y, bw, h}, "Cancel request", false)) {
            (void)snprintf(text, sizeof(text), "\"id\": \"%s\"", r->id);
            ds_send(app, "relay_cancel", text, "the request is cancelled; the worker tries the next verifier");
        }
        bw = vw_ui_caps_width("Copy prompt", ui->button) + 1.6f * ui->pad;
        bx -= bw + 8.0f;
        if (vw_ui_button(ui, (vw_rect){bx, y, bw, h}, "Copy prompt", true)) {
            (void)vw_platform_copy(r->prompt != NULL ? r->prompt : "");
            ds_notice(app, "the prompt is on the clipboard: paste it into the web chat");
        }
    }
    y += h + 8.0f;
    {
        vw_rect box = {x, y, w, 330.0f * ui->scale};
        (void)dw_text_view(ui, box, r->prompt != NULL ? r->prompt : "", &app->relay_scroll, DW_TEXT_PLAIN, ui->mono);
        y += box.h + 10.0f;
    }
    (void)vw_ui_caps(x, y, w, "the answer", ui->label, vw_pal.chord);
    y += ui->line;
    {
        vw_rect box = {x, y, w, area.y + area.h - y - ui->row - 2.0f * ui->pad};
        float bx = x;
        float bw;
        dp_edit_box(app, DP_EDIT_RELAY, box, true);
        y += box.h + 6.0f;
        bw = vw_ui_caps_width("Paste the clipboard", ui->button) + 1.6f * ui->pad;
        if (vw_ui_button(ui, (vw_rect){bx, y, bw, h}, "Paste the clipboard", false)) {
            char *clip = vw_platform_paste();
            if (clip != NULL && clip[0] != '\0') {
                vw_editor_set(&app->relay_answer, clip);
                ds_notice(app, "the clipboard is in the answer box; press Send answer");
            } else {
                ds_notice(app, "the clipboard is empty");
            }
            free(clip);
        }
        bx += bw + 8.0f;
        bw = vw_ui_caps_width("Send answer", ui->button) + 1.6f * ui->pad;
        if (vw_ui_button(ui, (vw_rect){bx, y, bw, h}, "Send answer", true)) {
            const char *answer = dp_edit_text(&app->relay_answer);
            if (answer[0] == '\0') {
                ds_notice(app, "the answer box is empty");
            } else {
                char *q = ds_json_quote_alloc(answer);
                if (q != NULL) {
                    size_t n = strlen(q) + 64;
                    char *fields = (char *)malloc(n);
                    if (fields != NULL) {
                        (void)snprintf(fields, n, "\"id\": \"%s\", \"text\": %s", r->id, q);
                        ds_send(app, "relay_answer", fields, "the answer went to the worker");
                        vw_editor_set(&app->relay_answer, "");
                        free(fields);
                    }
                    free(q);
                }
            }
        }
    }
}
