"""Setup: what a new installation needs, checked, with the fix for each.

The canvas's Setup plate shows these checks and the Setup settings
(config.SETUP_FIELDS); its buttons run the actions here. Each check is
{id, label, state, text, fix, action}: state ok, warn (works, with a
limit) or bad (the worker cannot take a step); fix says what to do in
words or as a command; action, when set, is the Setup button that does
it. Nothing here pushes, forks or clones on its own: every action is a
button the operator presses.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import time
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Tuple

Runner = Callable[..., subprocess.CompletedProcess]
which = shutil.which  # replaced by the tests
UPSTREAM_URL = "https://github.com/{upstream}.git"


def _run(runner: Runner, argv: List[str], cwd: Optional[str] = None, timeout: float = 60) -> Tuple[int, str]:
    env = dict(os.environ, GIT_TERMINAL_PROMPT="0", GH_PROMPT_DISABLED="1")
    try:
        proc = runner(argv, cwd=cwd, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout,
                      stdin=subprocess.DEVNULL, env=env)
    except subprocess.TimeoutExpired:
        return 124, f"{argv[0]} gave no answer within {timeout:.0f} s"
    except OSError as exc:
        return 127, str(exc)
    return proc.returncode, (proc.stdout or "").strip()


def check(name: str, label: str, state: str, text: str, fix: str = "", action: str = "") -> Dict[str, Any]:
    return {"id": name, "label": label, "state": state, "text": text[:400], "fix": fix[:400], "action": action}


def mathlib_cached(repo: Path) -> bool:
    """Whether the project's Mathlib has its prebuilt files (lake exe cache get)."""
    build = repo / "lean" / ".lake" / "packages" / "mathlib" / ".lake" / "build" / "lib"
    try:
        return build.is_dir() and any(build.iterdir())
    except OSError:
        return False


