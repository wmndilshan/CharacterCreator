# Garment materials

## Existing

`garment.frag` is a fabric shader shared with the vendored clo3d character shaders. It has:
- woven, knit and denim twill micro-structure with yarn slub mottling, faded by `fwidth` to avoid moire;
- a derivative-based micro-normal weave bump;
- a pattern generator (solid, stripes, check, heather);
- fold-cavity and body-contact AO from the cloth clearance;
- Charlie-style grazing sheen and a GGX specular lobe.

## Changed in this branch

1. **Garments receive the key-light shadow** (chin and arms shadow the shirt, folds shadow each other). The shadow
   normal is flipped to face the camera for back faces, so the inner lining does not self-shadow through.
2. **Garments cast into the shadow map** (`BodySystem::drawShadowCasters` draws the visible garments). The collar
   shadows the neck.
3. **Exact sRGB output**, so a dark shirt meets the neck skin without the 2-3/255 step the two legacy curves produced.

The cloth simulation (XPBD, CPU reference solver) and the garment meshes are unchanged. Collision handling is not
touched.

## Evidence

`full_body` and `rear` captures in the render matrix change least (mean luma within 1-2 levels): at full-body framing
the shadow texel is about 0.6 mm and the visible effect is the shadow under the chin and arms. Garment performance is
part of the `body_walk_garments` scene in [../windows/GPU_PHOTOREALISM_BENCHMARK.md](../windows/GPU_PHOTOREALISM_BENCHMARK.md).

## Not done

Measured fabric BRDFs (for example, fitted sheen and roughness per fabric) were not added. There are no measured fabric
samples to fit, and the existing parameters are artist-set. That is a materials-capture task, not a shader task.
