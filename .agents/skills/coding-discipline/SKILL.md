---
name: coding-discipline
description: Use BEFORE writing or editing any function in source code (any language - C, C++, Swift, Python, TS, Java, Kotlin, Rust, Go, others). Forces a re-read of the cardinal HARD rules (single-exit, no bool-ok flag, WHY-only comments, no change-narration, match-neighbours, no-new-dep) before the edit. Triggered by "implement X", "fix bug in Y", "refactor Z", "add function", "write code", "edit a source file", "modify implementation". Do NOT trigger on README/docs/markdown/JSON/YAML edits - those are not source code in this project's sense.
---

# coding-discipline

A TRIPWIRE. When you are about to write or edit source code, it fires so
you re-load the discipline BEFORE your fingers move. The discipline is
HARD: not preference, not "where applicable", not negotiable per-edit.

## Step 1 - Read the cardinal rules

You MUST read `./.agents/memory/cardinal-rules.md` before writing or
editing source code in this repo. Skip nothing. It is short on purpose.

It gives you, imperative, with WRONG/RIGHT examples:

- Rule 1: Single entry, single exit per function.
- Rule 2: No invented `bool ok` / `int rc` / `done` flags.
- Rule 3: Comments carry WHY, never WHAT, never narrate the change.
- Rule 4: Explanations are short and live in the right place.
- Rule 5: Match neighbouring code first.
- Rule 6: No new dependency without surfacing it first.

Plus a pre-save self-check you MUST tick before declaring an edit done.

## Step 2 - Read deeper context if the task needs it

The cardinal rules are the WHAT. These explain the WHY and add
per-language detail. Read once per major task; they reshape how you write.

1. `coding-philosophy.md` - Dijkstra/Hoare reasoning, side-by-side diffs,
   decomposition by responsibility.
2. `single-exit-discipline.md` - the bool-ok anti-pattern in depth; the
   "data-shaped goto" framing; per-language piggyback recipes.
3. `project-style.md` - concrete per-language rules. Greenfield-only; in
   existing files MATCH NEIGHBOURING CODE.
4. `dependency-discipline.md` - read BEFORE any `import` / `require` /
   `pip install` / `cargo add` / `go get`.

## Step 3 - Run the pre-save self-check

The self-check is in `cardinal-rules.md`. Tick every box before you save.
If any answer is wrong, fix the code - do NOT save first and patch later.

## When you cannot satisfy a rule

Rare but real. STOP. Tell the user: "I considered N decompositions, each
had problem X." Be concrete. Let the user decide whether to accept the
exception or capture a missing nuance via `template-evolves`. "Tried for
30 seconds" does not count - try three decompositions first.

## For legacy code that violates the rules

Do not "fix in passing." Route to the right skill:

- `refactor-to-discipline` - 8-step recipe for tangled legacy code into
  single-exit/decomposed shape without losing functionality.
- `sese` - the rigorous version with proof + bench-parity gate per commit,
  for load-bearing functions where every transform must be provably
  behavior-preserving.
- `polish-file` - narrow per-file polish (nesting, length, naming, dead
  code) for files already SESE-clean.
- `birds-eye-view` - whole-project triage sweep; dispatches per-file fixes
  to fresh subprocess agents.

This skill is for writing/editing one function at a time. The skills above
are for sweeping shape-changes across a function or file.
