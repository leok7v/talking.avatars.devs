---
name: codebase-ingest
description: Use at the start of a session (or when invoked by another skill that requires complete code understanding) to load every relevant source file in the repository into context as a single digest. Runs a local Python script (`ingest.py`, stdlib only) that produces `./tmp/ingest.txt` plus a sentinel at `./tmp/.code-ingested`. Discovery via `git ls-files` (respects `.gitignore`); also honors `.agentignore`. Skips Xcode-generated files, asset catalogs, lockfiles, binaries. Truncates LICENSE blobs. A single Read of the digest beats hundreds of per-file Reads -- fewer tool calls, deterministic order, reusable across the session. Triggered by phrases like "ingest the codebase", "read everything", "load full project context", "digest the code", or implicitly by any skill that declares this as a prerequisite.
---

# Skill -- Codebase Ingest

## What this skill does

Generates a single text digest of the project's source -- every file that matters, in
deterministic order, with a manifest at the top and a header per file -- and writes it
to `./tmp/ingest.txt`. The agent reads that digest once and then has the full codebase
in context for whatever audit, refactor, or design work follows.

Why a digest instead of N file Reads: one Read with `offset`/`limit` beats hundreds
of per-file Reads (less tool-call overhead, less context metadata noise, fully
deterministic order, reusable across the session, cacheable by `git HEAD`).

The script is `./.agents/skills/codebase-ingest/ingest.py`. Python 3 stdlib only.
Roughly 200 lines. No network. No external state.

## When to use

- Start of a session that will audit / refactor / restructure the codebase.
- When another skill (`full-codebase-review`, `simplify-architecture`, or any future
  skill that declares ingest as a prerequisite) calls this.
- When the user says "ingest", "read all the code", "load full project context",
  "digest the codebase".

MUST NOT use if:

- The user has a narrow, one-file question -- use `Read` directly.
- The codebase exceeds ~200K LOC -- push back; scope to a subtree.
- The sentinel says ingest is already fresh this session and the user has not asked
  to redo. The script handles this automatically.

## Sentinel mechanics

`./tmp/.code-ingested` records that an ingest finished, with the git HEAD and dirty
bit. On re-invocation the script compares HEAD + dirty against the sentinel:

- HEAD unchanged AND dirty bit unchanged -> "already ingested, skipping." No file
  reads. No work.
- HEAD changed OR dirty bit changed -> re-ingest automatically (the cached blob is
  stale).

| Arg | Effect |
|---|---|
| (none) | Ingest if sentinel missing or stale; otherwise print one-line "already ingested" notice. |
| `--force` | Re-ingest unconditionally; rewrite sentinel and digest. |
| `--clear` | Delete `tmp/ingest.txt` and the sentinel. Does not re-ingest. |
| `--status` | Print sentinel (or "not ingested") and exit. |
| `--scope <path>` | Restrict discovery to one subtree (e.g. `--scope src/`). Sentinel records the scope. |

Cross-session: sentinels survive. If HEAD is the same and the tree is clean, the
digest from a prior session is reused. If HEAD differs or the tree is dirty, the
script ingests again.

## How to run

```sh
python3 .agents/skills/codebase-ingest/ingest.py
```

Then:

```
Read ./tmp/ingest.txt
```

That is the whole flow. The digest opens with a header (`Repository`, `HEAD`, file
count, skip count), a directory tree of included files, a skip log explaining what
was left out and why, and a manifest mapping each path to its `start_line_in_blob`.
After that, every included file appears bracketed by
`=== FILE: <path> (N lines) ===` separators.

To jump to a specific file later:

```
Read ./tmp/ingest.txt offset=<start_line_in_blob> limit=<N+10>
```

(values come from the Manifest section.)

## What is excluded and why

Three filters in order:

1. `.gitignore` -- enforced by `git ls-files`. Build artifacts, IDE caches, vendored
   deps are gone before the script sees the file list.
