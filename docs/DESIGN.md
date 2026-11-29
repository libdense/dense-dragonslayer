# dense-dragonslayer: design

## What it is for

The pequalnp.com desk hands out steps: one Lean 4 statement each, with a
lease. A step can take a hundred rounds of experiments before a proof, or
never yield one, so the cost of a round and the cost of a wrong push
decide the design:

- the coordinating model is local (an Ollama model on the host's GPU), so
  rounds cost electricity, not credits;
- remote models (an API with a key, or a web chat driven in a browser)
  are used only where they are worth it, when you enable them: reading a
  candidate that Lean already accepted, before anything is pushed;
- there are no containers: Landlock, user namespaces and rlimits contain
  what the models run;
- every round is a durable record, the checks on the host are
  deterministic, and an interrupted round resumes;
- the operator has a canvas, not a tmux pane and a grep;
- the step's work is archived as a zip, a checked proof is announced, and
  the push to the fork, the pull request and the release are the
  operator's acts.

## The parts

```
python/dragonslayer/
  config     settings and the model registry (defaults, strict merge)
  desk       next / beat / step / release against https://pequalnp.com/desk
  job        one leased step: assignment, workspace, rounds, checks, zip
  rounds     the planner, the executor's action loop, the deterministic checks,
             the verifier call
  agents     providers: ollama, openai-compatible (venice.ai, OpenAI,
             OpenRouter, llama-server...), anthropic, browser (a web chat
             driven in a browser), relay (web chat by hand); the registry
             with per-model stats
  cdp        a Chrome DevTools Protocol client on the standard library
  browser    the web chat driver: chromium on Xephyr, lightpanda, or an
             attached browser; site adapters; probe
  sandbox    Landlock + unshare -r -n + rlimits, no container engine
  lean       the plain-file precheck (join.txt and CONTRIBUTING.md), lake env
             lean on scratch copies, the axiom audit, the project's checker
  publish    the one-file commit on branch <step>, the push to the fork
  sched      libdense_sched lanes and token buckets (ctypes), python fallback
  host       nvidia-smi, notify-send, load average
  state      snapshot.json, events.jsonl, the command queue, atomic writes
  daemon     the loop: lease, rounds, gates, commands, alerts, snapshot
src/view/    the dense plates canvas: GL batch renderer, FreeType text, UI
             helpers, the editor, the platform layer on SDL3
src/app/     the client: snapshot reader (cJSON), command writer, scene, plates
```

The worker and the canvas are two processes that share a directory. The
canvas never reads a job directory or calls a model; it draws the
snapshot and writes command files. Anything else (a shell script, an
agent) can do the same, and the worker runs without the canvas.

## A step, start to end

1. **Take.** `GET /desk/next?handle=...[&hard=1]`. The gap's shape is
   checked (id, module and file must agree; the import list must be plain
   names) before a job directory is made: `jobs/<step>-<12 hex of
   sha256(lease)>/` with the assignment, the skeleton `Candidate.lean`
   (imports, an empty helper namespace, the exact theorem with sorry),
   `notes.md`, and a read-only export of `lean/PEqualNP` as reference. The
   project modules the step imports are built once (`lake build`).
2. **Beat.** A background thread renews the lease every 10 minutes (the
   desk gives 20 minutes past the last beat); a 410 ends the step: the work
   is archived as lost and the worker takes the next one. The six-hour
   ceiling releases a working step as `out_of_time` a little early.
3. **Round.** The planner model gets the assignment, the draft, the last
   candidate check, the notes, the latest artifacts, the recent rounds and
   the checked helper claims, and answers `{mode, objective, check}`.
   Modes: `python` (a trial the host reruns alone offline, exit 0 passes),
   `lean` (a helper with a theorem `research_result`, compiled and audited),
   `candidate` (an edit of the assigned file). A plan that repeats a recent
   objective, or a third python plan after two passes, falls back to a
   fixed alternation. The executor model then acts through JSON actions
   (`write`, `read`, `shell`, `lean`, `done`), at most `executor_steps` of
   them; `shell` runs in the sandbox, `lean` compiles a workspace file with
   the host's lake after the precheck. The host checks the artifact and
   writes `rounds/NNNNNN.json`: mode, objective, check, status, evidence,
   sha256, who planned and executed, timings. An interrupted round is
   resumed from its pending record on restart.
4. **Candidate gate.** A changed candidate goes through the precheck
   (every rule of join.txt and CONTRIBUTING.md the worker can check
   without Lean: imports, forbidden words even in comments, `#` and `"`,
   the four options, the two attributes, the helper namespace, the exact
   header, the theorem last), then `lake env lean` on a scratch copy with
   `example : <statement> := <module>` and `#print axioms <module>`
   appended. The feedback goes to the next plan.
5. **Verify.** A candidate Lean accepted is placed in the publication clone
   at its path and, when Node.js is present, run through
   `tools/check-lean.mjs` (the project's own checker, which also judges the
   pull request). Then the verifier models read it: the posted statement,
   the allowed imports, the local audit line and the file, and answer
   `{verdict: pass|concern, notes, file?}`. `verify.required` passes are
   needed; a corrected file offered by a verifier is adopted only if it
   passes the whole local gate again. A step with no verifier enabled is
   accepted on the local gate alone, with a warning in the log.
6. **Announce.** `checked.lean` is written, the step's zip is saved to
   `archive/<step>.zip`, an alert of level `alert` is raised (the canvas
   band, a chime, `notify-send`), and the worker waits.
7. **Publish, by you.** `push` commits the one file on branch `<step>` in
   the publication clone (detached at the base commit recorded when the
   step was taken, the GitHub noreply address as author) and pushes it to
   the fork. You open the pull request against `open-goat/pequalnp-proofs`
   with the `gh pr create` command the canvas shows. `mark_submitted`
   tells the desk `reason=submitted` and archives the step.
   `publish.auto_push` makes step 7's push automatic; the pull request and
   the release stay yours.

## The models and their roles

| role | who, by default | what it does |
|---|---|---|
| planner | `qwen3-27b` (qwen3.8:27b through Ollama, 16k context) | chooses the next experiment |
| executor | `coder-14b` (qwen2.5-coder:14b), then `qwen3-27b` | writes the artifact through the action loop |
| verifier | `qwen3-27b` until a remote reader is enabled: the web chats `web-claude`, `web-chatgpt`, `web-venice` (browser-driven), the API entries (with a key), the relay | reads a candidate Lean accepted |
| finalizer | the same web chats and API entries | not used yet: the role is in the registry, the rewrite pass is not |

Every model has a priority (lower first), roles, an enabled flag, and its
stats (calls, errors, tokens in and out, latency p50/p95/p99, cost from the
price fields). The canvas edits all of it; "Ask Ollama" lists what is
pulled and adds a model in one click. The whole loop can be local: disable
the relay and the remote entries and the worker accepts on the local gate
plus the project's checker.

The two local models share one GPU (8 GB in the defaults' sizing) and a
lot of RAM. Ollama keeps
the last model loaded (`ollama.keep_alive`); switching between the 27B
planner and the 14B coder costs a reload each time. The round structure
keeps the switches to two per round at most (plan, then execute, then
check with no model). If the switch cost dominates, make `qwen3-27b` the
only executor too (one model, no switching) or use the coder for both.

## The scheduler

The scheduler arbitrates the two scarce things on one host. Its lanes
(strict tiers, weighted deficit round robin in a tier) order what wants
the GPU next, with the candidate check and the verifier in tier 0 (a
proof that is nearly done goes first), the executor in tier 1, the
planner in tier 2 and background polls in tier 3; its token bucket paces
the remote and relay calls (`sched.remote_calls_per_hour`), so no loop
can burn a budget in a minute. `sched.py` uses libdense_sched (from
libdense, a separate project) through ctypes with a self-test when the
library is installed, and carries a Python implementation of the same
semantics otherwise; the Python one is the default. The scheduler's
engine and the bucket's level are on the metrics plate.

This is a modest role on purpose. The worker runs one step and one round
at a time, so the lanes mostly order the candidate check ahead of a
pending plan when both are due; they become load-bearing when several
steps run at once (`&another=1`, up to five).

## The web chats in a browser

Web chats the operator is signed in to (claude.ai, chatgpt.com,
venice.ai) can be the critical readers, driven through the DevTools
protocol: the worker starts Chromium on a Xephyr display with a
persistent profile, the operator signs in once, and each request opens
a new chat, inserts the prompt, sends, and waits for the reply to settle.
Lightpanda (headless, no renderer) is the other backend for pages that
need no sign-in; an already-running browser can be attached. The page
markup of each site is a JSON adapter (config/browser-sites.json) with a
probe command, because those pages change without notice. They are off
until the operator enables them, after reading the sites' terms
(docs/WEB-CHAT.md).

The browser lives on its own X display, visible to the operator, driven
by the worker. A vision model reading screenshots of that display was not
needed: the DOM is available through CDP, which is exact and cheap; the
relay remains for a human or another automation.

## Containment without containers

docs/CONFINE.md has the details. The short version: a Python trial or a
shell command runs under `unshare -r -n` (no network), Landlock (reads of
the system and the toolchain, writes only under its work directory), and
rlimits, with a wall clock deadline that kills the process group. A Lean
file reaches `lake` only after the precheck, and a file with no `#`
command, `initialize`, `macro`, `syntax` or `elab` runs nothing while it
compiles. Model calls leave the host through HTTPS to the configured
endpoints only; the relay leaves it through your clipboard.

## The canvas

One world of twelve plates in the dense plates style (ink field, cream
paper, double rules, Dense Plate Serif), the camera panning and zooming
over it, keys 1 to 9 flying to the plates and S to Setup. Application
plates (setup, rounds, artifact, agents, controls, relay) are live at 45
percent zoom and above
and take the wheel and the keyboard when entered; diagram plates (step,
pipeline, metrics, log, alerts, key) draw at every zoom. The HUD carries
the mode chip, the lease clock, Run/Pause, Take step, Stop, Push to fork
or Mark submitted when they apply, the alert band with Acknowledge, the
activity strip, and the Go to bar. The client polls the snapshot four times
a second (every 80 ms while a command waits for its answer) and reports a
worker that has not written for 20 seconds.

The Setup plate is drawn from the worker's definitions
(`config.SETUP_FIELDS`): each setting has a kind (text, number, on/off,
choice), a group, a help line and when it applies (now, at the next step,
after a restart), so a new setting appears in the plate without canvas
code. Save sends `config_set`; the worker validates, test-loads and
writes `config/dragonslayer.json` atomically, applies what it can at
once, and holds the handle, the fork and the clone until the step in
hand ends. Beside the settings are the checks (`setup.py`): gh signed
in, the fork, the clone, Lean, the Mathlib cache, node, the models,
Ollama, the sandbox and, when web chats are enabled, the browser. Each
says what is wrong and how to fix it, and four have a button (fill the
handle from gh, create the fork, clone the project, fetch the Mathlib
cache). Without a handle the worker takes no step.

Every click that sends a command carries a `cid`, and the control it came
from draws the value it will have, with an umber pending mark, until the
worker's ack arrives (normally within a quarter of a second): a role
letter or an on/off box changes at once, Run reads Starting... or
Pausing..., and a pause that waits for the running action keeps saying
Pausing... until the action ends. A refused command becomes a notice with
the worker's reason; a queued one says it runs when the current action
ends; a command nobody reads says the worker is not running. The HUD
shows "N waiting" while commands are unanswered or queued.

When nothing moves, no command waits, no editor has the keyboard and no
solve alert pulses, the frame loop sleeps on the event queue (about four
frames a second, woken at once by input) instead of drawing at the
display's rate.

## The worker's threads

- the worker thread: steps, rounds, checks, pushes; its waits end early
  on a control command;
- the command thread: reads `commands/` every 100 ms, applies the quick
  commands, queues the worker ones, starts the long ones (probes,
  discoveries) on helper threads, and writes the acks;
- the host thread: the GPU reading, the models' availability (every 30
  s), the lease renewal, the browser's reachability: everything that may
  block on the network or a slow tool;
- the snapshot thread: writes `snapshot.json` when something changed (at
  most five times a second) and every `snapshot_refresh_s` anyway, without
  an fsync (it is rewritten constantly; the job files keep theirs).

Stop reaches into the running work: Ollama replies are streamed and the
stream is closed on stop (the activity line shows the tokens written so
far), Lean and `lake` run in their own process group and are killed, and
sandboxed commands are killed. A stopped candidate check or verification
runs again at the next Run rather than counting as a failure.
