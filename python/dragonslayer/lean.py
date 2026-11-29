"""Lean on the host: the format precheck, helper checks, the candidate check
and the axiom audit, against the fork's lean/ directory and its pinned
toolchain (elan/lake on PATH).

The precheck implements the rules of https://pequalnp.com/join.txt and the
fork's CONTRIBUTING.md, so a file that fails them costs no Lean run. The
checks run `lake env lean FILE` from the repository's lean/ directory on a
scratch copy of the file with the audit appended, so the repository tree is
never changed by a check. A file reaches Lean only after the precheck: a
plain file (no # commands, no initialize, macro, syntax, elab, run_cmd,
run_tac, simproc, elab_rules, builtin_*, no IO or System names) runs nothing
while it compiles.
"""

from __future__ import annotations

import os
import re
import shutil
import signal
import subprocess
import time
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Tuple

APPROVED_AXIOMS = {"propext", "Classical.choice", "Quot.sound"}
FORBIDDEN_WORDS = ("sorry", "admit", "axiom", "native_decide", "initialize", "macro", "syntax", "notation", "elab", "unsafe")
# Lean runs on the host, outside the sandbox, so a file must not be able to
# run code while it compiles. These run arbitrary (IO) code at elaboration
# time or reach the process API; a proof file never needs any of them. They
# are matched as whole names or dotted parts (IO.Process.run, builtin_*),
# which the word rule above, with _ as a word character, does not catch.
COMPILE_TIME_CODE = ("run_cmd", "run_tac", "run_elab", "run_meta", "elab_rules", "macro_rules", "simproc", "dsimproc",
                     "simproc_decl", "dsimproc_decl", "builtin_initialize", "builtin_simproc", "builtin_dsimproc",
                     "builtin_simproc_decl", "builtin_dsimproc_decl", "declare_syntax_cat", "declare_simp_like_tactic",
                     "register_simp_attr", "register_option", "register_builtin_option", "register_label_attr",
                     "IO", "BaseIO", "EIO", "unsafeIO", "unsafeBaseIO", "unsafeEIO", "Process", "System", "FilePath")
NAME_TOKEN = re.compile(r"[A-Za-z_][A-Za-z0-9_'!?]*(?:\.[A-Za-z_][A-Za-z0-9_'!?]*)*")
ALLOWED_OPTIONS = ("maxRecDepth", "maxHeartbeats", "synthInstance.maxSize", "synthInstance.maxHeartbeats")
OPTION_LINE = re.compile(r"^set_option (maxRecDepth|maxHeartbeats|synthInstance\.maxSize|synthInstance\.maxHeartbeats) ([0-9]+) in\s*$")
ATTRIBUTE = re.compile(r"@\[([^\]]*)\]")
LONG_NUMERAL = re.compile(r"(?<![A-Za-z0-9_.])[0-9]{21,}")
MAX_BYTES = 512 * 1024
DECL_WORDS = ("theorem", "lemma", "def", "abbrev", "instance", "structure", "inductive", "class", "example", "opaque",
              "noncomputable", "private", "protected", "variable", "universe", "deriving", "mutual", "section", "attribute",
              "open", "namespace", "end", "set_option", "import", "export", "scoped", "local")
READER_WORDS = ("instance", "structure", "inductive", "class")


class Stopped(Exception):
    """The operator stopped a running check."""


class Problem:
    def __init__(self, text: str, refused: bool = True) -> None:
        self.text = text
        self.refused = refused

    def __repr__(self) -> str:
        return ("refused: " if self.refused else "note: ") + self.text


def strip_comments(source: str) -> str:
    """Replaces comments with spaces (line structure kept). Block comments
    nest in Lean; the replacement keeps newlines so line numbers hold."""
    out: List[str] = []
    i = 0
    depth = 0
    n = len(source)
    while i < n:
        two = source[i:i + 2]
        if depth == 0 and two == "--":
            while i < n and source[i] != "\n":
                i += 1
            continue
        if two == "/-":
            depth += 1
            i += 2
            out.append("  ")
            continue
        if depth > 0 and two == "-/":
            depth -= 1
            i += 2
            out.append("  ")
            continue
        ch = source[i]
        out.append(ch if depth == 0 or ch == "\n" else " ")
        i += 1
    return "".join(out)


