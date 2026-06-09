---
name: language style defaults
description: Multi-language style hints (C, C++, Swift, Python, TypeScript, JavaScript). Priority 1 is match existing code; the per-language defaults below are only for greenfield files. The C/C++ and Swift sections encode the anti-goto / single-exit discipline - see coding-philosophy.md for why, single-exit-discipline.md for the why-not-bool-ok, and dependency-discipline.md for the supply-chain axis.
type: project
---

**Priority 0 - read these first:** `cardinal-rules.md` for the HARD
imperative rules with WRONG/RIGHT examples; `coding-philosophy.md` for
the why behind those rules; `single-exit-discipline.md` for the deep
nuance (do NOT satisfy single-exit by inventing a `bool ok` flag);
`dependency-discipline.md` for the supply-chain axis. Without those
four, the rules below read as arbitrary style preferences and you
will follow them mechanically and produce code that defeats the
spirit.

**Priority 1 - match what's already there.** When editing a file,
follow its existing conventions: indentation, naming, import style,
comment density, error handling, vertical alignment. Coherence with
neighbouring code beats applying a rule from this doc. If the
existing style violates a default below, follow the existing style
and (optionally) note the conflict.

**Priority 2 - greenfield defaults.** Use the per-language sections
below for new files in repos with no established style.


## Comments (HARD rule, all languages)

This is `cardinal-rules.md` Rule 3, repeated here because comment
discipline is the rule agents most often violate without noticing.

You MUST NOT write a comment that describes WHAT the next line does.
The line already says it; the comment is noise that rots when the
code shifts. Default to ZERO comments in straightforward, well-named
code.

You MAY write a comment ONLY when it carries information the reader
cannot get from names and types:

- A hidden constraint or invariant.
- A workaround for a specific bug (cite the bug if possible).
- A WHY that would surprise the next reader.
- Top-of-file / top-of-major-function intent framing.

You MUST NOT write a comment that:

- References the current task / PR / issue ("added for X flow",
  "fixes #123"). That belongs in the commit message.
- Restates well-named identifiers.
- Apologises for the code ("// hack - fix later" without explaining
  what would un-hack it).

WRONG (every line is noise):
```python
# Increment counter
counter += 1
# Loop over items
for item in items:
    # Process each one
    handle(item)
```

RIGHT (code says it):
```python
counter += 1
for item in items:
    handle(item)
```

RIGHT (WHY is non-obvious - comment earns its place):
```c
// libfoo returns the size in *bytes*, not elements, despite the name
// `count`. Verified empirically; their header docs lie.
size_t n_elems = foo_count(h) / sizeof(elem_t);
```

Preserve existing user comments and any vertical alignment they
protect. Never reformat for cosmetics on an unrelated change. Block
comments at the top of a file or major function establishing
high-level intent are fine; mid-function "this is because..."
commentary rots - prefer self-explanatory code or write an intent
doc (`intent-doc` skill).


## C / C++17

- snake_case for functions, types, variables. `g_` prefix for
  file-scope mutable globals.
- Fixed-width integer types from `<stdint.h>` (`int32_t`, `int64_t`,
  `uint8_t`, `size_t`, ...) wherever the precision matters; `<stdbool.h>`
  `bool` / `true` / `false` for booleans (never `int` as a bool). The one
  exception is `int` where a POSIX or C-stdlib boundary uses it: file
  descriptors, `argc`, and the 0/-1 status-return convention. Match the
  boundary there, fixed-width everywhere else.
- Prefer free functions over classes. RAII for resource cleanup is
  fine; deep inheritance is not.
- <=80 column lines, hard. Wrap log strings and printf format strings
  if they push past.
- Wrap a too-long line with the operator at the END of the line, never
  at the start of the next. A trailing `&&` / `||` / `+` / `,` signals
  "more to come"; a leading operator makes the reader back up. Align the
  continuation under the relevant opening token. Wrap ONLY because the
  line exceeds 80 cols, not as a default - collapse wraps that now fit.
  ```c
  bool ready = is_open(h) && buffer_count(h) > 0 &&
               !is_draining(h);
  ```
