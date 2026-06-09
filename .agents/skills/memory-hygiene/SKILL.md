---
name: memory-hygiene
description: Use when you learn something durable about the user, project, or external systems that future sessions should know - or when reviewing/cleaning entries in .agents/memory/. Covers the four memory types (user/feedback/project/reference), the index format, and what NOT to save.
---

# Memory hygiene

This project keeps a per-project memory at `./.agents/memory/`. Use it to make future
sessions of any agent start informed instead of from scratch.

## When to write a memory

Write one when you learn:

- user - who the user is, their role, preferences, register, knowledge.
- feedback - how the user wants you to work; corrections AND validated approaches.
  Include WHY so edge cases are judgable later.
- project - ongoing work, decisions, deadlines, motivations not derivable from
  code/git.
- reference - pointers to external systems (Linear projects, Slack channels,
  dashboards, runbooks).

Watch for quiet wins too, not just corrections. If the user accepts an unusual
approach without pushback, that is a feedback memory worth saving -- otherwise you
will grow over-cautious and lose calibration.

## When NOT to write a memory

- Code patterns, file paths, architecture -- read the project state instead.
- Git history, who-changed-what -- `git log` / `git blame` are authoritative.
- Debugging fixes -- the fix is in the code; the commit message has the context.
- Anything already in CLAUDE.md / AGENTS.md.
- Ephemeral task state (in-flight work belongs in plans/tasks).

If the user asks you to save something that fits these exclusions, ask what was
surprising or non-obvious about it -- that is the part worth keeping.

## File format

Each memory is its own file under `./.agents/memory/` with frontmatter:

```
---
name: short title
description: one-line hook used by future agents to decide relevance - be specific
type: user | feedback | project | reference
---

Body. For feedback / project, lead with the rule or fact, then:

**Why:** the reason (often a past incident, constraint, or strong preference)
**How to apply:** when/where this guidance kicks in
```

The Why line is what lets future-you judge edge cases instead of blindly following a
rule. MUST NOT skip it.

## The index

`./.agents/memory/MEMORY.md` is the index -- one line per entry, no frontmatter:

    - [Title](file.md) - one-line hook

Keep entries under ~150 chars. Organize semantically (by topic), not chronologically.
Update the index whenever you add, rename, or delete a memory file.

## Maintenance

- Before relying on a memory, sanity-check it against the current code/state.
  Memories rot.
- If a memory turns out to be wrong, fix or delete it -- do not leave it stale.
- Do not duplicate. Update existing files in preference to creating new ones.
- Convert relative dates to absolute when saving ("Thursday" -> "2026-03-05") so the
  entry remains interpretable later.
- Memory that names a specific function, file, or flag is a claim about a point in
  time. Before recommending action based on it, verify the named thing still exists.
