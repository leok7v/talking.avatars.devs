// tts.h -- high-level TTS facade over the pure-C KittenTTS backend.
//
// Wraps kittens.c (synth core), phonemizer.c (text -> IPA) and the
// kitten_symbols.h IPA->id table into a single "text in, 24 kHz f32
// PCM out" surface. Resources are passed in as file paths (the app
// bundles them and hands back Bundle.main paths through bridge.h) --
// there is no #embed here, unlike the tts.cli driver this is derived
// from.
//
// Lifecycle:
//   tts_t * t = tts_create(gguf, voices, rules, list);
//   uint64_t n; float * pcm = tts_speak(t, "Hello.", "Kiki", 1.0f, &n);
//   // ... play pcm (n samples, 24 kHz mono f32) ...
//   tts_free(pcm);
//   tts_destroy(t);
//
// Thread-unsafe per instance (the synth core is single-threaded);
// serialise calls or use one tts_t per thread.

#pragma once
#ifndef TTS_H
#define TTS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tts tts_t;

// Load model + voices + phonemizer data from the given file paths.
// Returns NULL on failure.
tts_t * tts_create(const char * gguf_path,
                   const char * voices_path,
                   const char * rules_path,
                   const char * list_path);

void tts_destroy(tts_t * t);

// Synthesize `text` (split into paragraphs on '\n', sentences on
// . ! ?) with the named voice ("Kiki" or "expr-voice-5-f", etc.).
// `speed` is a rate multiplier (1.0 = normal); the per-voice speed
// prior is applied internally. Returns a malloc'd buffer of *n_out
// f32 samples at 24 kHz mono (free with tts_free), or NULL on error /
// unknown voice / empty text.
float * tts_speak(tts_t * t, const char * text, const char * voice,
                  float speed, uint64_t * n_out);

void tts_free(float * pcm);

// Sample rate of the buffers tts_speak returns.
int tts_sample_rate(void);

#ifdef __cplusplus
}
#endif

#endif // TTS_H
