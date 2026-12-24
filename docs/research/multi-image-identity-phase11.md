# Phase 11: multi-image identity, dense correspondence and adaptive fitting

**Result.** Averaging the MICA identity embedding over the supplied photos *and their mirror images* lowers the
benchmark error of complete builds from 1.570 to 1.446 mm (−7.9 %) with the same input photos. Dense 2D
correspondence would help much more if it existed (0.97 mm with 400 exact points), but the available detector does
not provide it. Adaptive regularisation adds nothing.

**Correction from Phase 12.** The benchmark is seven rendered scans of five people, mostly statues and masks. On real
photographs and on people not used for the design, the same fusion gains much less.
Read the numbers below as development results; [the Phase 12 report](high-fidelity-identity-phase12.md) has the
independent ones.

**Verdicts:** MULTI_IMAGE_PRIOR_ADVANCE_CONFIRMED (on the benchmark) · IDENTITY_GEOMETRY_ADVANCE_WITH_LIMITATIONS ·
OBSERVATION_INFORMATION_LIMIT_CONFIRMED. Not reached: dense correspondence, adaptive optimisation and joint
multi-view advances, because only the oracle versions improved.

## Setup

Errors are the Phase 4–10 metric: similarity-aligned surface distance in mm within 95 mm of the nose, averaged over
seven scans of five people. The gate was fixed beforehand (`recon_research/bench/p11/protocol.md`): at least 5 % better,
4 of 5 people better, nobody worse by more than 0.10 mm, no region worse by more than 0.05 mm. Ground truth is used for
scoring only; "oracle" rows use it as input and are diagnostics.

## Results

### Fusing photos (MICA geometry alone; front photo only = 1.624)

| Photos | Rule | Error | People better |
|---|---|---|---|
| front + mirror | embedding mean | 1.559 | — |
| front ± 45° + mirrors | coefficient mean | 1.504 | 5/5 |
| all five views + mirrors | coefficient mean | 1.465 | — |
| **front + both profiles + mirrors** | **embedding mean** | **1.439** | 4/5 |

Leave-one-person-out selection picks the last row for every held-out person. Without mirrors, extra views gave little
or nothing. Quality weights did not help.

### Complete builds with the fused prior

| Photos | Before | After | Gate |
|---|---|---|---|
| front + one or both profiles (21 builds) | 1.570 | **1.446** (−7.9 %) | pass |
| front + both profiles | — | 1.425 (−9.3 %) | pass |
| front only | 1.628 | 1.561 (−4.1 %) | below the 5 % level |

All six regions improve in the 21 builds: forehead −0.25, chin −0.16, nose −0.11, cheeks −0.11, central −0.03, jaw 0.00.
One person (scanstore) is 0.05 mm worse.

### Dense points (oracle)

| Exact 2D points | Front only | Several views |
|---|---|---|
| 68 | 1.542 | 1.361 |
| 100 | 1.357 | 1.116 |
| 400 | 1.147 | 0.968 |
| 1000 | 1.036 | 0.907 |

- Independent noise of up to 8 px changes almost nothing (0.974 against 0.968).
- Estimating the camera costs nothing (0.954).
- Fitting all views together (0.968) beats fitting them one after another (1.151).
- Losing the lower face costs most (1.392).

### Dense points (real detector)

Every variant with MediaPipe's 478 points was worse than MICA alone (+0.01 to +0.11 mm). Its errors are about 11 px,
larger than the roughly 6 px the prior already achieves, and they are systematic: they correlate only 0.17 with the
correction that is needed. Averaging cannot remove an error that every point shares.

## The fourteen questions

1. **Does multi-image MICA help?** Yes on the benchmark, −11 % on MICA geometry and −7.9 % on builds. Much less on new people (Phase 12).
2. **Which angles inform most?** On the benchmark, profiles with mirrors. Phase 12's larger sets favour 45° views, and
   give profiles a lower weight. Similarity to the front embedding falls from 0.85 at 15° to 0.35 at 90°.
3. **Embeddings or coefficients?** Embeddings for the best design. The two are within 0.01–0.06 mm of each other.
4. **Does the builder discard MICA information?** No. All 300 coefficients are used and the finished head keeps the gain.
5. **What would dense points give?** 0.97 mm with 400 exact points in several views, about 40 % better than the prior.
6. **How accurate must they be?** Independent noise up to 8 px is harmless. What matters is that errors are not systematic.
7. **Do current detectors carry independent identity information?** Not usefully: every MediaPipe variant made the result worse.
8. **Does adaptive regularisation unlock directions?** No: 0.960–0.973 against 0.968.
9. **Joint or sequential views?** Joint, with good points. Untested in practice, since no detector provides them.
10. **Best practical error?** 1.446 mm on the 21 builds; 1.425 mm with both profiles.
11. **Share of the FLAME headroom recovered?** 18 % of the gap between the baseline (1.570) and the builder's best possible fit (0.873).
12. **What stays inaccurate?** Jaw (2.2 mm) and chin (1.8 mm).
13. **What is blocked?** Real people with scans (found in Phase 12), a detector trained for identity-bearing points, and a GPU to train one.
14. **What next?** Validate on real photographs before trusting the statue benchmark.

## Limits

- The benchmark people were all seen during development.
- One scan (washington_marble) lacks the extra-angle renders; they exceeded the memory cap. Its rows use the original views.
- Edits to `tests/test_rig_cache.py` lost in an earlier incident could not be recovered. Nothing was reconstructed from guesswork; that coverage is still missing.

## Reproduction

From `recon_research/` (research workspace, not part of this repository), under a 3 GB memory cap and 2 threads:

```bash
bench/p11/run_render.sh && bench/p11/run_mica.sh && bench/p11/run_fusion.sh     # views, embeddings, fusion
bench/p11/run_dense.sh                                                          # oracle and MediaPipe fits
../venv/bin/python src/p11_make_priors.py && bench/p11/run_d7.sh                # complete builds
../venv/bin/python src/p11_tables.py fusion                                     # tables -> bench/p11/tables/
```

A build peaks at 1.5–1.6 GB and takes 75–200 s on the 4-core test machine.
