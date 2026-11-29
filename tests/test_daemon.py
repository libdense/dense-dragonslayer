"""The daemon against a fake desk, fake models and a fake Lean, with a real
sandbox and real git. Live desk calls, model calls, Lean builds and pushes
to GitHub are outside this test.

    python3 -I tests/test_daemon.py
"""

from __future__ import annotations

import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from typing import Any, Dict, List
from urllib import error, parse

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "python"))

from dragonslayer import config as cfgmod, lean  # noqa: E402
from dragonslayer.agents import Registry, Relay, extract_json  # noqa: E402
from dragonslayer.daemon import Daemon, private_dir  # noqa: E402
from dragonslayer.desk import Desk, LeaseGone  # noqa: E402
from dragonslayer.publish import Publisher  # noqa: E402
from dragonslayer.sandbox import Sandbox  # noqa: E402
from dragonslayer.state import read_json  # noqa: E402

STATEMENT = "forall n : Nat, n + 0 = n"
GAP = {"id": "L-test-7", "title": "a test step", "statement": STATEMENT, "module": "PEqualNP.Outside.L_test_7",
       "file": "lean/PEqualNP/Outside/L_test_7.lean", "imports": ["PEqualNP.Defs"], "context": "known: nothing", "dead": ["tried x"]}

GOOD_CANDIDATE = f"""import Mathlib
import PEqualNP.Defs

namespace PEqualNP.Outside.L_test_7
lemma helper (n : Nat) : n + 0 = n := Nat.add_zero n
end PEqualNP.Outside.L_test_7

theorem PEqualNP.Outside.L_test_7 : {STATEMENT} := by
  intro n
  exact PEqualNP.Outside.L_test_7.helper n
"""

TRIAL = """import itertools
cases = 0
for n in range(50):
    assert n + 0 == n
    cases += 1
print("checked", cases, "cases")
"""


class FakeResponse(io.BytesIO):
    def __init__(self, data: bytes, status: int = 200) -> None:
        super().__init__(data)
        self.status = status

    def __enter__(self) -> "FakeResponse":
        return self

    def __exit__(self, *_: Any) -> None:
        self.close()


class FakeDesk:
    """An urlopen replacement for the desk: scripted lease behavior."""

    def __init__(self) -> None:
        self.gone = False
        self.calls: List[str] = []
        self.releases: List[str] = []
        self.no_step = False
        self.gap: Dict[str, Any] = dict(GAP)

    def __call__(self, req: Any, timeout: float = 0) -> FakeResponse:
        url = req.full_url
        action = url.split("/desk/")[1].split("?")[0]
        fields = dict(parse.parse_qsl(url.split("?", 1)[1])) if "?" in url else {}
        self.calls.append(action)
        if action == "next":
            if self.no_step:
                return FakeResponse(json.dumps({"gap": None, "note": "every step is taken"}).encode())
            return FakeResponse(json.dumps({"gap": dict(self.gap), "lease": {"id": "lease-abc", "expires_at": "2099-01-01T00:20:00Z"}}).encode())
        if action == "beat":
            if self.gone:
                raise error.HTTPError(url, 410, "Gone", {}, io.BytesIO(b'{"say": "settled by someone else"}'))
            return FakeResponse(json.dumps({"lease": {"expires_at": "2099-01-01T00:40:00Z"}}).encode())
        if action == "release":
            self.releases.append(fields.get("reason", ""))
            return FakeResponse(b'{"say": "released"}')
        if action == "step":
            return FakeResponse(b'{"state": "leased"}')
        raise error.HTTPError(url, 404, "no", {}, io.BytesIO(b"{}"))


class SlowStream:
    """An Ollama streaming body that writes one token every 0.2 s, for ever."""

    def __init__(self) -> None:
        self.lines = 0

    def readline(self) -> bytes:
        time.sleep(0.2)
        self.lines += 1
        return (json.dumps({"message": {"role": "assistant", "content": "x"}, "done": False}) + "\n").encode()

    def __enter__(self) -> "SlowStream":
        return self

    def __exit__(self, *_: Any) -> None:
        pass


class FakeModels:
    """An urlopen replacement for Ollama: scripted replies per role, read
    from the system prompt."""

    def __init__(self) -> None:
        self.plans: List[Dict[str, Any]] = []
        self.actions: List[Dict[str, Any]] = []
        self.verdicts: List[Dict[str, Any]] = []
        self.calls: List[str] = []
        self.slow = False

    def __call__(self, req: Any, timeout: float = 0) -> FakeResponse:
        url = req.full_url
        if url.endswith("/api/tags"):
            return FakeResponse(json.dumps({"models": [{"name": "fake-planner:latest", "size": 1}, {"name": "fake-coder:latest", "size": 2}]}).encode())
        if url.endswith("/api/ps"):
            return FakeResponse(json.dumps({"models": [{"name": "fake-coder:latest", "size_vram": 100, "size": 200}]}).encode())
        payload = json.loads(req.data.decode())
        system = payload["messages"][0]["content"]
        if self.slow:
            return SlowStream()
        if system.startswith("You direct"):
            self.calls.append("plan")
            answer = self.plans.pop(0) if self.plans else {"mode": "python", "objective": "default", "check": "default"}
        elif system.startswith("You are the executor"):
            self.calls.append("execute")
            answer = self.actions.pop(0) if self.actions else {"done": {"summary": "nothing left"}}
        elif system.startswith("You are an independent"):
            self.calls.append("verify")
            answer = self.verdicts.pop(0) if self.verdicts else {"verdict": "pass", "notes": "fine"}
        else:
            answer = {}
        return FakeResponse(json.dumps({"message": {"role": "assistant", "content": "```json\n" + json.dumps(answer) + "\n```"},
                                        "prompt_eval_count": 10, "eval_count": 5, "done": True}).encode())


LAKE_CALLS: List[str] = []


