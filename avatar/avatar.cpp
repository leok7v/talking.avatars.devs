// Implementation of avatar.h: cgltf parses the GLB once at create; every
// frame the CPU samples the active clip into joint matrices (LINEAR
// lerp / slerp, the only interpolation the asset uses) and metal-cpp
// draws the two skinned primitives into the attached CAMetalLayer.
// Per the glTF spec the skin matrices fully place the vertices, so the
// mesh node's own transform is never applied. metal-cpp's
// *_PRIVATE_IMPLEMENTATION TU is vendor/mtl.cc; this file only uses
// the headers.

#include <Metal/Metal.hpp>
#include <QuartzCore/QuartzCore.hpp>
#include <simd/simd.h>

#include <algorithm>
#include <cassert>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#define CGLTF_IMPLEMENTATION
#include "cgltf/cgltf.h"

#include "trace/trace.h"
#include "avatar.h"

#define NSSTR(s) NS::String::string((s), NS::UTF8StringEncoding)

namespace {

// One tweakable view: fit the skinned rest pose into `fit_size` world
// units, three-quarter yaw, a little look-down tilt, camera pulled
// back on +Z.
constexpr float fit_size      = 1.2f;
// Default orbit = the 3/4 that Leo hand-matched to the still image.
constexpr float yaw_radians   = 0.45f;
constexpr float tilt_radians  = 0.15f;
constexpr float view_distance = 2.6f;
constexpr float fovy_radians  = 0.61f;
constexpr float zoom_min      = 0.55f;
constexpr float zoom_max      = 2.6f;
constexpr float pitch_limit   = 1.35f;

struct vtx {
    float    pos[3];
    float    nrm[3];
    uint16_t joints[4];
    float    weights[4];
    float    color[4];
    float    uv[2];
};

struct prim_range {
    uint32_t    index_count;
    uint32_t    index_bytes;
    simd_float4 color;
};

struct local_trs {
    simd_float3 t;
    simd_quatf  r;
    simd_float3 s;
};

struct track {
    int32_t            node;
    bool               rotation;
    std::vector<float> times;
    std::vector<float> values;
};

struct clip {
    std::string        name;
    float              duration;
    std::vector<track> tracks;
};

// Mirrored by struct uniforms in avatar.metal.
struct uniforms {
    simd_float4x4 mvp;
    simd_float4x4 model;
    simd_float4   light;
    simd_float4   camera;
};

} // namespace

struct avatar {
    std::vector<vtx>           verts;
    std::vector<uint16_t>      indices;
    std::vector<prim_range>    prim;
    std::vector<local_trs>     rest;
    std::vector<int32_t>       parent;
    std::vector<int32_t>       order;
    std::vector<int32_t>       joints;
    std::vector<simd_float4x4> ibm;
    std::vector<clip>          clips;
    int32_t                    active     = 0;
    double                     elapsed    = 0;
    bool                       paused     = false;
    float                      view_yaw   = yaw_radians;
    float                      view_pitch = tilt_radians;
    float                      view_zoom  = 1.0f;
    std::vector<local_trs>     pose;
    std::vector<simd_float4x4> global;
    simd_float4x4              model      = matrix_identity_float4x4;
    MTL::Device *              device     = nullptr;
    MTL::CommandQueue *        queue      = nullptr;
    MTL::RenderPipelineState * pipeline   = nullptr;
    MTL::DepthStencilState *   zstate     = nullptr;
    MTL::Buffer *              vbuf       = nullptr;
    MTL::Buffer *              ibuf       = nullptr;
    MTL::Buffer *              jbuf       = nullptr;
    MTL::Texture *             ztex       = nullptr;
    MTL::Texture *             skin       = nullptr;
    MTL::SamplerState *        sampler    = nullptr;
    CA::MetalLayer *           layer      = nullptr;
};

static simd_float4x4 trs_matrix(const local_trs & l) {
    simd_float4x4 m = simd_matrix4x4(l.r);
    m.columns[0] *= l.s.x;
    m.columns[1] *= l.s.y;
    m.columns[2] *= l.s.z;
    m.columns[3] = simd_make_float4(l.t, 1.0f);
    return m;
}

