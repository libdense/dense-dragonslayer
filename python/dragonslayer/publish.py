"""Publication: the one-file commit on branch <step> and the push to the fork.

The pull request is yours to open by hand (the hint is in the snapshot and
in the job's job.json), and the desk is told `submitted` only when you say
so from the canvas or the CLI, because the project asks that a release
follow the pull request.

    job/publication/     a clone of the fork checkout, detached at the job's
                         base commit, holding exactly one added file
"""

from __future__ import annotations

import os
import subprocess
from pathlib import Path
from typing import Any, Callable, Dict, Optional, Tuple

from dragonslayer.job import Job
from dragonslayer.state import atomic_text, now_iso

Runner = Callable[..., subprocess.CompletedProcess]


class PublishError(Exception):
    pass


class Publisher:
    def __init__(self, cfg: Dict[str, Any], repo: Path, runner: Optional[Runner] = None) -> None:
        self.cfg = cfg
        self.repo = Path(repo)
        self.runner = runner or subprocess.run
        self.fork = cfg["fork"]
        self.upstream = cfg["upstream"]
        self.handle = cfg["handle"]
        self.fork_url = f"https://github.com/{self.fork}.git"
        self.upstream_url = f"https://github.com/{self.upstream}.git"

    def git(self, *argv: str, cwd: Optional[Path] = None, timeout: float = 300, check: bool = True) -> str:
        # no prompt on the worker's terminal: a push that needs a password
        # fails at once with git's message instead of waiting unseen
        env = dict(os.environ, GIT_TERMINAL_PROMPT="0", GCM_INTERACTIVE="never")
        try:
            proc = self.runner(["git", *argv], cwd=str(cwd or self.repo), text=True, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, timeout=timeout, stdin=subprocess.DEVNULL, env=env)
        except subprocess.TimeoutExpired:
            raise PublishError(f"git {argv[0]}: no answer within {timeout:.0f} s") from None
        except OSError as exc:
            raise PublishError(f"git {argv[0]}: cannot run git: {exc}") from None
        if check and proc.returncode != 0:
            out = (proc.stdout or "")[-1500:]
            hint = ""
            if argv[0] == "push" and ("could not read Username" in out or "terminal prompts disabled" in out or "Authentication failed" in out):
                hint = " (git has no credentials for github.com: run gh auth login, then gh auth setup-git)"
            raise PublishError(f"git {argv[0]}: {out}{hint}")
        return (proc.stdout or "").strip()

    def prepare(self, job: Job, source: str) -> Path:
        """The publication clone with the proof file in place (not committed)."""
        clone = job.dir / "publication"
        if not (clone / ".git").exists():
            self.git("clone", "--quiet", "--no-local", str(self.repo), str(clone), cwd=job.dir, timeout=600)
        base = job.base_commit()
        if not base:
            base = self.git("rev-parse", "HEAD")
            atomic_text(job.dir / "base", base + "\n")
        self.git("checkout", "--quiet", "--detach", base, cwd=clone)
        self.git("clean", "-fdq", "--", "lean/PEqualNP/Outside", cwd=clone, check=False)
        target = clone / job.gap["file"]
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(source, encoding="utf-8")
        return clone

    def commit(self, job: Job, source: str) -> str:
        clone = self.prepare(job, source)
        branch = job.gap["id"]
        self.git("add", "--", job.gap["file"], cwd=clone)
        diff = self.git("diff", "--cached", "--name-status", cwd=clone)
        if diff != "A\t" + job.gap["file"]:
            raise PublishError(f"the commit must add exactly one new file; staged: {diff or 'nothing'}")
        if job.meta.get("commit"):
            try:
                self.git("cat-file", "-e", job.meta["commit"], cwd=clone)
                return job.meta["commit"]
            except PublishError:
                pass
        email = self.cfg["publish"].get("commit_email") or self.git("config", "user.email", check=False)
        if not email.endswith("@users.noreply.github.com"):
            raise PublishError("set publish.commit_email (or git config user.email) to your GitHub noreply address")
        self.git("-c", f"user.name={self.handle}", "-c", f"user.email={email}", "commit", "--quiet", "-m", branch, cwd=clone)
        sha = self.git("rev-parse", "HEAD", cwd=clone)
        job.meta["commit"] = sha
        job.meta["branch"] = branch
        job.save()
        return sha

    def push(self, job: Job, source: str) -> Tuple[str, str]:
        sha = self.commit(job, source)
        clone = job.dir / "publication"
        branch = job.gap["id"]
        self.git("push", "--quiet", self.fork_url, f"{sha}:refs/heads/{branch}", cwd=clone, timeout=600)
        job.meta["pushed_at"] = now_iso()
        job.set_state("pushed")
        return sha, branch

    def pr_hint(self, job: Job) -> str:
        branch = job.gap.get("id", "")
        return (f"gh pr create --repo {self.upstream} --head {self.handle}:{branch} --base main --title {branch} --body ''")

    TOOLCHAIN_FILES = ("lake-manifest.json", "lean-toolchain", "lakefile.lean", "lakefile.toml")

    def sync_checkout(self, allow_toolchain_change: bool = True) -> Dict[str, Any]:
        """Fast-forwards the project clone to upstream main, when that is
        safe: no uncommitted changes to tracked files, no commits of its own.
        Returns {changed, toolchain_changed, blocked, behind, text}."""
        out: Dict[str, Any] = {"changed": False, "toolchain_changed": False, "blocked": False, "behind": 0, "text": ""}
        self.git("fetch", "--quiet", self.upstream_url, "main", timeout=180)
        behind = int(self.git("rev-list", "--count", "HEAD..FETCH_HEAD") or "0")
        out["behind"] = behind
        if behind == 0:
            out["text"] = f"the project clone is at {self.upstream} main"
            return out
        ahead = int(self.git("rev-list", "--count", "FETCH_HEAD..HEAD") or "0")
        dirty = self.git("status", "--porcelain", "--untracked-files=no")
        changed = [f for f in self.git("diff", "--name-only", "HEAD", "FETCH_HEAD").splitlines() if f]
        tool = [f for f in changed if f.split("/")[-1] in self.TOOLCHAIN_FILES]
        if ahead or dirty:
            out["blocked"] = True
            why = f"{ahead} commits of its own" if ahead else "uncommitted changes"
            out["text"] = (f"the project clone is {behind} commits behind {self.upstream} main but has {why}, so it was not updated; "
                           f"update it yourself (cd {self.repo} && git status)")
            return out
        if tool and not allow_toolchain_change:
            out["blocked"] = True
            out["text"] = (f"the project clone is {behind} commits behind {self.upstream} main and the update changes {', '.join(tool)}; "
                           "it is applied before the next step (or when no step is held)")
            return out
        old = self.git("rev-parse", "HEAD")
        self.git("merge", "--ff-only", "--quiet", "FETCH_HEAD", timeout=120)
        new = self.git("rev-parse", "HEAD")
        out.update(changed=True, toolchain_changed=bool(tool))
        out["text"] = (f"updated the project clone to {self.upstream} main: {behind} commits ({old[:8]} -> {new[:8]})"
                       + (f"; it changes {', '.join(tool)}" if tool else ""))
        return out

    def fork_sync_status(self) -> str:
        """A line about the checkout versus upstream main (a courtesy)."""
        try:
            self.git("fetch", "--quiet", self.upstream_url, "main", timeout=120)
            behind = self.git("rev-list", "--count", "HEAD..FETCH_HEAD")
            return f"checkout is {behind} commits behind {self.upstream} main" if behind != "0" else "checkout is at upstream main"
        except PublishError as exc:
            return f"could not compare with upstream: {str(exc)[:160]}"
