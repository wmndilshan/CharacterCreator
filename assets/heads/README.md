# Heads (not redistributable)

The editor's default head is `neutral_studio_head.obj`, together with `neutral_studio_head.mtl`,
`neutral_studio_rig.json` and `neutral_studio_regions.json`. It uses FLAME topology and UVs, so it is a FLAME 2020
derivative and is not shipped.

- **Your own heads:** build them from photos with the editor's Photo workspace or `pipeline/photo_to_character.py`.
  Each build writes `head.obj`, `head.mtl`, `rig.json` and skin maps to `artifacts/photo_builds/`. Load one with
  `--obj <dir>/head.obj` (the rig next to it is found automatically).
- **The studio head:** it is derived from the FLAME generic model at its studio scale. Ask the maintainer for the
  files if you hold a FLAME licence.
- **Region map:** `pipeline/build_regions.py` regenerates `*_regions.json` for a head.
