"""dragonslayer: the command line.

    python3 -m dragonslayer run [--config FILE]        run the worker (foreground)
    python3 -m dragonslayer status [--config FILE]     print the snapshot's headline
    python3 -m dragonslayer cmd NAME [KEY=VALUE ...]   send a command (run, pause, stop, take_step hard=1,
                                                       release reason=other, push, mark_submitted, zip, ...)
    python3 -m dragonslayer models [--config FILE]     list the model registry
    python3 -m dragonslayer precheck FILE [--step ID]  the plain-file rules on a Lean file
    python3 -m dragonslayer relay answer ID FILE       answer a pending web chat relay request
    python3 -m dragonslayer browser open               start the browser (through the worker) to sign in to the web chats
    python3 -m dragonslayer browser probe SITE         ask the worker to open SITE (claude, chatgpt, venice) and report what it finds
    python3 -m dragonslayer browser try SITE TEXT      drive the browser directly (no worker needed) and print the reply;
                                                       --model LABEL selects the chat model in the page first
    python3 -m dragonslayer browser status             the browser's state from the snapshot
    python3 -m dragonslayer hf REPO                    the GGUF quantizations of a Hugging Face repository (user/repo or
                                                       its URL), with the Ollama name and the id each would get
    python3 -m dragonslayer pull NAME [--id ID] [--roles executor,verifier] [--ctx 16384]
                                                       ask the worker to pull NAME into Ollama (hf.co/user/repo:Q4_K_M
                                                       or a library name such as qwen2.5-coder:14b) and register it
    python3 -m dragonslayer selftest                   sandbox and scheduler self-tests
"""

from __future__ import annotations

import json
import os
import sys
from pathlib import Path
from typing import Any, Dict, List

from dragonslayer import VERSION, config as cfgmod, lean
from dragonslayer.state import Commands, read_json


def _config_path(args: List[str]) -> str | None:
    if "--config" in args:
        index = args.index("--config")
        if index + 1 >= len(args):
            raise SystemExit("--config needs a file")
        path = args[index + 1]
        del args[index:index + 2]
        return path
    for candidate in ("config/dragonslayer.json", os.path.expanduser("~/.config/dense-dragonslayer/dragonslayer.json")):
        if os.path.isfile(candidate):
            return candidate
    return None


def _value(text: str) -> Any:
    if text in ("1", "true", "yes", "on"):
        return True
    if text in ("0", "false", "no", "off"):
        return False
    try:
        return int(text)
    except ValueError:
        pass
    if text.startswith("[") or text.startswith("{"):
        try:
            return json.loads(text)
        except ValueError:
            pass
    return text


