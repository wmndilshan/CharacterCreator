#!/usr/bin/env python3
"""the photo workflow exactly as a user runs it - Photo Workspace (FB_PHOTO_OBS cache) -> Build head ->
wait until the app adopted the result -> fixed captures (face, 3/4, close-up, both ears).
usage: test_photo_workflow.py <obs_dir> <out_dir> --allow-studio-photo-overwrite

Standalone driver, never collected by pytest. Importing it does nothing. <out_dir> must be a new (or this driver's own)
directory under artifacts/, cache/ or the temp dir (tests/safe_paths.py). The editor's Build writes the shared
artifacts/photo_builds/studio_photo, so the run must be confirmed with --allow-studio-photo-overwrite."""
import argparse, json, os, shutil, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import safe_paths
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def parse_args(argv):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("obs_dir", help="Photo Workspace observation cache to copy in (FB_PHOTO_OBS)")
    ap.add_argument("out_dir", help="output directory (new, or created earlier by this driver)")
    ap.add_argument("--allow-studio-photo-overwrite", action="store_true",
                    help="confirm that the build replaces artifacts/photo_builds/studio_photo")
    return ap.parse_args(argv)


def main(argv=None):
    args = parse_args(sys.argv[1:] if argv is None else argv)
    if not args.allow_studio_photo_overwrite:
        print("refusing: the workflow's Build replaces artifacts/photo_builds/studio_photo; "
              "pass --allow-studio-photo-overwrite to confirm", file=sys.stderr)
        return 2
    if not os.path.isdir(args.obs_dir):
        print(f"refusing: obs_dir {args.obs_dir!r} is not a directory", file=sys.stderr)
        return 2
    OUT = str(safe_paths.reset_output_dir(args.out_dir, "test_photo_workflow"))
    obs = os.path.join(OUT, "obs"); shutil.copytree(args.obs_dir, obs)
    os.environ["FB_PHOTO_OBS"] = obs
    from bridge_inventory import launch
    p, b = launch(OUT); b.s.settimeout(1800)
    try:
        run(b)
    except Exception:
        import traceback; traceback.print_exc()
        return 1
    finally:
        try: b.call("session.close")
        except Exception: pass
        p.kill()
    return 0


def run(b):
    b.call("session.open", client="workflow", lock_input=True)
    b.call("studio.wait_for_idle", timeout_ms=180000)
    b.call("studio.click_control", selector={"label": "Character", "panel": "FBWorkspaces"})
    b.call("studio.click_control", selector={"label": "Open Photo Workspace"}); time.sleep(1.5)
    b.call("studio.click_control", selector={"label": "Build the head from the aligned photos"})
    t0 = time.time(); time.sleep(5)
    while time.time() - t0 < 1500:
        ph = b.call("studio.get_state")["state"].get("photo", {})
        if not ph.get("busy", True):
            break
        time.sleep(5)
    time.sleep(8)
    meta = json.load(open(os.path.join(ROOT, "artifacts/photo_builds/studio_photo/character_meta.json")))
    print("build s", round(time.time() - t0, 1), "vertices", b.call("studio.get_state")["state"].get("photo", {}).get("head_vertices"),
          "ears", (meta.get("real_ears") or {}).get("vertices"), "scan", meta.get("scan_detail"))
    b.call("studio.click_control", selector={"label": "Close Photo Workspace"}); time.sleep(1)
    for name, yaw, dist in (("front", 0.0, 0.62), ("three", 32.0, 0.55), ("close", 18.0, 0.30), ("ear_right", 90.0, 0.42), ("ear_left", -90.0, 0.42)):
        b.call("cmd.camera", view="face"); b.call("cmd.camera", yaw=yaw, dist=dist, pitch=2.0); time.sleep(2.0)
        print(b.call("studio.capture_viewport", name=name)["file"])


if __name__ == "__main__":
    sys.exit(main())
