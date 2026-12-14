#!/usr/bin/env python3
"""launch the editor with the automation bridge and record the full UI control inventory of every workspace and
inspector tab (labels, roles, ranges, panels). Output: artifacts/bridge_inventory/ui_inventory.json (+ one screenshot per
workspace). Drives the UI only through studio.click_control (real input path)."""
import json, os, subprocess, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import cc_testenv
from bridge_client import wait_for_socket, BridgeError
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/bridge_inventory")

def launch(out, extra=()):
    env = dict(os.environ, FB_UI_LAYOUT=os.path.join(out, "ui_layout.json"))
    p = cc_testenv.popen_editor([cc_testenv.editor_bin(), "--obj", cc_testenv.asset("heads/girl_ohp_head.obj"),
                          "--fbh-style", "ponytail_low", "--body", "--body-cam", "0", "--bridge", "--bridge-out", out] + list(extra),
                         cwd=ROOT, env=env, stdout=open(os.path.join(out, "app.log"), "w"), stderr=subprocess.STDOUT)
    b = wait_for_socket(pid=p.pid)
    p.endpoint = b.path   # enables the graceful studio.quit shutdown in p.terminate() on Windows
    return p, b

if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    p, b = launch(OUT)
    b.call("session.open", client="inventory", lock_input=True)
    b.call("studio.wait_for_idle", timeout_ms=120000)
    inv = {}
    ws = ["Character", "Face", "Body", "Hair", "Wardrobe", "Materials", "Rigging", "Animation", "Rendering", "Scene"]
    tabs = ["Sculpt", "Skin", "Eyes", "Hair", "Facial", "Body", "Pose", "Wardrobe", "Scene", "Render"]
    for w in ws:
        b.call("studio.click_control", selector={"label": w, "panel": "FBWorkspaces"})
        b.call("studio.wait_for_idle", timeout_ms=60000)
        tree = b.call("studio.get_ui_tree", limit=2000)
        inv["ws:" + w] = tree["controls"]
        b.call("studio.capture_screenshot", name="ws_" + w)
    for t in tabs:
        try:
            b.call("studio.click_control", selector={"label": t, "panel": "FBModifyDock", "role": "tab"})
        except BridgeError as e:
            inv["tab:" + t] = {"error": str(e)}; continue
        tree = b.call("studio.get_ui_tree", panel="FBModifyDock", limit=3000, include_hidden=False)
        inv["tab:" + t] = tree["controls"]
    json.dump(inv, open(os.path.join(OUT, "ui_inventory.json"), "w"), indent=1)
    b.call("session.close")
    p.terminate(); p.wait(30)
    labels = {}
    for k, v in inv.items():
        if isinstance(v, list): labels[k] = sorted({(c["role"], c["label"]) for c in v if c["panel"] in ("FBModifyDock", "FBContentDock", "FBAnimDock", "FBWorkspaces", "FBTopBar", "FBBodyPill")})
    for k, v in labels.items():
        print("==", k, len(v)); print("  ", "; ".join(f"{r}:{l}" for r, l in v)[:3000])
