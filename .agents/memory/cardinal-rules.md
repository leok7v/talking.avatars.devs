---
name: cardinal rules (HARD, non-negotiable)
description: The HARD rules every agent in this repo MUST follow when writing or editing source code, comments, and commit messages. Imperative, with one worked example showing every rule broken then every rule applied. Read this BEFORE coding-philosophy.md / project-style.md - those explain WHY; this enumerates WHAT. If you can recall only one memory file before editing code, recall this one.
type: project
---

# Cardinal rules

HARD rules. They override your training defaults. NOT "preferences", NOT
"where applicable", NOT "consider this." Apply them on every source edit
in this repo.

If you cannot satisfy a rule, STOP and surface it. Do NOT write the
violating code with an apologetic comment. Do NOT defer it to "a later
pass." Do NOT assume the user will accept an exception. Ask.

The rules are short on purpose: hold all of them in working memory at
once. Re-read this file when context has grown long and the rules feel
fuzzy - that drift is the failure mode this file exists to stop. The
worked example at the bottom shows all six rules in one function.

---

## Rule 1 - Single entry, single exit per function

In any function body you MUST NOT use:

- `return` mid-function (early return).
- `guard ... else { return }` / `guard let ... else { return }` (Swift).
- `goto`.
- `break` to escape a loop. (`break` inside a `switch` case is fine -
  that is switch grammar.)
- `continue` to skip the rest of a loop iteration.
- Multiple `throw` paths where one bottom-of-function decision suffices.

You MUST leave the return value computable by a reader standing at the
closing `}` reading it off the local variables.

A body that is one top-level `if/else-if/else` (or `switch`) where each
terminal arm returns its own value is allowed - it is a dispatch, not a
bailout. See `single-exit-discipline.md`.

## Rule 2 - No invented `bool ok` / `int rc` / `done` flags

A local boolean or status int whose ONLY role is to be inspected at the
exit is a goto in disguise. It grows the mutable-state surface that
single-exit exists to shrink.

Before introducing such a flag, find state already in scope that encodes
the post-condition: a loop counter, a pointer, an allocated handle, a
buffer position, an out-parameter. The function almost always has it. If
it genuinely does not, the function SHAPE is wrong - decompose, do not
flag. (A boolean computed ONCE from existing state at the exit, e.g.
`return (i >= count) ? ... : ...;`, is fine - what is forbidden is a flag
MUTATED across branches to track control flow.)

## Rule 3 - Comments carry WHY, never WHAT, never narrate the change

This rule is violated constantly. Hold it hard.

You MUST NOT write a comment that:

- Describes WHAT the next line does. The line already says it.
- Narrates the change you are making ("changed X to Y", "now also
  handles Z", "refactored to use W", "removed the old loop").
- References the task / PR / issue / ticket / prior bug / conversation
  ("added for the upload flow", "fixes #123", "per review feedback",
  "as discussed", "previously this used a mutex").
- Restates a well-named identifier (`// increment counter` over `counter += 1`).
- Apologises for the code (`// hack - fix later`, `// not ideal but`).
- Documents a trivial getter/setter with a paragraph.

The diff, the commit message, and git history already record what
changed and why. A comment that duplicates them rots the moment the next
edit lands. Source comments describe the code as it IS, for a reader who
has never seen the old version or the ticket.

You MAY write a comment that explains:

- A hidden constraint or invariant a reader cannot derive from names.
- A workaround for a specific external bug (name it).
- A WHY that would surprise the next reader.
- High-level intent at the top of a file or major function.

Placement: put a blank line between a function's leading comment and its
signature. The comment frames the function from outside; without the gap
it reads as the first line of the body.

## Rule 4 - Explanations are short and live in the right place

The fix for a one-line bug is one line of code and one line of message.
Do NOT write an essay.

- A commit message for a small change is a subject line, optionally one
  or two lines of WHY if non-obvious. Not paragraphs. Not a changelog of
  every line touched. Not a recap of the debugging session.
- Do NOT cite prior history, previous attempts, or other documents in
  the message unless the reader needs them to understand the change. The
  diff shows WHAT; the message adds only the WHY the diff cannot.
- Do NOT explain the obvious back to the user in chat. State what you did
  in one or two sentences and stop. Match the size of the explanation to
  the size of the change.

A 200-word explanation of a typo fix signals you are narrating for
yourself, not informing the reader.

## Rule 5 - Match neighbouring code first

A file's local conventions (naming, indent, brace style, alignment,
comment density) outrank any default in `project-style.md`. Read ~30
lines around your edit and conform. The per-language defaults apply ONLY
to greenfield files in a repo with no established style.

