---
name: proofdiff
description: Use when verifying behavioral equivalence between two code variants - two files, two git commits, before/after a refactor, ported vs original. Smarter than text diff. Works at type / state-tree / pre-condition / post-condition / branch-matching level so it survives renames, lambda extractions, goto eliminations, and SESE conversions that text diff cannot follow. Triggered by "is this refactor safe", "did I break anything", "verify equivalence between these two versions", "proof-diff this PR", "check this port matches the original", "behavioral equivalence check before merge". Produces a verdict plus anomaly report under ./.proofdiff/. The rigorous A/B verification mechanism referenced by refactor-to-discipline and feedback-hunt-similar-bugs; treat as a linter / type-checker, invoke routinely on every non-trivial commit pair.
---

# proofdiff - behavioral-equivalence proof between two code variants

## READ FIRST (reload this card when context fills)

WHAT: proofdiff is a behavioral-equivalence PROOF between two code
variants (two files OR two git commits). It decides whether running
them on the same inputs yields the same outputs and side-effects. It
is NOT a text diff: it survives renames, var->flag rewrites, lambda
extraction, goto elimination, and SESE conversion that `diff` cannot
follow.

WHEN IT FIRES: verifying a refactor / SESE pair / port is
behavior-preserving. Routine on every non-trivial commit pair and
every dirty working tree - treat it like a linter, not a special
event. Skip only pure data-file diffs and genuinely unrelated inputs.

METHOD (the proof, in order):
1. Setup. Resolve mode (files | commits | auto). Repo is READ-ONLY.
   Stamp the run. Archive the skill file and both inputs under
   `./.proofdiff/<stamp>/`. Short-circuit if an identical prior run
   exists.
2. Types. Locate type definitions. If a header is missing, DEDUCE the
   type from usage and tag it (declared / deduced-strong /
   deduced-weak / guessed / opaque). NEVER abort on a missing header.
3. State tree. Decompose every type to leaves (elementary types).
   Union them into the project state tree.
4. Inventory + match. List every function/method on each side; build a
   one-to-one f_a <-> f_b matching (exact, renamed, inlined, extracted).
5. Per-pair proof (the core). For each pair, build CFGs, derive each
   terminal block's Hoare triple { Pre } path { Post }, and match every
   branch of f_a to a branch of f_b with Pre(b_a) == Pre(b_b) and
   Post(b_a) == Post(b_b). Track reads/writes, side-effect sinks, and
   black-box op logs. Functions >800 lines: decompose into per-landmark
   blocks (Appendix Sec 3.7) and prove sub-equivalence.
6. Set check. Confirm the state-tree set claims (=, subset, intersect,
   symdiff) the branch proofs rely on.
7. Verdict. Compute confidence L1/L2/L3. Write the verdict.

HARD INVARIANTS:
- MUST produce a verdict AND, on divergence, an anomaly report. Verdict
  goes to `./.proofdiff/RESULT.md` (equivalent) OR
  `./.proofdiff/MISTAKES.md` (any anomaly; alias `errors.md`). Exactly
  ONE top-level verdict file exists at a time - delete the stale one.
- MUST write all artifacts under `./.proofdiff/` only. Per-run archive
  `./.proofdiff/<stamp>/` is immutable; NEVER delete a prior `<stamp>/`.
- Source repo is STRICTLY READ-ONLY. NEVER run `git checkout/reset/
  rebase/commit/merge/stash/clean/branch -D` or mutate any tracked file
  outside `./.proofdiff/`. Read previous commits via `git show`, never
  `git checkout`.
- A branch in f_a with no Pre/Post-matching branch in f_b is a
  DIVERGENCE. An observable behavior change that is NOT documented in
  source (comment/test/changelog) is an ANOMALY -> MISTAKES.md. A
  documented one is an intentional refinement -> RESULT.md.
- MUST NOT declare EQUIVALENT on partial coverage. Every branch and
  every matched pair must be accounted for. Unproven leaves get a
  weak-equivalence caveat, never a silent pass. When in doubt, classify
  as anomaly: over-reporting is safe, under-reporting is not.
- Under `--scaffold`: every script-derived L1/L2 claim MUST be
  re-confirmed by an independent LLM spot check that reads the source
  directly. A script-vs-spot-check disagreement is itself an anomaly ->
  MISTAKES.md.

Full method, worked examples, and reference material are in the
appendices below.

---

## Usage posture

Default: run on every commit pair and every dirty tree - a run costs a
small multiple of a careful review, an undetected regression costs far
more. Always run after a non-trivial commit (before push/merge), as a CI
gate, after any refactor/port/rewrite, during review, and on a dirty
tree before a long debug session.

Run anyway with a weaker result: missing/partial types (deduce, flag
weak-equivalence); non-deterministic external state (equate the
deterministic skeleton, flag the boundaries); one side
generated/machine-translated (treat generated as ground truth, report
human drift).

Refuse to run ONLY on the hard failure modes (see Failure modes).
Unrelated inputs report cleanly via the <30%-name-overlap mode; pure
data-file diffs (CSV/JSON config) belong to `diff` or a schema
comparator. Everything else gets a best-effort verdict with explicit
caveats.

---

## Inputs

Three input modes.

Mode 1 - two files:
```
proofdiff <file_a> <file_b>
```
Paths to source files in the same language, defining a comparable set
of functions (a "before" and "after" of the same module).

Mode 2 - two git commits:
```
proofdiff <commit_a> <commit_b> [--repo <path>]
```
git revision ids (hashes, tags, branches). `--repo` defaults to cwd.
The skill iterates file-by-file over the diff and runs the file-mode
analysis on `git show <commit_a>:<file>` vs `git show <commit_b>:<file>`.
If any one file fails equivalence, the overall verdict is MISTAKES.md.

Mode 3 - auto (default, no arguments):
```
proofdiff [--repo <path>]
```
Chooses by git working-tree state:
1. Dirty tree (`git status --porcelain` non-empty): compare HEAD
   against the working tree. Stamp `<sha_HEAD>..wt`.
2. Clean tree: compare HEAD~1 against HEAD. Stamp `<sha_a>..<sha_b>`.
3. No repo / no commits: abort with a clear error; rerun with explicit
   file arguments (Mode 1).

Optional flags (orthogonal to mode):
- `--scaffold[=light|full]` - opt into the experimental Python
  scaffolding path (Appendix Sec X). Default off. `--scaffold` (=light)
  is the recommended setting; `=full` adds Phase-3 candidate
  pre-computation. Omit it for the LLM-only baseline (A/B comparisons).
- `--falsify-first` - run the fast counter-example scan (Appendix
  Sec 3.5a) before the full proof.

Source repo is read-only. In every git mode the skill MUST NOT mutate
refs, index, or working tree (`git checkout/reset/rebase/push/pull/
merge/commit/stash apply|pop/branch -D/tag/clean`), MUST NOT modify any
tracked file outside `./.proofdiff/`, and MUST NOT create/modify/delete
any git ref or hook. It MAY run read-only inspection (`git show/diff/
log/rev-parse/ls-tree/status --porcelain/cat-file`), read any file
under the repo, and write only under `./.proofdiff/`. To inspect a prior
commit's contents, use `git show <commit>:<path>` piped to a temp file
under `./.proofdiff/<stamp>/inputs/`, never `git checkout`.

---

## Outputs

### Storage layout (`./.proofdiff/`)

A single output directory in cwd. Layout:

```
./.proofdiff/
+- RESULT.md            <- latest verdict (overwritten each run)
|                          OR MISTAKES.md (alias errors.md) on anomalies
+- <stamp>/             <- per-run archive (immutable, never overwritten)
|  +- proofdiff-state.md
|  +- inputs/           <- snapshot of compared sources
|  |  +- a/               (file pair or extracted commit blobs)
|  |  +- b/
|  +- verdict.md        <- copy of this run's RESULT.md / MISTAKES.md
|  +- proofdiff-skill.md <- copy of the skill file used by THIS run
|  |                       (always archived, so prior runs reproduce)
|  +- proofdiff-skill.diff <- unified diff vs prior known-good skill,
|  |                          present only if the skill self-modified
|  +- meta.json         <- {mode, stamp, sha_a, sha_b, files,
|                            skill_sha256, skill_modified, ...}
+- <stamp>/
|  +- ...
+- ...
```

`<stamp>` format:
- File mode: `<YYMMDD.HHMM>-files`
- Commit mode: `<YYMMDD.HHMM>-<sha_a_short>..<sha_b_short>`
- Auto-clean: `<YYMMDD.HHMM>-<sha_a_short>..<sha_b_short>`
- Auto-dirty: `<YYMMDD.HHMM>-<sha_HEAD_short>..wt`

The skill creates `./.proofdiff/` on a fresh run and preserves any prior
runs. It NEVER deletes old run directories - GC is the caller's job.

### Top-level artifacts (for the caller to read)

| Path | Purpose | Lifetime |
|------|---------|----------|
| `./.proofdiff/RESULT.md` | Latest verdict when no anomalies found | Overwritten each run |
| `./.proofdiff/MISTAKES.md` (alias `errors.md`) | Latest verdict when anomalies found | Overwritten each run |
| `./.proofdiff/<stamp>/verdict.md` | Immutable copy of this run's verdict | Persisted |
| `./.proofdiff/<stamp>/proofdiff-state.md` | Per-run scratch state (functions, trees, branch checklists) | Persisted |
| `./.proofdiff/<stamp>/proofdiff-skill.md` | Copy of the skill file as it stood for this run | Persisted |
| `./.proofdiff/<stamp>/proofdiff-skill.diff` | Diff vs prior run's skill, if the skill self-modified | Persisted (only when changed) |
| `./.proofdiff/<stamp>/inputs/` | Snapshot of compared sources | Persisted |
| `./.proofdiff/<stamp>/meta.json` | Run metadata incl. `skill_sha256`, `skill_modified` | Persisted |

