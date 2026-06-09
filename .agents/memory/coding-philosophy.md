---
name: coding philosophy - why the rules exist
description: The reasoning behind single-exit, no early returns, no break/continue, vertical alignment, no MARK, side-by-side diff friendliness, and creative decomposition. For agents who need to internalize the WHY, not just the WHAT.
type: project
---

This document explains why the rules in `project-style.md` and
`single-exit-discipline.md` are shaped the way they are. The rules are
not formatting preferences. They are a coherent stance on how to make
code reasonable to read, review, modify, and verify - by humans and by
agents - without holding the whole file in your head at once.

If you understand only the rules, you will follow them mechanically and
produce code that satisfies the letter but defeats the spirit. The
canonical example is the `bool ok` flag - it satisfies "single exit"
syntactically while rebuilding the goto graph in data. Don't be that
agent. Read this doc until the rules feel obvious.


## 0. What we're trying to do

We are learning to code in a different way. Not the spaghetti most LLMs
were trained on. Each small function is a tiny mathematical state
problem: there is an input, there is a desired output, and the body is
the most elegant transformation between them we can write. The function's
pre/post-conditions are the spec; the body is the proof.

This view is unusual and the payoff is real. Code written this way is
10x to 100x more maintainable, by both humans and agents, than the
typical "do this, maybe break out, early return" style. Humans read it
once and understand it. Agents read it once and can extend it without
subtly breaking what was already there, because the existing shape leaves
no hidden execution paths to silently re-route.

The rules in the rest of this document are the techniques that make that
view producible at scale. Single-exit, no early-return, no
`break`/`continue`, vertical alignment, decomposition by responsibility
- all of these exist to keep each function readable as a small state
transformation, not as a procedure with a thread of control to trace.

When you internalize the goal, you stop hacking and start thinking. The
discipline costs a few seconds per function, in exchange for those 10x
to 100x maintenance gains down the line. The bargain is worth taking on
every function, including the small ones - especially the small ones,
since those are where the discipline is cheapest to apply and where the
habit forms.

This discipline predates any specific programming language. The
structured-programming arguments behind it (Dijkstra, Hoare, Wirth)
were worked out in the FORTRAN / Algol / COBOL era and apply to every
language with named functions, conditionals, and loops - including
ones `project-style.md` doesn't enumerate. If you land in Java, C#,
Kotlin, Rust, Go, or anything else, transfer the rules directly:
single-entry / single-exit, no early-bailout `return`, no mid-loop
`break`/`continue`, no flag-only state, decompose creatively when
nesting deepens. The Swift idioms in `project-style.md` are the
closest analogue for object-oriented languages; the C idioms are the
closest analogue for procedural and structural ones. Apply the spirit,
not the letter - you are smart enough to do that translation.


## 1. Pre/post-condition reasoning is the whole game

Dijkstra's argument against `goto` (CACM, March 1968) was not aesthetic.
It was about the cost of reasoning:

> The unbridled use of the go to statement has as an immediate
> consequence that it becomes terribly hard to find a meaningful set
> of coordinates in which to describe the process progress.

Translated to modern terms: a structured block (loop, if/else, function
body) has a clear pre-condition at the opening brace and a clear
post-condition at the closing brace. You can read the closing brace and
say what is true of the program's state at that point. `goto` destroys
this property - anyone could have jumped into the middle, so you cannot
trust the pre-conditions, and the post-condition becomes "whatever is
true after some unknowable subset of the surrounding code."

Hoare's pre/post-condition calculus is the formal version of the same
intuition. Tony Hoare wrote in 1969:

> An axiomatic basis for computer programming requires that each
> command have a known effect, expressible as a relation between
> pre- and post-states.

A block with one entry and one exit IS such a command. A block with
multiple exits or multiple entries is N commands pretending to be one,
and the cost of reasoning grows multiplicatively, not additively.


## 2. Early return, break, continue: micro-gotos

`goto` is rare in modern code, but the same hazard returns in smaller
forms. Each of these is a hidden exit point that breaks the
"one-block-one-postcondition" contract:

- `return` mid-function - exits the function; everything below now has
  the implicit pre-condition "the early-exit path didn't fire," which
  the reader has to track in their head while reading the rest.
- `break` mid-loop - exits the loop; the loop's post-condition now
  branches on whether the break fired or the natural exit fired.
- `continue` mid-loop - skips to the next iteration; the loop body is
  no longer "do these statements per iteration" but "maybe do these,
  maybe don't, depending on a guard you read three lines back."
- `guard let x = y else { return }` (Swift) - same as early return,
  with a friendlier face.

The cost of each one is small. The cost of a function with several is
not the sum, it is the product, because the reader has to consider
every combination of which exits fire when reasoning about state at any
given line. A 50-line function with five early-returns has 2^5 = 32
possible execution prefixes the reader must keep in mind. A 50-line
function with one exit has one.


## 3. Single-exit is not a syntactic rule, it is a reasoning discipline

