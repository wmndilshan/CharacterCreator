#!/usr/bin/env python3
"""independent validator for FaceBuilder .glb exports.

Two checks:
  1. Structural (own parser, numpy): GLB header/chunks, every accessor inside its bufferView, POSITION min/max match the data,
     unit normals, index range, finite UVs, embedded images decode (PIL), skin: JOINTS < joint count, WEIGHTS sum to 1,
     inverseBindMatrices count, animation: monotonic times, unit quaternions, channel targets valid. extras.licence on nodes.
  2. Independent reload with trimesh (a third-party glTF loader): scene loads, geometry count, total vertices/faces.

usage: validate_glb.py file.glb [more.glb ...] [--json out.json]
"""
import io
import json
import struct
import sys

import numpy as np

COMP = {5120: np.int8, 5121: np.uint8, 5122: np.int16, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
NCOMP = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}


def read_glb(path):
    b = open(path, "rb").read()
    magic, ver, total = struct.unpack_from("<III", b, 0)
    assert magic == 0x46546C67 and ver == 2, "not a glTF 2.0 binary"
    assert total == len(b), f"header length {total} != file length {len(b)}"
    jl, jt = struct.unpack_from("<II", b, 12)
    assert jt == 0x4E4F534A, "first chunk is not JSON"
    js = json.loads(b[20:20 + jl])
    off = 20 + jl
    bl, bt = struct.unpack_from("<II", b, off)
    assert bt == 0x004E4942, "second chunk is not BIN"
    return js, b[off + 8:off + 8 + bl]


def accessor(js, binc, i):
    a = js["accessors"][i]
    v = js["bufferViews"][a["bufferView"]]
    n = NCOMP[a["type"]]
    dt = np.dtype(COMP[a["componentType"]])
    nbytes = a["count"] * n * dt.itemsize
    start = v.get("byteOffset", 0) + a.get("byteOffset", 0)
    assert start + nbytes <= v.get("byteOffset", 0) + v["byteLength"], f"accessor {i} overruns its bufferView"
    assert start + nbytes <= len(binc), f"accessor {i} overruns the BIN chunk"
    arr = np.frombuffer(binc, dtype=dt, count=a["count"] * n, offset=start)
    return a, arr.reshape(a["count"], n) if n > 1 else arr


