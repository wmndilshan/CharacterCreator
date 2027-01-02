#!/usr/bin/env python3
"""Photo -> character end-to-end test for one subject, through the editor's typed bridge commands (the agent's tool
layer). The photos are LOCAL files read by the editor; nothing is uploaded. Keep subject folders under artifacts/
(git-ignored) and never commit them.

    python tools/subject_build_test.py <subject_dir> <spec.json>

subject_dir holds front.png, side_a.png, side_b.png (profiles, either order), back.png (optional; passed to the build: it
shows a bun or tail the cropped profiles cut off).
spec.json:
    {"name": "...", "gender": "female|male|auto",
     "ops":  [{"op": "hair.set", "args": {...}}, ...],     # cmd.apply ops after the head is adopted
     "ui":   [{"label": "...", "panel": "..."}],            # optional UI clicks (e.g. the Bald toggle)
     "expect": {"hair_hidden": false, "beard": true},
     "env": {"CC_SKIN_TONE": "#RRGGBB"}}                     # optional: colours the sheet states, for the photo build
Writes <subject_dir>/test/: report.json, compare.png (reference row over render row), the four renders, app.log.
The editor is closed at the end.
"""
import json, os, shutil, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
import cc_testenv  # noqa: E402
from render_matrix import hide_feature_handles, wait_for_socket  # noqa: E402


def restore_window(pid):
    """viewport captures are 1x1 while the window is minimised"""
    try:
        import ctypes
        from ctypes import wintypes
        found = []

        def cb(h, _):
            p = wintypes.DWORD()
            ctypes.windll.user32.GetWindowThreadProcessId(h, ctypes.byref(p))
            if p.value == pid and ctypes.windll.user32.IsWindowVisible(h):
                found.append(h)
            return True
        ctypes.windll.user32.EnumWindows(ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)(cb), 0)
        for h in found:
            ctypes.windll.user32.ShowWindow(h, 9)
    except Exception:
        pass


