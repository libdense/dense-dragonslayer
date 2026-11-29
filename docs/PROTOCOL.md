# The state directory

Everything the canvas, the CLI and any other tool need is in
`state_dir` (default `~/.local/state/dense-dragonslayer`). The worker
writes it; readers poll it. No sockets, no server.

```
snapshot.json        the whole picture, rewritten atomically (generation counter)
events.jsonl         one JSON object per line, appended
commands/*.json      commands for the worker, consumed in name order and deleted
relay/               web chat relay: <id>.request.md, <id>.answer.txt, <id>.cancel, pending.json
jobs/<step>-<tag>/   one directory per leased step (python/dragonslayer/job.py)
archive/<step>.zip   the saved work of a step
stats.json           totals across sessions
```

## snapshot.json

Written after every state change and every `metrics.snapshot_refresh_s`
(2 s). Readers compare `generation`; a `time` older than 20 s means the
worker is not running or is stuck in a long action.

| key | content |
|---|---|
| `generation`, `time`, `version`, `pid` | the writer |
| `mode` | `idle` `waiting` `working` `checking` `verifying` `checked` `pushed` `submitted` `paused` `error` `stopped` |
| `running`, `status`, `activity`, `error`, `want_step` | the loop |
| `handle`, `fork`, `upstream`, `desk`, `repo`, `state_dir`, `preflight` | the host and the settings |
| `step` | `null` or the held step: `id`, `title`, `statement`, `module`, `file`, `imports`, `context`, `sketch`, `refutation`, `unlocks`, `dead`, `hard`, `state` (`working` `checked` `pushed` `submitted` `released` `lost`), `lease_seconds_left`, `total_seconds_left`, `last_beat`, `rounds`, `candidate_checks`, `feedback`, `candidate` (first 20000 chars), `notes`, `dir`, `shard` |
| `round` | `null` or the round in progress: `number`, `mode`, `objective`, `check`, `artifact`, `started`, `elapsed_s` |
| `rounds`, `rounds_total` | the last 400 round records, compact: `number`, `mode`, `status`, `objective`, `artifact`, `planner`, `executor`, `elapsed_round_s`, `finished`, `evidence` (240 chars) |
| `selected` | the round chosen with `select_round`, with its `source` (48000 chars) and full `evidence` |
| `agents` | the registry with stats: `id`, `provider`, `model`, `base_url`, `roles`, `enabled`, `priority`, `available`, `why`, `calls`, `errors`, `tokens_in`, `tokens_out`, `latency_p50/p95/p99`, `cost_usd`, `last_error`, `busy`, `note`, `api_key_env` |
| `discovered`, `ollama_tags` | what Ollama lists (after `discover_ollama`) |
| `metrics` | `uptime_s`, `session_rounds`, `rounds_per_hour`, `round_p50_s/p95/p99`, `check_p50_s/p95/p99`, `checks`, `status_counts`, `gpu` (nvidia-smi), `ollama_loaded`, `load`, `sched` (engine, remote tokens, GPU switches, lanes), `totals` |
| `alerts` | `id`, `time`, `level` (`alert` `warn` `bad`), `text`, `acknowledged`, `kind` (`proof_checked`, `pushed`), `step` |
| `relay` | `pending` (`id`, `model`, `role`, `round`, `created`, `prompt`, `answer_path`) or `null`; `history`; `directory` |
| `publish` | `branch`, `commit`, `pushed_at`, `submitted_at`, `zip`, `pr_hint`, `fork`, `upstream` |
| `verification` | the last verification: `local`, `upstream` (the project's checker), `verdicts`, `accepted` |
| `operator_note` | the note that goes into every plan |
| `browser` | `backend`, `cdp`, `reachable`, `processes`, `display`, `sites`, `last_error`, `last_probe`, `calls`, `directory`, `models` (per site: the `models` its menu listed, the `current` one, `time`), `session_prompts` (the default prompts per conversation), `sessions` (the open conversations: `agent`, `site`, `step`, `label`, `count`, `limit`, `url`, `started`, `last`) |
| `log_search` | the last whole-log search: `query`, `case`, `mode`, `levels`, `matches` (events), `scanned`, `total`, `complete`, `time`, `error` |
| `hub` | the last Hugging Face listing: `repo`, `time`, `error`, `projector`, `files` (`file`, `quant`, `size` bytes, `parts`, `name` the Ollama name, `id` the registry id it would get, `pullable`, `note`) |
| `pulls` | Ollama pulls: `name`, `status`, `completed`, `total` (bytes), `fraction`, `done`, `error`, `elapsed_s` |
| `setup` | the Setup plate: `fields` (each setting of `config.SETUP_FIELDS`: `key`, `label`, `kind` (`text` `bool` `int` `choice`), `choices`, `min`, `max`, `group`, `help`, `applies` (`now`, `next step`, `restart`), `value`, and `shown` for an empty value that is derived, such as the fork), `checks` (`id`, `label`, `state` (`ok` `warn` `bad`), `text`, `fix`, `action` (the command of its button, or empty)), `ready` (no `bad` check and a handle), `checked`, `time`, `task` (the setup action running: `text`, `state`, `time`; empty when none), `pending` (settings that wait for the step in hand), `config_path` |
| `events` | the last 240 events: `seq`, `time`, `level` (`info` `good` `warn` `bad` `alert`), `text` (up to 2400 characters; its line breaks kept), `step`, `history` (from an earlier session) |

## Round statuses

| status | mode | meaning |
|---|---|---|
| `test exited 0` | python | the trial, rerun alone in a fresh sandbox, exited 0 |
| `test failed` | python | nonzero exit or timeout |
| `helper checked` | lean | compiled; `research_result` depends only on propext, Classical.choice, Quot.sound; `claim` holds its statement |
| `helper failed`, `helper audit failed`, `helper rejected` | lean | Lean errors; an extra axiom; the precheck refused it |
| `draft changed` | candidate | the candidate was edited; the host checked it (see `step.feedback`) |
| `draft unchanged` | candidate | the round left the file as it was |
| `missing artifact` | any | no regular file of at most 512 KiB |

`step.feedback` after a candidate check starts with `candidate checked`,
`candidate failed`, `candidate audit failed` or `candidate rejected`.

## Commands

A command is a JSON object with `cmd` in a file under `commands/`; the
name decides the order (the canvas and the CLI use a timestamp, the pid
and a counter). Unknown commands and malformed files are logged and
deleted. From the CLI: `python3 -m dragonslayer cmd NAME KEY=VALUE ...`.

A command may carry `cid`, a short id of the sender's choosing (the
canvas sends `c<pid>-<n>`). The worker then answers it in the snapshot's
`acks` list (the last 60):

    {"cid": "c4211-17", "cmd": "push", "state": "queued", "text": "runs when the current action ends", "time": "..."}