Only one of RESULT.md / MISTAKES.md exists at the top level at a time.
When this run's outcome flips, delete the stale top-level file before
writing the new one. Per-run `<stamp>/verdict.md` copies stay immutable.
`MISTAKES.md` and `errors.md` are interchangeable; default `MISTAKES.md`.

### Reading prior runs

Before Phase 0, scan `./.proofdiff/` for prior run directories:
- If a prior run has the SAME `<sha_a>..<sha_b>` stamp and its
  `meta.json` records the same input set, short-circuit: copy that run's
  verdict to the top level and exit.
- If a prior run proved the same baseline commit equivalent against a
  different target, its project state tree can be reused (subject to
  schema changes).
- The top-level verdict tells the caller the current proof status
  without re-running.

A short-circuit is permitted ONLY when both meta.json entries match
exactly. Stale or mismatched runs trigger a full re-run.

---

## Phase 0 - setup

### 0.1 Resolve the input mode

Determine the input mode (see Inputs). For auto mode, run
`git status --porcelain` and `git rev-parse HEAD HEAD~1` to choose
dirty-tree vs clean-tree. Record the resolved mode and the resulting
`<sha_a, sha_b>` (or `<sha_HEAD, wt>`) pair.

### 0.2 Check for inherited context from the orchestrator

If proofdiff runs as a subagent, the orchestrator may have done some
recon. Look for:
- Inline state in the prompt (type definitions, function inventories,
  prior-run notes). If present, treat as authoritative and skip the
  matching sub-phase.
- `./.proofdiff/baseline-state.md` - the orchestrator's "reuse this
  state tree" convention. If present, parse it and skip Phase 1.
- A nearest matching prior run in `./.proofdiff/<stamp>/` (see Reading
  prior runs). If a recent run's state tree applies, reuse it.

Inherited context is an optimization, never a requirement; the skill
MUST work correctly when invoked cold. When a subagent has NOT inherited
context and cannot locate a type or match a pair confidently, it MUST
surface the ambiguity in `proofdiff-state.md` rather than guess.

### 0.3a Archive the skill file itself

Before any phase, snapshot the skill file in use:
1. Locate the active `proofdiff-skill.md` (next to the caller's
   project, or serialize the in-memory copy to a temp file for hashing).
2. Compute `skill_sha256 = sha256(active proofdiff-skill.md)`.
3. Read the most recent prior run's `meta.json.skill_sha256` ->
   `prior_sha256` (null if none).
4. `skill_modified = (prior_sha256 != null) and (prior_sha256 != skill_sha256)`.
5. Copy the active skill file to `./.proofdiff/<stamp>/proofdiff-skill.md`.
   Mandatory every run - past runs must be auditable against the exact
   skill text that drove them.
6. If `skill_modified`, write `./.proofdiff/<stamp>/proofdiff-skill.diff`
   as `diff -u <prior>/proofdiff-skill.md <stamp>/proofdiff-skill.md`.

