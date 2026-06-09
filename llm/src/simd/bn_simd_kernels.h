// Pure-C kernel surface called by vendor/backend_simd.c per-pipe adapters.
// One function per bn_pipe_id; each is a scalar reference today. Per-ISA
// (NEON / NEON+SDOT / AVX2) tiers land in Phase 3 behind compile-time
// #ifdef selection — same function names, faster bodies.

#ifndef BN_SIMD_KERNELS_H
#define BN_SIMD_KERNELS_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdint.h>

// ---------- activation ----------
void bn_simd_activation(float * out, const float * in,
                        uint32_t n, uint32_t act_type);

// ---------- attention ----------
// window_size = 0 means 'no sliding window' (full causal mask only, the
// BitNet/Falcon-E path). When > 0, keys whose absolute position is more
// than (window_size - 1) tokens behind the query are also masked out;
// used by Gemma 3 (sliding_window = 512).
void bn_simd_attn_scores(float * scores, const float * Q, const float * K,
                         uint32_t N, uint32_t S,
                         uint32_t num_heads, uint32_t num_kv_heads,
                         uint32_t head_dim, uint32_t window_size,
                         float scale);

void bn_simd_attn_v(float * out, const float * attn, const float * V,
                    uint32_t N, uint32_t S,
                    uint32_t num_heads, uint32_t num_kv_heads,
                    uint32_t head_dim);

// ---------- elementwise ----------
void bn_simd_elementwise(float * out, const float * a, const float * b,
                         uint32_t n, uint32_t op);   // 0=add, 1=mul

// ---------- embedding ----------
// embed_table is packed F16 pairs stored in uint32 (little-endian, MSL
// `as_type<half2>`-compatible layout). token_ids is uint32.
// `scale` is a post-gather multiplier (1.0 for BitNet/Qwen/Falcon-E,
// sqrt(hidden) on Gemma 3 — applied here in fp32 instead of folded into
// the f16 dequant at upload to avoid fp16 saturation of large entries).
void bn_simd_embedding(float * out, const uint32_t * token_ids,
                       const uint32_t * embed_table,
                       uint32_t N, uint32_t D, uint32_t V,
                       float scale);

// ---------- f32 matmul (LM head) ----------
// hidden is f32, embed is packed F16 pairs in uint32. output is f32.
void bn_simd_f32_matmul(float * out, const float * hidden,
                        const uint32_t * embed,
                        uint32_t N, uint32_t V, uint32_t D);

// ---------- quantize (f32 row -> int32 [-127,127] + per-row scale) ----------
// Output buffer is int32 to mirror Metal's `device int *` layout that
// ternary_gemv/gemm consumes downstream.
void bn_simd_quantize(int32_t * out, float * scales,
                      const float * in, uint32_t N, uint32_t D);

// ---------- rmsnorm ----------
void bn_simd_rmsnorm(float * out, const float * in, const float * weight,
                     uint32_t N, uint32_t D, float eps);

// ---------- rope ----------
// neox = 0 -> rotate consecutive pairs (x[2d], x[2d+1]); the shape Falcon-E
// was previously verified against. neox = 1 -> rotate split-half pairs
// (x[d], x[d + head_dim/2]); the shape Gemma 3 / Qwen 3 / llama.cpp's BitNet
// implementation use. Selection lives in p_rope.neox.
void bn_simd_rope(float * out, const float * in,
                  uint32_t N, uint32_t num_heads, uint32_t head_dim,
                  uint32_t pos_offset, float theta_base, uint32_t neox);

// ---------- softmax ----------
void bn_simd_softmax(float * out, const float * in,
                     uint32_t N, uint32_t D);

// ---------- split ----------
void bn_simd_split(float * dst, const float * src,
                   uint32_t N, uint32_t src_stride,
                   uint32_t src_offset, uint32_t dst_size);

// ---------- ternary gemv (n==1 token, packed weights × int8 activations) ----
// weights:    uint32[M * K_packed]   each u32 holds 16 ternary weights
// input:      int32[K]               quantized activations (Metal int* layout)
// scales:     float[M]               per-row weight scale
// input_scale: float                  per-row activation scale (here a scalar)
// output:     float[M]
void bn_simd_ternary_gemv(float * out,
                          const uint32_t * weights,
                          const int32_t * input,
                          const float * scales,
                          float input_scale,
                          uint32_t M, uint32_t K, uint32_t K_packed);

// ---------- ternary gemm (multi-token packed-ternary × int8) ----
// input:        int32[N * K]           column-major: token j's k'th value is input[j*K + k]
// input_scales: float[N]               per-token scale
// output:       float[N * M]           column-major: token j's row m is output[j*M + m]
void bn_simd_ternary_gemm(float * out,
                          const uint32_t * weights,
                          const int32_t * input,
                          const float * scales,
                          const float * input_scales,
                          uint32_t M, uint32_t N, uint32_t K, uint32_t K_packed);

