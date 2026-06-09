# AGENTS.md

Context for AI agents working on this codebase.


## MANDATE - read this first, comply everywhere

This is not optional context. Before you do real work in this repo you
MUST, in order:

1. Read `./.agents/memory/MEMORY.md` (the index) and the memory files it
   links. These are the HARD rules and the durable facts.
2. Read every skill under `./.agents/skills/*/SKILL.md`. There are 15.
   You do not get to skip the ones that look long or irrelevant - the
   description line tells you when each one fires, and you are expected
   to know all of them so you fire the right one at the right time.
3. Before editing ANY source file, re-read `cardinal-rules.md`. As your
   context grows you WILL drift from these rules; the re-read is the
   correction. Forgetting is the documented failure mode, not an excuse.

The skills and memory apply EVERYWHERE in this repo, on EVERY edit, for
EVERY agent (Claude Code, Codex, Gemini CLI, Cursor, Aider, others) - not
only when a skill auto-triggers. Auto-trigger is a convenience, not the
boundary of when the rules apply. If a rule and your training default
disagree, the rule wins. If you cannot satisfy a rule, STOP and surface
it (see `cardinal-rules.md`); do not quietly violate it.

Read the real paths under `./.agents/` directly. Do NOT depend on the
`./.claude/`, `./.gemini/`, `CLAUDE.md`, or `GEMINI.md` symlinks
resolving - on Windows (and on network/shared filesystems) they may be
broken or materialise as `.lnk` shortcuts. `./.agents/` is the single
source of truth and always resolves.


## Multi-tool layout: ./.agents/ shared, ./.claude/ and ./.gemini/ tool-shape

The discipline lives once in `./.agents/{memory,skills,agents}/`. Tool-specific entry-point dirs (`./.claude/` and `./.gemini/`) contain symlinks (`memory -> ../.agents/memory`, etc.) so each tool's auto-discovery finds the same content under the path it expects. Per-tool `settings.local.json` lives in the per-tool dir and stays gitignored. To wire up a new tool, copy `.claude/` to a new tool-shape dir and adjust the symlinks.

`AGENTS.md` is the entry-point file. `CLAUDE.md` and `GEMINI.md` at the project root are symlinks to it so each tool auto-loads the same content under its expected filename.


## Shared agent memory: ./.agents/

Before starting work, read `./.agents/memory/MEMORY.md` (an index) and follow the per-topic notes it links to. That directory holds user preferences, project conventions, and design intent for major components. It is the authoritative scratchpad for agents working in this repo.

Keep it updated. When you learn something durable about the user's preferences, project direction, or a non-obvious design decision, save it as a memory. When something there turns out to be stale, fix or remove it. Sixteen skills under `./.agents/skills/` describe the conventions:

- `memory-hygiene`: when/how to write memory entries; the four memory types; index discipline
- `intent-doc`: when/how to write design-intent docs for major source files
- `coding-discipline`: the cardinal rules + self-check; auto-loads when writing or editing code in any language
- `lsp-config`: make the editor/agent syntax checker (SourceKit-LSP, clangd) authoritative instead of noisy; kills the false "header not found" / "cannot find in scope" cascade by adding `compile_flags.txt` / `compile_commands.json` (C family) or `Package.swift` / `buildServer.json` (Swift); loads when LSP diagnostics flood a macOS Swift/C project with false errors
- `refactor-to-discipline`: 8-step recipe to transform legacy tangled code (deep nesting, multiple early returns, scattered break/continue) into single-exit/decomposed shape WITHOUT losing functionality; loads on "refactor / clean up / untangle this" intent
- `polish-file`: narrow per-file polish (nesting, function length, naming, dead code, WHAT-comments) WITHOUT SESE conversion or behavior change; designed for context-isolated subprocess invocation (`claude -p`, `gemini -p`, `codex exec`); the polish target for the birds-eye-view orchestrator
- `sese`: rigorous un-spaghetti pass for converting a function (or file) to single-entry/single-exit form WITH theoretical proof + bench-parity gate; heavyweight for mature/load-bearing code; pairs with proofdiff; the SESE-conversion target for the birds-eye-view orchestrator
- `proofdiff`: behavioral-equivalence proof between two code variants (state-tree / pre-post / branch matching, not text-diff); the rigorous A/B verification mechanism for refactor-to-discipline and the bug-hunt sister rule
- `codebase-ingest`: load every relevant project source file into context as a single digest at `./tmp/ingest.txt` via a local Python script; respects `.gitignore` + `.agentignore`, skips Xcode/lockfile/binary noise, sentinel-cached by git HEAD so re-runs are free when nothing changed; the prerequisite for the whole-codebase audit / refactor skills
- `birds-eye-view`: triage-and-delegate orchestrator that runs AFTER `codebase-ingest`, classifies each file into [SESE-violation / polish-only / clean / bug-suspected / architectural], and emits `./tmp/birds-eye.md` + `./tmp/birds-eye/run.sh` (executable batch that dispatches per-file fixes to fresh subprocess agents); keeps the orchestrator's context lean
- `full-codebase-review`: top-to-bottom audit of every file plus last-N-days commit history, produces `./CODE-REVIEW.md` with file:line-cited B/C/S/N findings; read-only, requires `codebase-ingest` first; loads on "review the whole codebase / full audit / total code review" intent
- `simplify-architecture`: forward-looking refactor plan based on ingested codebase + optional prior review, produces `./SIMPLIFY.md` with shape/disappears/enabled/cost blocks and phased implementation order; read-only, pairs with `refactor-to-discipline` and `sese` for the execution phase; loads on "simplify / restructure / where can we reduce" intent
- `pdf`: produce a paper-quality 2-column scientific PDF + self-contained HTML (with system/light/dark theme toggle) + Markdown from one source, no LaTeX required; loads on "render as paper / produce PDF+HTML+MD" intent
- `template-evolves`: when you notice a memory or skill caused friction, propose a template change rather than work around it; the meta-discipline of continuous learning
- `agent-link`: when the user wants to wire up another AI coding agent (Codex, Gemini CLI, Cursor, Aider, ...) by symlinking AGENTS.md to whatever filename that agent auto-loads
- `swiftui-view-modifier`: when about to extract a SwiftUI view-modifier chain into a named modifier (or when reviewing whether to). HARD rule: extract only when the chain appears in >= 2 call sites AND is purely visual (no `.onTapGesture` / `.task` / `.onChange`); one-off chains and chains that mix behavior stay inline

