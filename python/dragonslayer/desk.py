"""The pequalnp.com desk: next, beat, step, release (https://pequalnp.com/join.txt).

    GET  /desk/next?handle=H[&hard=1][&another=1]   -> {"gap": {...}|null, "lease": {"id", "expires_at"}, ...}
    POST /desk/beat?lease=ID                        -> {"lease": {"expires_at"}}; 410: settled or withdrawn
    GET  /desk/step?gap=ID                          -> {"state": "open"|"leased"|..., "say": "..."}
    POST /desk/release?lease=ID&reason=R[&program=SHA]

A lease lasts 20 minutes past the last beat and six hours in all. The desk
asks for one request every few seconds at most; Desk.gap_s spaces them.
Every answer is data from the network: shapes are checked before use.
"""

from __future__ import annotations

import json
import re
import threading
import time
from typing import Any, Dict, Optional, Tuple
from urllib import error, parse, request

STEP_ID = re.compile(r"L-[a-z]+-[0-9]+")
FILE_PATH = re.compile(r"lean/PEqualNP/Outside/[A-Za-z0-9_]+\.lean")
MODULE = re.compile(r"PEqualNP\.Outside\.[A-Za-z0-9_]+")
IMPORT = re.compile(r"[A-Za-z0-9_.]+")
REASONS = ("submitted", "hypothesis_too_weak", "missing_lemma", "statement_seems_false",
           "does_not_elaborate", "out_of_time", "other", "reduced", "exhausted")
LEASE_ROLLING_S = 20 * 60
LEASE_TOTAL_S = 6 * 3600
MAX_BODY = 1 << 20


class DeskError(Exception):
    def __init__(self, message: str, code: int = 0) -> None:
        super().__init__(message)
        self.code = code


class LeaseGone(DeskError):
    """410: the step was settled or withdrawn; stop work on it."""


class Desk:
    def __init__(self, base_url: str, handle: str, gap_s: float = 5.0, timeout_s: float = 30.0,
                 opener: Optional[Any] = None) -> None:
        self.base_url = base_url.rstrip("/")
        self.handle = handle
        self.gap_s = gap_s
        self.timeout_s = timeout_s
        self.opener = opener or request.urlopen
        self.lock = threading.Lock()
        self.last_request = 0.0

    # ------------------------------------------------------------ transport

    def _call(self, method: str, action: str, fields: Dict[str, str]) -> Tuple[int, Any]:
        url = f"{self.base_url}/{action}?{parse.urlencode(fields)}"
        with self.lock:
            wait = self.last_request + self.gap_s - time.monotonic()
            if wait > 0:
                time.sleep(wait)
            self.last_request = time.monotonic()
        req = request.Request(url, method=method, headers={"User-Agent": "dense-dragonslayer", "Accept": "application/json"})
        try:
            with self.opener(req, timeout=self.timeout_s) as response:
                body = response.read(MAX_BODY)
                code = getattr(response, "status", 200)
        except error.HTTPError as exc:
            try:
                body = exc.read(MAX_BODY) if hasattr(exc, "read") else b""
            finally:
                exc.close()  # the error carries the open response
            code = exc.code
        except (error.URLError, OSError, ValueError) as exc:
            raise DeskError(f"desk {action}: {exc}") from None
        try:
            data = json.loads(body.decode("utf-8", errors="replace")) if body.strip() else {}
        except ValueError:
            data = {"raw": body[:500].decode("utf-8", errors="replace")}
        return code, data

    @staticmethod
    def _say(data: Any, default: str) -> str:
        if isinstance(data, dict):
            for key in ("say", "error", "note", "raw"):
                if isinstance(data.get(key), str) and data[key].strip():
                    return re.sub(r"[^ -~]", " ", data[key])[:300]
        return default

    # ------------------------------------------------------------ actions

    def next(self, hard: bool = False, another: bool = False) -> Dict[str, Any]:
        fields = {"handle": self.handle}
        if hard:
            fields["hard"] = "1"
        if another:
            fields["another"] = "1"
        code, data = self._call("GET", "next", fields)
        if not 200 <= code < 300:
            raise DeskError(f"desk next: HTTP {code}: {self._say(data, 'refused')}", code)
        if not isinstance(data, dict):
            raise DeskError("desk next: the answer is not an object")
        if data.get("gap") is None:
            return {"gap": None, "say": self._say(data, "no step right now")}
        gap = data["gap"]
        lease = data.get("lease")
        if not isinstance(gap, dict) or not isinstance(lease, dict):
            raise DeskError("desk next: gap or lease missing")
        check_gap(gap)
        if not isinstance(lease.get("id"), str) or not lease["id"].strip():
            raise DeskError("desk next: lease without id")
        if not isinstance(lease.get("expires_at"), str):
            lease["expires_at"] = ""
        out = {"gap": gap, "lease": {"id": lease["id"], "expires_at": lease["expires_at"]}}
        for key in ("shard", "shards"):
            if key in data:
                out[key] = data[key]
        return out

    def beat(self, lease_id: str) -> str:
        """Renews; returns the new expiry text. Raises LeaseGone on 410."""
        code, data = self._call("POST", "beat", {"lease": lease_id})
        if code == 410:
            raise LeaseGone(f"desk beat: 410: {self._say(data, 'the step was settled or withdrawn')}", code)
        if code in (404, 400, 403, 409):
            text = self._say(data, "").lower()
            if any(word in text for word in ("expired", "unknown lease", "inactive", "no such lease", "not held")):
                raise LeaseGone(f"desk beat: HTTP {code}: {text}", code)
        if not 200 <= code < 300:
            raise DeskError(f"desk beat: HTTP {code}: {self._say(data, 'refused')}", code)
        lease = data.get("lease") if isinstance(data, dict) else None
        if isinstance(lease, dict) and isinstance(lease.get("expires_at"), str):
            return lease["expires_at"]
        return ""

    def step_state(self, gap_id: str) -> Tuple[str, str]:
        """The desk's state for a step: open, leased, or something else. A
        network failure answers ('unknown', reason): a courtesy, never a gate."""
        try:
            code, data = self._call("GET", "step", {"gap": gap_id})
        except DeskError as exc:
            return "unknown", str(exc)
        if not 200 <= code < 300 or not isinstance(data, dict):
            return "unknown", f"HTTP {code}"
        state = data.get("state")
        if not isinstance(state, str):
            return "unknown", "no state in the answer"
        return re.sub(r"[^a-z_]", "", state)[:20], self._say(data, "")

    def release(self, lease_id: str, reason: str, program_sha256: str = "") -> str:
        if reason not in REASONS:
            raise DeskError(f"release reason must be one of {REASONS}")
        fields = {"lease": lease_id, "reason": reason}
        if program_sha256:
            fields["program"] = program_sha256
        code, data = self._call("POST", "release", fields)
        if not 200 <= code < 300 and code != 410:
            raise DeskError(f"desk release: HTTP {code}: {self._say(data, 'refused')}", code)
        return self._say(data, "released")


