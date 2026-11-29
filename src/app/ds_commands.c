/*
 * ds_commands.c - commands the canvas sends, and what became of them.
 *
 * Every command carries a cid. The worker's command thread reads the
 * command files ten times a second and answers each cid in the snapshot's
 * "acks" list: done, queued (it runs on the worker thread when the running
 * action ends), started (a probe or a discovery on its own thread) or
 * error (refused, with the reason). Until the answer arrives the control
 * that sent it draws the value it will have, with a pending marker, so a
 * click never looks ignored; a refusal becomes a notice.
 */
#include "ds_app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define DS_ACK_WARN_MS 2500u     /* no answer yet: say why */
#define DS_PENDING_DROP_MS 60000u
#define DS_STARTED_DROP_MS 900000u

static void dc_remove(ds_app *app, int i)
{
    if (i < 0 || i >= app->pending_count) return;
    memmove(&app->pending[i], &app->pending[i + 1], (size_t)(app->pending_count - i - 1) * sizeof(app->pending[0]));
    app->pending_count--;
}

void ds_send_keyed(ds_app *app, const char *name, const char *fields, const char *notice, const char *key, int value)
{
    char cid[24];
    char *all;
    size_t cap;
    int rc;
    ds_cmd *p;
    app->cid_counter++;
    (void)snprintf(cid, sizeof(cid), "c%d-%u", (int)getpid() % 100000, app->cid_counter);
    cap = (fields != NULL ? strlen(fields) : 0) + 48;
    all = (char *)malloc(cap);
    if (all == NULL) {
        rc = ds_state_command(app->state_dir, name, fields);
    } else {
        (void)snprintf(all, cap, "\"cid\": \"%s\"%s%s", cid, fields != NULL && fields[0] != '\0' ? ", " : "", fields != NULL ? fields : "");
        rc = ds_state_command(app->state_dir, name, all);
        free(all);
    }
    if (rc != 0) {
        char text[260];
        (void)snprintf(text, sizeof(text), "cannot write the command %.40s into %.120s/commands", name, app->state_dir);
        ds_notice(app, text);
        return;
    }
    if (notice != NULL) ds_notice(app, notice);
    if (app->pending_count >= DS_PENDING_MAX) dc_remove(app, 0);
    p = &app->pending[app->pending_count++];
    memset(p, 0, sizeof(*p));
    (void)snprintf(p->cid, sizeof(p->cid), "%s", cid);
    (void)snprintf(p->cmd, sizeof(p->cmd), "%s", name);
    if (key != NULL) (void)snprintf(p->key, sizeof(p->key), "%s", key);
    p->value = value;
    p->sent_ms = app->frame_ms;
}

void ds_send(ds_app *app, const char *name, const char *fields, const char *notice)
{
    ds_send_keyed(app, name, fields, notice, NULL, 0);
}

bool ds_pending_value(const ds_app *app, const char *key, int *value)
{
    int i;
    for (i = app->pending_count - 1; i >= 0; --i) {
        if (app->pending[i].key[0] != '\0' && strcmp(app->pending[i].key, key) == 0) {
            if (value != NULL) *value = app->pending[i].value;
            return true;
        }
    }
    return false;
}

static const ds_ack *dc_ack(const ds_snapshot *s, const char *cid)
{
    int i;
    for (i = s->ack_count - 1; i >= 0; --i) {
        if (strcmp(s->acks[i].cid, cid) == 0) return &s->acks[i];
    }
    return NULL;
}

static void dc_words(const char *cmd, char *out, size_t cap)
{
    size_t i;
    (void)snprintf(out, cap, "%s", cmd);
    for (i = 0; out[i] != '\0'; ++i) {
        if (out[i] == '_') out[i] = ' ';
    }
}

void ds_pending_resolve(ds_app *app)
{
    const ds_snapshot *s = app->snap;
    int i = 0;
    while (i < app->pending_count) {
        ds_cmd *p = &app->pending[i];
        const ds_ack *a = dc_ack(s, p->cid);
        char words[40];
        char text[260];
        if (a == NULL) {
            ++i;
            continue;
        }
        dc_words(p->cmd, words, sizeof(words));
        if (strcmp(a->state, "done") == 0) {
            dc_remove(app, i);
            continue;
        }
        if (strcmp(a->state, "error") == 0) {
            (void)snprintf(text, sizeof(text), "%s refused: %.200s", words, a->text[0] ? a->text : "see the event log");
            ds_notice(app, text);
            dc_remove(app, i);
            continue;
        }
        if (strcmp(a->state, "queued") == 0 && p->state < 1) {
            p->state = 1;
            (void)snprintf(text, sizeof(text), "%s queued: %.200s", words, a->text[0] ? a->text : "it runs when the current action ends");
            ds_notice(app, text);
        } else if (strcmp(a->state, "started") == 0 && p->state < 2) {
            p->state = 2;
        }
        ++i;
    }
}

void ds_pending_age(ds_app *app)
{
    const ds_snapshot *s = app->snap;
    int i = 0;
    while (i < app->pending_count) {
        ds_cmd *p = &app->pending[i];
        uint64_t age = app->frame_ms - p->sent_ms;
        uint64_t drop = p->state == 2 ? DS_STARTED_DROP_MS : DS_PENDING_DROP_MS;
        if (age > drop) {
            dc_remove(app, i);
            continue;
        }
        if (p->state == 0 && !p->warned && age > DS_ACK_WARN_MS) {
            char words[40];
            char text[260];
            p->warned = true;
            dc_words(p->cmd, words, sizeof(words));
            if (!s->loaded || s->stale) {
                (void)snprintf(text, sizeof(text), "%s waits in the queue: the worker is not running (start it with scripts/run.sh)", words);
            } else if (s->ack_count == 0 && s->pid != 0) {
                (void)snprintf(text, sizeof(text), "%s was sent; this worker is older than the canvas and does not answer commands", words);
            } else {
                (void)snprintf(text, sizeof(text), "%s was sent; the worker has not read it yet", words);
            }
            ds_notice(app, text);
        }
        ++i;
    }
}

bool ds_worker_busy(const ds_snapshot *s)
{
    return strcmp(s->mode, "working") == 0 || strcmp(s->mode, "checking") == 0 || strcmp(s->mode, "verifying") == 0 ||
           strcmp(s->mode, "waiting") == 0;
}

bool ds_effective_running(const ds_app *app)
{
    int v;
    if (ds_pending_value(app, "running", &v)) return v != 0;
    return app->snap->running;
}

const char *ds_run_label(const ds_app *app)
{
    const ds_snapshot *s = app->snap;
    int v;
    if (ds_pending_value(app, "running", &v)) return v ? "Starting..." : "Pausing...";
    if (s->running) return "Pause";
    if (s->loaded && !s->stale && ds_worker_busy(s)) return "Pausing...";
    return "Run";
}
