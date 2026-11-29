"""Containment for what the models run, without a container engine.

A Python trial or a shell command from the executor runs as a child of the
daemon under three layers, all unprivileged and all from the kernel:

1. a user and network namespace (util-linux `unshare -r -n`), so the child
   has no network at all; when unshare is missing or refused, the run is
   marked "network: host" in the record and the event log says so;
2. Landlock (ABI 1 or newer, Linux 5.13+): the child may read the system
   directories and the toolchain, and may write only inside its working
   directory; everything else on the host is refused, for the child and
   anything it starts;
3. rlimits: address space, CPU seconds, file size, process count; and a
   wall clock deadline that kills the whole process group;
4. a read-only home (`sandbox.ro_paths`, default the user's home): in a
   private mount namespace (`unshare -m`, with the user namespace) the
   home is bind-mounted onto itself read-only, with the work directory
   bound writable on top. This covers what Landlock ABI 1 and 2 do not
   (truncate(2) by path arrived in ABI 3), and is a second layer on newer
   kernels.

The child runs with a clean environment (PATH, HOME under the work dir,
LANG=C). The same module is the child-side wrapper: `python3 -I -m
dragonslayer.sandbox --rw DIR --ro DIR ... -- COMMAND` applies the rules
to itself and execs the command. Lean checks are not run here: `lake` needs
the toolchain and its caches, and a Lean file that passed the precheck
(no # commands, no initialize, no macro/elab/syntax) runs nothing at
compile time. See docs/CONFINE.md. This file imports only the standard
library so the child can run it with `python3 -I <path>`.
"""

from __future__ import annotations

import ctypes
import os
import resource
import shutil
import signal
import struct
import subprocess
import sys
import time
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Sequence

SYS_CREATE, SYS_ADD, SYS_RESTRICT = 444, 445, 446
CREATE_RULESET_VERSION = 1
RULE_PATH_BENEATH = 1
PR_SET_NO_NEW_PRIVS = 38
FS_EXECUTE, FS_WRITE_FILE, FS_READ_FILE, FS_READ_DIR = 1 << 0, 1 << 1, 1 << 2, 1 << 3
FS_ABI1_ALL = (1 << 13) - 1
FS_REFER, FS_TRUNCATE, FS_IOCTL_DEV = 1 << 13, 1 << 14, 1 << 15
READ_ONLY = FS_EXECUTE | FS_READ_FILE | FS_READ_DIR
FILE_RIGHTS = FS_EXECUTE | FS_WRITE_FILE | FS_READ_FILE | FS_TRUNCATE | FS_IOCTL_DEV
SYSTEM_RO = ("/usr", "/bin", "/sbin", "/lib", "/lib32", "/lib64", "/etc", "/opt", "/proc", "/sys", "/dev/urandom", "/dev/random")
SYSTEM_RW = ("/dev/null", "/dev/zero", "/dev/full", "/dev/tty")
OUTPUT_LIMIT_DEFAULT = 6000


class SandboxError(Exception):
    pass


def landlock_abi() -> int:
    if not sys.platform.startswith("linux"):
        return 0
    try:
        libc = ctypes.CDLL(None, use_errno=True)
        version = libc.syscall(SYS_CREATE, None, ctypes.c_size_t(0), ctypes.c_uint32(CREATE_RULESET_VERSION))
    except (OSError, AttributeError):
        return 0
    return version if version > 0 else 0


def _handled(version: int) -> int:
    rights = FS_ABI1_ALL
    if version >= 2:
        rights |= FS_REFER
    if version >= 3:
        rights |= FS_TRUNCATE
    if version >= 5:
        rights |= FS_IOCTL_DEV
    return rights


