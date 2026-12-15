# Vendored clo3d garment engine

Source: the user's own repository `clo3d` (authorised for FaceBuilder integration, Phase 19), worktree
`clo3d_phase19`, branch `facebuilder/phase19-blouse-placket`, base commit 8dc35d5066a9fb408c6f94e21a642b46a76b6609
plus that branch's uncommitted changes (Phase 16 seam-reprojection friction, Phase 19 closed blouse placket).

Only the header closure FaceBuilder's GarmentEngine needs is copied (document model, design commands, editable pattern
model, generators, sewing, XPBD solver, collision, outfit builder, SMPL avatar loader). FaceBuilder-local changes are
marked `// FaceBuilder:` in the files.

Licence: no licence file in clo3d. Owned by the user; not for redistribution until the user licenses it.
The SMPL data in `assets/clo3d/avatars/smpl` is SMPL-derived (research/non-commercial licence).

## Audit 2026-12-15 (native Windows port)

The vendored headers equal clo3d `8dc35d5` except for 8 headers with CharacterCreator-local changes; those changes
are recorded as `patches/charactercreator-local-changes.patch` (applies cleanly to `8dc35d5`). 18 further headers
differed from `D:\clo3d\cpp` only in line endings. The branch `facebuilder/phase19-blouse-placket` named above does
not exist in `D:\clo3d`. Details and the update procedure: `docs/architecture/clo3d_integration.md`.
