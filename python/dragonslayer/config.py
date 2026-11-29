"""Settings: config/dragonslayer.json and the model registry config/models.json.

Every setting has a default here, so a config file lists only what differs.
Paths are expanded (~) and made absolute. Missing or mistyped settings fail
loudly: a silent default for a path would send work to the wrong place.
"""

from __future__ import annotations

import copy
import json
import os
from pathlib import Path
from typing import Any, Dict, List


class ConfigError(Exception):
    pass


DEFAULTS: Dict[str, Any] = {
    # your GitHub login: the desk credits steps to it and the fork is
    # <handle>/pequalnp-proofs unless fork says otherwise. Empty until Setup.
    "handle": "",
    "fork": "",
    "upstream": "open-goat/pequalnp-proofs",
    "desk_url": "https://pequalnp.com/desk",
    "repo": "~/pequalnp-proofs",
    "state_dir": "~/.local/state/dense-dragonslayer",
    "models_file": "config/models.json",
    "operator_note": "",
    "lease": {
        "beat_interval_s": 600,
        "poll_interval_s": 180,
        "max_hours": 5.8,
        "hard": False,
        "request_gap_s": 5,
    },
    "round": {
        "executor_steps": 14,
        "planner_max_tokens": 1500,
        "executor_max_tokens": 6000,
        "verifier_max_tokens": 3000,
        "shell_timeout_s": 120,
        "python_timeout_s": 60,
        "lean_timeout_s": 600,
        "candidate_timeout_s": 1200,
        "max_output_bytes": 6000,
        "context_bytes": 24000,
        "sleep_after_failed_check_s": 20,
        "recent_rounds": 5,
        "pause_after_empty_rounds": 3,
    },
    "verify": {
        "required": 1,
        "run_upstream_checker": True,
        "node": "node",
        "verifier_timeout_s": 3600,
    },
    "publish": {
        "auto_push": False,
        "zip_dir": "archive",
        "commit_email": "",
        # the project clone (repo) before each new step: "ff" fast-forwards
        # it to upstream main when it is clean and has no commits of its own,
        # "check" only says how far behind it is, "off" leaves it alone
        "repo_sync": "ff",
        # after an update that changes Mathlib or the toolchain: lake exe cache get
        "cache_get": True,
    },
    "sandbox": {
        "landlock": "auto",
        "network": "none",
        "memory_mb": 4096,
        "cpu_s": 300,
        "file_mb": 64,
        "nproc": 4096,
        "ro_paths": ["~"],
    },
    "sched": {
        "libdense_sched": "auto",
        "library": "",
        "remote_calls_per_hour": 60,
        "gpu_switch_penalty": 3,
    },
    "alerts": {
        "notify_send": True,
        "tone": True,
    },
    "metrics": {
        "gpu_poll_s": 10,
        "snapshot_refresh_s": 2.0,
    },
    "ollama": {
        "base_url": "http://127.0.0.1:11434",
        "keep_alive": "30m",
    },
    "browser": {
        "backend": "chromium",
        "cdp_host": "127.0.0.1",
        "cdp_port": 9222,
        "chromium_binary": "",
        "chromium_args": [],
        "user_data_dir": "",
        "window_size": "1880,1020",
        "xephyr": True,
        "display": ":2",
        "xephyr_size": "1920x1080",
        "lightpanda_binary": "",
        "sites_file": "config/browser-sites.json",
        "reply_timeout_s": 900,
        "settle_s": 3,
        "stable_s": 6,
        "done_stable_s": 3,
        "idle_s": 180,
        "first_reply_s": 300,
        "poll_s": 2,
        "min_wait_s": 4,
        "start_timeout_s": 40,
        "cdp_timeout_s": 30,
        "close_pages": True,
        # prompts one web chat conversation takes before a new one is
        # started (per browser agent and step); 1 is a new chat every time.
        # A model entry's session_prompts overrides it.
        "session_prompts": 12,
        "keep_transcripts": True,
        "stop_browser_on_exit": False,
    },
}

PROVIDERS = ("ollama", "openai", "anthropic", "browser", "relay")
ROLES = ("planner", "executor", "verifier", "finalizer")