def apply_landlock(read: Sequence[str], write: Sequence[str]) -> int:
    """Restricts the calling process; returns the ABI used, 0 when none."""
    version = landlock_abi()
    if version < 1:
        return 0
    libc = ctypes.CDLL(None, use_errno=True)
    handled = _handled(version)
    size = 16 if version >= 4 else 8
    attr = struct.pack("QQQ", handled, 0, 0)[:size]
    buffer = ctypes.create_string_buffer(attr, len(attr))
    ruleset = libc.syscall(SYS_CREATE, buffer, ctypes.c_size_t(size), ctypes.c_uint32(0))
    if ruleset < 0:
        raise SandboxError(f"landlock ruleset refused: {os.strerror(ctypes.get_errno())}")
    try:
        rules = [(p, False) for p in read] + [(p, True) for p in write]
        for path, writable in rules:
            real = os.path.realpath(path)
            if not os.path.exists(real):
                continue
            fd = os.open(real, os.O_PATH | os.O_CLOEXEC)
            try:
                access = handled if writable else READ_ONLY
                if not os.path.isdir(real):
                    access &= FILE_RIGHTS
                rule = ctypes.create_string_buffer(struct.pack("=Qi", access & handled, fd), 12)
                if libc.syscall(SYS_ADD, ruleset, RULE_PATH_BENEATH, rule, ctypes.c_uint32(0)) != 0:
                    raise SandboxError(f"landlock rule for {real} refused: {os.strerror(ctypes.get_errno())}")
            finally:
                os.close(fd)
        if libc.prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0:
            raise SandboxError(f"no_new_privs refused: {os.strerror(ctypes.get_errno())}")
        if libc.syscall(SYS_RESTRICT, ruleset, ctypes.c_uint32(0)) != 0:
            raise SandboxError(f"landlock restrict_self refused: {os.strerror(ctypes.get_errno())}")
    finally:
        os.close(ruleset)
    return version


def unshare_available(flags: Sequence[str] = ("-r", "-n")) -> bool:
    """True when `unshare FLAGS true` works for this user (user namespaces on)."""
    exe = shutil.which("unshare")
    if exe is None:
        return False
    try:
        result = subprocess.run([exe, *flags, "true"], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL, timeout=10)
    except (OSError, subprocess.SubprocessError):
        return False
    return result.returncode == 0


MS_RDONLY, MS_REMOUNT, MS_BIND, MS_REC, MS_PRIVATE = 1, 32, 4096, 16384, 1 << 18


def _mount(source: Optional[str], target: str, flags: int) -> None:
    libc = ctypes.CDLL(None, use_errno=True)
    src = source.encode() if source is not None else None
    if libc.mount(src, target.encode(), None, ctypes.c_ulong(flags), None) != 0:
        raise SandboxError(f"mount {target}: {os.strerror(ctypes.get_errno())}")


def readonly_tree(ro_paths: Sequence[str], rw_paths: Sequence[str]) -> List[str]:
    """In a private mount namespace: each ro path is bound onto itself, the
    rw paths under it are bound onto themselves, then the ro bind is
    remounted read-only (that flag is set on the top mount only, so the rw
    binds below stay writable). Returns the paths made read-only."""
    done: List[str] = []
    _mount(None, "/", MS_REC | MS_PRIVATE)
    for ro in ro_paths:
        ro = os.path.realpath(ro)
        if not os.path.isdir(ro):
            continue
        _mount(ro, ro, MS_BIND | MS_REC)
        for rw in rw_paths:
            rw = os.path.realpath(rw)
            if rw == ro or rw.startswith(ro + os.sep):
                _mount(rw, rw, MS_BIND | MS_REC)
        _mount(None, ro, MS_REMOUNT | MS_BIND | MS_RDONLY)
        done.append(ro)
    return done


def python_package_root() -> str:
    return os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


