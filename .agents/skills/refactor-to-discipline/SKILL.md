---
name: refactor-to-discipline
description: Use when handed a legacy function or file with deep nesting, multiple early returns, sprinkled break/continue, untrustworthy comments, and other coding-discipline violations. Provides an 8-step recipe that transforms tangled code into single-entry/single-exit/decomposed shape WITHOUT losing functionality, plus the A/B verification that catches the subtle control-flow bugs the transformation always introduces. Triggered by "refactor this", "clean up this code", "this function is too long", "modernize this", "untangle this", "convert this to single-exit", "remove the early returns from this", "this function scares me".
---

# Refactor to discipline

The `coding-discipline` skill states what good code looks like. This skill states
HOW to transform existing tangled code into that shape without breaking it.

## When to use

- You have a legacy function or file that violates the discipline: long body, deep
  nesting, multiple early returns, mid-loop break/continue, comments that may or
  may not still be true.
- You are asked to refactor, clean up, modernize, or untangle code.

## When NOT to use

- New code: write it correctly the first time using `coding-discipline`. This recipe
  is for legacy.
- Trivial cleanups (rename a variable, remove dead code): just do them; do not run
  the whole recipe.
- Tangled code where the underlying algorithm is also wrong: fix the algorithm first.
  Refactoring buggy code faithfully preserves the bug.
- Load-bearing functions where every transformation must be provably
  behavior-preserving (mature C/C++ ports, ported algorithms with no test coverage,
  code paths whose regressions cost incidents): use `sese` instead. It is the
  rigorous version with theoretical line-by-line proof + bench parity gate per
  commit. Same destination shape; more rigor, less speed.

## The 8-step recipe

Strict order. Each step has one job; mixing steps creates bugs that A/B verification
catches but you would rather not cause.

### 1. Strip ALL comments

Comments lie when code shifts. Strip them all up front. Restore the still-relevant
ones in step 8.

### 2. Decompose by extracting helpers (no semantic change)

Find logical sub-units of the long function and pull them out as `static` / `private`
helpers. Do NOT change control flow yet; just extract. Goal: shrink the body of the
original function by 50-80%. Each helper takes the values it needs and returns what
its caller needs. Helpers can still have early returns and break/continue at this
stage; later steps will fix them.

### 3. Convert mid-loop `continue` to flag-and-guarded-block

For each loop containing `continue`, introduce a single-word boolean at the top of
the iteration body and gate the rest of the loop on it. Canonical name: `proceed`.
Set `true` at iteration start; set `false` at each spot where the original would
have `continue`d.

```
// before:
for (...) {
    if (cond_a) continue;
    do_x();
    if (cond_b) continue;
    do_y();
}

// after:
for (...) {
    bool proceed = true;
    if (cond_a) proceed = false;
    if (proceed) do_x();
    if (proceed && cond_b) proceed = false;
    if (proceed) do_y();
}
```

This is INTERMEDIATE. The `proceed` flag is the anti-pattern `single-exit-discipline.md`
warns against. Step 6 will eliminate it where possible. Treat step 3 as a mechanical
bridge, not a destination.

If you prefer a different name than `proceed` (`active`, `live`, `going`), pick ONE
and use it consistently. NEVER use generic-ok names (`ok`, `valid`, `done`) -- those
collide with other discipline violations.

### 4. Convert early `return`s to result-var + single-exit

For each function with multiple returns, declare a result variable near the top
initialized to the function's safest default. Replace each `return X` with
`result = X;` plus a flag that gates the rest of the body. The function now flows to
one `return result` at the bottom. Like step 3, this introduces flag-style state that
step 6 will refine.

### 5. Verify single-entry / single-exit per function

Walk each transformed function. Confirm exactly one entry and one exit. No `goto`. No
mid-loop `break` (outside `switch`) or `continue`. No early `return`. The shape must
read top-to-bottom as state mutation, with the return value computable from local
variables at the closing brace.

If a function still has early exits at this stage, you missed one in step 3 or 4;
go back.

### 6. Piggyback on existing state to eliminate the flags from steps 3-4

For each `proceed` / `result` / similar flag, ask: is there already a variable in
scope whose value carries the same information?

- If yes: delete the flag and use the existing state directly.
- If no: the flag stays as a last resort.

Examples:
- A `proceed` flag that turns false when `count == limit`: check `count < limit`
  directly in the guarded blocks; delete the flag.
- A `result = -1` for a function computing a sum: initialize `sum = 0`, accumulate,
  return `sum`; the zero value carries "no successful work" naturally.
