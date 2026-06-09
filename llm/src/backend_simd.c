// SIMD backend — vtable instance + 13 per-pipe adapters that turn each
// bn_dispatch_job into the right kernel call. Kernels live in
// src/simd/kernels_scalar.c (Phase 2; per-ISA tiers land in Phase 3).
//
// Design: function-pointer table indexed by bn_pipe_id (instead of a 13-case
// switch). Each adapter is a single well-crafted helper — unpacks typed
// params + bindings and calls the matching bn_simd_* kernel. No #ifdef in
// the dispatch path; ISA selection happens inside the kernel files.
//
// Buffer model: bn_buf is a flat heap allocation. SHARED / PRIVATE are
// equivalent on CPU (no host/device split), so we ignore the storage hint.
// Sessions are stateless — every dispatch runs synchronously inline;
// session_blit is plain memcpy; commit_wait is a no-op.

#include "backend.h"
#include "pipe_params.h"
#include "simd/bn_simd_kernels.h"

#include <stdlib.h>
#include <string.h>

// ============================================================================
// Concrete struct definitions (opaque to callers via forward decl in backend.h)
// ============================================================================

struct bn_backend_simd {
    struct bn_backend base;        // MUST be first
};

struct bn_buf {
    void *    data;
    size_t    bytes;
    uintptr_t user_data;
};

// SIMD has no command-buffer concept; the session is a placeholder so the
// vtable shape stays uniform. Every dispatch runs synchronously.
struct bn_session {
    bn_backend * be;
};

// SIMD has no pipeline cache — kernels are linked symbols, picked at compile
// time by the bn_simd_* dispatcher. Empty struct keeps the vtable shape.
struct bn_pipes {
    int unused;
};

// ============================================================================
// Buffer / session / pipes vtable ops
// ============================================================================

static void s_destroy(bn_backend * be) {
    free(be);
}

static size_t s_max_buffer_length(bn_backend * be) {
    (void)be;
    // CPU has effectively unlimited buffer size; the pool needs *some* cap
    // to size its pow2 bucket table. 2 GB is plenty for our largest tensor
    // (Falcon-E-3B i2_s weight ~120 MB; KV cache ~few MB per layer).
    return (size_t)1 << 31;
}

static bn_pipes * s_pipes_create(bn_backend * be, const char * resource_path) {
    (void)be; (void)resource_path;
    return (bn_pipes *)calloc(1, sizeof(struct bn_pipes));
}

static void s_pipes_destroy(bn_pipes * p) {
    free(p);
}

static bn_buf * s_buf_new(bn_backend * be, size_t bytes, enum bn_storage s) {
    (void)be; (void)s;
    bn_buf * b = (bn_buf *)malloc(sizeof *b);
    b->data      = malloc(bytes ? bytes : 1);
    b->bytes     = bytes;
    b->user_data = 0;
    if (b->data) memset(b->data, 0, bytes);
    return b;
}

static bn_buf * s_buf_new_with_data(bn_backend * be, const void * src,
                                    size_t bytes, enum bn_storage s) {
    (void)be; (void)s;
    bn_buf * b = (bn_buf *)malloc(sizeof *b);
    b->data      = malloc(bytes ? bytes : 1);
    b->bytes     = bytes;
    b->user_data = 0;
    if (src && bytes) memcpy(b->data, src, bytes);
    return b;
}

static void s_buf_release(bn_buf * b) {
    if (b) {
        free(b->data);
        free(b);
    }
}

static size_t    s_buf_length        (bn_buf * b)              { return b->bytes; }
static void *    s_buf_contents      (bn_buf * b)              { return b->data; }
static void      s_buf_set_label     (bn_buf * b, const char * s) { (void)b; (void)s; }
static void      s_buf_set_user_data (bn_buf * b, uintptr_t v) { b->user_data = v; }
static uintptr_t s_buf_get_user_data (bn_buf * b)              { return b->user_data; }

static bn_session * s_session_begin(bn_backend * be, bn_pipes * pipes) {
    (void)pipes;
    bn_session * s = (bn_session *)malloc(sizeof *s);
    s->be = be;
    return s;
}

static void s_session_blit(bn_session * s,
                           bn_buf * src, size_t src_off,
                           bn_buf * dst, size_t dst_off, size_t n) {
    (void)s;
    memcpy((char *)dst->data + dst_off, (const char *)src->data + src_off, n);
}

