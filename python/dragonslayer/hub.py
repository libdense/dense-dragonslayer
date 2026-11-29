"""Local models from Hugging Face, through Ollama.

Ollama pulls a GGUF model straight from a Hugging Face repository by the
name hf.co/<user>/<repo>:<quant> (for example
hf.co/bartowski/Qwen2.5-Coder-14B-Instruct-GGUF:Q4_K_M). This module lists
the GGUF files of a repository (the quantizations it offers, with their
sizes), names the Ollama model for one, derives a registry id, and runs
the pull, reporting its progress. Plain Ollama library names
(qwen2.5-coder:14b) pull the same way.
"""
from __future__ import annotations

import json
import os
import re
import time
from typing import Any, Callable, Dict, List, Optional, Tuple
from urllib import error, parse, request

HF_TREE = "https://huggingface.co/api/models/{repo}/tree/main?recursive=true"
REPO = re.compile(r"^[A-Za-z0-9][A-Za-z0-9_.-]*/[A-Za-z0-9][A-Za-z0-9_.-]*$")
QUANT = re.compile(r"(?i)(?<![A-Za-z0-9])((?:UD-)?(?:IQ[0-9]_[A-Z0-9_]+|Q[0-9]_[A-Z0-9_]+|Q[0-9]+|BF16|F16|F32))(?=[-.]|$)")
SPLIT = re.compile(r"-([0-9]{5})-of-([0-9]{5})$")
OLLAMA_NAME = re.compile(r"^[A-Za-z0-9][A-Za-z0-9_.:/-]{0,199}$")
MAX_LIST_BYTES = 4 * 1024 * 1024


class HubError(Exception):
    pass


def parse_repo(text: str) -> Tuple[str, str]:
    """A repository from what a person pastes: user/repo, a huggingface.co
    or hf.co URL (any page of it), or an Ollama name hf.co/user/repo:quant.
    Returns (repo, quant), quant empty when none was given."""
    t = (text or "").strip()
    quant = ""
    t = re.sub(r"^(?:https?://)?(?:www\.)?(?:huggingface\.co|hf\.co)/", "", t)
    if ":" in t:
        t, quant = t.split(":", 1)
    parts = [p for p in t.split("/") if p]
    if len(parts) >= 2:
        t = f"{parts[0]}/{parts[1]}"
    if not REPO.match(t):
        raise HubError(f"not a Hugging Face repository: {text!r} (give user/repo, for example bartowski/Qwen2.5-Coder-14B-Instruct-GGUF)")
    quant = quant.strip()
    if quant and not re.match(r"^[A-Za-z0-9][A-Za-z0-9_.-]{0,39}$", quant):
        raise HubError(f"not a quantization tag: {quant!r} (for example Q4_K_M)")
    return t, quant


def quant_of(filename: str) -> str:
    stem = os.path.basename(filename)
    if stem.lower().endswith(".gguf"):
        stem = stem[:-5]
    stem = SPLIT.sub("", stem)
    found = QUANT.findall(stem)
    return found[-1].upper() if found else ""


def ollama_name(repo: str, quant: str) -> str:
    return f"hf.co/{repo}:{quant}" if quant else f"hf.co/{repo}"


def derive_id(name: str) -> str:
    """A registry id for an Ollama model name: hf.co/bartowski/
    Qwen2.5-Coder-14B-Instruct-GGUF:Q4_K_M -> qwen2.5-coder-14b-instruct-q4_k_m."""
    base = name
    if base.startswith("hf.co/"):
        repo, _, quant = base[len("hf.co/"):].partition(":")
        base = repo.split("/")[-1]
        base = re.sub(r"(?i)[-_.]?gguf$", "", base)
        if quant:
            base = f"{base}-{quant}"
    else:
        base = base.split("/")[-1].replace(":", "-")
    out = re.sub(r"[^A-Za-z0-9._-]+", "-", base).strip("-._").lower()
    return out[:48] or "local-model"


def check_name(name: str) -> str:
    name = (name or "").strip()
    if not OLLAMA_NAME.match(name) or ".." in name:
        raise HubError(f"not an Ollama model name: {name!r}")
    return name


