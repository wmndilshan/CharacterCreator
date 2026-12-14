# Contributing

Thanks for working on Character Creator. This page is the short version: the linked documents have the details.

## Before you start

1. **Build it.**
   - Windows: [docs/windows/BUILD.md](docs/windows/BUILD.md) (MinGW-w64 GCC + Ninja, CMake presets).
   - Linux: the README's quick start.
2. **Get the runtime assets.** They are not in git (FLAME / SMPL licences, photo-derived data). Check them out
   next to the repository as `../CharacterCreatorAssets`, or point `FB_ASSET_ROOT` at them. See
   [docs/windows/ASSETS.md](docs/windows/ASSETS.md). Then run
   `python tools/cc_assets.py verify` to confirm they are complete.
3. **Read the architecture.**
   - [docs/architecture/overview.md](docs/architecture/overview.md)
   - [docs/architecture/module_boundaries.md](docs/architecture/module_boundaries.md): where new code goes, and what
     may depend on what.

## Rules that are not negotiable

- **Never commit runtime assets** or anything derived from them: meshes, textures, model weights, captures of a
  character. `.gitignore` fails closed on `assets/**`. Do not work around it.
- **Never commit credentials.** API keys come from the environment (`DEEPSEEK_API_KEY`, `OPENAI_COMPAT_*`).
- **The automation bridge stays local.** Do not add network listeners. Windows uses a per-user named pipe that
  rejects remote clients; Linux uses a Unix socket in the user's runtime directory.
- **Do not replace real character data with placeholders** to make a test pass. If an asset is missing, the test
  reports BLOCKED.
- **Vendored clo3d** (`app/third_party/clo3d`): changes are recorded in `PROVENANCE.md` and the patch under
  `patches/`. Fix upstream on a clo3d branch where possible. See
  [docs/architecture/clo3d_integration.md](docs/architecture/clo3d_integration.md).

## Workflow

- Branch from `main` as `<type>/<short-description>`, and commit in
  [Conventional Commits](https://www.conventionalcommits.org/) style. See
  [docs/development/git_workflow.md](docs/development/git_workflow.md).
- Follow [docs/development/code_style.md](docs/development/code_style.md): platform code goes behind
  `cc::platform`, asset paths go through `cc::assets`, and there are no shell command strings.
- Do not force-push shared branches. Do not rewrite the `baseline/*` tags.

## Tests

Run what your change touches, and say in the pull request what you ran:

```bash
ctest --preset windows-mingw-release -LE slow      # native unit tests + quick garment engine (Linux: linux-release)
python tests/run_all.py                            # GUI end-to-end suites against the real editor (needs assets + GPU)
python tests/run_all.py studio capture             # or just the suites you touched
cd agent && npm test                               # agent unit tests
```

See [docs/windows/TESTING.md](docs/windows/TESTING.md) for what each suite covers and the current results.
Performance claims need a measurement: [docs/windows/PERFORMANCE.md](docs/windows/PERFORMANCE.md) describes
`tools/bench/gpu_bench.py`, which records the GPU with every number.
