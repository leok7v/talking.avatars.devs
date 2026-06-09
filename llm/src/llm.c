// BitNet inference engine. Single TU: chat.c #include's this file; the
// engine surface is the llm_* functions defined near the bottom.
//
// Compute is routed through src/backend.h's pure-C vtable. The Metal
// backend (src/backend_metal.c) wraps Apple's metal-cpp; the SIMD
// backend (src/backend_simd.c, phase 2+) talks to bitnet.c-derived
// CPU kernels under src/simd/.

#ifndef LLM_C
#define LLM_C

#include <errno.h>
#include <mach/mach.h> // rss_mb()
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "backend.h"
#include "pipe_params.h"
#include "llm/llm.h"

// #include "shim.h"
#include "core/core.h"
#include "trace/trace.h"
#include "gguf_reader.c"
#include "tokenizer.c"
#include "sampler.c"

#define DIV_CEIL(x, y) (((x) + (y) - 1) / (y))

// LLM_NAME(name, cap, fmt, ...) declares a stack-local zero-initialised
// char name[cap], formats fmt into it via snprintf, and fatal-stops if
// the formatted text would have been truncated. Use inside a function /
// compound statement; `name` is a fresh local variable from that point
// to the end of the enclosing scope.
//
// Replaces the (very common) pattern in this file of
//   char nm[160] = {0};
//   snprintf(nm, sizeof(nm) - 1, "model.layers.%u.foo", i);
// where the `- 1` was a no-op (snprintf already NUL-terminates inside
// its cap) and a silent truncation would produce a name-mismatch
// against the weight-map with no failure signal. The macro is only used
// during model load — no hot-path concerns — so the bounds-check is
// always on. `cap` must be a compile-time constant (the macro emits a
// fixed-size array, not a VLA, so the array lives in normal stack
// frame space and the size sanity-check happens at compile time).

#define LLM_NAME(name, cap, fmt, ...) \
    char name[cap] = {0}; \
    do { \
        int _llm_name_n_ = snprintf((name), (cap), (fmt), ##__VA_ARGS__); \
        if (_llm_name_n_ < 0 || (size_t)_llm_name_n_ >= (size_t)(cap)) { \
            fatal("LLM_NAME(" #name ", " #cap ") truncated (n=%d cap=%zu): " fmt, \
                  _llm_name_n_, (size_t)(cap), ##__VA_ARGS__); \
        } \
    } while (0)

// ============================================================================
// Compute context: backend + pipeline cache + buffer pool + profile counters
// ============================================================================

struct bn_pool;

static void     bn_pool_init(struct bn_pool *, bn_backend *);
static void     bn_pool_destroy(struct bn_pool *);
static bn_buf * bn_pool_acquire(struct bn_pool *, uint64_t, enum bn_storage);
static void     bn_pool_release(struct bn_pool *, bn_buf *);

struct bn_prof_state;

struct bn_ctx {
    bn_backend *           be;
    bn_pipes *             pipes;
    size_t                 max_buffer_length;
    struct bn_pool *       pool;
    struct bn_prof_state * prof;
};

// ============================================================================
// Profiling counters — per-llm. CPU columns measure backend dispatch overhead
// inside bn_dispatch_compute; GPU columns are filled by bn_prof_resolve_after_wait
// when --profile is on (Metal only).
// ============================================================================

#define BN_LOG_CAP 2048

struct bn_prof_state {
    uint64_t  counts[BPI__COUNT];
    double    cpu_s[BPI__COUNT];
    double    gpu_s[BPI__COUNT];
    void *    counter_buf;          // backend-opaque (mtl_counter_buf* on Metal, NULL on SIMD)
    uint32_t  log_pipe[BN_LOG_CAP];
    uint32_t  log_n;
    uint32_t  next_sample_idx;
    uint64_t  ticks_num;            // CPU-ns per GPU-tick
    uint64_t  ticks_den;
};

static const char * BN_PIPE_NAMES[BPI__COUNT] = {
    [BPI_ACTIVATION]="activation", [BPI_ATTN_SCORES]="attn_scores",
    [BPI_ATTN_V]="attn_v",
    [BPI_ELEMENTWISE]="elemwise",  [BPI_EMBEDDING]="embedding",
    [BPI_F32_MATMUL]="f32_matmul", [BPI_QUANTIZE]="quantize",
    [BPI_RMSNORM]="rmsnorm",       [BPI_ROPE]="rope",
    [BPI_SOFTMAX]="softmax",       [BPI_SPLIT]="split",
    [BPI_TERNARY_GEMM]="ternary_gemm", [BPI_TERNARY_GEMV]="ternary_gemv",
    [BPI_TQ2_GEMV]="tq2_gemv",         [BPI_Q4_GEMV]="q4_gemv",
    [BPI_QUANT_Q8_0]="quant_q8_0",     [BPI_QUANT_Q8_K]="quant_q8_K",
};

static void bn_prof_init(struct bn_prof_state * prof) {
    memset(prof, 0, sizeof(*prof));
    prof->ticks_num = 1;
    prof->ticks_den = 1;
}

static void bn_prof_reset(struct bn_prof_state * prof) {
    for (int i = 0; i < BPI__COUNT; i++) {
        prof->counts[i] = 0;
        prof->cpu_s[i]  = 0;
        prof->gpu_s[i]  = 0;
    }
}

// MUST be called AFTER commit_wait on the session that wrote the samples;
// otherwise the resolved counters are unset. Clears the log after.

static void bn_prof_resolve_after_wait(struct bn_ctx * g) {
    struct bn_prof_state * prof = g->prof;
    if (prof->counter_buf && prof->log_n > 0) {
        static uint64_t ticks[2 * BN_LOG_CAP];
        uint32_t n = prof->next_sample_idx;
        g->be->ops->counter_buf_resolve(g->be, prof->counter_buf, 0, n, ticks);
        for (uint32_t i = 0; i < prof->log_n; i++) {
            uint64_t t0 = ticks[2*i], t1 = ticks[2*i + 1];
            if (t1 > t0) {
                uint64_t dt = t1 - t0;
                double ns = (double)dt * (double)prof->ticks_num
                          / (double)prof->ticks_den;
                prof->gpu_s[prof->log_pipe[i]] += ns / 1e9;
            }
        }
    }
    prof->log_n           = 0;
    prof->next_sample_idx = 0;
}

static void bn_prof_dump(const struct bn_prof_state * prof,
                         const char * phase) {
    uint64_t tot_c = 0;
    double   tot_cpu = 0, tot_gpu = 0;
    for (int i = 0; i < BPI__COUNT; i++) {
        tot_c   += prof->counts[i];
        tot_cpu += prof->cpu_s[i];
        tot_gpu += prof->gpu_s[i];
    }
    // Numeric locale (thousand separators) is set lazily by the first
    // trace() — which fires at engine init, before any profiling output.
    fprintf(stderr, "[PROF %s] dispatches=%llu cpu_overhead=%.3fs gpu_total=%.3fs\n",
            phase, (unsigned long long)tot_c, tot_cpu, tot_gpu);
    fprintf(stderr, "  %-14s %8s  %8s  %8s  %6s  %9s\n",
            "kernel", "n", "cpu(s)", "gpu(s)", "gpu%%", "avg(us)");
    for (int i = 0; i < BPI__COUNT; i++) {
        if (prof->counts[i] > 0) {
            double per_us = (prof->gpu_s[i] / (double)prof->counts[i]) * 1e6;
            fprintf(stderr, "  %-14s %8llu  %8.3f  %8.3f  %5.1f%%  %9.2f\n",
                    BN_PIPE_NAMES[i], (unsigned long long)prof->counts[i],
                    prof->cpu_s[i], prof->gpu_s[i],
                    tot_gpu > 0 ? 100.0 * prof->gpu_s[i] / tot_gpu : 0,
                    per_us);
        }
    }
}

// ============================================================================
// Single dispatch helper — all compute dispatches go through this.
// Builds a bn_dispatch_job, attaches timing if --profile is on, hands off
// to the backend's session_dispatch.
// ============================================================================

struct bn_dispatch {
    enum bn_pipe_id pipe;
    const char *    label;
    bn_buf **       bindings;
    uint32_t        n_bindings;
    uint32_t        params_binding;
    const void *    params_bytes;
    size_t          params_size;
    uint32_t        gx, gy, gz;
};

static void bn_dispatch_compute(struct bn_ctx * g, bn_session * s,
                                const struct bn_dispatch * job) {
    struct bn_prof_state * prof = g->prof;
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    struct bn_dispatch_job bj = {0};
    bj.pipe              = job->pipe;
    bj.label             = job->label;
    bj.n_bindings        = job->n_bindings;
    for (uint32_t i = 0; i < job->n_bindings; i++) bj.bindings[i] = job->bindings[i];
    bj.params_binding    = job->params_binding;
    bj.params_bytes      = job->params_bytes;
    bj.params_size       = job->params_size;
    bj.gx                = job->gx;
    bj.gy                = job->gy;
    bj.gz                = job->gz;
    bj.counter_buf       = NULL;
    bj.timing_start_idx  = UINT32_MAX;
    bj.timing_end_idx    = UINT32_MAX;
    // Reserve 2 GPU-timestamp sample slots if profiling is on and the log
    // has room. When full, fall through to an untimed encoder so the
    // dispatch still runs (just without per-pipe GPU time attribution).
    if (prof->counter_buf && prof->log_n < BN_LOG_CAP) {
        bj.counter_buf      = prof->counter_buf;
        bj.timing_start_idx = prof->next_sample_idx;
        bj.timing_end_idx   = prof->next_sample_idx + 1;
        prof->next_sample_idx += 2;
        prof->log_pipe[prof->log_n++] = (uint32_t)job->pipe;
    } else if (prof->counter_buf) {
        static bool warned = false;
        if (!warned) {
            trace(warn, "BN_LOG_CAP (%d) hit during profile; later kernel "
                  "dispatches in this resolve cycle won't contribute to GPU "
                  "time attribution. Bump BN_LOG_CAP if this is recurring.",
                  BN_LOG_CAP);
            warned = true;
        }
    }
    g->be->ops->session_dispatch(s, &bj);

    struct timespec t1;
    clock_gettime(CLOCK_MONOTONIC, &t1);
    prof->counts[job->pipe]++;
    prof->cpu_s[job->pipe] += (t1.tv_sec - t0.tv_sec)
                           + (t1.tv_nsec - t0.tv_nsec) / 1e9;
}

// ============================================================================
// BitNet config (derived from GGUF metadata)
// ============================================================================

enum bn_activation { BN_ACT_RELU2 = 0, BN_ACT_SILU = 1, BN_ACT_GELU = 2 };

// Model family. BN_ARCH_BITNET covers Falcon-E and any other strict-BitNet
// derivative (single per-tensor scale, 2 norms/layer, SiLU or ReLU^2 FFN);
// the two new entries unlock the per-arch features added in PLAN.md step 2/3.

enum bn_arch {
    BN_ARCH_BITNET = 0,   // Falcon-E (default — also any unrecognised arch string)
    BN_ARCH_GEMMA3 = 1,   // explicit head_dim, sliding window, 4 norms/layer,
                          //   Q/K per-head norm, GELU, embedding scale, (1+w)
    BN_ARCH_QWEN3  = 2,   // Q/K per-head norm + RoPE; the rest is BitNet-shaped
                          //   (the SSM half lives in PLAN.md step 4)
};

struct bn_config {
    uint32_t           vocab_size;
    uint32_t           hidden_size;
    uint32_t           intermediate_size;
    uint32_t           num_layers;
    uint32_t           num_heads;
    uint32_t           num_kv_heads;
    uint32_t           max_pos;
    float              rms_eps;
    float              rope_theta;
    enum bn_activation activation;
    bool               tied_lm_head;
    bool               has_gate_proj;
    // PLAN.md step 2 — shared arch primitives. All default to the BitNet
    // shape (head_dim derived, no qk_norm, no post norms, scale 1.0, no
    // sliding window). bn_config_from_gguf populates them; the forward
    // pass branches off these flags so adding a field never affects a
    // model that didn't ask for it.
    enum bn_arch       arch;             // BN_ARCH_BITNET unless GGUF says otherwise
    uint32_t           head_dim;         // explicit (attention.key_length) or hidden/heads
    bool               qk_norm;          // Gemma 3, Qwen 3
    bool               post_attn_norm;   // Gemma 3 only — RMSNorm on attn_out before resid
    bool               post_ffn_norm;    // Gemma 3 only — RMSNorm on ffn_out before resid
    float              embed_scale;      // multiplier applied after embedding lookup
    uint32_t           sliding_window;   // 0 = full causal; Gemma 3 uses 512
    // RoPE pairing convention. NEOX (true) pairs (x[d], x[d+head_dim/2]) —
    // llama.cpp's LLAMA_ROPE_TYPE_NEOX, used by GEMMA3 / QWEN3 / its BITNET
    // arch. NORM (false) pairs consecutive (x[2d], x[2d+1]); our Falcon-E
    // run-of-record matches this and stays here. Mismatching the pairing
    // produces content-dependent logit drift that's invisible to kernel
    // smoke tests because the bug is in the rotation graph, not the math.
    bool               rope_neox;
};

// Read explicitly from the config (cfg->head_dim). PLAN.md step 2 changes
// this from a hidden/num_heads derivation so models like Gemma 3 (hidden=640
// but head_dim=256) can declare their head geometry directly. For Falcon-E
// the GGUF carries no attention.key_length, so bn_config_from_gguf falls
// back to hidden/heads and the returned value is unchanged.

static uint32_t bn_head_dim(const struct bn_config * c) {
    return c->head_dim;
}

// Per-layer attention shape selectors. Gemma 3 interleaves LOCAL and
// GLOBAL attention layers on a fixed 6-period: layer indices L for
// which (L+1) % 6 == 0 (i.e. 5, 11, 17 in an 18-layer 270M) are GLOBAL
// — full causal mask + the large rope_theta = 1e6 carried by the GGUF
// rope.freq_base. The remaining LOCAL layers use sliding_window = 512
// and rope_theta = 10000, a fixed convention: Gemma 3 GGUFs declare
// only the global theta and the window size, and llama.cpp uses the
// same 10000 fallback for the local theta.
//
// Falcon-E / Qwen 3 carry no local/global distinction — bn_is_global_layer
// returns 1 for every layer, so bn_layer_sliding_window collapses to
// cfg->sliding_window (which is 0 on those archs) and bn_layer_rope_theta
// collapses to cfg->rope_theta. The added helpers cost one int compare
// per layer dispatch on the non-Gemma path.

static int bn_is_global_layer(const struct bn_config * c, uint32_t layer_idx) {
    int r = 1;
    if (c->arch == BN_ARCH_GEMMA3) {
        r = (((layer_idx + 1u) % 6u) == 0u) ? 1 : 0;
    }
    return r;
}

static uint32_t bn_layer_sliding_window(const struct bn_config * c, uint32_t layer_idx) {
    return bn_is_global_layer(c, layer_idx) ? 0u : c->sliding_window;
}

static float bn_layer_rope_theta(const struct bn_config * c, uint32_t layer_idx) {
    float r = c->rope_theta;
    if (c->arch == BN_ARCH_GEMMA3 && !bn_is_global_layer(c, layer_idx)) {
        r = 10000.0f;
    }
    return r;
}

static uint32_t bn_kv_u32(const struct gguf * g, const char * arch,
                          const char * suffix, uint32_t fallback) {
    char key[128] = {0};
    const char * fallbacks[] = { arch, "llama", "bitnet", "bitnet-25" };
    uint32_t v = UINT32_MAX;
    int i = 0;
    while (i < 4 && v == UINT32_MAX) {
        snprintf(key, sizeof(key) - 1, "%s.%s", fallbacks[i], suffix);
        v = gguf_kv_u32(g, key, UINT32_MAX);
        i++;
    }
    return (v == UINT32_MAX) ? fallback : v;
}

static float bn_kv_f32(const struct gguf * g, const char * arch,
                       const char * suffix, float fallback) {
    char key[128] = {0};
    const char * fallbacks[] = { arch, "llama", "bitnet", "bitnet-25" };
    float v = NAN;
    int i = 0;
    while (i < 4 && v != v) {
        snprintf(key, sizeof(key) - 1, "%s.%s", fallbacks[i], suffix);
        v = gguf_kv_f32(g, key, NAN);
        i++;
    }
    return (v != v) ? fallback : v;
}

static void bn_config_from_gguf(struct bn_config * c, const struct gguf * g) {
    const struct gguf_kv * arch_kv = gguf_find_kv(g, "general.architecture");
    struct chars arch = {0};
    if (arch_kv) {
        uint64_t n;
        memcpy(&n, arch_kv->v.raw, 8);
        chars_put(&arch, (const char *)(arch_kv->v.raw + 8), (size_t)n);
    } else {
        chars_puts(&arch, "bitnet");
    }
    bool is_bitnet_25 = strcmp(arch.data, "bitnet-25") == 0;
    bool is_gemma3    = strcmp(arch.data, "gemma3")   == 0;
    bool is_qwen3     = strncmp(arch.data, "qwen3", 5) == 0;  // qwen3, qwen35, ...
    c->arch = is_gemma3 ? BN_ARCH_GEMMA3
            : is_qwen3  ? BN_ARCH_QWEN3
                        : BN_ARCH_BITNET;
    c->hidden_size       = bn_kv_u32(g, arch.data, "embedding_length",   2560);
    c->num_layers        = bn_kv_u32(g, arch.data, "block_count",        30);
    c->num_heads         = bn_kv_u32(g, arch.data, "attention.head_count", 20);
    c->num_kv_heads      = bn_kv_u32(g, arch.data, "attention.head_count_kv", c->num_heads);
    c->intermediate_size = bn_kv_u32(g, arch.data, "feed_forward_length", 6912);
    // GGUF-declared context length is the model's maximum, not what we
    // need to pre-allocate. Gemma 3 270M ships 'gemma3.context_length =
    // 32768' which would consume 32k * NKV * HD * 4 * 2 * n_layer = 1.1
    // GB of KV cache for an 80 MB-on-disk model. Cap to BN_KV_MAX_POS
    // (env-overridable) so default RAM stays sane; the user can request
    // longer windows by setting BN_KV_MAX_POS at engine startup.
    uint32_t gguf_max = bn_kv_u32(g, arch.data, "context_length", 4096);
    uint32_t kv_cap   = 4096;
    const char * env  = getenv("BN_KV_MAX_POS");
    if (env && *env) {
        unsigned long v = strtoul(env, NULL, 10);
        if (v > 0 && v < 1u<<20) kv_cap = (uint32_t)v;
    }
    c->max_pos           = gguf_max < kv_cap ? gguf_max : kv_cap;
    c->rms_eps           = bn_kv_f32(g, arch.data, "attention.layer_norm_rms_epsilon", 1e-5f);
    c->rope_theta        = bn_kv_f32(g, arch.data, "rope.freq_base",
                                     is_bitnet_25 ? 500000.0f : 10000.0f);
    c->activation        = is_bitnet_25 ? BN_ACT_RELU2 : BN_ACT_SILU;
    if (is_gemma3) c->activation = BN_ACT_GELU;
    c->head_dim          = bn_kv_u32(g, arch.data, "attention.key_length",
                                     c->num_heads > 0 ?
                                     c->hidden_size / c->num_heads : 0);
    // PLAN.md step 3.5 — arch-aware flags. The forward pass branches off
    // these; defaults (all false / 0 / identity) preserve Falcon-E behaviour.
    c->qk_norm           = is_gemma3 || is_qwen3;
    c->post_attn_norm    = is_gemma3;
    c->post_ffn_norm     = is_gemma3;
    // Gemma 3 multiplies the embedded hidden by sqrt(hidden) BEFORE the
    // first transformer block. llama.cpp does this at runtime in fp32
    // (see ggml-org/llama.cpp src/models/gemma3.cpp:13). An earlier
    // attempt baked it into the Q8_0 -> F16 dequant at upload, which
    // saturated large entries to ±inf (e.g. for d * 127 * sqrt(640) >
    // f16_max). The embedding shader now takes the scale as a param
    // and applies it in fp32 right after the lookup.
    //
    // Aside on the (1+w) RMSNorm fold: the llama.cpp GGUF converter
    // adds +1 to every '*norm.weight' tensor (convert_hf_to_gguf.py
    // Gemma3Model.modify_tensors). The engine must NOT add another +1
    // — the upload-time bake earlier in this file is correctly
    // disabled via `if (0)`.
    c->embed_scale       = is_gemma3 ? sqrtf((float)c->hidden_size) : 1.0f;
    c->sliding_window    = is_gemma3
        ? bn_kv_u32(g, arch.data, "attention.sliding_window", 0)
        : 0;
    // GEMMA3 / QWEN3 use NEOX-style rope (half-split pairs). Keep
    // Falcon-E (default arch) on the consecutive-pair shape that previous
    // releases of this engine were validated against. See bn_simd_rope /
    // rope_main for the partner-index branch.
    c->rope_neox         = is_gemma3 || is_qwen3;
    chars_free(&arch);
    const struct gguf_kv * tk = gguf_find_kv(g, "tokenizer.ggml.tokens");
    c->vocab_size = (tk && tk->v.arr_n) ? (uint32_t)tk->v.arr_n : 128256;
    c->tied_lm_head = (gguf_find_tensor(g, "output.weight") == NULL);
}

// ============================================================================
// Weight store: GGUF tensors -> bn_buf uploads
// ============================================================================

struct bn_weight_entry {
    char      name[128];
    bn_buf *  buf;
    uint32_t  quant; // BN_GGML_* enum (F32/F16/I2_S/TQ2_0/Q4_0/Q8_0).

};

// quant BN_GGML_* enum (F32/F16/I2_S/TQ2_0/Q4_0/Q8_0).
// 0 (F32) is the default for synthesized scale
// tensors etc.; real uploads set it explicitly.

struct bn_weights {
    struct bn_weight_entry * entries;
    size_t                   n;
    size_t                   cap;
};

static void bn_w_put_q(struct bn_weights * w, const char * name,
                       bn_buf * b, uint32_t quant) {
    if (w->n == w->cap) {
        w->cap = w->cap ? w->cap * 2 : 256;
        w->entries = (struct bn_weight_entry *)core_oom(realloc(
            w->entries, w->cap * sizeof(*w->entries)));
    }
    struct bn_weight_entry * e = &w->entries[w->n++];
    strncpy(e->name, name, sizeof(e->name) - 1);
    e->name[sizeof(e->name) - 1] = 0;
    e->buf   = b;
    e->quant = quant;
}

static inline void bn_w_put(struct bn_weights * w, const char * name, bn_buf * b) {
    bn_w_put_q(w, name, b, 0u /* BN_GGML_F32 — defined below */);
}

static bn_buf * bn_w_get(const struct bn_weights * w, const char * name) {
    size_t i = 0;
    while (i < w->n && strcmp(w->entries[i].name, name) != 0) i++;
    return (i < w->n) ? w->entries[i].buf : NULL;
}

// Same lookup as bn_w_get but returns the stored quant flavour, or
// 0 (BN_GGML_F32, defined further down) when the name isn't found —
// callers should treat that as a programmer error since the buffer
// lookup would already have returned NULL for an unknown name.

static uint32_t bn_w_get_quant(const struct bn_weights * w, const char * name) {
    size_t i = 0;
    while (i < w->n && strcmp(w->entries[i].name, name) != 0) i++;
    return (i < w->n) ? w->entries[i].quant : 0u;
}

static bn_buf * bn_upload_bytes(bn_backend * be, const char * name,
                                const void * bytes, size_t n) {
    bn_buf * b = be->ops->buf_new_with_data(be, bytes, n, BN_BUF_SHARED);
    if (b) be->ops->buf_set_label(b, name);
    return b;
}

// Remap GGUF flat name "blk.<i>.attn_q.weight" -> HF "model.layers.<i>.self_attn.q_proj.weight"

static void bn_remap_name(const char * in, char * out, size_t cap) {
    static const struct { const char * from; const char * to; } LAYER_MAP[] = {
        { "attn_q.weight",              "self_attn.q_proj.weight" },
        { "attn_k.weight",              "self_attn.k_proj.weight" },
        { "attn_v.weight",              "self_attn.v_proj.weight" },
        { "attn_output.weight",         "self_attn.o_proj.weight" },
        { "attn_norm.weight",           "input_layernorm.weight" },
        { "ffn_norm.weight",            "post_attention_layernorm.weight" },
        { "attn_sub_norm.weight",       "self_attn.sub_norm.weight" },
        { "ffn_sub_norm.weight",        "mlp.sub_norm.weight" },
        { "ffn_up.weight",              "mlp.up_proj.weight" },
        { "ffn_down.weight",            "mlp.down_proj.weight" },
        { "ffn_gate.weight",            "mlp.gate_proj.weight" },
        // PLAN.md step 3.5 — Gemma 3 per-head Q/K-norm + post-attn/ffn norms.
        // The 'post_attention_norm' name here differs from the BitNet/Llama
        // 'ffn_norm' (which we remap to 'post_attention_layernorm'); Gemma's
        // post-attention norm fires on attn_out before the residual add, the
        // BitNet 'ffn_norm' fires on the residual sum before the FFN.
        { "attn_q_norm.weight",         "self_attn.q_norm.weight" },
        { "attn_k_norm.weight",         "self_attn.k_norm.weight" },
        { "post_attention_norm.weight", "post_attention_norm.weight" },
        { "post_ffw_norm.weight",       "post_ffw_norm.weight" },
    };
    bool         is_blk = strncmp(in, "blk.", 4) == 0;
    const char * p      = is_blk ? in + 4 : in;
    const char * dot    = is_blk ? strchr(p, '.') : NULL;
    if (strcmp(in, "token_embd.weight") == 0) {
        snprintf(out, cap, "model.embed_tokens.weight");
    } else if (strcmp(in, "output_norm.weight") == 0) {
        snprintf(out, cap, "model.norm.weight");
    } else if (strcmp(in, "output.weight") == 0) {
        snprintf(out, cap, "lm_head.weight");
    } else if (!is_blk || !dot) {
        snprintf(out, cap, "%s", in);
    } else {
        char layer[32] = {0};
        size_t ln = dot - p;
        if (ln >= sizeof(layer) - 1) {
            trace(warn, "layer index too long (%zu chars) in tensor %s; truncating",
                     ln, in);
            ln = sizeof(layer) - 1;
        }
        memcpy(layer, p, ln);
        layer[ln] = 0;
        const char * comp = dot + 1;
        size_t i = 0;
        size_t n = sizeof(LAYER_MAP) / sizeof(LAYER_MAP[0]);
        while (i < n && strcmp(comp, LAYER_MAP[i].from) != 0) i++;
        const char * to = (i < n) ? LAYER_MAP[i].to : comp;
        snprintf(out, cap, "model.layers.%s.%s", layer, to);
    }
}

#define BN_GGML_F32    0
#define BN_GGML_F16    1
#define BN_GGML_Q4_0   2   // 32 elems/block, qs[16] || fp16 d  -> 18 bytes
#define BN_GGML_Q8_0   8   // 32 elems/block, qs[32] || fp16 d  -> 34 bytes
#define BN_GGML_Q6_K  14   // K-quant superblock; geometry handled when added
#define BN_GGML_TQ2_0 35   // canonical llama.cpp enum; verified against
                           // models/{gemma-3-270m-it,Qwen3.5-0.8B}-TQ2_0.gguf
#define BN_GGML_I2_S  36

// TQ2_0 block geometry. 256 ternary elements per block, 2 bits each = 64
// packed bytes, followed by one fp16 per-block scale d. Required to divide
// the tensor element count exactly; all observed TQ2_0 tensors in the two
// target GGUFs satisfy n_elements % 256 == 0.

#define BN_TQ2_QK         256
#define BN_TQ2_BLOCK_BYTES 66

// Q4_0 / Q8_0 block geometry. Both use QK = 32 elements per block.
//   Q4_0: 16 packed bytes (4 bits/elem) + fp16 d = 18 bytes/block
//   Q8_0: 32 int8     bytes (8 bits/elem) + fp16 d = 34 bytes/block
// All Q4_0/Q8_0 tensors in the target GGUFs satisfy n_elements % 32 == 0.

#define BN_Q40_QK          32
#define BN_Q40_BLOCK_BYTES 18
#define BN_Q80_QK          32
#define BN_Q80_BLOCK_BYTES 34

static size_t bn_ggml_type_bytes(uint32_t t, uint64_t n_elements) {
    switch (t) {
    case BN_GGML_F32:   return n_elements * 4;
    case BN_GGML_F16:   return n_elements * 2;
    case BN_GGML_Q4_0:  return (size_t)(n_elements / BN_Q40_QK) * BN_Q40_BLOCK_BYTES;
    case BN_GGML_Q8_0:  return (size_t)(n_elements / BN_Q80_QK) * BN_Q80_BLOCK_BYTES;
    case BN_GGML_TQ2_0: return (size_t)(n_elements / BN_TQ2_QK) * BN_TQ2_BLOCK_BYTES;
    case BN_GGML_I2_S:  return (size_t)(n_elements + 3) / 4 + 32;
    default:            return 0;
    }
}

// f32 -> f16, round-to-nearest-even, flush subnormals. Same convention as
// bn_f16_to_f32 below; used by the Q8_0 -> F16 embed dequant.

static uint16_t bn_f32_to_f16_bits(float f) {
    union { float f; uint32_t u; } pun = { f };
    uint32_t u    = pun.u;
    uint32_t sign = (u >> 16) & 0x8000u;
    int32_t  exp  = (int32_t)((u >> 23) & 0xFFu) - 127 + 15;
    uint32_t mant = u & 0x7FFFFFu;
    uint16_t r;
    if (exp <= 0) {
        r = (uint16_t)sign;                 // flush-to-zero
    } else if (exp >= 31) {
        r = (uint16_t)(sign | 0x7C00u);     // +-inf / NaN -> inf
    } else {
        uint32_t round = mant + 0x1000u;    // RNE
        if (round & 0x800000u) { exp += 1; round &= 0x7FFFFFu; }
        r = (uint16_t)(sign | (uint32_t)(exp << 10) | (round >> 13));
    }
    return r;
}

// Scalar fp16 -> fp32 (single value). Mirrors the byte-stream version
// further below but takes the raw bit pattern directly so it can be
// reused for in-band block scales (Q4_0 / Q8_0 / TQ2_0).

static inline float bn_f16_bits_to_f32(uint16_t h) {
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
        out = sign;                                      // flush subnormal
    }
    union { uint32_t u; float f; } pun = { out };
    return pun.f;
}

// Dequantize a Q8_0 byte blob to f16 (interleaved as the embedding shader
// expects: every two f16s pack into one uint32). 34 bytes per 32-element
// block: fp16 d (bytes 0..1) || int8 qs[32]. Element e in the block
// dequantizes to qs[e] * d * scale (f32), then rounded to f16. The result
// is (n_elements / 32) * 32 * 2 bytes = n_elements * 2 bytes, matching
// the F16-pair embedding shader's expectations.
//
// `scale` folds in an arch-level embed multiplier (e.g. Gemma 3 multiplies
// the embedded hidden state by sqrt(hidden_size) right after the lookup;
// passing scale=sqrt(H) here bakes that factor into the embed table once
// at upload, removing the need for a separate scalar-multiply dispatch
// per token in the hot path). For models with no extra multiplier, callers
// pass 1.0 and the result matches the canonical Q8_0 -> F16 dequant.

static void bn_q8_to_f16(const uint8_t * src, uint64_t n_elements,
                         float scale, uint16_t * dst) {
    uint64_t n_blocks = n_elements / 32u;
    for (uint64_t b = 0; b < n_blocks; b++) {
        const uint8_t * blk = src + b * 34u;
        uint16_t d_bits = (uint16_t)blk[0] | ((uint16_t)blk[1] << 8);
        float d = bn_f16_bits_to_f32(d_bits) * scale;
        const int8_t * qs = (const int8_t *)(blk + 2);
        for (uint32_t e = 0; e < 32; e++) {
            dst[b * 32u + e] = bn_f32_to_f16_bits((float)qs[e] * d);
        }
    }
}

// Dequantize a TQ2_0 byte blob to f16, interleaved as the embedding shader
// expects (pairs packed two-per-uint32 via as_type<half2>). 66 bytes per
// 256-element block: qs[64] (4 trits/byte, 2-bit codes) || fp16 d.
// Element-iteration mirrors bn_simd_tq2_gemv: j in {0,32} selects the half,
// l in [0,4) the bit-pair within a byte, m in [0,32) the byte within the
// half — element index = j*4 + l*32 + m. Trit value = ((byte >> 2l) & 3) - 1.
// `scale` folds in an arch-level embed multiplier (1.0 for Bonsai).

static void bn_tq2_to_f16(const uint8_t * src, uint64_t n_elements,
                          float scale, uint16_t * dst) {
    uint64_t n_blocks = n_elements / 256u;
    for (uint64_t b = 0; b < n_blocks; b++) {
        const uint8_t * blk = src + b * 66u;
        uint16_t d_bits = (uint16_t)blk[64] | ((uint16_t)blk[65] << 8);
        float d = bn_f16_bits_to_f32(d_bits) * scale;
        uint16_t * row_out = dst + b * 256u;
        for (uint32_t j = 0; j < 64u; j += 32u) {
            for (uint32_t l = 0; l < 4u; l++) {
                for (uint32_t m = 0; m < 32u; m++) {
                    int32_t  w = (int32_t)((blk[j + m] >> (l * 2u)) & 3u) - 1;
                    uint32_t e = j * 4u + l * 32u + m;
                    row_out[e] = bn_f32_to_f16_bits((float)w * d);
                }
            }
        }
    }
}

// Convert F16 -> F32 buffer for the (non-embedding) tensors that need it.
// LM-head and embed_tokens stay F16 on-GPU (shaders unpack via as_type<half2>).
// F16 subnormals (exp == 0, mant != 0) are flushed to ±0 — acceptable for
// inference weights, where subnormal magnitudes are negligible relative
// to the dynamic range of the layer.
static void bn_f16_to_f32(const uint8_t * src, uint64_t n, float * dst) {
    for (uint64_t i = 0; i < n; i++) {
        uint16_t h = src[i*2] | (uint16_t)src[i*2+1] << 8;
        uint32_t sign = (h >> 15) & 0x1;
        uint32_t exp  = (h >> 10) & 0x1f;
        uint32_t mant = h & 0x3ff;
        uint32_t f;
        if (exp == 0) {
            f = sign << 31;
        } else if (exp == 31) {
            f = (sign << 31) | 0x7f800000 | (mant << 13);
        } else {
            f = (sign << 31) | ((exp + (127 - 15)) << 23) | (mant << 13);
        }
        memcpy(&dst[i], &f, 4);
    }
}

static double rss_mb(void) {
    struct task_vm_info info; mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
    return task_info(mach_task_self(), TASK_VM_INFO,
                     (task_info_t)&info, &n) == KERN_SUCCESS
        ? (double)info.phys_footprint / (1024.0 * 1024.0) : 0.0;
}

static bool is_trace_rss_enabled(void) {
    static int enabled = -1;
    if (enabled == -1) {
        const char * v = getenv("LLM_TRACE_RSS");
        enabled = (v != NULL && v[0] != 0 && v[0] != '0') ? 1 : 0;
    }
    return enabled;
}

#define trace_rss(tag) do {                                     \
    if (is_trace_rss_enabled()) {                               \
        trace(info, "[RSS %-24s] %.2f MB\n", tag, rss_mb());    \
    }                                                           \
} while(0)

