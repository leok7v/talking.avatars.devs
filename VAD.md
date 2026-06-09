# VAD — Voice Activity Detection plan

Working plan, not yet scheduled. Collect ideas here; execute when ripe.

The name is broader than the first feature on purpose: anything that
detects "speech vs. not speech" in audio belongs here — first in the
frog's own generated voice (output side), later possibly in the mic
signal (input side).

## Feature 1: pause/resume at natural word boundaries

### Today

A spoken "stop" pauses via `player.pause()` — sample-accurate and
immediate, which can freeze mid-word ("…the dragon fl—") and resume
mid-word later. The `holdWhilePaused` gate handles the between-sentences
case; mid-sentence granularity is all-or-nothing.

### Goal

Pause lands on the next natural speech gap (what a human narrator does:
finish the word, then stop), and resume continues cleanly from that gap.

### Finding the gaps: cheap, Swift-only

The TTS hands us 24 kHz mono f32 PCM per sentence. An energy scan finds
the gaps in microseconds:

- 10–20 ms RMS windows over the sentence buffer.
- A gap is a run of windows below a threshold relative to the
  sentence's own RMS, lasting at least ~40–60 ms.
- Runs in `prepareUtterance` on `synthQueue`, where the PCM is born.
- `trimSilence` in Talk.swift is the precedent (same idea, edges only)
  and a starting point for threshold style.

Honest caveat: energy dips are acoustic pauses, NOT word boundaries.
TTS coarticulates — "the dragon flew" is often one continuous blob; the
reliable dips are commas, clause edges, breath points, and some word
edges. That is fine for the UX: promise "natural-boundary pause", not
literally "word-boundary". Some chunks will span 2–4 words.

Escalation path if dips prove too coarse: the Kitten synthesis core has
a duration-prediction stage, so the C side knows how many samples each
phoneme got. Exporting per-word sample offsets from `tts_speak` would
be exact and free of analysis — but it is a `tts/` API surface change,
which we prefer to avoid until proven necessary.

### Playback mechanics: two shapes

(a) Instant pause, boundary resume. Keep `player.pause()` as-is; on
resume, rewind to the last dip before the pause point and re-schedule
the buffer from there. Needs `playerTime(forNodeTime:)` position math,
which is quirky around pause/stop (stale reads after pause, garbage
after stop), plus sub-range re-scheduling.

(b) Chunked scheduling — RECOMMENDED. Split the sentence PCM at the
dips and schedule the chunks back-to-back (pre-queued contiguous
buffers play gapless on AVAudioPlayerNode). Pause = set a flag; each
chunk's completion callback checks it and calls `player.pause()` there,
so the pause lands exactly on a boundary ~0–400 ms after "stop".
Resume = `player.play()` — continues from the next chunk, no position
math, no rewind artifacts. Maps 1:1 onto existing machinery: the
per-sentence semaphore becomes "signaled by the last chunk"; the barge
path (`player.stop()` + `playbackSem` signal) is unchanged;
`holdWhilePaused` keeps gating between sentences.

Risk concentration for (b) is exactly one place: the semaphore/barge
interplay when a sentence is N chunks instead of 1 — the same class of
subtlety as the re-arm wiring. Bounded: ~40 lines scanner, ~30–50 lines
in `speakSentence`. Needs a device listen, not just typecheck.

### Resume with context, not from a cold word

Field request: on resume after a pause, do not pick up at the exact next
word — back up ~3 words (to the nearest earlier dip) so the listener
re-enters the sentence with context; if the current sentence is short,
replay it from its start. With chunked scheduling this is "resume from
chunk index current-1 (or 0 for a short sentence)" — the chunk list and
the completed-chunk index already exist in that design; re-scheduling a
chunk's buffer is the only new mechanics.

### Free bonus: chunk-synced karaoke

Once chunks exist with sample offsets, the caption can advance per
voiced chunk instead of one linear animation guessed from total
duration. That also fixes the residual mid-sentence desync (caption
keeps scrolling while paused): with chunked playback, pausing freezes
the caption automatically. Two standing UX papercuts, one mechanism.

