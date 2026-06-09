---
name: how to write skills and memory (HARD)
description: The house style for authoring SKILL.md and memory files in this repo. The audience is an AI agent that must absorb the rule and act on it under a growing context window, not a human reader who has all day. ASCII-only, hard imperative, front-loaded, concise. Read this before adding or editing any skill or memory file.
type: project
---

# Writing skills and memory

The reader of a skill or memory file is an agent with a finite, shrinking
context budget, mid-task, that has likely already forgotten the long files
it read an hour ago. Write for THAT reader. The same discipline the code
rules demand (concise, hard, no noise) applies to the rules themselves.

## Hard rules for these files

1. ASCII only. No emoji. No decorative Unicode. This is non-negotiable
   and the rule the old files broke most. Substitutions:
   - `WRONG:` / `RIGHT:` (or `BAD:` / `GOOD:`), never cross/check emoji.
   - `->` not the arrow glyph; `<-`, `<->` likewise.
   - `--` or ` - ` not the em-dash; `...` not the ellipsis glyph.
   - Straight quotes `'` `"`, never curly.
   - `[ ]` / `[x]` for checkboxes; `*` or `-` for bullets.
   Unicode that is the SUBJECT of the text (IPA, Greek in math, a glyph
   the rule is about) stays. The ban is on decoration, not on content.

2. Imperative and hard. Load-bearing rules use MUST / MUST NOT / NEVER /
   ALWAYS. Drop "consider", "where applicable", "preferably", "you might"
   from anything you want followed. Softness reads as optional.

3. Front-load the contract. The first screen must answer: when does this
   fire, what MUST I do, what MUST I NOT do. Rationale, worked examples,
   and pattern catalogs come AFTER, clearly demoted (an "Appendix" or
   "Depth" section). An agent that reads only the top must already be
   able to comply.

4. Concise. Every sentence must change what the reader does next. Cut it
   if it does not. A rule an agent can hold in working memory beats a
   thorough rule it drops when context fills.

5. No narrative bloat. Do NOT open with "Born of a real session where..."
   or recount the war story that motivated the rule. Compress the lesson
   to one line if it earns its place; delete the story.

6. End actionable skills with a tight checklist the agent ticks before
   declaring done.

## SKILL.md frontmatter

```
---
name: kebab-case-name
description: One line. State the TRIGGER (when this fires) and the SKIP
  (when it must not), in the words an agent would match against. This is
  the only part always in context - make it earn the load.
---
```

## Memory frontmatter

```
---
name: short title
description: one-line hook future agents match on to decide relevance
type: user | feedback | project | reference
---
```

For `feedback` / `project`, lead with the rule, then `**Why:**` and
`**How to apply:**`. See `memory-hygiene` for which type is which and
what NOT to save.

## When you touch a skill or memory

You are editing the thing that governs every future edit. Apply these
rules to it as strictly as you would the code rules to code. If a skill
fails to stick in practice (agents keep violating it), that is a signal
the file is too long, too soft, or buried - shorten and harden it, or
raise it via `template-evolves`.
