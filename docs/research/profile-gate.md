# Phase 5: test-infrastructure safety and a quality gate for side-profile geometry

Branch `feature/deca-guided-face-detail`. Safety commit `d958c38`; reconstruction commit follows it.
Research workspace (not in git): `recon_research/` (`src/run_variants.py`, `src/p5_*.py`, `bench/p5_*`).

## A. Summary and verdicts

| Goal | Verdict |
|---|---|
| P0: test safety | **TEST_INFRASTRUCTURE_SAFETY_VERIFIED** |
| P1: profile-guided reconstruction | **PROFILE_RECONSTRUCTION_ADVANCE_WITH_LIMITATIONS** |

**P0.** `pytest tests/` can no longer import or run a driver script: a collection allowlist decides what pytest
imports. Every driver that deletes a directory now validates the path first and deletes only a directory it owns.
A regression suite proves both properties against the exact command that wiped `tests/` in phase 4. One earlier loss
cannot be undone: uncommitted edits to `tests/test_rig_cache.py` were destroyed in phase 4. No copy survives (no
snapshots, no backup), and the file was not reconstructed.

**P1.** With the gate on (the new default), profile builds compared with front-only builds:

| Set | Improved (≥ 0.005 mm) | Unchanged | Worse | Mean Δ | Worst Δ |
|---|---|---|---|---|---|
| Held out, 3 subjects × 3 profile configs (L, R, L+R) | 6 | 3 | 0 | −0.069 mm | +0.003 mm |
| Development, 4 subjects × 3 profile configs | 12 | 0 | 0 | −0.050 mm | −0.016 mm |

The previous path (gate off) on the same held-out builds: 4 improved, 1 unchanged, 4 worse, mean **+0.252 mm**,
worst **+1.024 mm**.

Why "with limitations" and not a stronger verdict:
- The geometry evidence is independent (scan ground truth, 3 subjects held out before thresholds were set). But
  n = 3, and the inputs are renders of scans, not photographs.
- On held-out subjects nearly all of the benefit over the old path comes from refusing the cranium stage and skipping
  the front-outline stage. Plain "profile fit only" gives the same held-out numbers within 0.008 mm. The observation
  and candidate checks are shown to matter only on development data, and on the old path's counterfactual
  (section H).
- Skipping the front outline was justified on development (harmful 12/12). On held-out it was beneficial for 2 of 3
  subjects. Keller L and R end 0.07 mm worse than the old path.

The gate is a safe acceptance system that keeps the useful profile fit. It is not shown to make profiles more
accurate than the profile fit itself.

## B. Test-infrastructure safety (P0)

**Hazard.** `tests/test_photo_workflow.py` ran `shutil.rmtree(sys.argv[2])` at import time. Under
`pytest -q tests/`, `sys.argv[2]` was `tests/`, and the directory was deleted. 27 of 39 files in `tests/` were driver
scripts with module-level side effects: deleting, launching the editor, opening sockets and writing outputs.

**Fix (commit `d958c38`):**
- `conftest.py` holds an allowlist (`PYTEST_MODULES`) of real pytest modules. Everything else is skipped:
  - `pytest_ignore_collect` skips other files during directory collection;
  - `pytest_pycollect_makemodule` returns a non-importing item for a driver named explicitly on the command line,
    which pytest 9 would otherwise import.
- `pytest.ini` sets `testpaths = tests` and `norecursedirs` for the asset, build and source folders.
- `tests/safe_paths.py`:
  - `validate_output_dir` refuses empty paths, `..`, the repository root and its parents, `.git`, the asset and
    research repositories, and every top-level source folder, even through symlinks;
  - it accepts only paths strictly inside `artifacts/`, `cache/` or the system temp directory;
  - `reset_output_dir` deletes an existing directory only if it is the driver's own default, carries that driver's
    `.cc_test_output` marker, or is empty. Anything else is refused and kept.
- All 25 drivers that cleaned or wrote directories:
  - their body moved into `main(argv)`;
  - every `rmtree` goes through `reset_output_dir`;
  - subject names are validated;
  - an overwrite of `artifacts/photo_builds/studio_photo` requires `--allow-studio-photo-overwrite`.
- `tests/test_test_safety.py`, 13 tests:
  - every non-allowlisted driver is imported under a Python audit hook that forbids deletion, process launch, sockets
    and writes, with the phase-4 argv;
  - pytest collection in a sandbox of tripwire drivers, over 10 command forms;
  - the real drivers under the phase-4 command and `--collect-only` change no file hashes;
  - path-validation cases;
  - driver CLIs refuse protected outputs.
