"""Host readings and alerts: the GPU through nvidia-smi, desktop notifications
through notify-send, both optional and both polled or called with a timeout."""

from __future__ import annotations

import shutil
import subprocess
import time
from typing import Any, Dict


def gpu_status() -> Dict[str, Any]:
    exe = shutil.which("nvidia-smi")
    if exe is None:
        return {"present": False}
    try:
        proc = subprocess.run([exe, "--query-gpu=name,utilization.gpu,memory.used,memory.total,temperature.gpu",
                               "--format=csv,noheader,nounits"], capture_output=True, text=True, timeout=5)
    except (OSError, subprocess.SubprocessError):
        return {"present": False}
    if proc.returncode != 0 or not proc.stdout.strip():
        return {"present": False}
    parts = [p.strip() for p in proc.stdout.strip().splitlines()[0].split(",")]
    if len(parts) < 5:
        return {"present": False}

    def num(text: str) -> float:
        try:
            return float(text)
        except ValueError:
            return 0.0

    return {"present": True, "name": parts[0], "util_pct": num(parts[1]), "mem_used_mb": num(parts[2]),
            "mem_total_mb": num(parts[3]), "temp_c": num(parts[4]), "time": time.time()}


def notify(title: str, body: str, urgency: str = "normal") -> bool:
    exe = shutil.which("notify-send")
    if exe is None:
        return False
    try:
        subprocess.run([exe, "-u", urgency, "-a", "dense-dragonslayer", title[:120], body[:400]], timeout=5,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    except (OSError, subprocess.SubprocessError):
        return False
    return True


def load_average() -> float:
    try:
        with open("/proc/loadavg", "r", encoding="utf-8") as stream:
            return float(stream.read().split()[0])
    except (OSError, ValueError, IndexError):
        return 0.0
