---
name: agent-link
description: Use when the user wants to make this project readable by an additional AI coding agent - Claude Code, Codex CLI, Gemini CLI, Cursor, Aider, Continue, or anything else that auto-loads project context from a specific filename. Maintains a quick lookup of which agent reads which file, and the symlink / adapter mechanic to wire up new ones with one source of truth (AGENTS.md).
---

# Agent link

This project centralises its agent instructions in `AGENTS.md`. Different AI coding
tools auto-load different filenames; the trick is to expose `AGENTS.md` under the
right name for each tool with NO content duplication. One source of truth, many entry
points.

## Known conventions (as of January 2026)

| Tool | File / Dir auto-read | Wire up |
|------|----------------------|---------|
| Claude Code | `CLAUDE.md` (project root) | `ln -s AGENTS.md CLAUDE.md` -- already in template |
| Codex CLI (OpenAI) | `AGENTS.md` (project root) | canonical filename, no symlink needed |
| Gemini CLI (Google) | `GEMINI.md` (project root) | `ln -s AGENTS.md GEMINI.md` -- already in template |
| Aider | `CONVENTIONS.md` (configurable, project root) | `ln -s AGENTS.md CONVENTIONS.md` |
| Cursor (newer) | `.cursor/rules/*.md` | `mkdir -p .cursor/rules && ln -s ../../AGENTS.md .cursor/rules/00-conventions.md` |
| Cursor (legacy) | `.cursorrules` | `ln -s AGENTS.md .cursorrules` |
| Cline (formerly Claude Dev) | `.clinerules` (project root) or `.clinerules/*.md` | `ln -s AGENTS.md .clinerules` |
| Continue | `.continuerc.json` (config file) | not a flat read; configure `rules` array entry -> AGENTS.md |
| Anthropic Workbench / API users | none auto -- paste manually | n/a |

This list will go stale; check the tool's current docs before wiring up. Update this
skill when you learn something new (template-evolves applies).

NOTE (Windows 11): `ln -s` creates symlinks that require Developer Mode or
Administrator privileges on Windows. If symlink creation fails, use `mklink` (shell)
or a junction, or simply copy the file and add a comment at the top pointing back to
`AGENTS.md` as the source of truth. Agents on Windows can also read `.agents/`
directly if the symlink approach is unavailable.

## When to use this skill

- User says "make this project work with Codex too" / "set up Gemini CLI" / "wire up
  Cursor".
- User asks "what does X agent look for?"
- A new agent CLI appears and the user wants the project to support it.
- You are starting a new project from this template and want to enable more than just
  Claude Code from day one.

## What to do

1. Check the agent's docs (or the table above) for the canonical file or directory
   name.
2. Symlink AGENTS.md -> that name, with a relative target so the link is portable
   across copies (`ln -s AGENTS.md NEWNAME` not `ln -s /abs/path/AGENTS.md NEWNAME`).
3. If the tool wants a specific schema rather than markdown (Continue's JSON config,
   for instance), write a small adapter file that POINTS to AGENTS.md rather than
   duplicating its content. Single source of truth -- never copy content.
4. Update `TEMPLATE.md`'s Layout section to list the new symlink/adapter so
   derived projects know to preserve it.
5. Update `TEMPLATE.md`'s Bootstrapping step 1 reminder if the new file is
   also a symlink (so `cp -RP` etc. is preserved).
6. Commit with a one-line message naming which agent was wired up.

## Why symlinks, not copies

Copies drift. Six months from now `AGENTS.md` gains a new section but `CLAUDE.md` /
`GEMINI.md` / `CODEX.md` still has the old content; an agent reading the wrong file
sees stale rules and you do not notice until the agent does the wrong thing.

Symlinks keep one source of truth. The tradeoff is naive `cp -r` may dereference them
-- the bootstrapping instructions in `TEMPLATE.md` warn about this and
recommend `cp -RP`, `rsync -a`, `tar`, or `git clone`, all of which preserve
symlinks.

Note: some larger projects ship duplicate files for each agent's expected location.
That works, but it shifts the maintenance cost to "remember to update N files when the
rules change", and rule drift between files becomes inevitable. We prefer the symlink
and accept the bootstrapping caveat. If you must duplicate (because a tool's directory
layout or schema makes symlinking impossible), at minimum add a comment at the top of
the duplicate pointing back to the source of truth, and add a CI check or pre-commit
hook that fails when the files diverge.

## When the tool needs a different shape

Not every tool reads markdown directly. Some want JSON, YAML, or a proprietary schema.
For those, write a small adapter file that sources `AGENTS.md` rather than duplicating
its content. Examples:

- Continue: its `.continuerc.json` has a `rules` array; point one entry at `AGENTS.md`.
- Cursor's modern `.cursor/rules/`: each rule is a separate `.md` file; symlink or
  include from there.
- Anything else: read the tool's docs for "include external file" support; if absent,
  accept the duplication only as a last resort and add a TODO to revisit when the tool
  grows that capability.

## Token-budget caveat

Some agents only auto-load the first N tokens of their entry-point file. `AGENTS.md`
MUST keep its load-bearing pointers (the "Local agent memory" and "Coding discipline"
sections) near the top so they survive truncation. The current template structure does
this; preserve the order if you reshape `AGENTS.md`.

## Limitations

Skills (the `.agents/skills/` mechanic) are a Claude Code feature; other agents do
not auto-load them. The cross-agent story is:

- All agents read `AGENTS.md` (or its symlinked alias) for the same instructions.
- Claude additionally gets proactive skill triggers -- same content, more delivery
  moments.
- Other agents rely on the markdown body of `AGENTS.md` and its memory pointers to
  carry the discipline. That is why `AGENTS.md` itself names the four discipline files
  inline rather than only via skill -- symlinks make the same body visible to every
  agent.

When you wire up a new agent, sanity-check that its first session actually loads the
file you symlinked. Some agents have caches; force a refresh.