The single-exit rule says: when a reader reaches the closing brace,
they should be able to compute the function's return value by looking
at the function's local variables. That's it. That's the whole rule.

Three corollaries fall out:

1. **Don't invent variables that exist solely to be inspected at the
   exit.** A `bool ok` whose only purpose is "did anything fail above
   me?" has rebuilt the early-return reasoning burden in data form -
   the reader still has to scan upward to figure out where it could
   have been set. You haven't reduced state, you've reorganised it
   into something less honest. See `single-exit-discipline.md`.

2. **Piggyback on state already in scope.** Almost every function has
   a real piece of state that already encodes the answer: a count, a
   pointer, a buffer position, an allocated handle. Find it. If the
   function shape doesn't have one, the function shape is wrong - see
   section 4.

3. **Multiple `return`s at the bottom of an if/else-if/else chain are
   fine.** They are structurally equivalent to a switch - every
   outcome is laid out at one indent level, no work happens after a
   "decision," the reader can see all answers side-by-side. The rule
   forbids early bailout, not multiple terminal expressions.


## 4. When discipline fights you, decompose

The rules above push toward a shape: result variable, nested if/else,
single return. Apply them mechanically and you get functions with five
levels of indentation and 80 lines of body. That's not the goal -
that's a different failure of reasoning.

When nesting gets deep or a function gets long, the answer is not to
relax the single-exit rule. The answer is that the function is doing
too much, and the right move is to extract a helper whose return
value is the next piece of state the outer function needs.

This is creative work, not mechanical. The naive helper-extract just
moves indentation - same logic, two functions instead of one. The
useful helper-extract finds a sub-computation that has a name worth
giving, and that name often turns out to be reusable elsewhere in the
file. Strangely enough, the act of asking "what should I call this
helper?" frequently exposes a smaller abstraction that two or three
existing functions secretly share. Decomposition done well improves
DRY as a side effect, not as a goal.

Signs that a function is asking to be decomposed:

- More than three levels of indentation
- More than ~50 lines of body
- The result variable is being mutated in branches that share no
  variables - each branch is computing a self-contained sub-result
- A loop body is doing two distinct things gated by a condition
- A function name has "and" in it (verbs joined by `and` are
  almost always two functions in disguise)
- You reach for `break`, `continue`, or an early return because the
  current shape is unwieldy - that pressure is the function asking
  for a helper, not asking you to break the rules

When you spot one, don't reach for `break` / `continue` / early
return to flatten the shape. Reach for the helper. Name it for the
sub-result it produces, not the action it performs. If you cannot
name it cleanly, the decomposition you tried is wrong - try a
different cut.

A helper that satisfies the single-exit rule and produces a value the
outer function consumes preserves pre/post reasoning across the
boundary: the outer function's reader can treat the call as one
atomic step, and the inner function's reader has a small, focused
context to verify in isolation. This is the same property that
single-exit gives within one function, scaled up.

Helpers stay local - `static` in C, `private` in Swift, file-scope
in others - until a second caller appears. Premature promotion to a
public surface is its own design failure; let the second caller
trigger the lift, not the first one's hopefulness.


## 5. Side-by-side diffs change how code should look

A side-by-side diff puts old and new versions in two columns, line by
line. Your eyes move horizontally between matched lines. For this to
work, the matched lines must look as similar as possible.
Consequences:

- **Vertical alignment of related assignments matters.** When `self.id
  = id; self.label = label` is aligned on the `=`, a diff that
  changes one value lights up exactly one character cell. Without
  alignment, a one-character change can shift other lines and clutter
  the diff.

- **79-80 column hard limit matters.** A side-by-side diff has half
  the screen per side. Lines that wrap on the right break the
  horizontal eye-trace. Wrap your own lines so the diff stays
  readable.

- **No blank lines inside function bodies matters.** Blank lines
  insert "shift" between matched halves and force the reader to
  re-anchor. Functions are short enough (see section 4) that they don't
  need intra-function vertical sectioning; the next function's blank
  line IS the section break.

- **Predictable function shape matters.** If every function is
  "declare result var; mutate through if/else; return the var", a
  diff that changes one branch's logic touches one branch and
  nothing else. If functions vary wildly in shape, every diff is
  read as if for the first time.

These are not aesthetic preferences. They are about cognitive load
during code review, which is where bugs are caught.


## 6. Comments default to none. Names are the documentation.

A comment that explains what the code does will rot when the code
changes; a comment that explains why is sometimes load-bearing. The
default is therefore none. If a name is not enough, change the name
before you reach for a comment.

Block comments at the top of a file or a major function establishing
high-level intent are fine and useful: a several-line block explaining
the design constraint, the layout invariant, or the threading model
pays for itself the first time a maintainer needs it. Mid-function
"this is because" commentary tends to mislead more than it helps;
prefer self-explanatory code or write an intent doc (see the
`intent-doc` skill).