- Never `typedef` a struct. Write `struct config_entry { ... };` and
  refer to it as `struct config_entry` everywhere. The `struct` keyword
  at each use is information, not noise, and it keeps the tag namespace
  honest. (Typedef'd function-pointer aliases are a separate question -
  this rule is about structs.)
- 4-space indent. Pointer style with spaces on BOTH sides of `*` in
  declarations: `struct config_entry * entry`, `const char * text`,
  `long * out`. The exception is a cast, where the `*` hugs the type:
  `(char *)p`. Match the file when it differs.
- Header guards: `#pragma once` followed by
  `#ifndef NAME_H / #define NAME_H / #endif`. Both. Headers callable
  from C wrap declarations in
  `#ifdef __cplusplus extern "C" { ... } #endif`.
- **Single entry / single exit per function.** Avoid early returns.
  Avoid mid-function `break` / `continue` / `goto`. (`break` inside
  a `switch` is fine - that's switch's grammar.) Pre/post conditions
  become reasonable when there's exactly one exit. Multiple `return`s
  at the bottom of a top-level if/else-if/else chain (each terminal
  arm is its own answer) are structurally equivalent to a switch and
  are fine - what's forbidden is the early bailout that interrupts a
  sequence of real work.
- **Do not invent a `bool ok` / `int rc` flag to satisfy single-exit.**
  See `single-exit-discipline.md`. Piggyback on state already in
  scope (loop counter, pointer, allocated handle, buffer position,
  out-parameter). If you can't, decompose the function - see
  `coding-philosophy.md` section 4.
- Asserts liberally for invariants
  (`assert(count <= INT_MAX)`,
  `assert(0 <= from && from <= count)`). Asserts document the
  contract - keep them.
- New collection-like types: `{ T* data; size_t count; size_t capacity }`
  layout (or `int` instead of `size_t` if existing code does - match
  neighbours), so a shared grow routine works and a future cast to a
  type-erased `struct arr` stays valid. `std::vector` / `std::string`
  are fine when existing code uses them.
- Don't abuse C++: no template metaprogramming, no SFINAE, no
  operator overloading beyond what stdlib expects, no multiple
  inheritance.
- `extern "C"` for headers callable from C. No exceptions across a C
  API boundary.
- Zero-terminate any byte buffer that holds **text** after mutation
  (`a->data[n] = '\0'`). Buffers holding non-text (token IDs, floats,
  opaque structs) are NOT zero-terminated.
- No empty lines inside function bodies. Empty lines separate
  top-level declarations only.
- One blank line between a function's leading comment and its signature.
  The comment frames the function from outside; without the gap it reads
  as the first line of the body. (This is the one blank line allowed in
  the immediate vicinity of a function - none inside the body.)


## Swift

The same single-entry / single-exit discipline as C, plus several
Swift-specific shapes.

**No early returns. No `guard let ... else { return }`.** The Swift
idiom is `guard`; in this codebase it is forbidden. Restructure as
nested `if let` over a result variable. Applies to every
function-shaped thing - including computed property getters,
switch-based mappings, and platform-conditional values.

Canonical idioms - copy these, don't reinvent:

```swift
// Switch into a result variable (NOT switch with returns).
// Case labels are INDENTED one level inside the switch.
var result: String = ""
switch self {
    case .textSize:  result = "textformat.size"
    case .input:     result = "keyboard"
}
return result

// Conditional compilation as var-reassignment, not let-by-branch
var base: CGFloat = 17
#if os(macOS)
base = 13
#endif
return base * scale

// Optional unwrap as nested if let into a result var
var result: DynamicTypeSize = .large
if systemTextSize {
    result = dynamicTypeSize
} else if !forcedTextSizeName.isEmpty {
    result = Fonts.sliderSizes.first(where: { size in
        "\(size)" == forcedTextSizeName
    }) ?? .large
}
return result

// WRONG - guard with return
func processItem(_ item: Item?) -> String {
    guard let id = item?.id else { return "default" }
    return "ID is \(id)"
}

// RIGHT - nested if let into a result var
func processItem(_ item: Item?) -> String {
    var result = "default"
    if let id = item?.id { result = "ID is \(id)" }
    return result
}
```

