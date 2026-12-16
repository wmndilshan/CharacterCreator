#!/usr/bin/env python3
"""Contact sheet of hairstyles on the real editor and renderer: every style (a preset id or a StyleSpec JSON file) is
grown on the default head and captured from the front, three-quarter and back views.

    python tests/hair_style_sheet.py OUT style_or_json [style_or_json ...]

Writes OUT/<style>_<view>.png and OUT/sheet.png (rows = styles). Renders stay local (artifacts/, git-ignored).
"""
import os, sys, time, subprocess
from PIL import Image, ImageDraw
sys.path.insert(0, os.path.dirname(__file__))
import cc_testenv
from render_matrix import wait_for_socket

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VIEWS = {"front": (0.0, 3.0), "three_q": (-38.0, 4.0), "back": (180.0, 6.0)}


def shoot_style(style, out):
    name = os.path.splitext(os.path.basename(style))[0]
    run = os.path.join(out, "run_" + name)
    os.makedirs(run, exist_ok=True)
    args = [cc_testenv.editor_bin(), "--fbh-style", style, "--bridge", "--bridge-out", run]
    env = dict(os.environ, FB_UI_LAYOUT=os.path.join(run, "ui_layout.json"))
    p = cc_testenv.popen_editor(args, cwd=ROOT, env=env, stdout=open(os.path.join(run, "app.log"), "w"), stderr=subprocess.STDOUT)
    files = {}
    try:
        b = wait_for_socket(pid=p.pid, timeout=300)
        b.call("session.open", client="hair_sheet", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=300000)
        T = b.call("cmd.camera", view="face")["camera"]["target"]
        tgt = [T[0], T[1] + 0.035, T[2] - 0.03]
        for v, (yaw, pitch) in VIEWS.items():
            b.call("cmd.camera", yaw=yaw, pitch=pitch, dist=0.78, target=tgt, fov=34.0)
            b.call("studio.wait_for_idle", timeout_ms=120000)
            time.sleep(0.5)
            f = b.call("studio.capture_viewport", name=f"{name}_{v}")["file"]
            dst = os.path.join(out, f"{name}_{v}.png")
            Image.open(f).convert("RGB").save(dst)
            files[v] = dst
        try:
            b.call("studio.quit")
        except Exception:
            pass
    finally:
        time.sleep(3)
        try:
            p.terminate()
        except Exception:
            pass
    return name, files


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    rows = []
    for s in sys.argv[2:]:
        name, files = shoot_style(s, out)
        print(name, "ok" if len(files) == len(VIEWS) else "MISSING", flush=True)
        rows.append((name, files))
    cell = 300
    sheet = Image.new("RGB", (cell * len(VIEWS) + 160, cell * len(rows)), (20, 22, 26))
    d = ImageDraw.Draw(sheet)
    for r, (name, files) in enumerate(rows):
        d.text((8, r * cell + cell // 2), name, fill=(230, 230, 230))
        for c, v in enumerate(VIEWS):
            if v in files:
                im = Image.open(files[v])
                w, h = im.size
                s = min(w, h)
                im = im.crop(((w - s) // 2, (h - s) // 2, (w + s) // 2, (h + s) // 2)).resize((cell, cell))
                sheet.paste(im, (160 + c * cell, r * cell))
    sheet.save(os.path.join(out, "sheet.png"))


if __name__ == "__main__":
    main()