static simd_float4x4 perspective(float fovy, float aspect,
                                 float zn, float zf) {
    float ys = 1.0f / tanf(fovy * 0.5f);
    float xs = ys / aspect;
    float zs = zf / (zn - zf);
    simd_float4x4 m = {};
    m.columns[0] = simd_make_float4(xs, 0.0f, 0.0f, 0.0f);
    m.columns[1] = simd_make_float4(0.0f, ys, 0.0f, 0.0f);
    m.columns[2] = simd_make_float4(0.0f, 0.0f, zs, -1.0f);
    m.columns[3] = simd_make_float4(0.0f, 0.0f, zn * zs, 0.0f);
    return m;
}

static const cgltf_accessor * attr_accessor(const cgltf_primitive * p,
                                            cgltf_attribute_type type) {
    const cgltf_accessor * result = nullptr;
    for (size_t i = 0; i < p->attributes_count && result == nullptr; i++) {
        if (p->attributes[i].type == type) {
            result = p->attributes[i].data;
        }
    }
    return result;
}

// Both primitives land in one vertex array and one index buffer; the
// indices are rebased so a single buffer binding serves both draws.

static bool load_primitive(const cgltf_primitive * p, struct avatar * d,
                           prim_range * range) {
    const cgltf_accessor * pos =
        attr_accessor(p, cgltf_attribute_type_position);
    const cgltf_accessor * nrm =
        attr_accessor(p, cgltf_attribute_type_normal);
    const cgltf_accessor * jts =
        attr_accessor(p, cgltf_attribute_type_joints);
    const cgltf_accessor * wts =
        attr_accessor(p, cgltf_attribute_type_weights);
    const cgltf_accessor * col =
        attr_accessor(p, cgltf_attribute_type_color);
    const cgltf_accessor * tex =
        attr_accessor(p, cgltf_attribute_type_texcoord);
    size_t base = d->verts.size();
    bool ok = pos != nullptr && nrm != nullptr && jts != nullptr &&
              wts != nullptr && p->indices != nullptr &&
              p->material != nullptr && nrm->count == pos->count &&
              jts->count == pos->count && wts->count == pos->count &&
              base + pos->count <= 65536;
    if (ok) {
        d->verts.resize(base + pos->count);
        for (size_t i = 0; i < pos->count; i++) {
            vtx & v = d->verts[base + i];
            cgltf_accessor_read_float(pos, i, v.pos, 3);
            cgltf_accessor_read_float(nrm, i, v.nrm, 3);
            uint32_t j[4] = {};
            cgltf_accessor_read_uint(jts, i, j, 4);
            for (int k = 0; k < 4; k++) {
                v.joints[k] = uint16_t(j[k]);
            }
            cgltf_accessor_read_float(wts, i, v.weights, 4);
            v.color[0] = v.color[1] = v.color[2] = v.color[3] = 1.0f;
            if (col != nullptr) {
                cgltf_accessor_read_float(col, i, v.color, 4);
            }
            v.uv[0] = v.uv[1] = 0.0f;
            if (tex != nullptr) {
                cgltf_accessor_read_float(tex, i, v.uv, 2);
            }
        }
        size_t ibase = d->indices.size();
        d->indices.resize(ibase + p->indices->count);
        for (size_t i = 0; i < p->indices->count; i++) {
            size_t idx = cgltf_accessor_read_index(p->indices, i);
            d->indices[ibase + i] = uint16_t(base + idx);
        }
        const float * c =
            p->material->pbr_metallic_roughness.base_color_factor;
        range->index_count = uint32_t(p->indices->count);
        range->index_bytes = uint32_t(ibase * sizeof(uint16_t));
        range->color = simd_make_float4(c[0], c[1], c[2], c[3]);
    }
    return ok;
}

