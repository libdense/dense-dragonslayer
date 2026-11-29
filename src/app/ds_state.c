/* dense-dragonslayer - reading snapshot.json into the client's structures
 * and writing command files. Every field is optional on the way in: a
 * missing or mistyped field leaves its default, so a newer or older worker
 * never crashes the client. */
#include "ds_app.h"

#include "cJSON.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define DS_SNAPSHOT_LIMIT (16u * 1024u * 1024u)
#define DS_STALE_S 20.0

static void ds_copy(char *out, size_t cap, const char *text)
{
    if (cap == 0) return;
    if (text == NULL) {
        out[0] = '\0';
        return;
    }
    (void)snprintf(out, cap, "%s", text);
}

static const char *ds_str(const cJSON *obj, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsString(v) && v->valuestring != NULL ? v->valuestring : NULL;
}

static void ds_field(const cJSON *obj, const char *key, char *out, size_t cap)
{
    const char *s = ds_str(obj, key);
    if (s != NULL) ds_copy(out, cap, s);
}

static double ds_num(const cJSON *obj, const char *key, double fallback)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsNumber(v) ? v->valuedouble : fallback;
}

static bool ds_bool(const cJSON *obj, const char *key, bool fallback)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsBool(v) ? cJSON_IsTrue(v) : fallback;
}

static char *ds_dup(const cJSON *obj, const char *key)
{
    const char *s = ds_str(obj, key);
    size_t n;
    char *out;
    if (s == NULL) s = "";
    n = strlen(s);
    out = (char *)malloc(n + 1);
    if (out == NULL) return NULL;
    memcpy(out, s, n + 1);
    return out;
}

static char *ds_join(const cJSON *array, const char *sep)
{
    size_t total = 1;
    const cJSON *item;
    char *out;
    if (!cJSON_IsArray(array)) {
        out = (char *)malloc(1);
        if (out != NULL) out[0] = '\0';
        return out;
    }
    cJSON_ArrayForEach(item, array) {
        if (cJSON_IsString(item) && item->valuestring != NULL) total += strlen(item->valuestring) + strlen(sep);
    }
    out = (char *)malloc(total);
    if (out == NULL) return NULL;
    out[0] = '\0';
    cJSON_ArrayForEach(item, array) {
        if (cJSON_IsString(item) && item->valuestring != NULL) {
            if (out[0] != '\0') strcat(out, sep);
            strcat(out, item->valuestring);
        }
    }
    return out;
}

static void ds_join_into(const cJSON *array, const char *sep, char *out, size_t cap)
{
    char *joined = ds_join(array, sep);
    ds_copy(out, cap, joined != NULL ? joined : "");
    free(joined);
}

int ds_level_of(const char *name)
{
    if (name == NULL) return 0;
    if (strcmp(name, "good") == 0) return 1;
    if (strcmp(name, "warn") == 0) return 2;
    if (strcmp(name, "bad") == 0) return 3;
    if (strcmp(name, "alert") == 0) return 4;
    return 0;
}

void ds_state_free(ds_snapshot *s)
{
    free(s->step.statement);
    free(s->step.context);
    free(s->step.sketch);
    free(s->step.refutation);
    free(s->step.dead);
    free(s->step.feedback);
    free(s->step.candidate);
    free(s->step.notes);
    free(s->selected.objective);
    free(s->selected.check);
    free(s->selected.evidence);
    free(s->selected.source);
    free(s->selected.claim);
    free(s->relay.prompt);
    free(s->publish.pr_hint);
    memset(s, 0, sizeof(*s));
}

static char *ds_read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    long n;
    char *data;
    if (f == NULL) return NULL;
    if (fseek(f, 0, SEEK_END) != 0 || (n = ftell(f)) < 0 || n > (long)DS_SNAPSHOT_LIMIT || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    data = (char *)malloc((size_t)n + 1);
    if (data == NULL) {
        fclose(f);
        return NULL;
    }
    if (fread(data, 1, (size_t)n, f) != (size_t)n) {
        free(data);
        fclose(f);
        return NULL;
    }
    fclose(f);
    data[n] = '\0';
    *size = (size_t)n;
    return data;
}

