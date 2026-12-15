#!/usr/bin/env python3
"""Editor GPU benchmark: drives the real editor through the AI bridge and records frame timing per scenario.

Every scenario resets the editor's frame-time window (studio.get_performance reset=true), lets it run for
--seconds, then reads mean FPS, frame-time percentiles and 1 % lows from the editor's own counters. The GPU that
actually rendered (studio.gpu) and the machine state are stored with the results, so a number can never be
separated from the hardware it was measured on.

usage: gpu_bench.py [--vsync 0|1|both] [--seconds 10] [--out artifacts/perf] [--head girl] [--hair ponytail_low]
                    [--require-gpu NVIDIA] [--skip head_only,...]
"""
import argparse
import datetime
import json
import os
import platform
import statistics
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tests"))
import cc_testenv  # noqa: E402
from bridge_client import wait_for_socket  # noqa: E402

HEADS = {"girl": "heads/girl_ohp_head.obj", "face5": "heads/face5_ohp_head.obj"}
PERF_KEYS = ("frames_sampled", "fps_mean", "fps_1pct_low", "fps_1pct_low_mean", "frame_ms_mean", "frame_ms_p50",
             "frame_ms_p99", "frame_ms_max", "frames_over_100ms", "ui_ms", "draw_ms", "sim_ms")


def power_state():
    """AC line / battery state (Windows); a laptop on battery may clock the GPU down."""
    if os.name != "nt":
        return None
    import ctypes

    class SPS(ctypes.Structure):
        _fields_ = [("ACLineStatus", ctypes.c_ubyte), ("BatteryFlag", ctypes.c_ubyte), ("BatteryLifePercent", ctypes.c_ubyte),
                    ("SystemStatusFlag", ctypes.c_ubyte), ("BatteryLifeTime", ctypes.c_ulong), ("BatteryFullLifeTime", ctypes.c_ulong)]
    s = SPS()
    if not ctypes.windll.kernel32.GetSystemPowerStatus(ctypes.byref(s)):
        return None
    return {"ac_power": {0: False, 1: True}.get(s.ACLineStatus), "battery_percent": None if s.BatteryLifePercent == 255 else s.BatteryLifePercent}


class Session:
    def __init__(self, args, vsync, body, out_dir, tag):
        exe = cc_testenv.editor_bin()
        argv = [exe, "--obj", cc_testenv.asset(HEADS[args.head]), "--fbh-style", args.hair, "--vsync", str(vsync),
                "--bridge", "--bridge-out", os.path.join(out_dir, tag)]
        if body:
            argv += ["--body", "--body-cam", "0"]
        if args.require_gpu:
            argv += ["--require-gpu", args.require_gpu]
        os.makedirs(os.path.join(out_dir, tag), exist_ok=True)
        self.log = open(os.path.join(out_dir, tag, "editor.log"), "w")
        self.p = cc_testenv.popen_editor(argv, stdout=self.log, stderr=subprocess.STDOUT)
        self.b = wait_for_socket(timeout=300, pid=self.p.pid)
        self.p.endpoint = self.b.path
        self.b.call("studio.wait_for_idle", timeout_ms=300000)

    def call(self, method, **kw):
        return self.b.call(method, **kw)

    def apply(self, op, **args):
        return self.b.call("cmd.apply", op=op, args=args)

    def measure(self, seconds):
        self.call("studio.get_performance", reset=True)
        time.sleep(seconds)
        perf = self.call("studio.get_performance")
        out = {k: perf.get(k) for k in PERF_KEYS}
        if "cpu" in perf:   # CPU frame stages (cc::perf), same window
            out["cpu"] = perf["cpu"]
        return out

    def close(self):
        self.p.terminate()
        try:
            rc = self.p.wait(90)
        except subprocess.TimeoutExpired:
            self.p.kill()
            rc = "killed"
        self.log.close()
        return rc


def timed(fn):
    t0 = time.perf_counter()
    r = fn()
    return (time.perf_counter() - t0) * 1000.0, r


