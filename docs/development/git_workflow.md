# Git workflow

Development happens in this one repository with short-lived topic branches. No copies of the project per phase
(`phaseNN/`, `*_v2/`): history lives in git, not in the file tree.

## Branches

`main` is the integration branch and must always build. Work happens on a branch named `<type>/<short-description>`:

| Prefix | For |
|---|---|
| `feature/` | new user-visible capability (`feature/native-windows-port`, `feature/windows-ai-bridge`) |
| `fix/` | a bug fix (`fix/windows-asset-resolution`) |
| `refactor/` | restructuring without behaviour change (`refactor/application-entrypoint`) |
| `perf/` | measured performance work (`perf/gpu-hair-upload`) |
| `test/` | tests only (`test/windows-gui-e2e`) |
| `build/` | build system, presets, dependencies (`build/cmake-presets`) |
| `docs/` | documentation only |
| `chore/` | maintenance (tooling, ignore rules) |

Use one branch per coherent piece of work, not per edit. Sub-branches or worktrees are worth it only when they give
real isolation (e.g. an experiment that may be thrown away).

Baselines that must stay recoverable get an annotated tag, e.g. `baseline/linux-a89b496` (the last Linux-only commit
before the Windows port).

## Commits

[Conventional Commits](https://www.conventionalcommits.org/) style, imperative mood, a scope where it helps:

```
build(windows): add native CMake presets
feat(platform): implement Windows local bridge
fix(assets): resolve sibling runtime assets
refactor(renderer): extract OpenGL context initialization
perf(hair): reduce groom upload stalls
test(gui): add Windows editor smoke workflow
docs(windows): document installation and GPU selection
```

The body says *why* and records evidence for behaviour changes (test names, measured numbers). Commit units that
build and pass their tests; never commit "update", "fix", "final".

Never:
- force-push shared branches or rewrite `main` / tagged baselines;
- merge unfinished work into `main`;
- commit runtime assets (FLAME/SMPL derivatives, subject heads, skins, scans): `assets/**` is ignored on purpose;
- commit secrets (`.env`, API keys) or build output (`build/`, `app/build/`, `agent/dist/`, `.venv/`).

## Vendored code

`app/third_party/` is changed only deliberately: record the upstream revision and every local change
(`app/third_party/clo3d/PROVENANCE.md`, `docs/architecture/clo3d_integration.md`, `app/third_party/README.md`).
