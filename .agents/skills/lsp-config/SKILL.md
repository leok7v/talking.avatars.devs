---
name: lsp-config
description: Use when the editor/agent LSP (SourceKit-LSP, clangd) floods a C / C++ / ObjC / Swift project with FALSE diagnostics - "'x.h' file not found" on a header that exists, "unknown type name" / "cannot find X in scope" on symbols defined in sibling files or local headers. The cause is a missing compile configuration, not a bug. Fix it with compile_flags.txt / compile_commands.json (C family) or Package.swift / buildServer.json (Swift) so diagnostics become real. macOS Xcode-toolchain focus; the clangd half applies on Linux/Windows too. SKIP when the diagnostics point at a real bug, when a build-system-generated compile_commands.json already makes the LSP quiet, or for non-LSP work.
---

# lsp-config

An agent that trusts an unconfigured LSP burns tokens on false errors and
second-guesses correct code. This skill makes the background syntax
checker authoritative.

The fix lives in the PROJECT, not the agent harness. Once these files
exist, every LSP-using agent (Claude Code and others) and the human's
editor all go quiet on the next file open. There is NO per-tool setting
to change - clangd and SourceKit-LSP read project config wherever they
are launched from.

## Step 0 - Confirm it is noise, not bugs

Before configuring anything, PROVE the errors are config-induced false
negatives. The fingerprint:

- C / C++ / ObjC: a `#include "x.h"` "file not found" followed by a
  CASCADE of `unknown type name` on the types that header defines.
- Swift: `cannot find <Symbol> in scope` for a symbol defined in a
  SIBLING file of the same module, while `import Foundation` and SDK
  types resolve fine.

Reproduce headlessly, no editor needed:

```
xcrun clangd --check=/abs/path/file.c 2>&1 | \
    grep -E "compilation database|file not found|All checks completed"
xcrun swiftc -typecheck File.swift   # sibling-symbol errors == no module
```

"Failed to find compilation database", or `cannot find ... in scope`
across files, means a config problem. STOP treating those diagnostics as
bugs until Step 1/2 is done.

## Step 1 - C / C++ / Objective-C (clangd)

clangd - which SourceKit-LSP drives for C-family files - needs the
include paths and flags per file. Pick ONE option.

### Option A (default for hand-maintained repos): compile_flags.txt

One flag per line, at the repo root. clangd searches the source file's
own directory and every ancestor for it, so the root covers nested
`src/`. Relative `-I` resolves against the directory that HOLDS
`compile_flags.txt` - no absolute path needed. Commit this file.

```
-Iinclude
-Isrc
-std=c11
-DDEBUG=1
```

### Option B (build-system projects): generated compile_commands.json

Generate it; do NOT hand-write it.

- CMake: `cmake -S . -B build -DCMAKE_EXPORT_COMPILE_COMMANDS=ON`, then
  `ln -s build/compile_commands.json .` (clangd searches `build/` and
  ancestors, but a root symlink is unambiguous).
- Make / other: `bear -- make`, or `compiledb make`.

The per-entry `directory` MUST be absolute - build tools emit it that
way; do NOT relativize it. A relative `directory` loads but silently
fails to resolve includes (verified). `file` and `-I` may be relative to
that `directory`. Gitignore `build/`; the DB is a build artifact.

### Option C (last resort): .clangd YAML

```
CompileFlags:
  Add: [-I/abs/path/include, -std=c11]
```

In `.clangd`, a relative `-I` resolves against the active source file's
directory, NOT the `.clangd` location, so it is unreliable - use
ABSOLUTE paths here. Prefer Option A unless you need per-path overrides.

## Step 2 - Swift (SourceKit-LSP)

Swift's false `cannot find in scope` is a MODULE-MEMBERSHIP problem, not
an SDK problem. The macOS SDK and Foundation are auto-found via the Xcode
toolchain - do NOT chase `-sdk` / `-isysroot` flags. The fix is to tell
SourceKit-LSP which files form one module.

### SwiftPM project (canonical)

A `Package.swift` at the workspace root is all SourceKit-LSP needs to
auto-detect the package and resolve cross-file symbols. Run `swift build`
ONCE so dependencies and generated sources exist on disk; then in-target
and cross-module symbols resolve. Nothing absolute, nothing per-file.

### Xcode project (.xcodeproj / .xcworkspace, no Package.swift)