### Execution order (when we go)

1. Scanner experiment in `tmp/` (same CLI style as `tmp/senttest.swift`):
   synthesize a few real sentences, dump dip positions, eyeball whether
   they land where a narrator would pause. Decide thresholds on data.
2. Chunked `speakSentence` with boundary-pause behind the existing
   pause flags. Device listen on both platforms.
3. Optional: chunk-synced captions.
4. Only if dips are too coarse: per-word offsets from the C duration
   predictor (tts.h API change).

## Feature 2: mid-speech attention gating (two binary analyzers)

### Goal

While the frog speaks, detect that the child is talking, pause at a
natural word boundary (Feature 1), collect the full utterance, and
decide what to do with it — without the failure mode the old tier-2
analyzer had (it answered questions instead of routing them).

### The flow

1. VAD fires mid-frog-speech: the child is talking.
2. Pause playback at the next word/dip boundary (Feature 1 mechanics).
3. Collect the complete utterance (words and sounds) from the
   recognizer.
4. GATE 1 — attention: prompt the analyzer with one question, "Does
   this user voice input need attention from the model?" Output is
   exactly Yes or No. No -> resume the spoken word, nothing else
   happens.
5. GATE 2 — kind (only on Yes): "Is it a question that interrupts the
   speech, or a comment that feeds the spoken story?" Output is exactly
   Question or Comment. NO rewording, NO text massaging — the gates
   never touch the child's words (the lesson from the old analyzer).
6. Question -> finish speaking the current sentence, rewind the LLM to
   the end of the last VOICED sentence (the existing spokenMark +
   brain.rewind(to:) barge machinery, used gracefully instead of
   abruptly), then prompt with the child's question verbatim.
7. Comment -> feed the LLM "This is a comment: <child's words>. Please
   continue." and let the story carry on. The wrapper is NEVER shown in
   the transcript — same show-vs-speak split as Utterance.text vs
   .spoken, applied to the LLM input side: logUser shows the raw words,
   deltaForTurn gets the wrapped form.

### Why binary gates fix the old analyzer

The old analyzer failed by GENERATING — asked for a cleaned TEXT, it
helpfully answered the question. The gates emit one token from a closed
set (Yes|No, Question|Comment): nothing to hallucinate, tiny
max_tokens, parse is a prefix match with a safe default. Default on any
ambiguity is the non-action: No (resume), Comment (do not interrupt).
A wrong No costs a repeat; a wrong interrupt costs the story.

### Interruption taxonomy after this lands

- Control phrases (stop / pause / keep going, plus voice tuning:
  slower / faster / louder / softer with their phrase synonyms): tier-0
  phrase table on PARTIAL results, fastest path, runs BEFORE everything
  above. Must keep absolute priority. Tuning commands restart the
  sentence being voiced (re-synthesized when speed changed) so the
  change is heard immediately; comparatives adjust, imperatives halt
  ("quiet"/"shush" remain pause words; "too quiet" raises the volume).
- Everything else heard mid-speech: VAD -> boundary pause -> gate 1 ->
  (gate 2) -> resume | soft-barge question | comment feed.
- Hard barge (current bargeNow) remains for explicit cases.

### Open questions for the CLI experiments

- Latency budget: gate cost = utterance prefill + ~1 decode token.
  Feels ~0.3–0.8 s on the macOS 3B. The phone 1B needs measuring; the
  old analyzer's ~50 s few-shot prefill killed it on 3GB devices, but
  these prompts are far smaller and the extra KV ctx can be tiny.
  Whether the gates can run on memoryTight devices at all is an open
  measurement, not an assumption.
- Few-shot size vs accuracy per gate, per model (1B vs 3B).
- Does gate 1 need the conversation state (idle vs speaking), or is
  the utterance alone enough?
- Non-word sounds: the recognizer yields no text for laughter/coughs —
  VAD will have fired, transcript is empty -> default No, resume.

## Feature 3: capability-probed speech stack (never #available)