- A `proceed` flag set false on parse error: check the error sentinel directly
  (`pos == NULL` or `errno != 0` or whatever the parser sets); delete the flag.
- A `result` for a function returning an allocated handle: the handle's NULL/non-NULL
  IS the success bit; no separate `result` needed.

Read `single-exit-discipline.md` end-to-end if you have not yet, especially the
section listing common piggyback opportunities.

### 7. Decompose further if step 6 reveals deep nesting

Flag elimination in step 6 sometimes leaves `if (existing_state) { ... }` blocks
nested 3-4 levels deep. Extract the inner blocks as additional helpers, named for
the sub-result they produce. Each new helper goes through steps 3-6 itself if it has
any complexity.

Iterate steps 6 and 7 until no flag remains that could be eliminated and no function
has more than ~3 levels of indentation.

### 8. Restore the relevant comments from step 1

Re-examine the comments stripped in step 1. For each:

- If it explains a WHY that is still true, restore it (probably with updated wording
  to match the new code shape).
- If it restates what the new code obviously does, drop it permanently.
- If it referenced now-gone control flow, drop it. The new code expresses intent in
  structure, not commentary.
- If you are unsure whether it is still true, trace the relevant code path; do not
  restore lies.

Block comments at the top of a file or major function establishing high-level intent
are usually still valid; restore them. Mid-function "this is because..." commentary
is more often stale than not.

## A/B verification (non-negotiable)

After steps 1-8, the transformed code SHOULD be functionally identical to the
original. It often is not, exactly. The transformation introduces subtle control-flow
bugs that pass type-check and look correct on inspection but produce different outputs
on edge cases.

Catch them by running BOTH the original and transformed versions against a
representative input set (real production data, recorded test cases, golden samples)
and comparing outputs byte-for-byte. Any divergence is a refactor-introduced bug;
fix it before declaring done.

In practice: keep a copy of the original function under a different name (e.g.
`f_v1`); call both with the same inputs; assert outputs match. Pin the assertion in
a test if you can. Delete `f_v1` only after the test has held for the full sample set
on at least one full run.

For a more rigorous comparison than byte-equality on outputs -- especially when the
refactor renamed variables, extracted helpers, or restructured branches such that text
diff is useless -- use the `proofdiff` skill. It works at the type / state-tree /
pre-condition / post-condition / branch-matching level and produces a verdict plus
anomaly report. Treat proofdiff like a linter: invoke routinely on every non-trivial
refactor commit pair.

When A/B finds a bug, do NOT stop at the fix. The recipe step that introduced the bug
here probably introduced the same bug shape elsewhere in the refactor. Name the bug
pattern in one sentence ("removing the early return left two paths assigning to the
same out-parameter, last write wins"), then search the rest of the refactored code for
the same shape.

For every sibling-hunt match, run A/B BEFORE "fixing" it. A sibling that looks like
the bug may be a deliberate asymmetry the original algorithm depends on. A/B is the
proof either way: divergence on real input means the asymmetry was load-bearing
(revert the "fix") OR confirms it was a real bug (commit the fix).

## Why the order matters

- Strip comments first (step 1) so they cannot mislead during structural
  transformation.
- Decompose before flow-flattening (step 2 before steps 3-4) so each sub-function is
  small enough to flow-flatten cleanly.
- Flow-flatten before piggybacking (steps 3-4 before step 6) because piggybacking
  requires the function to already be in single-exit shape. You cannot piggyback on
  state that an early return would have skipped.
- Piggyback before re-decomposing (step 6 before step 7) because piggybacking often
  eliminates the nesting that re-decomposition would have addressed; doing 7 before 6
  wastes work.
- Restore comments last (step 8) so you have the FINAL code in front of you and can
  judge each comment against the actual new shape.

## Checklist

- [ ] Step 1: comments stripped
- [ ] Step 2: helpers extracted; original function body shrunk by 50-80%
- [ ] Step 3: every `continue` replaced with `proceed = false`
- [ ] Step 4: every early `return` replaced with `result = X` + single exit
- [ ] Step 5: every function verified single-entry / single-exit (no `goto`, no
      mid-loop `break`/`continue` outside switch, no early `return`)
- [ ] Step 6: every flag from steps 3-4 examined for piggyback elimination
- [ ] Step 7: every function deeper than ~3 levels examined for further decomposition;
      iterate 6 and 7 to fixed point
- [ ] Step 8: relevant comments restored; lying or restating comments dropped
- [ ] A/B: outputs identical to original on representative input set; pinned in a test
      if feasible

If any item is unchecked, you are not done.
