---
name: STT engine pick by device (SpeechTranscriber vs DictationTranscriber)
description: One STT path, two engines - SpeechTranscriber (Apple-Intelligence HW) preferred, DictationTranscriber universal fallback. The hardware truths and SDK gotchas that are NOT derivable from the code; architecture lives in talk-intent.
type: project
---

Engine pick is `App/TranscriberKit.swift`; driving and re-arm are
`App/Listener.swift`; layering and invariants in [[talk-intent]].

## Hardware truths (the WHY of the fallback)

- Locale support alone is NOT capability: on a non-Apple-Intelligence
  device `SpeechTranscriber.supportedLocale(equivalentTo: en-US)` can
  return NON-nil, yet `downloadAndInstall()` then throws
  SFSpeechErrorDomain Code 1 ("is not subscribed to transcription.en").
  Each engine's install sits in its OWN do/catch so the throw falls
  through to the dictation branch instead of aborting the fallback.
- `AssetInventory.reserve(locale:)` returns false on the 3GB iPhone and
  does not rescue SpeechTranscriber there; it is kept as a cheap attempt
  that unlocks the better engine on AI hardware (reserve=true).
- DictationTranscriber MUST be created with
  `preset: .progressiveShortDictation` - hand-rolled empty options leave
  it deaf on a live stream. Proven config:
  `../duplex.dialog.swift/speech/STTS.swift`.
- Driver difference (cost a "deaf on iPhone" bug, then a "macOS re-arm
  spin"): speech -> `a.start(inputSequence:)` RETURNS PROMPTLY, re-arm
  ONLY off its results loop ending; dictation -> `a.analyzeSequence()`
  BLOCKS until the session self-completes, re-arm ONLY off that return.
  Wrong pairing = a deaf engine or a ~200ms re-arm spin; re-arming from
  both places double-arms.

## SDK gotchas (Speech.framework swiftinterface, macOS/iOS 26)

- `.text` is declared on EACH concrete Result type, NOT on the shared
  SpeechModuleResult protocol -> two typed `for try await` loops;
  `.isFinal` is a protocol extension (shared).
- DictationTranscriber has NO 4-arg init - use the 5-arg one and pass
  `contentHints: []`; `.volatileResults` exists on both engines'
  ReportingOption enums.
- `AssetInventory.assetInstallationRequest(supporting:)` is shared by
  both engines, but the installed-locale pre-check is type-specific and
  REQUIRED - an unconditional install request throws on iOS.
- Benign-but-noisy: right after listening starts on iOS the log shows
  `audio config change: input running=false` (VP enable + player on the
  shared engine reconfigure the route); the observer restarts the engine
  and this is NOT a deafness cause.

**Why:** the SpeechTranscriber switch (commit 56af3bd) fixed the
dictation self-completion wedge on macOS but broke startup on the old
iPhone - hardware gating, not assets. The fallback restores listening
there without giving up the better engine where it exists. Echo guard
and duck platform split: [[macos-echo-cancellation]] and the
EchoGuard-/AudioTopology- pairs.