iPhonchik (3GB) runs the latest iOS yet the modern stack is gated off
its hardware class: SpeechTranscriber's asset subscription is refused
(SFSpeechErrorDomain Code 1 even after reserve), and SpeechDetector /
SpeechAnalyzer wiring may fail similarly. An `if #available(...)` gate
cannot see any of this — the OS version is fine, the hardware tier is
not. Probe at init and fall back on FAILURE, exactly like the existing
SpeechTranscriber -> DictationTranscriber chain in prepareTranscriber.

Fallback ladder per capability:

- Transcription: SpeechTranscriber -> DictationTranscriber (DONE,
  shipping) -> legacy SFSpeechRecognizer only if some device ever fails
  both (none seen yet; keep as a named option, not built code).
- Voice activity: SpeechDetector (SDK-confirmed: a SpeechModule that
  joins the same SpeechAnalyzer; sensitivity low|medium|high; own
  results stream) -> our own energy gate on the mic tap when it fails
  to attach or report.

The energy-gate fallback is not a consolation prize. On iOS, VPIO
cancels the frog's own output from the mic (proven: the opening line
never reaches the recognizer), so during frog speech ANY sustained mic
energy is, to first order, the child — a windowed RMS gate on the tap
buffers (same math as the Feature 1 scanner, streaming) may be more
dependable than the framework on exactly the devices the framework
abandons. macOS is the hard case for an energy gate: no cancellation,
the mic hears the frog, so energy alone cannot distinguish — there the
SpeechDetector path (or transcriber partials, as today) carries it.

## Execution order (whole doc)

1. VAD.md discussion settles (this round).
2. CLI experiments for the two gates, BEFORE app wiring: rnd/cli has
   the harness precedent (intent-cli.c + intent-scenarios*.txt +
   INTENT.md). New scenario files with kid-realistic utterances —
   backchannels (wow, haha, uh-huh), comments (i like the dragon,
   that's scary), questions (why is the sky blue, what's a cave) —
   measured for accuracy AND latency on both 1B and 3B.
3. Feature 1 scanner experiment in tmp/ (dip positions on real
   synthesized sentences).
4. Feature 1 chunked playback; device listen.
5. Feature 2 wiring behind the gates, smallest viable: gate 1 only
   (Yes -> hard barge as today; No -> resume) before the
   question/comment refinement. LANDED: App/Gates.swift (round-1 v2
   prompt verbatim, gate1ctx disk-cached) consulted from routeAnalyze
   for state == .speaking only; No now lets the story keep going
   instead of hard-barging. Off when `gates` is nil (init failure).
   FIELD LESSON (first device run): the gate must ride its own
   brainQueue, NOT turnQueue — runTurn holds turnQueue until the last
   sentence is PLAYED, and the capacity-2 SentenceQueue backpressure
   kept generate in-flight for the whole story, so a mid-story
   "Who was Terry?" sat queued for minutes. Fix: the sentence queue no
   longer backpressures (a turn is max_tokens-capped anyway), so the
   decode burst finishes in seconds and frees the shared backend, and
   brainQueue serializes only raw compute (turn generate, gate decode,
   reprime). Worst-case gate wait is the tail of the decode burst.
6. Feature 3 SpeechDetector probe + energy-gate fallback as Feature 2's
   VAD source.

## Experiment log

### Round 1 — gate-cli (2026-06-05)

Harness: `rnd/cli/gate-cli.c` + `rnd/cli/gate-scenarios.txt` (20 child
interruptions: backchannel, comments, questions, deliberate borderlines).
Build via `rnd/cli/build.sh`; run:

    ./rnd/cli/build/gate-cli <model.gguf> rnd/cli/build/default.metallib \
        rnd/cli/gate-scenarios.txt

Setup mirrors app runtime: the frog persona + a generated dinosaur story
sit on the main KV (the pause mark plays spokenMark); each gate lives on
its own 1024-token `llm_ctx`, primed once (gate 1: 279 tokens, gate 2:
202) and rewound per case — so per-call timing excludes priming, which
in-app is loaded from the disk cache like the old analyzerctx was.
Gates decode at temp 0 / top_k 1; the story uses the app's sampling with
a pinned seed. Transcripts: `tmp/gate-{3b,1b}-v2.txt` (scratch, rerun to
regenerate).

