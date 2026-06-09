// Metal backend — vtable instance that forwards every op to mtl.h's pure-C
// surface. The C++ that talks to metal-cpp lives in mtl.cc; this file is
// plain C and links against the prebuilt mtl.o.
//
// On non-Apple builds (Linux / Windows) Metal is unavailable, so the entire
// implementation collapses to a stub factory that returns NULL. The engine's
// AUTO backend choice picks SIMD on those platforms, and explicit METAL
// requests fail cleanly with a NULL return.

#include "backend.h"

#ifndef __APPLE__
bn_backend * bn_backend_metal_create(void) { return NULL; }
#else

#include "mtl.h"

#include <stdlib.h>
#include <string.h>

// ============================================================================
// Pipeline specs — kernel entry names + threadgroup sizes baked into the
// .metallib at compile time. Order MUST match enum bn_pipe_id.
// ============================================================================

struct bn_metal_pipe_spec {
    const char * entry;
    uint32_t     tx, ty, tz;
};

static const struct bn_metal_pipe_spec PIPE_SPECS[BPI__COUNT] = {
    [BPI_ACTIVATION]    = { "activation_main",          256, 1, 1 },
    [BPI_ATTN_SCORES]   = { "attention_compute_scores",  16, 16, 1 },
    [BPI_ATTN_V]        = { "attention_attn_v",         256, 1, 1 },
    [BPI_ELEMENTWISE]   = { "elementwise_main",         256, 1, 1 },
    [BPI_EMBEDDING]     = { "embedding_main",           256, 1, 1 },
    [BPI_F32_MATMUL]    = { "f32_matmul_main",          256, 1, 1 },
    [BPI_QUANTIZE]      = { "quantize_main",            256, 1, 1 },
    [BPI_RMSNORM]       = { "rmsnorm_main",             256, 1, 1 },
    [BPI_ROPE]          = { "rope_main",                256, 1, 1 },
    [BPI_SOFTMAX]       = { "softmax_main",             256, 1, 1 },
    [BPI_SPLIT]         = { "split_main",               256, 1, 1 },
    [BPI_TERNARY_GEMM]  = { "ternary_gemm_main",          8,  8, 1 },
    [BPI_TERNARY_GEMV]  = { "ternary_gemv_main",         32, 1, 1 },
    [BPI_TQ2_GEMV]      = { "ternary_tq2_gemv_main",     32, 1, 1 },
    [BPI_Q4_GEMV]       = { "ternary_q4_gemv_main",      32, 1, 1 },
    [BPI_QUANT_Q8_0]    = { "quantize_q8_0_main",         1, 1, 1 },
    [BPI_QUANT_Q8_K]    = { "quantize_q8_K_main",         1, 1, 1 },
};

// ============================================================================
// Concrete struct definitions (opaque to callers via forward decl in backend.h)
// ============================================================================

struct bn_backend_metal {
    struct bn_backend base;       // MUST be first — vtable lookup via casts
    mtl_device *      device;
    mtl_queue *       queue;
};

struct bn_buf {
    mtl_buffer * mb;
};

struct bn_session {
    mtl_cmdbuf *  cb;
    bn_pipes *    pipes;
    mtl_queue *   queue;
};

struct bn_pipes {
    mtl_library *  library;
    mtl_pipeline * pipes[BPI__COUNT];
};

static inline struct bn_backend_metal * as_metal(bn_backend * be) {
    return (struct bn_backend_metal *)be;
}

// ============================================================================
// vtable implementations
// ============================================================================

static void m_destroy(bn_backend * be) {
    struct bn_backend_metal * m = as_metal(be);
    if (m->queue)  { mtl_queue_release(m->queue);   m->queue  = NULL; }
    if (m->device) { mtl_device_release(m->device); m->device = NULL; }
    free(m);
}

static size_t m_max_buffer_length(bn_backend * be) {
    return mtl_device_max_buffer_length(as_metal(be)->device);
}

