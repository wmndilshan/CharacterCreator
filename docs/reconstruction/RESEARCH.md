# Research notes: monocular and multi-view face reconstruction

Scope: methods that could raise identity fidelity of the FLAME-based photo pipeline. Each is judged on what it would
add here, its licence, and whether it runs on the target machine (Windows, GTX 950M with 2 GB and compute capability
5.0, CPU fallback).

Licence statements are the authors' published terms as I understand them. Check them again before any redistribution.
No model weights or datasets were downloaded for this work, and no subject photo left the machine.

## Methods

| Method | Idea | Identity value here | Licence (authors' terms) | Hardware fit |
|---|---|---|---|---|
| **DECA** (Feng et al., SIGGRAPH 2021) | CNN regresses FLAME shape/expression/pose/albedo/light from one image; detail displacement map | Coarse shape similar to our landmark fit; the detail map adds wrinkles, not identity | Non-commercial research (MPI licence), FLAME licence applies | PyTorch + a differentiable rasteriser (PyTorch3D or its own CUDA rasteriser). The rasteriser is the Windows/sm_50 risk. |
| **EMOCA** (Daněček et al., CVPR 2022) | DECA with an emotion-consistency loss | Better expression, not better identity | Non-commercial research | Same stack as DECA |
| **MICA** (Zielonka et al., ECCV 2022) | ArcFace identity embedding → metrical FLAME shape | The strongest single-image identity prior of the group: it predicts shape from identity, not from landmarks | Non-commercial research. Built on face-recognition features trained on large face datasets, so it carries their terms too. | ArcFace runs on CPU via ONNX; the MICA mapping is small |
| **Metrical tracker / photometric fitting** (Zielonka et al.) | Analysis-by-synthesis: optimise FLAME + texture + light against pixels through a differentiable renderer, initialised by MICA | Best fidelity of these, multi-view capable | Non-commercial research | Needs a differentiable rasteriser on GPU for reasonable speed. CPU is minutes per iteration batch. |
| **SMIRK** (Retsinas et al., CVPR 2024) | Neural renderer feedback for expressive monocular fits | Expression and mouth, not identity | Research licence | GPU |
| **Silhouette / landmark multi-view fitting** (classical) | Shared shape across calibrated or self-calibrated views; silhouettes and landmarks only | Direct metric constraint on depth and skull, which the front photo alone cannot see | No model needed | CPU, seconds |

## Decision for this branch

Classical multi-view silhouette + landmark fitting, on CPU, using our own code:

- **It fixes the measured problems.** Those were missing side constraints, an unconstrained skull and unconstrained
  cheeks. None of them needs a neural prior.
- **No new runtime dependency or weights.** The prompt's limits apply: no enormous model, no CUDA without proof. Each
  stage costs 1–5 s on CPU.
- **Fully inspectable.** Every target is an image-space point or ray, drawn on the photo (`crane_fit_*.png`,
  `mv_fit_*.png`, `eval/*.png`).

### Deferred

- **MICA-style identity prior.** It is the most promising next step for front-only builds. It needs an ArcFace ONNX
  model (licence check) and the MICA mapping weights (non-commercial). Not added: the side-photo path already measures
  what MICA would predict, and the licence would restrict the build.
- **Photometric analysis-by-synthesis.** The GTX 950M (2 GB, sm_50) is below what current PyTorch3D / nvdiffrast builds
  target on Windows. Recent PyTorch CUDA wheels may also have dropped sm_50 kernels; that is unverified on this machine.
  A CPU differentiable renderer would take minutes per subject. Revisit with a supported GPU.
- **GPU fitting.** The fitting stages are least-squares problems with under 100 parameters and a few hundred residuals.
  The whole fit takes ~30 s on CPU. Most of that is BiSeNet parsing (~90 s for four views on CPU when uncached) and
  texture baking, not optimisation, so a GPU optimiser would not help measurably.
