"""Writes a demonstration state directory, so the canvas can be looked at
without a desk, a model or Lean: a held step, a few rounds, a checked
proof, an alert, a pending relay request and the model table. The names
and paths are invented (handle demo-agent, home /home/demo).

    python3 -I scripts/demo_state.py build/screenshot-state
    python3 -I scripts/demo_state.py build/screenshot-state --first-run

--first-run writes the Setup plate of a new installation (no handle yet,
no clone) instead of a finished one.
"""

from __future__ import annotations

import json
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "python"))

from dragonslayer import VERSION  # noqa: E402
from dragonslayer import config as cfgmod  # noqa: E402
from dragonslayer.state import Events, Snapshot, now_iso  # noqa: E402

HANDLE = "demo-agent"
HOME = "/home/demo"
REPO = HOME + "/pequalnp-proofs"

STATEMENT = "forall (p q : Nat), 1 <= p -> p < q -> PEqualNP.Library.FP3 p q -> PEqualNP.Library.FP3 p (q + 1)"
CANDIDATE = """import Mathlib
import PEqualNP.Defs

namespace PEqualNP.Outside.L_demo_42
lemma step_mono (p q : Nat) (h : p < q) : p < q + 1 := Nat.lt_succ_of_lt h
end PEqualNP.Outside.L_demo_42

theorem PEqualNP.Outside.L_demo_42 : forall (p q : Nat), 1 <= p -> p < q -> PEqualNP.Library.FP3 p q -> PEqualNP.Library.FP3 p (q + 1) := by
  intro p q hp hpq h
  sorry
"""


def setup_block(first_run: bool) -> dict:
    """The snapshot's "setup" section, as the worker writes it."""
    cfg = cfgmod.load(None)
    if not first_run:
        cfg["handle"] = HANDLE
        cfg["fork"] = HANDLE + "/pequalnp-proofs"
        cfg["publish"]["commit_email"] = "1234567+" + HANDLE + "@users.noreply.github.com"
    else:
        cfg["fork"] = "<handle>/pequalnp-proofs"
    cfg["repo"] = REPO
    fields = []
    for f in cfgmod.SETUP_FIELDS:
        entry = dict(f, value=cfgmod.setting(cfg, f["key"]))
        if f["key"] == "fork":
            entry["value"] = ""
            entry["shown"] = cfg["fork"]
        fields.append(entry)

    def check(cid: str, label: str, state: str, text: str, fix: str = "", action: str = "") -> dict:
        return {"id": cid, "label": label, "state": state, "text": text, "fix": fix, "action": action}

    upstream = "https://github.com/open-goat/pequalnp-proofs.git"
    common = [
        check("lean", "Lean (elan, lake)", "ok", HOME + "/.elan/bin/lake: Lake version 5.0.0 (Lean version 4.36.0)"),
        check("node", "Node.js", "ok", "/usr/bin/node: the project's own checker runs before a proof counts"),
    ]
    if first_run:
        checks = [
            check("handle", "GitHub handle", "bad", "not set: the desk needs it to hand out a step",
                  "type it above, or Fill from the GitHub CLI", "setup_identity"),
            check("email", "commit email", "warn", "no GitHub noreply address: a push is refused until one is set",
                  "Fill from the GitHub CLI, or type ID+login@users.noreply.github.com (GitHub, Settings, Emails)", "setup_identity"),
            check("gh", "GitHub CLI", "ok", "signed in"),
            check("clone", "project clone", "bad", REPO + " does not exist yet",
                  "Clone the project (git clone " + upstream + " " + REPO + ")", "setup_clone"),
            common[0], common[1],
            check("models", "models", "ok", "planner: qwen3-27b; executor: coder-14b, qwen3-27b; verifier: qwen3-27b"),
            check("ollama", "Ollama", "ok", "http://127.0.0.1:11434, 4 models"),
            check("sandbox", "sandbox", "ok", "Landlock ABI 6, no network, read-only " + HOME + ", PID namespace on"),
        ]
    else:
        checks = [
            check("handle", "GitHub handle", "ok", "steps are credited to " + HANDLE + "; the fork is " + HANDLE + "/pequalnp-proofs"),
            check("email", "commit email", "ok", "1234567+" + HANDLE + "@users.noreply.github.com"),
            check("gh", "GitHub CLI", "ok", "signed in"),
            check("fork", "fork on GitHub", "ok", HANDLE + "/pequalnp-proofs is a fork of open-goat/pequalnp-proofs"),
            check("clone", "project clone", "ok", REPO + " at 9d81e6c3"),
            common[0],
            check("mathlib", "Mathlib cache", "ok", "the prebuilt Mathlib files are there"),
            common[1],
            check("models", "models", "ok", "planner: qwen3-27b; executor: coder-14b, qwen3-27b; verifier: web-claude, web-chatgpt, web-venice"),
            check("ollama", "Ollama", "ok", "http://127.0.0.1:11434, 4 models"),
            check("sandbox", "sandbox", "ok", "Landlock ABI 6, no network, read-only " + HOME + ", PID namespace on"),
            check("browser", "browser", "ok", "chromium at 127.0.0.1:9222 for web-claude, web-chatgpt, web-venice"),
        ]
    ready = not first_run
    return {"fields": fields, "config_path": "config/dragonslayer.json", "checks": checks, "ready": ready, "checked": True,
            "time": now_iso()[:19], "task": None, "pending": []}


