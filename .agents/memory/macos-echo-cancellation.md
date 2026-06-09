---
name: macOS echo cancellation constraints (VPIO / two-engine / word guard)
description: Why Dino uses two audio engines + a word-overlap echo guard on macOS. VPIO references only its own engine's output; single-engine VP crashes -10875 on asymmetric mic/speaker; AVSpeechSynthesizer is VP-cancelled, AVAudioPlayer is not.
type: project
---

macOS voice processing (`setVoiceProcessingEnabled` = VPIO) cancels only
audio rendered through its OWN engine's output element. Dino plays
Kitten TTS through a separate output engine on macOS, so VP never sees the
frog -> the mic transcribes the frog (echo).

Putting the player on the single VP `audioEngine` throws -10875
(kAudioUnitErr_FailedInitialization) at output-node init when mic and speaker
are asymmetric (this Mac: mic=48000/9ch, spk=48000/2ch -> the VP aggregate
cannot form). So single-engine VP is NOT viable on macOS here; the app uses
TWO engines (`AudioTopology-macOS.swift`) + a word-overlap echo guard
(`EchoGuard-macOS.swift`: rolling ~80-word bot transcript, 12s window,
leading-run strip; control phrases of 1-3 words are exempt so
stop/keep-going still work, with `selfEcho` catching the frog's own
short commands).

iOS uses one shared engine, so VP echo cancellation works there natively.

Measured via the `tmp/aec` harness (gitignored scratch): AVSpeechSynthesizer
output IS VP-cancelled; AVAudioPlayer output is NOT (and is flaky).
`AVAudioSession.setPrefersEchoCancelledInput` is iOS 18.2+/Mac Catalyst only,
not native macOS.

**Why:** multi-session investigation of the macOS "frog hears itself and
re-tells" bug. The two-engine split was the original author's correct
workaround for -10875, not a mistake.

**How to apply:** do NOT try to single-engine the macOS audio for AEC; keep
the word guard. For true macOS AEC the only path is a raw CoreAudio VPIO
render unit (big rewrite) - prototype in `tmp/aec` first. The working AEC
reference is [[sibling-source-repos]] (duplex.dialog STTS.swift).
