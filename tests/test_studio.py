#!/usr/bin/env python3
"""Phase 18 GUI test of the studio chrome and the AI Assistant panel, through real UI events (automation bridge):
  - menu bar (File | Edit | Character | Sculpt | Hair | Wardrobe | Rig | Animation | Render | Window | Help) opens real menus
  - viewport tool strip: Orbit / Pan / Zoom change what a left-drag in the viewport does
  - transform gizmos: Rotate (joint, local axes) and Move (root) drags change the rig; Undo restores
  - AI panel: dock toggle, splitter resize, typing a request + Send in the native panel; the agent daemon (scripted planner,
    NOT an AI, labelled "scripted" in the panel) executes it on the editor; approval through the panel's Approve button
    python3 tests/test_studio.py -> artifacts/gui18/studio/{report.json, captures}
"""
import json, os, subprocess, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import cc_testenv
import safe_paths
from bridge_inventory import launch
from bridge_client import BridgeError

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/gui18/studio")
checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else f"  {json.dumps(detail)[:300]}"))


def state(b):
    return b.call("studio.get_state")["state"]


def joint(b, name):
    j = b.call("studio.get_scene_hierarchy")["scene"]["objects"][0]["children"]
    return next(x for x in next(k for k in j if k["type"] == "body")["skeleton"] if x["name"] == name)


