---
name: always git status before git add -A and commit
description: Before any `git add -A` (or `git add .`) followed by commit, run `git status` first and READ the staged-files list. The user often drops new files into the cwd between turns; sweeping them into a commit whose message describes only your own work is a transparency failure that pollutes the public history.
type: feedback
---

Before any `git add -A` or `git add .` followed by `git commit`, ALWAYS run `git status` first and read the list of files being staged. If the list contains anything you did not author or are not aware of, STOP and ask the user about it before committing.

The user works in parallel. Between two of your turns they may have created files (rendered artefacts, draft skills, scratch work, downloaded samples) in the cwd. A blind `git add -A` sweeps those into your commit, the commit message describes only your own work, and the public git history ends up misleading.

## When this rule fires

- Any commit-and-push chain that uses `git add -A`, `git add .`, `git add :/`, or any wildcard staging.
- Any `git commit -a` (which auto-stages all tracked changes - same risk for files you didn't know existed).
- Any helper script (custom or borrowed) that does staging plus commit in one step without an intervening status check.

## What to do

1. **Run `git status --short` first.** Read the entire output, not just the first line.
2. **Account for every line.** Every `M`, `A`, `D`, `R`, `??` should match either your edits or files you explicitly know are intended.
3. **For unfamiliar files**, ask the user: "I see X, Y, Z appeared since my last turn - intended for this commit, or separate?"
4. **If the user is away (autonomous mode)**, prefer staging-by-name (`git add file1 file2 ...`) over `git add -A`. Slightly more typing, eliminates the silent-sweep failure mode entirely.
5. **If you've already over-staged but haven't committed yet**, `git restore --staged <file>` to unstage before committing.
6. **If you've already committed but haven't pushed**, `git reset --soft HEAD~1` to undo the commit (keeping changes staged), then re-stage selectively and re-commit with an accurate message.
7. **If you've committed AND pushed** (the failure mode hit twice), surface to the user immediately with: what files swept in beyond your intent, whether the outcome is still correct, what the commit message claims vs what it actually contains, and offer either a follow-up clarifying commit OR a force-push with an amended message (only with explicit user go-ahead per the evolve-not-ask "irreversible action" carve-out).

## Why this is a discipline, not just a nicety

A commit message is a contract with future readers. "Round 34: add pdf skill" means "this commit adds the pdf skill" - readers will trust it for archaeology, blame, revert, code review. If the commit also silently moves other files into the repo, the trust is broken; future debugging will reach the wrong conclusion and waste time.

For shared / public repos this is also a transparency failure: collaborators inspecting your commits expect what you describe, not a sweep.

**Why:** Hit this exact failure mode in Rounds 34 and 35 of the AGENTS template build-out. Both times the user had dropped rendered docs/* artifacts into the cwd between turns; both times `git add -A && git commit && git push` ran in a chained command and only discovered the over-staged files in the post-push status output. Outcome was acceptable both times (the files belonged in docs/ per the round's own conventions), but the commit messages misrepresented the actual change set in a public history. Two strikes; the third would be a real bug.

**How to apply:** before EVERY commit-and-push chain, even when you "know" what's staged because you just edited those exact files yourself, run `git status --short` and read the output. If anything is unfamiliar, deal with it before committing. Treat staging blindness as a class of bug like any other - the cost of catching it is one extra command; the cost of missing it is a polluted public history.
