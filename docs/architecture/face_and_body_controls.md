# Face and body controls

One table drives the face: `app/src/FaceRig.cpp` (`faceControls()`). Each entry has an id, a side, a range and what it does.
The muscle zones on the character, the control board, the sliders, undo, the timeline, project files, the bridge command
`face.rig` and the agent tool `face.control` all go through it. A new control is one line in that table, plus a deformation
if no existing channel does it.

Sides are the **character's** sides: L is on the right of the screen when the character looks at you.

## Where the motion comes from

| Source | Channels | Notes |
|---|---|---|
| FLAME expression basis | FACS channels, `ExpressionParams::facs` | `facsL` / `facsR` hold what one side has more than the other; `evaluate` sends each meaning to the basis columns that do it |
| Photo rig | AU6, AU10, AU12, AU25, jaw, lids, gaze | limited by the rig's own safety envelope |
| Landmark fields | upper lip up, lower lip down, funnel, sneer and press (parts of `facs`), and `rigx[]` (`RigX`): mouth shift, lip roll / bite / thickness, lips together, nostrils, dimples, cheek suck, lower lids, neck, ears, tongue, one eye alone | `AnatomyController::buildRigFields` shapes them once per head from its 68 landmarks |

**The columns of `flame_studio_basis.bin` are in the ARKit order** (inner brow; outer brow L, R; brow down L, R; eye wide L, R;
squint L, R; nose L, R; cheek puff; smile L, R; frown L, R; stretch L, R; pucker; chin up). `facs[]` has another order: jaw drop,
wide, smile L, smile R, frown, ... Until December 2026 the two were added index by index, so "smile left" moved the right brow.
Never index the basis with a `facs` number.

Teeth, gums, palate and tongue are cleared from the basis when it is loaded: only the jaw and the tongue controls move them.
A shipped head with another vertex count takes the basis over by vertex number and, on the refined patches, from its nearest
face vertices (`bindBasisToHead`).

A closing lid goes down to the lower lid point by point. One turn for the whole lid would stop at the first contact and leave
the outer half of some photo heads open.

A head built from a photo has the vertices of a shipped head, so it uses the region and landmark map of that head. A head with
another vertex count and no `<head>_regions.json` has no landmarks: its zones, wrinkles and landmark fields are off.

The landmark fields are designed by hand from anatomy. They are not measured from the person, so extreme values look plausible
rather than personal. The tongue and a bitten lip open the jaw a little by themselves, because they need the room.

## The zones on the face

The Muscle tab is a map from the general FLAME face to the current character (`app/src/face_map_ui.inl`).

- **Panel:** FLAME's mean head (`assets/heads/neutral_studio_head.obj`) as clay, always at rest, with 24 areas. An area and its
  mirror image share one colour and one number.
- **Character:** the same areas in the same colours and with the same numbers. They follow shape and expression.
- **How an area gets onto the character:** heads built on the same mesh (all photo heads, `face5_ohp`) take it triangle by
  triangle from the general face. A head with another mesh (`girl_ohp`) takes it from its own 68 landmarks.
- **Use:** point at, select or drag an area on either face. Both show it and the character moves. Double-click on the character
  lets go. Without the general head in the assets, the panel shows the character's own face.

The control board shows the character's own face.

## Wrinkles

`WrinkleMap` lays creases for 13 regions between the landmarks and rasterises them once per head into a slope map in the skin
UVs. `wrinkleAmounts` decides how strongly each region shows for an expression; `ExpressionParams::wrinkle` holds a region by
hand. The creases lie where lines usually run. They are not the person's own wrinkles.

## Body picker

`app/src/pose_ui.inl` draws the live skeleton. `BodySystem::moveHandle` moves hands and feet (two-bone IK), hips (pinned feet
stay planted and flat on the floor), chest and head. Record turns on auto-key: every finished change is keyed at the playhead. SMPL has no finger
joints, so hands move as one piece.

## Commands

```json
{"op": "face.rig", "args": {"values": {"mouth.smile.L": 0.6, "brow.inner": 0.4}, "wrinkles": {"forehead": 0.5}, "reset": true}}
{"op": "body.grab", "args": {"handle": "hips", "delta_cm": [0, -12, 0], "pinned": ["left_foot", "right_foot"]}}
```

A name without `.L` / `.R` sets both sides. A request with an unknown name or a value out of range changes nothing.
`cmd.catalog` lists all controls under `face_controls`. `face.rig.measure` reports where a control moves the face, and
`tests/test_face_rig.py` uses it to check every control.
