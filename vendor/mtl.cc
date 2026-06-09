// extern "C" implementation of mtl.h on top of Apple's metal-cpp.
// This TU emits metal-cpp's selector/class lookup tables via the
// _PRIVATE_IMPLEMENTATION macros — there must be exactly one such TU.

#define NS_PRIVATE_IMPLEMENTATION
#define MTL_PRIVATE_IMPLEMENTATION
#define CA_PRIVATE_IMPLEMENTATION

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <QuartzCore/QuartzCore.hpp>

#include "mtl.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

// Release + null in one step; avoids the "release then forget to clear"
// double-free trap.
#define REL(p)   do { if (p) { (p)->release(); (p) = nullptr; } } while (0)

// Autoreleased NS::String for APIs that take one. Owned by the surrounding
// AR pool, not the caller.
#define NSSTR(s) NS::String::string((s), NS::UTF8StringEncoding)

// RAII autorelease pool. metal-cpp internally autoreleases transient
// NS::Error / NS::String; without a pool they leak. Every public mtl_*
// entry point declares `AR _ar;` first.
//
// Object lifetime convention: metal-cpp methods named newX() return an
// already-retained object (caller owns the +1). Methods like
// commandBuffer() / computeCommandEncoder() / blitCommandEncoder()
// return an autoreleased object owned by the surrounding AR pool — the
// wrapper MUST ->retain() before AR goes out of scope, else the
// underlying object dies between the wrapper's malloc and the caller's
// first use. mtl_cmdbuf_new / mtl_enc_compute(_timed) / mtl_enc_blit
// follow that pattern; the new*() wrappers don't need a retain.
namespace {
struct AR {
    NS::AutoreleasePool * pool;
    AR()  : pool(NS::AutoreleasePool::alloc()->init()) {}
    ~AR() { pool->release(); }
    AR(const AR &)             = delete;
    AR & operator=(const AR &) = delete;
};
}

// Opaque wrappers — C sees only the typedef names from mtl.h.
struct mtl_device      { MTL::Device *                obj; };
struct mtl_queue       { MTL::CommandQueue *          obj; };
struct mtl_library     { MTL::Library *               obj; };
struct mtl_pipeline    { MTL::ComputePipelineState *  obj; MTL::Size tg; };
struct mtl_buffer      { MTL::Buffer *                obj; uintptr_t user_data; };
struct mtl_cmdbuf      { MTL::CommandBuffer *         obj; };
struct mtl_enc         { MTL::ComputeCommandEncoder * obj; MTL::Size tg; };
struct mtl_blit        { MTL::BlitCommandEncoder *    obj; };
struct mtl_counter_buf {
    MTL::CounterSampleBuffer *   obj;
    uint32_t                     n_samples;
    // Built once at creation with the sample buffer attached at slot 0;
    // per-dispatch we only mutate start/end indices on it. Keeps timed
    // profiling roughly as cheap as untimed.
    MTL::ComputePassDescriptor * pass_desc;
};

