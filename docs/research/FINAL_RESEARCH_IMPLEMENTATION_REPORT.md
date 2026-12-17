# DECA-guided facial-detail continuation: implementation report

## Verdict

**RESEARCH_IMPLEMENTATION_WITH_LIMITATIONS**

The branch delivers working expression preservation, a measured-field layered UV detail format, verified normal/displacement assets, opt-in photo-derived normal relief, and a corrected scan-material installation path. Public-sample reconstruction, actual scan baking and CPU rendering succeeded. Synthetic checks establish mathematical correctness and non-regression, not improved human likeness. No private S1–S7 photographs, previous subject outputs, ground-truth facial scans or usable DECA checkpoint were available, so identity improvement and generalization are unverified.

## Repository and environment

- Product repository: `CharacterCreator`; branch `feature/deca-guided-face-detail`.
- Baseline: `main` at `7e6e233`, which already merges the multi-view and identity-appearance work. The historical commits named in the continuation request are present locally.
- Branch commits:
  - `2285fb1 fix(linux): include csignal for POSIX signal handlers`
  - `f38eb65 feat(face): preserve fitted FLAME photo expressions`
  - `a641571 test(face): exercise rejected photo expression delta`
  - `3255711 feat(face): add layered UV identity detail maps`
  - `fe428e8 fix(face): report stored photo relief statistics`
- Linux 6.8/Ubuntu 22.04; Intel i5-2400, four cores; 7.7 GiB RAM; Python 3.10.12; CMake 3.22.1; GCC 11.4.0.
- OpenGL 3.3 through Mesa on Intel HD Graphics 2000. Research Python commands used the sibling `venv` with `OPENBLAS_NUM_THREADS=1 OMP_NUM_THREADS=1`.
- DECA, FLAME, SMPL and scan assets retain their restrictions. DECA is reference-only under its MPG non-commercial/no-redistribution licence. No reference source or trained weights were copied. Public-sample outputs and personal/biometric derivatives remain in ignored `artifacts/deca_face_detail/`.

The repository inventory and source-level DECA comparison are in [LOCAL_REFERENCE_CODEBASES.md](LOCAL_REFERENCE_CODEBASES.md) and [DECA_ARCHITECTURE_REVIEW.md](DECA_ARCHITECTURE_REVIEW.md).

## Implemented changes

### Expression-matched evaluation without identity compensation

`pipeline/photo_to_character.py` transfers `V_posed - V_neutral` through the existing production-head transfer and writes `photo_flame_expression` to `rig.json`. The native `PhotoMatchFLAME` preset applies that expression-only delta at a bounded intensity. Neutral, viseme and ordinary expression paths suppress it. The editor, typed `face.expression name=photo_flame` command, project state and export state recognize the new preset. Existing numeric preset values are unchanged.

This uses actual fitted FLAME expression geometry rather than an invented PCA-to-FACS mapping. The Python stage does not infer blink or gaze. The public sample produced a 5023-vertex FLAME expression delta of 1.867 mm RMS / 9.100 mm maximum and a 26805-vertex production delta of 2.661 mm RMS / 9.100 mm maximum. These are deformation magnitudes, not expression-accuracy scores.

### Layered identity and expression detail

`pipeline/face_detail.py` independently implements:

- stable `identity_mm` and separate `expression_mm` normal-aligned UV height fields;
- confidence/coverage-masked composition with expression weight in `[0,1]` and a ±8 mm input bound;
- tangent normals from physical UV texel size, with image row zero at V=1, +U along image +x and +V along image −y;
- robust mesh UV scale estimation and winding-invariant Jacobian magnitudes;
- compressed NPZ, normal PNGs, signed uint16 displacement PNGs, masks and a SHA-256 manifest;
- bundle checksum, shape and normal/displacement-agreement verification;
- atomic, idempotent replacement of selected maps in one MTL material while preserving all other lines.

The NPZ input is caller-supplied measured detail. The code does not synthesize identity-specific displacement when no measurement exists. Native dynamic tessellation/displacement evaluation and native two-layer normal blending remain deferred.

### Opt-in photo relief and scan bake

`CC_PHOTO_RELIEF_GAIN=0` preserves previous output. A positive value up to 0.25 creates a normal-only shading cue from the existing observed high-pass photo atlas and its confidence/region masks. It installs only `Material_Skin.map_Bump`; calibrated albedo and other materials are preserved. `photo_relief.json` explicitly records `metric_displacement_recovered: false` and reports statistics from the quantized PNGs consumed by the renderer.

`pipeline/scan_detail_bake.py` now uses the same material-map installer. This fixes duplicate `map_Bump`/`map_Pr`/`map_Ks` entries when a build already has those maps. A real scan wrap/bake was run successfully; this was not only a synthetic MTL test.

Usage and limitations are documented in [../photo-pipeline.md](../photo-pipeline.md).

## Verification

### Builds and automated tests