class Sandbox:
    """Runs commands in a work directory under the layers above."""

    def __init__(self, settings: Dict[str, Any], extra_read: Optional[List[str]] = None) -> None:
        self.settings = settings
        self.extra_read = list(extra_read or [])
        self.landlock_mode = settings.get("landlock", "auto")
        self.network = settings.get("network", "none")
        self.abi = landlock_abi()
        self.unshare = unshare_available() if self.network == "none" else False
        ro = settings.get("ro_paths", ["~"])
        self.ro_paths = [os.path.realpath(os.path.expanduser(p)) for p in (ro if isinstance(ro, list) else [ro]) if p]
        self.mountns = bool(self.ro_paths) and unshare_available(("-r", "-m") + (("-n",) if self.unshare else ()))
        # a PID namespace: when the command ends, everything it started ends
        # with it (without one, `setsid cmd &` outlives the run, keeps
        # writing in the workspace and can hold the output pipes open)
        self.pidns = (self.unshare or self.mountns) and unshare_available(("-r", "-p", "-f", "--kill-child"))
        if self.landlock_mode == "on" and self.abi < 1:
            raise SandboxError("sandbox.landlock is on but this kernel has no Landlock")
        if self.landlock_mode == "off":
            self.abi = 0

    def describe(self) -> Dict[str, Any]:
        return {
            "landlock_abi": self.abi,
            "landlock": "on" if self.abi >= 1 else "off",
            "network": "none" if self.unshare else "host",
            "unshare": self.unshare,
            "pid_namespace": self.pidns,
            "ro_home": self.ro_paths if self.mountns else [],
            "memory_mb": self.settings.get("memory_mb", 4096),
        }

    def run(self, argv: Sequence[str], workdir: Path, timeout_s: float, output_limit: int = OUTPUT_LIMIT_DEFAULT,
            stdin_text: str = "", stop: Optional[Callable[[], bool]] = None) -> Dict[str, Any]:
        """Runs argv with workdir writable; returns a bounded record."""
        workdir = Path(workdir).resolve()
        workdir.mkdir(parents=True, exist_ok=True)
        home = workdir / "home"
        home.mkdir(exist_ok=True)
        s = self.settings
        env = {
            "PATH": "/usr/local/bin:/usr/bin:/bin",
            "HOME": str(home),
            "LANG": "C",
            "LC_ALL": "C",
            "PYTHONDONTWRITEBYTECODE": "1",
            "PYTHONIOENCODING": "utf-8",
            "TMPDIR": str(workdir),
            "DRAGONSLAYER_SANDBOX": "1",
        }
        wrapper: List[str] = []
        if self.unshare or self.mountns:
            wrapper = ([shutil.which("unshare") or "unshare", "-r"] + (["-n"] if self.unshare else []) + (["-m"] if self.mountns else [])
                       + (["-p", "-f", "--kill-child"] if self.pidns else []) + ["--"])
        child = [sys.executable, "-I", os.path.abspath(__file__),
                 "--memory-mb", str(int(s.get("memory_mb", 4096))),
                 "--cpu-s", str(int(s.get("cpu_s", 300))),
                 "--file-mb", str(int(s.get("file_mb", 64))),
                 "--nproc", str(int(s.get("nproc", 256))),
                 "--landlock", "on" if self.abi >= 1 else "off",
                 "--rw", str(workdir)]
        if self.mountns:
            for path in self.ro_paths:
                child += ["--ro-tree", path]
        for path in self.extra_read:
            child += ["--ro", path]
        child += ["--", *argv]
        started = time.monotonic()
        timed_out = False
        try:
            proc = subprocess.Popen(wrapper + child, cwd=str(workdir), env=env, stdin=subprocess.PIPE,
                                    stdout=subprocess.PIPE, stderr=subprocess.PIPE, start_new_session=True)
        except OSError as exc:
            return {"exit_code": 127, "timed_out": False, "stdout": "", "stderr": f"cannot start: {exc}", "elapsed_s": 0.0,
                    "network": "none" if self.unshare else "host"}
        stopped = False
        deadline = started + timeout_s
        data: Optional[bytes] = stdin_text.encode("utf-8")
        while True:
            try:
                out, err = proc.communicate(input=data, timeout=0.5)
                break
            except subprocess.TimeoutExpired:
                data = None  # communicate sends the input once
                stopped = bool(stop is not None and stop())
                if stopped or time.monotonic() > deadline:
                    timed_out = not stopped
                    try:
                        os.killpg(proc.pid, signal.SIGKILL)
                    except OSError:
                        pass
                    try:
                        out, err = proc.communicate(timeout=10)
                    except subprocess.TimeoutExpired:
                        # a process outside the group still holds the pipes
                        # (no PID namespace here): leave it, keep the worker
                        out, err = b"", b"[the command left a process holding its output; it was abandoned]"
                    break
        elapsed = time.monotonic() - started
        code = proc.returncode if proc.returncode is not None else -1
        if code < 0:
            code = 128 - code
        return {
            "exit_code": code,
            "timed_out": timed_out,
            "stopped": stopped,
            "stdout": _bound(out, output_limit),
            "stderr": _bound(err, output_limit),
            "elapsed_s": round(elapsed, 3),
            "network": "none" if self.unshare else "host",
        }


