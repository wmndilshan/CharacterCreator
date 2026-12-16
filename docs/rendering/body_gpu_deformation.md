# GPU body and face deformation: measured decision

**Decision: not implemented in this branch.** The measurements show the GPU would not remove the bottleneck, so no GPU
skinning or GPU facial deformation code was added, and no CPU/GPU parity claims are made.

## Where the CPU time goes

From `tests/bench_render_features.py` on the GTX 950M machine (see
[../windows/GPU_PHOTOREALISM_BENCHMARK.md](../windows/GPU_PHOTOREALISM_BENCHMARK.md)):

| Scene | Stage | ms / frame |
|---|---|---|
| Full body, walk + garments | whole CPU frame | ~30.6 |
| | `body.pose` (linear-blend skinning + collider proxies) | 11.0 |
| | of which `body.pose.collider` | 6.1 |
| | `body.cloth` (XPBD, CPU reference solver) | 11.3 |
| | of which `body.cloth.body_collision` | 8.4 |
| Facial animation | `face.evaluate_upload` (expression rig + upload) | 0.44 |

## Why GPU skinning does not pay here

- Cloth collides against the posed body on the CPU, so the CPU needs the skinned positions every frame either way.
  GPU skinning would mean skinning twice, or reading back from the GPU, which stalls on this driver.
- The skinning part of `body.pose` is at most about 5 ms (11.0 minus 6.1 for the colliders). The colliders are derived
  from the skeleton, not the skinned mesh, so they stay on the CPU too.
- The largest single cost is cloth body-collision (8.4 ms). The instructions are explicit that the XPBD solver is not
  to be rewritten for the GPU, and that the CPU reference solver must be preserved.
- Facial deformation is 0.44 ms per frame: moving it to the GPU would save at most that, against a 113-120 FPS face
  scene that is GPU-bound already.

## What would be worth doing

1. **Asynchronous pose to cloth**: pipelining pose and cloth across frames (one frame of latency) would hide about 11 ms
   on a multi-core CPU without touching the solver.
2. **Body-collision broad phase**: 8.4 ms for a ~7k-vertex body points at the collision query, not the solver. A tighter
   spatial hash per frame is CPU work with a CPU reference.
3. **GPU skinning for render-only meshes** (body parts hidden under garments are still skinned for collision; visible
   skin could be skinned in the vertex shader from the same bone palette). This saves upload bandwidth, not CPU time.
   Only worth it once 1 and 2 are done.