static void load_nodes(const cgltf_data * g, struct avatar * d) {
    size_t n = g->nodes_count;
    d->rest.resize(n);
    d->parent.assign(n, -1);
    for (size_t i = 0; i < n; i++) {
        const cgltf_node * node = &g->nodes[i];
        assert(!node->has_matrix);
        local_trs & l = d->rest[i];
        l.t = simd_make_float3(node->translation[0],
                               node->translation[1],
                               node->translation[2]);
        l.r = simd_quaternion(node->rotation[0], node->rotation[1],
                              node->rotation[2], node->rotation[3]);
        l.s = simd_make_float3(node->scale[0], node->scale[1],
                               node->scale[2]);
        for (size_t c = 0; c < node->children_count; c++) {
            d->parent[node->children[c] - g->nodes] = int32_t(i);
        }
    }
    d->order.reserve(n);
    std::vector<int32_t> stack;
    for (size_t i = 0; i < n; i++) {
        if (d->parent[i] < 0) {
            stack.push_back(int32_t(i));
        }
    }
    while (!stack.empty()) {
        int32_t i = stack.back();
        stack.pop_back();
        d->order.push_back(i);
        for (size_t c = 0; c < g->nodes[i].children_count; c++) {
            stack.push_back(int32_t(g->nodes[i].children[c] - g->nodes));
        }
    }
    assert(d->order.size() == n);
    d->pose.resize(n);
    d->global.resize(n);
}

static bool load_skin(const cgltf_data * g, struct avatar * d) {
    const cgltf_skin * skin =
        g->skins_count == 1 ? &g->skins[0] : nullptr;
    const cgltf_accessor * inv =
        skin != nullptr ? skin->inverse_bind_matrices : nullptr;
    bool ok = inv != nullptr && inv->count == skin->joints_count;
    if (ok) {
        for (size_t j = 0; j < skin->joints_count; j++) {
            d->joints.push_back(int32_t(skin->joints[j] - g->nodes));
            float m[16] = {0}; // cgltf fills via out-param; init keeps the analyzer sound
            cgltf_accessor_read_float(inv, j, m, 16);
            simd_float4x4 mat;
            for (int c = 0; c < 4; c++) {
                mat.columns[c] = simd_make_float4(
                    m[c * 4 + 0], m[c * 4 + 1],
                    m[c * 4 + 2], m[c * 4 + 3]);
            }
            d->ibm.push_back(mat);
        }
    }
    return ok;
}

static void load_clips(const cgltf_data * g, struct avatar * d) {
    for (size_t a = 0; a < g->animations_count; a++) {
        const cgltf_animation * anim = &g->animations[a];
        const char * name = anim->name != nullptr ? anim->name : "";
        clip c;
        c.name = name;
        c.duration = 0.0f;
        bool wanted = strstr(name, "Death") == nullptr;
        for (size_t i = 0; wanted && i < anim->channels_count; i++) {
            const cgltf_animation_channel * ch = &anim->channels[i];
            bool rot = ch->target_path ==
                       cgltf_animation_path_type_rotation;
            bool tra = ch->target_path ==
                       cgltf_animation_path_type_translation;
            // Only rotation + translation are skinned here. A Blender
            // re-export adds redundant (identity) scale channels; they
            // are skipped. STEP samplers are read as LINEAR, exact for
            // the constant segments Blender tags that way.
            if ((rot || tra) && ch->target_node != nullptr) {
                const cgltf_animation_sampler * s = ch->sampler;
                track tr;
                tr.node = int32_t(ch->target_node - g->nodes);
                tr.rotation = rot;
                tr.times.resize(s->input->count);
                cgltf_accessor_unpack_floats(s->input, tr.times.data(),
                                             tr.times.size());
                tr.values.resize(s->output->count * (rot ? 4 : 3));
                cgltf_accessor_unpack_floats(s->output,
                                             tr.values.data(),
                                             tr.values.size());
                if (!tr.times.empty()) {
                    c.duration = std::max(c.duration, tr.times.back());
                    c.tracks.push_back(std::move(tr));
                }
            }
        }
        if (wanted && !c.tracks.empty() && c.duration > 0.0f) {
            d->clips.push_back(std::move(c));
        }
    }
}

