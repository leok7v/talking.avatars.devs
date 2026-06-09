// Pure-C ABI over Apple's metal-cpp — the subset llm.c needs.
//
// Lifecycle: every *_create / *_new returns a pointer the caller owns and
// must release via the matching *_release. Encoders are created from a
// cmdbuf and released after *_end. NULL from *_create / *_new means failure.

#ifndef MTL_H
#define MTL_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdint.h>

typedef struct mtl_device      mtl_device;
typedef struct mtl_queue       mtl_queue;
typedef struct mtl_library     mtl_library;
typedef struct mtl_pipeline    mtl_pipeline;
typedef struct mtl_buffer      mtl_buffer;
typedef struct mtl_cmdbuf      mtl_cmdbuf;
typedef struct mtl_enc         mtl_enc;          // compute command encoder
typedef struct mtl_blit        mtl_blit;         // blit command encoder
typedef struct mtl_counter_buf mtl_counter_buf;  // GPU timestamp samples

typedef enum {
    MTL_STORAGE_SHARED  = 0,   // host + GPU visible (fast on Apple Silicon)
    MTL_STORAGE_PRIVATE = 1,   // GPU-only; no contents(); blit for uploads
} mtl_storage;

// ============================================================================
// device + queue
// ============================================================================

mtl_device * mtl_device_create(void);
void         mtl_device_release(mtl_device * d);
size_t       mtl_device_max_buffer_length(mtl_device * d);
mtl_queue *  mtl_queue_create(mtl_device * d);
void         mtl_queue_release(mtl_queue * q);

// ============================================================================
// library + pipelines
// ============================================================================

mtl_library * mtl_library_load(mtl_device * d, const char * metallib_path);
void          mtl_library_release(mtl_library * l);

// Threadgroup size (tx,ty,tz) is the workgroup size baked into the kernel;
// it travels with the pipeline so mtl_enc_dispatch only needs grid dims.
mtl_pipeline * mtl_pipeline_create(mtl_device * d, mtl_library * l,
                                   const char * entry_point,
                                   uint32_t tx, uint32_t ty, uint32_t tz);
void           mtl_pipeline_release(mtl_pipeline * p);

// ============================================================================
// buffers
// ============================================================================

mtl_buffer * mtl_buffer_new(mtl_device * d, size_t bytes, mtl_storage s);

// Create + memcpy from host bytes. SHARED only; PRIVATE refuses (would need
// a staging blit + queue the wrapper doesn't expose).
mtl_buffer * mtl_buffer_new_with_data(mtl_device * d, const void * src,
                                      size_t bytes, mtl_storage s);

void   mtl_buffer_release(mtl_buffer * b);
size_t mtl_buffer_length(mtl_buffer * b);

// NULL for PRIVATE buffers. Pointer is valid for the buffer's lifetime.
void * mtl_buffer_contents(mtl_buffer * b);

// Optional; surfaces in Xcode GPU capture.
void mtl_buffer_set_label(mtl_buffer * b, const char * label);

// Caller-owned opaque scratch attached to the wrapper; the wrapper itself
// never reads it. bn_pool uses this to stash a bucket index so release is
// O(1) (no entries-array scan). Default value on a fresh wrapper is 0.
void      mtl_buffer_set_user_data(mtl_buffer * b, uintptr_t v);
uintptr_t mtl_buffer_get_user_data(mtl_buffer * b);

// ============================================================================
// command buffer
// ============================================================================

mtl_cmdbuf * mtl_cmdbuf_new(mtl_queue * q);
void         mtl_cmdbuf_commit_wait(mtl_cmdbuf * cb);  // block on GPU done
void         mtl_cmdbuf_commit(mtl_cmdbuf * cb);       // fire-and-forget
void         mtl_cmdbuf_release(mtl_cmdbuf * cb);

// ============================================================================
// compute encoder
// ============================================================================

mtl_enc * mtl_enc_compute(mtl_cmdbuf * cb);

// Sets pipeline AND caches its threadgroup size so dispatch knows it.
void mtl_enc_set_pipeline(mtl_enc * e, mtl_pipeline * p);
void mtl_enc_set_buffer(mtl_enc * e, uint32_t index,
                        mtl_buffer * b, size_t offset);

// Inline constants (no buffer object needed). Max ~4 KB per binding slot.
void mtl_enc_set_bytes(mtl_enc * e, uint32_t index,
                       const void * bytes, size_t length);

void mtl_enc_dispatch(mtl_enc * e, uint32_t gx, uint32_t gy, uint32_t gz);
void mtl_enc_end(mtl_enc * e);
void mtl_enc_release(mtl_enc * e);

// ============================================================================
// GPU timestamp profiling
// ============================================================================

// True if the device supports timestamp sampling at compute-pass boundaries.
// All Apple Silicon GPUs do; some older Intel iGPUs don't, in which case
// mtl_counter_buf_new returns NULL — callers fall back to CPU-only profiling.
bool mtl_device_supports_timestamps(mtl_device * d);

// Allocate a counter sample buffer with capacity for `n_samples` raw
// timestamps. Each timed compute pass consumes 2 (start + end). NULL on
// failure (e.g. counter set unavailable).
mtl_counter_buf * mtl_counter_buf_new(mtl_device * d, uint32_t n_samples);
void              mtl_counter_buf_release(mtl_counter_buf * b);

// Each element is a raw GPU tick value at the moment the encoder boundary
// fired. MUST be called AFTER the cmdbuf that wrote into this range
// commits AND waits; otherwise the values are undefined.
void mtl_counter_buf_resolve(mtl_counter_buf * b,
                             uint32_t first, uint32_t count,
                             uint64_t * out_ticks);

// Correlated CPU+GPU samples; on Apple Silicon both are mach absolute
// time (ns). Two such samples spaced apart give a ticks→ns ratio.
void mtl_device_sample_timestamps(mtl_device * d,
                                  uint64_t * out_cpu_ts,
                                  uint64_t * out_gpu_ts);

// Compute encoder that writes start/end timestamps into `counter_buf` at
// the given sample indices. counter_buf == NULL behaves like mtl_enc_compute.
mtl_enc * mtl_enc_compute_timed(mtl_cmdbuf * cb,
                                mtl_counter_buf * counter_buf,
                                uint32_t start_idx, uint32_t end_idx);

// ============================================================================
// blit encoder
// ============================================================================

mtl_blit * mtl_enc_blit(mtl_cmdbuf * cb);
void       mtl_blit_copy(mtl_blit * bl, mtl_buffer * src, size_t src_off,
                                        mtl_buffer * dst, size_t dst_off,
                                        size_t size);
void       mtl_blit_end(mtl_blit * bl);
void       mtl_blit_release(mtl_blit * bl);

#ifdef __cplusplus
}
#endif
#endif // MTL_H
