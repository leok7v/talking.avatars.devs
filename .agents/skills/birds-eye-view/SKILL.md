---
name: birds-eye-view
description: Use AFTER `codebase-ingest` to do a triage pass over the digest, classify each source file as [sese-violation | polish-only | clean | bug-suspected | architectural], and emit (a) a human-readable triage doc `./tmp/birds-eye.md` and (b) an executable batch `./tmp/birds-eye/run.sh` that dispatches per-file fixes to FRESH subprocess agents (`claude -p`, `gemini -p`, `codex exec`). Keeps the orchestrator's context lean -- every per-file fix runs in its own isolated context with only one file + one skill body loaded. Triggered by phrases like "birds eye view", "scan the project", "what needs fixing", "plan a refactor sweep", "triage the codebase", or after a `full-codebase-review` when the user wants action rather than another document.
---

# birds-eye-view

## What this skill MUST produce

1. `tmp/birds-eye.md` -- triage document, all 7 sections.
2. `tmp/birds-eye/run.sh` -- executable batch; dispatches only bucket-A and bucket-B files.

MUST NOT edit any source file. MUST NOT bundle multiple files into one subprocess call.

## Prerequisite

`tmp/ingest.txt` MUST exist and be fresh. If not:

```sh
python3 .agents/skills/codebase-ingest/ingest.py
```

Then `Read ./tmp/ingest.txt` end-to-end before triaging. The manifest
(`path | lines | start_line_in_blob`) is your citation source.

## When to use / skip

USE: user says "what needs fixing", "scan the project", "birds eye view",
"plan a refactor sweep"; or after `full-codebase-review` when the user
wants action, not another document; or after recent changes and the user
wants a project-wide discipline check.

SKIP: single-file work (edit it directly); codebase not yet ingested;
codebase known to be SESE-clean and polished.

## Triage rubric

Classify each file into ONE bucket. When in doubt between two, pick the
more conservative (clean > polish > sese-violation).

### Bucket A -- SESE violation

Route to `sese` skill. File qualifies if ANY function shows ANY of:

- More than one `return` in the body, EXCEPT a top-level if/else-if/else
  or switch dispatch where each terminal arm returns its own value (that
  shape is allowed - `cardinal-rules.md` / `single-exit-discipline.md`).
  An early/bailout `return` interrupting a sequence of real work IS a
  violation.
- `break` or `continue` inside a loop. (`break` inside a `switch` case
  is fine; `break` to escape an enclosing loop is not.)
- `goto`.
- `guard let ... else { return }` or early `if !x { return }` (Swift and
  equivalents in other languages).
- A `bool ok` / `bool success` / `int rc` flag whose only role is to
  collapse a multi-return into a single-return (cosmetic single-exit).

### Bucket B -- Polish only

Route to `polish-file` skill. File is SESE-clean but has ANY of:

- A function > ~40 LOC.
- Nesting depth > 3.
- Abbreviated or generic names (`handle`, `process`, `doWork`, `cfg`,
  `tmp`) not matching a project-local convention.
- Near-identical 5+ line blocks repeated 3+ times in the same file.
- Comments describing WHAT the next line does (not WHY).
- Dead code, unreachable branches, commented-out blocks, unused imports.
- Style drift from neighbouring files.

### Bucket C -- Clean

No signals from A or B. Mention in triage doc so the user knows it was
considered. No dispatch.

### Bucket D -- Bug suspected

A real defect (race, off-by-one, unhandled error, leak, use-after-free).
NOT polishable in an isolated subprocess -- needs full project context.

Route to: a flagged note in `tmp/birds-eye.md`. MUST NOT add to `run.sh`.

### Bucket E -- Architectural

Structural issue spanning files (kitchen-sink class, platform switch
duplicated across files, magic-index pattern). Cannot be fixed by a
single-file subprocess.

Route to: recommend `simplify-architecture`. MUST NOT add to `run.sh`.

## Steps

### Step 1 -- Confirm ingest is fresh

```sh
python3 .agents/skills/codebase-ingest/ingest.py --status
```

If stale or missing, run the script without `--status`. Then
`Read ./tmp/ingest.txt`.

### Step 2 -- Walk the manifest

For each `path | lines | start_line_in_blob` row, classify into A/B/C/D/E.
Be specific in rationale: "3 early returns in `parse(_:)`" not "has SESE
violations". The subprocess doesn't need the citations (it re-reads the
file), but the triage doc does so the user can audit dispatch decisions.

### Step 3 -- Write `tmp/birds-eye.md`

MUST include all 7 sections (see Appendix A for template).

### Step 4 -- Write `tmp/birds-eye/run.sh`

Run dispatches sequentially (parallel risks two subprocesses touching the
same file). Each command logs to its own file; prints a one-line summary.

MUST NOT include bucket-D or bucket-E files in `run.sh`.

See Appendix B for the canonical script template.

### Step 5 -- Optionally execute

If the user has authorised:

```sh
bash tmp/birds-eye/run.sh
```

After it finishes:

```sh
git diff --stat
```

Spot-check a handful of per-file logs. If a file shows no diff but should
have changed, open its log to see what happened.

## Self-verification (before declaring done)

1. Every dispatched file's rationale is SPECIFIC (line numbers and
   function names, not "has SESE violations").
2. No file appears in both SESE and Polish buckets. SESE subsumes polish.
3. No bucket-D or bucket-E file appears in `run.sh`.
4. Spot-check 2-3 random rationales against the digest. False positives
   waste subprocess minutes.

## Pitfalls

