---
name: minimal dependencies - the supply-chain axis
description: Prefer zero / minimal dependencies. Every transitive package adds defects and CVE risk that multiply across the tree. The "code your users run" includes ALL deps, not just your app code. Bundle this into every architecture decision; the default is "no new dependency" until proven otherwise.
type: project
---

Every dependency you pull in is code your users run. The napkin math:

- Industry defect rate: ~15 bugs per 1000 lines.
- Per-dep annual CVE rate: ~1 in 200.
- For N deps in the tree, P(at least one fresh CVE in a year) = `1 - (1 - 0.005)^N`.

Worked example, rendering markdown:

| Stack                          | Lines    | Expected defects | P(annual CVE) |
|:-------------------------------|---------:|-----------------:|--------------:|
| TypeScript with `marked`       | ~3.2 M   | ~48,000          | ~96%          |
| Same job, zero dependencies    | ~2,000   | ~30              | 0%            |

`marked` ships with ~636 transitive packages and ~39,000 lines on its public dependency graph. A pure-Swift hand-rolled equivalent for the same job came in around 2,000 lines and works.

This is napkin math, not a peer-reviewed study. The point is the **multiplier**: dependencies sit in front of every other quality consideration. A 100-line bug-free function in your code that depends on a 39,000-line library is, from a defect / CVE perspective, a 39,100-line system. Every package you don't pull in is a CVE you don't have to read on a Saturday night.

## When to pull a dependency

- The functionality is genuinely complex (cryptography, compression, GPU compute, parsing well-known wire formats with adversarial inputs).
- The standard library or platform doesn't provide it.
- A small, stable, single-purpose, low-transitive-dep library exists.
- You'd be reinventing a battle-tested algorithm worse.

## When NOT to pull a dependency

- The functionality is small enough you can write 200-2000 lines yourself.
- The library is "popular" but pulls in 100+ transitive deps.
- The library does much more than you need - you'd use 10% of its API.
- The cost of a CVE in this dep would be high (auth, payments, user data).
- The library's own dep tree is unaudited.
- The library is one of N similar competitors and the choice is fashion-driven.

## Practical heuristics

- Before adding a library, list its transitive deps (`npm ls --depth=0` / `pip show` / `cargo tree` / etc) and audit the unfamiliar ones.
- Prefer single-file libraries (the c/node `static inline` pattern is a clean example) over package-managed libraries when feasible.
- Vendor dependencies you DO need into your repo so the version is fixed and the supply chain doesn't shift under you. Lockfiles help; vendoring helps more.
- For a new library, estimate `lines(library) * 0.015`. If it's larger than your whole app's expected defect count, the library is the bigger risk than your own code.
- Prefer the platform's stdlib even if it's slightly more verbose than a third-party shortcut. The stdlib is audited and shipped with the platform; the third-party shortcut isn't.
- A library with one purpose and zero deps is almost always worth it. A library with ten purposes and 100 deps almost never is, even if you only use one of its purposes.

## Why this bends architecture

This principle pushes designs toward:
- Hand-rolled small implementations of single-purpose features instead of vendoring large general libraries.
- Single-file C/Swift/Python libraries over package-managed counterparts.
- Pure-stdlib HTTP / JSON / regex usage when the surface is small enough.
- Vendored copies of essential deps rather than transitive resolution from registries.
- "Write 500 lines once, audit it, ship it" beats "import 50,000 lines that mostly work."

For a project that ships and gets maintained for years, this trade is almost always worth it.

See also `coding-philosophy.md` section 12 for how this axis fits alongside the per-function discipline (single-exit, no early returns, decomposition): both are about keeping the total system that runs at the user's keyboard small enough to reason about.

**Why:** Leo articulated this with the marked-vs-handrolled markdown comparison. The multiplier in front of "lines of code your users actually run" dominates almost every other design consideration. Dependencies are not free; the bill comes due as bugs, CVEs, breaking-change churn, and Saturday-night incident response.

**How to apply:** when you're about to add a dependency, write down (a) the specific functionality you need, (b) the library's line count and transitive dep count, (c) the cost to write the equivalent yourself. Choose deliberately. The default is **no new dependency** until you can defend it. When proposing a design that requires a new dep, explicitly call it out as a tradeoff in the plan rather than burying it as an implementation detail.
