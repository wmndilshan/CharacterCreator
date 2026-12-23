"""Independent profile-routing switches (phase 10, research, opt-in; docs/research/profile-objective-phase10.md).

In the default builder one fact, "a side profile was supplied", drives several unrelated decisions:
- Stage 2 adds the profile depth ratios (nose / chin depth over face height, side_ratios) to the front fit;
- Stage 2a (the parsed front outline) is skipped, because profile_gate.py found it harmful on profile builds, while a
  build whose profiles were all rejected runs it (it then has the alignment folder's front parse);
- Stage 2b fits the profile points and silhouette;
- the legacy MediaPipe depth hint nudges beta[4] when no depth ratio exists;
- the front-only cheek-width fallback runs only when no side photo and no alignment folder exist.
Phase 10 measures each decision separately. Every switch defaults to the current behaviour, so a build without these
variables is byte-identical to one before this module existed (tests/test_profile_routing.py).

    CC_ROUTE_OUTLINE        auto (default) | on | off   front outline stages: 2a and the cheek-width fallback.
                            auto = current rules; on = run 2a whenever a front parse exists (even with profiles);
                            off = neither 2a nor the cheek-width fallback runs.
    CC_ROUTE_PROFILE_FIT    on (default) | off          off: side cameras are initialised (identity fixed) but the
                            joint 2b solve does not run; the identity entering 2b is kept.
    CC_ROUTE_SIDE_RATIOS    on (default) | off          off: Stage 2 gets no profile depth-ratio terms.
    CC_ROUTE_LEGACY_HINT    auto (default) | off        off: the legacy MediaPipe left-profile depth hint never runs.
    CC_ROUTE_FORCE_REJECT   off (default) | on          on: every supplied profile is treated as rejected by the
                            observation step (the phase-9 rejection fallback, without depending on a validator).
Nothing here reads a camera, a scan or any ground truth.
"""
from __future__ import annotations

import os
from types import SimpleNamespace

import numpy as np

SCHEMA = "cc_profile_routing_v1"


def _choice(name: str, default: str, allowed: tuple) -> str:
    v = os.environ.get(name, default).strip().lower() or default
    v = {"1": "on", "true": "on", "yes": "on", "0": "off", "false": "off", "no": "off"}.get(v, v)
    if v not in allowed:
        raise ValueError(f"{name}={v!r}: use one of {', '.join(allowed)}")
    return v


OUTLINE = _choice("CC_ROUTE_OUTLINE", "auto", ("auto", "on", "off"))
PROFILE_FIT = _choice("CC_ROUTE_PROFILE_FIT", "on", ("on", "off")) == "on"
SIDE_RATIOS = _choice("CC_ROUTE_SIDE_RATIOS", "on", ("on", "off")) == "on"
LEGACY_HINT = _choice("CC_ROUTE_LEGACY_HINT", "auto", ("auto", "off")) == "auto"
FORCE_REJECT = _choice("CC_ROUTE_FORCE_REJECT", "off", ("on", "off")) == "on"


def is_default() -> bool:
    return OUTLINE == "auto" and PROFILE_FIT and SIDE_RATIOS and LEGACY_HINT and not FORCE_REJECT


def outline_skip_reason(default_skip: bool, default_reason: str, outline: str | None = None) -> str:
    """'' when Stage 2a may run, else why it is skipped. default_skip / default_reason: the current rule's decision"""
    outline = OUTLINE if outline is None else outline
    if outline == "off":
        return "front outline off (CC_ROUTE_OUTLINE)"
    if outline == "on":
        return ""
    return default_reason if default_skip else ""


def cheek_fallback_allowed(outline: str | None = None) -> bool:
    return (OUTLINE if outline is None else outline) != "off"


def forced_rejection(observation_schema: str) -> dict:
    """an observation record (profile_observations.summary reads it) for a profile rejected by CC_ROUTE_FORCE_REJECT"""
    return {"schema": observation_schema, "mode": "forced", "accept": False, "points": {},
            "reason": "profile rejected by CC_ROUTE_FORCE_REJECT (research routing)"}


def unsolved(x0) -> SimpleNamespace:
    """the stand-in for the Stage 2b solution when CC_ROUTE_PROFILE_FIT=off: the start point, nothing fitted"""
    return SimpleNamespace(x=np.array(x0, dtype=np.float64), status=0, nfev=0, cost=float("nan"),
                           message="profile fit disabled (CC_ROUTE_PROFILE_FIT=off)")


def provenance() -> dict:
    return {"schema": SCHEMA, "default": is_default(), "outline": OUTLINE, "profile_fit": PROFILE_FIT,
            "side_ratios": SIDE_RATIOS, "legacy_hint": LEGACY_HINT, "force_reject": FORCE_REJECT}