def normalize_statement(text: str) -> str:
    return " ".join(text.split())


def theorem_header(module: str, statement: str) -> str:
    return f"theorem {module} : {statement} :="


def skeleton(gap: Dict[str, Any]) -> str:
    """The file the executor starts from: imports, an empty helper
    namespace, the exact theorem with sorry (removed before publication)."""
    module = gap["module"]
    imports = ["Mathlib", *gap.get("imports", [])]
    lines = ["import " + m for m in imports]
    lines += ["", f"namespace {module}", "", f"end {module}", "", theorem_header(module, gap["statement"]) + " by", "  sorry", ""]
    return "\n".join(lines)


def precheck(source: str, gap: Optional[Dict[str, Any]] = None, helper: bool = False) -> List[Problem]:
    """The plain-file rules. gap None checks a helper (theorem research_result)."""
    problems: List[Problem] = []
    data = source.encode("utf-8", errors="surrogateescape")
    if len(data) > MAX_BYTES:
        problems.append(Problem("the file is larger than 512 KiB"))
    try:
        data.decode("utf-8")
    except UnicodeDecodeError:
        problems.append(Problem("the file is not UTF-8"))
    if any(ord(c) > 126 or (ord(c) < 32 and c not in "\n\t") for c in source):
        problems.append(Problem("non-ASCII or control bytes in the file", refused=False))
    if "\r" in source:
        problems.append(Problem("carriage returns in the file", refused=False))
    if "#" in source:
        problems.append(Problem("the character # appears (no # commands, no # headings in comments)"))
    if '"' in source:
        problems.append(Problem("a double quote appears (no string literals, none in comments)"))
    for word in FORBIDDEN_WORDS:
        if re.search(r"(?<![A-Za-z0-9_.'])" + re.escape(word) + r"(?![A-Za-z0-9_'])", source):
            problems.append(Problem(f"the word {word} appears (refused even inside a comment)"))
    named = set()
    for token in NAME_TOKEN.findall(source):
        for part in token.split("."):
            if part in COMPILE_TIME_CODE or part.startswith("builtin_"):
                named.add(part)
    for part in sorted(named):
        problems.append(Problem(f"the name {part} appears (it runs code while the file compiles; refused even inside a comment)"))
    for match in LONG_NUMERAL.finditer(source):
        problems.append(Problem(f"a numeral of {len(match.group(0))} digits (write data as a list of small numbers)"))
        break
    lines = source.split("\n")
    code = strip_comments(source).split("\n")
    # imports: at the top, plain, allowed
    allowed = {"Mathlib"}
    if gap is not None:
        allowed.update(gap.get("imports", []))
    index = 0
    seen_imports: List[str] = []
    while index < len(lines) and (lines[index].strip() == "" or lines[index].startswith("import ")):
        line = lines[index]
        if line.startswith("import "):
            name = line[7:].strip()
            if line != "import " + name or not re.fullmatch(r"[A-Za-z0-9_.]+", name):
                problems.append(Problem(f"import line {index + 1} is not of the plain form import Some.Module"))
            elif name not in allowed and not name.startswith("Mathlib."):
                problems.append(Problem(f"import {name} is not allowed for this step"))
            seen_imports.append(name)
        index += 1
    if "Mathlib" not in seen_imports and not any(n.startswith("Mathlib.") for n in seen_imports):
        problems.append(Problem("the file does not import Mathlib or a Mathlib module", refused=False))
    rest = "\n".join(lines[index:])
    if re.search(r"(?<![A-Za-z0-9_])import(?![A-Za-z0-9_])", rest):
        problems.append(Problem("the word import appears after the import lines (comments included)"))
    # options and attributes
    for number, line in enumerate(code, 1):
        stripped = line.strip()
        if stripped.startswith("set_option"):
            if not OPTION_LINE.match(stripped):
                problems.append(Problem(f"line {number}: set_option must be one of {ALLOWED_OPTIONS} as its own line: set_option NAME NUMBER in"))
        for attr in ATTRIBUTE.finditer(line):
            names = [a.strip() for a in attr.group(1).split(",")]
            for name in names:
                if name not in ("simp", "local simp"):
                    problems.append(Problem(f"line {number}: attribute @[{name}] is not allowed (only @[simp] and @[local simp])"))
                elif not helper:
                    problems.append(Problem(f"line {number}: a simp helper travels to every importing file; avoid it", refused=False))
        if re.match(r"^\s*attribute\s*\[", line):
            problems.append(Problem(f"line {number}: the attribute command is not allowed"))
    if helper:
        if not re.search(r"^(theorem|lemma)\s+research_result\b", "\n".join(code), re.M):
            problems.append(Problem("a helper must prove a top-level theorem named research_result"))
        return problems
    if gap is None:
        return problems
    module = gap["module"]
    header = theorem_header(module, gap["statement"])
    joined = "\n".join(code)
    if normalize_statement(header) not in normalize_statement(joined):
        problems.append(Problem(f"the exact theorem header is missing: {header}"))
    # the shape outside the helper namespace
    depth = 0
    stack: List[str] = []
    theorem_lines = 0
    last_decl_is_theorem = False
    for number, line in enumerate(code, 1):
        if not line.strip() or line[0] in " \t":
            continue
        first = line.split()[0]
        if first == "namespace":
            name = line.split()[1] if len(line.split()) > 1 else ""
            if depth == 0 and not (name == module or name == module + "_aux" or name.startswith(module + ".") or name.startswith(module + "_aux.")):
                problems.append(Problem(f"line {number}: namespace {name} is not {module} (or {module}_aux, or a name below either)"))
            stack.append(name)
            depth += 1
            continue
        if first == "section":
            if depth == 0:
                problems.append(Problem(f"line {number}: a section outside the helper namespace"))
            stack.append(line.split()[1] if len(line.split()) > 1 else "")
            depth += 1
            continue
        if first == "end":
            name = line.split()[1] if len(line.split()) > 1 else ""
            opened = stack.pop() if stack else None
            depth = max(0, depth - 1)
            if opened is None:
                problems.append(Problem(f"line {number}: end without a namespace or section"))
            elif name != opened:
                problems.append(Problem(f"line {number}: end {name} does not name what it closes ({opened})"))
            continue
        if depth == 0:
            if first in ("import", "open", "set_option"):
                continue
            if first == "theorem" and line.split()[1:2] == [module]:
                theorem_lines += 1
                last_decl_is_theorem = True
                continue
            problems.append(Problem(f"line {number}: {first} outside the helper namespace (only imports, open, set_option, the namespace block and the theorem may stand at the top level)"))
            last_decl_is_theorem = False
        else:
            if first in READER_WORDS or (first == "noncomputable" and len(line.split()) > 1 and line.split()[1] in READER_WORDS):
                problems.append(Problem(f"line {number}: {first} inside the file (an own type or instance waits for a reader)", refused=False))
            if first in ("theorem", "lemma") and line.split()[1:2] == [module]:
                problems.append(Problem(f"line {number}: the theorem {module} must stand at the top level, last in the file"))
            last_decl_is_theorem = False
    if theorem_lines != 1:
        problems.append(Problem(f"the file must declare the theorem {module} exactly once at the top level (found {theorem_lines})"))
    elif not last_decl_is_theorem:
        problems.append(Problem("the theorem must be the last declaration in the file"))
    if stack:
        problems.append(Problem(f"unclosed namespace or section {stack[-1]}"))
    return problems