static bn_pipes * m_pipes_create(bn_backend * be, const char * resource_path) {
    struct bn_backend_metal * m = as_metal(be);
    bn_pipes * p = (bn_pipes *)calloc(1, sizeof *p);
    p->library = mtl_library_load(m->device, resource_path);
    if (p->library) {
        int i = 0;
        while (i < BPI__COUNT && (i == 0 || p->pipes[i - 1] != NULL)) {
            p->pipes[i] = mtl_pipeline_create(m->device, p->library,
                                              PIPE_SPECS[i].entry,
                                              PIPE_SPECS[i].tx,
                                              PIPE_SPECS[i].ty,
                                              PIPE_SPECS[i].tz);
            i++;
        }
    }
    if (!p->library || !p->pipes[BPI__COUNT - 1]) {
        // Partial init — clean up what's there and return NULL.
        for (int i = 0; i < BPI__COUNT; i++) {
            if (p->pipes[i]) mtl_pipeline_release(p->pipes[i]);
        }
        if (p->library) mtl_library_release(p->library);
        free(p);
        p = NULL;
    }
    return p;
}

static void m_pipes_destroy(bn_pipes * p) {
    if (p) {
        for (int i = 0; i < BPI__COUNT; i++) {
            if (p->pipes[i]) mtl_pipeline_release(p->pipes[i]);
        }
        if (p->library) mtl_library_release(p->library);
        free(p);
    }
}

static bn_buf * m_buf_new(bn_backend * be, size_t bytes, enum bn_storage s) {
    mtl_buffer * mb = mtl_buffer_new(as_metal(be)->device, bytes, (mtl_storage)s);
    if (!mb) return NULL;
    bn_buf * b = (bn_buf *)malloc(sizeof *b);
    b->mb = mb;
    return b;
}

static bn_buf * m_buf_new_with_data(bn_backend * be, const void * src,
                                    size_t bytes, enum bn_storage s) {
    mtl_buffer * mb = mtl_buffer_new_with_data(as_metal(be)->device, src,
                                               bytes, (mtl_storage)s);
    if (!mb) return NULL;
    bn_buf * b = (bn_buf *)malloc(sizeof *b);
    b->mb = mb;
    return b;
}

static void m_buf_release(bn_buf * b) {
    if (b) {
        if (b->mb) mtl_buffer_release(b->mb);
        free(b);
    }
}

static size_t    m_buf_length        (bn_buf * b)                  { return mtl_buffer_length(b->mb); }
static void *    m_buf_contents      (bn_buf * b)                  { return mtl_buffer_contents(b->mb); }
static void      m_buf_set_label     (bn_buf * b, const char * s)  { mtl_buffer_set_label(b->mb, s); }
static void      m_buf_set_user_data (bn_buf * b, uintptr_t v)     { mtl_buffer_set_user_data(b->mb, v); }
static uintptr_t m_buf_get_user_data (bn_buf * b)                  { return mtl_buffer_get_user_data(b->mb); }

static bn_session * m_session_begin(bn_backend * be, bn_pipes * pipes) {
    struct bn_backend_metal * m = as_metal(be);
    bn_session * s = (bn_session *)malloc(sizeof *s);
    s->cb    = mtl_cmdbuf_new(m->queue);
    s->pipes = pipes;
    s->queue = m->queue;
    return s;
}

static void m_session_dispatch(bn_session * s, const struct bn_dispatch_job * job) {
    bool has_params = (job->params_bytes != NULL && job->params_size > 0
                       && job->params_binding != UINT32_MAX);
    bool timed = (job->counter_buf != NULL
                  && job->timing_start_idx != UINT32_MAX
                  && job->timing_end_idx   != UINT32_MAX);
    mtl_enc * enc = timed
        ? mtl_enc_compute_timed(s->cb, (mtl_counter_buf *)job->counter_buf,
                                job->timing_start_idx, job->timing_end_idx)
        : mtl_enc_compute(s->cb);
    mtl_enc_set_pipeline(enc, s->pipes->pipes[job->pipe]);
    for (uint32_t i = 0; i < job->n_bindings; i++) {
        uint32_t slot = (has_params && i >= job->params_binding) ? (i + 1) : i;
        mtl_enc_set_buffer(enc, slot, job->bindings[i]->mb, 0);
    }
    if (has_params) {
        mtl_enc_set_bytes(enc, job->params_binding,
                          job->params_bytes, job->params_size);
    }
    mtl_enc_dispatch(enc, job->gx, job->gy, job->gz);
    mtl_enc_end(enc);
    mtl_enc_release(enc);
}