Other Swift conventions:

- 4-space indent. **79-column hard line limit.**
- Braces always required, even for single-statement bodies.
- **No empty lines inside function bodies.** Blank lines between
  methods at type scope are fine.
- **No closure shorthand** (`$0`, `$1`). Always name parameters:
  `{ value in ... }`, `{ key, val in ... }`.
- **No `MARK:` comments.** No fragmenting a class into in-file
  `extension` blocks. Keep methods inside the main type body.
  `#if os(...)` goes inline; protocol conformance can be separated
  only when it improves clarity. Extending an Apple protocol you do
  not own (`extension View { func pillBadge() -> some View { ... } }`,
  `extension String { var slug: String { ... } }`) is a different
  shape and is fine - the rule bans fragmenting types YOU own, not
  adding chainable helpers to system protocols. For SwiftUI
  view-modifier chains specifically, see the `swiftui-view-modifier`
  skill for when to extract.
- **Single-line if (no else) collapse:** when an `if` has exactly one
  statement in its body and no `else` branch, write it on one line.
  Same for closures with a single statement. **Never collapse
  `if/else` to a single line**, even when both branches are
  single-statement.
  ```swift
  if newValue { forcedTextSizeName = "" }    // OK
  if newValue { q |= 1 } else { q &= ~1 }    // WRONG - multi-line
  ```
  A `do/catch` is two-armed like `if/else`: NEVER collapse it, even when
  the `do` body and the `catch` body are each a single statement. The
  `do {`, the body, the `} catch {`, the catch body, and the closing `}`
  each go on their own line.
  ```swift
  do {                                       // RIGHT
      try thing()
  } catch {
      trace(.error, "thing failed: \(error)")
  }
  do { try thing() }                         // WRONG - collapsed do
  catch { trace(.error, "\(error)") }        //         + collapsed catch
  ```
- Omit external parameter labels with `_` when the type makes purpose
  clear: `decode(_ data: Data)`, not `decode(data: Data)`.
- Preserve vertical alignment of assignments / struct initializers
  when present:
  ```swift
  self.id    = id
  self.label = label
  ```
- Value types (`struct` / `enum`) by default; classes only when
  reference semantics are actually needed.
- `@Observable` for model types. `@AppStorage` for persisted prefs.
  `@State` for local view state.
- Logging via the project's `trace(...)` (or equivalent) - never
  `print` directly in feature code.
- Minimize `#if os(...)` blocks. Prefer one platform-helper function
  over scattered conditionals.
- Prefer `let` over `var`. Prefer small named helpers over local
  `var done = false` flags (see `single-exit-discipline.md`).
- `Result` / `throws` only when the project already uses them. Don't
  introduce them where the existing pattern is "result variable +
  sentinel".


## Python

- PEP 8. snake_case. 4-space indent.
- Type hints on public functions. `from __future__ import annotations`
  is fine.
- Prefer plain functions and `@dataclass`; avoid metaclass tricks
  and decorator-of-decorator stacks.
- f-strings, not `%` or `.format()`. `pathlib.Path`, not `os.path`
  string juggling.
- The single-exit / no-early-return discipline applies in spirit;
  Python's `for ... else` clause is one of the few cases where
  break-with-meaning is canonical.
- Match the project's tooling (ruff/black/mypy) - if it's configured,
  defer to it.


## TypeScript / JavaScript

