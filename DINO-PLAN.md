# DINO-PLAN.md

Brief for a claude-code agent. Build a skinned-glTF dino renderer in
C++ (`vendor/metal-cpp/`, pure-C++ Metal), expose it to Swift through a
C ABI (the same `llm.h`/`llm.c` bridging pattern already used in this
project), and overlay it onto the existing **Talking Frog** SwiftUI app
with buttons that play the dino's animation clips. **Read
`code-poet`, `leo-apple-development`, and `leo-testing-code-quality`
before writing a single line.** The conventions section at the bottom
is non-negotiable, in both Swift and C++.

Do not narrate. Make the smallest correct change. Read each existing
file before editing it.

---

## 1. Asset — already inspected, trust these numbers

File: `App/Resources/Apatosaurus.glb` (CC0, FBX2glTF v0.9.7, glTF 2.0,
Y-up, right-handed, ~372 KB). Bundle it as a resource; load by path.

- **One mesh, two primitives**, both `mode=4` (triangles), `u16`
  indices. prim 0 → material 0 (`"Material"`), 1146 indices. prim 1 →
  material 1 (`"Brown"`), 3168 indices.
- Each primitive has `POSITION`, `NORMAL`, `JOINTS_0` (u16 vec4),
  `WEIGHTS_0` (f32 vec4). 790 vertices total.
- **No textures, no UVs, no vertex colors.** Color is a flat
  `baseColorFactor` per material (both dark; you will likely want to
  brighten them — see §7).
- **Skin:** 1 skin, 29 joints, inverseBindMatrices at accessor 194,
  skeleton root = node 2. Mesh+skin live on node 41 (`"Cylinder"`),
  which carries its own TRS.
- **Bind-pose bounds:** roughly x ±0.028, y −0.221..0.276, z
  −0.019..0.097. Tiny and off-center — normalize by AABB (§6 step 6).
- **All animation samplers are LINEAR.** No CUBICSPLINE/STEP to handle.

Joint names you will reference by name (not index): `root`, `Body`,
`Hips`, `Torso`, `Shoulders`, `Back`, `Neck`, `Head`, `Tail1`..`Tail5`,
and per-leg `FrontUpLeg/FrontLowLeg/FrontFoot` and
`BackUpLeg/BackLowLeg/BackFoot`, each `.L`/`.R`, plus `FrontLeg.*`,
`BackLeg.*`.

**Clips (index, name, seconds):**

| idx | name                 | sec  | expose? |
|-----|----------------------|------|---------|
| 0   | Apatosaurus_Attack   | 1.88 | yes     |
| 1   | Apatosaurus_Idle     | 4.25 | yes (tail wag) |
| 2   | Apatosaurus_Jump     | 1.83 | yes     |
| 3   | Apatosaurus_Run      | 1.46 | yes     |
| 4   | Apatosaurus_Walk     | 5.21 | yes     |
| 5   | Stegosaurus_Death    | 1.58 | **NO**  |

Skip any clip whose name contains `"Death"` — do not hardcode index 5.
The Idle clip already wags `Tail1`..`Tail5`; that covers "wag its
tail" out of the box.

---

## 2. Architecture — C ABI bridge, not Swift/C++ interop

All Metal lives in C++ behind an opaque handle. Swift talks to it
through `extern "C"` functions declared in `dino.h` and reached via the
bridging header — exactly like `llm.h`. No Swift/C++ interop mode, no
ObjC. metal-cpp is pure C++; a `CA::MetalLayer*` is the CAMetalLayer
object pointer reinterpreted, so Swift hands the layer over as a
`void*` (`Unmanaged.passUnretained(layer).toOpaque()`) and C++ does
`reinterpret_cast<CA::MetalLayer*>(ptr)` — no `__bridge`, stays `.cpp`.

Swift owns: the platform view + its `CAMetalLayer`, the display link,
the buttons. C++ owns: device, queue, pipeline, depth texture, all
GPU buffers, the glTF data, the skinning math, and per-frame
draw+present. Swift is a thin host.

---

## 3. Files to create

