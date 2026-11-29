/* dense-dragonslayer - the canvas client: the snapshot the worker writes,
 * the commands the client sends, the plates and the HUD. The client never
 * touches a job directory or a model: it reads <state_dir>/snapshot.json
 * and writes command files into <state_dir>/commands (docs/PROTOCOL.md). */
#ifndef DS_APP_H
#define DS_APP_H

#include "../view/view_canvas.h"
#include "../view/view_editor.h"
#include "../view/view_ui.h"
#include "ds_widgets.h"

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifndef DS_VERSION_STRING
#define DS_VERSION_STRING "unversioned" /* the Makefile passes the content of VERSION */
#endif

#define DS_ROUNDS_MAX 400
#define DS_AGENTS_MAX 32
#define DS_DISCOVERED_MAX 64
#define DS_EVENTS_MAX 240
#define DS_ALERTS_MAX 40
#define DS_VERDICTS_MAX 8
#define DS_LINE 304
#define DS_SHORT 48
#define DS_PATH 512

typedef struct ds_round {
    int number;
    char mode[16];
    char status[40];
    char objective[DS_LINE];
    char artifact[DS_SHORT];
    char planner[DS_SHORT];
    char executor[DS_SHORT];
    double elapsed_s;
    char finished[24];
    char evidence[248];
} ds_round;

typedef struct ds_agent {
    char id[DS_SHORT];
    char provider[16];
    char model[120];
    char base_url[160];
    char roles[96];
    char why[96];
    char last_error[200];
    char note[200];
    char api_key_env[40];
    char site[24];
    char chat_model[80];
    int session_prompts; /* a browser agent's prompts per conversation; 0: the browser's default */
    bool enabled;
    bool available;
    bool busy;
    int priority;
    int calls;
    int errors;
    long tokens_in;
    long tokens_out;
    double p50, p95, p99;
    double cost_usd;
} ds_agent;

typedef struct ds_discovered {
    char name[120];
    char family[64];
    char parameters[28];
    char provider[16];
    char base_url[160];
    char api_key_env[40];
    long size;
    bool known;
} ds_discovered;

#define DS_EVENT_TEXT 2432
#define DS_LOG_FOUND_MAX 300

typedef struct ds_event {
    int seq;
    int level; /* 0 info, 1 good, 2 warn, 3 bad, 4 alert */
    bool history;
    char time[24];
    char step[48];
    char text[DS_EVENT_TEXT]; /* the whole event; it may hold line breaks */
} ds_event;

/* The worker's search of the whole log (events.jsonl). */
typedef struct ds_log_found {
    char query[304];
    char mode[12];
    char error[DS_LINE];
    char time[24];
    bool case_sensitive;
    bool complete;      /* every match is here (fewer than the limit) */
    double scanned;
    ds_event items[DS_LOG_FOUND_MAX];
    int count;
    bool present;
} ds_log_found;

typedef struct ds_alert {
    int id;
    int level;
    bool acknowledged;
    char time[24];
    char kind[24];
    char text[404];
} ds_alert;

typedef struct ds_step {
    bool held;
    bool hard;
    char id[32];
    char title[200];
    char module[96];
    char file[120];
    char imports[240];
    char unlocks[DS_LINE];
    char state[16];
    char lease_expires[40];
    char last_beat[24];
    char checked_at[24];
    char tag[16];
    int lease_seconds_left;
    int total_seconds_left;
    int rounds;
    int candidate_checks;
    char *statement;
    char *context;
    char *sketch;
    char *refutation;
    char *dead;
    char *feedback;
    char *candidate;
    char *notes;
    char dir[DS_PATH];
} ds_step;

typedef struct ds_pending {
    bool active;
    int number;
    int elapsed_s;
    char mode[16];
    char artifact[DS_SHORT];
    char started[24];
    char objective[DS_LINE];
    char check[DS_LINE];
} ds_pending;

typedef struct ds_selected {
    bool present;
    int number;
    char mode[16];
    char status[40];
    char artifact[DS_SHORT];
    char *objective;
    char *check;
    char *evidence;
    char *source;
    char *claim;
} ds_selected;

typedef struct ds_verdict {
    char model[DS_SHORT];
    char verdict[16];
    char notes[400];
} ds_verdict;

typedef struct ds_verification {
    bool present;
    bool accepted;
    char time[24];
    char local_status[40];
    char upstream[DS_LINE];
    bool upstream_ran;
    bool upstream_passed;
    int verdict_count;
    ds_verdict verdicts[DS_VERDICTS_MAX];
} ds_verification;

