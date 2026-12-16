#!/usr/bin/env python3
"""Controlled render matrix of a real reconstructed subject: matched cameras, lighting and quality, so a baseline binary and
a candidate binary (or two settings of one binary) can be compared image for image.

    python tests/render_matrix.py --label baseline --subject face5 --exe build/.../character-creator-baseline-d52e2b1.exe \
        --shaders build/baseline_d52e2b1/shaders --anchors artifacts/render_matrix/anchors_face5.json
    python tests/render_matrix.py --label candidate --subject face5 --features shadows=on,skin=preintegrated

Cameras are absolute (yaw, pitch, distance, fov and a target relative to the subject's face-view target), so a binary that
cannot report its camera target (the frozen baseline) reuses the anchors a candidate run wrote. Every capture records the
camera, light preset, rig rotation, quality tier, render features, GPU and binary in manifest.json.

The renders show a restricted, photo-derived head: they stay under artifacts/ (git-ignored) and must not be uploaded.
"""
import argparse, hashlib, json, os, subprocess, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import cc_testenv
from bridge_client import wait_for_socket, BridgeError

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

SUBJECTS = {"face5": ("heads/face5_ohp_head.obj", "long_curly"), "girl": ("heads/girl_ohp_head.obj", "ponytail_low")}

# camera matrix: name -> (yaw, pitch, dist m, fov deg, target offset from the face-view target in metres). fov stays 34 deg:
# the frozen baseline's cmd.camera always uses 34 deg, so any other value would break the camera match
# offsets are world axes (+x subject's left, +y up, +z towards the front camera); calibrated on both subjects
VIEWS = {
    # yaw > 0 puts the camera on the subject's left (+x); offsets measured on Face5 captures (0.45 mm/px), valid for Girl
    "front":           (0.0, 0.0, 0.62, 34.0, (0.0, 0.0, 0.0)),
    "three_q_left":    (35.0, 2.0, 0.62, 34.0, (0.0, 0.0, 0.0)),
    "three_q_right":   (-35.0, 2.0, 0.62, 34.0, (0.0, 0.0, 0.0)),
    "profile_left":    (90.0, 0.0, 0.62, 34.0, (0.0, 0.0, -0.02)),
    "profile_right":   (-90.0, 0.0, 0.62, 34.0, (0.0, 0.0, -0.02)),
    "rear":            (180.0, 4.0, 0.70, 34.0, (0.0, 0.02, -0.03)),
    "eyes":            (0.0, 0.0, 0.30, 34.0, (0.0, 0.010, 0.083)),
    "eye_left":        (15.0, 0.0, 0.15, 34.0, (0.0325, 0.010, 0.080)),
    "nose":            (-20.0, -4.0, 0.22, 34.0, (0.0, -0.020, 0.100)),
    "mouth":           (-12.0, -2.0, 0.22, 34.0, (0.0, -0.064, 0.095)),
    "ear_left":        (90.0, 0.0, 0.22, 34.0, (0.078, -0.023, 0.004)),
    "full_head":       (-25.0, 4.0, 0.95, 34.0, (0.0, 0.03, 0.0)),
    "full_body":       None,   # the app's own full-body camera preset (cmd.camera view=full), identical in every binary
}
LIGHTS = {"studio": ("Studio Key", 0.0), "side": ("Dramatic Rim", 0.0), "raking": ("Neutral Daylight", 0.0), "back": ("Studio Key", 180.0)}


def sha256(path, limit=1 << 26):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        h.update(f.read(limit))
    return h.hexdigest()[:16]


def git_rev():
    try:
        return subprocess.check_output(["git", "rev-parse", "--short", "HEAD"], cwd=ROOT, text=True).strip()
    except Exception:
        return "unknown"


def launch(exe, shaders, subject, out):
    obj, style = SUBJECTS[subject]
    args = [exe, "--obj", cc_testenv.asset(obj), "--fbh-style", style, "--body", "--body-cam", "0", "--bridge", "--bridge-out", out]
    if shaders:
        args += ["--shaders", shaders]
    os.makedirs(out, exist_ok=True)
    env = dict(os.environ, FB_UI_LAYOUT=os.path.join(out, "ui_layout.json"))
    p = cc_testenv.popen_editor(args, cwd=ROOT, env=env, stdout=open(os.path.join(out, "app.log"), "w"), stderr=subprocess.STDOUT)
    b = wait_for_socket(pid=p.pid, timeout=300)
    p.endpoint = b.path
    return p, b


def hide_feature_handles(b):
    """the Feature Editor's landmark handles are UI overlays drawn into the viewport once the Sculpt tab has been shown.
    A fresh session starts with them on; one click on the same UI toggle in every binary switches them off. (The
    control's probe flag does not track this toggle, so the state is not read back from it.)"""
    b.call("studio.click_control", selector={"label": "Sculpt", "panel": "FBModifyDock", "role": "tab"})
    b.call("studio.wait_for_idle", timeout_ms=60000)
    b.call("studio.click_control", selector={"label": "Feature handles"})
    b.call("studio.wait_for_idle", timeout_ms=60000)
    return "toggled off (fresh session default on)"


