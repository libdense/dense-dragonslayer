"""dense-dragonslayer: a one-host research worker for the pequalnp.com desk.

The package is the control plane written in Python (the user-facing
orchestration): the desk protocol, the job directory, the planner /
executor / checker / verifier rounds, the model providers, the sandbox,
publication to the contribution fork and the state directory that the
C/SDL3/OpenGL canvas (src/app) reads.

Nothing here claims a theorem is proved. A candidate is "checked" when the
pinned Lean toolchain accepted it with the three standard axioms; the
project's own checker, run on the pull request, has the last word.
"""

import os as _os


def _version() -> str:
    """The tree's VERSION file (one place for the canvas and the worker)."""
    path = _os.path.join(_os.path.dirname(_os.path.abspath(__file__)), "..", "..", "VERSION")
    try:
        with open(path, "r", encoding="ascii") as stream:
            text = stream.read().strip()
        return text or "0.1.0"
    except OSError:
        return "0.1.0"


VERSION = _version()
