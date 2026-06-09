// Public C API of the pure-C / cblas KittenTTS backend.
//
// kittens_create -> kittens_synthesize per chunk -> kittens_audio_free
// -> kittens_destroy. Thread-unsafe: one ctx per thread, or lock outside.
// BLAS is Accelerate on Apple, OpenBLAS / BLIS elsewhere.

#pragma once
#ifndef KITTENS_H
#define KITTENS_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct kittens_ctx;

// Loads the GGUF model and inference state. NULL on failure;
// kittens_last_error(NULL) carries the message.

struct kittens_ctx * kittens_create(const char * gguf_path);

void kittens_destroy(struct kittens_ctx * ctx);

struct kittens_audio {
    float *   samples;     // [1]
    uint64_t  n_samples;
};
// [1] 24 kHz mono f32 PCM, library-owned: release via kittens_audio_free.
//     NULL only on error (see kittens_last_error).

// phonemes: n_phonemes int32 phoneme ids, caller-owned.
// style256: 256 floats, [0:128] acoustic + [128:256] prosodic.
// speed:    rate multiplier, 1.0 = normal.

struct kittens_audio kittens_synthesize(struct kittens_ctx * ctx,
                                        const int32_t * phonemes,
                                        int             n_phonemes,
                                        const float *   style256,
                                        float           speed);

void kittens_audio_free(struct kittens_audio a);

// Message for the ctx, or for global init failures when ctx is NULL.
// Valid until the next kittens_* call on the same ctx.

const char * kittens_last_error(const struct kittens_ctx * ctx);

// tensor_mul_mat backend: 0 = Accelerate cblas_sgemm (default, fastest
// on Apple), 1 = portable 4x8 register-tiled C kernel. Process-global;
// caller serializes.

void kittens_set_sgemm_impl(int impl);
int  kittens_get_sgemm_impl(void);

// Activation-carry precision: 0 = fp32 (default, bit-exact), 1 = fp16
// inter-stage carries, 2 = fp16 also inside the HiFi-GAN blocks. fp16
// trims the synthesis RSS transient at ~50 dB SNR vs fp32. Process-
// global; set before synthesize.

void kittens_set_carry_fp16(int mode);
int  kittens_get_carry_fp16(void);

// phys_footprint is what iOS jetsam counts (wired + dirty + compressed).
// The peak is sampled at every arena slab mmap, so it holds the
// intra-synthesize high-water mark even after arena_reset has freed the
// slabs; reset_peak rebases it to the current footprint.

uint64_t kittens_current_phys_footprint(void);
uint64_t kittens_peak_phys_footprint(void);
void     kittens_reset_peak_phys_footprint(void);

#ifdef __cplusplus
}
#endif

#endif