static double ds_parse_time(const char *text)
{
    struct tm tm;
    time_t t;
    if (text == NULL || strlen(text) < 19) return 0.0;
    memset(&tm, 0, sizeof(tm));
    if (sscanf(text, "%4d-%2d-%2dT%2d:%2d:%2d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec) != 6) return 0.0;
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    tm.tm_isdst = -1;
    t = mktime(&tm);
    return t < 0 ? 0.0 : (double)t;
}

static void ds_load_step(ds_step *step, const cJSON *obj)
{
    const cJSON *shard;
    if (!cJSON_IsObject(obj)) {
        step->held = false;
        return;
    }
    step->held = true;
    ds_field(obj, "id", step->id, sizeof(step->id));
    ds_field(obj, "title", step->title, sizeof(step->title));
    ds_field(obj, "module", step->module, sizeof(step->module));
    ds_field(obj, "file", step->file, sizeof(step->file));
    ds_join_into(cJSON_GetObjectItemCaseSensitive(obj, "imports"), " ", step->imports, sizeof(step->imports));
    ds_field(obj, "unlocks", step->unlocks, sizeof(step->unlocks));
    ds_field(obj, "state", step->state, sizeof(step->state));
    ds_field(obj, "lease_expires", step->lease_expires, sizeof(step->lease_expires));
    ds_field(obj, "last_beat", step->last_beat, sizeof(step->last_beat));
    ds_field(obj, "checked_at", step->checked_at, sizeof(step->checked_at));
    ds_field(obj, "tag", step->tag, sizeof(step->tag));
    ds_field(obj, "dir", step->dir, sizeof(step->dir));
    step->hard = ds_bool(obj, "hard", false);
    step->lease_seconds_left = (int)ds_num(obj, "lease_seconds_left", 0);
    step->total_seconds_left = (int)ds_num(obj, "total_seconds_left", 0);
    step->rounds = (int)ds_num(obj, "rounds", 0);
    step->candidate_checks = (int)ds_num(obj, "candidate_checks", 0);
    step->statement = ds_dup(obj, "statement");
    step->context = ds_dup(obj, "context");
    step->sketch = ds_dup(obj, "sketch");
    step->refutation = ds_dup(obj, "refutation");
    step->dead = ds_join(cJSON_GetObjectItemCaseSensitive(obj, "dead"), "\n");
    step->feedback = ds_dup(obj, "feedback");
    step->candidate = ds_dup(obj, "candidate");
    step->notes = ds_dup(obj, "notes");
    shard = cJSON_GetObjectItemCaseSensitive(obj, "shard");
    if (cJSON_IsObject(shard)) {
        char extra[80];
        (void)snprintf(extra, sizeof(extra), " [search shard %d of %d]", (int)ds_num(shard, "shard", 0), (int)ds_num(shard, "shards", 0));
        strncat(step->title, extra, sizeof(step->title) - strlen(step->title) - 1);
    }
}

static void ds_load_rounds(ds_snapshot *s, const cJSON *array)
{
    const cJSON *item;
    s->round_count = 0;
    if (!cJSON_IsArray(array)) return;
    cJSON_ArrayForEach(item, array) {
        ds_round *r;
        if (!cJSON_IsObject(item) || s->round_count >= DS_ROUNDS_MAX) break;
        r = &s->rounds[s->round_count++];
        memset(r, 0, sizeof(*r));
        r->number = (int)ds_num(item, "number", 0);
        ds_field(item, "mode", r->mode, sizeof(r->mode));
        ds_field(item, "status", r->status, sizeof(r->status));
        ds_field(item, "objective", r->objective, sizeof(r->objective));
        ds_field(item, "artifact", r->artifact, sizeof(r->artifact));
        ds_field(item, "planner", r->planner, sizeof(r->planner));
        ds_field(item, "executor", r->executor, sizeof(r->executor));
        ds_field(item, "finished", r->finished, sizeof(r->finished));
        ds_field(item, "evidence", r->evidence, sizeof(r->evidence));
        r->elapsed_s = ds_num(item, "elapsed_round_s", 0.0);
    }
}

static void ds_load_agents(ds_snapshot *s, const cJSON *array)
{
    const cJSON *item;
    s->agent_count = 0;
    if (!cJSON_IsArray(array)) return;
    cJSON_ArrayForEach(item, array) {
        ds_agent *a;
        if (!cJSON_IsObject(item) || s->agent_count >= DS_AGENTS_MAX) break;
        a = &s->agents[s->agent_count++];
        memset(a, 0, sizeof(*a));
        ds_field(item, "id", a->id, sizeof(a->id));
        ds_field(item, "provider", a->provider, sizeof(a->provider));
        ds_field(item, "model", a->model, sizeof(a->model));
        ds_field(item, "base_url", a->base_url, sizeof(a->base_url));
        ds_join_into(cJSON_GetObjectItemCaseSensitive(item, "roles"), ",", a->roles, sizeof(a->roles));
        ds_field(item, "why", a->why, sizeof(a->why));
        ds_field(item, "last_error", a->last_error, sizeof(a->last_error));
        ds_field(item, "note", a->note, sizeof(a->note));
        ds_field(item, "api_key_env", a->api_key_env, sizeof(a->api_key_env));
        ds_field(item, "site", a->site, sizeof(a->site));
        ds_field(item, "chat_model", a->chat_model, sizeof(a->chat_model));
        a->session_prompts = (int)ds_num(item, "session_prompts", 0);
        a->enabled = ds_bool(item, "enabled", false);
        a->available = ds_bool(item, "available", false);
        a->busy = ds_bool(item, "busy", false);
        a->priority = (int)ds_num(item, "priority", 50);
        a->calls = (int)ds_num(item, "calls", 0);
        a->errors = (int)ds_num(item, "errors", 0);
        a->tokens_in = (long)ds_num(item, "tokens_in", 0);
        a->tokens_out = (long)ds_num(item, "tokens_out", 0);
        a->p50 = ds_num(item, "latency_p50", 0);
        a->p95 = ds_num(item, "latency_p95", 0);
        a->p99 = ds_num(item, "latency_p99", 0);
        a->cost_usd = ds_num(item, "cost_usd", 0);
    }
}

static void ds_load_discovered(ds_snapshot *s, const cJSON *array)
{
    const cJSON *item;
    s->discovered_count = 0;
    if (!cJSON_IsArray(array)) return;
    cJSON_ArrayForEach(item, array) {
        ds_discovered *d;
        if (!cJSON_IsObject(item) || s->discovered_count >= DS_DISCOVERED_MAX) break;
        d = &s->discovered[s->discovered_count++];
        memset(d, 0, sizeof(*d));
        ds_field(item, "name", d->name, sizeof(d->name));
        ds_field(item, "family", d->family, sizeof(d->family));
        ds_field(item, "parameters", d->parameters, sizeof(d->parameters));
        ds_field(item, "provider", d->provider, sizeof(d->provider));
        ds_field(item, "base_url", d->base_url, sizeof(d->base_url));
        ds_field(item, "api_key_env", d->api_key_env, sizeof(d->api_key_env));
        if (d->provider[0] == '\0') (void)snprintf(d->provider, sizeof(d->provider), "ollama");
        d->size = (long)ds_num(item, "size", 0);
        d->known = ds_bool(item, "known", false);
    }
}

static void ds_load_metrics(ds_metrics *m, const cJSON *obj)
{
    const cJSON *gpu;
    const cJSON *counts;
    const cJSON *sched;
    const cJSON *totals;
    const cJSON *loaded;
    memset(m, 0, sizeof(*m));
    if (!cJSON_IsObject(obj)) return;
    m->uptime_s = (int)ds_num(obj, "uptime_s", 0);
    m->session_rounds = (int)ds_num(obj, "session_rounds", 0);
    m->rounds_per_hour = ds_num(obj, "rounds_per_hour", 0);
    m->round_p50 = ds_num(obj, "round_p50_s", 0);
    m->round_p95 = ds_num(obj, "round_p95_s", 0);
    m->round_p99 = ds_num(obj, "round_p99_s", 0);
    m->check_p50 = ds_num(obj, "check_p50_s", 0);
    m->check_p95 = ds_num(obj, "check_p95_s", 0);
    m->check_p99 = ds_num(obj, "check_p99_s", 0);
    m->checks = (int)ds_num(obj, "checks", 0);
    m->load = ds_num(obj, "load", 0);
    counts = cJSON_GetObjectItemCaseSensitive(obj, "status_counts");
    if (cJSON_IsObject(counts)) {
        const cJSON *c;
        cJSON_ArrayForEach(c, counts) {
            int n = cJSON_IsNumber(c) ? (int)c->valuedouble : 0;
            const char *k = c->string != NULL ? c->string : "";
            if (strcmp(k, "test exited 0") == 0) m->count_python_pass += n;
            else if (strcmp(k, "test failed") == 0) m->count_python_fail += n;
            else if (strcmp(k, "helper checked") == 0) m->count_helper_pass += n;
            else if (strncmp(k, "helper", 6) == 0) m->count_helper_fail += n;
            else if (strcmp(k, "draft changed") == 0) m->count_cand_changed += n;
            else if (strcmp(k, "draft unchanged") == 0) m->count_cand_unchanged += n;
            else m->count_other += n;
        }
    }
    gpu = cJSON_GetObjectItemCaseSensitive(obj, "gpu");
    if (cJSON_IsObject(gpu)) {
        m->gpu_present = ds_bool(gpu, "present", false);
        ds_field(gpu, "name", m->gpu_name, sizeof(m->gpu_name));
        m->gpu_util = ds_num(gpu, "util_pct", 0);
        m->gpu_mem_used = ds_num(gpu, "mem_used_mb", 0);
        m->gpu_mem_total = ds_num(gpu, "mem_total_mb", 0);
        m->gpu_temp = ds_num(gpu, "temp_c", 0);
    }
    loaded = cJSON_GetObjectItemCaseSensitive(obj, "ollama_loaded");
    if (cJSON_IsArray(loaded)) {
        const cJSON *item;
        m->ollama_loaded[0] = '\0';
        cJSON_ArrayForEach(item, loaded) {
            const char *name = ds_str(item, "name");
            if (name == NULL) continue;
            if (m->ollama_loaded[0] != '\0') strncat(m->ollama_loaded, ", ", sizeof(m->ollama_loaded) - strlen(m->ollama_loaded) - 1);
            strncat(m->ollama_loaded, name, sizeof(m->ollama_loaded) - strlen(m->ollama_loaded) - 1);
        }
    }
    sched = cJSON_GetObjectItemCaseSensitive(obj, "sched");
    if (cJSON_IsObject(sched)) {
        ds_field(sched, "engine", m->sched_engine, sizeof(m->sched_engine));
        m->remote_tokens = (int)ds_num(sched, "remote_tokens", 0);
        m->gpu_switches = (int)ds_num(sched, "gpu_switches", 0);
    }
    totals = cJSON_GetObjectItemCaseSensitive(obj, "totals");
    if (cJSON_IsObject(totals)) {
        m->steps_taken = (long)ds_num(totals, "steps_taken", 0);
        m->rounds_total = (long)ds_num(totals, "rounds_total", 0);
        m->proofs_checked = (long)ds_num(totals, "proofs_checked", 0);
        m->proofs_pushed = (long)ds_num(totals, "proofs_pushed", 0);
        m->steps_released = (long)ds_num(totals, "steps_released", 0);
    }
}

static void ds_load_events(ds_snapshot *s, const cJSON *array)
{
    const cJSON *item;
    s->event_count = 0;
    if (!cJSON_IsArray(array)) return;
    cJSON_ArrayForEach(item, array) {
        ds_event *e;
        if (!cJSON_IsObject(item) || s->event_count >= DS_EVENTS_MAX) break;
        e = &s->events[s->event_count++];
        memset(e, 0, sizeof(*e));
        e->seq = (int)ds_num(item, "seq", 0);
        e->level = ds_level_of(ds_str(item, "level"));
        e->history = ds_bool(item, "history", false);
        ds_field(item, "time", e->time, sizeof(e->time));
        ds_field(item, "step", e->step, sizeof(e->step));
        ds_field(item, "text", e->text, sizeof(e->text));
    }
}

static void ds_load_log_found(ds_log_found *f, const cJSON *obj)
{
    const cJSON *list;
    const cJSON *item;
    f->count = 0;
    f->present = false;
    if (!cJSON_IsObject(obj) || cJSON_GetArraySize(obj) == 0) return;
    f->present = true;
    ds_field(obj, "query", f->query, sizeof(f->query));
    ds_field(obj, "mode", f->mode, sizeof(f->mode));
    ds_field(obj, "error", f->error, sizeof(f->error));
    ds_field(obj, "time", f->time, sizeof(f->time));
    f->case_sensitive = ds_bool(obj, "case", false);
    f->complete = ds_bool(obj, "complete", true);
    f->scanned = ds_num(obj, "scanned", 0);
    list = cJSON_GetObjectItemCaseSensitive(obj, "matches");
    if (!cJSON_IsArray(list)) return;
    cJSON_ArrayForEach(item, list) {
        ds_event *e;
        if (!cJSON_IsObject(item) || f->count >= DS_LOG_FOUND_MAX) break;
        e = &f->items[f->count++];
        memset(e, 0, sizeof(*e));
        e->seq = (int)ds_num(item, "seq", 0);
        e->level = ds_level_of(ds_str(item, "level"));
        ds_field(item, "time", e->time, sizeof(e->time));
        ds_field(item, "step", e->step, sizeof(e->step));
        ds_field(item, "text", e->text, sizeof(e->text));
    }
}

static void ds_load_alerts(ds_snapshot *s, const cJSON *array)
{
    const cJSON *item;
    s->alert_count = 0;
    if (!cJSON_IsArray(array)) return;
    cJSON_ArrayForEach(item, array) {
        ds_alert *a;
        if (!cJSON_IsObject(item) || s->alert_count >= DS_ALERTS_MAX) break;
        a = &s->alerts[s->alert_count++];
        memset(a, 0, sizeof(*a));
        a->id = (int)ds_num(item, "id", 0);
        a->level = ds_level_of(ds_str(item, "level"));
        a->acknowledged = ds_bool(item, "acknowledged", false);
        ds_field(item, "time", a->time, sizeof(a->time));
        ds_field(item, "kind", a->kind, sizeof(a->kind));
        ds_field(item, "text", a->text, sizeof(a->text));
    }
}

/* The clock part of an ISO time ("2026-11-25T15:56:33" -> "15:56:33");
 * a shorter or odd string is shown whole. */
static const char *ds_clock(const char *iso)
{
    if (iso == NULL) return "";
    if (strlen(iso) > 11 && iso[10] == 'T') return iso + 11;
    return iso;
}

static void ds_load_site_models(ds_browser *b, const cJSON *obj)
{
    const cJSON *site;
    b->site_models_count = 0;
    if (!cJSON_IsObject(obj)) return;
    cJSON_ArrayForEach(site, obj) {
        ds_site_models *m;
        const cJSON *list;
        const cJSON *item;
        if (!cJSON_IsObject(site) || site->string == NULL || b->site_models_count >= DS_SITES_MAX) continue;
        m = &b->site_models[b->site_models_count++];
        memset(m, 0, sizeof(*m));
        (void)snprintf(m->site, sizeof(m->site), "%.15s", site->string);
        ds_field(site, "current", m->current, sizeof(m->current));
        ds_field(site, "time", m->time, sizeof(m->time));
        list = cJSON_GetObjectItemCaseSensitive(site, "models");
        if (!cJSON_IsArray(list)) continue;
        cJSON_ArrayForEach(item, list) {
            if (!cJSON_IsString(item) || item->valuestring == NULL || m->count >= DS_SITE_MODELS_MAX) continue;
            (void)snprintf(m->models[m->count++], sizeof(m->models[0]), "%.79s", item->valuestring);
        }
    }
}

static void ds_load_hub(ds_snapshot *s, const cJSON *hub, const cJSON *pulls)
{
    const cJSON *item;
    memset(&s->hub, 0, sizeof(s->hub));
    s->pull_count = 0;
    if (cJSON_IsObject(hub)) {
        const cJSON *files = cJSON_GetObjectItemCaseSensitive(hub, "files");
        ds_field(hub, "repo", s->hub.repo, sizeof(s->hub.repo));
        ds_field(hub, "error", s->hub.error, sizeof(s->hub.error));
        ds_field(hub, "time", s->hub.time, sizeof(s->hub.time));
        s->hub.projector = ds_bool(hub, "projector", false);
        if (cJSON_IsArray(files)) {
            cJSON_ArrayForEach(item, files) {
                ds_hub_file *f;
                if (!cJSON_IsObject(item) || s->hub.count >= DS_HUB_MAX) continue;
                f = &s->hub.files[s->hub.count++];
                ds_field(item, "name", f->name, sizeof(f->name));
                ds_field(item, "file", f->file, sizeof(f->file));
                ds_field(item, "quant", f->quant, sizeof(f->quant));
                ds_field(item, "id", f->id, sizeof(f->id));
                ds_field(item, "note", f->note, sizeof(f->note));
                f->size = ds_num(item, "size", 0);
                f->pullable = ds_bool(item, "pullable", false);
            }
        }
    }
    if (cJSON_IsArray(pulls)) {
        cJSON_ArrayForEach(item, pulls) {
            ds_pull *p;
            if (!cJSON_IsObject(item) || s->pull_count >= DS_PULLS_MAX) continue;
            p = &s->pulls[s->pull_count++];
            ds_field(item, "name", p->name, sizeof(p->name));
            ds_field(item, "status", p->status, sizeof(p->status));
            ds_field(item, "error", p->error, sizeof(p->error));
            p->fraction = ds_num(item, "fraction", 0);
            p->completed = ds_num(item, "completed", 0);
            p->total = ds_num(item, "total", 0);
            p->elapsed_s = ds_num(item, "elapsed_s", 0);
            p->done = ds_bool(item, "done", false);
        }
    }
}

static void ds_value_text(const cJSON *v, char *out, size_t cap)
{
    if (cJSON_IsString(v) && v->valuestring != NULL) (void)snprintf(out, cap, "%s", v->valuestring);
    else if (cJSON_IsBool(v)) (void)snprintf(out, cap, "%s", cJSON_IsTrue(v) ? "true" : "false");
    else if (cJSON_IsNumber(v)) (void)snprintf(out, cap, "%.0f", v->valuedouble);
    else out[0] = '\0';
}

static void ds_load_setup(ds_setup *u, const cJSON *obj)
{
    const cJSON *list;
    const cJSON *item;
    memset(u, 0, sizeof(*u));
    if (!cJSON_IsObject(obj)) return;
    u->present = true;
    u->ready = ds_bool(obj, "ready", false);
    u->checked = ds_bool(obj, "checked", false);
    ds_field(obj, "config_path", u->config_path, sizeof(u->config_path));
    ds_field(obj, "time", u->time, sizeof(u->time));
    {
        const cJSON *task = cJSON_GetObjectItemCaseSensitive(obj, "task");
        if (cJSON_IsObject(task)) ds_field(task, "text", u->task, sizeof(u->task));
    }
    list = cJSON_GetObjectItemCaseSensitive(obj, "pending");
    if (cJSON_IsArray(list)) {
        cJSON_ArrayForEach(item, list) {
            if (!cJSON_IsString(item) || item->valuestring == NULL) continue;
            (void)snprintf(u->pending + strlen(u->pending), sizeof(u->pending) - strlen(u->pending), "%s%.40s", u->pending[0] ? ", " : "",
                           item->valuestring);
        }
    }
    list = cJSON_GetObjectItemCaseSensitive(obj, "fields");
    if (cJSON_IsArray(list)) {
        cJSON_ArrayForEach(item, list) {
            ds_setup_field *f;
            const cJSON *choices;
            const cJSON *c;
            if (!cJSON_IsObject(item) || u->field_count >= DS_SETUP_FIELDS_MAX) break;
            f = &u->fields[u->field_count++];
            ds_field(item, "key", f->key, sizeof(f->key));
            ds_field(item, "label", f->label, sizeof(f->label));
            ds_field(item, "kind", f->kind, sizeof(f->kind));
            ds_field(item, "group", f->group, sizeof(f->group));
            ds_field(item, "help", f->help, sizeof(f->help));
            ds_field(item, "applies", f->applies, sizeof(f->applies));
            ds_field(item, "shown", f->shown, sizeof(f->shown));
            ds_value_text(cJSON_GetObjectItemCaseSensitive(item, "value"), f->value, sizeof(f->value));
            f->min = (int)ds_num(item, "min", 0);
            f->max = (int)ds_num(item, "max", 0);
            choices = cJSON_GetObjectItemCaseSensitive(item, "choices");
            if (cJSON_IsArray(choices)) {
                cJSON_ArrayForEach(c, choices) {
                    if (!cJSON_IsString(c) || c->valuestring == NULL || f->choice_count >= DS_SETUP_CHOICES_MAX) continue;
                    (void)snprintf(f->choices[f->choice_count++], sizeof(f->choices[0]), "%.15s", c->valuestring);
                }
            }
        }
    }
    list = cJSON_GetObjectItemCaseSensitive(obj, "checks");
    if (cJSON_IsArray(list)) {
        cJSON_ArrayForEach(item, list) {
            ds_setup_check *k;
            if (!cJSON_IsObject(item) || u->check_count >= DS_SETUP_CHECKS_MAX) break;
            k = &u->checks[u->check_count++];
            ds_field(item, "id", k->id, sizeof(k->id));
            ds_field(item, "label", k->label, sizeof(k->label));
            ds_field(item, "state", k->state, sizeof(k->state));
            ds_field(item, "text", k->text, sizeof(k->text));
            ds_field(item, "fix", k->fix, sizeof(k->fix));
            ds_field(item, "action", k->action, sizeof(k->action));
        }
    }
}

static void ds_load_acks(ds_snapshot *s, const cJSON *array)
{
    const cJSON *item;
    s->ack_count = 0;
    if (!cJSON_IsArray(array)) return;
    cJSON_ArrayForEach(item, array) {
        ds_ack *a;
        if (!cJSON_IsObject(item) || s->ack_count >= DS_ACKS_MAX) break;
        a = &s->acks[s->ack_count++];
        memset(a, 0, sizeof(*a));
        ds_field(item, "cid", a->cid, sizeof(a->cid));
        ds_field(item, "cmd", a->cmd, sizeof(a->cmd));
        ds_field(item, "state", a->state, sizeof(a->state));
        ds_field(item, "text", a->text, sizeof(a->text));
    }
}

static void ds_load_relay(ds_relay *r, const cJSON *obj)
{
    const cJSON *pending;
    const cJSON *history;
    memset(r, 0, sizeof(*r));
    if (!cJSON_IsObject(obj)) return;
    ds_field(obj, "directory", r->directory, sizeof(r->directory));
    pending = cJSON_GetObjectItemCaseSensitive(obj, "pending");
    if (cJSON_IsObject(pending)) {
        r->pending = true;
        ds_field(pending, "id", r->id, sizeof(r->id));
        ds_field(pending, "model", r->model, sizeof(r->model));
        ds_field(pending, "role", r->role, sizeof(r->role));
        ds_field(pending, "created", r->created, sizeof(r->created));
        r->round = (int)ds_num(pending, "round", 0);
        r->prompt = ds_dup(pending, "prompt");
    }
    history = cJSON_GetObjectItemCaseSensitive(obj, "history");
    if (cJSON_IsArray(history)) {
        const cJSON *item;
        cJSON_ArrayForEach(item, history) {
            if (r->history_count >= 8) break;
            (void)snprintf(r->history[r->history_count++], sizeof(r->history[0]), "%s %s %s", ds_str(item, "time") ? ds_str(item, "time") : "",
                           ds_str(item, "id") ? ds_str(item, "id") : "", ds_str(item, "outcome") ? ds_str(item, "outcome") : "");
        }
    }
}

static void ds_load_verification(ds_verification *v, const cJSON *obj)
{
    const cJSON *local;
    const cJSON *up;
    const cJSON *verdicts;
    memset(v, 0, sizeof(*v));
    if (!cJSON_IsObject(obj)) return;
    v->present = true;
    v->accepted = ds_bool(obj, "accepted", false);
    ds_field(obj, "time", v->time, sizeof(v->time));
    local = cJSON_GetObjectItemCaseSensitive(obj, "local");
    if (cJSON_IsObject(local)) ds_field(local, "status", v->local_status, sizeof(v->local_status));
    up = cJSON_GetObjectItemCaseSensitive(obj, "upstream");
    if (cJSON_IsObject(up)) {
        v->upstream_ran = ds_bool(up, "ran", false);
        v->upstream_passed = ds_bool(up, "passed", false);
        ds_field(up, "output", v->upstream, sizeof(v->upstream));
    }
    verdicts = cJSON_GetObjectItemCaseSensitive(obj, "verdicts");
    if (cJSON_IsArray(verdicts)) {
        const cJSON *item;
        cJSON_ArrayForEach(item, verdicts) {
            ds_verdict *d;
            if (v->verdict_count >= DS_VERDICTS_MAX) break;
            d = &v->verdicts[v->verdict_count++];
            memset(d, 0, sizeof(*d));
            ds_field(item, "model", d->model, sizeof(d->model));
            ds_field(item, "verdict", d->verdict, sizeof(d->verdict));
            ds_field(item, "notes", d->notes, sizeof(d->notes));
        }
    }
}

int ds_state_load(ds_snapshot *s, const char *state_dir, char *err, size_t cap)
{
    char path[DS_PATH + 32];
    size_t size = 0;
    char *data;
    cJSON *root;
    const cJSON *obj;
    long generation;
    (void)snprintf(path, sizeof(path), "%s/snapshot.json", state_dir);
    data = ds_read_file(path, &size);
    if (data == NULL) {
        (void)snprintf(err, cap, "cannot read %s: %s", path, strerror(errno));
        return -1;
    }
    root = cJSON_ParseWithLength(data, size);
    free(data);
    if (root == NULL || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        (void)snprintf(err, cap, "%s is not a JSON object", path);
        return -1;
    }
    generation = (long)ds_num(root, "generation", 0);
    if (s->loaded && generation == s->generation) {
        cJSON_Delete(root);
        return 1; /* unchanged */
    }
    ds_state_free(s);
    s->loaded = true;
    s->generation = generation;
    ds_field(root, "time", s->time, sizeof(s->time));
    ds_field(root, "version", s->version, sizeof(s->version));
    s->pid = (int)ds_num(root, "pid", 0);
    ds_field(root, "mode", s->mode, sizeof(s->mode));
    s->running = ds_bool(root, "running", false);
    s->want_step = cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(root, "want_step"));
    ds_field(root, "status", s->status, sizeof(s->status));
    ds_field(root, "activity", s->activity, sizeof(s->activity));
    ds_field(root, "error", s->error, sizeof(s->error));
    ds_field(root, "handle", s->handle, sizeof(s->handle));
    ds_field(root, "fork", s->fork, sizeof(s->fork));
    ds_field(root, "upstream", s->upstream, sizeof(s->upstream));
    ds_field(root, "desk", s->desk, sizeof(s->desk));
    ds_field(root, "repo", s->repo, sizeof(s->repo));
    ds_field(root, "state_dir", s->state_dir, sizeof(s->state_dir));
    ds_field(root, "operator_note", s->operator_note, sizeof(s->operator_note));
    obj = cJSON_GetObjectItemCaseSensitive(root, "preflight");
    if (cJSON_IsObject(obj)) {
        const cJSON *box = cJSON_GetObjectItemCaseSensitive(obj, "sandbox");
        s->preflight_lean = ds_bool(obj, "lean", false);
        s->preflight_git = ds_bool(obj, "git", false);
        s->preflight_gh = ds_bool(obj, "gh", false);
        s->preflight_node = ds_bool(obj, "node", false);
        ds_field(obj, "lean_detail", s->preflight_lean_detail, sizeof(s->preflight_lean_detail));
        ds_field(obj, "sched", s->preflight_sched, sizeof(s->preflight_sched));
        if (cJSON_IsObject(box)) {
            (void)snprintf(s->preflight_sandbox, sizeof(s->preflight_sandbox), "landlock %s (abi %d), network %s",
                           ds_str(box, "landlock") ? ds_str(box, "landlock") : "?", (int)ds_num(box, "landlock_abi", 0),
                           ds_str(box, "network") ? ds_str(box, "network") : "?");
        }
    }
    ds_load_step(&s->step, cJSON_GetObjectItemCaseSensitive(root, "step"));
    obj = cJSON_GetObjectItemCaseSensitive(root, "round");
    memset(&s->round, 0, sizeof(s->round));
    if (cJSON_IsObject(obj)) {
        s->round.active = true;
        s->round.number = (int)ds_num(obj, "number", 0);
        s->round.elapsed_s = (int)ds_num(obj, "elapsed_s", 0);
        ds_field(obj, "mode", s->round.mode, sizeof(s->round.mode));
        ds_field(obj, "artifact", s->round.artifact, sizeof(s->round.artifact));
        ds_field(obj, "started", s->round.started, sizeof(s->round.started));
        ds_field(obj, "objective", s->round.objective, sizeof(s->round.objective));
        ds_field(obj, "check", s->round.check, sizeof(s->round.check));
    }
    ds_load_rounds(s, cJSON_GetObjectItemCaseSensitive(root, "rounds"));
    s->rounds_total = (int)ds_num(root, "rounds_total", s->round_count);
    obj = cJSON_GetObjectItemCaseSensitive(root, "selected");
    memset(&s->selected, 0, sizeof(s->selected));
    if (cJSON_IsObject(obj)) {
        s->selected.present = true;
        s->selected.number = (int)ds_num(obj, "number", 0);
        ds_field(obj, "mode", s->selected.mode, sizeof(s->selected.mode));
        ds_field(obj, "status", s->selected.status, sizeof(s->selected.status));
        ds_field(obj, "artifact", s->selected.artifact, sizeof(s->selected.artifact));
        s->selected.objective = ds_dup(obj, "objective");
        s->selected.check = ds_dup(obj, "check");
        s->selected.evidence = ds_dup(obj, "evidence");
        s->selected.source = ds_dup(obj, "source");
        s->selected.claim = ds_dup(obj, "claim");
    }
    ds_load_agents(s, cJSON_GetObjectItemCaseSensitive(root, "agents"));
    ds_load_discovered(s, cJSON_GetObjectItemCaseSensitive(root, "discovered"));
    ds_load_metrics(&s->metrics, cJSON_GetObjectItemCaseSensitive(root, "metrics"));
    ds_load_alerts(s, cJSON_GetObjectItemCaseSensitive(root, "alerts"));
    ds_load_acks(s, cJSON_GetObjectItemCaseSensitive(root, "acks"));
    {
        const cJSON *queued = cJSON_GetObjectItemCaseSensitive(root, "queued");
        s->queued_count = cJSON_IsArray(queued) ? cJSON_GetArraySize(queued) : 0;
    }
    ds_load_relay(&s->relay, cJSON_GetObjectItemCaseSensitive(root, "relay"));
    obj = cJSON_GetObjectItemCaseSensitive(root, "publish");
    memset(&s->publish, 0, sizeof(s->publish));
    if (cJSON_IsObject(obj)) {
        ds_field(obj, "branch", s->publish.branch, sizeof(s->publish.branch));
        ds_field(obj, "commit", s->publish.commit, sizeof(s->publish.commit));
        ds_field(obj, "pushed_at", s->publish.pushed_at, sizeof(s->publish.pushed_at));
        ds_field(obj, "submitted_at", s->publish.submitted_at, sizeof(s->publish.submitted_at));
        ds_field(obj, "zip", s->publish.zip, sizeof(s->publish.zip));
        ds_field(obj, "fork", s->publish.fork, sizeof(s->publish.fork));
        ds_field(obj, "upstream", s->publish.upstream, sizeof(s->publish.upstream));
        s->publish.pr_hint = ds_dup(obj, "pr_hint");
    }
    ds_load_verification(&s->verification, cJSON_GetObjectItemCaseSensitive(root, "verification"));
    obj = cJSON_GetObjectItemCaseSensitive(root, "browser");
    memset(&s->browser, 0, sizeof(s->browser));
    if (cJSON_IsObject(obj)) {
        const cJSON *probe = cJSON_GetObjectItemCaseSensitive(obj, "last_probe");
        ds_field(obj, "backend", s->browser.backend, sizeof(s->browser.backend));
        ds_field(obj, "cdp", s->browser.cdp, sizeof(s->browser.cdp));
        ds_field(obj, "display", s->browser.display, sizeof(s->browser.display));
        ds_field(obj, "last_error", s->browser.last_error, sizeof(s->browser.last_error));
        ds_field(obj, "directory", s->browser.directory, sizeof(s->browser.directory));
        ds_join_into(cJSON_GetObjectItemCaseSensitive(obj, "sites"), ", ", s->browser.sites, sizeof(s->browser.sites));
        s->browser.reachable = ds_bool(obj, "reachable", false);
        ds_load_site_models(&s->browser, cJSON_GetObjectItemCaseSensitive(obj, "models"));
        s->browser.session_prompts = (int)ds_num(obj, "session_prompts", 12);
        s->browser.session_count = 0;
        {
            const cJSON *list = cJSON_GetObjectItemCaseSensitive(obj, "sessions");
            const cJSON *item;
            if (cJSON_IsArray(list)) {
                cJSON_ArrayForEach(item, list) {
                    ds_session *ss;
                    if (!cJSON_IsObject(item) || s->browser.session_count >= DS_SESSIONS_MAX) break;
                    ss = &s->browser.sessions[s->browser.session_count++];
                    memset(ss, 0, sizeof(*ss));
                    ds_field(item, "agent", ss->agent, sizeof(ss->agent));
                    ds_field(item, "site", ss->site, sizeof(ss->site));
                    ds_field(item, "step", ss->step, sizeof(ss->step));
                    ds_field(item, "label", ss->label, sizeof(ss->label));
                    ds_field(item, "url", ss->url, sizeof(ss->url));
                    ss->count = (int)ds_num(item, "count", 0);
                    ss->limit = (int)ds_num(item, "limit", 0);
                }
            }
        }
        s->browser.calls = (int)ds_num(obj, "calls", 0);
        if (cJSON_IsObject(probe) && ds_str(probe, "site") != NULL) {
            const cJSON *composer = cJSON_GetObjectItemCaseSensitive(probe, "composer");
            ds_field(probe, "site", s->browser.probe_site, sizeof(s->browser.probe_site));
            s->browser.probe_ok = ds_bool(probe, "ok", false);
            if (ds_str(probe, "error") != NULL) {
                (void)snprintf(s->browser.probe_summary, sizeof(s->browser.probe_summary), "%s: %.240s", s->browser.probe_site, ds_str(probe, "error"));
            } else {
                (void)snprintf(s->browser.probe_summary, sizeof(s->browser.probe_summary), "%s at %s: %s, composer %s, send %s, reply %s",
                               s->browser.probe_site, ds_clock(ds_str(probe, "time")),
                               ds_bool(probe, "logged_in", false) ? "signed in" : "NOT signed in",
                               cJSON_IsObject(composer) && ds_str(composer, "selector") ? ds_str(composer, "selector") : "not found",
                               ds_str(probe, "send") ? ds_str(probe, "send") : "not found", ds_str(probe, "reply") ? ds_str(probe, "reply") : "none yet");
            }
        }
    }
    ds_load_hub(s, cJSON_GetObjectItemCaseSensitive(root, "hub"), cJSON_GetObjectItemCaseSensitive(root, "pulls"));
    ds_load_events(s, cJSON_GetObjectItemCaseSensitive(root, "events"));
    ds_load_log_found(&s->log_found, cJSON_GetObjectItemCaseSensitive(root, "log_search"));
    ds_load_setup(&s->setup, cJSON_GetObjectItemCaseSensitive(root, "setup"));
    cJSON_Delete(root);
    {
        double written = ds_parse_time(s->time);
        s->age_s = written > 0.0 ? difftime(time(NULL), (time_t)written) : 0.0;
        s->stale = s->age_s > DS_STALE_S;
    }
    return 0;
}

int ds_json_quote(const char *text, char *out, size_t cap)
{
    size_t n = 0;
    const unsigned char *p = (const unsigned char *)(text != NULL ? text : "");
    if (cap < 3) return -1;
    out[n++] = '"';
    for (; *p != '\0'; ++p) {
        char buf[8];
        size_t k;
        if (*p == '"' || *p == '\\') {
            buf[0] = '\\';
            buf[1] = (char)*p;
            k = 2;
        } else if (*p == '\n') {
            memcpy(buf, "\\n", 2);
            k = 2;
        } else if (*p == '\t') {
            memcpy(buf, "\\t", 2);
            k = 2;
        } else if (*p == '\r') {
            memcpy(buf, "\\r", 2);
            k = 2;
        } else if (*p < 32) {
            (void)snprintf(buf, sizeof(buf), "\\u%04x", (unsigned)*p);
            k = 6;
        } else {
            buf[0] = (char)*p;
            k = 1;
        }
        if (n + k + 2 > cap) return -1;
        memcpy(out + n, buf, k);
        n += k;
    }
    out[n++] = '"';
    out[n] = '\0';
    return 0;
}

char *ds_json_quote_alloc(const char *text)
{
    size_t cap = (text != NULL ? strlen(text) : 0) * 6 + 3;
    char *out = (char *)malloc(cap);
    if (out == NULL) return NULL;
    if (ds_json_quote(text, out, cap) != 0) {
        free(out);
        return NULL;
    }
    return out;
}

int ds_state_command(const char *state_dir, const char *name, const char *fields)
{
    static unsigned counter = 0;
    char dir[DS_PATH + 16];
    char path[DS_PATH + 96];
    char tmp[DS_PATH + 104];
    struct timespec ts;
    FILE *f;
    (void)snprintf(dir, sizeof(dir), "%s/commands", state_dir);
    (void)mkdir(dir, 0700);
    (void)clock_gettime(CLOCK_REALTIME, &ts);
    counter++;
    (void)snprintf(path, sizeof(path), "%s/%010ld%09ld-%d-%04u.json", dir, (long)ts.tv_sec, (long)ts.tv_nsec, (int)getpid(), counter);
    (void)snprintf(tmp, sizeof(tmp), "%s.part", path);
    f = fopen(tmp, "w");
    if (f == NULL) return -1;
    (void)fprintf(f, "{\"cmd\": \"%s\"%s%s}\n", name, fields != NULL && fields[0] != '\0' ? ", " : "", fields != NULL ? fields : "");
    if (fclose(f) != 0) return -1;
    return rename(tmp, path);
}