static void m_session_blit(bn_session * s,
                           bn_buf * src, size_t src_off,
                           bn_buf * dst, size_t dst_off, size_t n) {
    mtl_blit * bl = mtl_enc_blit(s->cb);
    mtl_blit_copy(bl, src->mb, src_off, dst->mb, dst_off, n);
    mtl_blit_end(bl);
    mtl_blit_release(bl);
}

static void m_session_commit_wait(bn_session * s) {
    mtl_cmdbuf_commit_wait(s->cb);
    mtl_cmdbuf_release(s->cb);
    free(s);
}

// ===== GPU timestamps =====

static bool m_supports_timestamps(bn_backend * be) {
    return mtl_device_supports_timestamps(as_metal(be)->device);
}

static void * m_counter_buf_new(bn_backend * be, uint32_t n_samples) {
    return mtl_counter_buf_new(as_metal(be)->device, n_samples);
}

static void m_counter_buf_release(bn_backend * be, void * cb) {
    (void)be;
    if (cb) mtl_counter_buf_release((mtl_counter_buf *)cb);
}

static void m_counter_buf_resolve(bn_backend * be, void * cb,
                                  uint32_t first, uint32_t count,
                                  uint64_t * out_ticks) {
    (void)be;
    mtl_counter_buf_resolve((mtl_counter_buf *)cb, first, count, out_ticks);
}

static void m_sample_cpu_gpu_ticks(bn_backend * be,
                                   uint64_t * out_cpu_ts, uint64_t * out_gpu_ts) {
    mtl_device_sample_timestamps(as_metal(be)->device, out_cpu_ts, out_gpu_ts);
}

// ============================================================================
// vtable instance + factory
// ============================================================================

static const struct bn_backend_ops METAL_OPS = {
    .name                  = "metal",
    .destroy               = m_destroy,
    .max_buffer_length     = m_max_buffer_length,
    .pipes_create          = m_pipes_create,
    .pipes_destroy         = m_pipes_destroy,
    .buf_new               = m_buf_new,
    .buf_new_with_data     = m_buf_new_with_data,
    .buf_release           = m_buf_release,
    .buf_length            = m_buf_length,
    .buf_contents          = m_buf_contents,
    .buf_set_label         = m_buf_set_label,
    .buf_set_user_data     = m_buf_set_user_data,
    .buf_get_user_data     = m_buf_get_user_data,
    .session_begin         = m_session_begin,
    .session_dispatch      = m_session_dispatch,
    .session_blit          = m_session_blit,
    .session_commit_wait   = m_session_commit_wait,
    .supports_timestamps   = m_supports_timestamps,
    .counter_buf_new       = m_counter_buf_new,
    .counter_buf_release   = m_counter_buf_release,
    .counter_buf_resolve   = m_counter_buf_resolve,
    .sample_cpu_gpu_ticks  = m_sample_cpu_gpu_ticks,
};

bn_backend * bn_backend_metal_create(void) {
    struct bn_backend_metal * m =
        (struct bn_backend_metal *)calloc(1, sizeof *m);
    m->base.ops = &METAL_OPS;
    m->device   = mtl_device_create();
    if (m->device) {
        m->queue = mtl_queue_create(m->device);
    }
    if (!m->device || !m->queue) {
        m_destroy(&m->base);
        return NULL;
    }
    return &m->base;
}

#endif // __APPLE__
