---
name: intent-doc
description: Use when adding a major new source file, significantly reshaping an existing one, or designing a public API surface. Write or update a <name>-intent.md in .agents/memory/ describing what the component IS, what it deliberately is NOT, and the load-bearing invariants.
---

# Intent docs

For major source files (entry points, public APIs, components with non-trivial
design), keep a companion `<name>-intent.md` in `./.agents/memory/`. The intent doc
is what a future agent reads BEFORE editing the file, so it does not unknowingly
violate a load-bearing decision.

This is distinct from a README. READMEs explain how to use the thing. Intent docs
explain WHY it is shaped the way it is and what would break if you reshaped it.

## When to write one

- Adding a new file that other code depends on and which encodes design choices not
  obvious from the code.
- Defining a public API boundary (header file, module exports, RPC schema, IPC
  contract).
- Making a structural change a future reader will misread without context (e.g.
  "this loop looks like it should batch but it can't because...").

## When NOT to write one

- Small utility files -- the names and code are enough.
- Tests -- the test names are the spec.
- Vendored / third-party code -- not ours to opine on.
- Anything covered well by an existing higher-level intent doc.

## Format

```
---
name: <file>.<ext> design intent
description: One-line summary of what this file is + the most load-bearing constraint
type: project
---

## What it is
1-2 paragraphs: the role of this file in the system. A reader should be able to say
"ah, that's the X" after reading this section.

## Architecture
The shape that is actually there: main types, data flow, threading model, ownership.
Enough that a reader can navigate the file without reading it linearly.

## Load-bearing invariants
The things that look incidental but are not. "Only the main thread calls X." "The
buffer is always zero-terminated after mutation." "Callers must hold Y before Z."
Each one with a WHY.

## What it is NOT
The things someone might add but should not, with reasons. "Tools live in the agent,
not here, because..." "Don't add a per-caller decode lock; the queue is the ordering
authority."

## Future direction (optional)
What's coming, what's been deferred, what was tried and rejected.
```

## Index entry

Add to `./.agents/memory/MEMORY.md`:

    - [<file>.<ext> intent](<name>-intent.md) - one-line hook capturing the most
      load-bearing point

## Maintenance

- When the file changes shape, update the intent doc in the same commit. A stale
  intent doc is worse than none.
- If the doc disagrees with the code, the code wins -- fix the doc.
- When deleting or renaming the source file, delete or rename the intent doc and
  update the index entry.
- Cross-link related intent docs in the Architecture or Future direction section when
  components couple.
