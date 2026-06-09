// Scalar reference implementations of every bn_pipe_id kernel.
// One-to-one ports of the Metal kernels in src/bn.metal. These are the
// Phase-2 baseline — correctness only, no SIMD. Phase 3 swaps the hot
// ones (ternary_gemv/gemm, rmsnorm, attn, softmax) for borrowed
// NEON / NEON+SDOT / AVX2 kernels behind compile-time #ifdef selection;
// the cold ones (rope, embedding, split, elementwise, quantize, f32_matmul)
// stay scalar and rely on the compiler to autovec them.

#include "bn_simd_kernels.h"
#include <math.h>
#include <string.h>

// ===========================================================================
// F16 <-> F32 (matches Metal `as_type<half2>` / `float2(...)` round-trip).
// Each packed uint32 in the embedding/lm_head tables holds two IEEE-754
// binary16 values: low 16 bits = pair.x, high 16 bits = pair.y.
// ===========================================================================

static inline float f16_to_f32(uint16_t h) {
    uint32_t sign = (uint32_t)(h & 0x8000u) << 16;
    uint32_t exp  = (h >> 10) & 0x1Fu;
    uint32_t mant = h & 0x3FFu;
    uint32_t out;
    if (exp == 0u && mant == 0u) {
        out = sign;
    } else if (exp == 0x1Fu) {
        out = sign | (0xFFu << 23) | (mant << 13);
    } else if (exp != 0u) {
        out = sign | ((exp + 112u) << 23) | (mant << 13);
    } else {
        // subnormal -> normalize. Flush-to-zero matches the F16 weight
        // upload path in llm.c (bn_f16_to_f32).
        out = sign;
    }
    float f;
    memcpy(&f, &out, sizeof f);
    return f;
}

static inline float embed_lookup(const uint32_t * table, uint32_t flat) {
    uint32_t packed = table[flat >> 1];
    uint16_t bits = (flat & 1u) ? (uint16_t)(packed >> 16) : (uint16_t)(packed & 0xFFFFu);
    return f16_to_f32(bits);
}

// ===========================================================================
// activation — ReLU^2 or SiLU
// ===========================================================================

void bn_simd_activation(float * out, const float * in,
                        uint32_t n, uint32_t act_type) {
    if (act_type == 0u) {
        // ReLU^2
        for (uint32_t i = 0; i < n; i++) {
            float x = in[i];
            float r = x > 0.0f ? x : 0.0f;
            out[i] = r * r;
        }
    } else if (act_type == 1u) {
        // SiLU / Swish
        for (uint32_t i = 0; i < n; i++) {
            float x = in[i];
            out[i] = x / (1.0f + expf(-x));
        }
    } else {
        // GELU, tanh approximation. Matches Gemma 3's reference shape.
        for (uint32_t i = 0; i < n; i++) {
            float x = in[i];
            float x3 = x * x * x;
            float inner = 0.7978845608028654f * (x + 0.044715f * x3);
            out[i] = 0.5f * x * (1.0f + tanhf(inner));
        }
    }
}

// ===========================================================================
// attn_scores — Q @ K^T scaled + causal mask
//   Q[q_pos, head, d], K[k_pos, kv_head, d]  -> scores[head, q_pos, k_pos]
//   kv_head = head / (num_heads / num_kv_heads)
//   causal: mask when k_pos > q_pos + (S - N)
// ===========================================================================

void bn_simd_attn_scores(float * scores, const float * Q, const float * K,
                         uint32_t N, uint32_t S,
                         uint32_t num_heads, uint32_t num_kv_heads,
                         uint32_t head_dim, uint32_t window_size,
                         float scale) {
    uint32_t heads_per_kv = num_heads / num_kv_heads;
    for (uint32_t head = 0; head < num_heads; head++) {
        uint32_t kv_head = head / heads_per_kv;
        for (uint32_t q_pos = 0; q_pos < N; q_pos++) {
            uint32_t q_abs = q_pos + (S - N);
            for (uint32_t k_pos = 0; k_pos < S; k_pos++) {
                const float * qp = Q + (q_pos * num_heads    + head)    * head_dim;
                const float * kp = K + (k_pos * num_kv_heads + kv_head) * head_dim;
                float dot = 0.0f;
                for (uint32_t d = 0; d < head_dim; d++) dot += qp[d] * kp[d];
                int causal_mask  = (k_pos > q_abs);
                int outside_mask = (window_size > 0u)
                                && (k_pos + window_size <= q_abs);
                float v = (causal_mask || outside_mask)
                        ? -3.402823e+38f : (dot * scale);
                scores[(head * N + q_pos) * S + k_pos] = v;
            }
        }
    }
}