DEFAULT_MODELS: Dict[str, Any] = {
    "models": [
        {
            "id": "qwen3-27b",
            "provider": "ollama",
            "model": "qwen3.8:27b",
            "base_url": "http://127.0.0.1:11434",
            "roles": ["planner", "verifier", "executor"],
            "enabled": True,
            "priority": 10,
            "role_priority": {"verifier": 90, "executor": 30},
            "options": {"num_ctx": 16384, "temperature": 0.3},
            "think": False,
            "timeout_s": 3600,
            "cost": {},
            "note": "the coordinating local model: plans rounds; the last verifier and the second executor",
        },
        {
            "id": "coder-14b",
            "provider": "ollama",
            "model": "qwen2.5-coder:14b",
            "base_url": "http://127.0.0.1:11434",
            "roles": ["executor"],
            "enabled": True,
            "priority": 20,
            "options": {"num_ctx": 16384, "temperature": 0.2},
            "think": False,
            "timeout_s": 3600,
            "cost": {},
            "note": "writes the Python trials, Lean helpers and candidate edits",
        },
        {
            "id": "web-claude",
            "provider": "browser",
            "model": "claude.ai web chat",
            "site": "claude",
            "roles": ["verifier", "finalizer"],
            "enabled": False,
            "priority": 20,
            "timeout_s": 900,
            "cost": {},
            "note": "claude.ai driven in your signed-in browser; off until you enable it (read the site's terms first: docs/WEB-CHAT.md)",
        },
        {
            "id": "web-chatgpt",
            "provider": "browser",
            "model": "chatgpt.com web chat",
            "site": "chatgpt",
            "roles": ["verifier", "finalizer"],
            "enabled": False,
            "priority": 21,
            "timeout_s": 900,
            "cost": {},
            "note": "chatgpt.com driven in your signed-in browser; off until you enable it (read the site's terms first: docs/WEB-CHAT.md)",
        },
        {
            "id": "web-venice",
            "provider": "browser",
            "model": "venice.ai web chat",
            "site": "venice",
            "chat_model": "",
            "roles": ["verifier", "finalizer"],
            "enabled": False,
            "priority": 22,
            "timeout_s": 900,
            "cost": {},
            "note": "venice.ai driven in your signed-in browser; chat_model is picked in the page's menu; off until you enable it (read the site's terms first: docs/WEB-CHAT.md)",
        },
        {
            "id": "claude-api",
            "provider": "anthropic",
            "model": "claude-opus-5-5",
            "base_url": "https://api.anthropic.com",
            "api_key_env": "ANTHROPIC_API_KEY",
            "roles": ["verifier", "finalizer"],
            "enabled": False,
            "priority": 30,
            "timeout_s": 600,
            "cost": {"input_usd_per_mtok": 4.0, "output_usd_per_mtok": 20.0},
            "note": "Claude through the Anthropic API; set ANTHROPIC_API_KEY and enable",
        },
        {
            "id": "openai-api",
            "provider": "openai",
            "model": "gpt-5.4",
            "base_url": "https://api.openai.com/v1",
            "api_key_env": "OPENAI_API_KEY",
            "roles": ["verifier", "finalizer"],
            "enabled": False,
            "priority": 31,
            "timeout_s": 600,
            "cost": {},
            "note": "OpenAI through its API; set OPENAI_API_KEY, pick a model from Ask the endpoints, enable",
        },
        {
            "id": "venice-api",
            "provider": "openai",
            "model": "zai-org-glm-5",
            "base_url": "https://api.venice.ai/api/v1",
            "api_key_env": "VENICE_API_KEY",
            "roles": ["verifier", "finalizer"],
            "enabled": False,
            "priority": 32,
            "timeout_s": 600,
            "cost": {},
            "note": "venice.ai through its OpenAI-compatible API; set VENICE_API_KEY, confirm the id with Ask the API endpoints, enable",
        },
        {
            "id": "web-chat",
            "provider": "relay",
            "model": "any web chat, by hand",
            "roles": ["verifier", "finalizer"],
            "enabled": False,
            "priority": 40,
            "timeout_s": 3600,
            "cost": {},
            "note": "a prompt you paste into a web chat yourself; the answer comes back through the Relay plate",
        },
    ]
}


