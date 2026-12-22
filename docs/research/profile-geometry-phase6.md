# Phase 6: native profile workflow and profile / outline / cranium geometry

Branch `feature/deca-guided-face-detail`, starting from `e4782fb`. The native workflow (P0) is in sections A–D; the
geometry research (P1) is in sections E–M.

## A. Repository baseline

- HEAD `e4782fb`, branch `feature/deca-guided-face-detail`. The worktree held only the user's unstaged `.gitignore`
  change, which is kept unstaged.
- Protected artifact: `artifacts/photo_builds/studio_photo/` (21 files, the Washington plaster build from the
  phase-5 live test). Its SHA-256 manifest was taken at the start (`recon_research/bench/p6/`) and re-checked after
  every native test: unchanged. No build in this phase wrote there.
- Machine: Intel i5-2400 (4 threads), 7.7 GiB RAM, Intel integrated graphics, no CUDA. One heavy job at a time,
  memory-capped (`systemd-run MemoryMax`), BLAS threads 2 unless stated.

## B. Native UI defect

The dialog had three problems:
- **Clipped status.** The photo dialog opened at a fixed 530 × 286 px (`CharacterCreatorUI.cpp`,
  `ui.showPhotoModal` window). Its rows (two help lines, three path rows, gender) already fill that height. The
  status line and the Generate / Refine / Close buttons sit below, so after a build they were scrolled out of view.
  The phase-5 screenshot shows the status cut off and Generate hidden. The status was one `TextWrapped` string, so
  the reason could only be read by scrolling or resizing.
- **Blank profile slots.** After a build, `syncUiPhotoFields` (`main_loop.inl`) copies only the front photo into the
  dialog, from the landmark preview. Left and Right were never filled, whether the dialog or the bridge started the
  build. Pressing Generate again would therefore silently rebuild front-only. This was a UI synchronisation gap: the
  builder always received the right inputs (bridge `photo.build` → `launchPhotoTo3DWithLandmarks` →
  `runPhotoBuilderSync`).
- **No layout check.** `studio.get_ui_tree` lists controls, not wrapped text, so no test could see the status.

## C. Native UI correction

**Data.** `pipeline/profile_gate.py status()` writes `profile_status` (`cc_profile_status_v1`) to
`character_meta.json`. Per side it records:
- `status`: `used`, `left_out` or `not_used`;
- `step`: `pose_check`, `profile_outline`, `camera_check`, `fit_check` or `gate_off`;
- `reason`, the measured `value` and its `limit`, and the input `path`;
- plus `geometry`: `front_and_profiles` or `front_only`.

`summary()` is now derived from it and gives byte-identical text; it was checked on the saved Washington meta.

**Formatting.** `app/include/photo_status.hpp` `describePhotoResult(meta, inputs)` is pure and header-only. It
produces:
- a one-line headline ("3D Human built from photo - left used, right left out");
- detail lines: each profile's decision, a short reason, "Residual 1.378 x face height (allowed 0.30)", the geometry
  source, and the inputs, tagged "started by the assistant / bridge" or "loaded build";
- a full copy text that includes the raw builder summary and full paths.

It handles older metas (only `profile_summary`, split at top-level "; ", so nested reasons survive), refusals (short
in the headline, long in the details) and malformed fields, and never throws.

**Dialog** (`CharacterCreatorUI.cpp`):
- the height fits the content (`SetNextWindowSize(530, 0)`) and is re-fitted for 3 frames when a result arrives;
- the headline appears in green, or orange for a refusal (`photoStatusError`);
- the details sit in a bordered, wrapped child region. It is capped at 10.5 lines or 35 % of the editor height and
  scrolls beyond that;
- a "Copy details" button copies the full text;
- each frame records its geometry (`photoDialogLayout`: window, headline, details box, Generate button, scroll
  extents).

**Wiring** (`main.cpp`, `main_loop.inl`, `bridge_dispatch.inl`):
- the photo worker records the inputs it was given and who started it (`dialog`, or `agent` for bridge
  `photo.build`);
- completion and `--from-photo-meta` both use `describePhotoResult`;
- after a successful build, empty Left/Right slots are filled with the profiles actually used; a typed path is
  never replaced; loaded builds leave the slots alone;
