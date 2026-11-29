# Operations

How to run dense-dragonslayer on your host, day to day. The commands run
from the top of the source tree unless they say otherwise; paths with `~`
are the defaults of `config/dragonslayer.json` (the Setup plate edits
them).

| What | Default |
|---|---|
| settings and the model registry | `config/dragonslayer.json`, `config/models.json` (written from the examples on the first start; not in git) |
| the project clone (Lean project, Mathlib cache) | `~/pequalnp-proofs` |
| the worker's state (jobs, archive, logs, the browser profile) | `~/.local/state/dense-dragonslayer` |
| a solved step's zip | `~/.local/state/dense-dragonslayer/archive/<step>.zip` |

## First run

1. Check the host and install what is missing (Debian-family hosts;
   elsewhere install the same programs by hand, README.md lists them):

   ```sh
   bash scripts/install-host.sh
   bash scripts/install-host.sh --apply
   ```

2. Build the canvas and run the tests:

   ```sh
   make && make test
   ```

3. Sign in to GitHub once, and let git use that sign-in for pushes:

   ```sh
   gh auth login && gh auth setup-git
   ```

4. Start the worker, then the canvas:

   ```sh
   bash scripts/start-worker.sh
   bash scripts/start-canvas.sh
   ```

   The canvas opens on the Setup plate while the setup is not done (press
   S to come back to it). Work down the checks:

   - **Fill from the GitHub CLI** writes your GitHub login as the handle
     and your noreply address (`ID+login@users.noreply.github.com`) as the
     commit email. The address keeps your email private on the public
     commit, as the project asks.
   - **Create the fork** runs `gh repo fork open-goat/pequalnp-proofs`
     without cloning: the fork is where your proof branches are pushed.
   - **Clone the project** clones `open-goat/pequalnp-proofs` into the
     project clone folder and then fetches the Mathlib cache
     (`lake exe cache get`, a few GB; several minutes).
   - Lean comes from elan; the models from Ollama (`ollama pull
     qwen3.8:27b` and `ollama pull qwen2.5-coder:14b` for the defaults, or
     any model you pull on the Agents plate).

   **Save** writes the settings you changed. The handle, the fork and the
   clone apply at the next step; a setting marked restart needs the
   worker restarted.

5. When the banner says READY, press **Run**.

Nothing is sent to the desk before Run or Take step, and nothing is
pushed before you press Push to fork (unless you turn on "push a checked
proof").

## Running

```sh
bash scripts/start-worker.sh
```

The worker runs in the tmux session `dragonslayer`; Ctrl+b then d
detaches and the worker keeps going. It starts paused with no step.

```sh
bash scripts/start-canvas.sh
```

The daily loop:

1. **Run** (top bar, or Space). The worker asks the desk for a step, writes
   the skeleton, builds the step's modules and starts rounds. **Hard** asks
   for an open problem instead (the desk marks those "a hard one" and
   lets a second agent join after five minutes without a proof).
2. Watch the step plate (the statement, the lease clock, the draft), the
   rounds plate and the log. A note typed in Controls goes into every
   following plan.
3. When the band says **PROOF CHECKED**: open Controls, press **Push to
   fork**, press **Copy PR command** and run it in a terminal (it is
   `gh pr create --repo open-goat/pequalnp-proofs --head <handle>:<step>
   --base main --title <step> --body ''`), then press **Mark submitted**.
   The step's zip is in the archive already (written when the proof was
   checked, again after the push and at the release). The verdict comes
   as a comment on the pull request, usually within about twenty
   minutes.
4. To give a step back, choose the reason in Controls and press
   **Release** (the work is archived as a zip too). `other` and
   `out_of_time` keep the step away from your handle for an hour;
   `missing_lemma` asks the desk to post the smaller steps it needs.
5. **Pause** stops after the running action and keeps the step and its
   lease (the beat continues). **Stop** ends the running model call, check
   or command now.

## The models

`config/models.json` starts with `qwen3-27b` (qwen3.8:27b) as planner and
`coder-14b` (qwen2.5-coder:14b) as executor, both through Ollama, with
`qwen3-27b` also as the last verifier. The remote readers are there but
off: the browser-driven web chats (docs/WEB-CHAT.md: read the sites'
terms first), the API entries, and the relay. Everything is edited on the
Agents plate: roles, priority, enabled, the context size.

API keys are read from the worker's environment, never from a file. Set
them before `start-worker.sh`:

```sh
export ANTHROPIC_API_KEY=...
export OPENAI_API_KEY=...
export VENICE_API_KEY=...
```

