/*
 * test_commands.c - the canvas side of commands and acknowledgements:
 * a sent command carries a cid, its control shows the value it will have
 * until the worker answers, an error answer becomes a notice, and two
 * quick role clicks are two independent deltas.
 *
 *   make test-client
 */
#include "../src/app/ds_app.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures = 0;

#define CHECK(cond)                                                                     \
    do {                                                                                \
        if (!(cond)) {                                                                  \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond);   \
            failures++;                                                                 \
        }                                                                               \
    } while (0)

/* ds_scene.c is not linked: the notice is all the commands need from it. */
void ds_notice(ds_app *app, const char *text)
{
    (void)snprintf(app->notice, sizeof(app->notice), "%.199s", text);
    app->notice_until_ms = app->frame_ms + 3500u;
}

static int count_commands(const char *state_dir, const char *needle)
{
    char dir[DS_PATH + 16];
    DIR *d;
    struct dirent *e;
    int n = 0;
    (void)snprintf(dir, sizeof(dir), "%s/commands", state_dir);
    d = opendir(dir);
    if (d == NULL) return 0;
    while ((e = readdir(d)) != NULL) {
        char path[DS_PATH + 300];
        char text[2048];
        size_t got;
        FILE *f;
        if (e->d_name[0] == '.') continue;
        (void)snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        f = fopen(path, "r");
        if (f == NULL) continue;
        got = fread(text, 1, sizeof(text) - 1, f);
        text[got] = '\0';
        (void)fclose(f);
        if (needle == NULL || strstr(text, needle) != NULL) n++;
    }
    (void)closedir(d);
    return n;
}

static void write_snapshot(const char *state_dir, long generation, const char *acks)
{
    char path[DS_PATH + 32];
    FILE *f;
    (void)snprintf(path, sizeof(path), "%s/snapshot.json", state_dir);
    f = fopen(path, "w");
    if (f == NULL) return;
    (void)fprintf(f, "{\"generation\": %ld, \"pid\": 1, \"mode\": \"working\", \"running\": false, \"acks\": [%s], \"queued\": [\"push\"]}\n",
                  generation, acks);
    (void)fclose(f);
}

