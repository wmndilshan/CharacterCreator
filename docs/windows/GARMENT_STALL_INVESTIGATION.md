# Garment / frame stall investigation

Machine: Windows 10, MinGW GCC 12.2, GTX 950M (4 GiB) laptop, 4 cores / 8 threads. All figures below come from
`studio.get_performance` windows of 8–20 s on the release build. The probe scripts were session-local and are not
part of the test suite. The suite's own record is `tests/test_garment.py` check H plus its `H_detail` diagnostics.

## Symptom

- `tests/test_garment.py` check H requires the editor to keep ≥ 60 % of idle mean FPS while a clo3d
  "Fit (final)" runs. Standalone it passed (63–64 %). In one `run_all` it failed at 53 % with a single 400 ms frame.
- Away from the garment suite, the default scene (body, tee + jeans, long curly hair) showed 80–190 ms frames every
  few seconds while nothing moved.

## What the instrumentation showed

`studio.get_performance` now lists the five slowest frames of a window with their CPU stages, main-thread CPU time
and page faults (`cpu.slowest`).

1. **The body cloth was the whole cost.** Toggling "Cloth On" off in the default scene took the frame rate from
   63–64 FPS to 253–259 FPS. The 1 % low went from 20–54 to 95–148, and the worst frame from 147 ms to 7–36 ms. With
   the cloth on, every slow frame was inside `body.cloth.body_collision` (`.project` or `.post`). The per-garment
   (non-live) cloth cost about 12 ms per frame even though the body was static.
2. **The idle cloth never came to rest.** A per-frame measure of the solved drape (`cloth.jitter_*`, `cloth.drift_*`)
   showed the undriven tee and jeans jittering 0.4–1.6 mm per frame. Their mean shape wandered 4–7 mm per 0.2 s, and
   every 3–5 s it popped by 35–50 mm (p99 of vertices). Each garment did this on its own.
3. **Cause: variable-timestep Verlet.** The non-live step integrated with the measured frame time (clamped to
   1/240–1/20 s). Verlet carries velocity as `p − q`, which assumes a constant step. Every frame-time change
   injected energy, and each slow frame (50 ms after clamping) applied a gravity displacement 9× larger per
   substep. More iterations, more damping or more substeps only reduced the jitter; none removed it.
4. **Not OpenMP oversubscription.** With the cloth awake, `OMP_NUM_THREADS` = 4 or 3 slowed `project` (mean 5.8 → 8.2
   → 10.1 ms) but did not remove the 100–200 ms frames. The hair simulation is off by default
   (`physicsOn = false`), so its OpenMP team is not a competitor at idle.

## Fixes (commit `fix(cloth): fixed-timestep body cloth with rest sleep`)

- **Fixed timestep.** The cloth advances in identical 1/60 s ticks from an accumulator. A second catch-up tick runs
  only while ticks cost < 4 ms; otherwise an expensive cloth would spiral into two ticks every frame, halving the
  frame rate in the three-garment studio scene. A backlog is dropped, never replayed as one jump.
- **Rest sleep.** While every input of the step is unchanged, the step is skipped and the last solved shape stays
  on screen. The inputs are the body pose, the garments, the cloth settings, wind and grab, captured by a signature
  plus a wake epoch that every garment edit bumps. The cloth must also have stopped going anywhere: the 12-tick mean
  shape stays within 1.5 mm (p99) and 6 mm (max) of the shape where the streak began, for 5 windows. Any change
  wakes it on that frame. Collision and simulation are never disabled while anything can move the cloth.
- **Bridge controls for comparison.** `body.cloth.config` accepts `fixed_step`, `rest_sleep`, `rest_p99_mm`,
  `rest_max_mm`, `rest_window` and `rest_calm_windows`. The environment variables `FB_CLOTH_VARIABLE_DT=1` and
  `FB_NO_CLOTH_SLEEP=1` restore the old behaviour.

## Results

Default scene, idle:

| | Old (variable dt) | Fixed step, sleep off | Fixed step + sleep (default) |
|---|---|---|---|
| Mean FPS | ~61 | 59–71 | **~214** |
| Cloth ms / frame | ~12.5 | 10–13 | **0.06** |
| Frames > 50 ms per 8 s | 1–4 | 1–4 | **0** |
| Drape jitter (mean, mm/frame) | 0.4–0.9 | ~0.07 | (asleep) |
| Mean-shape drift (p99) | 4.3–6.9 mm / window, pops 35–50 mm | 0.4–0.9 mm, no pops | (asleep) |

Waking: a cloth setting change woke the cloth by the first 0.1 s sample in each of 4 trials. It slept again
1.3–2.3 s later.

Garment suite (`tests/test_garment.py`, same build):

| | Old behaviour | New |
|---|---|---|
| Result | 15/15 | 15/15 |
| Fit-window FPS (1 % low) | 21.4 (11.7) | 21.9 (16.0) |
| Fit-window worst frame | 85 ms | 63 ms |
| Idle-window FPS | 33.9 | 34.7 |
| H ratio | 0.63 | 0.63 |
| Idle drape jitter | 1.62 mm/frame | 0.06 mm/frame |

The 60 % threshold of check H is unchanged.

## Open findings

- **Awake-cloth spikes remain.** While the cloth simulates (sleep off, or settling after a change), about one frame
  in 10–20 s still takes 100–200 ms. The stage varies (`body_collision.project`, `post_seam_collision`, sometimes
  outside the cloth), and smaller OpenMP teams did not remove it. It is not attributed yet. Candidates are
  system-level scheduling or power management under sustained all-core load on this laptop. It matters during
  animation and while garments settle.
- **The layered studio outfit rests just above the bound.** In the garment suite's idle window, the three-garment
  outfit (blouse, jeans, skirt) drifts 1.6 mm (p99), against the 1.5 mm bound, so it does not sleep there. The bound
  was calibrated on the default outfit and has not been tuned to make this scene sleep.
- **Check H's denominator can move.** If the cloth does sleep during H's idle window, idle FPS rises steeply and
  the fit/idle ratio falls with no slowdown during the fit. Comparing absolute fit-window figures across builds,
  which `H_detail` records, guards against misreading that.
- **Classification of the earlier failure.** The 400 ms frame in the earlier `run_all` matches the variable-timestep
  pop pattern (a slow frame followed by a 9× gravity step), but it was not reproduced after the fix and cannot be
  proven to be that event. On the final build, the suite passed 15/15 with the new defaults and 15/15 with the old
  behaviour restored (`FB_CLOTH_VARIABLE_DT=1 FB_NO_CLOTH_SLEEP=1`); those two runs are the table above. One earlier
  run, on an intermediate build, aborted at step F with `CONTROL_OCCLUDED` (the inspector click target). That is a
  UI-automation failure unrelated to frame pacing, classified FLAKY. Two passing runs do not show the stall is gone:
  the original failure was intermittent, so the suite should keep running in the regression set.
