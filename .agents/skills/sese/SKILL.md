---
name: sese
description: Use when converting a function (or file of functions) from goto/break/continue/multi-return form to single-entry/single-exit (SESE) form WITHOUT changing behavior on any input. Heavyweight rigor - line-by-line proof PLUS empirical bench-parity gate per commit. Triggered by "convert this to SESE", "un-spaghetti this function", "remove the gotos", "flatten the early returns rigorously", "port this C function to SESE shape with proof". For everyday cleanup that does not need a proof, use the lighter refactor-to-discipline recipe instead. sese is for mature / complex / load-bearing code where every transform must be provably behavior-preserving and an undetected regression is costly.
---

# sese - convert a function to single-entry / single-exit

## READ FIRST (re-load this card when context fills)

WHAT: sese is the un-spaghetti pass. It converts a function from
goto/break/continue/multi-return/synthetic-flag form to single-entry/
single-exit form WITHOUT changing behavior on any input. Safety rests
on TWO levels: your line-by-line case-analysis PROOF (theoretical) and
a behavioral baseline that MUST stay byte-identical after every commit
(empirical bench-parity gate).

WHEN IT FIRES: a function has goto; or break/continue outside a loop
predicate; or multiple happy-path returns; or a synthetic bool flag not
tied to loop search-state; or >100 LOC (Swift) / >200 LOC (C) with
cyclomatic complexity >12; or it is a port from goto-heavy upstream.
For everyday cleanup that needs no formal proof, use the lighter
`refactor-to-discipline` instead. sese is the rigorous version for
load-bearing paths where a regression is expensive.

INVARIANTS (non-negotiable):
- MUST start from a clean working tree (`git status --porcelain` empty).
  If dirty, ABORT and ask the caller to commit or stash.
- MUST capture the behavioral baseline FIRST, before any edit. No
  baseline -> no gate -> do NOT run sese.
- MUST commit per function (or per tight helper cluster that changes
  together). One linear, bisectable chain.
- MUST run the bench between commits and compare to baseline.
- On parity failure: MUST `git restore .` and REDO the proof from
  scratch. MUST NOT patch the code until the bench passes - that buries
  the bug under compensating logic.
- MUST NOT rewrite history, amend prior commits, force-push, or push.
  The per-function chain IS the audit trail.
- MUST NOT skip the bench gate, even on comment-only commits.
- The PROOF is YOUR line-by-line case analysis. The bench is only the
  empirical GATE - it catches a wrong proof, it does not replace one.
- MUST NOT remove a flag the function actually needs (loop search-state,
  parser state, carry-over marker). Removing real state is a behavior
  change wearing a refactor's clothes. Classify against the Pattern
  catalog FIRST (see Appendix).

THE 6-STEP METHOD (apply in order, one mental pass each):
1. Remove all comments (restore only WHY ones at the end).
2. Decompose long functions into named helpers; recurse the 6 steps
   into each helper.
3. continue -> per-iteration predicate flag (`if (live) { ... }`).
4. early-return -> assign a single result var, fall through to one
   bottom `return result;`.
5. Verify SESE: one entry, one exit, no goto, no loop break/continue.
6. Piggy-back on existing state to kill synthetic flags (the result
   var or an existing `found` flag usually already IS the predicate).

Full method, the 10-entry KEEP/REMOVE pattern catalog, the bug catalog,
house style, storage layout, and the functional Python scripts are in
the appendices below. The first half of this file is the method; the
second half is reference.

---

## Recommended usage

Default posture: run sese on functions that meet at least one trigger.
It is not a routine formatter - each function MUST justify the cost
(read it in full, build/bench per commit, prove parity each time). For
mature paths the payoff is high; for green-field code it is zero.

Trigger conditions (any one is sufficient):

- The function has `goto`, OR uses `break`/`continue` outside a loop
  predicate, OR has more than one `return`. C/C++ validation/failure
  early-returns are NOT exempt - single-exit per `cardinal-rules.md`
  applies to C as it does to Swift; they funnel through the one bottom
  return. The sole allowed multi-return is a top-level if/else-if/else
  or switch dispatch where each terminal arm returns its own value (a
  dispatch, not a bailout - see `single-exit-discipline.md`).
- It exceeds ~100 lines (Swift) or ~200 lines (C/C++) AND cyclomatic
  complexity is above ~12. Long is a complexity smell, not length alone.
- It has `bool X = false; if (cond) X = true; ... return X;` where the
  bool is NOT the loop's search state.
- A bug fix here in the last 6 months hinged on tracing control flow
  through multiple early returns or a goto cleanup chain.
- You inherited it from a vendored / ported / machine-translated
  upstream and want it in house style.

High-value invocations (always run when triggered):

- After porting C to C++ or Swift. Ports carry the source language's
  goto-heavy idioms.
- Before adding a branch to a function whose branches already fan out
  across early returns. The new branch will not compose cleanly.
- When a function has multiple layered synthetic flags
  (`bool ok; bool processing; bool searching;`) nobody can prove
  independent any more.

Cases where sese is unhelpful: trivial functions (already SESE);
generated code (fix the generator); perf hot paths where early returns
demonstrably help branch prediction (keep original, document the
exception); any case where you cannot establish a baseline (no gate).

---

## Inputs

Three input modes:

- `sese <file>:<function_name>` - one function. The rest of the file is
  touched only for support (helper extractions, call-site collapses).
- `sese <file>` - every function in the file that meets the triggers.
- `sese <glob>` / `sese <directory> [--recursive]` - iterate matched
  files. Each file is processed independently; a parity failure in one
  reverts that file and lists it in the verdict, without blocking others.

Optional flags (orthogonal to mode):

- `--bench <command>` - the empirical parity check. After each
  per-function commit, run it and compare to the Phase 0 baseline.
  Default: `make test` if a Makefile is present, else `cargo test`,
  else `pytest`, else ABORT and ask the caller to supply one.
- `--baseline <path>` - a pre-captured baseline (md5 set, golden dir,
  snapshot). Default: capture fresh in Phase 0.
- `--commit-per-function` (default on) - one commit per function.
  Disable only when the whole pass is to be squashed.
- `--max-shrink-ratio <n>` - refuse a refactor that shrinks the function
  more than n times (default 10). A 50x shrink is a behavior-changing
  simplification, not a refactor; require a separate proof.
- `--style <repo-rules>` - house-style memo. Default: read
  `~/.skills/sese/default-style.md` if present, else the House Style
  appendix.

The skill operates on a working tree it can write. It MUST: make all
changes inside the working tree only; commit per function; run the bench
between commits and revert if parity breaks. It MAY: read any file under
the repo root; create scratch under `./.sese/`; run the caller's build/
test/bench commands. It MUST NOT: rebase, amend, or rewrite history;
push to a remote; skip the bench gate.

---

## Phase 0 - Setup

### 0.1 Snapshot the working tree

Run `git status --porcelain`. The tree MUST be clean - sese commits per
function and reverts on failure, both of which need a clean baseline. If
dirty, ABORT. Record `git_sha_start = git rev-parse HEAD`; every commit
chains off it.

### 0.2 Capture the behavioral baseline

The empirical gate is the only thing between you and a silent
regression. Capture it BEFORE any edit. With `--bench <command>`, run it
once and store output under `./.sese/baseline/`:

