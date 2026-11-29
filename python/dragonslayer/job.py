"""A job: one leased step and everything the worker does on it.

    jobs/<step>-<tag>/              tag: the first 12 hex digits of sha256(lease id)
        assignment.json             the desk's answer (gap, lease, shard)
        job.json                    state, counters, timestamps, publication
        base                        the fork commit the work is based on
        workspace/                  what the executor may write
            Candidate.lean          the assigned file's draft
            notes.md                the running research notes
            TrialNNNNNN.py          Python experiments
            HelperNNNNNN.lean       Lean helpers (theorem research_result)
            reference/              read-only export of lean/PEqualNP (sources)
        rounds/NNNNNN.json          one record per round: plan, status, evidence, hashes
        checks/                     scratch for Lean checks (Audit.lean etc.)
        scratch/                    sandbox runs of trials and shell commands
        feedback                    the last candidate check's message
        checked.lean                the candidate that passed every local gate
        publication/                a clone of the fork for the one-file commit
        verification/               verifier replies and the upstream checker log
        log.txt                     the job's own event lines

The zip written to archive/<step>.zip holds all of this but publication/,
scratch/ and workspace/reference/.
"""

from __future__ import annotations

import hashlib
import os
import threading
import shutil
import stat
import subprocess
import time
import zipfile
from pathlib import Path
from typing import Any, Dict, List, Optional

from dragonslayer import lean
from dragonslayer.state import atomic_json, atomic_text, now_iso, read_json, read_tail

STATES = ("working", "checked", "pushed", "submitted", "released", "lost")
ARTIFACT_LIMIT = 512 * 1024
ZIP_SKIP = ("publication", "scratch", "reference", "home", ".lake", "__pycache__")


def job_tag(lease_id: str) -> str:
    return hashlib.sha256(lease_id.encode("utf-8")).hexdigest()[:12]


def sha256_text(text: str) -> str:
    return hashlib.sha256(text.encode("utf-8", errors="surrogateescape")).hexdigest()


def read_artifact(path: Path) -> str:
    """A regular file of at most 512 KiB as text; '' otherwise."""
    try:
        fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW)
    except OSError:
        return ""
    with os.fdopen(fd, "rb") as stream:
        info = os.fstat(stream.fileno())
        if info.st_size > ARTIFACT_LIMIT:
            return ""
        return stream.read().decode("utf-8", errors="replace")


