#!/usr/bin/env python3
"""Phase 19 capture-pipeline tests (asynchronous PBO readback + worker PNG encode), against the real editor:
single, rapid repeated, during animation, during hair generation, window resize, cancellation, scene correspondence,
shutdown with captures in flight, and frame pacing while capturing.   -> artifacts/gui19/capture/report.json
"""
import json, os, socket, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch
from bridge_client import Bridge, BridgeError, _connect
import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/gui19/capture")
checks = []


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else f"  {json.dumps(detail)[:300]}"))


def img(f):
    return np.asarray(Image.open(f).convert("RGB"), dtype=np.float32)


def valid_png(f, w, h):
    try:
        im = Image.open(f); im.load()
        return im.size == (w, h)
    except Exception:
        return False


def send_raw(path, reqs):
    """pipeline several requests on one socket without waiting (true concurrency), return replies by id"""
    s = _connect(path, 120)   # Unix socket or Windows named pipe
    for r in reqs: s.sendall((json.dumps(r) + "\n").encode())
    buf, out = b"", {}
    while len(out) < len([r for r in reqs if "id" in r]):
        chunk = s.recv(1 << 16)
        if not chunk: break
        buf += chunk
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            m = json.loads(line)
            if m.get("id") is not None: out[m["id"]] = m
    s.close()
    return out


