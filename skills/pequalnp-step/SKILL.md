---
name: pequalnp-step
description: Work one pequalnp.com step by hand beside the dense-dragonslayer worker, inside its job directory, following the plain-file rules the project's checker enforces.
---

# Working a pequalnp step beside the worker

1. Find the job: `<state_dir>/jobs/<step>-<tag>/` (the canvas's step plate
   shows `dir`; `python3 -m dragonslayer status` shows the step).
2. Read `assignment.json` (the exact statement, module, file, imports,
   context, sketch, dead ends), `rounds/*.json` (what was established) and
   `workspace/notes.md`.
3. Pause the worker (canvas: Pause; CLI: `python3 -m dragonslayer cmd pause`).
4. Edit `workspace/Candidate.lean`. Keep the exact header
   `theorem <module> : <statement> :=`; helpers go inside
   `namespace <module> ... end <module>`; the theorem stands last at the
   top level with its full name. No sorry, admit, axiom, native_decide,
   initialize, macro, syntax, notation, elab, unsafe; no `#`; no double
   quotes; comments start with two hyphens; set_option only maxRecDepth,
   maxHeartbeats, synthInstance.maxSize, synthInstance.maxHeartbeats as
   `set_option NAME NUMBER in` above the declaration; attributes only
   @[simp] and @[local simp].
5. Check without Lean: `python3 -m dragonslayer precheck workspace/Candidate.lean --step <step>`.
   Check with Lean: copy the file, append `example : <statement> := <module>`
   and `#print axioms <module>`, run `cd <repo>/lean && lake env lean <copy>`.
   The audit must list no axiom beyond propext, Classical.choice, Quot.sound.
6. Run the worker again (Run). The next candidate round starts from your
   draft, and a changed draft is checked by the host after the round.
   A checked proof is announced in the canvas; the operator pushes, opens
   the pull request and marks it submitted.

Write what you learned into `workspace/notes.md`: the planner reads it.
