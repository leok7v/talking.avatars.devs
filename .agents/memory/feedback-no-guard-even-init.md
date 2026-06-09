---
name: no guard anywhere, including init?
description: Leo wants single-exit with NO `guard` at all - even a failable init?. A failable initializer uses `if let x = ... { assign all stored props } else { return nil }`; the only `return` is `nil` in the else. This OVERRIDES the sese House Style note that called init? "the only exception".
type: feedback
---

NO `guard` in any function, INCLUDING `init?`. The `sese` skill's House
Style said "init? is the only exception" - Leo rejects that. A failable
initializer fails via an `if let` / `else { return nil }`, not a guard:

```swift
init?(...) {
    if let handle = make() {
        self.handle = handle
        self.rest = computeRest()
    } else {
        return nil
    }
}
```

The single `return nil` lives in the `else` branch (the failure arm),
not as a `guard ... else { return }` and not as a mid-body early return.
Every stored property is assigned in the success `if` branch; the `else`
returns nil before the implicit end, so the compiler is satisfied.

Applied in this repo to `TTS.init?` and `BitNetLLM.init?`.

**Why:** Leo: "I don't know where this [init? exception] style came
from ... even for init? you can do the same without guard { } else
{ return }, just with normal if () {} else {} (still ... return in
else)."

**How to apply:** treat `guard` as banned everywhere; for `init?` the
failure path is `else { return nil }`. See [[single-exit-discipline]]
and [[cardinal-rules]].