// Per-tensor upload functor handed to gguf_load_tensor. `body`/`bytes`
// are the tensor's bytes (region-mmap'd just for this call); the dispatch
// on quant type and the backend upload are unchanged from the old inline
// loop body.

struct bn_upload_ctx {
    struct bn_weights * w;
    struct bn_ctx *     g;
    const char *        hf_name;
    uint64_t            n_elements;
};

static void bn_upload_one(void * vctx, const struct gguf_tensor * t,
                          const void * vbody, size_t bytes) {
    struct bn_upload_ctx * c = (struct bn_upload_ctx *)vctx;
    struct bn_weights *    w = c->w;
    struct bn_ctx *        g = c->g;
    const char *     hf_name = c->hf_name;
    uint64_t      n_elements = c->n_elements;
    const uint8_t *     body = (const uint8_t *)vbody;
    if (t->type == BN_GGML_I2_S) {
        size_t packed = (size_t)((n_elements + 3) / 4);
        bn_buf * b = bn_upload_bytes(g->be, hf_name, body, packed);
        bn_w_put_q(w, hf_name, b, BN_GGML_I2_S);
        float s; memcpy(&s, body + packed, 4);
        uint64_t out_dim = (t->n_dims > 1) ? t->shape[1] : 1;
        float * scales = (float *)core_oom(malloc(sizeof(float) * out_dim));
        for (uint64_t k = 0; k < out_dim; k++) scales[k] = s;
        char proper[160] = {0};
        snprintf(proper, sizeof(proper) - 1, "%s", hf_name);
        char * we = strstr(proper, ".weight");
        if (we) strcpy(we, ".weight_scale");
        bn_buf * sb = bn_upload_bytes(g->be, proper,
                                      scales, sizeof(float) * out_dim);
        bn_w_put(w, proper, sb);
        free(scales);
    } else if (t->type == BN_GGML_F16) {
        if (strcmp(hf_name, "model.embed_tokens.weight") == 0 ||
            strcmp(hf_name, "lm_head.weight") == 0) {
            bn_buf * b = bn_upload_bytes(g->be, hf_name, body, bytes);
            bn_w_put_q(w, hf_name, b, BN_GGML_F16);
        } else {
            float * tmp = (float *)core_oom(malloc(n_elements * 4));
            bn_f16_to_f32(body, n_elements, tmp);
            bn_buf * b = bn_upload_bytes(g->be, hf_name, tmp, n_elements * 4);
            bn_w_put_q(w, hf_name, b, BN_GGML_F32);
            free(tmp);
        }
    } else if (t->type == BN_GGML_Q8_0
            && (strcmp(hf_name, "model.embed_tokens.weight") == 0
             || strcmp(hf_name, "lm_head.weight") == 0)) {
        // Q8_0 embedding (Gemma 3): dequantize to f16 at upload so the
        // existing F16-pair embedding shader can walk it unchanged.
        // Cost is one-time per load and ~2x memory on the embed table
        // (170 MB Q8_0 -> 335 MB F16 on Gemma 3 270M), which is
        // acceptable given the model itself is sub-GB and the gemv
        // hot path doesn't touch the embed table.
        //
        // No scale fold here — sqrt(H) for Gemma 3 is applied in fp32
        // at runtime by the embedding shader (see p_embed.scale). The
        // earlier fold saturated large entries to ±inf when d * 127 *
        // sqrt(hidden) exceeded the f16 max.
        uint16_t * tmp = (uint16_t *)core_oom(malloc(n_elements * 2u));
        bn_q8_to_f16(body, n_elements, 1.0f, tmp);
        bn_buf * b = bn_upload_bytes(g->be, hf_name, tmp, n_elements * 2u);
        bn_w_put_q(w, hf_name, b, BN_GGML_F16);
        free(tmp);
    } else if (t->type == BN_GGML_TQ2_0
            && (strcmp(hf_name, "model.embed_tokens.weight") == 0
             || strcmp(hf_name, "lm_head.weight") == 0)) {
        // TQ2_0 embedding (Bonsai-1.7B): dequantize to f16 at upload so
        // the existing F16-pair embedding shader walks it unchanged.
        // 158 MB packed -> 590 MB F16 on Bonsai's 2048x151669 table,
        // acceptable given the gemv hot path doesn't touch this buffer.
        uint16_t * tmp = (uint16_t *)core_oom(malloc(n_elements * 2u));
        bn_tq2_to_f16(body, n_elements, 1.0f, tmp);
        bn_buf * b = bn_upload_bytes(g->be, hf_name, tmp, n_elements * 2u);
        bn_w_put_q(w, hf_name, b, BN_GGML_F16);
        free(tmp);
    } else if (t->type == BN_GGML_TQ2_0
            || t->type == BN_GGML_Q4_0
            || t->type == BN_GGML_Q8_0) {
        // Block-quantized formats with in-band per-block scales. Upload
        // the byte blob verbatim so the matmul / embedding shaders see
        // the canonical GGUF layout; no separate scales buffer.
        bn_buf * b = bn_upload_bytes(g->be, hf_name, body, bytes);
        bn_w_put_q(w, hf_name, b, t->type);
/*
    } else if (0) { // PLAN.md step 3.5 (1+w) bake — disabled
        // Originally we baked +1 into every Gemma-3 F32 norm tensor at
        // upload time, on the assumption that the GGUF stored raw
        // RMSNorm `w` (so the shader's `x * rms * w` would not match
        // Gemma's `x * rms * (1 + w)` form). Empirical test on the
        // distributed gemma-3-270m-it-tq2_0.gguf shows that the
        // llama.cpp converter has ALREADY folded the +1 into the
        // stored weights — observed raw values are ~10..280 for
        // output_norm etc., consistent with (1 + trained_w) directly,
        // not the small-magnitude residuals around 0 that raw `w`
        // would produce. Adding another +1 over-scales every channel
        // by approximately 2x and the LM head collapses to noise.
        //
        // The branch is left here behind `if (0)` (and the function
        // body intact) so future GGUF formats that revert to raw-`w`
        // storage can re-enable it by flipping the gate. Today the
        // upload path falls through to the verbatim catch-all.
        float * tmp = (float *)core_oom(malloc(n_elements * 4));
        memcpy(tmp, body, n_elements * 4);
        for (uint64_t e = 0; e < n_elements; e++) tmp[e] += 1.0f;
        bn_buf * b = bn_upload_bytes(g->be, hf_name, tmp, n_elements * 4);
        bn_w_put_q(w, hf_name, b, BN_GGML_F32);
        free(tmp);
*/
    } else {
        bn_buf * b = bn_upload_bytes(g->be, hf_name, body, bytes);
        bn_w_put_q(w, hf_name, b, t->type);
    }
}

