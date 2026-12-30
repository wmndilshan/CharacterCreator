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
- **World:** gravity is estimated from the standing axis (ankles to neck while the person stands), which gives the
  camera's tilt.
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
| dance (pair, left dancer) | 8 | 41 → 5.7 | 2.3 → 0.3 | |

Phase 2 → Phase 3 on the same videos (`eval` now compares the two; no ground truth, so these are plausibility measures):

| Video | Fit px | Foot slide cm/s | Penetration cm | Acceleration m/s² | Lean mean ° | Notes |
|---|---|---|---|---|---|---|
| walking pad | 13.7 | 14.4 → 6.8 | 0.5 → 0.8 | 8.0 → 7.3 | 4.8 → 4.0 | contacts on 39 % of frames |
| treadmill sprint | 31.9 | (no contacts) | 2.2 → 2.3 | 88 → 87 | 4.0 → 4.0 | the leg swing is kept (safeguard) |
| dance with turns | 12.7 | 10.4 → 11.2 | 0.5 → 2.1 | 9.0 → 13.9 | 15.1 → 14.5 | more jitter and penetration |
| dance (pair, left dancer) | 6.9 | 14.9 → 12.3 | 0.3 → 1.7 | 5.7 → 6.2 | 13.4 → 12.9 | a foot counts as planted on 99 % of frames: too many contacts |

`artifacts/mocap_real/<case>/compare.mp4` shows each video, the Phase 3 body over it through the solved camera, and the
Phase 2 and Phase 3 solves from the front and the side. The Phase 2 comparison videos are
`artifacts/mocap_bench/<case>/compare_new.mp4`.
Each shows the source, the new body over the video through the solved camera, and the previous and new solves from the
front and the side.

### Reliable and unreliable

| Status | Motions and views |
|---|---|
| Reliable | Walking from any view (MPJPE 38–88 mm); running and turning from the side or three-quarter; arm gestures; upright dancing seen from the front or side; foot contacts on a flat floor; a camera that pans to follow the performer |
| Weaker | Dancing in global tilt (2–3° more lean than Phase 2 on the benchmark dances); jumps and kicks (130–165 mm); sitting and crouching (gravity has no standing frames); fast spins (torso lean); hands (wrist direction only) |
| Not handled | A performer far from the camera (about 1/6 of the frame height) facing it, where MediaPipe confuses shoulders and hips; cartwheels and other upside-down motion seen edge-on; several people (MediaPipe follows one, not necessarily the one wanted); a camera that moves along with the performer (only rotation is removed); lying and crawling; face, eyes and fingers |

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
| Lifter, 600 frames | 0.02 s |
| Solve, 148 frames | Phase 2 18.5 s, Phase 3 15.9 s |
| Solve, 600 frames (20 s) | Phase 2 27.3 s, Phase 3 30.0 s |

Peak memory for a 600-frame solve is 0.35 GB. There is no GPU and no CUDA requirement. RGB MoCap's reconstruction models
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
    the take's edits: `{type: ignore, region}`, `{type: plant|free, side}` or `{type: hold}`, each with `start` and `end`
    in seconds. A malformed edit is refused with `INVALID_PARAMS`.
  - `body.motion.cancel_job` stops the running job (`{cancelled}`); its status then reads `stage: cancelled`.
- Agent tools:
  - `animation.track_video` starts a job, polls it and places the take.
  - `animation.correct_take` applies corrections, edits, or a re-solve.

## Tests

- `tests/test_mocap_solver.py` (no GUI) runs the solver on three benchmark cases and the sprint. It checks posture, jitter,
  foot skate and lean against the old retarget, the joint limits, the mean accuracy, and the sprint's leg fit. It also
  checks that shaped bodies stay smooth meshes and that retargeting to short and long legs adds no foot slide. It skips
  when the benchmark has not been made.
- `pipeline/mocap/edits.py` has a self-check (`python -m mocap.edits`).
- `tests/demo_mocap_workflow.py` is a demonstration, not a test. It records the editor workflow (Video tab, the take
  beside the reference video, the quality strip, an edit, Solve Again, the Dope Sheet, Graph Editor and NLA) to
  `artifacts/demos/mocap_workflow/workflow.mp4`, and restores the take it used.
- `tests/test_video_capture.py` (GUI, through the bridge) checks:
  - background tracking with an editor that keeps answering, and the progress bar;
  - the take on the timeline, the reference panel, and dragging a take onto a lane;
  - the bridge job and its status;
  - lean and in-place corrections updating placed strips;
  - the re-solve;
  - Cancel (the take stays as it was), edits (refused when malformed; a planted range becomes a contact, a hold range
    has no travel; removing them), the per-frame fit file;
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
  uses MediaPipe's 3D alone (Phase 2 accuracy, with the Phase 3 contacts and travel). They are rebuilt with
  `python -m mocap.cmu convert`, `python -m mocap.lifter make` and `python -m mocap.lifter train` (several hours of
  conversion in four processes, then 45 min of training on the laptop CPU).