def main():
    sdir, spec = os.path.abspath(sys.argv[1]), json.load(open(sys.argv[2]))
    out = os.path.join(sdir, "test")
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    rep = {"subject": spec["name"], "dir": sdir, "gender": spec.get("gender", "auto"), "steps": [], "checks": [], "errors": []}
    t_all = time.time()

    def step(name, t0, **kw):
        rep["steps"].append({"step": name, "seconds": round(time.time() - t0, 1), **kw})

    def check(name, ok, detail=None):
        rep["checks"].append({"name": name, "pass": bool(ok), "detail": detail})
        print(("ok   " if ok else "FAIL ") + name, flush=True)

    t0 = time.time()
    p = cc_testenv.popen_editor([cc_testenv.editor_bin(), "--bridge", "--bridge-out", out], cwd=ROOT,
                                stdout=open(os.path.join(out, "app.log"), "w"), stderr=subprocess.STDOUT,
                                env={**os.environ, **spec.get("env", {})})
    b = wait_for_socket(pid=p.pid, timeout=300)
    b.s.settimeout(900)
    b.call("session.open", client="subject-test", lock_input=False)
    b.call("studio.wait_for_idle", timeout_ms=300000)
    step("editor start", t0)
    st = lambda: b.call("studio.get_state")["state"]
    ap = lambda op, **a: b.call("cmd.apply", op=op, args=a, timeout_ms=120000)
    try:
        # 1. head + skin from the local photos
        t0 = time.time()
        b.call("photo.build", front=os.path.join(sdir, "front.png"), left=os.path.join(sdir, "side_a.png"),
               right=os.path.join(sdir, "side_b.png"), gender=spec.get("gender", "auto"), timeout_ms=60000,
               **({"back": os.path.join(sdir, "back.png")} if os.path.exists(os.path.join(sdir, "back.png")) else {}))
        s = {}
        while time.time() - t0 < 1500:
            time.sleep(8)
            s = b.call("photo.status")
            if not s.get("busy") and s.get("completed"):
                break
        step("photo build", t0, ok=s.get("ok"), error=s.get("error", ""))
        check("photo build finished ok", s.get("ok") is True, s)
        b.call("studio.wait_for_idle", timeout_ms=300000)
        time.sleep(4)
        verts = st()["photo"]["head_vertices"]
        check("photo head adopted (vertices > 1000)", verts > 1000, verts)

        # 2. styling through typed ops (+ optional UI clicks)
        t0 = time.time()
        for o in spec.get("ops", []):
            try:
                ap(o["op"], **o.get("args", {}))
            except Exception as e:
                rep["errors"].append({"op": o["op"], "error": str(e)})
        for c in spec.get("ui", []):
            try:
                if c.get("workspace"):
                    b.call("studio.click_control", selector={"label": c["workspace"], "panel": "FBWorkspaces"})
                    time.sleep(1.0)
                b.call("studio.click_control", selector={k: v for k, v in c.items() if k in ("label", "panel")})
            except Exception as e:
                rep["errors"].append({"ui": c.get("label"), "error": str(e)})
        b.call("studio.wait_for_idle", timeout_ms=300000)
        time.sleep(20)
        step("styling", t0, ops=len(spec.get("ops", [])), ui=len(spec.get("ui", [])))
        check("all styling ops accepted", not rep["errors"], rep["errors"])

        S = st()
        hair = S.get("hair", {})
        rep["state"] = {"hair_style": hair.get("spec", {}).get("name"), "hair_strands": hair.get("strands"),
                        "hair": {k: hair.get("spec", {}).get(k) for k in ("lengthTopCm", "lengthSideCm", "lengthBackCm", "curlPattern",
                                                                          "eumelanin", "pheomelanin", "highlightFraction", "part", "partOffset")},
                        "beard": {k: S.get("beard", {}).get(k) for k in ("enabled", "preset", "hairs", "lengthMm", "eumelanin")}}
        exp = spec.get("expect", {})
        if not exp.get("hair_hidden"):
            check("hair grown (strands > 0)", (hair.get("strands") or 0) > 0, hair.get("strands"))
        else:
            check("hair hidden (bald)", hair.get("visible") is False, hair.get("visible"))
        try:   # the fitter's own report (stages, gates, side views used)
            meta = json.load(open(b.call("photo.status")["meta"], encoding="utf-8"))
            rep["fit"] = {"lmk_rms_px": meta.get("lmk_rms_px"), "face_outline": meta.get("face_outline"),
                          "multiview": meta.get("multiview")}
        except Exception as e:
            rep["fit"] = {"error": str(e)}
        if "beard" in exp:
            check("beard " + ("on" if exp["beard"] else "off"), bool(S.get("beard", {}).get("enabled")) == exp["beard"], rep["state"]["beard"])

        # 3. views
        t0 = time.time()
        restore_window(p.pid)
        try:   # the build leaves its dialog open over the viewport: the captures showed the dialog, not the head
            b.call("studio.click_control", selector={"label": "Close", "panel": "Build Human from Photo (Headshot)"})
        except Exception as e:
            rep["errors"].append({"ui": "close photo dialog", "error": str(e)})
        try:   # the appearance benchmark's capture conditions (docs/windows/SEVEN_SUBJECT_APPEARANCE_BENCHMARK.md): the
            # viewport's default light washed skin out, and a photo smile left the captures smiling
            # a layout the editor restored (a body in clothes, the rig drawn, a narrower viewport) is not the head under test
            b.call("studio.click_control", selector={"label": "Character", "panel": "FBWorkspaces"})
            ap("body.enable", on=False)
            ap("render.lighting", name=spec.get("lighting", "Studio Key"))
            ap("face.expression", name="Neutral", intensity=1.0)
        except Exception as e:
            rep["errors"].append({"ui": "capture lighting / expression", "error": str(e)})
        try:   # the Feature Editor's landmark handles are drawn into the viewport captures
            hide_feature_handles(b)
        except Exception as e:
            rep["errors"].append({"ui": "hide feature handles", "error": str(e)})
        time.sleep(1)
        T = b.call("cmd.camera", view="face")["camera"]["target"]
        tgt = [T[0], T[1] + 0.02, T[2]]
        from PIL import Image
        shots = {}
        for name, yaw in (("front", 0.0), ("right_profile", 90.0), ("left_profile", -90.0), ("back", 180.0)):
            # a late adopt / regenerate step can still snap the camera back to the face view: verify before capturing
            for _ in range(4):
                b.call("cmd.camera", yaw=yaw, pitch=0.0, dist=0.7, target=tgt, fov=34.0)
                time.sleep(6)
                cy = b.call("studio.get_state")["state"].get("camera", {}).get("yaw", yaw)
                if abs(((cy - yaw) + 180.0) % 360.0 - 180.0) < 2.0:
                    break
            f = b.call("studio.capture_viewport", name=name)["file"]
            shutil.copy(f, os.path.join(out, name + ".png"))
            shots[name] = Image.open(f).convert("RGB")
        sizes = {k: v.size for k, v in shots.items()}
        check("viewport captures are full size", all(w > 200 and h > 200 for w, h in sizes.values()), sizes)
        step("captures", t0)

        def sq(im, frac=0.8, cyf=0.43):
            w, h = im.size
            s_ = int(h * frac)          # the vertical field of view sets the head's size: a narrower viewport must not zoom in
            if s_ > w:                  # the sides the viewport lacks: its own background
                c = Image.new("RGB", (s_, h), im.getpixel((2, h // 2)))
                c.paste(im, ((s_ - w) // 2, 0))
                im, w = c, s_
            cx, cy = w // 2, int(h * cyf)
            return im.crop((cx - s_ // 2, cy - s_ // 2, cx + s_ // 2, cy + s_ // 2)).resize((360, 360))

        def ref(n):
            im = Image.open(os.path.join(sdir, n + ".png")).convert("RGB")
            w, h = im.size
            s_ = min(w, h)
            return im.crop(((w - s_) // 2, 0, (w + s_) // 2, s_)).resize((360, 360))
        if all(v.size[0] > 200 for v in shots.values()):
            sheet = Image.new("RGB", (1440, 720), (255, 255, 255))
            for i, (r, n) in enumerate((("front", "front"), ("side_a", "right_profile"), ("side_b", "left_profile"), ("back", "back"))):
                sheet.paste(ref(r), (360 * i, 0))
                sheet.paste(sq(shots[n]), (360 * i, 360))
            sheet.save(os.path.join(out, "compare.png"))
        rep["perf"] = {k: b.call("studio.get_performance").get(k) for k in ("fps", "frame_ms")} if True else {}
    except Exception as e:
        rep["errors"].append({"fatal": str(e)})
        check("run completed without exceptions", False, str(e))
    finally:
        try:
            b.call("session.close")
        except Exception:
            pass
        p.terminate()
        try:
            p.wait(30)
        except Exception:
            p.kill()
    rep["seconds_total"] = round(time.time() - t_all, 1)
    n = sum(c["pass"] for c in rep["checks"])
    rep["passed"], rep["total"] = n, len(rep["checks"])
    json.dump(rep, open(os.path.join(out, "report.json"), "w"), indent=1)
    print(f"{spec['name']}: {'PASS' if n == len(rep['checks']) else 'FAIL'} {n}/{len(rep['checks'])} in {rep['seconds_total']} s", flush=True)
    return 0 if n == len(rep["checks"]) else 1


if __name__ == "__main__":
    sys.exit(main())