static int bn_weights_upload(struct bn_weights * w, struct bn_ctx * g,
                             const struct gguf * gg,
                             const struct bn_config * cfg) {
    memset(w, 0, sizeof(*w));
    uint64_t n_tensors = gguf_n_tensors(gg);
    for (uint64_t i = 0; i < n_tensors; i++) {
        const struct gguf_tensor * t = gguf_tensor_at(gg, i);
        char gguf_name[128] = {0};
        size_t nn = t->name.n < sizeof(gguf_name) - 1 ?
                    t->name.n : sizeof(gguf_name) - 1;
        memcpy(gguf_name, t->name.s, nn);
        char hf_name[160] = {0};
        bn_remap_name(gguf_name, hf_name, sizeof(hf_name) - 1);
        uint64_t n_elements = 1;
        for (uint32_t d = 0; d < t->n_dims; d++) n_elements *= t->shape[d];
        size_t bytes = bn_ggml_type_bytes(t->type, n_elements);
        if (bytes == 0) {
            trace(warn, "unsupported tensor %s type=%u", gguf_name, t->type);
        } else {
            // Per-tensor region mmap (GGUF_SRC_REGION): the reader maps
            // just this tensor's bytes, runs bn_upload_one, and unmaps —
            // so the whole file's tensor data never stays resident in the
            // long-lived gguf mmap (which can't be evicted via madvise on
            // Darwin; see gguf_release_mmap).
            struct bn_upload_ctx uc = { w, g, hf_name, n_elements };
            gguf_load_tensor(gg, t, bytes, GGUF_SRC_REGION,
                             bn_upload_one, &uc);
        }
    }
    // Ensure each layer projection has a *.weight_scale buffer (filled with
    // 1.0 when the GGUF didn't carry one — non-I2_S case).
    uint32_t head_d = bn_head_dim(cfg);
    for (uint32_t i = 0; i < cfg->num_layers; i++) {
        LLM_NAME(p, 64, "model.layers.%u", i);
        struct { const char * name; uint32_t dim; } entries[] = {
            { "self_attn.q_proj.weight_scale", cfg->num_heads * head_d },
            { "self_attn.k_proj.weight_scale", cfg->num_kv_heads * head_d },
            { "self_attn.v_proj.weight_scale", cfg->num_kv_heads * head_d },
            { "self_attn.o_proj.weight_scale", cfg->hidden_size },
            { "mlp.up_proj.weight_scale",      cfg->intermediate_size },
            { "mlp.down_proj.weight_scale",    cfg->hidden_size },
            { "mlp.gate_proj.weight_scale",    cfg->intermediate_size },
        };
        for (size_t k = 0; k < sizeof(entries)/sizeof(entries[0]); k++) {
            LLM_NAME(full, 160, "%s.%s", p, entries[k].name);
            if (!bn_w_get(w, full)) {
                float * ones =
                    (float *)core_oom(malloc(sizeof(float) * entries[k].dim));
                for (uint32_t j = 0; j < entries[k].dim; j++) ones[j] = 1.0f;
                bn_buf * b = bn_upload_bytes(g->be, full,
                                             ones, sizeof(float) * entries[k].dim);
                bn_w_put(w, full, b);
                free(ones);
            }
        }
    }
    // ===== Q/K/V and up/gate weight fusion =====
    // Concat per-layer Q+K+V into one I2_S buffer (rows q ++ rows k ++ rows v)
    // and per-layer up+gate similarly. Done as one backend blit pass.
    bn_session * fs = g->be->ops->session_begin(g->be, g->pipes);
    for (uint32_t i = 0; i < cfg->num_layers; i++) {
        LLM_NAME(p, 64, "model.layers.%u", i);
        {
            LLM_NAME(nq, 160, "%s.self_attn.q_proj.weight", p);
            LLM_NAME(nk, 160, "%s.self_attn.k_proj.weight", p);
            LLM_NAME(nv, 160, "%s.self_attn.v_proj.weight", p);
            bn_buf * qw = bn_w_get(w, nq);
            bn_buf * kw = bn_w_get(w, nk);
            bn_buf * vw = bn_w_get(w, nv);
            uint32_t q_quant = bn_w_get_quant(w, nq);
            uint32_t k_quant = bn_w_get_quant(w, nk);
            uint32_t v_quant = bn_w_get_quant(w, nv);
            if (qw && kw && vw) {
                // All three projections must share a quant flavour for the
                // row-concat fuse to be a valid block-quant buffer.
                if (q_quant != k_quant || k_quant != v_quant) {
                    fatal("qkv fuse: mismatched quants (q=%u k=%u v=%u) on %s",
                          q_quant, k_quant, v_quant, p);
                }
                size_t qs = g->be->ops->buf_length(qw);
                size_t ks = g->be->ops->buf_length(kw);
                size_t vs = g->be->ops->buf_length(vw);
                bn_buf * fused = g->be->ops->buf_new(g->be, qs + ks + vs, BN_BUF_SHARED);
                g->be->ops->session_blit(fs, qw, 0, fused, 0,        qs);
                g->be->ops->session_blit(fs, kw, 0, fused, qs,       ks);
                g->be->ops->session_blit(fs, vw, 0, fused, qs + ks,  vs);
                LLM_NAME(qkv_w_nm, 160, "%s.self_attn.qkv_proj.weight", p);
                bn_w_put_q(w, qkv_w_nm, fused, q_quant);
                LLM_NAME(nqs, 160, "%s.self_attn.q_proj.weight_scale", p);
                LLM_NAME(nks, 160, "%s.self_attn.k_proj.weight_scale", p);
                LLM_NAME(nvs, 160, "%s.self_attn.v_proj.weight_scale", p);
                bn_buf * qss = bn_w_get(w, nqs);
                bn_buf * kss = bn_w_get(w, nks);
                bn_buf * vss = bn_w_get(w, nvs);
                size_t qss_s = g->be->ops->buf_length(qss);
                size_t kss_s = g->be->ops->buf_length(kss);
                size_t vss_s = g->be->ops->buf_length(vss);
                bn_buf * scale_fused = g->be->ops->buf_new(g->be, qss_s + kss_s + vss_s,
                                                           BN_BUF_SHARED);
                g->be->ops->session_blit(fs, qss, 0, scale_fused, 0,             qss_s);
                g->be->ops->session_blit(fs, kss, 0, scale_fused, qss_s,         kss_s);
                g->be->ops->session_blit(fs, vss, 0, scale_fused, qss_s + kss_s, vss_s);
                LLM_NAME(qkv_s_nm, 160, "%s.self_attn.qkv_proj.weight_scale", p);
                bn_w_put(w, qkv_s_nm, scale_fused);
            }
        }
        {
            LLM_NAME(nu, 160, "%s.mlp.up_proj.weight",   p);
            LLM_NAME(ng, 160, "%s.mlp.gate_proj.weight", p);
            bn_buf * uw = bn_w_get(w, nu);
            bn_buf * gw = bn_w_get(w, ng);
            uint32_t u_quant = bn_w_get_quant(w, nu);
            uint32_t g_quant = bn_w_get_quant(w, ng);
            if (uw && gw) {
                if (u_quant != g_quant) {
                    fatal("up_gate fuse: mismatched quants (up=%u gate=%u) on %s",
                          u_quant, g_quant, p);
                }
                size_t us = g->be->ops->buf_length(uw);
                size_t gs = g->be->ops->buf_length(gw);
                bn_buf * fused = g->be->ops->buf_new(g->be, us + gs, BN_BUF_SHARED);
                g->be->ops->session_blit(fs, uw, 0, fused, 0,  us);
                g->be->ops->session_blit(fs, gw, 0, fused, us, gs);
                LLM_NAME(up_gate_w_nm, 160, "%s.mlp.up_gate.weight", p);
                bn_w_put_q(w, up_gate_w_nm, fused, u_quant);
                LLM_NAME(nus, 160, "%s.mlp.up_proj.weight_scale",   p);
                LLM_NAME(ngs, 160, "%s.mlp.gate_proj.weight_scale", p);
                bn_buf * uss = bn_w_get(w, nus);
                bn_buf * gss = bn_w_get(w, ngs);
                size_t uss_s = g->be->ops->buf_length(uss);
                size_t gss_s = g->be->ops->buf_length(gss);
                bn_buf * scale_fused = g->be->ops->buf_new(g->be, uss_s + gss_s,
                                                           BN_BUF_SHARED);
                g->be->ops->session_blit(fs, uss, 0, scale_fused, 0,     uss_s);
                g->be->ops->session_blit(fs, gss, 0, scale_fused, uss_s, gss_s);
                LLM_NAME(up_gate_s_nm, 160, "%s.mlp.up_gate.weight_scale", p);
                bn_w_put(w, up_gate_s_nm, scale_fused);
            }
        }
    }
    g->be->ops->session_commit_wait(fs);
    return 0;
}

// ============================================================================
// Buffer pool — bucketed by (storage, pow2-size). Acquire rounds size up
// to a pow2 class and hands back a recycled buffer when the free list has
// one; release returns it. Decode steady state reuses the same pointers.
// ============================================================================

struct bn_pool_bucket {
    enum bn_storage  storage;
    uint64_t         size_class;
    bn_buf **        all;
    size_t           n_all, cap_all;
    bn_buf **        free;
    size_t           n_free, cap_free;
};

struct bn_pool {
    bn_backend *            be;
    uint64_t                alignment;
    size_t                  max_buffer_length;
    struct bn_pool_bucket * buckets;
    size_t                  n_buckets, cap_buckets;
};

// Buffers acquired from the pool stash (bucket_idx + 1) in the wrapper's
// user_data slot so bn_pool_release looks up the bucket in O(1) without
// scanning. The +1 keeps 0 reserved for "not pool-owned", which matches
// the wrapper's calloc-zeroed default.

#define BN_POOL_TAG_NEW(bucket_idx)  ((uintptr_t)((bucket_idx) + 1))
#define BN_POOL_TAG_BUCKET(tag)      ((size_t)((tag) - 1))

static uint64_t bn_next_pow2_u64(uint64_t x) {
    if (x <= 1) return 1;
    x--;
    x |= x >> 1; x |= x >> 2; x |= x >> 4;
    x |= x >> 8; x |= x >> 16; x |= x >> 32;
    return x + 1;
}

static void bn_pool_init(struct bn_pool * p, bn_backend * be) {
    memset(p, 0, sizeof(*p));
    p->be                = be;
    p->alignment         = 256;
    p->max_buffer_length = be->ops->max_buffer_length(be);
}

static struct bn_pool_bucket * bn_pool_get_bucket(
    struct bn_pool * p, uint64_t size_class, enum bn_storage s)
{
    size_t i = 0;
    while (i < p->n_buckets
           && !(p->buckets[i].size_class == size_class
                && p->buckets[i].storage == s)) {
        i++;
    }
    struct bn_pool_bucket * b;
    if (i < p->n_buckets) {
        b = &p->buckets[i];
    } else {
        if (p->n_buckets == p->cap_buckets) {
            p->cap_buckets = p->cap_buckets ? p->cap_buckets * 2 : 16;
            p->buckets = (struct bn_pool_bucket *)core_oom(realloc(
                p->buckets, p->cap_buckets * sizeof(*p->buckets)));
        }
        b = &p->buckets[p->n_buckets++];
        memset(b, 0, sizeof(*b));
        b->storage    = s;
        b->size_class = size_class;
    }
    return b;
}

static bn_buf * bn_pool_acquire(struct bn_pool * p, uint64_t size, enum bn_storage s) {
    if (size < 4) size = 4;
    uint64_t aligned    = ((size + p->alignment - 1) / p->alignment) * p->alignment;
    uint64_t size_class = bn_next_pow2_u64(aligned);
    if (size_class > (uint64_t)p->max_buffer_length) {
        fatal("bn_pool_acquire: size_class %llu > device max_buffer_length %zu "
              "(requested %llu, aligned %llu)",
              (unsigned long long)size_class, p->max_buffer_length,
              (unsigned long long)size, (unsigned long long)aligned);
    }
    struct bn_pool_bucket * b = bn_pool_get_bucket(p, size_class, s);
    bn_buf * buf;
    if (b->n_free > 0) {
        buf = b->free[--b->n_free];
    } else {
        buf = p->be->ops->buf_new(p->be, size_class, s);
        if (b->n_all == b->cap_all) {
            b->cap_all = b->cap_all ? b->cap_all * 2 : 8;
            b->all = (bn_buf **)core_oom(
                realloc(b->all, b->cap_all * sizeof(*b->all)));
        }
        b->all[b->n_all++] = buf;
        size_t bidx = (size_t)(b - p->buckets);
        p->be->ops->buf_set_user_data(buf, BN_POOL_TAG_NEW(bidx));
    }
    return buf;
}

static void bn_pool_release(struct bn_pool * p, bn_buf * buf) {
    uintptr_t tag = (buf != NULL) ? p->be->ops->buf_get_user_data(buf) : 0;
    if (tag != 0) {
        struct bn_pool_bucket * b = &p->buckets[BN_POOL_TAG_BUCKET(tag)];
        if (b->n_free == b->cap_free) {
            b->cap_free = b->cap_free ? b->cap_free * 2 : 8;
            b->free = (bn_buf **)core_oom(
                realloc(b->free, b->cap_free * sizeof(*b->free)));
        }
        b->free[b->n_free++] = buf;
    }
}

static void bn_pool_destroy(struct bn_pool * p) {
    for (size_t i = 0; i < p->n_buckets; i++) {
        struct bn_pool_bucket * b = &p->buckets[i];
        for (size_t j = 0; j < b->n_all; j++) p->be->ops->buf_release(b->all[j]);
        free(b->all); free(b->free);
    }
    free(p->buckets);
    memset(p, 0, sizeof(*p));
}

// Forward declaration for the diagnostic per-stage hidden-state dump.
// Implementation + the dump request struct sit near bn_model_forward; the
// transformer-block / attention helpers below sprinkle calls so the dump
// machinery can intercept any (layer, stage) tuple the caller specifies.
static void bn_dump_maybe_capture(struct bn_ctx * g, bn_session * s,
                                  bn_buf * buf, int layer, int stage,
                                  uint32_t n_tokens, uint32_t H);

static void bn_dump_maybe_capture_slice(struct bn_ctx * g, bn_session * s,
                                        bn_buf * buf, int layer, int stage,
                                        size_t byte_offset, size_t n_bytes);

// Per-pipeline param structs live in vendor/pipe_params.h so both the
// engine here and vendor/backend_simd.c's adapters see the same layout.

// ============================================================================
// Layer ops — thin wrappers around bn_dispatch_compute
// ============================================================================

