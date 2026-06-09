// Compile-time ISA dispatcher for the ternary GEMV / GEMM hot path.
//
// On Apple Silicon (NEON + ARMv8.2 dotprod) this lowers to vdotq_s32 over
// pre-quantized int8 activations. On modern x86 (AVX2) it lowers to the
// dpbusd helper over packed weights. Everywhere else it falls back to a
// scalar reference. Selection is via #ifdef — one binary per ISA target,
// no runtime branching in the dispatch path.
//
// The bitnet.c kernel files are #include'd, NOT linked separately, so
// their static helpers stay sandboxed and we only emit the one tier this
// compile selected. This gives us exactly one definition of
// bn_quant_i2s_neon_sdot_range (etc.) in the binary, matching what the
// adapter below calls.
//
// Our llm.c's `quantize` kernel writes int32 in [-127,127] (mirroring
// Metal's `device int *`); bitnet's SDOT path expects int8. We pack on
// entry — O(K) per dispatch, ~5 us per call * ~300 dispatches/forward
// = ~1.5 ms overhead, well under the gain from int8 SDOT vs scalar.

#include "bn_simd_kernels.h"
#include "bn_quant_types.h"

#include "shim.h"

#include <stdlib.h>
#include <string.h>

// ============================================================================
// Per-ISA kernel selection. Highest-tier available wins.
// ============================================================================

#if defined(__ARM_NEON) && defined(__ARM_FEATURE_DOTPROD)
  #include "i2s_neon_sdot.c"
  #define BN_I2S_USES_SDOT 1
  #define bn_i2s_kernel_range  bn_quant_i2s_neon_sdot_range
  #define BN_I2S_TIER_NAME     "neon+sdot"
#elif defined(__ARM_NEON)
  #include "i2s_neon.c"
  #define BN_I2S_USES_FLOAT 1
  #define bn_i2s_kernel_range  bn_quant_i2s_neon_range
  #define BN_I2S_TIER_NAME     "neon"
#elif defined(__AVX2__) && !defined(BN_FORCE_SCALAR)
  #include "i2s_avx2_4row.c"
  #define BN_I2S_USES_SDOT 1
  #define BN_I2S_4ROW 1   // works at group granularity (4 rows per group)
  #define bn_i2s_kernel_range  bn_quant_i2s_avx2_4row_range
  #define BN_I2S_TIER_NAME     "avx2-4row"
#elif defined(__AVX__) && !defined(BN_FORCE_SCALAR)
  #include "i2s_avx1.c"
  // AVX1 now uses INT32 accumulation over int8 activations (matches
  // the AVX2 path's precision; the prior fp32/fp64 float path drifted
  // off AVX2 enough to flip argmax in low-entropy decoding).
  #define BN_I2S_USES_SDOT 1
  #define bn_i2s_kernel_range  bn_quant_i2s_avx1_range
  #define BN_I2S_TIER_NAME     "avx1"
#else
  #include "i2s_scalar.c"
  #define BN_I2S_USES_FLOAT 1
  #define bn_i2s_kernel_range  bn_quant_i2s_scalar_range
  #define BN_I2S_TIER_NAME     "scalar"
#endif

const char * bn_simd_i2s_tier(void) { return BN_I2S_TIER_NAME; }

// ============================================================================
// Thread pool — process-wide singleton, lazy init on first dispatch.
//
// Workers wait on `go` for a generation bump; main waits on `done` until all
// workers finish the current dispatch. Job per worker is a (ctx, start, end)
// slice that matches bn_i2s_kernel_range's signature exactly, so the kernel
// itself can be the pool job function directly — no per-job allocation.
//
// Tunable via BN_THREADS env: unset = sysconf(NPROC), capped at 32; 0 or 1
// disables (serial path). The cap stops a 128-core host from spawning more
// workers than there are rows in our smallest matmul (M ~= 2560 / 4 groups).
// ============================================================================

typedef void (*bn_kernel_range_fn)(void * ctx, int start, int end);

struct bn_pool_slot {
    bn_kernel_range_fn fn;
    void *             ctx;
    int                start;
    int                end;
};

struct bn_thread_pool {
    int                   n;
    int                   shutdown;
    shim_mutex_t          mu;
    shim_cond_t           go;
    shim_cond_t           done;
    int                   done_count;
    int                   dispatch_gen;
    struct bn_pool_slot * slots;
    int *                 seen_gen;
    shim_thread_t *       threads;
};

struct bn_pool_worker_arg {
    struct bn_thread_pool * p;
    int                     i;
};