Summarize the diff in the verdict (Appendix Sec 5-templates, "Skill
change since last run") in plain language so the caller understands why
output may differ from a prior run. If the skill mutates itself mid-run, repeat
steps 2-6 at end of run with the post-mutation text and append the diff
under a `### intra-run mutation` header; the verdict MUST mention any
intra-run mutation.

### 0.3 Archive snapshot

Create `./.proofdiff/<stamp>/`. Under it:
- `inputs/a/` and `inputs/b/` - copies of the compared sources.
  - File mode: copy `file_a` and `file_b`.
  - Commit mode: for each changed file F, `inputs/a/F <- git show
    <sha_a>:F` and `inputs/b/F <- git show <sha_b>:F`.
  - Auto-dirty: `inputs/a/F <- git show HEAD:F`, `inputs/b/F <-` the
    on-disk working-tree contents of F.
- `meta.json` - `{mode, stamp, sha_a, sha_b, files: [...]}`.
- Empty stubs for `proofdiff-state.md` and `verdict.md`.

NEVER copy via `git checkout`. Always use `git show` or direct file
reads. The source repo stays read-only.

### 0.4 Locate type definitions (with best-effort deduction fallback)

For each input file, find the type definitions it refers to. NEVER abort
on missing types. Partial knowledge produces useful proofs at weaker
confidence (weak-equivalence, Phase 4.4).

0.4.a Direct lookup:
1. Scan for `#include "<header>"` / `import <module>` / `use <module>`.
2. C/C++: look for headers in the same directory, then `./include/`,
   `./src/`, then recursively. Match by basename (e.g. `phonemizer.h`).
   In commit mode, prefer the header version at the target commit.
3. Other languages: follow standard import resolution.
4. Read every located header/module. Record the struct/class/record/
   enum definitions in `proofdiff-state.md`.

0.4.b Best-effort deduction when a header is missing: deduce the type's
shape from its usage. Scan every reference to T and infer fields,
methods, and types via the heuristic tables in Appendix Sec 0.4.b. Tag
each deduction (`declared`, `deduced-strong`, `deduced-weak`,
`guessed`). The deduced struct is an UNDER-approximation: fields never
referenced are unknown, not absent. The skill does NOT refuse to run
because a header is missing.

0.4.c Ambiguous deduction: if a field is used inconsistently (e.g.
`bool` at one site, `int` at another) and context cannot resolve it,
record both candidate types. Phase 3 reasons over the weaker
(most-permissive) domain; Phase 4 tags the conclusion weak-equivalence.
A type that appears only as an opaque pointer with no field/method
access is recorded `opaque - value identity only`.

0.4.d Side-effect sinks and black-box op logs: some state is an ORDERED
SEQUENCE of operations that must match, not a value to equate. Record
`sink_events(f)` (stderr/stdout/log/printf, exceptions, file/network
I/O, process exit) and, for opaque objects, `black_box_log(obj)` (the
ordered list of operations applied). Phase 3 matches these sequences
like branch post-conditions. See Appendix Sec 0.4.d for the tables and
treatment. Logging-only differences are usually intentional refinements
when commented.

### 0.5 Identify the language runtime

Note the language and stdlib version (from `Cargo.toml`,
`package.json`, `CMakeLists.txt`, `pyproject.toml`, etc.). The runtime
fixes the elementary type universe (Phase 1).

Write Phase 0 output to `./.proofdiff/<stamp>/proofdiff-state.md` under
`## Phase 0`.

---

## Phase 1 - type decomposition (build the state tree)

### 1.1 Elementary type universe

Every type resolves, after recursive decomposition, to a tree whose
leaves are elementary types, fixed by the runtime.

For C / C++:
| Elementary type | Value domain |
|-----------------|--------------|
| `bool` | {false, true} |
| `char`, `int8_t`, ... | finite integers (subset of Z) |
| `int`, `int32_t`, ... | finite integers (subset of Z) |
| `int64_t`, `size_t`, ... | finite integers (subset of Z) |
| `float`, `double` | IEEE-754 floats (a finite set) |
| `enum E` | finite set of named integers |
| `T*` | (address in N) union {nullptr} |
| `T&` | non-null pointer, semantic alias |

For Rust: add `Option<T>` (sum), `Result<T,E>` (sum), `&T` / `&mut T`
(borrow with lifetime). For Python: every binding is `Any`; rely on type
hints when present; treat untyped state as opaque.

### 1.2 Decomposition rules

The state tree of T, recursively:
- Elementary T: a single leaf `(name, domain)`.
- Struct/record `T = { f1: T1, ..., fn: Tn }`: internal node with named
  children. A PRODUCT - domain is the Cartesian product of children.
- Tagged union/sum `T = A | B | C`: a node with a tag child
  `(tag, {A, B, C})` plus one subtree per variant. Domain is the
  disjoint union.
- Array `T[N]` / fixed vector: a node with N identically-typed children
  indexed 0 .. N-1.
- Dynamic vector `Vec<T>`: a node `(length: size_t, [T])` where `[T]` is
  one subtree for "any T at any index". This collapses position info;
  Phase 3 MUST track positional invariants separately when they matter.
- Map `Map<K, V>`: a node modeling the partial function K -> V. The
  state vector includes the key set (`keys subset K`) and the
  value-at-key mapping.
- Pointer/reference: `(addr, target_tree)`; two pointers may alias
  (Phase 3 MUST check aliasing for write-write conflicts).

Example (the `EntryFlags` struct from the phonemizer refactor):
```
EntryFlags                       <- internal node (product)
+- noun:    bool                 <- leaf, domain {false, true}
+- verb:    bool                 <- leaf
+- past:    bool                 <- leaf
+- ...                           <- (more booleans)
+- stress_n: int                 <- leaf, domain Z (in practice 0..6)
+- grammar: bool                 <- leaf
```

### 1.3 Project state tree

For each input file, build the project state tree by union-ing the state
trees of every top-level type the file refers to, plus every member
variable of every class defined in the file. For OO code, the class's
member variables are the state; methods are functions over
(class-state x method-args).

Write Phase 1 output to `proofdiff-state.md` under `## Phase 1` as
indented bullets or simple ASCII trees. Clarity beats fanciness.

---

## Phase 2 - function inventory and matching

### 2.1 Discover functions

Parse each file (regex-grep is adequate; full AST parsing is preferred
but optional). List every top-level function and method. For each
record: fully-qualified name (e.g. `IPAPhonemizer::loadDictionary`),
argument types (resolved against Phase 1), return type, approximate line
range.

### 2.2 Match functions across the two files

Build a one-to-one matching `f_a <-> f_b`. Rules in priority order:
1. Exact name + signature match -> pair directly.
2. Exact name, signature differs -> pair, flag for Phase 3 signature
   analysis.
3. Renamed function -> heuristic: same return type + same arity + close
   edit-distance on name. Confirm via comment or call-site evidence. If
   uncertain, ask the user.
4. Function in f_a with no counterpart in f_b -> either removed
   (record "removed: <name>") or inlined (search f_b bodies; Phase 3
   inline-detection).
5. Function in f_b with no counterpart in f_a -> either added
   (record "added: <name>") or extracted from an inlined f_a block.

Inlined/extracted functions are the most common source of phantom
mismatches: the logic exists in both files at different nesting levels.
Treat extraction and inlining as transparent in Phase 3.

Write Phase 2 output to `proofdiff-state.md` under `## Phase 2` as a
table `f_a | f_b | match-type | notes`.

---

## Phase 3 - pre/post-condition analysis (per function pair)

The core. For every matched pair `(f_a, f_b)`, prove they produce the
same state transition.

### 3.1 State vector of a function

The state vector of f is the set of project-state-tree leaves f reads or
writes, tracked separately:
- `reads(f)` = leaves accessed for their value.
- `writes(f)` = leaves whose value f may mutate.

Plus: f's arguments (each decomposed via Phase 1), its return value, and
any externally observable side-effects (I/O, exceptions, global mutex
acquisitions).

### 3.2 Control-flow graph (CFG)

Build a simplified CFG. Nodes are basic blocks (straight-line, no
branches). Edges are conditional jumps labeled with the branch
predicate. For each terminal block record:
- Pre-condition: the conjunction of branch predicates along the path
  from entry, in terms of the entry state vector + arguments.
- Post-condition: the conjunction of (a) mutations performed along the
  path and (b) the return value, as a function of the entry state.

Each terminal block defines a Hoare triple `{ Pre } path { Post }`. The
complete behavior of f is the disjunction of these triples over all
terminal blocks: exactly one fires per entry state.

### 3.3 Branch matching between f_a and f_b

For each terminal block `b_a` in f_a, find the block `b_b` in f_b with
the same Pre (modulo refactor renaming). Two blocks are equivalent iff:
```
Pre(b_a)  ==  Pre(b_b)
Post(b_a) ==  Post(b_b)
```
where `==` is logical equivalence (each side implies the other).

If every block in f_a matches some block in f_b and vice versa,
`f_a == f_b`. Otherwise record the unmatched blocks and proceed to
Phase 5 with anomalies. NEVER call a pair equivalent while any block on
either side is unaccounted for.

### 3.4 Common refactor patterns

proofdiff PROVES two arbitrary variants compute the same thing; the
variant shapes below are equivalence classes you meet in real code, NOT
style endorsements. Several show forms THIS repo FORBIDS (multiple early
returns, guard-clauses, a `bool ok` / `live` guard variable). They appear
only as inputs to a proof. The house target is always the single-exit
form of `cardinal-rules.md`; never read a pattern's `->` as "refactor
toward the right-hand side". When you recognize a pattern, use its proof
template (Appendix Sec 3.4) instead of matching from scratch:
- 3.4.1 Early-exit -> SESE (the SESE side is the goal; its `bool live` is
  a transient bridge, eliminated by piggyback per
  `single-exit-discipline.md`, not a destination).
- 3.4.2 Loop early-return -> loop predicate (`&& ok`).
- 3.4.3 Goto-elimination -> guard `if`.
- 3.4.4 Lambda / helper extraction (with capture-semantics check).
- 3.4.5 Iterator/pointer hygiene fix (intentional refinement, not
  equivalence - anomaly only if undocumented).
- 3.4.6 Defensive guard hoisting (caller guards instead).
- 3.4.7 Loop <-> recursion conversion.
- 3.4.8 Nested `if` <-> guard-clauses <-> boolean conjunction (three
  equivalent forms; the repo's legal targets are the boolean conjunction
  or the single-exit nested form, NOT the guard-clauses).
- 3.4.9 Call-graph reshaping (transit-state invariance).

### 3.5 Inline-detection

If f_a has a function with no matching name in f_b, search for its body
inlined into another f_b function: string-match a few stable identifiers
(constants, distinctive var names); for each candidate site, treat the
surrounding block as the extraction target and run Sec 3.3. Same in
reverse for an added f_b function.

### 3.5a Falsification scan (fast counter-example mode)

Optional fast path via `--falsify-first`, for "did I break anything?"
when the goal is to find the first regression fast rather than ratify
equivalence. Algorithm and recording rules in Appendix Sec 3.5a. It does
NOT replace the full proof - equivalence claims still require Sec 3.3.

### 3.6 Output

For each pair write to `proofdiff-state.md` under `## Phase 3`:
```
### Function: <name>
State vector: <leaves of project state tree>
Reads: <list>
Writes: <list>
Branches: N total
  - Branch <i>: Pre = <...>, Post = <...> - MATCHED with f_b branch <j>
  - Branch <i+1>: ...
Verdict: EQUIV | DIVERGENT | INTENTIONAL_REFINEMENT
Notes: <free text>
```

### 3.7 Block-level sub-proofs for large functions

When a function exceeds single-pass budget (~800 lines soft, ~1500 hard)
do NOT abort. Decompose into block-level sub-theorems and compose. Full
procedure and worked example in Appendix Sec 3.7. This is also the
preferred response to large-function failure mode; only abort if even a
per-block proof is intractable.

---

## Phase 4 - set-theoretic tree comparison

Phase 3's proofs reduce to claims about state trees. This phase makes
them explicit and checkable.

### 4.1 State trees as sets

Treat a state tree T as a set of pairs `(path, domain)`: `path` is the
sequence of field/index names root-to-leaf; `domain` is that leaf's
value domain (Phase 1.1). Two trees `T_a, T_b` are EQUAL iff they hold
the same set of `(path, domain)` pairs (modulo agreed renaming).

### 4.2 Operations

| Operation | Meaning | Use |
|-----------|---------|-----|
| `T_a == T_b` | identical (path, domain) sets | refactor preserved state shape |
| `T_a subset= T_b` | every leaf of T_a appears in T_b | refactor added new fields |
| `T_a superset= T_b` | every leaf of T_b appears in T_a | refactor removed fields (rare; usually anomaly) |
| `T_a intersect T_b` | leaves common to both | the shared state the proof must equate |
| `T_a \ T_b` | leaves in T_a not in T_b | removed state - investigate every leaf here |
| `T_a symdiff T_b` | symmetric difference | every leaf needing justification |

### 4.3 Function-level claims

For matched `f_a == f_b`:
- `reads(f_a) = reads(f_b)` over `T_a intersect T_b`.
- `writes(f_a) = writes(f_b)` over `T_a intersect T_b`.
- For each branch, `Pre(b_a) <-> Pre(b_b)` and `Post(b_a) <-> Post(b_b)`.

For `f_a strict-subset f_b` (refactor reads/writes additional leaves):
- The extra leaves MUST be default-initialized before any read by f_b.
- The extra writes by f_b MUST be invisible to f_a's call-graph (no
  original caller observes them).

If either condition fails, the refactor changed observable behavior -
record as anomaly.

### 4.4 Weak-equivalence escape hatch

Phase 0.4 tags types `declared` / `deduced-strong` / `deduced-weak` /
`guessed` / `opaque`. Phase 4 propagates the tag to every dependent
claim:

| Type provenance | Affected claim tag |
|-----------------|--------------------|
| `declared` (parsed header) | strong-equivalence |
| `deduced-strong` (consistent usage) | strong-equivalence with audit note |
| `deduced-weak` / `ambiguous` | weak-equivalence |
| `guessed` (single-site inference) | weak-equivalence, flag heavily |
| `opaque` (no usage info) | value-identity-only equivalence (claim limited to "the field's value is unchanged") |

When a pair's proof depends on any non-`declared` type, the verdict for
that pair is weak-equivalent rather than equivalent. RESULT.md lists
every weak-equivalence caveat with a one-line justification. Weak-
equivalence is NOT an anomaly - it is a known limitation surfaced
honestly.

---

## Phase 5 - verdict

### 5.0a Aggregate confidence level

Compute one confidence level for the whole run:

| Level | Name | Conditions (ALL must hold) |
|-------|------|----------------------------|
| L1 | Verified | All types `declared` (headers parsed); no non-deterministic deps; all branches matched. |
| L2 | Strong heuristic | At least one `deduced-strong`, but no `deduced-weak`/`guessed`/`opaque`; no non-deterministic deps; all branches matched. |
| L3 | Partial | At least one `deduced-weak`/`guessed`/`opaque`; OR code calls non-deterministic primitives (`rand()`, `time()`, network, threads) unseeded; OR at least one branch is unmatched but bracketed by block-level sub-proofs (Sec 3.7). |

