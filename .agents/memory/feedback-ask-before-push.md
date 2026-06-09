---
name: commit locally, ask before pushing
description: Leo wants local commits made freely but NO git push without asking first, each time. Refines the earlier "frequent commits and push" stance - committing is free, pushing is gated.
type: feedback
---

Commit locally as often as useful, but do NOT `git push` without asking
Leo first, each time. Some commits are worth reverting locally before they
ever leave the machine; pushing publishes them.

**Why:** Leo: "You are pushing too much. Some commits worth local reverse
from time to time. commit locally and ask me when you want to push." This
refines the earlier "no harm in frequent commits - easier to backtrack"
(that was about COMMITS; the PUSH is the gated step).

**How to apply:** commit to `main` locally per [[feedback-commit-to-main]]
(plain message, no trailer per [[no-coauthored-by]], status-first per
[[feedback-git-status-before-add]]). At a natural push point, ASK before
`git push`; batch several local commits into one push on the go-ahead.