```
vendor/metal-cpp/                 (already vendored; header search path)
vendor/cgltf/cgltf.h              (single-header glTF/GLB parser, MIT)
App/Resources/Apatosaurus.glb     (the asset)
App/Dino/dino.h                   (C ABI)
App/Dino/dino.cpp                 (metal-cpp renderer + loader + skin)
App/Dino/dino.metal               (skinned vertex + lambert fragment)
App/Dino/metalcpp_impl.cpp        (the one metal-cpp impl TU)
App/Dino/DinoView.swift           (representable + DinoPanel + ticker)
App/<App>-Bridging-Header.h       (add: #import "Dino/dino.h")
```

Edits (minimal): `App/ContentView.swift` (§9), `App/App.swift` (§10).

On the parser: `cgltf.h` is the pragmatic choice — one vendored header,
same model as metal-cpp, and it removes the JSON + accessor-decode
drudgery so `dino.cpp` stays about Metal and skinning. Since the layout
above is fully known you *could* hand-roll the reader; not worth the
JSON parser. Use cgltf unless you decide otherwise.

---

## 4. `dino.h` — the whole C ABI

```c
#ifndef DINO_H
#define DINO_H
#ifdef __cplusplus
extern "C" {
#endif
typedef struct dino dino;          /* opaque */
dino *dino_create(const char *glb_path);
void dino_destroy(dino *d);
void dino_attach_layer(dino *d, void *ca_metal_layer);
void dino_resize(dino *d, double px_w, double px_h);
int  dino_clip_count(const dino *d);
const char *dino_clip_name(const dino *d, int i);
void dino_set_clip(dino *d, int i);
void dino_frame(dino *d, double dt_seconds);
#ifdef __cplusplus
}
#endif
#endif
```

`dino_create` loads the glb and builds every GPU resource it can
without a layer. `dino_attach_layer` records the layer and builds the
pipeline using its `pixelFormat`. `dino_frame` advances the active
clip by `dt`, recomputes joint matrices, draws both primitives, and
presents. `dino_clip_count`/`dino_clip_name` return the death-filtered
list so Swift builds buttons without knowing clip semantics.

---

## 5. `metalcpp_impl.cpp`

The single translation unit that defines the metal-cpp
implementation. Nothing else in it.

```cpp
#define NS_PRIVATE_IMPLEMENTATION
#define CA_PRIVATE_IMPLEMENTATION
#define MTL_PRIVATE_IMPLEMENTATION
#include <Metal/Metal.hpp>
#include <QuartzCore/QuartzCore.hpp>
```

Every other `.cpp` includes those headers without the macros.

---

## 6. `dino.cpp` — the real work, and the three bugs to avoid

Load (cgltf): `cgltf_parse_file` + `cgltf_load_buffers` +
`cgltf_validate`. Read both primitives into one interleaved vertex
buffer `{float3 pos; float3 nrm; ushort4 joints; float4 weights;}` plus
a `u16` index buffer per primitive, and keep each primitive's
`baseColorFactor`.

Per-frame joint matrices (CPU, 29 × `float4x4`, uploaded as one
buffer):

1. Find the active clip's local time: `t = fmod(elapsed, duration)`.
2. For each channel, binary-search the input times, LINEAR-interpolate
   the output (vec3 lerp for T/S, quaternion **nlerp** for R), and
   write that node's local T/R/S. Nodes no channel touches keep their
   rest TRS from the glb.
3. Compose each node's local matrix `M = T * R * S`.
4. Walk the hierarchy from the scene root: `global = parentGlobal *
   local`. One pass, parents before children (the node order is
   already topological; assert it).
5. `jointMatrix[j] = global[ joints[j] ] * inverseBind[j]`.
6. Apply a single normalize+orient matrix `N` (built once from the
   bind-pose AABB: translate center→origin, uniform scale to fit,
   then a fixed yaw+small tilt for a 3/4 view) as the camera/model
   transform — pass `N` separately to the shader, do **not** bake it
   into joint matrices.

**Bug 1 (glTF skin space):** per spec the skinned mesh ignores node
41's own world transform — the joint matrices fully place the verts. Do
**not** also multiply by node 41's global. If you see a double offset,
this is why.