def fake_lean_runner(argv: List[str], **kwargs: Any) -> subprocess.CompletedProcess:
    """lake env lean FILE: success with an axiom line when the file holds no
    sorry; lake build: success. lake may come as a full path (find_lake on
    a host with elan installed gives ~/.elan/bin/lake)."""
    argv = [os.path.basename(argv[0])] + list(argv[1:]) if argv else argv
    if argv[:4] == ["lake", "exe", "cache", "get"]:
        LAKE_CALLS.append("cache get")
        return subprocess.CompletedProcess(argv, 0, stdout="Downloaded 7000 files\n", stderr="")
    if argv[:2] == ["lake", "build"]:
        return subprocess.CompletedProcess(argv, 0, stdout="Build completed successfully.\n", stderr="")
    if argv[:3] == ["lake", "env", "lean"]:
        text = Path(argv[3]).read_text()
        if "sorry" in text or "BROKEN" in text:
            return subprocess.CompletedProcess(argv, 1, stdout=f"{argv[3]}:9:2: error: unsolved goals\n", stderr="")
        name = "PEqualNP.Outside.L_test_7" if "PEqualNP.Outside.L_test_7" in text else "research_result"
        return subprocess.CompletedProcess(argv, 0, stdout=f"'{name}' depends on axioms: [propext]\n", stderr="")
    return subprocess.CompletedProcess(argv, 1, stdout="unexpected", stderr="")


def make_repo(root: Path) -> Path:
    repo = root / "fork"
    repo.mkdir()
    (repo / "lean" / "PEqualNP" / "Defs").mkdir(parents=True)
    (repo / "lean" / "PEqualNP" / "Outside").mkdir(parents=True)
    (repo / "lean" / "lean-toolchain").write_text("leanprover/lean4:v4.36.0\n")
    (repo / "lean" / "PEqualNP" / "Defs" / "Base.lean").write_text("def PEqualNP.base := 1\n")
    (repo / "CONTRIBUTING.md").write_text("# rules\n")
    env = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@users.noreply.github.com", "GIT_COMMITTER_NAME": "t",
           "GIT_COMMITTER_EMAIL": "t@users.noreply.github.com", "PATH": os.environ["PATH"], "HOME": str(root)}
    for argv in (["git", "init", "-q", "-b", "main"], ["git", "add", "."], ["git", "commit", "-q", "-m", "base"]):
        subprocess.run(argv, cwd=repo, check=True, env=env)
    subprocess.run(["git", "config", "user.email", "t@users.noreply.github.com"], cwd=repo, check=True)
    subprocess.run(["git", "config", "user.name", "t"], cwd=repo, check=True)
    bare = root / "remote.git"
    subprocess.run(["git", "init", "-q", "--bare", str(bare)], check=True, env=env)
    # upstream (open-goat/pequalnp-proofs in life): the clone starts at its main
    subprocess.run(["git", "clone", "-q", "--bare", str(repo), str(root / "upstream.git")], check=True, env=env)
    return repo


