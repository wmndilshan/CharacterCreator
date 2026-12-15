# Build optimisation (Windows, MinGW GCC 12.2)

Machine: i7-6700HQ, 4 cores / 8 threads, 16 GB, SSD; 35–60 % background CPU load (IDE, browser, Defender).
Preset `windows-mingw-release` (Ninja, `-O3 -march=native`).

## Where the time went

From `.ninja_log`, the slowest objects in a full build (the worst value seen across builds, so these include
contention from parallel jobs):

| Object | Time |
|---|---|
| `main.cpp` (with main_loop / bridge_dispatch / fbh_scripted_modes .inl) | 1,067 s |
| `GarmentEngine.cpp` | 660 s |
| `CharacterCreatorUI.cpp` (+15 `*_ui.inl`) | 547 s |
| `FBHairStudio.cpp`, `BodySystem.cpp`, `BodyMotion.cpp`, `WearablesEngine.cpp` | 490–540 s each |

`main.cpp` is the critical path: any edit to it, or to a header it includes, waits about 18 minutes for that
one object.

Compiled alone with the build's own command line, changing only the optimisation flag:

| main.cpp | Compile time |
|---|---|
| `-O3` | 1,059 s |
| `-O2` | 647 s |
| `-O1` | 326 s |

GCC's -O3 is superlinear here because `main()` and its lambdas form one very large function body.

## Change: `CC_MAIN_TU_OPT` (default `-O2`)

`app/CMakeLists.txt` appends `CC_MAIN_TU_OPT` to `main.cpp` only. Being last on the command line, it wins.
Every other TU keeps `-O3`. main.cpp's per-frame work is mostly glue: UI wiring, bridge dispatch and calls into the
domain TUs. The per-vertex loops live in `AnatomyController`, `BodySystem`, `Mesh`, `FBHair*`, `MeshEditor` and
clo3d. To restore -O3: `cmake --preset windows-mingw-release -DCC_MAIN_TU_OPT=-O3`.

### How the default was chosen: -O1 was tried first and caused a regression

The first version of this change used `-O1`. FPS showed no cost. Three interleaved pairs, medians
(`artifacts/perf/main_opt_ab/`):

| Scenario | -O3 FPS | -O1 FPS | Paired ratios |
|---|---|---|---|
| body animation | 32.24 | 32.27 | 1.06, 0.99, 1.00 |
| head only | 286.0 | 283.7 | 1.03, 1.00, 0.98 |

The FPS benchmark does not cover latency, though, and the latency A/B against `b838639` showed that -O1 was
**not** free (each row is a median of per-run medians, interleaved with the baseline):

| Build | Capture (`studio.capture_viewport`) | Hairstyle switch | Pairs | Data |
|---|---|---|---|---|
| baseline `b838639` | ~291 ms | ~3112 ms | 4 | `artifacts/perf/lat_ab/` |
| main.cpp -O1 | ~379 ms (**+30 %**) | ~3272 ms (**+5 %**) | 4 | `artifacts/perf/lat_ab/` |
| main.cpp -O3 | 280–315 ms (= baseline) | 3023–3152 ms (= baseline) | 3 | `artifacts/perf/lat_hyp/` |
| -O1 with allocation counting off | 348–373 ms | 3197–3591 ms | 3 | `artifacts/perf/lat_hyp/` (rules out `AllocCounter`) |

There were two causes:

1. **Capture.** `STB_IMAGE_WRITE_IMPLEMENTATION` was defined in `main.cpp`, so the PNG encoder was compiled at
   -O1. The encoder takes about 170–240 ms of the round trip for an 868×838 capture at every compression level, so
   the encoder itself is the cost. It now has its own TU, `app/src/StbImageWrite.cpp`, at the build type's -O3.
   With that split, capture was 264–282 ms against the baseline's 256–275 ms (`artifacts/perf/lat_stb/`): parity.
2. **Hairstyle switch.** Even with the stb split, -O1 stayed about 4.5 % slower (2933–3122 ms against
   2896–2934 ms). The CPU stage profile around the switches did not isolate a single stage: one 1.2 s
   `render.scene` frame dominates the difference and varies between runs. Rather than guess, the default became
   -O2.

-O2 against the baseline, 4 interleaved pairs (`artifacts/perf/lat_o2/`):

| | -O2 | baseline | Paired ratios |
|---|---|---|---|
| hairstyle switch | 3084, 3132, 3292, 3217 ms | 3069, 3071, 3110, 3272 ms | 1.005, 1.02, 1.06, 0.98 (median ~1.01, within noise) |
| capture | 300, 297, 284, 304 ms | 292, 302, 313, 292 ms | parity |

### Effect on rebuilds

| Rebuild after | -O3 (before) | -O2 (default) | -O1 (not used) |
|---|---|---|---|
| a main.cpp / `.inl` edit | 18–20 min | **~10 min** (9 min 58 s measured) | 5.6 min |
| a domain `.cpp` edit (for example `BodySystem.cpp`) | 2–3 min | 2–3 min | 2–3 min |

A developer who wants the fastest edit–compile loop and accepts the latency cost can configure
`-DCC_MAIN_TU_OPT=-O1`. Release builds should keep the default.

## Other measures

- Domain changes went into their `.cpp` files rather than headers wherever possible, because a change to a
  header included by main.cpp rebuilds main.cpp. The sculpt-stage cache is file-local in
  `AnatomyController.cpp` for this reason.
- `cc_perf` is its own static library.
- `cc/app/AppConfig` (command line) and the stb_image_write implementation are out of main.cpp. See `docs/architecture/MODULE_REFACTOR.md` for the
  next extractions.

## Not done

- Precompiled headers. GCC 12 PCH on Windows with `-march=native` and big-obj was not evaluated on this branch.
- Unity builds. These would make the critical path longer, not shorter.
- Splitting `GarmentEngine.cpp`, the next critical object at 660 s. It is dominated by the clo3d header-only
  engine it instantiates.