typedef struct ds_metrics {
    int uptime_s;
    int session_rounds;
    double rounds_per_hour;
    double round_p50, round_p95, round_p99;
    double check_p50, check_p95, check_p99;
    int checks;
    int count_python_pass, count_python_fail, count_helper_pass, count_helper_fail, count_cand_changed, count_cand_unchanged, count_other;
    bool gpu_present;
    char gpu_name[64];
    double gpu_util, gpu_mem_used, gpu_mem_total, gpu_temp;
    char ollama_loaded[200];
    double load;
    char sched_engine[160];
    int remote_tokens;
    int gpu_switches;
    long steps_taken, rounds_total, proofs_checked, proofs_pushed, steps_released;
} ds_metrics;

typedef struct ds_relay {
    bool pending;
    char id[16];
    char model[DS_SHORT];
    char role[16];
    int round;
    char created[24];
    char *prompt;
    char directory[DS_PATH];
    int history_count;
    char history[8][64];
} ds_relay;

#define DS_SITES_MAX 4
#define DS_SITE_MODELS_MAX 40

/* The chat models one web chat's picker offered when last listed. */
typedef struct ds_site_models {
    char site[16];
    char current[80];
    char time[24];
    char models[DS_SITE_MODELS_MAX][80];
    int count;
} ds_site_models;

#define DS_SESSIONS_MAX 8

/* A web chat conversation the worker keeps open for the next prompt. */
typedef struct ds_session {
    char agent[64];
    char site[16];
    char step[48];
    char label[80];
    char url[160];
    int count;
    int limit;
} ds_session;

typedef struct ds_browser {
    ds_site_models site_models[DS_SITES_MAX];
    int site_models_count;
    ds_session sessions[DS_SESSIONS_MAX];
    int session_count;
    int session_prompts; /* the browser's default prompts per conversation */
    char backend[16];
    char cdp[48];
    char display[16];
    char last_error[DS_LINE];
    char sites[160];
    char directory[DS_PATH];
    char probe_site[24];
    char probe_summary[DS_LINE];
    bool reachable;
    bool probe_ok;
    int calls;
} ds_browser;

#define DS_HUB_MAX 40
#define DS_PULLS_MAX 6

/* One GGUF quantization in a Hugging Face repository. */
typedef struct ds_hub_file {
    char name[200];     /* the Ollama name: hf.co/user/repo:QUANT */
    char file[160];
    char quant[24];
    char id[64];        /* the registry id it would get */
    char note[240];
    double size;        /* bytes */
    bool pullable;
} ds_hub_file;

typedef struct ds_hub {
    char repo[120];
    char error[DS_LINE];
    char time[24];
    ds_hub_file files[DS_HUB_MAX];
    int count;
    bool projector;
} ds_hub;

/* An Ollama pull and its progress. */
typedef struct ds_pull {
    char name[200];
    char status[120];
    char error[DS_LINE];
    double fraction;
    double completed;
    double total;
    double elapsed_s;
    bool done;
} ds_pull;

typedef struct ds_publish {
    char branch[32];
    char commit[48];
    char pushed_at[24];
    char submitted_at[24];
    char zip[DS_PATH];
    char fork[80];
    char upstream[80];
    char *pr_hint;
} ds_publish;

#define DS_ACKS_MAX 64

/* What the worker made of one command the canvas sent (by its cid). */
typedef struct ds_ack {
    char cid[40];
    char cmd[32];
    char state[12];   /* done, queued, started, error */
    char text[DS_LINE];
} ds_ack;

#define DS_SETUP_FIELDS_MAX 24
#define DS_SETUP_CHECKS_MAX 20
#define DS_SETUP_CHOICES_MAX 4

/* One Setup setting (config.SETUP_FIELDS on the worker side), with its value. */
typedef struct ds_setup_field {
    char key[48];
    char label[48];
    char kind[8];       /* text, bool, int, choice */
    char group[24];
    char help[240];
    char applies[16];   /* now, next step, restart */
    char choices[DS_SETUP_CHOICES_MAX][16];
    int choice_count;
    char value[304];    /* text, the number, the choice; "true"/"false" */
    char shown[160];    /* what an empty value means (the fork: <handle>/pequalnp-proofs) */
    int min, max;
} ds_setup_field;

/* One Setup check: ok, warn, bad; with the fix and the action button. */
typedef struct ds_setup_check {
    char id[16];
    char label[48];
    char state[8];
    char text[404];
    char fix[404];
    char action[24];
} ds_setup_check;

