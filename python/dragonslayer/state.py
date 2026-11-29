"""The state directory: what the daemon writes and the canvas reads.

    <state_dir>/snapshot.json      the whole picture, rewritten atomically with a
                                   generation counter (docs/PROTOCOL.md)
    <state_dir>/events.jsonl       one JSON object per line, appended; the
                                   snapshot carries the last few hundred
    <state_dir>/commands/*.json    commands from the canvas (or anything else),
                                   consumed in name order and deleted
    <state_dir>/relay/             web chat relay requests and answers
    <state_dir>/jobs/<step>-<tag>/ one directory per leased step
    <state_dir>/archive/<step>.zip the saved work of a step

The canvas never touches a job directory; it reads the snapshot and writes
commands. Anything else that wants to drive the worker (a shell script, an
agent) can do the same.
"""

from __future__ import annotations

import json
import os
import re
import threading
import time
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional

EVENTS_IN_SNAPSHOT = 240
EVENT_TEXT_LIMIT = 2400   # characters of one event; its lines are kept (up to EVENT_LINES)
EVENT_LINES = 60
SEARCH_LIMIT = 300        # matches a whole-log search returns
COMMAND_LIMIT_BYTES = 4 * 1024 * 1024
LEVELS = ("info", "good", "warn", "bad", "alert")


def now_iso() -> str:
    return time.strftime("%Y-%m-%dT%H:%M:%S", time.localtime())


def _tmp_name(path: Path) -> Path:
    """A temporary name unique to this process and thread, so two threads
    writing the same file never share one."""
    return path.with_name(f"{path.name}.tmp-{os.getpid()}-{threading.get_ident()}")


def atomic_json(path: Path, value: Any, durable: bool = True, indent: Optional[int] = 1) -> None:
    """Writes value as JSON through a temporary file and a rename. durable
    False skips the fsync (for views such as the snapshot, rewritten every
    few seconds, where the rename's atomicity is what readers need)."""
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = _tmp_name(path)
    data = json.dumps(value, indent=indent, sort_keys=False, ensure_ascii=True, separators=None if indent else (",", ":"))
    with open(tmp, "w", encoding="utf-8") as stream:
        stream.write(data)
        if durable:
            stream.flush()
            os.fsync(stream.fileno())
    os.replace(tmp, path)


def atomic_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = _tmp_name(path)
    with open(tmp, "w", encoding="utf-8") as stream:
        stream.write(text)
        stream.flush()
        os.fsync(stream.fileno())
    os.replace(tmp, path)


def read_json(path: Path, default: Any = None) -> Any:
    try:
        with open(path, "r", encoding="utf-8") as stream:
            return json.load(stream)
    except (OSError, ValueError):
        return default


def read_tail(path: Path, limit: int) -> str:
    """The last limit bytes of a regular file as text, '' when absent."""
    try:
        fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW)
    except OSError:
        return ""
    with os.fdopen(fd, "rb") as stream:
        size = os.fstat(stream.fileno()).st_size
        if size > limit:
            stream.seek(size - limit)
        return stream.read(limit).decode("utf-8", errors="replace")


def percentiles(samples: List[float]) -> Dict[str, float]:
    if not samples:
        return {"p50": 0.0, "p95": 0.0, "p99": 0.0, "n": 0}
    data = sorted(samples)

    def at(q: float) -> float:
        index = int(round(q * (len(data) - 1)))
        return data[max(0, min(len(data) - 1, index))]

    return {"p50": at(0.50), "p95": at(0.95), "p99": at(0.99), "n": len(data)}


