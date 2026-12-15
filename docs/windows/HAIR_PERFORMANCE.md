# Hair performance on Windows (GTX 950M)

Measured on the development laptop: Windows 10, MinGW GCC 12.2 release build, NVIDIA GeForce GTX 950M (4 GiB,
reported by the editor's own GL context, not a hint), 4 cores / 8 threads. Every figure comes from the editor's
`studio.get_performance`. Nothing here was estimated.

Reproduce with:

```
python tests/bench_hair_scenes.py            # -> artifacts/bench/hair_scenes/report.json, report.md, captures/
```

Each scene starts from the style builder: no wind, cloth defaults, the face camera at −35°. It is set up, settled for
6 s, then measured over 3 windows of 8 s. FPS is the mean of the window means; 1 % low, p99 and max are the worst
window's values. VRAM is the system-wide amount in use (NVX counter).

The table was measured at commit e1dd5dd. The later collision fix (11a3e5b) changes strand geometry, not how many
strands or points are drawn: for the 60k-strand long curly groom, 4,672,199 points instead of 4,668,954 (+0.07 %),
and a build time of 1.92 s instead of 1.93 s. The table was not remeasured.

## Ten scenes

| Scene | FPS | 1 % low | p99 ms | max ms | > 50 ms | Strands kept | Drawn | RSS MiB | VRAM MiB | Cloth |
|---|---|---|---|---|---|---|---|---|---|---|
| Procedural long_curly, Interactive | 147.7 | 77.8 | 12.8 | 13.1 | 0 | 17,401 | 17,401 | 498 | 364 | asleep, 0.09 ms |
| Procedural bob_bangs, Interactive | 104.8 | 54.7 | 18.2 | 18.4 | 0 | 71,106 | 71,106 | 474 | 342 | asleep |
| Procedural wavy_shoulder, Interactive | 134.4 | 70.3 | 14.2 | 14.4 | 0 | 22,367 | 22,367 | 479 | 351 | asleep |
| Procedural long_straight_layered, Interactive | 162.0 | 72.9 | 11.6 | 25.8 | 0 | 16,409 | 16,409 | 475 | 351 | asleep |
| Guide groom long_curly (5M points), Interactive | 73.5 | 37.6 | 26.4 | 27.3 | 0 | 60,000 | 41,228 | 1,223 | 888 | asleep |
| Guide groom long_curly, Balanced | 112.3 | 58.6 | 17.0 | 17.2 | 0 | 60,000 | 21,589 | 1,202 | 877 | asleep |
| Guide groom long_curly, High preview | 24.1 | 12.1 | 82.1 | 82.3 | 15 | 60,000 | 60,000 | 1,266 | 906 | asleep |
| Guide groom long_curly, Interactive, cloth kept awake | 84.9 | 19.8 | 22.8 | 125.9 | 1 | 60,000 | 21,494 | 1,358 | 912 | awake, 8.3 ms |
| Guide groom long_curly, Interactive, hair wind 3 m/s | 73.9 | 37.9 | 26.3 | 26.6 | 0 | 60,000 | 44,093 | 1,324 | 890 | asleep |
| Guide groom long_curly, Interactive, hairline close-up | 72.0 | 37.1 | 26.8 | 27.2 | 0 | 60,000 | 25,038 | 1,306 | 878 | asleep |

Reading the table:

- **Interactive adapts to the frame.** Its index budget follows a p99 frame-time target of 28.2 ms (≥ 30 FPS 1 %
  low). Procedural styles fit entirely, so every kept strand is drawn at 105–162 FPS. The 60k-strand curly groom
  settles at about 41k drawn and p99 26–27 ms, exactly where the controller aims. In the close-up the ribbon path
  costs more per strand, so it draws fewer (25k).
- **Cloth awake versus asleep.** With the body cloth simulating (rest sleep off), the cloth costs 8.3 ms a frame,
  the hair controller drops to 21k drawn strands, and a 126 ms stall appeared (see
  [GARMENT_STALL_INVESTIGATION.md](GARMENT_STALL_INVESTIGATION.md)). With the cloth asleep (the default once it
  settles) it costs 0.1–0.4 ms.
- **High preview is not interactive for this groom.** It draws all 60,000 strands (9.3M indices) at 24 FPS. It is
  meant for stills and inspection.
- **The wind scene's cost is not established.** The run set `hair.wind on, 3 m/s` and measured no FPS change. This
  benchmark did not verify that the strands moved, so it makes no claim about the cost of hair physics.

## Before and after this branch (same machine, same scene)

| | Before | After |
|---|---|---|
| Default scene idle FPS (body, tee + jeans, procedural long_curly) | ~61, stalls 80–190 ms every few s | ~214 with the cloth asleep, no frame > 50 ms |
| long_curly guide groom: strands kept (point budget default) | 26,019 of 60,000 (2M) | 60,000 of 60,000 (5M) |
| long_curly guide groom: drawn in Interactive | ~2,030 (165k-index ceiling) | ~41,000 (frame-time controlled) |
| Memory for that groom (RSS / VRAM in use) | ~0.69 GiB / ~0.53 GiB | ~1.2 GiB / ~0.89 GiB |

The memory increase is the price of keeping all 60,000 curly strands. `groom.settings {point_budget}` trades it
back. At 2M the groom uses the old memory and keeps 26k strands; the build reports the drop.

## Memory per point

The renderer stores 40-byte vertices: two ribbon vertices and one line vertex per curve point, about 140 bytes per
point on the GPU including indices. The long_curly groom at 4.61M points measured about +0.45 GiB VRAM and
+0.5 GiB RSS over the 2M-point build.

## Controls

| Setting | Where | Effect |
|---|---|---|
| Render tier | `render.quality` (Interactive, Balanced, High preview, Still capture), viewport | How many kept strands are drawn |
| Point budget | `groom.settings {point_budget}` 100k–8M (default 5M) | How many generated strands are kept; memory |
| Index budget pin | env `FBH_FIXED_BUDGET=1`, `FBH_IDX_BUDGET=<n>` | Disables / pins the Interactive controller (diagnostics) |
| Cloth rest sleep | `body.cloth.config {rest_sleep}`, env `FB_NO_CLOTH_SLEEP=1` | Off: the cloth simulates every frame |
| Cloth timestep | `body.cloth.config {fixed_step}`, env `FB_CLOTH_VARIABLE_DT=1` | Off: the old variable-dt step (comparison only) |