def _merge(base: Dict[str, Any], over: Dict[str, Any], path: str = "") -> Dict[str, Any]:
    out = copy.deepcopy(base)
    for key, value in over.items():
        if key.startswith("_"):
            continue
        if key not in base:
            raise ConfigError(f"unknown setting {path}{key}")
        if isinstance(base[key], dict):
            if not isinstance(value, dict):
                raise ConfigError(f"setting {path}{key} must be an object")
            out[key] = _merge(base[key], value, path + key + ".")
        else:
            if isinstance(base[key], bool) and not isinstance(value, bool):
                raise ConfigError(f"setting {path}{key} must be true or false")
            if isinstance(base[key], (int, float)) and not isinstance(base[key], bool):
                if not isinstance(value, (int, float)) or isinstance(value, bool):
                    raise ConfigError(f"setting {path}{key} must be a number")
            if isinstance(base[key], str) and not isinstance(value, str):
                raise ConfigError(f"setting {path}{key} must be a string")
            out[key] = value
    return out


def expand(path: str, relative_to: Path) -> str:
    p = Path(os.path.expanduser(path))
    if not p.is_absolute():
        p = relative_to / p
    return str(p)


def read_settings(path: str) -> Dict[str, Any]:
    """The settings file as written (only what differs from the defaults)."""
    try:
        with open(path, "r", encoding="utf-8") as stream:
            data = json.load(stream)
    except FileNotFoundError:
        return {}
    except (OSError, ValueError) as exc:
        raise ConfigError(f"cannot read {path}: {exc}") from None
    if not isinstance(data, dict):
        raise ConfigError(f"{path} must hold one JSON object")
    return data


def check_handle(handle: str) -> str:
    handle = handle.strip()
    if handle and (len(handle) > 39 or handle.startswith("-") or any(not (c.isalnum() or c == "-") for c in handle)):
        raise ConfigError("handle must be a GitHub login (letters, digits and hyphens)")
    return handle


def load(path: str | None, relative_to: Path | None = None) -> Dict[str, Any]:
    """Loads the settings file (or the defaults when path is None)."""
    base = relative_to or Path.cwd()
    data: Dict[str, Any] = {}
    if path is not None:
        try:
            with open(path, "r", encoding="utf-8") as stream:
                data = json.load(stream)
        except FileNotFoundError:
            raise ConfigError(f"{path} does not exist: run bash scripts/ensure-config.sh (it writes config/dragonslayer.json "
                              f"and config/models.json from the examples; --from DIR copies them from another tree)") from None
        except OSError as exc:
            raise ConfigError(f"cannot read {path}: {exc}") from None
        except ValueError as exc:
            raise ConfigError(f"{path} is not JSON: {exc}") from None
        if not isinstance(data, dict):
            raise ConfigError(f"{path} must hold one JSON object")
        base = Path(path).resolve().parent.parent if Path(path).resolve().parent.name == "config" else Path(path).resolve().parent
    cfg = _merge(DEFAULTS, data)
    for key in ("repo", "state_dir", "models_file"):
        cfg[key] = expand(cfg[key], base)
    if cfg["sched"]["library"]:
        cfg["sched"]["library"] = expand(cfg["sched"]["library"], base)
    # an empty handle is allowed: the worker starts, and Setup asks for it
    # before the first step
    cfg["handle"] = check_handle(cfg["handle"])
    if not cfg["fork"] and cfg["handle"]:
        cfg["fork"] = f"{cfg['handle']}/pequalnp-proofs"
    if cfg["fork"] and cfg["fork"].count("/") != 1:
        raise ConfigError("fork must be owner/repository")
    return cfg