- Test-suite projects: capture the pass/fail summary. Gate: all tests
  still pass.
- Golden-output projects (compilers, codecs, TTS, image): run the bench,
  md5 the outputs, store under `./.sese/baseline/md5sums`. Gate: every
  md5 matches.
- Property-test projects: capture the corpus seed. Gate: same seed
  reproduces same failures.

If `--bench` was not supplied, try the conventions above; if none apply,
ABORT. Record `baseline_sha = sha256(./.sese/baseline/)` and the bench
command in `./.sese/<stamp>/meta.json`.

### 0.3 Inventory the candidate functions

Scan the input files for functions matching the triggers:

| Trigger | How to detect |
|---------|---------------|
| `goto` present | grep for a leading `goto ` |
| `break` outside switch and outside loop-predicate | parse the body, list breaks, check the enclosing loop condition |
| `continue` | grep for a leading `continue;` |
| Multiple happy-path returns | parse body, count returns not under a validation guard |
| Over the size threshold | line count from header to closing brace |
| Synthetic flag | `bool X = false; ... X = true; ... X = false;` outside a clear loop-predicate context |
| Cyclomatic complexity > 12 | count branch points (`if`, `else if`, `for`, `while`, `case`, `&&`, `||`, `?:`, `catch`) |

Output an ordered list of `(file, function, triggers)` to
`./.sese/<stamp>/sese-state.md`. Order matters: process the SMALLEST
functions first to build confidence in the gate.

### 0.4 Inherited context

If the caller provided a style memo or prior SESE log under
`./.sese/baseline-state.md`, parse and use it. Otherwise the House Style
appendix applies.

---

## Phase 1 - Classify (one function at a time)

For each candidate, do the per-function pass. Steps 1.1-1.5 happen
BEFORE any code is written.

### 1.1 Read the whole function

End to end. SESE is not pattern matching - each function has its own
logical skeleton and you cannot transform what you have not understood.
If it is over 200 lines and calls functions you have not read, read
those too (one indirection deep is usually enough).

### 1.2 Identify the purpose

Write it in one sentence in `proof.md`: "Looks up a stem in the dict
chain and returns the phoneme string, or empty if not found." If you
cannot write that sentence, the function is doing too much; decompose
first (Phase 2).

### 1.3 Classify every control-flow construct

Walk the body and tag every `goto`, `break`, `continue`, `return`, and
every `bool X = false`. Classify each:

| Construct | Sub-type | Treatment |
|-----------|----------|-----------|
| `goto cleanup;` | resource cleanup | replicate cleanup at each fail site; happy path single return |
| `goto retry;` | loop-restart | rewrite as an outer `while (retrying)` loop |
| `goto fail;` | error exit | replace with set `rc = -1; do cleanup` then fall through |
| `break;` in loop | predicate IS the result | KEEP - loop predicate uses it directly |
| `break;` in loop | abandon iteration, unrelated cleanup | introduce a `done` flag, convert to predicate termination |
| `continue;` | skip this iteration | per-iteration predicate flag; body becomes `if (flag && cond) { ... }` |
| early `return` (validation) | C/C++ failure path | REMOVE - assign an error result, fall through to the one bottom return; validation is NOT exempt (`cardinal-rules.md`) |
| early `return` (happy path) | result found, exit now | replace with `result = ...;`, fall through to one bottom return |
| `bool X = false` | loop search-state | KEEP - flag IS the search state |
| `bool X = false` | parser/state-machine | KEEP - flag IS real state (e.g. `last_was_unstress`) |
| `bool X = false` | single-pass accumulator | KEEP if the alternative is N separate any_of passes |
| `bool X = false` | layered on existing state | REMOVE - use the existing variable's terminal value |

Classification is the most important step. A SESE refactor that removes
a legitimate state flag - one the function actually needs - is a
behavior change wearing a refactor's clothes. The Pattern catalog
(Appendix) enumerates the cases; route every construct to one.

### 1.4 Identify the result variable

Most happy-path returns become assignments to a single result variable
returned once at the bottom. Find the variable the function ALREADY
needs - the result, the accumulator, the optional being built, the
return code. Its terminal value at the single exit is the post-condition.

MUST NOT invent a synthetic `bool ok = true`. That is goto wearing a
hat - a parallel state machine on top of the real state. If no existing
variable can carry the answer you MAY declare one, but flag it in
`proof.md` and justify it. Rare.

### 1.5 Sketch the new control flow

In `proof.md`, write the post-pass skeleton:

```
fn name(args) -> ResultType {
    ResultType result = <default>;  // or use existing var
    if (precondition_1) {
        // happy path 1
        result = ...;
    } else if (precondition_2) {
        // happy path 2
        result = ...;
    }
    return result;
}
```

Every original exit (early return, goto target, mid-function break) MUST
map to a branch in the new skeleton. If you cannot match every original
exit, do NOT proceed to Phase 2.

---

## Phase 2 - Decompose

Long functions decompose into helpers BEFORE they get straightened.
SESE-cleaning a 1200-line function in one pass breeds week-long bugs.
Break it into 5-10 sub-tasks, lift each to a helper, then SESE-clean the
helpers and the now-small orchestrator.

### 2.1 Find natural sub-tasks

Blocks that: compute one well-defined intermediate value; have a small
interface (<=4 inputs, <=3 outputs); reference no more than ~3 of the
enclosing function's locals. A 200-line block reading 12 locals is NOT a
sub-task - it is a tangle. Un-tangle it (rename/restructure until its
interface shrinks) or leave it inline.

### 2.2 Extract helpers

| Helper shape | When | Mechanism |
|--------------|------|-----------|
| Free static function | Pure computation, no member-state | `static T foo(...)` in the same TU |
| Private member function | Calls members, uses `this->` | add to the header's private section |
| Lambda with capture | One-off, lifetime tied to caller | `auto foo = [&](...) { ... };` |
| Free function + callback | Helper dispatches back to caller methods | `auto cb = [&](...) { return this->bar(...); };` then `foo(..., cb)` |
| Struct return | Helper produces 3+ outputs | a small `struct FooResult { ... };` near it |

Decomposition is a PURE code transform - no behavior change. The
orchestrator shrinks, the file gains a few small helpers, total LOC
drops because deep indentation uncrumples. If your decomp ADDS LOC, you
are decomposing wrong.

### 2.3 Worked example

`phonemizeText(...)` was 1274 lines processing input through ~18 stages.
After decomposition: 18 private members, one per stage
(`expandNumberToken`, `applyPosContextOverride`, `applyInterWordTFlap`,
... `applyAtEndOverride`); `phonemizeText` itself becomes a 35-line thin
orchestrator. Parity is now N+1 separate, tractable proofs.

### 2.4 Shared logic - parameterise, do not duplicate

If two helpers do almost the same thing, parameterise with a small flag:

```c++
void detectStemPatternForSuffix(
    const std::string& stem,
    bool include_cvrc,           // true for -ing, false for -ed
    /* outputs */) const;
```

One `bool include_cvrc` is fine. A four-bool flag-soup parameter list is
a smell - the helpers are not actually variations of one thing.

### 2.5 Avoid premature decomposition

A function under ~150 lines that already reads top-to-bottom does not
need splitting. Decompose only when you can NAME a natural sub-task. A
helper named `processNextChunkPart1` because you ran out of names is a
forced split.