static bn_buf * bn_rmsnorm(struct bn_ctx * g, bn_session * s,
                           bn_buf * input, bn_buf * weight,
                           uint32_t n, uint32_t d, float eps,
                           const char * label) {
    bn_buf * out = bn_pool_acquire(g->pool, (uint64_t)n * d * 4, BN_BUF_SHARED);
    struct p_rmsnorm pp = { n, d, eps };
    bn_buf * bindings[] = { input, weight, out };
    struct bn_dispatch job = {
        .pipe = BPI_RMSNORM, .label = label,
        .bindings = bindings, .n_bindings = 3,
        .params_binding = 3, .params_bytes = &pp, .params_size = sizeof pp,
        .gx = n, .gy = 1, .gz = 1,
    };
    bn_dispatch_compute(g, s, &job);
    return out;
}

static void bn_quantize(struct bn_ctx * g, bn_session * s,
                        bn_buf * input, bn_buf * out_q, bn_buf * out_s,
                        uint32_t n, uint32_t d, const char * label) {
    struct p_quantize pp = { n, d };
    bn_buf * bindings[] = { input, out_q, out_s };
    struct bn_dispatch job = {
        .pipe = BPI_QUANTIZE, .label = label,
        .bindings = bindings, .n_bindings = 3,
        .params_binding = 3, .params_bytes = &pp, .params_size = sizeof pp,
        .gx = n, .gy = 1, .gz = 1,
    };
    bn_dispatch_compute(g, s, &job);
}

// gemv when n==1, gemm otherwise; produces [n × M] f32. For gemv the shader
// declares input_scales as `constant float&`; Metal doesn't distinguish
// uniform-vs-storage at the host layer so we just bind the same buffer.

static bn_buf * bn_ternary_matmul(struct bn_ctx * g, bn_session * s,
                                  bn_buf * weights, bn_buf * weight_scales,
                                  bn_buf * input_q, bn_buf * input_scales,
                                  uint32_t M, uint32_t K, uint32_t n,
                                  const char * label) {
    uint32_t k_packed = DIV_CEIL(K, 16);
    bn_buf * out = bn_pool_acquire(g->pool, (uint64_t)n * M * 4, BN_BUF_SHARED);
    if (n == 1) {
        struct p_gemv pp = { M, K, k_packed };
        enum { GEMV_ROWS_PER_WG = 4 };
        bn_buf * bindings[] = { weights, input_q, weight_scales, input_scales, out };
        struct bn_dispatch job = {
            .pipe = BPI_TERNARY_GEMV, .label = label,
            .bindings = bindings, .n_bindings = 5,
            .params_binding = 3, .params_bytes = &pp, .params_size = sizeof pp,
            .gx = DIV_CEIL(M, GEMV_ROWS_PER_WG), .gy = 1, .gz = 1,
        };
        bn_dispatch_compute(g, s, &job);
    } else {
        struct p_gemm pp = { M, n, K, k_packed };
        enum { GEMM_TILE_M = 32, GEMM_TILE_N = 32 };
        bn_buf * bindings[] = { weights, input_q, weight_scales, input_scales, out };
        struct bn_dispatch job = {
            .pipe = BPI_TERNARY_GEMM, .label = label,
            .bindings = bindings, .n_bindings = 5,
            .params_binding = 3, .params_bytes = &pp, .params_size = sizeof pp,
            .gx = DIV_CEIL(M, GEMM_TILE_M), .gy = DIV_CEIL(n, GEMM_TILE_N), .gz = 1,
        };
        bn_dispatch_compute(g, s, &job);
    }
    return out;
}

// Strided slice from [N, src_stride] -> [N, dst_size]. Used after fused QKV /
// up_gate matmul to split into individual projection buffers.

static bn_buf * bn_split(struct bn_ctx * g, bn_session * s,
                         bn_buf * src, uint32_t n,
                         uint32_t src_stride, uint32_t src_offset,
                         uint32_t dst_size, const char * label) {
    bn_buf * dst = bn_pool_acquire(g->pool, (uint64_t)n * dst_size * 4, BN_BUF_SHARED);
    struct p_split pp = { n, src_stride, src_offset, dst_size };
    bn_buf * bindings[] = { src, dst };
    struct bn_dispatch job = {
        .pipe = BPI_SPLIT, .label = label,
        .bindings = bindings, .n_bindings = 2,
        .params_binding = 2, .params_bytes = &pp, .params_size = sizeof pp,
        .gx = DIV_CEIL(n * dst_size, 256), .gy = 1, .gz = 1,
    };
    bn_dispatch_compute(g, s, &job);
    return dst;
}

// (optional rmsnorm) + quantize. Returns int8 buffer + per-token scales,
// caller releases via bn_release_quantized. The same prepared pair can feed
// multiple matmuls that share the same input (Q/K/V or up/gate).

struct bn_quantized { bn_buf * q_int8; bn_buf * scales; };

static struct bn_quantized bn_prepare_input(
    struct bn_ctx * g, bn_session * s,
    bn_buf * input, uint32_t n, uint32_t dim,
    bn_buf * norm_weight, float rms_eps,
    const char * prefix)
{
    char l_norm[64] = {0};
    char l_q[64]    = {0};
    snprintf(l_norm, sizeof(l_norm) - 1, "%s_n", prefix);
    snprintf(l_q,    sizeof(l_q)    - 1, "%s_q", prefix);
    bn_buf * normed = input;
    bool owned_normed = false;
    if (norm_weight) {
        normed = bn_rmsnorm(g, s, input, norm_weight, n, dim, rms_eps, l_norm);
        owned_normed = true;
    }
    bn_buf * q  = bn_pool_acquire(g->pool, (uint64_t)n * dim * 4, BN_BUF_SHARED);
    bn_buf * is = bn_pool_acquire(g->pool, (uint64_t)n * 4,       BN_BUF_SHARED);
    bn_quantize(g, s, normed, q, is, n, dim, l_q);
    if (owned_normed) bn_pool_release(g->pool, normed);
    return (struct bn_quantized){ .q_int8 = q, .scales = is };
}

static void bn_release_quantized(struct bn_ctx * g, struct bn_quantized * qz) {
    if (qz->q_int8) bn_pool_release(g->pool, qz->q_int8);
    if (qz->scales) bn_pool_release(g->pool, qz->scales);
    qz->q_int8 = NULL; qz->scales = NULL;
}

static bn_buf * bn_matmul_q(struct bn_ctx * g, bn_session * s,
                            const struct bn_quantized * qz,
                            bn_buf * weights, bn_buf * weight_scales,
                            uint32_t out_dim, uint32_t in_dim, uint32_t n,
                            const char * label) {
    char l_mm[64] = {0};
    snprintf(l_mm, sizeof(l_mm) - 1, "%s_mm", label);
    return bn_ternary_matmul(g, s, weights, weight_scales,
                             qz->q_int8, qz->scales, out_dim, in_dim, n, l_mm);
}

static bn_buf * bn_bitlinear(struct bn_ctx * g, bn_session * s,
                             bn_buf * input, uint32_t n,
                             bn_buf * weights, bn_buf * weight_scales,
                             bn_buf * norm_weight,
                             uint32_t in_dim, uint32_t out_dim,
                             float rms_eps, const char * prefix) {
    struct bn_quantized qz = bn_prepare_input(g, s, input, n, in_dim,
                                              norm_weight, rms_eps, prefix);
    bn_buf * out = bn_matmul_q(g, s, &qz, weights, weight_scales,
                               out_dim, in_dim, n, prefix);
    bn_release_quantized(g, &qz);
    return out;
}

// Block-quant matmul: float input × packed-bytes weights -> float output.
// quant must be BN_GGML_TQ2_0 or BN_GGML_Q4_0. The engine schedules two
// dispatches:
//   1. block input quantize (BPI_QUANT_Q8_0 for Q4_0, BPI_QUANT_Q8_K for
//      TQ2_0) — produces (x_qs, x_d) staging buffers.
//   2. block-quant gemv (BPI_Q4_GEMV / BPI_TQ2_GEMV) — reads (x_qs, x_d)
//      and does the i32-accumulated dot product per block, scaled by both
//      weight d and input d at the end. This matches llama.cpp's
//      `ggml_vec_dot_q4_0_q8_0` / `ggml_vec_dot_tq2_0_q8_K` bit-for-bit.
//
// Pre:  quant in {BN_GGML_TQ2_0, BN_GGML_Q4_0}; in_dim divisible by the
//       format's block size (256 / 32); float_input has n_tokens*in_dim
//       elements; weights is the on-disk byte blob.
// Post: out[t*out_dim + r] = (block-quant gemv with weights' row r over
//       float_input slice [t*in_dim, (t+1)*in_dim)).

static bn_buf * bn_block_matmul(struct bn_ctx * g, bn_session * s,
                                bn_buf * weights, uint32_t quant,
                                bn_buf * float_input, uint32_t n,
                                uint32_t out_dim, uint32_t in_dim,
                                const char * label) {
    bn_buf * out = bn_pool_acquire(g->pool, (uint64_t)n * out_dim * 4, BN_BUF_SHARED);
    char l_mm[64] = {0};
    char l_qx[64] = {0};
    snprintf(l_mm, sizeof(l_mm) - 1, "%s_mm", label);
    snprintf(l_qx, sizeof(l_qx) - 1, "%s_qx", label);
    enum { ROWS_PER_WG = 4 };
    uint32_t block_sz;
    enum bn_pipe_id q_pipe;
    if (quant == BN_GGML_TQ2_0) {
        block_sz = 256u;
        q_pipe   = BPI_QUANT_Q8_K;
    } else if (quant == BN_GGML_Q4_0) {
        block_sz = 32u;
        q_pipe   = BPI_QUANT_Q8_0;
    } else {
        fatal("bn_block_matmul: unsupported quant %u (label=%s)",
              quant, label ? label : "(none)");
    }
    uint32_t n_blocks = in_dim / block_sz;
    // Stage 1: quantize the input to (x_qs, x_d).
    bn_buf * x_qs = bn_pool_acquire(g->pool, (uint64_t)n * in_dim,        BN_BUF_SHARED);
    bn_buf * x_d  = bn_pool_acquire(g->pool, (uint64_t)n * n_blocks * 2u, BN_BUF_SHARED);
    {
        struct p_quant_blk pp = { in_dim, n };
        bn_buf * bindings[] = { float_input, x_qs, x_d };
        struct bn_dispatch job = {
            .pipe = q_pipe, .label = l_qx,
            .bindings = bindings, .n_bindings = 3,
            .params_binding = 3, .params_bytes = &pp, .params_size = sizeof pp,
            .gx = n, .gy = 1, .gz = 1,
        };
        bn_dispatch_compute(g, s, &job);
    }
    // Stage 2: block-quant gemv (i32 dot, fp32 scale-out).
    if (quant == BN_GGML_TQ2_0) {
        struct p_tq2_gemv pp = { out_dim, in_dim, 1.0f };
        bn_buf * bindings[] = { weights, x_qs, x_d, out };
        struct bn_dispatch job = {
            .pipe = BPI_TQ2_GEMV, .label = l_mm,
            .bindings = bindings, .n_bindings = 4,
            .params_binding = 4, .params_bytes = &pp, .params_size = sizeof pp,
            .gx = DIV_CEIL(out_dim, ROWS_PER_WG), .gy = n, .gz = 1,
        };
        bn_dispatch_compute(g, s, &job);
    } else {
        struct p_q4_gemv pp = { out_dim, in_dim };
        bn_buf * bindings[] = { weights, x_qs, x_d, out };
        struct bn_dispatch job = {
            .pipe = BPI_Q4_GEMV, .label = l_mm,
            .bindings = bindings, .n_bindings = 4,
            .params_binding = 4, .params_bytes = &pp, .params_size = sizeof pp,
            .gx = DIV_CEIL(out_dim, ROWS_PER_WG), .gy = n, .gz = 1,
        };
        bn_dispatch_compute(g, s, &job);
    }
    bn_pool_release(g->pool, x_qs);
    bn_pool_release(g->pool, x_d);
    return out;
}

// Optional rms-norm then matmul, for block-quant weights. Mirror of
// bn_bitlinear (which does quantize + ternary matmul for I2_S).

static bn_buf * bn_block_bitlinear(struct bn_ctx * g, bn_session * s,
                                   bn_buf * input, uint32_t n,
                                   bn_buf * weights, uint32_t quant,
                                   bn_buf * norm_weight,
                                   uint32_t in_dim, uint32_t out_dim,
                                   float rms_eps, const char * prefix) {
    bn_buf * h = input;
    bool owned = false;
    if (norm_weight) {
        char l_norm[64] = {0};
        snprintf(l_norm, sizeof(l_norm) - 1, "%s_n", prefix);
        h = bn_rmsnorm(g, s, input, norm_weight, n, in_dim, rms_eps, l_norm);
        owned = true;
    }
    bn_buf * out = bn_block_matmul(g, s, weights, quant, h, n, out_dim, in_dim, prefix);
    if (owned) bn_pool_release(g->pool, h);
    return out;
}

// FFN: up + (optional gate) + activation + (optional elementwise-mul for SwiGLU) + down.

static bn_buf * bn_ffn(struct bn_ctx * g, bn_session * s,
                       bn_buf * input, uint32_t n,
                       const struct bn_config * cfg,
                       bn_buf * up_w, bn_buf * up_s,
                       bn_buf * down_w, bn_buf * down_s, bn_buf * down_norm,
                       bn_buf * gate_w, bn_buf * gate_s,
                       bn_buf * up_gate_w, bn_buf * up_gate_s,
                       uint32_t quant_up_gate, uint32_t quant_dn,
                       uint32_t layer_idx) {
    uint32_t H  = cfg->hidden_size;
    uint32_t IF = cfg->intermediate_size;
    uint32_t num_el = n * IF;
    char p_up[32]   = {0};
    char p_gt[32]   = {0};
    char p_dn[32]   = {0};
    char l_act[32]  = {0};
    char l_mul[32]  = {0};
    char p_upgt[32] = {0};
    snprintf(p_up,   sizeof(p_up)   - 1, "L%02u_up",   layer_idx);
    snprintf(p_gt,   sizeof(p_gt)   - 1, "L%02u_gt",   layer_idx);
    snprintf(p_dn,   sizeof(p_dn)   - 1, "L%02u_dn",   layer_idx);
    snprintf(l_act,  sizeof(l_act)  - 1, "L%02u_act",  layer_idx);
    snprintf(l_mul,  sizeof(l_mul)  - 1, "L%02u_mul",  layer_idx);
    snprintf(p_upgt, sizeof(p_upgt) - 1, "L%02u_upgt", layer_idx);
    // Pre-quantize input only on the I2_S code path; block-quant kernels
    // consume fp32 directly.
    struct bn_quantized up_qz = { 0 };
    if (quant_up_gate == BN_GGML_I2_S) {
        up_qz = bn_prepare_input(g, s, input, n, H,
                                 /*norm=*/NULL, cfg->rms_eps, p_upgt);
    }
    bn_buf * up, * ffn_input;
    uint32_t M_fused = 2 * IF;
    char p_fmm[32] = {0};
    char ls_up[32] = {0};
    char ls_gt[32] = {0};
    snprintf(p_fmm, sizeof(p_fmm) - 1, "L%02u_upgtF", layer_idx);
    snprintf(ls_up, sizeof(ls_up) - 1, "L%02u_spup",  layer_idx);
    snprintf(ls_gt, sizeof(ls_gt) - 1, "L%02u_spgt",  layer_idx);
    if (gate_w && up_gate_w && up_gate_s && quant_up_gate == BN_GGML_I2_S) {
        bn_buf * fused_out = bn_matmul_q(g, s, &up_qz,
                                         up_gate_w, up_gate_s, M_fused, H, n, p_fmm);
        up                = bn_split(g, s, fused_out, n, M_fused, 0,  IF, ls_up);
        bn_buf * gate     = bn_split(g, s, fused_out, n, M_fused, IF, IF, ls_gt);
        bn_pool_release(g->pool, fused_out);
        bn_buf * gate_act = bn_pool_acquire(g->pool, (uint64_t)num_el * 4, BN_BUF_SHARED);
        {
            struct p_activate pp = { num_el, (uint32_t)cfg->activation };
            bn_buf * bindings[] = { gate, gate_act };
            struct bn_dispatch job = {
                .pipe = BPI_ACTIVATION, .label = l_act,
                .bindings = bindings, .n_bindings = 2,
                .params_binding = 2, .params_bytes = &pp, .params_size = sizeof pp,
                .gx = DIV_CEIL(num_el, 256), .gy = 1, .gz = 1,
            };
            bn_dispatch_compute(g, s, &job);
        }
        ffn_input = bn_pool_acquire(g->pool, (uint64_t)num_el * 4, BN_BUF_SHARED);
        {
            struct p_elemwise pp = { num_el, /*mul*/1 };
            bn_buf * bindings[] = { gate_act, up, ffn_input };
            struct bn_dispatch job = {
                .pipe = BPI_ELEMENTWISE, .label = l_mul,
                .bindings = bindings, .n_bindings = 3,
                .params_binding = 3, .params_bytes = &pp, .params_size = sizeof pp,
                .gx = DIV_CEIL(num_el, 256), .gy = 1, .gz = 1,
            };
            bn_dispatch_compute(g, s, &job);
        }
        bn_pool_release(g->pool, gate);
        bn_pool_release(g->pool, gate_act);
    } else if (up_gate_w
            && (quant_up_gate == BN_GGML_TQ2_0
             || quant_up_gate == BN_GGML_Q4_0)) {
        // Block-quant fused up+gate. Same shape as the I2_S branch
        // above but routed through bn_block_matmul (float input, no
        // pre-quantize).
        bn_buf * fused_out = bn_block_matmul(g, s, up_gate_w, quant_up_gate,
                                             input, n, M_fused, H, p_fmm);
        up                = bn_split(g, s, fused_out, n, M_fused, 0,  IF, ls_up);
        bn_buf * gate     = bn_split(g, s, fused_out, n, M_fused, IF, IF, ls_gt);
        bn_pool_release(g->pool, fused_out);
        bn_buf * gate_act = bn_pool_acquire(g->pool, (uint64_t)num_el * 4, BN_BUF_SHARED);
        {
            struct p_activate pp = { num_el, (uint32_t)cfg->activation };
            bn_buf * bindings[] = { gate, gate_act };
            struct bn_dispatch job = {
                .pipe = BPI_ACTIVATION, .label = l_act,
                .bindings = bindings, .n_bindings = 2,
                .params_binding = 2, .params_bytes = &pp, .params_size = sizeof pp,
                .gx = DIV_CEIL(num_el, 256), .gy = 1, .gz = 1,
            };
            bn_dispatch_compute(g, s, &job);
        }
        ffn_input = bn_pool_acquire(g->pool, (uint64_t)num_el * 4, BN_BUF_SHARED);
        {
            struct p_elemwise pp = { num_el, /*mul*/1 };
            bn_buf * bindings[] = { gate_act, up, ffn_input };
            struct bn_dispatch job = {
                .pipe = BPI_ELEMENTWISE, .label = l_mul,
                .bindings = bindings, .n_bindings = 3,
                .params_binding = 3, .params_bytes = &pp, .params_size = sizeof pp,
                .gx = DIV_CEIL(num_el, 256), .gy = 1, .gz = 1,
            };
            bn_dispatch_compute(g, s, &job);
        }
        bn_pool_release(g->pool, gate);
        bn_pool_release(g->pool, gate_act);
    } else {
        up = bn_matmul_q(g, s, &up_qz, up_w, up_s, IF, H, n, p_up);
        if (gate_w) {
            bn_buf * gate = bn_matmul_q(g, s, &up_qz,
                                        gate_w, gate_s, IF, H, n, p_gt);
            bn_buf * gate_act = bn_pool_acquire(g->pool, (uint64_t)num_el * 4, BN_BUF_SHARED);
            {
                struct p_activate pp = { num_el, (uint32_t)cfg->activation };
                bn_buf * bindings[] = { gate, gate_act };
                struct bn_dispatch job = {
                    .pipe = BPI_ACTIVATION, .label = l_act,
                    .bindings = bindings, .n_bindings = 2,
                    .params_binding = 2, .params_bytes = &pp, .params_size = sizeof pp,
                    .gx = DIV_CEIL(num_el, 256), .gy = 1, .gz = 1,
                };
                bn_dispatch_compute(g, s, &job);
            }
            ffn_input = bn_pool_acquire(g->pool, (uint64_t)num_el * 4, BN_BUF_SHARED);
            {
                struct p_elemwise pp = { num_el, 1 };
                bn_buf * bindings[] = { gate_act, up, ffn_input };
                struct bn_dispatch job = {
                    .pipe = BPI_ELEMENTWISE, .label = l_mul,
                    .bindings = bindings, .n_bindings = 3,
                    .params_binding = 3, .params_bytes = &pp, .params_size = sizeof pp,
                    .gx = DIV_CEIL(num_el, 256), .gy = 1, .gz = 1,
                };
                bn_dispatch_compute(g, s, &job);
            }
            bn_pool_release(g->pool, gate);
            bn_pool_release(g->pool, gate_act);
        } else {
            ffn_input = bn_pool_acquire(g->pool, (uint64_t)num_el * 4, BN_BUF_SHARED);
            struct p_activate pp = { num_el, (uint32_t)cfg->activation };
            bn_buf * bindings[] = { up, ffn_input };
            struct bn_dispatch job = {
                .pipe = BPI_ACTIVATION, .label = l_act,
                .bindings = bindings, .n_bindings = 2,
                .params_binding = 2, .params_bytes = &pp, .params_size = sizeof pp,
                .gx = DIV_CEIL(num_el, 256), .gy = 1, .gz = 1,
            };
            bn_dispatch_compute(g, s, &job);
        }
    }
    if (quant_up_gate == BN_GGML_I2_S) bn_release_quantized(g, &up_qz);
    bn_pool_release(g->pool, up);
    bn_buf * down;
    if (quant_dn == BN_GGML_I2_S) {
        down = bn_bitlinear(g, s, ffn_input, n,
                            down_w, down_s, down_norm, IF, H, cfg->rms_eps, p_dn);
    } else {
        down = bn_block_bitlinear(g, s, ffn_input, n,
                                  down_w, quant_dn, down_norm,
                                  IF, H, cfg->rms_eps, p_dn);
    }
    bn_pool_release(g->pool, ffn_input);
    return down;
}

