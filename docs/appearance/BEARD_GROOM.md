# Beard groom

How the strand beard is grown and drawn (`app/src/FBBeardRenderer.cpp`, `app/shaders/fb_beard.*`). It follows the way
film grooms are built in tools like XGen: a density mask, a few guides, interpolation, then modifiers.

1. **Density mask.** `zoneWeights` measures the head (nose tip, base of the nose, lip line, chin, front and lobe of the
   ear) and draws the barbering outline from those points: cheek line, neck line, moustache, soul patch, sideburns.
   The ears (`setEarDistance`, the hair system's own ear mask) and the lips stay bare. The photo's coverage map and the
   brush (`BeardPaint`) act on top of it.
2. **Length field.** Short at the cheek line and sideburns, full at the chin, trimmed to the lip on the moustache.
   `sideLength`, `chinLength` and `moustacheLength` scale the parts.
3. **Guides.** One about every 4.5 mm, grown in small steps from the skin toward the combing direction and gravity,
   pushed out of the skin on the way.
4. **Interpolation.** Each hair takes the shape of its three nearest guides, its own length and its own depth in the coat.
5. **Modifiers.** Two sizes of clumps, curl in phase within a clump, noise, strays, and a last check against the skin.

Drawing has two passes. The skin triangles of the beard, subdivided and
carrying the mask's density, darken the skin by the optical depth of the hair that is thinner than a pixel.
Then the hairs are blended from the lowest and innermost to the highest and outermost, with the far side of the face first.
The skin normal lights the beard as a volume, and hair deep in the coat is darker.

## Making a new beard

- Hair tab > **Beard**: start from any style and move the sliders.
- **Brush on the face:** grow, shave, longer, shorter, restore. Alt orbits, `[` and `]` change the size.
- **My beards** saves the result under a name (`cache/beards/<name>.json`, without the colour). It works on every head.
- The agent does the same with `face.beard`: `values`, `paint`, `save_style`, `style`, `delete_style`.