2. `.agentignore` -- enforced by the script. Honors `.gitignore` syntax for the
   common cases (trailing-slash directories; bare names; globs). Use this for files
   that should ship in git for humans but MUST NOT auto-load into agent context (e.g.
   `docs/` rendered duplicates of source).
3. Built-in skip rules -- applied last:
   - Xcode-managed files (`*.xcodeproj/*`, `*.xcworkspace/*`, `*.xcassets/*`).
   - Lockfiles (`package-lock.json`, `yarn.lock`, `pnpm-lock.yaml`, `Cargo.lock`).
   - IDE settings (`.idea/*`, `.vscode/*`).
   - Binary extensions (images, fonts, archives, compiled artifacts, models).
   - Files over 200KB (noted in the skip log).
   - Files with null bytes in the first 8KB (binary content sniffing).
   - Symlinks and submodule directories (skipped as "not a regular file").

LICENSE / COPYING / NOTICE files over 1KB are TRUNCATED, not skipped -- first 5 lines
plus an elision marker. License blobs are 99% legalese, 1% attribution; the
attribution is the part agents need.

To override: add a pattern to `.agentignore` to drop something, or open the skip log
in the digest and tell the user "X was skipped -- want it included?" and pass
`--force` after adjusting the script's whitelist.

## What this skill deliberately does NOT do

- Submodule public-header surface. v1 skips submodule directories entirely (they
  appear as "not a regular file" via git). If a downstream skill needs submodule
  headers, it is responsible for a targeted read. Most projects do not have
  submodules; the cost of building this in is higher than the value.
- Symbol indexing. No tree-sitter, no parser. The digest contains source -- downstream
  skills extract symbols as they need them. A regex pass over the digest is cheap if
  a skill wants a quick index.
- Summarization. This skill READS. It does not summarize, audit, refactor, or
  recommend. Subsequent skills do that against the digest.
- Network. No GitHub API, no remote fetch. The repo on disk is the source of truth.

## Pitfalls to avoid

- Grepping the source tree instead of reading the digest. Once the digest is loaded,
  grep against the digest, not against the working tree -- that way every "hit" is
  something the agent has already seen in full context.
- Reading the digest top-to-bottom unnecessarily. Read the header + tree + skip log +
  manifest first (under 200 lines), then jump to the files the current task needs via
  the manifest offsets.
- Re-running without `--force` after editing files. If the working tree is dirty, the
  script detects that and re-ingests. If you uncommitted changes and want a fresh blob
  with the working-tree state, the dirty bit handles it.
- Editing the digest. It is a generated artifact in gitignored `tmp/`. Treat as
  read-only.
- Letting it grow stale silently. If the agent's session edits files, the digest does
  not update in real time. Re-run the script (it will detect the dirty tree) before
  relying on the digest for a second pass.

## Integration with other skills

Other skills MAY declare a prerequisite on this one. Canonical preflight:

1. Check `./tmp/.code-ingested`.
2. If missing or stale, invoke `codebase-ingest`. Idempotent.
3. Read `./tmp/ingest.txt` (or specific offsets via the manifest).
4. Proceed with the actual work.

Skills that should follow this pattern when added:

- `full-codebase-review` -> produces `./CODE-REVIEW.md`.
- `simplify-architecture` -> produces `./SIMPLIFY.md`.

## Deliverable checklist

- [ ] In a git repo (verified by `git rev-parse --show-toplevel`).
- [ ] `python3 .agents/skills/codebase-ingest/ingest.py` ran without error.
- [ ] `./tmp/ingest.txt` exists with a header, tree, skip log, manifest, and file
      contents.
- [ ] `./tmp/.code-ingested` exists with HEAD + dirty + file count + LOC.
- [ ] Skip log reviewed for false positives (anything important left out by a
      pattern?).
- [ ] Downstream skill operates against the digest, not against the working tree.
