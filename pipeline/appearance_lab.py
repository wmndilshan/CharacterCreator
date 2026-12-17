"""Exact colour conversions shared by the photo pipeline and the appearance evaluator.

sRGB per IEC 61966-2-1 (piecewise decode/encode), linear sRGB primaries to CIE XYZ (D65), CIE 1976 L*a*b*.
OpenCV's 8-bit Lab rescales and rounds; the evaluator needs float Lab to report fractions of a dE.
"""
import numpy as np

_M = np.array([[0.4124564, 0.3575761, 0.1804375], [0.2126729, 0.7151522, 0.0721750], [0.0193339, 0.1191920, 0.9503041]])
_MI = np.linalg.inv(_M)
_WHITE = np.array([0.95047, 1.0, 1.08883])
_E = (6 / 29) ** 3


def srgb_u8_to_linear(u8):
    v = np.asarray(u8, np.float64) / 255.0
    return np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4)


def linear_to_srgb_u8(lin):
    c = np.clip(np.asarray(lin, np.float64), 0.0, 1.0)
    v = np.where(c <= 0.0031308, c * 12.92, 1.055 * np.power(c, 1 / 2.4) - 0.055)
    return np.clip(np.round(v * 255.0), 0, 255).astype(np.uint8)


def linear_to_lab(rgb):
    xyz = np.asarray(rgb, np.float64) @ _M.T / _WHITE
    f = np.where(xyz > _E, np.cbrt(np.maximum(xyz, 0)), xyz / (3 * (6 / 29) ** 2) + 4 / 29)
    return np.stack([116 * f[..., 1] - 16, 500 * (f[..., 0] - f[..., 1]), 200 * (f[..., 1] - f[..., 2])], -1)


def lab_to_linear(lab):
    lab = np.asarray(lab, np.float64)
    fy = (lab[..., 0] + 16) / 116
    fx, fz = fy + lab[..., 1] / 500, fy - lab[..., 2] / 200
    inv = lambda t: np.where(t > 6 / 29, t ** 3, 3 * (6 / 29) ** 2 * (t - 4 / 29))
    xyz = np.stack([inv(fx), inv(fy), inv(fz)], -1) * _WHITE
    return xyz @ _MI.T


def srgb_u8_to_lab(rgb_u8):
    return linear_to_lab(srgb_u8_to_linear(rgb_u8)).astype(np.float32)