def refused(problems: List[Problem]) -> List[str]:
    return [p.text for p in problems if p.refused]


def notes(problems: List[Problem]) -> List[str]:
    return [p.text for p in problems if not p.refused]


def parse_axioms(output: str, name: str) -> Tuple[Optional[bool], str]:
    """From lean's output: (True, line) when name depends only on the
    approved axioms, (False, line) when not, (None, '') when no audit line."""
    for line in reversed(output.splitlines()):
        if name in line and "axiom" in line:
            if "does not depend on any axioms" in line:
                return True, line.strip()
            match = re.search(r"depends on axioms:\s*\[([^\]]*)\]", line)
            if match:
                found = {w.strip() for w in match.group(1).split(",") if w.strip()}
                return found <= APPROVED_AXIOMS, line.strip()
    return None, ""


def error_lines(output: str, limit: int = 8) -> List[str]:
    return [line.strip() for line in output.splitlines() if "error:" in line][:limit]


Runner = Callable[..., subprocess.CompletedProcess]


def find_lake() -> str:
    """lake on PATH, else elan's default place (~/.elan/bin), so a worker
    started from a shell that never read the elan profile still finds it."""
    found = shutil.which("lake")
    if found:
        return found
    candidate = os.path.join(os.path.expanduser("~"), ".elan", "bin", "lake")
    if os.path.isfile(candidate) and os.access(candidate, os.X_OK):
        return candidate
    return "lake"


