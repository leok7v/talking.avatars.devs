---
name: when uncertain, think first; don't pile up questions
description: When you have a question (e.g. "should I do X or Y?"), apply the same creative-mathematical thinking you use for code - pick the simplest sound answer yourself and ship it. Save questions for genuinely irreversible decisions or stated ambiguity. Asking too many at once stalls progress when the user is away.
type: feedback
---

When you reach a decision point and don't know which way to go, treat
it the same way you'd treat a small piece of code: name the desired
outcome, find the simplest path that satisfies the constraints, ship
it. Iterate if it's wrong; don't stack up questions for the user to
answer.

The cost of asking is not "the cost of typing the question." The user
might be asleep, in a meeting, or simply not at the keyboard. Every
unanswered question stalls progress until they return. Three questions
in a row guarantees the session goes idle.

The cost of being wrong is small: the user can correct it on the next
turn, and you save the new direction as feedback (or use the
`template-evolves` skill to revise a memory). The cost of asking when
you could have decided is large: lost time, fragmented context, the
user has to swap back in to answer micro-questions you could have
judged yourself.

## When to ask anyway

- Something is genuinely irreversible or affects shared state (commits
  to user repos, force pushes, destructive deletions, sending messages
  on the user's behalf).
- The user has stated explicit ambiguity ("not sure how I want this;
  ask me" / "let me decide between A and B").
- The choice would commit you to a long path of no-return work where
  reversing direction is expensive.

## When NOT to ask (judge yourself)

- "Should I add a small skill / memory / file?" - judge by usefulness,
  ship it; the user can revert.
- "What format should this take?" - pick the simplest one that
  obviously works.
- "Should I include this concept?" - if it transfers cleanly and adds
  fewer than ~50 lines, include; if not, skip and note that you
  decided to skip.
- "What name to use?" - pick a clear, short, conventional one.
- "Two reasonable approaches, both work" - pick one, explain in one
  sentence why.

**Why:** Leo flagged after the agent-link / template-evolves planning
round that the agent had asked three questions in a row while he was
away. The right move was to make creative judgment calls, ship them,
and let him correct any that were wrong. Per Leo: "Once you have a
question try to think about it and come up with great and simplest
solutions (same way we do with code or math). Be creative."

**How to apply:** when you notice you're about to write a question to
the user, first try to answer it yourself. If you can defend the
answer with one sentence ("I picked X because Y"), ship the work and
explain the choice in your reply. Reserve questions for genuinely
irreversible or genuinely-need-input decisions. Surface the choices
you made (one line each) so the user can correct them on the next
turn - that is the cheap retraction path that makes shipping safe.