Never reference the current task, PR, or commit in a comment. That
context belongs in the commit message and rots in the source.


## 7. Match neighboring code first

The single most important meta-rule, applied before any rule below it.
A file's local conventions outweigh the global defaults. If a file
already uses a different naming, indent, brace style, comment density
- follow it. Coherence within a file beats conformance to a doc.

This rule exists because foreign style stands out in diffs and forces
reviewers to ask "is this divergence intentional?" every time they
see it. Even when the divergence improves the code in isolation, the
review cost is rarely worth the local win.

Greenfield files (no neighbours to match) get the per-language
defaults from `project-style.md`. Everything else matches what is
there.


## 8. No MARK, no fragmenting a class into in-file extensions

The discipline forbids `// MARK:` comments and fragmenting a class
into multiple `extension Foo { ... }` blocks within the same file.
The reason is the same as no blank lines in functions: visual
sectioning fragments the type. A reader scrolling the file sees a
type whose method-set is broken into pseudo-namespaces by a tool
that exists only to make Xcode's symbol popup look organised. The
real symbol popup organises by name; the file should be a flat list
of methods inside one type body, easy to read top-to-bottom.

Protocol conformance can be a separate `extension` block when it
genuinely improves clarity (`extension Foo: Codable`), but it is the
exception, not the default.


## 9. The acceptable form of "stop early"

There is exactly one form of early termination that pre/post
reasoning allows cleanly: the function's body is a single switch (or
if/else-if/else chain) whose each terminal arm produces the result
by itself. Each arm is a separate, self-contained command - they do
not interleave with following code. A reader sees all arms at one
indent level, picks the one matching the input, reads off the
answer.

A typical example: a `_grow` routine for a dynamic array, whose body
is a four-arm chain - "would-overflow -> return false; requested-zero
-> free + return true; same-capacity -> return true; otherwise ->
realloc and return success-of-realloc." Each arm is a self-contained
outcome; no work happens after any branch decides. It is structurally
a switch over predicates, not an early bailout. Use this shape when
the function is genuinely a dispatch.

The form to avoid is the bailout: do partial work, hit an error,
return to skip the rest. That destroys the reader's ability to read
the rest of the function as a self-contained block.


## 10. Loops without break / continue

A loop's body should be a single command applied to each element. If
the body needs to "skip this one" or "stop here", that condition
should live in the loop's predicate or the iterable, not in the body:

- "skip this one" -> filter the iterable upstream, or wrap the body
  in `if (predicate) { ... }` so the loop visibly does nothing on
  skipped elements.
- "stop here" -> change the loop's `while` predicate to include the
  stop condition, or extract a small helper whose return value
  encodes when to stop.

Both transformations move the control logic into the place where the
reader is already looking - the loop predicate - instead of burying
it in the body where they have to discover it.


## 11. Why this matters for agents

Agents (Claude Code, Codex, Gemini-CLI, others) are good at writing
code that works. They are less good at writing code that is easy to
modify next month by a different agent or a tired human. The rules
here exist to push agent-generated code toward shapes that survive
review, modification, and the inevitable second pass.

A function written in the "result-var + nested if/else + single
return" shape is one that any future agent can extend by adding
another branch - no need to re-reason about which prior return path
might fire first. A function written with five early returns and
three guards is one that the next agent will subtly break by adding
a sixth branch in the wrong place.

The rules look like formatting. They are about reasoning. Internalize
the second view and the first becomes obvious.


## 12. The supply-chain axis: code your users run

Everything above is about your own code. The other half of "code
your users run" is your dependencies - every transitive package they
pull in is also code that ships, also has bug rate * line count,
also has CVE risk per package per year. A 100-line function in your
repo that calls a 39,000-line library is, from a defect / CVE
perspective, a 39,100-line system. The single-exit discipline you
applied to your function does not transfer to the library; your
code's quality is bounded by the worst quality in your dependency
tree.

The discipline therefore extends beyond function shape to
architecture choice: prefer zero / minimal dependencies. Write the
200 lines yourself when you can. Vendor essential deps so the
version is fixed and the supply chain doesn't shift under you. The
default is "no new dependency" until you can defend it.

See `dependency-discipline.md` for the full math, the worked example
(marked-the-library vs hand-rolled markdown: ~3.2M lines and ~96%
annual P(CVE) vs ~2K lines and 0% P(CVE)), and the per-language
heuristics for when a dep is genuinely worth it.


## Reading list

- `project-style.md` - the rules in concrete form, per language.
- `single-exit-discipline.md` - why `bool ok` is the wrong answer.
- `dependency-discipline.md` - supply-chain axis: every transitive
  dep multiplies defect / CVE risk; default is "no new dep."
- Dijkstra, "Go To Statement Considered Harmful" (CACM, March 1968).
  Three pages. Read it.
- Hoare, "An Axiomatic Basis for Computer Programming" (CACM,
  October 1969). Heavier going; the first three pages contain the
  intuition.