static void s_session_commit_wait(bn_session * s) {
    free(s);
}

// ============================================================================
// Per-pipe adapters — each unpacks the job and calls one bn_simd_* kernel.
// All in the same shape: typed-param cast, bindings -> pointers, call.
// ============================================================================

// Compact pointer-cast shorthands for adapter readability.
static inline float    * F (bn_buf * b) { return (float    *)b->data; }
static inline int32_t  * I32(bn_buf * b) { return (int32_t *)b->data; }
static inline uint32_t * U32(bn_buf * b) { return (uint32_t *)b->data; }

static void k_activation(const struct bn_dispatch_job * j) {
    const struct p_activate * p = (const struct p_activate *)j->params_bytes;
    bn_simd_activation(F(j->bindings[1]), F(j->bindings[0]), p->N, p->act_type);
}

static void k_attn_scores(const struct bn_dispatch_job * j) {
    const struct p_score * p = (const struct p_score *)j->params_bytes;
    bn_simd_attn_scores(F(j->bindings[2]), F(j->bindings[0]), F(j->bindings[1]),
                        p->N, p->S, p->num_heads, p->num_kv_heads,
                        p->head_dim, p->window_size, p->scale);
}

static void k_attn_v(const struct bn_dispatch_job * j) {
    const struct p_attn_v * p = (const struct p_attn_v *)j->params_bytes;
    bn_simd_attn_v(F(j->bindings[2]), F(j->bindings[0]), F(j->bindings[1]),
                   p->N, p->S, p->num_heads, p->num_kv_heads, p->head_dim);
}

static void k_elementwise(const struct bn_dispatch_job * j) {
    const struct p_elemwise * p = (const struct p_elemwise *)j->params_bytes;
    bn_simd_elementwise(F(j->bindings[2]), F(j->bindings[0]), F(j->bindings[1]),
                        p->N, p->op);
}

static void k_embedding(const struct bn_dispatch_job * j) {
    const struct p_embed * p = (const struct p_embed *)j->params_bytes;
    bn_simd_embedding(F(j->bindings[2]), U32(j->bindings[0]), U32(j->bindings[1]),
                      p->N, p->D, p->V, p->scale);
}

static void k_f32_matmul(const struct bn_dispatch_job * j) {
    const struct p_f32_mm * p = (const struct p_f32_mm *)j->params_bytes;
    bn_simd_f32_matmul(F(j->bindings[2]), F(j->bindings[0]), U32(j->bindings[1]),
                       p->N, p->V, p->D);
}

static void k_quantize(const struct bn_dispatch_job * j) {
    const struct p_quantize * p = (const struct p_quantize *)j->params_bytes;
    bn_simd_quantize(I32(j->bindings[1]), F(j->bindings[2]), F(j->bindings[0]),
                     p->N, p->D);
}

static void k_rmsnorm(const struct bn_dispatch_job * j) {
    const struct p_rmsnorm * p = (const struct p_rmsnorm *)j->params_bytes;
    bn_simd_rmsnorm(F(j->bindings[2]), F(j->bindings[0]), F(j->bindings[1]),
                    p->N, p->D, p->eps);
}

static void k_rope(const struct bn_dispatch_job * j) {
    const struct p_rope * p = (const struct p_rope *)j->params_bytes;
    bn_simd_rope(F(j->bindings[1]), F(j->bindings[0]),
                 p->N, p->num_heads, p->head_dim, p->pos_offset, p->theta,
                 p->neox);
}

static void k_softmax(const struct bn_dispatch_job * j) {
    const struct p_softmax * p = (const struct p_softmax *)j->params_bytes;
    bn_simd_softmax(F(j->bindings[1]), F(j->bindings[0]), p->N, p->D);
}

static void k_split(const struct bn_dispatch_job * j) {
    const struct p_split * p = (const struct p_split *)j->params_bytes;
    bn_simd_split(F(j->bindings[1]), F(j->bindings[0]),
                  p->N, p->src_stride, p->src_offset, p->dst_size);
}

static void k_ternary_gemv(const struct bn_dispatch_job * j) {
    const struct p_gemv * p = (const struct p_gemv *)j->params_bytes;
    // gemv binds input_scales as a buffer holding a single float (slot 4).
    float input_scale = ((const float *)j->bindings[3]->data)[0];
    bn_simd_ternary_gemv(F(j->bindings[4]),
                         U32(j->bindings[0]),
                         I32(j->bindings[1]),
                         F(j->bindings[2]),
                         input_scale,
                         p->M, p->K, p->K_packed);
}