Numbers (M-series Mac, Metal; v2 prompts):

    model  gate1 acc  gate2 acc  gate1/call  gate2/call
    3B     16/20      5/9        ~310 ms     ~340 ms
    1B     15/20      6/9        ~178 ms     ~214 ms

#### What held up

- THE MECHANISM IS SOLID. 100% parse on both gates, both models, every
  case: exactly one closed-set word, deterministic. The old analyzer's
  failure mode (answering instead of routing) is structurally gone.
- THE 1B IS VIABLE. Near-3B accuracy on binary gating at half the
  latency. Decode is 1-2 tokens; the cost is the ~30-40 token prefill
  of the utterance. Scaled by the phone-1B speeds from app logs
  (~75 tps prefill), a gate call on the 3GB phone is ~0.4-0.5 s; both
  gates worst-case ≈ 1 s. Priming is 481 tokens total across both
  gates, disk-cacheable via llm_ctx_state_save exactly like the old
  analyzer ctx.
- Few-shot moves the boundary: v1 -> v2 (+4 shots on gate 1) fixed the
  bare "yes"/"okay" false-positives on the 3B.

#### What did not

- GATE 2'S BOUNDARY IS MODEL-DEPENDENT: the 3B leans Question (calls
  shared-feeling comments Questions -> would interrupt the story); the
  1B leans Comment (calls some questions Comments -> story continues,
  the safe direction by design). A cascade of two binary gates also
  compounds errors. NEXT: try ONE merged 3-way gate
  (Ignore | Question | Comment) — one boundary, one call, half the
  latency; the asymmetric defaults still apply (parse failure ->
  Ignore).
