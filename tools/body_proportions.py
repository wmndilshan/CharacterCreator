#!/usr/bin/env python3
"""Body proportion shapes for the editor's body, taken from GNM Body (Google, Apache 2.0).

The SMPL body is posed and shaped onto GNM's template, every SMPL vertex is tied to the GNM surface, and each GNM change (a
longer thigh, wider shoulders, one of its soft-tissue modes) is read there and taken back to the SMPL rest pose. Only those
displacement fields are written; neither model is.

    python tools/body_proportions.py <gnm_body.npz> assets/body/smpl assets/body/proportions.bin
    (gnm_body.npz: https://huggingface.co/google/gnm-v4, v4_0/gnm_body.npz)

out: "CCBP1\\0", int32 count, int32 vertices, then per shape a 24 byte id and float16 x 3 x vertices, metres at slider value 1"""
import struct
import sys

import numpy as np
from scipy.optimize import least_squares
from scipy.sparse import coo_matrix, diags
from scipy.spatial import cKDTree
from scipy.spatial.transform import Rotation as Ro

SMPL = ["hips", "left_leg", "right_leg", "spine_1", "left_knee", "right_knee", "spine_2", "left_foot", "right_foot", "spine_3", "left_toe_base",
        "right_toe_base", "neck", "left_shoulder", "right_shoulder", "head", "left_arm", "right_arm", "left_elbow", "right_elbow", "left_hand",
        "right_hand", "left_hand_middle_1", "right_hand_middle_1"]
both = lambda *n: [f"skel_{s}_{k}" for k in n for s in ("left", "right")]      # noqa: E731
BONES = {"torso_length": ["skel_spine_1", "skel_spine_2", "skel_spine_3"], "neck_length": ["skel_neck", "skel_head"], "shoulder_width": both("arm"),
         "upper_arm_length": both("elbow"), "forearm_length": both("hand"), "hip_width": both("leg"), "thigh_length": both("knee"),
         "shin_length": both("foot"), "foot_length": both("toe_base"),
         "hand_size": [f"skel_{s}_hand_{f}_{k}" for s in ("left", "right") for f in ("thumb", "index", "middle", "ring", "pinky") for k in (1, 2, 3, 4)]}
TISSUE = {"body_fat": 0, "build": 1, "weight_high": 2, "curves": 4}              # GNM soft-tissue modes worth a slider


def load_smpl(d):
    r = lambda n, t, *s: np.fromfile(f"{d}/{n}", t).reshape(*s)               # noqa: E731
    return dict(v=r("v_template_f32.bin", "<f4", 6890, 3).astype(float), s=r("shapedirs_10_f32.bin", "<f4", 6890, 3, 10).astype(float),
                J=r("joint_regressor_f32.bin", "<f4", 24, 6890).astype(float), w=r("lbs_weights_f32.bin", "<f4", 6890, 24).astype(float),
                p=r("parents_i32.bin", "<i4", 24), f=r("faces_u16.bin", "<u2", -1, 3).astype(int))


def chain(J, R, parents):
    """world rotation and position of every joint"""
    G, P = np.zeros((24, 3, 3)), np.zeros((24, 3))
    for j in range(24):
        a = parents[j]
        G[j], P[j] = (R[j], J[j]) if j == 0 else (G[a] @ R[j], P[a] + G[a] @ (J[j] - J[a]))
    return G, P


def skin(V, J, R, m):
    G, P = chain(J, R, m["p"])
    T = np.einsum("vj,jab->vab", m["w"], G)
    t = m["w"] @ (P - np.einsum("jab,jb->ja", G, J))
    return np.einsum("vab,vb->va", T, V) + t, T, t


