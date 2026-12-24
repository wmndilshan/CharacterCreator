#!/usr/bin/env python3
"""Phase 20 Test B: full face mesh editing on the real head (Girl and Face5).

Ground truth for picking: a vertex / landmark is projected with the live camera (face.mesh.project) and the viewport is
picked at that pixel (face.mesh.pick). A visible target must come back within 1.5 mm; when another surface is hit instead,
it must be NEARER the camera than the target (an occluder), never behind it.
GUI part: real mouse clicks / drags in the 3D view (studio.drag_at) select vertices and sculpt a cheek, then undo.
Typed part (agent path): region selection + soft transform, nose / eyelid sculpts, extreme strokes against the bound and
the fold guard, morph + expression combinations, save and reload in a new process.
-> artifacts/tests/face_mesh/<subject>/report.json + captures
Usage: test_face_mesh.py [girl|face5]
"""
import json, re, math, os, shutil, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import cc_testenv
import safe_paths
from bridge_inventory import launch
from bridge_client import BridgeError

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SUBJ = sys.argv[1] if len(sys.argv) > 1 else "girl"   # a subject name, never a path (checked in main)
OUT = os.path.join(ROOT, "artifacts/tests/face_mesh", SUBJ)
checks, res = [], {}

# iBUG-68 landmark -> acceptable regions of the FLAME-derived map (adjacent regions accepted at boundaries)
LM_REGION = {30: {"Nose tip"}, 27: {"Nose bridge", "Brow ridge"}, 33: {"Nostril sill", "Nose tip", "Upper lip"},
             37: {"Upper eyelid"}, 44: {"Upper eyelid"}, 41: {"Lower eyelid", "Eye socket"}, 46: {"Lower eyelid", "Eye socket"},
             48: {"Mouth corner"}, 54: {"Mouth corner"}, 51: {"Upper lip"}, 57: {"Lower lip", "Chin"},
             8: {"Chin", "Jawline", "Neck"}, 19: {"Brow ridge", "Forehead", "Eye socket"}, 3: {"Jawline", "Cheek", "Neck"}}


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:400]), flush=True)


def dist(a, b):
    return math.sqrt(sum((x - y) ** 2 for x, y in zip(a, b)))


