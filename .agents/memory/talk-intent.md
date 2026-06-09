---
name: Talk.swift speech-stack design intent
description: The layered speech stack around the Talk conductor - who owns what, the hook seam, and the load-bearing audio/STT invariants that survive only as long as nobody "simplifies" them.
type: project
---

## What it is

Talk.swift is the conversation conductor: flags, 3-tier routing
(IntentRouter -> Gates -> ablated Analyzer), the turn loop
(generate -> SentenceQueue -> speakSentences), brain lifecycle, hints,
transcript/status/caption publishing. It contains ZERO platform
conditionals and ZERO direct audio-API calls; everything platform or
audio reaches it through the organs below.

## Architecture (deps point down only)

- Talk.swift (conductor) ->
- Listener.swift (mic tap, analyzer arming, per-engine re-arm; emits
  trimmed (text, isFinal) via async onText) and Playback.swift (player
  node, blocking speak, interrupt, prompt, buffer conversion) ->
- TranscriberKit.swift (STT engine pick + asset install; see
  [[stt-engine-by-device]]) ->
- leaves: AudioTopology-{macOS,iOS}.swift (engines, session,
  interruption, duck, VP diagnostics), EchoGuard-{macOS,iOS}.swift,
  VolumeMonitor-{macOS,iOS}.swift, SpeechText.swift, Script.swift,
  SentenceQueue.swift, Voice.swift.

Per-platform pairs share one surface and are selected per SDK by
config/platform.xcconfig (EXCLUDED_SOURCE_FILE_NAMES) - the headless
gate compiles per-platform file sets ([[swift-gate-and-lsp]]).

Upward signals exist ONLY as hooks wired in Talk.init: listener
micGate/isActive/onRearm/onText/onMono; audio duckBusy/onDuck/
onInterruptionEnded; audio.wireVolumeMonitor. Do NOT add a back-pointer
from an organ to Talk.

## Load-bearing invariants

- VP cannot be enabled on a running engine (-10849, input reads 0 Hz):
  startListening stops the engine, flips VP, listen() restarts it.
- Order in listen(): installTap (parks the stream) -> input engine
  prepare+start -> audio.startOutput() -> listener.attach (consumes the
  parked stream). Re-ordering breaks recognition silently.
- Each STT engine re-arms from exactly ONE place: speech off its results
  loop ending, dictation off analyzeSequence's return. Re-arming speech
  off start()'s return spins ~200ms forever; driving dictation with
  start(inputSequence:) leaves it deaf.
- ALL tts.synth calls go through synthQueue (tts_t is single-threaded;
  concurrent synth crashed in scratch memory).
- runTurn holds turnQueue until the last sentence PLAYED; gate-1 decodes
  therefore go through brainQueue, never turnQueue.
- SentenceQueue capacity must exceed one turn's sentence count or a
  blocked feed starves mid-speech gating.
- Playback.attach() re-connects on every call: a VP flip changes the
  mixer format and a stale-format player plays into nothing.
- A barge rewinds the KV to the spoken mark; a replay (speed/volume
  nudge, resume) touches neither KV nor queue.
- micGate drops tap input while injecting or user-paused; a voice
  "stop" (storyPaused) keeps the mic live so "keep going" is heard.
- The start prompt needs only the TTS and is spoken BEFORE the brain
  loads (ensureTTS / ensureBrain split).

## What it is NOT

- Not a place for #if os(): platform truth lives in the leaf pairs.
  App/ has ZERO gates anywhere (UI chrome included: Platform-{macOS,iOS},
  App-{macOS,iOS}, DebugGate-{macOS,iOS}); keep it that way.
- Not single-engine on macOS: see [[macos-echo-cancellation]] (-10875).
- Not using the tier-2 Analyzer: ablated (analyzerEnabled = false),
  kept for a smarter brain later.
