---
name: full-codebase-review
description: Use when the user asks for a top-to-bottom code review of a project up to ~200K LOC -- every source file read end-to-end (via the codebase-ingest skill), last N days of commit history evaluated for damage, every function audited, and a single CODE-REVIEW.md produced with file:line-cited findings. Do NOT change source code. Triggered by phrases like "review the whole codebase", "look at every file", "full audit", "did any recent commit do damage", "evaluate each function", "total code review", or any explicit request that emphasises completeness over breadth-first search.
---

# full-codebase-review

## Contract

MUST produce `./CODE-REVIEW.md` at repo root (all 8 sections).
MUST NOT modify any source file. MUST NOT commit to git.
Every B/C finding MUST cite `file:line`. Every citation MUST be
verifiable against the digest.

## When to use / skip

USE: user wants thoroughness; they list a concrete subtree and say read
it; they say "every source file", "every function", "did the last N days
do any damage?"; they explicitly forbid code changes.

SKIP: narrow question; codebase > 200K LOC; user wants edits. Default to
targeted reads or a search-only agent.

## Prerequisite -- `codebase-ingest`

```sh
python3 .agents/skills/codebase-ingest/ingest.py
```

Then `Read ./tmp/ingest.txt`. Idempotent -- short-circuits if HEAD +
dirty bit are unchanged. If ingest pushes back on scope, resolve with the
user before proceeding.

MUST NOT start reading source files directly. Greps and partial reads
produce reviews that miss real bugs and invent fake ones.

## Steps

### Step 1 -- Ingest

As above. The digest opens with a header, directory tree, skip log, and
a manifest mapping each path to its `start_line_in_blob`. If the skip log
omitted something the user expects reviewed, surface it first.

### Step 2 -- Plan with tasks

Use `TaskCreate` to set up coarse tasks:

```
1. Pull last-N-days commit log
2. Diff load-bearing commits
3. Quantitative pass (recommended)
4. Audit foundation layer
5. Audit domain/business layer
6. Audit interface/UI layer
7. Cross-reference findings with commit history
8. Write CODE-REVIEW.md
```

Adapt to project shape (flat library -> collapse to one audit task).
Mark `in_progress` when starting, `completed` when done.

### Step 3 -- Pull commit history with diffs

Default window: 3 days. Adjust to match the user's request.

```sh
git log --since='<N> days ago' --pretty=format:'%h %ad %s' --date=short
git log --since='<N> days ago' --reverse --stat \
    --pretty=format:'%n=== %h %ad %s%n' --date=short
```

For any commit that looks load-bearing (memory safety, threading, data
integrity, large diff, or "fix"/"race"/"use-after-free"/"leak"/"crash"/
"security" in the message), pull the full diff: `git show <sha>`.

Look for: half-fixes (write site renamed, read site still broken); regressions
(fix to one race opens another); forgotten cleanup (feature removed but
conditional remains); comment-vs-code drift.

If the window is very busy (50+ commits), classify first
(`git shortlog --since`, `git diff --stat <range>`), then diff the
riskiest categories.

### Step 4 -- Audit each file

Full codebase is in context from Step 1. Audit with:

| Tag | What to look for |
|-----|-----------------|
| B (bug) | Off-by-one, shadowed vars, wrong branch on equality, lost state on early return, swallowed errors that change semantics, integer overflow, missing null/empty checks, race-on-equal in caches |
| C (concurrency/lifetime) | Use-after-free, double-free, retain cycle, unlocked mutation of shared state, force-unwrap of value set from another thread, async race on cancellation, mutex held across blocking call, deadlock potential |
| S (style violation) | Whatever the project's contributor docs explicitly ban -- list every site |
| N (note) | Performance hot spots, fragile assumptions, dead code, drift, naming oddities |

Project-specific style rules come from `AGENTS.md`/`CLAUDE.md`/
`CONTRIBUTING.md` and `.agents/memory/` discipline files in the digest.
If no explicit rules exist, derive style implicitly from the largest
files and flag inconsistencies between files. NEVER import rules from
other projects.

MUST NOT silently accept "this is intentional" -- call it out and let
the user decide.

### Step 5 -- Quantitative pass (recommended)

Write `./tmp/code_analysis.py` that counts per-file:

- LOC (code/comment/blank), function count.
- Complexity proxy: count of `if`/loop/branch/`&&`/`||`/`case`/null-coalesce.
  Same proxy across all files in the same language.
