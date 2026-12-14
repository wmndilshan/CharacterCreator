#!/usr/bin/env python3
"""anatomical region map for a FaceBuilder head (FLAME-topology prefix) -> assets/heads/<head>_regions.json.

Inputs
  * the head OBJ: vertices 0..5022 follow FLAME 2020 vertex order (verified: median 0.9 mm from the FLAME template)
  * FLAME_masks.pkl (MICA/data/FLAME2020/FLAME_masks): scalp, forehead, eye_region, nose, lips, ears, neck, face, boundary
  * FLAME landmark_embedding.npy (68 iBUG landmarks as FLAME triangle + barycentric)
Method
  * FLAME vertices: mask membership, then subdivided with the 68 landmarks evaluated on THIS head (rules below, in head
    coordinates: metres, +Y up, +Z anterior, +X subject's left).
  * Non-FLAME vertices (eyes, lashes, oral cavity, scalp cap, inner geometry): nearest FLAME vertex within 2.5 mm, else by
    OBJ material.
Output also stores the landmark embedding on this head (triangle vertex ids + barycentrics) so the editor can show the
model-side landmark of each detected 2D landmark. FLAME masks/embedding: FLAME 2020 licence (non-commercial research).
Usage: build_regions.py <head.obj> [<head.obj> ...]
"""
import json, os, pickle, sys
import numpy as np
from scipy.spatial import cKDTree

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FLAME = os.path.join(os.path.dirname(ROOT), "MICA/data/FLAME2020")

NAMES = ["Other", "Skull", "Forehead", "Temple", "Brow ridge", "Upper eyelid", "Lower eyelid", "Eye socket", "Nose bridge",
         "Nose tip", "Nose wing", "Nostril sill", "Cheek", "Nasolabial", "Upper lip", "Lower lip", "Mouth corner", "Chin",
         "Jawline", "Ear", "Neck", "Eyeball", "Eyelashes", "Mouth interior", "Hair cap", "Hair tie"]
R = {n: i for i, n in enumerate(NAMES)}
# regions editable by default in the sculpt brush (skin surface); the rest are locked unless the user unlocks them
SKIN = ["Skull", "Forehead", "Temple", "Brow ridge", "Upper eyelid", "Lower eyelid", "Eye socket", "Nose bridge", "Nose tip",
        "Nose wing", "Nostril sill", "Cheek", "Nasolabial", "Upper lip", "Lower lip", "Mouth corner", "Chin", "Jawline", "Ear", "Neck"]
MAT_REGION = {"Material_EyeLeft": "Eyeball", "Material_EyeRight": "Eyeball", "Material_Eyelash": "Eyelashes",
              "Material_TeethEnamel": "Mouth interior", "Material_Gingiva": "Mouth interior", "Material_Tongue": "Mouth interior",
              "Material_HardPalate": "Mouth interior", "Material_SoftPalate": "Mouth interior", "Material_OralFloor": "Mouth interior",
              "Material_InnerCheeks": "Mouth interior", "Material_NasalVestibule": "Nostril sill", "Material_ScalpCap": "Hair cap",
              "Material_HairTie": "Hair tie"}


def load_obj(path):
    V, F, mat_of_v = [], [], {}
    cur = None
    for l in open(path):
        if l.startswith("v "):
            V.append([float(x) for x in l.split()[1:4]])
        elif l.startswith("usemtl"):
            cur = l.split()[1]
        elif l.startswith("f "):
            ids = [int(t.split("/")[0]) - 1 for t in l.split()[1:]]
            for k in range(1, len(ids) - 1):
                F.append([ids[0], ids[k], ids[k + 1]])
            for i in ids:
                mat_of_v.setdefault(i, cur)
    return np.array(V), np.array(F), mat_of_v


def seg_dist(p, a, b):
    ab = b - a
    t = np.clip(((p - a) @ ab) / max(ab @ ab, 1e-12), 0.0, 1.0)
    return np.linalg.norm(p - (a + t[:, None] * ab), axis=1)