// One per layer; reset by zeroing seq_len.
struct bn_kv {
    bn_buf * key;
    bn_buf * value;
    uint32_t seq_len;
    uint32_t max_seq_len;
};
static void bn_kv_init(struct bn_kv * kv, struct bn_ctx * g,
                       const struct bn_config * cfg, uint32_t max_seq) {
    uint64_t kv_size = (uint64_t)max_seq * cfg->num_kv_heads * bn_head_dim(cfg) * 4;
    kv->key   = g->be->ops->buf_new(g->be, (size_t)kv_size, BN_BUF_SHARED);
    kv->value = g->be->ops->buf_new(g->be, (size_t)kv_size, BN_BUF_SHARED);
    kv->seq_len     = 0;
    kv->max_seq_len = max_seq;
}

static bn_buf * bn_attention(struct bn_ctx * g, bn_session * s,
                             bn_buf * input, uint32_t n,
                             const struct bn_config * cfg,
                             bn_buf * q_w, bn_buf * q_s,
                             bn_buf * k_w, bn_buf * k_s,
                             bn_buf * v_w, bn_buf * v_s,
                             bn_buf * o_w, bn_buf * o_s, bn_buf * o_norm,
                             bn_buf * qkv_w, bn_buf * qkv_s,
                             bn_buf * q_norm_w, bn_buf * k_norm_w,
                             uint32_t quant_qkv, uint32_t quant_o,
                             struct bn_kv * kv, uint32_t layer_idx) {
    uint32_t H   = cfg->hidden_size;
    uint32_t HD  = bn_head_dim(cfg);
    uint32_t NH  = cfg->num_heads;
    uint32_t NKV = cfg->num_kv_heads;
    char p_q[32]      = {0};
    char p_k[32]      = {0};
    char p_v[32]      = {0};
    char p_o[32]      = {0};
    char l_rope_q[32] = {0};
    char l_rope_k[32] = {0};
    char l_sc[32]     = {0};
    char l_sm[32]     = {0};
    char l_av[32]     = {0};
    char p_qkv[32]    = {0};
    snprintf(p_q,      sizeof(p_q)      - 1, "L%02u_q",   layer_idx);
    snprintf(p_k,      sizeof(p_k)      - 1, "L%02u_k",   layer_idx);
    snprintf(p_v,      sizeof(p_v)      - 1, "L%02u_v",   layer_idx);
    snprintf(p_o,      sizeof(p_o)      - 1, "L%02u_o",   layer_idx);
    snprintf(l_rope_q, sizeof(l_rope_q) - 1, "L%02u_rq",  layer_idx);
    snprintf(l_rope_k, sizeof(l_rope_k) - 1, "L%02u_rk",  layer_idx);
    snprintf(l_sc,     sizeof(l_sc)     - 1, "L%02u_sc",  layer_idx);
    snprintf(l_sm,     sizeof(l_sm)     - 1, "L%02u_sm",  layer_idx);
    snprintf(l_av,     sizeof(l_av)     - 1, "L%02u_av",  layer_idx);
    snprintf(p_qkv,    sizeof(p_qkv)    - 1, "L%02u_qkv", layer_idx);
    // I2_S takes the pre-quantize path (int8 input + per-token scales);
    // block-quant formats consume float input directly, so we keep qz
    // empty in that case to avoid wasted dispatches.
    struct bn_quantized qkv_qz = { 0 };
    if (quant_qkv == BN_GGML_I2_S) {
        qkv_qz = bn_prepare_input(g, s, input, n, H,
                                  /*norm=*/NULL, cfg->rms_eps, p_qkv);
    }
    bn_buf * q, * k, * v;
    uint32_t M_q = NH * HD;
    uint32_t M_k = NKV * HD;
    uint32_t M_v = NKV * HD;
    uint32_t M_fused = M_q + M_k + M_v;
    char p_fmm[32] = {0};
    char ls_q[32]  = {0};
    char ls_k[32]  = {0};
    char ls_v[32]  = {0};
    snprintf(p_fmm, sizeof(p_fmm) - 1, "L%02u_qkvF", layer_idx);
    snprintf(ls_q,  sizeof(ls_q)  - 1, "L%02u_spq",  layer_idx);
    snprintf(ls_k,  sizeof(ls_k)  - 1, "L%02u_spk",  layer_idx);
    snprintf(ls_v,  sizeof(ls_v)  - 1, "L%02u_spv",  layer_idx);
    if (qkv_w && qkv_s && quant_qkv == BN_GGML_I2_S) {
        bn_buf * fused_out = bn_matmul_q(g, s, &qkv_qz,
                                         qkv_w, qkv_s, M_fused, H, n, p_fmm);
        q = bn_split(g, s, fused_out, n, M_fused, 0,         M_q, ls_q);
        k = bn_split(g, s, fused_out, n, M_fused, M_q,       M_k, ls_k);
        v = bn_split(g, s, fused_out, n, M_fused, M_q + M_k, M_v, ls_v);
        bn_pool_release(g->pool, fused_out);
    } else if (qkv_w && (quant_qkv == BN_GGML_TQ2_0 || quant_qkv == BN_GGML_Q4_0)) {
        bn_buf * fused_out = bn_block_matmul(g, s, qkv_w, quant_qkv,
                                             input, n, M_fused, H, p_fmm);
        q = bn_split(g, s, fused_out, n, M_fused, 0,         M_q, ls_q);
        k = bn_split(g, s, fused_out, n, M_fused, M_q,       M_k, ls_k);
        v = bn_split(g, s, fused_out, n, M_fused, M_q + M_k, M_v, ls_v);
        bn_pool_release(g->pool, fused_out);
    } else {
        // Non-fused fallback: only exercised by models that didn't get a
        // qkv fuse (currently none in our supported set). I2_S only.
        q = bn_matmul_q(g, s, &qkv_qz, q_w, q_s, NH * HD, H, n, p_q);
        k = bn_matmul_q(g, s, &qkv_qz, k_w, k_s, NKV * HD, H, n, p_k);
        v = bn_matmul_q(g, s, &qkv_qz, v_w, v_s, NKV * HD, H, n, p_v);
    }
    if (quant_qkv == BN_GGML_I2_S) bn_release_quantized(g, &qkv_qz);
    // Last-token slice captures across all heads for the diagnostic
    // bisect. Q is laid out [n, NH, HD] so the last token is at byte
    // offset (n-1)*NH*HD*4 of size NH*HD*4. K and V are [n, NKV, HD] so
    // they live at (n-1)*NKV*HD*4 with size NKV*HD*4. Matches the shape
    // llama.cpp's "Qcur-0" / "Kcur-0" / "Vcur-0" tensors emit.
    {
        size_t q_sz   = (size_t)NH  * HD * 4;
        size_t kv_sz  = (size_t)NKV * HD * 4;
        size_t q_off  = (size_t)(n - 1) * q_sz;
        size_t kv_off = (size_t)(n - 1) * kv_sz;
        bn_dump_maybe_capture_slice(g, s, q, (int)layer_idx, 100, q_off,  q_sz);
        bn_dump_maybe_capture_slice(g, s, k, (int)layer_idx, 101, kv_off, kv_sz);
        bn_dump_maybe_capture_slice(g, s, v, (int)layer_idx, 102, kv_off, kv_sz);
    }
    // Optional per-head Q/K RMSNorm BEFORE RoPE (Gemma 3 + Qwen 3). The
    // tensors q and k are laid out as [n_tokens, NH or NKV, head_dim], so
    // a per-(token, head) head_dim-sized RMSNorm is one dispatch with
    // n_rows = n*NH (resp. n*NKV) and d = head_dim. cfg->qk_norm gates
    // the whole insertion; BitNet models (qk_norm=false) skip cleanly.
    // Pre: q_norm_w and k_norm_w are non-NULL when cfg->qk_norm is true.
    if (cfg->qk_norm) {
        char l_qn[32] = {0};
        char l_kn[32] = {0};
        snprintf(l_qn, sizeof(l_qn) - 1, "L%02u_qn", layer_idx);
        snprintf(l_kn, sizeof(l_kn) - 1, "L%02u_kn", layer_idx);
        bn_buf * q_n = bn_rmsnorm(g, s, q, q_norm_w, n * NH,  HD, cfg->rms_eps, l_qn);
        bn_pool_release(g->pool, q);
        q = q_n;
        bn_buf * k_n = bn_rmsnorm(g, s, k, k_norm_w, n * NKV, HD, cfg->rms_eps, l_kn);
        bn_pool_release(g->pool, k);
        k = k_n;
    }
    {
        size_t q_sz   = (size_t)NH  * HD * 4;
        size_t kv_sz  = (size_t)NKV * HD * 4;
        size_t q_off  = (size_t)(n - 1) * q_sz;
        size_t kv_off = (size_t)(n - 1) * kv_sz;
        bn_dump_maybe_capture_slice(g, s, q, (int)layer_idx, 103, q_off,  q_sz);
        bn_dump_maybe_capture_slice(g, s, k, (int)layer_idx, 104, kv_off, kv_sz);
    }
    // Per-layer rope theta + sliding window (Gemma 3 interleaved local/
    // global). On BitNet / Qwen 3 these collapse to cfg's uniform values.
    float    layer_rope_theta = bn_layer_rope_theta(cfg, layer_idx);
    uint32_t layer_swin       = bn_layer_sliding_window(cfg, layer_idx);
    bn_buf * q_r = bn_pool_acquire(g->pool, (uint64_t)n * NH * HD * 4, BN_BUF_SHARED);
    {
        struct p_rope pp = { n, NH, HD, kv->seq_len,
                             cfg->rope_neox ? 1u : 0u, layer_rope_theta };
        bn_buf * bindings[] = { q, q_r };
        struct bn_dispatch job = {
            .pipe = BPI_ROPE, .label = l_rope_q,
            .bindings = bindings, .n_bindings = 2,
            .params_binding = 2, .params_bytes = &pp, .params_size = sizeof pp,
            .gx = DIV_CEIL(n * NH * (HD/2), 256), .gy = 1, .gz = 1,
        };
        bn_dispatch_compute(g, s, &job);
    }
    bn_buf * k_r = bn_pool_acquire(g->pool, (uint64_t)n * NKV * HD * 4, BN_BUF_SHARED);
    {
        struct p_rope pp = { n, NKV, HD, kv->seq_len,
                             cfg->rope_neox ? 1u : 0u, layer_rope_theta };
        bn_buf * bindings[] = { k, k_r };
        struct bn_dispatch job = {
            .pipe = BPI_ROPE, .label = l_rope_k,
            .bindings = bindings, .n_bindings = 2,
            .params_binding = 2, .params_bytes = &pp, .params_size = sizeof pp,
            .gx = DIV_CEIL(n * NKV * (HD/2), 256), .gy = 1, .gz = 1,
        };
        bn_dispatch_compute(g, s, &job);
    }
    {
        size_t q_sz   = (size_t)NH  * HD * 4;
        size_t kv_sz  = (size_t)NKV * HD * 4;
        size_t q_off  = (size_t)(n - 1) * q_sz;
        size_t kv_off = (size_t)(n - 1) * kv_sz;
        bn_dump_maybe_capture_slice(g, s, q_r, (int)layer_idx, 105, q_off,  q_sz);
        bn_dump_maybe_capture_slice(g, s, k_r, (int)layer_idx, 106, kv_off, kv_sz);
    }
    // Append rope'd K and raw V into the per-layer KV cache via blit pass.
    {
        uint64_t kv_chunk = (uint64_t)n * NKV * HD * 4;
        uint64_t offset   = (uint64_t)kv->seq_len * NKV * HD * 4;
        g->be->ops->session_blit(s, k_r, 0, kv->key,   (size_t)offset, (size_t)kv_chunk);
        g->be->ops->session_blit(s, v,   0, kv->value, (size_t)offset, (size_t)kv_chunk);
    }
    uint32_t S = kv->seq_len + n;
    bn_buf * scores = bn_pool_acquire(g->pool, (uint64_t)NH * n * S * 4, BN_BUF_SHARED);
    {
        struct p_score pp = { n, S, NH, NKV, HD,
                              layer_swin,
                              1.0f / sqrtf((float)HD) };
        bn_buf * bindings[] = { q_r, kv->key, scores };
        struct bn_dispatch job = {
            .pipe = BPI_ATTN_SCORES, .label = l_sc,
            .bindings = bindings, .n_bindings = 3,
            .params_binding = 3, .params_bytes = &pp, .params_size = sizeof pp,
            .gx = DIV_CEIL(n, 16), .gy = DIV_CEIL(S, 16), .gz = NH,
        };
        bn_dispatch_compute(g, s, &job);
    }
    bn_buf * attn_w = bn_pool_acquire(g->pool, (uint64_t)NH * n * S * 4, BN_BUF_SHARED);
    {
        struct p_softmax pp = { NH * n, S };
        bn_buf * bindings[] = { scores, attn_w };
        struct bn_dispatch job = {
            .pipe = BPI_SOFTMAX, .label = l_sm,
            .bindings = bindings, .n_bindings = 2,
            .params_binding = 2, .params_bytes = &pp, .params_size = sizeof pp,
            .gx = NH * n, .gy = 1, .gz = 1,
        };
        bn_dispatch_compute(g, s, &job);
    }
    bn_buf * attn_out = bn_pool_acquire(g->pool, (uint64_t)n * NH * HD * 4, BN_BUF_SHARED);
    {
        struct p_attn_v pp = { n, S, NH, NKV, HD };
        bn_buf * bindings[] = { attn_w, kv->value, attn_out };
        struct bn_dispatch job = {
            .pipe = BPI_ATTN_V, .label = l_av,
            .bindings = bindings, .n_bindings = 3,
            .params_binding = 3, .params_bytes = &pp, .params_size = sizeof pp,
            .gx = DIV_CEIL(n * NH * HD, 256), .gy = 1, .gz = 1,
        };
        bn_dispatch_compute(g, s, &job);
    }
    {
        size_t sz  = (size_t)NH * HD * 4;
        size_t off = (size_t)(n - 1) * sz;
        // kqv_out: full last-token slice (all heads), matches llama's
        // "kqv_out-0" tensor (shape {NH*HD, n_tokens, 1, 1}).
        bn_dump_maybe_capture_slice(g, s, attn_out, (int)layer_idx, 107, off, sz);
    }
    bn_buf * out;
    if (quant_o == BN_GGML_I2_S) {
        out = bn_bitlinear(g, s, attn_out, n,
                           o_w, o_s, o_norm, NH * HD, H, cfg->rms_eps, p_o);
    } else {
        out = bn_block_bitlinear(g, s, attn_out, n,
                                 o_w, quant_o, o_norm,
                                 NH * HD, H, cfg->rms_eps, p_o);
    }
    bn_pool_release(g->pool, q); bn_pool_release(g->pool, k); bn_pool_release(g->pool, v);
    bn_pool_release(g->pool, q_r); bn_pool_release(g->pool, k_r);
    bn_pool_release(g->pool, scores); bn_pool_release(g->pool, attn_w);
    bn_pool_release(g->pool, attn_out);
    return out;
}

// One transformer block: attn_residual -> ffn_residual

