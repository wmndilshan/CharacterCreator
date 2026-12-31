# Motion from video

A video of one person becomes a motion the timeline can use, following the workflow of
[RGB MoCap](https://github.com/toyxyz/toyxyz_RGBMocap): pick the video, trim it, track it, check the tracked video next to
the character, correct it, then place the motion.

## In the editor

1. Drop a video file (`.mp4 .mov .avi .mkv .webm .m4v`) on the window, or open **Animation › Timeline › Video** and enter
   its path.
2. Name the take and set the trim (**From** and **To**, in seconds; *To the end* when **To** is 0).
3. **Track Video** runs in the background, and the editor stays usable. A progress bar shows the stage (*tracking* with a
   percentage, then *solving*), and **Cancel** beside it stops the job. When it finishes, the take is placed at the
   playhead. A 5 s clip takes about 25 s on a laptop CPU. A take tracked again replaces the old one only once the new
   one is complete: a failed or cancelled run leaves it as it was.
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
   - **Edits** correct parts of the take over a time range. They are stored in `take.json` and applied by the next
     **Solve Again**. Remove one and solve again to undo it; the tracking itself is never changed.
     - **Ignore** a body part (head, an arm, a leg, both, or the whole body) where the tracking is wrong or hidden. The
       solver fills it from the frames around it, the posture prior and smoothness.
     - **Plant foot** / **Free foot**: the left or right foot is on, or off, the ground.
     - **Hold in place**: no travel in the range; the path after it carries on from there.
     - **Stands upright**: the performer stands straight in the range. Its ankles-to-neck direction becomes "up" for the
       whole take, for a take that leans or tips over. The line **up from** under CORRECT shows where the solver took
       "up" from.
   - The **quality strip** above the edits shows, over the take:
     - the fit to the video per frame (green within 8 px, amber within 20 px, red beyond, grey where the body was not
       seen);
     - the left and right foot contacts (blue);
     - the edits (outlined) and the playhead.

     Hover it for the time and fit. Click it to start a new edit there, and Shift+click to end it.
   - **Delete Take** removes the take folder. Strips already placed keep their keys.
7. Every take is also a library motion `Video: <name>` (category *Captured*, also on the Motions tab). Click a take card to
   add it at the playhead, or drag it onto a lane. It is then an ordinary NLA strip: you can trim, loop, cross-fade and
   blend it, edit its keys in the Dope Sheet and Graph Editor, or record it into the Motion Graph.

Travel is scaled to the character's leg length (its height, corrected by its leg proportion against the performer's):
a shorter or shorter-legged character covers proportionally less ground with the same steps. The solver has already
locked the travel to the performer's planted feet. Scaling it to other SMPL proportions adds under 2 cm/s of foot slide
(`tests/test_mocap_solver.py`), so the editor does not re-lock it per character.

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
- **World:** gravity (the camera's tilt) comes from the lifter's learned estimate (Phase 4). Without the lifter's weights
  it comes from the standing axis (ankles to neck while the person stands), refined by the plane of the planted feet.
  Frames marked **Stands upright** override both.
- **Feet:** contacts are detected from low, slow heels and toes. A last stage holds contact feet still, on the floor, and
  keeps every foot above it.
- **Output:**
  - upright joint rotations;
  - root travel (x and z from the start) and airborne height (y);
  - contacts and quality measures (fit, foot skate, camera tilt, solve time).

### Phase 3 changes

What limited Phase 2: on front views the error was depth, not the image (walk_front: 78 mm in depth, 28 mm across
the image). Bones were put on the wrong side in depth: thighs 33–40 % of frames, forearms 36 %, and up to 68–75 % for a
single limb seen from the side. MediaPipe's own 3D got the sign wrong at the same rates, so no weighting of it could
fix that.

- **Learned depth** (`mocap/lifter.py`, `mocap/cmu.py`). A temporal convolution in the style of VideoPose3D maps
  27 frames of tracked 2D joints to the centre frame's 3D, in camera space.
  - It has 0.59 M parameters and runs on the CPU: 600 frames (20 s of video) in 0.02 s.
  - It was trained on 1.9 M frames: the CMU motion capture database (2,382 takes) converted to our body, posed on six
    body shapes and seen from random cameras with tracker-like noise.
  - Fourteen subjects are held out, among them every subject in the Phase 3 benchmark.
  - Wrong depth side on the 33 benchmark cases: MediaPipe 16.4 % of bone-frames, the lifter 12.6 %, the two blended
    11.2 %. They fail on different frames, so the solver uses the 50/50 blend.
  - Directions are compared in the torso frame. Comparing them in the camera frame got limbs about 1° closer but
    tipped whole bodies over (a seated take by 27°).
  - Where the 2D limbs move very fast, MediaPipe takes over frame by frame: the lifter's 0.9 s window flattened a
    sprint's leg swing (ankles 68 px off the video).
- **Contacts from the image.** A foot that stays still in the image and is within 0.15 m of the floor counts as
  planted. 3D detection alone found 14–49 % of the true contacts. Combined: precision 0.75–0.97, recall 0.38–0.91.
- **Foot-locked travel** (`mocap/retarget.py`). While a foot is planted, the pelvis moves exactly against it, so the
  foot cannot slide. The fitted path pulls it back over about a second, because stride length from the legs alone
  drifts where their depth is uncertain.
- **Gravity.** The plane of the planted feet replaces the standing axis as "up" only within 10° of it. From one camera
  that plane's tilt in depth is unreliable: 20° let whole takes lean 15–19°.
- **Panning camera** (`track.camera_motion`). The camera's rotation is estimated from the background outside the
  person (feature tracking, homography, rotation), and the take is solved in the first frame's camera. A camera that
  moves along (translates) is not handled.
- **Performer shape.** Estimating the 10 SMPL betas is available (`shape` weight) but off: on the 23 Phase 3 cases
  (random bodies) it did not reduce the error (MPJPE 148 against 144 mm, limbs 23.1° against 23.2°, measured with
  camera-frame lifter directions).
- **Uncertain stretches.** Frames whose fit exceeds three times the take's median (and 20 px) are written to
  `take.json` as `uncertain` and show red on the quality strip.

### Phase 4 changes

What limited Phase 3: the whole-body error (MPJPE) did not move although posture improved. On its 33 cases the error,
with one kind of mistake removed at a time, was:

| Removed | MPJPE mm |
|---|---|
| nothing (Phase 3) | 125.0 |
| the performer's true body shape | 121.9 |
| per-frame heading | 121.1 |
| one rotation for the whole take | 108.9 |
| a rotation per frame | 92.7 |
| everything but posture (PA-MPJPE) | 81.4 |

A constant tilt of the whole take (a wrong "up") cost 16 mm on average and 35–70 mm on dances, and per-frame wobble of
the trunk another 16 mm. The tracking itself was good on most frames (median 2D error 0.07 torso lengths). Gross errors
(beyond 0.35 torso lengths) made up 3.9 % of frames, but 36 % on the side-view turn and 41 % on the front-view
cartwheel.

- **Lifter v2** (`mocap/lifter.py`, `lifter_v2.pt`). The window is 81 frames (2.7 s) instead of 27, with 1.88 M
  parameters. A second output predicts gravity in the camera.
  - The training data was augmented with tracker failures: left and right swapped for 1–20 frames, a limb hidden for
    3–40 frames, outliers and camera roll.
  - It was trained for 40 epochs on the laptop CPU (3.2 h, three processes that prepare batches).
  - On held-out subjects: 71.4 mm, against 75.1 mm for v1. Gravity comes out 4.5° off on average.
  - 600 frames take 0.02 s.
- **Gravity from the lifter.** It replaces the standing axis and the floor plane.
  - On 57 dev and bench cases the average gravity error was: standing axis 11.3°, plane of the feet 7.5°, balance (the
    mass centre over the planted feet) 8.3°, the lifter 5.5°.
  - Every blend of them was worse than the lifter alone (5.5 to 6.4°), so none is used.
  - Without the lifter's weights the solver falls back to the standing axis and the floor plane, as in Phase 3.
- **Torso from the lifter.** The torso's whole orientation is pulled towards the lifter's, frame by frame (weight
  0.5). It gives way on fast frames, more steeply than the joints do: a sprint's ankles were 56 px off the video
  without that.
- **Lifter weight 0.75.** The solver now trusts the lifter's 3D more than MediaPipe's (Phase 3: 0.5).
- **Height under the feet.** Phase 3 cut it hard at 3 cm, so the body popped up 3 cm at every take-off. It now ramps
  smoothly (`a·smoothstep((a − 0.03)/0.06)`) and is exact from 9 cm up, so jumps keep their height. A dead zone that
  never caught up was smoother (jitter 1.77 against 1.88× the truth) but made every jump 4.5 cm lower.
- **Travel smoothing.** The foot-locked travel is smoothed over 2 frames (σ), against the step-to-step speed jumps that
  raised jitter in Phase 3.
- **Lost depth.** Where tracking flips the whole body, the depth from one camera ran away by metres a frame: the
  side-view turn moved 21 m. Stretches faster than 12 m/s, widened by half a second, take their travel and height from
  the frames around them (side-view turn: path error 13.5 → 2.0 m).
- **Stands upright** edit (`edits.py` type `upright`, also through the bridge and the assistant's `correct_take`), and
  the take's gravity source on the take card.

Tried and not kept:

- **MediaPipe's heavy model** as the default tracker.
  - It halves the gross 2D errors on the hard renders (side-view turn 36 → 17 %, front-view cartwheel 41 → 17 %).
  - On the rendered benchmark it lowers MPJPE further, by 5–20 mm (table below).
  - On real videos it fits worse in four of five:
    - pair dance: 8.9 → 18.1 px, feet 9 cm into the floor, a 20° tilt;
    - group dance: feet 19 cm into the floor, contacts on 2 % of frames.
  - It is also 2× slower (450 frames: 42 against 20 s).
  - The full model stays the default; `video_to_clip.py --model <pose_landmarker_heavy.task>` uses the heavy one.
- **Repairing left/right swaps** (a Viterbi pass over swapped and unswapped limb groups, scored on 2D motion and bone
  lengths).
  - Unrestricted, it made gross errors worse: 4.31 → 4.93 % of frames, with false swaps on a spin, a panning run and a
    far-away scramble.
  - Limited to swaps of up to 8 frames, it gained 0.05 % of frames, too little to keep.
- **Balance gravity** (`grav_com`) is still in the solver at weight 0. It was better than the standing axis on turns
  and walks, worse on sitting (the weight rests on the chair) and on runs and jumps (few contact frames).
- **Floor penalty for knees, hands and head** (crawling, floor work): no measurable change on dev or bench (within
  0.5 mm). It was removed.

New measures:

- `jitter_shown`: the acceleration of the body as the editor places it (the lowest foot on the floor plus the air).
  `jitter_ratio` measured the solver's raw pelvis path.
- `detail_ratio`: the acceleration of the joints relative to the pelvis, against the truth's. Below 1 the motion is
  over-smoothed: 0.36–0.63 in Phase 3.
- `up_err_deg`, the error of "up", and `tilt_free_mm`, MPJPE with a single tilt of the take removed.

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

### Phase 3 against Phase 2

`python -m mocap.bench make3` adds 23 cases: seven held-out CMU takes (run, turn with a 180° change of direction, jump
kick, chicken dance, russian dance, sitting down, cartwheel). Each is performed by a body of random shape and rendered
from the front, the side and a three-quarter view; the run and the turn are also filmed by a camera that pans to follow
them. No subject of these takes was used to train the lifter. `eval --solver p2` reproduces Phase 2 (the Phase 2
benchmark gives the same numbers as before). Means:

| Cases | MPJPE mm | PA-MPJPE mm | Limbs ° | Lean ° | Path m | Jitter × | Skate cm/s |
|---|---|---|---|---|---|---|---|
| Phase 2 benchmark (10) | 90.7 / 90.3 | 65.4 / 58.3 | 17.0 / 15.4 | 5.2 / 5.1 | 0.18 / 0.17 | 1.27 / 1.66 | 16.1 / 9.3 |
| Phase 3 held-out (23) | 139.3 / 140.0 | 96.2 / 91.4 | 27.3 / 25.4 | 9.3 / 9.2 | 0.45 / 0.43 | 2.04 / 2.07 | 45.5 / 33.2 |
| **all 33** | **124.6 / 125.0** | **86.9 / 81.4** | **24.2 / 22.4** | **8.1 / 8.0** | **0.37 / 0.35** | **1.81 / 1.95** | **36.6 / 25.9** |

Posture improved: limb directions are closer in 28 of 33 cases, PA-MPJPE is 6 % lower, and the feet slide less in 31 of
33 cases (29 % less on average). The whole-body error (MPJPE, which also counts the body's tilt) did not improve on
average: it is lower in 13 cases and higher in the rest. Walking improves in every view. Dancing gets worse in global
error (dance_front 64 → 78 mm, dance_high 107 → 127 mm, lean 2–3° more), although its posture improves.

Every case, Phase 2 / Phase 3:

| Case | MPJPE mm | PA-MPJPE mm | Limbs ° | Lean ° | Path m | Skate cm/s |
|---|---|---|---|---|---|---|
| dance_back34 | 93 / 104 | 69 / 62 | 19.5 / 16.7 | 5.3 / 7.1 | 0.10 / 0.08 | 14 / 6 |
| dance_front | 64 / 78 | 33 / 29 | 10.1 / 10.6 | 3.4 / 5.1 | 0.08 / 0.03 | 14 / 5 |
| dance_high | 107 / 127 | 58 / 49 | 14.5 / 13.3 | 7.0 / 8.9 | 0.22 / 0.16 | 24 / 17 |
| dance_phone_low | 86 / 100 | 48 / 48 | 14.1 / 13.7 | 7.6 / 8.2 | 0.08 / 0.06 | 11 / 5 |
| dance_side | 120 / 121 | 85 / 83 | 21.7 / 21.2 | 8.2 / 7.8 | 0.08 / 0.07 | 16 / 10 |
| walk_back34 | 88 / 77 | 77 / 69 | 17.4 / 16.2 | 3.5 / 2.6 | 0.34 / 0.30 | 18 / 12 |
| walk_front | 102 / 88 | 87 / 77 | 21.7 / 19.1 | 4.5 / 3.1 | 0.37 / 0.45 | 20 / 12 |
| walk_high | 99 / 88 | 79 / 67 | 19.8 / 16.8 | 4.9 / 4.2 | 0.22 / 0.22 | 16 / 11 |
| walk_phone_low | 102 / 82 | 78 / 67 | 20.1 / 16.9 | 6.5 / 2.8 | 0.32 / 0.33 | 17 / 11 |
| walk_side | 46 / 38 | 41 / 33 | 11.0 / 9.7 | 1.0 / 1.1 | 0.03 / 0.02 | 12 / 4 |
| cartwheel_front | 395 / 400 | 202 / 208 | 48.0 / 50.0 | 43.7 / 42.5 | 1.82 / 1.81 | 77 / 74 |
| cartwheel_side | 122 / 126 | 102 / 93 | 30.2 / 28.4 | 5.0 / 3.3 | 0.06 / 0.08 | 21 / 12 |
| cartwheel_three | 195 / 194 | 136 / 131 | 34.2 / 32.9 | 11.6 / 9.2 | 1.02 / 1.27 | 71 / 76 |
| chicken_front | 74 / 80 | 39 / 38 | 14.1 / 13.2 | 2.6 / 3.8 | 0.10 / 0.10 | 17 / 8 |
| chicken_side | 101 / 104 | 85 / 93 | 25.1 / 25.6 | 2.4 / 2.7 | 0.08 / 0.08 | 13 / 7 |
| chicken_three | 75 / 105 | 47 / 40 | 16.9 / 14.8 | 2.6 / 2.9 | 0.11 / 0.11 | 16 / 10 |
| jumpkick_front | 150 / 146 | 107 / 103 | 29.7 / 28.0 | 4.2 / 5.5 | 0.79 / 0.74 | 21 / 12 |
| jumpkick_side | 155 / 163 | 110 / 105 | 36.2 / 32.8 | 6.6 / 7.5 | 0.21 / 0.23 | 15 / 14 |
| jumpkick_three | 173 / 148 | 109 / 95 | 32.2 / 28.7 | 11.0 / 7.4 | 0.61 / 0.62 | 19 / 11 |
| run_front | 86 / 88 | 76 / 69 | 20.4 / 19.1 | 2.0 / 3.5 | 0.83 / 0.81 | 66 / 24 |
| run_pan | 96 / 109 | 76 / 77 | 22.1 / 22.6 | 4.7 / 4.2 | 1.74 / 0.95 | 207 / 120 |
| run_side | 118 / 114 | 98 / 94 | 29.9 / 29.7 | 6.1 / 5.2 | 0.28 / 0.23 | 128 / 114 |
| run_three | 107 / 98 | 76 / 67 | 21.1 / 19.3 | 5.7 / 5.1 | 0.45 / 0.48 | 65 / 40 |
| russian_front | 130 / 102 | 58 / 55 | 23.1 / 18.8 | 5.9 / 4.1 | 0.21 / 0.23 | 7 / 6 |
| russian_side | 97 / 99 | 75 / 72 | 22.7 / 21.2 | 2.7 / 3.8 | 0.12 / 0.11 | 7 / 4 |
| russian_three | 103 / 103 | 63 / 58 | 19.6 / 18.1 | 4.8 / 4.8 | 0.22 / 0.21 | 8 / 8 |
| sit_front | 124 / 125 | 124 / 123 | 33.5 / 33.5 | 2.6 / 2.9 | 0.07 / 0.07 | 12 / 7 |
| sit_side | 193 / 203 | 116 / 113 | 31.9 / 25.1 | 4.8 / 6.7 | 0.07 / 0.03 | 12 / 4 |
| sit_three | 176 / 182 | 149 / 146 | 37.1 / 36.4 | 2.5 / 2.7 | 0.08 / 0.11 | 19 / 14 |
| turn_front | 68 / 73 | 52 / 49 | 14.4 / 12.5 | 3.0 / 3.8 | 0.10 / 0.09 | 15 / 9 |
| turn_pan | 94 / 86 | 71 / 53 | 21.9 / 14.9 | 6.9 / 7.3 | 0.41 / 0.38 | 43 / 20 |
| turn_side | 295 / 292 | 186 / 172 | 48.6 / 45.4 | 68.0 / 67.6 | 0.69 / 0.74 | 170 / 165 |
| turn_three | 78 / 81 | 57 / 51 | 15.3 / 12.8 | 4.7 / 5.5 | 0.32 / 0.34 | 16 / 6 |

Variants measured on the way (12 representative cases, MPJPE / PA-MPJPE / limbs):

| Variant | Result | Kept? |
|---|---|---|
| Phase 2 | 127 / 95 / 25.8 | |
| Phase 3 without the lifter | 128 / 94 / 25.9 (skate 36 → 30 cm/s) | contacts and travel kept |
| lifter only, camera frame | 146 / 90 / 22.9 | no: whole bodies tip over |
| 50/50 blend, camera frame | 117 / 86 / 22.2 (with the 10° floor limit) | no: sitting tilted 27° |
| 50/50 blend, torso frame | the final solver, before the sprint safeguard | yes |
| sprint safeguard | about +3 mm MPJPE on the benchmark, sprint ankles 68 → 42 px | yes |

Failures that remain:

- **Turn seen from the side** (292 mm, lean 68°). For the first three seconds the performer walks towards the camera
  from 5 m away, and MediaPipe places the shoulders below the hips in the image. The solver follows that tracking (fit
  50–88 px against 3–6 px later) and puts the body nearly horizontal. These frames are now marked uncertain.
- **Cartwheel from the front** (400 mm): upside down and edge-on, the tracking is wrong for most of the motion.
- **Sitting** (124–203 mm): the body floats seated with nothing under it; gravity has no standing frames to come from.
- **Jitter** rose (1.81 → 1.95× the truth's acceleration, walks 1.3 → 1.7×). The foot-locked travel moves the pelvis in
  steps that the 1 s pull-back does not fully smooth.

Comparison videos (`python -m mocap.bench videos --cases ...`) show the original video, then the truth, Phase 2 and
Phase 3 from the front, the side and a three-quarter view, with headings aligned (`<case>/compare_p3.mp4`). They also
show the Phase 3 take on three characters of different height and leg length (`<case>/proportions.mp4`). Both are
made for walk_front, dance_side and the P3 sit, chicken, russian, turn, jump kick and run cases.

Real videos (`python -m mocap.realtest make|eval --videos`, RGB MoCap's local samples, never committed):

| Video | Fit px | Old → new acceleration m/s² | Old → new penetration cm | Notes |
|---|---|---|---|---|
| walking pad | 13 | 7.2 → 8.0 | 0.9 → 0.5 | lean 6.3 → 4.8° |
| treadmill sprint | 31 | 39 → 88 (real leg swing) | 4.2 → 2.2 | knees and ankles 20–41 px |
| dance with turns | 12 | 42 → 9 | 10.4 → 0.5 | back arch in spins exaggerated |
| dance (pair, the dancer on the right) | 8 | 41 → 5.7 | 2.3 → 0.3 | |

Phase 2 → Phase 3 on the same videos (`eval` now compares the two; no ground truth, so these are plausibility measures):

| Video | Fit px | Foot slide cm/s | Penetration cm | Acceleration m/s² | Lean mean ° | Notes |
|---|---|---|---|---|---|---|
| walking pad | 13.7 | 14.4 → 6.8 | 0.5 → 0.8 | 8.0 → 7.3 | 4.8 → 4.0 | contacts on 39 % of frames |
| treadmill sprint | 31.9 | (no contacts) | 2.2 → 2.3 | 88 → 87 | 4.0 → 4.0 | the leg swing is kept (safeguard) |
| dance with turns | 12.7 | 10.4 → 11.2 | 0.5 → 2.1 | 9.0 → 13.9 | 15.1 → 14.5 | more jitter and penetration |
| dance (pair, the dancer on the right) | 6.9 | 14.9 → 12.3 | 0.3 → 1.7 | 5.7 → 6.2 | 13.4 → 12.9 | a foot counts as planted on 99 % of frames: too many contacts |

`artifacts/mocap_real/<case>/compare.mp4` shows each video, the Phase 3 body over it through the solved camera, and the
Phase 2 and Phase 3 solves from the front and the side. The Phase 2 comparison videos are
`artifacts/mocap_bench/<case>/compare_new.mp4`.
Each shows the source, the new body over the video through the solved camera, and the previous and new solves from the
front and the side.

### Phase 4 against Phase 3

`python -m mocap.bench make4` adds 46 cases: 23 CMU takes, each rendered from two of six cameras, with a body of random
shape. The cameras are front, three-quarter, back, low, far, and a handheld one that pans and shakes.

- **Development set** (24 cases, from training subjects): pirouette, jeté, sitting on a stool, jumping jacks, a run with
  a turn, a jump, crawling, a cartwheel, hopping on one foot, a whirl, salsa and a kick. All the tuning was done on it
  and on the 33 earlier cases.
- **Test set** (22 cases, from subjects held out of the lifter's training and never used for tuning): breakdance, a
  bear crawl, a roundhouse kick, a spin, lunges, a scramble on the floor, hopping, a moonwalk, a handspring, a fall and
  the "teapot" pose. It was run once the defaults were fixed.

The 33 cases of Phases 2 and 3 are in the "bench" group. `eval --solver p2|p3` reproduce the earlier phases whatever the
defaults are (`P3W` in `bench.py`). Means:

| Group | Solver | MPJPE mm | Median | PA-MPJPE mm | Limbs ° | Lean ° | Up error ° | Path m | Jitter × | Skate cm/s |
|---|---|---|---|---|---|---|---|---|---|---|
| **Test (22)** | Phase 2 | 184.1 | 111.2 | 85.9 | 26.8 | 16.0 | 18.0 | 0.64 | 2.06 | 41 |
| | Phase 3 | 186.1 | 107.0 | 81.1 | 25.3 | 16.9 | 19.2 | 1.01 | 1.93 | 45 |
| | **Phase 4** | **129.0** | **106.8** | **80.1** | **24.6** | **7.7** | **4.8** | **0.64** | **1.68** | **26** |
| | Phase 4, heavy tracker | 117.0 | 103.9 | 79.8 | 24.9 | 5.9 | 4.4 | 0.65 | 1.21 | 27 |
| Development (24) | Phase 2 | 147.2 | 98.9 | 84.3 | 25.6 | 10.4 | 10.6 | 0.43 | 1.71 | 55 |
| | Phase 3 | 141.0 | 92.1 | 80.1 | 23.7 | 10.3 | 7.3 | 0.62 | 1.84 | 67 |
| | **Phase 4** | **126.6** | **85.2** | **78.7** | **22.9** | **8.0** | **5.9** | **0.41** | **1.61** | **38** |
| | Phase 4, heavy tracker | 106.4 | 85.7 | 70.6 | 21.4 | 5.4 | 6.6 | 0.50 | 1.11 | 34 |
| Bench (33) | Phase 2 | 124.6 | | 86.9 | 24.2 | 8.1 | | 0.37 | 1.81 | 37 |
| | Phase 3 | 125.0 | 103.7 | 81.4 | 22.4 | 8.0 | 8.2 | 0.35 | 1.71 | 26 |
| | **Phase 4** | **114.2** | **96.6** | **80.6** | **21.9** | **7.1** | **5.3** | **0.35** | **1.41** | **25** |

Jitter here is `jitter_shown`. The Phase 2 bench row is the Phase 3 table's, with the older jitter measure.

On the test set, Phase 4 beats Phase 3 in 16 of 22 cases. It does so in 19 of 24 on the development set and 25 of 33
on the bench. Most of the gain is in "up": takes that tipped over are now upright.

- Breakdance from the front: 626 → 240 mm, gravity 122 → 3°.
- A fall seen through a handheld camera: 600 → 189 mm.
- A fall seen from three-quarter: 310 → 126 mm.
- A bear crawl: 224 → 153 mm.
- The bench's high-camera dance: 127 → 68 mm, the Phase 3 regression on dances undone.

Posture alone (PA-MPJPE) changed little, by 1–2 mm.

Every test case:

| Case | MPJPE mm P2 / P3 / P4 | P4 heavy | Lean ° P3 / P4 | Up error ° P3 / P4 | Path m P3 / P4 | Skate cm/s P3 / P4 |
|---|---|---|---|---|---|---|
| bear_low | 178 / 160 / 118 | 114 | 14.5 / 4.6 | 27.5 / 3.5 | 0.21 / 0.29 | 45 / 26 |
| bear_three | 173 / 224 / 153 | 135 | 21.4 / 8.9 | 21.7 / 5.5 | 1.04 / 0.83 | 217 / 108 |
| breakdance_front | 630 / 626 / 240 | 142 | 87.2 / 13.8 | 122.2 / 3.2 | 2.56 / 1.57 | 3 / 7 |
| breakdance_three | 166 / 181 / 173 | 132 | 18.9 / 15.5 | 7.5 / 3.2 | 2.03 / 0.37 | 4 / 5 |
| fall_handheld | 587 / 600 / 189 | 218 | 71.6 / 9.2 | 80.0 / 8.0 | 1.89 / 0.28 | 23 / 17 |
| fall_three | 300 / 310 / 126 | 123 | 34.5 / 5.9 | 32.8 / 1.0 | 0.27 / 0.21 | 8 / 5 |
| handspring_far | 271 / 267 / 246 | 184 | 15.2 / 14.0 | 13.8 / 6.8 | 3.46 / 2.99 | 349 / 47 |
| handspring_front | 401 / 378 / 347 | 265 | 32.6 / 29.1 | 12.1 / 3.8 | 6.04 / 2.92 | 6 / 12 |
| hop_back | 78 / 75 / 61 | 66 | 3.2 / 3.4 | 6.8 / 3.3 | 0.26 / 0.23 | 12 / 15 |
| hop_front | 76 / 92 / 72 | 76 | 5.9 / 2.5 | 7.5 / 4.7 | 0.13 / 0.12 | 14 / 14 |
| lunges_front | 70 / 72 / 73 | 71 | 2.9 / 3.0 | 6.2 / 5.4 | 0.24 / 0.25 | 16 / 17 |
| lunges_low | 106 / 62 / 65 | 60 | 2.4 / 2.5 | 9.0 / 3.0 | 0.04 / 0.04 | 9 / 12 |
| moonwalk_front | 105 / 94 / 96 | 83 | 5.3 / 6.5 | 6.3 / 2.2 | 0.52 / 0.49 | 24 / 24 |
| moonwalk_three | 104 / 96 / 104 | 92 | 4.3 / 7.4 | 0.8 / 3.0 | 0.50 / 0.49 | 40 / 45 |
| roundhouse_front | 109 / 105 / 104 | 102 | 4.7 / 5.1 | 6.3 / 7.0 | 0.54 / 0.56 | 22 / 23 |
| roundhouse_handheld | 126 / 130 / 116 | 154 | 8.6 / 6.8 | 5.4 / 1.8 | 0.50 / 0.48 | 50 / 52 |
| scramble_far | 113 / 107 / 110 | 104 | 6.2 / 7.5 | 2.2 / 8.9 | 0.60 / 0.56 | 56 / 55 |
| scramble_handheld | 106 / 123 / 122 | 122 | 11.7 / 6.8 | 23.3 / 12.7 | 1.11 / 1.01 | 44 / 41 |
| spin_back | 98 / 101 / 87 | 75 | 4.7 / 3.8 | 8.1 / 6.1 | 0.11 / 0.09 | 20 / 20 |
| spin_three | 114 / 107 / 99 | 103 | 7.7 / 5.0 | 6.2 / 5.8 | 0.14 / 0.10 | 25 / 18 |
| teapot_handheld | 65 / 102 / 53 | 54 | 6.8 / 4.2 | 12.5 / 6.7 | 0.05 / 0.05 | 6 / 6 |
| teapot_low | 74 / 82 / 86 | 98 | 2.4 / 3.8 | 4.9 / 0.4 | 0.04 / 0.04 | 4 / 4 |

Worse than Phase 3 by more than 5 mm, in any group:

| Case | Phase 3 → 4 MPJPE mm | Why |
|---|---|---|
| run, front view | 88 → 138 | "up" is right (2°), but the lifter's torso leans the runner forward by 12° on every frame: from the front, its depth of the trunk is uncertain |
| sitting on a stool, three-quarter | 107 → 122 | the lifter's "up" is 8° off where the body rests on the stool |
| sitting down, front and three-quarter | 125 → 139, 182 → 192 | the same; sitting stays unreliable |
| run with a turn (two views) | 98 → 109, 92 → 103 | the lifter's "up" is 10–13° off on these runs, and consistent across frames, so nothing flags it |
| walk, side view | 39 → 50 | still the best case; a slight constant tilt |
| moonwalk three-quarter, russian dance (two views), one-foot hop | 4–8 mm worse | |

Real videos (Phase 2 / 3 / 4; `artifacts/mocap_real/results_p4.json`, no ground truth):

| Video | Fit px | Foot slide cm/s | Penetration cm | Acceleration m/s² | Lean mean ° |
|---|---|---|---|---|---|
| walking pad | 13.1 / 13.7 / 12.8 | 14.4 / 6.8 / 12.0 | 0.5 / 0.8 / 0.7 | 8.0 / 7.3 / 3.3 | 4.8 / 4.0 / 3.6 |
| treadmill sprint | 30.9 / 31.9 / 32.3 | (no contacts) | 2.2 / 2.3 / 2.4 | 88 / 87 / 94 (real leg swing) | 4.0 / 4.0 / 8.7 |
| dance with turns | 11.8 / 12.7 / 13.3 | 10.4 / 11.2 / 11.1 | 0.5 / 2.1 / 1.2 | 9.0 / 13.9 / 7.5 | 15.1 / 14.5 / 10.5 |
| dance, pair (the dancer MediaPipe follows, on the right) | 7.7 / 6.9 / 9.6 | 14.9 / 12.3 / 15.6 | 0.3 / 1.7 / 1.3 | 5.7 / 6.2 / 3.9 | 13.4 / 12.9 / 5.5 |
| group dance, moving camera (new) | 10.6 / 16.1 / 16.1 | 6.3 / 8.6 / 9.1 | 3.1 / 4.6 / 4.8 | 19.5 / 24.1 / 21.8 | 12.4 / 15.0 / 15.9 |

The Phase 3 regressions on real video are undone on the turning dance: acceleration 13.9 → 7.5 m/s², penetration
2.1 → 1.2 cm. Its lean falls from 14.5 to 10.5°, and the pair dance's from 12.9 to 5.5°.

- The walking pad's feet slide more again (6.8 → 12.0 cm/s).
- The sprint leans 4° more.
- The group dance, seven dancers with a moving camera (only rotation is removed), is not handled by any phase.

Videos:

- `python -m mocap.bench videos --solver p4 --cases ...` writes `<case>/compare_phase4.mp4`: the original, then truth,
  Phase 3 and Phase 4 from the front, the side and three-quarter. It also writes `<case>/proportions.mp4`, the Phase 4
  take on three characters of other proportions.
  - Made for breakdance (front), handspring (front), spin (three-quarter), fall (three-quarter), bear crawl
    (three-quarter), roundhouse (handheld), the side-view sit and the front dance.
  - The CMU handspring take is only 1.5 s long.
- `artifacts/mocap_real/<case>/compare_p4.mp4` shows the source, Phase 4 drawn over it, and Phase 3 and Phase 4 from
  the front and the side.
- `tests/demo_mocap_workflow.py` records the editor workflow, now with the take's gravity source
  (`artifacts/demos/mocap_workflow/workflow.mp4`).

### Reliable and unreliable

| Status | Motions and views |
|---|---|
| Reliable | Walking from any view (MPJPE 50–93 mm); running and turning from the side or three-quarter; arm gestures; upright dancing from any of the benchmark views (52–97 mm); spins, lunges, hops and jumps (50–99 mm); the overall uprightness of falls, crawls and breakdance (gravity 1–8° off); foot contacts on a flat floor; a camera that pans or shakes in the hand |
| Weaker | Running seen from the front (the torso leans 12° too far); kicks (76–141 mm); sitting and crouching (115–192 mm; mark a **Stands upright** range if the take tilts); floor work and crawling (79–153 mm); hands (wrist direction only) |
| Not handled | A performer far from the camera facing it, where MediaPipe reads the body as turned away (side-view turn, 251 mm); cartwheels, handsprings and breakdance seen edge-on (117–378 mm: upright now, posture often wrong); several people (MediaPipe follows one, not necessarily the one wanted); a camera that moves along with the performer (only rotation is removed); face, eyes and fingers |

Hands, face and gaze were assessed and not added:

- In full-body footage the face is about 30 px tall and a hand roughly as small, too small for MediaPipe's face blendshapes or
  its 21 hand landmarks to be reliable. Close-up footage would need a separate recording or a crop-and-track pass.
- The head's direction comes from the nose, eye and ear markers; the wrist's from the hand markers (index, pinky,
  thumb).
- Gaze needs the iris, which is a few pixels wide at full-body framing.

## Performance

Measured on the test laptop (8 threads, CPU only, nothing else running):

| Step | Speed |
|---|---|
| Tracking at full resolution (790×1412) | 23 fps |
| Tracking at 960 px (the default) | 27 fps |
| Tracking at 640 px | 28 fps |
| Lifter, 600 frames | v1 0.008 s, v2 0.02 s |
| Heavy tracker (optional), 450 frames | 42 s, against 20 s for the full one |
| Solve, 148 frames | Phase 2 18.5 s, Phase 3 15.9 s |
| Solve, 600 frames (20 s) | Phase 2 27.3 s, Phase 3 30.0 s (28.2 s on the Phase 4 run), Phase 4 27.9 s |

Peak memory for a 600-frame solve is 0.45 GB with Phase 4 (0.35 GB measured in Phase 3, without the second model). There is no GPU and no CUDA requirement. RGB MoCap's reconstruction models
(GVHMR and others) need 3–17 GB of VRAM and CUDA, so they are not used: the target is a GTX 950M with OpenGL 3.3. Solve
time grows slowly with length (spline controls every 0.06 s). Takes longer than about 40 s have not been measured.

## Files

`artifacts/motion/takes/<N>/`:

| File | Content |
|---|---|
| `<N>_f32.bin` | float32 `[frames, 72]` SMPL-24 axis-angle, upright |
| `<N>_root_f32.bin` | float32 `[frames, 3]` travel x, z from the start, airborne height y |
| `landmarks.npz` | the tracking (for **Solve Again**) |
| `frames/f_00000.jpg …` | preview frames (15 fps, 270 px high) with the tracked skeleton |
| `progress.json` | stage and progress while a job runs |
| `frame_fit_px_f32.bin` | float32 `[frames]` fit to the video per frame in px (-1: not seen), for the quality strip |
| `take.json` | fps, frames, trim, quality (also `leg_frac`, `uncertain_ratio`), contacts, `uncertain` ranges, solver settings, corrections (`correct`), edits (`edits`) |

From the command line: `python pipeline/video_to_clip.py <video> --name N --start S --end E`. To solve again:
`--resolve --name N --smooth 0.5 --lock 0`.

## Agent and bridge

- Bridge `cmd.apply` ops:
  - `body.motion.track_video {video_path, name?, start?, end?}` starts a job and returns at once.
  - `body.motion.track_status` returns `{running, stage, progress, seconds}`. When the job is done it also returns
    `{ok, motion, take, duration, frames, tracked_ratio, fit_px, foot_skate_cm_s, camera_tilt_deg}`; the take is loaded on
    the main thread.
  - `body.motion.resolve_take {name, smooth, foot_lock}` re-solves a take.
  - `body.motion.correct_take {name, lean_deg?, roll_deg?, travel?, in_place?, edits?}` corrects one. `edits` replaces
    the take's edits: `{type: ignore, region}`, `{type: plant|free, side}`, `{type: hold}` or `{type: upright}`, each with `start` and `end`
    in seconds. A malformed edit is refused with `INVALID_PARAMS`.
  - `body.motion.cancel_job` stops the running job (`{cancelled}`); its status then reads `stage: cancelled`.
- Agent tools:
  - `animation.track_video` starts a job, polls it and places the take.
  - `animation.correct_take` applies corrections, edits, or a re-solve.

## Tests

- `tests/test_mocap_solver.py` (no GUI) runs the solver, with the Phase 4 defaults, on three benchmark cases and the sprint. It checks posture, jitter,
  foot skate and lean against the old retarget, the joint limits, the mean accuracy, and the sprint's leg fit. It also
  checks that shaped bodies stay smooth meshes and that retargeting to short and long legs adds no foot slide. It skips
  when the benchmark has not been made.
- `pipeline/mocap/edits.py` has a self-check (`python -m mocap.edits`).
- `tests/demo_mocap_workflow.py` is a demonstration, not a test. It records the editor workflow (Video tab, the take
  beside the reference video, the quality strip, an edit, Solve Again, the take's gravity source, the Dope Sheet, Graph Editor and NLA) to
  `artifacts/demos/mocap_workflow/workflow.mp4`, and restores the take it used.
- `tests/test_video_capture.py` (GUI, through the bridge) checks:
  - background tracking with an editor that keeps answering, and the progress bar;
  - the take on the timeline, the reference panel, and dragging a take onto a lane;
  - the bridge job and its status;
  - lean and in-place corrections updating placed strips;
  - the re-solve;
  - Cancel (the take stays as it was), edits (refused when malformed; a planted range becomes a contact, a hold range
    has no travel, an upright range sets the take's "up"; removing them), the per-frame fit file;
  - Delete Take.

  It uses `FB_TEST_VIDEO`, or RGB MoCap's `walking-pad-locomotion.mp4` sample when it is present. Sample videos are never
  committed.

## Limits

- One person, with the whole body in view. A camera that pans or tilts is handled; one that moves along is not.
- Depth travel from a single camera is the least certain output. Use **Travel**, **In place** or a **Hold** edit.
- Solving costs about 15–30 s per take on the CPU.
- Ground truth exists only for rendered benchmark takes (real motion capture on SMPL bodies, tracked from video). The
  real videos have no truth: their numbers are plausibility measures (slide, penetration, acceleration, lean) and the fit
  to the video.
- The Phase 2 walk clip could not be matched to a CMU trial, so it may be among the lifter's training takes. The 23
  Phase 3 cases are held out for certain.
- The lifter's weights and the converted CMU takes are derived from SMPL and stay outside Git. Without them the solver
  uses MediaPipe's 3D alone (Phase 2 accuracy, with the Phase 3 contacts and travel, and "up" from the standing axis).
  They are rebuilt with `python -m mocap.cmu convert`, `python -m mocap.lifter make`, `python -m mocap.lifter train`
  (v1: 45 min) and `python -m mocap.lifter train --v2 --epochs 40 --steps 600` (v2: 3.2 h on the laptop CPU).
- The lifter's "up" is wrong by 10–13° on some runs and by about 8° on seated bodies, and it is confident when it is
  wrong. Use **Stands upright** or **Lean**.
- Every Phase 4 number for the test set comes from rendered SMPL bodies, not real people in clothes. On real videos,
  the heavy tracker that won on renders was worse, so real-video plausibility decided the default tracker.
