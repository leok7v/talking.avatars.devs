---
name: commit directly to main, never branch
description: Leo is the sole committer on this repo and develops entirely on main. Do NOT create feature/topic branches or PRs; commit straight to main. Overrides the generic "branch first on the default branch" habit.
type: feedback
---

Commit directly to `main`. Do NOT create feature/topic branches, and do
NOT open pull requests.

**Why:** Leo is the sole committer here with no review workflow, so
branches and PRs add friction and a cleanup step for zero benefit. The
generic harness habit of "branch first when on the default branch" does
not apply to this repo.

**How to apply:** when asked to commit, commit on `main`. No
`git checkout -b`, no PR branch, no `git push -u <branch>`. Squash / amend
as the user directs. Pair with [[no-coauthored-by]] (plain message, no
trailer) and [[feedback-git-status-before-add]] (status before staging).