// ===========================================================================
// attn_v — softmax_weights @ V
//   attn[head, q_pos, s], V[s, kv_head, d]  -> out[q_pos, head, d]
// ===========================================================================

void bn_simd_attn_v(float * out, const float * attn, const float * V,
                    uint32_t N, uint32_t S,
                    uint32_t num_heads, uint32_t num_kv_heads,
                    uint32_t head_dim) {
    uint32_t heads_per_kv = num_heads / num_kv_heads;
    for (uint32_t q_pos = 0; q_pos < N; q_pos++) {
        for (uint32_t head = 0; head < num_heads; head++) {
            uint32_t kv_head = head / heads_per_kv;
            for (uint32_t d = 0; d < head_dim; d++) {
                float sum = 0.0f;
                for (uint32_t s = 0; s < S; s++) {
                    float a = attn[(head * N + q_pos) * S + s];
                    float v = V[(s * num_kv_heads + kv_head) * head_dim + d];
                    sum += a * v;
                }
                out[(q_pos * num_heads + head) * head_dim + d] = sum;
            }
        }
    }
}

// ===========================================================================
// elementwise — op 0=add, op 1=mul
// ===========================================================================

void bn_simd_elementwise(float * out, const float * a, const float * b,
                         uint32_t n, uint32_t op) {
    if (op == 0u) {
        for (uint32_t i = 0; i < n; i++) out[i] = a[i] + b[i];
    } else {
        for (uint32_t i = 0; i < n; i++) out[i] = a[i] * b[i];
    }
}

// ===========================================================================
// embedding — table lookup, F16-packed → F32
// ===========================================================================

void bn_simd_embedding(float * out, const uint32_t * token_ids,
                       const uint32_t * embed_table,
                       uint32_t N, uint32_t D, uint32_t V,
                       float scale) {
    for (uint32_t t = 0; t < N; t++) {
        uint32_t id = token_ids[t];
        float * dst = out + t * D;
        if (id < V) {
            uint32_t base = id * D;
            for (uint32_t d = 0; d < D; d++) {
                dst[d] = embed_lookup(embed_table, base + d) * scale;
            }
        } else {
            memset(dst, 0, sizeof(float) * D);
        }
    }
}

// ===========================================================================
// f32_matmul — out[n*V + v] = sum_d hidden[n*D+d] * f16(embed[v*D+d])
// ===========================================================================

void bn_simd_f32_matmul(float * out, const float * hidden,
                        const uint32_t * embed,
                        uint32_t N, uint32_t V, uint32_t D) {
    for (uint32_t n = 0; n < N; n++) {
        const float * h = hidden + n * D;
        for (uint32_t v = 0; v < V; v++) {
            uint32_t base = v * D;
            float acc = 0.0f;
            for (uint32_t d = 0; d < D; d++) {
                acc += h[d] * embed_lookup(embed, base + d);
            }
            out[n * V + v] = acc;
        }
    }
}

// ===========================================================================
// quantize — per-row absmax -> int32 in [-127,127] + scale
// ===========================================================================

