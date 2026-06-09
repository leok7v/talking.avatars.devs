#include "bn_quant_types.h"
#include "quant_neon_helpers.h"

void bn_quant_i2s_neon_range(void *ctx, int row_start, int row_end) {
    BnI2SFloatCtx *c = (BnI2SFloatCtx *)ctx;
    int cols = c->W->cols;
    int row_bytes = cols / 4;
    const uint8_t *base = (const uint8_t *)c->W->data;
    float scale = c->W->scale;
    const float *x = c->x;

    for (int row = row_start; row < row_end; row++) {
        const uint8_t *rd = base + (size_t)row * row_bytes;
        int done = 0;
        float32x4_t accA0 = vdupq_n_f32(0), accA1 = vdupq_n_f32(0);
        float32x4_t accA2 = vdupq_n_f32(0), accA3 = vdupq_n_f32(0);
        float32x4_t accB0 = vdupq_n_f32(0), accB1 = vdupq_n_f32(0);
        float32x4_t accB2 = vdupq_n_f32(0), accB3 = vdupq_n_f32(0);
        // vqtbl1q_s8-based in-register LUT matching scalar's imap[4] =
        // {-1, 0, 1, 0}. See i2s_avx1.c for the empirical rationale
        // (Falcon-E-3B has zero `3` codes; this is defensive convergence
        // with scalar semantics). Indices are always 0..3 here so the
        // remaining 12 entries don't matter.
        const int8_t imap_init[16] = {
            -1, 0, 1, 0, 0, 0, 0, 0,
             0, 0, 0, 0, 0, 0, 0, 0 };
        const int8x16_t imap_vec = vld1q_s8(imap_init);
        const uint8x16_t mask3 = vdupq_n_u8(3);
        const uint8_t *rd_end = rd + row_bytes;
        while (done < cols) {
            if (rd + 192 < rd_end) {
                __builtin_prefetch(rd + 128, 0, 0);
                __builtin_prefetch(rd + 192, 0, 0);
            }
            for (int h = 0; h < 2; h++) {
                uint8x16_t raw = vld1q_u8(rd + h * 16);
                const float *xp = x + done + h * 16;
                int8x16_t t0 = vqtbl1q_s8(imap_vec, vshrq_n_u8(raw, 6));
                int8x16_t t1 = vqtbl1q_s8(imap_vec, vandq_u8(vshrq_n_u8(raw, 4), mask3));
                int8x16_t t2 = vqtbl1q_s8(imap_vec, vandq_u8(vshrq_n_u8(raw, 2), mask3));
                int8x16_t t3 = vqtbl1q_s8(imap_vec, vandq_u8(raw, mask3));
                bn_neon_acc_i8x16_f32(t0, xp + 0*32, &accA0, &accA1, &accA2, &accA3);
                bn_neon_acc_i8x16_f32(t1, xp + 1*32, &accB0, &accB1, &accB2, &accB3);
                bn_neon_acc_i8x16_f32(t2, xp + 2*32, &accA0, &accA1, &accA2, &accA3);
                bn_neon_acc_i8x16_f32(t3, xp + 3*32, &accB0, &accB1, &accB2, &accB3);
            }
            rd += 32;
            done += 128;
        }
        c->out[row] = (bn_neon_reduce4(accA0, accA1, accA2, accA3) +
                    bn_neon_reduce4(accB0, accB1, accB2, accB3)) * scale;
    }
}