- WRAPPER A ("This is a comment: X. Please continue.") DERAILS BOTH
  MODELS: the 3B abandons the story and lectures about the comment
  topic (emoji included, despite the persona); the 1B restarts a brand
  new story. WRAPPER B ("The child listening says: X. Reply to the
  child with one short happy sentence, then continue the story from
  where it stopped.") produces exactly the wanted behavior on the 3B —
  "Oh, I like froggy! That's so funny!" then seamlessly back into the
  cave scene. On the 1B, B acknowledges but re-tells rather than
  continues (continuation quality is the 1B's weak link, not the
  wrapper). ADOPT THE B SHAPE — the child's words stay verbatim inside
  the scaffold, so the no-massaging rule holds.
- VERBATIM QUESTIONS BREAK PERSONA MID-STORY: both models answered
  "why is the sky blue" with Rayleigh scattering and wavelengths —
  encyclopedia voice, not frog-for-a-child, despite the system prompt
  (which holds fine at idle). Deep story context dilutes the persona.
  NEXT: a B-style question scaffold ("The child asks: X. Answer for a
  young child in one or two simple sentences, then continue the
  story.") — question verbatim inside.
- Expectation notes from the borderlines: "what happens next" -> both
  models said No (resume) — arguably the RIGHT UX, since the answer is
  the continuing story; reclassify in round 2. "i like froggy",
  "that is a little scary", "i have a dog at home too" stayed
  stubbornly split across models; richer feeling/share few-shots are
  the round-2 lever.

#### Field notes — gate 1 on device (macOS, 2026-06-05)

The wired gate behaves as designed: "Who was Jimmy?" -> Yes -> barge in
~330 ms total; the ASR garble "who was gmail" -> No (story uninterrupted);
backchannel still dies at tier 1. New problem class found: SPOKEN
CORRECTIONS ARE SYSTEMATICALLY DROPPED, which makes the frog insist on a
misheard character name. The chain:

- The root: ASR mishears the TTS'd name from the child's lips
  ("Timmy" -> "Jimmy"/"Gmail"), and the brain then invents the wrong
  character instead of mapping to its own story.
- "Timmy, not Jimmy." -> three words, none in contentWords -> tier-1
  backchannel -> ignored.
- "No, in your story, who is Timmy?" -> swallowed by the macOS echo
  guard's 50% word-set rule (it quotes story words and is not a prefix,
  so the strip path cannot save it) — the log shows the asr line with no
  route line at all.

Fixes applied (cheap, this round): "not" added to contentWords so
"X not Y" corrections reach the router; a correction few-shot added to
gate 1 ("his name is timmy not jimmy" -> Yes); a name-tolerance +
accept-corrections paragraph added to the frog system prompt (sounds-like
names mean the story character).

Proposed for round 2, NOT applied (risk: the frog's own spoken story
questions would echo through and self-barge): exempt question-shaped
utterances (who/what/why/how/...) from the echo guard's 50% word-set
rule, keeping the exact-substring rejection.

### Round 2 — merged gate + question scaffold (2026-06-05)

Same harness, gate 3 (merged Ignore|Question|Comment) added alongside the
cascade; "what happens next" reclassified to No/Ignore; wrapper A
retired; the question effect got the B-style scaffold. Transcripts:
`tmp/gate-{3b,1b}-r2.txt`.

    model  gate1     gate2  gate3(merged)  per call
    3B     17/20     5/9    13/20          ~310 ms
    1B     16/20     6/9    13/20          ~175-210 ms

- THE MERGED GATE LOSES, decisively. One 3-way prompt degrades the
  boundary on both models: the 3B collapses Ignore into Comment (every
  backchannel becomes a Comment -> would feed "mhm" into the story);
  the 1B sprays Question and once echoed the instruction text itself.
  The cascade's first gate alone (17/20, 16/20) beats the merged gate's
  attention boundary. KEEP THE CASCADE; the latency saving is not worth
  the boundary loss.
- THE B-STYLE QUESTION SCAFFOLD FIXES THE PERSONA DRIFT on the 3B:
  "why is the sky blue" mid-story now gets "the Earth's atmosphere
  scatters the sunlight... a big, bright blue ball" (no Rayleigh, no
  wavelengths) and then RETURNS TO THE STORY on its own ("Now, let me
  continue from where I stopped: Dino..."). Minor leak: the meta phrase
  "let me continue from where I stopped" is voiced; a polish candidate,
  not a blocker. ADOPT for the app's soft-barge question path.
- Gate 1 improved with the round-1.5 additions: 17/20 (3B), 16/20 (1B).
  Remaining misses are the stubborn borderlines (i like froggy,
  feelings, shares) — gate 2's boundary, not gate 1's.

#### Round 2 candidates

1. Merged 3-way gate (Ignore | Question | Comment), same harness.
2. B-style question scaffold; judge persona retention.
3. Richer few-shot for feelings and share-comments; reclassify
   "what happens next".
4. Same runs on the phone itself (CLI numbers are Mac-scaled).
5. Maybe: hand gate 1 the last story sentence as context — does
   story-relevance change the attention boundary?

### Feature 1 scanner experiment (2026-06-05)

`rnd/cli/dips-cli.c` (standalone build line in its header) synthesizes
real sentences and scans 20 ms mean-|x| windows against a relative
threshold (25% of the sentence's own mean), keeping dips >= 50 ms.
On three representative sentences (3.9 s / 4.25 s / 2.6 s):

- 4-9 usable dips per sentence; interior boundaries land at commas and
  word-group edges every ~0.3-1.4 s. Worst observed gap between
  boundaries: ~1.4 s — so a boundary-pause lands within ~a second of
  "stop" in the typical case, matching the narrator feel we want.
- Every sentence has ~0.5 s lead-in and ~0.3 s tail silence (trimSilence
  already handles edges in the app; the scanner must skip the first and
  last dip or chunk 0 would be pure silence).
- The relative threshold held across loud and quiet sentences (the
  question's mean was 25% lower; dips still segmented cleanly).

VERDICT: the energy scanner is good enough for chunked playback — no
duration-predictor export from the C core needed for v1. Next: chunk
`speakSentence` at these dips (execution-order step 4).

## Later candidates for this doc

- Endpointing: use mic energy to detect "child finished talking" faster
  than the recognizer's finalization on the DictationTranscriber path.
- Volume ducking on overlap instead of (or before) pausing: lower the
  frog while the child talks, full pause only when gate 1 says Yes.