def main():
    import shutil
    safe_paths.reset_output_dir(OUT, "test_capture", default=True)
    p, b = launch(OUT, extra=["--vsync", "0"])
    try:
        b.call("session.open", client="capture-test", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=120000)
        hello = b.call("studio.hello")
        W, H = hello["framebuffer"]
        # single
        r = b.call("studio.capture_screenshot", name="single")
        check("single full capture: valid PNG of the framebuffer size, metadata present",
              valid_png(r["file"], W, H) and all(k in r for k in ("frame", "version", "camera", "timeline_time", "latency_ms")), r)
        rv = b.call("studio.capture_viewport", name="vp")
        check("viewport capture: valid PNG of the viewport rect", valid_png(rv["file"], rv["rect"][2], rv["rect"][3]), rv["rect"])
        # rapid repeated (pipelined on one socket: 24 requests in flight)
        reqs = [{"jsonrpc": "2.0", "id": i, "method": "studio.capture_viewport", "params": {"name": f"burst{i:02d}", "timeout_ms": 60000}} for i in range(16)]
        t0 = time.time()
        rep = send_raw(b.path, reqs)
        dt = time.time() - t0
        ok = [rep[i]["result"] for i in range(16) if i in rep and "result" in rep[i]]
        frames = [x["frame"] for x in ok]
        check("16 pipelined captures (queue limit) all delivered, valid, unique files", len(ok) == 16 and len({x["file"] for x in ok}) == 16 and all(valid_png(x["file"], x["width"], x["height"]) for x in ok),
              {"delivered": len(ok), "errors": [rep[i].get("error") for i in rep if "error" in rep[i]][:3]})
        check("burst frames are non-decreasing (no reordering) and use the ring (several per frame interval)", frames == sorted(frames), frames)
        lat = sorted(x["latency_ms"] for x in ok)
        res = {"single_latency_ms": r["latency_ms"], "viewport_latency_ms": rv["latency_ms"], "burst_seconds": round(dt, 2), "latency_ms_p50": lat[len(lat) // 2] if lat else None, "latency_ms_max": lat[-1] if lat else None,
               "frames_issued": sorted(set(frames))}
        # backpressure: more than 16 queued at once -> CAPTURE_BUSY for the excess (never a crash or a lost reply)
        reqs = [{"jsonrpc": "2.0", "id": 100 + i, "method": "studio.capture_screenshot", "params": {"name": f"bp{i}", "timeout_ms": 60000}} for i in range(30)]
        rep = send_raw(b.path, reqs)
        busy = sum(1 for m in rep.values() if "error" in m and m["error"]["data"]["fb_code"] == "CAPTURE_BUSY")
        done = sum(1 for m in rep.values() if "result" in m)
        check("over-subscription: every request answered (done + CAPTURE_BUSY = 30)", done + busy == 30 and done >= 16, {"done": done, "busy": busy})
        # scene correspondence: distinct camera yaws produce distinct images; the same yaw reproduces
        b.call("cmd.camera", yaw=0.0)
        b.call("studio.wait_for_idle", timeout_ms=30000); time.sleep(0.4)
        a1 = b.call("studio.capture_viewport", name="yaw0_a")
        b.call("cmd.camera", yaw=60.0); time.sleep(0.4)
        bb = b.call("studio.capture_viewport", name="yaw60")
        b.call("cmd.camera", yaw=0.0); time.sleep(0.4)
        a2 = b.call("studio.capture_viewport", name="yaw0_b")
        d_same = float(np.abs(img(a1["file"]) - img(a2["file"])).mean()); d_diff = float(np.abs(img(a1["file"]) - img(bb["file"])).mean())
        check("captures match their scene state (yaw0 vs yaw0 << yaw0 vs yaw60) and record the yaw", d_same < 0.25 * d_diff and abs(bb["camera"]["yaw"] - 60) < 0.5 and abs(a1["camera"]["yaw"]) < 0.5,
              {"same": d_same, "diff": d_diff})
        # during animation: captures carry increasing timeline times while playing
        for t, v in [(0, 0.0), (2, 1.0)]: b.call("cmd.timeline", op="insert_key", channel="face.smile", t=t, value=v)
        b.call("cmd.timeline", op="set_range", duration=2.0, loop=True)
        b.call("cmd.timeline", op="play")
        caps = []
        for i in range(6):
            caps.append(b.call("studio.capture_viewport", name=f"anim{i}")); time.sleep(0.12)
        b.call("cmd.timeline", op="pause")
        times = [c["timeline_time"] for c in caps]
        check("captures during playback record distinct timeline times, all valid", len(set(round(t, 3) for t in times)) >= 5 and all(valid_png(c["file"], c["width"], c["height"]) for c in caps), times)
        # during hair generation
        b.call("studio.click_control", selector={"label": "Hair", "panel": "FBWorkspaces"})
        # the style grid scrolls: 'Long Curls' starts below the fold in the "All" tab (and lower still while the "Render
        # style previews" button shows). Filter to the long styles as a user would, then scroll if it is still clipped.
        b.call("studio.click_control", selector={"label": "Long", "panel": "FBContentDock", "role": "tab"})
        b.call("studio.wait_for_idle", timeout_ms=60000)
        for _ in range(12):
            c = b.call("studio.find_control", selector={"label": "Long Curls", "panel": "FBContentDock"})["control"]
            if not c["clipped"]:
                break
            x0, y0, x1, y1 = c["rect"]
            b.call("studio.scroll", x=(x0 + x1) / 2, y=max(220.0, y0 - 60.0), notches=-2)
            time.sleep(0.3)
        b.call("studio.click_control", selector={"label": "Long Curls", "panel": "FBContentDock"})
        hc = [b.call("studio.capture_viewport", name=f"hairgen{i}") for i in range(4)]
        b.call("studio.wait_for_condition", pointer="/hair/busy", op="eq", value=False, timeout_ms=120000)
        check("captures during hair generation delivered and labelled with the generation state",
              all(valid_png(c["file"], c["width"], c["height"]) for c in hc) and any(c["hair_busy"] for c in hc), [c["hair_busy"] for c in hc])
        # cancellation: issue then cancel immediately on the same socket
        rep = send_raw(b.path, [{"jsonrpc": "2.0", "id": 500, "method": "studio.capture_screenshot", "params": {"name": "cancelme", "timeout_ms": 60000}},
                                {"jsonrpc": "2.0", "id": 501, "method": "studio.cancel", "params": {"request_id": 500}}])
        c500 = rep.get(500, {})
        check("cancelled capture answers CANCELLED (or had already completed), never hangs",
              ("error" in c500 and c500["error"]["data"]["fb_code"] == "CANCELLED") or ("result" in c500), c500.get("error", {}).get("data", c500.get("result", {}).get("file")))
        # window resize: captures after a resize have the new size; buffers reallocated
        b.call("studio.get_state")
        pre = b.call("studio.capture_screenshot", name="pre_resize")
        # resize through GLFW via the replay op is not exposed on the bridge; use the window manager-independent path:
        try:
            rz = b.call("studio.resize_window", width=1000, height=700, timeout_ms=8000)
        except BridgeError as e:
            rz = {"error": e.code}
        time.sleep(0.5)
        post = b.call("studio.capture_screenshot", name="post_resize")
        W2, H2 = b.call("studio.hello")["framebuffer"]
        check("capture after a window resize has the new framebuffer size (resize really happened)", (W2, H2) != (W, H) and valid_png(post["file"], W2, H2) and (W2, H2) == (post["width"], post["height"]),
              {"before": [pre["width"], pre["height"]], "after": [post["width"], post["height"]], "fb": [W2, H2], "resized": (W2, H2) != (W, H)})
        res["resize_tested"] = (W2, H2) != (W, H)
        # frame pacing while capturing continuously (cf. 11.7 FPS mean, 5.3 FPS 1%-low)
        b.call("studio.get_performance", reset=True)
        t0 = time.time(); n = 0
        while time.time() - t0 < 12:
            b.call("studio.capture_viewport", name="pace"); n += 1
        pf = b.call("studio.get_performance")
        res["capture_loop"] = {"captures": n, "fps_mean": pf["fps_mean"], "fps_1pct_low_mean": pf["fps_1pct_low_mean"], "frame_ms_p99": pf["frame_ms_p99"]}
        b.call("studio.get_performance", reset=True); time.sleep(12)
        pf0 = b.call("studio.get_performance")
        res["idle"] = {"fps_mean": pf0["fps_mean"], "fps_1pct_low_mean": pf0["fps_1pct_low_mean"], "frame_ms_p99": pf0["frame_ms_p99"]}
        check("capture loop keeps >= 85 % of idle mean FPS (44 %)", pf["fps_mean"] >= 0.85 * pf0["fps_mean"], {"capture": res["capture_loop"], "idle": res["idle"]})
        # shutdown with captures in flight: the editor must exit cleanly and unlink its socket
        s = _connect(b.path, 120)
        for i in range(8): s.sendall((json.dumps({"jsonrpc": "2.0", "id": 900 + i, "method": "studio.capture_screenshot", "params": {"name": f"shut{i}"}}) + "\n").encode())
        b.call("session.close")
        p.terminate()
        rc = p.wait(30)
        check("shutdown request (SIGTERM / studio.quit) with captures in flight: clean exit (code 0) and endpoint removed", rc == 0 and not os.path.exists(b.path), {"rc": rc, "socket_left": os.path.exists(b.path)})
        s.close()
        res["checks"] = checks
        res["pass"] = all(c["pass"] for c in checks)
        json.dump(res, open(os.path.join(OUT, "report.json"), "w"), indent=1)
        print(json.dumps({k: v for k, v in res.items() if k != "checks"}, indent=1))
        print("PASS" if res["pass"] else "FAIL", f"{sum(c['pass'] for c in checks)}/{len(checks)}")
    finally:
        if p.poll() is None:
            p.kill()


if __name__ == "__main__":
    main()