Special cases:
- Side-effect sinks (Sec 0.4.d) whose event sequences match exactly: no
  level drop. Documented intentional differences: no drop. Otherwise
  drop one level (L1->L2, L2->L3).
- Black-box op logs (Sec 0.4.d) imply `opaque` -> run is at most L3.
- A run with anomalies still gets a level - anomalies and confidence are
  orthogonal. "L1 with anomalies" means "we proved these exact
  divergences with high confidence."

Surface the level in RESULT.md and MISTAKES.md as `Confidence: L<n>
(<name>)` near the top.

### 5.1 Verdict outcome

After Phase 3 completes for every matched pair:
- All pairs equivalent (or intentional-refinement documented in source)
  -> write RESULT.md.
- Any pair divergent and undocumented -> write MISTAKES.md.

Write two copies: `./.proofdiff/<stamp>/verdict.md` (immutable per-run)
and `./.proofdiff/RESULT.md` (or MISTAKES.md, top-level latest). If the
previous top-level verdict had the opposite outcome, delete it first so
only one top-level filename exists.

RESULT.md and MISTAKES.md templates are in Appendix Sec 5-templates.

---

## Phase 6 - git mode specifics

Applies to Mode 2 (explicit commits) and Mode 3 (auto). Mechanics are
identical; only the choice of `(sha_a, sha_b)` differs.

### 6.1 Mode 2 - explicit commits

`proofdiff <commit_a> <commit_b> [--repo <path>]`
1. Resolve both commits (`git rev-parse`). Abort if either is invalid.
2. `git diff --name-only <commit_a> <commit_b>` lists changed files.
3. `sha_a = git rev-parse <commit_a>`, `sha_b = git rev-parse <commit_b>`.

### 6.2 Mode 3 - auto

`proofdiff [--repo <path>]`
1. Verify cwd (or `--repo`) is a git repo (`git rev-parse --git-dir`).
   Abort with a clear error otherwise.
2. `git status --porcelain`:
   - Non-empty (dirty): `sha_a = HEAD` (full hash), `sha_b = wt`.
     Changed files = `git status --porcelain` output plus untracked
     files matching the language's source extensions.
   - Empty (clean): `sha_a = HEAD~1`, `sha_b = HEAD`. Changed files =
     `git diff --name-only HEAD~1 HEAD`. Abort with a clear error if the
     repo has fewer than 2 commits.
3. MUST NOT switch branches, stash, or modify the working tree.

### 6.3 Per-file processing (shared by 6.1 and 6.2)

For each changed file F:
1. Extract both versions: `inputs/a/F <- git show <sha_a>:F`,
   `inputs/b/F <- git show <sha_b>:F` (read the on-disk file directly
   for the working-tree side when `sha_b == wt`). If F exists on only
   one side (added/deleted), record it in `meta.json` and do NOT run
   Phases 1-5 on it - there is nothing to compare; report it, but it is
   not an equivalence anomaly.
2. If F is binary or non-source (image, generated artifact, vendored
   blob), skip and note `"skipped: binary"` / `"skipped: vendored"`.
3. Run Phases 1-5 on `(inputs/a/F, inputs/b/F)`. APPEND per-file state to
   `proofdiff-state.md` under `## File: <F>` rather than overwriting.

### 6.4 Aggregation

After every file is processed:
- Any file's verdict DIVERGENT -> overall verdict MISTAKES.md, listing
  every divergent file with its anomalies.
- Otherwise RESULT.md, summarizing each file's equivalence and any
  intentional refinements.

Top-level files are copied from `./.proofdiff/<stamp>/verdict.md`. If the
previous top-level was the opposite verdict, delete it first.

### 6.5 Type-definition lookup in git mode

Prefer the header version at the target commit (`sha_b`). If the header
was renamed/removed between `sha_a` and `sha_b`, mark its references
`[type-renamed]` and analyze the rename in Phase 2 inventory matching.

---

## Distinguishing anomalies from intentional refinements

A behavior change is an ANOMALY iff ALL hold:
- It is observable at a call site of the changed function.
- It is not documented in source comments at or near the change.
- It is not documented in the project's design / change log.

It is an INTENTIONAL REFINEMENT iff at least one holds:
- A code comment at the change site states the change and its reason.
- A test (added in the same change) exercises the new behavior.
- A design doc / changelog mentions it.

When in doubt, classify as anomaly and let the reviewer re-classify.
Over-reporting is safe; under-reporting is unsafe.

---

## Failure modes (when to abort and ask for help)

Abort and surface to the user ONLY when analysis cannot produce a useful
verdict even with best-effort deduction. Default is run-and-report;
aborting is a last resort.

1. Both files in different programming languages. Cross-language
   equivalence needs setup the skill does not own (FFI boundaries,
   semantic models). Ask whether to proceed with a language-pair
   extension.
2. The two files share fewer than 30% of function names and inventory
   matching cannot establish pairs. Usually unrelated inputs. Report the
   overlap and ask for confirmation before proceeding.
3. A function in either file exceeds ~1000 lines and resists CFG
   decomposition. FIRST try Sec 3.7 block-level sub-proofs - most large
   functions decompose cleanly per landmark. Abort only if even the
   per-block proof is intractable; offer a per-block weak-equivalence
   verdict as a fallback.
4. Compiler-generated / machine-translated code (look for `// generated
   by ...` headers, opaque names like `_t1234`). Equivalence on
   generated code is the generator's responsibility; proofdiff can still
   run as a sanity check but the verdict's value is reduced.

Missing type definitions are NOT a failure mode. Run best-effort
deduction (Sec 0.4.b) and emit a weak-equivalence verdict. Aborting on
missing headers would defeat the skill on the common case (partial
checkout, single-file gist, working tree with stale-but-usable code).

---

# Appendix

Reference material: full pattern templates, worked examples, the
scaffolding extension, the algorithm pseudocode, the scratch-state
template, and the quick-reference card. The actionable method is above;
read an appendix section when a phase points to it.

## Appendix Sec 0.4.b - type-deduction heuristics

When direct lookup fails for a type T, deduce its shape from usage.
Record each deduction with a confidence tag.

Field-existence heuristics (always `deduced-strong`):

| Code pattern | Deduction |
|--------------|-----------|
| `obj.foo` (any use) | T has member `foo` |
| `obj.foo()` | T has method `foo()` |
| `obj->foo`, `(*p).foo` | `T*` / `T&` - T has member `foo` |
| `T x{a, b, c};` | T is brace-initializable, >=3 fields |
| `T x;` (default-ctor) | T is default-constructible |
| `T() {...}` definition in same file | full or partial definition recoverable |

Field-type heuristics (typically `deduced-strong`; lower if ambiguous):

| Code pattern around `obj.foo` | Likely type of `foo` |
|-------------------------------|----------------------|
| `if (obj.foo)`, `!obj.foo`, `obj.foo = true` | `bool` |
| `obj.foo + N`, `obj.foo > N`, `obj.foo++` | numeric (`int` unless N is float) |
| `obj.foo == 0`, `obj.foo += 2`, `obj.foo & MASK` | integer |
| `obj.foo == 0.5`, `obj.foo * 1.0f` | float / double |
| `obj.foo.size()`, `obj.foo.empty()`, `obj.foo.find(...)` | container or string |
| `obj.foo[i]`, `for (auto& e : obj.foo)` | indexable / iterable container |
| `obj.foo->second`, `obj.foo->first` | iterator into a `Map<K, V>` |
| `obj.foo = "literal"` | string-like |
| `obj.foo == nullptr`, `obj.foo->bar` | pointer-like |
| `obj.foo.count(k) > 0`, `obj.foo.insert(k)` | set (or map keyed on k) |
| `obj.foo.emplace(k, v)`, `obj.foo[k] = v` | map K -> V |
| `obj.foo[k] \|= mask` | map K -> integer-with-bitmask semantics |

Container element-type heuristics:
- `obj.foo.emplace(string_expr, int_expr)` -> `obj.foo: Map<string, int>`.
- `obj.foo.emplace(string_expr, string_expr)` -> `obj.foo: Map<string, string>`.
- `obj.foo.insert(string_expr)` (no value) -> `obj.foo: Set<string>`.
- `it = obj.foo.find(k); it->second` and `it->second.size()` -> value
  type is string-like or container.

Method-signature heuristics:
- `int z = obj.bar(x, y)` -> return type `int`; arg types
  `decltype(x), decltype(y)`.
- `if (obj.bar(x))` -> return type `bool` (or pointer / numeric).
- Const-ness: `const T& obj` then `obj.bar()` -> `bar` is `const`;
  `obj.bar()` followed by member writes -> non-const.

Aggregating deductions:
1. Build a deduced struct definition for T by union-ing every field
   reference and every method call site.
2. When two sites suggest conflicting types for the same field (rare),
   record both and tag the field `deduced-weak - ambiguous`.
3. Fields not referenced anywhere are unknown but NOT absent - the
   deduced struct is an under-approximation of the real type.
4. Render the deduced type in `proofdiff-state.md` with confidence tags
   visible so a human can audit.