static void apply_track(const track & tr, float t,
                        std::vector<local_trs> & pose) {
    size_t hi = size_t(std::upper_bound(tr.times.begin(), tr.times.end(),
                                        t) - tr.times.begin());
    size_t k1 = std::min(hi, tr.times.size() - 1);
    size_t k0 = hi > 0 ? hi - 1 : 0;
    float span = tr.times[k1] - tr.times[k0];
    float a = span > 0.0f ? (t - tr.times[k0]) / span : 0.0f;
    if (tr.rotation) {
        const float * q0 = &tr.values[k0 * 4];
        const float * q1 = &tr.values[k1 * 4];
        pose[tr.node].r = simd_slerp(
            simd_quaternion(q0[0], q0[1], q0[2], q0[3]),
            simd_quaternion(q1[0], q1[1], q1[2], q1[3]), a);
    } else {
        const float * v0 = &tr.values[k0 * 3];
        const float * v1 = &tr.values[k1 * 3];
        simd_float3 p0 = simd_make_float3(v0[0], v0[1], v0[2]);
        simd_float3 p1 = simd_make_float3(v1[0], v1[1], v1[2]);
        pose[tr.node].t = p0 + (p1 - p0) * a;
    }
}

static void update_globals(struct avatar * d) {
    for (int32_t i : d->order) {
        simd_float4x4 local = trs_matrix(d->pose[i]);
        d->global[i] = d->parent[i] < 0
            ? local : simd_mul(d->global[d->parent[i]], local);
    }
}

static void compute_pose(struct avatar * d, float t) {
    d->pose = d->rest;
    for (const track & tr : d->clips[d->active].tracks) {
        apply_track(tr, t, d->pose);
    }
    update_globals(d);
}

// The fit is measured on the CPU-skinned rest pose: the accessors'
// min/max are in pre-skin mesh space, two orders of magnitude away
// from the armature's world space, so they cannot frame the camera.

static simd_float4x4 fit_matrix(struct avatar * d) {
    std::vector<simd_float4x4> jm(d->joints.size());
    for (size_t j = 0; j < d->joints.size(); j++) {
        jm[j] = simd_mul(d->global[d->joints[j]], d->ibm[j]);
    }
    simd_float3 lo = simd_make_float3(FLT_MAX, FLT_MAX, FLT_MAX);
    simd_float3 hi = -lo;
    for (const vtx & v : d->verts) {
        simd_float4 p = simd_make_float4(v.pos[0], v.pos[1],
                                         v.pos[2], 1.0f);
        simd_float4 s = simd_make_float4(0.0f, 0.0f, 0.0f, 0.0f);
        for (int k = 0; k < 4; k++) {
            s += v.weights[k] * simd_mul(jm[v.joints[k]], p);
        }
        simd_float3 w = simd_make_float3(s.x, s.y, s.z);
        lo = simd_min(lo, w);
        hi = simd_max(hi, w);
    }
    simd_float3 center = (lo + hi) * 0.5f;
    float scale = fit_size / simd_reduce_max(hi - lo);
    simd_float4x4 st = matrix_identity_float4x4;
    st.columns[0].x = scale;
    st.columns[1].y = scale;
    st.columns[2].z = scale;
    st.columns[3] = simd_make_float4(-center * scale, 1.0f);
    // Centre + uniform scale only; the 3/4 orientation is the default
    // orbit (view_yaw / view_pitch), applied per-frame so a drag can
    // turn it.
    return st;
}

// One glTF mesh, one or more primitives (one per material); each is a
// draw with its own baseColorFactor. The flat-shaded character carries
// 3 (body / belly / crown), the original Apatosaurus 2.

static bool load_primitives(const cgltf_mesh * mesh, struct avatar * d) {
    bool ok = mesh->primitives_count >= 1;
    d->prim.resize(mesh->primitives_count);
    for (size_t p = 0; p < mesh->primitives_count; p++) {
        ok = ok && load_primitive(&mesh->primitives[p], d, &d->prim[p]);
    }
    return ok;
}

