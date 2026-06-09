# Talking Frog 🐸

A tiny, on-device voice companion for **iOS and macOS**. Tap the frog and
talk — it listens continuously, thinks with an in-process LLM, and talks
back in the **Kiki** voice. Full-duplex: you can cut the frog off
mid-sentence and it picks up your new turn.

Speech recognition and text-to-speech run locally. The "brain" (a ~1 GB
ternary LLM) is **not bundled** — on first run the frog tells you it has
forgotten its brain and offers to fetch it from the network (tap the
magic wand or just say "yes").

## The engines, in-process

| Stage | Engine | Source |
|-------|--------|--------|
| **Speech → text** | Apple `SpeechAnalyzer` / `DictationTranscriber`, continuous, with Voice-Processing acoustic echo cancellation | `App/{Listener,TranscriberKit}.swift` |
| **Text → reply** | **Falcon-E-3B** (ternary I2_S) on a self-contained C engine, Metal on macOS / NEON-SIMD on iOS | `llm/` + `App/{LLM,Brain,ModelStore}.swift` |
| **Text → speech** | **KittenTTS** nano (pure C + Accelerate, CPU) | `tts/` + `App/TTS.swift` |
| **Model files** | one shared GGUF v3 reader (functor-based: zero-copy or per-tensor region mmap) | `gguf/gguf_reader.c` |

- TTS model: **KittenML** — <https://huggingface.co/KittenML> (bundled as `Resources/kittens.gguf`).
- Brain: **Falcon-E-3B** — <https://huggingface.co/leok7v/Falcon-E-3B> (downloaded on demand by `ModelStore`).

`bridge.h` exposes the two small C facades (`tts/tts.h`, `llm/llm.h`) to Swift.

## How a turn works

```
mic ─(VP echo-cancel)→ SpeechAnalyzer ─final utterance→ Brain.addUser
                                                            │
   ┌──────────────── generation loop (background thread) ───┘
   │  stream tokens → buffer a sentence → KittenTTS(Kiki) → AVAudioPlayerNode
   │  └─ block until that sentence finishes playing, THEN pull the next token
   └─ barge-in: speech heard mid-turn aborts generation + playback;
      the partial reply is committed, your new utterance becomes the next turn
```

- **Always listening** — the transcriber never stops, even while the frog
  thinks and talks. Voice Processing echo-cancels the frog's own voice so
  barge-in works on both platforms (a word-overlap guard is the backup).
- **One sentence at a time** — generation is paced by playback (a semaphore in
  `Playback.speak` blocks the speaking thread until the current sentence
  has been played), so the frog never runs ahead of its own voice.
- **Two audio engines on macOS** — Voice Processing needs the input engine to
  stay output-free, so the Kitten player runs on a separate output engine;
  iOS shares one engine.

## Build

The whole stack is in-tree C / C++ / Swift — **no external frameworks** to
fetch (the Falcon-E engine is self-contained; there is no llama.cpp
dependency). Open `Dino.xcodeproj` in Xcode 26+ and run, or:

```bash
xcodebuild -project Dino.xcodeproj -scheme Dino \
  -configuration Debug -destination 'platform=macOS' build
```

Requires iOS 26 / macOS 26 (for `SpeechAnalyzer`). On first run, grant the
microphone and speech-recognition prompts; the dictation model downloads
once, and the frog offers to download its Falcon-E brain. The bundled
`*.gguf` / `*.safetensors` weights are stored via **Git LFS**.

## Layout

```
App/        Swift, layered; deps point down only, and per-platform truth
            lives in Name-{macOS,iOS}.swift pairs compiled per SDK
            (config/platform.xcconfig) — zero #if os() anywhere in App/.
            Conductor: Talk.swift (flags, 3-tier routing, turn loop).
            Speech: Listener.swift (tap, analyzer, re-arm), Playback.swift
            (player, blocking speak), TranscriberKit.swift (engine pick),
            AudioTopology-{macOS,iOS} (engines, session, duck),
            EchoGuard-{macOS,iOS}, VolumeMonitor-{macOS,iOS},
            SpeechText.swift, SentenceQueue.swift, Script.swift.
            Brain: Brain.swift, LLM.swift, Gates.swift, Analyzer.swift,
            ModelStore.swift (download), TTS.swift, Voice.swift.
            UI: App-{macOS,iOS} (@main), ContentView.swift,
            Platform-{macOS,iOS} (chrome forks), Settings.swift,
            HintManager.swift, DebugOverlay/DebugState,
            DebugGate-{macOS,iOS}, EULA.swift.
tts/        KittenTTS engine (C + Accelerate): include/tts/tts.h,
            src/{tts,kittens,phonemizer,tensor}.c, src/kitten*.h
llm/        Falcon-E ternary engine (C + Metal): include/llm/llm.h,
            src/{llm.c, bn.metal, backend_*.c, sampler.c, tokenizer.c,
            shim.h, simd/}
gguf/       gguf_reader.c — shared GGUF v3 reader (#include'd by tts + llm)
vendor/     metal-cpp (Apple headers), mtl.{h,cc}
Resources/  kittens.gguf, voices.safetensors, en_list, en_rules, config.json
bridge.h    Swift bridging header (tts/tts.h + llm/llm.h)
```

## Notes

- TTS is **CPU-only** (Accelerate cblas); the brain uses **Metal** (macOS)
  or **NEON SIMD** (iOS).
- Unity-build pieces are `#include`d into one TU and excluded from direct
  compilation: `gguf_reader.c` (into `kittens.c` and `llm.c`), `tensor.c`,
  the `simd/` kernels, and `utils.c`.
- Voices besides Kiki are available (`Hugo, Luna, Leo, Bella, …`); change the
  `voice:` argument in `TTS.synth`.
- macOS is a single-window app: closing the window quits.