class Events:
    """The append-only event log and its in-memory tail."""

    def __init__(self, path: Path, echo: Optional[Callable[[str], None]] = None) -> None:
        self.path = path
        self.tail: List[Dict[str, Any]] = []
        self.seq = 0
        self.echo = echo
        self.lock = threading.Lock()
        path.parent.mkdir(parents=True, exist_ok=True)
        for line in read_tail(path, 120000).splitlines()[1:]:
            try:
                item = json.loads(line)
            except ValueError:
                continue
            if isinstance(item, dict) and "text" in item:
                item["history"] = True
                self.tail.append(item)
        self.tail = self.tail[-EVENTS_IN_SNAPSHOT:]

    def log(self, text: str, level: str = "info", **fields: Any) -> Dict[str, Any]:
        if level not in LEVELS:
            level = "info"
        # spaces collapse within a line; the lines stay (lake's output, a traceback)
        lines = [" ".join(line.split()) for line in str(text).splitlines()]
        clean = "\n".join(line for line in lines if line)[:EVENT_TEXT_LIMIT]
        if clean.count("\n") >= EVENT_LINES:
            clean = "\n".join(clean.split("\n")[:EVENT_LINES]) + "\n..."
        with self.lock:
            self.seq += 1
            item: Dict[str, Any] = {"seq": self.seq, "time": now_iso(), "level": level, "text": clean}
            for key, value in fields.items():
                if isinstance(value, (str, int, float, bool)) or value is None:
                    item[key] = value
            with open(self.path, "a", encoding="utf-8") as stream:
                stream.write(json.dumps(item, ensure_ascii=True) + "\n")
            self.tail.append(item)
            del self.tail[:-EVENTS_IN_SNAPSHOT]
        if self.echo is not None:
            self.echo(f"{item['time']} [{level}] {clean}")
        return item


    def search(self, query: str, case: bool = False, mode: str = "plain", levels: Optional[List[str]] = None,
               limit: int = SEARCH_LIMIT) -> Dict[str, Any]:
        """Searches the whole log file, newest first: plain (a substring),
        fuzzy (the query's characters in order, gaps allowed) or regex."""
        if mode not in ("plain", "fuzzy", "regex"):
            raise ValueError("mode must be plain, fuzzy or regex")
        if len(query) > 300:
            raise ValueError("the query is too long (300 characters at most)")
        wanted = set(levels or [])
        if mode == "regex":
            try:
                pattern = re.compile(query, 0 if case else re.IGNORECASE)
            except re.error as exc:
                raise ValueError(f"not a regular expression: {exc}") from None
            test: Callable[[str], bool] = lambda text: pattern.search(text) is not None
        elif mode == "fuzzy":
            needle = query if case else query.lower()

            def test(text: str) -> bool:
                hay = text if case else text.lower()
                at = 0
                for ch in needle:
                    at = hay.find(ch, at)
                    if at < 0:
                        return False
                    at += 1
                return True
        else:
            needle = query if case else query.lower()
            test = (lambda text: needle in text) if case else (lambda text: needle in text.lower())
        matches: List[Dict[str, Any]] = []
        scanned = 0
        try:
            with open(self.path, "r", encoding="utf-8", errors="replace") as stream:
                lines = stream.readlines()
        except OSError:
            lines = []
        for line in reversed(lines):
            try:
                item = json.loads(line)
            except ValueError:
                continue
            if not isinstance(item, dict) or not isinstance(item.get("text"), str):
                continue
            scanned += 1
            if wanted and item.get("level") not in wanted:
                continue
            if not query or test(item["text"]):
                matches.append(item)
                if len(matches) >= limit:
                    break
        matches.reverse()  # oldest first, as the log reads
        return {"query": query, "case": case, "mode": mode, "levels": sorted(wanted), "matches": matches, "scanned": scanned,
                "total": len(lines), "complete": len(matches) < limit, "time": now_iso()}


class Commands:
    """The command queue: files written by the canvas, read in name order."""

    def __init__(self, directory: Path) -> None:
        self.directory = directory
        directory.mkdir(parents=True, exist_ok=True)
        self.counter = 0
        self.bad: List[str] = []  # files that were not a command, for the log

    def write(self, command: Dict[str, Any]) -> Path:
        """Used by the CLI and the tests; the canvas writes the same files."""
        self.counter += 1
        # the canvas's form: seconds (10 digits) then nanoseconds (9), so CLI
        # and canvas commands sort together by time
        ns = time.time_ns()
        name = f"{ns // 1_000_000_000:010d}{ns % 1_000_000_000:09d}-{os.getpid()}-{self.counter:04d}.json"
        path = self.directory / name
        tmp = path.with_name(name + ".part")
        with open(tmp, "w", encoding="utf-8") as stream:
            json.dump(command, stream)
        os.replace(tmp, path)
        return path

    def drain(self) -> List[Dict[str, Any]]:
        out: List[Dict[str, Any]] = []
        try:
            names = sorted(n for n in os.listdir(self.directory) if n.endswith(".json"))
        except OSError:
            return out
        for name in names:
            path = self.directory / name
            try:
                if path.stat().st_size > COMMAND_LIMIT_BYTES:
                    raise ValueError("command too large")
                with open(path, "r", encoding="utf-8") as stream:
                    item = json.load(stream)
                if isinstance(item, dict) and isinstance(item.get("cmd"), str):
                    out.append(item)
                else:
                    self.bad.append(f"{name}: not an object with a cmd")
            except (OSError, ValueError) as exc:
                self.bad.append(f"{name}: {exc}"[:300])
            try:
                path.unlink()
            except OSError:
                pass
        return out


class Snapshot:
    """The snapshot document and its writer."""

    def __init__(self, path: Path, version: str) -> None:
        self.path = path
        self.generation = 0
        self.version = version
        self.lock = threading.Lock()
        self.data: Dict[str, Any] = {}

    def publish(self, data: Dict[str, Any]) -> int:
        with self.lock:
            self.generation += 1
            data = dict(data)
            data["generation"] = self.generation
            data["time"] = now_iso()
            data["version"] = self.version
            data["pid"] = os.getpid()
            self.data = data
            atomic_json(self.path, data, durable=False, indent=None)
            return self.generation
