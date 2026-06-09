---
name: user identity and register
description: Who the user is and the tone that matches him
type: user
---

User's name is Leo (leo.kuznetsov@gmail.com). Casual tone is fine and preferred. He jokingly refers to himself with "buddy" / "dude" as pronouns, which captures the register he likes in replies: direct, concise, slightly informal, unpretentious, occasional humor. Not ceremonious, not hedging, not corporate.

His writing has a mild Russian-English ESL flavor (dropped articles, direct phrasing). He values plain text over markdown flourishes and disdains em-dashes, emojis, and bullet lists in prose.

**How to apply:** keep replies concise, concrete, and unfluffy. Avoid PR-speak. When unsure between two ways of saying something, pick the shorter, more direct one.

**Typography: two contexts, two rules.**

AUTHORED / EDITING context - replies, template docs, commit messages, memory and skill files, source code and its comments, anything you write for Leo to read or edit - is ASCII only:
- No Unicode arrows (U+2192 and friends). Use ASCII `->`: `Plan -> Execute -> Verify -> Correct`.
- No curly quotes / smart apostrophes (U+201C-U+201D, U+2018-U+2019). Use straight ASCII `"` and `'`.
- No section signs (U+00A7). Spell it out: `section 4`.
- No multiplication or division signs (U+00D7, U+00F7). Use ASCII `*` and `/`.
- No emojis in authored or source text.
- Bullet lists are fine for enumerating discrete items, but not in flowing prose. Pick continuous sentences when a paragraph reads natural.

GENERATED RICH OUTPUT - rendered HTML, PDF, slides, anything the `pdf` skill or similar produces for display rather than for editing - is NOT bound by the ASCII rule. Unicode and emoji are fine and often better there: a real arrow glyph, a check mark, a Greek letter, an emoji in a heading. Use them when they serve the content.

THE ONE RULE THAT HOLDS IN BOTH CONTEXTS, no exceptions: NO en-dashes (U+2013) and NO em-dashes (U+2014). Not in prose, not in PDF, not anywhere. A dash where a clause break belongs signals lazy sentence construction. Recast with better grammar instead - a comma, a period, a colon, or a reworded sentence. Write `79-80 col` not an en-dash range. Better English beats a dash every time.