class DaemonTest(unittest.TestCase):
    def setUp(self) -> None:
        self.root = Path(tempfile.mkdtemp(prefix="dragonslayer-test-"))
        self.repo = make_repo(self.root)
        models_file = self.root / "models.json"
        models_file.write_text(json.dumps({"models": [
            {"id": "planner", "provider": "ollama", "model": "fake-planner", "base_url": "http://ollama.test", "roles": ["planner", "verifier"]},
            {"id": "coder", "provider": "ollama", "model": "fake-coder", "base_url": "http://ollama.test", "roles": ["executor"], "priority": 5},
        ]}))
        cfg = cfgmod.load(None)
        cfg["handle"] = "test-agent"
        cfg["fork"] = "test-agent/pequalnp-proofs"
        cfg["repo"] = str(self.repo)
        cfg["state_dir"] = str(self.root / "state")
        cfg["models_file"] = str(models_file)
        cfg["lease"]["poll_interval_s"] = 0.01
        cfg["lease"]["request_gap_s"] = 0
        cfg["round"]["sleep_after_failed_check_s"] = 0
        cfg["verify"]["run_upstream_checker"] = False
        cfg["alerts"]["notify_send"] = False
        cfg["sandbox"]["memory_mb"] = 2048
        self.cfg = cfg
        self.desk = FakeDesk()
        self.models = FakeModels()
        relay = Relay(Path(cfg["state_dir"]) / "relay")
        registry = Registry(cfgmod.load_models(cfg["models_file"]), cfg["models_file"], relay, "http://ollama.test", opener=self.models)
        tools = lean.LeanTools(self.repo, runner=fake_lean_runner)
        publisher = Publisher(cfg, self.repo)
        publisher.fork_url = str(self.root / "remote.git")
        publisher.upstream_url = str(self.root / "upstream.git")
        (self.root / "config").mkdir()
        self.config_file = self.root / "config" / "dragonslayer.json"
        self.config_file.write_text(json.dumps({"handle": "test-agent", "repo": str(self.repo), "state_dir": cfg["state_dir"]}))
        self.daemon = Daemon(cfg, desk=Desk(cfg["desk_url"], cfg["handle"], 0, opener=self.desk), registry=registry, tools=tools,
                             publisher=publisher, sandbox=Sandbox(cfg["sandbox"]), echo=None, config_path=str(self.config_file))
        self.daemon.relay = relay
        self.daemon.setup_on_start = False
        self.daemon.start()

    def tearDown(self) -> None:
        self.daemon.quit = True
        self.daemon.dirty.set()
        self.daemon.wake.set()
        for thread in list(self.daemon.helpers.values()) + list(self.daemon.threads):
            thread.join(5.0)
        shutil.rmtree(self.root, ignore_errors=True)

    def snapshot(self) -> Dict[str, Any]:
        self.daemon.publish_now()
        return read_json(Path(self.cfg["state_dir"]) / "snapshot.json")

    def cmd(self, **fields: Any) -> None:
        self.daemon.commands.write(fields)

    def test_full_cycle(self) -> None:
        d = self.daemon
        self.cmd(cmd="run")
        d.tick()  # takes the step
        self.assertIsNotNone(d.job)
        self.assertEqual(d.job.step_id, "L-test-7")
        self.assertTrue((d.job.workspace / "Candidate.lean").exists())
        self.assertIn("reference", os.listdir(d.job.workspace))
        # round 1: a python trial written through actions, rerun in the sandbox
        self.models.plans.append({"mode": "python", "objective": "check small cases", "check": "exit 0"})
        self.models.actions += [
            {"write": {"path": "Trial000001.py", "content": TRIAL}},
            {"shell": {"command": "python3 Trial000001.py"}},
            {"read": {"path": "reference/Defs/Base.lean"}},
            {"write": {"path": "../escape.py", "content": "x"}},
            {"done": {"summary": "trial runs"}},
        ]
        d.tick()
        rounds = d.job.round_records()
        self.assertEqual(len(rounds), 1)
        self.assertEqual(rounds[0]["status"], "test exited 0", rounds[0])
        self.assertIn("checked 50 cases", rounds[0]["evidence"])
        self.assertFalse((d.job.dir / "escape.py").exists())
        # round 2: a helper
        self.models.plans.append({"mode": "lean", "objective": "a helper", "check": "research_result checked"})
        helper = "import Mathlib\n\ntheorem research_result (n : Nat) : n + 0 = n := Nat.add_zero n\n"
        self.models.actions += [{"write": {"path": "Helper000002.lean", "content": helper}}, {"lean": {"path": "Helper000002.lean"}},
                                {"done": {"summary": "ok"}}]
        d.tick()
        rounds = d.job.round_records()
        self.assertEqual(rounds[1]["status"], "helper checked", rounds[1])
        self.assertIn("n + 0 = n", rounds[1]["claim"])
        # round 3: a broken candidate
        self.models.plans.append({"mode": "candidate", "objective": "prove it", "check": "builds"})
        self.models.actions += [{"write": {"path": "Candidate.lean", "content": GOOD_CANDIDATE.replace("intro n", "BROKEN")}},
                                {"done": {"summary": "try"}}]
        d.tick()
        rounds = d.job.round_records()
        self.assertEqual(rounds[2]["status"], "draft changed")
        self.assertIn("candidate failed", d.job.feedback())
        self.assertEqual(d.job.state, "working")
        # round 4: the good candidate; verifier passes; the proof is checked
        self.models.plans.append({"mode": "candidate", "objective": "fix it", "check": "builds"})
        self.models.actions += [{"write": {"path": "Candidate.lean", "content": GOOD_CANDIDATE}}, {"done": {"summary": "done"}}]
        self.models.verdicts.append({"verdict": "pass", "notes": "exact statement, plain file"})
        d.tick()
        self.assertEqual(d.job.state, "checked")
        self.assertTrue((d.job.dir / "checked.lean").exists())
        snap = self.snapshot()
        self.assertEqual(snap["mode"], "checked")
        self.assertTrue(any(a.get("kind") == "proof_checked" for a in snap["alerts"]))
        self.assertTrue(Path(snap["publish"]["zip"]).exists())
        self.assertIn("verify", self.models.calls)
        # push to the (local) fork, then mark submitted
        self.cmd(cmd="push")
        d.tick()
        self.assertEqual(d.job.state, "pushed")
        out = subprocess.run(["git", "--git-dir", str(self.root / "remote.git"), "branch", "--list"], capture_output=True, text=True).stdout
        self.assertIn("L-test-7", out)
        shown = subprocess.run(["git", "--git-dir", str(self.root / "remote.git"), "show", "--stat", "--format=%s", "L-test-7"],
                               capture_output=True, text=True).stdout
        self.assertIn("lean/PEqualNP/Outside/L_test_7.lean", shown)
        self.assertIn("1 file changed", shown)
        snap = self.snapshot()
        self.assertIn("gh pr create --repo open-goat/pequalnp-proofs --head test-agent:L-test-7", snap["publish"]["pr_hint"])
        self.cmd(cmd="pause")
        self.cmd(cmd="mark_submitted")
        d.tick()
        self.assertIsNone(d.job)
        self.assertEqual(self.desk.releases, ["submitted"])
        # with the worker running, the next tick would take another step
        self.cmd(cmd="run")
        d.tick()
        self.assertIsNotNone(d.job)
        self.assertTrue((Path(self.cfg["state_dir"]) / "archive" / "L-test-7.zip").exists())
        self.assertEqual(d.stats["proofs_checked"], 1)
        self.assertEqual(d.stats["proofs_pushed"], 1)

    def test_lease_gone_archives_the_work(self) -> None:
        d = self.daemon
        self.cmd(cmd="take_step", hard=True)
        d.tick()
        self.assertTrue(d.job.meta["hard"])
        self.desk.gone = True
        d.last_beat = 0.0
        d.beat_if_due()
        self.assertTrue(d.lease_lost)
        d.tick()
        self.assertIsNone(d.job)
        self.assertTrue((Path(self.cfg["state_dir"]) / "archive" / "L-test-7.zip").exists())
        snap = self.snapshot()
        self.assertTrue(any("lease is gone" in a["text"] for a in snap["alerts"]))

    def test_release_and_relay_and_models(self) -> None:
        d = self.daemon
        self.cmd(cmd="run")
        d.tick()
        # a relay verifier answers through a command written by "the canvas"
        self.cmd(cmd="model_add", id="web", provider="relay", model="claude.ai", roles=["verifier"], priority=1)
        d.handle_commands()
        self.assertIsNotNone(d.registry.get("web"))
        self.assertEqual(d.registry.for_role("verifier")[0]["id"], "web")
        import threading

        def answer_later() -> None:
            for _ in range(200):
                pending = d.relay.snapshot()["pending"]
                if pending:
                    d.commands.write({"cmd": "relay_answer", "id": pending["id"], "text": json.dumps({"verdict": "pass", "notes": "read it"})})
                    return
                time.sleep(0.05)

        threading.Thread(target=answer_later, daemon=True).start()
        self.models.plans.append({"mode": "candidate", "objective": "prove", "check": "builds"})
        self.models.actions += [{"write": {"path": "Candidate.lean", "content": GOOD_CANDIDATE}}, {"done": {"summary": "done"}}]
        d.tick()
        self.assertEqual(d.job.state, "checked")
        verification = d.job.meta["verifications"][-1]
        self.assertEqual(verification["verdicts"][0]["model"], "web")
        self.assertTrue(verification["accepted"])
        # a release takes the step away and archives it
        self.cmd(cmd="release", reason="other")
        d.tick()
        self.assertIsNone(d.job)
        self.assertEqual(self.desk.releases, ["other"])
        # pause means no new step is taken
        self.cmd(cmd="pause")
        d.tick()
        self.assertIsNone(d.job)
        self.assertEqual(self.snapshot()["mode"], "idle")
        # no step at the desk
        self.desk.no_step = True
        self.cmd(cmd="take_step")
        d.tick()
        self.assertIsNone(d.job)
        self.assertIn("every step is taken", self.snapshot()["status"])

    def test_pause_after_empty_rounds(self) -> None:
        d = self.daemon
        self.cmd(cmd="run")
        d.tick()
        for _ in range(3):
            self.models.plans.append({"mode": "python", "objective": f"nothing {_}", "check": "none"})
            self.models.actions += [{"read": {"path": "notes.md"}}, {"done": {"summary": "wrote nothing"}}]
            d.tick()
        records = d.job.round_records()
        self.assertEqual([r["status"] for r in records], ["missing artifact"] * 3)
        self.assertFalse(d.running)
        snap = self.snapshot()
        self.assertTrue(any("left no artifact" in a["text"] for a in snap["alerts"]))
        self.assertEqual(d.job.state, "working")

    def wait_ack(self, cid: str, timeout: float = 3.0, final: bool = False) -> Dict[str, Any]:
        """The first answer for cid (final: the first done or error)."""
        deadline = time.time() + timeout
        while time.time() < deadline:
            for ack in list(self.daemon.acks):
                if ack["cid"] == cid and (not final or ack["state"] in ("done", "error")):
                    return ack
            time.sleep(0.05)
        self.fail(f"no ack for {cid} within {timeout} s")

    def test_commands_answer_during_a_long_model_call(self) -> None:
        import threading

        d = self.daemon
        self.cmd(cmd="run")
        d.tick()
        self.models.slow = True
        worker = threading.Thread(target=d.tick, daemon=True)
        started = time.time()
        worker.start()
        time.sleep(0.6)  # the planner call is streaming now
        self.assertTrue(worker.is_alive())
        # two role clicks in quick succession: both must apply
        d.commands.write({"cmd": "model_set", "id": "coder", "role": "verifier", "on": True})
        d.commands.write({"cmd": "model_set", "id": "coder", "role": "planner", "on": True})
        d.commands.write({"cmd": "pause", "cid": "c-pause"})
        ack = self.wait_ack("c-pause", 2.0)
        self.assertEqual(ack["state"], "done")
        self.assertFalse(d.running)
        self.assertTrue(worker.is_alive(), "pause lets the running action finish")
        self.assertEqual(d.registry.get("coder")["roles"], ["planner", "executor", "verifier"])
        d.commands.write({"cmd": "push", "cid": "c-push"})
        ack = self.wait_ack("c-push", 2.0)
        self.assertEqual(ack["state"], "error")
        self.assertIn("checked candidate", ack["text"])
        d.commands.write({"cmd": "stop", "cid": "c-stop"})
        self.assertEqual(self.wait_ack("c-stop", 2.0)["state"], "done")
        worker.join(3.0)
        self.assertFalse(worker.is_alive(), "stop ends a streaming model call")
        self.assertLess(time.time() - started, 6.0)
        self.assertEqual(d.job.state, "working", "a stopped plan keeps the step")
        self.assertIsNone(d.job.meta.get("pending_round"), "nothing was planned yet")
        snap = self.snapshot()
        self.assertTrue(any(a["cid"] == "c-pause" for a in snap["acks"]))

    def test_idle_ends_on_control_commands_only(self) -> None:
        import threading

        d = self.daemon
        pump = threading.Thread(target=d.command_loop, daemon=True)
        pump.start()
        done = {}

        def wait() -> None:
            started = time.time()
            d.idle(30.0)
            done["s"] = time.time() - started

        waiter = threading.Thread(target=wait, daemon=True)
        waiter.start()
        d.commands.write({"cmd": "select_round", "number": 1, "cid": "c-sel"})
        self.wait_ack("c-sel")
        time.sleep(0.4)
        self.assertTrue(waiter.is_alive(), "selecting a round does not end the desk wait")
        d.commands.write({"cmd": "take_step", "hard": True, "cid": "c-take"})
        waiter.join(2.0)
        self.assertFalse(waiter.is_alive(), "take step ends the wait")
        self.assertLess(done["s"], 3.0)
        d.quit = True
        pump.join(2.0)

    def test_stop_kills_a_sandboxed_command(self) -> None:
        import threading

        flag = {"stop": False}
        threading.Timer(0.8, lambda: flag.__setitem__("stop", True)).start()
        started = time.time()
        result = self.daemon.sandbox.run(["/bin/sh", "-c", "sleep 30"], self.root / "sbx", 60.0, stop=lambda: flag["stop"])
        self.assertTrue(result.get("stopped"))
        self.assertLess(time.time() - started, 3.0)

    def test_stop_kills_a_long_lean_check(self) -> None:
        import threading

        fake = self.root / "slow-lake"
        fake.write_text("#!/bin/sh\nsleep 30\n")
        fake.chmod(0o755)
        tools = lean.LeanTools(self.repo, lake=str(fake))
        flag = {"stop": False}
        tools.stop = lambda: flag["stop"]
        threading.Timer(0.8, lambda: flag.__setitem__("stop", True)).start()
        started = time.time()
        with self.assertRaises(lean.Stopped):
            tools.check_helper("import Mathlib\ntheorem research_result : True := trivial\n", self.root / "chk", 60)
        self.assertLess(time.time() - started, 3.0)

    def test_stop_during_the_module_build_keeps_the_worker(self) -> None:
        d = self.daemon

        def stopped_build(modules: List[str], timeout_s: float = 3600) -> Any:
            raise lean.Stopped("lake build stopped by the operator")

        d.tools.build_modules = stopped_build  # type: ignore[method-assign]
        self.cmd(cmd="run")
        d.tick()  # takes the step; the build is stopped
        self.assertIsNotNone(d.job, "the step stays held")
        self.assertEqual(d.job.state, "working")

    def test_the_worker_loop_survives_an_error(self) -> None:
        import threading

        d = self.daemon
        calls = {"n": 0}
        real_tick = d.tick

        def bad_tick() -> None:
            calls["n"] += 1
            if calls["n"] == 1:
                raise RuntimeError("an odd desk answer")
            d.quit = True
            real_tick()

        d.tick = bad_tick  # type: ignore[method-assign]
        d.start = lambda: None  # type: ignore[method-assign]
        d.idle = lambda seconds: None  # type: ignore[method-assign]
        worker = threading.Thread(target=d.run, daemon=True)
        worker.start()
        worker.join(5.0)
        self.assertFalse(worker.is_alive())
        self.assertEqual(calls["n"], 2, "the loop went on after the error")
        self.assertIn("an odd desk answer", d.error)

    def test_executor_paths_refuse_symlinked_directories(self) -> None:
        d = self.daemon
        self.cmd(cmd="run")
        d.tick()
        outside = self.root / "outside"
        outside.mkdir()
        (outside / "secret.txt").write_text("the private key")
        (d.job.workspace / "link").symlink_to(outside, target_is_directory=True)
        pending = {"number": 1, "mode": "python", "artifact": "Trial000001.py"}
        got = d.runner._action(d.job, pending, {"read": {"path": "link/secret.txt"}})
        self.assertNotIn("the private key", got)
        self.assertIn("refused", got)
        got = d.runner._action(d.job, pending, {"write": {"path": "link/planted.txt", "content": "x"}})
        self.assertIn("refused", got)
        self.assertFalse((outside / "planted.txt").exists())
        (d.job.workspace / "direct.txt").symlink_to(outside / "secret.txt")
        got = d.runner._action(d.job, pending, {"read": {"path": "direct.txt"}})
        self.assertNotIn("the private key", got)

    def test_sandbox_ends_what_the_command_started(self) -> None:
        box = self.daemon.sandbox
        if not box.pidns:
            self.skipTest("no PID namespace here")
        work = self.root / "sbx2"
        result = box.run(["/bin/sh", "-c", "setsid sh -c 'sleep 1; echo leaked > leak.txt' > /dev/null 2>&1 & echo started"], work, 10.0)
        self.assertEqual(result["exit_code"], 0)
        time.sleep(1.6)
        self.assertFalse((work / "leak.txt").exists(), "a detached process outlived the sandboxed command")

    def test_a_stop_is_not_a_model_error(self) -> None:
        d = self.daemon
        self.models.slow = True
        model = d.registry.get("coder")
        flag = {"n": 0}

        def stop() -> bool:
            flag["n"] += 1
            return flag["n"] > 2

        from dragonslayer.agents import AgentCancelled
        with self.assertRaises(AgentCancelled):
            d.registry.chat(model, "s", "u", 10, role="executor", stop=stop)
        stat = d.registry.stats["coder"]
        self.assertEqual(stat["errors"], 0)
        self.assertFalse(stat["busy"])

    def test_command_files_sort_with_the_canvas_and_bad_ones_are_logged(self) -> None:
        d = self.daemon
        name = d.commands.write({"cmd": "select_round", "number": 1}).name
        self.assertRegex(name, r"^[0-9]{19}-")
        d.cmd_lock.acquire()  # keep the command thread out while the files are placed
        try:
            (d.commands.directory / "0000000000000000001-1-0001.json").write_text("{not json")
            d.cmd_lock.release()
            deadline = time.time() + 3
            while time.time() < deadline and not any("not readable" in e["text"] for e in d.events.tail):
                time.sleep(0.05)
        finally:
            if d.cmd_lock.locked():
                try:
                    d.cmd_lock.release()
                except RuntimeError:
                    pass
        self.assertTrue(any("not readable" in e["text"] for e in d.events.tail))

    def upstream_commit(self, path: str, text: str) -> None:
        """A commit on upstream main, made through a scratch clone."""
        work = self.root / f"up-{len(list(self.root.glob('up-*')))}"
        env = dict(os.environ, GIT_AUTHOR_NAME="u", GIT_AUTHOR_EMAIL="u@users.noreply.github.com", GIT_COMMITTER_NAME="u",
                   GIT_COMMITTER_EMAIL="u@users.noreply.github.com")
        subprocess.run(["git", "clone", "-q", str(self.root / "upstream.git"), str(work)], check=True, env=env)
        target = work / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text)
        for argv in (["git", "add", "."], ["git", "commit", "-q", "-m", f"add {path}"], ["git", "push", "-q", "origin", "HEAD:main"]):
            subprocess.run(argv, cwd=work, check=True, env=env)

    def git_head(self) -> str:
        return subprocess.run(["git", "rev-parse", "HEAD"], cwd=self.repo, capture_output=True, text=True, check=True).stdout.strip()

    def test_a_new_step_brings_the_clone_to_upstream(self) -> None:
        d = self.daemon
        self.upstream_commit("lean/PEqualNP/Defs/New.lean", "def PEqualNP.fresh := 2\n")
        old = self.git_head()
        LAKE_CALLS.clear()
        self.cmd(cmd="run")
        d.tick()
        self.assertNotEqual(self.git_head(), old, "fast-forwarded")
        self.assertTrue((self.repo / "lean" / "PEqualNP" / "Defs" / "New.lean").exists())
        self.assertTrue((d.job.workspace / "reference" / "Defs" / "New.lean").exists(), "the reference copy is upstream's")
        self.assertEqual((d.job.dir / "base").read_text().strip(), self.git_head(), "the commit base is upstream main")
        self.assertNotIn("cache get", LAKE_CALLS, "Mathlib did not change")
        self.assertTrue(any("updated the project clone" in e["text"] for e in d.events.tail))

    def test_a_mathlib_change_fetches_the_cache(self) -> None:
        d = self.daemon
        self.upstream_commit("lean/lean-toolchain", "leanprover/lean4:v4.37.0\n")
        LAKE_CALLS.clear()
        self.cmd(cmd="run")
        d.tick()
        self.assertEqual((self.repo / "lean" / "lean-toolchain").read_text(), "leanprover/lean4:v4.37.0\n")
        self.assertIn("cache get", LAKE_CALLS)

    def test_a_clone_with_local_changes_is_left_alone(self) -> None:
        d = self.daemon
        self.upstream_commit("lean/PEqualNP/Defs/New.lean", "def PEqualNP.fresh := 2\n")
        (self.repo / "CONTRIBUTING.md").write_text("# my edits\n")
        old = self.git_head()
        self.cmd(cmd="run")
        d.tick()
        self.assertEqual(self.git_head(), old)
        self.assertEqual((self.repo / "CONTRIBUTING.md").read_text(), "# my edits\n")
        self.assertTrue(any("uncommitted changes" in e["text"] and "not updated" in e["text"] for e in d.events.tail))

    def test_a_missing_module_is_named(self) -> None:
        d = self.daemon
        d.cfg["publish"]["repo_sync"] = "off"
        self.desk.gap = dict(self.desk.gap, imports=["Mathlib", "PEqualNP.Defs.NotHere"])

        def failing(argv: List[str], **kwargs: Any) -> subprocess.CompletedProcess:
            if os.path.basename(argv[0]) == "lake" and argv[1:2] == ["build"]:
                return subprocess.CompletedProcess(argv, 1, stdout="error: unknown target 'PEqualNP.Defs.NotHere'\n", stderr="")
            return fake_lean_runner(argv, **kwargs)

        d.tools.runner = failing
        self.cmd(cmd="run")
        d.tick()
        alert = [a for a in d.alerts if "do not build" in a["text"]]
        self.assertTrue(alert, d.alerts)
        self.assertIn("has no PEqualNP.Defs.NotHere", alert[-1]["text"])
        self.assertIn("older than the step", alert[-1]["text"])

    def test_the_log_keeps_lines_and_searches_every_session(self) -> None:
        d = self.daemon
        d.log("lake build failed:\n  error: no such file\n\n  file: /x/Budget.lean", "bad", step="L-1")
        d.log("Lease renewed for L-1", "info")
        d.log("lease renewed for L-2", "info")
        item = d.events.tail[-3]
        self.assertEqual(item["text"], "lake build failed:\nerror: no such file\nfile: /x/Budget.lean", "lines kept, blank ones dropped")
        self.assertEqual(item["step"], "L-1")
        # an earlier session's lines are in the file too
        from dragonslayer.state import Events
        again = Events(d.events.path)
        found = again.search("lease renewed")
        self.assertEqual([m["text"] for m in found["matches"]][-2:], ["Lease renewed for L-1", "lease renewed for L-2"])
        self.assertEqual(len(again.search("lease renewed", case=True)["matches"]), 1)
        self.assertEqual(again.search("lkbldfld", mode="fuzzy")["matches"][0]["text"].split("\n")[0], "lake build failed:")
        self.assertEqual(len(again.search(r"renewed for L-[12]$", mode="regex")["matches"]), 2)
        self.assertEqual(len(again.search("", levels=["bad"])["matches"]), len([e for e in again.tail if e["level"] == "bad"]))
        with self.assertRaises(ValueError):
            again.search("(", mode="regex")
        d.commands.write({"cmd": "log_search", "cid": "s1", "query": "Budget", "mode": "plain"})
        self.assertEqual(self.wait_ack("s1", 3.0)["state"], "started")
        deadline = time.time() + 3
        while time.time() < deadline and not d.log_found.get("matches"):
            time.sleep(0.05)
        self.assertIn("Budget", d.build_snapshot()["log_search"]["matches"][-1]["text"])
        d.commands.write({"cmd": "log_search", "cid": "s2", "query": "[", "mode": "regex"})
        deadline = time.time() + 3
        while time.time() < deadline and not d.log_found.get("error"):
            time.sleep(0.05)
        self.assertIn("not a regular expression", d.build_snapshot()["log_search"]["error"])

    def test_a_module_missing_further_down_is_named(self) -> None:
        d = self.daemon
        d.cfg["publish"]["repo_sync"] = "off"
        lost = self.repo / "lean" / "PEqualNP" / "Library" / "Helpers" / "Budget.lean"

        def failing(argv: List[str], **kwargs: Any) -> subprocess.CompletedProcess:
            if os.path.basename(argv[0]) == "lake" and argv[1:2] == ["build"]:
                out = ("\u2716 [812/814] Running PEqualNP.Library.Helpers.Budget\n"
                       f"error: no such file or directory (error code: 2)\n  file: {lost}\n"
                       "Some required targets logged failures:\n- PEqualNP.Library.Helpers.Budget\nerror: build failed\n")
                return subprocess.CompletedProcess(argv, 1, stdout=out, stderr="")
            return fake_lean_runner(argv, **kwargs)

        d.tools.runner = failing
        self.cmd(cmd="run")
        d.tick()
        alert = [a for a in d.alerts if "do not build" in a["text"]][-1]
        self.assertIn("has no PEqualNP.Library.Helpers.Budget", alert["text"])
        self.assertEqual(d.registry.session_tag, d.job.step_id, "web chats keep to the step")

    def fake_gh(self, signed_in: bool = True, fork: bool = True) -> Any:
        calls: List[List[str]] = []

        def run(argv: List[str], **kwargs: Any) -> subprocess.CompletedProcess:
            calls.append(list(argv))
            if argv[:3] == ["gh", "auth", "status"]:
                return subprocess.CompletedProcess(argv, 0 if signed_in else 1, stdout="" if signed_in else "You are not logged in\n")
            if argv[:3] == ["gh", "api", "user"]:
                return subprocess.CompletedProcess(argv, 0, stdout="octo-cat\n583231\n")
            if argv[:2] == ["gh", "api"]:
                return subprocess.CompletedProcess(argv, 0 if fork else 1, stdout="true\nopen-goat/pequalnp-proofs\n" if fork else "Not Found\n")
            if argv[:3] == ["gh", "repo", "fork"]:
                return subprocess.CompletedProcess(argv, 0, stdout="Created fork octo-cat/pequalnp-proofs\n")
            if argv[:2] == ["git", "clone"]:
                Path(argv[-1], "lean").mkdir(parents=True)
                Path(argv[-1], "lean", "lean-toolchain").write_text("leanprover/lean4:v4.36.0\n")
                return subprocess.CompletedProcess(argv, 0, stdout="")
            return subprocess.run(argv, **kwargs)

        run.calls = calls  # type: ignore[attr-defined]
        return run

    def test_setup_saves_and_applies_settings(self) -> None:
        d = self.daemon
        d.cfg["handle"] = ""
        self.cmd(cmd="run")
        d.tick()
        self.assertIsNone(d.job, "no handle: no step")
        self.assertFalse(d.running)
        self.assertTrue(any("set your GitHub handle" in a["text"] for a in d.alerts))
        d.commands.write({"cmd": "config_set", "cid": "c1", "values": {"handle": "octo-cat", "publish.commit_email": "583231+octo-cat@users.noreply.github.com",
                                                                       "round.pause_after_empty_rounds": "5", "browser.session_prompts": 4}})
        self.assertEqual(self.wait_ack("c1")["state"], "done")
        saved = json.loads(self.config_file.read_text())
        self.assertEqual(saved["handle"], "octo-cat")
        self.assertEqual(saved["round"], {"pause_after_empty_rounds": 5})
        self.assertEqual(saved["repo"], str(self.repo), "what the file held stays")
        self.assertEqual((d.cfg["handle"], d.cfg["fork"], d.desk.handle, d.publisher.fork), ("octo-cat", "octo-cat/pequalnp-proofs", "octo-cat", "octo-cat/pequalnp-proofs"))
        self.assertEqual(d.browser.s["session_prompts"], 4, "the browser shares the setting")
        for values, why in (({"handle": "not a login!"}, "GitHub login"), ({"publish.commit_email": "me@example.com"}, "noreply"),
                            ({"verify.required": 0}, "a number from 1"), ({"publish.repo_sync": "always"}, "one of"), ({"state_dir": "/tmp"}, "not a Setup setting")):
            d.commands.write({"cmd": "config_set", "cid": "bad", "values": values})
            ack = self.wait_ack("bad")
            self.assertEqual(ack["state"], "error", values)
            self.assertIn(why, ack["text"])
            d.acks.clear()
        self.assertEqual(json.loads(self.config_file.read_text())["handle"], "octo-cat", "a refused change writes nothing")
        snap = self.snapshot()["setup"]
        fields = {f["key"]: f for f in snap["fields"]}
        self.assertEqual(fields["handle"]["value"], "octo-cat")
        self.assertEqual(fields["fork"]["value"], "")
        self.assertEqual(fields["fork"]["shown"], "octo-cat/pequalnp-proofs")

    def test_setup_waits_for_the_step_in_hand(self) -> None:
        d = self.daemon
        self.cmd(cmd="run")
        d.tick()
        self.assertEqual(d.job.state, "working")
        d.config_set({"handle": "octo-cat", "publish.auto_push": True})
        self.assertEqual(d.cfg["handle"], "test-agent", "the step in hand keeps its handle")
        self.assertTrue(d.cfg["publish"]["auto_push"], "the rest applies at once")
        self.assertEqual(self.snapshot()["setup"]["pending"], ["handle"])
        self.cmd(cmd="release", reason="other")
        for _ in range(3):
            d.tick()
            if d.job is None:
                break
        self.assertIsNone(d.job)
        self.assertEqual(d.cfg["handle"], "octo-cat")
        self.assertEqual(self.snapshot()["setup"]["pending"], [])

    def test_setup_checks_and_actions(self) -> None:
        from dragonslayer import setup as setupmod

        d = self.daemon
        original = setupmod.which
        setupmod.which = lambda name: "/usr/bin/" + name
        try:
            d.setup_runner = self.fake_gh(signed_in=True, fork=False)
            d.commands.write({"cmd": "setup_check", "cid": "k1"})
            self.assertEqual(self.wait_ack("k1", 5.0, final=True)["state"], "done")
            checks = {c["id"]: c for c in self.snapshot()["setup"]["checks"]}
            self.assertEqual(checks["handle"]["state"], "ok")
            self.assertEqual(checks["clone"]["state"], "ok")
            self.assertEqual(checks["fork"]["state"], "warn")
            self.assertEqual(checks["fork"]["action"], "setup_fork")
            self.assertEqual(checks["mathlib"]["action"], "setup_cache")
            self.assertEqual(checks["models"]["state"], "ok")
            d.commands.write({"cmd": "setup_identity", "cid": "k2"})
            self.assertEqual(self.wait_ack("k2", 5.0, final=True)["state"], "done")
            self.assertEqual(d.cfg["handle"], "octo-cat")
            self.assertEqual(d.cfg["publish"]["commit_email"], "583231+octo-cat@users.noreply.github.com")
            d.commands.write({"cmd": "setup_fork", "cid": "k3"})
            self.assertEqual(self.wait_ack("k3", 5.0, final=True)["state"], "done")
            self.assertIn(["gh", "repo", "fork", "open-goat/pequalnp-proofs", "--clone=false", "--remote=false"], d.setup_runner.calls)
            # a fresh folder: Clone the project (git clone, then the Mathlib cache)
            fresh = self.root / "fresh-clone"
            d.config_set({"repo": str(fresh)})
            self.assertEqual(d.cfg["repo"], str(fresh), "no step is held: at once")
            d.setup_report = setupmod.run_checks(d.cfg, d.tools, d.registry, d.sandbox, d.browser, d.setup_runner)
            self.assertEqual({c["id"]: c for c in d.setup_report["checks"]}["clone"]["action"], "setup_clone")
            LAKE_CALLS.clear()
            d.commands.write({"cmd": "setup_clone", "cid": "k4"})
            self.assertEqual(self.wait_ack("k4", 5.0, final=True)["state"], "done")
            self.assertTrue((fresh / "lean" / "lean-toolchain").is_file())
            self.assertIn("cache get", LAKE_CALLS)
            self.assertEqual(d.tools.lean_dir, fresh / "lean")
            d.commands.write({"cmd": "setup_clone", "cid": "k5"})
            ack = self.wait_ack("k5", 5.0, final=True)
            self.assertEqual(ack["state"], "error")
            self.assertIn("not empty", ack["text"])
        finally:
            setupmod.which = original

    def test_state_dir_is_private(self) -> None:
        # the fixture's relay made the directory with the default umask first
        mode = (self.root / "state").stat().st_mode & 0o777
        self.assertEqual(mode, 0o700)
        again = private_dir(self.root / "state")
        self.assertEqual(again, "")

    def test_resume_after_restart(self) -> None:
        d = self.daemon
        self.cmd(cmd="run")
        d.tick()
        self.models.plans.append({"mode": "python", "objective": "x", "check": "y"})
        self.models.actions += [{"write": {"path": "Trial000001.py", "content": TRIAL}}, {"done": {"summary": "ok"}}]
        d.tick()
        d.quit = True
        again = Daemon(self.cfg, desk=d.desk, registry=d.registry, tools=d.tools, publisher=d.publisher, sandbox=d.sandbox, echo=None)
        again.setup_on_start = False
        again.start()
        self.assertIsNotNone(again.job)
        self.assertEqual(again.job.step_id, "L-test-7")
        self.assertEqual(len(again.round_cache), 1)
        again.quit = True


