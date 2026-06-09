// Skinned vertex + lit fragment for the dino. Buffer layouts mirror
// dino.cpp: vtx_in is the packed 64-byte interleaved vertex (now with a
// COLOR_0), uniforms is the per-frame block (now with the camera world
// position). The body's green/cream/spots/shoulder marks live in the
// vertex color; the crown/eyes carry their colour in baseColorFactor.
// A cheap procedural value-noise perturbs the normal for a soft plushy
// skin-bump read, and a Blinn-Phong term gives the gold crown its
// glint. No textures, no UVs.

#include <metal_stdlib>
using namespace metal;

// Mirrors the C++ `vtx` byte-for-byte (72 bytes, 4-byte fields). The
// weights/color/uv are packed so the array stride stays 72 and matches
// the host buffer; a plain float4 would force a 16-byte struct
// alignment, stride the array at 80, and read each vertex misaligned.
struct vtx_in {
    packed_float3 pos;
    packed_float3 nrm;
    ushort4       joints;
    packed_float4 weights;
    packed_float4 color;
    packed_float2 uv;
};

struct uniforms {
    float4x4 mvp;
    float4x4 model;
    float4   light;
    float4   camera;
};

struct dino_varyings {
    float4 position [[position]];
    float3 normal;
    float3 world;
    float4 color;
    float2 uv;
};

vertex dino_varyings dino_vertex(
    uint vid [[vertex_id]],
    const device vtx_in * verts [[buffer(0)]],
    const device float4x4 * joints [[buffer(1)]],
    constant uniforms & u [[buffer(2)]]) {
    vtx_in v = verts[vid];
    float4x4 skin = v.weights.x * joints[v.joints.x] +
                    v.weights.y * joints[v.joints.y] +
                    v.weights.z * joints[v.joints.z] +
                    v.weights.w * joints[v.joints.w];
    float4 world = skin * float4(float3(v.pos), 1.0);
    float3 n = (skin * float4(float3(v.nrm), 0.0)).xyz;
    dino_varyings out;
    out.position = u.mvp * world;
    out.world = (u.model * world).xyz;
    out.normal = (u.model * float4(n, 0.0)).xyz;
    out.color = v.color;
    out.uv = v.uv;
    return out;
}

// Hash-based value noise, smoothed by trilinear interpolation over the
// integer lattice - enough for a low-amplitude skin bump without a
// texture.

static float hash(float3 p) {
    p = fract(p * 0.3183099 + 0.1);
    p *= 17.0;
    return fract(p.x * p.y * p.z * (p.x + p.y + p.z));
}

static float vnoise(float3 x) {
    float3 i = floor(x);
    float3 f = fract(x);
    float3 w = f * f * (3.0 - 2.0 * f);
    float n000 = hash(i + float3(0, 0, 0));
    float n100 = hash(i + float3(1, 0, 0));
    float n010 = hash(i + float3(0, 1, 0));
    float n110 = hash(i + float3(1, 1, 0));
    float n001 = hash(i + float3(0, 0, 1));
    float n101 = hash(i + float3(1, 0, 1));
    float n011 = hash(i + float3(0, 1, 1));
    float n111 = hash(i + float3(1, 1, 1));
    float nx00 = mix(n000, n100, w.x);
    float nx10 = mix(n010, n110, w.x);
    float nx01 = mix(n001, n101, w.x);
    float nx11 = mix(n011, n111, w.x);
    float nxy0 = mix(nx00, nx10, w.y);
    float nxy1 = mix(nx01, nx11, w.y);
    return mix(nxy0, nxy1, w.z);
}

fragment float4 dino_fragment(
    dino_varyings in [[stage_in]],
    constant uniforms & u [[buffer(0)]],
    constant float4 & base [[buffer(1)]],
    texture2d<float> skin [[texture(0)]],
    sampler smp [[sampler(0)]]) {
    float3 n = normalize(in.normal);
    // Perturb the normal by the gradient of a small high-frequency
    // noise so the flat skin catches a soft bumpy shading.
    float e = 0.35;
    float3 q = in.world * 9.0;
    float3 grad = float3(vnoise(q + float3(e, 0, 0)) - vnoise(q),
                         vnoise(q + float3(0, e, 0)) - vnoise(q),
                         vnoise(q + float3(0, 0, e)) - vnoise(q));
    n = normalize(n + 0.12 * grad);
    float3 l = u.light.xyz;
    float lit = saturate(dot(n, l));
    float3 albedo = skin.sample(smp, in.uv).rgb;
    float3 shade = albedo * (0.36 + 0.64 * lit);
    float3 view = normalize(u.camera.xyz - in.world);
    float3 hv = normalize(l + view);
    float spec = pow(saturate(dot(n, hv)), 36.0);
    // The skin is matte velvet - no glint. Only the metal crown reflects:
    // it is the one bright, warm, low-blue material, so key the highlight
    // off (high luminance AND low blue) to leave the cream belly matte.
    float lum = dot(albedo, float3(0.299, 0.587, 0.114));
    float metal = saturate((lum - 0.5) * 2.2) * saturate(1.0 - albedo.b * 1.6);
    // Glossy near-black eyes/nose would otherwise shade to flat black
    // holes (we dropped PBR specular for plushness). Give the darkest
    // albedo a tight catchlight plus a faint ambient lift so it reads as
    // a wet convex eye instead of a void.
    float wet = saturate((0.07 - lum) / 0.07);
    float catchlight = pow(saturate(dot(n, hv)), 90.0);
    float3 rgb = shade + 0.55 * metal * spec
                 + wet * (0.85 * catchlight + 0.04);
    return float4(rgb, 1.0);
}