def main(argv: List[str]) -> int:
    args = list(argv)
    if not args or args[0] in ("-h", "--help", "help"):
        print(__doc__)
        return 0
    if args[0] == "--version":
        print(f"dense-dragonslayer {VERSION}")
        return 0
    command = args.pop(0)
    try:
        if command == "selftest":
            from dragonslayer import sandbox, sched

            box = sandbox.Sandbox(cfgmod.DEFAULTS["sandbox"])
            print("sandbox:", json.dumps(box.describe()))
            problems = sched.self_test(sched.PythonSched())
            print("scheduler (python):", "ok" if not problems else "; ".join(problems))
            path = sched.find_library()
            if path:
                problems = sched.self_test(sched.NativeSched(path))
                print(f"scheduler (libdense_sched {path}):", "ok" if not problems else "; ".join(problems))
            else:
                print("scheduler (libdense_sched): no library found; the python fallback is used")
            return 0
        config_file = _config_path(args)
        cfg = cfgmod.load(config_file)
        if command == "run":
            from dragonslayer.daemon import Daemon

            return Daemon(cfg, config_path=config_file or "config/dragonslayer.json").run()
        if command == "status":
            snap = read_json(Path(cfg["state_dir"]) / "snapshot.json", None)
            if not snap:
                print("no snapshot yet (is the worker running?)")
                return 1
            step = snap.get("step") or {}
            print(f"{snap.get('time')} gen {snap.get('generation')} mode {snap.get('mode')} running {snap.get('running')}")
            print(f"status: {snap.get('status')}")
            if snap.get("activity"):
                print(f"activity: {snap.get('activity')}")
            if step:
                print(f"step {step.get('id')} ({step.get('state')}): rounds {step.get('rounds')}, lease {step.get('lease_seconds_left')} s left")
            for r in (snap.get("rounds") or [])[-5:]:
                print(f"  round {r.get('number')} {r.get('mode')}: {r.get('status')}")
            for a in snap.get("alerts") or []:
                if not a.get("acknowledged"):
                    print(f"ALERT {a.get('time')}: {a.get('text')}")
            return 0
        if command == "cmd":
            if not args:
                raise SystemExit("cmd needs a command name")
            payload: Dict[str, Any] = {"cmd": args.pop(0)}
            for item in args:
                if "=" not in item:
                    raise SystemExit(f"expected KEY=VALUE, got {item}")
                key, value = item.split("=", 1)
                payload[key] = _value(value)
            path = Commands(Path(cfg["state_dir"]) / "commands").write(payload)
            print(f"queued {payload['cmd']} as {path.name}")
            return 0
        if command == "hf":
            from dragonslayer import hub

            if not args or args[0].startswith("--"):
                raise SystemExit("hf needs a repository, for example bartowski/Qwen2.5-Coder-14B-Instruct-GGUF")
            repo, _ = hub.parse_repo(args[0])
            listing = hub.list_files(repo)
            for f in listing["files"]:
                print(f"{f['quant'] or '?':10} {f['size'] / 1e9:6.1f} GB  {f['name']:70} id {f['id']}" + (f"  ({f['note']})" if f["note"] else ""))
            print("pull one: python3 -m dragonslayer pull NAME [--roles executor] [--ctx 16384]  (or Pull in the canvas: agents, Local models)")
            return 0
        if command == "pull":
            if not args or args[0].startswith("--"):
                raise SystemExit("pull needs a model name, for example hf.co/bartowski/Qwen2.5-Coder-14B-Instruct-GGUF:Q4_K_M")
            payload = {"cmd": "ollama_pull", "name": args[0]}
            for flag, key in (("--id", "id"), ("--roles", "roles"), ("--ctx", "num_ctx")):
                if flag in args:
                    payload[key] = args[args.index(flag) + 1]
            path = Commands(Path(cfg["state_dir"]) / "commands").write(payload)
            print(f"queued the pull of {args[0]} as {path.name}; the worker's log and the canvas (agents, Local models) show its progress")
            return 0
        if command == "models":
            for m in cfgmod.load_models(cfg["models_file"]):
                print(f"{m['id']:16} {m['provider']:10} {m['model']:40} {'on ' if m['enabled'] else 'off'} {','.join(m['roles'])}")
            return 0
        if command == "precheck":
            if not args:
                raise SystemExit("precheck needs a file")
            source = Path(args[0]).read_text(encoding="utf-8", errors="replace")
            gap = None
            if "--step" in args:
                step_id = args[args.index("--step") + 1]
                snap = read_json(Path(cfg["state_dir"]) / "snapshot.json", {}) or {}
                step = snap.get("step") or {}
                if step.get("id") == step_id:
                    gap = {"id": step_id, "module": step["module"], "file": step["file"], "statement": step["statement"],
                           "imports": step.get("imports", [])}
                else:
                    raise SystemExit(f"the snapshot does not hold step {step_id}")
            problems = lean.precheck(source, gap, helper=gap is None)
            for p in problems:
                print(repr(p))
            print("refused" if lean.refused(problems) else "passes the plain-file rules" + (" (helper mode)" if gap is None else ""))
            return 1 if lean.refused(problems) else 0
        if command == "relay":
            if len(args) < 3 or args[0] != "answer":
                raise SystemExit("relay answer ID FILE")
            text = Path(args[2]).read_text(encoding="utf-8", errors="replace")
            Commands(Path(cfg["state_dir"]) / "commands").write({"cmd": "relay_answer", "id": args[1], "text": text})
            print(f"queued the answer for {args[1]}")
            return 0
        if command == "browser":
            if not args:
                raise SystemExit("browser open | probe SITE | try SITE TEXT | status")
            sub = args.pop(0)
            commands = Commands(Path(cfg["state_dir"]) / "commands")
            if sub == "open":
                commands.write({"cmd": "browser_open"})
                print("queued browser_open; sign in to the web chats in the browser window, then: browser probe claude")
                return 0
            if sub == "probe":
                site = args[0] if args else "claude"
                probe_cmd: Dict[str, Any] = {"cmd": "browser_probe", "site": site}
                if "--model" in args and args.index("--model") + 1 < len(args):
                    probe_cmd["chat_model"] = args[args.index("--model") + 1]
                commands.write(probe_cmd)
                print(f"queued browser_probe {site}; the result is in the events and the snapshot's browser.last_probe")
                return 0
            if sub == "try":
                from dragonslayer.browser import BrowserChat, BrowserError

                label = ""
                if "--model" in args:
                    index = args.index("--model")
                    if index + 1 >= len(args):
                        raise SystemExit("--model needs the model's label as the page shows it")
                    label = args[index + 1]
                    del args[index:index + 2]
                if len(args) < 2:
                    raise SystemExit("browser try SITE TEXT [--model LABEL]")
                chat = BrowserChat(cfg["browser"], Path(cfg["state_dir"]), lambda text, level="info": print(f"[{level}] {text}"),
                                   cfg["browser"].get("sites_file", ""))
                try:
                    print(chat.ask(args[0], " ".join(args[1:]), float(cfg["browser"]["reply_timeout_s"]), lambda: False, chat_model=label))
                except BrowserError as exc:
                    print(f"browser: {exc}", file=sys.stderr)
                    return 1
                finally:
                    chat.close()
                return 0
            if sub == "status":
                snap = read_json(Path(cfg["state_dir"]) / "snapshot.json", None) or {}
                print(json.dumps(snap.get("browser", {}), indent=1))
                return 0
            raise SystemExit(f"unknown browser subcommand {sub}")
        raise SystemExit(f"unknown command {command}; try --help")
    except cfgmod.ConfigError as exc:
        print(f"dragonslayer: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