---

## Phase 3 - The six-step method

After Phase 2 the function and its helpers are small enough to clean.
Apply the six steps in order; each is a separate mental pass.

### Step 1 - Remove all comments

All of them. Paste them into `proof.md` to restore later. Comments mix
"what this does", "why this does it", and "TODO from 2019" - your eye
stops seeing the actual structure. Restore the WHY ones at the end; most
WHAT comments and TODOs will not come back. Net comment count drops.

### Step 2 - Decompose into helpers

This was Phase 2. The method is recursive: apply the six steps to each
extracted helper, then return to the orchestrator.

### Step 3 - continue -> per-iteration predicate flag

Introduce one flag named for the loop's purpose (`keep_going`, `done`,
`consumed`, `matched`, `live`):

```c++
for (auto& item : items) {
    bool live = true;
    if (live && skip_condition_1) { live = false; }
    if (live && skip_condition_2) { live = false; }
    if (live) {
        // the work that used to follow the continue
    }
}
```

Each `continue` condition becomes a `live = false`. With ONE skip and
ONE work block this collapses to `if (!skip) { ... }` and the flag drops
out. Use the flag form only for 2+ skip points or a post-loop
`if (live) { ... }`.

### Step 4 - get rid of early returns

Pick a result variable, default it, assign it in each branch that used
to early-return, fall through to one `return result;`:

```c++
// Before
std::string lookup(const std::string& key) {
    if (key.empty()) return "";
    auto it = primary_.find(key);
    if (it != primary_.end()) return it->second;
    auto jt = secondary_.find(key);
    if (jt != secondary_.end()) return jt->second;
    return "";
}

// After
std::string lookup(const std::string& key) {
    std::string result;
    if (!key.empty()) {
        auto it = primary_.find(key);
        if (it != primary_.end()) {
            result = it->second;
        } else {
            auto jt = secondary_.find(key);
            if (jt != secondary_.end()) {
                result = jt->second;
            }
        }
    }
    return result;
}
```

C/C++ validation and failure-path early returns (alloc failure,
cannot-open-file, bad argument) are NOT exempt. They too become
`result = <error>;` assignments that fall through to the single bottom
return, exactly as the C example in `cardinal-rules.md` collapses its two
validation returns. Single-exit applies to C. The only escape is the one
in `cardinal-rules.md`: when single-exit genuinely cannot be met (state
machine, FFI bridge, hot loop), STOP and surface it, do not quietly keep
the early return.

### Step 5 - single entry, single exit

After step 4 you are mostly there. Verify: one `{` opening the body, one
`return` at the bottom, no goto, no loop break/continue (those went in
step 3). The Swift form is stricter: even validation failure funnels
through the single bottom return - `var result = default`, assign on
success, leave at default on failure.

### Step 6 - piggy-back on existing state to kill synthetic flags

This is what separates a real SESE refactor from a mechanical one. After
steps 3-4 the function compiles and passes the bench but probably has a
synthetic flag like `bool result_set = false; ... return result_set ?
result : default`.

The function was probably ALREADY encoding "did we succeed" in an
existing variable (the result, a loop `found` flag, the optional being
built). Pull that up, default it, and drop the synthetic flag:

```c++
// Step 4 output (synthetic flag layered on result):
std::string lookup(...) {
    std::string result;
    bool got_result = false;
    if (!key.empty()) {
        auto it = primary_.find(key);
        if (it != primary_.end()) {
            result = it->second;
            got_result = true;
        } else { /* ... */ }
    }
    return got_result ? result : "";
}

// Step 6 output (result IS the predicate):
std::string lookup(...) {
    std::string result;
    if (!key.empty()) {
        auto it = primary_.find(key);
        if (it != primary_.end()) { result = it->second; }
        else { /* ... */ }
    }
    return result;  // empty string IS "not found"
}
```

At each transform, PROVE the new code's pre/post-conditions for every
block match the original. If you cannot prove it, do NOT save the file -
re-read until you can. Bench parity is the empirical check, not the
proof; the proof is your line-by-line case analysis. Pattern-matching
against how similar code used to look is how subtle bugs creep in.
Lesson from real work: an `active` flag fell through two
non-exclusive paths and caused a double `pos += advance`; the fix is
`if / else if` to make exclusivity syntactic. Bench-md5 caught it.

---

## Phase 4 - Idiom cleanup

After the six steps the function is SESE-clean but its idioms may be
sub-optimal. These small mechanical transforms each improve readability
without changing semantics.

### 4.1 Predicate-first loop-flag idiom

Compute the flag at the TOP of the body, then act on it:

```c++
// Worse - reader scans the body to find where matched flips
for (int di = 0; DIPHS[di] && !matched; di++) {
    if (pair == DIPHS[di]) {
        ph_codes.erase(si, 1);
        ph_codes.insert(si-1, 1, '\'');
        matched = true;
    }
}

// Better - the flag's value is legible at the iteration boundary
for (int di = 0; DIPHS[di] && !matched; di++) {
    matched = pair == DIPHS[di];
    if (matched) {
        ph_codes.erase(si, 1);
        ph_codes.insert(si-1, 1, '\'');
    }
}
```

The extra store is usually optimised out; the readability win is real.

### 4.2 Replace flag-flip loops with std algorithms

Nearly always wins:

| Original shape | Replacement |
|----------------|-------------|
| `bool found = false; for (auto& x : c) if (pred(x)) found = true;` | `bool found = std::any_of(c.begin(), c.end(), pred);` |
| `bool all = true; for (auto& x : c) if (!pred(x)) all = false;` | `bool all = std::all_of(c.begin(), c.end(), pred);` |
| `bool none = true; for (auto& x : c) if (pred(x)) none = false;` | `bool none = std::none_of(c.begin(), c.end(), pred);` |
| `for (auto& x : c) if (pred(x)) { hit = x; break; }` | `auto it = std::find_if(c.begin(), c.end(), pred); if (it != c.end()) hit = *it;` |
| `for (auto& x : c) accumulate += x.field;` | `std::accumulate(c.begin(), c.end(), 0, [](int a, auto& x){ return a + x.field; });` |
| "find first marker, stop" | `auto stop = std::find_if(c.begin(), c.end(), is_marker); g.insert(g.end(), c.begin(), stop);` |
| "replace first occurrence of from with to" | a `replaceFirstChar(s, from, to)` utility |
| "scan a string for any vowel" | a `hasAnyVowelLetter(s)` utility |
| "find first stress marker" | `s.find_first_of("',")` |

### 4.3 Direct-boolean-expression idiom

When a flag is set true in one branch and left false otherwise, compute
the boolean:

```c++
// Worse
bool is_pct_word = false;
if (token.text.front() == '%') { is_pct_word = true; }
// Better
bool is_pct_word = token.text.front() == '%';
```

Two parallel branches set the same flag:

```c++
// Worse
bool add_e = false;
if (matches_addition_list) { add_e = true; }
if (matches_cvr_pattern) { add_e = true; }
// Better
bool add_e = matches_addition_list || matches_cvr_pattern;
```

Branches sharing a sub-expression - factor the shared predicate:

```c++
// Better
bool at_schwa_pos = insert_pos != npos && is_schwa(ph[insert_pos]);
bool needs_suppress = (ph[0] == '%') || (secondary_pos != npos);
bool suppress = at_schwa_pos && needs_suppress;
```

### 4.4 If/else-if chain replacing a fan-out flag

```c++
// Worse
bool handled = false;
if (flag.A) { /* ... */ handled = true; }
else if (flag.B) { /* ... */ handled = true; }
if (!handled) { /* default */ }

// Better
if (flag.A) { /* ... */ }
else if (flag.B) { /* ... */ }
else { /* default */ }
```

The `handled` flag is synthetic. Verify no case had multiple branches
intentionally both running (if so the original had non-exclusive
predicates and the fix is more than a refactor).

### 4.5 Line-break collapse

Multi-line wraps exist BECAUSE the line was too long, not as a default.
After renaming/extraction, collapse lines that now fit <=79, in order:

1. 3-line single-statement if bodies -> `if (cond) { stmt; }`.
2. 2-line variable declarations -> one line.
3. 2-line call continuations -> one line.
4. Trailing-operator wraps that complete the statement -> one line.

Automate with a string-aware Python script (Appendix). Run repeatedly
until it finds no candidates - each round opens further candidates as
lines drop below the threshold. String-aware matters: do NOT collapse
lines whose operator lives inside a string literal, e.g. a `<<`
stream-insertion chain.

### 4.6 Single-line `if (cond) { stmt; }` over the 3-line form

In C/C++/Swift prefer the dense single-line form when <=79 cols. It is
diff-friendly and visually groups predicate with action. The 3-line form
is only for multi-statement bodies or lines over 79.

### 4.7 Decorative-Unicode-in-comments sweep

Comments are ASCII (House Style). Replace decorative glyphs with ASCII:
arrow glyphs -> `->` `<-` `<->`; check glyph -> `OK`; cross glyph ->
`FAIL` or `X`; em-dash -> `--` or `-`; ellipsis glyph -> `...`; fancy
quotes -> straight; bullet glyph -> `*` or `-`; box-drawing -> `+ - |`.

PRESERVE Unicode that is semantic CONTENT of the comment (IPA phonemes
in a phonemizer, Greek in a math kernel, an operator the comment is
about). PRESERVE Unicode in string literals (functional data, display
strings). Code is OK with Unicode; comments are not. Use a string-aware
comment finder (Appendix) so the replacement runs only inside `//`,
`/* */`, `#`, and Python docstring ranges.

---

## Phase 5 - Verify (per function)

After each function's transformation, before committing:

### 5.1 Build

Run the build. Any compile error means the transform was wrong - revert
and re-think. Do NOT push through "easy fixes"; a fix that does not
correspond to a step in the transformation log is a behavior change in
disguise.

### 5.2 Run the bench

Run `--bench <command>`, compare to baseline. Golden-output: md5 the
artefacts, diff against `./.sese/baseline/md5sums` - the diff MUST be
empty. Test-suite: every previously-passing test MUST still pass.
Property: every previously-clean seed MUST stay clean.

### 5.3 If parity holds, commit

```
style(<module>): batch N - <one-line summary>

<2-5 lines: the transformation, the pattern from the catalog or idiom
cleanup, any non-obvious case the proof required.>
```

No `Co-Authored-By` trailers unless the caller asks. The commit is part
of the audit trail.

### 5.4 If parity does NOT hold, revert

`git restore .` to drop the changes. Write the failure and the breaking
diff to `./.sese/<stamp>/per-function/<fn>/bench-result.txt` and add the
function to the "needs human review" list.

MUST NOT iterate on a parity-failing transform in place. The proof was
wrong; REDO the proof from scratch. Patching-until-it-passes buries a
one-line bug under three lines of compensating logic.

### 5.5 Move to the next function

Process in Phase 0.3 order, smallest first. After every ~5-10 commits,
STOP and re-read the cumulative diff. The proof is per-function, but
mistakes propagate (e.g. a renamed helper called from a function
committed three commits ago). Catch propagation early.

---

## Phase 6 - Commit cadence and audit

- One commit per function (or per tight helper cluster that must change
  together). A long linear chain is easy to bisect.
- Batch the same idiom across many functions in one file into one commit
  when the diff is still auditable in one sitting (under ~300 lines).
- NEVER amend. Per-function commits are the audit trail. If a bug in
  commit N+3 was introduced in commit N, REVERT N+3, N+2, N+1, N in
  order, redo the proof for N, and replay.
- Squash only at the very end and only if the caller explicitly asks. A
  25-commit chain of `style(foo): batch <N>` is the desired output;
  squashing to one commit hides the per-function structure.

---

## Outputs

Storage layout under `./.sese/`:

```
./.sese/
+- RESULT.md            <- latest verdict if all proofs passed
|                          OR MISTAKES.md if any function failed parity
+- baseline/            <- behavioral fingerprint (Phase 0), persisted
|  +- md5sums           <- bench artefacts and their md5s
|  +- corpus/           <- input corpus that fed the bench
|  +- outputs/          <- reference outputs (golden files)
+- <stamp>/             <- per-run archive (immutable)
|  +- sese-state.md     <- per-function transformation log
|  +- inputs/           <- pre-pass source files
|  +- outputs/          <- post-pass source files
|  +- per-function/
|  |  +- <fn1>/
|  |  |  +- before.txt
|  |  |  +- after.txt
|  |  |  +- transformations.md  <- the six-step log
|  |  |  +- proof.md            <- case-by-case behavior-preservation
|  |  |  +- bench-result.txt
|  |  +- <fn2>/ ...
|  +- verdict.md        <- copy of RESULT.md / MISTAKES.md
|  +- sese-skill.md     <- copy of the skill file used this run
|  +- meta.json         <- {mode, stamp, files, baseline_sha, bench_cmd}
```

Only one of `RESULT.md` / `MISTAKES.md` exists at the top level at a
time. The terminal verdict summarises: functions cleaned + their
commits; functions left alone (no triggers); functions reverted (parity
broke, needs human review); residual synthetic flags retained with their
pattern classification (so a reader sees why each stayed).

---

## Quick reference card (for the impatient executor)

1. Working tree clean? If not, ABORT.
2. Capture baseline: `--bench <cmd>` runs once, stores md5s / pass-set.
3. Inventory candidates (Phase 0.3). Sort smallest-first.
4. For each candidate function:
   a. Read it end to end.
   b. Write the purpose in one sentence.
   c. Classify every goto/break/continue/return/`bool X = false`
      against the Pattern catalog.
   d. Pick a result variable from existing state. Do NOT invent
      `bool ok`.
   e. Sketch the new SESE skeleton in `proof.md`.
   f. Decompose into helpers if large.
   g. Apply the six steps: strip comments -> decompose -> replace
      continues -> drop early returns -> single-exit -> piggy-back.
   h. Idiom cleanup: predicate-first loops, std algorithms, direct
      boolean expressions, if/else-if collapse, line-break collapse,
      single-line if, decorative-Unicode sweep.
   i. Build. Bench. Parity holds -> commit. Parity breaks ->
      `git restore`, log the failure, move on.
5. Per-function commits, NEVER amend. Squash only at the end, only if
   asked.
6. Watch the bug catalog: stale flag, stale key, cross-container
   iterator UB, fall-through after early-return removal, double-increment
   from active flag, "restoring symmetry" between asymmetric helpers.