- Mutation check: with the old `test_photo_workflow.py` the audit probe caught `rmtree(tests/tests)`. With the
  conftest hook disabled, the collection test failed.

**Verification:**
- Backup first: `_safety_backups/p5_20261222_004924/`, mode 700. It holds a git bundle of all refs, the worktree
  diff, copies of the 603 tracked and untracked files, and a SHA-256 manifest checked against the originals. Not in
  git.
- `pytest -q tests/` now: 105 passed plus 9 subtests in 29 s. A hash of every file outside `.git`, `artifacts` and
  `cache` is identical before and after.
- `docs/testing.md` documents the allowlist and the safe commands.

## C. Starting point (P1)

The baseline is the front-only build with the MICA identity prior and yaw-scaled weight; phases 1–3 left these
unchanged. Errors are the face-region surface error in mm: scan to fitted FLAME neutral, similarity-aligned, closest
point (`p4_summary.regions`).

Subjects were split before any tuning:
- development: ScanStore, LPS, Lincoln (Volk) and Lincoln (Mills). The two Lincolns are one person, so they stay
  together;
- held out: Keller, Washington (plaster) and Washington (marble).

New left and right profile renders were made for both Lincolns and for marble. The existing camera views were
checked unchanged.

**Integrity incident, found and fixed.** The builder's automatic MICA prior silently falls back to no prior when
free memory is short (`identity_prior.auto.exit = 75`). That happened in 7 of the first 12 gate-on development builds
and in 7 phase-4 builds. Running unit tests next to builds contributed.

MICA is deterministic: coefficients were identical across every repeat (37 ScanStore runs, 26 LPS, 8 Keller). So
`run_variants.py` now does three things:
- it passes a cached prior, `bench/mica_cache/`; a ScanStore build with it is byte-identical to the automatic run;
- it renames any build without a prior to `*_invalid`;
- it fails that build loudly.

All 14 contaminated runs were renamed. The phase-4 ones were rebuilt and its report corrected; see the correction
note in [multiview-identity.md](multiview-identity.md). Every number in this report comes from builds that used the
prior, and the evaluation scripts refuse any build that did not.

## D. Where the old profile path helps and hurts (development, stage dumps)

`CC_STAGE_DUMP=1` saves the FLAME neutral after every stage (`stage_neutrals.npz`). GT deltas per stage
(`src/p5_stage_eval.py`, `src/p5_signals.py`):