**Bug 2 (quaternion layout):** glTF stores `x,y,z,w`. Build the
rotation matrix in that order; a swapped `w` gives a mirrored/spinning
dino.

**Bug 3 (normals):** transform normals by the upper-left 3×3 of the
skin matrix (skinned, in the vertex shader), then normalize. Uniform
scale only, so no inverse-transpose needed.

Render: one `CA::MetalDrawable` via `layer->nextDrawable()`, a
`Depth32Float` depth texture sized to the drawable, depth test `less`,
write on, cull back. Clear color `(0,0,0,0)` and set the layer
`opaque=false` so the dino composites over the SwiftUI gradient. Draw
prim 0 then prim 1, each setting its `baseColorFactor`. Wrap the whole
frame in an `NS::AutoreleasePool` (nextDrawable autoreleases). Retain
long-lived objects with `NS::SharedPtr`/`NS::TransferPtr`; free what you
retain in `dino_destroy`. `assert` the device, queue, library, and
drawable.

---

## 7. `dino.metal`

One vertex function: linear-blend skin (4 influences), output clip
position `N * camera? * skinnedPos` and the skinned world normal. One
fragment function: a single directional light, Lambert + small ambient,
modulated by the per-primitive `baseColorFactor`, alpha = 1. The stored
material colors are dark; pass a brightness/ý gamma factor or just
choose a fixed sauropod green/tan in the uniform if the agent prefers
the render's look over the asset's flat browns — your call, keep it one
uniform. Compile with the target into `default.metallib`; load via
`device->newDefaultLibrary()`.

---

## 8. `DinoView.swift` — host + buttons (self-contained)

Put the whole dino UI here so `ContentView` barely changes. Provide:

- A `DinoMetalView` representable. macOS → `NSViewRepresentable`, iOS →
  `UIViewRepresentable`. **Encapsulate the platform split in one
  helper** `makeMetalLayerView() -> PlatformView` (layer-backed view
  whose `layer`/`wantsLayer` is a `CAMetalLayer`); do not scatter
  `#if os` through the body. A `typealias PlatformViewRep` selects the
  protocol once.
- A `Coordinator` that owns the `dino` handle and the display link.
  Create the link in one helper `makeDisplayLink(_:)` —
  `CADisplayLink` works on iOS and macOS 14+; if the deployment target
  is older macOS, fall back to `CVDisplayLink` inside that same helper
  so the call site stays clean. The tick computes `dt` and calls
  `dino_frame`. Pause the link when the view disappears / the app is
  backgrounded (the app already tracks `backgrounded` on iOS).
- On `updateNSView`/`updateUIView`: push the drawable size
  (`bounds * contentScale`) via `dino_resize`, and the selected clip
  via `dino_set_clip`.
- A `DinoPanel` view: the `DinoMetalView` in a rounded card, a row of
  buttons built from `dino_clip_count`/`dino_clip_name` (so "no death"
  is enforced in C, not the UI), and a close control bound to a
  `@Binding var isPresented: Bool`. Tapping a button sets the selected
  clip `@State`, which flows through `updateView` to `dino_set_clip`.

Friendly button labels can map names → words (Idle→"Wag", Walk, Run,
Jump, Attack); keep the mapping a small pure function.

---

## 9. `ContentView.swift` overlay — minimal diff

The `main` view already layers overlays. Add exactly:

- One state: `@State private var showDino = false`.
- One toggle button (SF Symbol `lizard.fill`) inside the existing
  `.overlay(alignment: .topLeading)` group next to `settingsButton`, or
  its own leading-bottom overlay — match the surrounding button style
  (`.buttonStyle(.plain)`, secondary tint).
- One overlay: `.overlay { if showDino { DinoPanel(isPresented:
  $showDino).transition(.opacity) } }` plus an `.animation(... value:
  showDino)` line consistent with the others.

Nothing else in `ContentView` changes. Do not refactor `main`.

---

## 10. `App.swift` command — mirror the existing pattern

The file already defines `Notification.Name.openSettings` and a
macOS `CommandGroup` that posts it. Add the dino the same way, so the
diff matches what's there:

- `static let showDino = Notification.Name("frog.showDino")`.
- A macOS `CommandGroup(after: .appSettings)` (or alongside the
  Settings button) with a `Button("Show Dino…")` posting `.showDino`,
  `keyboardShortcut("d", modifiers: [.command, .shift])`.
- In `ContentView.main`, add an `#if os(macOS)` `.onReceive` for
  `.showDino` that sets `showDino = true` — placed next to the existing
  `.openSettings` receiver so the platform block isn't duplicated
  elsewhere.

iOS has no menu; the `ContentView` toggle button covers it.

---

## 11. Phase 2 (optional) — the isolated "head turn" and "stomp"

The clips give locomotion + a tail-wagging Idle, but there is no
standalone head-turn or leg-stomp clip. If you want the exact three
motions from the original ask, synthesize them as runtime overrides
**after** sampling Idle (so the tail keeps wagging), before step 3 in
§6:

- **Head turn:** drive `Head` (optionally `Neck`) local yaw with an
  ease-in-out arc out to ~±35° and back over ~1.5 s.
- **Stomp:** drive one foreleg chain (`FrontUpLeg.R` +
  `FrontLowLeg.R`) through a lift→slam arc with a small `Body` bob.

Expose them as two extra clip-like entries from `dino_clip_count` so
the buttons appear automatically. Keep each as a small pure function
`(node, phase) -> localTRS`. This is a stretch goal — land §1–§10
first and confirm the five real clips play.

---

## 12. Build integration checklist

- Add `vendor/metal-cpp` and `vendor/cgltf` to **Header Search Paths**.
- Compile `dino.cpp` + `metalcpp_impl.cpp` as **C++17** (or 20). No
  ARC, no ObjC. `cgltf.h` impl macro (`CGLTF_IMPLEMENTATION`) goes in
  exactly one TU (put it in `dino.cpp` or its own tiny TU).
- Link **Metal**, **QuartzCore**, **Foundation** frameworks.
- Add `Apatosaurus.glb` to the app target's Copy Bundle Resources;
  `dino_create(Bundle.main.path(forResource:"Apatosaurus",
  ofType:"glb"))`.
- Bridging header imports `Dino/dino.h`.
- Ensure `.metal` is in the target so `default.metallib` is built.

---

## 13. Conventions — enforced, Swift *and* C++

From `code-poet` / user preferences. Violations get rejected:

- **No `guard let … else { return }`.** Single-entry, single-exit:
  nested `if let` with one mutable result, one `return` at the bottom.
- **No early returns** anywhere. Nest instead. Same for C++ (`if`-tree
  to one bottom `return`, no mid-body `return`).
- **79-column hard limit.** Not 80.
- **Zero blank lines inside function bodies.** Whitespace separates
  functions, not sections within one.
- **Comments explain *why*, never *what*.** No `// draw both prims`
  over an obvious loop.
- **No `$0`** — named closure params: `{ value in … }`.
- **No `// MARK:`.**
- **No `break`/`continue`** — express the exit in the loop predicate or
  extract a helper.
- No `var done = false` flag loops. Encapsulate each `#if os(...)` in
  one helper; don't scatter. `_` external labels when the type is
  obvious. Variables declared near first use, one per line,
  initialized. Short names where unambiguous. `assert` internal
  invariants. Functions short enough to read in an 80×24 terminal —
  when one grows, extract a named helper, do not nest deeper or add an
  early return.
- **Minimal diffs.** Touch only what the task needs. No gratuitous
  reformatting of `ContentView`/`App.swift`.

---

## 14. Smoke test (acceptance)

1. App launches, Talking Frog unchanged.
2. Lizard button (and ⌘⇧D on macOS) toggles the dino panel.
3. Dino renders over the gradient (transparent background), upright,
   framed, lit — not a dark blob, not inside-out, not mirrored.
4. Five buttons, no "Death". Idle visibly wags the tail; Walk/Run move
   the legs and neck; Jump and Attack play and loop cleanly.
5. Switching clips is instant; no per-frame allocation in `dino_frame`
   (joint buffer reused). Closing the panel stops the display link.
6. No leaks across open/close cycles (`dino_destroy` frees every
   retained object).
