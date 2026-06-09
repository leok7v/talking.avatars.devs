// Per-pipeline uniform structs. Each matches the [[buffer(params_binding)]]
// setBytes payload the host puts inline at dispatch time and the corresponding
// `constant T&` declaration in bn.metal. Shared between llm.c (which builds
// jobs) and the SIMD backend (which unpacks them in per-pipe adapters).

#ifndef BN_PIPE_PARAMS_H
#define BN_PIPE_PARAMS_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

struct p_rmsnorm   { uint32_t N, D; float eps; };
struct p_quantize  { uint32_t N, D; };
struct p_gemv      { uint32_t M, K, K_packed; };
struct p_gemm      { uint32_t M, N, K, K_packed; };
struct p_activate  { uint32_t N, act_type; };          // 0=ReLU^2, 1=SiLU
struct p_elemwise  { uint32_t N, op; };                // 0=add, 1=mul
// neox = 1 selects NEOX-style pair layout (x[d], x[d + head_dim/2]) — the
// shape llama.cpp uses for LLM_ARCH_GEMMA3 / QWEN3 / BITNET. neox = 0 keeps
// the consecutive-pair (NORM) shape we've used for Falcon-E so far. Per-arch
// gating lives in bn_config.rope_neox.
struct p_rope      { uint32_t N, num_heads, head_dim, pos_offset, neox; float theta; };
// p_score: window_size = 0 means 'no sliding window' (full causal mask
// only, matches BitNet/Falcon-E). > 0 enables Gemma 3's local-attention
// mask: any key whose distance to the absolute query position exceeds
// (window_size - 1) is masked out in addition to the causal mask.
struct p_score     { uint32_t N, S, num_heads, num_kv_heads, head_dim;
                     uint32_t window_size; float scale; };
struct p_attn_v    { uint32_t N, S, num_heads, num_kv_heads, head_dim; };
struct p_softmax   { uint32_t N, D; };
// Embedding lookup. `scale` is a post-gather multiplier (1.0 except on
// archs that scale the hidden state right after the embed lookup, like
// Gemma 3's `inpL *= sqrt(hidden)`).
struct p_embed     { uint32_t N, D, V; float scale; };
struct p_f32_mm    { uint32_t N, V, D; };
struct p_split     { uint32_t N, src_stride, src_offset, dst_size; };

// TQ2_0 gemv (n==1 token). Weights carry per-block fp16 scales in-band, so
// no separate scales binding is needed. K must be a multiple of 256
// (one TQ2_0 block = 256 elements); the engine asserts this at dispatch
// time. tensor_scale is an extra multiplier applied to every row of out;
// for canonical GGUF TQ2_0 it is 1.0, but the field is kept exposed so
// future arch tweaks (e.g. Gemma's RMSNorm 1+w fold) can ride this surface.
struct p_tq2_gemv  { uint32_t M, K; float tensor_scale; };

// Q4_0 gemv (n==1 token). Same in-band-scales contract as TQ2_0; per-block
// fp16 d sits at the head of each 18-byte block. K must be a multiple of
// 32. No tensor_scale field because canonical Q4_0 has no per-tensor
// multiplier — every Q4_0 tensor in the target GGUFs uses d alone.
struct p_q4_gemv   { uint32_t M, K; };

// Input-row block quantizers. K is per-token row width; n_tokens is the
// number of rows to quantize (the dispatch grid handles the n axis on
// Metal). Block size derives from the pipe id: Q8_0 = 32-element blocks,
// Q8_K = 256-element blocks. Output layout: x_qs[t*K + j] is the i8
// quantization of x[t*K + j]; x_d[t*n_blocks + b] is the fp16 d for the
// b'th block of token t.
struct p_quant_blk { uint32_t K, n_tokens; };

#ifdef __cplusplus
}
#endif
#endif // BN_PIPE_PARAMS_H