Worked example (phonemizer-style, no `phonemizer.h`):
```
// Observed: dict_.emplace(norm_word, phonemes_str),
//           dict_.find(stem_norm)->second, dict_.erase(norm_word).
deduced (deduced-strong):  dict_ : Map<string, string>

// Observed: stress_pos_.emplace(norm_word, stress_n),
//           stress_pos_.find(matched_stem)->second  (used as int).
deduced (deduced-strong):  stress_pos_ : Map<string, int>

// Observed: onlys_words_.count(stem_norm), onlys_words_.insert(w).
deduced (deduced-strong):  onlys_words_ : Set<string>

// Observed: word_alt_flags_[norm_word] |= (1 << shift);
//           word_alt_flags_.find(stem_norm)->second  (used as int).
deduced (deduced-strong):  word_alt_flags_ : Map<string, int (bitmask)>

// Observed: ruleset_.init(), ruleset_.groups.lgroups[i].push_back(s),
//           ruleset_.groups.matchGroup(c, w, p) -> bool.
deduced (deduced-weak - nested, partial):
  ruleset_ : struct {
    init() -> void
    groups : struct {
      lgroups : Map<int, Vec<string>>
      matchGroup(char, string, int) -> bool
    }
  }
```
This is enough to build a state tree and run Phases 2-5. Claims on
deduced types are flagged in Phase 4.4 (weak-equivalence) for audit.

## Appendix Sec 0.4.d - side-effect sinks and black-box op logs

Side-effect sinks (externally observable channels):

| Sink pattern | Treatment |
|--------------|-----------|
| `std::cerr`, `std::cout`, `printf`, `log()`, `LOG_*` | Each call is an event `(channel, format-string, args)`. Two functions are sink-equivalent iff they produce the same event sequence (up to documented intentional changes, e.g. "removed redundant log line"). |
| Exceptions thrown | The exception type + message is the event. Order matters when a function may throw at multiple sites. |
| File / network I/O | The call is the event; the payload + path is the value. |
| Process exit / abort | Single terminating event; the exit code is the value. |

For each function f, record `sink_events(f)` = ordered list of
sink-channel events along each branch. Phase 3 matches the sequences
between `f_a` and `f_b` like it matches branch post-conditions.
Logging-only differences are commonly intentional refinements - flag
them under refinements, not anomalies, when commented.

Black-box state operation logs: when a member or global object's type
cannot be parsed, treat it as a black box and track the ordered sequence
of operations applied to it as part of the function's effect:
```
// f_a body
ruleset_.init();
ruleset_.groups.lgroups[3].push_back("foo");
ruleset_.groups.matchGroup('C', word, pos);
```
->
```
black_box_log(ruleset_) = [
    init(),
    groups.lgroups[3].push_back("foo"),
    groups.matchGroup('C', word, pos)
]
```
Two functions are black-box-equivalent over `ruleset_` iff the operation
logs are identical (same operations, same arguments, same order). This
sidesteps needing the object's real type while still catching real
divergences: a refactor that reorders or drops operations on an opaque
object is detectable even without the header. Black-box logs propagate
through Sec 4.4 as a separate weak-equivalence axis (`black-box-
ordered`), distinct from type provenance. Both axes must hold for the
pair to be equivalent on the affected state.

## Appendix Sec 3.4 - refactor-pattern proof templates

### 3.4.1 Early-exit -> SESE

Original short-circuits with `return` mid-function; refactor uses a
guard variable.
```c
// f_a
if (P) return E;
S;
return F;

// f_b
T result;
bool live = true;
if (P) { result = E; live = false; }
if (live) { S; result = F; }
return result;
```
Proof: split the entry domain by P.
- P => f_a returns E without executing S. f_b sets `result = E,
  live = false`, then `live` gates S off, returns E. EQUIV.
- !P => f_a executes S and returns F. f_b leaves `live = true`, enters
  the second `if`, executes S, sets `result = F`, returns F. EQUIV.

Check that S does not refer to `result` and that the order of mutations
is preserved when `live` gates multiple stages.

### 3.4.2 Loop early-return -> loop predicate

Original returns from inside a `while`; refactor adds `&& ok`.
```c
// f_a
while (cond) {
  if (P) return E;
  S;
}
return F;

// f_b
bool ok = true;
while (cond && ok) {
  if (P) { ok = false; } else { S; }
}
return ok ? F : E;
```
Proof: induction on iterations.
- Iteration i where P first holds: f_a returns E immediately. f_b sets
  `ok = false`, skips S, predicate falsifies next check, returns E.
  EQUIV.
- Loop completes without P: both return F. EQUIV.

Verify S is in the `else` branch in f_b so it does not execute when `ok`
was just set false this iteration.

### 3.4.3 Goto-elimination

Original uses `goto label;` to skip a tail block; refactor uses a guard
`if`.
```c
// f_a
if (P) { do_X; goto done; }
do_Y;
done: ;

// f_b
if (P) { do_X; }
else   { do_Y; }
```
Proof: direct case split on P. Verify `do_X` does not fall through into
`do_Y` in f_a (the `goto` is necessary).

### 3.4.4 Lambda / helper extraction

A block of f_a becomes a separate function called from f_b. Proof: treat
the called function transparently - inline its body back into f_b and
apply branch-matching as if never extracted. The state vector of the
helper MUST equal the state vector of the original inlined block;
arguments + return values must encode every state-tree leaf the block
read or wrote.

Capture-semantics check (critical for lambdas with captured state):
- By-value `[=]` / `[x]` COPIES the captured variable. The lambda's
  writes to x do NOT propagate to the outer scope. If the original
  inlined block mutated x and the lambda captures by value, equivalence
  BREAKS - flag as anomaly.
- By-reference `[&]` / `[&x]` aliases the outer x; writes propagate.
  Matches inline-block semantics.
- Mixed `[=, &x]`: audit each captured name against its use in the body.
- Method captures: `[this]` captures the pointer (member mutations
  propagate); `[*this]` (C++17) captures a copy (mutations local).
  Inline blocks always have `[this]` semantics.

When the helper is a free function, parameters are by value unless
declared as references. Same check: every state-tree leaf the inline
block mutated must be passed by reference/pointer or wrapped in an
output struct.

### 3.4.5 Iterator / pointer hygiene

Original uses an iterator from container A as an iterator into container
B (UB); refactor uses an explicit boolean flag. Proof: NOT equivalence -
this is an intentional refinement. Treat as anomaly ONLY if undocumented.
If the refactor flags it as a fix in a comment, report under intentional
refinements in RESULT.md, not as a MISTAKES.md entry.

### 3.4.6 Defensive guard hoisting

Original opens with `if (x.empty()) return <bottom>;`; refactor asserts
non-empty and the caller guards. Proof: identity on the call sites. Show
that every call site either skips the call when `x.empty()` or
substitutes the no-op return value.

### 3.4.7 Loop <-> recursion conversion

Original implements a fixed-point as a `while` loop; refactor uses
recursion (or vice versa).
```c
// f_a (loop)
T x = x0;
while (!done(x)) { x = step(x); }
return x;

// f_b (recursion)
T solve(T x) {
    if (done(x)) return x;
    return solve(step(x));
}
return solve(x0);
```
Proof:
- The loop invariant I(x) of f_a corresponds to the recursion invariant
  I(x) of f_b. Identify it explicitly: whatever property holds before
  each iteration and is preserved by `step`.
- The loop termination `done(x)` corresponds to the recursion base case.
- Equivalence reduces to: same `step`, same `done`, same `x0`. Verify
  all three.
- Watch tail-call vs accumulator: a recursion that builds the return
  value differently from the loop's accumulator may diverge. Match the
  accumulator's update rule explicitly.

### 3.4.8 Nested `if` <-> guard-clauses <-> boolean conjunction

The three forms are behaviorally equivalent; that is all this pattern
asserts. In THIS repo only two are legal output: the boolean conjunction,
or a single-exit nested form over a result var. The guard-clauses form
(multiple early returns) is FORBIDDEN by `cardinal-rules.md`; it appears
below only because you meet it in foreign code and must prove it
equivalent. Do NOT treat it as a refactor target.

```c
// f_a (nested)
if (P) { if (Q) { if (R) { return X; } } }
return Y;

// f_b (guard-clauses - FORBIDDEN house style; an equivalence variant only)
if (!P) return Y;
if (!Q) return Y;
if (!R) return Y;
return X;

// f_b alt (boolean conjunction - a house-legal single-exit form)
return (P && Q && R) ? X : Y;
```
Proof: enumerate the truth table over (P, Q, R):
- `P and Q and R` => return X in all three forms.
- Any other combination => return Y in all three forms.

Short-circuit semantics of `&&` must match: if P reads state and Q is
unreachable when !P, ensure the refactor preserves Q's non-execution
(especially when Q would have a side effect). C/C++ `&&` is
short-circuiting; equivalence holds trivially. In a language with
non-short-circuiting `and`, this proof FAILS - flag.

### 3.4.9 Call-graph reshaping (transit-state invariance)

Original calls `Lookup(X)` directly; refactor inserts a cache layer
`CacheLookup(X)` that conditionally calls `Lookup(X)`. Generally:
`A -> B` becomes `A -> B' -> B`.
```c
// f_a
T r = Lookup(X);

// f_b
T r = CacheLookup(X);  // internally: if (miss) return Lookup(X);
```
Proof:
- Establish `CacheLookup(X) == Lookup(X)` as a separate sub-theorem: for
  every X the cache layer returns the same value Lookup(X) would. This
  is transit-state invariance.
- Watch observable side-effects of Lookup: if Lookup mutates shared
  state every call (e.g. a "last-accessed" timestamp), the cache layer
  breaks equivalence on the cache-hit path. Either the refactor
  preserves the side-effect explicitly, or it is an intentional
  refinement (must be commented).
