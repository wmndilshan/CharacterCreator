# AI agent testing on Windows

The agent edits the character only through typed internal commands (`cmd.apply` and friends over the local
named-pipe bridge). Mouse-click control is not used as an editing API; scenario A checks that no UI events are used.

## Deterministic tests (no model, no key)

```powershell
cd agent
npm test                       # unit tests: schemas, agentic loop
node dist\tests\e2e_agent.js   # scripted planner against the real editor; every scenario by default (name some: ... K L M)
```

| Suite | Result | Covers |
|---|---|---|
| unit | PASS 4/4 | vector store, context optimiser, agent runner (fast path, clarification, safe-alternative pivot, session trust), portable JSON Schema |
| e2e A | PASS 4/4 | UI tree, ambiguous-label error with candidates, hairstyle through the internal command, catalog |
| e2e B | PASS 8/8 | groom, curl, pigment, highlights off, internal commands only, **rendered hair colour change** |
| e2e C | PASS 5/5 | smile channels, blink, gaze, rendered close-up changes |
| e2e D | PASS 7/7 | blouse and skirt through the garment engine, colours, a style parameter, dynamic cloth, project save |
| e2e J | PASS 8/8 | approval-gated research export, project reload (hair, FACS, garments, timeline), two valid GLBs |
| e2e K | PASS 6/6 | manual XGen-style guide groom through the `groom.*` tools: head hair with clump + noise, centre parting, brows and lashes from the face landmarks; internal commands only; rendered head changes (see `docs/architecture/manual_groom.md`) |
| e2e L | PASS 6/6 | realistic guide groom from a built-in style: `groom.presets`, `groom.begin {from: style, style: long_curly}` gives guides plus curl and frizz modifiers and a scalp coverage layer; then trim, frizz and `groom.render` (specular, roughness); `groom.settings` reads the 2M point budget |
| e2e M | PASS 6/6 | the XGen workflow: guides rebuilt to 10 CVs, density as a total count (80,000 strands), clump from guides, noise and cut with per-strand `rand(lo, hi)` expressions, `rand()` width and length; an out-of-range expression is refused (`OUT_OF_RANGE`) |

## What changed in this branch

### Scenario B: hair colour checked on the rendered image

- **Missing tool.** The scenario called `tools/hair_tone.py`, which did not exist (also absent at `a89b496`). The
  tool is now in the repository:
  - it measures the head's hair band against the backdrop on a viewport capture;
  - `--json` gives machine output, and `--debug <png>` writes the mask it used;
  - a pixel counts as hair if its brightness differs from the backdrop by more than 28 grey levels, **or** its
    chroma differs by more than 8. The chroma rule exists because dark brown hair is about as bright as the
    backdrop.
- **Real defect.** Once the check could run, it failed for a real reason: asking for "dark brown" left the auburn
  highlight strands of the Girl subject profile untouched. That profile has `highlightFraction` 0.92, so the hair
  stayed red. Three parts fix it:
  - the highlight fields are now part of the typed `hair.set` command (`highlightFraction`, `highlightEumelanin`,
    `highlightPheomelanin`) and of the agent's hair tool;
  - every colour edit regenerates the groom, because pigment is baked per strand at generation;
  - the tool result tells the model when highlights still cover more than 5 % of the hair.
- **Result.** The plan now turns highlights off for a solid colour, and the hair band's redness falls from 21.9 to
  2.1 (the check needs a drop of more than 40 %).

### Scenario D: expectation corrected, not weakened

The old check expected the skirt to be dynamic cloth and the blouse to follow the skin. The garment engine's fit
rule (`GarmentEngine::isLoose()`) makes every garment except briefs and boxer briefs dynamic XPBD cloth. That rule
is deliberate and was not changed. The check now asks for what the engine documents:
- both garments must report `dynamic_pbd`;
- the engine's `dynamic` flag must agree.

A garment that silently fell back to skin-following now fails the check.

## Live model (DeepSeek)

The user authorised a DeepSeek key for testing. It was passed only as the environment variable `DEEPSEEK_API_KEY`.
It was never written to a file, log, commit or report; a grep over `artifacts\` and `agent\dist\` after the run
found no trace of it.

`FB_CLOUD_VISION` stayed unset, so no viewport image was sent to the cloud: renders of the restricted heads
(Girl scan, FLAME/SMPL) are not authorised for upload. The model saw only text: tool schemas, tool results and
state summaries.

| Item | Value |
|---|---|
| Model | `deepseek-flash` |
| Task | shoulder-length wavy hair, a smile, a blue garment, rotate the camera, save |
| Status | `done`, every requested change verified against editor state |
| Model calls / tool calls | 16 / 24 |
| Tool failures | 3, all recovered by the model itself: `garment.fabric` and `garment.add` called with empty arguments (`INVALID_ARGUMENTS`), and an invented tool `render.camera` (`UNKNOWN_TOOL`). The typed command layer rejected each one before it reached the editor, and the model retried with valid calls. |
| Cost / time | $0.011 / 163 s |
| Report | `artifacts\agent_live\deepseek_session.json` (local, not committed) |

This is one live run. It shows the loop works end to end on Windows with a real model. It is not a statistical
evaluation of model quality.