- NEVER read files outside the digest. The digest is the source of truth.
- NEVER bundle multiple files into one subprocess prompt. One subprocess
  = one file = one skill.
- NEVER include file contents in the subprocess prompt. The subprocess
  reads the file itself; the prompt names only the file and skill.
- NEVER dispatch a file with 30+ violations. Flag for manual handling or
  `refactor-to-discipline`, not a one-shot subprocess.
- NEVER route bug-suspected files to polish or SESE subprocess. The
  subprocess "fixes" discipline and leaves the bug intact (possibly
  obscured). Bugs route to a full-context code-writer.
- NEVER re-run `run.sh` after partial completion without reverting or
  removing already-edited files first.
- NEVER trust subprocess exit code 0 alone. Always confirm with
  `git diff --stat` after the batch.

## Companion skills

- `codebase-ingest` (prerequisite)
- `sese` (per-file SESE conversion target)
- `polish-file` (per-file polish target)
- `refactor-to-discipline` (heavier sister of polish; rarely dispatched
  by birds-eye -- needs more cross-context judgment)
- `proofdiff` (used inside `sese` dispatches to verify behavior)
- `simplify-architecture` (next step when triage surfaces architectural
  issues)
- `full-codebase-review` (alternative end-state when the user wants a
  document rather than an action plan)

## Deliverable checklist

- [ ] `codebase-ingest` confirmed fresh (or re-run).
- [ ] `tmp/ingest.txt` read end-to-end before triage.
- [ ] Every file in the manifest classified into A/B/C/D/E.
- [ ] `tmp/birds-eye.md` exists with all 7 sections.
- [ ] Every SESE/polish row has a specific rationale (function + line).
- [ ] No file is in both SESE and Polish buckets.
- [ ] `tmp/birds-eye/run.sh` exists, is executable, dispatches only
      bucket-A and bucket-B files.
- [ ] If executed: `git diff --stat` checked; zero-diff dispatches
      investigated in per-file log.
- [ ] No source file was modified by this skill directly.

---

## Appendix A -- `tmp/birds-eye.md` template

```markdown
# Birds-eye Triage -- <date>

Based on `tmp/ingest.txt` (HEAD <sha>, dirty: <true|false>, <N> files, <M> LOC).

## 1. Architectural narrative (1-3 paragraphs)

What the project IS. The shape of the layering. What it does well.
What patterns it leans on.

## 2. SESE violations (route to `sese`)

| File | Violations | Rationale |
|---|---|---|
| src/Foo.swift | 3 early returns, 1 guard-else-return | `parse(_:)` exits early on each token class |

## 3. Polish opportunities (route to `polish-file`)

| File | Issues | Rationale |
|---|---|---|
| src/Baz.swift | nesting depth 5 in `render()` | extract per-block helpers |

## 4. Bugs suspected (manual review, NOT dispatched)

- src/Net.swift -- `reload()` may run a synchronous file coordinator on the main thread.

## 5. Architectural issues (route to `simplify-architecture`)

- Duplicated `if Platform.X` switch in 6 files. Consolidate into one Platform helper.

## 6. Clean files (no action)

src/A.swift, src/B.swift, ...

## 7. Dispatch plan

`tmp/birds-eye/run.sh` is the executable batch. To run all dispatches:

    bash tmp/birds-eye/run.sh

Logs land in `tmp/birds-eye/<file>.log`.
```

## Appendix B -- `tmp/birds-eye/run.sh` template

```sh
#!/bin/sh
set -u
mkdir -p tmp/birds-eye

dispatch_sese() {
    file="$1"
    base=$(basename "$file")
    echo "==> sese: $file"
    claude -p "Read .agents/skills/sese/SKILL.md and apply SESE to $file. Edit in place. Verify with proofdiff. Do not read other source files. Report one-line summary." \
        > "tmp/birds-eye/$base.sese.log" 2>&1
    rc=$?
    echo "    exit=$rc  log=tmp/birds-eye/$base.sese.log"
}

dispatch_polish() {
    file="$1"
    base=$(basename "$file")
    echo "==> polish: $file"
    claude -p "Read .agents/skills/polish-file/SKILL.md and polish $file. Edit in place. Do not read other source files. Report one-line summary." \
        > "tmp/birds-eye/$base.polish.log" 2>&1
    rc=$?
    echo "    exit=$rc  log=tmp/birds-eye/$base.polish.log"
}

# --- SESE dispatches ---
dispatch_sese    "src/Foo.swift"
dispatch_sese    "src/Bar.swift"

# --- Polish dispatches ---
dispatch_polish  "src/Baz.swift"
dispatch_polish  "src/Qux.swift"

echo "done. Inspect changes with: git diff --stat"
```

Keep the helper functions at top; the calls at bottom are the only
project-specific content.

## Appendix C -- Delegation command forms

All prompts MUST constrain the subprocess to one file. The subprocess
auto-loads `AGENTS.md` / `CLAUDE.md` / `GEMINI.md` from cwd.

SESE prompt:
```
Read .agents/skills/sese/SKILL.md and apply SESE to <file>.
Edit in place. Verify with proofdiff. Do not read other source files.
Report one-line summary.
```

Polish prompt:
```
Read .agents/skills/polish-file/SKILL.md and polish <file>.
Edit in place. Do not read other source files. Report one-line summary.
```

Entry points by host agent:
- Claude Code (verified): `claude -p "<prompt>"`
- Gemini CLI: `gemini -p "<prompt>"`
- Codex CLI: `codex exec "<prompt>"`
- Aider (one-shot): `aider --message "<prompt>" --no-stream <file>`