- Recurse for deeper changes: `A -> B -> C` becoming `A -> B' -> C'`
  requires proving `B' == B` AND `C' == C` (or that the path predicate
  from A to C is invariant).

Closely related to Sec 3.5 inline-detection: a function that disappears
in f_b and reappears inlined is a degenerate case of call-graph
reshaping.

## Appendix Sec 3.5a - falsification scan

Algorithm:
1. For each pair `(f_a, f_b)` and each variable V in `writes(f_a)`:
   - Walk f_a's CFG to find the conditions under which V is mutated and
     the value it takes.
   - Walk f_b's CFG for EITHER a path where V is not mutated under the
     same condition OR a path where V takes a different value.
   - The first such mismatch is a candidate counter-example.
2. For each candidate, construct the minimal entry-state that triggers
   the divergent path. Record `(entry_state, V, value_in_a, value_in_b)`.
3. If a candidate survives a quick sanity check (neither side trivially
   unreachable), it is a likely anomaly - emit immediately into a draft
   MISTAKES.md and continue scanning.
4. After the scan (bounded by a caller-set token/time budget, default
   ~20% of full-proof budget), the caller may either stop and treat the
   draft MISTAKES.md as the verdict, or continue into the full Phase 3
   proof to convert surviving pairs into a strong verdict.

Falsification mode does NOT replace the full proof - equivalence claims
still require Sec 3.3. It is highly effective for "I just refactored 2000
lines, did I break anything?" where the first regression is the priority.

In `proofdiff-state.md`, record falsification candidates under
`## Phase 3.5a (falsification)` with the entry-state and diverging
variable. Survivors the full proof later confirms equivalent (false
alarms) move to `## Phase 3.5a notes` with a short explanation.

## Appendix Sec 3.7 - block-level sub-proofs for large functions

Procedure:
1. Identify logical landmarks - points with a clean entry/exit
   interface: the start of a top-level loop; a long `if/else` cascade
   (e.g. a per-opcode dispatch); a goto target; a phase boundary marked
   by a comment like `// === parse phonemes ===`.
