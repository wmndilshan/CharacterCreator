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

## Change 2026-12-15 (Windows production hardening)

`scene/DeformableBodyCollider.h`: `updateExteriorMask` (candidate classification, buried-vertex and triangle-cull
loops) and `updateArmFacing` run as OpenMP loops. Each iteration writes only its own element and reads the BVH
through `treeOverride` (no lazy refit), so results are identical for any thread count
(`tests/native/body_collider_test.cpp`). Marked `CharacterCreator:` in the file; the patch above was regenerated
and still lists the same 8 headers. `D:\clo3d` was only read (no checkout, reset or write).

## Change 2026-12-27 (open shirt, tucked tee)

- `fitting/BlouseGarments.h`, `pattern/BlousePatternGenerator.h`: a collar with pointed fronts (`collarHeight`), a front
  that is not sewn shut (`openFront`), `sleeveTaper`, `capEase`, `shoulderExtend`, sleeves to the wrist.
- `fitting/AvatarGarments.h`, `fitting/GarmentDocument.h`: neckline, sleeve length and `tuckedIn` for the set-in tee.
- `garment/SewnGarmentBuilder.h`, `fitting/GarmentSimulation.h`: tacking thread (`SewnGarment::basting`). It holds the open
  fronts together while the sleeves are sewn and is cut before the shirt hangs from the back and sides of its neck (`hangers`).
- `fitting/OutfitBuilder.h`: a tucked top and the bottoms that hold it do not collide.

The defaults build the same garments as before. The patch above was regenerated against `8dc35d5` and lists 11 headers.

## Change 2026-12-27 (sloped shoulders)

- `fitting/BlouseGarments.h`, `fitting/GarmentDocument.h`: `shoulderSlope` (0 to 0.06 m) lowers the outer end of the shoulder seam. 0, the default,
  builds the same shirt as before. The patch above does not contain these four lines.

The patch above was regenerated against `8dc35d5` with these lines included before the update below.

## Update 2026-12-29 (clo3d `e251ab8`, phases 14-21)

The vendored copy now corresponds to clo3d `e251ab8` plus the 11 CharacterCreator-local headers. Local changes were
carried over by a three-way merge per header (base `8dc35d5`, local, upstream `e251ab8`); `fitting/GarmentSimulation.h`
needed two adjacent additions kept side by side, and `copyStateFrom` now copies `bastingBegin_` (marked
`CharacterCreator:`). Ten headers were added for the include closure (garment composer, measured fabric, constrained
triangulation, crossing guard, thread-aligned membrane, fabric measurement data, atomic file, background job,
validators). `patches/charactercreator-local-changes.patch` was regenerated against `e251ab8` (11 headers, 55 hunks) and
applies cleanly to it. The 55th hunk: `patternView` lists each seam's `gather`, `ply` and `closure` (marked
`CharacterCreator:`), which the sewing check needs to tell a gathered seam from a length mismatch. Uncommitted work in `D:\clo3d` (phase 22) is not included. `D:\clo3d` was only read.
Details and measurements: `docs/architecture/clo3d_integration.md`.
