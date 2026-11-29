"""The worker daemon: the lease, the rounds, the gates, the commands and the
snapshot the canvas draws.

    python3 -m dragonslayer run --config config/dragonslayer.json

One thread runs the work (a round can take many minutes); a second beats
the lease and refreshes the snapshot; commands from the canvas are read
between actions. Nothing is pushed and no step is released without a
command (or the publish.auto_push setting), and the desk is told
`submitted` only after the operator opened the pull request.
"""

from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import collections
import threading
import time
import traceback
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional

from dragonslayer import VERSION, config as cfgmod, host, hub, lean, setup as setupmod
from dragonslayer.agents import AgentError, Registry, Relay
from dragonslayer.browser import BrowserChat, BrowserError
from dragonslayer.desk import Desk, DeskError, LeaseGone, LEASE_ROLLING_S, REASONS, parse_expiry
from dragonslayer.job import Job, read_artifact, sha256_text
from dragonslayer.publish import Publisher, PublishError
from dragonslayer.rounds import RoundRunner, RoundStopped, STATUS_PASS
from dragonslayer.sandbox import Sandbox, SandboxError
from dragonslayer.sched import Arbiter
from dragonslayer.state import Commands, Events, Snapshot, atomic_json, atomic_text, now_iso, percentiles, read_json

MODES = ("idle", "waiting", "working", "checking", "verifying", "checked", "pushed", "submitted", "paused", "error", "stopped")
ROUNDS_IN_SNAPSHOT = 400
ALERTS_MAX = 40
BEAT_MARGIN_S = 120.0


def private_dir(path: Path) -> str:
    """Makes the state directory readable by its owner only: it holds the
    prompts, the relay answers and the browser profile with your sign-ins,
    and anyone who can write commands/ can steer the worker. Returns what
    it changed ("" when nothing)."""
    try:
        st = path.stat()
        if st.st_uid == os.getuid() and st.st_mode & 0o077:
            os.chmod(path, 0o700)
            return f"state directory {path} made private (mode 700; it was {oct(st.st_mode & 0o777)[2:]})"
    except OSError as exc:
        return f"could not make {path} private: {exc}"
    return ""


