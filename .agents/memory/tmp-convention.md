---
name: ./tmp (project local) not /tmp (system)
description: Use project-local ./tmp for scratch, runtime state, and logs so they're visible alongside the code
type: project
---

All scratch state goes in `./tmp` at the project root, NOT in `/tmp`.

Scope: runtime logs, intermediate test output, ad-hoc downloads being inspected, scratch artifacts, anything ephemeral that is not a primary build output.

Treat `./tmp` as the canonical scratch dir - make subdirectories under it as needed (`./tmp/sessions/`, `./tmp/bench/`, `./tmp/cache/`, etc). Create `./tmp` if it doesn't exist.

`./tmp` should be in `.gitignore`. If anything inside it ends up wanting to be committed, that's almost always a mistake - flag it.

**Why:** Leo can see `./tmp` directly in his workspace (observable, easy to inspect, easy to delete). `/tmp` is hidden from his day-to-day view and gets cleared by the OS unpredictably.

**How to apply:** before writing a scratch file, creating a log destination, or staging an experimental download, prefer `./tmp/<subdir>/` over `/tmp/...` or system temp. Make the subdirectory if missing.
