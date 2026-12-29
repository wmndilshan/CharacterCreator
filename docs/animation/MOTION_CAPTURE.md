# Motion from video

A video of one person becomes a motion the timeline can use, as in [RGB MoCap](https://github.com/toyxyz/toyxyz_RGBMocap):
pick the video, trim it, track it, check the tracked video next to the character, then place the motion.

## In the editor

1. Drop a video file (`.mp4 .mov .avi .mkv .webm .m4v`) on the window, or open **Animation › Timeline › Video** and enter
   its path.
2. Name the take and set the trim (**From** / **To**, seconds; *To the end* when 0). Short takes track faster: about
   8 s per second of video on a laptop CPU.
3. **Track Video** runs the tracker in the background. The finished take is placed at the playhead.
4. While a take strip is under the playhead (or the Video tab is open), a reference picture sits in the viewport's
   bottom-left corner beside the character: the video with the tracked skeleton (left limbs orange, right limbs green) at
   the playhead, following the strip's trim, speed and repeats.
5. Every take is also a library motion `Video: <name>` (category *Captured*, also on the Motions tab). Click a take card to
   add it at the playhead, or drag it onto a lane. It is then an ordinary NLA strip: trim, loop, cross-fade, blend,
   *Edit keys* for the Dope Sheet and Graph Editor, or record it into the Motion Graph.

The Motion Graph's *Import Video (MediaPipe)* still builds a whole graph from a video (`video_to_motion_graph.py`).

## Pipeline

`pipeline/video_to_clip.py <video> --name N --start S --end E` writes `artifacts/motion/takes/<N>/`:

| File | Content |
|---|---|
| `<N>_f32.bin` | float32 `[frames, 72]` SMPL-24 axis-angle, the format `MotionPlayer::loadMocapWithRoot` reads |
| `<N>_root_f32.bin` | float32 `[frames, 3]` grounded root offset |
| `frames/f_00000.jpg …` | preview frames (15 fps, 270 px high) with the tracked skeleton |
| `take.json` | fps, frames, duration, trim, `tracked_ratio`, preview frame rate and count |

Tracking is MediaPipe PoseLandmarker (`assets/models/pose_landmarker_full.task`) on the CPU, retargeted to SMPL-24 by
`retarget_mp33_to_smpl24` in `video_to_motion_graph.py`. RGB MoCap's reconstruction models (GVHMR and others) need CUDA and
are not used: the target is a GTX 950M with OpenGL 3.3.

## Agent and bridge

- Bridge: `cmd.apply` op `body.motion.track_video` `{video_path, name?, start?, end?}` returns `{motion, take, duration,
  frames, tracked_ratio}`. It runs while the call waits.
- Agent: `animation.track_video` tracks a take and places it on the timeline.

## Tests

`tests/test_video_capture.py` (GUI, through the bridge) uses `FB_TEST_VIDEO`, or RGB MoCap's
`walking-pad-locomotion.mp4` sample when it is present, and skips otherwise. Sample videos are never committed.

## Limits

- One person, whole body in view. A take with `tracked_ratio` below 0.8 lost the person often (shown in orange on its card).
- No foot-contact cleanup or *stay in place* yet (RGB MoCap's Motion Correction). Use strip trim and the Graph Editor.
- Tracking blocks a bridge call for its whole length. Agents should track a few seconds at a time.