def list_files(repo: str, opener: Callable[..., Any] = request.urlopen, token_env: str = "HF_TOKEN",
               vram_mb: float = 0.0) -> Dict[str, Any]:
    """The GGUF files of a repository, grouped by quantization (split files
    counted as one). vram_mb, when known, adds a note on whether a file fits
    on the GPU."""
    url = HF_TREE.format(repo=parse.quote(repo, safe="/"))
    headers = {"User-Agent": "dense-dragonslayer", "Accept": "application/json"}
    token = os.environ.get(token_env, "") if token_env else ""
    if token:
        headers["Authorization"] = f"Bearer {token}"
    req = request.Request(url, headers=headers)
    try:
        with opener(req, timeout=30) as response:
            raw = response.read(MAX_LIST_BYTES + 1)
    except error.HTTPError as exc:
        try:
            code = exc.code
        finally:
            exc.close()
        if code in (401, 403):
            raise HubError(f"{repo} is gated or private ({code}): accept its terms on huggingface.co and set {token_env} for the worker; "
                           "for the pull, add Ollama's key to your Hugging Face account too") from None
        if code == 404:
            raise HubError(f"{repo}: no such repository on Hugging Face") from None
        raise HubError(f"{repo}: Hugging Face answered {code}") from None
    except (error.URLError, OSError) as exc:
        raise HubError(f"cannot reach Hugging Face: {exc}") from None
    if len(raw) > MAX_LIST_BYTES:
        raise HubError(f"{repo}: the file list is too long")
    try:
        items = json.loads(raw.decode("utf-8", errors="replace"))
    except ValueError:
        raise HubError(f"{repo}: Hugging Face's answer is not JSON") from None
    if not isinstance(items, list):
        raise HubError(f"{repo}: unexpected answer from Hugging Face")
    groups: Dict[str, Dict[str, Any]] = {}
    projector = False
    for item in items:
        if not isinstance(item, dict) or item.get("type") != "file":
            continue
        path = str(item.get("path", ""))
        if not path.lower().endswith(".gguf"):
            continue
        if os.path.basename(path).lower().startswith("mmproj"):
            projector = True
            continue
        lfs = item.get("lfs") if isinstance(item.get("lfs"), dict) else {}
        size = int(lfs.get("size") or item.get("size") or 0)
        stem = os.path.basename(path)[:-5]
        split = SPLIT.search(stem)
        key = SPLIT.sub("", path[:-5]) if split else path[:-5]
        entry = groups.setdefault(key, {"file": os.path.basename(path), "path": path, "size": 0, "parts": 0, "quant": quant_of(path)})
        entry["size"] += size
        entry["parts"] += 1
    files: List[Dict[str, Any]] = []
    for entry in groups.values():
        quant = entry["quant"]
        entry["name"] = ollama_name(repo, quant)
        entry["id"] = derive_id(entry["name"])
        notes = []
        if entry["parts"] > 1:
            notes.append(f"split into {entry['parts']} files: Ollama cannot pull a split GGUF; pick a single-file quantization")
        if not quant:
            notes.append("no quantization in the file name: the pull takes the repository's default file")
        if vram_mb > 0 and entry["size"] > 0:
            # nvidia-smi reports MiB; sizes are bytes: compare in bytes, show GB
            vram = vram_mb * 1024 * 1024
            gb, vram_gb = entry["size"] / 1e9, vram / 1e9
            if entry["size"] > vram:
                notes.append(f"{gb:.1f} GB is more than the GPU's {vram_gb:.1f} GB: it runs partly on the CPU, slowly")
            elif entry["size"] > vram * 0.85:
                notes.append(f"{gb:.1f} of the GPU's {vram_gb:.1f} GB leaves little room for the context: likely partly on the CPU")
            else:
                notes.append(f"fits on the GPU ({gb:.1f} of {vram_gb:.1f} GB, before the context)")
        entry["note"] = "; ".join(notes)
        entry["pullable"] = entry["parts"] == 1
        files.append(entry)
    files.sort(key=lambda f: (f["size"], f["file"]))
    if not files:
        raise HubError(f"{repo} has no GGUF files: Ollama pulls GGUF repositories (look for a -GGUF repository of the model, "
                       "for example from bartowski or unsloth)")
    return {"repo": repo, "files": files, "projector": projector, "time": time.strftime("%Y-%m-%dT%H:%M:%S")}


class Pull:
    """One Ollama pull: its progress from the stream's lines."""

    def __init__(self, name: str) -> None:
        self.name = name
        self.status = "starting"
        self.layers: Dict[str, Tuple[int, int]] = {}
        self.error = ""
        self.done = False
        self.started = time.time()
        self.cancelled = False

    def take(self, line: bytes) -> bool:
        line = line.strip()
        if not line:
            return False
        try:
            data = json.loads(line.decode("utf-8", errors="replace"))
        except ValueError:
            return False
        if not isinstance(data, dict):
            return False
        if data.get("error"):
            self.error = str(data["error"])[:400]
            raise HubError(f"ollama: {self.error}")
        status = str(data.get("status", ""))
        if status:
            self.status = status[:120]
        digest = data.get("digest")
        if isinstance(digest, str) and isinstance(data.get("total"), int):
            self.layers[digest] = (int(data.get("completed") or 0), int(data["total"]))
        if status == "success":
            self.done = True
            return True
        return False

    def report(self) -> Dict[str, Any]:
        done = sum(c for c, _ in self.layers.values())
        total = sum(t for _, t in self.layers.values())
        return {"name": self.name, "status": "cancelled" if self.cancelled and not self.done else self.status,
                "completed": done, "total": total, "fraction": (done / total) if total else 0.0,
                "done": self.done, "error": self.error, "elapsed_s": round(time.time() - self.started, 1)}


def pull(base_url: str, name: str, stream: Callable[..., None], stop: Callable[[], bool],
         progress: Optional[Callable[[Pull], None]] = None, state: Optional[Pull] = None) -> Pull:
    """Runs POST /api/pull with stream (agents.Registry._stream_http's
    shape: url, body, headers, timeout, stop, take). An interrupted pull
    resumes where it stopped the next time."""
    job = state or Pull(name)
    body = json.dumps({"model": name, "stream": True}).encode("utf-8")
    last = [0.0]

    def take(line: bytes) -> bool:
        finished = job.take(line)
        now = time.monotonic()
        if progress is not None and (finished or now - last[0] > 0.5):
            last[0] = now
            progress(job)
        return finished

    stream(base_url.rstrip("/") + "/api/pull", body, {"Content-Type": "application/json", "User-Agent": "dense-dragonslayer"},
           6 * 3600.0, stop, take)
    if not job.done and not job.error:
        job.error = f"the pull ended at {job.status!r} without success"
        raise HubError(job.error)
    return job
