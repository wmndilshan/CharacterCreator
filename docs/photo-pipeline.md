# Photo → character pipeline

`pipeline/photo_to_character.py` turns 1–4 photos of one person into an editable head:
- the head keeps FLAME topology, so every slider, expression, the rig and hair fitting keep working;
- skin comes from the photos;
- real-scan ears are optional;
- skin micro-detail is generated per area (a scanned base head only for the raw photo projection).

The editor runs it from the **Photo workspace** (Build head) or through the bridge (`photo.build`). You can also run it
directly:

```bash
.venv/bin/python pipeline/photo_to_character.py \
    --front photos/front.jpg --left photos/left.jpg --right photos/right.jpg --back photos/back.jpg \
    --gender female --out artifacts/photo_builds/my_character
scripts/run.sh --obj artifacts/photo_builds/my_character/head.obj --body
```

## Stages

| Stage | What happens | Code |
|---|---|---|
| 1. Landmarks | MediaPipe 478 points → iBUG 68; optional hand-corrected points from the Photo workspace (`--landmarks-json`) | `photo_to_character.py`, `photo_points.py` |
| 1b. Identity prior (`--identity-prior`) | MICA (ArcFace → FLAME shape) estimates the identity from all accepted photos and their mirror images ([fusion](#identity-from-several-photos)); the fit starts at it and is regularised toward it instead of the mean face. Optional assets; skipped and recorded when missing | `identity_prior.py`, `identity_fusion.py`, `photo_to_character.py` |
| 2. FLAME fit | shape + expression + jaw opening + camera fitted to the front view; the expression-only delta is saved for the native `PhotoMatchFLAME` preset while `head.obj` stays neutral | `photo_to_character.py` |
| 2b. Multi-view fit | side-view profile points and silhouettes refine nose, chin and jaw depth; a quality gate drops profiles no camera can explain and reverts a fit that degrades the front or moves the face too far (see [Side profiles](#side-profiles-quality-gate)) | `photo_to_character.py` (`build_side_targets`), `profile_gate.py` |
| 2d. Extra views (`--aux-view`, experimental) | extra photos of the same person (three-quarters, a second front) fitted as perspective cameras on the shared identity, with per-view expression and visibility; gated, else ignored | `aux_views.py`, `photo_to_character.py` (`fit_aux_stage`) |
| 2f. Skin stereo | with one half-turned photo from each side, the skin detail the photos share measures the face shape ([below](#face-shape-from-skin-detail)); gated, else the stages above stand | `photo_stereo.py`, `photo_refine.py` |
| 2g. Dense front fit | without skin stereo, shape and expression are fitted together to 114 MediaPipe points (brows, lids, nose wings, lip outline) and the face edge. Each point's place on FLAME was measured by running the detector on rendered heads. Skipped for a photo turned more than 25° or hand-moved points; `dense_fit` in `character_meta.json`; `CC_PHOTO_DENSE=off` turns it off | `photo_dense.py` |
| 2h. Photo points | what is left is measured with the 729 point landmark model of GNM (Google, Apache 2.0; optional, `external/gnm/glr_head_small.tflite`): 348 of its points were traced on FLAME by running it on renders of known heads, so its habits cancel. A small camera correction, then a smooth shift in the plane of the photo (at most 3.5 mm, fine round eyes, brows, nose and mouth, nearly none elsewhere); lids stay on the eyeball, ears and neck do not move. How far a nose stands out or tips up comes from the points in photos from about 45 degrees (`nose_from_turned`; nose against the scans 0.98 before, 0.85 mm after; full profiles brought nothing), without them it stays as fitted. Five scanned people, front photo only: distance to the scan 0.963 before, 0.945 mm after; points off by half as much. `CC_PHOTO_WARP=off`, reported as `photo_points` | `photo_warp.py`, `photo_points_dense.json` |
| 2h. Surface | the studio mesh's extra points on open skin are placed on the person's own surface, so the base head's folds do not show | `studio_surface.py` |
| 2i. Eyelids | the neutral head's eyelids are turned about the eyeball until the opening matches the front photo (at most 3 mm per lid; shut eyes are ignored); recorded as `eyelid_opening` | `photo_refine.py` (`fit_lids`) |
| 3. Skin | every usable photo is projected onto the head and blended into one full-face skin map ([below](#full-face-skin)); if that fails, the older central-face bake stands | `photo_skin.py`, `photo_refine.py`, `photo_to_character.py` |
| 4. Eyes and appearance | iris colour sampled inside the eye aperture; hair and brow hints for the editor | `eye_texture.py`, `photo_to_character.py` |
| 5. Real ears (`--ears real`) | AE-SSM real-scan auricles replace FLAME's ears; optional external code | `real_ears.py` |
| 6. Scan detail (`--scan-detail on`) | scanned base head wrapped onto the subject; its fine colour detail, normal, roughness and specular baked into the FLAME UVs. Only for the raw projection (`CC_SKIN_SOURCE=photo`): on a generated skin it put one person's scan wrinkles and misaligned lid and brow lines on every face and replaced the generated normal map, so it is skipped there (`scan_detail.skipped`) | `scan_wrap.py`, `scan_detail_bake.py` |

Outputs in `--out`: `head.obj`, `head.mtl`, `rig.json`, `skin.png`, `skin_normal.png`, `skin_rough.png`,
`skin_spec.png`, `eye.png` and `character_meta.json`. The metadata records the fit, the camera, the appearance hints and
what each optional stage did. `rig.json` also contains `photo_flame_expression`; select `PhotoMatchFLAME` in the editor,
or use `face.expression name=photo_flame intensity=1`, to evaluate the photographed expression without changing the
neutral identity.

## Face shape from skin detail

The learned identity prior guesses a shape from what a person looks like. Two photos from different directions hold
more: pores, freckles and creases visible in both can be triangulated. `pipeline/photo_stereo.py` warps one photo onto
the other through the current head, measures the remaining motion, and solves the cameras, focal lengths, a small
expression per photo and the shared identity together, five times. It needs no calibration.

**What to photograph:** the front, and the face turned about 45° to each side, with the same expression, light and
camera. Put the two turned photos in the Left and Right slots (or pass them with `--aux-view`).

The result is used only if all of these hold; otherwise the build continues without it, and `photo_stereo.reason` in
`character_meta.json` and the photo dialog say why:
- there is a turned photo from each side;
- matched skin points agree between the photos (median reprojection ≤ 0.20 px at working size). A changed expression fails here;
- at least 45 % of the shared skin could be matched;
- the solved expression and identity are plausible.

`CC_PHOTO_STEREO=off` disables the stage. It adds about 35–55 s.

## Skin of a photo head

The head wears the person's own skin, cleaned (`pipeline/skin_clean.py`), over a generated one (`pipeline/skin_generate.py`). A
generated skin alone has the right statistics but nobody's face; the raw projection has the face and also painted brows, smeared
lashes, stubble, glare and room light. What the cleaning does, in log colour on the projected photograph:

| Step | What happens |
|---|---|
| Mask | brows, beard, mouth opening, thin hairs beside the hairline and unseen skin are left out |
| Fill | these places continue the skin around them; under a brow 45 % of its darkness stays, as roots |
| Lids | lashes are pressed down to the depth of a crease, the soft hollow of the eye stays |
| Light | glare and deep shadows are limited, colour that is no skin colour too, slow left-right differences are mostly evened out |
| Lips | the photographed outline and colour, without gloss |
| Finish | grain and pores finer than the photo, the neck, the ears and what no photo saw come from the generated skin |

`CC_SKIN_SOURCE` chooses: `clean` (default), `generated` (nothing but marks and slow colours from the photo), `photo` (raw).

The generated skin, and what is measured for it:

| Part | Source |
|---|---|
| Tone | median of the plain skin in the photos, held inside the range of human skin. Its hue is taken 60 % from lit skin: the renderer lights nearly all of the face, and the hue of half shade looks orange there |
| Redness of cheeks and nose, lip colour | strength measured, shape from anatomy |
| Pigment, pores, lip creases | generated, 2048 px, the same detail everywhere |
| Slow colour changes (dark round the eyes, golden forehead) | `skin_measure.regional`: the photo's light is estimated from the head's shape and divided out, then low-passed (3 mm) so that no feature or hair survives |
| Creases and bags | `skin_measure.folds`: lines darker than both sides become relief (`skin_folds.png`, the skin's `map_Bump`), lit by the renderer |
| Areas of the face | `skin_regions.py`: forehead lines, round nose pores, drawn-out cheek pores, lid crepe and veins, orange peel on the chin. Relief is baked into `skin_folds.png` (2048, RGBA), as strong as the photos show it in each area compared with the rest of the face, plus the photo's own fine structure. Alpha tells `face_pbr.frag` how much of its finest tiled pores an area keeps; a normal map without alpha keeps the old single pattern |
| Eyes and glitter | `skin_clean.py`: lashes, liner and their smears are cut out round the eyes and filled from the skin beside them; below the lower lashes the photo stays. A patch where pores glitter in the lamp counts no more than the rest of the face |
| Shade round the eyes | `skin_regions.sockets`: lids and the skin under the eyes are two to three times darker than the cheek in portraits, which no smooth lamp explains. The clean-up removes it with the smeared lashes; it is put back as a smooth profile (1 to 14 mm from the lid), as deep as the person's photos show it, with a dark line where the lashes stand |
| Lips | `skin_generate.deepen_lips`: brought to the depth against the cheek that the photo's lips have, plus what shine and scatter take away again. The red ends at `photo_beard.LIP_EDGE`, measured in photos projected on heads that fit them (such a photo is no longer bent to the 68 landmarks before it is projected), and the gap of the mouth and its corners' shadow leave no stain on it |
| Moles, pimples, freckles, spots | found one by one on skin a photo really saw, copied as an offset. Creases, hairs and shade are not round and stay out |
| Beard | not in the skin; `beard_coverage.png` grows strands, stubble too |
| Brows | not in the skin; `brow_map.png` (r coverage, g/b direction as cos and sin of twice the angle, a confidence) places and combs strands |

Marks under a beard, a brow or on the lids are not found, and light scars are not copied. Files: `skin.png`, `skin_base.png`
(without marks), `skin_photo.png` (the projected photograph). In the Skin tab, "Photo Marks" sets the strength of the marks and
"Use the photograph as skin" goes back to the projection; the command is `skin.look {photo_marks, photo_skin}`.
A character sheet that states its colours can set them: `CC_SKIN_TONE=#RRGGBB` and `CC_LIP_TONE=#RRGGBB`. The colours of the photos are
used without them. The creases of a smiling photo are mostly left out of the relief, since the resting face does not have them.

An older build gets the current skin with
`python pipeline/skin_generate.py <build folder>` (about 0.7 GB, 10 s).

## Full-face skin

`pipeline/photo_skin.py` builds the projected photograph from every photo with a trusted camera: visibility test, a small landmark
warp for eyelids and lips, a face parse that leaves out hair, clothes, eyeballs and teeth, removal of the broad shading,
colour matching to the front photo, and blending per detail size. Skin no photo saw continues the person's own tone.
When this map is worn (`CC_SKIN_SOURCE=photo`), brows, make-up and short stubble are part of it, so the editor starts with its
brow strands hidden and draws beard strands only above 35 % coverage. Both can be switched on by hand. The model's ears are not the person's, so ears take the photographed tone only.

A colour cast is removed only when it is certain: no human skin reflects less red than 1.35 times green or more blue than
0.82 times green, so a skin tone outside that range gets the smallest channel gain that reaches it
(`photo_skin.cast_gain` in `character_meta.json`). Tones inside the range are not touched.

**Hair without a side photo.** The style is chosen from the front and 45° photos: hair below the ears in every photo is
loose, in one photo only it is a tail. If no hair shows below the ears, short and tied-up hair look the same; a measured
moustache or chin beard, or `--gender male`, then gives the short style, otherwise the tied one. That guess is marked
`"certain": false` in `hair_photo.init.evidence`. Set the style by hand if it is wrong.

Hair that is tied shows a parting when the photos do: `photo_hair.parting` finds where the combing direction over the forehead
turns from one side to the other (none found: combed straight back). Thin locks that slipped out of the tie are a manual setting
(Hair > Hairline, fringe & cut > Loose strands by the face, agent `hair.set_groom`).
Hair beside a parting stands up from its roots before it falls over, so the outline of the head has no step there. Loose locks are
led past the ear, because hair that touches the ear is cut off (`Groomer::growFaceStrand`). Their number, length and thickness are
separate settings.

A bun is coiled (wound round) or a fan (out of the middle, over a ring and under its rim): Hair > Gathers > Bun shape, agent
`hair.ties` with `action: edit, bun_shape`. The photos do not choose the shape. A ponytail is about 30 locks that wave together
(`Groomer::tailLock`).
The dark base under gathered hair follows just below the lowest hairs, flat at the hairline, parting, ears and tie. The wide
background ribbons of a tail keep to its waves within 1.2 mm: with a fixed number of points they cut across the hollows as a
grey veil. Seen against the main light the base has no highlight (it glittered white between the hairs along the crest).

Hair brushed to a bun or ponytail lies in flat locks (`Groomer::combLock`). A lock is what runs together on the way to the tie, not
what shares a root, because hair from the front lies over hair rooted behind it. The lock size setting makes them wider or finer,
the clumping setting stronger or weaker. Dark tied hair is up to 1.5 times glossier than loose hair (`Groomer::combGloss`, fitted on
one photographed head).

With side and back photos a ponytail is measured, not guessed (`photo_hair.find_ponytail`): when the strands on the back and the
sides of the head all point to one place, and both ears are free, the hair is tied there. It is then measured again as pulled hair
and gets a tail as long as the photos show, 10 cm longer when the picture cuts it off. The limits were set on seven medium- and
long-haired test heads (two tied, five not); they have not been checked on others.
Tied hair that ends at the nape in all three photos is a low bun (`find_low_bun`); its height and size come from the side photos.
Hair that falls past the cheeks beside the face is not a fringe.

An overexposed photo makes skin look paler than any skin is. The tone is then held under the luminance of the lightest human skin and
its hue comes from the parts that are not washed out. `CC_LIP_TONE` (#RRGGBB) still states a colour. `CC_SKIN_TONE` sets
the brightness and 35 % of the hue; the rest of the hue comes from the photos, because printed swatches are often yellower than the
photographs beside them (`skin_generate.agreed_tone`).

A saved project holds its own copy of the skin and of the grown hair. After `skin_generate.py` has remade a build's skin, copy
`skin.png`, `skin_base.png` and `skin_folds.png` into the project's `photo_head/` folder; the hair is grown again when any hair value
changes.

| Setting | Default | Effect |
|---|---|---|
| `CC_PHOTO_SKIN` | `full` | `legacy` keeps the central-face bake from before phase 13 |
| `CC_PHOTO_SKIN_SIZE` | `1536` | atlas size in px; 1536 peaks at about 2 GB for the whole build, 2048 needs more than 2.6 GB |

Measurements and limits: [research/likeness-phase13.md](research/likeness-phase13.md).

## Identity accuracy controls

| Setting | Default | Effect |
|---|---|---|
| `--identity-prior auto\|off\|<json>` (`CC_IDENTITY_PRIOR`) | `auto` | `auto` runs `pipeline/identity_prior.py` (MICA, CPU, ~10–20 s, ~0.9 GB peak, memory-capped by `CC_IDENTITY_PRIOR_MEM`, default 1000M). A path supplies a `cc_identity_prior_v1` JSON (300 generic FLAME-2020 shape coefficients). Missing assets, no detected face, low memory or an invalid file all fall back to the mean-face fit, recorded under `identity_prior` in `character_meta.json`. |
| `CC_IDENTITY_FUSION=on\|off` | `on` | `on`: the identity comes from every accepted photo. `off`: from the front photo alone, as before phase 12. |
| `CC_IDENTITY_PRIOR_WEIGHT` | `4.0` | Multiplies the shape regulariser when a prior is used (1 lets the landmarks pull the shape 5–6 mm away from the prior and made it worse; 4 and 16 are within 0.03 mm of each other). |
| `CC_PRIOR_YAW_GAIN` | `4.0` | Scales the prior weight by 1 + gain·sin²(head yaw), so a turned head relies more on the learned identity and less on 2D landmarks that MediaPipe guesses on the far side. Frontal photos are unchanged; 0 restores the fixed weight. Recorded as `view_weights` in `character_meta.json`. |
| `CC_JAW_FIT=auto\|on\|off` | `auto` | Fits the FLAME jaw rotation (LBS + pose correctives) when MediaPipe's `jawOpen` ≥ 0.08, so an open mouth no longer lengthens the neutral chin. Recorded as `jaw_pose_deg` / `jaw_fit`. |
| `CC_FRONT_PARSE=on\|off` | `off` | Runs the Photo workspace's BiSeNet parse on front-only builds (`pipeline/photo_observations.py`) so the face-outline and cranium stages run. Opt-in: on the ground-truth benchmark it increased surface error. |

Measured on rendered ground-truth scans (two subjects × three views, similarity-aligned surface error, see
[research/identity-accuracy.md](research/identity-accuracy.md)): mean 1.69 mm without the prior, 1.09 mm with it.

## Identity from several photos

`pipeline/identity_fusion.py` averages the identity embeddings of the photos before MICA turns them into a face shape:

- the front photo and its mirror image always count, with weight 1;
- side photos and extra views, each with its mirror, count with cos(yaw), at least 0.3;
- a photo that does not look like the person in the front photo (cosine below 0.15), a second copy of a photo, or one without a
  detectable face is left out. The reasons are in `identity_prior.auto.fusion` in `character_meta.json`; a different person also
  gives a warning in the photo dialog.

**Which extra photos help most?** A half-turned face (about 45°), then full profiles. Measured on real people and on unseen
synthetic people in [research/high-fidelity-identity-phase12.md](research/high-fidelity-identity-phase12.md).

## Photo views: pose check and routing

Before anything is fitted, `pipeline/photo_view.py` checks every input photo: the face count and the head pose (the
builder's own rigid-stage yaw from the MediaPipe landmarks, plus SCRFD keypoints when MediaPipe finds no face). It
then classifies the photo as `frontal`, `three_quarter`, `high_yaw`, `profile_left`, `profile_right`, `uncertain` or
`no_face`. The record (`cc_photo_view_v1`) and the decision are saved under `photo_views` in `character_meta.json`.

| Photo | Given as | What happens |
|---|---|---|
| frontal / three-quarter | `--front` | fitted as before (bit-identical head) |
| high-yaw three-quarter (rigid yaw ≥ 45°) | `--front` | fitted, with a warning |
| side profile | `--front` | **refused**: exit 1, `character_meta.json` `{"ok": false, "code": "front_is_profile", "error": ...}` naming the slot it belongs in; the editor keeps the current character and shows the reason |
| no face, several faces of similar size, occluded, rotated > 45°, tiny | `--front` | refused with the matching `code` |
| profile | its own side | used |
| profile | the other side | used (the side fit reads the facing from the image), reported as `slot_mismatch` |
| frontal / three-quarter | `--left`/`--right` | not fitted as a profile (that used to add 0.4–0.9 mm of error); used as an extra view and for the identity, reported as `side_used_as_extra_view`. With `CC_IDENTITY_FUSION=off` it is left out (`side_not_profile`) |
| no face | `--left`/`--right` | left out of the fit, reported |
| same side twice | both side slots | the one in the wrong slot is left out (`duplicate_side`) |
| any face view but a profile | `--aux-view` | fitted as an extra camera (Stage 2d) if it passes the fit gate |
| side profile / no face | `--aux-view` | left out (`aux_is_profile` points to `--left`/`--right`) |

Without the SCRFD weights the check runs on MediaPipe alone: side photos are then fitted unchecked, as before.
`CC_VIEW_ROUTING=off` disables the check. A left profile is the photo of the subject's left side (nose toward image
left); a right profile shows the right side. The measurements, the thresholds and their margins are in
[research/pose-aware-photo-routing.md](research/pose-aware-photo-routing.md).

## Side profiles: quality gate

`--left` / `--right` profiles refine nose, chin and forehead depth (Stage 2b). A profile can also make the face
worse, for example when the automatic profile outline is wrong and no camera explains it. `pipeline/profile_gate.py`
decides from observable data only; it never uses ground truth:

- **observation:** after the rigid camera fit, a view's profile residual must be ≤ 0.30 × its face height
  (`CC_PROFILE_OBS_MAX_RESID`). Views that fail are dropped before the shape fit.
- **candidate:** the profile-fitted shape is kept only if:
  - the front landmark RMS rises by at most 10 % + 0.5 px;
  - every kept view is still explained after the fit;
  - no face vertex moves more than 4 mm (`CC_PROFILE_FACE_MAX_MM`).
  Otherwise the front-only shape is restored.
- **cranium (Stage 2c):** refused if it moves the visible forehead by more than 1 mm RMS
  (`CC_CRANIUM_MAX_FOREHEAD_MM`). On the benchmark every accepted cranium fit was harmful or neutral, so in practice
  profile builds no longer reshape the forehead.
- **front outline (Stage 2a):** skipped in profile builds when the gate is on.
- Research options, off by default and not for production use (`docs/research/profile-geometry-phase6.md`):
  - `CC_PROFILE_OUTLINE=keep` runs the old Stage 2a in profile builds.
  - `CC_PROFILE_OUTLINE=anchored` runs a bounded outline stage after the profile fit (Stage 2e, recorded in
    `face_outline.anchored`). It showed no gain on the benchmark.
  - `CC_STAGE_DUMP=1` also saves the parameter vector after each stage (`stage_q.npz`).

`character_meta.json` records each decision under `multiview.profile_gate` and `multiview.cranium.profile_gate`.
`profile_summary` holds a one-line result (for example "Side profiles - left: used; right: left out (profile not
explained by any camera ...)"). `profile_status` (`cc_profile_status_v1`) holds the same result as data: per side, `status` (`used`, `left_out`,
`not_used`), the `step` that decided it, the `reason`, the measured `value` and its `limit`, the input `path`, and
`geometry` (`front_and_profiles` or `front_only`).

After a build with profiles the photo dialog stays open. It shows a one-line headline ("left used, right left out")
and a compact, scrollable details box: each profile's decision and reason, the residual against its limit, where the
geometry came from, and the inputs used, tagged when the assistant or bridge started the build. A "Copy details"
button copies the full text, including the builder's raw summary and full paths. Empty Left/Right slots are filled
with the profiles the build used; a path the user typed is never replaced. `photo.status` returns `profiles`,
`profile_status` and `inputs` (with `source`). The toast says when a profile was left out. `CC_PROFILE_GATE=off` restores the previous behaviour. Front-only builds are unchanged.

On the scan benchmark (3 held-out subjects × 3 profile configurations) the gate kept every profile build within
+0.003 mm of the front-only result. The previous path made two subjects up to 1.0 mm worse. The mean gain over
front-only was 0.07 mm. Details: [research/profile-gate.md](research/profile-gate.md).

The profile-silhouette term itself is selectable for research (`CC_PROFILE_SILHOUETTE`, `pipeline/profile_silhouette.py`).
The default `row` is the accepted term: the projected FLAME midline against the parsed contour's most forward pixel
per image row, inside a row window. Phase 8 found that this term is kinked at every pixel row, so the Stage 2b solve
stops early, at a point that depends on its start. `smooth_anat` (a smoothed contour spline, fixed per-vertex
anatomical weights, a crop fade) converges and is insensitive to start and thread changes on 19 of the 21 benchmark
profile rows (all but one cropped-forehead profile). It is not the default: on two profiles whose automatic points are wrong, it fits those points faithfully and
loses accuracy, where the stalled default barely moved. Details:
[research/profile-silhouette-phase8.md](research/profile-silhouette-phase8.md).

Two more research switches, both off by default:
- **`CC_PROFILE_OBSERVATION_GATE=reject|correct`** (`pipeline/profile_observations.py`) checks the automatic side-profile points before any stage uses them. The checks are label evidence, agreement with the head outline, the profile's order and proportions, nose protrusion, facing and ear plausibility.
  - A failing point gets no residual term.
  - A failing nasion, pronasale or menton removes the whole profile. The profile status then says `left_out` at `observation_check`, with the reason.
  - `correct` first re-derives the menton from the head outline.
  - Each point is recorded with its source and checks, with confidence "unavailable (uncalibrated)".
- **`CC_PROFILE_CAMERA_PRIOR=on`** (`pipeline/profile_camera.py`) softly holds each side camera at the front camera turned ±90° about the vertical, with σ = 10° and no scale prior.

Phase 9 measured on the scan benchmark:
- The gate cut the wrong required points the fit uses from 15 to 2, and the prior cut the median side-camera yaw error from 8° to 4°.
- Neither improved the 3D face: a rejected profile falls back to the front-only path, and a better-observed profile lets Stage 2b move the face, which costs accuracy.

Details: [research/profile-observation-phase9.md](research/profile-observation-phase9.md).

Phase 10 research switches. All are off or neutral by default, and a default build is byte-identical to Phase 9:
- **`pipeline/profile_routing.py`** decouples routing from fitting for experiments:
  - `CC_ROUTE_OUTLINE=auto|on|off`: the front-outline stage and the front-only cheek-width fallback;
  - `CC_ROUTE_PROFILE_FIT=on|off`: the Stage 2b solve;
  - `CC_ROUTE_SIDE_RATIOS=on|off`: the Stage 1/2 side depth ratios;
  - `CC_ROUTE_LEGACY_HINT=auto|off`;
  - `CC_ROUTE_FORCE_REJECT=on`: treat every side photo as rejected.
  - Non-default choices are recorded in `meta.routing`.
- **`CC_LMK_EMBEDDING=<file.npz>`** (`pipeline/landmark_embedding.py`) loads a validated research landmark embedding (FLAME face indices plus barycentrics) in place of the default iBUG embedding. Its provenance goes in `meta.landmark_embedding`.

Phase 10 measured on the scan benchmark:
- The current routing (outline skipped on profile builds, 2b on, ratios on) is the best of 11 routings.
- The whole profile path is worth only −0.03 mm, mostly on one subject. A rejected profile that falls into the outline stage costs +0.06 mm.
- The builder stays within about 0.05 mm of the MICA prior, although its own 50-coefficient space can reach 0.87 mm against 1.57 achieved. The front-landmark term and the prior anchor the identity.
- A learned landmark embedding did not transfer across identities.

Details: [research/profile-objective-phase10.md](research/profile-objective-phase10.md).

## Extra views (experimental)

`--aux-view PATH` (repeatable) adds another photo of the same person, for example a three-quarter view. Stage 2d
fits it as its own perspective camera with its own expression on the one shared FLAME identity. Only landmarks
facing that camera are used, and the far-side jaw contour is ignored. The view is kept only if the fit stays
consistent:
- the front landmark fit gets no worse than +10 % + 0.5 px;
- the view's reprojection error is below 0.10 × its eye distance;
- its fitted camera yaw is within 25° of the observed yaw.

Otherwise, or on any error, the front-only fit stands. Each view's result and reason are recorded under `aux_views`
in `character_meta.json`. Builds without `--aux-view` are unchanged.

On the scan benchmark this does not measurably improve the 3D face: the held-out change is within ±0.02 mm, because
MediaPipe's turned-view landmarks drift per subject. Treat it as a research option. `CC_AUX_LAMBDA` (default 0.25)
weighs the extra views; higher weights hurt most subjects. Details:
[research/multiview-identity.md](research/multiview-identity.md).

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

## Numerical execution contract

`pipeline/numerics.py` fixes the maths thread count for the builder and every process it starts: face parsing,
profile points, the MICA prior and the safe_run jobs. The Photo Workspace's own Detect step applies the same contract.
- **One knob.** `CC_NUM_THREADS`, default **2**, valid 1–64. An invalid value stops the build (exit 2). It is applied
  to OpenBLAS (NumPy's and SciPy's copies), OpenMP and MKL before they load. An inherited `OMP_NUM_THREADS` /
  `OPENBLAS_NUM_THREADS` no longer changes a build.
- **Why it matters.** The profile solves (Stage 2b) are sensitive to floating-point summation order. 2 and 4 threads
  gave up to 1.04 mm different heads on 3 of 21 benchmark rows. At one thread count, builds are byte-identical
  (`docs/research/numerical-reproducibility-phase7.md`). Front-only builds are thread-invariant to < 0.0001 mm.
- **Scope.** Byte-identical results hold for the same machine, interpreter and library builds. Across CPUs or library
  versions the profile path can differ by similar amounts.
- **Meta.** `character_meta.json` → `numerics`: the requested and effective thread counts (read from the loaded
  libraries), library versions, `consistent`, and `solver`. `solver` records, for every nonlinear solve, its status,
  evaluations, cost and optimality.
- **Prior provenance.** `identity_prior.coeff_sha256` hashes the coefficient vector. `sha256` is the file, which also
  holds timings.
- **Strict prior mode.** `CC_IDENTITY_PRIOR_REQUIRED=1` refuses a build without a prior (`ok=false`, code
  `identity_prior_missing`, exit 3). The research benchmark sets it. The default keeps the documented fallback: no
  prior → fit without it, recorded in the meta.
- **Research only, off by default.**
  - `CC_PROFILE_SILHOUETTE_TAPER`: a continuous silhouette window;
  - `CC_PROFILE_X_SCALE=jac`: Jacobian-scaled profile solves.

  Neither removed the sensitivity.

## Data it needs

FLAME 2020, the MediaPipe face landmarker and BiSeNet face parsing are required; the MICA identity prior, the scanned
head and the ear code are optional. See [../assets/external/README.md](../assets/external/README.md) and
[../assets/third_party/README.md](../assets/third_party/README.md). You can relocate every path with environment
variables (`pipeline/cc_paths.py`).

## Look-dev without the editor

`pipeline/head_render.py <head_dir> <out_dir> [res]` renders a head offline from five views: front, ¾, both profiles
and a close-up. It uses the albedo, normal, roughness and specular maps. Use it to judge a build without starting the
GPU editor.

## Personal ears and hair (Phase 14)

Both work on the photos the face stages already parsed and located, and leave the face itself alone.

- **Ears** (`pipeline/photo_ears.py`, `CC_PHOTO_EARS=on|off`, default on): place, height, width, tilt and stand-off of each
  auricle, then its outline, fitted to the parsed ears. From the photos: size, position, outline, broad colour. Still the
  model's: the folds inside. One oblique photo cannot separate how far back an ear sits from how far it stands out. An unseen
  ear mirrors the other; implausible ear labels (under 45 mm high, or with a bite out of them) are ignored.
- **Hair** (`pipeline/photo_hair.py`, `CC_PHOTO_HAIR=on|off`, default on): a map over head directions with hairline, outer
  height, relative length, combing direction and density, each with a confidence. It is stored in the hair style
  (`StyleSpec.photoHair`), refines the parametric style and stays editable; "Match to photo" in the hair panel blends it.
  Regions no photo shows (usually nape and back) come from the style.
- Grey is recognised only for clipped, nearly colourless hair: ash blond in cool light has almost the same colour.
- **Side and back photos** (`pipeline/photo_around.py`, `CC_PHOTO_AROUND=on|off`, default on): with `--left`, `--right` and
  `--back` (Photo workspace: Left, Right, *Back of the Head*) the finished head is placed in each of those photos. A side is
  placed by its profile points, eye, ear and profile line; the back by the mirrored outline of the front photo. A back photo
  that shows a face, or a fit off by more than 3.5 mm (side) or 6 mm (back), is not used; `photos_around` in
  `character_meta.json` gives the errors. The face shape does not change here. The photos then add
  - the ears from the side and from behind,
  - the hair on the sides and the back, with its colour as a map (grey temples, lighter lengths) relative to the style's
    pigment, so changing the hair colour in the editor keeps the pattern,
  - for medium and long hair: the hem, the parting, bare ears and how wide the hair hangs at each height. Hair ends where the
    photos end it; hair that runs out of the picture has no known end and keeps the style's length,
  - skin on the sides and the neck, behind the front photo and never over eyes, nose or mouth. Dark skin on the jaw is kept as
    beard for short and bald heads, and left out as hair shadow when hair hangs below the chin.
- **Memory**: the identity prior asks for 1000 MB plus 800 MB headroom. Below that it is skipped, skin stereo with it, and
  the face is about three times less accurate (0.4-0.6 mm became 1.2-1.8 mm on four people). `identity_prior.auto.skipped`
  in `character_meta.json` says so.

## AI design loop (`tools/agent_design_loop.py`)

After a photo build, a language model picks the hair, skin, brow and face-shape edits, and local measurements decide
which edits stay:

```powershell
$env:DEEPSEEK_API_KEY = "..."          # environment only; never written to a file or a log
.venv\Scripts\python.exe tools\agent_design_loop.py artifacts\subjects\<name> --rounds 6
```

- Each round the model sees the measured errors, the editor's controls with their ranges (`cmd.catalog`) and the
  rounds so far. It proposes at most 4 field changes. They are validated and clamped, applied, re-rendered and
  measured again. A change is kept if the total error falls and no single error grows by more than 10 %; otherwise it
  is undone.
- Errors: the hair silhouette score (`hair_score.py`), the skin colour difference (CIEDE2000 over four regions,
  `appearance_eval.py`), and the face proportions (MediaPipe landmark distances over the eye span; mouth opening is left
  out, because the photo may smile).
- **Privacy:** no image is sent. The photos and renders are measured on this machine, and only those numbers reach the
  model.
- `--proposer scripted` swaps the model for a fixed rule (not an AI), to test the loop without a key.
- Output goes to `<subject>/agent/`: `report.json` (the model's reason for each round, the edits, the measurements,
  and whether each was kept), the captures, and `compare.png` (photos, start, final).
