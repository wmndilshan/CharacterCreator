# Phase 3: pose-aware photo observations and routing

Branch `feature/deca-guided-face-detail`, on top of e49f118 (MICA prior + yaw-scaled prior weight). Research
prototype; the measurements below come from the local research bench (`recon_research/`, not in git). Private photos
were used only locally and are not reproduced here.

**Verdict: SAFE_PROFILE_REJECTION_VERIFIED.** The builder now classifies every input photo by pose and refuses a side
profile given as the front photo, naming the slot it belongs in. It also leaves non-profile photos out of the side
slots. That fixes a measured multi-view defect (+0.36 / +0.89 mm). Accepted photos build bit-identical heads.

This is routing and rejection, not profile reconstruction: a profile still contributes only through the existing
side-view silhouette fit. One limitation of the real-photo evidence: the 20 real profiles come from 10 photo sheets of
very few people. The native editor refuses the same input through its own build path, shows the
builder's reason and keeps the current character (section I).

## A. Failure reproduced

Before this change (`CC_VIEW_ROUTING=off`, identical to e49f118), a profile passed as `--front` was fitted as a
front photo whenever MediaPipe returned landmarks. It returned them on 12 of the 20 real profile crops, hallucinating
the far half of the face, and on rendered views up to about 75°.

- 4 real left profiles built with `ok: true`.
- They landed **1.07–1.58 mm** (face region, similarity-aligned) from the same person's front build.
- Front builds of the 10 sheets differ from each other by a median of 0.39 mm (max 0.60).
- The fit logged rigid yaw −67° to −73° and simply raised the prior weight (×4.4–4.7).

Nothing in the meta marked these heads as suspect. Where MediaPipe found no face, the build failed with a generic
"No human face detected", even though SCRFD found the face in every case.

## B. Observation inventory

Fixtures:

- **Pose sweep** (`pose_render.py`, new directory `bench/pose/`): the 7 ground-truth scans at yaw 0, ±15, ±25, ±35,
  ±45, ±60, ±75, ±90 and pitch ±15 (19 poses, 512 px, 133 images).
- **Real photos** (`bench/face5/`, private): 40 crops from 10 sheets, namely 10 fronts, 10 right profiles,
  10 left profiles and 10 backs of the head.

True pose for the renders is the camera yaw plus each scan's own head yaw. The head yaw comes from a similarity
Procrustes of the FLAME mean-face landmarks onto the scan's 3D anatomical landmarks. The Washington busts are
turned +21° and −18° on their plinths, and Keller −6°.

For every image the inventory (`pose_inventory.py`) records:

- size;
- MediaPipe face count, landmarks and box;
- the builder's Stage-1 rigid pose, replicated exactly;
- the MediaPipe transformation-matrix angles;
- SCRFD faces, scores, boxes and keypoints;
- timings.

Detection, by true |yaw| (renders plus real photos):

| true \|yaw\| | n | MediaPipe | SCRFD |
|---|---|---|---|
| 0–20° | 34 | 34 | 34 |
| 20–50° | 38 | 38 | 38 |
| 50–65° | 11 | 11 | 11 |
| 65–80° | 10 | 6 | 10 |
| 80–100° | 31 | 13 (12 of them real profiles) | 31 |
| back of head | 10 | 0 | 0 |

MediaPipe also reported a spurious second face on four renders (two at 45°, two at 60°). SCRFD never did, so face
counting uses SCRFD.

## C. Coordinate conventions

