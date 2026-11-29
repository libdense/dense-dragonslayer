# Instructions for agents

This file is for an agent helping on a pequalnp.com step by hand, beside
the dense-dragonslayer worker. For changes to dense-dragonslayer itself,
follow CONTRIBUTING.md.

## Helping on a step by hand

The worker holds the step; you may work in its job directory beside it:

    <state_dir>/jobs/<step>-<tag>/
        assignment.json           the desk's gap: statement, module, file, imports, context, dead ends
        workspace/Candidate.lean  the draft (the worker's executor edits it too; coordinate with Pause)
        workspace/notes.md        the running notes, read by the planner
        workspace/reference/      the project's definitions (lean/PEqualNP without Outside)
        rounds/*.json             what every round established
        feedback                  the last candidate check

The rules of the one file are in docs/DESK.md; `python3 -m dragonslayer
precheck workspace/Candidate.lean --step <step>` checks them without Lean.
Lean: `cd <repo>/lean && lake env lean <path>/Candidate.lean` (with
`example : <statement> := <module>` and `#print axioms <module>` appended
to a copy, as the worker does). Pause the worker from the canvas while you
edit `Candidate.lean`; press Run again and the next candidate round sees
your draft, and the host checks it after any round that changes it. A
checked proof is announced in the canvas; the push, the pull request and
marking the step submitted stay with the operator.

Only the Lean file in the pull request counts: notes, chats and the job
directory are not read by the desk.

The same steps, as a skill: skills/pequalnp-step/SKILL.md.
