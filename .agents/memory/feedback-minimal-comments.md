---
name: keep code comments minimal — no handholding
description: Leo reads code fluently and does NOT want explanatory comments. Default to zero comments in code edits — no narration of what the code does, no design-rationale paragraphs. Only a rare one-liner for a genuinely non-obvious invariant. Stricter than the WHY-only cardinal rule.
type: feedback
---

Default to ZERO comments in code edits. Do NOT add:

- comments narrating what a line or block does,
- design-rationale paragraphs (why a fixed height, why contentMargins vs
  safeAreaPadding, why a flag, etc.) — that belongs in chat or the commit
  message, not the source,
- restatements of a well-named identifier.

A single short line for a genuinely non-obvious invariant or a named
external-bug workaround is the only acceptable comment, and even that is
rare. This is STRICTER than the WHY-only rule in [[cardinal-rules]]: the
bar for ANY comment is high. When in doubt, omit and explain in chat.

**Why:** Leo said, emphatically, "Can we PLEASE stop inserting comments
like ... I can read the code I do NOT need handholding" after repeated
verbose comment blocks in SwiftUI edits.

**How to apply:** write the code clean; put rationale in the reply or the
commit body. If a comment tells the reader nothing the code doesn't, drop
it. This applies when MOVING code too: do not preserve an existing
design-time comment block through a refactor - strip it in the move (Leo,
on a "memory-tight tier" rationale block: "I am 100% positive it is design
time comments and they do not belong to the code ... right structure and
naming should be almost self documenting"). Keep only the rare landmine a
reader cannot derive (an SDK behavior trap, a non-obvious sizing bound),
compressed to a line or two.
