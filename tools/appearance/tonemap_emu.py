"""Offline emulation of the character shaders' colour chain (lighting rig L0 -> ACES -> encode) for calibration."""
import numpy as np, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from appearance_eval import linear_to_lab, lab_to_linear, lch, de2000

def dirf(az, el):
    az, el = np.radians(az), np.radians(el)
    return np.array([np.cos(el) * np.sin(az), np.sin(el), np.cos(el) * np.cos(az)])

RIG = {  # applyLightingPreset values (main.cpp)
    "L0": dict(kaz=32, kel=28, ki=2.65, fi=0.85, ri=1.15, amb=0.34, kt=(1, .96, .92), ft=(.76, .84, .98)),
    "L1": dict(kaz=0, kel=15, ki=2.20, fi=1.25, ri=0.75, amb=0.44, kt=(.98, .97, .96), ft=(.76, .84, .98)),
    "L2": dict(kaz=-68, kel=22, ki=3.10, fi=0.45, ri=1.20, amb=0.24, kt=(1, .96, .92), ft=(.76, .84, .98)),
    "L4": dict(kaz=28, kel=25, ki=2.70, fi=0.80, ri=1.00, amb=0.32, kt=(1.08, .84, .64), ft=(.92, .80, .68)),
}

def irradiance(rig, N=np.array([0, 0, 1.0])):
    r = RIG[rig]
    kd, fd, rd = dirf(r["kaz"], r["kel"]), dirf(-r["kaz"] - 35, 10), dirf(160, 24)
    E = np.zeros(3)
    E += np.array(r["kt"]) * r["ki"] * max(N @ kd, 0)
    E += np.array(r["ft"]) * r["fi"] * max(N @ fd, 0)
    E += np.array([.95, .97, 1.0]) * r["ri"] * max(N @ rd, 0)
    hemi = 0.5 * N[1] + 0.5
    amb = (np.array([.18, .16, .16]) * (1 - hemi) + np.array([.32, .34, .38]) * hemi) * r["amb"]
    return E / np.pi + amb

aces = lambda x: np.clip((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0, 1)
enc = lambda c: np.where(c <= 0.0031308, c * 12.92, 1.055 * np.power(np.clip(c, 0, 1), 1 / 2.4) - 0.055)
dec = lambda v: np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4)

def tm_legacy(x): return aces(x)
def tm_maxrgb(x):
    m = max(np.max(x), 1e-6); return x * aces(m) / m
def tm_lum(x):
    Y = max(x @ np.array([.2126, .7152, .0722]), 1e-6); o = x * aces(Y) / Y
    return np.clip(o, 0, 1)

def display_lab(lin_scene, tm, legacy_pow=True):
    t = tm(lin_scene)
    v = np.power(np.clip(t, 0, 1), 1 / 2.2) if legacy_pow else enc(t)
    return linear_to_lab(dec(v))