def run_checks(cfg: Dict[str, Any], tools: Any, registry: Any, sandbox: Any, browser: Any,
               runner: Runner = subprocess.run) -> Dict[str, Any]:
    """Every check, in the order Setup shows them."""
    out: List[Dict[str, Any]] = []
    repo = Path(cfg["repo"])
    handle = cfg.get("handle", "")
    gh = which("gh") is not None
    # you
    if handle:
        out.append(check("handle", "GitHub handle", "ok", f"steps are credited to {handle}; the fork is {cfg['fork']}"))
    else:
        out.append(check("handle", "GitHub handle", "bad", "not set: the desk needs it to hand out a step",
                         "type it above, or Fill from the GitHub CLI", "setup_identity" if gh else ""))
    email = cfg["publish"].get("commit_email", "")
    if email.endswith("@users.noreply.github.com"):
        out.append(check("email", "commit email", "ok", email))
    else:
        code, git_email = _run(runner, ["git", "config", "--global", "user.email"])
        if code == 0 and git_email.endswith("@users.noreply.github.com"):
            out.append(check("email", "commit email", "ok", f"{git_email} (from git config)"))
        else:
            out.append(check("email", "commit email", "warn", "no GitHub noreply address: a push is refused until one is set",
                             "Fill from the GitHub CLI, or type ID+login@users.noreply.github.com (GitHub, Settings, Emails)",
                             "setup_identity" if gh else ""))
    if not gh:
        out.append(check("gh", "GitHub CLI", "warn", "gh is not installed: pushing and the fork check need it",
                         "install gh (https://cli.github.com), then gh auth login and gh auth setup-git"))
    else:
        code, text = _run(runner, ["gh", "auth", "status"], timeout=30)
        if code == 0:
            out.append(check("gh", "GitHub CLI", "ok", "signed in"))
        else:
            out.append(check("gh", "GitHub CLI", "warn", "not signed in: " + text.splitlines()[-1][:200] if text else "not signed in",
                             "gh auth login, then gh auth setup-git"))
        if cfg.get("fork"):
            code, text = _run(runner, ["gh", "api", f"repos/{cfg['fork']}", "--jq", ".fork, .parent.full_name"], timeout=30)
            lines = text.splitlines()
            if code == 0 and lines[:1] == ["true"] and lines[1:2] == [cfg["upstream"]]:
                out.append(check("fork", "fork on GitHub", "ok", f"{cfg['fork']} is a fork of {cfg['upstream']}"))
            elif code == 0:
                out.append(check("fork", "fork on GitHub", "warn", f"{cfg['fork']} exists but is not a fork of {cfg['upstream']}",
                                 "set fork above to your fork of the project"))
            else:
                out.append(check("fork", "fork on GitHub", "warn", f"{cfg['fork']} was not found: a checked proof cannot be pushed",
                                 f"Create the fork (gh repo fork {cfg['upstream']} --clone=false)", "setup_fork"))
    # the project
    lean_dir = repo / "lean"
    if not repo.exists() or (repo.is_dir() and not any(repo.iterdir())):
        out.append(check("clone", "project clone", "bad", f"{repo} does not exist yet",
                         f"Clone the project (git clone {UPSTREAM_URL.format(upstream=cfg['upstream'])} {repo})", "setup_clone"))
    elif not (lean_dir / "lean-toolchain").is_file():
        out.append(check("clone", "project clone", "bad", f"{repo} is not a clone of {cfg['upstream']} (no lean/lean-toolchain)",
                         "set project clone above to your clone, or to an empty folder and Clone the project"))
    else:
        code, head = _run(runner, ["git", "rev-parse", "--short", "HEAD"], cwd=str(repo))
        out.append(check("clone", "project clone", "ok", f"{repo} at {head if code == 0 else '?'}"))
    ok, detail = tools.available()
    if ok:
        out.append(check("lean", "Lean (elan, lake)", "ok", f"{tools.lake}: {detail}"))
    else:
        out.append(check("lean", "Lean (elan, lake)", "bad", detail,
                         "curl -sSf https://raw.githubusercontent.com/leanprover/elan/master/elan-init.sh | sh -s -- -y --default-toolchain none"))
    if (lean_dir / "lean-toolchain").is_file():
        if mathlib_cached(repo):
            out.append(check("mathlib", "Mathlib cache", "ok", "the prebuilt Mathlib files are there"))
        else:
            out.append(check("mathlib", "Mathlib cache", "warn", "not fetched: the first check would build Mathlib for hours",
                             f"Fetch the Mathlib cache (cd {lean_dir} && lake exe cache get)", "setup_cache"))
    node = which(cfg["verify"]["node"])
    if node:
        out.append(check("node", "Node.js", "ok", f"{node}: the project's own checker runs before a proof counts"))
    else:
        out.append(check("node", "Node.js", "warn", "not found: the project's checker (check-lean.mjs) is skipped",
                         "install Node.js 20 or later"))
    # models
    roles = {r: [m["id"] for m in registry.for_role(r)] for r in ("planner", "executor", "verifier")}
    missing = [r for r, ids in roles.items() if not ids]
    if missing:
        out.append(check("models", "models", "bad", f"no model is enabled and available for {', '.join(missing)}",
                         "agents plate: enable a model for that role, or pull one in Local models"))
    else:
        out.append(check("models", "models", "ok", "; ".join(f"{r}: {', '.join(ids[:3])}" for r, ids in roles.items())))
    loaded = getattr(registry, "ollama_tags", None)
    if any(m["provider"] == "ollama" and m["enabled"] for m in registry.models):
        avail = [m for m in registry.snapshot() if m["provider"] == "ollama" and m["enabled"]]
        if avail and not any(m["available"] for m in avail):
            out.append(check("ollama", "Ollama", "warn", f"no enabled Ollama model is available at {cfg['ollama']['base_url']}: {avail[0]['why']}",
                             "install Ollama (https://ollama.com), start it, and pull the models (agents plate, Local models)"))
        else:
            out.append(check("ollama", "Ollama", "ok", f"{cfg['ollama']['base_url']}" + (f", {len(loaded)} models" if loaded else "")))
    # containment
    box = sandbox.describe()
    if box["landlock"] == "on" and box["network"] == "none":
        out.append(check("sandbox", "sandbox", "ok", f"Landlock ABI {box['landlock_abi']}, no network, "
                         f"read-only {', '.join(box['ro_home']) or 'nothing'}, PID namespace {'on' if box.get('pid_namespace') else 'off'}"))
    else:
        out.append(check("sandbox", "sandbox", "warn", f"Landlock {box['landlock']}, network {box['network']}: model commands run with fewer limits",
                         "a Linux 5.13+ kernel with Landlock, and unprivileged user namespaces allowed (docs/CONFINE.md)"))
    # the web chats, when any is on
    web = [m for m in registry.models if m["provider"] == "browser" and m["enabled"]]
    if web:
        st = browser.status()
        if st.get("reachable"):
            out.append(check("browser", "browser", "ok", f"{st.get('backend')} at {st.get('cdp')} for {', '.join(m['id'] for m in web)}"))
        else:
            out.append(check("browser", "browser", "warn", f"{', '.join(m['id'] for m in web)} on, but no browser at {st.get('cdp')}",
                             "agents plate, Web chats: Open browser, and sign in to each site once"))
    ready = not any(c["state"] == "bad" for c in out)
    return {"checks": out, "ready": ready, "time": time.strftime("%Y-%m-%dT%H:%M:%S")}


def github_identity(runner: Runner = subprocess.run) -> Tuple[str, str]:
    """(login, noreply address) of the account gh is signed in to."""
    code, text = _run(runner, ["gh", "api", "user", "--jq", ".login, .id"], timeout=30)
    lines = text.splitlines()
    if code != 0 or len(lines) < 2 or not lines[1].isdigit():
        raise RuntimeError(f"gh api user failed: {text[-300:] or code} (gh auth login first)")
    login = lines[0].strip()
    if not login or len(login) > 39 or login.startswith("-") or any(not (c.isalnum() or c == "-") for c in login):
        raise RuntimeError(f"gh api user gave no GitHub login: {text[-300:]} (gh auth login first)")
    return login, f"{lines[1].strip()}+{login}@users.noreply.github.com"


def create_fork(upstream: str, runner: Runner = subprocess.run) -> str:
    code, text = _run(runner, ["gh", "repo", "fork", upstream, "--clone=false", "--remote=false"], timeout=120)
    if code != 0:
        raise RuntimeError(f"gh repo fork failed: {text[-300:]}")
    return text[-300:] or "forked"


def clone_project(upstream: str, repo: Path, runner: Runner = subprocess.run) -> str:
    """git clone of the project into an empty or missing folder."""
    if repo.exists() and (not repo.is_dir() or any(repo.iterdir())):
        raise RuntimeError(f"{repo} exists and is not empty: set project clone to an empty folder, or to your existing clone")
    repo.parent.mkdir(parents=True, exist_ok=True)
    code, text = _run(runner, ["git", "clone", "--quiet", UPSTREAM_URL.format(upstream=upstream), str(repo)], timeout=1800)
    if code != 0:
        raise RuntimeError(f"git clone failed: {text[-300:]}")
    return f"cloned {upstream} into {repo}"