def validate(path):
    R = {"file": path, "errors": [], "warnings": []}
    err, warn = R["errors"].append, R["warnings"].append
    try:
        js, binc = read_glb(path)
    except Exception as e:  # noqa: BLE001
        err(str(e))
        return R
    R["generator"] = js.get("asset", {}).get("generator")
    R["asset_extras"] = js.get("asset", {}).get("extras")
    tv = tf = 0
    for mi, m in enumerate(js.get("meshes", [])):
        for pi, p in enumerate(m["primitives"]):
            tag = f"mesh {m.get('name', mi)} prim {pi}"
            at = p["attributes"]
            try:
                a, pos = accessor(js, binc, at["POSITION"])
                if not np.isfinite(pos).all(): err(f"{tag}: non-finite positions")
                if "min" in a and (np.abs(pos.min(0) - np.array(a["min"])).max() > 1e-5 or np.abs(pos.max(0) - np.array(a["max"])).max() > 1e-5):
                    err(f"{tag}: POSITION min/max mismatch")
                nv = len(pos)
                tv += nv
                if "NORMAL" in at:
                    _, nrm = accessor(js, binc, at["NORMAL"])
                    dev = np.abs(np.linalg.norm(nrm, axis=1) - 1.0).max()
                    if dev > 1e-3: err(f"{tag}: normals not unit (max dev {dev:.2e})")
                else:
                    warn(f"{tag}: no normals")
                if "TEXCOORD_0" in at:
                    _, uv = accessor(js, binc, at["TEXCOORD_0"])
                    if not np.isfinite(uv).all(): err(f"{tag}: non-finite UVs")
                _, idx = accessor(js, binc, p["indices"])
                if len(idx) % 3: err(f"{tag}: index count not a multiple of 3")
                if idx.max() >= nv: err(f"{tag}: index {idx.max()} >= vertex count {nv}")
                tf += len(idx) // 3
                if "JOINTS_0" in at:
                    _, J = accessor(js, binc, at["JOINTS_0"])
                    _, W = accessor(js, binc, at["WEIGHTS_0"])
                    nj = len(js["skins"][0]["joints"])
                    if J.max() >= nj: err(f"{tag}: joint index {J.max()} >= {nj}")
                    ws = np.abs(W.sum(1) - 1.0).max()
                    if ws > 1e-3: err(f"{tag}: weights do not sum to 1 (max dev {ws:.2e})")
            except Exception as e:  # noqa: BLE001
                err(f"{tag}: {e}")
    R["vertices"], R["triangles"] = tv, tf
    for si, s in enumerate(js.get("skins", [])):
        _, ibm = accessor(js, binc, s["inverseBindMatrices"])
        if len(ibm) != len(s["joints"]): err(f"skin {si}: {len(ibm)} inverse bind matrices for {len(s['joints'])} joints")
        R["joints"] = len(s["joints"])
    for an in js.get("animations", []):
        for ci, ch in enumerate(an["channels"]):
            smp = an["samplers"][ch["sampler"]]
            _, t = accessor(js, binc, smp["input"])
            if np.any(np.diff(t) <= 0): err(f"animation {an['name']} channel {ci}: times not increasing")
            _, out = accessor(js, binc, smp["output"])
            if ch["target"]["path"] == "rotation":
                d = np.abs(np.linalg.norm(out, axis=1) - 1.0).max()
                if d > 1e-3: err(f"animation {an['name']} channel {ci}: non-unit quaternion ({d:.2e})")
            if ch["target"]["node"] >= len(js["nodes"]): err(f"animation channel {ci}: bad node")
        R.setdefault("animations", []).append({"name": an["name"], "channels": len(an["channels"]), "frames": int(len(t))})
    try:
        from PIL import Image
        for ii, im in enumerate(js.get("images", [])):
            v = js["bufferViews"][im["bufferView"]]
            data = binc[v.get("byteOffset", 0):v.get("byteOffset", 0) + v["byteLength"]]
            img = Image.open(io.BytesIO(data))
            img.load()
            R.setdefault("images", []).append({"mime": im["mimeType"], "size": img.size})
    except Exception as e:  # noqa: BLE001
        err(f"image decode: {e}")
    lic = [n.get("extras", {}).get("licence") for n in js["nodes"] if "mesh" in n]
    if any(not l for l in lic): err("mesh node without extras.licence")
    R["licences"] = sorted(set(l for l in lic if l))
    try:
        import trimesh
        sc = trimesh.load(path, force="scene")
        R["trimesh"] = {"geometries": len(sc.geometry), "vertices": int(sum(len(g.vertices) for g in sc.geometry.values())),
                        "faces": int(sum(len(g.faces) for g in sc.geometry.values())), "bounds": np.asarray(sc.bounds).round(3).tolist()}
    except Exception as e:  # noqa: BLE001
        err(f"trimesh reload failed: {e}")
    R["pass"] = not R["errors"]
    return R


def main():
    args = sys.argv[1:]
    out = None
    if "--json" in args:
        i = args.index("--json")
        out = args[i + 1]
        del args[i:i + 2]
    res = [validate(p) for p in args]
    for r in res:
        print(f"{r['file']}: {'PASS' if r.get('pass') else 'FAIL'}  verts {r.get('vertices')} tris {r.get('triangles')} "
              f"joints {r.get('joints', 0)} anims {r.get('animations', [])} images {len(r.get('images', []))} trimesh {r.get('trimesh')}")
        for e in r["errors"]:
            print("   ERROR", e)
        for w in r["warnings"][:5]:
            print("   warn", w)
    if out:
        json.dump(res, open(out, "w"), indent=1)
    sys.exit(0 if all(r.get("pass") for r in res) else 1)


if __name__ == "__main__":
    main()