| Stage | Effect on development profile builds |
|---|---|
| side ratios (Stage 2 term) | −0.005 to −0.02 mm |
| 2a front outline (enabled by the profile alignment's front parse) | harmful in 12 of 12, +0.007 to +0.135 mm |
| 2b profile fit | single profile helps 5 of 6 (−0.02 to −0.08); both profiles +0.016 to +0.068 |
| 2c cranium | accepted by its own gate only on the two Lincolns: harmful every time (+0.06 to +0.66); it fits the life mask's cast edge, not the skull |

A profile-fit-only configuration (`FB_FACE_OUTLINE_FIT=0 FB_CRANIUM_FIT=0`) improved 11 of 12. The exception was
Mills L+R: the automatic profile points of Mills' left view are wrong (tragus near the eye), the side residual stays
at 114 px, and the view is unexplainable.

The LPS left profile crashed `photo_points.profile_points` (empty ear band, `argmax` of an empty sequence), which
dropped both profiles. It is fixed: a nearest-row fallback, plus per-view error isolation.

## E. Gate design (`pipeline/profile_gate.py`)

The gate uses only quantities available at runtime. Observation quality and candidate quality are separate checks,
so each decision has one explanation.

1. **Observation** (per view, after the rigid camera fit with the identity fixed at the front fit): profile residual
   RMS ÷ the view's face height (nasion to menton) ≤ `OBS_MAX_RESID`. Failing views are removed before the joint fit,
   and the remaining cameras are re-initialised.
2. **Candidate** (after the joint profile fit). All of these must hold, else the front-only parameters are restored:
   - front landmark RMS ≤ 1.10 × before + 0.5 px;
   - every kept view still passes the observation bound;
   - max face-mask vertex displacement ≤ `FACE_MAX_DISP_MM`.
3. **Cranium.** The forehead-mask displacement of the cranium deform must be ≤ `CRANIUM_MAX_FOREHEAD_MM` RMS, in
   addition to its own residual gate.
4. **Front outline (2a).** Skipped in profile builds.

`CC_PROFILE_GATE=off` restores the old path. Byte-identical builds were checked on ScanStore L+R, Mills L+R and
Volk L. Front-only builds are unaffected: ScanStore U is byte-identical. Decisions are recorded in
`multiview.profile_gate` and `multiview.cranium.profile_gate`. A one-line `profile_summary` is shown by the editor and
returned by `photo.status`.

## F. Thresholds, frozen on development only

A measure-only pass (`p5M`: gate on, bounds wide open) logged every quantity for the 12 development builds
(`bench/p5_gate_dev.json`):

| Quantity | Explained / beneficial views | Unexplained | Frozen value |
|---|---|---|---|
| observation residual ÷ face height | 0.024–0.147 | Mills left 0.917 / 1.173 | **0.30** (2× the worst good view) |
| face max displacement | 0.78–2.69 mm | — | **4 mm** (sanity bound) |
| front landmark RMS rise | 2–6 % | — | 10 % + 0.5 px |
| cranium forehead RMS | 2.5–9.7 mm; all 6 accepted fits harmful, none beneficial | | **1 mm** |

The phase-4 placeholder of 0.12 would have refused two good development views (LPS right 0.147, Volk right 0.123).
In effect the cranium bound disables Stage 2c in profile builds. The data support that, and the report states it
rather than hiding it behind a number. The values were frozen before any held-out build.

## G. Results (face-region error, mm: mean / median / p95)

Front-only (U) against gate on (G); gate off is the old path (`p5off`; for development, the byte-equivalent
pre-gate `p5` builds).

| Subject | U | L: off → G | R: off → G | L+R: off → G |
|---|---|---|---|---|
| *development* | | | | |
| ScanStore | 0.982 / 0.688 / 2.099 | 0.964 → **0.949** | 0.961 → 0.962 | 1.000 → **0.956** |
| LPS¹ | 1.308 / 1.191 / 2.941 | 1.249 → **1.200** | 1.266 → **1.226** | 1.249 → **1.182** |
| Lincoln (Volk) | 1.276 / 1.024 / 3.303 | 1.984 → **1.260** | 1.580 → **1.258** | 1.800 → **1.238** |
| Lincoln (Mills) | 3.566 / 2.989 / 8.914 | 3.804 → **3.490** | 3.762 → **3.529** | 3.667 → **3.550** |
| *held out* | | | | |
| Keller | 1.715 / 1.592 / 3.721 | **1.517** → 1.586 | **1.497** → 1.563 | 1.489 → **1.464** |
| Washington (plaster) | 1.220 / 0.961 / 3.167 | 1.800 → **1.174** | **1.187** → 1.216 | 1.539 → **1.174** |
| Washington (marble) | 1.330 / 1.092 / 3.505 | 2.354 → **1.333** | 1.330 → 1.330 | 2.354 → **1.333** |

¹ The LPS gate-off builds predate the `photo_points` fix: both of its profiles were dropped by the crash.

Median and p95 move with the mean in every case. Two examples:
- held-out Keller L+R, gate on: 1.278 / 3.383, against 1.592 / 3.721 front-only;
- marble L, old path: p95 6.131 against 3.505.

Held-out, gate on against front-only:
- by subject: Keller −0.177, plaster −0.032, marble +0.002 mm (mean over L, R, L+R);
- old path: Keller −0.214, plaster +0.289, marble +0.683 mm.

Profile fit only (`p5P`) on held-out equals gate on within 0.008 mm. On development it differs only on Mills L+R:
3.757 against 3.550.

## H. Acceptance classification (research-only labels)

Each build's Stage 2b decision is labelled by the GT change it caused or, for a rejection, would have caused. The
counterfactual comes from the measure-only or gate-off build. Changes under 0.005 mm count as unchanged.

| | Beneficial | Unchanged | Harmful |
|---|---|---|---|
| Development, accepted | 8 | 1 | 2 (Mills right: +0.038, and +0.060 in L+R) |
| Development, rejected | 0 | 0 | 2 (Mills left: +0.014 alone, +0.267 in L+R) |
| Held out, accepted | 5 | 2 (marble left: the fit did not move) | 0 |
| Held out, rejected | 0 | 0 | 2 (plaster right: +0.016; L+R 0.03 worse with it) |

- No false rejections; 2 harmful acceptances, both small and both on development.
- Marble right was refused earlier by phase 3's pose routing: it is a +55° three-quarter view, not a profile.
- Cranium decisions across all builds: of the 16 fits the old path accepted, 12 were harmful (+0.012 to +0.661) and
  4 neutral. The gate refuses all of them.
- Old-path counterfactual on held-out marble L: observation 0.367 (> 0.30) and an 11.3 mm face displacement
  (> 4 mm). The gate refuses it on both counts. The old path accepted it and lost 0.93 mm.

## I. Per region, landmarks, camera

**Regions** (forehead / central / cheeks / chin-jaw). Gate-on profile builds lower the central and cheek errors on
every subject with a real gain:
- Keller L+R: 1.49 / 1.58 / 2.01 / 1.49 → 1.21 / 1.39 / 1.74 / 1.19;
- LPS L+R: forehead 2.28 → 2.01, cheeks 1.05 → 0.95.

The gate's held-out regressions are confined to marble (≤ 0.01 mm per region). The old path's damage is
regional:
- plaster L: forehead 0.80 → 4.37 mm through the cranium stage; central face +0.42, cheeks and chin/jaw within
  ±0.08;
- marble L: every region worse (forehead 0.72 → 2.54, central 1.51 → 2.85, cheeks 1.32 → 2.02) after the 11 mm
  profile fit. Full table: `recon_research/bench/p5_final_metrics.json`.

**Front landmark RMS** rises by 0.1–0.6 px with profiles (for example ScanStore 12.91 → 13.34). That is the expected
trade-off and inside the 10 % bound.

**Camera.** Front focal length against the render's true focal: relative error 0.009–0.152 for front-only and
0.010–0.147 with the gate. Profiles reduce it on LPS (0.107 → 0.050), Mills R (0.046 → 0.022) and plaster
(0.082 → 0.048). Rotation is not compared because the scan's head frame is not FLAME's.

## J. Native verification

- Builds with the new code, into fresh `artifacts/tests/` directories with cached priors:
  - plaster front + left + right: left used, right refused at observation;
  - Mills front + left: left refused.

  Both are byte-identical to the benchmark gate-on builds. `profile_summary` reads, for the plaster build:
  "Side profiles - left: used; right: left out (profile not explained by any camera (residual 1.378 x face height >
  0.3))".
