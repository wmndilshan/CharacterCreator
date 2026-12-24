# UI images (generated)

- `param_icons/`: slider pictograms rendered from a neutral clay head. Regenerate them with
  `python3 pipeline/gen_param_icons.py`, which needs the FLAME files in `../external/flame`.
- `photo_ref/`: reference head views for the Photo workspace. They are generated in the same way.
- `face_map/`: the clay head and muscle masks of Edit Facial, rendered from the same neutral head. Regenerate them with
  `python3 pipeline/gen_face_map.py`. Without them the panel draws plain patches.
- `hair_icons/`: line-art icons for hairstyles, hair parts, beards and eyebrows (tracked in git: original drawings, no
  photo or model input). Regenerate them with `python3 pipeline/gen_hair_icons.py`.