extern "C" {

// ============================================================================
// device + queue
// ============================================================================

mtl_device * mtl_device_create(void) {
    AR _ar;
    MTL::Device * d = MTL::CreateSystemDefaultDevice();
    mtl_device *  w = nullptr;
    if (d) {
        w = (mtl_device *)std::malloc(sizeof *w);
        w->obj = d;
    }
    return w;
}

void mtl_device_release(mtl_device * d) {
    if (d) {
        REL(d->obj);
        std::free(d);
    }
}

size_t mtl_device_max_buffer_length(mtl_device * d) {
    return (size_t)d->obj->maxBufferLength();
}

mtl_queue * mtl_queue_create(mtl_device * d) {
    AR _ar;
    MTL::CommandQueue * q = d->obj->newCommandQueue();
    mtl_queue *         w = nullptr;
    if (q) {
        w = (mtl_queue *)std::malloc(sizeof *w);
        w->obj = q;
    }
    return w;
}

void mtl_queue_release(mtl_queue * q) {
    if (q) {
        REL(q->obj);
        std::free(q);
    }
}

// ============================================================================
// library + pipelines
// ============================================================================

mtl_library * mtl_library_load(mtl_device * d, const char * metallib_path) {
    AR _ar;
    NS::Error *    err  = nullptr;
    NS::String *   path = NSSTR(metallib_path);
    MTL::Library * lib  = d->obj->newLibrary(path, &err);
    mtl_library *  w    = nullptr;
    if (!lib) {
        const char * msg = err ? err->localizedDescription()->utf8String() : "(unknown)";
        std::fprintf(stderr, "[mtl] newLibrary(%s) failed: %s\n", metallib_path, msg);
    } else {
        w = (mtl_library *)std::malloc(sizeof *w);
        w->obj = lib;
    }
    return w;
}

void mtl_library_release(mtl_library * l) {
    if (l) {
        REL(l->obj);
        std::free(l);
    }
}

mtl_pipeline * mtl_pipeline_create(mtl_device * d, mtl_library * l,
                                   const char * entry_point,
                                   uint32_t tx, uint32_t ty, uint32_t tz) {
    AR _ar;
    NS::String *    name = NSSTR(entry_point);
    MTL::Function * fn   = l->obj->newFunction(name);
    mtl_pipeline *  w    = nullptr;
    if (!fn) {
        std::fprintf(stderr, "[mtl] newFunction(%s) failed (entry missing?)\n", entry_point);
    } else {
        NS::Error *                 err = nullptr;
        MTL::ComputePipelineState * pso = d->obj->newComputePipelineState(fn, &err);
        fn->release();
        if (!pso) {
            const char * msg = err ? err->localizedDescription()->utf8String() : "(unknown)";
            std::fprintf(stderr, "[mtl] newComputePipelineState(%s) failed: %s\n",
                         entry_point, msg);
        } else {
            w = (mtl_pipeline *)std::malloc(sizeof *w);
            w->obj = pso;
            w->tg  = MTL::Size((NS::UInteger)tx, (NS::UInteger)ty, (NS::UInteger)tz);
        }
    }
    return w;
}

void mtl_pipeline_release(mtl_pipeline * p) {
    if (p) {
        REL(p->obj);
        std::free(p);
    }
}

// ============================================================================
// buffers
// ============================================================================

static MTL::ResourceOptions storage_to_options(mtl_storage s) {
    return (s == MTL_STORAGE_PRIVATE)
        ? MTL::ResourceStorageModePrivate
        : MTL::ResourceStorageModeShared;
}

mtl_buffer * mtl_buffer_new(mtl_device * d, size_t bytes, mtl_storage s) {
    AR _ar;
    if (bytes < 4) bytes = 4;  // Metal requires non-zero size
    MTL::Buffer * b = d->obj->newBuffer((NS::UInteger)bytes, storage_to_options(s));
    mtl_buffer *  w = nullptr;
    if (b) {
        w = (mtl_buffer *)std::calloc(1, sizeof *w);
        w->obj = b;
    }
    return w;
}

mtl_buffer * mtl_buffer_new_with_data(mtl_device * d, const void * src,
                                      size_t bytes, mtl_storage s) {
    AR _ar;
    mtl_buffer * w = nullptr;
    if (s == MTL_STORAGE_PRIVATE) {
        // Apple's newBuffer(ptr,len,opts) doesn't accept Private; doing it
        // properly needs a staging blit (and a queue) we haven't exposed.
        // Refuse loudly so misuse surfaces at integration time.
        std::fprintf(stderr, "[mtl] mtl_buffer_new_with_data: PRIVATE not supported "
                     "(use mtl_buffer_new + a blit upload)\n");
    } else {
        if (bytes < 4) bytes = 4;
        MTL::Buffer * b = d->obj->newBuffer(src, (NS::UInteger)bytes, storage_to_options(s));
        if (b) {
            w = (mtl_buffer *)std::calloc(1, sizeof *w);
            w->obj = b;
        }
    }
    return w;
}

void mtl_buffer_set_user_data(mtl_buffer * b, uintptr_t v) {
    b->user_data = v;
}

uintptr_t mtl_buffer_get_user_data(mtl_buffer * b) {
    return b->user_data;
}

void mtl_buffer_release(mtl_buffer * b) {
    if (b) {
        REL(b->obj);
        std::free(b);
    }
}

size_t mtl_buffer_length(mtl_buffer * b) {
    return (size_t)b->obj->length();
}

void * mtl_buffer_contents(mtl_buffer * b) {
    return b->obj->contents();
}

void mtl_buffer_set_label(mtl_buffer * b, const char * label) {
    AR _ar;
    b->obj->setLabel(NSSTR(label));
}

// ============================================================================
// command buffer
// ============================================================================

mtl_cmdbuf * mtl_cmdbuf_new(mtl_queue * q) {
    AR _ar;
    // commandBuffer() returns autoreleased; retain so we own it across the
    // pool boundary at function exit.
    MTL::CommandBuffer * cb = q->obj->commandBuffer();
    mtl_cmdbuf *         w  = nullptr;
    if (cb) {
        cb->retain();
        w = (mtl_cmdbuf *)std::malloc(sizeof *w);
        w->obj = cb;
    }
    return w;
}

void mtl_cmdbuf_commit_wait(mtl_cmdbuf * cb) {
    cb->obj->commit();
    cb->obj->waitUntilCompleted();
}

void mtl_cmdbuf_commit(mtl_cmdbuf * cb) {
    cb->obj->commit();
}

void mtl_cmdbuf_release(mtl_cmdbuf * cb) {
    if (cb) {
        REL(cb->obj);
        std::free(cb);
    }
}

// ============================================================================
// compute encoder
// ============================================================================

mtl_enc * mtl_enc_compute(mtl_cmdbuf * cb) {
    AR _ar;
    MTL::ComputeCommandEncoder * e = cb->obj->computeCommandEncoder();
    mtl_enc *                    w = nullptr;
    if (e) {
        e->retain();
        w = (mtl_enc *)std::malloc(sizeof *w);
        w->obj = e;
        w->tg  = MTL::Size(1, 1, 1);  // overwritten by set_pipeline
    }
    return w;
}

void mtl_enc_set_pipeline(mtl_enc * e, mtl_pipeline * p) {
    e->obj->setComputePipelineState(p->obj);
    e->tg = p->tg;
}

void mtl_enc_set_buffer(mtl_enc * e, uint32_t index, mtl_buffer * b, size_t offset) {
    e->obj->setBuffer(b->obj, (NS::UInteger)offset, (NS::UInteger)index);
}

void mtl_enc_set_bytes(mtl_enc * e, uint32_t index, const void * bytes, size_t length) {
    e->obj->setBytes(bytes, (NS::UInteger)length, (NS::UInteger)index);
}

void mtl_enc_dispatch(mtl_enc * e, uint32_t gx, uint32_t gy, uint32_t gz) {
    MTL::Size grid((NS::UInteger)gx, (NS::UInteger)gy, (NS::UInteger)gz);
    e->obj->dispatchThreadgroups(grid, e->tg);
}

void mtl_enc_end(mtl_enc * e) {
    e->obj->endEncoding();
}

void mtl_enc_release(mtl_enc * e) {
    if (e) {
        REL(e->obj);
        std::free(e);
    }
}

// ============================================================================
// GPU timestamp profiling
// ============================================================================

bool mtl_device_supports_timestamps(mtl_device * d) {
    return d->obj->supportsCounterSampling(MTL::CounterSamplingPointAtStageBoundary);
}

// NULL if the timestamp counter isn't exposed (rare; some devices report
// supportsCounterSampling but don't list the timestamp counter set).
static MTL::CounterSet * find_timestamp_counter_set(MTL::Device * dev) {
    NS::Array *       sets = dev->counterSets();
    MTL::CounterSet * hit  = nullptr;
    if (sets) {
        const NS::String * want = MTL::CommonCounterSetTimestamp;
        NS::UInteger n = sets->count();
        NS::UInteger i = 0;
        while (i < n && !hit) {
            MTL::CounterSet * cs = (MTL::CounterSet *)sets->object(i);
            if (cs->name() && cs->name()->isEqualToString(want)) {
                hit = cs;
            }
            i++;
        }
    }
    return hit;
}

mtl_counter_buf * mtl_counter_buf_new(mtl_device * d, uint32_t n_samples) {
    AR _ar;
    MTL::CounterSet * cs = find_timestamp_counter_set(d->obj);
    mtl_counter_buf * w  = nullptr;
    if (!cs) {
        std::fprintf(stderr, "[mtl] timestamp counter set not available\n");
    } else {
        MTL::CounterSampleBufferDescriptor * desc = MTL::CounterSampleBufferDescriptor::alloc()->init();
        desc->setCounterSet(cs);
        desc->setStorageMode(MTL::StorageModeShared);
        desc->setSampleCount((NS::UInteger)n_samples);
        NS::Error *                err = nullptr;
        MTL::CounterSampleBuffer * csb = d->obj->newCounterSampleBuffer(desc, &err);
        desc->release();
        if (!csb) {
            const char * msg = err ? err->localizedDescription()->utf8String() : "(unknown)";
            std::fprintf(stderr, "[mtl] newCounterSampleBuffer failed: %s\n", msg);
        } else {
            // metal-cpp's Cocoa-style proxy: object(0) returns a mutable
            // reference whose setters update the underlying attachment
            // in place, so subsequent dispatches only set start/end
            // indices — no per-dispatch descriptor allocation.
            MTL::ComputePassDescriptor *                       pdesc = MTL::ComputePassDescriptor::alloc()->init();
            MTL::ComputePassSampleBufferAttachmentDescriptor * att0  =
                pdesc->sampleBufferAttachments()->object(0);
            att0->setSampleBuffer(csb);
            w = (mtl_counter_buf *)std::malloc(sizeof *w);
            w->obj       = csb;
            w->n_samples = n_samples;
            w->pass_desc = pdesc;
        }
    }
    return w;
}

void mtl_counter_buf_release(mtl_counter_buf * b) {
    if (b) {
        REL(b->pass_desc);
        REL(b->obj);
        std::free(b);
    }
}

void mtl_counter_buf_resolve(mtl_counter_buf * b,
                             uint32_t first, uint32_t count,
                             uint64_t * out_ticks) {
    AR _ar;
    NS::Data * data = b->obj->resolveCounterRange(NS::Range((NS::UInteger)first,
                                                            (NS::UInteger)count));
    // When data is null (sample data not yet ready, or invalid range) the
    // caller's array is left untouched so they can detect the failure.
    // Each sample is an MTL::CounterResultTimestamp = single uint64.
    if (data) {
        const uint64_t * src = (const uint64_t *)data->bytes();
        for (uint32_t i = 0; i < count; i++) out_ticks[i] = src[i];
    }
}

void mtl_device_sample_timestamps(mtl_device * d,
                                  uint64_t * out_cpu_ts,
                                  uint64_t * out_gpu_ts) {
    MTL::Timestamp cpu = 0, gpu = 0;
    d->obj->sampleTimestamps(&cpu, &gpu);
    if (out_cpu_ts) *out_cpu_ts = (uint64_t)cpu;
    if (out_gpu_ts) *out_gpu_ts = (uint64_t)gpu;
}

mtl_enc * mtl_enc_compute_timed(mtl_cmdbuf * cb,
                                mtl_counter_buf * counter_buf,
                                uint32_t start_idx, uint32_t end_idx) {
    mtl_enc * w = nullptr;
    if (!counter_buf) {
        w = mtl_enc_compute(cb);
    } else {
        AR _ar;
        MTL::ComputePassSampleBufferAttachmentDescriptor * att =
            counter_buf->pass_desc->sampleBufferAttachments()->object(0);
        att->setStartOfEncoderSampleIndex((NS::UInteger)start_idx);
        att->setEndOfEncoderSampleIndex((NS::UInteger)end_idx);
        MTL::ComputeCommandEncoder * e = cb->obj->computeCommandEncoder(counter_buf->pass_desc);
        if (e) {
            e->retain();
            w = (mtl_enc *)std::malloc(sizeof *w);
            w->obj = e;
            w->tg  = MTL::Size(1, 1, 1);
        }
    }
    return w;
}

// ============================================================================
// blit encoder
// ============================================================================

mtl_blit * mtl_enc_blit(mtl_cmdbuf * cb) {
    AR _ar;
    MTL::BlitCommandEncoder * bl = cb->obj->blitCommandEncoder();
    mtl_blit *                w  = nullptr;
    if (bl) {
        bl->retain();
        w = (mtl_blit *)std::malloc(sizeof *w);
        w->obj = bl;
    }
    return w;
}

void mtl_blit_copy(mtl_blit * bl, mtl_buffer * src, size_t src_off,
                                  mtl_buffer * dst, size_t dst_off, size_t size) {
    bl->obj->copyFromBuffer(src->obj, (NS::UInteger)src_off,
                            dst->obj, (NS::UInteger)dst_off,
                            (NS::UInteger)size);
}

void mtl_blit_end(mtl_blit * bl) {
    bl->obj->endEncoding();
}

void mtl_blit_release(mtl_blit * bl) {
    if (bl) {
        REL(bl->obj);
        std::free(bl);
    }
}

} // extern "C"