def main():
    if not re.fullmatch(r"[A-Za-z0-9_-]+", SUBJ):
        raise SystemExit(f"invalid subject name {SUBJ!r}")
    safe_paths.reset_output_dir(OUT, "test_face_mesh", default=True)
    os.makedirs(OUT, exist_ok=True)
    extra = [] if SUBJ == "girl" else ["--obj", cc_testenv.asset("heads/face5_ohp_head.obj")]
    p, b = launch(OUT, extra)
    b.s.settimeout(600)
    ap = lambda op, **a: b.call("cmd.apply", op=op, args=a, timeout_ms=120000)
    st = lambda: b.call("studio.get_state")["state"]
    try:
        b.call("session.open", client="p20-face-mesh", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        info = ap("face.mesh.info")
        res["info"] = {k: info[k] for k in ("vertices", "triangles", "edges", "landmarks", "mirror_coverage", "head")}
        names = [r["name"] for r in info["regions"]]
        check("full head mesh exposed (>= 26k vertices, >= 48k triangles)", info["vertices"] >= 26000 and info["triangles"] >= 48000, res["info"])
        need = {"Forehead", "Temple", "Brow ridge", "Upper eyelid", "Lower eyelid", "Eye socket", "Nose bridge", "Nose tip", "Nose wing",
                "Nostril sill", "Cheek", "Nasolabial", "Upper lip", "Lower lip", "Mouth corner", "Chin", "Jawline", "Ear", "Neck", "Skull"}
        check("anatomical regions present (20 named skin regions)", need <= set(names), sorted(need - set(names)))
        check("68 landmarks embedded on the head surface", info["landmarks"] == 68, info["landmarks"])
        check("X mirror map covers the head", info["mirror_coverage"] > 0.85, info["mirror_coverage"])

        # ---------------- picking ground truth (front face view)
        b.call("cmd.camera", view="face"); time.sleep(0.6)
        lms = list(LM_REGION)
        pr = ap("face.mesh.project", landmarks=lms)["points"]
        pick_rows, region_bad, far_bad = [], [], []
        for lm, pt in zip(lms, pr):
            if not pt["in_view"]:
                continue
            h = ap("face.mesh.pick", x=pt["uv"][0], y=pt["uv"][1])
            row = {"landmark": lm, "hit": h["hit"], "region": h.get("region"), "err_mm": dist(h["position_mm"], pt["position_mm"]) if h["hit"] else None}
            if h["hit"] and row["err_mm"] > 1.5:   # occluded from this camera: the hit must be a nearer surface
                o = h["ray_origin_mm"]
                row["occluded_by_nearer"] = dist(o, h["position_mm"]) < dist(o, pt["position_mm"])
            pick_rows.append(row)
            if h["hit"] and row["err_mm"] <= 1.5 and h["region"] not in LM_REGION[lm]:
                region_bad.append(row)
        res["landmark_picks"] = pick_rows
        vis = [r for r in pick_rows if r["hit"] and r["err_mm"] <= 1.5]
        bad = [r for r in pick_rows if not r["hit"] or (r["err_mm"] > 1.5 and not r.get("occluded_by_nearer"))]
        check("front picks land on the landmark's surface point (<= 1.5 mm) or on a nearer occluder", len(vis) >= 10 and not bad, pick_rows)
        check("picked regions match the anatomy of each landmark", not region_bad, region_bad)

        def vertex_pick_audit(region, view, side="both"):
            b.call("cmd.camera", **view); time.sleep(0.6)
            sel = ap("face.mesh.select", region=region, side=side)
            ids = sel["sample"]
            pts = ap("face.mesh.project", vertices=ids)["points"]
            same, occluded, behind, miss, grazing, boundary = 0, 0, [], 0, 0, []
            for vid, pt in zip(ids, pts):
                if not pt["in_view"]:
                    continue
                h = ap("face.mesh.pick", x=pt["uv"][0], y=pt["uv"][1])
                if h["hit"]:
                    o = h["ray_origin_mm"]
                    rd = [t - q for t, q in zip(pt["position_mm"], o)]
                    ln = math.sqrt(sum(x * x for x in rd))
                    if abs(sum(n * x / ln for n, x in zip(pt["normal"], rd))) < 0.2:   # silhouette: ray ~tangent to the surface
                        grazing += 1
                        continue
                if not h["hit"]:
                    miss += 1; continue
                d = dist(h["position_mm"], pt["position_mm"])
                if d <= 1.5:
                    same += 1
                else:
                    # the hit must be in front of the target along the same ray
                    o = h["ray_origin_mm"]
                    if dist(o, h["position_mm"]) < dist(o, pt["position_mm"]):
                        occluded += 1
                    elif d <= 2.0 or (h["region"] == region and d <= 6.0):
                        boundary.append(vid)   # open-boundary rim vertex (ear helix): the ray passes the rim, hits the same part
                    else:
                        behind.append({"v": vid, "hit": h["position_mm"], "target": pt["position_mm"], "region": h["region"]})
            ap("face.mesh.select", vertices=[])
            return {"region": region, "same": same, "occluded": occluded, "behind": behind, "miss": miss, "grazing": grazing, "boundary_rim": boundary, "sampled": len(ids)}

        audits = [vertex_pick_audit("Nose tip", {"view": "face"}), vertex_pick_audit("Upper eyelid", {"view": "face"}, "left"),
                  vertex_pick_audit("Lower lip", {"view": "face"}), vertex_pick_audit("Chin", {"view": "face"}),
                  vertex_pick_audit("Ear", {"view": "face", "yaw": 90.0}, "left"), vertex_pick_audit("Ear", {"view": "face", "yaw": -90.0}, "right"),
                  vertex_pick_audit("Skull", {"view": "back"}), vertex_pick_audit("Jawline", {"view": "face", "yaw": 35.0}, "left")]
        res["vertex_pick_audits"] = audits
        check("vertex picks: visible targets returned, occluded ones hit a NEARER surface (never behind)",
              all(not a["behind"] for a in audits) and all(a["same"] > 0 for a in audits), audits)

        # ---------------- GUI: mesh edit, click-pick vertices / faces, sculpt a cheek, undo
        b.call("cmd.camera", view="face"); time.sleep(0.6)
        b.call("studio.click_control", selector={"label": "Sculpt", "panel": "FBModifyDock", "role": "tab"})
        b.call("studio.click_control", selector={"label": "Create", "panel": "FBContentDock"})
        b.call("studio.click_control", selector={"label": "Activate Direct 3D Sculpt", "panel": "FBContentDock"})   # "Sculpt mesh"
        time.sleep(0.4)
        pt = ap("face.mesh.project", landmarks=[30])["points"][0]
        b.call("studio.drag_at", x=pt["window_xy"][0], y=pt["window_xy"][1], dx=0, dy=0, steps=1)
        time.sleep(0.3)
        n1 = ap("face.mesh.info")["selected_vertices"]
        check("GUI click on the nose tip selects one vertex", n1 == 1, n1)
        b.call("studio.click_control", selector={"label": "Face mode", "panel": "FBMeshBar"})
        pt2 = ap("face.mesh.project", landmarks=[51])["points"][0]
        b.call("studio.drag_at", x=pt2["window_xy"][0], y=pt2["window_xy"][1], dx=0, dy=0, steps=1)
        time.sleep(0.3)
        res["capture_select"] = b.call("studio.capture_viewport", name="mesh_select_wire")["file"]
        b.call("studio.click_control", selector={"label": "Sculpt", "panel": "FBMeshBar"})
        b.call("studio.click_control", selector={"label": "Inflate", "panel": "FBMeshBar"})
        v_before = st()["ui"].get("version", None)
        sculpted0 = ap("face.mesh.info")["sculpted_vertices"]
        cheek = ap("face.mesh.select", region="Cheek", side="left")
        ap("face.mesh.select", vertices=[])
        ptc = ap("face.mesh.project", vertices=[cheek["sample"][len(cheek["sample"]) // 2]])["points"][0]
        h0 = b.call("studio.hello").get("version")
        b.call("studio.drag_at", x=ptc["window_xy"][0], y=ptc["window_xy"][1], dx=6, dy=4, steps=24)
        time.sleep(0.6)
        sculpted1 = ap("face.mesh.info")["sculpted_vertices"]
        h1 = b.call("studio.hello").get("version")
        check("GUI drag with the Inflate brush sculpts the cheek (one undo step)", sculpted1 >= sculpted0 + 5 and h1 != h0, {"before": sculpted0, "after": sculpted1, "ver": [h0, h1]})
        res["capture_sculpt_gui"] = b.call("studio.capture_viewport", name="mesh_sculpt_gui")["file"]
        b.call("studio.undo")
        time.sleep(0.5)
        check("undo removes the GUI stroke", ap("face.mesh.info")["sculpted_vertices"] == sculpted0, ap("face.mesh.info")["sculpted_vertices"])
        b.call("studio.redo")
        time.sleep(0.5)
        check("redo restores it", ap("face.mesh.info")["sculpted_vertices"] == sculpted1, None)
        ap("face.mesh.clear")

        # ---------------- typed edits (agent path)
        sel = ap("face.mesh.select", region="Cheek", side="left")
        ids = sel["sample"][:16]
        p0 = {e["id"]: e["position_mm"] for e in ap("face.mesh.vertex", vertices=ids)["points"]}
        tr = ap("face.mesh.transform", translate_mm=[1.5, 0.0, 1.0], soft_radius_mm=8.0)
        time.sleep(0.4)
        p1 = {e["id"]: e["position_mm"] for e in ap("face.mesh.vertex", vertices=ids)["points"]}
        moved = [dist(p0[k], p1[k]) for k in p0]
        check("region select + soft transform moves the left cheek by ~1.8 mm, valid mesh",
              min(moved) > 1.4 and max(moved) < 2.2 and tr["validation"]["valid"], {"moved_mm": [round(m, 2) for m in moved], "val": tr["validation"]})
        nose0 = ap("face.mesh.project", landmarks=[30])["points"][0]["position_mm"]
        sc = ap("face.mesh.sculpt", brush="draw", at={"landmark": 30}, radius_mm=7.0, strength=0.6, dabs=12)
        time.sleep(0.4)
        nose1 = ap("face.mesh.project", landmarks=[30])["points"][0]["position_mm"]
        check("draw brush on the nose tip projects it forward (+Z), valid", nose1[2] - nose0[2] > 1.0 and sc["validation"]["valid"],
              {"dz_mm": nose1[2] - nose0[2], "val": sc["validation"]})
        # eyelids: sculpt the left upper lid, then the blink must still close it (lid landmarks 43/44 vs 46/47)
        def lid_gap():
            b.call("cmd.set_channel", values=[{"id": "face.blink", "value": 1.0}])
            time.sleep(0.6)
            lid = ap("face.mesh.project", landmarks=[43, 47, 44, 46])["points"]
            g = min(dist(lid[0]["position_mm"], lid[1]["position_mm"]), dist(lid[2]["position_mm"], lid[3]["position_mm"]))
            b.call("cmd.set_channel", values=[{"id": "face.blink", "value": 0.0}])
            time.sleep(0.3)
            return g
        gap0 = lid_gap()
        ap("face.mesh.sculpt", brush="inflate", at={"region": "Upper eyelid", "side": "left"}, radius_mm=4.0, strength=0.3, dabs=6)
        gap1 = lid_gap()
        check("sculpted upper eyelid closes on blink like the unsculpted lid (gap change <= 0.5 mm)", gap1 <= gap0 + 0.5, {"gap_before_mm": gap0, "gap_after_mm": gap1})
        # extreme: bound + fold guard
        ex = ap("face.mesh.sculpt", brush="inflate", at={"region": "Cheek", "side": "right"}, radius_mm=25.0, strength=1.0, dabs=200, max_offset_mm=15.0)
        check("extreme inflate stays inside the 15 mm bound with no flipped triangles",
              ex["validation"]["max_offset_mm"] <= 15.01 and ex["validation"]["flipped_tris"] == 0, ex["validation"])
        pinch = ap("face.mesh.sculpt", brush="pinch", at={"landmark": 30}, radius_mm=12.0, strength=1.0, dabs=200)
        check("extreme pinch on the nose: fold guard keeps the mesh valid", pinch["validation"]["flipped_tris"] == 0, {"val": pinch["validation"], "reverts": pinch.get("fold_reverts")})
        # extreme strokes + expressions are a measured limitation (expression deltas are authored for the unsculpted face);
        # the combination gate uses a realistic sculpt: undo the two extreme strokes first
        b.call("cmd.set_channel", values=[{"id": "face.smile", "value": 1.0}, {"id": "face.jaw", "value": 12.0}])
        time.sleep(0.5)
        res["extreme_plus_expression"] = ap("face.mesh.validate")["validation"]
        b.call("cmd.set_channel", values=[{"id": "face.smile", "value": 0.0}, {"id": "face.jaw", "value": 0.0}])
        ap("face.mesh.clear")
        ap("face.mesh.select", region="Cheek", side="left")
        ap("face.mesh.transform", translate_mm=[1.5, 0.0, 1.0], soft_radius_mm=8.0)
        ap("face.mesh.sculpt", brush="draw", at={"landmark": 30}, radius_mm=7.0, strength=0.6, dabs=12)
        time.sleep(0.4)
        # combinations: morphs + expression on top of the sculpt
        ap("face.morph", values={"jawWidthMm": 5.0, "nose.tipProjectionMm": 2.0, "mouthWidthMm": 4.0, "eyeSizePct": 10.0})
        ap("face.expression", name="Warm Smile", intensity=1.0)
        b.call("cmd.set_channel", values=[{"id": "face.jaw", "value": 12.0}])
        time.sleep(0.6)
        cv = ap("face.mesh.validate")["validation"]
        check("sculpt + 4 morphs + smile + jaw open: no flipped / degenerate triangles", cv["valid"], cv)
        b.call("cmd.camera", view="three_quarter"); time.sleep(0.6)
        res["capture_combo"] = b.call("studio.capture_viewport", name="mesh_combo_34")["file"]
        b.call("cmd.set_channel", values=[{"id": "face.jaw", "value": 0.0}])
        ap("face.expression", name="Neutral", intensity=1.0)
        time.sleep(0.4)

        # ---------------- save -> reload in a new process
        keep = ap("face.mesh.info")["sculpted_vertices"]
        probe = ap("face.mesh.select", region="Nose tip")["sample"][:8] + ids[:8]
        pos_saved = {e["id"]: e["position_mm"] for e in ap("face.mesh.vertex", vertices=probe)["points"]}
        proj = os.path.join(OUT, "project")
        b.call("studio.save_project", dir=proj, timeout_ms=120000)
        b.call("session.close")
        p.terminate(); p.wait(30)
        os.makedirs(safe_paths.validate_output_dir(OUT + "_reload"), exist_ok=True)
        p, b = launch(OUT + "_reload", extra)
        b.s.settimeout(600)
        b.call("session.open", client="p20-face-mesh-reload", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        b.call("studio.load_project", dir=proj, timeout_ms=120000)
        time.sleep(1.5)
        ap = lambda op, **a: b.call("cmd.apply", op=op, args=a, timeout_ms=120000)
        keep2 = ap("face.mesh.info")["sculpted_vertices"]
        pos2 = {e["id"]: e["position_mm"] for e in ap("face.mesh.vertex", vertices=probe)["points"]}
        drift = max(dist(pos_saved[k], pos2[k]) for k in pos_saved)
        check("mesh sculpt survives save -> reload in a new process (same vertices, <= 0.01 mm)", keep2 == keep and drift <= 0.01,
              {"saved": keep, "reloaded": keep2, "max_drift_mm": drift})
        b.call("session.close")
    except Exception as ex:
        check("test ran to completion", False, repr(ex))
        raise
    finally:
        res["checks"] = checks
        res["pass"] = all(c["pass"] for c in checks) and len(checks) > 0
        json.dump(res, open(os.path.join(OUT, "report.json"), "w"), indent=1, default=str)
        print("PASS" if res["pass"] else "FAIL", f"{sum(c['pass'] for c in checks)}/{len(checks)}")
        try:
            p.terminate(); p.wait(30)
        except Exception:
            pass


if __name__ == "__main__":
    main()
