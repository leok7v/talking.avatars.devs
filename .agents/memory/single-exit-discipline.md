---
name: single-exit is creative, not mechanical
description: Anti-goto / single-exit rule must NOT be satisfied by inventing a bool ok flag. Piggyback on state already in scope that encodes the post-condition. Applies to every programming language with named functions.
type: feedback
---

For the imperative one-page version of this rule with WRONG/RIGHT examples, see `cardinal-rules.md` (Rules 1 and 2). This file is the deeper WHY plus the language-specific piggyback recipes.

## FORBIDDEN PATTERNS (catalogue with examples)

You MUST NOT write any of these shapes. Each violates single-exit.

### F1. Early return mid-function (any language)

WRONG:
```c
int load(...) {
    if (!a) return -1;
    do_more_real_work();
    return 0;
}
```

### F2. `guard ... else { return }` (Swift)

WRONG:
```swift
func parse(_ s: String?) -> Int {
    guard let s = s else { return -1 }
    return Int(s) ?? -1
}
```

RIGHT:
```swift
func parse(_ s: String?) -> Int {
    var result = -1
    if let s = s, let n = Int(s) { result = n }
    return result
}
```

### F3. `break` / `continue` to escape a loop

WRONG:
```c
for (int i = 0; i < n; i++) {
    if (a[i] == target) { found = 1; break; }
}
```

RIGHT:
```c
int i = 0;
while (i < n && a[i] != target) i++;
// post: i == n  -> not found
// post: i <  n  -> found at i
```

### F4. Invented `bool ok` / `int rc` / `done` flag

WRONG:
```c
bool ok = true;
if (!load_a()) ok = false;
if (!load_b()) ok = false;
return ok ? 0 : -1;
```

RIGHT:
```c
return (load_a() && load_b()) ? 0 : -1;
```

### F5. `goto` of any kind

`goto` is forbidden outright. The C-idiomatic `goto cleanup` is replaced by extracting a helper or restructuring the loop so cleanup falls out naturally.

---

## The WHY (read once per major task)

Single entry / single exit per function is the rule. The lazy way to satisfy
it is to invent a `bool ok = true` (or `int rc = 0`) at the top, mutate it on
failure inside the function, and `return ok ? 0 : -1` at the bottom. Don't do
this. That flag is structural goto in disguise: it expands the function's
mutable local state, and reasoning about every place that might have set it
is exactly the burden goto creates in the first place. You've rebuilt the
goto graph in data instead of control flow.

Before introducing any local boolean or status integer to manage control
flow, look for state already in scope that encodes the answer. The function
almost always has it. Common examples:

- Loop accumulating a count: `count == expected` is the post-condition.
- Pointer walk: `node != NULL` at exit distinguishes "found" from "ran out".
- Buffer fill: a single expression like `a.count == n && n < a.capacity`
  IS the success bit; no `bool ok`, just one expression at the bottom that
  reads the answer off the buffer's own state.
- Parser: position-at-end with no error sentinel set is success.
- Function returning an allocated handle or non-zero size: the return value
  itself IS the success bit.
- Out-parameter being filled: caller checks `*out != NULL` or
  `out->count > 0`.

If the function genuinely has no such state, that is a signal the function
shape is wrong, not that you need a flag. Options before reaching for `bool ok`:

- Extract a helper whose return value naturally carries the answer.
- Reshape the loop so its exit condition is the post-condition.
- Push the decision up to the caller - the caller often has a more
  meaningful "now what" to act on.
- Combine two micro-operations so their joint state is the answer.

The acquire / use / release pattern (one allocation, several operations,
one cleanup) is the one place where a guarded trailing block is sometimes
the cleanest shape. Even there, treat the flag as a last resort and look
first for whether the allocated handle itself can play the flag's role.

A note on multiple `return`s in if/else-if/else chains: a function whose
body is a single top-level if/else chain where each terminal branch returns
its own value (the way `_array_grow` does in im.ai/src/bridge/array.c)
is structurally equivalent to a switch - the reader sees all outcomes
side-by-side at one indent level, no work happens after a "decision."
That's still single-exit in spirit. What is forbidden is the early-bailout
return that interrupts a sequence of real work: `if (err) return -1;
do_more_real_work();` is the one to avoid, because the reader has to
reason about "did we already exit?" while reading the rest.

**Why:** the whole point of single-exit is that the reader can stand at
the closing brace and read the post-condition off the function's
variables. A `bool ok` adds new state whose only meaning is "did the parts
above me succeed" - which is precisely the pre/post-condition reasoning
the reader was supposed to do directly. You've made the mutable-local-
state surface bigger, which is the actual cost the no-goto rule is trying
to avoid. Single-exit is supposed to shrink what the reader has to
track, not expand it.

**How to apply:** before writing a status flag, name the post-condition
you want at the exit, then ask whether existing variables already express
it. If yes, structure the body so a reader can read it off them. Only
invent new state when the existing state genuinely cannot express it,
and treat each such case as a small failure of design worth a second
look. This is creative work, not mechanical: simple functions deserve
hard thinking too.

**For legacy code that violates this rule:** use the
`refactor-to-discipline` skill. Its 8-step recipe (strip comments,
decompose, convert continue/return to flag-and-guard, then piggyback
to eliminate the flag, then re-decompose, then restore comments) plus
non-negotiable A/B verification is the proven path from tangled
multi-return code to single-exit shape without losing functionality.
Step 6 of the recipe is exactly the "piggyback on existing state"
work this memory describes; the recipe just tells you when to do it
in the larger transform.
