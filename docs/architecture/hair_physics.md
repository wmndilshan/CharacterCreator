# Hair combing and hair physics

How a strand gets its place on the head, how it moves, and what keeps it off the skin and the clothes.

| Part | File |
|---|---|
| Strand generator (flow, ear, front edge) | `core/include/fbhair/Groom.hpp`, presets in `StyleSpec.hpp` |
| Guide simulation | `core/include/fbhair/HairSim.hpp` |
| Real surface of the upper body and its clothes | `core/include/fbhair/TorsoSurface.hpp`, points from `BodySystem::torsoSurface` |
| Controls: one table for the panel, the command and saved projects | `app/include/HairPhysics.hpp` |
| Frame loop, worker thread, sleep | `app/src/FBHairStudio.cpp` |
| Panel (Hair tab and Hair designer) | `hair20::drawPhysics` in `app/src/hair_ui.inl` |
| Command `hair.physics`; wind only: `hair.wind` | `app/src/bridge_dispatch.inl` |
| Agent tools `hair.set_physics`, `hair.set_wind` | `agent/src/tools/catalog.ts` |

## Combing

- Hair combed back leaves the front edge upwards and back, and falls down at the back of the head. The strands of the front edge
  are finer and start in slightly different directions, so the edge is not a ruled line.
- Hair passes an ear in one of two ways: tucked behind it, or lying over it in one gentle slope (`drapeOverEar`). Several
  rules pushing against each other there used to make wings beside the head.

## The solver's rules

- **Each guide is moved in the head's frame.** It is carried with the head, then feels a share of the head's acceleration
  (`inertia`), limited softly, so a running step does not throw the hair up.
- **Combed is at rest.** Gravity is cancelled in the combed place. A groom combed closer to the skin or the ear than hair
  would fall keeps that closeness near its place (`combed`), so a manual or photographed groom does not slide.
- **Exact lengths.** Strands never stretch.
- **Neighbours move together** (`cohesion`): six nearest guides of the same lock group share velocity.
- **No twitching.** A guide caught between two contacts that takes back its last step only goes part of the way.
- Steps are about 1/42 s, at most 3 per frame.

## Off the body

The head's distance field has five generic body capsules. They are posed with the chest. With a full body on, the surface is
measured instead: `TorsoSurface` keeps a radius around the spine per height and direction, filled each frame from the posed
skin and the worn cloth. The shaders keep the strands around a guide on the outer side of it (`fbhOnSurface`).

## Late steps

The simulation runs on a worker, so a finished step is one or two frames old. Two rules follow:

- The head is always drawn where it is **now**. The hair is carried rigidly to that pose. (Drawing the head where the hair was
  took it off the neck of a running body.)
- Hair over the shoulders is laid on the clothes of the current frame before it is drawn (`FBHairStudio::layOnTorso`).
  The simulation does not see that correction.

A comb stroke is shown before the groom is rebuilt. The solver still knows the old shape, so it waits until then (`previewing_`).

When nothing moves the hair settles, then sleeps and costs nothing. `FB_HAIR_PHYSICS=0` starts the editor with rigid hair.

## Where the ideas come from

Letting hair feel only a share of the head's acceleration, and keeping the local shape of each lock, were ideas taken from
looking at mesh-2-hair (MIT). No code was copied from it or from any other reference repository.

## Checks

`tests/native/hair_motion_test.cpp` measures combing and motion on a head mesh. `tests/test_hair_physics.py` drives the editor.