2. Define a local state vector for each block: the subset of the project
   state tree this block reads or writes (often a strict subset of the
   full function's - many blocks touch a handful of leaves).
3. State the sub-theorem for each block as a Hoare triple restricted to
   the local state vector:
   ```
   { local_Pre_block_i }  block_i  { local_Post_block_i }
   ```
   A standalone equivalence claim, provable without the rest of the
   function.
4. Match blocks across the two functions by landmark correspondence (the
   original's "opcode `&` handling" must correspond to the refactored's
   "opcode `&` handling" - usually obvious from comments / control
   structure).
5. Prove each sub-theorem via Sec 3.3 branch matching, restricted to the
   local state vector.
6. Compose: function-level equivalence follows from the conjunction of
   block-level equivalences PLUS a check that the inter-block flow is
   preserved (block-i's local_Post implies block-(i+1)'s local_Pre on
   both sides).

Worked-example sketch (phonemizer `matchLeftContextScore` was a
240-line function with ~15 opcode-handling blocks):

| Block | Lines (orig) | Lines (ref) | Local state vector | Local Pre | Local Post |
|-------|-------------|-------------|--------------------|-----------|------------|
| opcode `_` | 748-754 | 762-769 | `score, ci, word_pos` | `cc == '_'` | (state mutation table) |
| opcode `&` | 756-827 | 770-875 | `score, ci, prev_unstressed, phonemes_so_far`-derived | `cc == '&'` | ... |
| opcode `@` | 829-861 | 876-929 | ... | `cc == '@'` | ... |
| ... | | | | | |

Each row becomes a standalone sub-theorem; the function-level
equivalence is the conjunction. Write the block-decomposition table to
`proofdiff-state.md` under `## Phase 3.7 - <function-name> block
decomposition`. Mark each block EQUIV / DIVERGENT / INTENTIONAL. The
function's overall verdict is the conjunction.

## Appendix Sec X - experimental Python scaffolding (opt-in via --scaffold)

Status: experimental. Default OFF. The skill behaves identically to the
non-scaffolded path when the flag is absent - this preserves A/B
comparability across runs.

Rationale: reasoning tokens are expensive; SSD + Python execution is
essentially free. Several phases are pure mechanical bookkeeping (set ops
over member lists, function-to-line-range extraction, sha256 caching,
JSON diffs, verdict-template rendering). Scaffold mode offloads exactly
those phases to short Python scripts and reserves LLM tokens for genuine
reasoning (pre/post derivation, refactor-pattern recognition, anomaly vs
intentional-refinement classification).

Invocation:
```
proofdiff <inputs...> [--scaffold[=<level>]]
```
- `--scaffold` (or `=light`) - enable scaffolding for Phase 0.4
  (inventory), Phase 1 (state tree), Phase 2 (function inventory),
  Phase 4 (set ops), Phase 5 (template render + meta.json). Phase 3
  stays LLM-driven. Recommended experimental setting.
- `--scaffold=full` - additionally allow scripts to pre-compute
  candidate branch matchings in Phase 3 for the LLM to verify. Higher
  risk, larger gain. Use only after `light` is validated.
- (absent) - fully LLM-driven path. Use for the A/B baseline.

Where scaffolds may run:

| Phase | Scaffold permitted? | What it produces |
|-------|---------------------|------------------|
| 0.1 (mode resolve) | yes | `meta.json` skeleton |
| 0.2 (inherited context probe) | yes | `cache/inventories/<sha>.json` lookup |
| 0.3a (skill snapshot + diff) | yes | hash, unified diff |
| 0.3 (input archive) | yes | file copy, `git show` extraction |
| 0.4 (locate headers + type extraction) | yes | `state_tree.json` (member list, types, sha256) |
| 0.4.b (deduction from usage) | partial - emit candidates; LLM ratifies | `deduced_candidates.jsonl` |
| 0.4.d (sink + black-box logs) | yes | `sinks.json`, `black_box_logs.json` |
| 1.x (type decomposition) | yes | `state_tree.json` |
| 2.x (function inventory) | yes | `inventory_<side>.json` (name -> line range, signature, sha256-of-body) |
| 3.x (pre/post derivation) | NO under `light`; emit candidates under `full` | `branch_candidates.jsonl` |
| 3.4 (refactor pattern recognition) | NO - semantic judgment | - |
| 3.5a (falsification scan) | yes (candidate enumeration) | `falsification_candidates.jsonl` |
| 4 (set ops) | yes | `set_diff.json` |
| 5.0a (confidence aggregation) | yes (rule application; LLM confirms thresholds) | `confidence.json` |
| 5.1/5.2 (verdict render) | yes | `verdict.md` from template + JSON inputs |

Storage layout under `./.proofdiff/`:
```
./.proofdiff/
+- tmp/                                <- ephemeral scratch (this run); rm -rf at exit
|  +- grep_...                           (intermediate greps)
|  +- awk_...                            (partial parses)
|  +- ...
+- cache/                              <- content-addressable, cross-run
|  +- inventories/<sha256>.json          (function-to-line map, signatures, body hashes)
|  +- state_trees/<sha256>.json          (header member list)
|  +- lock                               (optional: file lock for parallel callers)
+- scaffold/                           <- reusable scripts (versioned alongside skill)
|  +- extract_inventory.py
|  +- extract_state_tree.py
|  +- set_diff.py
|  +- render_verdict.py
|  +- ...
+- <stamp>/
|  +- ... (existing per-run files)
|  +- scaffold/                        <- this run's scaffold outputs
|     +- inventory_a.json
|     +- inventory_b.json
|     +- state_tree.json
|     +- set_diff.json
|     +- confidence.json
|     +- scripts_used.json             <- {script_path: sha256_of_script}
|     +- logs/<script>.{stdout,stderr}
+- ...
```

Trust calibration: every claim produced by a scaffold script is tagged
in `proofdiff-state.md` and in the verdict with the script's path and
sha256:
```
T_a == T_b (over class state)
  source: scaffold/set_diff.py@sha256:abc123...
  inputs: scaffold/state_tree.json (sha256:...)
  trust: machine-deterministic - confirmed by LLM spot check below.
```

Machine-deterministic ops (trust at face value): sha256 hashes;
text-level set ops on serialised lists (members, methods); file copies,
`git show` extractions; unified diffs; JSON loads/dumps; template
rendering from JSON to Markdown.

Reasoning ops (NEVER replace with scripts): pre/post-condition
derivation; branch matching across refactor patterns; anomaly vs
intentional-refinement classification; weak-equivalence judgment calls;
writing the prose verdict.

Mandatory verification policy (the biggest risk is silent trust in buggy
scripts):
1. Every L1 confidence claim that depends on a scaffold output MUST be
   re-confirmed by at least one independent LLM spot check that reads the
   source file directly (not the script's JSON). Examples: "31 class
   members, set-equal between A and B" -> LLM reads a random 3-member
   subset from each header and confirms; "loadDictionary lines 57-460 in
   A, 345-544 in B" -> LLM reads the closing brace at the upper bound and
   confirms it is the function's actual end.
2. If the spot check disagrees with the script, downgrade the run to L3
   and emit MISTAKES.md even if no behavioral anomaly was found. A
   script-vs-manual-read divergence is itself an anomaly.
3. Every scaffold script invocation logs stdout and stderr to
   `./.proofdiff/<stamp>/scaffold/logs/<script>.{stdout,stderr}`.
4. Scripts are content-addressed: `scaffold/scripts_used.json` records
   the sha256 of every script invoked. A run cannot be reproduced unless
   the same script sha256 is used. Editing a script invalidates all
   cached outputs that depended on it.
5. L2 claims under scaffold mode are slightly weaker than L2 under the
   LLM-only path. The verdict template MUST note `confidence_basis:
   scaffold-assisted` when any scaffold output contributed to an L1/L2
   claim.

Use scaffold mode when: inputs are large (>2000 lines per side) and
Phase 1-2 would dominate the budget; running on every commit pair in a
long history; a prior run cached an inventory for one side; A/B comparing
token consumption against the baseline.

Do NOT use scaffold mode when: inputs are small (<500 lines per side -
setup overhead exceeds the win); either side is in a language without a
stable Python parser; you suspect the verdict is MISTAKES.md and want
maximum LLM scrutiny; this is the first run on a new codebase (run
unscaffolded first for a high-fidelity baseline, then enable scaffold).

A/B comparison protocol:
1. Run the same input pair twice: Run 1 no flag (baseline), Run 2
   `--scaffold` (experimental).
2. Compare the two stamp directories: verdict text (should be
   functionally equivalent - same anomaly count, same intentional
   refinements); token cost (caller measures externally); confidence
   level (scaffold must not reduce it below baseline; if it does, the
   scaffold has a bug).
3. Record in caller notes: `tokens_baseline`, `tokens_scaffold`,
   `wallclock_baseline`, `wallclock_scaffold`, any verdict-text
   divergence (treat as a scaffold bug).
4. A scaffold version is validated when 5+ A/B runs across diverse
   inputs show: identical verdict outcome (EQUIV / DIVERGENT); identical
   or smaller intentional-refinement count (scaffold may surface ones the
   LLM missed; NEVER invent); >=30% token reduction on the scaffold side;
   no L1->L3 downgrades from scaffold-vs-spot-check disagreement.

Until validated, mark scaffold-assisted verdicts
`confidence_basis: scaffold-assisted (experimental)` in the verdict
header.

## Appendix Sec 5-templates - verdict templates

RESULT.md:
```markdown
# Equivalence Proof Result

**Date:** YYYY-MM-DD HH:MM
**Mode:** <files | commits | auto-clean | auto-dirty>
**Inputs:** <file_a or sha_a>, <file_b or sha_b>
**Run archive:** ./.proofdiff/<stamp>/
**Skill version:** sha256:<skill_sha256_short>
                  (modified since last run: <yes | no>)
**Confidence:** L<1|2|3> (<Verified | Strong heuristic | Partial>)
**Confidence basis:** <LLM-only | scaffold-assisted (experimental) | scaffold-assisted (validated)>
**Verdict:** EQUIVALENT (with N intentional refinements).

## Skill change since last run
<Omitted entirely if skill_modified == false.>
The skill file driving this run differs from the prior archived copy:
- <Plain-language summary of what changed, e.g.
  "Phase 0.4 expanded with best-effort type-deduction heuristics;
   Phase 6.2 added auto-dirty-tree input mode.">
- Full diff: ./.proofdiff/<stamp>/proofdiff-skill.diff
- Prior skill copy: ./.proofdiff/<prior_stamp>/proofdiff-skill.md

If this run produces a different verdict from the prior one, review the
skill change before concluding the codebase itself regressed.

## Files compared (commit / auto mode)
| File | Verdict | Branches | Notes |
|------|---------|----------|-------|
| ...  | EQUIV   | ...      |       |

## Per-function summary
| Function | Match | Branches checked | Verdict |
|----------|-------|-------------------|---------|
| f1       | ...   | ...               | EQUIV   |
| f2       | ...   | ...               | EQUIV   |

## Intentional refinements (out-of-scope improvements)
1. <function>: <description of the deliberate behavior change>
2. ...

## Weak-equivalence caveats
- <opaque type or unverifiable path>
- <deduced-only types and their deduction confidence>

## Methodology pointer
See proofdiff-skill.md Phase 3 for the matching algorithm.
Full state in ./.proofdiff/<stamp>/proofdiff-state.md.
Skill copy at  ./.proofdiff/<stamp>/proofdiff-skill.md.
```

MISTAKES.md (alias `errors.md`; caller may specify which name):
```markdown
# Equivalence Proof - ANOMALIES FOUND

**Date:** YYYY-MM-DD HH:MM
**Mode:** <files | commits | auto-clean | auto-dirty>
**Inputs:** <file_a or sha_a>, <file_b or sha_b>
**Run archive:** ./.proofdiff/<stamp>/
**Skill version:** sha256:<skill_sha256_short>
                  (modified since last run: <yes | no>)
**Confidence:** L<1|2|3> (<Verified | Strong heuristic | Partial>)
**Confidence basis:** <LLM-only | scaffold-assisted (experimental) | scaffold-assisted (validated)>
**Verdict:** DIVERGENT - see anomalies below.

## Skill change since last run
<Omitted entirely if skill_modified == false.>
The skill file driving this run differs from the prior archived copy:
- <Plain-language summary of changes>
- Full diff: ./.proofdiff/<stamp>/proofdiff-skill.diff
- Prior skill copy: ./.proofdiff/<prior_stamp>/proofdiff-skill.md

If the prior run was equivalent and this run is divergent, verify whether
the divergence is caused by the codebase change OR by a newly strict /
newly correct check in the modified skill. Roll back the skill change to
disambiguate if needed.

## Anomalies
### A1: <file>:<function> branch <i>
**Pre (a):** <...>
**Pre (b):** <...>
**Why divergent:** <...>
**Suggested fix:** <...>

### A2: ...

## Files compared
| File | Verdict | Anomalies | Notes |
|------|---------|-----------|-------|
| ...  | DIVERGENT | A1, A2  |       |

## Per-function summary
(Same table as RESULT.md, with DIVERGENT rows highlighted.)

## Reproduction
Mode: ...
Inputs: ...
State file: ./.proofdiff/<stamp>/proofdiff-state.md
Skill copy: ./.proofdiff/<stamp>/proofdiff-skill.md
```

## Appendix Sec S - proofdiff-state.md template

Lives at `./.proofdiff/<stamp>/proofdiff-state.md`.
```markdown
# proofdiff scratch state - <inputs> - <timestamp>

## Phase 0: Setup
- Mode: <files | commits | auto-clean | auto-dirty>
- Stamp: <YYMMDD.HHMM>-<sha_a>..<sha_b> (or "-files", or "..wt")
- Run archive: ./.proofdiff/<stamp>/
- Inputs: <files / commits>
- Skill sha256: <hash> (modified since last run: <yes | no>)
- Skill diff (if modified): ./.proofdiff/<stamp>/proofdiff-skill.diff
- Inherited context: <none | from-orchestrator | from-prior-run-<stamp>>
- Language: <C++ / Rust / Python / ...>
- Type headers located: <list>
- Deduced types: <list, with confidence tags>
- Opaque types: <list or "none">
- Side-effect sinks: <stderr / log / file / network / "none">
- Black-box operation logs: <list of opaque objects tracked>

## Phase 5: Confidence
- Aggregate level: L<1|2|3> (<Verified | Strong heuristic | Partial>)
- Lowering factors: <e.g. "deduced-strong on type T",
                            "non-deterministic call to rand()",
                            "block-level only on f_x">

## Phase 3.5a: Falsification candidates (if --falsify-first was run)
- <entry_state, V, value_in_a, value_in_b, survived: y/n>

## Phase 1: Type decomposition
### Project state tree
<ASCII tree or indented bullets>

## Phase 2: Function inventory
| f_a | f_b | match-type | notes |
|-----|-----|------------|-------|
| ... | ... | exact      |       |

## Phase 3: Per-function analysis
### Function: <name>
State vector: <...>
Reads: <...>
Writes: <...>
Branches:
  - Branch 1: Pre = <...>, Post = <...> - MATCHED
  - Branch 2: ...
Verdict: EQUIV

(repeat per function)

## Phase 4: Set-theoretic summary
T_a intersect T_b = <...>
T_a \ T_b = <...>
T_b \ T_a = <...>

## Phase 5: Aggregate verdict
<EQUIVALENT | DIVERGENT>
Anomalies: <count>
Intentional refinements: <count>
Weak-equivalence caveats: <count>
```

## Appendix Sec P - algorithm pseudocode

```
def proofdiff(*args, repo=None, scaffold=None):
    # scaffold in {None, "light", "full"}.  None = LLM-only baseline.
    # Phase 0.1 - resolve mode
    mode, sha_a, sha_b, files = resolve_mode(args, repo)
    # -> mode in {files, commits, auto-clean, auto-dirty}
    # -> if mode is auto and no git -> abort

    # Phase 0.2 - inherited context (best-effort)
    inherited = read_inherited_context(prompt_state,
                                       "./.proofdiff/baseline-state.md",
                                       prior_runs="./.proofdiff/")
    # -> may pre-populate types, state_tree, prior verdicts

    # Phase 0.3a - archive the skill file itself
    stamp = make_stamp(mode, sha_a, sha_b)
    skill_sha256 = sha256_of_active_skill()
    prior = most_recent_prior_run("./.proofdiff/")
    skill_modified = prior and prior.meta.skill_sha256 != skill_sha256
    copy_skill_to("./.proofdiff/" + stamp + "/proofdiff-skill.md")
    if skill_modified:
        write_diff(prior.skill_path,
                   "./.proofdiff/" + stamp + "/proofdiff-skill.md",
                   out="./.proofdiff/" + stamp + "/proofdiff-skill.diff")
        skill_change_summary = summarise_diff(...)  # plain-language
    else:
        skill_change_summary = None

    # Phase 0.3 - archive inputs
    archive_inputs("./.proofdiff/" + stamp + "/inputs/",
                   sha_a, sha_b, files)
    # -> uses `git show`, never `git checkout`; source repo read-only

    # Short-circuit: identical prior run?
    prior = find_matching_prior_run("./.proofdiff/", mode, sha_a, sha_b)
    if prior and matches_exactly(prior, files):
        promote_to_toplevel(prior)
        return

    # Phase 0.4-0.5 - types and runtime
    if scaffold:
        # Python-side extraction; output to scaffold/state_tree.json.
        # LLM still spot-checks (verification policy, Appendix Sec X).
        types_a = run_script("extract_state_tree.py", side_a, out=...)
        types_b = run_script("extract_state_tree.py", side_b, out=...)
        spot_check_types(types_a, side_a)  # MANDATORY
        spot_check_types(types_b, side_b)
    else:
        types_a = inherited.types_a or locate_and_parse_types(input_a)
        types_b = inherited.types_b or locate_and_parse_types(input_b)
    state_tree_a = build_state_tree(types_a)
    state_tree_b = build_state_tree(types_b)

    # Phase 2 - inventories (cached by source sha256 when scaffold on)
    if scaffold:
        inv_a = cached_or_run("extract_inventory.py", side_a, sha_a)
        inv_b = cached_or_run("extract_inventory.py", side_b, sha_b)
        spot_check_inventory_sample(inv_a, side_a)  # MANDATORY
        spot_check_inventory_sample(inv_b, side_b)
    else:
        inv_a = inventory_functions(input_a)
        inv_b = inventory_functions(input_b)
    pairs, unmatched_a, unmatched_b = match_inventories(inv_a, inv_b)

    anomalies = []
    refinements = []
    weak_caveats = []

    # Optional fast path - falsification scan (Sec 3.5a) before full proof.
    if caller_flag("--falsify-first"):
        for (f_a, f_b) in pairs:
            for cand in falsification_scan(f_a, f_b, budget=...):
                anomalies.append(("falsify candidate", f_a, cand))
        if anomalies and caller_flag("--stop-on-falsify"):
            goto write_verdict

    for (f_a, f_b) in pairs:
        # Sec 3.7 - block-level decomposition for large functions.
        if function_is_large(f_a) or function_is_large(f_b):
            cfg_a, cfg_b = decompose_into_blocks(f_a, f_b)
        else:
            cfg_a = build_cfg(f_a)
            cfg_b = build_cfg(f_b)
        for branch_a in terminal_blocks(cfg_a):
            pre_a, post_a = derive_hoare_triple(branch_a, state_tree_a)
            branch_b = find_matching_branch(cfg_b, pre_a, state_tree_b)
            if branch_b is None:
                anomalies.append(("missing branch", f_a, branch_a))
            else:
                pre_b, post_b = derive_hoare_triple(branch_b, state_tree_b)
                if not logically_equivalent(pre_a, pre_b):
                    anomalies.append(("pre divergent", f_a, branch_a))
                if not logically_equivalent(post_a, post_b):
                    # Check intentional-refinement signals.
                    if documented_in_source(f_b, branch_b):
                        refinements.append((f_a, branch_a, branch_b))
                    else:
                        anomalies.append(("post divergent", f_a, branch_a))

    for f in unmatched_a:
        if not found_inlined_in(inv_b, f):
            anomalies.append(("removed function", f))
    for f in unmatched_b:
        if not found_extracted_from(inv_a, f):
            anomalies.append(("added function unexplained", f))

    weak_caveats = collect_opaque_type_references()

    # Phase 5.0a - aggregate confidence level
    confidence = compute_confidence_level(
        type_provenance_tags=collect_provenance(),
        nondeterminism=detect_nondeterministic_calls(),
        unmatched_branches=count_unmatched_branches(),
        sink_divergences=collect_sink_log_diffs(),
        scaffold_assisted=(scaffold is not None),
        scaffold_disagreements=count_spot_check_disagreements(),
    )  # -> "L1" | "L2" | "L3"
    # If any scaffold output disagreed with an LLM spot check, force
    # MISTAKES.md even on otherwise-equivalent runs.
    if scaffold_disagreements > 0:
        anomalies.append(("scaffold spot-check disagreement",
                          scaffold_disagreement_details))

    # Phase 5 - write verdicts (skill change is part of the verdict)
    archive_dir = "./.proofdiff/" + stamp + "/"
    write_state_md(archive_dir + "proofdiff-state.md", ...)
    if anomalies:
        body = render_MISTAKES_md(anomalies, refinements, weak_caveats,
                                  skill_change_summary)
        verdict_name = "MISTAKES.md"  # or "errors.md" per caller config
    else:
        body = render_RESULT_md(refinements, weak_caveats,
                                skill_change_summary)
        verdict_name = "RESULT.md"
    write_file(archive_dir + "verdict.md", body)

    # If the skill self-mutated mid-run, re-hash and append a second
    # diff under "### intra-run mutation" in proofdiff-skill.diff.
    final_skill_sha256 = sha256_of_active_skill()
    if final_skill_sha256 != skill_sha256:
        append_intra_run_diff(archive_dir, skill_sha256,
                              final_skill_sha256)
        note_intra_run_mutation_in_verdict(archive_dir + "verdict.md")

    write_meta_json(archive_dir + "meta.json", {
        "mode": mode, "stamp": stamp,
        "sha_a": sha_a, "sha_b": sha_b, "files": files,
        "skill_sha256": skill_sha256,
        "skill_sha256_final": final_skill_sha256,
        "skill_modified": skill_modified,
    })

    delete_stale_toplevel("./.proofdiff/")
    write_file("./.proofdiff/" + verdict_name, body)
```

Two judgment calls in the otherwise-mechanical algorithm:
1. `find_matching_branch` - purely structural matching is brittle. When
   in doubt, match by Pre-condition equivalence first (the
   post-condition is the result of the branch and is more likely to vary
   slightly under refactoring).
2. `documented_in_source` - read comments within ~10 lines of the change
   site. A clear "fix:", "bug:", "intentional:", or "refactor:" comment
   counts as documentation. Vague comments do not.

## Appendix Sec QR - quick reference card (for the impatient executor)

1. Resolve mode (files / commits / auto-clean / auto-dirty) and flags
   (`--scaffold[=...]`, `--falsify-first`).
2. Check `./.proofdiff/` for inherited context, a matching prior run, or
   (under `--scaffold`) cached inventories under
   `./.proofdiff/cache/inventories/<sha256>.json`.
3. Make a stamp. Archive the active `proofdiff-skill.md` to
   `./.proofdiff/<stamp>/proofdiff-skill.md`. If it differs from the most
   recent prior archived copy, write `proofdiff-skill.diff` and prepare a
   plain-language summary for the verdict.
4. Archive both inputs into `./.proofdiff/<stamp>/inputs/`. Source repo
   is read-only - use `git show`, never `git checkout`.
5. Find headers. If a type is missing, DEDUCE it from usage (Sec 0.4.b);
   tag deductions and propagate to weak-equivalence claims. Build the
   state tree.
6. Inventory functions. Match by name + signature.
7. For each matched pair:
   - Build CFGs. For functions >800 lines, decompose into per-landmark
     blocks (Sec 3.7) and prove sub-equivalence per block.
   - For each terminal block in f_a, derive Pre / Post.
   - Find the matching block in f_b with the same Pre.
   - Check Post equivalence. Compare side-effect-sink event sequences and
     black-box operation logs (Sec 0.4.d) as well.
   - Mismatch + documented -> intentional refinement.
   - Mismatch + undocumented -> anomaly.
   - Optional: `--falsify-first` (Sec 3.5a) for a fast bug-hunt scan
     before the full proof.
8. Compute the aggregate confidence level (L1 / L2 / L3, Sec 5.0a) from
   provenance tags + non-determinism flags + sink-log status.
9. Write `./.proofdiff/<stamp>/proofdiff-state.md`, `verdict.md`, and
   `meta.json` (incl. `skill_sha256`, `skill_modified`, `confidence`). If
   the skill mutated mid-run, append the intra-run diff and note it in
   the verdict.
10. Promote the verdict to the top level:
    - 0 anomalies -> `./.proofdiff/RESULT.md` (delete any stale
      MISTAKES.md first).
    - >=1 anomaly -> `./.proofdiff/MISTAKES.md` (or `errors.md`; delete
      any stale RESULT.md first).
11. NEVER touch the source git repo state. NEVER delete prior `<stamp>/`
    directories.
12. Under `--scaffold`: every script-derived L1/L2 claim MUST be
    re-confirmed by an independent LLM spot check that reads the source
    directly (not the script's JSON). If the spot check disagrees with
    the script, emit MISTAKES.md even if no behavioral anomaly was found
    - the disagreement itself is the anomaly. Tag the verdict header
    `confidence_basis: scaffold-assisted (experimental)` until the
    scaffold is validated by 5+ clean A/B runs.