static void bn_pool_worker(void * raw) {
    struct bn_pool_worker_arg * a = raw;
    struct bn_thread_pool *     p = a->p;
    int                         i = a->i;
    free(a);
    int running = 1;
    while (running) {
        mutex_lock(&p->mu);
        while (!p->shutdown && p->seen_gen[i] == p->dispatch_gen) {
            cond_wait(&p->go, &p->mu);
        }
        struct bn_pool_slot job = {0};
        if (p->shutdown) {
            running = 0;
        } else {
            job = p->slots[i];
            p->seen_gen[i] = p->dispatch_gen;
        }
        mutex_unlock(&p->mu);
        if (running && job.fn && job.end > job.start) {
            job.fn(job.ctx, job.start, job.end);
        }
        if (running) {
            mutex_lock(&p->mu);
            p->done_count++;
            if (p->done_count == p->n) { cond_signal(&p->done); }
            mutex_unlock(&p->mu);
        }
    }
}

static struct bn_thread_pool * g_bn_pool = NULL;
static shim_mutex_t            g_bn_pool_init_mu;
static int                     g_bn_pool_init_mu_inited = 0;

static struct bn_thread_pool * bn_pool_create(int n) {
    struct bn_thread_pool * p = (struct bn_thread_pool *)shim_oom(
        calloc(1, sizeof(*p)));
    p->n            = n;
    p->slots        = (struct bn_pool_slot *)shim_oom(calloc((size_t)n, sizeof(*p->slots)));
    p->seen_gen     = (int *)shim_oom(calloc((size_t)n, sizeof(*p->seen_gen)));
    p->threads      = (shim_thread_t *)shim_oom(calloc((size_t)n, sizeof(*p->threads)));
    p->dispatch_gen = 0;
    p->shutdown     = 0;
    mutex_init(&p->mu);
    cond_init(&p->go);
    cond_init(&p->done);
    int i = 0;
    while (i < n) {
        struct bn_pool_worker_arg * a = (struct bn_pool_worker_arg *)shim_oom(
            malloc(sizeof(*a)));
        a->p = p;
        a->i = i;
        shim_thread_create(bn_pool_worker, a, 0, &p->threads[i]);
        i++;
    }
    return p;
}

static void bn_pool_at_exit(void) {
    struct bn_thread_pool * p = g_bn_pool;
    if (p) {
        mutex_lock(&p->mu);
        p->shutdown = 1;
        cond_broadcast(&p->go);
        mutex_unlock(&p->mu);
        int i = 0;
        while (i < p->n) { thread_join(p->threads[i]); i++; }
        mutex_destroy(&p->mu);
        cond_destroy(&p->go);
        cond_destroy(&p->done);
        free(p->slots);
        free(p->seen_gen);
        free(p->threads);
        free(p);
        g_bn_pool = NULL;
    }
}

// Returns NULL when the user disabled threading (BN_THREADS=0 or =1).
static struct bn_thread_pool * bn_pool_get(void) {
    if (!g_bn_pool_init_mu_inited) {
        mutex_init(&g_bn_pool_init_mu);
        g_bn_pool_init_mu_inited = 1;
    }
    mutex_lock(&g_bn_pool_init_mu);
    if (!g_bn_pool) {
        const char * env = getenv("BN_THREADS");
        int n = env ? atoi(env) : shim_num_cpus();
        if (n < 1) n = 1;
        if (n > 32) n = 32;
        if (n > 1) {
            g_bn_pool = bn_pool_create(n);
            atexit(bn_pool_at_exit);
        }
    }
    struct bn_thread_pool * r = g_bn_pool;
    mutex_unlock(&g_bn_pool_init_mu);
    return r;
}

// Fan out `fn(ctx, [s, e))` across the pool. Falls back to a serial call when
// the pool is disabled or the work would give each worker <1 unit.
static void bn_pool_dispatch(bn_kernel_range_fn fn, void * ctx, int total) {
    struct bn_thread_pool * p = bn_pool_get();
    if (!p || p->n <= 1 || total <= 1) {
        fn(ctx, 0, total);
    } else {
        int n    = p->n;
        int base = total / n;
        int rem  = total % n;
        mutex_lock(&p->mu);
        int s = 0;
        int i = 0;
        while (i < n) {
            int e = s + base + (i < rem ? 1 : 0);
            p->slots[i].fn    = fn;
            p->slots[i].ctx   = ctx;
            p->slots[i].start = s;
            p->slots[i].end   = e;
            s = e;
            i++;
        }
        p->done_count = 0;
        p->dispatch_gen++;
        cond_broadcast(&p->go);
        while (p->done_count < n) { cond_wait(&p->done, &p->mu); }
        mutex_unlock(&p->mu);
    }
}