static void k_ternary_gemm(const struct bn_dispatch_job * j) {
    const struct p_gemm * p = (const struct p_gemm *)j->params_bytes;
    bn_simd_ternary_gemm(F(j->bindings[4]),
                         U32(j->bindings[0]),
                         I32(j->bindings[1]),
                         F(j->bindings[2]),
                         F(j->bindings[3]),
                         p->M, p->N, p->K, p->K_packed);
}

// Block-quant gemvs now take pre-quantized input. The engine schedules a
// quantize pipe (BPI_QUANT_Q8_0 / BPI_QUANT_Q8_K) right before each gemv,
// matching the Metal flow (separate kernel dispatches) and llama.cpp's
// Q4_0_Q8_0 / TQ2_0_Q8_K arithmetic exactly.
//
// Bindings:
//   0 = packed weight blob
//   1 = x_qs (int8, n_tokens * K bytes)
//   2 = x_d  (uint16/fp16-bits, n_tokens * n_blocks)
//   3 = output (fp32, n_tokens * M)
// The dispatch's gy axis still carries n_tokens; the SIMD adapter loops
// per token, the Metal kernel uses wg_id.y.

static void k_tq2_gemv(const struct bn_dispatch_job * j) {
    const struct p_tq2_gemv * p = (const struct p_tq2_gemv *)j->params_bytes;
    uint32_t n_tokens = j->gy ? j->gy : 1u;
    const uint8_t  * w   = (const uint8_t  *)j->bindings[0]->data;
    const int8_t   * xq  = (const int8_t   *)j->bindings[1]->data;
    const uint16_t * xd  = (const uint16_t *)j->bindings[2]->data;
    float          * out = F(j->bindings[3]);
    uint32_t n_blocks = p->K / 256u;
    for (uint32_t t = 0; t < n_tokens; t++) {
        bn_simd_tq2_gemv(out + (size_t)t * p->M,
                         w,
                         xq + (size_t)t * p->K,
                         xd + (size_t)t * n_blocks,
                         p->tensor_scale,
                         p->M, p->K);
    }
}

static void k_q4_gemv(const struct bn_dispatch_job * j) {
    const struct p_q4_gemv * p = (const struct p_q4_gemv *)j->params_bytes;
    uint32_t n_tokens = j->gy ? j->gy : 1u;
    const uint8_t  * w   = (const uint8_t  *)j->bindings[0]->data;
    const int8_t   * xq  = (const int8_t   *)j->bindings[1]->data;
    const uint16_t * xd  = (const uint16_t *)j->bindings[2]->data;
    float          * out = F(j->bindings[3]);
    uint32_t n_blocks = p->K / 32u;
    for (uint32_t t = 0; t < n_tokens; t++) {
        bn_simd_q4_gemv(out + (size_t)t * p->M,
                        w,
                        xq + (size_t)t * p->K,
                        xd + (size_t)t * n_blocks,
                        p->M, p->K);
    }
}

// Input-row block quantizers. Bindings: 0 = fp32 input, 1 = x_qs out,
// 2 = x_d out. n_tokens lives in p->n_tokens (the engine sets this and
// also sets gy = n_tokens so the Metal kernel can fan out per token).
static void k_quant_q8_0(const struct bn_dispatch_job * j) {
    const struct p_quant_blk * p = (const struct p_quant_blk *)j->params_bytes;
    const float * in   = F(j->bindings[0]);
    int8_t      * xq   = (int8_t   *)j->bindings[1]->data;
    uint16_t    * xd   = (uint16_t *)j->bindings[2]->data;
    uint32_t n_blocks  = p->K / 32u;
    for (uint32_t t = 0; t < p->n_tokens; t++) {
        bn_simd_quantize_q8_0(xq + (size_t)t * p->K,
                              xd + (size_t)t * n_blocks,
                              in + (size_t)t * p->K, p->K);
    }
}