void bn_simd_quantize(int32_t * out, float * scales,
                      const float * in, uint32_t N, uint32_t D) {
    for (uint32_t r = 0; r < N; r++) {
        const float * row = in + r * D;
        int32_t      * o  = out + r * D;
        float absmax = 0.0f;
        for (uint32_t i = 0; i < D; i++) {
            float a = row[i] < 0.0f ? -row[i] : row[i];
            if (a > absmax) absmax = a;
        }
        scales[r] = (absmax == 0.0f) ? 1.0f : (absmax / 127.0f);
        float inv_scale = (absmax == 0.0f) ? 0.0f : (127.0f / absmax);
        for (uint32_t i = 0; i < D; i++) {
            float v = row[i] * inv_scale;
            int32_t q = (int32_t)(v >= 0.0f ? v + 0.5f : v - 0.5f);
            if (q >  127) q =  127;
            if (q < -127) q = -127;
            o[i] = q;
        }
    }
}

// ===========================================================================
// rmsnorm — per-row 1/sqrt(mean(x^2) + eps), scaled by weight
// ===========================================================================

void bn_simd_rmsnorm(float * out, const float * in, const float * weight,
                     uint32_t N, uint32_t D, float eps) {
    for (uint32_t r = 0; r < N; r++) {
        const float * row = in + r * D;
        float * o = out + r * D;
        float ss = 0.0f;
        for (uint32_t i = 0; i < D; i++) ss += row[i] * row[i];
        float rms = 1.0f / sqrtf(ss / (float)D + eps);
        for (uint32_t i = 0; i < D; i++) {
            o[i] = row[i] * rms * weight[i];
        }
    }
}

// ===========================================================================
// rope — per-pair rotation. Iterates the (token, head, dim_pair) cube the
// same way the Metal kernel does, so output indices match bit-for-bit.
// ===========================================================================

void bn_simd_rope(float * out, const float * in,
                  uint32_t N, uint32_t num_heads, uint32_t head_dim,
                  uint32_t pos_offset, float theta_base, uint32_t neox) {
    uint32_t half_dim = head_dim / 2u;
    // neox=1 splits the head into two halves and pairs (x[d], x[d+half]).
    // neox=0 pairs consecutive elements (x[2d], x[2d+1]). The trig schedule
    // is identical (theta depends only on dp); only the partner-index shape
    // changes — matching ggml-cpu's rotate_pairs n_offset parameter.
    for (uint32_t token = 0; token < N; token++) {
        float pos = (float)(token + pos_offset);
        for (uint32_t head = 0; head < num_heads; head++) {
            uint32_t base = (token * num_heads + head) * head_dim;
            for (uint32_t dp = 0; dp < half_dim; dp++) {
                float freq_exp  = -2.0f * (float)dp / (float)head_dim;
                float theta     = pos * powf(theta_base, freq_exp);
                float cos_theta = cosf(theta);
                float sin_theta = sinf(theta);
                uint32_t i0, i1;
                if (neox) {
                    i0 = base + dp;
                    i1 = base + dp + half_dim;
                } else {
                    i0 = base + dp * 2u;
                    i1 = i0 + 1u;
                }
                float x0 = in[i0];
                float x1 = in[i1];
                out[i0] = x0 * cos_theta - x1 * sin_theta;
                out[i1] = x0 * sin_theta + x1 * cos_theta;
            }
        }
    }
}

// ===========================================================================
// softmax — per-row, classic max-subtract-then-exp-then-normalize
// ===========================================================================

void bn_simd_softmax(float * out, const float * in,
                     uint32_t N, uint32_t D) {
    for (uint32_t r = 0; r < N; r++) {
        const float * row = in + r * D;
        float * o = out + r * D;
        float row_max = -3.402823e+38f;
        for (uint32_t i = 0; i < D; i++) if (row[i] > row_max) row_max = row[i];
        float sum = 0.0f;
        for (uint32_t i = 0; i < D; i++) {
            float e = expf(row[i] - row_max);
            o[i] = e;
            sum += e;
        }
        float inv_sum = 1.0f / sum;
        for (uint32_t i = 0; i < D; i++) o[i] *= inv_sum;
    }
}

// ===========================================================================
// split — strided slice
// ===========================================================================

