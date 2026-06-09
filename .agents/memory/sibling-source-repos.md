---
name: sibling source repos (TTS upstream, AEC reference)
description: ../kittens.cpu is upstream of the C TTS engine (now reorganized to this repo's shape, engine in tts/); ../duplex.dialog.swift is the working macOS AEC reference (AVSpeechSynthesizer + VP input engine).
type: reference
---

- `../kittens.cpu` (/Users/leo/github.com/leok7v/kittens.cpu): upstream of our
  `tts/src/` C engine. Since its 2026-06-04 reorg (commit e117ff5) it mirrors
  this repo's shape: engine at `tts/src/{kittens.c,tensor.c}` with the header
  at `tts/include/tts/kittens.h`, and it vendors our shared core/trace/gguf
  infra (f104391), so files port as whole-file copies. The ONLY local deltas
  to re-apply after a copy: kittens.c line 4 `#include "tts/kittens.h"` ->
  `#include "kittens.h"` (our header lives at tts/src/kittens.h), and the
  KITTENS_TESTS smoke default path `Resources/nano/kitten_full.gguf` ->
  `Resources/kittens.gguf`. Ported this way for the 2026-06 memory chain
  (commit 06a7bd1 here: synth peak 627 -> 240 MB, bit-exact). The fp16-carry
  toggle (`kittens_set_carry_fp16`) defaults to 0 = fp32; the app leaves it
  there. A/B gate: build the harness recipe from `rnd/cli/tts-speed.c`'s
  header comment, dump PCM for two voices, md5-compare old vs new.
  `../tts.cpu` is NOT present.
- `../duplex.dialog.swift` (/Users/leo/github.com/leok7v/duplex.dialog.swift):
  `speech/STTS.swift` is a WORKING macOS duplex AEC reference - a VP input
  engine (input only) + AVSpeechSynthesizer output (system route, so it IS
  VP-referenced). See [[macos-echo-cancellation]].

**How to apply:** for TTS engine perf/memory work, check `../kittens.cpu` for
new upstream commits, copy `tts/src/kittens.c`, `tts/src/tensor.c`, and
`tts/include/tts/kittens.h` (-> our `tts/src/kittens.h`) wholesale, re-apply
the two deltas above, then md5 A/B before committing. These are machine-local
siblings of this repo, not submodules.
