# Garment library (not redistributable)

`*.fbgarm` holds clo3d garments that were sewn and fitted on the SMPL body. Each file embeds the posed SMPL body, so
it is SMPL-derived. Regenerate the library with `scripts/build_garment_library.sh`. That needs the full clo3d
repository next to this one (`../clo3d`) and the SMPL data. The editor's Garment Studio can also design garments from
scratch.
