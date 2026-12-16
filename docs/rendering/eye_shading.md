# Eye shading

## Existing (unchanged)

`eye_pbr.frag` already models the parts that make an eye read as wet and round:
- corneal refraction (IOR 1.376) into a recessed iris plane;
- limbal ring darkening, iris chamber depth, warm scleral periphery and caruncle;
- lid ambient occlusion in head space, so it stays put under head animation;
- a tear-meniscus specular band on the lower lid;
- photo-calibrated iris colour (`pipeline/eye_texture.py`: median radial profile from the subject's photo, synthetic
  stroma, no photo pixels copied).

## Changed in this branch

1. **Key-light shadow on the eyeball.** The upper lid and brow now cast the key light's shadow onto the sclera and the
   top of the iris (`keyVis` multiplies the key light only; fill and rim are unshadowed, as before). This is the single
   most visible eye change: in the baseline the whole visible eyeball was lit as if the lid did not exist, which reads as
   a "pasted-on" eye. Close-ups (`eye_left`, 0.15 m) use a 4096 map at about 0.07 mm/texel, fine enough for the lid
   margin; the penumbra is capped at 3 mm world radius so it stays soft as in a photo.
2. **Exact sRGB output.** The eye's legacy encoding (a sqrt mix) differed from the exact curve by up to 11.5/255 in the
   iris darks. With `render.colour srgb` the iris and the surrounding skin use the same curve, so the seam at the lid
   margin is gone.

Eyes do not cast into the shadow map: the eyeball would shadow the lids from inside and add nothing visible.

## Evidence

The render matrix captures `eyes` (0.30 m) and `eye_left` (0.15 m) per subject and light in the baseline and the
candidate (`artifacts/render_matrix/`, local). Under side light (Dramatic Rim) Face5's left eye sits in the shadow of the
nose. The close-up mean luma drops from 86 to 59, which is correct for a key light on the other side of the nose.
Under Studio Key the lid shadow is a thin band on the upper sclera; the iris catch-light is unchanged.

## Not done

- A per-subject iris pattern: there is no photo evidence of the stroma at usable resolution, and synthesising one
  would not be identity.
- Caustics on the iris and sclera subsurface. Small at portrait distances; not worth the cost on this GPU.
