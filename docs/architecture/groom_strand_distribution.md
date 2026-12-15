# Groom strand distribution: from a count to what is drawn

A manual groom passes through four strand counts. The UI, `groom.state` and `studio.get_performance` report each
of them separately, so a lost strand is always attributable.

| Stage | Where it is decided | Reported as |
|---|---|---|
| **requested** | density × eligible area of the description | `groom.state` → `descriptions[i].built.requested` |
| **generated** | roots actually sampled: requested, capped by `max_strands` | `built.strands`, `built.capped_by_max_strands` |
| **kept** | after the document-wide point budget | `built.kept`, `built.dropped_by_point_budget`, `build.budget_dropped`, warning `point budget: kept K of N strands` |
| **drawn** | the render tier's level of detail, per frame | `studio.get_performance` → `hair.drawn_strands`, `hair.drawn_indices`, `hair.index_budget`, `hair.lod_fraction` |

## Eligible area

`eligibleAreaCm2(S, D)` in `ManualGroom.hpp` gives a description's area without generating it. It runs the same
weighting as root sampling, with density 0 so no root is drawn:

- **Surface.** Triangles of the description's surface class (scalp for head hair, skin for the rest), each weighted
  by its area and the mean density-mask value of its corners.
- **Near guides.** In addition, only triangles within `near_radius_mm` of a guide root, with a smooth falloff.
- **Along guides** (lashes). The length in cm of the polyline through the guide roots. Gaps longer than 3× the
  median spacing (and over 8 mm) are excluded. Density then means strands per cm.

The native test pins `eligibleAreaCm2` to the area the build itself reports. On the reference head the computation
takes a few milliseconds (`count_diagnostics.area_ms`), so it is computed on demand rather than cached. Its inputs
(mask, guides, surface) change with every edit, and a stale cache would give a wrong count.

## Setting a count

`groom.description.set {count: N}` (agent `groom.description`, `count`) works whether or not the description was
ever generated:

1. It computes the eligible area now.
2. It sets `density = N / area`, clamped to 0.1–3000 per cm².
3. It raises `max_strands` to at least N, so the cap cannot silently undercut the request.
4. It replies with `count_diagnostics`: area, density, expected strands, max_strands, estimated points (≈ strands ×
   `cv_count`, plus the other descriptions' points) and the point budget. Under `notes` it states every way the
   request will not be met: a density clamp, or a point budget that would drop strands (with the expected number
   kept). It refuses with `NO_ELIGIBLE_AREA` when the mask is empty or a near- or along-guides description has no
   guides.

The requested count is never changed silently. Strands that are not generated, kept or drawn are visible at the
stage that removed them.

## Point budget

`groom.settings {point_budget}` (100k–8M render points, default 5M) bounds the groom's memory. When the strands'
points exceed it, a deterministic random subset of strands is kept, their widths are scaled by
√(generated / kept) to preserve coverage, and the build warns. Measured on long_curly (60,000 requested strands,
`cv_count` 79, GTX 950M):

| Point budget | Kept | Points | Process RSS | VRAM used (system) | Rebuild |
|---|---|---|---|---|---|
| 2M (old default) | 26,019 | 2.00M | 691 MiB | ~530–580 MiB | 2.7 s |
| 3M | 39,014 | 3.00M | 885 MiB | 784 MiB | 3.4 s |
| 4.5M | 58,508 | 4.50M | 1,149 MiB | 1,032 MiB | 5.3 s |
| 6M | 60,000 | 4.61M | 1,189 MiB | ~930–965 MiB | 4.8 s |

The 5M default keeps the full long_curly groom. Saved documents keep the budget they were saved with.

## Drawn strands (render tiers)

- **Interactive.** An adaptive index budget driven by a p99 frame-time controller (target 28.2 ms, i.e. ≥ 30 FPS
  1 % low). It grows only while frame times allow, so a faster GPU draws more. Its ceiling used to be 165k indices,
  calibrated on an Intel HD 2000, which held long_curly to about 2,000 drawn strands on any GPU. It is now 12M (a
  full groom). GTX 950M, long_curly at 6M points: 42,194 of 60,000 drawn at 78 FPS (1 % low 36, p99 27 ms). At 2M
  points all 26,019 kept strands are drawn at 106 FPS.
- **Balanced.** A fixed 36 % of the strands of each guide: 21,589 of 60,000 at 112 FPS. On a fast GPU the adaptive
  Interactive tier can draw more strands than Balanced.
- **High preview / still capture.** All kept strands: 60,000 at 24 FPS.

The frame-time controller measures the whole frame. While the body cloth simulates (≈ 12 ms a frame before it
rests), Interactive draws fewer strands; once the cloth sleeps, it climbs back within seconds.
