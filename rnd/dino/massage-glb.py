#!/usr/bin/env python3
# Massage Quaternius' Apatosaurus.glb for the in-app dino renderer:
# drop the foreign "Stegosaurus_Death" clip, strip the "Armature|
# Apatosaurus_" name prefixes, garbage-collect the accessors and
# bufferViews the dropped clip orphaned (repacking the BIN chunk), and
# brighten the two near-black baseColorFactors so a plain Lambert shade
# is not a dark blob. Pure stdlib; the output stays a valid glTF 2.0
# GLB viewable in any glTF viewer.
#
# Usage: massage-glb.py <in.glb> <out.glb>

import json
import struct
import sys

GLB_MAGIC = 0x46546C67
CHUNK_JSON = 0x4E4F534A
CHUNK_BIN = 0x004E4942
NAME_PREFIX = "Armature|Apatosaurus_"
# Max-channel targets per material; hue is kept, only brightness moves.
BRIGHTNESS = {"Material": 0.55, "Brown": 0.50}


def read_glb(path):
    data = open(path, "rb").read()
    magic, _, _ = struct.unpack_from("<III", data, 0)
    assert magic == GLB_MAGIC, f"{path}: not a GLB"
    jlen, jtype = struct.unpack_from("<II", data, 12)
    assert jtype == CHUNK_JSON
    gltf = json.loads(data[20:20 + jlen])
    boff = 20 + jlen
    blen, btype = struct.unpack_from("<II", data, boff)
    assert btype == CHUNK_BIN
    return gltf, data[boff + 8:boff + 8 + blen]


def write_glb(path, gltf, blob):
    body = json.dumps(gltf, separators=(",", ":")).encode()
    body += b" " * (-len(body) % 4)
    blob += b"\0" * (-len(blob) % 4)
    total = 12 + 8 + len(body) + 8 + len(blob)
    out = struct.pack("<III", GLB_MAGIC, 2, total)
    out += struct.pack("<II", len(body), CHUNK_JSON) + body
    out += struct.pack("<II", len(blob), CHUNK_BIN) + blob
    open(path, "wb").write(out)


def used_accessors(gltf):
    used = set()
    for mesh in gltf["meshes"]:
        for prim in mesh["primitives"]:
            used.update(prim["attributes"].values())
            used.add(prim["indices"])
    for skin in gltf["skins"]:
        used.add(skin["inverseBindMatrices"])
    for anim in gltf["animations"]:
        for sampler in anim["samplers"]:
            used.add(sampler["input"])
            used.add(sampler["output"])
    return used


# Drops unreferenced accessors, then unreferenced bufferViews, then
# rebuilds the BIN chunk from only the surviving views (4-byte aligned)
# and remaps every index. The asset has no images and a single buffer,
# so accessor/bufferView references are the whole graph.

def garbage_collect(gltf, blob):
    keep_acc = sorted(used_accessors(gltf))
    acc_map = {old: new for new, old in enumerate(keep_acc)}
    gltf["accessors"] = [gltf["accessors"][i] for i in keep_acc]
    keep_bv = sorted({a["bufferView"] for a in gltf["accessors"]})
    bv_map = {old: new for new, old in enumerate(keep_bv)}
    views = [gltf["bufferViews"][i] for i in keep_bv]
    packed = bytearray()
    for view in views:
        start = view.get("byteOffset", 0)
        view["byteOffset"] = len(packed)
        packed += blob[start:start + view["byteLength"]]
        packed += b"\0" * (-len(packed) % 4)
    gltf["bufferViews"] = views
    gltf["buffers"] = [{"byteLength": len(packed)}]
    for acc in gltf["accessors"]:
        acc["bufferView"] = bv_map[acc["bufferView"]]
    for mesh in gltf["meshes"]:
        for prim in mesh["primitives"]:
            attrs = prim["attributes"]
            for key in attrs:
                attrs[key] = acc_map[attrs[key]]
            prim["indices"] = acc_map[prim["indices"]]
    for skin in gltf["skins"]:
        skin["inverseBindMatrices"] = acc_map[skin["inverseBindMatrices"]]
    for anim in gltf["animations"]:
        for sampler in anim["samplers"]:
            sampler["input"] = acc_map[sampler["input"]]
            sampler["output"] = acc_map[sampler["output"]]
    return bytes(packed)


def brighten(material):
    target = BRIGHTNESS.get(material.get("name", ""))
    pbr = material.get("pbrMetallicRoughness", {})
    color = pbr.get("baseColorFactor")
    if target is not None and color is not None:
        scale = target / max(color[:3])
        pbr["baseColorFactor"] = (
            [round(c * scale, 6) for c in color[:3]] + [color[3]])


def main():
    src, dst = sys.argv[1], sys.argv[2]
    gltf, blob = read_glb(src)
    kept = []
    for anim in gltf["animations"]:
        if "Death" not in anim["name"]:
            anim["name"] = anim["name"].removeprefix(NAME_PREFIX)
            kept.append(anim)
    gltf["animations"] = kept
    for material in gltf["materials"]:
        brighten(material)
    blob = garbage_collect(gltf, blob)
    write_glb(dst, gltf, blob)
    names = [anim["name"] for anim in gltf["animations"]]
    print(f"{dst}: clips {names}, accessors {len(gltf['accessors'])}, "
          f"bin {len(blob)} bytes")


if __name__ == "__main__":
    main()