void bn_simd_split(float * dst, const float * src,
                   uint32_t N, uint32_t src_stride,
                   uint32_t src_offset, uint32_t dst_size) {
    for (uint32_t t = 0; t < N; t++) {
        const float * sp = src + t * src_stride + src_offset;
        float       * dp = dst + t * dst_size;
        for (uint32_t i = 0; i < dst_size; i++) dp[i] = sp[i];
    }
}

// ternary_gemv / ternary_gemm live in src/simd/dispatch_i2s.c — the
// hot path picks NEON+SDOT / AVX2 / scalar at compile time and adapts to
// our pointer-based signature there.

// ===========================================================================
// FP32 -> FP16 bit-pattern (round-to-nearest-even, flush subnormals). Matches
// the convention `ggml_fp32_to_fp16` uses on the CPU path; the corresponding
// llm.c helper `bn_f32_to_f16_bits` follows the same rounding so quantizer
// outputs are reproducible between host and kernel code.
// ===========================================================================

static inline uint16_t f32_to_f16(float f) {
    union { float f; uint32_t u; } pun = { f };
    uint32_t u    = pun.u;
    uint32_t sign = (u >> 16) & 0x8000u;
    int32_t  exp  = (int32_t)((u >> 23) & 0xFFu) - 127 + 15;
    uint32_t mant = u & 0x7FFFFFu;
    uint16_t r;
    if (exp <= 0) {
        r = (uint16_t)sign;
    } else if (exp >= 31) {
        r = (uint16_t)(sign | 0x7C00u);
    } else {
        uint32_t round = mant + 0x1000u;
        if (round & 0x800000u) { exp += 1; round &= 0x7FFFFFu; }
        r = (uint16_t)(sign | (uint32_t)(exp << 10) | (round >> 13));
    }
    return r;
}

// ===========================================================================
// Q8_0 input quantization (per 32-block) — see bn_simd_kernels.h.
// Mirrors `quantize_row_q8_0_ref` in llama.cpp's ggml-quants.c so the pair
// (x_qs, x_d) is byte-for-byte what `ggml_vec_dot_q4_0_q8_0` expects.
// ===========================================================================

void bn_simd_quantize_q8_0(int8_t * x_qs, uint16_t * x_d,
                           const float * x, uint32_t K) {
    const uint32_t n_blocks = K / 32u;
    for (uint32_t b = 0; b < n_blocks; b++) {
        const float * xb = x + b * 32u;
        float amax = 0.0f;
        for (uint32_t j = 0; j < 32u; j++) {
            float a = xb[j] < 0.0f ? -xb[j] : xb[j];
            if (a > amax) amax = a;
        }
        float d  = amax / 127.0f;
        float id = (d > 0.0f) ? 1.0f / d : 0.0f;
        x_d[b] = f32_to_f16(d);
        int8_t * qb = x_qs + b * 32u;
        for (uint32_t j = 0; j < 32u; j++) {
            float v = xb[j] * id;
            int32_t q = (int32_t)(v >= 0.0f ? v + 0.5f : v - 0.5f);
            if (q >  127) q =  127;
            if (q < -128) q = -128;
            qb[j] = (int8_t)q;
        }
    }
}

// ===========================================================================
// Q8_K input quantization (per 256-block) — see bn_simd_kernels.h.
// Mirrors the d + qs[256] slice of llama.cpp's `quantize_row_q8_K_ref` (the
// bsums[16] tail isn't read by TQ2_0's dot product so we omit it).
// ===========================================================================

void bn_simd_quantize_q8_K(int8_t * x_qs, uint16_t * x_d,
                           const float * x, uint32_t K) {
    const uint32_t n_blocks = K / 256u;
    for (uint32_t b = 0; b < n_blocks; b++) {
        const float * xb = x + b * 256u;
        float amax = 0.0f;
        for (uint32_t j = 0; j < 256u; j++) {
            float a = xb[j] < 0.0f ? -xb[j] : xb[j];
            if (a > amax) amax = a;
        }
        float d  = amax / 127.0f;
        float id = (d > 0.0f) ? 1.0f / d : 0.0f;
        x_d[b] = f32_to_f16(d);
        int8_t * qb = x_qs + b * 256u;
        for (uint32_t j = 0; j < 256u; j++) {
            float v = xb[j] * id;
            int32_t q = (int32_t)(v >= 0.0f ? v + 0.5f : v - 0.5f);
            if (q >  127) q =  127;
            if (q < -128) q = -128;
            qb[j] = (int8_t)q;
        }
    }
}