def check_gap(gap: Dict[str, Any]) -> None:
    """Refuses a gap whose shape could send a file to the wrong place."""
    gid = gap.get("id")
    if not isinstance(gid, str) or not STEP_ID.fullmatch(gid):
        raise DeskError("desk next: the gap id has an unexpected shape")
    module = gid.replace("-", "_")
    if gap.get("module") != "PEqualNP.Outside." + module:
        raise DeskError(f"desk next: module {gap.get('module')!r} does not match the step id")
    if gap.get("file") != "lean/PEqualNP/Outside/" + module + ".lean" or not FILE_PATH.fullmatch(gap["file"]):
        raise DeskError(f"desk next: file {gap.get('file')!r} does not match the step id")
    if not isinstance(gap.get("statement"), str) or not gap["statement"].strip():
        raise DeskError("desk next: the gap has no statement")
    imports = gap.get("imports") or []
    if not isinstance(imports, list) or any(not isinstance(m, str) or not IMPORT.fullmatch(m) for m in imports):
        raise DeskError("desk next: the import list has an unexpected shape")
    gap["imports"] = list(imports)
    for key in ("title", "context", "sketch", "refutation", "unlocks", "shard_spec"):
        if key in gap and gap[key] is not None and not isinstance(gap[key], (str, dict, list)):
            gap[key] = str(gap[key])
    dead = gap.get("dead") or []
    if not isinstance(dead, list):
        dead = [dead]
    gap["dead"] = [d if isinstance(d, str) else json.dumps(d) for d in dead]


def parse_expiry(text: str) -> Optional[float]:
    """The lease expiry as a POSIX time, when the desk's text can be read."""
    if not text:
        return None
    try:
        from datetime import datetime, timezone

        value = text.strip().replace("Z", "+00:00")
        stamp = datetime.fromisoformat(value)
        if stamp.tzinfo is None:
            stamp = stamp.replace(tzinfo=timezone.utc)
        return stamp.timestamp()
    except (ValueError, ImportError):
        return None