Foreign style stands out in diffs and makes reviewers ask "is this
divergence intentional?" every time.

## Rule 6 - No new dependency without surfacing it first

Every `import` / `require` / `pip install` / `cargo add` / `go get` / new
`Package.swift` line is an architecture decision. Default: write the
100-2000 lines yourself.

Before adding a dependency you MUST surface to the user:

- The dep's transitive dep count.
- A one-line alternative (write it, use an existing dep, copy ~N lines).
- Why this dep wins.

See `dependency-discipline.md`.

---

## Worked example - every rule in one function

The same function, two ways, with identical behavior on every input. The
first breaks the discipline at every level; the second applies it. This
is the single illustration to absorb before editing C in this repo -
learn the SHAPE, not isolated snippets.

WRONG - it breaks, in one place: single-exit (two early returns,
`goto fail`, `break`); the bool-ok flag; comment discipline
(WHAT-comments, an issue reference, dated change-narration, and no blank
line before the signature); C naming (typedef'd PascalCase struct,
abbreviations); pointer spacing (`Type* x`, `Type *x`); fixed-width types
(`int`/`long`, and `int` used as a bool); the 80-col limit (the long
unwrapped `if`); braces-always; and blank lines inside the body:

```c
typedef struct {
    char* name;
    int sz;
    int enabledFlag;
} ConfigEntry;

// Sums sizes of named, enabled entries into *out. Added for issue #214;
// on 2026-05-12 changed to fail on negative sizes after the corruption bug.
int computeNamedEnabledTotal(ConfigEntry* arr, int n, long *out) {
    if (arr == NULL) return -1;          // no array, bail out
    if (out == NULL) return -1;          // missing out pointer

    long total = 0;
    int ok = 1;

    for (int i = 0; i < n; i++) {
        if (arr[i].sz < 0) { ok = 0; break; }            // corrupt, stop
        if (arr[i].enabledFlag == 0) continue;           // skip disabled
        if (arr[i].name != NULL && arr[i].name[0] != '\0' && arr[i].sz > 0) total += arr[i].sz;  // add named
    }

    if (ok == 0) goto fail;
    *out = total;
    return 0;

fail:
    return -1;
}
```

RIGHT - one exit; no flag mutated for control flow; no early return /
continue / break / goto; one WHY comment; `struct foo` not typedef;
snake_case; `type * out`; long lines wrapped with the operator trailing;
braces everywhere; aligned declarations; no blank lines in the body:

```c
struct config_entry {
    char *  name;
    int32_t size;
    bool    enabled;
};

// A negative size marks a corrupt entry and invalidates the whole total.

int config_named_enabled_total(const struct config_entry * entries,
                               int32_t count, int64_t * out) {
    bool    valid = entries != NULL && out != NULL;
    int64_t total = 0;
    int32_t i     = 0;
    while (valid && i < count && entries[i].size >= 0) {
        bool countable = entries[i].enabled && entries[i].name != NULL &&
                         entries[i].name[0] != '\0' && entries[i].size > 0;
        if (countable) { total += entries[i].size; }
        i++;
    }
    bool complete = valid && i >= count;
    if (complete) { *out = total; }
    return complete ? 0 : -1;
}
```

How the good version applies the discipline, point by point:

- Single exit (Rule 1, single-exit-discipline): the two early returns,
  the `goto fail` / `fail:` label, and the `break` all collapse into one
  bottom `return complete ? 0 : -1;`. The value is read off `valid`, `i`,
  and `count` at the closing brace.
- continue / break (Rule 1): `continue` becomes "just do not add this
  iteration" (`if (countable)`); `break` becomes the loop predicate
  `entries[i].size >= 0`, which stops the scan at the first corrupt entry.
