---
name: simplify-architecture
description: Use when the user asks for an architectural overview or simplification plan -- "where can we reduce code size", "how should we restructure for feature X", "is there room to simplify", "design a forward plan". Produces ./SIMPLIFY.md with concrete, file:line-grounded refactoring recommendations sequenced by dependency. Do NOT change source code. Requires complete code awareness; invokes the codebase-ingest skill first. Best run after (or alongside) a full code review for maximum signal. Triggered by phrases like "simplify", "refactor plan", "architectural overview", "reduce complexity", "how should we restructure", "make room for feature X".
---

# simplify-architecture

## Contract

MUST produce `./SIMPLIFY.md` at repo root (all 9 sections).
MUST NOT modify any source file. MUST NOT commit to git.
Every recommendation MUST use the 4-part block (shape/disappears/enabled/cost).
Every claim about current code MUST cite `file:line`.

## When to use / skip

USE: user is past "what's wrong" and wants "what should we do"; mentions
upcoming features; uses "simplify / reduce / cleaner architecture"; sets
a size-reduction target; output is a plan, not a refactor.

SKIP: codebase > 200K LOC without scoping to one subsystem; user wants
edits, not a plan.

## Prerequisite -- `codebase-ingest`

```sh
python3 .agents/skills/codebase-ingest/ingest.py
```

Then `Read ./tmp/ingest.txt`. Idempotent -- short-circuits if HEAD +
dirty bit are unchanged.

If `./CODE-REVIEW.md` exists, read it now. Bugs and structural issues are
already enumerated; this skill designs the refactor that retires them.

MUST NOT read source files directly inside this skill. Use only the
ingest digest.

## Steps

### Step 1 -- Ingest (as above, do not skip)

### Step 2 -- Quantitative baseline

Write (or re-run) `./tmp/code_analysis.py`. Per-file columns:

- LOC (code/comment/blank), function count.
- Complexity proxy: count of `if`/loop/branch/`&&`/`||`/`case`/null-coalesce.
  Same proxy across all files in the same language.
- Project-specific anti-patterns (untyped collections, unsafe casts,
  force-unwraps, swallowed errors).
- Top-N by LOC; top-N by complexity.

Print actual numbers in SIMPLIFY.md section 0.

### Step 3 -- Identify structural problems

Count sites for each pattern; cite worst offenders:

1. Type epidemic -- untyped collection (`Any`/dynamic dict/variant) used
   as the canonical message/event/config/row type.
2. Kitchen-sink class -- one unit > 500 LOC owning 4-5 unrelated
   responsibilities.
3. Magic indices/strings -- `array[0]` with semantic meaning used as
   gating logic throughout.
4. Interface layer doing business logic -- long UI/handler files with
   business logic inline.
5. Placeholder for upcoming feature -- dead class/disabled flag showing
   where tooling was meant to plug in.
6. Duplicated logic -- same 5-line block appearing 5+ times.
7. Platform/variant switch repeated across files instead of one helper.

### Step 4 -- Write each recommendation as a 4-part block

```markdown
### N.M Title

**Shape.**    <code snippet showing proposed structure>
**What disappears.**  - specific class/function/pattern <file:line>
**What's enabled.**   - specific upcoming feature or extensibility
**Cost.**     - new LOC (rough); migration risk
**Estimated saving.** - net LOC; bug classes retired
```

If "what disappears" is empty, do not make the recommendation.
If "what's enabled" is empty, move it to section 4 (Cross-cutting
cleanups) and label it a stylistic rearrangement.

### Step 5 -- Be honest about size reduction

NEVER promise more than the math supports:

1. Sum LOC in primary language(s).
2. Per recommendation, estimate net LOC delta (additions - removals).
3. Sum deltas; express as percentage cut.

Realistic range for a behaviour-preserving refactor: 20-40% LOC.
State this explicitly in section 0. The bigger win is usually complexity
-- phrase it: "X bug classes become syntactically impossible; Y crash
sites collapse to one; LOC drops by Z%."