def main():
    os.makedirs(safe_paths.validate_output_dir(OUT), exist_ok=True)
    import shutil
    for f in ("ui_layout.json", "agent", "captures"):   # fresh layout (the splitter test persists its width) and task records
        q = os.path.join(OUT, f)
        if os.path.isdir(q): shutil.rmtree(q)
        elif os.path.exists(q): os.remove(q)
    p, b = launch(OUT)
    daemon = None
    try:
        b.call("session.open", client="gui18_studio", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=120000)
        ui0 = state(b)["ui"]
        check("AI panel starts collapsed on a 1276 px window (Content library stays visible)", not ui0["show_ai"], ui0["show_ai"])
        b.call("studio.click_control", selector={"label": "AI Assistant", "panel": "FBTopBar"})   # open it like a user
        # ---------------- menus
        expect = {"File": "Save Character", "Edit": "Undo", "Character": "New Human from Scratch", "Sculpt": "Reset Sculpt Morphs",
                  "Hair": "Hairstyle", "Wardrobe": "Wardrobe Workspace", "Rig": "Skeleton Overlay", "Animation": "Graph Editor",
                  "Render": "Camera Angle", "Window": "AI Assistant", "Help": "Keyboard Shortcuts"}
        bar = [c["label"] for c in b.call("studio.get_ui_tree", panel="FBTopBar")["controls"]]
        check("menu bar order matches the spec", [l for l in bar if l in expect] == list(expect), bar)
        found = {}
        for menu, item in expect.items():
            b.call("studio.click_control", selector={"label": menu, "panel": "FBTopBar"})
            labels = [c["label"] for c in b.call("studio.get_ui_tree", panel="Popup", limit=200)["controls"]]
            found[menu] = item in labels
            b.call("studio.press_key", key="ESC")
        check("every menu opens with its expected item", all(found.values()), found)
        b.call("studio.click_control", selector={"label": "Help", "panel": "FBTopBar"})
        b.call("studio.click_control", selector={"label": "Keyboard Shortcuts"})
        b.call("studio.capture_screenshot", name="help_shortcuts")
        win = b.call("studio.get_ui_tree", panel="Keyboard Shortcuts")["controls"]
        check("Help > Keyboard Shortcuts opens a window", len(win) > 0, len(win))
        # the floating window covers the tool strip: a click there must be refused as occluded, then Esc closes the window
        hr = win[0]["rect"]   # the window's own title item spans the window
        hr = [hr[0], hr[1], hr[2], hr[1] + 270]
        under = [c for c in b.call("studio.get_ui_tree", limit=2000)["controls"] if c["panel"] in ("FBToolStrip", "FBBodyPill", "FBContentDock", "FBModifyDock")
                 and hr[0] < (c["rect"][0] + c["rect"][2]) / 2 < hr[2] and hr[1] < (c["rect"][1] + c["rect"][3]) / 2 < hr[3] and not c["clipped"]]
        occl = None
        if under:
            try:
                b.call("studio.click_control", selector={"id": under[0]["id"]})
            except BridgeError as e:
                occl = e.code
        check("click on a control covered by a floating window -> CONTROL_OCCLUDED", occl == "CONTROL_OCCLUDED", {"target": under[0]["label"] if under else None, "code": occl})
        b.call("studio.press_key", key="ESC")
        check("Esc closes the Help window", not b.call("studio.get_ui_tree", panel="Keyboard Shortcuts")["controls"])
        # ---------------- viewport tools: orbit / pan / zoom
        vp = state(b)["ui"]["viewport"]
        fbh = b.call("studio.hello")["framebuffer"][1]
        cx, cy = vp[0] + vp[2] * 0.70, fbh - (vp[1] + vp[3] * 0.80)    # empty backdrop right of the character
        def drag_cam():
            c0 = state(b)["camera"]
            b.call("studio.drag_at", x=cx, y=cy, dx=60, dy=40, steps=8)
            return c0, state(b)["camera"]
        b.call("studio.click_control", selector={"label": "tool:Orbit"})
        c0, c1 = drag_cam()
        check("Orbit tool: left-drag orbits (yaw changes)", abs(c1["yaw"] - c0["yaw"]) > 5, [c0["yaw"], c1["yaw"]])
        b.call("studio.click_control", selector={"label": "tool:Pan"})
        c0, c1 = drag_cam()
        moved = sum(abs(a - b_) for a, b_ in zip(c0["target"], c1["target"]))
        check("Pan tool: left-drag pans (target moves, yaw kept)", moved > 0.01 and abs(c1["yaw"] - c0["yaw"]) < 0.01, {"moved": moved, "yaw": [c0["yaw"], c1["yaw"]]})
        b.call("studio.click_control", selector={"label": "tool:Zoom"})
        c0, c1 = drag_cam()
        check("Zoom tool: left-drag dollies (distance changes)", abs(c1["dist"] - c0["dist"]) > 0.02 and abs(c1["yaw"] - c0["yaw"]) < 0.01, [c0["dist"], c1["dist"]])
        b.call("studio.click_control", selector={"label": "tool:Select"})
        # ---------------- gizmos
        b.call("studio.click_control", selector={"label": "Rigging", "panel": "FBWorkspaces"})
        b.call("studio.click_control", selector={"label": "View", "panel": "FBBodyPill"})   # presets moved into the View menu
        b.call("studio.click_control", selector={"label": "Full", "role": "checkbox"})   # menu item in the View popup
        b.call("studio.click_control", selector={"label": "tool:Rotate"})
        b.call("studio.click_control", selector={"label": "joint:R Shoulder"})
        r0 = joint(b, "R Shoulder")["rot_deg"]
        b.call("studio.drag_control", selector={"label": "gizmo:rotate:Z"}, dx=0, dy=45, steps=10)
        r1 = joint(b, "R Shoulder")["rot_deg"]
        check("Rotate gizmo (local Z ring) rotates the selected joint", sum(abs(a - c) for a, c in zip(r0, r1)) > 5, {"before": r0, "after": r1})
        b.call("studio.capture_screenshot", name="gizmo_rotate")
        b.call("studio.undo")
        r2 = joint(b, "R Shoulder")["rot_deg"]
        check("Undo restores the joint rotation", sum(abs(a - c) for a, c in zip(r0, r2)) < 1e-3, r2)
        b.call("studio.click_control", selector={"label": "tool:Move"})
        ro0 = state(b)["root_offset"]
        b.call("studio.drag_control", selector={"label": "gizmo:move:X"}, dx=40, dy=0, steps=8)
        ro1 = state(b)["root_offset"]
        check("Move gizmo (X arrow) translates the root along X only", abs(ro1[0] - ro0[0]) > 0.02 and abs(ro1[1] - ro0[1]) < 1e-6 and abs(ro1[2] - ro0[2]) < 1e-6, [ro0, ro1])
        b.call("studio.capture_screenshot", name="gizmo_move")
        b.call("studio.undo")
        b.call("studio.click_control", selector={"label": "tool:Select"})
        # ---------------- AI panel dock: toggle + splitter
        w0 = state(b)["ui"]["viewport"][2]
        b.call("studio.click_control", selector={"label": "AI Assistant", "panel": "FBTopBar"})
        w1 = state(b)["ui"]["viewport"][2]
        b.call("studio.click_control", selector={"label": "AI Assistant", "panel": "FBTopBar"})
        check("AI panel toggles (hidden -> viewport wider; shown again)", w1 > w0 + 60 and state(b)["ui"]["show_ai"], [w0, w1])
        check("viewport keeps >= 45% of the 1276 px window with the AI panel docked", w0 >= 0.45 * 1276, w0)
        a0 = state(b)["ui"]["viewport"][2]
        b.call("studio.drag_control", selector={"label": "AI panel edge"}, dx=-50, dy=0, steps=6)
        a1 = state(b)["ui"]
        check("AI panel splitter resizes the dock (viewport narrower by ~50 px)", 40 <= a0 - a1["viewport"][2] <= 60, [a0, a1["viewport"][2], a1["ai_w"]])
        # ---------------- AI panel <-> agent daemon <-> editor (scripted planner, labelled)
        script = [
            {"text": "1. Select Long Curls\n2. Warm smile\n3. Capture the result"},
            {"calls": [{"name": "hair__select_style", "args": {"style": "Long Curls"}}]},
            {"calls": [{"name": "face__set_expression", "args": {"name": "Warm Smile"}}]},
            {"calls": [{"name": "render__capture", "args": {"name": "panel_result"}}]},
            {"text": "Long curls and a warm smile are applied; the capture is attached."},
            {"text": "1. Reset all sculpt morphs (needs approval)"},
            {"calls": [{"name": "character__reset_morphs", "args": {}}]},
            {"text": "Sculpt morphs reset after your approval."},
        ]
        # the agent becomes the operator: the test releases its exclusive session (it keeps observing and typing in the panel)
        b.call("studio.click_control", selector={"label": "Face", "panel": "FBWorkspaces"})
        b.call("studio.type_text", selector={"label": "Inspector search"}, text="Jaw Width", submit=False)
        b.call("studio.set_value", selector={"label": "Jaw Width (mm)"}, value=4.0)
        b.call("studio.click_control", selector={"label": "Clear inspector search"})
        jaw0 = state(b)["sculpt"]["jawWidthMm"]
        b.call("session.close")
        sf = os.path.join(OUT, "panel_script.json")
        json.dump(script, open(sf, "w"))
        sock = b.call("studio.hello")
        env = dict(os.environ, FB_BRIDGE_SOCKET=b.path, FB_AGENT_SCRIPT_FILE=sf, FB_AGENT_OUT=os.path.join(OUT, "agent"))
        env.pop("DEEPSEEK_API_KEY", None)
        daemon = subprocess.Popen(["node", os.path.join(ROOT, "agent/dist/src/api/daemon.js")], env=env,
                                  stdout=open(os.path.join(OUT, "daemon.log"), "w"), stderr=subprocess.STDOUT)
        b.call("studio.wait_for_condition", pointer="/assistant/connected", op="eq", value=True, timeout_ms=30000)
        b.call("studio.type_text", selector={"label": "Assistant message"}, text="Give her long curly hair and a warm smile, then show me.", submit=False)
        b.call("studio.click_control", selector={"label": "Send", "panel": "FBAssistant"})
        b.call("studio.wait_for_condition", pointer="/assistant/last", op="contains", value="warm smile are applied", timeout_ms=180000)
        st = state(b)
        a = st["assistant"]
        check("panel request executed by the agent: groom long_curly", st["hair"]["spec"]["name"] == "long_curly", st["hair"]["spec"]["name"])
        check("panel request executed: expression changed", (st["expr"]["smile"] or 0) > 0.05 or any(v > 0.05 for v in st["expr"]["facs"]), st["expr"]["smile"])
        check("panel shows the plan with completed steps", len(a["plan"]) == 3 and any(s["status"] == "done" for s in a["plan"]), a["plan"])
        check("panel shows the result capture", any("panel_result" in r for r in a["results"]), a["results"])
        check("panel labels the provider (scripted planner, not an AI)", a["provider"] == "scripted", a["provider"])
        b.call("studio.capture_screenshot", name="ai_panel_session")
        # approval through the panel
        b.call("studio.click_control", selector={"label": "Face", "panel": "FBWorkspaces"})
        b.call("studio.type_text", selector={"label": "Assistant message"}, text="Reset all sculpt morphs.", submit=False)
        b.call("studio.click_control", selector={"label": "Send", "panel": "FBAssistant"})
        b.call("studio.wait_for_condition", pointer="/assistant/status", op="eq", value="waiting_approval", timeout_ms=60000)
        b.call("studio.capture_screenshot", name="ai_panel_approval")
        pend = [x for x in state(b)["assistant"]["approvals"] if x["state"] == 0]
        check("destructive step paused for approval in the panel", len(pend) == 1 and "reset_morphs" in pend[0]["title"], pend)
        b.call("studio.click_control", selector={"label": "Approve", "panel": "FBAssistant"})
        b.call("studio.wait_for_condition", pointer="/assistant/last", op="contains", value="after your approval", timeout_ms=60000)
        tasks = [json.load(open(os.path.join(OUT, "agent/tasks", f))) for f in os.listdir(os.path.join(OUT, "agent/tasks"))]
        reset = [t for t in tasks if "Reset" in t["request"]["text"]][0]
        jaw1 = state(b)["sculpt"]["jawWidthMm"]
        check("approved in the panel -> reset really executed (jaw width 4 -> 0, tool ok)", abs(jaw0 - 4.0) < 0.05 and abs(jaw1) < 0.05 and all(x["ok"] for x in reset["tools"]),
              {"jaw_before": jaw0, "jaw_after": jaw1, "tools": [(x["name"], x["ok"], x.get("code")) for x in reset["tools"]]})
        first = [t for t in tasks if "curly" in t["request"]["text"]][0]
        check("every panel-task tool call succeeded (task records)", all(x["ok"] for x in first["tools"]), [(x["name"], x["ok"], x.get("code")) for x in first["tools"]])
        b.call("studio.capture_screenshot", name="ai_panel_done")
        json.dump({"checks": checks, "pass": all(c["pass"] for c in checks), "planner": "scripted (not an AI)"}, open(os.path.join(OUT, "report.json"), "w"), indent=1)
        print("PASS" if all(c["pass"] for c in checks) else "FAIL", f"{sum(c['pass'] for c in checks)}/{len(checks)}")
    finally:
        if daemon: daemon.terminate()
        try: b.call("session.close")
        except Exception: pass
        p.terminate(); p.wait(30)


if __name__ == "__main__":
    main()