// ===========================================================================
// TQ2_0 gemv — bit-exact port of llama.cpp's
// `ggml_vec_dot_tq2_0_q8_K_generic` (ggml-cpu/quants.c). Reads pre-quantized
// (x_qs, x_d) produced by bn_simd_quantize_q8_K. Loop nest mirrors the
// reference: outer over weight blocks, middle over the two 32-byte halves of
// qs[64], inner over 4 bit-shifts × 32 elements.
// ===========================================================================

void bn_simd_tq2_gemv(float * out,
                      const uint8_t * weights,
                      const int8_t * x_qs,
                      const uint16_t * x_d,
                      float tensor_scale,
                      uint32_t M, uint32_t K) {
    const uint32_t n_blocks  = K / 256u;
    const size_t   row_bytes = (size_t)n_blocks * 66u;
    for (uint32_t row = 0; row < M; row++) {
        const uint8_t * row_ptr = weights + (size_t)row * row_bytes;
        float row_sum = 0.0f;
        for (uint32_t b = 0; b < n_blocks; b++) {
            const uint8_t * blk = row_ptr + (size_t)b * 66u;
            uint16_t d_bits = (uint16_t)blk[64] | ((uint16_t)blk[65] << 8);
            float d_w = f16_to_f32(d_bits);
            float d_x = f16_to_f32(x_d[b]);
            const int8_t * xb = x_qs + (size_t)b * 256u;
            int32_t sumi = 0;
            for (uint32_t j = 0; j < 64u; j += 32u) {
                for (uint32_t l = 0; l < 4u; l++) {
                    for (uint32_t m = 0; m < 32u; m++) {
                        int32_t w = (int32_t)((blk[j + m] >> (l * 2u)) & 3u) - 1;
                        sumi += (int32_t)xb[j * 4u + l * 32u + m] * w;
                    }
                }
            }
            row_sum += (float)sumi * d_w * d_x;
        }
        out[row] = row_sum * tensor_scale;
    }
}

// ===========================================================================
// Q4_0 gemv — bit-exact port of llama.cpp's `ggml_vec_dot_q4_0_q8_0_generic`.
// Reads pre-quantized (x_qs, x_d) produced by bn_simd_quantize_q8_0.
// ===========================================================================

void bn_simd_q4_gemv(float * out,
                     const uint8_t * weights,
                     const int8_t * x_qs,
                     const uint16_t * x_d,
                     uint32_t M, uint32_t K) {
    const uint32_t n_blocks  = K / 32u;
    const size_t   row_bytes = (size_t)n_blocks * 18u;
    for (uint32_t row = 0; row < M; row++) {
        const uint8_t * row_ptr = weights + (size_t)row * row_bytes;
        float row_sum = 0.0f;
        for (uint32_t b = 0; b < n_blocks; b++) {
            const uint8_t * blk = row_ptr + (size_t)b * 18u;
            uint16_t d_bits = (uint16_t)blk[0] | ((uint16_t)blk[1] << 8);
            float d_w = f16_to_f32(d_bits);
            float d_x = f16_to_f32(x_d[b]);
            const int8_t * xb = x_qs + (size_t)b * 32u;
            int32_t sumi0 = 0;
            int32_t sumi1 = 0;
            for (uint32_t i = 0; i < 16u; i++) {
                uint8_t byte = blk[2u + i];
                int32_t v0 = (int32_t)(byte & 0x0Fu) - 8;
                int32_t v1 = (int32_t)(byte >> 4)    - 8;
                sumi0 += v0 * (int32_t)xb[i];
                sumi1 += v1 * (int32_t)xb[i + 16u];
            }
            row_sum += (float)(sumi0 + sumi1) * d_w * d_x;
        }
        out[row] = row_sum;
    }
}