int main(void)
{
    static ds_app app;
    static ds_snapshot snap;
    char tmpl[] = "/tmp/ds-test-commands-XXXXXX";
    char err[256];
    char acks[600];
    char cid_p[24];
    char cid_e[24];
    int v = -1;
    if (mkdtemp(tmpl) == NULL) return 2;
    (void)snprintf(app.state_dir, sizeof(app.state_dir), "%s", tmpl);
    app.snap = &snap;
    app.frame_ms = 1000;

    /* two quick role clicks: two deltas, each with its own pending value */
    ds_send_keyed(&app, "model_set", "\"id\": \"coder\", \"role\": \"planner\", \"on\": true", NULL, "role:coder:planner", 1);
    ds_send_keyed(&app, "model_set", "\"id\": \"coder\", \"role\": \"executor\", \"on\": false", NULL, "role:coder:executor", 0);
    CHECK(app.pending_count == 2);
    CHECK(count_commands(tmpl, "\"cid\": \"c") == 2);
    CHECK(count_commands(tmpl, "\"role\": \"planner\", \"on\": true") == 1);
    CHECK(count_commands(tmpl, "\"roles\"") == 0);
    CHECK(ds_pending_value(&app, "role:coder:planner", &v) && v == 1);
    CHECK(ds_pending_value(&app, "role:coder:executor", &v) && v == 0);
    CHECK(!ds_pending_value(&app, "role:coder:verifier", NULL));
    (void)snprintf(cid_p, sizeof(cid_p), "%s", app.pending[0].cid);
    (void)snprintf(cid_e, sizeof(cid_e), "%s", app.pending[1].cid);
    CHECK(strcmp(cid_p, cid_e) != 0);

    /* the running label follows the pending click, then the worker */
    snap.loaded = true;
    (void)snprintf(snap.mode, sizeof(snap.mode), "working");
    snap.running = true;
    CHECK(strcmp(ds_run_label(&app), "Pause") == 0);
    ds_send_keyed(&app, "pause", NULL, NULL, "running", 0);
    CHECK(!ds_effective_running(&app));
    CHECK(strcmp(ds_run_label(&app), "Pausing...") == 0);

    /* the worker answers: one done, one refused, the pause done */
    (void)snprintf(acks, sizeof(acks),
                   "{\"cid\": \"%s\", \"cmd\": \"model_set\", \"state\": \"done\", \"text\": \"\"},"
                   "{\"cid\": \"%s\", \"cmd\": \"model_set\", \"state\": \"error\", \"text\": \"no model named coder\"},"
                   "{\"cid\": \"%s\", \"cmd\": \"pause\", \"state\": \"done\", \"text\": \"\"}",
                   cid_p, cid_e, app.pending[2].cid);
    write_snapshot(tmpl, 7, acks);
    CHECK(ds_state_load(&snap, tmpl, err, sizeof(err)) == 0);
    CHECK(snap.ack_count == 3);
    CHECK(snap.queued_count == 1);
    ds_pending_resolve(&app);
    CHECK(app.pending_count == 0);
    CHECK(strstr(app.notice, "model set refused: no model named coder") != NULL);
    /* paused, but the round's action is still running: the button says so */
    CHECK(!snap.running);
    CHECK(strcmp(ds_run_label(&app), "Pausing...") == 0);
    (void)snprintf(snap.mode, sizeof(snap.mode), "paused");
    CHECK(strcmp(ds_run_label(&app), "Run") == 0);

    /* a queued command keeps its marker and says why */
    ds_send(&app, "push", NULL, NULL);
    (void)snprintf(acks, sizeof(acks), "{\"cid\": \"%s\", \"cmd\": \"push\", \"state\": \"queued\", \"text\": \"runs when the current action ends\"}",
                   app.pending[0].cid);
    write_snapshot(tmpl, 8, acks);
    CHECK(ds_state_load(&snap, tmpl, err, sizeof(err)) == 0);
    ds_pending_resolve(&app);
    CHECK(app.pending_count == 1 && app.pending[0].state == 1);
    CHECK(strstr(app.notice, "push queued: runs when the current action ends") != NULL);

    /* nobody answers: after a moment the notice says the worker is down */
    app.notice[0] = '\0';
    ds_send(&app, "zip", NULL, NULL);
    snap.stale = true;
    app.frame_ms += 3000;
    ds_pending_age(&app);
    CHECK(strstr(app.notice, "zip waits in the queue: the worker is not running") != NULL);
    app.frame_ms += 70000;
    ds_pending_age(&app);
    CHECK(app.pending_count == 0);

    /* a probe time shorter than an ISO time is shown whole, not read past */
    {
        char path[DS_PATH + 32];
        FILE *f;
        (void)snprintf(path, sizeof(path), "%s/snapshot.json", tmpl);
        f = fopen(path, "w");
        if (f != NULL) {
            (void)fprintf(f, "{\"generation\": 9, \"browser\": {\"last_probe\": {\"site\": \"claude\", \"time\": \"x\", \"ok\": true}}}\n");
            (void)fclose(f);
        }
        CHECK(ds_state_load(&snap, tmpl, err, sizeof(err)) == 0);
        CHECK(strstr(snap.browser.probe_summary, "claude at x:") != NULL);
    }

    /* Setup: fields of every kind, the checks, what waits for the step; too
     * many fields and choices are cut at the table size, not overrun */
    {
        char path[DS_PATH + 32];
        FILE *f;
        int i;
        (void)snprintf(path, sizeof(path), "%s/snapshot.json", tmpl);
        f = fopen(path, "w");
        if (f != NULL) {
            (void)fprintf(f, "{\"generation\": 10, \"setup\": {\"ready\": false, \"checked\": true, \"config_path\": \"config/dragonslayer.json\", "
                             "\"time\": \"2026-11-29T10:00:00\", \"task\": {\"text\": \"cloning\"}, \"pending\": [\"handle\", \"repo\"], \"fields\": ["
                             "{\"key\": \"handle\", \"label\": \"GitHub handle\", \"kind\": \"text\", \"group\": \"you\", \"value\": \"\"},"
                             "{\"key\": \"fork\", \"kind\": \"text\", \"value\": \"\", \"shown\": \"x/pequalnp-proofs\"},"
                             "{\"key\": \"lease.hard\", \"kind\": \"bool\", \"value\": true},"
                             "{\"key\": \"verify.required\", \"kind\": \"int\", \"value\": 2, \"min\": 1, \"max\": 3},"
                             "{\"key\": \"browser.backend\", \"kind\": \"choice\", \"value\": \"attach\", "
                             "\"choices\": [\"chromium\", \"lightpanda\", \"attach\", \"a\", \"b\", \"c\"]}");
            for (i = 0; i < 30; ++i) (void)fprintf(f, ", {\"key\": \"extra%d\", \"kind\": \"text\", \"value\": \"v\"}", i);
            (void)fprintf(f, "], \"checks\": [{\"id\": \"clone\", \"label\": \"project clone\", \"state\": \"bad\", \"text\": \"missing\", "
                             "\"fix\": \"Clone the project\", \"action\": \"setup_clone\"}, 7]}}\n");
            (void)fclose(f);
        }
        CHECK(ds_state_load(&snap, tmpl, err, sizeof(err)) == 0);
        CHECK(snap.setup.present && snap.setup.checked && !snap.setup.ready);
        CHECK(snap.setup.field_count == DS_SETUP_FIELDS_MAX);
        CHECK(strcmp(snap.setup.fields[1].shown, "x/pequalnp-proofs") == 0);
        CHECK(strcmp(snap.setup.fields[2].value, "true") == 0);
        CHECK(strcmp(snap.setup.fields[3].value, "2") == 0 && snap.setup.fields[3].max == 3);
        CHECK(snap.setup.fields[4].choice_count == DS_SETUP_CHOICES_MAX && strcmp(snap.setup.fields[4].value, "attach") == 0);
        CHECK(snap.setup.check_count == 1 && strcmp(snap.setup.checks[0].action, "setup_clone") == 0);
        CHECK(strcmp(snap.setup.task, "cloning") == 0 && strcmp(snap.setup.pending, "handle, repo") == 0);
        /* an older worker: no setup section */
        write_snapshot(tmpl, 11, "");
        CHECK(ds_state_load(&snap, tmpl, err, sizeof(err)) == 0);
        CHECK(!snap.setup.present && snap.setup.field_count == 0);
    }

    ds_state_free(&snap);
    {
        char cmd[DS_PATH + 16];
        (void)snprintf(cmd, sizeof(cmd), "rm -rf %s", tmpl);
        if (system(cmd) != 0) failures++;
    }
    if (failures == 0) printf("test_commands: ok\n");
    return failures == 0 ? 0 : 1;
}