- Prefer TypeScript. No `any` without a comment justifying it.
- Named exports. Avoid `export default` unless a framework demands it
  (Next.js pages, etc).
- `async`/`await` over `.then()` chains. `const` by default; `let`
  only when reassignment is real. No `var`.
- 2-space indent unless the project says otherwise.
- camelCase for variables/functions, PascalCase for types/components.
- Prefer narrow, structural types over deep class hierarchies.
- Single-exit discipline applies; early `return` and `continue`
  should be limited. JS's expression-oriented style (ternary, `??`,
  optional chaining) often replaces them naturally.


## Tests (all languages)

The same single-entry / single-exit discipline applies to test code.
Tests are also functions; the result variable in a test is the assert
chain, the post-condition at the closing brace is "this behavior
holds." Treat test functions with the same care as production code.

- **Arrange / Act / Assert.** Three blocks: build state, exercise
  the unit under test, assert the observable outcome. Visible
  separation (a comment header per block, or simply the natural
  grouping) helps the reader. Don't interleave.
- **Name by behavior, not implementation.**
  `test_user_search_returns_empty_when_no_match` is good;
  `test_userSearch_emptyArray` is not - the second name describes
  what the test does mechanically; the first describes what the
  system must do.
- **One logical assertion per test.** Multiple lines that check
  facets of one outcome are fine; "and also assert these unrelated
  facts" is a smell - split into separate tests so a failure tells
  you exactly what broke.
- **Don't mock things you own.** If you find yourself mocking your
  own code, the design is probably wrong - extract a smaller seam
  that's worth testing in isolation, or test the real subject.
  Mock external boundaries (network, filesystem, clock, RNG) that
  you genuinely cannot exercise in tests.
- **Prefer real subjects over mocks** when the real one is cheap to
  construct. A real in-memory data structure beats a mock of one
  every time.
- **Tests are documentation.** A future reader should be able to
  read the test name + body and understand what the code is
  supposed to do, without reading the code. Names that lie about
  what's tested are worse than missing tests.
- **Failing tests stay red until fixed or deleted.** Skipping is
  documented technical debt with a date - never silent.


## Error handling (all languages)

Errors carry the why, not just the that. A function that returns
"failure" without saying which precondition was violated, what the
state was, or which sub-step failed forces the caller to guess. The
discipline:

- **Validate at boundaries; trust internal callers.** User input,
  external API responses, deserialised wire data: validate
  exhaustively and return rich errors. Internal helpers called
  with already-validated values: trust them; reaching for defensive
  checks bloats the code without catching real bugs.
- **Don't catch and rethrow as a generic Error / Exception.** That
  loses the original cause. If you must wrap, wrap with the
  original as the cause field (Java's cause / Python's
  `raise X from e` / Swift's underlying / Rust's `Error::source`)
  so the trace stays intact.
