# Photo → character pipeline

`pipeline/photo_to_character.py` turns 1–4 photos of one person into an editable head:
- the head keeps FLAME topology, so every slider, expression, the rig and hair fitting keep working;
- skin comes from the photos;
- real-scan ears are optional;
- skin micro-detail comes from a scanned base head.

The editor runs it from the **Photo workspace** (Build head) or through the bridge (`photo.build`). You can also run it
directly:

```bash
.venv/bin/python pipeline/photo_to_character.py \
    --front photos/front.jpg --left photos/left.jpg --right photos/right.jpg \
    --gender female --out artifacts/photo_builds/my_character
scripts/run.sh --obj artifacts/photo_builds/my_character/head.obj --body
```

## Stages

| Stage | What happens | Code |
|---|---|---|
| 1. Landmarks | MediaPipe 478 points → iBUG 68; optional hand-corrected points from the Photo workspace (`--landmarks-json`) | `photo_to_character.py`, `photo_points.py` |
| 2. FLAME fit | shape + expression + camera fitted to the front view; the expression-only delta is saved for the native `PhotoMatchFLAME` preset while `head.obj` stays neutral | `photo_to_character.py` |
| 2b. Multi-view fit | side-view profile points and silhouettes refine nose, chin and jaw depth | `photo_to_character.py` (`build_side_targets`) |
| 3. Skin bake | photo projected into the FLAME UVs; eyes, mouth and brows excluded; frequency-separated delighting; multi-scale fill; atlas-resolution detail | `photo_to_character.py` |
| 4. Eyes and appearance | iris colour sampled inside the eye aperture; hair and brow hints for the editor | `eye_texture.py`, `photo_to_character.py` |
| 5. Real ears (`--ears real`) | AE-SSM real-scan auricles replace FLAME's ears; optional external code | `real_ears.py` |
| 6. Scan detail (`--scan-detail on`) | scanned base head wrapped onto the subject; its fine colour detail, normal, roughness and specular baked into the FLAME UVs | `scan_wrap.py`, `scan_detail_bake.py` |

Outputs in `--out`: `head.obj`, `head.mtl`, `rig.json`, `skin.png`, `skin_normal.png`, `skin_rough.png`,
`skin_spec.png`, `eye.png` and `character_meta.json`. The metadata records the fit, the camera, the appearance hints and
what each optional stage did. `rig.json` also contains `photo_flame_expression`; select `PhotoMatchFLAME` in the editor,
or use `face.expression name=photo_flame intensity=1`, to evaluate the photographed expression without changing the
neutral identity.

## Optional photo relief

`CC_PHOTO_RELIEF_GAIN=0` is the default and preserves the existing build. A positive value up to 0.25 additionally writes
`photo_relief_normal.png`, `photo_relief_confidence.png` and `photo_relief.json`, and installs the normal map only on
`Material_Skin`. The map is derived from observed high-pass photo luminance, attenuated by the existing visibility and
region masks. It is a conservative shading cue, not metric displacement or proof of identity recovery. A bounded starting
value for experimentation is 0.02; inspect the confidence map and camera-matched renders before accepting it.

For caller-supplied measured UV height fields, `pipeline/face_detail.py` writes and verifies a separate layered bundle:

```bash
.venv/bin/python pipeline/face_detail.py measured_detail.npz artifacts/measured_detail \
    --texel-mm 0.10 0.10 --install-mtl path/to/head.mtl
.venv/bin/python pipeline/face_detail.py artifacts/measured_detail --verify
```

The NPZ supplies `identity_mm`, optional `expression_mm`, `confidence` and `coverage`. Identity and expression remain
separate in millimetres; neutral composition always uses expression weight zero. The bundle includes normal and signed
uint16 displacement PNGs plus a SHA-256 manifest. Native dynamic displacement/tessellation is not currently evaluated.

## Memory safety

Stages 5 and 6 are the heavy ones (wrap peaks at ~1.8 GB, bake at ~2.1 GB), so they run through `pipeline/safe_run.sh`:
- each runs in its own cgroup scope with a hard memory cap (`FB_MEM_MAX`, default 2600M) and no swap;
- it is refused (exit 75) when free memory is too low;
- it is stopped at the cap (exit 137) without stalling the desktop.

When either happens, the build keeps the photo-only skin and records why in `character_meta.json`.

## Data it needs

FLAME 2020, the MediaPipe face landmarker and BiSeNet face parsing are required; the scanned head and the ear code are
optional. See [../assets/external/README.md](../assets/external/README.md) and
[../assets/third_party/README.md](../assets/third_party/README.md). You can relocate every path with environment
variables (`pipeline/cc_paths.py`).

## Look-dev without the editor

`pipeline/head_render.py <head_dir> <out_dir> [res]` renders a head offline from five views: front, ¾, both profiles
and a close-up. It uses the albedo, normal, roughness and specular maps. Use it to judge a build without starting the
GPU editor.
