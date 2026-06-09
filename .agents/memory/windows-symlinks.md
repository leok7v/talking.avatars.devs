---
name: Windows symlinks - how they break and the fix
description: This repo uses git symlinks for the cross-tool entry points. On Windows they break into deleted+.lnk unless git and the OS are configured for symlinks. This machine is now configured and the symlinks are real. Read before any git add, and if a fresh checkout shows broken symlinks.
type: project
---

This repo stores the cross-tool entry points as POSIX symlinks (mode
120000): `CLAUDE.md`, `GEMINI.md`, `.claude/{memory,skills,agents}`,
`.gemini/{memory,skills,agents}`, and the `.claudeignore` /
`.geminiignore` / `.cursorignore` / `.aiderignore` files. They point at
the canonical content under `.agents/`.

## Current state (the Windows 11 / Parallels checkout, C: NTFS)

Configured and working. `bin/check` passes all symlink checks. Settings:

- `git config core.symlinks true` (local AND global)
- `git config core.fileMode false` (stops the 100755 -> 100644 exec-bit
  churn a Windows checkout otherwise shows on bin/* and ingest.py)
- Windows Developer Mode is ON (lets git create symlinks unprivileged)
- `.gitattributes` pins LF; `.lnk` is gitignored

## If a fresh checkout shows broken symlinks

Symptoms: the tracked symlinks show as deleted in `git status`,
untracked `*.lnk` Windows shortcuts appear in their place, `bin/check`
reports "X is not a symlink". This happens when a clone ran without
`core.symlinks=true` or before Developer Mode was on.

Fix (no admin needed once Developer Mode is on):

```
git config core.symlinks true
git config core.fileMode false
git checkout -- CLAUDE.md GEMINI.md .claudeignore .geminiignore .cursorignore .aiderignore .claude/agents .claude/memory .claude/skills .gemini/agents .gemini/memory .gemini/skills
# then delete any leftover *.lnk shortcuts (they are gitignored junk)
```

Note: PowerShell 5.1 `New-Item -ItemType SymbolicLink` fails with
"Administrator privilege required" EVEN under Developer Mode (it does not
pass the unprivileged-create flag). That is a PowerShell limitation, not
a real capability check - `mklink` (cmd) and git both create symlinks
fine. Do not conclude symlinks are impossible from that error.

## git add discipline

Before any `git add`, run `git status` and stage ONLY files you edited
(see [[feedback-git-status-before-add]]). NEVER `git add -A` if the tree
shows symlink deletions or mode/CRLF churn - that would break the
template for Unix clones.

## Working regardless

The canonical content at `./.agents/` always resolves, symlinks or not.
Agents should read it there directly and not depend on the `.claude/` /
`.gemini/` / `CLAUDE.md` aliases. See the MANDATE in `AGENTS.md`.
