---
name: template-evolves
description: Use when you notice that a memory, skill, subagent definition, hook script, or convention in this template caused friction during a session - was stale, contradicted observed code, wasn't loaded when needed, triggered too eagerly, pushed toward a bad outcome, or got corrected by the user. Propose a precise template change rather than working around it silently. Scope includes .claude/ (memories, skills, agents) plus bin/ scripts (apply, suggest), AGENTS.md / CLAUDE.md / GEMINI.md, TEMPLATE.md, .gitignore. The template is meant to evolve based on observed effectiveness.
---

# Template evolves

The memories, skills, subagent definitions, hook scripts, and conventions in this
template are not laws of nature. They are meant to evolve. Scope of "the template":

- `.agents/memory/*` -- the discipline files, user/project preferences
- `.agents/skills/*/SKILL.md` -- skill triggers and bodies
- `.agents/agents/*` -- subagent definitions
- `bin/apply`, `bin/suggest` -- the apply script and SessionStart hook
- `AGENTS.md` (and its `CLAUDE.md` / `GEMINI.md` symlinks) -- the agent entry point
- `TEMPLATE.md` -- the human-facing bootstrapping doc
- `README.md` -- the GitHub-facing landing page
- `.gitignore` -- what's tracked vs. local-only

If you treat them as fixed and work around friction silently, you waste the friction
-- the next agent in the same situation hits the same wall. Surface the friction and
propose a precise change; the next agent starts better off.

## Triggers

Use this skill when, during a session, you notice any of:

- A memory file claims X but the actual code consistently does Y. (Memory is stale.)
- A rule pushed you toward a clearly worse solution than ignoring it would have.
  (The rule is wrong, or has a missing nuance.)
- A skill should have triggered but did not because its description did not match the
  user's phrasing. (Trigger too narrow.)
- A skill triggered eagerly and added noise without value. (Trigger too broad.)
- A subagent's instructions say "load X" but X does not exist or does not help.
  (Pointer is broken.)
- The user corrected you on something the template should have covered. (Missing
  rule -- most common.)
- A canonical idiom in `project-style.md` no longer matches what the codebase
  actually does. (Codebase moved on.)

## What to do

1. Surface the friction in your reply. One sentence is enough: "the X memory says Y,
   but file Z does W -- the memory is stale" or "the user just corrected me on T,
   which is not in the style guide."
2. Propose a precise change. Name the file, name the line or section, give the new
   wording. Do NOT gesture vaguely at "we should update the docs" -- write the patch.
3. If the user agrees (explicitly, or by accepting and moving on), apply the change in
   the same turn. Update `MEMORY.md` if the change is to a memory file. Update
   `AGENTS.md` if the change is structural.
4. If the user disagrees, save the disagreement as a feedback memory
   (`.agents/memory/feedback-*.md`) so the same friction does not retrigger. Note WHY
   they disagreed -- that is the load-bearing context for future-you.

## What NOT to do

- NEVER edit the template silently. Always surface the proposed change first; the
  user might have context you lack.
- NEVER edit user-identity memories (`user-leo.md`, `no-coauthored-by.md`) without
  explicit user direction. Those encode the user's stated preferences, not adjustable
  conventions.
- Do NOT delete a memory you think is wrong without proposing a replacement; revise
  instead. The user may have written the original wording for a reason you have not
  seen.
- Do NOT propose template changes during fast-moving implementation work; collect them
  and surface at a natural break point so you do not fragment the user's attention.

## After editing

Run `bin/check` from the template repo root before committing template changes. It
verifies CLAUDE.md / GEMINI.md symlinks, memory file <-> MEMORY.md index consistency,
frontmatter on every memory / skill / subagent definition, and bin script
executability + shell syntax. The most common autonomous-editing slip is "added a
memory file but forgot to add to MEMORY.md" -- `bin/check` catches that and similar
drift before it ships in a commit.

## How to apply this to yourself

This skill is recursive. If `template-evolves` itself causes friction -- triggers when
it should not, or does not trigger when it should -- apply it to itself. Propose a
wording change to this very file. The willingness to revise the meta-rule is the
meta-rule.

A template that does not evolve codifies whatever was true on day one and ages into
noise. A template that evolves with each session of friction stays load-bearing.
