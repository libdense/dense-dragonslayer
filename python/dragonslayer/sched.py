"""Arbitration of the two scarce things on one host: the GPU and the remote
budget, through libdense_sched (lanes and token buckets) when its shared
library is available, and through a Python implementation of the same
semantics when it is not.

libdense_sched is optional: libdense (a separate project with its own
license) builds it, and without it the Python implementation is used. What
one host needs arbitrated is who gets the GPU next and how fast remote
calls may go:

    lanes     strict tiers, weighted deficit round robin inside a tier:
              tier 0 is the candidate check and the verifier (a proof that
              is nearly done goes first), tier 1 the executor, tier 2 the
              planner, tier 3 background work (availability polls)
    buckets   remote_calls_per_hour tokens for the paid and relay providers,
              so a loop cannot burn a budget in a minute

The binding mirrors libdense_sched's public header (dense_sched.h); a
layout mismatch shows as wrong answers, so the self-test at the bottom
checks the documented behavior (python3 -m dragonslayer.sched LIB).
"""

from __future__ import annotations

import ctypes as C
import os
import sys
import time
from typing import Any, Dict, List, Optional, Tuple

DSC_OK, DSC_AGAIN = 0, 1
LANES = (("check", 0, 4), ("verify", 0, 2), ("execute", 1, 3), ("plan", 2, 2), ("background", 3, 1))


class LaneConfig(C.Structure):
    _fields_ = [("tier", C.c_uint32), ("weight", C.c_uint32), ("capacity", C.c_size_t), ("policy", C.c_int)]


class LaneStats(C.Structure):
    _fields_ = [("enqueued", C.c_uint64), ("drained", C.c_uint64), ("rejected", C.c_uint64), ("dropped", C.c_uint64),
                ("cost_drained", C.c_uint64), ("depth", C.c_size_t)]


class BucketConfig(C.Structure):
    _fields_ = [("capacity", C.c_uint64), ("refill_amount", C.c_uint64), ("refill_period_ns", C.c_uint64),
                ("initial_tokens", C.c_uint64)]


class Bucket(C.Structure):
    _fields_ = [("config", BucketConfig), ("tokens", C.c_uint64), ("last_refill_ns", C.c_uint64), ("started", C.c_bool),
                ("taken", C.c_uint64), ("denied", C.c_uint64)]


RUN_FN = C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_uint32, C.c_uint64, C.c_uint64)


def find_library(explicit: str = "") -> str:
    candidates = [explicit] if explicit else []
    env = os.environ.get("LIBDENSE_SCHED", "")
    if env:
        candidates.append(env)
    for root in (os.environ.get("LIBDENSE_SRC", ""), "/usr/local/lib", "/usr/lib"):
        if root:
            candidates.append(os.path.join(root, "libdense_sched", "build", "lib", "libdense_sched.so"))
            candidates.append(os.path.join(root, "libdense_sched.so"))
    for path in candidates:
        if path and os.path.isfile(path):
            return path
    return ""


