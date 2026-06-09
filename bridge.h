// bridge.h -- Swift bridging header for Dino.
//
// Exposes the in-process C engines + the shared trace ring to Swift:
//   - tts.h: KittenTTS (pure C + Accelerate, CPU only) -- text -> PCM
//   - llm.h: BitNet ternary engine (Falcon-E-3B) -- conversational,
//            barge-in aware; the frog's downloadable brain
//   - avatar.h: skinned-glTF character renderer (metal-cpp) for the
//     animated 3D avatar; GLB path + CAMetalLayer come from Swift
//   - trace/trace.h: the leveled ring both C and Swift log into; the
//     Debug overlay reads it back via trace_head/trace_at.
//   - App/Dino/dino.h: skinned glTF dino renderer (metal-cpp) behind
//     the demo overlay panel.
//
// Engines are driven with bundle / sandbox file paths handed in from
// SwiftUI (no #embed).

#ifndef BRIDGE_H
#define BRIDGE_H

#include "tts/tts.h"
#include "llm/llm.h"
#include "avatar/avatar.h"
#include "trace/trace.h"
#include "App/Dino/dino.h"

// Non-variadic entry for Swift (Swift cannot call C variadic functions):
// pushes `msg` verbatim into the same ring as the C `trace(...)` macro.
// `file`/`func` must have static lifetime — the ring stores the pointers,
// not copies — so Swift passes StaticString.utf8Start (#fileID/#function).
static inline void trace_emit(enum trace_level level, const char * file,
                              int32_t line, const char * func,
                              const char * msg) {
    _trace_(level, file, line, func, "%s", msg);
}

#endif /* BRIDGE_H */
