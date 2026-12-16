#!/usr/bin/env python3
"""Seven-subject comparison sheet: photo | previous phase render | this phase render, front and side.

    comparison_sheet.py <fit_dir> <out.jpg> S1 S2 ...

Previous-phase renders are the subject_build_test captures (artifacts/<subject>/test/front.png, left_profile.png);
this phase's are the appearance fit's final captures (<fit_dir>/<S#>/<S#>_final.png, <S#>_final_hs.png). Front tiles are
cropped around the detected face so different framings compare at the same scale. Local only (private photos).
"""
import sys
from pathlib import Path

import cv2
import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent))
from editor_session import subject_dir  # noqa: E402
import appearance_eval as ae  # noqa: E402

T = 360


def face_tile(img):
    if img is None:
        return np.full((T, T, 3), 40, np.uint8)
    P = ae.landmarks(img)
    if P is None:
        return cv2.resize(img, (T, T))
    lo, hi = P[:, :2].min(0), P[:, :2].max(0)
    c, s = (lo + hi) / 2, max(hi - lo) * 1.55
    x0, y0 = int(c[0] - s / 2), int(c[1] - s * 0.58)
    # constant background fill (top-right corner colour): edge replication smeared the neck into streaks below the chin
    bg = [int(c) for c in img[2, img.shape[1] - 3]]
    pad = cv2.copyMakeBorder(img, 3000, 3000, 3000, 3000, cv2.BORDER_CONSTANT, value=bg)
    return cv2.resize(pad[y0 + 3000:y0 + 3000 + int(s), x0 + 3000:x0 + 3000 + int(s)], (T, T))


def side_tile(img):
    if img is None:
        return np.full((T, T, 3), 40, np.uint8)
    h, w = img.shape[:2]
    s = min(h, w)
    sq = img[(h - s) // 2:(h - s) // 2 + s, (w - s) // 2:(w - s) // 2 + s]
    return cv2.resize(sq, (T, T))


def label(t, text):
    t = t.copy()
    cv2.rectangle(t, (0, 0), (T, 24), (0, 0, 0), -1)
    cv2.putText(t, text, (6, 17), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (255, 255, 255), 1, cv2.LINE_AA)
    return t


def main():
    fit, out, sids = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3:]
    rows = []
    for sid in sids:
        sd = subject_dir(sid)
        rd = lambda p: cv2.imread(str(p)) if Path(p).exists() else None
        tiles = [label(face_tile(rd(sd / "front.png")), f"{sid} photo"),
                 label(face_tile(rd(sd / "test" / "front.png")), "previous phase"),
                 label(face_tile(rd(fit / sid / f"{sid}_final.png")), "this phase"),
                 label(side_tile(rd(sd / "side_a.png")), "photo side"),
                 label(side_tile(rd(sd / "test" / "left_profile.png")), "previous side"),
                 label(side_tile(rd(fit / sid / f"{sid}_final_hs.png")), "this phase side")]
        rows.append(np.hstack(tiles))
        cv2.imwrite(str(out.with_name(out.stem + f"_{sid}.jpg")), rows[-1], [cv2.IMWRITE_JPEG_QUALITY, 90])
    cv2.imwrite(str(out), np.vstack(rows), [cv2.IMWRITE_JPEG_QUALITY, 88])
    return 0


if __name__ == "__main__":
    sys.exit(main())
