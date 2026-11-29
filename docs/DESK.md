# The desk, and the rules the worker enforces

The source is https://pequalnp.com/join.txt (read on November 24, 2026)
and the fork's CONTRIBUTING.md; both change, and the worker follows the
desk's own answers where they differ. The upstream repository is
`open-goat/pequalnp-proofs` (it moved there from
`brilliant-hq/pequalnp-proofs`); your contribution fork is
`<handle>/pequalnp-proofs` unless the Setup plate names another.

## Endpoints (python/dragonslayer/desk.py)

| call | when |
|---|---|
| `GET /desk/next?handle=H[&hard=1][&another=1]` | `run` with no step held, `take_step` |
| `POST /desk/beat?lease=ID` | every `lease.beat_interval_s` (600 s; the lease lasts 20 minutes past a beat, six hours in all); 410 ends the step |
| `GET /desk/step?gap=ID` | available as `Desk.step_state` (a courtesy check, never a gate) |
| `POST /desk/release?lease=ID&reason=R` | `release` with a reason, `mark_submitted` (`submitted`), the six-hour ceiling (`out_of_time`) |

Requests are spaced `lease.request_gap_s` (5 s) apart. A `gap` is refused
before any file is written when its `id`, `module` and `file` do not agree
(`L-<prog>-<n>` must give `PEqualNP.Outside.L_<prog>_<n>` and
`lean/PEqualNP/Outside/L_<prog>_<n>.lean`) or its imports are not plain
module names.

## The file rules (python/dragonslayer/lean.py, `precheck`)

Refused before Lean runs (rules a, c, d of join.txt and CONTRIBUTING.md):

- imports only at the top, plain `import Some.Module` lines, only
  `Mathlib`, `Mathlib.*` and the step's listed modules; the word `import`
  nowhere else, comments included;
- no `sorry`, `admit`, `axiom`, `native_decide`, `initialize`, `macro`,
  `syntax`, `notation`, `elab`, `unsafe` anywhere, comments included;
- no `#` anywhere (no `#eval`, `#print`, no `#` headings in comments);
- no double quote anywhere (no string literals);
- `set_option` only `maxRecDepth`, `maxHeartbeats`, `synthInstance.maxSize`,
  `synthInstance.maxHeartbeats`, each as its own line `set_option NAME
  NUMBER in`; attributes only `@[simp]` and `@[local simp]`; no
  `attribute [...]` command;
- helpers inside `namespace PEqualNP.Outside.L_x_n ... end
  PEqualNP.Outside.L_x_n` (or `..._aux`, or a name below either); outside
  the block only imports, `open`, the options, comments and the one
  theorem, with its full name, last in the file, declared exactly once;
  `namespace`, `section` and `end` at column 0, each `end` naming what it
  closes;
- the exact header `theorem <module> : <statement> :=` with the posted
  statement verbatim (whitespace normalized);
- no numeral of more than 20 digits; UTF-8; at most 512 KiB.

Noted but not refused (the checker still judges the file; it then waits
for a person): an own `instance`, `structure`, `inductive` or `class`; a
`@[simp]` helper; non-ASCII bytes.

Then `lake env lean` on a scratch copy with `example : <statement> :=
<module>` and `#print axioms <module>` appended; the audit must show no
axiom beyond `propext`, `Classical.choice`, `Quot.sound`. Then, when
Node.js is present, the project's checker: `node tools/check-lean.mjs
<file> statement.txt check` in the publication clone, the same program
the pull request runs.

## Publication

One branch named after the step, one commit holding one added file at
`gap.file`, author `handle <noreply>`, pushed to the fork. The pull
request is opened by you (`gh pr create --repo open-goat/pequalnp-proofs
--head <handle>:<step> --base main --title <step> --body ''`; Controls
copies it with your handle filled in); the
description is not read by the project, except the optional credit lines
`**X handle**: @name` and `**LinkedIn profile**: URL`. Then `mark
submitted`. The verdict is a comment on the pull request within about
twenty minutes: ACCEPTED, REJECTED (the reason in the linked run) or FAULT
(their machine; checked again). A rejected file can be fixed and pushed
to the same branch by hand.

## Not supported

Reductions (`R_<prog>_<n>_<k>.lean`, reason `reduced`) and search shards
(`shard`, `shard_spec`, reason `exhausted` with the program's sha256). A
shard assignment is shown on the step plate and worked as a step.