- `photo.status` adds `profile_status` and `inputs` (with `source`);
- `studio.get_state photo` adds `status`, `fields`, `dialog` (layout) and `last_inputs`;
- `CC_PHOTO_BUILD_DIR` (tests only) redirects the editor's build folder away from `studio_photo`.

Front-only builds close the dialog as before and show no details box.

**Tests:**
- `tests/native/photo_status_test` (ctest `photo_status`, 33 checks): legacy and structured metas, long and multiple
  reasons, nested "; ", front-only from the dialog / loaded / bridge, short and long refusals, malformed metadata, gate
  off, right-only, both used. Mutation-checked: flattening the "; " split and dropping the residual line each fail it.
- `tests/test_photo_dialog.py` (native driver; see D).
- `pytest -q tests/`: 105 passed. The audit-hook probe imported the new driver with no side effects, and the source
  tree hash was unchanged.

## D. Native verification

**Fixture mode, no builder run.** `tests/test_photo_dialog.py`, 79/79 checks. Each fixture build is copied into the
driver's output directory and loaded with `--from-photo-meta`. The dialog is then opened from the Character menu,
like a user would. The checks read the editor's own state and the screenshot:

| Fixture | What it exercises | Result |
|---|---|---|
| `legacy` (read-only copy of the protected Washington build) | meta with only `profile_summary` | headline, 8 detail lines, box 176 px, no scrolling |
| `plaster_lr` (new CLI build) | structured status, left used / right left out | 9 lines, box 196 px, no scrolling |
| `mills_l` | the only profile left out → front-only geometry | "Residual 0.917 x face height (allowed 0.30)", "Geometry: front photo only" |
| `front` | front-only build | no details box; dialog 326 px tall with Generate visible |
| `plaster_lr_long` (synthetic long reasons) | scrolling | box capped at 226 px, scrolls 12 px internally; the dialog itself does not scroll |

The checks for every fixture:
- dialog window `scroll_max_y == 0`: nothing hidden at its fitted size;
- headline, details box and Generate button all inside the window, and the window inside the editor;
- headline above the details box, details box above Generate, with no overlap;
- every detail line present in the copy text;
- editable slots not overwritten by a loaded build.

![long details scroll inside a capped box](img/p6-dialog-long-details.png)

**Bridge mode: one real build, isolated.** `test_photo_dialog.py --bridge-build`, 22/22 checks. A bridge
`photo.build` of Washington plaster (front + left + right, cached prior) ran with `CC_PHOTO_BUILD_DIR` inside
`artifacts/tests/p6_bridge_build/`. The build took 53 s. The checks:
- written to the test folder; `studio_photo` hash unchanged;
- `photo.status.inputs` = the three paths with `source: agent`;
- `profile_status` and `profiles` equal the meta;
- the dialog opened with the result: headline, the decision lines, "Inputs (started by the assistant / bridge)";
- the empty Left/Right slots now show the inputs used;
- nothing hidden; head adopted with the editor vertex count equal to the OBJ; identity prior used.

![bridge-started build: decisions, reasons and inputs, all visible](img/p6-dialog-bridge-build.png)

**Reproducibility finding.** The editor starts the builder with the machine's default BLAS thread count (4 here).
The research builds and the phase-5 live test used 2. At 4 threads the Washington build differs from the 2-thread
build by up to 0.13 mm. The unexplainable right profile's residual is 4.559 instead of 1.378, because no camera fits
it and the rigid solve lands in a different minimum. It is rejected either way. A CLI build at 4 threads is
byte-identical to the editor's, so the cause is the thread count alone, not the editor path. The test checks
"residual above its limit", not the number. Pinning the builder's thread count would make editor builds match the
benchmark; that is noted as a follow-up and not changed here.

**Not observed:**
- the clipboard contents after "Copy details" (no clipboard reader in the harness);
- a front-only build started by clicking Generate (covered by the unit test and the loaded front-only fixture);
- a refusal shown in the new layout natively (unit-tested only: `--from-photo-meta` does not load an `ok=false`
  meta).

**Verdict (P0): NATIVE_PROFILE_UI_VERIFIED_WITH_LIMITATIONS.** The profile decisions, reasons, inputs and layout
were verified in the native editor, including one real bridge build. Three behaviours above were not observed
directly.