7. The proof is per-function case analysis. Bench-md5 is the empirical
   check; your line-by-line argument is the proof. Bench breaks -> the
   proof was wrong -> redo it, do NOT patch until the bench passes.

---

# Appendix

The first half above is the actionable method. Everything below is
reference: the pattern catalog (the judgment calls), the bug catalog,
house style, and the functional Python scripts.

## Appendix A - Pattern catalog (the judgment calls)

The most important reference for non-trivial cases. Every Phase 1.3
classification routes to one of these. Knowing which pattern applies is
the difference between a correct refactor and a behavior change.

### Pattern 1 - Loop predicate where the flag IS the search state

```c++
bool found = false;
for (size_t i = 0; i < items.size() && !found; i++) {
    if (matches(items[i])) {
        result = items[i];
        found = true;
    }
}
```

KEEP. The flag IS the search state; the predicate `!found` terminates
the search. Removing it either runs the loop to the end (perf regression
on large `items`) or forces a `std::find_if` rewrite (fine when the body
is trivial, adds complexity when it has side effects).

Indicators: predicate uses the flag; body sets it true exactly once
alongside other state; the flag's value at loop exit IS the answer.

### Pattern 2 - Parser state-machine flag

```c++
bool last_was_unstress = false;
while (i < len) {
    char c = pstr[i];
    if (c == '%' || c == '=') {
        last_was_unstress = true;
    } else if (c == '\'' || c == ',') {
        last_was_unstress = false;
    } else {
        // consume code, may check last_was_unstress
    }
}
```

KEEP. The flag tracks "what kind of marker did we last see", set and
reset by different character classes. Real parser state; removing it
changes behavior.

Indicators: flag is set true AND false at different points (not init +
single true); different token classes trigger different transitions; the
flag is consumed where it was not set (carries state across iterations).

### Pattern 3 - Single-pass accumulator (3+ flags)

```c++
bool has_atend = false;
bool has_pause = false;
bool has_u2_plus = false;
for (size_t ri = 1; ri < parts.size(); ri++) {
    if (parts[ri] == "$atend") { has_atend = true; }
    if (parts[ri] == "$pause") { has_pause = true; }
    if (parts[ri] == "$u2+") { has_u2_plus = true; }
}
```

KEEP if the alternative is 3+ separate `std::any_of` calls each
re-scanning `parts`. Single-pass is O(n); the three-pass form is O(3n)
and splits one logical operation into three. Threshold: 2 flags lean to
`any_of`; 3+ flags lean to keeping the single-pass accumulator. No hard
rule - choose for readability.

### Pattern 4 - Pending-marker carry-over flag

```c++
bool unstressed = false;
bool secondary_next = false;
while (i < ph.size()) {
    char c = ph[i];
    if (c == ',') {
        secondary_next = true;
        i++;
    } else if (c == '%' || c == '=') {
        unstressed = true;
        i++;
    } else {
        std::string code = read_code(i);
        if (is_vowel(code)) {
            if (secondary_next) { /* ... */ secondary_next = false; }
            else if (unstressed) { /* ... */ unstressed = false; }
            else { /* ... */ }
        }
        i += code.size();
    }
}
```

KEEP. The flags carry markers from punctuation to the next vowel where
they are consumed - the standard "pending prefix" parser pattern.
Removing them needs two-pass logic that pre-resolves markers, much
harder to read for the same semantics.

### Pattern 5 - Synthetic flag layered on top of existing state

```c++
bool handled = false;
if (flag.A) { do_A(); handled = true; }
else if (flag.B) { do_B(); handled = true; }
else if (flag.C) { do_C(); handled = true; }
if (!handled) { do_default(); }
```

REMOVE. The canonical synthetic-flag antipattern. `handled` encodes
"did any of A/B/C match?" which the if/else-if chain already encodes.
Convert to:

```c++
if (flag.A) { do_A(); }
else if (flag.B) { do_B(); }
else if (flag.C) { do_C(); }
else { do_default(); }
```

Real example from `storeDictionaryEntry`: 8 branches each set
`handled = true`, then `if (!handled)` ran the default. Collapses to one
if/else-if/.../else chain, no flag.

### Pattern 6 - "Find first marker, do the rest" search-state flag

```c++
bool comment_seen = false;
for (auto& item : items) {
    if (!comment_seen) {
        if (item.starts_with("//")) {
            comment_seen = true;
        } else {
            output.push_back(item);
        }
    }
}
```

REMOVE. This is "take everything up to the first marker". The marker
POSITION is the answer. Convert to:

```c++
auto stop = std::find_if(items.begin(), items.end(),
    [](const std::string& s) { return s.starts_with("//"); });
output.insert(output.end(), items.begin(), stop);
```

Real example from `parseLGroupDef`: `comment_seen` replaced by
`std::find_if` + range-insert.

### Pattern 7 - Direct-boolean expression masquerading as a flag

```c++
bool is_negative = false;
if (value < 0) { is_negative = true; }
if (is_negative) { do_negative(); }
```

REMOVE. This is `bool is_negative = value < 0;` in two extra lines. The
flag is a renamed predicate.

### Pattern 8 - Multi-condition flag accumulation with shared sub-expression

```c++
bool needs_e = false;
for (auto& suffix : SUFFIXES) {
    if (stem.ends_with(suffix)) { needs_e = true; }
}
if (!needs_e && stem.size() >= 2 && last_hard && prev_vowel) {
    if (!ion_exception) { needs_e = true; }
}
if (needs_e) { stem += 'e'; }
```

PARTIALLY REMOVE. The loop is a legitimate `std::any_of` (search state).
The trailing `if` is synthetic. Collapse to:

```c++
bool ends_in_addition = std::any_of(SUFFIXES.begin(), SUFFIXES.end(),
    [&](const auto& sfx) { return stem.ends_with(sfx); });
bool needs_e = ends_in_addition ||
    (stem.size() >= 2 && last_hard && prev_vowel && !ion_exception);
if (needs_e) { stem += 'e'; }
```

### Pattern 9 - Cross-loop output flag

```c++
bool use_pick_last = false;
for (/* outer scan */) {
    for (/* inner scan */) {
        if (matches) { use_pick_last = true; break; }
    }
}
// ... 200 lines later ...
if (use_pick_last) { stress_pos = last_one; } else { stress_pos = first_one; }
```

KEEP. The flag is a real output of an early phase gating a later phase.
Renaming does not help; the only alternative is extracting the early
phase into a helper that returns the bool - sometimes worth it (Phase 2),
sometimes not.

### Pattern 10 - First-iteration-different flag

```c++
bool first_done = false;
for (auto& cand : candidates) {
    if (matches(cand)) {
        if (!first_done) {
            mark_primary(cand);
            first_done = true;
        } else {
            mark_secondary(cand);
        }
    }
}
```

KEEP. The flag tracks "have we done the first one?" - a legitimate
"process first specially, rest normally" pattern. Its terminal value
carries no information; only its transitions matter.

---

## Appendix B - Bug catalog (bugs a careless SESE pass INTRODUCES)

These are bugs caught (or nearly caught) during multi-session work on a
phonemizer port. A SESE refactor introduces them if done carelessly.