class LeanTools:
    """lake and lean against one repository checkout."""

    def __init__(self, repo: Path, runner: Optional[Runner] = None, lake: str = "") -> None:
        self.repo = Path(repo)
        self.lean_dir = self.repo / "lean"
        self.runner = runner or subprocess.run
        self.lake = lake or find_lake()
        self.check_times: List[float] = []
        self.stop: Callable[[], bool] = lambda: False  # set by the daemon; polled while a check runs

    def _run(self, argv: List[str], timeout_s: float, cwd: Optional[Path] = None) -> Tuple[int, str, float, bool]:
        started = time.monotonic()
        env = dict(os.environ)
        env.pop("DRAGONSLAYER_SANDBOX", None)
        if os.path.isabs(self.lake):
            env["PATH"] = os.path.dirname(self.lake) + os.pathsep + env.get("PATH", "")
        if self.runner is not subprocess.run:
            # an injected runner (the tests): called as subprocess.run would be
            try:
                proc = self.runner(argv, cwd=str(cwd or self.lean_dir), stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                   text=True, timeout=timeout_s, env=env, stdin=subprocess.DEVNULL)
            except subprocess.TimeoutExpired as exc:
                out = exc.stdout if isinstance(exc.stdout, str) else (exc.stdout or b"").decode("utf-8", errors="replace")
                return 124, out + f"\n[timed out after {timeout_s:.0f} s]", time.monotonic() - started, True
            except OSError as exc:
                return 127, f"cannot run {argv[0]}: {exc}", time.monotonic() - started, False
            return proc.returncode, proc.stdout or "", time.monotonic() - started, False
        # the real run: polled, so Stop ends it within half a second
        try:
            proc = subprocess.Popen(argv, cwd=str(cwd or self.lean_dir), stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                    text=True, env=env, stdin=subprocess.DEVNULL, start_new_session=True)
        except OSError as exc:
            return 127, f"cannot run {argv[0]}: {exc}", time.monotonic() - started, False
        deadline = started + timeout_s
        out = ""
        while True:
            try:
                out, _ = proc.communicate(timeout=0.5)
                break
            except subprocess.TimeoutExpired:
                stopped = self.stop()
                if stopped or time.monotonic() > deadline:
                    try:
                        os.killpg(proc.pid, signal.SIGKILL)
                    except OSError:
                        pass
                    out, _ = proc.communicate()
                    if stopped:
                        raise Stopped(f"{' '.join(argv[:3])} stopped by the operator") from None
                    return 124, (out or "") + f"\n[timed out after {timeout_s:.0f} s]", time.monotonic() - started, True
        return proc.returncode, out or "", time.monotonic() - started, False

    def available(self) -> Tuple[bool, str]:
        if shutil.which(self.lake) is None and not os.path.isabs(self.lake):
            return False, "lake is not on PATH (install elan: https://github.com/leanprover/elan)"
        if not (self.lean_dir / "lean-toolchain").is_file():
            return False, f"{self.lean_dir} has no lean-toolchain (is repo the fork checkout?)"
        return True, (self.lean_dir / "lean-toolchain").read_text(encoding="utf-8", errors="replace").strip()

    def build_modules(self, modules: List[str], timeout_s: float = 3600) -> Tuple[bool, str]:
        """lake build of the project modules a step imports (once per step)."""
        wanted = [m for m in modules if m != "Mathlib" and not m.startswith("Mathlib.")]
        if "PEqualNP.Defs" not in wanted:
            wanted.insert(0, "PEqualNP.Defs")
        code, out, _, _ = self._run([self.lake, "build", *wanted], timeout_s)
        return code == 0, out[-3000:]

    def missing_modules(self, modules: List[str]) -> List[str]:
        """Project modules (PEqualNP.*) with no file in the clone."""
        out = []
        for m in modules:
            base = self.lean_dir / m.replace(".", "/")
            if m.startswith("PEqualNP.") and not base.with_suffix(".lean").is_file() and not base.is_dir():
                out.append(m)
        return out

    def missing_in_output(self, output: str) -> List[str]:
        """Modules lake could not find a file for, as it reports them: an
        import of an import (no such file or directory ... file: X.lean)."""
        found: List[str] = []
        for path in re.findall(r"no such file or directory.{0,200}?file:\s*(\S+?\.lean)", output, re.S):
            p = Path(path)
            try:
                rel = p.relative_to(self.lean_dir) if p.is_absolute() else p
            except ValueError:
                rel = Path(p.name)
            name = ".".join(rel.with_suffix("").parts)
            if name and name not in found:
                found.append(name)
        return found

    def cache_get(self, timeout_s: float = 3600) -> Tuple[bool, str]:
        """lake exe cache get: Mathlib's prebuilt files for the clone's
        Mathlib version (a new version otherwise builds for hours)."""
        code, out, _, timed_out = self._run([self.lake, "exe", "cache", "get"], timeout_s)
        return code == 0 and not timed_out, out[-3000:]

    def check_file(self, source: str, name: str, scratch: Path, audit_name: str, extra: str, timeout_s: float) -> Dict[str, Any]:
        """Writes source + extra to scratch/name and runs lake env lean on it."""
        scratch.mkdir(parents=True, exist_ok=True)
        path = scratch / name
        path.write_text(source + "\n" + extra, encoding="utf-8")
        code, out, elapsed, timed_out = self._run([self.lake, "env", "lean", str(path)], timeout_s)
        self.check_times.append(elapsed)
        del self.check_times[:-500]
        ok, audit = parse_axioms(out, audit_name)
        return {"exit_code": code, "timed_out": timed_out, "elapsed_s": round(elapsed, 2), "output": out[-6000:],
                "errors": error_lines(out), "axioms_ok": ok, "audit": audit}

    def check_helper(self, source: str, scratch: Path, timeout_s: float) -> Dict[str, Any]:
        result = self.check_file(source, "Helper.lean", scratch, "research_result", "#print axioms research_result\n", timeout_s)
        result["passed"] = result["exit_code"] == 0 and result["axioms_ok"] is True
        return result

    def check_candidate(self, source: str, gap: Dict[str, Any], scratch: Path, timeout_s: float) -> Dict[str, Any]:
        module = gap["module"]
        extra = f"example : {gap['statement']} := {module}\n#print axioms {module}\n"
        result = self.check_file(source, "Candidate.lean", scratch, module, extra, timeout_s)
        result["passed"] = result["exit_code"] == 0 and result["axioms_ok"] is True
        return result

    def diagnose(self, source: str, scratch: Path, timeout_s: float, name: str = "Scratch.lean") -> Dict[str, Any]:
        """The executor's lean action: compile a file, report diagnostics."""
        result = self.check_file(source, name, scratch, "", "", timeout_s)
        result["passed"] = result["exit_code"] == 0
        return result

    def upstream_checker(self, tree: Path, file_rel: str, statement: str, node: str, timeout_s: float = 2700) -> Dict[str, Any]:
        """node tools/check-lean.mjs FILE statement.txt check, in a tree that
        holds the file at its path. Absent node or script: skipped."""
        script = tree / "tools" / "check-lean.mjs"
        if shutil.which(node) is None:
            return {"ran": False, "passed": None, "output": f"{node} is not installed; the upstream checker was skipped"}
        if not script.is_file():
            return {"ran": False, "passed": None, "output": "tools/check-lean.mjs is not in the checkout; skipped"}
        statement_path = tree / "statement.txt"
        statement_path.write_text(statement + "\n", encoding="utf-8")
        try:
            code, out, elapsed, timed_out = self._run([node, str(script), file_rel, "statement.txt", "check"], timeout_s, cwd=tree)
        finally:
            try:
                statement_path.unlink()
            except OSError:
                pass
        verdict = None
        for line in reversed(out.splitlines()):
            if line.startswith("ACCEPTED"):
                verdict = True
                break
            if line.startswith("REJECTED") or line.startswith("FAULT"):
                verdict = False
                break
        if verdict is None:
            verdict = code == 0
        return {"ran": True, "passed": verdict, "exit_code": code, "elapsed_s": round(elapsed, 1), "timed_out": timed_out,
                "output": out[-4000:]}
