# User-talk routing + interrupt/resume: experiment findings

Modeled in `rnd/cli` before any Swift, on Falcon-E 1B and 3B (same arch).
Harnesses: `intent-cli.c` (router), `story-cli.c` (interrupt/answer/resume),
with `intent-scenarios*.txt` as ground truth.

## 1. Structured output is reliable; classification is biased

- Tagged two-line (`ACTION:` / `TEXT:`) and one-line JSON BOTH parse 100%
  on 1B (32/32 each). Format is a non-issue. Tagged wins: its failure mode
  errs toward `answer` (replies early, recoverable) where JSON errs toward
  `buffer` (stalls a real question).
- 1B and 3B classify almost identically (1B 12/20, 3B 13/20 on the narrowed
  set). The misses are the same shape on both: backchannel ("cool", "oh
  wow", "haha") becomes `answer`. The Falcon-E chat model is an assistant at
  heart and answers everything; no prompt ("when in doubt ignore") overrides
  that reflex, at either size.
- On genuine content the model is 10/10 (`answer`), and `resume` when the
  state is paused is 4/4 (the state cue is strong).

Conclusion: the model is good at exactly one thing here, recognizing a real
request. It must NOT be the one deciding backchannel-vs-interrupt.

## 2. The router is heuristic-first; the LLM is the last tier

- Tier 0 (hard-coded phrase table, no model): pause / stop / resume.
  Latency-critical and the model is unreliable on them anyway.
- Tier 1 (heuristic, no model): backchannel ignore (short, no question
  word, no imperative) and incomplete -> buffer, plus a ~1 min noise
  ceiling that scratches the buffer. Backchannel MUST live here because the
  model will not ignore it.
- Tier 2 (the EXISTING main brain): everything else is a real turn ->
  answer (steer folded into answer). Default-unknown -> ignore, keep the
  frog talking.

A separate persistent analysis context (and the dual-KV / second-model work
it would need) is NOT justified for v1: after Tiers 0-1 strip the rest, the
residual is "answer", which a heuristic ("else answer") gets for free. Keep
the LLM analyzer as a future option only if real use shows full-sentence
backchannel being mis-routed.

## 3. Interrupt -> answer -> resume works on ONE context

`story-cli.c` validated on 1B and 3B:

- Abort the story turn mid-stream (the on_token callback returns nonzero, as
  a barge does today), keep the spoken-so-far text, record
  `after_story = llm_position`.
- Answer the question as a normal turn.
- Rewind the KV to `after_story` (drop the Q&A), then resume.
- Resume with a hidden nudge anchored on the actual spoken tail:
  `You were telling a story ... the last words were "<tail>". Continue the
  SAME story from there ... do not start over.`
- Prefill stays delta-sized every phase (23 / 18 / ~102 with the tail
  nudge), never history-sized. The KV continuation is O(delta).

Variant comparison:
- Keep Q&A in KV: verbatim restarts ("Once upon a time...") because the
  KV's most recent content is the answer.
- Drop Q&A (rewind to after_story) + tail anchor: continues on-topic, no
  restart. WINNER.
- Greedy decode loops; sampling (temp ~0.6, repeat_penalty ~1.2) fixes it.

Pure pause (no question) needs none of this: let the in-flight turn finish
into the sentence buffer, hold playback at the current sentence boundary,
resume = replay the buffer. No model call.

## 4. Swift implications (no new model, no dual-KV for v1)

- `Talk.handleTranscriber`: replace "any speech barges" with the 3-tier
  router. Phrase table + heuristics are pure string code.
- Pause is non-destructive (boundary stop, keep KV + buffered sentences);
  distinct from today's destructive barge (which rewinds KV).
- Answer-mid-story: abort story, mark, answer, rewind out the Q&A, hidden
  tail-anchored continue turn.
- Transcript hygiene: a hidden-turn path that feeds the nudge WITHOUT
  appending it to `transcript_log`; spoken output still logged; user sees
  massaged text, not the raw buffer.
- `LLM.swift` already has rewind / position / generate / turnContentStart;
  needs a resume helper taking a hidden prompt + sampling options, and to
  expose the post-abort position (it already aborts when on_piece returns
  false).
