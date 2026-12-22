"""Numerical execution contract of the photo builder (docs/research/numerical-reproducibility-phase7.md).

One place decides how many threads the native maths libraries use in the photo-to-3D builder and in every child
process it starts (face parsing, profile points, the identity prior):

- ``CC_NUM_THREADS`` (one variable): the thread count; default ``DEFAULT_THREADS``. It is applied to OpenBLAS, OpenMP
  and MKL through their own environment variables, which those libraries read once, when they are loaded. So
  ``configure()`` must run before numpy / scipy / torch / cv2 are imported; it refuses (``NumericsError``) when they
  are already loaded with a different count, because a late setting is silently ignored.
- ``child_env()`` gives the same settings to subprocesses.
- ``report()`` records what was requested and what the loaded libraries actually use (``effective``), for the build
  meta.

Import only the standard library here: this module runs before the numerical libraries are loaded."""
from __future__ import annotations

import os
import platform
import re
import sys

SCHEMA = "cc_numerics_v1"
DEFAULT_THREADS = 2
MAX_THREADS = 64
THREAD_VARS = ("OPENBLAS_NUM_THREADS", "OMP_NUM_THREADS", "MKL_NUM_THREADS")
_NUMERIC_MODULES = ("numpy", "scipy", "torch", "cv2", "onnxruntime")


class NumericsError(RuntimeError):
    pass


def requested_threads(env: dict | None = None) -> int:
    """CC_NUM_THREADS as a validated int (default DEFAULT_THREADS); an invalid value is an error, not a silent default"""
    env = os.environ if env is None else env
    raw = env.get("CC_NUM_THREADS", "")
    if raw.strip() == "":
        return DEFAULT_THREADS
    try:
        n = int(raw.strip())
    except ValueError:
        raise NumericsError(f"CC_NUM_THREADS={raw!r} is not an integer") from None
    if not 1 <= n <= MAX_THREADS:
        raise NumericsError(f"CC_NUM_THREADS={n} outside 1..{MAX_THREADS}")
    return n


def thread_env(n: int) -> dict:
    return {k: str(n) for k in THREAD_VARS}


_STATE = {"configured_before_import": None}


def configure(strict: bool = True) -> int:
    """apply the contract to this process (call before importing numerical libraries); returns the thread count.
    strict (the builder run as a program): refuse when numerical libraries are already loaded with other settings.
    strict=False (the builder imported as a library, e.g. by tests): record that the setting came late instead."""
    n = requested_threads()
    loaded = [m for m in _NUMERIC_MODULES if m in sys.modules]
    late = bool(loaded) and any(os.environ.get(k) != str(n) for k in THREAD_VARS)
    if late and strict:
        raise NumericsError(f"numerics.configure() after {', '.join(loaded)} was imported: the thread setting would "
                            "be ignored; call it first")
    _STATE["configured_before_import"] = not late
    if not late:                 # never change the variables under libraries that already read them: children would
        os.environ.update(thread_env(n))      # then run with settings this process does not have
        os.environ["CC_NUM_THREADS"] = str(n)
    return n


def child_env(base: dict | None = None, **extra) -> dict:
    """environment for a subprocess of the builder: the same thread contract, plus extra variables"""
    env = dict(os.environ if base is None else base)
    n = requested_threads(env)
    env.update(thread_env(n))
    env["CC_NUM_THREADS"] = str(n)
    env.update({k: str(v) for k, v in extra.items()})
    return env


def _openblas_libs() -> list[str]:
    try:
        maps = open("/proc/self/maps").read()
    except OSError:                                   # not Linux: no effective-thread query
        return []
    return sorted(set(re.findall(r"(/\S*libscipy_openblas[^/\s]*\.so[^/\s]*)", maps)))


def effective_threads() -> dict:
    """thread counts the loaded libraries report (None where a library is not loaded or cannot be queried)"""
    import ctypes
    out = {}
    for path in _openblas_libs():
        name = "numpy_openblas" if "openblas64" in os.path.basename(path) else "scipy_openblas"
        try:
            lib = ctypes.CDLL(path)
            sfx = "64_" if name == "numpy_openblas" else ""
            get = getattr(lib, f"scipy_openblas_get_num_threads{sfx}")
            core = getattr(lib, f"scipy_openblas_get_corename{sfx}")
            core.restype = ctypes.c_char_p
            out[name] = {"threads": int(get()), "core": core().decode()}
        except (OSError, AttributeError) as e:
            out[name] = {"threads": None, "error": str(e)[:120]}
    if "torch" in sys.modules:
        t = sys.modules["torch"]
        out["torch"] = {"threads": int(t.get_num_threads()), "interop": int(t.get_num_interop_threads())}
    return out


def report() -> dict:
    """the build meta's `numerics` record: contract, request, effective counts and library versions"""
    vers = {"python": platform.python_version()}
    for m in ("numpy", "scipy", "torch", "cv2", "mediapipe"):
        if m in sys.modules:
            vers[m] = str(getattr(sys.modules[m], "__version__", "?"))
    eff = effective_threads()
    n = requested_threads()
    blas = [v.get("threads") for k, v in eff.items() if k.endswith("openblas")]
    return {"schema": SCHEMA, "requested_threads": n, "effective": eff, "versions": vers,
            "machine": platform.machine(), "configured_before_import": _STATE["configured_before_import"],
            "consistent": bool(blas) and all(t == n for t in blas)}