class Daemon:
    def __init__(self, cfg: Dict[str, Any], desk: Optional[Desk] = None, registry: Optional[Registry] = None,
                 tools: Optional[lean.LeanTools] = None, publisher: Optional[Publisher] = None,
                 sandbox: Optional[Sandbox] = None, echo: Optional[Callable[[str], None]] = print,
                 config_path: Optional[str] = None) -> None:
        self.cfg = cfg
        self.config_path = config_path  # where Setup writes (None: Setup is read-only)
        self.setup_report: Dict[str, Any] = {}
        self.setup_task: Dict[str, Any] = {}
        self.pending_settings: Optional[Dict[str, Any]] = None
        self.pending_keys: List[str] = []  # Setup keys saved but waiting for the step in hand
        self.setup_runner = subprocess.run   # what Setup's checks and actions run (git, gh); the tests fake it
        self.setup_on_start = True  # run the Setup checks at the start and after a save (the tests turn it off)
        self.state_dir = Path(cfg["state_dir"])
        self.state_dir.mkdir(parents=True, exist_ok=True, mode=0o700)
        self.state_private = private_dir(self.state_dir)
        self.jobs_dir = self.state_dir / "jobs"
        self.archive_dir = self.state_dir / cfg["publish"]["zip_dir"]
        self.events = Events(self.state_dir / "events.jsonl", echo)
        self.snapshot = Snapshot(self.state_dir / "snapshot.json", VERSION)
        self.commands = Commands(self.state_dir / "commands")
        self.relay = Relay(self.state_dir / "relay")
        self.models = cfgmod.load_models(cfg["models_file"])
        self.browser = BrowserChat(cfg["browser"], self.state_dir, self.log, cfg["browser"].get("sites_file", ""))
        self.registry = registry or Registry(self.models, cfg["models_file"], self.relay, cfg["ollama"]["base_url"],
                                             cfg["ollama"]["keep_alive"], browser=self.browser)
        if registry is not None and getattr(registry, "browser", None) is None:
            registry.browser = self.browser
        self.desk = desk or Desk(cfg["desk_url"], cfg["handle"], float(cfg["lease"]["request_gap_s"]))
        self.sandbox = sandbox or Sandbox(cfg["sandbox"])
        self.tools = tools or lean.LeanTools(Path(cfg["repo"]))
        self.publisher = publisher or Publisher(cfg, Path(cfg["repo"]))
        self.arbiter = Arbiter(cfg["sched"])
        self.runner = RoundRunner(cfg, self.registry, self.sandbox, self.tools, self.log, self.set_activity, self.should_stop)
        self.lock = threading.RLock()
        self.job: Optional[Job] = None
        self.running = False
        self.quit = False
        self.stop_flag = False
        self.want_step: Optional[Dict[str, Any]] = None
        self.pending_release: Optional[str] = None
        self.mode = "idle"
        self.status = "stopped"
        self.activity = ""
        self.error = ""
        self.alerts: List[Dict[str, Any]] = []
        self.alert_seq = 0
        self.selected_round = 0
        self.round_cache: List[Dict[str, Any]] = []
        self.started_at = time.time()
        self.last_beat = 0.0
        self.last_no_step = 0.0
        self.lease_lost = False
        self.lease_lost_reason = ""
        self.gpu: Dict[str, Any] = {"present": False}
        self.last_gpu = 0.0
        self.last_avail = 0.0
        self.stats = read_json(self.state_dir / "stats.json", {}) or {}
        for key in ("steps_taken", "rounds_total", "proofs_checked", "proofs_pushed", "steps_released"):
            self.stats.setdefault(key, 0)
        self.session_rounds = 0
        self.empty_rounds = 0
        self.round_times: List[float] = []
        self.preflight: Dict[str, Any] = {}
        self.threads: List[threading.Thread] = []
        # commands: read by the command thread, answered in the snapshot
        self.cmd_lock = threading.Lock()
        self.acks: "collections.deque[Dict[str, Any]]" = collections.deque(maxlen=60)
        self.worker_tasks: "collections.deque[Dict[str, Any]]" = collections.deque()
        self.helpers: Dict[str, threading.Thread] = {}
        self.wake = threading.Event()          # set by a command: the worker's waits end early
        self.dirty = threading.Event()         # set by publish(): the snapshot thread writes soon
        self.avail_due = True
        self.progress_text = ""
        self.recheck_candidate = False
        self.browser_seen = False
        self.read_cache: Dict[str, Any] = {}
        self.control_gen = 0
        self.hub_list: Dict[str, Any] = {}       # the last Hugging Face file list
        self.log_found: Dict[str, Any] = {}      # the last whole-log search
        self.pulls: Dict[str, hub.Pull] = {}     # Ollama pulls, by model name
        self.tools.stop = self.should_stop
        self.registry.progress = self._progress

    # ------------------------------------------------------------ logging

    def log(self, text: str, level: str = "info", **fields: Any) -> None:
        self.events.log(text, level, **fields)
        if self.job is not None and fields.get("step"):
            try:
                self.job.log(f"[{level}] {text}")
            except OSError:
                pass

    def set_activity(self, text: str) -> None:
        self.activity = text[:300]
        self.progress_text = ""
        self.publish()

    def _progress(self, model_id: str, chunks: int) -> None:
        self.progress_text = f"{model_id} has written {chunks} tokens"
        self.publish()

    def idle(self, seconds: float) -> None:
        """Waits up to seconds; a control command (run, pause, stop, take a
        step, release, a queued push or zip) ends the wait at once. Other
        clicks (a round, a model toggle) leave it, so they never trigger an
        early desk request."""
        if seconds <= 0:
            return
        start = self.control_gen
        deadline = time.monotonic() + seconds
        while self.control_gen == start and not self.quit:
            left = deadline - time.monotonic()
            if left <= 0:
                return
            self.wake.wait(left)
            self.wake.clear()

    def alert(self, text: str, level: str = "alert", **fields: Any) -> Dict[str, Any]:
        self.alert_seq += 1
        item = {"id": self.alert_seq, "time": now_iso(), "level": level, "text": text[:400], "acknowledged": False}
        item.update({k: v for k, v in fields.items() if isinstance(v, (str, int, float, bool))})
        self.alerts.append(item)
        del self.alerts[:-ALERTS_MAX]
        self.log(text, level, **fields)
        if self.cfg["alerts"]["notify_send"]:
            host.notify("dense-dragonslayer", text, "critical" if level == "alert" else "normal")
        self.publish()
        return item

    def should_stop(self) -> bool:
        """Polled by the round runner, the Lean runs, the sandbox and the
        model calls: whether the running work must stop. (The command thread
        reads the commands; this reads them too, so a worker without that
        thread, as in the tests, still answers them.)"""
        if not self.threads:
            self.pump_commands()
        return self.stop_flag or self.quit or self.lease_lost

    # ------------------------------------------------------------ setup

    def start(self) -> None:
        self.log(f"dense-dragonslayer {VERSION} starting; state in {self.state_dir}", "info")
        if self.state_private:
            self.log(self.state_private, "info")
        ok, detail = self.tools.available()
        self.preflight = {"lean": ok, "lean_detail": detail, "sandbox": self.sandbox.describe(), "sched": self.arbiter.description,
                          "git": shutil.which("git") is not None, "gh": shutil.which("gh") is not None,
                          "node": shutil.which(self.cfg["verify"]["node"]) is not None}
        self.log(f"lean: {detail}" if ok else f"lean is not usable: {detail}", "info" if ok else "warn")
        box = self.sandbox.describe()
        self.log(f"sandbox: landlock {box['landlock']} (abi {box['landlock_abi']}), network {box['network']}, "
                 f"read-only {', '.join(box['ro_home']) if box['ro_home'] else 'nothing'}",
                 "info" if box["landlock"] == "on" and box["network"] == "none" and (box["ro_home"] or box["landlock_abi"] >= 3) else "warn")
        if box["landlock_abi"] in (1, 2) and not box["ro_home"]:
            self.log("Landlock ABI 1/2 does not restrict truncate(2); without the read-only home a sandboxed command could empty a file it cannot write", "warn")
        self.log(f"scheduler: {self.arbiter.description}", "info")
        self.registry.refresh_availability()
        self.warn_roles()
        for m in self.registry.snapshot():
            self.log(f"model {m['id']} ({m['provider']} {m['model']}): {'available' if m['available'] else m['why']}",
                     "info" if m["available"] else "warn")
        self.resume_job()
        if not self.cfg.get("handle"):
            self.log("Setup is needed: open the Setup plate in the canvas (press S), set your GitHub handle, and check the list", "warn")
        if self.setup_on_start:
            self.start_helper({"cmd": "setup_check"})
        for name, target in (("dragonslayer-commands", self.command_loop), ("dragonslayer-host", self.host_loop),
                             ("dragonslayer-snapshot", self.snapshot_loop)):
            thread = threading.Thread(target=target, name=name, daemon=True)
            thread.start()
            self.threads.append(thread)
        self.publish_now()

    def warn_roles(self) -> None:
        """Web chats are built and tested as readers; as planner or executor
        each request is a new chat, so a round takes many minutes. Said once
        per change, not refused."""
        for m in self.registry.models:
            if m["enabled"] and m["provider"] in ("browser", "relay"):
                heavy = [r for r in m["roles"] if r in ("planner", "executor")]
                if heavy:
                    self.log(f"model {m['id']} ({m['provider']}) holds the {' and '.join(heavy)} role: every plan and every executor "
                             f"step is a web chat prompt, so a round can take 10 to 30 minutes; the local models are the intended "
                             f"planner and executor", "warn")

    def resume_job(self) -> None:
        """Picks up a job directory left by an earlier run."""
        if not self.jobs_dir.is_dir():
            return
        candidates = []
        for path in sorted(self.jobs_dir.iterdir()):
            job = Job.open(path)
            if job is not None and job.state in ("working", "checked", "pushed"):
                candidates.append(job)
        if not candidates:
            return
        job = candidates[-1]
        self.job = job
        self.registry.session_tag = job.step_id
        self.round_cache = job.round_records()
        self.log(f"resuming {job.step_id} ({job.state}, {len(self.round_cache)} rounds); the lease is checked at the next beat",
                 "warn", step=job.step_id)
        self.last_beat = 0.0

    # ------------------------------------------------------------ background thread

    def command_loop(self) -> None:
        """Reads the command files ten times a second, whatever the worker
        thread is doing (a model call, a Lean check, a wait)."""
        while not self.quit:
            try:
                self.pump_commands()
            except Exception as exc:  # the thread must not die
                self.events.log(f"commands: {type(exc).__name__}: {exc}", "warn")
            time.sleep(0.1)

    def host_loop(self) -> None:
        """The slow, blocking readings: the GPU, the models' availability,
        the lease renewal. Kept off the snapshot thread so a slow desk or
        Ollama never freezes what the canvas sees."""
        while not self.quit:
            try:
                now = time.time()
                if now - self.last_gpu > float(self.cfg["metrics"]["gpu_poll_s"]):
                    self.gpu = host.gpu_status()
                    self.last_gpu = now
                    loaded = [m.get("name", "") for m in self.registry.ollama_loaded]
                    if loaded:
                        self.arbiter.note_gpu_model(loaded[0])
                    self.publish()
                if self.avail_due or now - self.last_avail > 30.0:
                    self.avail_due = False
                    self.registry.refresh_availability()
                    self.last_avail = time.time()
                    self.publish()
                self.beat_if_due()
                if self.browser.reachable(cache_s=15.0) != self.browser_seen:
                    self.browser_seen = not self.browser_seen
                    self.publish()
            except Exception as exc:
                self.log(f"host readings: {type(exc).__name__}: {exc}", "warn")
            time.sleep(0.5)

    def snapshot_loop(self) -> None:
        """Writes the snapshot when something changed (at most five times a
        second) and every snapshot_refresh_s anyway, as the heartbeat."""
        refresh = float(self.cfg["metrics"]["snapshot_refresh_s"])
        while not self.quit:
            self.dirty.wait(refresh)
            self.dirty.clear()
            self.publish_now()
            time.sleep(0.2)

    def beat_if_due(self, force: bool = False) -> None:
        job = self.job
        if job is None or self.lease_lost or job.state in ("submitted", "released", "lost"):
            return
        interval = float(self.cfg["lease"]["beat_interval_s"])
        if not force and time.time() - self.last_beat < interval:
            return
        self.last_beat = time.time()
        try:
            expires = self.desk.beat(job.lease_id)
            with self.lock:
                job.meta["lease_expires"] = expires
                job.meta["last_beat"] = now_iso()
                job.save()
            self.log(f"lease renewed for {job.step_id}" + (f" until {expires}" if expires else ""), "info")
        except LeaseGone as exc:
            self.lease_lost = True
            self.lease_lost_reason = str(exc)
            self.stop_flag = True
            self.log(f"lease gone for {job.step_id}: {exc}", "bad", step=job.step_id)
        except DeskError as exc:
            self.log(f"renewal pending: {exc}", "warn")
            self.last_beat = time.time() - interval + 60.0

    # ------------------------------------------------------------ commands

    WORKER_COMMANDS = ("push", "mark_submitted", "zip", "note_store", "repo_sync")
    CONTROL_COMMANDS = ("run", "pause", "stop", "take_step", "release", "quit")
    HELPER_COMMANDS = ("discover_ollama", "discover_endpoints", "browser_probe", "browser_open", "browser_models", "hf_files", "ollama_pull",
                       "browser_new_chat", "log_search", "setup_check", "setup_identity", "setup_fork", "setup_clone", "setup_cache")

    def sync_repo(self, step: str = "", allow_toolchain_change: bool = True) -> Dict[str, Any]:
        """Brings the project clone to upstream main (publish.repo_sync)."""
        mode = str(self.cfg["publish"].get("repo_sync", "ff"))
        if mode == "off":
            return {}
        if mode == "check":
            self.log(self.publisher.fork_sync_status(), "info", step=step or None)
            return {}
        self.set_activity("updating the project clone from upstream main")
        try:
            result = self.publisher.sync_checkout(allow_toolchain_change)
        except (PublishError, ValueError) as exc:
            self.set_activity("")
            self.log(f"could not update the project clone: {str(exc)[:300]}", "warn", step=step or None)
            return {"text": f"could not update it: {str(exc)[:160]}"}
        self.set_activity("")
        self.log(result["text"], "warn" if result["blocked"] else "info", step=step or None)
        return result

    def config_set(self, values: Dict[str, Any]) -> None:
        """Saves Setup values to the settings file and applies them: most at
        once, the handle, fork and clone after the step in hand, the browser
        backend at the next start."""
        if not self.config_path:
            raise ValueError("this worker was started without a settings file; Setup cannot save")
        if not isinstance(values, dict) or not values:
            raise ValueError("no values")
        try:
            new = cfgmod.update_settings(self.config_path, {str(k): v for k, v in values.items()})
        except cfgmod.ConfigError as exc:
            raise ValueError(str(exc)) from None
        held = self.job is not None and self.job.state in ("working", "checked", "pushed")
        later = [k for k in values if k in ("handle", "fork", "repo") and held]
        restart = [k for k in values if k == "browser.backend"]
        self.apply_settings(new, [k for k in values if k not in later])
        if later:
            self.pending_settings = new
            self.pending_keys = sorted(set(self.pending_keys) | set(later))
        notes = []
        if later:
            notes.append(f"{', '.join(later)} apply after {self.job.step_id}")
        if restart:
            notes.append("the browser backend applies when the worker starts again")
        self.log(f"Setup saved {', '.join(sorted(values))} to {self.config_path}" + (f" ({'; '.join(notes)})" if notes else ""), "info")

    def apply_settings(self, new: Dict[str, Any], keys: List[str]) -> None:
        """Copies Setup keys from freshly loaded settings into the running
        worker; its parts share the settings' sections, and the few that
        keep a copy are told."""
        for key in keys:
            parts = key.split(".")
            node = self.cfg
            for part in parts[:-1]:
                node = node[part]
            node[parts[-1]] = cfgmod.setting(new, key)
        if "handle" in keys or "fork" in keys:
            self.cfg["handle"], self.cfg["fork"] = new["handle"], new["fork"]
            self.desk.handle = new["handle"]
            self.publisher.handle = new["handle"]
            self.publisher.fork = new["fork"]
            self.publisher.fork_url = f"https://github.com/{new['fork']}.git" if new["fork"] else ""
        if "repo" in keys:
            self.cfg["repo"] = new["repo"]
            self.tools = lean.LeanTools(Path(new["repo"]), runner=self.tools.runner, lake=self.tools.lake)
            self.tools.stop = self.should_stop
            self.runner.tools = self.tools
            self.publisher.repo = Path(new["repo"])
        if "ollama.base_url" in keys:
            self.registry.ollama_url = new["ollama"]["base_url"].rstrip("/")
            self.avail_due = True

    def setup_project(self, cmd: str) -> None:
        """Clones the project, then fetches its Mathlib cache (setup_clone),
        or fetches the cache alone (setup_cache). Not while a step is held:
        the step's checks use the clone."""
        if self.job is not None and self.job.state == "working" and cmd == "setup_clone":
            raise ValueError("a step is held: the clone is in use")
        repo = Path(self.cfg["repo"])
        try:
            if cmd == "setup_clone":
                self.setup_task = {"text": f"cloning {self.cfg['upstream']} into {repo}", "state": "running", "time": now_iso()}
                self.publish()
                self.log(f"Setup: {setupmod.clone_project(self.cfg['upstream'], repo, self.setup_runner)}", "good")
                self.apply_settings(self.cfg, ["repo"])  # the Lean tools see the new clone
            self.setup_task = {"text": f"fetching the Mathlib cache in {repo / 'lean'} (several minutes, a few GB)",
                               "state": "running", "time": now_iso()}
            self.publish()
            ok, detail = self.tools.cache_get()
            if not ok:
                raise ValueError(f"lake exe cache get failed: {detail[-300:]}")
            self.log("Setup: the Mathlib cache is in place", "good")
        finally:
            self.setup_task = {}
            self.setup_report = setupmod.run_checks(self.cfg, self.tools, self.registry, self.sandbox, self.browser, self.setup_runner)

    def setup_snapshot(self) -> Dict[str, Any]:
        fields = []
        raw = cfgmod.read_settings(self.config_path) if self.config_path else {}
        for f in cfgmod.SETUP_FIELDS:
            value = cfgmod.setting(self.cfg, f["key"])
            entry = dict(f, value=value)
            if f["key"] == "fork" and not raw.get("fork"):
                entry["value"] = ""
                entry["shown"] = self.cfg["fork"]  # derived from the handle
            fields.append(entry)
        return {"fields": fields, "config_path": self.config_path or "", "checks": self.setup_report.get("checks", []),
                "ready": bool(self.setup_report.get("ready", False)) and bool(self.cfg.get("handle")),
                "checked": bool(self.setup_report), "time": self.setup_report.get("time", ""), "task": self.setup_task,
                "pending": list(self.pending_keys)}

    def check_pull(self, command: Dict[str, Any]) -> Dict[str, Any]:
        """Validates a pull before it starts (so a refusal is immediate)."""
        raw = str(command.get("name", "")).strip()
        if re.match(r"^(?:https?://)?(?:www\.)?huggingface\.co/", raw) or re.match(r"^https?://hf\.co/", raw):
            repo, quant = hub.parse_repo(raw)  # a pasted repository URL
            raw = hub.ollama_name(repo, quant)
        name = hub.check_name(raw)
        model_id = str(command.get("id", "") or "") or hub.derive_id(name)
        if self.registry.get(model_id) is not None:
            raise ValueError(f"a model with the id {model_id} exists: give another id, or remove that one first")
        roles = command.get("roles", ["executor"])
        if isinstance(roles, str):
            roles = [r for r in roles.replace(",", " ").split() if r]
        if not isinstance(roles, list) or not roles or any(r not in cfgmod.ROLES for r in roles):
            raise ValueError(f"roles must be some of {', '.join(cfgmod.ROLES)}")
        ctx = command.get("num_ctx", 0)
        try:
            ctx = int(ctx or 0)
        except (TypeError, ValueError):
            raise ValueError("num_ctx must be a number of tokens") from None
        if ctx and not 2048 <= ctx <= 262144:
            raise ValueError("num_ctx must be between 2048 and 262144 tokens")
        entry: Dict[str, Any] = {"id": model_id, "provider": "ollama", "model": name, "base_url": self.cfg["ollama"]["base_url"],
                                 "roles": roles, "enabled": True, "note": f"pulled {now_iso()[:10]}"}
        if ctx:
            entry["options"] = {"num_ctx": ctx}
        cfgmod.check_model(dict(entry))
        return entry

    def ollama_pull(self, command: Dict[str, Any]) -> None:
        """Pulls a model into Ollama (a helper thread), then registers it.
        A model Ollama already has is only registered."""
        entry = self.check_pull(command)
        name = entry["model"]
        job = hub.Pull(name)
        self.pulls[name] = job
        for old in [k for k, v in self.pulls.items() if v.done or v.error or v.cancelled][:-4]:
            self.pulls.pop(old, None)
        self.log(f"pulling {name} into Ollama (it shows in the agents' Local models tab)", "info")

        def progress(_: hub.Pull) -> None:
            self.publish()

        try:
            hub.pull(self.cfg["ollama"]["base_url"], name, self.registry._stream_http,
                     lambda: job.cancelled or self.quit, progress, job)
        except AgentError as exc:
            if job.cancelled:
                job.status = "cancelled"
                raise ValueError("the pull was cancelled") from None
            job.error = job.error or str(exc)[:400]
            raise ValueError(f"the pull of {name} failed: {job.error}") from None
        except hub.HubError as exc:
            job.error = job.error or str(exc)[:400]
            raise ValueError(f"the pull of {name} failed: {job.error}") from None
        model = self.registry.add(entry)
        self.avail_due = True
        self.log(f"{name} is in Ollama and registered as {model['id']} ({', '.join(model['roles'])}"
                 + (f", context {entry['options']['num_ctx']}" if entry.get("options") else "") + ")", "good")
        self.warn_roles()

    def ack(self, command: Dict[str, Any], state: str, text: str = "") -> None:
        """Records what became of a command; the canvas shows it."""
        cid = command.get("cid")
        if not isinstance(cid, str) or not cid:
            return
        self.acks.append({"cid": cid[:40], "cmd": str(command.get("cmd", ""))[:32], "state": state, "text": text[:300], "time": now_iso()})

    def handle_commands(self, in_round: bool = False) -> None:
        self.pump_commands()

    def pump_commands(self) -> None:
        if not self.cmd_lock.acquire(blocking=False):
            return  # the other reader is at it
        try:
            commands = self.commands.drain()
            while self.commands.bad:
                self.log(f"a command file was not readable and was deleted: {self.commands.bad.pop(0)}", "bad")
            for command in commands:
                cmd = command.get("cmd")
                try:
                    if cmd in self.WORKER_COMMANDS:
                        self.check_worker_command(command)
                        self.worker_tasks.append(command)
                        busy = self.mode in ("working", "checking", "verifying", "waiting")
                        self.ack(command, "queued", "runs when the current action ends" if busy else "runs in a moment")
                    elif cmd in self.HELPER_COMMANDS:
                        self.start_helper(command)
                    else:
                        self.handle_command(command, False)
                        self.ack(command, "done")
                except Exception as exc:
                    self.ack(command, "error", f"{exc}")
                    self.log(f"command {cmd} refused: {exc}", "bad")
                if cmd in self.CONTROL_COMMANDS or cmd in self.WORKER_COMMANDS:
                    self.control_gen += 1
                    self.wake.set()
                self.publish()
        finally:
            self.cmd_lock.release()

    def check_worker_command(self, command: Dict[str, Any]) -> None:
        """Refuses a queued command at once when it cannot run."""
        job = self.job
        cmd = command.get("cmd")
        if cmd == "push" and (job is None or job.state not in ("checked", "pushed")):
            raise ValueError("push needs a checked candidate")
        if cmd == "mark_submitted" and (job is None or job.state not in ("checked", "pushed")):
            raise ValueError("mark submitted needs a checked (and pushed) candidate")
        if cmd == "zip" and job is None:
            raise ValueError("no step is held")

    def run_worker_tasks(self) -> None:
        """The queued commands, on the worker thread, between actions."""
        while self.worker_tasks:
            command = self.worker_tasks.popleft()
            try:
                self.handle_command(command, False)
                self.ack(command, "done")
            except Exception as exc:
                self.ack(command, "error", f"{exc}")
                self.log(f"command {command.get('cmd')} failed: {type(exc).__name__}: {exc}", "bad")
            self.publish()

    def start_helper(self, command: Dict[str, Any]) -> None:
        """A long command (a probe, a discovery) on its own thread."""
        cmd = str(command.get("cmd"))
        running = self.helpers.get(cmd)
        if running is not None and running.is_alive():
            if cmd == "ollama_pull":
                busy = [n for n, j in self.pulls.items() if not (j.done or j.error or j.cancelled)]
                raise ValueError(f"a pull is running ({', '.join(busy) or 'one'}): wait for it or cancel it")
            raise ValueError(f"{cmd.replace('_', ' ')} is already running")
        if cmd == "ollama_pull":
            self.check_pull(command)

        def body() -> None:
            try:
                self.handle_command(command, False)
                self.ack(command, "done")
            except Exception as exc:
                self.ack(command, "error", f"{exc}")
                self.log(f"command {cmd} failed: {type(exc).__name__}: {exc}", "bad")
            self.publish()

        thread = threading.Thread(target=body, name=f"dragonslayer-{cmd}", daemon=True)
        self.helpers[cmd] = thread
        # before the thread runs: a quick helper's "done" must come after it,
        # since the canvas goes by the latest answer for a command
        self.ack(command, "started")
        thread.start()

    def handle_command(self, command: Dict[str, Any], in_round: bool) -> None:
        cmd = command.get("cmd")
        job = self.job
        if cmd == "run":
            self.running = True
            self.stop_flag = False
            self.error = ""
            if job is None and self.want_step is None:
                self.want_step = {"hard": bool(command.get("hard", self.cfg["lease"]["hard"]))}
            self.log("run: the worker takes rounds (and a step when it holds none)", "info")
        elif cmd == "pause":
            self.running = False
            self.log("pause: the worker stops after the running action (Stop ends it now)", "info")
        elif cmd == "stop":
            self.running = False
            self.stop_flag = True
            self.log("stop: the running model call, check or command is ended now and the round is abandoned", "warn")
        elif cmd == "take_step":
            self.want_step = {"hard": bool(command.get("hard", False)), "another": bool(command.get("another", False))}
            self.running = True
            self.stop_flag = False
            self.log(f"take step requested ({'hard' if self.want_step['hard'] else 'ordinary'})", "info")
        elif cmd == "release":
            reason = str(command.get("reason", "other"))
            if reason not in REASONS:
                raise ValueError(f"reason must be one of {REASONS}")
            if job is None:
                raise ValueError("no step is held")
            self.pending_release = reason
            self.stop_flag = True
            self.running = False
            self.log(f"release requested: {reason}", "warn", step=job.step_id)
        elif cmd == "push":
            if job is None or job.state not in ("checked", "pushed"):
                raise ValueError("push needs a checked candidate")
            self.push()
        elif cmd == "mark_submitted":
            if job is None or job.state not in ("checked", "pushed"):
                raise ValueError("mark_submitted needs a checked (and pushed) candidate")
            self.mark_submitted()
        elif cmd == "zip":
            if job is None:
                raise ValueError("no step is held")
            path = job.write_zip(self.archive_dir)
            self.log(f"wrote {path}", "good", step=job.step_id)
        elif cmd == "select_round":
            self.selected_round = int(command.get("number", 0))
        elif cmd == "ack_alert":
            wanted = int(command.get("id", 0))
            for item in self.alerts:
                if item["id"] == wanted or wanted == 0:
                    item["acknowledged"] = True
        elif cmd == "note":
            text = str(command.get("text", ""))[:2000]
            self.cfg["operator_note"] = text
            self.worker_tasks.append({"cmd": "note_store", "text": text})
            self.log("operator note updated (goes into the next plans)", "info")
        elif cmd == "note_store":
            if job is not None:
                job.meta["operator_note"] = str(command.get("text", ""))
                job.save()
        elif cmd == "model_add":
            entry = {k: v for k, v in command.items() if k not in ("cmd", "cid")}
            model = self.registry.add(entry)
            self.avail_due = True
            self.log(f"model added: {model['id']} ({model['provider']} {model['model']})", "good")
        elif cmd == "model_remove":
            if self.registry.remove(str(command.get("id", ""))):
                self.log(f"model removed: {command.get('id')}", "info")
        elif cmd == "model_set":
            fields = {k: v for k, v in command.items() if k not in ("cmd", "id", "cid", "role", "on")}
            mid = str(command.get("id", ""))
            if "role" in command:
                model = self.registry.toggle_role(mid, str(command["role"]), bool(command.get("on", True)))
            if fields or "role" not in command:
                model = self.registry.update(mid, fields)
            self.avail_due = True
            if "roles" in fields or "enabled" in fields or "role" in command:
                self.warn_roles()
            self.log(f"model {model['id']}: {'enabled' if model['enabled'] else 'disabled'}, roles {','.join(model['roles'])}", "info")
        elif cmd == "browser_models":
            site = str(command.get("site", ""))
            self.log(f"reading the model list of the {site} web chat", "info")
            report = self.browser.list_models(site)
            self.log(f"{site} offers {len(report['models'])} chat models: {', '.join(report['models'][:12])}"
                     + (f" (now {report['current']})" if report.get("current") else ""), "good")
        elif cmd == "config_set":
            self.config_set(command.get("values") or {})
            if self.setup_on_start:  # the checks follow what was saved (the handle, the clone...)
                try:
                    self.start_helper({"cmd": "setup_check"})
                except ValueError:
                    pass  # a check is running already
        elif cmd == "setup_check":
            self.setup_report = setupmod.run_checks(self.cfg, self.tools, self.registry, self.sandbox, self.browser, self.setup_runner)
            bad = [c["label"] for c in self.setup_report["checks"] if c["state"] == "bad"]
            if bad:
                self.log(f"Setup: still to do: {', '.join(bad)}", "warn")
        elif cmd == "setup_identity":
            login, email = setupmod.github_identity(self.setup_runner)
            self.config_set({"handle": login, "publish.commit_email": email})
            self.log(f"Setup: handle {login}, commit email {email} (from gh)", "good")
            self.setup_report = setupmod.run_checks(self.cfg, self.tools, self.registry, self.sandbox, self.browser, self.setup_runner)
        elif cmd == "setup_fork":
            self.setup_task = {"text": f"forking {self.cfg['upstream']} on GitHub", "state": "running", "time": now_iso()}
            self.publish()
            try:
                text = setupmod.create_fork(self.cfg["upstream"], self.setup_runner)
            finally:
                self.setup_task = {}
            self.log(f"Setup: {text}", "good")
            self.setup_report = setupmod.run_checks(self.cfg, self.tools, self.registry, self.sandbox, self.browser, self.setup_runner)
        elif cmd in ("setup_clone", "setup_cache"):
            self.setup_project(cmd)
        elif cmd == "browser_new_chat":
            agent = str(command.get("id", ""))
            closed = self.browser.end_sessions(agent=agent)
            self.log(f"{agent or 'every web chat agent'}: the next prompt starts a new chat"
                     + (f" ({closed} conversation{'s' if closed != 1 else ''} closed)" if closed else ""), "info")
        elif cmd == "log_search":
            levels = command.get("levels") or []
            if isinstance(levels, str):
                levels = [x for x in levels.replace(",", " ").split() if x]
            try:
                self.log_found = self.events.search(str(command.get("query", "")), bool(command.get("case", False)),
                                                    str(command.get("mode", "plain")), [str(x) for x in levels])
            except ValueError as exc:
                self.log_found = {"query": str(command.get("query", ""))[:300], "error": str(exc), "matches": [], "time": now_iso()}
                raise
        elif cmd == "log_search_clear":
            self.log_found = {}
        elif cmd == "hf_files":
            gpu_mb = float((self.gpu or {}).get("mem_total_mb") or 0.0)
            try:
                repo, _ = hub.parse_repo(str(command.get("repo", "")))
                self.hub_list = hub.list_files(repo, vram_mb=gpu_mb)
            except hub.HubError as exc:
                self.hub_list = {"repo": str(command.get("repo", ""))[:120], "files": [], "error": str(exc), "time": now_iso()}
                raise
            self.log(f"{repo} has {len(self.hub_list['files'])} GGUF quantizations", "info")
        elif cmd == "ollama_pull":
            self.ollama_pull(command)
        elif cmd == "repo_sync":
            # with a step held, a Mathlib or toolchain change waits for the next step
            held = self.job is not None and self.job.state == "working"
            result = self.sync_repo(self.job.step_id if self.job else "", allow_toolchain_change=not held)
            if result.get("toolchain_changed") and self.cfg["publish"]["cache_get"]:
                ok, detail = self.tools.cache_get()
                self.log("Mathlib cache fetched for the updated clone" if ok else f"lake exe cache get failed: {detail[-400:]}", "info" if ok else "bad")
        elif cmd == "ollama_pull_cancel":
            job = self.pulls.get(str(command.get("name", "")))
            if job is None or job.done:
                raise ValueError("no such pull is running")
            job.cancelled = True
            self.log(f"cancelling the pull of {job.name}; Ollama keeps what it has and resumes it next time", "warn")
        elif cmd == "discover_ollama":
            found = self.registry.discover_ollama()
            self.log(f"ollama lists {len(found)} models", "info")
        elif cmd == "discover_endpoints":
            found = self.registry.discover_endpoints()
            self.log(f"the OpenAI-compatible endpoints list {len(found)} models", "info")
        elif cmd == "browser_probe":
            site = str(command.get("site", "claude"))
            label = str(command.get("chat_model", "") or "")
            if not label:
                for m in self.registry.models:
                    if m["provider"] == "browser" and m.get("site") == site and m["enabled"] and m.get("chat_model"):
                        label = m["chat_model"]
                        break
            # on a helper thread: the activity line stays the worker's
            self.log(f"probing the {site} web chat in the browser", "info")
            report = self.browser.probe(site, label)
            if report.get("ok"):
                model = report.get("model") or {}
                self.log(f"browser probe {site}: signed in, composer {report.get('composer', {}).get('selector')}, send {report.get('send')}"
                         + (f", model {model.get('label')}: {model.get('state')}" if model else ""), "good")
            else:
                model = report.get("model") or {}
                why = report.get("error") or ("not signed in" if not report.get("logged_in") else
                                              ("no composer found" if not report.get("composer") else f"model {model.get('label')}: {model.get('error') or model.get('state')}"))
                self.log(f"browser probe {site}: {why}", "warn")
        elif cmd == "browser_open":
            try:
                self.browser.ensure_backend()
                self.log("browser: running; sign in to the web chats in its window", "good")
            except BrowserError as exc:
                self.log(f"browser: {exc}", "bad")
        elif cmd == "relay_answer":
            if self.relay.answer(str(command.get("id", "")), str(command.get("text", ""))):
                self.log(f"relay answer received for {command.get('id')}", "good")
            else:
                self.log(f"relay answer for {command.get('id')} matches no pending request", "warn")
        elif cmd == "relay_cancel":
            self.relay.cancel(str(command.get("id", "")))
        elif cmd == "quit":
            self.quit = True
            self.stop_flag = True
        else:
            raise ValueError(f"unknown command {cmd}")

    # ------------------------------------------------------------ the loop

    def run(self) -> int:
        self.start()
        try:
            while not self.quit:
                try:
                    self.tick()
                except (KeyboardInterrupt, SystemExit):
                    raise
                except Exception as exc:
                    # one bad step (a desk answer of an odd shape, a full disk,
                    # a stopped check outside a round) must not end the worker
                    self.error = f"{type(exc).__name__}: {exc}"
                    self.log(f"the worker loop caught {self.error}\n{traceback.format_exc()[-800:]}", "bad")
                    self.mode = "error"
                    self.set_activity("")
                    self.idle(10.0)
        except KeyboardInterrupt:
            self.log("interrupted; the job directory keeps the drafts", "warn")
        finally:
            self.mode = "stopped"
            self.status = "stopped"
            self.quit = True
            self.publish_now()
            self.save_stats()
            self.browser.close()
            self.arbiter.close()
        return 0

    def tick(self) -> None:
        """One iteration; the tests drive it directly."""
        self.pump_commands()
        self.run_worker_tasks()
        job = self.job
        if self.pending_release and job is not None:
            self.release(self.pending_release)
            self.pending_release = None
            return
        if job is None:
            if self.running and self.want_step is not None:
                self.take_step()
            else:
                self.mode = "idle" if not self.running else "waiting"
                self.status = "no step held; run or take a step" if not self.running else "waiting for a step"
                self.publish()
                self.idle(0.5 if not self.running else 1.0)
            return
        if self.lease_lost:
            self.lose_job()
            return
        if job.state == "working":
            if time.time() - float(job.meta.get("lease_started", time.time())) > float(self.cfg["lease"]["max_hours"]) * 3600:
                self.log(f"{job.step_id}: the six hour ceiling is near; releasing out_of_time", "warn", step=job.step_id)
                self.release("out_of_time")
                return
            if not self.running:
                self.mode = "paused"
                self.status = f"holding {job.step_id}, paused"
                self.publish()
                self.idle(0.5)
                return
            self.work_round()
            return
        if job.state == "checked":
            self.mode = "checked"
            self.status = f"{job.step_id}: PROOF CHECKED LOCALLY; push to the fork, open the pull request, then mark submitted"
            if self.cfg["publish"]["auto_push"] and not job.meta.get("commit"):
                self.push()
            self.publish()
            self.idle(0.5)
            return
        if job.state == "pushed":
            self.mode = "pushed"
            self.status = f"{job.step_id} is on the fork as branch {job.meta.get('branch')}; open the pull request, then mark submitted"
            self.publish()
            self.idle(0.5)
            return
        self.finish_job()

    # ------------------------------------------------------------ steps

    def take_step(self) -> None:
        if not self.cfg.get("handle"):
            self.running = False
            self.want_step = None
            self.alert("Setup: set your GitHub handle (Setup plate) before the worker can take a step", "bad")
            self.log("no GitHub handle: the worker paused; set it in Setup", "warn")
            return
        self._take_step()

    def _take_step(self) -> None:
        want = self.want_step or {}
        self.mode = "waiting"
        self.status = "asking the desk for a step"
        self.publish()
        try:
            answer = self.desk.next(hard=bool(want.get("hard")), another=bool(want.get("another")))
        except DeskError as exc:
            self.error = str(exc)
            self.log(f"desk: {exc}", "bad")
            self.mode = "error"
            self.idle(min(60.0, float(self.cfg["lease"]["poll_interval_s"])))
            return
        if answer.get("gap") is None:
            self.status = f"desk: {answer.get('say', 'no step right now')}; asking again in {int(self.cfg['lease']['poll_interval_s'])} s"
            self.log(self.status, "info")
            self.publish()
            self.idle(float(self.cfg["lease"]["poll_interval_s"]))
            return
        self.want_step = None
        gap = answer["gap"]
        self.lease_lost = False
        self.stop_flag = False
        # the step is upstream's, so the clone should be too: its modules,
        # its reference files and the base of the eventual commit
        sync = self.sync_repo(gap["id"])
        job = Job.create(self.jobs_dir, answer, Path(self.cfg["repo"]), bool(want.get("hard")))
        job.meta["lease_expires"] = answer["lease"].get("expires_at", "")
        job.save()
        with self.lock:
            self.job = job
            self.registry.session_tag = job.step_id
            self.round_cache = job.round_records()
            self.selected_round = 0
        self.last_beat = time.time()
        self.stats["steps_taken"] += 1
        self.save_stats()
        self.log(f"step {gap['id']}: {gap.get('title', '')}".strip(), "good", step=gap["id"])
        self.log(f"your agent page at the desk: https://pequalnp.com/a/{self.cfg['handle']}", "info")
        self.mode = "working"
        self.status = f"holding {gap['id']}"
        self.publish()
        if sync.get("toolchain_changed") and self.cfg["publish"]["cache_get"]:
            # after Job.create, so the lease is renewed while it downloads
            self.set_activity("fetching the Mathlib cache for the updated project clone (lake exe cache get)")
            try:
                ok, detail = self.tools.cache_get()
            except lean.Stopped:
                ok, detail = False, "stopped"
            self.log("Mathlib cache fetched for the updated clone" if ok else f"lake exe cache get failed: {detail[-400:]}",
                     "info" if ok else "bad", step=gap["id"])
        self.set_activity("building the step's project modules")
        try:
            ok, detail = self.tools.build_modules(list(gap.get("imports", [])))
        except lean.Stopped:
            self.set_activity("")
            self.log(f"{gap['id']}: the module build was stopped; the step is held, and Lean builds what it needs at the first check",
                     "warn", step=gap["id"])
            return
        if not ok:
            missing = self.tools.missing_modules(list(gap.get("imports", [])))
            missing += [m for m in self.tools.missing_in_output(detail) if m not in missing]
            errors = lean.error_lines(detail)
            if missing:
                why = (f"the project clone has no {', '.join(missing)}: it is older than the step"
                       + ("" if sync.get("changed") else f" ({sync.get('text') or 'repo_sync is off'})"))
            elif "timed out" in detail or not errors:
                why = f"lake build ended without a Lean error: {detail[-300:].strip()}"
            else:
                why = "; ".join(errors[:3])[:500]
            self.log(f"lake build of the step's modules failed: {why}", "bad", step=gap["id"])
            self.alert(f"{gap['id']}: the project modules do not build: {why[:220]}", "bad", step=gap["id"])
        self.set_activity("")

    def work_round(self) -> None:
        job = self.job
        assert job is not None
        if self.recheck_candidate:
            self.recheck_candidate = False
            self.log(f"{job.step_id}: checking the candidate whose check was stopped", "info", step=job.step_id)
            self.gate_candidate()
            if self.job is None or self.job.state != "working" or not self.running:
                return
        self.mode = "working"
        self.status = f"holding {job.step_id}: round {int(job.meta.get('rounds', 0)) + 1}"
        self.publish()
        started = time.time()
        try:
            record = self.runner.run(job)
        except (RoundStopped, lean.Stopped):
            self.set_activity("")
            self.log(f"round stopped for {job.step_id}; it resumes at Run", "warn", step=job.step_id)
            return
        except (OSError, SandboxError, AgentError) as exc:
            self.error = f"{type(exc).__name__}: {exc}"
            self.log(f"round failed: {self.error}", "bad", step=job.step_id)
            self.mode = "error"
            self.set_activity("")
            self.idle(10.0)
            return
        except Exception as exc:
            self.error = f"{type(exc).__name__}: {exc}"
            self.log(f"round crashed: {self.error}\n{traceback.format_exc()[-800:]}", "bad", step=job.step_id)
            self.mode = "error"
            self.set_activity("")
            self.idle(10.0)
            return
        self.round_times.append(time.time() - started)
        self.session_rounds += 1
        self.stats["rounds_total"] += 1
        self.round_cache.append(record)
        self.save_stats()
        self.set_activity("")
        if record.get("status") == "missing artifact":
            self.empty_rounds += 1
        else:
            self.empty_rounds = 0
        limit = int(self.cfg["round"]["pause_after_empty_rounds"])
        if limit > 0 and self.empty_rounds >= limit:
            self.running = False
            self.alert(f"{job.step_id}: {self.empty_rounds} rounds in a row left no artifact, so the worker paused (the step and its lease "
                       f"are kept). The executor ({record.get('executor')}) is not producing files; check its role and the log, then Run.",
                       "bad", step=job.step_id)
            self.empty_rounds = 0
            return
        if record.get("mode") == "candidate" and record.get("status") == "draft changed":
            self.gate_candidate()
        elif record.get("status") not in STATUS_PASS:
            self.idle(float(self.cfg["round"]["sleep_after_failed_check_s"]))
        self.beat_if_due()

    # ------------------------------------------------------------ the candidate gates

    def gate_candidate(self) -> None:
        job = self.job
        assert job is not None
        source = job.candidate()
        self.mode = "checking"
        self.status = f"{job.step_id}: checking the candidate"
        self.publish()
        try:
            result = self.runner.check_candidate(job, source)
        except lean.Stopped:
            self.recheck_candidate = True
            self.mode = "working"
            self.set_activity("")
            self.log(f"{job.step_id}: the candidate check was stopped; it runs again at Run", "warn", step=job.step_id)
            return
        message = f"{result['status']}: {result['evidence']}"
        if result.get("notes"):
            message += "\nnotes: " + "; ".join(result["notes"])
        job.set_feedback(message[-3500:])
        if result.get("elapsed_s") is not None:
            self.log(f"{job.step_id} candidate: {result['status']} in {result['elapsed_s']} s", "good" if result["passed"] else "warn",
                     step=job.step_id)
        else:
            self.log(f"{job.step_id} candidate: {result['status']}; {result['evidence'][:200]}", "warn", step=job.step_id)
        self.set_activity("")
        if not result["passed"]:
            self.mode = "working"
            return
        self.verify_candidate(source, result)

    def verify_candidate(self, source: str, local: Dict[str, Any]) -> None:
        job = self.job
        assert job is not None
        self.mode = "verifying"
        self.status = f"{job.step_id}: local check passed; running the independent checks"
        self.publish()
        verification: Dict[str, Any] = {"time": now_iso(), "local": {k: local.get(k) for k in ("status", "evidence", "notes", "elapsed_s")},
                                        "upstream": None, "verdicts": [], "accepted": False, "sha256": sha256_text(source)}
        # 1. the project's own checker in the publication clone
        if self.cfg["verify"]["run_upstream_checker"]:
            try:
                clone = self.publisher.prepare(job, source)
                self.set_activity(f"{job.step_id}: running the project's checker (tools/check-lean.mjs)")
                try:
                    verification["upstream"] = self.tools.upstream_checker(clone, job.gap["file"], job.gap["statement"], self.cfg["verify"]["node"])
                except lean.Stopped:
                    self.recheck_candidate = True
                    self.mode = "working"
                    self.set_activity("")
                    self.log(f"{job.step_id}: the project's checker was stopped; the candidate is checked again at Run", "warn", step=job.step_id)
                    return
                up = verification["upstream"]
                if up.get("ran"):
                    self.log(f"{job.step_id}: the project's checker says {'ACCEPTED' if up['passed'] else 'REJECTED or FAULT'}",
                             "good" if up["passed"] else "bad", step=job.step_id)
                else:
                    self.log(f"{job.step_id}: {up.get('output', '')}", "warn", step=job.step_id)
            except PublishError as exc:
                verification["upstream"] = {"ran": False, "passed": None, "output": f"publication clone failed: {exc}"}
                self.log(f"{job.step_id}: could not prepare the publication clone: {exc}", "warn", step=job.step_id)
        # 2. the verifier models (remote, relay or local)
        try:
            verdicts = self.runner.verify(job, source, local.get("evidence", ""))
        except RoundStopped:
            verdicts = []
        if self.stop_flag or self.quit or self.lease_lost:
            self.recheck_candidate = True
            self.mode = "working"
            self.set_activity("")
            self.log(f"{job.step_id}: the verification was stopped; the candidate is checked again at Run", "warn", step=job.step_id)
            return
        verification["verdicts"] = verdicts
        for v in verdicts:
            self.log(f"{job.step_id}: verifier {v['model']}: {v['verdict']}; {v.get('notes', '')[:200]}",
                     "good" if v["verdict"] == "pass" else "warn", step=job.step_id)
        adopted = source
        for v in verdicts:
            if v.get("file") and v["verdict"] == "concern":
                try:
                    check = self.runner.check_candidate(job, v["file"])
                except lean.Stopped:
                    self.recheck_candidate = True
                    self.mode = "working"
                    self.set_activity("")
                    self.log(f"{job.step_id}: the check of a verifier's corrected file was stopped; the candidate is checked again at Run",
                             "warn", step=job.step_id)
                    return
                if check["passed"]:
                    adopted = v["file"]
                    verification["adopted_from"] = v["model"]
                    verification["local_adopted"] = {k: check.get(k) for k in ("status", "evidence", "elapsed_s")}
                    self.log(f"{job.step_id}: adopted the corrected file from {v['model']} (it passed the local gate)", "good", step=job.step_id)
                    break
        passes = len([v for v in verdicts if v["verdict"] == "pass"])
        required = int(self.cfg["verify"]["required"])
        verifiers_enabled = bool(self.registry.for_role("verifier"))
        upstream = verification["upstream"] or {}
        upstream_ok = not upstream.get("ran") or bool(upstream.get("passed"))
        enough = passes >= required or (not verifiers_enabled) or adopted != source
        verification["accepted"] = bool(upstream_ok and enough)
        job.meta.setdefault("verifications", []).append(verification)
        job.meta["verifications"] = job.meta["verifications"][-6:]
        job.meta["upstream_checker"] = upstream if upstream else None
        job.save()
        atomic_json(job.dir / "verification" / f"{now_iso().replace(':', '')}.json", verification)
        self.set_activity("")
        if not verification["accepted"]:
            why = "the project's checker refused it" if not upstream_ok else f"{passes} of {required} verifier passes"
            job.set_feedback(f"the local Lean check passed but the independent checks did not accept the file: {why}. " +
                             " ".join(f"{v['model']}: {v.get('notes', '')[:300]}" for v in verdicts if v["verdict"] != "pass"))
            self.alert(f"{job.step_id}: Lean accepted the candidate locally, but {why}; the worker keeps going", "warn", step=job.step_id)
            self.mode = "working"
            return
        if adopted != source:
            atomic_text(job.workspace / "Candidate.lean", adopted)  # replaces a symlink rather than writing through it
        (job.dir / "checked.lean").write_text(adopted, encoding="utf-8")
        job.meta["checked_at"] = now_iso()
        job.set_state("checked")
        self.mode = "checked"
        self.status = f"{job.step_id}: PROOF CHECKED LOCALLY; push to the fork, open the pull request, then mark submitted"
        self.stats["proofs_checked"] += 1
        self.save_stats()
        zipped = job.write_zip(self.archive_dir)
        self.alert(f"PROOF CHECKED: {job.step_id}. Push it to {self.cfg['fork']} from the Controls plate, open the pull request, "
                   f"then mark it submitted. Saved {zipped.name}.", "alert", step=job.step_id, kind="proof_checked")
        if not verifiers_enabled:
            self.log("no verifier model was enabled; the local Lean check and the project's checker were the only gates", "warn",
                     step=job.step_id)

    # ------------------------------------------------------------ publication

    def push(self) -> None:
        job = self.job
        assert job is not None
        source = read_artifact(job.dir / "checked.lean")
        if not source:
            raise PublishError("checked.lean is missing")
        self.set_activity(f"pushing {job.step_id} to {self.cfg['fork']}")
        try:
            sha, branch = self.publisher.push(job, source)
        except PublishError as exc:
            self.set_activity("")
            self.alert(f"{job.step_id}: push failed: {str(exc)[:300]}", "bad", step=job.step_id)
            return
        self.set_activity("")
        self.stats["proofs_pushed"] += 1
        self.save_stats()
        job.write_zip(self.archive_dir)
        self.alert(f"PUSHED {job.step_id} as {branch} ({sha[:12]}) to {self.cfg['fork']}. Open the pull request: "
                   f"{self.publisher.pr_hint(job)}", "alert", step=job.step_id, kind="pushed")

    def mark_submitted(self) -> None:
        job = self.job
        assert job is not None
        try:
            say = self.desk.release(job.lease_id, "submitted")
            self.log(f"desk: {say}", "good", step=job.step_id)
        except DeskError as exc:
            self.log(f"desk release failed: {exc} (the pull request still counts)", "warn", step=job.step_id)
        job.meta["submitted_at"] = now_iso()
        job.meta["release_reason"] = "submitted"
        job.set_state("submitted")
        self.stats["steps_released"] += 1
        self.save_stats()
        self.finish_job()

    def release(self, reason: str) -> None:
        job = self.job
        assert job is not None
        try:
            say = self.desk.release(job.lease_id, reason)
            self.log(f"released {job.step_id} ({reason}): {say}", "warn", step=job.step_id)
        except DeskError as exc:
            self.log(f"desk release failed: {exc}", "bad", step=job.step_id)
        job.meta["released_at"] = now_iso()
        job.meta["release_reason"] = reason
        job.set_state("released")
        self.stats["steps_released"] += 1
        self.save_stats()
        self.finish_job()

    def lose_job(self) -> None:
        job = self.job
        assert job is not None
        self.alert(f"{job.step_id}: the lease is gone ({self.lease_lost_reason[:160]}); the work is archived", "warn", step=job.step_id)
        job.meta["released_at"] = now_iso()
        job.meta["release_reason"] = "lease lost"
        job.set_state("lost")
        self.finish_job()

    def finish_job(self) -> None:
        job = self.job
        assert job is not None
        try:
            path = job.write_zip(self.archive_dir)
            self.log(f"archived {job.step_id} to {path}", "good", step=job.step_id)
        except OSError as exc:
            self.log(f"could not write the archive zip: {exc}", "bad", step=job.step_id)
        with self.lock:
            self.job = None
            self.registry.session_tag = ""
            self.round_cache = []
            self.selected_round = 0
        self.lease_lost = False
        self.lease_lost_reason = ""
        self.stop_flag = False
        self.recheck_candidate = False  # belonged to the step just finished
        if self.pending_settings is not None:
            self.apply_settings(self.pending_settings, self.pending_keys)
            self.pending_settings = None
            self.pending_keys = []
            self.log("Setup: the saved handle, fork and project clone are in use from the next step", "info")
        self.empty_rounds = 0
        self.mode = "idle"
        self.status = "no step held"
        if self.running:
            self.want_step = {"hard": bool(self.cfg["lease"]["hard"])}
        self.publish()

    def save_stats(self) -> None:
        try:
            atomic_json(self.state_dir / "stats.json", dict(self.stats))
        except OSError:
            pass

    # ------------------------------------------------------------ snapshot

    def publish(self) -> None:
        """Asks the snapshot thread to write soon (bursts coalesce)."""
        self.dirty.set()

    def publish_now(self) -> None:
        try:
            self.snapshot.publish(self.build_snapshot())
        except Exception as exc:
            self.events.log(f"snapshot failed: {type(exc).__name__}: {exc}", "bad")

    def cached(self, path: Path, reader: Callable[[], str]) -> str:
        """A file the snapshot shows, read again only when it changed."""
        try:
            st = path.stat()
            key = (st.st_mtime_ns, st.st_size)
        except OSError:
            return reader()
        hit = self.read_cache.get(str(path))
        if hit is not None and hit[0] == key:
            return hit[1]
        text = reader()
        if len(self.read_cache) > 64:
            self.read_cache.clear()
        self.read_cache[str(path)] = (key, text)
        return text

    def build_snapshot(self) -> Dict[str, Any]:
        with self.lock:
            job = self.job
            rounds = list(self.round_cache)
        step: Optional[Dict[str, Any]] = None
        pending = None
        publish_info: Dict[str, Any] = {}
        verification = None
        if job is not None:
            gap = job.gap
            expires = parse_expiry(job.meta.get("lease_expires", ""))
            started = float(job.meta.get("lease_started", time.time()))
            lease_left = (expires - time.time()) if expires else (self.last_beat + LEASE_ROLLING_S - time.time() if self.last_beat else 0.0)
            step = {
                "id": gap.get("id", ""), "title": gap.get("title", ""), "statement": gap.get("statement", ""),
                "module": gap.get("module", ""), "file": gap.get("file", ""), "imports": gap.get("imports", []),
                "context": _text(gap.get("context")), "sketch": _text(gap.get("sketch")), "refutation": _text(gap.get("refutation")),
                "unlocks": _text(gap.get("unlocks")), "dead": gap.get("dead", []), "hard": bool(job.meta.get("hard")),
                "state": job.state, "tag": job.meta.get("tag", ""), "created": job.meta.get("created", ""),
                "lease_seconds_left": int(max(0.0, lease_left)), "total_seconds_left": int(max(0.0, started + 6 * 3600 - time.time())),
                "lease_expires": job.meta.get("lease_expires", ""), "last_beat": job.meta.get("last_beat", ""),
                "rounds": int(job.meta.get("rounds", 0)), "candidate_checks": int(job.meta.get("candidate_checks", 0)),
                "feedback": self.cached(job.dir / "feedback", job.feedback)[-1500:], "checked_at": job.meta.get("checked_at", ""),
                "candidate": self.cached(job.workspace / "Candidate.lean", job.candidate)[:20000],
                "notes": self.cached(job.workspace / "notes.md", lambda: job.notes(2500)), "dir": str(job.dir),
                "shard": self_shard(job.assignment),
            }
            pending = job.meta.get("pending_round")
            if pending:
                pending = {k: pending.get(k) for k in ("number", "mode", "objective", "check", "artifact", "started")}
                pending["elapsed_s"] = int(time.time() - float(job.meta["pending_round"].get("started_s", time.time())))
            publish_info = {"branch": job.meta.get("branch", ""), "commit": job.meta.get("commit", ""), "pushed_at": job.meta.get("pushed_at", ""),
                            "submitted_at": job.meta.get("submitted_at", ""), "zip": job.meta.get("zip", ""),
                            "pr_hint": self.publisher.pr_hint(job), "fork": self.cfg["fork"], "upstream": self.cfg["upstream"]}
            if job.meta.get("verifications"):
                verification = job.meta["verifications"][-1]
        selected = None
        if job is not None and self.selected_round > 0:
            record = next((r for r in rounds if r.get("number") == self.selected_round), None)
            if record is not None:
                selected = dict(record)
                art = job.workspace / str(record.get("artifact", ""))
                selected["source"] = self.cached(art, lambda: read_artifact(art))[:48000]
        counts: Dict[str, int] = {}
        for r in rounds:
            counts[str(r.get("status", ""))] = counts.get(str(r.get("status", "")), 0) + 1
        uptime = time.time() - self.started_at
        checks = percentiles(self.tools.check_times)
        rtimes = percentiles(self.round_times)
        metrics = {
            "uptime_s": int(uptime), "session_rounds": self.session_rounds,
            "rounds_per_hour": round(self.session_rounds / (uptime / 3600.0), 2) if uptime > 60 else 0.0,
            "round_p50_s": round(rtimes["p50"], 1), "round_p95_s": round(rtimes["p95"], 1), "round_p99_s": round(rtimes["p99"], 1),
            "check_p50_s": round(checks["p50"], 1), "check_p95_s": round(checks["p95"], 1), "check_p99_s": round(checks["p99"], 1),
            "checks": checks["n"], "status_counts": counts, "gpu": self.gpu, "ollama_loaded": list(self.registry.ollama_loaded),
            "load": host.load_average(), "sched": self.arbiter.snapshot(), "totals": dict(self.stats),
        }
        compact = [{k: r.get(k) for k in ("number", "mode", "status", "objective", "artifact", "planner", "executor", "elapsed_round_s",
                                         "finished", "evidence")} for r in rounds[-ROUNDS_IN_SNAPSHOT:]]
        for r in compact:
            r["evidence"] = str(r.get("evidence", ""))[:240]
            r["objective"] = str(r.get("objective", ""))[:300]
        return {
            "mode": self.mode, "running": self.running, "status": self.status,
            "activity": self.activity + (f" ({self.progress_text})" if self.progress_text and self.activity else ""),
            "error": self.error, "acks": list(self.acks), "queued": [str(c.get("cmd")) for c in list(self.worker_tasks)],
            "handle": self.cfg["handle"], "fork": self.cfg["fork"], "upstream": self.cfg["upstream"], "desk": self.cfg["desk_url"],
            "repo": self.cfg["repo"], "state_dir": str(self.state_dir), "preflight": self.preflight,
            "step": step, "round": pending, "rounds": compact, "rounds_total": len(rounds), "selected": selected,
            "agents": self.registry.snapshot(), "discovered": list(self.registry.discovered), "ollama_tags": list(self.registry.ollama_tags),
            "metrics": metrics, "alerts": list(self.alerts), "relay": self.relay.snapshot(), "publish": publish_info,
            "verification": verification, "operator_note": self.cfg.get("operator_note", ""),
            "browser": self.browser.status(),
            "hub": self.hub_list, "pulls": [j.report() for j in list(self.pulls.values())], "log_search": self.log_found,
            "setup": self.setup_snapshot(),
            "events": list(self.events.tail), "want_step": self.want_step,
        }


def _text(value: Any) -> str:
    if value is None:
        return ""
    if isinstance(value, str):
        return value
    return json.dumps(value)


def self_shard(assignment: Dict[str, Any]) -> Optional[Dict[str, Any]]:
    if "shard" in assignment:
        return {"shard": assignment.get("shard"), "shards": assignment.get("shards")}
    return None