def set_rig_yaw(b, deg):
    """rig rotation: render.light_rig when the binary has it, else the Render tab slider (same state)."""
    try:
        b.call("cmd.apply", op="render.light_rig", args={"yaw_deg": deg})
        return "render.light_rig"
    except BridgeError:
        b.call("studio.click_control", selector={"label": "Rendering", "panel": "FBWorkspaces"})
        b.call("studio.wait_for_idle", timeout_ms=60000)
        b.call("studio.set_value", selector={"label": "Rig rotation"}, value=deg)
        return "ui:Rig rotation"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--label", required=True)
    ap.add_argument("--subject", choices=sorted(SUBJECTS), default="face5")
    ap.add_argument("--exe", default=None)
    ap.add_argument("--shaders", default=None)
    ap.add_argument("--anchors", default=None, help="anchors json (required when the binary cannot report its camera target)")
    ap.add_argument("--features", default="", help="e.g. shadows=on,skin=preintegrated,res=4096 (candidate binaries only)")
    ap.add_argument("--views", default=",".join(VIEWS))
    ap.add_argument("--lights", default="studio,side,back")
    ap.add_argument("--quality", default="Still capture")
    ap.add_argument("--out", default=os.path.join(ROOT, "artifacts", "render_matrix"))
    a = ap.parse_args()

    exe = os.path.abspath(a.exe) if a.exe else cc_testenv.editor_bin()
    if a.shaders:
        a.shaders = os.path.abspath(a.shaders)
    out = os.path.join(a.out, a.label, a.subject)
    os.makedirs(out, exist_ok=True)
    p, b = launch(exe, a.shaders, a.subject, out)
    manifest = {"label": a.label, "subject": a.subject, "exe": os.path.relpath(exe, ROOT), "exe_sha256_64mb": sha256(exe),
                "git": git_rev(), "shaders": a.shaders or "app/shaders", "quality": a.quality, "captures": []}
    try:
        b.call("session.open", client="render_matrix", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=300000)
        manifest["gpu"] = b.call("studio.gpu").get("gpu")
        manifest["feature_handles"] = hide_feature_handles(b)
        b.call("cmd.apply", op="render.quality", args={"name": a.quality})
        feats = dict(kv.split("=") for kv in a.features.split(",") if kv)
        if feats:
            sh = {}
            if "shadows" in feats: sh["enabled"] = feats["shadows"] == "on"
            if "res" in feats: sh["resolution"] = int(feats["res"])
            if "light_size" in feats: sh["light_size"] = float(feats["light_size"])
            if sh: b.call("cmd.apply", op="render.shadows", args=sh)
            if "skin" in feats: b.call("cmd.apply", op="render.skin_model", args={"model": feats["skin"]})
            if "scatter" in feats: b.call("cmd.apply", op="render.skin_model", args={"penumbra_scatter": float(feats["scatter"])})
        try:
            manifest["render_features"] = b.call("cmd.apply", op="render.features", args={})
        except BridgeError as e:
            manifest["render_features"] = {"unavailable": str(e)[:200]}

        # face-view target: reported by candidate binaries, else taken from an anchors file
        r = b.call("cmd.camera", view="face")
        anchors_path = a.anchors or os.path.join(a.out, f"anchors_{a.subject}.json")
        if "target" in r.get("camera", {}):
            T = r["camera"]["target"]
            json.dump({"subject": a.subject, "face_target": T, "from": manifest["exe"]}, open(anchors_path, "w"), indent=1)
        else:
            T = json.load(open(anchors_path))["face_target"]
        manifest["face_target"] = T

        views = [v for v in a.views.split(",") if v]
        for light in [l for l in a.lights.split(",") if l]:
            preset, rig = LIGHTS[light]
            b.call("cmd.apply", op="render.lighting", args={"name": preset})
            rig_path = set_rig_yaw(b, rig)
            for v in views:
                if VIEWS[v] is None:
                    yaw = pitch = dist = fov = None
                    tgt = None
                    cam = b.call("cmd.camera", view="full")
                else:
                    yaw, pitch, dist, fov, off = VIEWS[v]
                    tgt = [T[0] + off[0], T[1] + off[1], T[2] + off[2]]
                    cam = b.call("cmd.camera", yaw=yaw, pitch=pitch, dist=dist, target=tgt, fov=fov)
                b.call("studio.wait_for_idle", timeout_ms=120000)
                time.sleep(0.4)   # let temporal hair/cloth state settle on the new view
                cap = b.call("studio.capture_viewport", name=f"{light}__{v}")
                manifest["captures"].append({"light": light, "preset": preset, "rig_yaw_deg": rig, "rig_path": rig_path, "view": v,
                                             "camera_request": {"yaw": yaw, "pitch": pitch, "dist": dist, "fov": fov, "target": tgt},
                                             "camera_reply": cam.get("camera"), "file": cap.get("file"), "size": [cap.get("width"), cap.get("height")]})
            set_rig_yaw(b, 0.0)
        b.call("session.close")
    finally:
        json.dump(manifest, open(os.path.join(out, "manifest.json"), "w"), indent=1)
        p.terminate()
        p.wait(60)
    print(json.dumps({"out": out, "captures": len(manifest["captures"])}))


if __name__ == "__main__":
    main()