// ---------- Q8_0 input quantization (per 32-block) ----------
// Quantize K fp32 inputs to K int8 values + (K/32) fp16 per-block scales.
// Layout exactly matches llama.cpp's block_q8_0 (fp16 d || int8 qs[32])
// element-by-element so the Q4_0_Q8_0 gemv below can read x_qs/x_d directly
// and reproduce llama.cpp's `ggml_vec_dot_q4_0_q8_0_generic` bit-for-bit.
//
//   d = absmax(block) / 127  (stored as fp16 in x_d[b])
//   qs[j] = roundf(x[j] / d) clamped to [-127, 127] (signed int8)
//
// Pre:  K % 32 == 0; x has K floats; x_qs has K bytes; x_d has K/32 uint16.
void bn_simd_quantize_q8_0(int8_t * x_qs, uint16_t * x_d,
                           const float * x, uint32_t K);

// ---------- Q8_K input quantization (per 256-block) ----------
// Quantize K fp32 inputs to K int8 values + (K/256) fp16 per-block scales.
// Matches the relevant slice of llama.cpp's block_q8_K (d || qs[256] || ...);
// the optional 16-element bsums field used by Q4_K/Q6_K isn't needed for
// the TQ2_0_Q8_K dot product, so we elide it. The TQ2_0 gemv below reads
// only x_qs and x_d.
//
//   d = absmax(block) / 127  (stored as fp16 in x_d[b])
//   qs[j] = roundf(x[j] / d) clamped to [-128, 127]
//
// Pre:  K % 256 == 0; x has K floats; x_qs has K bytes; x_d has K/256 uint16.
void bn_simd_quantize_q8_K(int8_t * x_qs, uint16_t * x_d,
                           const float * x, uint32_t K);

// ---------- TQ2_0 gemv ----------
// Canonical GGML TQ2_0 layout: each 256-element block is 66 bytes —
//   uint8_t qs[64]; ggml_fp16_t d;
// Within a block, bytes are split into two 32-byte halves covering 128
// elements each. In half h (h in {0,1}), byte m (m in [0,32)) carries
// FOUR trits packed two bits per pair:
//   bit-pair 0 (bits 0..1) -> element (h*128 + 0*32 + m)
//   bit-pair 1 (bits 2..3) -> element (h*128 + 1*32 + m)
//   bit-pair 2 (bits 4..5) -> element (h*128 + 2*32 + m)
//   bit-pair 3 (bits 6..7) -> element (h*128 + 3*32 + m)
// A 2-bit code c is dequantized to the trit c - 1, giving {-1, 0, 1, 2};
// the value 2 never occurs in well-formed GGUFs but the kernel still
// handles it linearly (treats it as the integer 2) — same as bitnet.c
// reference.
//
// Pre:  K % 256 == 0; weights points at M*(K/256)*66 bytes; x_qs has K
//       int8 elements; x_d has K/256 fp16-bit scales (uint16); out has M
//       floats; tensor_scale is finite.
// Post: for r in [0, M):
//   out[r] = tensor_scale * sum_{b=0..K/256-1}
//                          (sumi(r,b) * d_w(r,b) * d_x(b))
//   where d_w = f16->f32(weights[block .. block+65]), d_x = f16->f32(x_d[b])
//   sumi(r,b) = sum_{e=0..255} trit(r,b,e) * x_qs[b*256+e]
//
// This is bit-for-bit equivalent to llama.cpp's `ggml_vec_dot_tq2_0_q8_K`
// once the input is quantized via bn_simd_quantize_q8_K.
void bn_simd_tq2_gemv(float * out,
                      const uint8_t * weights,
                      const int8_t * x_qs,
                      const uint16_t * x_d,
                      float tensor_scale,
                      uint32_t M, uint32_t K);

// ---------- Q4_0 gemv ----------
// Canonical GGML Q4_0 layout: each 32-element block is 18 bytes —
//   ggml_fp16_t d;  uint8_t qs[16];
// d is little-endian fp16 at bytes 0..1; qs[16] starts at byte 2.
// Within qs, byte i (i in [0,16)) packs two 4-bit nibbles:
//   low nibble  (qs[i] & 0xF)  -> element i
//   high nibble (qs[i] >> 4)   -> element i + 16
// A 4-bit code c is dequantized to the signed value c - 8, so the
// represented range is [-8, +7].
//
// Pre:  K % 32 == 0; weights points at M*(K/32)*18 bytes; x_qs has K int8
//       elements; x_d has K/32 fp16-bit scales (uint16); out has M floats.
// Post: for r in [0, M):
//   out[r] = sum_{b=0..K/32-1} d_w(r,b) * d_x(b) *
//            sum_{e=0..31} (q_w(r,b,e) - 8) * x_qs[b*32 + e]
//   where d_w = f16->f32(weights[block .. block+1]), d_x = f16->f32(x_d[b])
//
// This is bit-for-bit equivalent to llama.cpp's `ggml_vec_dot_q4_0_q8_0`
// once the input is quantized via bn_simd_quantize_q8_0.
void bn_simd_q4_gemv(float * out,
                     const uint8_t * weights,
                     const int8_t * x_qs,
                     const uint16_t * x_d,
                     uint32_t M, uint32_t K);

#ifdef __cplusplus
}
#endif
#endif // BN_SIMD_KERNELS_H