static bool load_scene(const cgltf_data * g, struct avatar * d) {
    load_nodes(g, d);
    if (g->meshes_count != 1) { trace(error, "load_scene: expected 1 mesh, found %zu", g->meshes_count); }
    bool ok_prim = g->meshes_count == 1 && load_primitives(&g->meshes[0], d);
    if (g->meshes_count == 1 && !ok_prim) { trace(error, "load_scene: load_primitives failed"); }
    
    bool ok_skin = ok_prim && load_skin(g, d);
    if (ok_prim && !ok_skin) { trace(error, "load_scene: load_skin failed"); }
    
    if (ok_skin) { load_clips(g, d); }
    if (ok_skin && d->clips.empty()) { trace(error, "load_scene: no valid animations found"); }
    
    bool ok = ok_skin && !d->clips.empty();
    if (ok) {
        d->pose = d->rest;
        update_globals(d);
        d->model = fit_matrix(d);
        for (size_t i = 0; i < d->clips.size(); i++) {
            if (d->clips[i].name == "Idle") {
                d->active = int32_t(i);
            }
        }
    }
    return ok;
}

static MTL::RenderPipelineState * make_pipeline(MTL::Device * device,
                                                MTL::Library * lib) {
    MTL::Function * vf = lib->newFunction(NSSTR("avatar_vertex"));
    MTL::Function * ff = lib->newFunction(NSSTR("avatar_fragment"));
    MTL::RenderPipelineState * result = nullptr;
    if (vf != nullptr && ff != nullptr) {
        MTL::RenderPipelineDescriptor * desc =
            MTL::RenderPipelineDescriptor::alloc()->init();
        desc->setVertexFunction(vf);
        desc->setFragmentFunction(ff);
        desc->colorAttachments()->object(0)
            ->setPixelFormat(MTL::PixelFormatBGRA8Unorm);
        desc->setDepthAttachmentPixelFormat(
            MTL::PixelFormatDepth32Float);
        NS::Error * err = nullptr;
        result = device->newRenderPipelineState(desc, &err);
        if (result == nullptr) {
            trace(error, "avatar pipeline failed: %s",
                  err != nullptr
                      ? err->localizedDescription()->utf8String()
                      : "?");
        }
        desc->release();
    } else {
        trace(error, "avatar_vertex / avatar_fragment not in metallib");
    }
    if (vf != nullptr) { vf->release(); }
    if (ff != nullptr) { ff->release(); }
    return result;
}

static bool gpu_init(struct avatar * d, const char * metallib_path) {
    d->device = MTL::CreateSystemDefaultDevice();
    if (d->device != nullptr) {
        d->queue = d->device->newCommandQueue();
        NS::Error * err = nullptr;
        MTL::Library * lib =
            d->device->newLibrary(NSSTR(metallib_path), &err);
        if (lib != nullptr) {
            d->pipeline = make_pipeline(d->device, lib);
            lib->release();
        } else {
            trace(error, "avatar newLibrary(%s): %s", metallib_path,
                  err != nullptr
                      ? err->localizedDescription()->utf8String()
                      : "?");
        }
        MTL::DepthStencilDescriptor * zd =
            MTL::DepthStencilDescriptor::alloc()->init();
        zd->setDepthCompareFunction(MTL::CompareFunctionLess);
        zd->setDepthWriteEnabled(true);
        d->zstate = d->device->newDepthStencilState(zd);
        zd->release();
        d->vbuf = d->device->newBuffer(
            d->verts.data(), d->verts.size() * sizeof(vtx),
            MTL::ResourceStorageModeShared);
        d->ibuf = d->device->newBuffer(
            d->indices.data(), d->indices.size() * sizeof(uint16_t),
            MTL::ResourceStorageModeShared);
        d->jbuf = d->device->newBuffer(
            d->joints.size() * sizeof(simd_float4x4),
            MTL::ResourceStorageModeShared);
        MTL::SamplerDescriptor * sd =
            MTL::SamplerDescriptor::alloc()->init();
        sd->setMinFilter(MTL::SamplerMinMagFilterLinear);
        sd->setMagFilter(MTL::SamplerMinMagFilterLinear);
        d->sampler = d->device->newSamplerState(sd);
        sd->release();
        // 1x1 white default so the fragment shader always has a valid
        // skin texture; Swift replaces it with the real one.
        // texture2DDescriptor returns an autoreleased descriptor - the
        // surrounding pool owns it, so it must NOT be released here.
        MTL::TextureDescriptor * wt =
            MTL::TextureDescriptor::texture2DDescriptor(
                MTL::PixelFormatRGBA8Unorm, 1, 1, false);
        d->skin = d->device->newTexture(wt);
        uint32_t white = 0xFFFFFFFF;
        d->skin->replaceRegion(MTL::Region(0, 0, 1, 1), 0, &white, 4);
    }
    return d->queue != nullptr && d->pipeline != nullptr &&
           d->zstate != nullptr && d->vbuf != nullptr &&
           d->ibuf != nullptr && d->jbuf != nullptr &&
           d->sampler != nullptr && d->skin != nullptr;
}