class Job:
    def __init__(self, directory: Path) -> None:
        self.dir = Path(directory)
        self.workspace = self.dir / "workspace"
        self.rounds_dir = self.dir / "rounds"
        self.checks = self.dir / "checks"
        self.scratch = self.dir / "scratch"
        self.assignment: Dict[str, Any] = {}
        self.meta: Dict[str, Any] = {}
        self.save_lock = threading.Lock()

    # ------------------------------------------------------------ creation

    @classmethod
    def create(cls, jobs_dir: Path, assignment: Dict[str, Any], repo: Path, hard: bool) -> "Job":
        gap = assignment["gap"]
        tag = job_tag(assignment["lease"]["id"])
        job = cls(jobs_dir / f"{gap['id']}-{tag}")
        fresh = not (job.dir / "job.json").exists()
        job.dir.mkdir(parents=True, exist_ok=True)
        for sub in (job.workspace, job.rounds_dir, job.checks, job.scratch, job.dir / "verification"):
            sub.mkdir(exist_ok=True)
        atomic_json(job.dir / "assignment.json", assignment)
        job.assignment = assignment
        if fresh:
            (job.workspace / "Candidate.lean").write_text(lean.skeleton(gap), encoding="utf-8")
            (job.workspace / "notes.md").write_text(f"# {gap['id']} research notes\n\n", encoding="utf-8")
            base = ""
            try:
                base = subprocess.run(["git", "rev-parse", "HEAD"], cwd=str(repo), text=True, capture_output=True,
                                      timeout=30).stdout.strip()
            except (OSError, subprocess.SubprocessError):
                base = ""
            atomic_text(job.dir / "base", base + "\n")
            job._export_reference(repo)
            job.meta = {
                "id": gap["id"], "tag": tag, "state": "working", "hard": hard, "created": now_iso(),
                "lease_started": time.time(), "lease_expires": "", "rounds": 0, "last_round_status": "",
                "candidate_checks": 0, "checked_at": "", "pushed_at": "", "submitted_at": "", "released_at": "",
                "release_reason": "", "branch": gap["id"], "commit": "", "zip": "", "verifications": [],
                "upstream_checker": None, "pending_round": None, "operator_note": "",
            }
            job.save()
        else:
            job.load()
        return job

    def _export_reference(self, repo: Path) -> None:
        ref = self.workspace / "reference"
        src = Path(repo) / "lean" / "PEqualNP"
        if ref.exists() or not src.is_dir():
            return
        ref.mkdir()
        for path in src.rglob("*.lean"):
            if ".lake" in path.parts or "Outside" in path.parts:
                continue
            target = ref / path.relative_to(src)
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, target)
        for name in ("CONTRIBUTING.md", "README.md"):
            if (Path(repo) / name).is_file():
                shutil.copyfile(Path(repo) / name, ref / name)

    @classmethod
    def open(cls, directory: Path) -> Optional["Job"]:
        job = cls(directory)
        if not (job.dir / "job.json").is_file():
            return None
        job.load()
        return job

    def load(self) -> None:
        self.assignment = read_json(self.dir / "assignment.json", {}) or {}
        self.meta = read_json(self.dir / "job.json", {}) or {}

    def save(self) -> None:
        # dict() copies in one step under the interpreter lock, so another
        # thread adding a key (the lease renewal) cannot break the dump
        with self.save_lock:
            atomic_json(self.dir / "job.json", dict(self.meta))

    # ------------------------------------------------------------ accessors

    @property
    def gap(self) -> Dict[str, Any]:
        return self.assignment.get("gap", {})

    @property
    def lease_id(self) -> str:
        return self.assignment.get("lease", {}).get("id", "")

    @property
    def step_id(self) -> str:
        return self.gap.get("id", self.meta.get("id", ""))

    @property
    def state(self) -> str:
        return self.meta.get("state", "working")

    def set_state(self, state: str) -> None:
        if state not in STATES:
            raise ValueError(state)
        self.meta["state"] = state
        self.save()

    def log(self, text: str) -> None:
        with open(self.dir / "log.txt", "a", encoding="utf-8") as stream:
            stream.write(f"{now_iso()} {text}\n")

    def base_commit(self) -> str:
        try:
            return (self.dir / "base").read_text(encoding="utf-8").strip()
        except OSError:
            return ""

    def candidate(self) -> str:
        return read_artifact(self.workspace / "Candidate.lean")

    def feedback(self) -> str:
        return read_tail(self.dir / "feedback", 4000)

    def set_feedback(self, text: str) -> None:
        atomic_text(self.dir / "feedback", text)

    def notes(self, limit: int = 4000) -> str:
        return read_tail(self.workspace / "notes.md", limit)

    # ------------------------------------------------------------ rounds

    def round_records(self, last: int = 0) -> List[Dict[str, Any]]:
        names = sorted(n for n in os.listdir(self.rounds_dir) if n.endswith(".json")) if self.rounds_dir.is_dir() else []
        if last > 0:
            names = names[-last:]
        out = []
        for name in names:
            item = read_json(self.rounds_dir / name)
            if isinstance(item, dict):
                out.append(item)
        return out

    def round_record(self, number: int) -> Optional[Dict[str, Any]]:
        item = read_json(self.rounds_dir / f"{number:06d}.json")
        return item if isinstance(item, dict) else None

    def save_round(self, record: Dict[str, Any]) -> None:
        atomic_json(self.rounds_dir / f"{int(record['number']):06d}.json", record)
        self.meta["rounds"] = max(int(self.meta.get("rounds", 0)), int(record["number"]))
        self.meta["last_round_status"] = record.get("status", "")
        self.save()

    def latest_artifacts(self, count: int = 4, limit: int = 1800) -> Dict[str, str]:
        records = []
        for path in self.workspace.iterdir():
            if path.name in ("Candidate.lean", "notes.md") or path.suffix not in (".md", ".lean", ".py"):
                continue
            try:
                info = path.lstat()
            except OSError:
                continue
            if stat.S_ISREG(info.st_mode):
                records.append((info.st_mtime_ns, path.name))
        latest = [name for _, name in sorted(records, reverse=True)[:count]]
        return {name: read_tail(self.workspace / name, limit) for name in latest}

    # ------------------------------------------------------------ archive

    def write_zip(self, archive_dir: Path) -> Path:
        archive_dir.mkdir(parents=True, exist_ok=True)
        target = archive_dir / f"{self.step_id}.zip"
        tmp = archive_dir / f"{self.step_id}.zip.part"
        with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as bundle:
            for root, dirs, files in os.walk(self.dir):
                dirs[:] = [d for d in dirs if d not in ZIP_SKIP]
                for name in files:
                    path = Path(root) / name
                    if path.is_symlink():
                        continue
                    rel = path.relative_to(self.dir)
                    bundle.write(path, str(Path(self.step_id) / rel))
        os.replace(tmp, target)
        self.meta["zip"] = str(target)
        self.save()
        return target
