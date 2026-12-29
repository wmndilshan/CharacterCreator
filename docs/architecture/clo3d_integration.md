# clo3d garment engine integration

CharacterCreator's wardrobe (garments, accessories, footwear, XPBD fitting) uses the clo3d engine, a separate project
by the same author (`D:\clo3d`, GitHub `wmndilshan/clo3d`). The editor consumes a **header-only subset** copied into
`app/third_party/clo3d/`. This page records exactly which clo3d revision that copy corresponds to and how it differs.

## Consumed revision

| | |
|---|---|
| Upstream repository | `D:\clo3d` (branch `main`) |
| Base commit | `e251ab8` ("fix: crossing guard keeps pushed cloth out of the body ... (phase 21)"), updated 2026-12-29 from `8dc35d5` |
| Vendored headers | 110 (`find app/third_party/clo3d -name '*.h'`) |
| Local modifications | 11 headers, kept as `app/third_party/clo3d/patches/charactercreator-local-changes.patch` (54 hunks, applies cleanly to `e251ab8`) |
| Update date | 2026-12-29 |

## Update to `e251ab8` (2026-12-29)

Upstream phases 14-21 (5 commits after `8dc35d5`) changed 20 of the vendored headers and added the headers the new code
needs: `fitting/GarmentComposer.h`, `fitting/MeasuredFabric.h`, `garment/ConstrainedTriangulation.h`,
`physics/ClothCrossingGuard.h`, `physics/XPBDMembrane.h`, `physics/FabricCalibrationBenchmarks.h`,
`physics/FabricMeasurementData.h`, `core/AtomicFile.h`, `core/BackgroundJob.h`, `validation/Validators.h`.
Only committed upstream code was taken; the uncommitted phase 22 work in `D:\clo3d` was not read into the copy.

Procedure used (no file in `D:\clo3d` was written):

1. `git archive` of `8dc35d5` and `e251ab8` into a scratch folder (line endings normalised to LF).
2. A three-way merge per locally changed header (`git merge-file local base upstream`). 10 of 11 merged without
   conflict; `fitting/GarmentSimulation.h` had two adjacent-addition conflicts (upstream `seamHinges_`, local
   `bastingBegin_`), resolved by keeping both. `copyStateFrom` now also copies `bastingBegin_` (marked `CharacterCreator:`).
3. Every other vendored header taken from `e251ab8`; the include closure resolved relative to each header.
4. The patch regenerated as `diff e251ab8 -> vendored` (11 headers) and checked with `git apply --check` on a fresh
   `e251ab8` tree.

What changes for CharacterCreator by default (upstream keeps every new solver feature opt-in):

- Seams sewn into more than one seam (several plies) get one segment count for all their edges; garment documents with
  a composer design are meshed with outline recovery (constrained triangulation) where the Delaunay mesh loses
  boundary segments.
- Measured on `garment_engine_test` (same machine, full run): fit seam gap max 0.01 -> 0.03-0.07 mm, stretch p95
  5.18 -> 5.26 % (fit 1), particles inside the body after settling 8 -> 13, 10 -> 9, 6 -> 5; all gates unchanged and
  passing (25/25). Fit times rose 20-35 %, measured while the GUI regression suite ran on the same CPU (not comparable).

New in the editor on top of the update: the garment composer (`add_garment {style: "pattern", design: {...}}`,
`garment_command compose_garment`), the per-garment opt-in physics of pattern garments (`pressedSeams`,
`contactFriction`, `joinedSeams`, `movingFit`, `crossingGuard`, `threadStretch`) and printable pattern export
(`docs/clothing/CLOTHING_SYSTEM.md`).

## Earlier audit (2026-12-15, base `8dc35d5`)

The first byte comparison reported 26 headers that differ between `app/third_party/clo3d` and `D:\clo3d\cpp`. A
comparison that ignores line endings and also compares each side with the base commit shows:

| Category | Headers | Meaning |
|---|---|---|
| Identical | 74 | same bytes |
| Line endings only | 18 | identical to both the base and upstream once CR is ignored (`core.autocrlf=true` checkout on one side) |
| CharacterCreator-local changes | 8 | changed relative to the base; **upstream has not changed these files since the base** |
| Upstream-only changes | 0 | nothing in upstream `main` (committed) needs to be brought into CharacterCreator |

Since then the local changes grew to 11 headers (open shirt, tucked tee, sloped shoulders, basting; see `PROVENANCE.md`).
The current list: `fitting/AvatarGarments.h`, `fitting/BlouseGarments.h`, `fitting/GarmentConversion.h`,
`fitting/GarmentDocument.h`, `fitting/GarmentSimulation.h`, `fitting/OutfitBuilder.h`, `fitting/PatternCommands.h`,
`fitting/SareeOutfit.h`, `garment/SewnGarmentBuilder.h`, `pattern/BlousePatternGenerator.h`,
`scene/DeformableBodyCollider.h`.

## Rules for updating the vendored copy

1. Never copy upstream headers over `app/third_party/clo3d` wholesale: that silently drops the 11 local changes.
2. To move to a newer clo3d commit `<new>`:
   ```powershell
   # in a scratch folder: start from the new upstream files, then re-apply the local changes
   git -C D:\clo3d archive <new> cpp | tar -x -C scratch
   git apply --directory=scratch -p1 app\third_party\clo3d\patches\charactercreator-local-changes.patch
   ```
   Resolve any rejected hunks, copy only the headers CharacterCreator includes, regenerate the patch against `<new>`,
   update the table above and `PROVENANCE.md`, and run `garment_engine_test` plus `tests/test_garment.py`.
3. Better long-term: upstream the 11 changes into clo3d on a feature branch (they need clo3d's own validation: its
   AGENTS.md requires opt-in behaviour and measured evidence for solver changes, and its CTest suite takes ~1 h), then
   consume clo3d unmodified.

## Windows build compatibility

The vendored headers compile with MinGW-w64 GCC 12.2 (`-std=c++20`) as part of `character_creator` and
`garment_engine_test` without source changes; clo3d itself is developed on the same toolchain. Warnings from the
headers (`-Wmissing-field-initializers` in `footwear/SockGarments.h`) are pre-existing and unrelated to the port.

## Licence

clo3d has no licence file; it is owned by this project's author and not for redistribution until licensed. The SMPL
data in the asset folder `clo3d/avatars/smpl` is SMPL-derived (non-commercial research licence).