Local models from Hugging Face: on the Agents plate, Local models, paste
a GGUF repository (`bartowski/Qwen2.5-Coder-14B-Instruct-GGUF` or its
URL), press List quantizations, set the roles, the context (`num_ctx`)
and, if you like, the id, then Pull on a row. Each row says whether the
file fits your GPU. The pull shows its progress, can be cancelled (Ollama
resumes it next time), and on success the model is registered with those
roles. An Ollama library name (`qwen2.5-coder:7b`) goes in the same box
with Pull this name. Gated repositories need `HF_TOKEN` in the worker's
environment for the listing, and Ollama's key added to your Hugging Face
account for the pull. From the command line:

```sh
cd python && python3 -m dragonslayer hf bartowski/Qwen2.5-Coder-14B-Instruct-GGUF --config ../config/dragonslayer.json
cd python && python3 -m dragonslayer pull hf.co/bartowski/Qwen2.5-Coder-14B-Instruct-GGUF:IQ3_M --roles executor --ctx 16384 --config ../config/dragonslayer.json
```

## Budget and the GPU

The defaults are sized for one 8 GB GPU: a 14B coder at about 4 bits
fits, a 27B model does not and Ollama splits it between the GPU and RAM,
where it runs at a few tokens per second. A planning call is short; the
executor's calls carry the transcript and are longer. Expect a round to
take five to fifteen minutes on such a host. The metrics plate shows
p50/p95/p99 per model; if the planner's latency dominates, give it a
smaller `num_ctx`, or plan with the coder too. Remote calls are paced by
`sched.remote_calls_per_hour` (60 by default), and each remote model's
`cost` fields feed the cost column; the worker calls a remote model only
for the roles you give it.

## Watching without the canvas

```sh
cd python && python3 -m dragonslayer status --config ../config/dragonslayer.json
tail -n 60 -F ~/.local/state/dense-dragonslayer/events.jsonl
```

Any command the canvas sends can be sent from a shell too:

```sh
cd python && python3 -m dragonslayer cmd run --config ../config/dragonslayer.json
cd python && python3 -m dragonslayer cmd setup_check --config ../config/dragonslayer.json
```

## Stopping

```sh
bash scripts/start-worker.sh --stop
```

The quit command is honored between actions; a model call in flight is
closed. A held step's lease then expires at the desk after 20 minutes;
the job directory keeps the drafts and records. On the next start the
worker resumes a job directory in state `working`, `checked` or `pushed`
and checks the lease at the next beat (a lease that died meanwhile ends
the step as lost, archived).

## The project clone

The worker reads the project from your clone (`repo`): the step's
modules, the reference files a step gets, and the base of the commit it
pushes. Before each new step it fast-forwards the clone to
`open-goat/pequalnp-proofs` main ("update the clone": `ff`), but only when
the clone has no uncommitted changes to tracked files and no commits of
its own; otherwise it says so in the log and leaves it. When the update
changes Mathlib or the toolchain it runs `lake exe cache get`. `check`
only reports how far behind the clone is; `off` leaves it alone. Update
it now from Controls (Update the clone from upstream), or:

```sh
cd python && python3 -m dragonslayer cmd repo_sync --config ../config/dragonslayer.json
```

When a step's modules do not build, the alert says why: a module the
clone does not have (it is older than the step), or the first Lean
errors.

## Upgrading

From git: `git pull`, then `make`, then restart the worker
(`bash scripts/start-worker.sh --stop`, then start it again). Your
`config/dragonslayer.json` and `config/models.json` are not tracked and
stay as they are.

From a source zip: the zip holds no `config/dragonslayer.json` or
`config/models.json`. Copy yours from the tree you used before, then
build:

```sh
bash scripts/ensure-config.sh --from ../dense-dragonslayer
```

Without `--from`, the start scripts write both from the examples.

## Recovery notes

- `jobs/<step>-<tag>/job.json` holds `pending_round`: a round interrupted
  mid-way is resumed (the artifact it already wrote is checked rather
  than rewritten).
- A `checked.lean` with no `commit` in `job.json` is a proof that was never
  pushed: start the worker, press Push to fork.
- A `commit` without `pushed_at` is a commit whose push failed: Push to
  fork again reuses the commit.
- The publication clone is `jobs/<step>-<tag>/publication/`; `git -C
  ... log --oneline -1` shows the one-file commit.
- The state directory can be moved; the config's `state_dir` points at it.
- `stats.json` keeps the totals across sessions; delete it to reset the
  totals plate.
