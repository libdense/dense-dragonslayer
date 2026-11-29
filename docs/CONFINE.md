# Containment without a container engine

dragonslayer runs on the host directly, as the user, with no container
engine, and contains what the models run with what the Linux kernel
offers an unprivileged process: user, network, mount and PID namespaces,
Landlock, and resource limits.

## What runs where

| what | how it runs |
|---|---|
| a Python trial rerun by the host (`python3 -I -B experiment.py`) | in the sandbox, in a fresh scratch directory holding only the trial |
| the executor's `shell` action | in the sandbox, in the job workspace |
| the executor's `lean` action, the helper check, the candidate check | `lake env lean FILE` on the host, from the fork's `lean/` directory, on a scratch copy, after the precheck |
| the project's checker (`node tools/check-lean.mjs`) | on the host, in the publication clone |
| model calls | HTTPS from the worker to the configured endpoints; Ollama on 127.0.0.1 |
| the web chats | a browser the worker starts (Chromium with its own profile on a Xephyr display, or Lightpanda), driven over a local DevTools socket; it holds your sign-ins and browses only the chat pages the adapters name |
| git | on the host, in the publication clone; pushes only on `push` |

## The sandbox (python/dragonslayer/sandbox.py)

1. **No network.** `unshare -r -n -- CHILD`: a user namespace (so no
   privilege is needed) and a new network namespace with only a loopback
   that is down. `socket.create_connection` fails with "Network is
   unreachable". When `unshare -r -n true` is refused on a host, the run is
   recorded with `network: host` and the log says so at startup; the
   worker still runs. Most distributions allow unprivileged user
   namespaces by default; Ubuntu 24.04 and later restrict them through
   AppArmor (README.md, "User namespaces").
2. **Landlock.** The child applies a ruleset to itself before `exec`:
   read and execute under `/usr`, `/bin`, `/sbin`, `/lib*`, `/etc`,
   `/opt`, `/proc`, `/sys`, the Python prefix; read and write under its
   work directory (and `/dev/null`, `/dev/zero`, `/dev/full`, `/dev/tty`);
   nothing else, for the child and anything it starts. Writing
   `~/anything` fails with EACCES. ABI 1 is enough; ABI 3
   adds truncation, ABI 5 device ioctls; the kernel's ABI is in the
   startup log and on the step plate. `sandbox.landlock` is `auto` (use it
   when the kernel has it), `on` (refuse to run without it), `off`.
3. **rlimits.** Address space (`memory_mb`, 4096), CPU seconds (`cpu_s`,
   300), file size (`file_mb`, 64), processes (`nproc`, 4096), no core
   dumps; and a wall clock deadline (`round.shell_timeout_s`,
   `round.python_timeout_s`) after which the whole process group is killed.
4. **A read-only home.** With the user namespace the child also gets a
   private mount namespace (`unshare -r -n -m`); inside it every path in
   `sandbox.ro_paths` (default `~`) is bound onto itself and remounted
   read-only, with the work directory bound writable on top. Landlock
   ABI 1 and 2 (Linux before 6.2, for example Debian 12's 6.1) do not
   restrict `truncate(2)` by path, so without this layer a command could
   empty a file it is not allowed to open for writing; with it, the call
   fails with EROFS. On newer kernels it is a second layer. Set
   `"ro_paths": []` to turn it off. The mount changes exist only inside
   the child's namespace.
5. **A PID namespace.** `unshare -p -f --kill-child` (with the user
   namespace) makes the command the first process of its own PID
   namespace, so when it ends, or is killed at its deadline or on Stop,
   the kernel ends everything it started, including `setsid cmd &`
   (without this, such a process outlived the run and kept writing in
   the workspace). `selftest` shows `pid_namespace`.
6. **A clean environment.** `PATH`, `HOME` under the work directory, `LANG=C`,
   `TMPDIR` in the work directory, `DRAGONSLAYER_SANDBOX=1`; no keys, no
   `DISPLAY`.

The child-side wrapper is `sandbox.py` itself, run as `python3 -I
sandbox.py --rw DIR --ro DIR ... -- COMMAND`; it imports only the standard
library, so `-I` (isolated mode) keeps the workspace's own `json.py` or
`os.py` from shadowing the library.

## What the precheck keeps away from Lean

A Lean file can run code at compile time (`#eval`, `initialize`, a
`macro` or `elab`, `run_cmd`, `run_tac`, an `elab_rules` or a `simproc`),
and that code runs with the worker's rights, outside the sandbox. The
worker refuses, before any `lake` run, every file that holds `#`,
`initialize`, `macro`, `syntax`, `notation`, `elab`, `unsafe`,
`native_decide`, `axiom`, `sorry` or `admit` anywhere, comments included,
and a double quote (string literals); these are also the project's own
rules (CONTRIBUTING.md, rule 1 of the plain file). Because a string can be
built without a quote (`String.mk [Char.ofNat ...]`), it also refuses every
name that runs code while compiling or reaches the operating system:
`run_cmd`, `run_tac`, `run_elab`, `run_meta`, `elab_rules`, `macro_rules`,
the `simproc` family, any `builtin_...` name, the `declare_...` and
`register_...` commands, and `IO`, `BaseIO`, `EIO`, `Process`, `System`,
`FilePath` as a name or a dotted part. No proof needs them, so a file that
passes is one the checker would read and one that runs nothing while it
compiles. This is a refusal list on the host side; Lean itself is not
sandboxed (it needs the toolchain and the Mathlib cache). `lake` itself runs with the operator's
environment because it needs the toolchain and the Mathlib cache; the
worker starts it with a timeout and never with `lake update`.

## What the worker itself may do

The worker reads and writes workspace files for the executor (its
`read`, `write` and `lean` actions) outside the sandbox, so it refuses a
path with a symlinked directory on the way and opens the last component
without following a link: a sandboxed command can make a symlink, but not
one the worker reads through.

The worker is not confined: it needs the desk, the model endpoints, the
repository, `lake`, `git`, `gh` and the state directory. It never pushes,
opens a pull request or releases a step with `submitted` on its own
(`publish.auto_push` makes the push automatic, and only the push). Keys
come from environment variables named in the registry and are never
written to the state directory; the relay prompt is written there as a
file, so keep in mind it holds the candidate and the step's context.