| state | meaning |
|---|---|
| `done` | applied; the snapshot that carries the ack already shows the effect |
| `queued` | accepted; runs on the worker thread when the running action ends (`push`, `mark_submitted`, `zip`) |
| `started` | running on its own thread (`discover_*`, `browser_*`); `done` or `error` follows |
| `error` | refused or failed; `text` says why (also in the events) |

`queued` in the snapshot lists the commands waiting for the worker
thread. A command without `cid` is handled the same way, unanswered.

| cmd | fields | effect |
|---|---|---|
| `run` | `hard` (optional) | rounds proceed; with no step held, one is taken |
| `pause` | | stops after the running action; the step and its beat stay |
| `stop` | | ends the running model call, Lean check or sandboxed command now and abandons the round; a stopped candidate check runs again at `run` |
| `take_step` | `hard`, `another` | asks the desk once; `another` holds a second step (not run yet); refused until a handle is set |
| `release` | `reason` | releases the held step with a join.txt reason; archives it |
| `push` | | commits and pushes the checked proof to the fork |
| `mark_submitted` | | tells the desk `submitted`; archives the step |
| `zip` | | writes `archive/<step>.zip` now |
| `select_round` | `number` | fills `selected` in the snapshot |
| `ack_alert` | `id` (0 = all) | marks alerts acknowledged |
| `note` | `text` | the operator note for the planner |
| `model_add` | the entry's fields | adds a model to `config/models.json` |
| `model_remove` | `id` | removes it |
| `model_set` | `id`, any of `enabled`, `roles`, `priority`, `role_priority`, `model`, `base_url`, `api_key_env`, `options`, `think`, `timeout_s`, `note`, `site`, `chat_model`, `session_prompts`; or `role` and `on` | edits it; `role`/`on` turns one role on or off against the current list (what the canvas sends, so quick clicks do not overwrite each other) |
| `discover_ollama` | | fills `discovered` from Ollama |
| `discover_endpoints` | | fills `discovered` from every OpenAI-compatible endpoint in the registry |
| `browser_open` | | starts the browser backend (Xephyr and Chromium by default) so you can sign in |
| `browser_probe` | `site` | opens the site in the browser and reports what the adapter finds (`browser.last_probe`) |
| `browser_new_chat` | `id` (a browser agent; empty: every one) | closes its open conversation; the next prompt starts a new chat |
| `log_search` | `query`, `case`, `mode` (`plain`, `fuzzy`, `regex`), `levels` | searches the whole log file (every session), newest first, into `log_search` (300 matches at most) |
| `log_search_clear` | | empties `log_search` |
| `browser_models` | `site` | opens the site, opens its model menu (`model_picker`) and reads the options into `browser.models`; sends nothing |
| `hf_files` | `repo` (user/repo or a huggingface.co URL) | lists the repository's GGUF quantizations into `hub` |
| `ollama_pull` | `name` (hf.co/user/repo:QUANT, a huggingface.co URL, or an Ollama library name), `id` (optional), `roles`, `num_ctx` (optional) | pulls it into Ollama, then registers it (provider ollama, `options.num_ctx` when given); refused at once when the id exists, the name or roles are wrong, or a pull is running |
| `repo_sync` | | fast-forwards the project clone to upstream main now (between actions); with a step held, an update that changes Mathlib or the toolchain waits for the next step |
| `ollama_pull_cancel` | `name` | stops the pull; Ollama keeps the downloaded part and resumes it next time |
| `relay_answer` | `id`, `text` | answers the pending relay request |
| `relay_cancel` | `id` (optional) | cancels it |
| `config_set` | `values` (an object of Setup keys, dotted: `{"handle": "x", "lease.hard": true}`) | validates them, writes `config/dragonslayer.json` (test-loaded first, then replaced atomically) and applies them; the handle, the fork and the clone wait while a step is in hand (`setup.pending`), `browser.backend` needs a restart |
| `setup_check` | | runs the Setup checks into `setup.checks` (also at the worker's start) |
| `setup_identity` | | fills the handle and the noreply commit email from `gh api user` |
| `setup_fork` | | `gh repo fork <upstream> --clone=false`: creates your fork on GitHub (no clone, no push) |
| `setup_clone` | | clones the upstream project into the (empty or missing) project clone folder, then fetches the Mathlib cache |
| `setup_cache` | | `lake exe cache get` in the clone |
| `quit` | | the worker exits after the running action |

The worker reads `commands/` on its own thread ten times a second,
whatever the round is doing. `run`, `pause`, `stop`, `take_step`,
`release`, the model and relay commands, `select_round`, `ack_alert`,
`note` and `quit` apply at once (`pause` lets the running action end;
`stop` ends it). `push`, `mark_submitted` and `zip` are checked at once
(an impossible one is refused) and run on the worker thread between
actions. The worker's waits (no step at the desk, after an error) end
early on a control command (`run`, `pause`, `stop`, `take_step`,
`release`, `quit`, or a queued one), not on other clicks.
