# Work of others that shaped this code

Bundled libraries are listed in [app/third_party/README.md](../app/third_party/README.md). This page names projects whose
design we followed without bundling them.

## GNM: dense landmarks and body proportions

`pipeline/photo_warp.py` runs the small landmark model of [GNM](https://github.com/google/GNM) (Google, Apache 2.0) when it is
installed, and `tools/body_proportions.py` reads bone lengths and soft-tissue shapes from GNM Body (Apache 2.0) onto our body.
Neither model is bundled. GNM's own shape network was tried and not adopted: on five scanned people it was 1.56 mm from the scan
with one photo, our estimate 0.94 mm.

## RGB MoCap: video capture workflow

The Video tab of the Animation library and `pipeline/video_to_clip.py` follow the workflow of
[RGB MoCap](https://github.com/toyxyz/toyxyz_RGBMocap) (MIT): open or drop a video, trim it, track it, review the video with
the tracked bones beside the character, then use the motion. No RGB MoCap code or model is used; its reconstruction models
need a CUDA GPU, so tracking here is MediaPipe PoseLandmarker on the CPU (Google, Apache 2.0; the full model by default,
the heavy one, `pose_landmarker_heavy.task`, on request; neither is in Git). See
[animation/MOTION_CAPTURE.md](animation/MOTION_CAPTURE.md).

## CMU Motion Capture Database and VideoPose3D: learned 3D from 2D

`pipeline/mocap/lifter.py` follows the temporal dilated-convolution design of
[VideoPose3D](https://github.com/facebookresearch/VideoPose3D) (Pavllo et al., CVPR 2019): a window of tracked 2D joints in,
the centre frame's 3D out. No VideoPose3D code or weights are used. It is trained on our own renders of the
[CMU Graphics Lab Motion Capture Database](http://mocap.cs.cmu.edu/) (free for any use, including commercial products, but
the data itself may not be resold), converted to our body by `pipeline/mocap/cmu.py`. The motion data, the converted takes
and the trained weights (they are posed on the SMPL body, whose licence does not allow redistribution) stay outside Git, under
`artifacts/`: "The data used in this project was obtained from mocap.cs.cmu.edu. The database was created with funding from
NSF EIA-0196217."

## Humanoit: makeup

The makeup page and `face.makeup` (`app/include/Makeup.hpp`, `app/src/Makeup.cpp`, `app/src/makeup_ui.inl`) follow the makeup
panel of Humanoit: its groups, style names, controls and the order of the paint layers. Several shape formulas were adapted
from its `src/portrait/paint-*.js`. Our masks are measured on the head (millimetres from the lid edge, along the eye) because
the texture layouts differ. No Humanoit model, texture or picture is used.

```
MIT License

Copyright (c) 2026 Avetis Zakharyan and Humanoit contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
