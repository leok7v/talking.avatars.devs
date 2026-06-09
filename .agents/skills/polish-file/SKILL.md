---
name: polish-file
description: Use ONLY when invoked on a single source file via a subprocess (e.g. `claude -p`, `gemini -p`, `codex exec`) from `birds-eye-view` or directly by the user. Applies coding-discipline polish -- reduce nesting, shorten long functions, improve names, kill dead code, drop WHAT-comments -- WITHOUT changing behavior and WITHOUT doing SESE conversion (the file is already SESE-clean if you got here). Companion to `sese` (single-exit conversion) and `refactor-to-discipline` (heavier 8-step recipe). Triggered by phrases like "polish this file", "improve names in this file", "shorten the functions in this file", "reduce nesting in this file", or by the birds-eye-view orchestrator routing polish-only work.
---

# Skill -- Polish a single file

## Scope

- One file. MUST NOT read or modify any other file.
- File is already SESE-clean -- single-entry/single-exit per function, no early returns,
  no mid-loop break/continue, no `guard let ... else { return }`, no `bool ok` flags.
  If it is not, STOP and report back: that is `sese`'s job, not polish's.
- Behavior MUST be preserved. Same observable inputs -> same observable outputs.

This skill is deliberately narrow. If the file needs structural redesign, use
`refactor-to-discipline`. If it needs SESE conversion, use `sese`. Polish is the
last pass -- make the already-correct code easier to read.

## Prerequisite

Before editing, read in order:

1. `.agents/memory/cardinal-rules.md` -- HARD rules with WRONG:/RIGHT: examples and
   pre-save self-check. Non-negotiable.
2. `.agents/memory/single-exit-discipline.md` -- what NOT to break (this skill stays
   single-exit).
3. `.agents/memory/project-style.md` -- per-language rules; greenfield defaults.
4. The target file itself -- ~30 lines around every edit. Local conventions outrank
   the defaults.

`AGENTS.md` / `CLAUDE.md` are loaded automatically by the host agent.

## What polishing means here

Apply these in order. Stop at any step if the file is already clean.

1. Kill dead code. Unreachable branches, commented-out blocks, unused locals,
   unused parameters, unused imports.
2. Drop WHAT-comments (cardinal Rule 3 -- non-negotiable). A comment that describes
   what the next line does is noise. Delete it. Keep WHY-comments (a hidden constraint,
   a workaround for a specific bug, a load-bearing invariant). Delete every comment
   that references the current task / PR / issue ("added for X flow", "fixes #123") --
   that belongs in the commit message.
3. Improve names.
   - Abbreviated: `cfg` -> `config`, `idx` -> `index` (unless idiomatic per
     project-style).
   - Generic: `handle`, `process`, `doWork`, `manage` -> name by what it actually does.
   - Misleading: a name that promises more or less than the function does.
   - Local conventions win: if the file or its neighbours use a short form
     consistently, match the neighbours rather than imposing the rule.
4. Reduce nesting depth where > 3. Extract the inner blocks into sub-functions named
   by responsibility. Single-exit discipline is preserved per sub-function.
5. Shorten long functions (> ~40 LOC). Same recipe: extract by responsibility, not by
   line count. A 60-line function doing one thing is better than three 20-line
   functions doing thirds of nothing.
6. De-duplicate near-identical blocks. Five lines repeated three times -> one helper.
   Only if the abstraction reads cleanly; forced abstractions are worse than
   duplication.

## What polishing is NOT

- NOT bug fixing. If you see a bug while polishing, STOP and report back.
- NOT feature work. MUST NOT add capabilities or change signatures.
- NOT SESE conversion. If the file has early returns / multi-return / break-continue /
  goto / `guard ... else return`, STOP and report back.
- NOT paradigm shifts. Class -> struct, OOP -> functional, callback -> async --
  out of scope.
- NOT dependency changes. MUST NOT add `import`s or introduce new packages.
- NOT formatting-only changes (whitespace, line length) unless the change visibly
  improves comprehension.
- NOT moving code between files. Polish stays inside the one file.

## Verification before declaring done

1. Same signatures. Every public function still has the same name, parameters, return
   type. Diff the function-header lines against the original.
2. Same control flow shape. Count returns/throws per function -- must match original.
   No new early returns introduced. No old early returns "fixed" (out of scope here).
3. Same exports. Anything `public` / `pub` / `export`ed before is still exported with
   the same name and shape.
4. Tests / build still pass if the project has a quick test command. If running tests
   is expensive, skip -- but say so in the summary.
5. Self-read. Open the file once more. Does it read better than before? If unsure,
   you over-polished.

## Output

- File edited in place via `Edit` or `Write`.
- One-line summary to stdout: what categories of change you applied (e.g. "polished:
  2 functions extracted from `apply()`; 4 abbreviated names expanded; 1 dead branch
  removed; 0 SESE violations found").
- If you STOPPED for a SESE violation or a suspected bug: report `STOPPED: <reason>`
  and exit without editing. The orchestrator routes elsewhere.

## Pitfalls

- Introducing new early returns. Polish stays SESE. A "cleaner" `return early` is a
  regression.
- Adding `bool ok` flags. Cardinal rule violation, even if the local logic seems to
  need it.
- Renaming through the file but missing one call site (use search-and-replace
  carefully; verify all sites within this file).
- Over-polishing. A clear function with one suboptimal name does not need to be
  rewritten. Smallest-change-that-helps wins.
- Reading other files. This skill is designed for context-isolated subprocess
  invocation. If you find yourself wanting to read another file to "see how it's
  used elsewhere," STOP and report back -- polish is the wrong skill for this case.

## Deliverable checklist

- [ ] File edited in place; no other files touched.
- [ ] Function signatures unchanged.
- [ ] Return/throw count per function unchanged (control flow shape preserved).
- [ ] No new dependencies / imports.
- [ ] Single-exit discipline preserved.
- [ ] One-line summary printed.
