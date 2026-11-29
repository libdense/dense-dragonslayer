# Changelog

## 0.1.0 (2026-11-29)

The first public release.

- **The worker** (`python/dragonslayer/`, Python 3.10+, standard library
  only): takes a leased step from the pequalnp.com desk, keeps the lease
  alive, runs research rounds (a Python trial, a Lean helper or a
  candidate edit, chosen by a planner model and written by an executor
  model through an action loop), checks every result on the host, and
  asks the verifiers about a candidate Lean accepted. A checked proof is
  announced, archived as a zip, and pushed to your fork only when you
  press Push to fork (or with `publish.auto_push`). Interrupted rounds
  resume; a restart picks the step back up.
- **Checks on the host**: the project's plain-file rules (no `#`
  commands or compile-time code in the file), `lake env lean` on a
  scratch copy, the axiom audit (propext, Classical.choice, Quot.sound
  only), and the project's own checker when Node.js is present.
- **Containment without containers**: model commands run under user,
  network, mount and PID namespaces with Landlock and resource limits,
  with no network and a read-only home.
- **Models**: Ollama (streamed, stoppable), any OpenAI-compatible
  endpoint, the Anthropic API, web chats driven in a browser through
  the DevTools protocol (off by default; read the sites' terms first),
  and a by-hand relay. Per-model roles, priorities, latency percentiles,
  tokens and cost. GGUF models from Hugging Face are listed with their
  fit on your GPU and pulled into Ollama from the canvas.
- **The canvas** (C11, SDL3, OpenGL): twelve plates on one zoomable
  world: Setup, the step, the pipeline, the rounds, the artifact, the
  agents, controls, the relay, the metrics, the log (search with case,
  fuzzy and regex, a scrollbar, a window for a whole event), alerts and
  the key. Every click is acknowledged by the worker, and the control
  shows the pending value until it is.
- **Setup**: the canvas's Setup plate edits the settings a new
  installation needs and checks the host (GitHub CLI, the fork, the
  clone, Lean, the Mathlib cache, Node.js, the models, Ollama, the
  sandbox, the browser), with buttons that fill the handle and noreply
  address from `gh`, create the fork, clone the project and fetch the
  Mathlib cache. The worker takes no step without a handle.
- **The project clone** is fast-forwarded to upstream before each new
  step when it is clean, and the Mathlib cache is refreshed when the
  update needs it.
- `scripts/install-host.sh` checks a host (and installs packages on the
  Debian family); `scripts/start-worker.sh` and `scripts/start-canvas.sh`
  start the two halves; `scripts/screenshots.py` renders the README
  screenshots from a demo state.