# What Setup (the canvas's Setup plate, command config_set) may change:
# key (dotted), label, kind (text, bool, int, choice), choices, help, and
# when a change takes effect (now, the next step, or a restart).
SETUP_FIELDS: List[Dict[str, Any]] = [
    {"key": "handle", "label": "GitHub handle", "kind": "text", "group": "You",
     "help": "your GitHub login; the desk credits your steps to it", "applies": "next step"},
    {"key": "publish.commit_email", "label": "commit email", "kind": "text", "group": "You",
     "help": "your GitHub noreply address (ID+login@users.noreply.github.com) for the commits the worker makes", "applies": "now"},
    {"key": "fork", "label": "fork", "kind": "text", "group": "You",
     "help": "where the worker pushes; empty means <handle>/pequalnp-proofs", "applies": "next step"},
    {"key": "repo", "label": "project clone", "kind": "text", "group": "The project",
     "help": "your clone of open-goat/pequalnp-proofs (the Lean project and its Mathlib cache)", "applies": "next step"},
    {"key": "publish.repo_sync", "label": "update the clone", "kind": "choice", "choices": ["ff", "check", "off"], "group": "The project",
     "help": "before each step: ff fast-forwards it to upstream main when that is safe, check only reports", "applies": "next step"},
    {"key": "publish.cache_get", "label": "fetch the Mathlib cache", "kind": "bool", "group": "The project",
     "help": "after an update that changes Mathlib or the toolchain", "applies": "next step"},
    {"key": "publish.auto_push", "label": "push a checked proof", "kind": "bool", "group": "The project",
     "help": "push to your fork on its own once a proof is checked (off: you press Push); never opens the pull request", "applies": "now"},
    {"key": "lease.hard", "label": "ask for hard steps", "kind": "bool", "group": "Work",
     "help": "ask the desk for the harder open steps", "applies": "next step"},
    {"key": "round.pause_after_empty_rounds", "label": "pause after empty rounds", "kind": "int", "min": 0, "max": 50, "group": "Work",
     "help": "rounds in a row that leave no file before the worker pauses (0: never)", "applies": "now"},
    {"key": "verify.required", "label": "verifiers that must pass", "kind": "int", "min": 1, "max": 5, "group": "Work",
     "help": "independent verifier models that must say pass before a proof counts as checked", "applies": "now"},
    {"key": "ollama.base_url", "label": "Ollama", "kind": "text", "group": "Models",
     "help": "the Ollama server for local models (and for models added from it)", "applies": "now"},
    {"key": "browser.backend", "label": "browser", "kind": "choice", "choices": ["chromium", "lightpanda", "attach"], "group": "Models",
     "help": "for the web chat agents: Chromium in a Xephyr window, Lightpanda, or a browser you started with --remote-debugging-port",
     "applies": "restart"},
    {"key": "browser.session_prompts", "label": "prompts per web chat", "kind": "int", "min": 1, "max": 200, "group": "Models",
     "help": "prompts one web chat conversation takes before a new one starts", "applies": "now"},
    {"key": "alerts.notify_send", "label": "desktop notifications", "kind": "bool", "group": "Alerts",
     "help": "notify-send when a proof is checked", "applies": "now"},
    {"key": "alerts.tone", "label": "alert tone", "kind": "bool", "group": "Alerts",
     "help": "the canvas beeps on an alert", "applies": "now"},
]


def setting(cfg: Dict[str, Any], key: str) -> Any:
    node: Any = cfg
    for part in key.split("."):
        node = node[part]
    return node


def update_settings(path: str, values: Dict[str, Any]) -> Dict[str, Any]:
    """Writes values (dotted Setup keys) into the settings file, keeping
    everything else it holds; refuses the whole change if any value is
    wrong. Returns the new settings, loaded."""
    fields = {f["key"]: f for f in SETUP_FIELDS}
    data = read_settings(path)
    for key, value in values.items():
        field = fields.get(key)
        if field is None:
            raise ConfigError(f"{key} is not a Setup setting")
        kind = field["kind"]
        if kind == "bool" and not isinstance(value, bool):
            raise ConfigError(f"{field['label']}: true or false")
        if kind == "int":
            if isinstance(value, str) and value.strip().lstrip("-").isdigit():
                value = int(value)
            if not isinstance(value, int) or isinstance(value, bool) or not field.get("min", 0) <= value <= field.get("max", 10**9):
                raise ConfigError(f"{field['label']}: a number from {field.get('min', 0)} to {field.get('max', 10**9)}")
        if kind in ("text", "choice"):
            if not isinstance(value, str):
                raise ConfigError(f"{field['label']}: text")
            value = value.strip()
            if kind == "choice" and value not in field["choices"]:
                raise ConfigError(f"{field['label']}: one of {', '.join(field['choices'])}")
        if key == "handle":
            value = check_handle(value)
        if key == "publish.commit_email" and value and not value.endswith("@users.noreply.github.com"):
            raise ConfigError("commit email: your GitHub noreply address, ending in @users.noreply.github.com")
        if key == "ollama.base_url" and not (value.startswith("http://") or value.startswith("https://")):
            raise ConfigError("Ollama: an http:// or https:// address")
        node = data
        parts = key.split(".")
        for part in parts[:-1]:
            child = node.get(part)
            if not isinstance(child, dict):
                child = {}
                node[part] = child
            node = child
        node[parts[-1]] = value
    # the whole file must still load before anything is written
    tmp = Path(path).with_name(Path(path).name + ".check")
    try:
        with open(tmp, "w", encoding="utf-8") as stream:
            json.dump(data, stream, indent=2)
        cfg = load(str(tmp))
    finally:
        try:
            tmp.unlink()
        except OSError:
            pass
    text = json.dumps(data, indent=2) + "\n"
    part = Path(path).with_name(Path(path).name + ".part")
    with open(part, "w", encoding="utf-8") as stream:
        stream.write(text)
        stream.flush()
        os.fsync(stream.fileno())
    os.replace(part, path)
    return cfg