class NativeSched:
    """libdense_sched through ctypes."""

    def __init__(self, path: str) -> None:
        self.lib = C.CDLL(path)
        lib = self.lib
        lib.dsc_lanes_create.argtypes = [C.POINTER(C.c_void_p), C.POINTER(LaneConfig), C.c_size_t]
        lib.dsc_lanes_create.restype = C.c_int
        lib.dsc_lanes_destroy.argtypes = [C.c_void_p]
        lib.dsc_lanes_enqueue.argtypes = [C.c_void_p, C.c_uint32, C.c_uint64, C.c_uint64]
        lib.dsc_lanes_enqueue.restype = C.c_int
        lib.dsc_lanes_drain.argtypes = [C.c_void_p, C.c_uint64, RUN_FN, C.c_void_p]
        lib.dsc_lanes_drain.restype = C.c_int
        lib.dsc_lanes_depth.argtypes = [C.c_void_p]
        lib.dsc_lanes_depth.restype = C.c_size_t
        lib.dsc_lanes_lane_stats.argtypes = [C.c_void_p, C.c_uint32]
        lib.dsc_lanes_lane_stats.restype = C.POINTER(LaneStats)
        lib.dsc_token_bucket_init.argtypes = [C.POINTER(Bucket), C.POINTER(BucketConfig)]
        lib.dsc_token_bucket_init.restype = C.c_int
        lib.dsc_token_bucket_take.argtypes = [C.POINTER(Bucket), C.c_uint64, C.c_uint64]
        lib.dsc_token_bucket_take.restype = C.c_int
        lib.dsc_token_bucket_available.argtypes = [C.POINTER(Bucket), C.c_uint64]
        lib.dsc_token_bucket_available.restype = C.c_uint64
        self.path = path
        self.lanes = C.c_void_p()
        configs = (LaneConfig * len(LANES))()
        for index, (_, tier, weight) in enumerate(LANES):
            configs[index] = LaneConfig(tier, weight, 64, 0)
        if lib.dsc_lanes_create(C.byref(self.lanes), configs, len(LANES)) != DSC_OK:
            raise RuntimeError("dsc_lanes_create failed")
        self.buckets: Dict[str, Bucket] = {}
        self._keep: List[Any] = []

    def close(self) -> None:
        if self.lanes:
            self.lib.dsc_lanes_destroy(self.lanes)
            self.lanes = C.c_void_p()

    def enqueue(self, lane: int, item: int, cost: int) -> bool:
        return self.lib.dsc_lanes_enqueue(self.lanes, lane, item, cost) == DSC_OK

    def drain(self, budget: int) -> List[Tuple[int, int, int]]:
        out: List[Tuple[int, int, int]] = []

        def run(_ctx: Any, lane: int, item: int, cost: int) -> int:
            out.append((lane, item, cost))
            return DSC_OK

        callback = RUN_FN(run)
        self.lib.dsc_lanes_drain(self.lanes, budget, callback, None)
        return out

    def depth(self) -> int:
        return int(self.lib.dsc_lanes_depth(self.lanes))

    def lane_stats(self, lane: int) -> Dict[str, int]:
        s = self.lib.dsc_lanes_lane_stats(self.lanes, lane).contents
        return {"enqueued": s.enqueued, "drained": s.drained, "rejected": s.rejected, "dropped": s.dropped, "depth": s.depth}

    def bucket(self, name: str, capacity: int, refill: int, period_s: float) -> None:
        b = Bucket()
        cfg = BucketConfig(capacity, refill, int(period_s * 1e9), capacity)
        if self.lib.dsc_token_bucket_init(C.byref(b), C.byref(cfg)) != DSC_OK:
            raise RuntimeError("dsc_token_bucket_init failed")
        self.buckets[name] = b

    def take(self, name: str, amount: int = 1, now_ns: Optional[int] = None) -> bool:
        b = self.buckets[name]
        return self.lib.dsc_token_bucket_take(C.byref(b), now_ns if now_ns is not None else time.monotonic_ns(), amount) == DSC_OK

    def available(self, name: str, now_ns: Optional[int] = None) -> int:
        b = self.buckets[name]
        return int(self.lib.dsc_token_bucket_available(C.byref(b), now_ns if now_ns is not None else time.monotonic_ns()))


class PythonSched:
    """The same semantics without the library: strict tiers, weighted
    deficit round robin inside a tier, FIFO inside a lane; token buckets."""

    def __init__(self) -> None:
        self.path = ""
        self.queues: List[List[Tuple[int, int]]] = [[] for _ in LANES]
        self.deficit = [0] * len(LANES)
        self.stats = [{"enqueued": 0, "drained": 0, "rejected": 0, "dropped": 0, "depth": 0} for _ in LANES]
        self.buckets: Dict[str, Dict[str, Any]] = {}

    def close(self) -> None:
        pass

    def enqueue(self, lane: int, item: int, cost: int) -> bool:
        if len(self.queues[lane]) >= 64:
            self.stats[lane]["rejected"] += 1
            return False
        self.queues[lane].append((item, cost))
        self.stats[lane]["enqueued"] += 1
        self.stats[lane]["depth"] = len(self.queues[lane])
        return True

    def drain(self, budget: int) -> List[Tuple[int, int, int]]:
        out: List[Tuple[int, int, int]] = []
        spent = 0
        tiers = sorted({tier for _, tier, _ in LANES})
        for tier in tiers:
            lanes = [i for i, (_, t, _) in enumerate(LANES) if t == tier]
            while any(self.queues[i] for i in lanes) and spent < budget:
                progressed = False
                for i in lanes:
                    if not self.queues[i]:
                        continue
                    self.deficit[i] += LANES[i][2]
                    while self.queues[i] and self.deficit[i] >= self.queues[i][0][1] and spent < budget:
                        item, cost = self.queues[i].pop(0)
                        self.deficit[i] -= cost
                        spent += cost
                        out.append((i, item, cost))
                        self.stats[i]["drained"] += 1
                        self.stats[i]["depth"] = len(self.queues[i])
                        progressed = True
                if not progressed and spent < budget:
                    continue
            for i in lanes:
                if not self.queues[i]:
                    self.deficit[i] = 0
            if spent >= budget:
                break
        return out

    def depth(self) -> int:
        return sum(len(q) for q in self.queues)

    def lane_stats(self, lane: int) -> Dict[str, int]:
        return dict(self.stats[lane])

    def bucket(self, name: str, capacity: int, refill: int, period_s: float) -> None:
        self.buckets[name] = {"capacity": capacity, "refill": refill, "period_ns": int(period_s * 1e9), "tokens": capacity,
                              "last": None, "taken": 0, "denied": 0}

    def _refill(self, b: Dict[str, Any], now_ns: int) -> None:
        if b["last"] is None:
            b["last"] = now_ns
            return
        periods = (now_ns - b["last"]) // b["period_ns"] if b["period_ns"] > 0 else 0
        if periods > 0:
            b["tokens"] = min(b["capacity"], b["tokens"] + periods * b["refill"])
            b["last"] += periods * b["period_ns"]

    def take(self, name: str, amount: int = 1, now_ns: Optional[int] = None) -> bool:
        b = self.buckets[name]
        self._refill(b, now_ns if now_ns is not None else time.monotonic_ns())
        if b["tokens"] >= amount:
            b["tokens"] -= amount
            b["taken"] += 1
            return True
        b["denied"] += 1
        return False

    def available(self, name: str, now_ns: Optional[int] = None) -> int:
        b = self.buckets[name]
        self._refill(b, now_ns if now_ns is not None else time.monotonic_ns())
        return int(b["tokens"])


