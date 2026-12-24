# Phase 13: likeness from ordinary photos

**Result.** With three photos (front and the face half-turned to each side) the head is now *measured* from skin detail instead of
guessed by a network, and the whole face, not only its centre, carries the person's own skin.

| What was measured | Phase 12 | Phase 13 |
|---|---|---|
| Surface error of finished heads, 10 real people | 1.015 mm | **0.598 mm (−41 %)**, 10 of 10 better |
| the same, the 6 people not used for development | 1.067 mm | **0.658 mm (−38 %)**, 6 of 6 better |
| Face recogniser: similarity of the editor picture to a photo of another moment | 0.36 | **0.57** |
| the right person ranked first of 10 | 9 of 10 | **10 of 10** |

One photo, or a front photo with one side only, gets the new skin, eyes and hair but **no better shape** (1.15 and 1.19 mm on the
one person built that way; Phase 12: 1.12 and 1.20).

## Three different things

- **Geometric accuracy** is measured against face scans. About 0.6 mm on average is close to what the FLAME model can express;
  it does not cover ears, scalp or neck.
- **Visual realism** was judged by eye from editor captures. Skin, brows, eyes and lids are much better. Hair, ears and studio lighting still look computer-made.
- **Resemblance** was judged by eye and with a face recogniser. The people are recognisable next to their photo and, in our judgement, without it.
  Nobody who knows them was asked. The recogniser is the same network family that feeds the shape estimate, so it is a consistency check and not an independent judge.

## What changed

| Part | Change |
|---|---|
| Face shape | `photo_stereo.py`: pores, freckles and creases seen in two photos are triangulated; cameras, expression and identity are solved together. Used only when its own checks pass, otherwise the build continues as before and says why. |
| Skin | `photo_skin.py`: full-face map from every photo (before: an oval in the middle, blurred). Brows, moles, make-up, stubble and creases stay where they are. Broad shading and certain colour casts are removed. |
| Eyes | Lid opening taken from the photo; iris and eye white keep the photographed tone, so blue eyes stay blue. |
| Hair | Style also without side photos; tied hair as its own class; colour from the parsed hair, corrected for the light. Beard strands only where the beard is dense. |
| Ears | The stock pin-back that tore the ear rim is off for photo heads; one even skin tone. The shape is still the model's. |
| Editor | Neck returns after undo; collar and skin no longer cut through each other; orange temple patches gone; the photo dialog says whether the shape was measured or estimated and which photos to take. |

## Evidence

Ground truth was used for scoring only. The stereo stage was developed on 5 Multiface people, frozen with a file hash, then run once on the other 6.
Those 6 had been opened before, in Phase 12, so they are held out from development but not sealed.

### Shape, stereo stage alone (mean error, mm)

| Photos | People | Network prior | Measured |
|---|---|---|---|
| taken at the same instant | held-out 6 | 1.138 | **0.662** |
| taken at different moments, same expression | held-out 6 | 1.138 | **0.684** |

All 12 runs were accepted and improved. The smallest gain was a full beard (1.21 → 0.98), which hides the skin.

**When it refuses.** Smiling in one photo and not in the other: 3 of 3 development runs refused. Mouth open in one: 1 of 3 refused, and the two accepted
runs were still better than the prior. Only one side photographed: refused.

### Finished heads from the production build (mm)

| Person | Phase 12, front + side | Phase 13 | |
|---|---|---|---|
| 002539136 | 1.225 | 0.974 | held out, beard |
| 002645310 | 1.159 | 0.679 | held out |
| 002914589 | 1.125 | 0.692 | held out |
| 2183941 | 1.131 | 0.623 | held out |
| 5372021 | 0.748 | 0.456 | held out |
| 6795937 | 1.014 | 0.526 | held out |
| 002643814 | 0.824 | 0.465 | development |
| 002757580 | 0.706 | 0.407 | development |
| 7889059 | 1.196 | 0.603 | development |
| 8870559 | 1.022 | 0.558 | development |

Phase 13 had one photo more than this Phase 12 column. The stage table above compares equal photos.

### Recogniser

| Photo compared with | Phase 12 | Phase 13 |
|---|---|---|
| the front photo used for the build | 0.349, first 9/10 | 0.532, first 10/10 |
| 45° photo, another moment, one side | 0.152, first 9/10 | 0.220, first 10/10 |
| 45° photo, another moment, other side | 0.357, first 9/10 | 0.569, first 10/10 |

### Editor checks

| Check | Result |
|---|---|
| Edit + undo, every head vertex (`tests/test_neck_weld.py`), default head and 5 photo heads | exact to 0.01 mm (Phase 12: up to 6 mm at the neck) |
| Save, reload, expressions, blink, visemes (`tests/test_photo_persistence.py`) on 2 photo heads | 13/13 |
| Python test modules / native `photo_status_test` | 227 passed / 41 passed |
| Both new stages switched off (`CC_PHOTO_STEREO=off CC_PHOTO_SKIN=legacy`), one person | shape, skin and eye images identical to Phase 12 |
| Smile, grin, open mouth, frown, blink, walk on 2 heads | looked at, no tearing |
| Frame time on Intel HD 2000, at rest and walking with shirt simulation | about 33 ms (median) |
| Build time, three photos, 2 threads | about 2.5–6 min, 2.0–2.1 GB peak memory |
| Export of the full character as GLB | **not tested**: the editor asks the user to accept the FLAME/SMPL research licence first |

The shirt settles for some seconds after loading, and the skin hidden under its collar follows it (up to 0.9 mm). The undo test waits for that.

## What is still wrong

- **Hair** is a library style with the right length class and colour, not the person's haircut: buns, quiffs and clippered sides are not reproduced.
  Bald heads lose the hair ring at the sides. The hairline sits higher than in the photos.
- **Ears** have the model's shape.
- **Without side photos the style can be a guess.** Short and tied-up hair look the same from the front.
- **Light.** Strong coloured or one-sided light is only partly removed: one person keeps a dark cheek.
- **Closed eyes** in the photo give open eyes with closed-lid skin on them. Use a photo with open eyes.
- **Beards** hide the skin the measurement needs.
- **Behind the ears, scalp and nape** are filled with an even skin tone.
- The rendering is lit like a studio and looks slightly paler than most of the photos.

## Limits of this evidence

- Eleven adults from one studio with good, even light and 40 cameras (Multiface). Phone photos, children and poor light were **not** measured.
- The hair rules and skin limits were chosen while looking at these same people, held-out ones included. Only the shape stage was frozen first.
- MICA, FLAME and Multiface are licensed for non-commercial research. The new code uses no other model. No photo, scan or render of a Multiface person is stored in this repository.

## How close to professional work

A film or game studio scans the person with dozens of cameras and has an artist finish hair, eyes and ears. From three photos this
now gets the face shape to about 0.6 mm and a skin map good enough for a medium shot. In a close-up the hair, ears, eye wetness and
fine skin relief give it away. It is a good likeness, not a digital double.

The next real gains are hair fitted to the photo, and the person's own ears. Better identity networks matter less now that the shape can be measured.

## Reproduction

`recon_research/` is not part of this repository.

```bash
src/p13_queue.sh "6795937 FPM"                       # production build of one person, memory-capped
../venv/bin/python src/p13_score.py                  # finished heads against the scans
../venv/bin/python src/p13_clay.py out.png 6795937 bench/p13/p12/6795937_FP bench/p13/b/6795937_FPM   # shape only, with error map
../venv/bin/python src/p13_shot.py shots bench/p13/b/6795937_FPM && GALLERY=lateM ../venv/bin/python src/p13_id.py shots b
```
