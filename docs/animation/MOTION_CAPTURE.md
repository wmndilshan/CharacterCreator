# Motion from video

A video of one person becomes a motion the timeline can use, following the workflow of
[RGB MoCap](https://github.com/toyxyz/toyxyz_RGBMocap): pick the video, trim it, track it, check the tracked video next to
the character, correct it, then place the motion.

## In the editor

1. Drop a video file (`.mp4 .mov .avi .mkv .webm .m4v`) on the window, or open **Animation › Timeline › Video** and enter
   its path.
2. Name the take and set the trim (**From** and **To**, in seconds; *To the end* when **To** is 0).
3. **Track Video** runs in the background, and the editor stays usable. A progress bar shows the stage (*tracking* with a
   percentage, then *solving*). When it finishes, the take is placed at the playhead. A 5 s clip takes about 25 s on a
   laptop CPU.
4. While a take strip is under the playhead (or the Video tab is open), a reference picture sits in the viewport's
   bottom-left corner beside the character. It shows the video with the tracked skeleton (left limbs orange, right limbs
   green) at the playhead, and follows the strip's trim, speed and repeats.
5. Each take card shows the length, the share of frames tracked and **fit**. Fit is the median distance in pixels between
   the solved body and the tracked joints. Above about 25 px the solve does not match the video, and the card turns
   orange.
6. **CORRECT** (below the take list) acts on the selected take:
   - These apply immediately. Strips of the take already on the timeline update.
     - **Lean** tilts the whole performance forwards (+) or back, for a camera pitch the solver missed.
     - **Roll** tilts it sideways.
     - **Travel** scales the distance covered.
     - **In place** removes the travel.
   - **Smooth** and **Foot lock**, then **Solve Again**, fit the saved tracking again in the background, with no
     re-tracking:
     - **Smooth** below 1 follows fast moves more closely; above 1 removes more jitter.
     - **Foot lock** 0 turns contact locking off, for example on a treadmill.
   - **Delete Take** removes the take folder. Strips already placed keep their keys.
7. Every take is also a library motion `Video: <name>` (category *Captured*, also on the Motions tab). Click a take card to
   add it at the playhead, or drag it onto a lane. It is then an ordinary NLA strip: you can trim, loop, cross-fade and
   blend it, edit its keys in the Dope Sheet and Graph Editor, or record it into the Motion Graph.

Travel is scaled to the character's height: a shorter character covers proportionally less ground with the same steps.

## How a take is solved (pipeline/mocap)

`pipeline/video_to_clip.py` → `mocap/track.py` (MediaPipe PoseLandmarker, CPU, frames scaled to 960 px) →
`mocap/solve.py` (`solve_take`).

The solver fits the whole take at once rather than retargeting frame by frame:

- **Parameters:** every joint trajectory is a cubic B-spline over time (a knot every 0.06 s). There are Euler angles in the
  editor's own order (`Rx·Ry·Rz`) for limited joints, 6D rotations for the pelvis and shoulders, the pelvis path in camera
  space, and the focal length.
- **Data terms:**
  - the 2D image landmarks, projected through the estimated camera with a robust Geman-McClure loss;
  - MediaPipe's 3D landmark directions, compared in each body's own hip and shoulder frame (only posture is taken from
    them).
- **Body terms:**
  - anatomical limits (knee and elbow are hinges);
  - spine sharing;
  - a light rest prior on joints the video sees poorly;
  - acceleration smoothness on markers, rotations and the pelvis path.
- **Fast motion:** smoothing yields where the 2D landmarks (accurate to a few pixels) show limbs really accelerating, so a
  sprint's leg swing is not flattened.
- **World:** gravity is estimated from the standing axis (ankles to neck while the person stands), which gives the
  camera's tilt.
- **Feet:** contacts are detected from low, slow heels and toes. A last stage holds contact feet still, on the floor, and
  keeps every foot above it.
- **Output:**
  - upright joint rotations;
  - root travel (x and z from the start) and airborne height (y);
  - contacts and quality measures (fit, foot skate, camera tilt, solve time).

### What caused the unnatural movement before

The old path (`retarget_mp33_to_smpl24`) had five problems:

1. It took MediaPipe's 3D world landmarks at face value. Their frame is neither aligned with the camera nor with gravity
   (7–10° off per take), so camera pitch became body lean.
2. Its joint-limit clamp decomposed rotations as `ZYX` while the editor uses `XYZ`, so limits clamped the wrong axes.
3. MediaPipe's depth is its weakest part: arm directions are 10–29° off in the torso frame. The old path used it alone and
   ignored the far more accurate 2D landmarks.
4. It produced no travel and no foot contacts, and 3–8× the jitter of real motion.
5. The editor applied the heading fix to the root rotation but not to the travel (`loadMocapWithRoot`), so travel went the
   wrong way for takes facing away from +Z.

## Accuracy

Benchmark (`python -m mocap.bench make|eval` in `pipeline/`): real CMU motion capture (a walk and a dance), skinned on
SMPL, rendered from 5 cameras and tracked by MediaPipe exactly like a video. Each cell shows old / new.

| Case | MPJPE mm | PA-MPJPE mm | Lean ° | Jitter × truth | Foot skate cm/s |
|---|---|---|---|---|---|
| dance_back34 | 97 / 93 | 72 / 69 | 4.4 / 5.3 | 7.86 / 0.71 | 17 / 14 |
| dance_front | 55 / 64 | 35 / 33 | 3.6 / 3.4 | 0.86 / 0.63 | 16 / 14 |
| dance_high | 182 / 107 | 58 / 58 | 16.6 / 7.0 | 1.16 / 0.80 | 26 / 24 |
| dance_phone_low | 86 / 86 | 54 / 48 | 6.4 / 7.6 | 0.92 / 0.61 | 15 / 11 |
| dance_side | 92 / 120 | 84 / 85 | 3.5 / 8.2 | 3.36 / 0.88 | 133 / 16 |
| walk_back34 | 97 / 88 | 83 / 77 | 5.7 / 3.5 | 2.64 / 2.73 | 29 / 18 |
| walk_front | 124 / 102 | 83 / 87 | 4.8 / 4.5 | 1.62 / 1.62 | 25 / 20 |
| walk_high | 174 / 99 | 74 / 79 | 14.2 / 4.9 | 3.03 / 1.67 | 51 / 16 |
| walk_phone_low | 98 / 102 | 82 / 78 | 3.2 / 6.5 | 1.82 / 1.30 | 31 / 17 |
| walk_side | 69 / 46 | 53 / 41 | 4.4 / 1.0 | 4.38 / 1.77 | 41 / 12 |
| **mean** | **107.5 / 90.7** | **67.8 / 65.4** | **6.7 / 5.2** | **2.77 / 1.27** | **38.1 / 16.1** |

Travel error falls from 0.49 m to 0.18 m on average. Limb direction error is 17.6° before and 17.0° after.

Three of the ten cases got worse. dance_side, dance_front and walk_phone_low lose global accuracy: the solved lean is
wrong by a few more degrees there.

The MediaPipe heavy model was tried and is worse on this benchmark (PA-MPJPE 81 mm, jitter 6×), so the full model stays.

Real videos (`python -m mocap.realtest make|eval --videos`, RGB MoCap's local samples, never committed):

| Video | Fit px | Old → new acceleration m/s² | Old → new penetration cm | Notes |
|---|---|---|---|---|
| walking pad | 13 | 7.2 → 8.0 | 0.9 → 0.5 | lean 6.3 → 4.8° |
| treadmill sprint | 31 | 39 → 88 (real leg swing) | 4.2 → 2.2 | knees and ankles 20–41 px |
| dance with turns | 12 | 42 → 9 | 10.4 → 0.5 | back arch in spins exaggerated |
| dance (pair, left dancer) | 8 | 41 → 5.7 | 2.3 → 0.3 | |

The comparison videos are `artifacts/mocap_bench/<case>/compare_new.mp4` and `artifacts/mocap_real/<case>/compare.mp4`.
Each shows the source, the new body over the video through the solved camera, and the previous and new solves from the
front and the side.

### Reliable and unreliable

| Status | Motions and views |
|---|---|
| Reliable | Walking and dancing seen from the side or three-quarter view; arm gestures; upright posture; foot contacts on a flat floor; sprints after the fast-motion change |
| Weaker | Front views of walking (depth travel and leg crossing are ambiguous); steep cameras (gravity estimated 10–12° short on a 32° pitch); torso lean in fast spins; hands (wrist direction only, no fingers) |
| Not handled | Several people (MediaPipe follows one of them, not necessarily the one wanted: trim or crop the video); a moving camera (its motion becomes body travel); lying or crawling (gravity comes from standing); face, eyes and fingers |

Face capture was not added. In full-body footage the face is about 30 px tall, too small for MediaPipe's blendshapes to be
reliable. The head's direction comes from the nose, eye and ear markers.

## Performance

Measured on the test laptop (8 threads, CPU only):

| Step | Speed |
|---|---|
| Tracking at full resolution (790×1412) | 23 fps |
| Tracking at 960 px (the default) | 27 fps |
| Tracking at 640 px | 28 fps |
| Solve, 148 frames | 20 s (old retarget: 0.7 s) |
| Solve, 600 frames | 29 s |

Peak memory is about 0.4 GB. There is no GPU and no CUDA requirement. RGB MoCap's reconstruction models (GVHMR and others)
need 3–17 GB of VRAM and CUDA, so they are not used: the target is a GTX 950M with OpenGL 3.3.

## Files

`artifacts/motion/takes/<N>/`:

| File | Content |
|---|---|
| `<N>_f32.bin` | float32 `[frames, 72]` SMPL-24 axis-angle, upright |
| `<N>_root_f32.bin` | float32 `[frames, 3]` travel x, z from the start, airborne height y |
| `landmarks.npz` | the tracking (for **Solve Again**) |
| `frames/f_00000.jpg …` | preview frames (15 fps, 270 px high) with the tracked skeleton |
| `progress.json` | stage and progress while a job runs |
| `take.json` | fps, frames, trim, quality, contacts, solver settings, corrections (`correct`) |

From the command line: `python pipeline/video_to_clip.py <video> --name N --start S --end E`. To solve again:
`--resolve --name N --smooth 0.5 --lock 0`.

## Agent and bridge

- Bridge `cmd.apply` ops:
  - `body.motion.track_video {video_path, name?, start?, end?}` starts a job and returns at once.
  - `body.motion.track_status` returns `{running, stage, progress, seconds}`. When the job is done it also returns
    `{ok, motion, take, duration, frames, tracked_ratio, fit_px, foot_skate_cm_s, camera_tilt_deg}`; the take is loaded on
    the main thread.
  - `body.motion.resolve_take {name, smooth, foot_lock}` re-solves a take.
  - `body.motion.correct_take {name, lean_deg?, roll_deg?, travel?, in_place?}` corrects one.
- Agent tools:
  - `animation.track_video` starts a job, polls it and places the take.
  - `animation.correct_take` applies corrections or a re-solve.

## Tests

- `tests/test_mocap_solver.py` (no GUI) runs the solver on three benchmark cases and the sprint. It checks posture, jitter,
  foot skate and lean against the old retarget, the joint limits, the mean accuracy, and the sprint's leg fit. It skips
  when the benchmark has not been made.
- `tests/test_video_capture.py` (GUI, through the bridge) checks:
  - background tracking with an editor that keeps answering, and the progress bar;
  - the take on the timeline, the reference panel, and dragging a take onto a lane;
  - the bridge job and its status;
  - lean and in-place corrections updating placed strips;
  - the re-solve;
  - Delete Take.

  It uses `FB_TEST_VIDEO`, or RGB MoCap's `walking-pad-locomotion.mp4` sample when it is present. Sample videos are never
  committed.

## Limits

- One person, with the whole body in view, and a static camera.
- Depth travel from a single camera is the least certain output. Use **Travel** or **In place**.
- Solving costs about 15–30 s per take on the CPU, where the old retarget took under 1 s.
- If the editor quits while a job runs, the exit waits for the job to finish.
- Corrections are global, for the whole take. Per-range fixes are made with strip trim and the Graph Editor.