def run_body_session(args, vsync, out_dir, results):
    s = Session(args, vsync, True, out_dir, f"body_vsync{vsync}")
    try:
        gpu = s.call("studio.gpu")
        results["gpu"] = gpu.get("gpu", gpu)
        sc = results.setdefault("scenarios", {})
        cat = s.call("cmd.catalog")
        sk = lambda name: name in args.skip  # noqa: E731

        if not sk("body_cloth"):
            sc[f"body_cloth_vsync{vsync}"] = {"what": "full body, default outfit (tee + jeans + shoes), cloth simulation on",
                                               **s.measure(args.seconds)}
        if not sk("body_static"):
            s.apply("cloth.dynamics", on=False)
            time.sleep(1.0)
            sc[f"body_static_vsync{vsync}"] = {"what": "full body, default outfit, cloth simulation off", **s.measure(args.seconds)}
            s.apply("cloth.dynamics", on=True)
            s.apply("body.cloth.action", action="reset")
        if not sk("body_animation"):
            motions = cat.get("body", {}).get("motions") or []
            if motions:
                s.apply("body.motion", name=motions[0], play=True)
                time.sleep(1.0)
                sc[f"body_animation_vsync{vsync}"] = {"what": f"full body, cloth on, motion '{motions[0]}' playing", **s.measure(args.seconds)}
                s.apply("body.motion", name=motions[0], play=False)
            else:
                sc[f"body_animation_vsync{vsync}"] = {"status": "BLOCKED", "why": "no body motions in cmd.catalog"}
        if not sk("ai_panel"):
            s.call("studio.click_control", label="AI Assistant")
            time.sleep(1.0)
            sc[f"ai_panel_vsync{vsync}"] = {"what": "full body, cloth on, AI Assistant panel open (assistant not started)", **s.measure(args.seconds)}
            s.call("studio.click_control", label="AI Assistant")
        if vsync == 0 and not sk("hair_switch"):
            styles = [h if isinstance(h, str) else h.get("id") or h.get("label") for h in cat.get("hair_styles", [])]
            styles = [x for x in styles if x and x != args.hair][:3] + [args.hair]
            times = []
            for st in styles:
                ms, _ = timed(lambda: (s.apply("hair.style", style=st), s.call("studio.wait_for_idle", timeout_ms=300000)))
                times.append({"style": st, "ms_to_idle": round(ms, 1)})
            sc["hairstyle_switch"] = {"what": "hair.style -> studio.wait_for_idle (regenerate + upload), full body scene",
                                      "switches": times, "ms_median": round(statistics.median(t["ms_to_idle"] for t in times), 1)}
        if vsync == 0 and not sk("capture"):
            lat = []
            for i in range(6):
                ms, r = timed(lambda: s.call("studio.capture_viewport", name=f"bench_{i}"))
                lat.append(round(ms, 1))
            sc["capture_viewport_latency"] = {"what": "studio.capture_viewport round trip incl. PNG write, full body scene",
                                              "ms": lat, "ms_median": round(statistics.median(lat), 1), "ms_max": max(lat)}
    finally:
        results.setdefault("exit_codes", {})[f"body_vsync{vsync}"] = s.close()


def run_head_session(args, vsync, out_dir, results):
    s = Session(args, vsync, False, out_dir, f"head_vsync{vsync}")
    try:
        results.setdefault("scenarios", {})[f"head_only_vsync{vsync}"] = {"what": "head + hair only (no body)", **s.measure(args.seconds)}
    finally:
        results.setdefault("exit_codes", {})[f"head_vsync{vsync}"] = s.close()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--vsync", default="both", choices=["0", "1", "both"])
    ap.add_argument("--seconds", type=float, default=10.0)
    ap.add_argument("--out", default=os.path.join(ROOT, "artifacts", "perf"))
    ap.add_argument("--head", default="girl", choices=sorted(HEADS))
    ap.add_argument("--hair", default="ponytail_low")
    ap.add_argument("--require-gpu", default="")
    ap.add_argument("--skip", default="", help="comma list: head_only,body_cloth,body_static,body_animation,ai_panel,hair_switch,capture")
    args = ap.parse_args()
    args.skip = set(x for x in args.skip.split(",") if x)

    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    out_dir = os.path.join(args.out, stamp)
    os.makedirs(out_dir, exist_ok=True)
    results = {"timestamp": stamp, "host": {"os": platform.platform(), "cpu_count": os.cpu_count(), "power": power_state()},
               "editor": cc_testenv.editor_bin(), "head": args.head, "hair": args.hair, "seconds_per_scenario": args.seconds}
    for v in ([0, 1] if args.vsync == "both" else [int(args.vsync)]):
        if "head_only" not in args.skip:
            run_head_session(args, v, out_dir, results)
        run_body_session(args, v, out_dir, results)
    path = os.path.join(out_dir, "gpu_bench.json")
    with open(path, "w") as f:
        json.dump(results, f, indent=1)
    gpu = results.get("gpu") or {}
    print(f"GPU: {gpu.get('renderer')} | {gpu.get('version')}")
    for name, r in results.get("scenarios", {}).items():
        if "fps_mean" in r:
            print(f"{name:<28} mean {r['fps_mean']:7.1f} fps   1% low {r['fps_1pct_low_mean']:6.1f} fps   "
                  f"p50 {r['frame_ms_p50']:6.2f} ms   p99 {r['frame_ms_p99']:6.2f} ms   frames {r['frames_sampled']}")
        elif "ms_median" in r:
            print(f"{name:<28} median {r['ms_median']} ms")
        else:
            print(f"{name:<28} {r}")
    print("results:", path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