static bn_buf * bn_transformer_block(struct bn_ctx * g, bn_session * s,
                                     bn_buf * input, uint32_t n,
                                     const struct bn_config * cfg,
                                     struct bn_kv * kv,
                                     bn_buf * input_ln, bn_buf * post_ln,
                                     bn_buf * q_w, bn_buf * q_s,
                                     bn_buf * k_w, bn_buf * k_s,
                                     bn_buf * v_w, bn_buf * v_s,
                                     bn_buf * o_w, bn_buf * o_s, bn_buf * o_norm,
                                     bn_buf * up_w, bn_buf * up_s,
                                     bn_buf * dn_w, bn_buf * dn_s, bn_buf * dn_norm,
                                     bn_buf * gt_w, bn_buf * gt_s,
                                     bn_buf * qkv_w, bn_buf * qkv_s,
                                     bn_buf * up_gate_w, bn_buf * up_gate_s,
                                     bn_buf * q_norm_w, bn_buf * k_norm_w,
                                     bn_buf * post_attn_w, bn_buf * post_ffn_w,
                                     uint32_t quant_qkv, uint32_t quant_o,
                                     uint32_t quant_up_gate, uint32_t quant_dn,
                                     uint32_t layer_idx) {
    uint32_t H      = cfg->hidden_size;
    uint32_t num_el = n * H;
    char l_iln[32] = {0};
    char l_pln[32] = {0};
    char l_paln[32] = {0};
    char l_pfln[32] = {0};
    char l_r1[32]  = {0};
    char l_r2[32]  = {0};
    snprintf(l_iln,  sizeof(l_iln)  - 1, "L%02u_iln",  layer_idx);
    snprintf(l_pln,  sizeof(l_pln)  - 1, "L%02u_pln",  layer_idx);
    snprintf(l_paln, sizeof(l_paln) - 1, "L%02u_paln", layer_idx);
    snprintf(l_pfln, sizeof(l_pfln) - 1, "L%02u_pfln", layer_idx);
    snprintf(l_r1,   sizeof(l_r1)   - 1, "L%02u_r1",   layer_idx);
    snprintf(l_r2,   sizeof(l_r2)   - 1, "L%02u_r2",   layer_idx);
    bn_buf * normed_attn = bn_rmsnorm(g, s, input, input_ln, n,
                                      H, cfg->rms_eps, l_iln);
    bn_dump_maybe_capture(g, s, normed_attn, (int)layer_idx, 1, n, H);
    bn_buf * attn_out = bn_attention(g, s, normed_attn, n, cfg,
                                     q_w, q_s, k_w, k_s, v_w, v_s, o_w, o_s, o_norm,
                                     qkv_w, qkv_s,
                                     q_norm_w, k_norm_w,
                                     quant_qkv, quant_o,
                                     kv, layer_idx);
    bn_dump_maybe_capture(g, s, attn_out, (int)layer_idx, 2, n, H);
    // PLAN.md step 2.4 — optional post-attention RMSNorm (Gemma 3).
    // Applied to attn_out BEFORE the residual add. cfg->post_attn_norm is
    // the gate; post_attn_w supplies the per-channel weight (hidden_size
    // long). Falcon-E leaves the flag false and the inserted block is
    // unreachable.
    if (cfg->post_attn_norm) {
        bn_buf * attn_n = bn_rmsnorm(g, s, attn_out, post_attn_w, n,
                                     H, cfg->rms_eps, l_paln);
        bn_pool_release(g->pool, attn_out);
        attn_out = attn_n;
    }
    bn_dump_maybe_capture(g, s, attn_out, (int)layer_idx, 3, n, H);
    bn_buf * resid1 = bn_pool_acquire(g->pool, (uint64_t)num_el * 4, BN_BUF_SHARED);
    {
        struct p_elemwise pp = { num_el, /*add*/0 };
        bn_buf * bindings[] = { input, attn_out, resid1 };
        struct bn_dispatch job = {
            .pipe = BPI_ELEMENTWISE, .label = l_r1,
            .bindings = bindings, .n_bindings = 3,
            .params_binding = 3, .params_bytes = &pp, .params_size = sizeof pp,
            .gx = DIV_CEIL(num_el, 256), .gy = 1, .gz = 1,
        };
        bn_dispatch_compute(g, s, &job);
    }
    bn_pool_release(g->pool, normed_attn);
    bn_pool_release(g->pool, attn_out);
    bn_dump_maybe_capture(g, s, resid1, (int)layer_idx, 4, n, H);
    bn_buf * normed_ffn = bn_rmsnorm(g, s, resid1, post_ln, n,
                                     H, cfg->rms_eps, l_pln);
    bn_dump_maybe_capture(g, s, normed_ffn, (int)layer_idx, 5, n, H);
    bn_buf * ffn_out = bn_ffn(g, s, normed_ffn, n, cfg,
                              up_w, up_s, dn_w, dn_s, dn_norm, gt_w, gt_s,
                              up_gate_w, up_gate_s,
                              quant_up_gate, quant_dn,
                              layer_idx);
    bn_dump_maybe_capture(g, s, ffn_out, (int)layer_idx, 6, n, H);
    // PLAN.md step 2.4 — optional post-FFN RMSNorm (Gemma 3). Same
    // gate/weight contract as the post-attn norm above.
    if (cfg->post_ffn_norm) {
        bn_buf * ffn_n = bn_rmsnorm(g, s, ffn_out, post_ffn_w, n,
                                    H, cfg->rms_eps, l_pfln);
        bn_pool_release(g->pool, ffn_out);
        ffn_out = ffn_n;
    }
    bn_dump_maybe_capture(g, s, ffn_out, (int)layer_idx, 7, n, H);
    bn_buf * out = bn_pool_acquire(g->pool, (uint64_t)num_el * 4, BN_BUF_SHARED);
    {
        struct p_elemwise pp = { num_el, 0 };
        bn_buf * bindings[] = { resid1, ffn_out, out };
        struct bn_dispatch job = {
            .pipe = BPI_ELEMENTWISE, .label = l_r2,
            .bindings = bindings, .n_bindings = 3,
            .params_binding = 3, .params_bytes = &pp, .params_size = sizeof pp,
            .gx = DIV_CEIL(num_el, 256), .gy = 1, .gz = 1,
        };
        bn_dispatch_compute(g, s, &job);
    }
    bn_pool_release(g->pool, normed_ffn);
    bn_pool_release(g->pool, ffn_out);
    bn_pool_release(g->pool, resid1);
    return out;
}

// ============================================================================
// BitNet model — table-driven weight wiring
// ============================================================================

struct proj_spec {
    const char * suffix;
    bool        optional;
};

static const struct proj_spec PROJ_SPECS[] = {
    { "input_layernorm.weight",                false },
    { "post_attention_layernorm.weight",       false },
    { "self_attn.q_proj.weight",               false },
    { "self_attn.q_proj.weight_scale",         false },
    { "self_attn.k_proj.weight",               false },
    { "self_attn.k_proj.weight_scale",         false },
    { "self_attn.v_proj.weight",               false },
    { "self_attn.v_proj.weight_scale",         false },
    { "self_attn.o_proj.weight",               false },
    { "self_attn.o_proj.weight_scale",         false },
    { "self_attn.sub_norm.weight",             true  },
    { "mlp.up_proj.weight",                    false },
    { "mlp.up_proj.weight_scale",              false },
    { "mlp.down_proj.weight",                  false },
    { "mlp.down_proj.weight_scale",            false },
    { "mlp.sub_norm.weight",                   true  },
    { "mlp.gate_proj.weight",                  true  },
    { "mlp.gate_proj.weight_scale",            true  },
    // PLAN.md step 3.5 — optional Gemma3 / Qwen3 norm tensors. All four
    // are populated by remapped 'blk.X.attn_q_norm.weight' / 'attn_k_norm'
    // / 'post_attention_norm' / 'post_ffw_norm' on Gemma 3; Qwen 3 populates
    // only the first two. BitNet/Falcon-E populates none.
    { "self_attn.q_norm.weight",               true  },
    { "self_attn.k_norm.weight",               true  },
    { "post_attention_norm.weight",            true  },
    { "post_ffw_norm.weight",                  true  },
};
#define N_PROJ_SPECS (sizeof(PROJ_SPECS) / sizeof(PROJ_SPECS[0]))

// Layer-kind discriminant, future-proofed for hybrid SSM/attention models
// (Qwen3.5, Jamba). Always BN_LAYER_TRANSFORMER today; bn_model_forward
// switches per layer once SSM support lands.

enum bn_layer_kind { BN_LAYER_TRANSFORMER = 0 };

struct bn_layer_w {
    enum bn_layer_kind kind;
    bn_buf * input_ln,  * post_ln;
    bn_buf * q_w, * q_s, * k_w, * k_s, * v_w, * v_s, * o_w, * o_s, * o_norm;
    bn_buf * up_w, * up_s, * dn_w, * dn_s, * dn_norm, * gt_w, * gt_s;
    bn_buf * qkv_w, * qkv_s;
    bn_buf * up_gate_w, * up_gate_s;
    // PLAN.md step 2 — optional norm tensors. NULL on BitNet/Falcon-E.
    // Gemma 3 / Qwen 3 populate q_norm and k_norm (per-head, head_dim
    // long); Gemma 3 additionally populates post_attn_w and post_ffn_w
    // (hidden_size long). The forward pass only consults these when the
    // matching cfg flag is set, so wiring an unused slot here is free.
    bn_buf * q_norm,    * k_norm;
    bn_buf * post_attn_w, * post_ffn_w;
    // PLAN.md step 3.2 — quant kind for the matmul-hot weights. Set at
    // layer-wire time so bn_attention / bn_ffn dispatch the right gemv
    // pipe (BPI_TERNARY_GEMV / BPI_TQ2_GEMV / BPI_Q4_GEMV) without a
    // per-call name lookup.
    //   *_qkv covers the fused QKV buffer (or the matching shape on
    //   archs with an in-GGUF pre-fused tensor like Qwen 3.5);
    //   *_up_gate covers the fused up+gate buffer;
    //   *_o and *_dn are the down-projection equivalents.
    uint8_t quant_qkv, quant_o;
    uint8_t quant_up_gate, quant_dn;
};

struct bn_model {
    struct bn_ctx *     g;
    struct bn_weights   weights;
    struct bn_config    cfg;
    bn_buf *            embed_tokens;
    bn_buf *            final_norm;
    bn_buf *            lm_head_w;       // NULL when tied
    bn_buf *            lm_head_s;
    struct bn_layer_w * layers;
    struct bn_kv *      kvs;
    // Persistent SHARED readback for the last-token logits; allocated once,
    // reused per forward() call so the hot path doesn't malloc/free a
    // staging buffer per token (~50us each).
    bn_buf *            logits_staging;
};

// 1 if every required weight for layer i is present, 0 on first miss.

static int bn_layer_wire(struct bn_model * m, struct bn_weights * w,
                         const struct bn_config * cfg, struct bn_ctx * g,
                         uint32_t i) {
    bn_buf * slots[N_PROJ_SPECS] = {0};
    size_t k = 0;
    int ok = 1;
    while (k < N_PROJ_SPECS && ok) {
        LLM_NAME(full, 160, "model.layers.%u.%s", i, PROJ_SPECS[k].suffix);
        slots[k] = bn_w_get(w, full);
        if (!slots[k] && !PROJ_SPECS[k].optional) {
            trace(error, "missing weight %s", full);
            ok = 0;
        }
        k++;
    }
    if (ok) {
        struct bn_layer_w * L = &m->layers[i];
        L->kind = BN_LAYER_TRANSFORMER;
        L->input_ln = slots[0];   L->post_ln = slots[1];
        L->q_w = slots[2];        L->q_s = slots[3];
        L->k_w = slots[4];        L->k_s = slots[5];
        L->v_w = slots[6];        L->v_s = slots[7];
        L->o_w = slots[8];        L->o_s = slots[9];   L->o_norm = slots[10];
        L->up_w = slots[11];      L->up_s = slots[12];
        L->dn_w = slots[13];      L->dn_s = slots[14]; L->dn_norm = slots[15];
        L->gt_w = slots[16];      L->gt_s = slots[17];
        L->q_norm      = slots[18];
        L->k_norm      = slots[19];
        L->post_attn_w = slots[20];
        L->post_ffn_w  = slots[21];
        {
            LLM_NAME(qkv_w_nm, 160, "model.layers.%u.self_attn.qkv_proj.weight",       i);
            LLM_NAME(qkv_s_nm, 160, "model.layers.%u.self_attn.qkv_proj.weight_scale", i);
            LLM_NAME(ug_w_nm,  160, "model.layers.%u.mlp.up_gate.weight",              i);
            LLM_NAME(ug_s_nm,  160, "model.layers.%u.mlp.up_gate.weight_scale",        i);
            L->qkv_w     = bn_w_get(w, qkv_w_nm);
            L->qkv_s     = bn_w_get(w, qkv_s_nm);
            L->up_gate_w = bn_w_get(w, ug_w_nm);
            L->up_gate_s = bn_w_get(w, ug_s_nm);
        }
        // Cache quants of the matmul-hot weights so dispatch is O(1).
        // Falcon-E populates all four with BN_GGML_I2_S (existing path).
        // Gemma 3: quant_qkv = quant_up_gate = Q4_0; quant_o = quant_dn = TQ2_0.
        {
            LLM_NAME(qkv_w_nm, 160, "model.layers.%u.self_attn.qkv_proj.weight", i);
            LLM_NAME(o_w_nm,   160, "model.layers.%u.self_attn.o_proj.weight",   i);
            LLM_NAME(ug_w_nm,  160, "model.layers.%u.mlp.up_gate.weight",        i);
            LLM_NAME(dn_w_nm,  160, "model.layers.%u.mlp.down_proj.weight",      i);
            L->quant_qkv     = (uint8_t)bn_w_get_quant(w, qkv_w_nm);
            L->quant_o       = (uint8_t)bn_w_get_quant(w, o_w_nm);
            L->quant_up_gate = (uint8_t)bn_w_get_quant(w, ug_w_nm);
            L->quant_dn      = (uint8_t)bn_w_get_quant(w, dn_w_nm);
        }
        bn_kv_init(&m->kvs[i], g, cfg, cfg->max_pos);
    }
    return ok;
}

static int bn_model_wire_globals(struct bn_model * m, struct bn_weights * w,
                                 const struct bn_config * cfg) {
    m->weights      = *w;
    m->embed_tokens = bn_w_get(w, "model.embed_tokens.weight");
    m->final_norm   = bn_w_get(w, "model.norm.weight");
    int ok = (m->embed_tokens != NULL) && (m->final_norm != NULL);
    if (!ok) {
        trace(error, "missing embed_tokens or final norm");
    } else {
        m->lm_head_w = cfg->tied_lm_head ? NULL : bn_w_get(w, "lm_head.weight");
        m->lm_head_s = cfg->tied_lm_head ? NULL : bn_w_get(w, "lm_head.weight_scale");
    }
    return ok;
}

static int bn_model_wire_layers(struct bn_model * m, struct bn_weights * w,
                                const struct bn_config * cfg, struct bn_ctx * g) {
    m->layers = (struct bn_layer_w *)
        core_oom(calloc(cfg->num_layers, sizeof(*m->layers)));
    m->kvs    = (struct bn_kv *)
        core_oom(calloc(cfg->num_layers, sizeof(*m->kvs)));
    uint32_t i = 0;
    int ok = 1;
    while (i < cfg->num_layers && ok) {
        ok = bn_layer_wire(m, w, cfg, g, i);
        i++;
    }
    return ok;
}

static int bn_model_build(struct bn_model * m, struct bn_ctx * g,
                          const struct bn_config * cfg, struct bn_weights * w) {
    memset(m, 0, sizeof(*m));
    m->g   = g;
    m->cfg = *cfg;
    int ok = bn_model_wire_globals(m, w, cfg)
          && bn_model_wire_layers(m, w, cfg, g);
    if (ok) {
        m->cfg.has_gate_proj = (m->layers[0].gt_w != NULL);
        m->logits_staging = g->be->ops->buf_new(g->be,
            (size_t)cfg->vocab_size * 4, BN_BUF_SHARED);
    }
    return ok ? 0 : -1;
}

static void bn_kvset_reset(struct bn_kv * kvs, uint32_t num_layers) {
    for (uint32_t i = 0; i < num_layers; i++) { kvs[i].seq_len = 0; }
}

static void bn_model_reset_kv(struct bn_model * m) {
    bn_kvset_reset(m->kvs, m->cfg.num_layers);
}

// Optional diagnostic dump of an intermediate hidden state. NULL = normal
// forward; set when bisecting per-layer divergence against a reference
// implementation.
//
// layer convention:
//   -2                   -> post-embedding hidden, before block 0
//   0 .. num_layers-1    -> after block <layer> (or, when stage != 0,
//                           an intermediate point WITHIN block <layer>)
//   num_layers           -> after final_norm (input to lm_head)
//
// stage selects the sub-point inside a layer (only used when 0 <= layer
// < num_layers). 0 means whole-block output (same as old convention).
// Other values map to:
//   1 = post-input-norm   (== llama 'attn_norm-L')
//   2 = post-attn         (after o_proj, before post-attn-norm)
//   3 = post-attn-pnorm   (== llama 'attn_post_norm-L')
//   4 = post-attn-resid   (== llama 'sa_out-L')
//   5 = post-ffn-norm     (== llama 'ffn_norm-L')
//   6 = post-ffn          (after FFN, before post-ffn-norm)
//   7 = post-ffn-pnorm    (== llama 'ffn_post_norm-L')

struct bn_dump_hidden {
    int       layer;
    int       stage;
    float *   dst;
    size_t    cap;
    int       done;
    size_t    bytes_captured;   // populated by the helper; equals 0 until
                                // a capture happens, then floor-of-cap.
};

// File-scope pointer used by bn_transformer_block (and bn_model_forward)
// to publish the requested dump without threading a new parameter through
// every helper. Set by bn_model_forward at entry, cleared at exit; only
// ever read when running a diagnostic dump (NULL on the hot path).

static struct bn_dump_hidden * g_active_dump = NULL;

// Per-active-dump scratch the helper stashes its blit destination in.
// session_commit_wait frees the session, so we can't read host-side
// mid-graph; instead we acquire a SHARED staging buffer here, blit into
// it via the current session, and copy the bytes out at the end of
// bn_model_forward once the final commit_wait has resolved.

static bn_buf * g_active_dump_staging = NULL;
static size_t   g_active_dump_bytes   = 0;

// If the active dump targets (layer, stage), schedule a blit of the
// last-token slice of `buf` into a fresh staging buffer and mark the
// request as captured. Safe to call with no active dump or when already
// captured — both early-out.

static void bn_dump_maybe_capture(struct bn_ctx * g, bn_session * s,
                                  bn_buf * buf, int layer, int stage,
                                  uint32_t n_tokens, uint32_t H) {
    struct bn_dump_hidden * d = g_active_dump;
    if (!d || d->done) return;
    if (d->layer != layer || d->stage != stage) return;
    size_t want = (size_t)H * sizeof(float);
    if (d->cap < want) {
        fatal("bn_dump_maybe_capture: cap %zu < required %zu", d->cap, want);
    }
    g_active_dump_staging = bn_pool_acquire(g->pool, (uint64_t)H * 4, BN_BUF_SHARED);
    size_t off = (size_t)(n_tokens - 1) * (size_t)H * 4;
    g->be->ops->session_blit(s, buf, off, g_active_dump_staging, 0, want);
    g_active_dump_bytes = want;
    d->bytes_captured   = want;
    d->done = 1;
}