def build(head_obj):
    V, F, mat_of_v = load_obj(head_obj)
    masks = pickle.load(open(os.path.join(FLAME, "FLAME_masks/FLAME_masks.pkl"), "rb"), encoding="latin1")
    emb = np.load(os.path.join(FLAME, "landmark_embedding.npy"), allow_pickle=True, encoding="latin1").item()
    _, FF, _ = load_obj(os.path.join(FLAME, "head_template.obj"))
    lf = np.asarray(emb["full_lmk_faces_idx"]).reshape(-1).astype(int)
    lb = np.asarray(emb["full_lmk_bary_coords"]).reshape(-1, 3)
    tri = FF[lf]                                   # (68, 3) vertex ids (valid on this head: FLAME prefix)
    L = (V[tri] * lb[:, :, None]).sum(1)           # (68, 3) landmark positions on this head
    nF = 5023
    P = V[:nF]
    reg = np.zeros(len(V), int)
    m = {k: np.zeros(nF, bool) for k in masks}
    for k, ids in masks.items():
        m[k][np.asarray(ids, int)] = True

    x, y, z = P[:, 0], P[:, 1], P[:, 2]
    ax = np.abs(x)
    # landmark groups (iBUG 68)
    jaw = L[0:17]; brow_r, brow_l = L[17:22], L[22:27]; bridge = L[27:31]; nbase = L[31:36]
    eye_r, eye_l = L[36:42], L[42:48]; mouth = L[48:60]
    eye_y = 0.5 * (eye_r[:, 1].mean() + eye_l[:, 1].mean())
    brow_y = 0.5 * (brow_r[:, 1].mean() + brow_l[:, 1].mean())
    mouth_y = mouth[:, 1].mean()
    lip_mid_y = 0.5 * (L[62, 1] + L[66, 1])
    chin_y = L[57, 1] - 0.004
    outer_eye_x = max(abs(L[36, 0]), abs(L[45, 0]))
    alar_x = max(abs(L[31, 0]), abs(L[35, 0]))

    # face surface as anatomical bands, then the FLAME masks override (eyes, nose, lips, ears, neck)
    mouth_x = max(abs(L[48, 0]), abs(L[54, 0]))
    chin_x = 0.5 * (abs(jaw[6, 0]) + abs(jaw[10, 0]))
    reg[:nF] = R["Skull"]
    face = m["face"] | m["forehead"]
    band = np.full(nF, R["Cheek"])
    band[y > brow_y + 0.006] = R["Forehead"]
    band[(y <= brow_y + 0.006) & (y > eye_y + 0.007) & (ax < outer_eye_x + 0.010)] = R["Brow ridge"]
    band[(y <= brow_y + 0.012) & (y > eye_y - 0.012) & (ax >= outer_eye_x + 0.010)] = R["Temple"]
    band[(y < L[33, 1] - 0.002) & (y > L[51, 1]) & (ax < mouth_x)] = R["Upper lip"]
    band[(y < mouth_y - 0.004) & (ax < chin_x)] = R["Chin"]
    band[(y < mouth_y - 0.004) & (ax >= chin_x)] = R["Jawline"]
    reg[:nF][face] = band[face]
    reg[:nF][m["forehead"]] = R["Forehead"]
    # temples off the face mask: lateral skull between eye level and brow, in front of the ears
    ear_front_z = min(V[np.asarray(masks["left_ear"], int)][:, 2].max(), V[np.asarray(masks["right_ear"], int)][:, 2].max())
    temple = ~face & (ax > outer_eye_x + 0.006) & (y > eye_y - 0.012) & (y < brow_y + 0.02) & (z > ear_front_z + 0.004)
    reg[:nF][temple] = R["Temple"]
    reg[:nF][m["neck"]] = R["Neck"]
    reg[:nF][m["boundary"] & (y < mouth_y)] = R["Neck"]
    reg[:nF][m["left_ear"] | m["right_ear"]] = R["Ear"]
    # jawline also along the contour (landmarks 2..14) below the mouth
    dj = np.full(nF, 1e9)
    for k in range(2, 14):
        dj = np.minimum(dj, seg_dist(P, jaw[k], jaw[k + 1]))
    reg[:nF][(face | m["boundary"]) & (dj < 0.010) & (y < mouth_y) & (ax >= chin_x * 0.8)] = R["Jawline"]
    # nasolabial: band from the alar base (31/35) to the mouth corners (48/54)
    dn = np.minimum(seg_dist(P, L[31] + [-0.004, 0, 0], L[48]), seg_dist(P, L[35] + [0.004, 0, 0], L[54]))
    reg[:nF][face & (dn < 0.006) & ~m["lips"] & ~m["nose"]] = R["Nasolabial"]
    # nasion / radix: between the inner eye corners above the nose mask
    inner_x = 0.5 * (abs(L[39, 0]) + abs(L[42, 0]))
    reg[:nF][face & (ax < inner_x * 0.8) & (y > L[29, 1]) & (y < brow_y + 0.004) & ~m["forehead"]] = R["Nose bridge"]
    eyeball = m["left_eyeball"] | m["right_eyeball"]
    reg[:nF][eyeball] = R["Eyeball"]
    # eyes: brow ridge / upper lid / lower lid / socket
    for side, eye, brow in ((-1, eye_r, brow_r), (1, eye_l, brow_l)):
        er = m["right_eye_region"] if side < 0 else m["left_eye_region"]
        ec = eye.mean(0)
        hw = 0.5 * (eye[:, 0].max() - eye[:, 0].min()) + 0.003
        inx = np.abs(x - ec[0]) < hw
        sel = er & (np.sign(x) == side)
        upper_lid = sel & inx & (y >= ec[1]) & (y < ec[1] + 0.009)
        lower_lid = sel & inx & (y < ec[1]) & (y > ec[1] - 0.007)
        ridge = (m["eye_region"] | face) & (np.abs(x - ec[0]) < hw + 0.008) & (y > brow[:, 1].mean() - 0.004) & (y < brow[:, 1].mean() + 0.008) & ~m["forehead"]
        sock = sel & ~upper_lid & ~lower_lid
        reg[:nF][sock] = R["Eye socket"]
        reg[:nF][upper_lid] = R["Upper eyelid"]
        reg[:nF][lower_lid] = R["Lower eyelid"]
    # nose: bridge / tip / wings / nostril sill
    nose = m["nose"]
    tip = L[30]
    reg[:nF][nose] = R["Nose bridge"]
    reg[:nF][nose & (y < bridge[2, 1]) & (ax >= alar_x * 0.55)] = R["Nose wing"]
    reg[:nF][nose & (np.linalg.norm(P - tip, axis=1) < 0.009) & (ax < alar_x * 0.55)] = R["Nose tip"]
    reg[:nF][nose & (y < L[33, 1] + 0.003) & (ax < alar_x * 0.75)] = R["Nostril sill"]
    # lips: upper / lower / corners
    lips = m["lips"]
    reg[:nF][lips & (y >= lip_mid_y)] = R["Upper lip"]
    reg[:nF][lips & (y < lip_mid_y)] = R["Lower lip"]
    corner = (np.linalg.norm(P - L[48], axis=1) < 0.006) | (np.linalg.norm(P - L[54], axis=1) < 0.006)
    reg[:nF][(lips | face) & corner] = R["Mouth corner"]

    # non-FLAME vertices: nearest FLAME vertex (<= 2.5 mm) else material
    skin_ids = np.where(~eyeball)[0]
    tree = cKDTree(P[skin_ids])
    d, i = tree.query(V[nF:])
    i = skin_ids[i]
    for k in range(nF, len(V)):
        mat = mat_of_v.get(k)
        if mat in MAT_REGION and mat != "Material_NasalVestibule":
            reg[k] = R[MAT_REGION[mat]]
        elif mat == "Material_NasalVestibule" and d[k - nF] > 0.0025:
            reg[k] = R["Nostril sill"]
        else:
            # skin: the anatomical region of the nearest FLAME vertex (the refined meshes are denser than FLAME, so
            # skin vertices can lie several mm from any FLAME vertex; they are still skin)
            reg[k] = reg[i[k - nF]]

    counts = {NAMES[r]: int((reg == r).sum()) for r in range(len(NAMES))}
    out = {"schema": "fb_regions_v1", "head": os.path.basename(head_obj), "vertex_count": int(len(V)),
           "names": NAMES, "skin_regions": [R[n] for n in SKIN], "vertex_region": reg.tolist(),
           "landmarks68": {"convention": "iBUG-68 (FLAME full_lmk embedding)", "tri": tri.tolist(), "bary": lb.tolist()},
           "provenance": {"masks": "FLAME 2020 FLAME_masks.pkl", "embedding": "FLAME 2020 landmark_embedding.npy (full_lmk)",
                          "licence": "FLAME 2020: non-commercial scientific research", "tool": "pipeline/build_regions.py"},
           "counts": counts}
    dst = os.path.splitext(head_obj)[0].replace("_head", "") + "_regions.json"
    json.dump(out, open(dst, "w"))
    return dst, counts


if __name__ == "__main__":
    for h in sys.argv[1:]:
        dst, c = build(h)
        print(dst, json.dumps(c))