- **Yaw.** Degrees; positive means the nose points toward image right, so the subject's right side is visible.
  - This is the sign and definition of the builder's rigid-stage `yaw1 = atan2(R[0,2], R[2,2])`, which
    `prior_yaw_gain` reads.
  - Render yaw (camera moving to the subject's left) has the opposite sign.
- **Slots.** A *left profile* shows the subject's left side (nose toward image left, yaw ≈ −90), which is the
  `profile_l` reference camera at FLAME +x. A *right profile* shows the right side.
- **Side-fit facing.** The side fit reads facing from the image (`build_side_targets`), and its convention agrees with
  this one.
- **SCRFD keypoints.** Mapped back to original-image pixels (detection on a letterboxed 640 px canvas, divided by the
  scale). Order: image-left eye, image-right eye, nose, mouth corners.
- **Checks.** Keypoint yaw had 0 sign errors over the 101 images with |yaw| > 8°. A test checks mirroring with the
  iBUG-68 relabelling.

## D. Pose estimators

Median / max absolute yaw error against the true pose:

| true \|yaw\| | rigid (builder Stage 1) | SCRFD keypoints `atan2(nose − eye mid, eye span)` |
|---|---|---|
| 0–10° | 0.6 / 3.0 | 0.5 / 6.8 |
| 10–20° | 0.9 / 5.4 | 3.5 / 8.3 |
| 20–40° | 3.0 / 7.0 | 4.9–5.7 / 16.1 |
| 40–65° | 5.8–6.7 / 10.7 | 5.2–5.8 / 13.7 |
| 65–80° | 8.9 / 13.2 (6 of 10 detected) | 2.5 / 14.9 |
| 80–100° | 19.8 / 24.2 (real profiles only) | 29.7 / 36.6 |

- **Rigid yaw** underestimates at high yaw (true 60° reads as 47–59°; real profiles read 66–74°).
- **Keypoint yaw** is parameter-free and works at any pose, but saturates on real profiles (53–64°), so on its own it
  cannot separate a real profile from a 60° three-quarter.
- **Transformation matrix.** My Euler extraction from MediaPipe's facial transformation matrix gave no usable yaw and
  was not pursued; that says nothing about the matrix itself.

Two cues separate the cases, with a small margin:

| Cue | Renders up to 66° true (max) | Real profiles (min) |
|---|---|---|
| Rigid yaw | 61.5° | 65.8° |
| Cheek ratio (min/max of the nose-tip-to-cheek-contour distances) | 0.45 | 0.50 |

In-plane roll: MediaPipe lays an upright face over an upside-down photo (eyes on the eyes, mouth on the hair) with a
low residual. SCRFD's eye-to-mouth direction follows the true rotation (−170° on a 180° photo), and stays ≤ 20.5° on
every upright image (MediaPipe ≤ 27.6°).

## E. Contract and routing (implementation)

**`pipeline/photo_view.py`** (new) writes a `cc_photo_view_v1` record per photo. It holds:

- `view_class`, `confidence`, `status`, `yaw_deg` with `yaw_source` (rigid or kps), `yaw_convention`;
- `pose`: rigid yaw, pitch, roll and residual; keypoint yaw and roll; image roll; cheek ratio;
- `detectors`, `reasons`, `warnings` and `timing_s`.

It takes the builder's own MediaPipe landmarks, so MediaPipe is not run a second time with different settings. Its
geometry helpers equal the builder's (tested).

Classes:

| Class | Rule |
|---|---|
| `frontal` | rigid \|yaw\| < 20° |
| `three_quarter` | 20–45° |
| `high_yaw` | ≥ 45° |
| `profile_*` | rigid ≥ 63°; or rigid ≥ 58° with cheek ratio ≥ 0.48; or no MediaPipe face and keypoint \|yaw\| ≥ 45° (every such render was ≥ 73° true) |
| `uncertain` | statuses `multiple_faces` (second SCRFD face ≥ 0.5 of the largest's area), `subject_mismatch`, `landmarks_unavailable`, `rotated` (> 45°), `face_too_small` (eye distance < 18 px), `pose_conflict` |
| `no_face` | no face found |

**Routing** (`photo_view.route`, applied in `photo_to_character.main` before the identity prior):

- **Front slot.**
  - Accepts `frontal`, `three_quarter` and `high_yaw`; `high_yaw` comes with a warning.
  - Refuses everything else. It writes `character_meta.json` as `{"ok": false, "code", "error", "photo_views"}` and
    exits 1. The detect-only path (Refine Face) refuses the same way.
- **Side slots.**
  - A profile is used.
  - A profile of the other side is used and reported as `slot_mismatch`.
  - A non-profile is left out (`side_not_profile`).
  - The same side twice drops the one in the wrong slot (`duplicate_side`).
  - Without SCRFD weights a side photo MediaPipe cannot see is used unchecked (`unverified`), as before.
- **Disabling.** `CC_VIEW_ROUTING=off` disables all of it.
- **Detector refactor.** `identity_prior.scrfd_faces` returns every face. `scrfd_detect` still returns the largest,
  unchanged.

**Native.** When a build fails, the editor shows the builder's `error` text instead of a generic message (also
returned by the bridge's `photo.status`), wrapped in the photo panel. The current character was already kept on
failure, because the app adopts only an `ok: true` meta.

## F. Variants

| Variant | What | Outcome |
|---|---|---|
| A | e49f118 (`CC_VIEW_ROUTING=off`) | profiles fitted silently (section A); three-quarters in side slots corrupt the fit |
| B | detection only (SCRFD fallback) | not a separate code path: SCRFD is used only for observation, and the fit's detector is unchanged |
| C | classification only | identical geometry to A by construction; superseded by D |
| D | classification + routing (**adopted**) | results below |
| E | D + a fitting fix | none: the only demonstrated fitting defect (three-quarters in side slots) is fixed by routing. Using a three-quarter as a true extra view would need a multi-view landmark objective, not attempted |

## G. Results (D vs A)

**Front slot, offline replay** of the production classifier on the inventory:

| true \|yaw\| | n | front route |
|---|---|---|
| < 20° | 34 | ok 34 |
| 20–45° | 34 | ok 34 |
| 45–65° | 15 | ok 7, ok with high-yaw warning 8 |
| 65–80° | 10 | refused 7, high-yaw 3 (either is acceptable here) |
| ≥ 80° | 32 | **refused 31**, high-yaw 1 |
| back of head | 10 | no_face 10 |

The single miss is Keller's 75° camera view (80.6° true with the bust's own turn). It reads rigid 57.6°, cheek 0.39,
and is fitted with the high-yaw warning.

**Real CLI runs** of `photo_to_character.py --front <profile>`, one at a time:

- 20 of 20 real profiles refused with `front_is_profile`;
- 10 of 10 backs of the head refused with `no_face`;
- ScanStore 90°, LPS 90° and LPS 75° renders refused.

Each refusal took about 4 s and 0.57 GB, before MICA or the fit. The Keller 75° view built.

**Multi-view**, front + left + right, face-region similarity error in mm:

| Input | ScanStore A | ScanStore D | LPS A | LPS D |
|---|---|---|---|---|
| true ±90° profiles | 1.000 | — | 1.249 | — |
| profiles swapped between slots | 1.000 | — | 1.249 | 1.249 (+ two `slot_mismatch` notes) |
| ±40° three-quarters in the side slots | **1.357** | **0.982** | **2.196** | **1.308** |
| front only | 0.982 | | 1.308 | |

Slot swaps were already harmless. Three-quarters in the side slots cost 0.36 / 0.89 mm, and routing removes that by
leaving them out.

## H. Regression and safety

- **Accepted builds are bit-identical.** Five accepted inputs (ScanStore front, LPS front, LPS −40°, Keller +40°,
  Washington plaster front) give `flame_neutral.npy` identical to e49f118 (max |ΔV| = 0), with the same error, yaw
  and prior gain.
- **Same yaw.** The gate's yaw agrees with the fit's logged yaw within 0.06–1.09°; the difference is the
  gender/prior template. So the classifier reads the same quantity the prior's yaw gain uses. `CC_PRIOR_YAW_GAIN`
  and the MICA prior are unchanged.
- **Refusals leave nothing behind.** A refused input produces no geometry.

## I. Native verification

New binary, rebuilt memory-capped.

- **Adoption.** A routed build (ScanStore front with a three-quarter left out) loads through `--from-photo-meta` with
  0 log errors. Neutral front, three-quarter and profile views render, and so does PhotoMatchFLAME.
- **Persistence.** `tests/test_photo_persistence.py` passes 13/13 on that build: PhotoMatchFLAME transitions and
  save/reload in fresh processes.
- **Refusal shown in the editor.** `recon_research/src/p3_native_reject.py` drives the editor's own `photo.build`
  with a rendered left profile (ScanStore, 90°). Results:
  - the build is refused (`front_is_profile`);
  - the status (and `photo.status` for agents) is exactly the builder's reason: "The front photo is a left side
    profile (estimated yaw −87 deg). … give … this one as the left profile (--left).";
  - the head path and vertex count are unchanged;
  - the before/after screenshots differ by a mean of 0.08 out of 255, so the character was kept.
- **Character kept on failure.** This follows from existing, unchanged code: the app removes the meta before a
  build and adopts only `ok: true`.

## J. Performance

| | Time | Peak memory |
|---|---|---|
| Gate, per photo | MediaPipe 0.24–0.99 s, SCRFD 0.41–0.48 s, rigid pose < 0.01 s | — |
| Gate, whole check (1–3 photos, FLAME landmarks loaded once) | 2.2–4.3 s | — |
| Refused build, end to end | 4.0–4.5 s | 0.57 GB |
| Accepted front-only build | 33–34 s (was 32 s) | 1.52 GB (was 1.48 GB) |

## K. Tests

`tests/test_photo_view.py` has 21 deterministic tests, all using projected FLAME landmarks and keypoints at known
poses. They cover:

- frontal, three-quarter and high-yaw photos;
- left profile without MediaPipe and right profile with hallucinated landmarks;
- each profile rule's boundary on its own;
- mirroring, known yaw (and its equality with the prior's yaw), pitch and resize;
- no face, multiple faces and subject mismatch;
- occlusion, a tiny face, rotation (including an upright MediaPipe face over an upside-down one) and detector
  conflict;
- missing SCRFD weights, side slots and a duplicate side;
- the record contract and geometry equality with the builder;
- the builder gate: a refused front stops before the prior and the fit, and routing can be disabled.

Mutation checks: raising the profile thresholds, dropping the SCRFD roll check or accepting non-profiles in side slots
each fails a test. Suite: 64 passed + 7 subtests (the 43 phase-2 tests unchanged).

## L. Limitations

- **Thin real evidence.** Real profiles: 20 crops from 10 sheets of very few people, with nominal ±90° and no
  measured pose. The rigid-yaw margin is about 4° on real profiles and about 1.5° on renders.
- **High-yaw front photos.** Front photos at 65–80° may go either way, and one 80° view passed with a warning.
- **No profile reconstruction.** A profile still informs only the silhouette side fit, and a three-quarter cannot yet
  be used as an extra view.
- **Without SCRFD weights,** profiles that MediaPipe misses cannot be told from empty photos, and side photos run
  unchecked.
- **Not detected:**
  - the identity of the person across views: different people in different slots;
  - heavy pitch (only ±15° tested);
  - in-plane roll between 28° and 45°.

## M. Reproduce

Research bench (`recon_research/src`):

```
pose_render.py bench/pose                                    # 19-pose sweep of the 7 scans
head_offset.py bench/head_offset.json                        # each scan's own head pose
pose_inventory.py bench/pose_inventory.json --extra ...      # detectors + pose cues per image
pose_analyse.py / p3_classify_eval.py                        # estimator errors; class/route tables
run_variants.py bench/runs MVQ,MVS --views front --tag p3D   # side-slot probes
p3_regress.py                                                # bit-identity vs e49f118
p3_native_reject.py <profile.png> <out>                      # editor refusal
```

All heavy steps ran sequentially under `pipeline/safe_run.sh`.
