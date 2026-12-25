"""The shaved skin of a photo head (pipeline/photo_beard.py) on a painted atlas."""
import sys
from pathlib import Path

import cv2
import numpy as np
import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "pipeline"))
pb = pytest.importorskip("photo_beard")

HEAD = ROOT / "assets/heads/neutral_studio_head.obj"
SKIN = np.float32([120, 150, 200])                  # BGR


def atlas(tmp_path, beard):
    if not HEAD.exists():
        pytest.skip("local head asset missing")
    (tmp_path / "head.obj").symlink_to(HEAD)
    n = 1024
    rng = np.random.default_rng(1)
    im = SKIN + cv2.GaussianBlur(rng.normal(0, 1, (n, n)).astype(np.float32), (0, 0), 1.0)[..., None] * 8
    y, x = np.mgrid[0:n, 0:n] / n
    hair = (np.hypot((x - 0.5) / 0.27, (y - 0.60) / 0.21) < 1) & (np.hypot((x - 0.5) / 0.17, (y - 0.60) / 0.12) > 1) & (y > 0.6)
    if beard:
        im[hair] = 35 + rng.normal(0, 6, (hair.sum(), 1))
    im = im.clip(0, 255).astype(np.uint8)
    cv2.imwrite(str(tmp_path / "skin.png"), im)
    return im, hair, y


def test_a_beard_becomes_skin_and_the_upper_face_stays(tmp_path):
    im, hair, y = atlas(tmp_path, True)
    assert pb.shaven(tmp_path) > 0.03
    out = cv2.imread(str(tmp_path / "skin_shaven.png")).astype(np.float32)
    zone = pb.region_masks(tmp_path / "head.obj", 1024)[0] > 0
    assert np.abs(out[hair & zone].mean(0) - SKIN).max() < 12
    assert np.abs(out - im)[y < 0.45].max() <= 1


def test_the_strand_map_follows_the_photographed_beard(tmp_path):
    _, hair, y = atlas(tmp_path, True)
    pb.shaven(tmp_path)
    assert pb.coverage(tmp_path) > 0
    cov = cv2.imread(str(tmp_path / "beard_coverage.png"), cv2.IMREAD_GRAYSCALE) / 255.0
    zone = pb.region_masks(tmp_path / "head.obj", 1024)[0] > 0
    core = cv2.erode((hair & zone).astype(np.uint8), np.ones((25, 25), np.uint8)) > 0
    away = cv2.dilate(hair.astype(np.uint8), np.ones((41, 41), np.uint8)) == 0
    assert cov[core].mean() > 0.5
    assert cov[away].max() < 0.05


def test_a_beardless_skin_gets_no_second_texture(tmp_path):
    atlas(tmp_path, False)
    assert pb.shaven(tmp_path) == 0
    assert not (tmp_path / "skin_shaven.png").exists()


def test_the_unseen_patch_under_the_chin_is_continued(tmp_path):
    im, _, _ = atlas(tmp_path, False)
    prov = np.zeros((1024, 1024, 3), np.uint8)
    prov[..., 2] = 255
    prov[740:800, 430:590] = (255, 0, 0)
    im[740:800, 430:590] = 40
    cv2.imwrite(str(tmp_path / "skin.png"), im)
    cv2.imwrite(str(tmp_path / "skin_provenance.png"), prov)
    assert pb.mend(tmp_path) > 0
    out = cv2.imread(str(tmp_path / "skin.png")).astype(np.float32)
    assert np.abs(out[745:795, 440:580].mean((0, 1)) - SKIN).max() < 12