### Bug 1 - Stale flag survives an iterator remap

```c++
bool is_X = predicate(stem_A);            // computed for stem_A
auto it = map.find(stem_A);
if (it == map.end() || is_X) {
    auto je = map.find(stem_A + "e");     // possibly remap to stem_A+"e"
    if (je valid && !is_X_for_je) { it = je; }
}
if (it != map.end() && !is_X) {           // is_X was for stem_A
    use(it->second);                       // but it may now be stem_A+"e"
}
```

`is_X` was computed for `stem_A` but re-checked where `it` may have
remapped to `stem_A + "e"`. The flag is stale. Fix: assign the result
directly inside the remap block, bypassing the trailing check. When you
find one, hunt the rest in the same function.

### Bug 2 - Stale key survives an iterator remap

After `dt = dt_noe` remaps the iterator to a different word, code does
`stress_pos_.find(stem_norm)` - the ORIGINAL stem as the key while the
iterator points at the FALLBACK stem. Fix: track the actual matched key
as a string and use it for follow-on lookups:

```c++
std::string matched_stem = stem_norm;
if (fallback succeeds) {
    stem_ph = dt_noe->second;
    matched_stem = stem_no_e_norm;  // sync the key
}
auto sp = stress_pos_.find(matched_stem);  // safe
```

### Bug 3 - Cross-container iterator aliasing (undefined behavior)

```c++
auto dt = dict_.end();
if (...) {
    auto vt = verb_dict_.find(stem);
    if (vt != verb_dict_.end()) { dt = vt; }  // UB: different containers
}
if (dt == dict_.end()) ...                     // UB comparison
```

Two `unordered_map` instances share an iterator TYPE but their iterators
are not interchangeable. Release builds on libc++/libstdc++ work by
accident (pointer compare); MSVC debug iterators or libstdc++
`_GLIBCXX_DEBUG` trap with "incompatible iterators". Fix: extract
VALUES, never iterators, when crossing container boundaries. Use a
separate `bool found_in_X` flag plus a string result.

### Bug 4 - Fall-through after early-return removal

A guard that was an early return exiting the whole function gets wrapped
as `if (!cond) { body; }` - but trailing blocks now run for the guard
case too:

```c++
// Before (original)
if (validation_fail) { return ""; }
result = compute();
if (result.empty()) { result = "default"; }

// After SESE - WRONG: fallback also runs for validation_fail
if (!validation_fail) {
    result = compute();
}
if (result.empty()) { result = "default"; }

// After SESE - RIGHT: fallback gated inside the wrap
if (!validation_fail) {
    result = compute();
    if (result.empty()) { result = "default"; }
}
```

When converting an early-return-guarded function, EVERY block originally
below the guard MUST move inside the `if (!guard)` wrap - unless a block
was meant to run regardless, in which case verify it does not depend on
the guard having passed.

### Bug 5 - Double-increment from `active` flag fall-through

```c++
bool active = true;
if (cond_1) { do_1(); pos += advance; active = false; }
if (active && cond_2) { do_2(); pos += advance; active = false; }
// pos used downstream
```

If `cond_1` and `cond_2` are not mutually exclusive the way the flag
implies, `pos` advances twice when one increment was intended. Fix: use
`if / else if` to make exclusivity syntactic, not flag-based.

### Bug 6 - "Restoring symmetry" between intentionally-asymmetric helpers

When a near-pair of helpers looks like it should be symmetric but one
has a guard the other lacks, do NOT "restore parity" by adding the
missing guard. Prove it is not load-bearing first.

Concrete case: a `-s` plural helper checks `only_words_.count(stem)` to
divert "$only" stems to `verb_dict_`; the neighbouring `-es` helper does
NOT, using `dict_[stem]` directly. The asymmetry was intentional: the
two fire on different input populations (sibilant-ending vs not) where
the $only flag has different semantics.

Validation discipline:

1. Before declaring an asymmetry a bug, SCAN THE INPUT DATA. Enumerate
   every input that triggers the diverging path; work out the actual
   effect of the proposed fix on each.
2. Look for gating preconditions distinguishing when each helper fires.
   Different gates often imply different semantic populations.
3. If one helper's population has a feature the other's lacks, the
   asymmetry probably encodes that.
4. ALWAYS verify a real input reaches the patched path before applying.
   Phantom fixes no test exercises are common in review.

Diverging guards on look-alike helpers are evidence, not noise.
Investigate before equalising.

### Bug 7 - Empty-input check: hoist to single call site, leave an assert

When SESE-rewriting a function that opened with an early return for an
empty/invalid input (`if (ctx_str.empty()) return ...;`), the natural
rewrite wraps the entire body in `if (!ctx_str.empty()) { ... }`, adding
an indent level to hundreds of lines.

If the function has a SINGLE call site, hoist the check to the caller
and add `assert(!ctx_str.empty());` at the top instead. Saves one indent
level across the whole body; the caller supplies the empty-case default:

```c++
// At the single call site:
int lscore = 0;
bool lmatch = true;
if (!rule.left_ctx.empty()) {
    auto [s, m] = matchLeftContextScore(rule.left_ctx, ...);
    lscore = s;
    lmatch = m;
}
// In the function:
std::pair<int,bool> matchLeftContextScore(const std::string& ctx_str, ...) {
    assert(!ctx_str.empty());
    // body one indent level lower than the wrap-in-if version
}
```

Multi-callsite functions still need the wrap-in-if. Only worth the hoist
when the function is big and the call-site count is exactly one.

---

## Appendix C - House style (default)

These govern the FORM of the output. Derived from Leo Kuznetsov's repos
(`im.ai`, `md.too`, `kittens.rnd`); they apply single-exit uniformly to
Swift and C/C++ alike (see `cardinal-rules.md` - C is not exempt).
Substitute your own via `--style`; the transforms apply regardless, only
the surface form changes.

### Swift - strict single-exit

- No early returns. Use `var result = <default>; if let x = ... { result
  = ... } else { ... }; return result`, or chain `if let x, let y`.
- `init?` still avoids `guard`: fail via `if let x = ... { assign all
  stored props } else { return nil }` - the single `return nil` lives in
  the `else` (the failure arm), not a `guard ... else { return }`. See
  `feedback-no-guard-even-init.md`.
- No `break` / `continue` in loops. Use predicate termination:
  `var done = false; while !done && i < n { ... done = true if ... }`.
- No `// MARK:` comments.
- No `extension` blocks splitting one type within one file. All members
  live in the main type body, including `#if`-wrapped platform code.
- No blank lines inside function bodies. Blank lines only between methods
  at type scope.
- 79-character line limit. Hard.
- Vertical alignment preserved in assignment cascades, struct
  initialisers, enum case lists.
- Closures use explicit parameter names: `{ value in ... }` not `$0`.
- Parameter labels use `_` when the type makes the role obvious.
- Comments: WHY only, not WHAT. Multi-line `//` block above a function
  for design intent. No body comments unless a hidden invariant.
- `trace(...)` for logging, never `print()`.

### C / C++ - single-exit, same as Swift