def _bound(data: bytes, limit: int) -> str:
    text = data.decode("utf-8", errors="replace")
    if len(text) > limit:
        half = limit // 2
        return text[:half] + "\n[... output cut ...]\n" + text[-half:]
    return text


def _child_main(argv: List[str]) -> int:
    """The in-child side: limits, Landlock, exec."""
    memory_mb, cpu_s, file_mb, nproc = 4096, 300, 64, 256
    landlock = "on"
    rw: List[str] = []
    ro: List[str] = []
    ro_tree: List[str] = []
    i = 0
    while i < len(argv):
        a = argv[i]
        if a == "--":
            i += 1
            break
        value = argv[i + 1] if i + 1 < len(argv) else ""
        if a == "--memory-mb":
            memory_mb = int(value)
        elif a == "--cpu-s":
            cpu_s = int(value)
        elif a == "--file-mb":
            file_mb = int(value)
        elif a == "--nproc":
            nproc = int(value)
        elif a == "--landlock":
            landlock = value
        elif a == "--rw":
            rw.append(value)
        elif a == "--ro":
            ro.append(value)
        elif a == "--ro-tree":
            ro_tree.append(value)
        else:
            sys.stderr.write(f"sandbox: unknown option {a}\n")
            return 125
        i += 2
    command = argv[i:]
    if not command:
        sys.stderr.write("sandbox: no command\n")
        return 125
    try:
        for limit, value in ((resource.RLIMIT_AS, memory_mb << 20), (resource.RLIMIT_CPU, cpu_s),
                             (resource.RLIMIT_FSIZE, file_mb << 20), (resource.RLIMIT_NPROC, nproc),
                             (resource.RLIMIT_CORE, 0)):
            soft, hard = resource.getrlimit(limit)
            wanted = value if hard == resource.RLIM_INFINITY else min(value, hard)
            resource.setrlimit(limit, (wanted, wanted if hard == resource.RLIM_INFINITY else hard))
    except (ValueError, OSError) as exc:
        sys.stderr.write(f"sandbox: rlimit: {exc}\n")
    if ro_tree:
        try:
            readonly_tree(ro_tree, rw)
        except SandboxError as exc:
            sys.stderr.write(f"sandbox: {exc}\n")
            return 125
    if landlock == "on":
        read = list(SYSTEM_RO) + ro + [sys.prefix, sys.base_prefix] + [p for p in sys.path if p]
        write = list(SYSTEM_RW) + rw
        try:
            apply_landlock(read, write)
        except SandboxError as exc:
            sys.stderr.write(f"sandbox: {exc}\n")
            return 125
    try:
        os.execvp(command[0], command)
    except OSError as exc:
        sys.stderr.write(f"sandbox: cannot run {command[0]}: {exc}\n")
        return 127
    return 0


if __name__ == "__main__":
    sys.exit(_child_main(sys.argv[1:]))