struct avatar * avatar_create(const char * glb_path,
                          const char * metallib_path) {
    NS::AutoreleasePool * pool = NS::AutoreleasePool::alloc()->init();
    struct avatar * d = new avatar();
    cgltf_options options = {};
    cgltf_data * g = nullptr;
    bool ok_parse = cgltf_parse_file(&options, glb_path, &g) == cgltf_result_success;
    if (!ok_parse) { trace(error, "avatar_create: cgltf_parse_file failed"); }
    
    bool ok_buf = ok_parse && cgltf_load_buffers(&options, g, glb_path) == cgltf_result_success;
    if (ok_parse && !ok_buf) { trace(error, "avatar_create: cgltf_load_buffers failed"); }
    
    bool ok_scene = ok_buf && load_scene(g, d);
    if (ok_buf && !ok_scene) { trace(error, "avatar_create: load_scene failed"); }
    
    bool ok_gpu = ok_scene && gpu_init(d, metallib_path);
    if (ok_scene && !ok_gpu) { trace(error, "avatar_create: gpu_init failed"); }
    
    bool ok = ok_gpu;
    if (g != nullptr) { cgltf_free(g); }
    if (!ok) {
        trace(error, "avatar_create(%s) failed",
              glb_path != nullptr ? glb_path : "(null)");
        avatar_destroy(d);
        d = nullptr;
    } else {
        trace(info, "avatar ready: %zu verts, %zu joints, %zu clips",
              d->verts.size(), d->joints.size(), d->clips.size());
    }
    pool->release();
    return d;
}

void avatar_destroy(struct avatar * d) {
    if (d != nullptr) {
        if (d->skin != nullptr) { d->skin->release(); }
        if (d->sampler != nullptr) { d->sampler->release(); }
        if (d->ztex != nullptr) { d->ztex->release(); }
        if (d->jbuf != nullptr) { d->jbuf->release(); }
        if (d->ibuf != nullptr) { d->ibuf->release(); }
        if (d->vbuf != nullptr) { d->vbuf->release(); }
        if (d->zstate != nullptr) { d->zstate->release(); }
        if (d->pipeline != nullptr) { d->pipeline->release(); }
        if (d->queue != nullptr) { d->queue->release(); }
        if (d->device != nullptr) { d->device->release(); }
        if (d->layer != nullptr) { d->layer->release(); }
        delete d;
    }
}

void avatar_attach_layer(struct avatar * d, void * ca_metal_layer) {
    if (d != nullptr && ca_metal_layer != nullptr) {
        if (d->layer != nullptr) { d->layer->release(); }
        d->layer = reinterpret_cast<CA::MetalLayer *>(ca_metal_layer);
        d->layer->retain();
        d->layer->setDevice(d->device);
        d->layer->setPixelFormat(MTL::PixelFormatBGRA8Unorm);
    }
}

