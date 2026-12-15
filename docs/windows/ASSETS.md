# Runtime assets on Windows

The character data the editor needs (FLAME heads, rigs, photo-baked skins, SMPL body and motions, garments, scanned
head, ML models) is **not in git**: FLAME 2020 and SMPL are non-commercial research licences that forbid
redistribution, and the subject heads and skins are derived from people's photos (personal data). The data lives in a
separate folder that mirrors the repository's `assets/` layout:

```
D:\CC\
├── CharacterCreator\              this repository (tracked: fonts, README stubs, subjects.example.json)
└── CharacterCreatorAssets\
    ├── MANIFEST.sha256            sha256sum format: "<hex>  assets/<path>"  (418 files)
    ├── restore.sh                 Linux restore (rsync + sha256sum)
    └── assets\                    heads, skin, parametric, body, clo3d, garments, external, models, third_party, thumbs, ui, ...
```

## How the editor finds them

The editor does not need the assets copied into the repository. Its asset resolver (`cc::assets`,
`app/include/cc/assets/AssetResolver.hpp`) treats several folders as layers of one overlay; a relative asset path such
as `heads/girl_ohp_head.obj` resolves to the first layer that contains it:

| Priority | Source | Example |
|---|---|---|
| 1 | `--assets <dir>` on the command line (repeatable) | `character-creator.exe --assets E:\cc-data` |
| 2 | `FB_ASSET_ROOT` environment variable (`;`-separated list on Windows) | `$env:FB_ASSET_ROOT = "E:\cc-data"` |
| 3 | `"asset_root"` in `%APPDATA%\CharacterCreator\config.json` | `{"asset_root": "E:\\cc-data"}` |
| 4 | sibling checkout `<repo>\..\CharacterCreatorAssets\assets` | the default on this machine |
| 5 | the repository's own `assets\` | tracked fonts, README stubs, a restored copy |
| 6 | `<exe dir>\assets` | packaged / installed layout |

Each folder may be given either as the asset folder itself or as its parent (a folder that contains `assets\`). The
repository's `assets\` is always a layer, which is how the tracked fonts are found when everything else comes from the
sibling folder. The startup log prints the layers:

```
[assets] project root: D:\CC\CharacterCreator
[assets] layers:
  [0] sibling: D:\CC\CharacterCreatorAssets\assets
  [1] project: D:\CC\CharacterCreator\assets
```

If no head is found the editor prints a warning and does **not** substitute placeholder geometry.

The project root itself (for `cache\`, `artifacts\`, `pipeline\`, `agent\`) is found by walking up from the executable
to the first folder with `app\CMakeLists.txt` and `pipeline\`, so any build directory depth works.

Writable outputs never go into the asset folders: imported motion graphs and pipeline logs go to `artifacts\`, caches to
`cache\`. One exception is inherited from the original layout: saved Feature Editor presets go to `custom_parts\` of the
layer that holds it (the sibling folder by default), which `verify` then reports as unexpected files only if they
replace manifest entries.

## Verify

```powershell
.\.venv\Scripts\python.exe tools\cc_assets.py verify            # hash every manifest entry in the asset source
.\.venv\Scripts\python.exe tools\cc_assets.py verify --quick    # presence only
.\.venv\Scripts\python.exe tools\cc_assets.py verify --json artifacts\assets\verify.json
.\.venv\Scripts\python.exe tools\cc_assets.py status            # where the editor will look, per feature group
```

`verify` streams every file through SHA-256 (4 MiB chunks), reports missing, mismatched and unreadable files, and
summarises the feature groups (`editor-head`, `editor-body`, `garments` are required; `ui`, `photo-pipeline`,
`video-motion`, `scan-detail` optional). It prints paths and sizes only, never file contents. Exit code 0 = all good,
1 = missing/corrupt, 2 = bad manifest or usage.

Result on the development machine (2026-12-15): **418/418 OK, 0 missing, 0 mismatched, 854 MiB hashed**, every
group complete.

## Restore into the repository (optional)

Only needed for a self-contained checkout (e.g. to move the repository without the sibling folder):

```powershell
.\.venv\Scripts\python.exe tools\cc_assets.py restore --dry-run     # list what would be copied
.\.venv\Scripts\python.exe tools\cc_assets.py restore               # copy missing files
.\.venv\Scripts\python.exe tools\cc_assets.py restore --overwrite   # also replace files whose hash differs
```

Each file is copied to `<name>.cc-partial`, its hash is checked against the manifest, and only then is it renamed into
place (atomic on one volume), so an interrupted restore never leaves a truncated model. Existing files that differ are
reported, not replaced, unless `--overwrite` is given. Long paths (> 240 characters) use the `\\?\` prefix. This
replaces `restore.sh`, which needs `rsync` and `sha256sum`.

`assets\` is git-ignored apart from the tracked files, so restored data cannot be committed by accident; still, never
`git add -f` anything under it.

## Licences

Keep the asset folder private: do not upload it to GitHub, CI artefacts, cloud drives shared with others, or AI/model
APIs. See [the top-level README](../../README.md#assets-and-data-use) and `assets/README.md` for each item's licence.