SourceKit-LSP learns the build settings from a `buildServer.json` served
by `xcode-build-server`. `config` ALONE is NOT enough: it only locates
Xcode's last GUI build log in the default DerivedData, which is stale or
empty for a CLI-built project (its derived data and `.xcactivitylog` land
elsewhere, e.g. under `./Build/`), and an incremental build logs only the
files that recompiled. You MUST capture the CURRENT WHOLE-MODULE flags
from a clean build and pipe them through `parse`:

```
brew install xcode-build-server
xcode-build-server config -scheme "<Scheme>" -project MyApp.xcodeproj
xcodebuild -project MyApp.xcodeproj -scheme "<Scheme>" \
  -configuration Debug clean build | xcode-build-server parse
```

(`-workspace MyApp.xcworkspace` for a workspace.) `parse` writes `.compile`
(per-module `command` + `module_name` + a `.SwiftFileList`) and fills
`buildServer.json`'s `indexStorePath`. Verify one entry per module with a
sane file count:

```
python3 - <<'PY'
import json
d = json.load(open('.compile'))
print("modules:", len(d))
for e in d:
    print(e["module_name"], "files:", sum(1 for _ in open(e["fileLists"][0])))
PY
```

Re-run the `xcodebuild ... | parse` line after ADDING or REMOVING a source
file - the module file list is captured at parse time and goes stale
otherwise. Gitignore `buildServer.json`, `.compile`, and `.bsp/`; they are
generated.

### Restart the LSP after writing buildServer.json (the step everyone forgets)

SourceKit-LSP reads `buildServer.json` ONLY at startup, and spawns
`xcode-build-server` as a child process. An LSP that started BEFORE the
config existed never spawns the build server and stays in single-file mode
forever - it does NOT hot-reload. The false cascade keeps flooding after
you write the config until you restart. Prove the state, then force it:

```
pgrep -fl sourcekit-lsp        # the LSP
pgrep -fl xcode-build-server   # its child; ABSENT while sourcekit-lsp
                               # runs == single-file mode == still noisy
pkill -f xcode-build-server
pkill -f sourcekit-lsp
```

Reopen a `.swift` file (or restart the editor / Claude Code); the host
respawns the LSP on demand. After the fix, `pgrep xcode-build-server`
shows a live child while editing Swift and the cascade is gone.

### Loose .swift files (no package, no project)

SourceKit-LSP has no module to attach them to, so single-file diagnostics
WILL show false cross-file errors. Either wrap the sources in a six-line
`Package.swift` (cheapest), or stop trusting the LSP for these files and
use the real compiler for truth: `xcrun swiftc -typecheck A.swift B.swift`.

## The path question, answered

Absolute INCLUDE paths are NOT required. Verified behavior:

| Config | Must be absolute | May be relative |
|---|---|---|
| compile_flags.txt | nothing | all (`-I` vs the flags-file dir) |
| compile_commands.json | per-entry `directory` | `file`, `-I` (vs `directory`) |
| .clangd CompileFlags.Add | `-I` paths | nothing reliable |
| Package.swift / buildServer.json | nothing (tool-managed) | n/a |

So "you need regenerated absolute paths" is true ONLY for a generated
`compile_commands.json`. Hand-maintained C uses fully-relative
`compile_flags.txt`; Swift uses `Package.swift`. Neither needs an
absolute path.

## Step 3 - Verify before declaring done

```
xcrun clangd --check=/abs/path/file.c 2>&1 | grep "All checks completed"
```

Want `0 errors`. Swift (SwiftPM): a clean `swift build`. Swift (Xcode /
buildServer): `pgrep -fl xcode-build-server` shows a live child while the
editor is open, and a reopened `.swift` file has empty diagnostics. The
Step-0 cascade MUST be gone in every case. If errors REMAIN after config
AND an LSP restart, NOW they may be real - investigate them as bugs.

## Checklist

- [ ] Confirmed the diagnostics are config-induced (Step 0 fingerprint),
      not real bugs.
- [ ] C family: `compile_flags.txt` at root (relative) OR a generated
      `compile_commands.json` (absolute `directory`) is found by
      `clangd --check`.
- [ ] Swift SwiftPM: `Package.swift` built once. Swift Xcode: ran
      `xcodebuild ... clean build | xcode-build-server parse`, and
      `.compile` shows the right module(s) and file counts. Not chasing
      SDK flags.
- [ ] Restarted SourceKit-LSP after writing `buildServer.json` (it reads
      the config only at startup); `pgrep xcode-build-server` shows a live
      child while editing Swift.
- [ ] Hand-written config committed; generated config (`buildServer.json`,
      `.compile`, `.bsp/`, `build/`) gitignored.
- [ ] `clangd --check` reports 0 errors / `swift build` clean; the false
      cascade is gone.