Don't write ephemeral task state into memory - use plans or tasks for that.


## Coding discipline (read before writing or editing source code)

This project uses a specific coding discipline that is NOT the typical "ship code that works" default. It is anti-goto, anti-early-return, anti-`break`/`continue`-in-loops, and treats each function as a small mathematical state problem with one entry, one exit, and a post-condition the reader can read off the local variables at the closing brace.

Before writing or editing source code in this repo, read in order:

1. `./.agents/memory/cardinal-rules.md`: **HARD rules.** Imperative, with forbidden-pattern examples and a pre-save self-check. Six rules: single-exit, no bool-ok flag, WHY-only comments, short explanations, match-neighbours, no-new-dep. If you read only one file before editing code, read this one. The rules are non-negotiable; if you cannot satisfy one, STOP and surface it.
2. `./.agents/memory/coding-philosophy.md`: the WHY (Dijkstra/Hoare reasoning, side-by-side diffs, decomposition by responsibility) behind the cardinal rules.
3. `./.agents/memory/single-exit-discipline.md`: the most important nuance. Do NOT satisfy single-exit by inventing a `bool ok` flag.
4. `./.agents/memory/project-style.md`: per-language rules with canonical Swift / C idioms.
5. `./.agents/memory/dependency-discipline.md`: the supply-chain axis. Every transitive dep multiplies defect and CVE risk; default is "no new dependency" until proven otherwise. If you're about to `import` / `require` / `pip install` / `cargo add` / `go get`, this is the file to read first.

These are not formatting preferences. Code in this style is 10x to 100x more maintainable for humans and agents alike. Skim these once, internalize the framing, then write code that reads as state transformation rather than as a procedure with a thread of control. Match neighbouring code first; defaults apply only to greenfield files.


## Recommended workflow for non-trivial work

When you reach a decision point where you don't know which way to go, judge creatively and ship the simplest sound answer rather than piling up questions for the user - see `.agents/memory/feedback-evolve-not-ask.md`. The user can always correct on the next turn; piled-up questions stall the session if the user is away.

For tasks larger than a single-file edit, the four subagents under `./.agents/agents/` form a Plan -> Execute -> Verify -> Correct loop:

1. **software-architect**: design the approach. Returns a plan with tradeoffs and risks. Use when the path forward is ambiguous; skip for single-file fixes with an obvious cause.
2. **code-writer**: implement against the plan. Pre-loads the discipline files; produces code in the required shape (single-exit, no early returns, no bool-ok flags, decomposed by responsibility).
3. **code-reviewer**: review the diff before commit. Pre-loads the same discipline; flags single-exit violations, missing decomposition, style drift.
4. **qa-tester**: run the test suite when the output is verbose enough to flood main context (full regression, flaky test investigation, long E2E). Skip for quick unit runs after a single edit.

Iterate as needed. If the reviewer flags blockers, hand back to code-writer with the specific changes; if tests fail, hand back to whichever owner the qa-tester identifies (test code vs. implementation). The "Correct" step is handled by re-entering code-writer with a refined spec, not by a separate agent.

Plans and tasks (created via TaskCreate / TaskUpdate or Plan mode) are working-memory for the current session and don't belong in `.agents/memory/`. Memory entries are durable across sessions; plans and tasks are not.

**Subagent invocation is tool-specific.** The four subagent files under `./.agents/agents/` describe four ROLES (plan / write / review / test). Claude Code invokes them as subagents via its Task tool with a `subagent_type` field. Gemini CLI does not currently have an equivalent subagent mechanic; for Gemini and similar (Codex CLI, Cursor, Aider) treat the four roles as **conversation phases** instead: plan first (design + tradeoffs), then write (apply the discipline), then review the diff against the discipline files, then run tests if the output would otherwise flood context. Same Plan -> Execute -> Verify -> Correct loop, different mechanic - solo conversation with multiple personas, parallel sessions, or whatever your tool supports. The discipline files in `.agents/memory/` and the skill bodies in `.agents/skills/` are framework-agnostic and apply identically to every agent; only the invocation shape differs.


## What this project is

<!-- Replace with: 1-2 sentences describing the project. -->


## Build

<!-- Replace with: prerequisites and build commands. -->


## Project layout

<!-- Replace with: a tree or annotated list of the top-level files/dirs. -->


## Running tests

<!-- Replace with: how to run the test suites. -->