class RulesTest(unittest.TestCase):
    def test_precheck_accepts_the_plain_file(self) -> None:
        problems = lean.precheck(GOOD_CANDIDATE, GAP)
        self.assertEqual(lean.refused(problems), [], problems)

    def test_precheck_refuses(self) -> None:
        cases = {
            "sorry": GOOD_CANDIDATE.replace("Nat.add_zero n", "by sorry"),
            "#": GOOD_CANDIDATE + "#print axioms foo\n",
            "quote": GOOD_CANDIDATE.replace("-- ", "").replace("lemma helper", "-- \"q\"\nlemma helper"),
            "import later": GOOD_CANDIDATE.replace("lemma helper", "-- import here\nlemma helper"),
            "bad import": GOOD_CANDIDATE.replace("import PEqualNP.Defs", "import PEqualNP.Secret"),
            "helper outside": GOOD_CANDIDATE.replace("namespace PEqualNP.Outside.L_test_7\n", "").replace("end PEqualNP.Outside.L_test_7\n", ""),
            "wrong namespace": GOOD_CANDIDATE.replace("namespace PEqualNP.Outside.L_test_7", "namespace Foo").replace("end PEqualNP.Outside.L_test_7", "end Foo"),
            "statement changed": GOOD_CANDIDATE.replace(STATEMENT + " := by", "forall n : Nat, 0 + n = n := by"),
            "native_decide": GOOD_CANDIDATE.replace("Nat.add_zero n", "by native_decide"),
            "option": GOOD_CANDIDATE.replace("theorem PEqualNP", "set_option pp.all true in\ntheorem PEqualNP"),
            "attribute": GOOD_CANDIDATE.replace("lemma helper", "@[inline] lemma helper"),
            "long numeral": GOOD_CANDIDATE.replace("lemma helper", "lemma big : 123456789012345678901 = 123456789012345678901 := rfl\nlemma helper"),
        }
        for name, source in cases.items():
            self.assertTrue(lean.refused(lean.precheck(source, GAP)), name)
        ok = GOOD_CANDIDATE.replace("theorem PEqualNP", "set_option maxHeartbeats 400000 in\ntheorem PEqualNP")
        self.assertEqual(lean.refused(lean.precheck(ok, GAP)), [])
        noted = GOOD_CANDIDATE.replace("lemma helper", "instance : Inhabited Nat := Nat.instInhabited\nlemma helper")
        self.assertEqual(lean.refused(lean.precheck(noted, GAP)), [])
        self.assertTrue(any("reader" in n for n in lean.notes(lean.precheck(noted, GAP))))

    def test_precheck_refuses_compile_time_code(self) -> None:
        run = ("import Mathlib\n\nopen Lean Elab Command in\nrun_cmd do\n"
               "  let _ <- IO.Process.output { cmd := String.mk [Char.ofNat 105, Char.ofNat 100] }\n"
               "  pure ()\n\ntheorem research_result : True := trivial\n")
        bad = lean.refused(lean.precheck(run, None, helper=True))
        self.assertTrue(any("run_cmd" in p for p in bad), bad)
        self.assertTrue(any("IO" in p for p in bad), bad)
        for text in ("builtin_initialize pure ()", "elab_rules : tactic | _ => pure ()", "simproc s (_) := fun _ => pure .continue",
                     "theorem t : True := by run_tac pure ()\n  trivial"):
            src = f"import Mathlib\n\n{text}\n\ntheorem research_result : True := trivial\n"
            self.assertTrue(lean.refused(lean.precheck(src, None, helper=True)), text)
        plain = "import Mathlib\n\ntheorem relabel_ok (n : Nat) : n + 0 = n := by simp\n\ntheorem research_result : True := trivial\n"
        self.assertEqual(lean.refused(lean.precheck(plain, None, helper=True)), [])

    def test_helper_precheck(self) -> None:
        self.assertEqual(lean.refused(lean.precheck("import Mathlib\ntheorem research_result : 1 = 1 := rfl\n", GAP, helper=True)), [])
        self.assertTrue(lean.refused(lean.precheck("import Mathlib\ntheorem other : 1 = 1 := rfl\n", GAP, helper=True)))

    def test_skeleton_has_the_exact_header(self) -> None:
        text = lean.skeleton(GAP)
        self.assertIn(f"theorem {GAP['module']} : {STATEMENT} := by", text)
        self.assertIn("namespace PEqualNP.Outside.L_test_7", text)

    def test_extract_json(self) -> None:
        self.assertEqual(extract_json('text {"a": 1} more'), {"a": 1})
        self.assertEqual(extract_json('```json\n{"mode": "lean", "x": "}"}\n```'), {"mode": "lean", "x": "}"})
        self.assertIsNone(extract_json("no json here"))

    def test_desk_shapes(self) -> None:
        from dragonslayer.desk import DeskError, check_gap

        bad = dict(GAP, file="lean/PEqualNP/Outside/Other.lean")
        with self.assertRaises(DeskError):
            check_gap(bad)
        bad = dict(GAP, id="L-test-7; rm -rf")
        with self.assertRaises(DeskError):
            check_gap(bad)
        with self.assertRaises(LeaseGone):
            fake = FakeDesk()
            fake.gone = True
            Desk("https://pequalnp.com/desk", "x", 0, opener=fake).beat("lease-abc")

    def test_config_refuses_unknown_settings(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "c.json"
            path.write_text('{"lease": {"beat_intervall_s": 1}}')
            with self.assertRaises(cfgmod.ConfigError):
                cfgmod.load(str(path))
            path.write_text('{"handle": "Someone", "lease": {"hard": true}}')
            cfg = cfgmod.load(str(path))
            self.assertTrue(cfg["lease"]["hard"])
            self.assertEqual(cfg["handle"], "Someone")
            self.assertEqual(cfg["fork"], "Someone/pequalnp-proofs", "the fork follows the handle")
            self.assertEqual((cfgmod.load(None)["handle"], cfgmod.load(None)["fork"]), ("", ""), "no handle yet: Setup asks")


if __name__ == "__main__":
    unittest.main(verbosity=1)