### Step 6 -- Sequence by dependency

MUST write a phased plan:

- Phase 0 -- Hygiene. Low-risk mechanical fixes. Sets CI baseline.
- Phase 1 -- Foundation type (typed messages/events/config). All later
  phases depend on it. Migration shim for on-disk data.
- Phase 2 -- Interface unification. Protocols/traits replace concrete
  couplings. Mechanical; no behaviour change.
- Phase 3 -- Foundation feature. The new capability all later features
  branch from.
- Phase 4 -- Big consolidation. Gate behind a debug flag; run both paths
  in parallel for parity; flip the default; delete the legacy.
- Phase 5+ -- Feature build-out on the new foundation.

State which phases can run in parallel. State explicit stopping points.
Give each phase a time bucket (days, not hours).

### Step 7 -- Document what STAYS

MUST include a "What stays" section. Call out files long for justified
reasons (hash-map, complex state machine, complex UX surface). Without
it the doc reads as "rewrite everything."

### Step 8 -- Risks and mitigations (table)

Common rows: data migration breaks users; parity testing weak; feature
creep; performance regression; build system breaks across module
boundaries.

### Step 9 -- Self-verification

1. Pick 5 random `file:line` citations; open each in the digest. Verify.
2. Sum "Estimated saving" numbers; compare to headline in section 0.
   MUST match within ~5%.
3. Re-read "What disappears" -- are any load-bearing in ways you forgot?

## Pitfalls

- NEVER write vague abstractions. "Split `Foo` (808 LOC) into `FooPicker`,
  `FooModel`, `FooStore` along internal boundaries at lines X-Y, A-B" is
  a recommendation. "Make it more modular" is not.
- NEVER invent patterns the codebase doesn't lean toward without strong
  justification.
- NEVER double-count LOC savings across overlapping recommendations.
- NEVER ignore tests. The plan MUST address how each phase will be
  validated ("run new and old paths in parallel behind a flag").
- NEVER cite a file you haven't read in the digest.
- NEVER skip section 6 ("What stays").
- NEVER spawn subagents to re-read the codebase in parallel. They lose
  cross-file connections. Subagents are only for: one independent
  verification of a risky design call, or one specialised research
  question.

## Companion skills (execution phase)

- `refactor-to-discipline` -- Phase 0/Phase 4 mechanical fixes.
- `sese` + `proofdiff` -- load-bearing functions; every transform must
  be provably behavior-preserving.
- `intent-doc` -- write `<name>-intent.md` when Phase 1 foundation type
  lands.

## Time budget

- 5K-15K LOC, prior ingest in same session: 2-4 hours.
- 15K-50K LOC: 4-8 hours.
- 50K-200K LOC: 1-3 days; cost analysis is coarser.
- Without prior ingest: add ingest time.

## `SIMPLIFY.md` structure (9 sections)

```
0. Honest framing on size reduction
1. The N structural problems
2. Architectural recommendations (4-part blocks)
3. New features (designed to fit the refactor)
4. Cross-cutting cleanups
5. Suggested implementation order (phased)
6. What stays the way it is
7. Risks and mitigations (table)
8. What you get when this is done
9. Methodology and quantitative basis
```

## Deliverable checklist

- [ ] `codebase-ingest` invoked first (`tmp/.code-ingested` exists).
- [ ] `tmp/ingest.txt` read end-to-end.
- [ ] `./tmp/code_analysis.py` exists with current baseline numbers.
- [ ] `./SIMPLIFY.md` exists at repo root with all 9 sections.
- [ ] Each recommendation uses the 4-part shape/disappears/enabled/cost block.
- [ ] Every `file:line` citation is verifiable.
- [ ] Size-reduction claim honest; matches sum of per-recommendation
      deltas (+-5%).
- [ ] Phased implementation order with dependency rationale.
- [ ] "What stays" section present.
- [ ] Risk table present.
- [ ] No source file modified.
- [ ] Output states "no source files modified" and "not committed to git."
