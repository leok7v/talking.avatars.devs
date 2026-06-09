---
name: App/Dino design intent
description: The skinned-glTF dino overlay - pure-C++ metal-cpp renderer behind the dino.h C ABI, SwiftUI host; the asset ships pre-massaged; vendor/mtl.cc stays the single metal-cpp impl TU
type: project
---

## What it is

A self-contained demo overlay: `DinoPanel` (App/Dino/DinoView.swift)
floats over the frog UI and plays the dino's five animation
clips (Attack, Idle/"Wag", Jump, Run, Walk). The panel now loads
`Resources/DinoKing.glb` (the crowned cartoon dino matching dino.png);
`Resources/Apatosaurus.glb` stays in-repo for A/B (flip the resource
name in `DinoEngine.init`). All GPU work is C++ in
App/Dino/dino.cpp behind the `dino.h` C ABI (same bridging pattern as
llm.h/tts.h); Swift owns only the CAMetalLayer, the display link, and
the buttons. Opened by the lizard button, cmd-shift-D, or the
"Show Dino..." menu item (`.showDino` notification, mirroring
`.openSettings`).

## Architecture

- `Resources/DinoKing.glb` is the SHIPPED panel asset: the crowned
  cartoon dino. It was generated locally from dino.png by Hunyuan3D-2.1
  shape-gen on MPS (see [[hunyuan3d-local-mps]]) then run through
  `rnd/dino/build_character.py` (headless Blender): decimate to ~7k
  tris, re-fit the Apatosaurus 29-bone armature onto the cute
  proportions via a per-axis bounding-box remap, scale the clip
  location channels by the same ratio, auto-weight rebind, flat
  region-color (green body / cream belly by downward normal / gold
  crown by top-Z slice), export. Same 5 clip names, so the renderer is
  untouched except the multi-primitive generalization. Re-run
  build_character.py to regenerate; do not hand-edit the resource.
  Pending art (not automated; thresholds at the top of
  build_character.py): glossy eyes (add as 2 spheres on the Head bone),
  spots, finer belly/crown lines.
- `Resources/Apatosaurus.glb` is the original MASSAGED asset, produced
  by `rnd/dino/massage-glb.py` from the raw Quaternius GLB (CC0; see
  DINO-INFO.md): Stegosaurus_Death clip stripped, `Armature|
  Apatosaurus_` prefixes removed, orphaned accessors/bufferViews
  garbage-collected, near-black baseColorFactors brightened. Kept for
  A/B; the rig + 5 clips are the donor for DinoKing.
- dino.cpp: cgltf (vendor/cgltf/cgltf.h, MIT, v1.15) parses the GLB at
  create; per frame the CPU samples the active clip (lerp/slerp,
  LINEAR-only asset) into 29 joint matrices, the shader
  (App/Dino/dino.metal, built into default.metallib alongside
  bn.metal) does 4-influence linear-blend skinning + Lambert.
- N primitives (one per material, one draw each with its own
  baseColorFactor) share one rebased u16 index buffer and one
  interleaved 48-byte vertex buffer (packed_float3 pos/nrm, ushort4
  joints, float4 weights) read by [[vertex_id]] - no vertex
  descriptor. DinoKing has 3 prims, Apatosaurus 2.
- The camera fit is computed from the CPU-skinned rest pose at load;
  view constants (fit_size, yaw, tilt, distance, fovy) sit at the top
  of dino.cpp.

## Load-bearing invariants

- vendor/mtl.cc is the ONLY metal-cpp `*_PRIVATE_IMPLEMENTATION` TU
  and now includes QuartzCore.hpp so the CA selector tables exist for
  dino.cpp's CAMetalLayer use. Adding a second impl TU duplicates
  symbols; removing the QuartzCore include breaks the dino link.
- Per the glTF spec the skin matrices fully place the vertices: node
  41's own TRS (scale 100, -90 deg X) is never applied to the mesh.
  Multiplying it in shows up as a giant/lying-down dino.
- The accessors' min/max are pre-skin mesh space (~0.5 units); the
  skinned rest pose is ~50 units long. Any framing math must use the
  CPU-skinned AABB, not the accessor bounds.
- dino_frame is synchronous (waitUntilCompleted) so the single joint
  buffer and depth texture are race-free; switching to async needs a
  buffer ring.
- The Death filter (`strstr(name, "Death")`) lives in load_clips, so
  Swift builds buttons blindly from dino_clip_count/name. The massage
  already removed the clip; the filter is defense in depth.
- The C side defaults to the Idle clip by name; DinoEngine mirrors
  that assumption (`firstIndex(of: "Idle")`).
- CADisplayLink retains its Coordinator target; the representable's
  dismantle calls stop() to break the cycle, and tick skips frames
  while `backgrounded` is set.

## What it is NOT

- Not wired into Talk/LLM - the panel is pure demo UI; no
  conversational coupling.
- Not a general glTF viewer: exactly 1 mesh + 1 skin, <=65536 verts
  (u16). N primitives are fine now; scale channels are skipped
  (DinoKing's are identity) and STEP samplers are read as LINEAR. A
  rig/clip set must come from the Apatosaurus donor (29 named joints)
  via build_character.py, not an arbitrary skeleton.
- No synthesized head-turn/stomp overrides yet (DINO-PLAN.md sec 11,
  deferred); Idle's tail wag covers the "wag" ask.