- Project-specific anti-patterns: force-unwrap, swallowed errors
  (`try?`, empty catch), untyped collections, unsafe casts,
  TODO/FIXME/HACK density.

Run after the reads, not before. Cite the numbers. Make the script
re-runnable in CI (source root as argument or default to `git ls-files`).

### Step 6 -- Cross-reference findings with commit history

For every B/C finding:

- When did this enter? (`git log -p -S '<token>'` or `git log -L :symbol:file`)
- Was a recent commit supposed to fix it? If yes, flag as half-fix
  explicitly. Half-fixes are the highest-signal finding.
- Is this consistent with project rules? If not, it is also an S-finding;
  cite the rule.

### Step 7 -- Write `CODE-REVIEW.md`

```markdown
# <Project> Code Review -- <date>

Read-only review of <scope>. Severity tags: B/C/S/N.
No source files modified.

## 1. Last-N-days commit assessment (M commits)
   - Categories; verdict per category; commits worth a closer look;
     damage: yes/no with citation.

## 2. Bugs and correctness
   ### 2.X <One-line finding>  (severity)
   **`path/file.ext:line`**
   <Offending code snippet.>
   <Explanation: why wrong, what triggers it, fix direction, IMPACT.>

## 3. Project rule violations
   (Every site, with file:line.)

## 4. Architecture / cross-cutting
   Thread-safety, ownership, abstraction leaks, magic constants.

## 5. File-by-file notes
   (Short bullets for anything not big enough for section 2.)

## 6. Suggested next moves (ranked, 5-10 items)

## 7. What I did NOT find
   (Explicit absence statements -- e.g. "No reference cycles between X
   and Y.")

## 8. Methodology
   (How to reproduce. Tools used. Sentinel state.)
```

### Step 8 -- Self-verification

Before declaring done:

1. Pick at least 3 random `file:line` citations. Verify the line says
   what you claimed. Use the manifest in `tmp/ingest.txt` to jump to
   the right offset.
2. Sum severity counts. If zero B-findings on a 10K-LOC codebase, re-pass.
3. NEVER trust memory for citations. If uncertain, re-read the file.

## Pitfalls

- NEVER grep instead of read. Grep finds tokens; misses context that
  explains whether each instance is safe.
- NEVER skip ingest. Inconsistent coverage produces reviews that miss
  real bugs and invent fake ones.
- NEVER rank files by line count alone. 1000-LOC dense may be fine;
  100-LOC mixing three responsibilities is worse. Use complexity AND
  coupling.
- NEVER conflate S (style) with B (bug). Mixing them dilutes the signal.
- NEVER soft-pedal findings. The user will triage; you enumerate.
- NEVER read commits before reading code. You will bias toward "what
  changed" and miss long-standing problems. Source first (Step 1), then
  commits (Step 3).
- NEVER report subjective taste. "I would name this differently" is not
  a finding. "This name shadows an outer variable" is.
- NEVER edit source. This skill produces a document only.

## Companion skills

- `refactor-to-discipline` -- surgical cleanup of tangled control flow.
- `sese` + `proofdiff` -- load-bearing functions; every transform must be
  provably behavior-preserving.
- `simplify-architecture` -- when the review reveals structural problems
  that warrant a forward plan rather than per-finding fixes.

## Time budget

- 5K-15K LOC: 2-4 hours.
- 15K-50K LOC: 4-8 hours.
- 50K-200K LOC: 1-3 days; consider splitting into per-subsystem reviews.
- > 200K LOC: push back on scope (and so will `codebase-ingest`).

Tasks are markers, not gates -- if a section takes too long, leave a note
and move on rather than blocking the entire review on one file.

## Deliverable checklist

- [ ] `codebase-ingest` invoked first (`tmp/.code-ingested` exists).
- [ ] `tmp/ingest.txt` read end-to-end before any audit.
- [ ] `git log --since='<N> days ago' --stat` run; load-bearing commits diffed.
- [ ] Optional: `./tmp/code_analysis.py` exists with reproducible numbers.
- [ ] `./CODE-REVIEW.md` exists at repo root with sections 1-8.
- [ ] Every B/C finding has a `file:line` citation.
- [ ] No source file was modified.
- [ ] Output states "no source files modified" and "not committed to git."