- Editor rebuilt (`scripts/build.sh character_creator`):
  - the status line appends `profile_summary` after a successful build;
  - `photo.status` returns it as `profiles`;
  - only an `ok=true` meta is read.
- `tests/test_photo_persistence.py`, fresh editor processes:
  - accepted-profile build (plaster L+R): 13/13 pass;
  - rejected-profile build (Mills L): 13/13 pass.

  Checks cover the PhotoMatch delta, blink and smile composition, save/reload of expression and geometry, the
  copied head and skin, and a Neutral reload with no leaked state.
### J1. Live `photo.build` in the editor (one build, user-authorised, 2026-12-22)

**Setup:**
- `artifacts/photo_builds/studio_photo` did not exist before the test, so there was nothing to back up or overwrite;
  the driver refuses to run if it does.
- `git status` before and after was identical apart from the intended `main_loop.inl` change (`.gitignore` kept
  unstaged).
- One editor process, `MemoryMax=4500M`, no other heavy job, cached MICA prior via `CC_IDENTITY_PRIOR`.
- Driver: `recon_research/src/p5_native_profile.py`. Evidence: `recon_research/bench/native/p5_profile_live/`
  (`result.json`, `app.log`, full screenshots).
- Input: the Washington (plaster) CC0 scan renders, front + left + right. The benchmark predicts left used and right
  left out.

**A first finding, fixed before the test.** A successful build closed the photo dialog, and the status line is drawn
only inside that dialog. So the summary was invisible unless the user reopened it; the toast said only "Built 3D
human from photo". The fix, in `main_loop.inl`:
- when side profiles were given, the dialog stays or opens after the build;
- the toast says "a side profile was left out" when one was;
- front-only builds close the dialog as before.

**Result: build 90 s, 11 of 12 checks pass.**

| Check | Result |
|---|---|
| build ok (`photo.status.ok`, meta `ok`) | pass |
| `photo.status.profiles` equals meta `profile_summary` | pass |
| summary: left used / right left out | pass / pass |
| meta gate: left observation and candidate accepted; right observation rejected (1.378) | pass / pass |
| head adopted from `studio_photo/head.obj`; editor vertex count = OBJ (26 805) | pass / pass |
| head changed from the startup head | pass |
| `rig.json` has `photo_flame_expression` | pass |
| identity prior used | pass |
| summary text found in `studio.get_ui_tree` | **fail**: the UI tree lists controls, not wrapped text (the dialog title is found) |

