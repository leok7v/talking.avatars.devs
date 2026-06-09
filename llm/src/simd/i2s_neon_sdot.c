#include "bn_quant_types.h"
#include <arm_neon.h>

void bn_quant_i2s_neon_sdot_range(void *ctx, int row_start, int row_end) {
    BnI2SCtx *c = (BnI2SCtx *)ctx;
    int row_bytes = c->W->cols / 4;
    const uint8_t *base = (const uint8_t *)c->W->data;
    float combined_scale = c->combined_scale;
    int cols = c->W->cols;
    const int8_t *x_q = c->x_q;

    for (int row = row_start; row < row_end; row++) {
        const uint8_t *rd = base + (size_t)row * row_bytes;
        int done = 0;

        int32x4_t iaccA = vdupq_n_s32(0), iaccB = vdupq_n_s32(0);
        int32x4_t iaccC = vdupq_n_s32(0), iaccD = vdupq_n_s32(0);
        // vqtbl1q_s8-based in-register LUT matching scalar's imap[4] =
        // {-1, 0, 1, 0}. See i2s_avx1.c for the empirical rationale
        // (Falcon-E-3B has zero `3` codes; this is defensive convergence
        // with scalar semantics). vdotq_s32's int8×int8 contract is
        // unchanged — t0..t3 now contain only {-1, 0, 1} instead of
        // {-1, 0, 1, 2}.
        const int8_t imap_init[16] = {
            -1, 0, 1, 0, 0, 0, 0, 0,
             0, 0, 0, 0, 0, 0, 0, 0 };
        const int8x16_t imap_vec = vld1q_s8(imap_init);
        const uint8x16_t mask3 = vdupq_n_u8(3);

        const uint8_t *rd_end = rd + row_bytes;
        while (done < cols) {
            if (rd + 64 < rd_end) __builtin_prefetch(rd + 64, 0, 0);
            {
                uint8x16_t raw = vld1q_u8(rd);
                const int8_t *xp = x_q + done;
                int8x16_t t0 = vqtbl1q_s8(imap_vec, vshrq_n_u8(raw, 6));
                int8x16_t t1 = vqtbl1q_s8(imap_vec, vandq_u8(vshrq_n_u8(raw, 4), mask3));
                int8x16_t t2 = vqtbl1q_s8(imap_vec, vandq_u8(vshrq_n_u8(raw, 2), mask3));
                int8x16_t t3 = vqtbl1q_s8(imap_vec, vandq_u8(raw, mask3));
                iaccA = vdotq_s32(iaccA, t0, vld1q_s8(xp));
                iaccB = vdotq_s32(iaccB, t1, vld1q_s8(xp + 32));
                iaccC = vdotq_s32(iaccC, t2, vld1q_s8(xp + 64));
                iaccD = vdotq_s32(iaccD, t3, vld1q_s8(xp + 96));
            }
            {
                uint8x16_t raw = vld1q_u8(rd + 16);
                const int8_t *xp = x_q + done + 16;
                int8x16_t t0 = vqtbl1q_s8(imap_vec, vshrq_n_u8(raw, 6));
                int8x16_t t1 = vqtbl1q_s8(imap_vec, vandq_u8(vshrq_n_u8(raw, 4), mask3));
                int8x16_t t2 = vqtbl1q_s8(imap_vec, vandq_u8(vshrq_n_u8(raw, 2), mask3));
                int8x16_t t3 = vqtbl1q_s8(imap_vec, vandq_u8(raw, mask3));
                iaccA = vdotq_s32(iaccA, t0, vld1q_s8(xp));
                iaccB = vdotq_s32(iaccB, t1, vld1q_s8(xp + 32));
                iaccC = vdotq_s32(iaccC, t2, vld1q_s8(xp + 64));
                iaccD = vdotq_s32(iaccD, t3, vld1q_s8(xp + 96));
            }
            rd += 32;
            done += 128;
        }

        int32x4_t sum4 = vaddq_s32(vaddq_s32(iaccA, iaccB), vaddq_s32(iaccC, iaccD));
        int32_t total = vaddvq_s32(sum4);
        c->out[row] = (float)total * combined_scale;
    }
}
