---
name: no Co-Authored-By trailer in commits
description: Leo's preference: do NOT append "Co-Authored-By: Claude ..." to commit messages
type: feedback
---

Do not add `Co-Authored-By: Claude ... <noreply@anthropic.com>` (or any Co-Authored-By trailer) to commit messages. Plain commit message body, ending without a trailer.

**Why:** Leo prefers his own credentials only on commits in his repos. The "Co-Authored-By" trailer is Anthropic's default suggestion for AI-assisted commits but he has explicitly opted out across his projects.

**How to apply:** when committing in this repo, write the commit message body and stop. No "Co-Authored-By: ..." trailer at the end. If a previous commit slipped through with one, expect to be asked to rewrite history before push.