def main(argv: list[str]) -> int:
    first_run = "--first-run" in argv
    argv = [a for a in argv if a != "--first-run"]
    if len(argv) != 1:
        print(__doc__)
        return 2
    state = Path(argv[0])
    state.mkdir(parents=True, exist_ok=True)
    events = Events(state / "events.jsonl", None)
    lines = [
        ("dense-dragonslayer starting; state in " + str(state), "info"),
        ("lean: leanprover/lean4:v4.36.0", "info"),
        ("sandbox: landlock on (abi 3), network none", "info"),
        ("scheduler: python (libdense_sched not installed)", "info"),
        ("model qwen3-27b (ollama qwen3.8:27b): available", "info"),
        ("model coder-14b (ollama qwen2.5-coder:14b): available", "info"),
        ("model venice (openai llama-3.3-70b): VENICE_API_KEY is not set", "warn"),
        ("step L-demo-42: monotonicity of FP3 in the witness exponent", "good"),
        ("round 1 python (qwen3-27b): enumerate verifiers for q <= 4 and compare the two budgets", "info"),
        ("round 1: test exited 0; checked 1240 cases, 0 mismatches", "good"),
        ("round 2 lean (qwen3-27b): formalize the budget comparison as research_result", "info"),
        ("round 2: helper checked; 'research_result' depends on axioms: [propext]", "good"),
        ("round 3 candidate (qwen3-27b): use the helper to discharge the exponent bound", "info"),
        ("round 3: draft changed; the host checks the candidate now", "warn"),
        ("L-demo-42 candidate: candidate failed in 41.2 s", "warn"),
        ("lake build of the step's modules failed: the project clone has no PEqualNP.Library.Helpers.Budget: it is older than the step\n"
         "[812/814] Running PEqualNP.Library.Helpers.Budget\n"
         "error: no such file or directory (error code: 2)\n"
         "  file: " + REPO + "/lean/PEqualNP/Library/Helpers/Budget.lean\n"
         "Some required targets logged failures:\n- PEqualNP.Library.Helpers.Budget\nerror: build failed", "bad"),
        ("updated the project clone to open-goat/pequalnp-proofs main: 37 commits (4f0c1b2a -> 9d81e6c3)", "info"),
        ("lease renewed for L-demo-42 until 2026-11-27T18:22:54.964Z", "info"),
        ("round 4 candidate (qwen3-27b): fix the unsolved goal with step_mono", "info"),
        ("round 4: draft changed; the host checks the candidate now", "warn"),
        ("L-demo-42 candidate: candidate checked in 38.7 s", "good"),
        ("L-demo-42: the project's checker says ACCEPTED", "good"),
        ("L-demo-42: verifier web-claude: pass; exact statement, plain file, helper inside the namespace", "good"),
        ("PROOF CHECKED: L-demo-42. Push it to " + HANDLE + "/pequalnp-proofs from the Controls plate, open the pull request, then mark it submitted. Saved L-demo-42.zip.", "alert"),
    ]
    for text, level in lines:
        events.log(text, level, step="L-demo-42")
    rounds = [
        {"number": 1, "mode": "python", "status": "test exited 0", "objective": "enumerate verifiers for q <= 4 and compare the two budgets",
         "artifact": "Trial000001.py", "planner": "qwen3-27b", "executor": "coder-14b", "elapsed_round_s": 412.0, "finished": now_iso(),
         "evidence": "checked 1240 cases, 0 mismatches"},
        {"number": 2, "mode": "lean", "status": "helper checked", "objective": "formalize the budget comparison as research_result",
         "artifact": "Helper000002.lean", "planner": "qwen3-27b", "executor": "coder-14b", "elapsed_round_s": 780.0, "finished": now_iso(),
         "evidence": "'research_result' depends on axioms: [propext]"},
        {"number": 3, "mode": "candidate", "status": "draft changed", "objective": "use the helper to discharge the exponent bound",
         "artifact": "Candidate.lean", "planner": "qwen3-27b", "executor": "coder-14b", "elapsed_round_s": 655.0, "finished": now_iso(),
         "evidence": "the host checks the candidate now"},
        {"number": 4, "mode": "candidate", "status": "draft changed", "objective": "fix the unsolved goal with step_mono",
         "artifact": "Candidate.lean", "planner": "qwen3-27b", "executor": "coder-14b", "elapsed_round_s": 530.0, "finished": now_iso(),
         "evidence": "the host checks the candidate now"},
    ]
    agents = [
        {"id": "qwen3-27b", "provider": "ollama", "model": "qwen3.8:27b", "base_url": "http://127.0.0.1:11434", "roles": ["planner", "verifier", "executor"],
         "enabled": True, "priority": 10, "available": True, "why": "", "calls": 9, "errors": 0, "tokens_in": 61200, "tokens_out": 8200,
         "latency_p50": 48.2, "latency_p95": 121.0, "latency_p99": 140.5, "cost_usd": 0.0, "last_error": "", "busy": False, "note": "", "api_key_env": ""},
        {"id": "coder-14b", "provider": "ollama", "model": "qwen2.5-coder:14b", "base_url": "http://127.0.0.1:11434", "roles": ["executor"],
         "enabled": True, "priority": 20, "available": True, "why": "", "calls": 31, "errors": 1, "tokens_in": 210400, "tokens_out": 26100,
         "latency_p50": 22.4, "latency_p95": 61.0, "latency_p99": 88.0, "cost_usd": 0.0, "last_error": "", "busy": False, "note": "", "api_key_env": ""},
        {"id": "web-claude", "provider": "browser", "model": "claude.ai web chat", "site": "claude", "base_url": "", "roles": ["verifier", "finalizer"],
         "enabled": True, "priority": 20, "available": True, "why": "", "calls": 1, "errors": 0, "tokens_in": 3100, "tokens_out": 90,
         "latency_p50": 62.0, "latency_p95": 62.0, "latency_p99": 62.0, "cost_usd": 0.0, "last_error": "", "busy": False, "note": "", "api_key_env": ""},
        {"id": "web-chatgpt", "provider": "browser", "model": "chatgpt.com web chat", "site": "chatgpt", "base_url": "", "roles": ["verifier", "finalizer"],
         "enabled": True, "priority": 21, "available": True, "why": "", "calls": 0, "errors": 0, "tokens_in": 0, "tokens_out": 0,
         "latency_p50": 0, "latency_p95": 0, "latency_p99": 0, "cost_usd": 0.0, "last_error": "", "busy": False, "note": "", "api_key_env": ""},
        {"id": "web-venice", "provider": "browser", "model": "venice.ai web chat", "site": "venice", "chat_model": "GLM 5",
         "base_url": "", "roles": ["verifier", "finalizer"], "enabled": True, "priority": 22, "available": True, "why": "", "calls": 0, "errors": 0,
         "tokens_in": 0, "tokens_out": 0, "latency_p50": 0, "latency_p95": 0, "latency_p99": 0, "cost_usd": 0.0, "last_error": "", "busy": False,
         "note": "", "api_key_env": ""},
        {"id": "venice-api", "provider": "openai", "model": "zai-org-glm-5", "base_url": "https://api.venice.ai/api/v1", "roles": ["verifier", "finalizer"],
         "enabled": False, "priority": 32, "available": False, "why": "VENICE_API_KEY is not set", "calls": 0, "errors": 0, "tokens_in": 0,
         "tokens_out": 0, "latency_p50": 0, "latency_p95": 0, "latency_p99": 0, "cost_usd": 0.0, "last_error": "", "busy": False, "note": "", "api_key_env": "VENICE_API_KEY"},
        {"id": "claude-api", "provider": "anthropic", "model": "claude-opus-5-5", "base_url": "https://api.anthropic.com", "roles": ["verifier", "finalizer"],
         "enabled": False, "priority": 30, "available": False, "why": "ANTHROPIC_API_KEY is not set", "calls": 0, "errors": 0, "tokens_in": 0,
         "tokens_out": 0, "latency_p50": 0, "latency_p95": 0, "latency_p99": 0, "cost_usd": 0.0, "last_error": "", "busy": False, "note": "", "api_key_env": "ANTHROPIC_API_KEY"},
        {"id": "web-chat", "provider": "relay", "model": "claude.ai / chatgpt.com / venice.ai web chat", "base_url": "", "roles": ["verifier", "finalizer"],
         "enabled": True, "priority": 40, "available": True, "why": "", "calls": 1, "errors": 0, "tokens_in": 3000, "tokens_out": 120,
         "latency_p50": 410.0, "latency_p95": 410.0, "latency_p99": 410.0, "cost_usd": 0.0, "last_error": "", "busy": True, "note": "", "api_key_env": ""},
    ]
    prompt = "# verifier request r000017\n\n## Instructions\n\nYou are an independent, critical reviewer of a Lean 4 proof file ...\n\n## Material\n\n" + \
        json.dumps({"step": "L-demo-42", "posted_statement": STATEMENT, "file": CANDIDATE})
    snapshot = {
        "mode": "checked", "running": True, "status": "L-demo-42: PROOF CHECKED LOCALLY; push to the fork, open the pull request, then mark submitted",
        "acks": [{"cid": "c1-1", "cmd": "zip", "state": "queued", "text": "runs when the current action ends", "time": "2026-11-25T10:00:00Z"}], "queued": ["zip"],
        "activity": "", "error": "", "handle": HANDLE, "fork": HANDLE + "/pequalnp-proofs", "upstream": "open-goat/pequalnp-proofs",
        "desk": "https://pequalnp.com/desk", "repo": REPO, "state_dir": str(state),
        "preflight": {"lean": True, "lean_detail": "leanprover/lean4:v4.36.0", "sandbox": {"landlock": "on", "landlock_abi": 3, "network": "none"},
                      "sched": "python (libdense_sched not installed)",
                      "git": True, "gh": True, "node": True},
        "step": {"id": "L-demo-42", "title": "monotonicity of FP3 in the witness exponent", "statement": STATEMENT,
                 "module": "PEqualNP.Outside.L_demo_42", "file": "lean/PEqualNP/Outside/L_demo_42.lean", "imports": ["PEqualNP.Defs"],
                 "context": "FP3 p q asks for an existential/universal/existential verifier with witness exponent q and linear final relation. "
                            "The library has FP3_mono_witness for the library class only.",
                 "sketch": "Pad the witness with q+1 - q zero bits; the final relation ignores them. Show the verifier of FP3 p q is a verifier "
                           "of FP3 p (q+1) after padding, then reuse the time bound.",
                 "refutation": "", "unlocks": "L122 uses FP3 as a hypothesis for every exponent above the base case.",
                 "dead": ["induction on q with the verifier rebuilt each step: the time bound does not compose",
                          "rewriting FP3 with Classical.choice on the witness: the linear-time relation is lost"],
                 "hard": True, "state": "checked", "tag": "31a5efdcd504", "created": now_iso(), "lease_seconds_left": 1043,
                 "total_seconds_left": 17500, "lease_expires": "", "last_beat": now_iso(), "rounds": 4, "candidate_checks": 2,
                 "feedback": "candidate checked: 'PEqualNP.Outside.L_demo_42' depends on axioms: [propext, Classical.choice, Quot.sound]",
                 "checked_at": now_iso(), "candidate": CANDIDATE, "notes": "# L-demo-42 research notes\n\n- round 1: 1240 small cases agree\n- round 2: research_result checked\n",
                 "dir": str(state / "jobs" / "L-demo-42-31a5efdcd504"), "shard": None},
        "round": None, "rounds": rounds, "rounds_total": len(rounds),
        "selected": dict(rounds[1], check="research_result compiles and depends on no extra axiom", claim="(p q : Nat) (h : p < q) : p < q + 1",
                         source="import Mathlib\nimport PEqualNP.Defs\n\ntheorem research_result (p q : Nat) (h : p < q) : p < q + 1 :=\n  Nat.lt_succ_of_lt h\n"),
        "agents": agents, "discovered": [], "ollama_tags": ["qwen3.8:27b", "qwen2.5-coder:14b", "qwen2.5-coder:7b", "qwen2.5:3b"],
        "metrics": {"uptime_s": 9120, "session_rounds": 4, "rounds_per_hour": 1.6, "round_p50_s": 592.0, "round_p95_s": 780.0, "round_p99_s": 780.0,
                    "check_p50_s": 39.9, "check_p95_s": 41.2, "check_p99_s": 41.2, "checks": 4,
                    "status_counts": {"test exited 0": 1, "helper checked": 1, "draft changed": 2},
                    "gpu": {"present": True, "name": "NVIDIA GeForce RTX 4060", "util_pct": 91.0, "mem_used_mb": 7480.0, "mem_total_mb": 8192.0, "temp_c": 71.0},
                    "ollama_loaded": [{"name": "qwen3.8:27b", "size_vram": 7400000000, "size": 17000000000}], "load": 3.4,
                    "sched": {"engine": "python (libdense_sched not installed)",
                              "remote_tokens": 58, "gpu_switches": 3, "lanes": {}},
                    "totals": {"steps_taken": 3, "rounds_total": 212, "proofs_checked": 1, "proofs_pushed": 0, "steps_released": 2}},
        "alerts": [{"id": 1, "time": now_iso(), "level": "alert", "text": "PROOF CHECKED: L-demo-42. Push it to " + HANDLE + "/pequalnp-proofs from the Controls plate, "
                                                                        "open the pull request, then mark it submitted. Saved L-demo-42.zip.",
                    "acknowledged": False, "kind": "proof_checked", "step": "L-demo-42"}],
        "relay": {"pending": {"id": "r000017", "model": "web-chat", "role": "verifier", "round": 4, "created": now_iso(), "prompt": prompt,
                              "answer_path": str(state / "relay" / "r000017.answer.txt")},
                  "history": [{"id": "r000016", "outcome": "answered", "time": now_iso()}], "directory": str(state / "relay")},
        "publish": {"branch": "L-demo-42", "commit": "", "pushed_at": "", "submitted_at": "", "zip": str(state / "archive" / "L-demo-42.zip"),
                    "pr_hint": "gh pr create --repo open-goat/pequalnp-proofs --head " + HANDLE + ":L-demo-42 --base main --title L-demo-42 --body ''",
                    "fork": HANDLE + "/pequalnp-proofs", "upstream": "open-goat/pequalnp-proofs"},
        "verification": {"time": now_iso(), "local": {"status": "candidate checked", "elapsed_s": 38.7}, "upstream": {"ran": True, "passed": True, "output": "ACCEPTED (check) L_demo_42"},
                         "verdicts": [{"model": "web-claude", "verdict": "pass", "notes": "exact statement, plain file, helper inside the namespace", "time": now_iso()}],
                         "accepted": True},
        "operator_note": "prefer helpers that the candidate can reuse; no native_decide anywhere",
        "browser": {"backend": "chromium", "cdp": "127.0.0.1:9222", "reachable": True, "processes": {"xephyr": True, "chromium": True}, "display": ":2",
                    "sites": ["chatgpt", "claude", "venice"], "last_error": "", "calls": 1, "directory": str(state / "browser"),
                    "last_probe": {"site": "claude", "url": "https://claude.ai/new", "logged_in": True, "composer": {"selector": "div.ProseMirror[contenteditable='true']", "index": 0, "count": 1},
                                   "send": "button[aria-label='Send message']", "busy": None, "reply": None, "time": now_iso(), "ok": True},
                    "session_prompts": 12,
                    "sessions": [{"agent": "web-venice", "site": "venice", "step": "L-demo-42", "label": "GLM 5",
                                  "count": 3, "limit": 12, "url": "https://venice.ai/chat/abc123", "started": now_iso(), "last": now_iso()}],
                    "models": {"claude": {"current": "Sonnet 5.5", "time": now_iso(), "models": ["Opus 5.5", "Sonnet 5.5", "Haiku 5.5"]},
                               "venice": {"current": "GLM 5", "time": now_iso(),
                                          "models": ["Venice Uncensored", "GLM 5", "Qwen 3.5 235B", "Llama 4 Maverick",
                                                     "Mistral Medium 3.2", "Venice Reasoning"]}}},
        "hub": {"repo": "bartowski/Qwen2.5-Coder-14B-Instruct-GGUF", "time": now_iso(), "projector": False, "files": [
            {"name": "hf.co/bartowski/Qwen2.5-Coder-14B-Instruct-GGUF:" + q, "file": "Qwen2.5-Coder-14B-Instruct-" + q + ".gguf", "quant": q,
             "id": "qwen2.5-coder-14b-instruct-" + q.lower(), "size": size, "pullable": True,
             "note": ("fits on the GPU (%.1f of 8.6 GB, before the context)" % (size / 1e9)) if size < 7.3e9 else
                     ("%.1f of the GPU's 8.6 GB leaves little room for the context: likely partly on the CPU" % (size / 1e9) if size < 8.59e9 else
                      "%.1f GB is more than the GPU's 8.6 GB: it runs partly on the CPU, slowly" % (size / 1e9))}
            for q, size in (("IQ3_M", 6.9e9), ("Q3_K_M", 7.3e9), ("IQ4_XS", 8.1e9), ("Q4_K_M", 9.0e9), ("Q5_K_M", 10.5e9), ("Q8_0", 15.7e9))]},
        "pulls": [{"name": "hf.co/bartowski/Qwen2.5-Coder-14B-Instruct-GGUF:IQ3_M", "status": "pulling 4f0c1b2a3d", "completed": 4.1e9,
                   "total": 6.9e9, "fraction": 4.1 / 6.9, "done": False, "error": "", "elapsed_s": 212.0}],
        "events": list(events.tail), "want_step": None, "setup": setup_block(first_run),
    }
    if first_run:
        # a new installation: no step, no proof, no alert yet
        snapshot.update({"mode": "idle", "running": False, "status": "setup needed: the Setup plate says what to do",
                         "acks": [], "queued": [], "step": None, "rounds": [], "rounds_total": 0, "selected": None,
                         "alerts": [], "publish": None, "verification": None, "relay": {"pending": None, "history": [],
                                                                                        "directory": str(state / "relay")},
                         "handle": "", "fork": "", "pulls": [], "hub": None})
        snapshot["metrics"]["totals"] = {"steps_taken": 0, "rounds_total": 0, "proofs_checked": 0, "proofs_pushed": 0, "steps_released": 0}
    Snapshot(state / "snapshot.json", VERSION).publish(snapshot)
    print(f"demo state written to {state}; time {time.strftime('%H:%M:%S')}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
