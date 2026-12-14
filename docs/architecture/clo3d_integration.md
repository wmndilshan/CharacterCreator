# clo3d garment engine integration

CharacterCreator's wardrobe (garments, accessories, footwear, XPBD fitting) uses the clo3d engine, a separate project
by the same author (`D:\clo3d`, GitHub `wmndilshan/clo3d`). The editor consumes a **header-only subset** copied into
`app/third_party/clo3d/`. This page records exactly which clo3d revision that copy corresponds to and how it differs.

## Consumed revision

| | |
|---|---|
| Upstream repository | `D:\clo3d` (branch `main`) |
| Base commit | `8dc35d5066a9fb408c6f94e21a642b46a76b6609` ("feat: imporove performance") |
| Vendored headers | 100 (`find app/third_party/clo3d -name '*.h'`) |
| Local modifications | 8 headers, kept as `app/third_party/clo3d/patches/charactercreator-local-changes.patch` (32 hunks, applies cleanly to the base) |
| Audit date | 2026-12-15 |

## Audit result (2026-12-15)

The first byte comparison reported 26 headers that differ between `app/third_party/clo3d` and `D:\clo3d\cpp`. A
comparison that ignores line endings and also compares each side with the base commit shows:

| Category | Headers | Meaning |
|---|---|---|
| Identical | 74 | same bytes |
| Line endings only | 18 | identical to both the base and upstream once CR is ignored (`core.autocrlf=true` checkout on one side) |
| CharacterCreator-local changes | 8 | changed relative to the base; **upstream has not changed these files since the base** |
| Upstream-only changes | 0 | nothing in upstream `main` (committed) needs to be brought into CharacterCreator |

The 8 locally modified headers:

| Header | Change (from the patch's comments) |
|---|---|
| `fitting/BlouseGarments.h` | Phase 19 closed blouse placket (button stand lap), an opt-in field of the blouse spec |
| `fitting/GarmentDocument.h` | closed placket **on by default** for documents built by CharacterCreator (marked `// FaceBuilder:`; Phase 19 measurement: front gap max 28 → 0 mm, stretch p95 0.090 → 0.089; clo3d's default stays off); `sareePatternFamily` field |
| `fitting/GarmentConversion.h` | exact or approximate (`allowApproximate`) conversion of engine patterns to editable pattern data: arbitrary curves fitted as cubic Béziers, waistband edges, closed-outline tolerance |
| `fitting/PatternCommands.h` | `approximate` flag passed through to the conversion |
| `fitting/GarmentSimulation.h` | `seamReprojectFriction` option (Phase 16; **off by default**, so clo3d behaviour is unchanged unless enabled) and a p98 particle-speed statistic |
| `scene/DeformableBodyCollider.h` | parallel per-particle body projection (Phase 19), statistics merged afterwards |
| `fitting/OutfitBuilder.h`, `fitting/SareeOutfit.h` | small adjustments (≤ 6 changed lines each) used by `GarmentEngine.cpp` |

`PROVENANCE.md` names a clo3d branch `facebuilder/phase19-blouse-placket`. That branch does **not** exist in
`D:\clo3d` (checked 2026-12-15: only `main`, `feature/accessories-subsystem` and `feature/footwear-subsystem`), so the
patch file is the only record of these changes outside the vendored headers.

`D:\clo3d` also has 44 uncommitted files in its working tree (desktop app shell, school-uniform screenshots, the Python
agent). They are outside the vendored subset and were left untouched.

## Rules for updating the vendored copy

1. Never copy upstream headers over `app/third_party/clo3d` wholesale: that silently drops the 8 local changes.
2. To move to a newer clo3d commit `<new>`:
   ```powershell
   # in a scratch folder: start from the new upstream files, then re-apply the local changes
   git -C D:\clo3d archive <new> cpp | tar -x -C scratch
   git apply --directory=scratch -p1 app\third_party\clo3d\patches\charactercreator-local-changes.patch
   ```
   Resolve any rejected hunks, copy only the headers CharacterCreator includes, regenerate the patch against `<new>`,
   update the table above and `PROVENANCE.md`, and run `garment_engine_test` plus `tests/test_garment.py`.
3. Better long-term: upstream the 8 changes into clo3d on a feature branch (they need clo3d's own validation: its
   AGENTS.md requires opt-in behaviour and measured evidence for solver changes, and its CTest suite takes ~1 h), then
   consume clo3d unmodified.

## Windows build compatibility

The vendored headers compile with MinGW-w64 GCC 12.2 (`-std=c++20`) as part of `character_creator` and
`garment_engine_test` without source changes; clo3d itself is developed on the same toolchain. Warnings from the
headers (`-Wmissing-field-initializers` in `footwear/SockGarments.h`) are pre-existing and unrelated to the port.

## Licence

clo3d has no licence file; it is owned by this project's author and not for redistribution until licensed. The SMPL
data in the asset folder `clo3d/avatars/smpl` is SMPL-derived (non-commercial research licence).