def make(settings: Dict[str, Any]) -> Tuple[Any, str]:
    """(scheduler, description) by the sched settings."""
    mode = settings.get("libdense_sched", "auto")
    if mode == "off":
        return PythonSched(), "python fallback (libdense_sched off)"
    path = find_library(settings.get("library", ""))
    if path:
        try:
            return NativeSched(path), f"libdense_sched at {path}"
        except (OSError, RuntimeError) as exc:
            if mode == "on":
                raise
            return PythonSched(), f"python fallback ({exc})"
    if mode == "on":
        raise RuntimeError("sched.libdense_sched is on but no libdense_sched.so was found (set sched.library)")
    return PythonSched(), "python fallback (no libdense_sched.so found)"


class Arbiter:
    """What the daemon uses: lane order for pending work and remote pacing."""

    def __init__(self, settings: Dict[str, Any]) -> None:
        self.sched, self.description = make(settings)
        per_hour = max(1, int(settings.get("remote_calls_per_hour", 60)))
        self.sched.bucket("remote", per_hour, per_hour, 3600.0)
        self.lane_index = {name: index for index, (name, _, _) in enumerate(LANES)}
        self.gpu_model = ""
        self.gpu_switches = 0
        self.switch_penalty = int(settings.get("gpu_switch_penalty", 3))

    def order(self, wanted: List[Tuple[str, int]]) -> List[str]:
        """Given (lane name, cost) pairs, the order the scheduler drains them in."""
        for index, (name, cost) in enumerate(wanted):
            self.sched.enqueue(self.lane_index[name], index, max(1, cost))
        drained = self.sched.drain(1 << 30)
        return [wanted[item][0] for _, item, _ in drained]

    def remote_allowed(self) -> bool:
        return self.sched.take("remote", 1)

    def remote_available(self) -> int:
        return self.sched.available("remote")

    def note_gpu_model(self, model: str) -> int:
        """Counts a switch of the loaded GPU model (a cost the planner/executor
        pairing should avoid); returns the penalty in seconds for logging."""
        if model and self.gpu_model and model != self.gpu_model:
            self.gpu_switches += 1
            self.gpu_model = model
            return self.switch_penalty
        self.gpu_model = model or self.gpu_model
        return 0

    def snapshot(self) -> Dict[str, Any]:
        return {"engine": self.description, "remote_tokens": self.remote_available(), "gpu_switches": self.gpu_switches,
                "lanes": {name: self.sched.lane_stats(index) for index, (name, _, _) in enumerate(LANES)}}

    def close(self) -> None:
        self.sched.close()


def self_test(sched: Any) -> List[str]:
    failures: List[str] = []
    # strict tiers: lane 0 (check) before lane 2 (execute) whatever the order of arrival
    sched.enqueue(2, 10, 1)
    sched.enqueue(0, 11, 1)
    sched.enqueue(3, 12, 1)
    order = [item for _, item, _ in sched.drain(100)]
    if order != [11, 10, 12]:
        failures.append(f"tier order {order} != [11, 10, 12]")
    if sched.depth() != 0:
        failures.append("depth after drain is not 0")
    sched.bucket("t", 2, 1, 1.0)
    if not (sched.take("t", 1, 0) and sched.take("t", 1, 0)):
        failures.append("two takes from a bucket of capacity 2 failed")
    if sched.take("t", 1, 0):
        failures.append("a third take succeeded on an empty bucket")
    if sched.take("t", 1, 0) or not sched.take("t", 1, int(1.5e9)):
        failures.append("refill after one period did not give one token")
    return failures


if __name__ == "__main__":
    lib_path = sys.argv[1] if len(sys.argv) > 1 else find_library()
    engines: List[Tuple[str, Any]] = [("python", PythonSched())]
    if lib_path:
        engines.append(("native " + lib_path, NativeSched(lib_path)))
    status = 0
    for label, engine in engines:
        problems = self_test(engine)
        print(f"{label}: {'ok' if not problems else '; '.join(problems)}")
        status |= 1 if problems else 0
        engine.close()
    sys.exit(status)
