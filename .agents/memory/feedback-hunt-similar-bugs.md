---
name: when you find one bug, hunt for similar - but prove each match IS a bug
description: Bugs cluster. The same coder (human or agent) makes the same kind of mistake throughout a codebase, so finding one instance is a strong signal that other instances exist. After fixing any bug, name the pattern and scan the rest of the code for siblings before declaring resolved. SISTER RULE - before "fixing" any sibling-hunt match, prove it IS a bug and not load-bearing asymmetry the original algorithm depends on. The two rules together: hunt aggressively, then verify each hit before "consistifying" it away. Generalises to style violations, missed tests, discipline lapses too.
type: feedback
---

When you find a bug, treat it as a sample, not a singleton. The same
coder (human or agent) makes the same kind of mistake throughout the
codebase. The state-aliasing bug in function X is unlikely to be the
only state-aliasing bug. The off-by-one in loop A is unlikely to be
the only off-by-one. The unchecked NULL in caller P is unlikely to be
the only unchecked NULL.

This applies especially after refactoring. The transformation that
introduced the bug in function X probably introduced the same bug
shape in function Y if Y went through the same transform. Step-by-step
recipes (e.g., the `refactor-to-discipline` skill's 8 steps) tend to
produce clustered bugs because the same step's blind-spot fires every
time that step runs.

## What to do after finding a bug

1. **Fix the immediate bug.**
2. **NAME the bug pattern in one sentence.** "Removing the early
   return left two paths both assigning to the same out-parameter;
   last write wins instead of first." "Removing `continue` left a
   `proceed` flag turned false too late; one subsequent statement
   still ran on the now-skipped iteration." Specific enough that a
   grep-able fingerprint falls out of the description.
3. **Search the codebase** (grep, ripgrep, AST search, whatever
   fits) for syntactic neighbours of the bug pattern. Start narrow
   (the same file), widen (the same module), widen again (the whole
   project) if cheap.
4. **Read each match in context** to confirm whether the same bug
   shape applies. Most won't; a few will.
5. **If yes, fix.** Same recipe each time, so the fix is fast once
   you've nailed the pattern.
6. **If no, note WHY this match is not a bug.** The negative cases
   sharpen your understanding of the pattern boundary, and you can
   point at them in code review when someone proposes a similar
   change.
7. **Only after the hunt comes back clean** (or with all instances
   fixed) declare the original bug resolved. The hunt IS part of the
   fix, not a follow-up.

## Common bug patterns worth named-hunting

Not exhaustive; each codebase has its own taste in mistakes. These
recur often enough to call out:

- **Single-exit refactor state-aliasing.** Two former early-return
  paths now both assign to the same out-parameter or result
  variable; last write wins. Hunt: every multi-branch function
  that a recent refactor touched.
- **Continue-removal proceed-leak.** A loop iteration's `proceed = false`
  set too late or guarded too narrowly, so subsequent body still
  mutates state. Hunt: every loop the recipe converted.
- **Off-by-one range error.** `<` vs `<=` after an index base
  change. Hunt: every comparison against a length / count / capacity
  in the touched region.
- **Double-free / double-close.** Cleanup runs twice on a path that
  used to early-return. Hunt: every cleanup helper called from a
  refactored branch.
- **Use-after-free.** Refactor moved the cleanup before its last
  use. Hunt: every pointer used after a free / close / unref.
- **Missing NULL / nil / None check.** Refactor inlined a function
  that used to do the check; the check is gone. Hunt: every dereference
  of the now-inlined value.
- **Wrong sentinel return.** Error path returns 0 instead of -1 (or
  the inverse); happens-to-work only for callers that don't check.
  Hunt: every error path return statement in the touched code.
- **Deadlock or lock-order inversion.** Refactor split or merged
  critical sections without considering the lock order. Hunt:
  every `lock` / `mutex` / `Lock()` call in the touched region.
- **Off-by-one error.** Range or index loop bounds.
  Hunt: every loop in the touched region.
- **Returning a stale local reference.** A reference / pointer / view
  to a stack-local or arena-local that the caller will use after the
  scope ends. Hunt: every return that returns a pointer or view
  type computed from local data.

## Sister rule: before "fixing" an asymmetry, prove it isn't load-bearing

The bug-hunt rule above gives you a list of suspicious-looking matches.
The next instinct is to "make them consistent" by fixing the apparent
asymmetries. Resist that instinct until you have proof the asymmetry is
unintentional.

Asymmetries between two-helpers-that-look-like-they-should-be-symmetric
are often DELIBERATE, encoding a load-bearing detail of the original
algorithm that the original author put there on purpose. A naive "let
me make these consistent" pass can erase the deliberate asymmetry and
introduce a regression that the test suite may not catch (because the
original tests passed with the asymmetric behavior, and your new
symmetric behavior happens to also pass them by coincidence).

Concrete cases that recur in practice:

- Two parser helpers that look like they should both consume trailing
  whitespace; only one does. Reason: the other is called from a
  context where trailing whitespace is grammatically significant.
- Two formatters that look like they should both emit a trailing
  newline; only one does. Reason: the other's output is concatenated
  with another formatter's, and both newlines would produce a
  double-blank.
- Two cache lookups that look like they should both fall through to
  the same default; one returns NULL on miss, the other returns a
  sentinel. Reason: the NULL caller distinguishes "miss" from
  "present-but-empty"; the sentinel caller does not need to.
- Two state transitions that look like they should both clear a flag;
  only one does. Reason: the other's caller already cleared it, so a
  redundant clear would mask a different bug class (caller forgot to
  set it).
- Two bounds checks that look like they should both be `<=`; one is
  `<`. Reason: the `<` case has an off-by-one elsewhere that exactly
  cancels the difference; "fixing" both ends one of the two code
  paths off-by-one again.

Four-for-four false positives in a single hunt is unusual, but one or
two is common; the rule applies on every hunt.

### How to apply (before pushing any sibling-hunt fix)

1. Read the surrounding code carefully. Look for comments, asserts,
   or call sites that might explain why the asymmetry exists. The
   comment may be missing (often is) but the call sites usually
   document the intent through their own shape.
2. Check git blame / log for the commit that introduced the
   asymmetric pattern. Author + date + message often clarify. Look
   especially for "fix" / "bug" / "edge case" commits in the area.
3. Run A/B verification (per `refactor-to-discipline` skill, or
   `proofdiff` for the rigorous state-tree / pre-post / branch-
   matching analysis): make the change in a copy, compare outputs
   against a representative input set. If outputs diverge from the
   original on real inputs, the asymmetry was load-bearing - revert
   the "fix." Use proofdiff specifically when text-diff is misleading
   because the refactor renamed identifiers or restructured branches.
4. If you cannot prove the asymmetry is intentional AND cannot prove
   it is unintentional, ASK the user before fixing. This is one of
   the cases that genuinely warrants a question (per
   `feedback-evolve-not-ask.md`): the change is potentially
   irreversible-if-wrong and requires human judgment about the
   original author's intent.

### The two rules together

The bug-hunt rule says: find clusters, because the same author makes
the same mistake repeatedly.

The sister rule says: don't shoot at every shape that resembles the
cluster - some shapes are features.

Together: hunt aggressively for siblings, then verify each individual
hit before "consistifying" it away. Asymmetry-by-design is real; the
discipline is to verify, not to consistify reflexively.

## Beyond bugs: same rule for any defect class

The "find one, hunt for cluster" pattern applies anywhere a defect
surfaces:

- Code review found a style violation? Hunt for the same violation
  in the rest of the diff before approving.
- A test surfaced a missed edge case? Hunt for similar code paths
  that probably need the same edge-case test.
- A linter caught one issue? Hunt for places the linter doesn't reach
  (different file, different language, suppressed warnings) where the
  same issue may hide.
- A discipline file (single-exit, dependency, etc.) caught one
  violation in a diff? Hunt for the same shape elsewhere in the
  module.

The mental model: defects are not Poisson. They cluster because the
same author / agent / habit produced them. Treat the first one as a
sample of the cluster, not its only member.

**Why:** Leo's experience while refactoring a 600-line legacy
function with the `refactor-to-discipline` skill: A/B verification
found a state-aliasing bug. The agent then said "let me hunt for
similar patterns" and found a direct parallel elsewhere in the same
refactor. Two bugs found for the price of one hunt. Per Leo: "we all
make same mistakes all over again."

**How to apply:** as soon as a bug surfaces (you found it, A/B
verification found it, a test failed, code review flagged it), your
turn does not end with the fix. Spend a few minutes naming the
pattern in one sentence and grep-hunting for siblings across the
file, then the module, then the project. The cost of the hunt is
small; the cost of an unfound clustered bug is the next on-call
page (or the next session of the user discovering it again).

When you report back to the user after a fix, surface the hunt
result: "Fixed bug X in foo.c:120. Hunted for the same pattern
across the module and found 2 more instances at bar.c:45 and
baz.c:88; fixed both. No further matches in the project."
