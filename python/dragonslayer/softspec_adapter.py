"""SoftSpec (PROP-009 / INV-055) speculative multi-path Tier-0 adapter for dense-dragonslayer.

Provides pure-stdlib N3a deterministic precheck + N6 alpha/commutative symmetry collapse
over parallel speculative Lean 4 tactic branches so only mechanically distinct, precheck-clean
candidates reach pinned `lake env lean` + `#print axioms` verification.
"""

from __future__ import annotations

import hashlib
import re
from dataclasses import dataclass

_FORBIDDEN_WORDS = (
    "sorry",
    "admit",
    "axiom",
    "unsafe",
    "implemented_by",
    "native_decide",
)
_KEYWORDS = frozenset({
    "theorem", "lemma", "def", "by", "intro", "intros", "exact", "rw", "simp",
    "rfl", "omega", "ring", "linarith", "apply", "have", "cases", "induction",
    "Prop", "Nat", "Int", "Bool", "fun", "forall", "exists",
})
_IDENT_RE = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
_COMM_OP_RE = re.compile(r"\b([A-Za-z0-9_]+)\s*(\+|\*|=)\s*([A-Za-z0-9_]+)\b")


@dataclass(frozen=True)
class SpeculativeBranchResult:
    branch_id: int
    n3a_trit: int          # 0 = pruned, 1 = surviving candidate
    prune_reason: str      # "none", "n3a_precheck", "n6_duplicate"
    n6_canon_hash: str


def n3a_lean_precheck(lean_src: str) -> bool:
    """Fast deterministic Tier-0A guard rejecting forbidden escapes and unbalanced delimiters."""
    if not lean_src or not lean_src.strip():
        return False
    for word in _FORBIDDEN_WORDS:
        if re.search(rf"\b{word}\b", lean_src):
            return False
    if "@[extern" in lean_src or "opaque " in lean_src:
        return False
    stacks = {"(": ")", "[": "]", "{": "}"}
    closers = set(stacks.values())
    st: list[str] = []
    for ch in lean_src:
        if ch in stacks:
            st.append(stacks[ch])
        elif ch in closers:
            if not st or st.pop() != ch:
                return False
    return len(st) == 0


def n6_canonical_hash(lean_src: str) -> str:
    """Exact N6 canonical hash: whitespace strip + de Bruijn alpha-renaming + commutative sort."""
    def _alpha(text: str) -> str:
        mapping: dict[str, str] = {}
        def repl(m: re.Match[str]) -> str:
            tok = m.group(0)
            if tok in _KEYWORDS:
                return tok
            if tok not in mapping:
                mapping[tok] = f"v{len(mapping)}"
            return mapping[tok]
        norm = " ".join(text.split())
        return _IDENT_RE.sub(repl, norm)

    a1 = _alpha(lean_src)
    def _sort_comm(m: re.Match[str]) -> str:
        lhs, op, rhs = m.group(1), m.group(2), m.group(3)
        return f"{rhs} {op} {lhs}" if lhs > rhs else f"{lhs} {op} {rhs}"
    a2 = _COMM_OP_RE.sub(_sort_comm, a1)
    a3 = _alpha(a2)
    return hashlib.sha256(a3.encode("utf-8")).hexdigest()[:16]


def filter_speculative_wave(candidates: list[str]) -> tuple[list[SpeculativeBranchResult], list[int]]:
    """Run Tier-0A (N3a) + Tier-0B (N6) pruning over a wave of 64..256 Lean candidate branches."""
    results: list[SpeculativeBranchResult] = []
    survivors: list[int] = []
    seen_hashes: set[str] = set()

    for idx, src in enumerate(candidates):
        if not n3a_lean_precheck(src):
            results.append(SpeculativeBranchResult(idx, 0, "n3a_precheck", ""))
            continue
        ch = n6_canonical_hash(src)
        if ch in seen_hashes:
            results.append(SpeculativeBranchResult(idx, 0, "n6_duplicate", ch))
            continue
        seen_hashes.add(ch)
        results.append(SpeculativeBranchResult(idx, 1, "none", ch))
        survivors.append(idx)

    return results, survivors