- Single entry, single exit, per `cardinal-rules.md`. Validation and
  failure paths funnel through the one bottom return (assign an error
  result, fall through), exactly as the C example in `cardinal-rules.md`
  collapses its validation returns. C is NOT exempt. The only allowed
  multi-return is a top-level if/else-if/else or switch dispatch where
  each terminal arm returns its own value (a dispatch, not a bailout).
  When single-exit genuinely cannot be met (state machine, FFI bridge,
  hot loop), use the `cardinal-rules.md` escape hatch: STOP and surface.
- No `goto` ever, even for cleanup chains - replicate cleanup at each
  failing return site.
- `assert()` for invariants liberally.
- `snake_case` identifiers.
- Vertical alignment of multi-assignment blocks.
- Braces ALWAYS, even for single statements. `if (cond) stmt;` is
  forbidden; prefer single-line `if (cond) { stmt; }` when <=79 cols.
- if/else chains: every branch braced, compact form.
- Wrapped conditions: operator at END of the previous line, never at the
  start of the next. Trailing `&&` / `||` signals "more to come".
- Collapse unnecessary line breaks when the merged line fits <=79.
- Vertical alignment overrides density: pad a short condition's
  brace-space to align bodies with an adjacent long one.

### Comments are ASCII

Humans do not put decorative Unicode or emoji in comments. Code (string
literals, format strings, runtime UI) is OK with Unicode. A `->` in a
comment is typed `->`, not an arrow glyph; `OK` not a check glyph; `FAIL`
not a cross glyph. IPA characters, Greek letters, math symbols, and
anything that is SEMANTIC CONTENT of the comment (the comment is ABOUT
that symbol) stay. The rule is "no decorative Unicode", not "no Unicode".

---

## Appendix D - Algorithm summary (pseudocode)

```python
def sese(*inputs, bench=None, baseline=None, style=None):
    # Phase 0 - setup
    require_clean_working_tree()
    git_sha_start = git_rev_parse("HEAD")
    baseline = baseline or capture_baseline(bench)   # md5sums or test pass set
    style = style or default_style()
    stamp = make_stamp()
    candidates = inventory_candidates(inputs, style.triggers)
    candidates.sort(key=function_size)               # smallest first

    successes, failures, reverted = [], [], []
    for fn in candidates:
        # Phase 1 - classify
        read_whole_function(fn)
        write_purpose(fn, proof_md)
        classify_control_flow(fn)                    # triage every goto/break/etc.
        if not pick_result_variable(fn):
            failures.append((fn, "no natural result variable"))
            continue
        sketch_new_skeleton(fn, proof_md)

        # Phase 2 - decompose
        if function_size(fn) > style.helper_threshold:
            helpers = extract_helpers(fn)            # natural sub-tasks
        else:
            helpers = []

        # Phase 3 - six-step method, applied recursively to helpers
        for h in helpers + [fn]:
            remove_comments(h)
            replace_continue_with_predicate(h)
            replace_early_returns_with_result_var(h)
            collapse_to_single_exit(h)
            piggy_back_on_existing_state(h)
            restore_useful_comments(h)

        # Phase 4 - idiom cleanup
        apply_predicate_first_idiom(fn)
        replace_flag_flips_with_std_algorithms(fn)
        apply_direct_boolean_expressions(fn)
        collapse_else_if_chain_for_handled_flag(fn)
        run_line_break_collapse_passes_until_fixpoint(fn)
        single_line_if_collapse(fn)
        decorative_unicode_sweep(fn)

        # Phase 5 - verify
        if not build_passes():
            git_restore_working_tree()
            failures.append((fn, "build broke"))
            continue
        if not bench_matches_baseline(bench, baseline):
            git_restore_working_tree()
            reverted.append((fn, capture_bench_diff()))
            continue

        # Commit (Phase 6)
        commit_per_function(fn, transformations_log)
        successes.append(fn)

    write_verdict(successes, failures, reverted, stamp)
```

Two judgment calls are not mechanical: pattern classification in Phase
1.3 (distinguishing Pattern 1 loop search-state from Pattern 5 synthetic
flag is the heart of the skill - use the catalog, not syntactic
similarity), and helper extraction in Phase 2 (is a 200-line block one
natural sub-task or a tangle of locals to untangle first - that
decomposition is the leverage point for the rest of the pass).

---

## Appendix E - Empirical results from a real run (calibration)

