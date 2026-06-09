// AVX1 i2s GEMV. Sandy/Ivy Bridge target. AVX1 has 256-bit fp ops
// but no 256-bit integer ops and no FMA. The earlier float-path
// version of this kernel accumulated 16 ternary*activation products
// in fp32 lanes; cumulative rounding diverged from the AVX2 int32
// path enough to flip the argmax on low-entropy boundaries (observed
// on mb-air-2012 / MSVC / 2026-05-22: "A bird in a tree" loop where
// AVX2 produced a real haiku). Widening to fp64 was insufficient.
//
// Current shape: int8 weights times int8 activations into int32
// accumulators via SSE4.1 _mm_sign_epi8 + _mm_maddubs_epi16 +
// _mm_madd_epi16 (the 128-bit analogue of the AVX2 helper
// bn_avx2_dpbusd). This matches AVX2's accumulator precision
// exactly: no per-step rounding, single int32-to-fp32 conversion at
// the end. The kernel now consumes BnI2SCtx (int8 x_q) instead of
// BnI2SFloatCtx.

#include "bn_quant_types.h"
#include <immintrin.h>

// Signed*signed byte dot product accumulate, SSE/SSSE3 version.
// Mirrors bn_avx2_dpbusd in simd_helpers.h but in 128-bit lanes.
static inline __m128i bn_sse_dpbssd(__m128i acc, __m128i w, __m128i a) {
    __m128i abs_w  = _mm_sign_epi8(w, w);     // |w|, treats 0x80 as negative
    __m128i adj_a  = _mm_sign_epi8(a, w);     // a with sign of w
    __m128i prod16 = _mm_maddubs_epi16(abs_w, adj_a); // u8*s8 -> 8 s16 pairs
    return _mm_add_epi32(acc,
        _mm_madd_epi16(prod16, _mm_set1_epi16(1))); // 4 s32 lanes
}

void bn_quant_i2s_avx1_range(void * ctx, int row_start, int row_end) {
    BnI2SCtx *      c          = (BnI2SCtx *)ctx;
    int             cols       = c->W->cols;
    int             row_bytes  = cols / 4;
    const uint8_t * base       = (const uint8_t *)c->W->data;
    float           comb_scale = c->combined_scale;
    const int8_t *  x_q        = c->x_q;
    const __m128i   mask3      = _mm_set1_epi8(3);
    // PSHUFB-based in-register LUT matching scalar's imap[4]
    // = {-1, 0, 1, 0}. Index 3 maps to 0; see src/simd/i2s_avx1.c
    // commit history and BUGS.md 4.1 for the rationale.
    const __m128i   imap_vec   = _mm_setr_epi8(-1, 0, 1, 0,
                                               0, 0, 0, 0,
                                               0, 0, 0, 0,
                                               0, 0, 0, 0);
    for (int row = row_start; row < row_end; row++) {
        const uint8_t * rd = base + (size_t)row * row_bytes;
        int done = 0;
        __m128i accA = _mm_setzero_si128();
        __m128i accB = _mm_setzero_si128();
        __m128i accC = _mm_setzero_si128();
        __m128i accD = _mm_setzero_si128();
        while (done < cols) {
            for (int h = 0; h < 2; h++) {
                __m128i raw = _mm_loadu_si128((const __m128i *)(rd + h * 16));
                const int8_t * xp = x_q + done + h * 16;
                __m128i t0 = _mm_shuffle_epi8(imap_vec, _mm_and_si128(_mm_srli_epi16(raw, 6), mask3));
                __m128i t1 = _mm_shuffle_epi8(imap_vec, _mm_and_si128(_mm_srli_epi16(raw, 4), mask3));
                __m128i t2 = _mm_shuffle_epi8(imap_vec, _mm_and_si128(_mm_srli_epi16(raw, 2), mask3));
                __m128i t3 = _mm_shuffle_epi8(imap_vec, _mm_and_si128(raw, mask3));
                __m128i x0 = _mm_loadu_si128((const __m128i *)(xp +  0));
                __m128i x1 = _mm_loadu_si128((const __m128i *)(xp + 32));
                __m128i x2 = _mm_loadu_si128((const __m128i *)(xp + 64));
                __m128i x3 = _mm_loadu_si128((const __m128i *)(xp + 96));
                accA = bn_sse_dpbssd(accA, t0, x0);
                accB = bn_sse_dpbssd(accB, t1, x1);
                accC = bn_sse_dpbssd(accC, t2, x2);
                accD = bn_sse_dpbssd(accD, t3, x3);
            }
            rd   += 32;
            done += 128;
        }
        __m128i sum4 = _mm_add_epi32(_mm_add_epi32(accA, accB),
                                     _mm_add_epi32(accC, accD));
        // Horizontal sum of 4 int32 lanes.
        __m128i s32 = _mm_add_epi32(sum4, _mm_shuffle_epi32(sum4, 0x4E)); // lane swap
        s32 = _mm_add_epi32(s32, _mm_shuffle_epi32(s32, 0xB1));            // pair swap
        int32_t total = _mm_cvtsi128_si32(s32);
        c->out[row] = (float)total * comb_scale;
    }
}