typedef struct ds_setup {
    ds_setup_field fields[DS_SETUP_FIELDS_MAX];
    int field_count;
    ds_setup_check checks[DS_SETUP_CHECKS_MAX];
    int check_count;
    bool present;   /* the worker sends Setup (0.1.0 and later) */
    bool ready;
    bool checked;
    char config_path[DS_PATH];
    char time[24];
    char task[DS_LINE];
    char pending[DS_LINE];
} ds_setup;

typedef struct ds_snapshot {
    long generation;
    char time[24];
    char version[16];
    int pid;
    char mode[16];
    bool running;
    bool want_step;
    char status[DS_LINE];
    char activity[DS_LINE];
    char error[DS_LINE];
    char handle[40];
    char fork[80];
    char upstream[80];
    char desk[80];
    char repo[DS_PATH];
    char state_dir[DS_PATH];
    bool preflight_lean, preflight_git, preflight_gh, preflight_node;
    char preflight_lean_detail[120];
    char preflight_sandbox[120];
    char preflight_sched[160];
    ds_step step;
    ds_pending round;
    ds_round rounds[DS_ROUNDS_MAX];
    int round_count;
    int rounds_total;
    ds_selected selected;
    ds_agent agents[DS_AGENTS_MAX];
    int agent_count;
    ds_discovered discovered[DS_DISCOVERED_MAX];
    int discovered_count;
    ds_hub hub;
    ds_pull pulls[DS_PULLS_MAX];
    int pull_count;
    ds_log_found log_found;
    ds_setup setup;
    ds_metrics metrics;
    ds_alert alerts[DS_ALERTS_MAX];
    int alert_count;
    ds_relay relay;
    ds_publish publish;
    ds_browser browser;
    ds_verification verification;
    char operator_note[2004];
    ds_event events[DS_EVENTS_MAX];
    int event_count;
    ds_ack acks[DS_ACKS_MAX];
    int ack_count;
    int queued_count;   /* commands waiting for the worker thread */
    bool loaded;    /* a snapshot was ever read */
    bool stale;     /* the worker's snapshot is older than DS_STALE_S */
    double age_s;
} ds_snapshot;

typedef enum ds_art_tab {
    DS_TAB_SOURCE = 0,
    DS_TAB_EVIDENCE,
    DS_TAB_CANDIDATE,
    DS_TAB_NOTES,
    DS_TAB_COUNT
} ds_art_tab;

#define DS_PENDING_MAX 32

/* A command the canvas sent and the worker has not finished. key names
 * what it changes ("running", "enabled:<model>", "role:<model>:<role>")
 * so the control can show the value it will have; value is that value. */
typedef struct ds_cmd {
    char cid[24];
    char cmd[32];
    char key[96];
    int value;
    int state;          /* 0 written, 1 queued, 2 started */
    uint64_t sent_ms;
    bool warned;        /* the "worker has not read it" notice was shown */
} ds_cmd;

typedef struct ds_app {
    vw_canvas canvas;
    vw_ui ui;
    float ui_scale;
    float hud_scale;
    vw_view view;
    vw_input focus_input;
    uint64_t frame_ms;

    char state_dir[DS_PATH];
    ds_snapshot *snap;
    long seen_generation;
    uint64_t last_poll_ms;
    int last_alert_id;    /* the newest alert the tone was played for */
    bool tone;
    bool headless;

    dw_widgets w;
    int rounds_scroll;
    int art_tab;
    int art_scroll;
    int events_scroll;
    /* the log plate: search, filters, scrollbar, the floating event window */
    vw_editor log_query;
    vw_editor session_prompts;   /* prompts per chat for the selected browser agent */
    bool log_case;
    int log_mode;                /* 0 plain, 1 fuzzy, 2 regex */
    unsigned log_levels;         /* bit per level shown; 0: all */
    bool log_history;            /* the list shows the whole-log search */
    bool log_follow;             /* the list keeps to the newest line */
    float log_top;               /* the first row shown */
    bool log_dragging;
    float log_drag_dy;
    bool log_window_open;
    ds_event log_window;         /* a copy: the list moves on while it is open */
    float log_window_scroll;
    /* Setup: an editor per text and number field, and the values not yet saved */
    vw_editor setup_edit[DS_SETUP_FIELDS_MAX];
    char setup_synced[DS_SETUP_FIELDS_MAX][304]; /* the worker's value the editor was last set to */
    char setup_local[DS_SETUP_FIELDS_MAX][16];   /* a bool or choice changed here and not saved ("" none) */
    int setup_hover;                             /* the field whose help shows, -1 none */
    bool setup_autofly;                          /* fly to Setup once if the first checked snapshot is not ready */
    int agents_scroll;
    int relay_scroll;
    int release_choice;
    int provider_choice;
    bool add_open;
    vw_editor add_id;
    vw_editor add_model;
    vw_editor add_url;
    vw_editor add_key;
    vw_editor note;
    vw_editor relay_answer;
    vw_editor chat_model;   /* the web chat model label for the selected browser agent */
    vw_editor hf_repo;      /* a Hugging Face repository (or an Ollama name) */
    vw_editor pull_id;
    vw_editor pull_ctx;
    int agents_tab;         /* 0 the table, 1 the web chats, 2 local models */
    char chat_agent[64];    /* the browser agent the chat model editor is for */
    bool pull_roles[4];     /* planner, executor, verifier, finalizer for the next pull */
    int focus_editor;     /* which editor has the keyboard: 0 none, 1.. see ds_plates.c */
    bool editors_loaded;
    int selected_round;

    bool overview_fit;    /* the camera rests where the overview put it: refit when the HUD insets change */
    float overview_top, overview_bottom;

    char notice[200];
    uint64_t notice_until_ms;
    ds_cmd pending[DS_PENDING_MAX];
    int pending_count;
    unsigned cid_counter;
    int lively_frames;    /* full-rate frames left before the idle wait */
    bool quit;
} ds_app;