A single multi-session SESE pass on a ~8800-line C++ phonemizer (port of
espeak-ng's English engine) produced:

Function-size shrinkage:

| Function | Before | After | Reduction |
| --- | --- | --- | --- |
| `phonemizeText` | 1274 lines | 35 lines | -97% |
| `processPhonemeString` | ~2400 lines | 75 lines | -97% |
| `checkMorphologicalSuffixes` | 471 lines | 23 lines | -95% |
| `checkSuffixIng` | 272 lines | 107 lines | -61% |
| `checkSuffixEd` | 378 lines | 86 lines | -77% |
| `loadDictionary` | 337 lines | 61 lines | -82% |
| `applyStepC` | 181 lines | 78 lines | -57% |
| `phonemesToIPA` | 180 lines | 50 lines | -72% |

Shrinkage is almost entirely from DECOMPOSITION (~80 helpers across the
orchestrators); the file grows by those helper bodies. Total LOC dropped
~840 because removed orchestrator indentation more than compensated.

Style-sweep counts: 24 unbraced single-statement ifs braced; 10 simple
skip-marker continues inverted, one 5-condition cascade-guard collapsed
to a single predicate; ~180 vertical lines reclaimed across four
line-break collapse passes; 66 raw synthetic-flag matches reduced to 37
residual (all legitimate per the catalog); 434 decorative-Unicode line
replacements across 12 files.

Parity gate: bench-md5 8/8 (eight backend x variant combos producing
identical wav files) maintained across 18 commits in one session and
~120 commits across the multi-session refactor. Zero behavior
regressions; one near-miss caught by the bench (Bug 5, double-increment
from active-flag fall-through) during draft authoring before commit.
Commits: per-function, no amend, no squash until the caller asked.

---

## Appendix F - File-top utilities you will end up adding

After a few iterations on a large file you will want these at file top.
Define each once; the patterns recur.

```c++
// Any vowel letter (a, e, i, o, u, A, E, I, O, U) in the string?
static bool hasAnyVowelLetter(const std::string& s) {
    static const std::string V = "aeiouAEIOU";
    return std::any_of(s.begin(), s.end(),
        [](char c) { return V.find(c) != std::string::npos; });
}

// Any phoneme vowel code in the string? (project-specific set)
static bool hasAnyVowelCode(const std::string& s) {
    static const std::string VC = "aAeEiIoOuUV03@";
    return std::any_of(s.begin(), s.end(),
        [](char c) { return VC.find(c) != std::string::npos; });
}

// Replace the first occurrence of `from` with `to` in `s`.
static void replaceFirstChar(std::string& s, char from, char to) {
    auto it = std::find(s.begin(), s.end(), from);
    if (it != s.end()) { *it = to; }
}
```

These three eliminated ~30 flag-flip loops in the reference project.
Your domain produces different utilities; the meta-pattern is "give a
name to the recurring three-liner".

---

## Appendix G - Things a SESE pass is NOT

To prevent scope creep, a SESE pass is NOT:

- A correctness audit. Find a bug while reading? Note it separately; do
  NOT fix it in the SESE commit, which must be behavior-preserving.
- A performance optimisation. If the SESE form runs slower (rare,
  branch-prediction-sensitive code), revert and document the exception.
- A rename pass. Renames are fine only if they fall out of a
  decomposition; standalone "rename tmp to result" is a separate commit.
- A comment-rewrite pass. Strip to see structure (step 1), restore the
  useful ones. Do NOT write NEW comments unless they document a
  non-obvious invariant the refactor exposed.
- A test-writing pass. Existing tests keep passing (the gate); new tests
  are a follow-up commit.
- A file reorganisation. Extracted helpers stay in the same TU.
  Cross-file moves are a separate refactor with their own proof.

If you find yourself wanting any of these, STOP, finish the SESE pass,
commit, then do the other thing separately. A commit titled "SESE
refactor" that also renamed three variables and fixed a bug is
impossible to review and impossible to revert cleanly.

---

## Appendix H - Mechanical line-break collapse script (functional)

The four collapse passes in Phase 4.5 can be automated. Reference Python
implementation; adapt it to your file types.

```python
import os, re

def collapse_two_line_decls(lines):
    """`<type> X =` / `    rhs;` -> `<type> X = rhs;` when fits <=79."""
    out = []
    i = 0
    while i < len(lines):
        if i < len(lines) - 1:
            l1 = lines[i].rstrip()
            l2 = lines[i+1].rstrip()
            m = re.match(r"^(\s*)(bool|std::string|auto|int|size_t|"
                         r"char|const auto|const std::string|"
                         r"const char\*)\s+(\w+)\s*=\s*$", l1)
            if m:
                merged = f"{m.group(1)}{l1.strip()} {l2.lstrip()}"
                if (len(merged) <= 79 and l2.rstrip().endswith(";") and
                    "{" not in l2 and "}" not in l2):
                    out.append(merged)
                    i += 2
                    continue
        out.append(lines[i])
        i += 1
    return out

def collapse_three_line_if_bodies(lines):
    """`<indent>if (cond) {` / `<indent+4>stmt;` / `<indent>}` -> single line."""
    def parse_head(s):
        s = s.rstrip()
        if not s.endswith("{"): return None
        head = s[:-1].rstrip()
        m = re.match(r"^(\s*)", head)
        indent = m.group(1)
        body = head[len(indent):]
        for kw in ("if", "else if", "else", "for", "while"):
            if body == kw: return (indent, body)
            if body.startswith(kw + " ") or body.startswith(kw + "("):
                # consume parens-balanced expression
                p = body.find("(")
                if p < 0:
                    return (indent, body) if kw == "else" else None
                depth = 0; end = -1
                for k, ch in enumerate(body[p:]):
                    if ch == "(": depth += 1
                    elif ch == ")":
                        depth -= 1
                        if depth == 0: end = p + k; break
                if end < 0: return None
                rest = body[end+1:].strip()
                if rest == "": return (indent, body)
                return None
        return None
    out = []
    i = 0
    while i < len(lines) - 2:
        res = parse_head(lines[i])
        if res:
            indent, head = res
            body = lines[i+1]
            close = lines[i+2]
            body_indent = len(body) - len(body.lstrip())
            body_strip = body.strip()
            if (body_indent == len(indent) + 4 and
                body_strip.endswith(";") and
                close.rstrip() == indent + "}" and
                "{" not in body_strip and "}" not in body_strip):
                merged = f"{indent}{head} {{ {body_strip} }}"
                if len(merged) <= 79:
                    out.append(merged)
                    i += 3
                    continue
        out.append(lines[i])
        i += 1
    out.extend(lines[i:])
    return out

def collapse_call_continuations(lines):
    """`foo(` / `    arg);` -> `foo(arg);` when fits <=79."""
    out = []
    i = 0
    while i < len(lines):
        if i < len(lines) - 1:
            l1 = lines[i].rstrip()
            l2 = lines[i+1].rstrip()
            if l1.endswith("(") and l2.endswith(");"):
                merged = l1 + l2.lstrip()
                if len(merged) <= 79:
                    out.append(merged)
                    i += 2
                    continue
        out.append(lines[i])
        i += 1
    return out

def collapse_trailing_operator_wraps(lines):
    """`<op-trailer>` / `<rhs>;` -> one line when fits <=79."""
    ops = (" &&", " ||", " ==", " !=", " >=", " <=", " +", " -", " =")
    out = []
    i = 0
    while i < len(lines):
        if i < len(lines) - 1:
            l1 = lines[i].rstrip()
            l2 = lines[i+1].rstrip()
            ends_with_op = any(l1.endswith(op) for op in ops)
            l2_completes = (l2.endswith(";") or l2.endswith("{"))
            if (ends_with_op and l2_completes and
                "{" not in l1 and "}" not in l1):
                merged = l1 + " " + l2.lstrip()
                if len(merged) <= 79:
                    out.append(merged)
                    i += 2
                    continue
        out.append(lines[i])
        i += 1
    return out
```

Run all four, then re-run until no further changes - each pass opens
further candidates as lines drop below 79.

---

## Appendix I - Mechanical decorative-Unicode sweep (functional, string-aware)

The REPL dict below is data the script operates on, not prose - the keys
are the glyphs the comment sweep replaces.

```python
REPL = {"→":"->","←":"<-","↔":"<->","↑":"^","↓":"v",
        "↗":"->","↘":"->","✓":"OK","✔":"OK",
        "✗":"X","✖":"X","❌":"FAIL"}

def find_comment_ranges(line, file_ext, in_block):
    """Yields (start, end) ranges that are comments on `line`.
       Tracks string-literal state to avoid a false `//` inside a string.
       `in_block` is True if the line started inside a block comment."""
    ranges = []
    n = len(line)
    i = 0
    cur_block_start = 0 if in_block else None
    in_str = None  # None | '"' | "'"
    esc = False
    while i < n:
        c = line[i]
        if cur_block_start is not None:
            if c == "*" and i+1 < n and line[i+1] == "/":
                ranges.append((cur_block_start, i+2))
                cur_block_start = None
                i += 2; continue
            i += 1; continue
        if in_str is not None:
            if esc: esc = False; i += 1; continue
            if c == "\\": esc = True; i += 1; continue
            if c == in_str: in_str = None
            i += 1; continue
        if c in ('"', "'"):
            in_str = c; i += 1; continue
        if file_ext in (".cpp",".c",".h",".swift") and c == "/" and i+1 < n:
            if line[i+1] == "/":
                ranges.append((i, n))
                return ranges, False
            if line[i+1] == "*":
                cur_block_start = i; i += 2; continue
        if file_ext in (".py", ".sh") and c == "#":
            ranges.append((i, n))
            return ranges, False
        i += 1
    if cur_block_start is not None:
        ranges.append((cur_block_start, n))
        return ranges, True
    return ranges, False

def replace_in_comments(line, file_ext, in_block):
    ranges, new_in_block = find_comment_ranges(line, file_ext, in_block)
    if not ranges:
        return line, new_in_block
    parts = []
    last = 0
    for (s, e) in ranges:
        parts.append(line[last:s])
        seg = line[s:e]
        for k, v in REPL.items():
            seg = seg.replace(k, v)
        parts.append(seg)
        last = e
    parts.append(line[last:])
    return "".join(parts), new_in_block
```

For Python files, also process triple-quoted strings as comments (they
function as docstrings and follow the comment style rules).