// Variant that captures a custom byte slice. Used by bn_attention to
// dump first-head slices of Q/K/V buffers (layout [n_tokens, NH, HD])
// without needing the dst buffer to be hidden_size-wide. Caller computes
// byte_offset (e.g. (n-1)*NH*HD*4 for last-token, head 0) and n_bytes
// (HD*4 for one head). The captured floats land in dst[0..n_bytes/4-1].

static void bn_dump_maybe_capture_slice(struct bn_ctx * g, bn_session * s,
                                        bn_buf * buf, int layer, int stage,
                                        size_t byte_offset, size_t n_bytes) {
    struct bn_dump_hidden * d = g_active_dump;
    if (!d || d->done) return;
    if (d->layer != layer || d->stage != stage) return;
    if (d->cap < n_bytes) {
        fatal("bn_dump_maybe_capture_slice: cap %zu < required %zu",
              d->cap, n_bytes);
    }
    g_active_dump_staging = bn_pool_acquire(g->pool, n_bytes, BN_BUF_SHARED);
    g->be->ops->session_blit(s, buf, byte_offset, g_active_dump_staging, 0, n_bytes);
    g_active_dump_bytes = n_bytes;
    d->bytes_captured   = n_bytes;
    d->done = 1;
}

static int bn_model_forward(struct bn_model * m, struct bn_kv * kvs,
                            const uint32_t * tokens, uint32_t n,
                            float * out_logits,
                            const struct bn_dump_hidden * dump) {
    struct bn_ctx * g = m->g;
    // Each layer's KV grows by n this pass; the per-layer buffers are sized
    // for max_seq_len at bn_kv_init, so appending past it is a heap/device
    // overflow. The caller's context-window guard keeps us clear, so a
    // crossing is a programmer error -- abort loudly, never blit past. The
    // cap is per-KV-set, so a small analysis context aborts at its own size.
    uint32_t kv_pos = (m->cfg.num_layers > 0) ? kvs[0].seq_len : 0;
    uint32_t kv_cap = (m->cfg.num_layers > 0) ? kvs[0].max_seq_len
                                              : m->cfg.max_pos;
    if ((uint64_t)kv_pos + n > kv_cap) {
        fatal("KV overflow: pos %u + %u > max %u", kv_pos, n, kv_cap);
    }
    bn_session * s = g->be->ops->session_begin(g->be, g->pipes);
    bn_buf * tok_buf = bn_pool_acquire(g->pool, (uint64_t)n * 4, BN_BUF_SHARED);
    memcpy(g->be->ops->buf_contents(tok_buf), tokens, (size_t)n * 4);
    uint32_t H = m->cfg.hidden_size;
    bn_buf * hidden = bn_pool_acquire(g->pool, (uint64_t)n * H * 4, BN_BUF_SHARED);
    {
        struct p_embed pp = { n, H, m->cfg.vocab_size, m->cfg.embed_scale };
        bn_buf * bindings[] = { tok_buf, m->embed_tokens, hidden };
        struct bn_dispatch job = {
            .pipe = BPI_EMBEDDING, .label = "embedding",
            .bindings = bindings, .n_bindings = 3,
            .params_binding = 3, .params_bytes = &pp, .params_size = sizeof pp,
            .gx = DIV_CEIL(n * H, 256), .gy = 1, .gz = 1,
        };
        bn_dispatch_compute(g, s, &job);
    }
    // Publish the dump request so bn_transformer_block can capture
    // intermediate stages via bn_dump_maybe_capture. Both pointers are
    // file-scope; we clear them at function exit so the hot path stays
    // NULL-checked-and-early-out.
    if (dump) {
        g_active_dump         = (struct bn_dump_hidden *)dump;
        g_active_dump_staging = NULL;
        ((struct bn_dump_hidden *)dump)->done = 0;
    }
    // Post-embedding sentinel: layer = -2, stage ignored.
    bn_dump_maybe_capture(g, s, hidden, -2, 0, n, H);
    for (uint32_t i = 0; i < m->cfg.num_layers; i++) {
        struct bn_layer_w * L = &m->layers[i];
        // Future hybrid: switch on L->kind for SSM blocks. Today always
        // transformer.
        bn_buf * next = bn_transformer_block(g, s, hidden, n, &m->cfg,
            &kvs[i],
            L->input_ln, L->post_ln,
            L->q_w, L->q_s, L->k_w, L->k_s, L->v_w, L->v_s,
            L->o_w, L->o_s, L->o_norm,
            L->up_w, L->up_s, L->dn_w, L->dn_s, L->dn_norm,
            L->gt_w, L->gt_s,
            L->qkv_w, L->qkv_s, L->up_gate_w, L->up_gate_s,
            L->q_norm, L->k_norm,
            L->post_attn_w, L->post_ffn_w,
            L->quant_qkv, L->quant_o, L->quant_up_gate, L->quant_dn,
            i);
        bn_pool_release(g->pool, hidden);
        hidden = next;
        kvs[i].seq_len += n;
        // Whole-block output: layer = i, stage = 0.
        bn_dump_maybe_capture(g, s, hidden, (int)i, 0, n, H);
    }
    bn_buf * normed = bn_rmsnorm(g, s, hidden, m->final_norm,
                                 n, H, m->cfg.rms_eps, "final_norm");
    bn_pool_release(g->pool, hidden);
    // After-final-norm sentinel: layer = num_layers, stage = 0.
    bn_dump_maybe_capture(g, s, normed, (int)m->cfg.num_layers, 0, n, H);
    // Slice last token for LM head.
    bn_buf * last;
    if (n > 1) {
        last = bn_pool_acquire(g->pool, H * 4, BN_BUF_SHARED);
        g->be->ops->session_blit(s, normed, (size_t)(n - 1) * H * 4, last, 0, H * 4);
        bn_pool_release(g->pool, normed);
    } else {
        last = normed;
    }
    uint32_t V = m->cfg.vocab_size;
    bn_buf * logits = bn_pool_acquire(g->pool, (uint64_t)V * 4, BN_BUF_SHARED);
    {
        bn_buf * weight = m->lm_head_w ? m->lm_head_w : m->embed_tokens;
        struct p_f32_mm pp = { 1, V, H };
        bn_buf * bindings[] = { last, weight, logits };
        uint32_t total = V;
        struct bn_dispatch job = {
            .pipe = BPI_F32_MATMUL, .label = "lm_head",
            .bindings = bindings, .n_bindings = 3,
            .params_binding = 3, .params_bytes = &pp, .params_size = sizeof pp,
            .gx = total < 65535 ? total : 65535,
            .gy = DIV_CEIL(total, 65535),
            .gz = 1,
        };
        bn_dispatch_compute(g, s, &job);
    }
    bn_pool_release(g->pool, last);
    g->be->ops->session_blit(s, logits, 0, m->logits_staging, 0, (size_t)V * 4);
    g->be->ops->session_commit_wait(s);
    bn_prof_resolve_after_wait(g);
    bn_pool_release(g->pool, logits);
    bn_pool_release(g->pool, tok_buf);
    memcpy(out_logits, g->be->ops->buf_contents(m->logits_staging),
           (size_t)V * 4);
    // Diagnostic dump readback (must happen after the final commit_wait
    // so the staging blit is observed). out_logits is still computed
    // above so callers don't have to special-case the dump path.
    if (dump && g_active_dump_staging) {
        memcpy(dump->dst, g->be->ops->buf_contents(g_active_dump_staging),
               g_active_dump_bytes);
        bn_pool_release(g->pool, g_active_dump_staging);
    }
    if (dump && !dump->done) {
        trace(warn, "bn_model_forward: dump request (layer=%d stage=%d) "
              "never matched; dst buffer untouched", dump->layer, dump->stage);
    }
    g_active_dump         = NULL;
    g_active_dump_staging = NULL;
    return 0;
}

// ============================================================================
// Public llm surface
// ============================================================================

struct llm {
    struct bn_ctx      gpu;
    struct bn_config   cfg;
    struct bn_weights  weights;
    struct bn_model    model;
    struct tokenizer   tok;
    struct llm_config  llm_cfg;
    struct llm_sampler sampler;
    struct rng         rng;
    struct gguf        gguf_handle;
};

static int llm_init_backend(struct llm * l, enum llm_backend choice) {
    // Resolve AUTO. Honour BN_BACKEND env override.
    const char * env = getenv("BN_BACKEND");
    if (env && *env) {
        if (strcmp(env, "metal") == 0) {
            choice = LLM_BACKEND_METAL;
        } else if (strcmp(env, "simd") == 0) {
            choice = LLM_BACKEND_SIMD;
        }
    }
    if (choice == LLM_BACKEND_AUTO) {
#if defined(__APPLE__) && defined(__arm64__)
        choice = LLM_BACKEND_METAL;
#else
        choice = LLM_BACKEND_SIMD;
#endif
    }
    bn_backend * be = NULL;
    if (choice == LLM_BACKEND_METAL) {
        be = bn_backend_metal_create();
    } else if (choice == LLM_BACKEND_SIMD) {
        be = bn_backend_simd_create();
    }
    if (!be) {
        trace(error, "backend init failed (choice=%d)", (int)choice);
        return 0;
    }
    l->gpu.be                = be;
    l->gpu.max_buffer_length = be->ops->max_buffer_length(be);
    l->gpu.pool              = (struct bn_pool *)core_oom(
        calloc(1, sizeof(struct bn_pool)));
    bn_pool_init(l->gpu.pool, be);
    l->gpu.prof              = (struct bn_prof_state *)core_oom(
        calloc(1, sizeof(struct bn_prof_state)));
    bn_prof_init(l->gpu.prof);
    return 1;
}

static int llm_init_gguf(struct llm * l, const char * model) {
    int ok = (gguf_open(&l->gguf_handle, model) == 0);
    if (ok) {
        bn_config_from_gguf(&l->cfg, &l->gguf_handle);
    } else {
        trace(error, "GGUF open failed");
    }
    return ok;
}

static int llm_init_pipes(struct llm * l, const char * resource_path) {
    l->gpu.pipes = l->gpu.be->ops->pipes_create(l->gpu.be, resource_path);
    if (!l->gpu.pipes) {
        trace(error, "pipeline cache init failed (resource=%s)",
              resource_path ? resource_path : "<none>");
        return 0;
    }
    return 1;
}

static int llm_init_weights(struct llm * l) {
    trace_rss("before weights upload");
    int ok = (bn_weights_upload(&l->weights, &l->gpu, &l->gguf_handle, &l->cfg) == 0);
    if (!ok) trace(error, "weight upload failed");
    trace_rss("after  weights upload");
    return ok;
}

static int llm_init_model(struct llm * l) {
    trace_rss("before model build");
    int ok = (bn_model_build(&l->model, &l->gpu, &l->cfg, &l->weights) == 0);
    if (!ok) trace(error, "model build failed");
    trace_rss("after  model build");
    return ok;
}

static int llm_init_tokenizer(struct llm * l) {
    l->llm_cfg.vocab_size = (int32_t)l->cfg.vocab_size;
    l->llm_cfg.bos_id     = (int32_t)gguf_kv_u32(&l->gguf_handle,
                                                 "tokenizer.ggml.bos_token_id", 1);
    l->llm_cfg.eos_id     = (int32_t)gguf_kv_u32(&l->gguf_handle,
                                                 "tokenizer.ggml.eos_token_id", 2);
    trace_rss("before tokenizer load");
    int ok = (tokenizer_load(&l->tok, &l->gguf_handle, &l->llm_cfg) == 0);
    trace_rss("after  tokenizer load");
    if (!ok) {
        trace(error, "tokenizer load failed");
    } else {
/*
        const char * act_name =
            l->cfg.activation == BN_ACT_RELU2 ? "ReLU^2" :
            l->cfg.activation == BN_ACT_GELU  ? "GELU"   : "SiLU";
        (void)act_name; // read only by the commented-out probe trace below
        trace(info, "arch=%d arch_activation=%s rope_theta=%.1f rms_eps=%.2e "
                 "head_dim=%u qk_norm=%d post_attn=%d post_ffn=%d embed_scale=%.3f "
                 "swin=%u bos=%d eos=%d",
                 (int)l->cfg.arch, act_name,
                 (double)l->cfg.rope_theta, (double)l->cfg.rms_eps,
                 l->cfg.head_dim,
                 (int)l->cfg.qk_norm, (int)l->cfg.post_attn_norm, (int)l->cfg.post_ffn_norm,
                 (double)l->cfg.embed_scale, l->cfg.sliding_window,
                 l->llm_cfg.bos_id, l->llm_cfg.eos_id);
*/
        struct llm_tokens probe = {0};
        tokenizer_encode(&l->tok,
            "<|im_start|>user\nHello World<|im_end|>\n<|im_start|>assistant\n",
            &probe);
        struct chars probe_str = {0};
        chars_printf(&probe_str, "probe encode (%zu ids):", probe.count);
        for (size_t i = 0; i < probe.count && i < 20; i++) {
            chars_printf(&probe_str, " %d", probe.data[i]);
        }
        trace(debug, "%s", probe_str.data);
        chars_free(&probe_str);
        llm_tokens_free(&probe);
    }
    return ok;
}

// One-time Metal pipeline warmup (n=1 and n=2 dispatches, discarded). Done
// once at create — NOT per generate — so it never clobbers a live KV context.

static void bn_warmup(struct llm * l) {
    float * logits = (float *)malloc(l->cfg.vocab_size * sizeof(float));
    if (!logits) { return; }
    uint32_t bos = (uint32_t)l->llm_cfg.bos_id;
    uint32_t w1[1] = { bos };
    bn_model_reset_kv(&l->model);
    bn_model_forward(&l->model, l->model.kvs, w1, 1, logits, NULL);
    uint32_t w2[2] = { bos, bos };
    bn_model_reset_kv(&l->model);
    bn_model_forward(&l->model, l->model.kvs, w2, 2, logits, NULL);
    bn_model_reset_kv(&l->model);
    free(logits);
}

int llm_init(struct llm * l, const char * model, enum llm_backend backend,
             const char * metal) {
    memset(l, 0, sizeof(*l));
    int ok = llm_init_backend(l, backend);
    if (ok) {
        ok = llm_init_gguf(l, model)
          && llm_init_pipes(l, metal)
          && llm_init_weights(l)
          && llm_init_model(l);
    }
    if (ok) { ok = llm_init_tokenizer(l); }
    if (ok) {
        l->sampler = llm_sampler_defaults();
        l->sampler.repetition_penalty = 1.0f;
        rng_seed(&l->rng, (uint64_t)time(NULL));
        bn_warmup(l);   // prime Metal pipelines once; leaves KV empty
        trace(info, "ready");
    }
    return ok ? 0 : -1;
}

void llm_free(struct llm * l) {
    tokenizer_free(&l->tok);
    if (l->gpu.pipes) {
        l->gpu.be->ops->pipes_destroy(l->gpu.pipes);
        l->gpu.pipes = NULL;
    }
    if (l->model.logits_staging) l->gpu.be->ops->buf_release(l->model.logits_staging);
    free(l->model.layers);
    free(l->model.kvs);
    free(l->weights.entries);
    if (l->gpu.prof && l->gpu.prof->counter_buf) {
        l->gpu.be->ops->counter_buf_release(l->gpu.be, l->gpu.prof->counter_buf);
        l->gpu.prof->counter_buf = NULL;
    }
    gguf_close(&l->gguf_handle);
    if (l->gpu.pool) {
        bn_pool_destroy(l->gpu.pool);
        free(l->gpu.pool);
        l->gpu.pool = NULL;
    }
    if (l->gpu.prof) {
        free(l->gpu.prof);
        l->gpu.prof = NULL;
    }
    if (l->gpu.be) {
        l->gpu.be->ops->destroy(l->gpu.be);
        l->gpu.be = NULL;
    }
}

void llm_tokenize(struct llm * l, const char * text, bool add_bos,
                         uint32_t **out_ids, size_t * out_n) {
    struct llm_tokens t = {0};
    if (add_bos) llm_tokens_put(&t, l->llm_cfg.bos_id);
    tokenizer_encode(&l->tok, text, &t);
    *out_n = t.count;
    *out_ids = t.count
        ? (uint32_t *)core_oom(malloc(t.count * sizeof(uint32_t)))
        : NULL;
    for (size_t i = 0; i < t.count; i++) (*out_ids)[i] = (uint32_t)t.data[i];
    llm_tokens_free(&t);
}

void llm_detokenize_one(struct llm * l, uint32_t id,
                               char **out, size_t * out_len) {
    struct chars piece = {0};
    tokenizer_decode_one(&l->tok, (int32_t)id, &piece);
    if (piece.count == 0) {
        *out = NULL;
        *out_len = 0;
        chars_free(&piece);
    } else {
        *out = (char *)core_oom(malloc(piece.count));
        memcpy(*out, piece.data, piece.count);
        *out_len = piece.count;
        chars_free(&piece);
    }
}

// Returns the vocab id of `s` ONLY if `s` is a registered single-token
// special — otherwise -1. The specials list is the authoritative source:
// it pairs the user-facing string ('<|im_end|>', '<end_of_turn>') with
// the vocab id the tokenizer would emit for that exact special. We check
// it first because BPE / SP vocab strings can store the special under a
// remapped representation that doesn't equal the input byte-for-byte.
// Without this restriction, asking for '<|im_end|>' against a Gemma
// vocab would fall through tokenizer_encode and return the id of '<'
// (the first byte-fallback piece), wrongly truncating decode on the
// first '<' character.

static int32_t llm_token_id(const struct llm * l, const char * s) {
    size_t slen = strlen(s);
    for (int32_t i = 0; i < l->tok.n_specials; i++) {
        if ((size_t)l->tok.specials[i].len == slen
         && memcmp(l->tok.specials[i].str, s, slen) == 0) {
            return l->tok.specials[i].id;
        }
    }
    return -1;
}

int32_t  llm_bos_id(const struct llm * l)    { return l->llm_cfg.bos_id; }
int32_t  llm_eos_id(const struct llm * l)    { return l->llm_cfg.eos_id; }
uint32_t llm_vocab_size(const struct llm * l) { return l->cfg.vocab_size; }

const char * llm_backend_name(const struct llm * l) {
    return (l && l->gpu.be) ? l->gpu.be->ops->name : "uninitialized";
}

// Cast our internal bn_arch enum to the public llm_arch surface. The
// numbering matches by convention — include/llm.h's enum llm_arch is
// kept in sync with src/llm.c's enum bn_arch (see comment there). If
// the numbering ever drifts, Chat.swift's per-arch dispatch routes
// through the wrong arm and surfaces immediately at runtime.

enum llm_arch llm_arch(const struct llm * l) {
    return (enum llm_arch)l->cfg.arch;
}

// Idempotently bring up GPU timestamp profiling. No-op if already enabled
// or if the backend lacks timestamp support (SIMD always).