- **Don't swallow exceptions silently.** A bare `try { ... }
  catch { }` is almost always wrong. At minimum, log; preferably,
  propagate; or convert to a known sentinel that the caller
  understands.
- **Errors are part of the API.** A function's error modes are as
  much of its contract as its return values. Document the failure
  modes in the function docstring or via an explicit error type
  (Swift `throws`, Rust `Result`, Go `error`, Python typed
  exceptions).
- **No catch-broad-then-ignore.** `except Exception:` /
  `catch (Exception e)` / `catch err {}` without specific handling
  hides bugs. Catch the narrowest type you actually know how to
  handle.
- **At a system boundary, errors become user-facing messages.** Do
  not leak stack traces, raw query strings, internal paths, or
  framework-specific jargon to users. Translate at the boundary.
- **Per-language idiom:**
  - **C:** error codes / sentinel returns (`-1`, `NULL`); set
    `errno` only for stdlib-style functions; for project-internal
    APIs, prefer named codes via enum. Asserts for invariants
    that must hold; not for input validation.
  - **C++:** prefer `std::expected` / `std::optional` returns
    over exceptions across stable boundaries; exceptions inside
    a single TU are fine; never throw across `extern "C"`.
  - **Swift:** `throws` for recoverable errors with typed enums;
    `Result` for storing or threading; `Optional` for the
    "absent value" case. Don't use `try?` to silence - that's
    swallowing.
  - **Python:** specific exception classes inheriting from
    `Exception`; never `except:` or `except Exception:` without
    a re-raise; use `raise X from e` to preserve cause.
  - **TypeScript / JS:** subclass `Error` for domain errors;
    consider Result / Either patterns at boundaries; never
    `catch (_) { /* ignore */ }`.
  - **Go:** errors are values; wrap with `fmt.Errorf("...: %w",
    err)`; check at every call site that can fail; sentinel
    errors (`var ErrNotFound = errors.New(...)`) for typed
    matching.


## Logging (all languages)

Logs are the second-most-read artifact a maintainer encounters
(after the source itself). Treat them like an interface:

- **Pick one logging mechanism per project and stick to it.** Bare
  `print` / `println` / `console.log` / `printf` in feature code
  is a smell - feature code uses the project's logger; debugging
  scratch print statements get removed before commit.
- **Use log levels deliberately.** Rough ladder:
  - `TRACE` - fine-grained step-by-step trace; off in production.
  - `DEBUG` - developer info useful when investigating; usually off
    in production.
  - `INFO` - lifecycle events worth noting in production
    (started, stopped, request handled, retry succeeded).
  - `WARN` - recoverable problems the operator should notice
    (degraded mode, fallback used, slow response).
  - `ERROR` - unrecoverable problems requiring action.

  `INFO` is NOT the default for everything. Most "I did a thing"
  statements should be `DEBUG`.
- **Never log secrets.** Tokens, passwords, API keys, full
  request bodies that may contain user data, raw PII. Log
  identifiers (`user_id`, `request_id`, hashed token prefix)
  instead. Audit before commit; one logged secret in production
  ends up in incident-response Slack threads forever.
- **Don't log-and-throw.** If you propagate an exception, the
  catcher logs once at the appropriate level (or rethrows).
  Logging at every layer produces N copies of the same trace
  in production logs and burns observability budget.
- **Prefer structured logging** (key=value pairs / JSON) when
  logs go to a queryable backend (Loki, Datadog, Splunk, ELK).
  Free-form text is fine for terminal-only output and tests.
  Mixing is the worst of both worlds.
- **Include the why context, not just the what.** A log line
  saying "request failed" without the route, user_id, and
  underlying error code is dead weight. A line that includes
  them lets the operator answer "why did this fail?" without
  attaching a debugger.
- **Per-language idiom:**
  - **C / C++:** project-internal `trace()` / `log()` macro
    layered over `vfprintf` or `os_log`; never `printf` in
    feature code.
  - **Swift:** `trace()` (project) or `Logger` from
    `os.log` framework; never `print` directly.
  - **Python:** `logging.getLogger(__name__)` per module;
    configure handlers / format at app entrypoint only.
    Never `print` for feature code.
  - **TypeScript / JavaScript:** project-chosen logger
    (`pino`, `winston`, `bunyan`, etc) or framework's; never
    bare `console.log` in production code paths.
  - **Go:** `log/slog` (stdlib) or `zap` / `zerolog`;
    structured fields over `fmt.Printf`-style.
  - **Rust:** `tracing` crate by default; `log` crate is
    acceptable for smaller projects.

When debugging with prints during development, bracket them with
a TODO comment marking them as scratch and remove before commit.
The code-reviewer flags any unbracketed `print` in feature code
as a discipline violation.


**How to apply:** open the file, skim ~30 lines around your edit,
match what you see. Apply greenfield defaults only when there's
nothing to match. When the rules push you toward deeply nested code
or long functions, decompose into helpers - see
`coding-philosophy.md` section 4. The discipline is creative, not
mechanical: simple functions deserve hard thinking too.
