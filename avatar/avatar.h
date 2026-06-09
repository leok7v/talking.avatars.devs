// Public surface of the avatar renderer: one skinned-glTF character
// (frog today; hamster, dinosaur, ... later - the renderer is
// character-agnostic, the GLB is the character) drawn with metal-cpp
// onto a CAMetalLayer the host hands over as a void*. Implementation
// lives in avatar.cpp. All calls are main-thread; the GPU work inside
// avatar_frame is synchronous (the frame is presented before the call
// returns).

#ifndef AVATAR_H
#define AVATAR_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

struct avatar;

// Factory + destructor. avatar_create loads the GLB, builds every GPU
// resource, and returns NULL on any failure (see trace at error level).
// `metallib_path` is the app's compiled default.metallib holding the
// avatar_vertex / avatar_fragment functions.
struct avatar * avatar_create(const char * glb_path,
                          const char * metallib_path);
void          avatar_destroy(struct avatar * d);

// `ca_metal_layer` is a CAMetalLayer the caller keeps alive for the
// avatar's lifetime (the renderer retains it too). The renderer sets the
// layer's device and pixel format; the caller sets isOpaque = false so
// the clear-to-transparent frame composites over the app background.
void avatar_attach_layer(struct avatar * d, void * ca_metal_layer);
// `mtl_texture` is an MTLTexture the caller keeps alive (the skin). The
// renderer retains it and samples it via the mesh's TEXCOORD_0.
void avatar_set_texture(struct avatar * d, void * mtl_texture);
void avatar_resize(struct avatar * d, double px_w, double px_h);

// Clips are death-filtered at load: anything named *Death* never
// appears. Names point into the avatar and stay valid until destroy.
int32_t      avatar_clip_count(const struct avatar * d);
const char * avatar_clip_name(const struct avatar * d, int32_t i);
void         avatar_set_clip(struct avatar * d, int32_t i);

// Advance the active clip by dt seconds (looping), skin, draw, present.
// No-op until a layer is attached and sized. A paused avatar still draws
// (so orbit/zoom keep working on a frozen pose).
void avatar_frame(struct avatar * d, double dt_seconds);

// Interactive view. avatar_orbit accumulates a drag (radians; pitch is
// clamped), avatar_zoom multiplies a bounded zoom, avatar_set_paused stops
// the clip advancing, avatar_log_view traces the current yaw/pitch/zoom +
// clip + time so a hand-found pose can be read back.
void avatar_orbit(struct avatar * d, float dyaw, float dpitch);
void avatar_zoom(struct avatar * d, float factor);
void avatar_set_paused(struct avatar * d, int paused);
void avatar_log_view(const struct avatar * d);

#ifdef __cplusplus
}
#endif
#endif // AVATAR_H
