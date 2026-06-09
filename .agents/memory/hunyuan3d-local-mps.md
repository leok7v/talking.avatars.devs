---
name: Hunyuan3D-2.1 runs locally on M3 - shape via MPS, texture via the MLX fork
description: How to generate a cute-character mesh from an image locally on Apple Silicon for the dino asset pipeline - shape works on MPS (PyTorch Mac fork), AND texture now works via the dgrauet MLX fork; the pymeshlab gotcha + timings + the 2026-06-07 MLX texture validation
type: project
---

Local image-to-3D for the dino character asset (see [[dino-intent]]) is
viable on this M3/24GB Mac for BOTH shape and texture.

**CORRECTION (2026-06-07):** the earlier "texture is CUDA-locked, does NOT
run on Apple Silicon" claim is STALE. It is true of the *upstream* CUDA repo
and the Brainkeys/theiveil shape-only Mac forks (which self-skip texture),
but the native-MLX fork `github.com/dgrauet/Hunyuan3D-2.1-mlx` ports the
FULL Stage-2 PBR texture pipeline (Metal rasterizer via mlx-arsenal, MLX
UNet/VAE/DINOv2/RealESRGAN) and it WORKS. Validated end-to-end on M3/24GB:
shipped mermaid case (40k-face pre-UV'd mesh + ref image) → 4096² baseColor
+ 4096² metallic-roughness GLB, doubleSided, in ~15.5 min wall (77.6s load +
853.6s for 6 views@512 diffusion+SR+bake), peak ~21.8GB unified (fits 24GB,
tight). Fully MLX, no torch/CUDA on the path. Install (NOT requirements.txt):
`uv pip install mlx mlx-arsenal safetensors Pillow trimesh scikit-image
PyMCubes scipy huggingface_hub xatlas opencv-python` (mlx 0.31.2, mlx-arsenal
0.10.0). Paint+shape MLX weights auto-download from HF `dgrauet/hunyuan3d-2.1-mlx`.
Config default texture_size=4096 (the README's 2048 cap is lifted via tiled
extract_textiles). use_remesh=True (for raw ~500k MC meshes → ~40k) needs
pymeshlab; xatlas wraps when no UVs. Repo/venv: this fork at
`~/github.com/leok7v/Hunyuan3D-2.1/tmp/{mlx,out,stage2_smoke.py}`; full
write-up in that repo's `PLAN.md` §8b. STILL OPEN: texturing our own
dino_full.glb needs (a) pymeshlab for the 521k→40k remesh and (b) the actual
matching reference image (preview.png is an untextured shape preview, not it).

The shape-only MPS path below still stands (it is faster to iterate for
shape and our renderer is flat-Lambert, so untextured geometry from MPS is
fine when we only need geometry; colors otherwise come from Blender OR now
the MLX texture stage).

**Setup (all scratch under `tmp/hunyuan/`, gitignored):**
- Fork: `github.com/Brainkeys/Hunyuan3D-2.1-mac` (has MPS device logic +
  `demo_macos.py`; texture path self-skips when custom rasterizer
  absent).
- `uv venv --python 3.12`; `torch==2.5.1 torchvision==0.20.1` (MPS
  build, no index-url); then `requirements-macos.txt`.
- GOTCHA: `requirements-macos.txt` comments out `pymeshlab` ("ARM64
  issues"), but `hy3dshape/postprocessors.py` imports it at package
  init -> hard ImportError. Fix: `uv pip install pymeshlab` (current
  `2025.7` HAS an arm64 wheel; the pinned 2022.2 does not).
- Run with `PYTORCH_ENABLE_MPS_FALLBACK=1` so the few unsupported ops
  (e.g. `aten::_upsample_bilinear2d_aa` in the DINOv2 preprocess) spill
  to CPU instead of crashing.
- Driver: `tmp/hunyuan/repo/shape_only.py` (loads
  `Hunyuan3DDiTFlowMatchingPipeline.from_pretrained('tencent/
  Hunyuan3D-2.1', device='mps', dtype=torch.float16)`, runs `pipe(
  image=..., num_inference_steps, octree_resolution)[0].export(glb)`).
  Weights (~fp16 DiT) auto-download to `~/.cache/hy3dgen` on first run.

**Timings on M3/24GB, fp16, MPS:** model load ~140s; the FIRST diffusion
step pays a one-time Metal-kernel compile (~30s) so it LOOKS hung at
0/N with low CPU - it is not, GPU sits at 90-100% (check `ioreg -r -d 1
-c IOAccelerator | grep "Device Utilization"`, not CPU%). 30 steps /
256 octree ~= 30 min total; 50 steps / 384 octree ~= 1 hr+. ~17GB
unified memory in use during decode.

**Result quality:** dino.png -> faithful crowned-sauropod mesh
(long neck, cute head, crown modeled on top, 4 legs, tail); ~115k
verts / 231k faces at 256 octree, near-watertight (euler 3), body +
crown as 2 components. Captures the character far better than sculpting
our Apatosaurus would. Keeper at `tmp/hunyuan/dino_full.glb`.

**How to apply:** for a new character, swap the input image and re-run
shape_only.py. Output is UNRIGGED + UNTEXTURED -> Blender does the
29-bone rig transplant (reuse our armature + tuned clips), recolor to
flat materials, and decimate (~115k verts is far too heavy for the
real-time renderer; target a few thousand). See [[dino-intent]] for the
renderer side and [[sibling-source-repos]] none - this is self-hosted.

**Multiview (Hunyuan3D-2mv) ALSO runs on MPS** through the same 2.1 Mac
fork - verified end-to-end (frog A/B prep). The mv checkpoint
(`tencent/Hunyuan3D-2mv`, subfolder `hunyuan3d-dit-v2-mv`, 4.6GB fp16
safetensors) is 2.0-family: its config.yaml targets `hy3dgen.shapegen.*`,
but the fork ships identical classes under `hy3dshape.*` (incl.
DinoImageEncoderMV + MVImageProcessorV2), so a pure config-path remap
suffices. Driver: `tmp/hunyuan/repo/load_mv.py` (downloads, patches
config, loads with `use_safetensors=True` - default False takes the
torch.load path and dies on the safetensors file). Input is a dict
`{'front':img,'left':img,'back':img,'right':img}` (any subset).
MEMORY CEILING on 24GB: 3 views + CFG OOMs in DiT attention (~7200-token
sequence, batch 2, ~6GB score matrix). Levers: (a) query-chunked
attention patch in hunyuan3ddit.py `attention()` - the clean fix;
(b) 2 views (front+back) + CFG is borderline; (c) 2 views, no CFG
(`guidance_scale=-1`) fits easily - smoke-tested at ~16s/step, 10 steps
+ octree 64 -> real mesh in 3 min.
FROG A/B RESULT (2026-06-05): mv-FAST (guidance-distilled, batch 1, CFG
baked -> fits 24GB with no tricks) beat single-view 2.1 on BOTH quality
and time: fuller hind-leg fold and rump, no hollow flank (the baseline's
front-only conditioning hallucinated a gaunt underside); 37 min vs 43
min at 30 steps / octree 256. Conditioning: 4 views from ONE Gemini
sheet cell-set (front, right profile, MIRRORED right as the free left
view - legit for bilaterally symmetric characters, zero added
inconsistency - and back), each rembg-cut. Drivers:
`tmp/hunyuan/repo/{prep_frog,frog_mv}.py`; outputs
`tmp/hunyuan/frog_{single,mv}.glb`. CORRECTION (same night, slab probe): the "supine" reading was wrong -
raw Hunyuan GLBs import into Blender ALREADY upright (Z-up, ground at
-Z, facing -Y); the frog's toe-balls read as crown spikes in profile
silhouettes and misled the eye. Probe before believing silhouettes:
the down-axis slab is ~90% of bbox cross-section (the sitting base),
the up-axis slab is tiny (crown).
Frog character build: `rnd/frog/build_frog.py` (decimate 480k->7k,
watertight check, 12-bone armature placed by bbox fractions,
auto-weights, five rot/tra-only clips - Idle/Hop/Croak/Blink/Talk;
scale channels are skipped by the app renderer, so croak puff = Throat
bone translation, blink = Eye bones sinking the domes) ->
`tmp/frog/FrogKing.glb`. Untextured; texture via the side-unwrap +
red-mark workflow is the remaining step before app wiring.

**Texturing a face-bearing character: multi-view CAMERA-MATCHED bake,
NOT a single linear unwrap.** A frog/face whose features overlap in
every cardinal view cannot be skinned by one side/front/back projection
(brow occludes crown frontally, eyes smear from the side). Working
recipe (`rnd/frog/mv_fit.py` + `mv_bake.py`, run on the rigged+UV'd
GLB; re-bakes only the texture, keeps mesh/rig/clips):
1. Fit each reference photo's camera by silhouette IoU (numpy raster,
   scale+offset from bbox, search az/el). NOTE silhouette IoU is WEAK on
   a blobby sitting body - use it only for the 3/4; pin front/back to
   exact az 0 / 180.
2. Per-texel blend the views weighted by max(0, n.viewForward)^P (P~3)
   with a per-view DEPTH-BUFFER visibility test (resolves eye-dome
   self-occlusion). EPS ~10% of bbox - a tight EPS riddles the bake
   with salt-and-pepper holes.
3. The reference photos are INDEPENDENT AI generations, not a true
   turntable, so the 3/4 cannot register features - demote it to a
   BLURRED, weight-capped color-only contributor for the grazing side
   band; front+back (axis-aligned) carry all crisp features.
4. Symmetric character + no right photo -> add a RIGHT view = the left
   photo MIRRORED, projected from -az; else the whole +X half bakes
   empty.
GOTCHAS that cost hours: (a) trimesh.load applies glTF Y-up -> its own
Z-up: trimesh xyz = (blender.x, blender.z, -blender.y). Verify with a
vert dump, don't assume. (b) glTF samples UV with V=0 at BOTTOM; a PIL/
numpy atlas is row-0-top - np.flipud the atlas before saving or every
face samples a V-mirrored point (lands in inter-island gaps = black
speckle). (c) preview renders must ORBIT around the up axis (Blender Z),
not pitch over it, or you photograph the uncovered top of the head and
think the bake failed.

**GOTCHA - stacked shell seams tear under skinning:** Hunyuan meshes can
contain overlapping shells whose OPEN boundary loops are stacked
exactly on top of each other without sharing verts (our dino: 144
boundary edges in coincident pairs along the front chest). Each shell
edge carries different skin weights, so the surface visibly splits
("skin breaking") whenever a clip bends that area. Blender's
remove_doubles / Merge-by-Distance will NOT merge those verts (the seam
faces connect them, so it refuses) - raising the threshold just bumps
nearby geometry instead. Diagnose with the boundary-edge count
(`len(e.link_faces)==1` in bmesh); fix with `bmesh.ops.weld_verts` and
an explicit coincident-pair targetmap (KDTree, ~1e-5 radius), then
verify boundary edges drop to 0. Script: `rnd/dino/smooth_seam.py`.

**RECIPE - new pre-rigged-from-scratch avatar GLBs tear into holes under
animation:** the cause is the glTF importer leaving DUPLICATE vertices
at every UV/normal seam. Blender's `import_scene.gltf` defaults
`merge_vertices=False`, so a 25k-vert mesh imports with ~9.7k
coincident-but-unjoined verts (9.8k boundary edges). Auto-weight then
binds each duplicate SEPARATELY -> they get different weights -> the
surface splits open into holes when any clip bends that area. FIX: import
with `merge_vertices=True` (welds the duplicates -> 0 boundary edges,
watertight; Blender keeps UVs PER-LOOP so the baked albedo is untouched).
Bind the welded mesh. The glTF EXPORT re-splits verts at UV seams (per-
vertex attrs) so trimesh reports boundary edges again on the output -
that is a FALSE alarm: the split copies inherit one weight from the
welded Blender vertex, so they skin together. Diagnose with a KDTree
coincident-vert count on the imported mesh; verify by rendering clip
peaks (Hop/Talk/Croak) for holes. Applies to EVERY tmp/glbs character
(dinosaur/frogPrince/kitten/hamster/puppy/teddybear) in the avatar
re-mesh task. Script: rnd/glbs/rig_frog.py.