| Check | Result |
|---|---|
| `cmake --build app/build --parallel 1` | Pass; complete editor and native test targets built. Existing `Groom.hpp` compiler warnings remain in hair targets. |
| `ctest --test-dir app/build --output-on-failure -LE 'slow|assets'` | **9/9 pass**, including `photo_expression`; corrected target rebuilt and rerun after the test fix. |
| `tests/test_photo_expression.py` | Pass: transfer, neutral separation, JSON round trip and invalid-input rejection. |
| `tests/test_reconstruction_fit.py` | **15/15 pass**, including actual FLAME cranium recovery and landmark/outline checks. |
| `tests/test_face_detail.py` | Pass: analytic orientation, masks, neutral invariance, expression composition, UV scale/winding, invalid inputs, checksums, round trip, idempotent MTL updates and stored-PNG report agreement. |
| `tests/test_appearance.py` | **22/22 pass**. Private facial-hair and hair subject checks are explicitly skipped because photos are absent. |
| `tests/test_beard.py` | **9/9 pass**, including rendering and save/load. |
| `tests/test_groom_expression.py` | **16/16 pass**, including evaluated grooming expressions and save/load. |
| `tests/test_render_features.py` | Rendering feature assertions pass on Mesa; its NVIDIA-only GPU-context assertion fails on Intel, and frozen-baseline parity is skipped because the baseline binary is absent. This is not a GTX 950M result. |
| `tests/test_rig_cache.py` | **4/5 pass**. Cached and uncached positions differ on the default neutral rig (`sculpted` 10.002 mm, `blink_jaw` 12.151 mm, `smile` 10.272 mm maximum). The photo delta is absent/zero on that path. This separate Linux cache issue was not changed; Windows history records 5/5, so it needs platform-specific investigation. |
| Full subject editor integration / restricted-head GLB export | Not run: the existing integration fixture requires private multi-view subject photos, and FLAME-derived export remains licence-gated. Save/load coverage listed above is limited to the tested beard/groom paths and native expression state code compilation. |

### Synthetic known-field benchmark

Command:

```bash
OPENBLAS_NUM_THREADS=1 OMP_NUM_THREADS=1 \
  /home/wmndilshan/Documents/Projects/Face_Rendering/venv/bin/python \
  tests/test_face_detail.py \
  --benchmark-out artifacts/deca_face_detail/synthetic_benchmark.json
```

Latest 1024² result:

| Metric | Result |
|---|---:|
| Normal generation | 217.54 ms |
| Bundle write + verification | 1524.78 ms |
| Peak RSS | 247.64 MiB |
| Mean normal angular error | 0.002012° |
| P95 normal angular error | 0.019782° |
| Flat-normal mean angular error | 0.546572° |
| Neutral identity RMSE | 0 mm |
| Half-expression composition RMSE | 0 mm |

The fixture is an analytic Gaussian bump and sinusoidal fold. It verifies known mathematics and layer separation; it is not human identity evidence.

### Public-sample A/B and CPU renders

Source: read-only `DECA/TestSamples/examples/IMG_0392_inputs.jpg`, 224×224, SHA-256 `320ad9d4ee2544a6b7cf417c23127308764d6709573f6cccf951051fdb7dd56a`. The baseline and candidate used `--ears flame --scan-detail off`; the candidate alone used `CC_PHOTO_RELIEF_GAIN=0.02`.

| Measurement | Baseline | Relief candidate |
|---|---:|---:|
| Full public build wall time | 34.15 s | 29.99 s initial; 37.38 s verification rerun |
| Full build peak RSS | 1415.88 MiB | 1735.33–1735.70 MiB |
| Five CPU look-development renders at 512² | 12.71 s | 13.23 s |
| Render peak RSS | 311.15 MiB | 379.91 MiB |
| Close-render mean absolute difference | — | 0.4528 8-bit levels |
| Close-render RMSE | — | 1.2762 8-bit levels |
| Front-render mean absolute difference | — | 0.1618 8-bit levels |

The verified 2048² normal and confidence PNGs are byte-identical across candidate runs. Confidence >0.25 covers 7.282% of atlas texels. Delivered-PNG observed tilt is 0.714365° mean, 7.180699° P95 and 34.954441° maximum; maximum decoded normal-length error is 0.004986.

`head.obj`, `rig.json`, `skin.png` and `eye.png` hashes are identical between baseline and candidate. Five-view images and a 4× close-up difference image are in ignored `artifacts/deca_face_detail/render_{baseline,relief}/` and `render_close_difference_x4.png`; numerical details are in `public_comparison.json`. These renders exercise normal-map integration and subtle shading change. They are generic look-development views, not camera-matched identity scores.

**Decision:** accept the detail bundle and normal-map execution as verified infrastructure; retain photo relief as opt-in with default zero. Reject any claim that this A/B proves identity recovery or justifies enabling it by default.

### Actual scan-bake experiment

The public baseline build was copied within ignored artifacts and passed through the production `bake_scan_detail` path:

- wall time 76.18 s; peak RSS 2010.8 MiB;
- 3,642,027 target UV texels;
- scan-reached fraction 0.981139;
- closest-point distance P50/P90 0.63/2.47 mm;
- exactly one skin normal, roughness and specular map installed; every pre-existing MTL line preserved;
- five-view 512² CPU render passed in 13.58 s with 419.85 MiB peak RSS.

This verifies execution and material persistence. The generic scan's wrinkles are not treated as the photographed subject's recovered identity.

## Experiment disposition

- **Fine detail:** analytic normal/displacement and bundle tests accepted; normal-only public relief accepted as experimental infrastructure. Metric photo displacement rejected without measured geometry.
- **Eye/brow region:** existing correspondence, rig and rendering retained. No new measured eyelid, eyeball, gaze or brow-anatomy improvement was implemented.
- **Expression:** expression-only preservation and native evaluation accepted by unit tests and real build generation. Expression-matched visual alignment was not measured separately from neutral identity on a subject benchmark.
- **Skin texture:** calibrated colour and facial-hair separation retained; candidate albedo is byte-identical. No new ΔE00 improvement is claimed.
- **Mixed-pigment hair:** existing system retained; no new mixed-grey/pigment estimator was implemented.
- **Facial hair:** existing measurements retained; beard tests pass. No new light-stubble accuracy claim is made without the subject photos.

## Windows GTX 950M acceptance plan

Run on the actual Windows workstation with the same branch and local assets:

```powershell
cmake --preset windows-mingw-release
cmake --build --preset windows-mingw-release --parallel 1
ctest --preset windows-mingw-release -LE "slow|assets"
.venv\Scripts\python.exe tests\test_photo_expression.py
.venv\Scripts\python.exe tests\test_reconstruction_fit.py
.venv\Scripts\python.exe tests\test_face_detail.py
.venv\Scripts\python.exe tests\test_appearance.py
.venv\Scripts\python.exe tests\test_rig_cache.py
.venv\Scripts\python.exe tests\test_render_features.py
```

Then, with an authorized local copy of the public sample:

```powershell
$env:CC_PHOTO_RELIEF_GAIN="0"
.venv\Scripts\python.exe pipeline\photo_to_character.py --front <sample> --out artifacts\deca_face_detail\win_baseline --ears flame --scan-detail off
$env:CC_PHOTO_RELIEF_GAIN="0.02"
.venv\Scripts\python.exe pipeline\photo_to_character.py --front <sample> --out artifacts\deca_face_detail\win_relief --ears flame --scan-detail off
```

Acceptance requires the NVIDIA context check to pass, byte-identical baseline/candidate geometry/rig/albedo, intact eye and hair masks, no normal-map seams or shading artifacts in matched views, and successful neutral → photo FLAME → FACS/viseme → neutral evaluation. Open, save and reload a reconstructed project and exercise licence-gated export only with the required rights. Record actual frame/GPU timings; do not transfer Linux/Mesa timings to the GTX 950M. Investigate the rig-cache A/B independently on both platforms before treating the general rig cache as verified.

## Readiness by area

| Area | Status |
|---|---|
| Local codebase research | Ready; relevant repositories and licences inventoried. |
| DECA integration feasibility | Conceptual separation implemented independently; neural inference blocked by absent checkpoint and restricted licence. |
| Facial identity detail | Layered measured-field representation verified; human identity gain unverified. |
| Eye anatomy | Existing path retained; no new anatomical fitting evidence. |
| Brow geometry | Existing path retained; no new geometry claim. |
| Expressions | FLAME expression-only delta implemented and tested; source-photo visual match not quantified. |
| Texture | Existing calibrated atlas preserved; opt-in normal relief rendered on CPU. |
| Displacement | Portable encoding/composition/verification ready; native evaluated displacement not implemented. |
| Skin shading | Existing feature assertions pass on Mesa; no new shading model or NVIDIA benchmark. |
| Hair/beard appearance | Existing behaviour passes available tests; private-subject and mixed-pigment improvements remain unverified. |
| Multi-view reconstruction | Existing fitting regressions pass; S1–S7 rerun blocked by absent photos. |
| Rigging | Native expression and groom tests pass; Linux cache A/B mismatch remains open. |
| Animation | Groom/expression restoration tests pass; complete GUI animation suite not rerun in this continuation. |
| Save/load | Beard/groom round trips pass; complete photo-project PhotoMatch save/reload requires editor acceptance. |
| Export | Export state compiles; restricted FLAME-derived GLB export not executed. |
| Linux CPU performance | Bounded public build, scan bake, synthetic benchmark and CPU renders measured successfully. |
| Windows GPU validation | Deferred to real GTX 950M using the procedure above. |
| Licensing | DECA/FLAME/SMPL/scan restrictions recorded; no DECA code or weights integrated. |
| Generalization | Not established; no untouched authorized holdout was available. |