// ============================================================================
// bn_simd_ternary_gemv adapter — bridges our pointer signature to BnI2SCtx.
//
// Our GGUF stores ONE scale per tensor (replicated across the scales[M]
// array in llm.c). The bitnet kernel applies one combined_scale to every
// row; we pass scales[0] * input_scale, which is mathematically equivalent
// to our per-row output[r] = sum * scales[r] * input_scale when scales[r]
// is uniform across r. If we ever ship a model with truly per-row scales,
// this adapter needs a row loop instead of a single kernel call.
// ============================================================================

void bn_simd_ternary_gemv(float * out,
                          const uint32_t * weights,
                          const int32_t * input,
                          const float * scales,
                          float input_scale,
                          uint32_t M, uint32_t K, uint32_t K_packed) {
    (void)K_packed;
    BnQWeight W = {
        .type  = BN_GGUF_TENSOR_I2_S,
        .rows  = (int)M,
        .cols  = (int)K,
        .scale = scales[0],
        .data  = (const void *)weights,
    };
    // Diagnostic instrumentation: set BN_DUMP_OUT0=1 to print
    // out[0] from every gemv call so the per-dispatch dot product
    // can be diff'd between AVX1 / scalar / AVX2 variants. The
    // first divergent value identifies which call sees kernel drift.
    static int dump_out0 = -1;
    static int call_seq  = 0;
    if (dump_out0 == -1) {
        const char * v = getenv("BN_DUMP_OUT0");
        dump_out0 = (v != NULL && v[0] != 0 && v[0] != '0') ? 1 : 0;
    }
    int my_seq = call_seq++;

#if defined(BN_I2S_USES_SDOT)
    // Pack int32 activations -> int8 once; SDOT path reads contiguous int8.
    int8_t * x_q = (int8_t *)malloc(K);
    for (uint32_t i = 0; i < K; i++) {
        int32_t v = input[i];
        if (v >  127) v =  127;
        if (v < -127) v = -127;
        x_q[i] = (int8_t)v;
    }
    BnI2SCtx ctx = {
        .out            = out,
        .W              = &W,
        .x_q            = x_q,
        .combined_scale = scales[0] * input_scale,
    };
  #if defined(BN_I2S_4ROW)
    // 4-row kernel works in row groups of 4: dispatch by group count.
    int n_groups = (int)((M + 3u) / 4u);
    bn_pool_dispatch(bn_i2s_kernel_range, (void *)&ctx, n_groups);
  #else
    bn_pool_dispatch(bn_i2s_kernel_range, (void *)&ctx, (int)M);
  #endif
    free(x_q);
#elif defined(BN_I2S_USES_FLOAT)
    // FP32 path needs the activations as floats. Our int32 quantize already
    // stored ints in [-127,127]; dequantize via the per-token scale embedded
    // in input_scale. (input[i] / 127 * absmax = input[i] * (absmax/127) =
    // input[i] * input_scale.) Pack into a tmp float buffer.
    float * x_f = (float *)malloc(sizeof(float) * K);
    for (uint32_t i = 0; i < K; i++) x_f[i] = (float)input[i] * input_scale;
    // The float kernel scales by W->scale (== scales[0] here), so no extra
    // multiply is needed on output.
    BnI2SFloatCtx ctx = { .out = out, .W = &W, .x = x_f };
    bn_pool_dispatch(bn_i2s_kernel_range, (void *)&ctx, (int)M);
    free(x_f);
#endif
    if (dump_out0) {
        // Print on stderr so it doesn't interleave with the token
        // stream that chat.exe writes to stdout. Use a fixed-width
        // hex of the bit pattern so we can diff exactly.
        union { float f; uint32_t u; } u; u.f = out[0];
        fprintf(stderr, "BN_OUT0 seq=%d M=%u K=%u out[0]=%.9g (0x%08x)\n",
                my_seq, M, K, (double)out[0], u.u);
        fflush(stderr);
    }
}

// ============================================================================
// bn_simd_ternary_gemm — multi-token wrapper. N independent gemv calls
// (the per-token activation scales differ, so we can't batch them as one
// gemv). bitnet.c's matvec_batch.c does true batched-rows tiling for x86
// — defer that to a later perf pass; per-token gemv loop is correct and
// gives us full Phase-3 NEON+SDOT acceleration on the per-token side.
// ============================================================================

void bn_simd_ternary_gemm(float * out,
                          const uint32_t * weights,
                          const int32_t * input,
                          const float * scales,
                          const float * input_scales,
                          uint32_t M, uint32_t N, uint32_t K, uint32_t K_packed) {
    for (uint32_t j = 0; j < N; j++) {
        bn_simd_ternary_gemv(out + (size_t)j * M,
                             weights,
                             input + (size_t)j * K,
                             scales,
                             input_scales[j],
                             M, K, K_packed);
    }
}