def check_model(entry: Dict[str, Any]) -> Dict[str, Any]:
    """Validates one registry entry and fills its defaults."""
    if not isinstance(entry, dict):
        raise ConfigError("a model entry must be an object")
    model = dict(entry)
    for key in ("id", "provider", "model"):
        if not isinstance(model.get(key), str) or not model[key].strip():
            raise ConfigError(f"model entry needs a string {key}")
    if any(c for c in model["id"] if not (c.isalnum() or c in "-_.")):
        raise ConfigError(f"model id {model['id']!r} may hold letters, digits, - _ and .")
    if model["provider"] not in PROVIDERS:
        raise ConfigError(f"model {model['id']}: provider must be one of {PROVIDERS}")
    roles = model.get("roles", [])
    if not isinstance(roles, list) or any(r not in ROLES for r in roles):
        raise ConfigError(f"model {model['id']}: roles must be a list from {ROLES}")
    model["roles"] = list(roles)
    model.setdefault("base_url", "")
    model.setdefault("api_key_env", "")
    model.setdefault("enabled", True)
    model.setdefault("priority", 50)
    model.setdefault("role_priority", {})
    model.setdefault("options", {})
    model.setdefault("think", False)
    model.setdefault("timeout_s", 3600)
    model.setdefault("cost", {})
    model.setdefault("note", "")
    model.setdefault("site", "")
    model.setdefault("chat_model", "")
    if "session_prompts" in model and (not isinstance(model["session_prompts"], int) or isinstance(model["session_prompts"], bool)
                                       or not 0 <= model["session_prompts"] <= 200):
        raise ConfigError(f"model {model['id']}: session_prompts must be 0 (the browser's default) to 200")
    if not isinstance(model["chat_model"], str):
        raise ConfigError(f"model {model['id']}: chat_model must be the model's label in the chat page")
    if model["provider"] == "browser" and not isinstance(model["site"], str) or (model["provider"] == "browser" and not model["site"]):
        raise ConfigError(f"model {model['id']}: a browser model needs a site (claude, chatgpt, venice, or one from browser-sites.json)")
    if not isinstance(model["enabled"], bool):
        raise ConfigError(f"model {model['id']}: enabled must be true or false")
    if not isinstance(model["priority"], int):
        raise ConfigError(f"model {model['id']}: priority must be a whole number")
    if not isinstance(model["options"], dict) or not isinstance(model["cost"], dict):
        raise ConfigError(f"model {model['id']}: options and cost must be objects")
    if not isinstance(model["role_priority"], dict) or any(k not in ROLES or not isinstance(v, int) for k, v in model["role_priority"].items()):
        raise ConfigError(f"model {model['id']}: role_priority must map roles to whole numbers")
    if model["provider"] in ("ollama", "openai", "anthropic") and not model["base_url"]:
        raise ConfigError(f"model {model['id']}: {model['provider']} needs a base_url")
    return model


def load_models(path: str) -> List[Dict[str, Any]]:
    if not os.path.exists(path):
        return [check_model(m) for m in DEFAULT_MODELS["models"]]
    try:
        with open(path, "r", encoding="utf-8") as stream:
            data = json.load(stream)
    except OSError as exc:
        raise ConfigError(f"cannot read {path}: {exc}") from None
    except ValueError as exc:
        raise ConfigError(f"{path} is not JSON: {exc}") from None
    if not isinstance(data, dict) or not isinstance(data.get("models"), list):
        raise ConfigError(f"{path} must hold {{\"models\": [...]}}")
    models = [check_model(m) for m in data["models"]]
    ids = [m["id"] for m in models]
    if len(ids) != len(set(ids)):
        raise ConfigError(f"{path}: model ids must be unique")
    return models


def save_models(path: str, models: List[Dict[str, Any]]) -> None:
    from dragonslayer.state import atomic_json  # local import: state imports nothing from here

    atomic_json(Path(path), {"models": models})