void avatar_set_texture(struct avatar * d, void * mtl_texture) {
    if (d != nullptr && mtl_texture != nullptr) {
        if (d->skin != nullptr) { d->skin->release(); }
        d->skin = reinterpret_cast<MTL::Texture *>(mtl_texture);
        d->skin->retain();
    }
}

void avatar_resize(struct avatar * d, double px_w, double px_h) {
    if (d != nullptr && d->layer != nullptr &&
        px_w > 0.0 && px_h > 0.0) {
        d->layer->setDrawableSize(CGSizeMake(px_w, px_h));
    }
}

int32_t avatar_clip_count(const struct avatar * d) {
    return d != nullptr ? int32_t(d->clips.size()) : 0;
}

const char * avatar_clip_name(const struct avatar * d, int32_t i) {
    bool valid = d != nullptr && i >= 0 &&
                 i < int32_t(d->clips.size());
    return valid ? d->clips[i].name.c_str() : "";
}

void avatar_set_clip(struct avatar * d, int32_t i) {
    if (d != nullptr && i >= 0 && i < int32_t(d->clips.size()) &&
        i != d->active) {
        d->active = i;
        d->elapsed = 0.0;
    }
}

static void ensure_depth(struct avatar * d, MTL::Texture * color) {
    bool stale = d->ztex == nullptr ||
                 d->ztex->width() != color->width() ||
                 d->ztex->height() != color->height();
    if (stale) {
        if (d->ztex != nullptr) { d->ztex->release(); }
        MTL::TextureDescriptor * td =
            MTL::TextureDescriptor::texture2DDescriptor(
                MTL::PixelFormatDepth32Float, color->width(),
                color->height(), false);
        td->setUsage(MTL::TextureUsageRenderTarget);
        td->setStorageMode(MTL::StorageModePrivate);
        d->ztex = d->device->newTexture(td);
    }
}

static uniforms make_uniforms(const struct avatar * d,
                              MTL::Texture * color) {
    float aspect = float(color->width()) / float(color->height());
    simd_float4x4 proj = perspective(fovy_radians, aspect,
                                     0.05f, 16.0f);
    float dist = view_distance / d->view_zoom;
    simd_float4x4 view = matrix_identity_float4x4;
    view.columns[3] = simd_make_float4(0.0f, 0.0f, -dist, 1.0f);
    simd_quatf qyaw = simd_quaternion(d->view_yaw,
                                      simd_make_float3(0, 1, 0));
    simd_quatf qpitch = simd_quaternion(d->view_pitch,
                                        simd_make_float3(1, 0, 0));
    simd_float4x4 orbit = simd_matrix4x4(simd_mul(qpitch, qyaw));
    simd_float4x4 model = simd_mul(orbit, d->model);
    uniforms u;
    u.mvp = simd_mul(proj, simd_mul(view, model));
    u.model = model;
    u.light = simd_make_float4(
        simd_normalize(simd_make_float3(0.4f, 0.8f, 0.45f)), 0.0f);
    // Camera sits at +dist on Z in the framed (post-model) space the
    // normals live in; the shader uses it for the specular half-vector.
    u.camera = simd_make_float4(0.0f, 0.0f, dist, 1.0f);
    return u;
}

static void write_joints(struct avatar * d) {
    simd_float4x4 * out =
        static_cast<simd_float4x4 *>(d->jbuf->contents());
    for (size_t j = 0; j < d->joints.size(); j++) {
        out[j] = simd_mul(d->global[d->joints[j]], d->ibm[j]);
    }
}