static void k_quant_q8_K(const struct bn_dispatch_job * j) {
    const struct p_quant_blk * p = (const struct p_quant_blk *)j->params_bytes;
    const float * in   = F(j->bindings[0]);
    int8_t      * xq   = (int8_t   *)j->bindings[1]->data;
    uint16_t    * xd   = (uint16_t *)j->bindings[2]->data;
    uint32_t n_blocks  = p->K / 256u;
    for (uint32_t t = 0; t < p->n_tokens; t++) {
        bn_simd_quantize_q8_K(xq + (size_t)t * p->K,
                              xd + (size_t)t * n_blocks,
                              in + (size_t)t * p->K, p->K);
    }
}

// One pointer per bn_pipe_id — indexed in s_session_dispatch.
typedef void (*pipe_fn)(const struct bn_dispatch_job *);
static const pipe_fn PIPE_FUNCS[BPI__COUNT] = {
    [BPI_ACTIVATION]    = k_activation,
    [BPI_ATTN_SCORES]   = k_attn_scores,
    [BPI_ATTN_V]        = k_attn_v,
    [BPI_ELEMENTWISE]   = k_elementwise,
    [BPI_EMBEDDING]     = k_embedding,
    [BPI_F32_MATMUL]    = k_f32_matmul,
    [BPI_QUANTIZE]      = k_quantize,
    [BPI_RMSNORM]       = k_rmsnorm,
    [BPI_ROPE]          = k_rope,
    [BPI_SOFTMAX]       = k_softmax,
    [BPI_SPLIT]         = k_split,
    [BPI_TERNARY_GEMM]  = k_ternary_gemm,
    [BPI_TERNARY_GEMV]  = k_ternary_gemv,
    [BPI_TQ2_GEMV]      = k_tq2_gemv,
    [BPI_Q4_GEMV]       = k_q4_gemv,
    [BPI_QUANT_Q8_0]    = k_quant_q8_0,
    [BPI_QUANT_Q8_K]    = k_quant_q8_K,
};

static void s_session_dispatch(bn_session * s, const struct bn_dispatch_job * j) {
    (void)s;
    PIPE_FUNCS[j->pipe](j);
}

// ============================================================================
// GPU timestamp ops — SIMD has none. Stub returns false / NULL so the
// engine's --profile path quietly turns into per-kernel CPU-time-only.
// ============================================================================

static bool s_supports_timestamps(bn_backend * be) { (void)be; return false; }
static void * s_counter_buf_new(bn_backend * be, uint32_t n) { (void)be; (void)n; return NULL; }
static void s_counter_buf_release(bn_backend * be, void * cb) { (void)be; (void)cb; }
static void s_counter_buf_resolve(bn_backend * be, void * cb,
                                  uint32_t first, uint32_t n, uint64_t * out) {
    (void)be; (void)cb; (void)first; (void)n; (void)out;
}
static void s_sample_cpu_gpu_ticks(bn_backend * be, uint64_t * cpu, uint64_t * gpu) {
    (void)be; if (cpu) *cpu = 0; if (gpu) *gpu = 0;
}

// ============================================================================
// vtable + factory
// ============================================================================

static const struct bn_backend_ops SIMD_OPS = {
    .name                  = "simd",
    .destroy               = s_destroy,
    .max_buffer_length     = s_max_buffer_length,
    .pipes_create          = s_pipes_create,
    .pipes_destroy         = s_pipes_destroy,
    .buf_new               = s_buf_new,
    .buf_new_with_data     = s_buf_new_with_data,
    .buf_release           = s_buf_release,
    .buf_length            = s_buf_length,
    .buf_contents          = s_buf_contents,
    .buf_set_label         = s_buf_set_label,
    .buf_set_user_data     = s_buf_set_user_data,
    .buf_get_user_data     = s_buf_get_user_data,
    .session_begin         = s_session_begin,
    .session_dispatch      = s_session_dispatch,
    .session_blit          = s_session_blit,
    .session_commit_wait   = s_session_commit_wait,
    .supports_timestamps   = s_supports_timestamps,
    .counter_buf_new       = s_counter_buf_new,
    .counter_buf_release   = s_counter_buf_release,
    .counter_buf_resolve   = s_counter_buf_resolve,
    .sample_cpu_gpu_ticks  = s_sample_cpu_gpu_ticks,
};

bn_backend * bn_backend_simd_create(void) {
    struct bn_backend_simd * b =
        (struct bn_backend_simd *)calloc(1, sizeof *b);
    b->base.ops = &SIMD_OPS;
    return &b->base;
}