/* ds_state.c: the snapshot file and the command files. */
int ds_state_load(ds_snapshot *s, const char *state_dir, char *err, size_t cap);
void ds_state_free(ds_snapshot *s);
/* Writes {"cmd": name, ...fields} as one command file; fields is a JSON
 * object text without the braces ("\"hard\": true") or NULL. Returns 0. */
int ds_state_command(const char *state_dir, const char *name, const char *fields);
/* A JSON string literal (quoted and escaped) of text, into out. */
int ds_json_quote(const char *text, char *out, size_t cap);
char *ds_json_quote_alloc(const char *text);
int ds_level_of(const char *name);

/* ds_scene.c */
void ds_scene_init(ds_app *app, vw_view view, bool focus);
void ds_scene_go(ds_app *app, vw_view view, bool animate);
bool ds_scene_keys(ds_app *app, const vw_input *in);
void ds_scene_input(ds_app *app, const vw_input *in);
void ds_draw_frame(ds_app *app, const vw_input *in);
void ds_notice(ds_app *app, const char *text);

/* ds_commands.c: commands with acknowledgements. ds_send writes one with a
 * fresh cid; ds_send_keyed also records the value the control will have,
 * which ds_pending_value reports until the worker answers. */
void ds_send(ds_app *app, const char *name, const char *fields, const char *notice);
void ds_send_keyed(ds_app *app, const char *name, const char *fields, const char *notice, const char *key, int value);
bool ds_pending_value(const ds_app *app, const char *key, int *value);
/* Matches the snapshot's acks against the pending commands (after a load). */
void ds_pending_resolve(ds_app *app);
/* Notices for commands nobody read (also when no snapshot loads). */
void ds_pending_age(ds_app *app);
/* The worker's effective run state: the pending click, else the snapshot. */
bool ds_effective_running(const ds_app *app);
/* The label for the Run button: Run, Pause, Starting..., Pausing... */
const char *ds_run_label(const ds_app *app);
/* The worker is in an action (a model call, a check) that a pause waits for. */
bool ds_worker_busy(const ds_snapshot *s);

/* ds_plates.c: plate content in local (application plates) or world units. */
void ds_plate_step(ds_app *app, const vw_input *in);
void ds_plate_pipeline(ds_app *app, const vw_input *in);
void ds_plate_metrics(ds_app *app, const vw_input *in);
void ds_plate_events(ds_app *app, const vw_input *in);
void ds_plate_alerts(ds_app *app, const vw_input *in);
void ds_plate_key(ds_app *app, const vw_input *in);
void ds_plate_rounds(ds_app *app, vw_rect area);
void ds_plate_artifact(ds_app *app, vw_rect area);
void ds_plate_agents(ds_app *app, vw_rect area);
void ds_plate_setup(ds_app *app, vw_rect area);
void ds_plate_controls(ds_app *app, vw_rect area);
void ds_plate_relay(ds_app *app, vw_rect area);
void ds_plate_cover_line(ds_app *app, int plate, char *out, size_t cap);
vw_color ds_status_color(const char *status);
vw_color ds_mode_color(const char *mode);
bool ds_editor_focus(ds_app *app);

#endif