- No bool-ok flag (Rule 2) - the SESE reduction through known state: the
  bad version maintains `ok` across the loop (init 1, set 0 on corrupt,
  inspect after). It is DELETED because the loop counter already carries
  that fact - `i >= count` is true IFF the scan reached the end with no
  corrupt entry stopping it. Reduce a flag to a read of state already in
  scope; never run a parallel flag beside that state. This is the core
  move of `single-exit-discipline.md` (and the `sese` /
  `refactor-to-discipline` recipes). The nuance: `valid`, `complete`,
  and `countable` are each assigned ONCE from existing state and then
  read - the allowed direct-boolean idiom - NOT a control-flow flag
  mutated across branches like `ok = 1; ...; ok = 0; ...; if (ok)`.
- Comments (Rule 3): every WHAT-comment, the `#214` reference, and the
  dated change-narration are deleted. One WHY comment survives - the
  corrupt-size invariant, which a reader cannot infer from names.
- Comment placement (Rule 3, project-style): a blank line now separates
  the leading comment from the signature, so the comment frames the
  function instead of reading as its first body line.
- No typedef'd structs (project-style, C): `typedef struct { ... }
  ConfigEntry;` becomes `struct config_entry { ... };`, used as
  `struct config_entry`.
- Naming (Rule 5, project-style C): C is snake_case. `ConfigEntry` ->
  `config_entry`, `sz` -> `size`, `enabledFlag` -> `enabled`,
  `computeNamedEnabledTotal` -> `config_named_enabled_total`, `arr`/`n`
  -> `entries`/`count`.
- Pointer spacing (project-style C): `ConfigEntry* arr` and `long *out`
  -> `const struct config_entry * entries` and `int64_t * out` - a space
  on BOTH sides of `*` in declarations (a cast `(char *)p` is the one
  place the `*` hugs the type).
- Fixed-width types (project-style C): `int sz` / `long total` ->
  `int32_t size` / `int64_t total` (via `<stdint.h>`), and the int `ok`
  flag would have been a `<stdbool.h>` `bool`. The 0/-1 status RETURN
  stays `int` - the documented exception, matching the POSIX / C-stdlib
  status convention.
- Line length + wrapping (project-style C, coding-philosophy 5): the
  over-80 signature and `if` line are wrapped to <=80 with the operator
  at the END of the line (trailing `&&`, comma), continuation aligned
  under the opening token - never the operator leading the next line.
- Braces always (project-style C): the brace-less single-statement `if`s
  get braces.
- No blank lines in the body (project-style C): the blank lines inside
  the function are removed; short functions do not need them.
- Vertical alignment (coding-philosophy 5): the `bool valid` / `int64_t
  total` / `int32_t i` declarations align on `=` (and the struct members
  align too), so a one-value change lights one cell in a side-by-side
  diff instead of shifting the column.
- Rules 4 (short explanations) and 6 (no new dependency) live outside the
  function body: the commit for this change is one line, and the function
  pulls in no new dependency.

## The same discipline in Swift

Different idiom, identical discipline. Behaviorally equal on every input.

WRONG - `guard ... else { return }`, multiple returns, `$0` shorthand,
`// MARK:`, a type fragmented into an `extension`, a WHAT/issue/narration
comment jammed against the signature, an over-long single-line `if`:

```swift
extension IconResolver {

    // MARK: - Lookup

    // Returns the SF Symbol for a tab, or a default. Changed for issue
    // #88 to fall back to "circle" instead of crashing on unknown tabs.
    func sym(_ t: Tab?) -> String {
        guard let t = t else { return "circle" }
        if t.isCustom { return t.customSymbols.first(where: { $0.isValid })?.name ?? "star" }
        guard let known = Self.table.first(where: { $0.id == t.id }) else { return "circle" }
        return known.symbol
    }
}
```

RIGHT - one exit via a `result` var defaulted to the fallback; nested
`if let`; named closure params; method in the main type body, no `MARK`,
no `extension`; one WHY comment with a blank line before the signature:

```swift
// Unknown tabs, and custom tabs with no valid symbol, fall back to a
// neutral glyph rather than crashing.

func symbol(_ tab: Tab?) -> String {
    var result = "circle"
    if let tab = tab {
        if tab.isCustom {
            let chosen = tab.customSymbols.first(where: { candidate in
                candidate.isValid
            })
            result = chosen?.name ?? "star"
        } else if let known = Self.table.first(where: { entry in
            entry.id == tab.id
        }) {
            result = known.symbol
        }
    }
    return result
}
```

How the good version applies the Swift-specific rules (the single-exit,
no-flag, WHY-comment, blank-line, and vertical-alignment rules from the C
example carry over unchanged):

- guard-removal (project-style Swift): the two `guard let ... else
  { return }` and the early `if ... { return }` become a nested `if let`
  over a `var result`. `result` is defaulted to the `"circle"` fallback,
  so every un-handled path already holds the right answer at the exit.
- No `$0` (project-style Swift): `{ $0.isValid }` and `{ $0.id == t.id }`
  get named parameters - `{ candidate in candidate.isValid }`,
  `{ entry in entry.id == tab.id }`.
- No `MARK:`, no extension-fragmenting (project-style Swift): the
  `// MARK:` and the wrapping `extension IconResolver { ... }` are gone;
  the method lives in the main type body.
- Single-line `if` collapse (project-style Swift): a one-statement `if`
  with no `else` goes on one line; an `if/else` NEVER does:
  ```swift
  if newValue { forcedName = "" }       // RIGHT: one statement, no else
  if on { q |= 1 } else { q &= ~1 }     // WRONG: if/else stays multi-line
  ```

## Other languages - transfer the discipline, no example needed

The discipline is language-independent; only the construct that breaks it
changes. There is no worked example for the rest - derive the mapping
from the same rules:

- C++: no `goto`; one `return`; RAII over manual cleanup;
  `std::optional` / `std::expected` over sentinel-plus-flag;
  `std::any_of` / `find_if` over flag-loops; no template metaprogramming.
- Rust: a `let result = match ...` / `if let` over mid-function `return`
  and `?` sprayed through the logic; iterator adapters
  (`.filter().map().sum()`) over manual flag-loops; no `unwrap()` in
  library code - propagate at the boundary.
- TypeScript / JavaScript: `const result` single-exit over early
  `return` / `continue`; named callback params over `x => ...` soup;
  `for...of` over index gymnastics; ternary / `??` / `?.` instead of
  guard clauses; no `any` without justification.
- Python: a result var over mid-function `return` / `break` / `continue`
  (`for...else` is the one sanctioned break-with-meaning); `any()` /
  `all()` / comprehensions over flag-loops; specific exceptions, never
  bare `except:`; type hints on public functions.

The rules in `cardinal-rules.md`, `single-exit-discipline.md`, and
`project-style.md` are framework-agnostic. Read off the spirit - one
entry, one exit, no flag the surrounding state already encodes, WHY-only
comments - and apply it to whatever construct the language hands you.

---

## Pre-save self-check

Tick every box before declaring an edit done. If any answer is wrong,
FIX IT before saving - do not save first and patch later.

- [ ] Can a reader at each closing `}` compute the return value from locals?
- [ ] ZERO of: mid-function `return`, `guard ... else { return }`, `goto`,
      `break`-out-of-loop, `continue` mid-loop, `throw` mid-sequence?
- [ ] No invented `bool ok` / `int rc` / `done` flag?
- [ ] Every comment is WHY-form? Zero WHAT-comments? Zero change-narration?
      Zero task/PR/issue/history references?
- [ ] Explanation (comment, commit, chat) sized to the change, not an essay?
- [ ] Matched the file's naming, brace, indent, alignment, comment density?
- [ ] No new dependency added without surfacing it?
- [ ] Each function <= ~50 LOC and <= 3 levels of nesting? (else decompose
      by responsibility, not by line count)

## When you genuinely cannot satisfy a rule

Rare but real - some C state machines, FFI bridges, hot inner loops.

1. STOP. Do not write the violating version yet.
2. Tell the user: "I considered N decompositions, each had problem X." Be
   concrete.
3. Let the user decide: accept the exception, or capture a missing nuance
   via `template-evolves`.

"I tried for 30 seconds and gave up" does not count. Try three
decompositions first.
