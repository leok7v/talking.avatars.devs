// Compute backend interface. Implementations live in vendor/backend_metal.c
// (Metal/metal-cpp via vendor/mtl.h) and vendor/backend_simd.c (pure-C SIMD
// with compile-time #ifdef selection of NEON / NEON+SDOT / AVX2 / scalar).
//
// Single vtable instance per backend; the caller selects at llm_create time.
// Opaque types (bn_buf, bn_session, bn_pipes, bn_backend) are defined per
// backend in its own .c file — callers only see pointers.

#ifndef BN_BACKEND_H
#define BN_BACKEND_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct bn_backend bn_backend;
typedef struct bn_buf     bn_buf;     // device buffer (Metal) or heap buffer (SIMD)
typedef struct bn_session bn_session; // one command buffer (Metal) or sync batch (SIMD)
typedef struct bn_pipes   bn_pipes;   // pipeline cache (Metal) or kernel table (SIMD)

enum bn_storage {
    BN_BUF_SHARED  = 0,   // host + device visible. SIMD: heap.
    BN_BUF_PRIVATE = 1,   // device-only. SIMD: same as SHARED (no host/device split).
};

// Kernel ids. Add new ops at the end; SIMD's per-pipe adapter table is
// indexed by this enum so order must stay stable across both backends.
// When hybrid SSM lands this gets new entries (conv1d_state, ssm_scan,
// ssm_state_update). The backend layer is pure addition for new pipes.
enum bn_pipe_id {
    BPI_ACTIVATION,
    BPI_ATTN_SCORES,
    BPI_ATTN_V,
    BPI_ELEMENTWISE,
    BPI_EMBEDDING,
    BPI_F32_MATMUL,
    BPI_QUANTIZE,
    BPI_RMSNORM,
    BPI_ROPE,
    BPI_SOFTMAX,
    BPI_SPLIT,
    BPI_TERNARY_GEMM,
    BPI_TERNARY_GEMV,
    BPI_TQ2_GEMV,   // GGML TQ2_0 (Gemma 3 / Qwen 3.5): 256-elem blocks,
                    // 64 packed bytes + fp16 d, no per-tensor scale.
    BPI_Q4_GEMV,    // GGML Q4_0 (Gemma 3 attn_q/k/v + ffn_up/gate):
                    // 32-elem blocks, fp16 d + 16 packed nibble bytes.
    // Input-row block quantizers. Produce the (x_qs, x_d) pair the block-
    // quant gemvs read so the engine reproduces llama.cpp's
    // `ggml_vec_dot_q4_0_q8_0` / `ggml_vec_dot_tq2_0_q8_K` arithmetic.
    BPI_QUANT_Q8_0, // per-32-block i8 + fp16 d  (pairs with Q4_0 gemv)
    BPI_QUANT_Q8_K, // per-256-block i8 + fp16 d (pairs with TQ2_0 gemv)
    BPI__COUNT
};

// Max storage bindings per dispatch. 12 covers our current 5 plus headroom
// for SSM scan (8) and any future hybrid op. Wider would just waste pointer
// slots on the stack per job; no runtime cost beyond that.
#define BN_DISPATCH_MAX_BINDINGS 12

// One kernel invocation. Storage bindings sit in [[buffer(N)]] order; when
// params_bytes is set it slots in at params_binding via setBytes and any
// binding[i] with i >= params_binding gets pushed to slot (i+1).
// params_binding == UINT32_MAX means "no inline params at all".
struct bn_dispatch_job {
    enum bn_pipe_id pipe;
    const char *    label;
    bn_buf *        bindings[BN_DISPATCH_MAX_BINDINGS];
    uint32_t        n_bindings;
    uint32_t        params_binding;
    const void *    params_bytes;
    size_t          params_size;
    uint32_t        gx, gy, gz;     // grid in threadgroup counts (Metal) /
                                    // total work units (SIMD interprets as
                                    // total threadgroups × per-pipe tg size)

    // Optional GPU timestamp sampling. Metal backend honours when non-NULL;
    // SIMD ignores. The counter_buf is the backend-specific opaque returned
    // by bn_backend_metal_counter_buf_new(). UINT32_MAX in idx fields = skip.
    void *          counter_buf;
    uint32_t        timing_start_idx;
    uint32_t        timing_end_idx;
};

// Backend vtable. Each backend exposes ONE instance via its factory.
struct bn_backend_ops {
    const char * name;   // "metal" / "simd" — for trace labels

    // ===== lifecycle =====
    void   (*destroy)(bn_backend *);
    size_t (*max_buffer_length)(bn_backend *);

    // ===== pipeline cache =====
    // resource_path is backend-defined (metallib path for Metal; ignored on SIMD).
    bn_pipes * (*pipes_create)(bn_backend *, const char * resource_path);
    void       (*pipes_destroy)(bn_pipes *);

    // ===== buffers =====
    bn_buf *  (*buf_new)(bn_backend *, size_t bytes, enum bn_storage);
    bn_buf *  (*buf_new_with_data)(bn_backend *, const void * src,
                                   size_t bytes, enum bn_storage);
    void      (*buf_release)(bn_buf *);
    size_t    (*buf_length)(bn_buf *);
    void *    (*buf_contents)(bn_buf *);                // NULL on Metal PRIVATE
    void      (*buf_set_label)(bn_buf *, const char *); // optional / debug-only
    void      (*buf_set_user_data)(bn_buf *, uintptr_t);
    uintptr_t (*buf_get_user_data)(bn_buf *);

    // ===== command buffer =====
    bn_session * (*session_begin)(bn_backend *, bn_pipes *);
    void         (*session_dispatch)(bn_session *, const struct bn_dispatch_job *);
    void         (*session_blit)(bn_session *,
                                 bn_buf * src, size_t src_off,
                                 bn_buf * dst, size_t dst_off, size_t n);
    void         (*session_commit_wait)(bn_session *);   // also releases the session

    // ===== GPU timestamp profiling (Metal-specific; stubbed on SIMD) =====
    // counter_buf is opaque; treat as void*. Metal backend resolves it via
    // bn_backend_metal_counter_buf_resolve. SIMD impl returns NULL for new.
    bool   (*supports_timestamps)(bn_backend *);
    void * (*counter_buf_new)(bn_backend *, uint32_t n_samples);
    void   (*counter_buf_release)(bn_backend *, void * cb);
    void   (*counter_buf_resolve)(bn_backend *, void * cb,
                                  uint32_t first, uint32_t count,
                                  uint64_t * out_ticks);
    void   (*sample_cpu_gpu_ticks)(bn_backend *,
                                   uint64_t * out_cpu_ts, uint64_t * out_gpu_ts);
};

// Generic backend header — embedded as the first field of every per-backend
// struct, so callers can read be->ops without knowing the concrete type.
struct bn_backend {
    const struct bn_backend_ops * ops;
};

// Factories. Each returns a heap-owned backend; caller releases via
// be->ops->destroy(be).
bn_backend * bn_backend_metal_create(void);
bn_backend * bn_backend_simd_create(void);   // Phase 2

#ifdef __cplusplus
}
#endif
#endif // BN_BACKEND_H
