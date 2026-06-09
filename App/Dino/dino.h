// Public surface of the dino renderer: a skinned-glTF Apatosaurus drawn
// with metal-cpp onto a CAMetalLayer the host hands over as a void*.
// Implementation lives in dino.cpp. All calls are main-thread; the GPU
// work inside dino_frame is synchronous (the frame is presented before
// the call returns).

#ifndef DINO_H
#define DINO_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

struct dino;

// Factory + destructor. dino_create loads the GLB, builds every GPU
// resource, and returns NULL on any failure (see trace at error level).
// `metallib_path` is the app's compiled default.metallib holding the
// dino_vertex / dino_fragment functions.
struct dino * dino_create(const char * glb_path,
                          const char * metallib_path);
void          dino_destroy(struct dino * d);

// `ca_metal_layer` is a CAMetalLayer the caller keeps alive for the
// dino's lifetime (the renderer retains it too). The renderer sets the
// layer's device and pixel format; the caller sets isOpaque = false so
// the clear-to-transparent frame composites over the app background.
void dino_attach_layer(struct dino * d, void * ca_metal_layer);
// `mtl_texture` is an MTLTexture the caller keeps alive (the skin). The
// renderer retains it and samples it via the mesh's TEXCOORD_0.
void dino_set_texture(struct dino * d, void * mtl_texture);
void dino_resize(struct dino * d, double px_w, double px_h);

// Clips are death-filtered at load: anything named *Death* never
// appears. Names point into the dino and stay valid until destroy.
int32_t      dino_clip_count(const struct dino * d);
const char * dino_clip_name(const struct dino * d, int32_t i);
void         dino_set_clip(struct dino * d, int32_t i);

// Advance the active clip by dt seconds (looping), skin, draw, present.
// No-op until a layer is attached and sized. A paused dino still draws
// (so orbit/zoom keep working on a frozen pose).
void dino_frame(struct dino * d, double dt_seconds);

// Interactive view. dino_orbit accumulates a drag (radians; pitch is
// clamped), dino_zoom multiplies a bounded zoom, dino_set_paused stops
// the clip advancing, dino_log_view traces the current yaw/pitch/zoom +
// clip + time so a hand-found pose can be read back.
void dino_orbit(struct dino * d, float dyaw, float dpitch);
void dino_zoom(struct dino * d, float factor);
void dino_set_paused(struct dino * d, int paused);
void dino_log_view(const struct dino * d);

#ifdef __cplusplus
}
#endif
#endif // DINO_H