`photo.status.profiles`: "Side profiles - left: used; right: left out (profile not explained by any camera (residual
1.378 x face height > 0.3))".

The screenshot after adoption (the dialog, cropped, local path redacted):

![photo dialog after the live profile build](img/p5-profile-live-dialog.png)

On screen the status reads "3D Human built from photo! Side profiles - left: used; right: left out (profile not
explained by". **The rest of the line is clipped** at the bottom of the dialog's default size; the user has to
scroll or resize the dialog to read the reason. The editor behind the dialog shows the reconstructed head loaded
with its skin. The dialog's Left and Right path fields are empty because `photo.build` from the bridge does not fill
the UI fields. That predates this change.

**What this verifies:**
- the editor adopts the gated profile build with valid geometry and rig;
- `photo.status` returns the summary exactly;
- the dialog shows the decision ("left: used; right: left out").

**What it does not verify:** the full reason text on screen, which is clipped, and the UI-tree check failed. Complete
native UI verification is therefore not claimed. Showing the whole reason needs a taller dialog or wrapping into a
scroll region, then another live build to verify it; that is not authorised and not done.

## K. Performance

- Profile builds with the gate take 31–43 s and peak at 1.56–1.62 GB RSS, with a cached prior and 2 BLAS threads.
- Gate-off builds measure the same. The gate adds one rigid camera re-initialisation and two displacement norms,
  well under 1 s.
- Front-only builds take 33–38 s at about 1.53 GB.
- The automatic MICA prior adds about 20 s and about 1.1 GB peak in its own capped process. With less than about
  2.6 GB free it is skipped: see the integrity incident in section C.

## L. Tests

`tests/test_profile_gate.py` (allowlisted, deterministic, asset-light), 18 tests:
- observation: accept and refuse; NaN, inf and invalid scale; the bound is relative to face height;
- candidate: accept; front degradation; a view unexplained after the fit; excessive displacement (with NaN);
- cranium forehead bound;
- displacement on real FLAME geometry (2 mm push; the inputs are not modified);
- `CC_PROFILE_GATE` switch;
- profile points: handedness; a gapped ear mask that crashed the old code (mutation-checked against `HEAD`); no
  face gives no observation;
- frozen default thresholds against the development extremes;
- summary: used and refused views with reasons; routing refusal and a missing outline; candidate rejection and gate
  off; no message without profiles;
- readable candidate reasons.

Full suite: 105 passed. `test_test_safety` (13 tests) covers P0.

## M. Limitations and reproduction

**Limitations:**
- 3 held-out subjects, all renders of scans (life masks, busts, a scanned head). There are no real photographs with
  ground truth.
- The front-outline skip helped development but cost Keller and plaster 0.04–0.09 mm on held-out. Thresholds and
  policy were not retuned after seeing held-out results.
- Marble's left view passed observation at 0.216, between the good (≤ 0.147) and broken (≥ 0.62) views, and the fit
  then did not move. The candidate check is the backstop.
- Two small harmful acceptances (Mills right): the gate cannot see a profile that is explained but misleading.
- The cranium stage is in effect off in profile builds. Making it useful needs a skull-versus-hair/cast-edge
  silhouette classifier, not a threshold.
- On screen, the status line is clipped after "left out (profile not explained by" at the dialog's default size, and the UI-tree text check failed (section J1). The full summary is verified through `photo.status` and the metadata.

**Reproduce** (from `recon_research/`, one build at a time):

```bash
../venv/bin/python src/run_variants.py bench/runs AUX_L,AUX_R,AUX_L-R --subjects scanstore,lps,lincoln_volk,lincoln_mills \
    --views front --tag p5M --env CC_STAGE_DUMP=1 CC_PROFILE_OBS_MAX_RESID=10 CC_PROFILE_FACE_MAX_MM=1e9 CC_CRANIUM_MAX_FOREHEAD_MM=1e9
../venv/bin/python src/run_variants.py bench/runs AUX_L,AUX_R,AUX_L-R --subjects scanstore,lps,lincoln_volk,lincoln_mills \
    --views front --tag p5G2 --env CC_STAGE_DUMP=1
bench/queue_p5_heldout.sh            # U, gate on, gate off, profile-fit-only on the held-out subjects
../venv/bin/python src/p5_gate_table.py bench/p5_gate_heldout_p5G2.json p5G2 keller,washington_plaster,washington_marble
../venv/bin/python src/p5_final_metrics.py bench/p5_final_metrics.json
```