static void bn_profile_enable(struct llm * l) {
    struct bn_prof_state * prof = l->gpu.prof;
    if (!prof->counter_buf) {
        if (!l->gpu.be->ops->supports_timestamps(l->gpu.be)) {
            trace(warn, "backend (%s) lacks timestamp sampling — --profile ignored",
                  l->gpu.be->ops->name);
        } else {
            prof->counter_buf = l->gpu.be->ops->counter_buf_new(l->gpu.be, 2 * BN_LOG_CAP);
            if (!prof->counter_buf) {
                trace(warn, "counter sample buffer unavailable — --profile ignored");
            } else {
                uint64_t cpu0, gpu0, cpu1, gpu1;
                l->gpu.be->ops->sample_cpu_gpu_ticks(l->gpu.be, &cpu0, &gpu0);
                usleep((useconds_t)10 * 1000u); // 10ms
                l->gpu.be->ops->sample_cpu_gpu_ticks(l->gpu.be, &cpu1, &gpu1);
                uint64_t dcpu = cpu1 - cpu0, dgpu = gpu1 - gpu0;
                if (dgpu > 0) {
                    prof->ticks_num = dcpu;
                    prof->ticks_den = dgpu;
                }
                trace(info, "--profile: GPU timestamps enabled (%.4f CPU-ns per GPU-tick)",
                         (double)prof->ticks_num / (double)prof->ticks_den);
            }
        }
    }
}

static size_t llm_run(struct llm * l, struct bn_kv * kvs,
                           const uint32_t * prompt_ids, size_t n_prompt,
                           const struct llm_options * opts,
                           int (*on_token)(void * u, const char * text, size_t len),
                           void * userdata,
                           struct llm_metrics * metrics, bool reset) {
    trace_rss("llm_run entry");
    if (opts->profile) bn_profile_enable(l);
    struct llm_sampler sampler = l->sampler;
    sampler.temperature        = opts->temperature;
    sampler.top_k              = opts->top_k;
    sampler.repetition_penalty = opts->repeat_penalty;
    sampler.repetition_window  = opts->repeat_window;
    struct rng rng;
    rng_seed(&rng, opts->seed ? opts->seed : (uint64_t)time(NULL));
    if (trace_min_level() <= trace_level_debug) {
        struct chars dbg = {0};
        chars_printf(&dbg, "prompt %zu ids; first 10:", n_prompt);
        for (size_t i = 0; i < n_prompt && i < 10; i++) {
            chars_printf(&dbg, " %u", prompt_ids[i]);
        }
        trace(debug, "%s", dbg.data);
        chars_free(&dbg);
    }
    // Stateless turn resets the KV; stateful continue (reset=false) appends at
    // the current position. Pipeline warmup runs once in llm_init, not here, so
    // it never clobbers a live KV context.
    if (reset) { bn_kvset_reset(kvs, l->cfg.num_layers); }
    // Turn-terminator stop ids. llm_token_id returns -1 when a marker
    // isn't a single-vocab-entry, which never matches a real next token —
    // so checking both BitNet's '<|im_end|>' and Gemma's '<end_of_turn>'
    // costs one extra integer compare per token and naturally falls
    // through on the model that lacks one of them.
    int32_t im_end       = llm_token_id(l, "<|im_end|>");
    int32_t end_of_turn  = llm_token_id(l, "<end_of_turn>");
    float * logits_data =
        (float *)core_oom(malloc(l->cfg.vocab_size * sizeof(float)));
    struct llm_tokens generated = {0};
    size_t produced = 0;
    bn_prof_reset(l->gpu.prof);
    struct timespec t_prefill_start, t_prefill_end;
    clock_gettime(CLOCK_MONOTONIC, &t_prefill_start);
    int prefill_ok = (bn_model_forward(&l->model, kvs, prompt_ids,
                                       (uint32_t)n_prompt, logits_data,
                                       NULL) == 0);
    clock_gettime(CLOCK_MONOTONIC, &t_prefill_end);
    double prefill_dt = (t_prefill_end.tv_sec - t_prefill_start.tv_sec)
        + (t_prefill_end.tv_nsec - t_prefill_start.tv_nsec) / 1e9;
    if (opts->profile) bn_prof_dump(l->gpu.prof, "prefill");
    int decoded = 0;
    double decode_dt = 0;
    if (prefill_ok) {
        bn_prof_reset(l->gpu.prof);
        struct timespec t_decode_start, t_decode_end;
        clock_gettime(CLOCK_MONOTONIC, &t_decode_start);
        int32_t step = 0;
        int32_t next = -1;
        double  cb_dt = 0;
        // cb_dt time inside on_token (e.g. TTS playback blocks
        // the decode thread); excluded so tg = compute.
        while (step < opts->max_tokens && next != l->llm_cfg.eos_id &&
               (im_end < 0 || next != im_end) &&
               (end_of_turn < 0 || next != end_of_turn)) {
            if (opts->temperature <= 0.0f) {
                next = 0;
                float best = logits_data[0];
                for (int32_t i = 1; i < (int32_t)l->cfg.vocab_size; i++) {
                    if (logits_data[i] > best) {
                        best = logits_data[i]; next = i;
                    }
                }
            } else {
                struct tensor t = { .data = logits_data,
                    .shape = { l->cfg.vocab_size, 0, 0, 0 }, .ndim = 1 };
                next = sample_with(&t, &sampler, &rng, generated.data,
                                   (int32_t)generated.count);
            }
            if (next != l->llm_cfg.eos_id && (im_end < 0 || next != im_end) &&
                    (end_of_turn < 0 || next != end_of_turn)) {
                llm_tokens_put(&generated, next);
                struct chars piece = {0};
                tokenizer_decode_one(&l->tok, next, &piece);
                for (size_t i = 0; i < piece.count; i++) {
                    if (piece.data[i] == '\r') piece.data[i] = ' ';
                }
                bool is_special = false;
                for (int32_t i = 0; i < l->tok.n_specials; i++) {
                    if ((int32_t)l->tok.specials[i].id == next) {
                        is_special = true;
                        break;
                    }
                }
                bool show = !is_special ||
                            trace_min_level() <= trace_level_debug;
                int abort_req = 0;
                if (on_token && show) {
                    struct timespec cb0, cb1;
                    clock_gettime(CLOCK_MONOTONIC, &cb0);
                    abort_req = on_token(userdata, piece.data, piece.count);
                    clock_gettime(CLOCK_MONOTONIC, &cb1);
                    cb_dt += (cb1.tv_sec - cb0.tv_sec) +
                             (cb1.tv_nsec - cb0.tv_nsec) / 1e9;
                }
                chars_free(&piece);
                decoded++;
                produced++;
                if (abort_req) {
                    next = l->llm_cfg.eos_id;
                } else {
                    uint32_t nxt = (uint32_t)next;
                    if (bn_model_forward(&l->model, kvs, &nxt, 1,
                                         logits_data, NULL) != 0) {
                        next = l->llm_cfg.eos_id;
                    }
                }
            }
            step++;
        }
        clock_gettime(CLOCK_MONOTONIC, &t_decode_end);
        decode_dt = (t_decode_end.tv_sec - t_decode_start.tv_sec)
            + (t_decode_end.tv_nsec - t_decode_start.tv_nsec) / 1e9
            - cb_dt;   // subtract on_token (TTS playback) so tg = compute rate
        if (decode_dt < 0) { decode_dt = 0; }
        trace(info, "prefill %5zut %6.3fs %5.1f tps | decode %4dt %6.3fs %5.1f tps",
              n_prompt, prefill_dt,
              n_prompt / (prefill_dt > 0 ? prefill_dt : 1),
              decoded, decode_dt,
              decoded / (decode_dt > 0 ? decode_dt : 1));
        if (opts->profile) bn_prof_dump(l->gpu.prof, "decode");
    }
    if (metrics) {
        metrics->prefill_tokens  = n_prompt;
        metrics->prefill_seconds = prefill_dt;
        metrics->decode_tokens   = (size_t)decoded;
        metrics->decode_seconds  = decode_dt;
    }
    free(logits_data);
    llm_tokens_free(&generated);
    trace_rss("llm_run exit");
    return produced;
}

size_t llm_generate(struct llm * l, const uint32_t * prompt_ids, size_t n_prompt,
                    const struct llm_options * opts,
                    int (*on_token)(void * u, const char * text, size_t len),
                    void * userdata, struct llm_metrics * metrics) {
    return llm_run(l, l->model.kvs, prompt_ids, n_prompt, opts,
                   on_token, userdata, metrics, true);
}

// Stateful continuation: append prompt_ids at the current KV position and
// decode, WITHOUT resetting. The conversation lives in the KV across turns.
size_t llm_generate_continue(struct llm * l, const uint32_t * prompt_ids, size_t n_prompt,
                             const struct llm_options * opts,
                             int (*on_token)(void * u, const char * text, size_t len),
                             void * userdata, struct llm_metrics * metrics) {
    return llm_run(l, l->model.kvs, prompt_ids, n_prompt, opts,
                   on_token, userdata, metrics, false);
}

// Current KV length in tokens (all layers advance in lockstep).
uint32_t llm_position(const struct llm * l) {
    return (l->cfg.num_layers > 0) ? l->model.kvs[0].seq_len : 0;
}

uint32_t llm_context_max(const struct llm * l) { return l->cfg.max_pos; }

// Discard KV beyond `pos` — O(layers), no copy; stale bytes are overwritten on
// the next append. The mark/rewind checkpoint primitive.
void llm_rewind(struct llm * l, uint32_t pos) {
    for (uint32_t i = 0; i < l->cfg.num_layers; i++) {
        struct bn_kv * kv = &l->model.kvs[i];
        kv->seq_len = (pos <= kv->max_seq_len) ? pos : kv->max_seq_len;
    }
}

// Prefill-only: append `ids` to the KV without decoding (lay down a system
// prompt to mark/save). Returns 0 on success.

static int llm_feed_kvs(struct llm * l, struct bn_kv * kvs,
                        const uint32_t * ids, size_t n) {
    int rc = 0;
    if (n > 0) {
        float * logits = (float *)malloc(l->cfg.vocab_size * sizeof(float));
        if (logits == NULL) {
            rc = -1;
        } else {
            rc = bn_model_forward(&l->model, kvs, ids, (uint32_t)n,
                                  logits, NULL);
            free(logits);
        }
    }
    return rc;
}

int llm_feed(struct llm * l, const uint32_t * ids, size_t n) {
    return llm_feed_kvs(l, l->model.kvs, ids, n);
}

// On-disk KV snapshot. The header carries a config fingerprint so a blob from a
// different model (e.g. 1B vs 3B: differing layers/hidden) is rejected on load,
// plus a variable-length `tag` (the prompt text the KV was built from) so a
// changed system prompt is detected and the context regenerated.
// Layout: [header][tag bytes][per-layer key+value].

struct llm_state_hdr {
    char     magic[8];
    uint32_t version;
    uint32_t num_layers;
    uint32_t num_kv_heads;
    uint32_t head_dim;
    uint32_t dtype_bytes;   // 4 = fp32 KV
    uint32_t vocab_size;
    uint32_t hidden_size;
    uint32_t max_pos;
    uint32_t position;
    uint32_t tag_len;       // bytes of prompt text following the header
};

// The KV-set is a parameter so the same blob format serves both the main
// conversation (l->model.kvs) and an extra context (llm_ctx). max_pos in the
// header is the KV-set's own capacity, so a main blob and an analysis blob
// never cross-load even though they share the model fingerprint.

static int llm_state_save_kvs(const struct llm * l, struct bn_kv * kvs,
                              const char * path, const char * tag) {
    FILE * f = fopen(path, "wb");
    if (!f) { return -1; }
    uint32_t hd  = bn_head_dim(&l->cfg);
    uint32_t pos = (l->cfg.num_layers > 0) ? kvs[0].seq_len : 0;
    uint32_t cap = (l->cfg.num_layers > 0) ? kvs[0].max_seq_len : l->cfg.max_pos;
    uint32_t tn  = tag ? (uint32_t)strlen(tag) : 0;
    struct llm_state_hdr h = {0};
    memcpy(h.magic, "FROGKV2", 7);
    h.version = 2;
    h.num_layers = l->cfg.num_layers; h.num_kv_heads = l->cfg.num_kv_heads;
    h.head_dim = hd; h.dtype_bytes = 4;
    h.vocab_size = l->cfg.vocab_size; h.hidden_size = l->cfg.hidden_size;
    h.max_pos = cap; h.position = pos; h.tag_len = tn;
    size_t bytes = (size_t)pos * l->cfg.num_kv_heads * hd * 4;
    int ok = fwrite(&h, sizeof h, 1, f) == 1
          && (tn == 0 || fwrite(tag, 1, tn, f) == tn);
    for (uint32_t i = 0; ok && i < l->cfg.num_layers; i++) {
        const struct bn_kv * kv = &kvs[i];
        const void * k = l->gpu.be->ops->buf_contents(kv->key);
        const void * v = l->gpu.be->ops->buf_contents(kv->value);
        ok = k && v
          && fwrite(k, 1, bytes, f) == bytes
          && fwrite(v, 1, bytes, f) == bytes;
    }
    fclose(f);
    return ok ? 0 : -1;
}

// Loads only if the config fingerprint AND `expect_tag` match (NULL/empty tag
// accepts any). Returns non-zero otherwise — caller re-prefills and re-saves.

static int llm_state_load_kvs(struct llm * l, struct bn_kv * kvs,
                              const char * path, const char * expect_tag) {
    FILE * f = fopen(path, "rb");
    if (!f) { return -1; }
    struct llm_state_hdr h = {0};
    uint32_t hd  = bn_head_dim(&l->cfg);
    uint32_t cap = (l->cfg.num_layers > 0) ? kvs[0].max_seq_len : l->cfg.max_pos;
    int ok = fread(&h, sizeof h, 1, f) == 1
          && memcmp(h.magic, "FROGKV2", 7) == 0 && h.version == 2
          && h.num_layers == l->cfg.num_layers
          && h.num_kv_heads == l->cfg.num_kv_heads
          && h.head_dim == hd && h.dtype_bytes == 4
          && h.vocab_size == l->cfg.vocab_size
          && h.hidden_size == l->cfg.hidden_size
          && h.max_pos == cap
          && h.position <= cap;
    // Tag must match the caller's expectation (the current prompt text).
    if (ok) {
        uint32_t want = expect_tag ? (uint32_t)strlen(expect_tag) : 0;
        char * got = h.tag_len ? (char *)malloc(h.tag_len) : NULL;
        ok = (h.tag_len == 0 || (got && fread(got, 1, h.tag_len, f) == h.tag_len))
          && h.tag_len == want
          && (want == 0 || memcmp(got, expect_tag, want) == 0);
        free(got);
    }
    size_t bytes = ok ? (size_t)h.position * l->cfg.num_kv_heads * hd * 4 : 0;
    for (uint32_t i = 0; ok && i < l->cfg.num_layers; i++) {
        struct bn_kv * kv = &kvs[i];
        void * k = l->gpu.be->ops->buf_contents(kv->key);
        void * v = l->gpu.be->ops->buf_contents(kv->value);
        ok = k && v
          && fread(k, 1, bytes, f) == bytes
          && fread(v, 1, bytes, f) == bytes;
        if (ok) { kv->seq_len = h.position; }
    }
    fclose(f);
    return ok ? 0 : -1;
}

int llm_state_save(const struct llm * l, const char * path, const char * tag) {
    return llm_state_save_kvs(l, l->model.kvs, path, tag);
}

int llm_state_load(struct llm * l, const char * path, const char * expect_tag) {
    return llm_state_load_kvs(l, l->model.kvs, path, expect_tag);
}

// ============================================================================
// Shared-weights extra contexts (declared in include/llm/llm.h)
// ============================================================================
// A context is just another per-layer KV set over the already-loaded weights
// and pipelines. The model is stateless; only the KV is per-conversation, so
// a small analysis context costs a KV, not a second model. Compute serializes
// on the one backend, so calls on different contexts must not overlap; the
// caller (Swift) keeps them on its own serial queues.

struct llm_ctx {
    struct bn_kv * kvs;
    uint32_t       num_layers;
};

struct llm_ctx * llm_ctx_create(struct llm * l, uint32_t max_tokens) {
    struct llm_ctx * c = (struct llm_ctx *)core_oom(calloc(1, sizeof *c));
    c->num_layers = l->cfg.num_layers;
    c->kvs = (struct bn_kv *)core_oom(
        calloc(c->num_layers, sizeof *c->kvs));
    for (uint32_t i = 0; i < c->num_layers; i++) {
        bn_kv_init(&c->kvs[i], &l->gpu, &l->cfg, max_tokens);
    }
    return c;
}

void llm_ctx_destroy(struct llm * l, struct llm_ctx * c) {
    if (c != NULL) {
        for (uint32_t i = 0; i < c->num_layers; i++) {
            l->gpu.be->ops->buf_release(c->kvs[i].key);
            l->gpu.be->ops->buf_release(c->kvs[i].value);
        }
        free(c->kvs);
        free(c);
    }
}

uint32_t llm_ctx_position(const struct llm_ctx * c) {
    return (c->num_layers > 0) ? c->kvs[0].seq_len : 0;
}

void llm_ctx_rewind(struct llm_ctx * c, uint32_t pos) {
    for (uint32_t i = 0; i < c->num_layers; i++) {
        struct bn_kv * kv = &c->kvs[i];
        kv->seq_len = (pos <= kv->max_seq_len) ? pos : kv->max_seq_len;
    }
}

int llm_ctx_feed(struct llm * l, struct llm_ctx * c,
                 const uint32_t * ids, size_t n) {
    return llm_feed_kvs(l, c->kvs, ids, n);
}

size_t llm_ctx_generate(struct llm * l, struct llm_ctx * c,
                        const uint32_t * ids, size_t n,
                        const struct llm_options * opts,
                        llm_on_token on_token, void * userdata,
                        struct llm_metrics * metrics) {
    return llm_run(l, c->kvs, ids, n, opts, on_token, userdata, metrics, false);
}

int llm_ctx_state_save(struct llm * l, struct llm_ctx * c,
                       const char * path, const char * tag) {
    return llm_state_save_kvs(l, c->kvs, path, tag);
}

int llm_ctx_state_load(struct llm * l, struct llm_ctx * c,
                       const char * path, const char * expect_tag) {
    return llm_state_load_kvs(l, c->kvs, path, expect_tag);
}

// ============================================================================
// FFI factory wrappers (declared in include/llm/llm.h)
// ============================================================================

struct llm * llm_create(const char * model_path,
                        enum llm_backend backend,
                        const char * metallib_path) {
    trace_set_min_level(trace_level_info);
    trace_rss("llm_create entry");
    struct llm * l = (struct llm *)malloc(sizeof *l);
    if (l && llm_init(l, model_path, backend, metallib_path) != 0) {
        free(l);
        l = NULL;
    }
    trace_rss("llm_create return");
    return l;
}

void llm_destroy(struct llm * l) {
    if (l) {
        llm_free(l);
        free(l);
    }
}

#ifndef LLM_NO_TESTS
#include "tests.c"
#endif

#endif // LLM_C