def main(gnm_file, smpl_dir, out):
    m, z = load_smpl(smpl_dir), np.load(gnm_file)
    names, jn = [str(x) for x in z["identity_names"]], [str(x) for x in z["joint_names"]]
    T, TJ, IB, JB, tri = z["template_vertex_positions"].astype(float), z["template_joint_positions"].astype(float), z["vertex_identity_basis"], z["joint_identity_basis"], z["triangles"]
    g = [str(x) for x in z["vertex_group_names"]]
    tri = tri[(z["vertex_groups"][g.index("skin")] > 0.5)[tri].all(1)]
    target = TJ[[jn.index(n) for n in SMPL]]
    cent, nrm = T[tri].mean(1), np.cross(T[tri[:, 1]] - T[tri[:, 0]], T[tri[:, 2]] - T[tri[:, 0]])
    nrm /= np.maximum(np.linalg.norm(nrm, axis=1, keepdims=True), 1e-12)
    tree = cKDTree(cent)
    body = np.flatnonzero(m["w"][:, 15] < 0.3)

    def shape(x):
        V = m["v"] + m["s"] @ x[:10]
        return V, m["J"] @ V, Ro.from_rotvec(x[13:85].reshape(24, 3)).as_matrix()

    def posed(x):
        V, J, R = shape(x)
        q, A, t = skin(V, J, R, m)
        return q + x[10:13], A, t + x[10:13], J, R
    x = np.zeros(85)
    x[13 + 3 * 16 + 2], x[13 + 3 * 17 + 2] = -0.8, 0.8                        # arms down from the T pose
    loose = np.r_[0.02 * np.ones(10), np.zeros(3), 0.03 * np.ones(72)]
    use = [j for j in range(24) if j not in (15, 22, 23)]

    def by_joints(x):
        V, J, R = shape(x)
        return np.r_[3 * (chain(J, R, m["p"])[1] + x[10:13] - target)[use].ravel(), 0.2 * loose * x]
    x = least_squares(by_joints, x, max_nfev=40).x
    pick = body[::9]
    for it in range(7):                                                       # then by the surface
        q, *_ = posed(x)
        e = np.cross(q[m["f"][:, 1]] - q[m["f"][:, 0]], q[m["f"][:, 2]] - q[m["f"][:, 0]])
        n = np.zeros_like(q)
        for k in range(3):
            np.add.at(n, m["f"][:, k], e)
        n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
        d, i = tree.query(q[pick], 12)
        i = i[np.arange(len(pick)), np.where((nrm[i] * n[pick, None]).sum(-1) > 0.4, d, 9).argmin(1)]
        c, cn = cent[i], nrm[i]
        x = least_squares(lambda x: np.r_[np.clip(((posed(x)[0][pick] - c) * cn).sum(1), -0.05, 0.05) * 1.0, 0.25 * np.clip(posed(x)[0][pick] - c, -0.05, 0.05).ravel(),
                                          0.3 * (chain(*shape(x)[1:], m["p"])[1] + x[10:13] - target)[use].ravel(), 0.15 * loose * x], x, max_nfev=3).x
        r = np.abs(((posed(x)[0][pick] - c) * cn).sum(1))
        print(f"pass {it}: surface distance median {1e3 * np.median(r):.1f} mm, p90 {1e3 * np.percentile(r, 90):.1f} mm", flush=True)
    q, A, t, J, R = posed(x)
    # tie each vertex to a triangle that faces the same way
    e = np.cross(q[m["f"][:, 1]] - q[m["f"][:, 0]], q[m["f"][:, 2]] - q[m["f"][:, 0]])
    n = np.zeros_like(q)
    for k in range(3):
        np.add.at(n, m["f"][:, k], e)
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    d, i = tree.query(q, 16)
    i = i[np.arange(len(q)), np.where((nrm[i] * n[:, None]).sum(-1) > 0.3, d, 9).argmin(1)]
    a, b, c = (T[tri[i, k]] for k in range(3))
    M = np.stack([b - a, c - a, nrm[i]], -1)
    uv = np.linalg.solve(M, (q - a)[..., None])[..., 0]
    bary = np.clip(np.stack([1 - uv[:, 0] - uv[:, 1], uv[:, 0], uv[:, 1]], 1), 0, 1)
    bary /= bary.sum(1, keepdims=True)
    G0, P0 = chain(J, R, m["p"])

    def field(coef):
        dv = np.tensordot(coef, IB, 1)
        dj = np.tensordot(coef, JB, 1)
        dj = dj[[jn.index(k) for k in SMPL]]
        dq = np.einsum("vk,vkc->vc", bary, dv[tri[i]]) - dj[0]                 # the hips stay
        dj = dj - dj[0]
        J1 = J.copy()                                                          # the rest skeleton that poses onto the moved joints
        P1 = P0 + dj
        for j in range(1, 24):
            p = m["p"][j]
            J1[j] = J1[p] + G0[p].T @ (P1[j] - P1[p])
        t1 = m["w"] @ (P1 - np.einsum("jab,jb->ja", G0, J1)) + x[10:13]
        rest = lambda q, t: np.linalg.solve(A, (q - t)[..., None])[..., 0]     # noqa: E731
        return rest(q + dq, t1) - rest(q, t)
    E = np.vstack([m["f"][:, [0, 1]], m["f"][:, [1, 2]], m["f"][:, [2, 0]]])
    L = coo_matrix((np.ones(2 * len(E)), (np.r_[E[:, 0], E[:, 1]], np.r_[E[:, 1], E[:, 0]])), (6890, 6890)).tocsr()
    L.data[:] = 1
    L = diags(1 / np.asarray(L.sum(1)).ravel()) @ L
    left_right = cKDTree(m["v"]).query(m["v"] * [-1, 1, 1])[1]
    sd = np.linalg.norm(z["skeletal_pca_mapping"], axis=0)
    todo = {}
    for k, bones in BONES.items():
        v = np.zeros(len(names))
        for n_ in bones:
            v[names.index(n_)] = sd[names.index(n_)]
        todo[k] = v
    for k, mode in TISSUE.items():
        v = np.zeros(len(names))
        v[names.index(f"body_{mode:03d}")] = 1
        todo[k] = v
    head = m["w"][:, 15]
    with open(out, "wb") as fo:
        fo.write(b"CCBP1\0" + struct.pack("<ii", len(todo), 6890))
        for k, v in todo.items():
            f = field(v)
            for _ in range(6):
                f = 0.5 * f + 0.5 * (L @ f)
            f = 0.5 * (f + f[left_right] * [-1, 1, 1])                         # sliders act on both sides alike
            stiff = np.average(f, axis=0, weights=head)                        # the head is another model: it only moves along
            f = f * (1 - head[:, None]) + stiff * head[:, None]
            fo.write(k.encode().ljust(24, b"\0") + f.astype("<f2").tobytes())
            js = m["J"] @ f
            print(f"{k:17s} largest {1e3 * np.linalg.norm(f, axis=1).max():6.1f} mm, height {1e3 * (f[m['v'][:, 1].argmax(), 1] - f[m['v'][:, 1].argmin(), 1]):+6.1f} mm, wrist {1e3 * js[20, 0]:+6.1f} mm", flush=True)


if __name__ == "__main__":
    main(*sys.argv[1:4])
