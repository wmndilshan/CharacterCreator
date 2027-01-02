"""Drive one native editor session through the typed bridge: launch, build a subject from its local photos, apply
typed ops, set a verified camera, capture. Shared by the appearance calibration, evaluation and fitting tools.
Photos stay local; the editor reads them from disk."""
import json, os, shutil, subprocess, sys, time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests"))
sys.path.insert(0, str(ROOT / "tools"))
import cc_testenv  # noqa: E402
from render_matrix import wait_for_socket  # noqa: E402

SUBJECTS = {   # local subject folders (git-ignored) and the gender used for the build
    "S1": ("photo_man", "male"), "S2": ("photo_woman", "female"), "S3": ("photo_woman2", "female"),
    "S4": ("photo_woman3", "female"), "S5": ("photo_woman4", "female"), "S6": ("photo_man2", "male"),
    "S7": ("photo_man3", "male"),
}


def subject_dir(sid):
    return ROOT / "artifacts" / SUBJECTS[sid][0]


class Editor:
    def __init__(self, out_dir, extra_args=()):
        self.out = Path(out_dir)
        self.out.mkdir(parents=True, exist_ok=True)
        self.p = cc_testenv.popen_editor([cc_testenv.editor_bin(), "--bridge", "--bridge-out", str(self.out), *extra_args],
                                         cwd=str(ROOT), stdout=open(self.out / "app.log", "w"), stderr=subprocess.STDOUT)
        self.b = wait_for_socket(pid=self.p.pid, timeout=300)
        self.b.s.settimeout(900)
        self.b.call("session.open", client="appearance", lock_input=False)
        self.b.call("studio.wait_for_idle", timeout_ms=300000)
        self._restore()

    def call(self, method, **kw):
        return self.b.call(method, **kw)

    def apply(self, op, **args):
        return self.b.call("cmd.apply", op=op, args=args, timeout_ms=120000)

    def state(self):
        return self.b.call("studio.get_state")["state"]

    def build(self, sid=None, sdir=None, gender=None, timeout=1500, back=False):
        sdir = Path(sdir) if sdir else subject_dir(sid)
        gender = gender or (SUBJECTS[sid][1] if sid else "auto")
        t0 = time.time()
        # back: also pass back.png (it shows a bun / tail the profiles crop); off keeps the benchmarks' inputs
        back = {"back": str(sdir / "back.png")} if back and (sdir / "back.png").exists() else {}
        self.b.call("photo.build", front=str(sdir / "front.png"), left=str(sdir / "side_a.png"),
                    right=str(sdir / "side_b.png"), gender=gender, timeout_ms=60000, **back)
        s = {}
        while time.time() - t0 < timeout:
            time.sleep(6)
            s = self.b.call("photo.status")
            if not s.get("busy") and s.get("completed"):
                break
        self.b.call("studio.wait_for_idle", timeout_ms=300000)
        # adoption (head swap, groom regeneration, camera reset to the 3/4 build view) lands a few frames after
        # photo.status reports completion: let it finish so the caller's camera is not overridden
        time.sleep(10)
        self.b.call("studio.wait_for_idle", timeout_ms=300000)
        s["seconds"] = round(time.time() - t0, 1)
        return s

    def camera(self, yaw=0.0, pitch=0.0, dist=0.7, fov=34.0, target=None, dy=0.02, settle=4.0):
        if target is None:
            T = self.b.call("cmd.camera", view="face")["camera"]["target"]
            target = [T[0], T[1] + dy, T[2]]
        for _ in range(5):
            self.b.call("cmd.camera", yaw=yaw, pitch=pitch, dist=dist, target=target, fov=fov)
            time.sleep(settle)
            cy = self.state().get("camera", {}).get("yaw", yaw)
            if abs(((cy - yaw) + 180.0) % 360.0 - 180.0) < 2.0:
                break
        return target

    def capture(self, name, dest=None, tries=4):
        """Capture the viewport. A minimised window renders a 1x1 framebuffer: restore it and retry, and refuse to
        return a degenerate image (a measurement on it would be silently meaningless)."""
        import time
        from PIL import Image
        f = None
        for k in range(tries):
            self._restore()
            if k:
                time.sleep(0.8)
            f = self.b.call("studio.capture_viewport", name=name)["file"]
            with Image.open(f) as im:
                if im.width >= 64 and im.height >= 64:
                    break
        else:
            raise RuntimeError(f"capture {name}: viewport stayed degenerate (window minimised?)")
        if dest:
            Path(dest).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(f, dest)
            return str(dest)
        return f

    def _restore(self):
        try:
            import ctypes
            from ctypes import wintypes
            found = []

            def cb(h, _):
                pp = wintypes.DWORD()
                ctypes.windll.user32.GetWindowThreadProcessId(h, ctypes.byref(pp))
                if pp.value == self.p.pid and ctypes.windll.user32.IsWindowVisible(h):
                    found.append(h)
                return True
            ctypes.windll.user32.EnumWindows(ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)(cb), 0)
            for h in found:
                ctypes.windll.user32.ShowWindow(h, 9)
        except Exception:
            pass

    def close(self):
        try:
            self.b.call("session.close")
            self.b.call("studio.quit")
        except Exception:
            pass
        try:
            self.p.wait(timeout=30)
        except Exception:
            self.p.kill()