static void draw(struct avatar * d, CA::MetalDrawable * drawable) {
    MTL::Texture * color = drawable->texture();
    ensure_depth(d, color);
    uniforms u = make_uniforms(d, color);
    MTL::CommandBuffer * cmd = d->queue->commandBuffer();
    MTL::RenderPassDescriptor * pass =
        MTL::RenderPassDescriptor::renderPassDescriptor();
    MTL::RenderPassColorAttachmentDescriptor * ca =
        pass->colorAttachments()->object(0);
    ca->setTexture(color);
    ca->setLoadAction(MTL::LoadActionClear);
    ca->setStoreAction(MTL::StoreActionStore);
    ca->setClearColor(MTL::ClearColor(0.0, 0.0, 0.0, 0.0));
    MTL::RenderPassDepthAttachmentDescriptor * da =
        pass->depthAttachment();
    da->setTexture(d->ztex);
    da->setLoadAction(MTL::LoadActionClear);
    da->setStoreAction(MTL::StoreActionDontCare);
    da->setClearDepth(1.0);
    MTL::RenderCommandEncoder * enc = cmd->renderCommandEncoder(pass);
    enc->setRenderPipelineState(d->pipeline);
    enc->setDepthStencilState(d->zstate);
    enc->setFrontFacingWinding(MTL::WindingCounterClockwise);
    enc->setCullMode(MTL::CullModeBack);
    enc->setVertexBuffer(d->vbuf, 0, 0);
    enc->setVertexBuffer(d->jbuf, 0, 1);
    enc->setVertexBytes(&u, sizeof(u), 2);
    enc->setFragmentBytes(&u, sizeof(u), 0);
    enc->setFragmentTexture(d->skin, 0);
    enc->setFragmentSamplerState(d->sampler, 0);
    for (const prim_range & p : d->prim) {
        enc->setFragmentBytes(&p.color, sizeof(p.color), 1);
        enc->drawIndexedPrimitives(MTL::PrimitiveTypeTriangle,
                                   NS::UInteger(p.index_count),
                                   MTL::IndexTypeUInt16, d->ibuf,
                                   NS::UInteger(p.index_bytes));
    }
    enc->endEncoding();
    cmd->presentDrawable(drawable);
    cmd->commit();
    // Synchronous on purpose: the joint + depth resources are reused
    // every frame, and a wait keeps them race-free without a ring.
    cmd->waitUntilCompleted();
}

void avatar_frame(struct avatar * d, double dt_seconds) {
    NS::AutoreleasePool * pool = NS::AutoreleasePool::alloc()->init();
    CA::MetalDrawable * drawable =
        d != nullptr && d->layer != nullptr && d->pipeline != nullptr
            ? d->layer->nextDrawable() : nullptr;
    if (drawable != nullptr) {
        double dt = d->paused ? 0.0 : std::clamp(dt_seconds, 0.0, 0.1);
        double duration = double(d->clips[d->active].duration);
        d->elapsed = fmod(d->elapsed + dt, duration);
        compute_pose(d, float(d->elapsed));
        write_joints(d);
        draw(d, drawable);
    }
    pool->release();
}

// Drag accumulates yaw (around up) and pitch (clamped so the frog never
// flips past straight up/down). Zoom is a bounded multiplier. A paused
// frog still renders, so orbiting a frozen pose works.

void avatar_orbit(struct avatar * d, float dyaw, float dpitch) {
    if (d != nullptr) {
        d->view_yaw += dyaw;
        d->view_pitch = std::clamp(d->view_pitch + dpitch,
                                   -pitch_limit, pitch_limit);
    }
}

void avatar_zoom(struct avatar * d, float factor) {
    if (d != nullptr && factor > 0.0f) {
        d->view_zoom = std::clamp(d->view_zoom * factor,
                                  zoom_min, zoom_max);
    }
}

void avatar_set_paused(struct avatar * d, int paused) {
    if (d != nullptr) { d->paused = paused != 0; }
}

void avatar_log_view(const struct avatar * d) {
    if (d != nullptr) {
        trace(info, "avatar view: yaw=%.3f pitch=%.3f zoom=%.3f "
                    "clip=%s t=%.2f", d->view_yaw, d->view_pitch,
              d->view_zoom, d->clips[d->active].name.c_str(),
              d->elapsed);
    }
}
