# DECA architecture review and CharacterCreator integration

Scope: the local `../DECA` source and configuration were inspected as read-only research references. CharacterCreator's implementation is independent NumPy/SciPy/C++ code; no DECA source, checkpoint, FLAME asset or trained weight was copied.

## What DECA actually does

`DECA/decalib/deca.py` uses separate ResNet encoders for coarse FLAME parameters and identity detail. The released configuration in `DECA/decalib/utils/config.py` specifies 100 shape, 50 expression, 128 detail, 6 pose, 3 camera, 50 texture and 27 lighting parameters, with a 256×256 UV detail image. The 27 lighting values are 9 spherical-harmonic coefficients for each RGB channel.

`DECA/decalib/models/FLAME.py` evaluates the coarse shape, expression and articulated pose. `DECA/decalib/models/decoders.py` decodes a one-channel displacement image. Its input concatenates the 128-value identity-detail code, 50 expression values and three jaw-pose values. Consequently, the same identity code can produce different detail under another expression or jaw pose. `DECA/decalib/deca.py` displaces UV-rasterized coarse vertices along coarse normals, adds a fixed displacement correction, derives dense normals, masks the face/eye region and samples those normals for rendering. Expression transfer keeps the detail code but substitutes the target expression and jaw pose.

This is a useful separation of stable identity detail and expression-conditioned detail. It does not make every predicted displacement a measured anatomical feature: the result remains a learned, single-image estimate with lighting/texture ambiguity.

## Capability comparison

| Capability | CharacterCreator before this branch | DECA reference | Improvement in this branch |
|---|---|---|---|
| Coarse identity | Existing front fit uses 50 shape PCs; optional profile, outline and cranium stages share identity across views. | Encoder predicts 100 shape PCs with pose/camera; trained with landmark, photometric and identity constraints. | Preserve the validated geometry fit. New detail is UV-aligned and does not alter identity coefficients or neutral topology. |
| Expression | Existing fit uses 15 expression PCs plus native FACS/viseme animation. Neutral output previously discarded the fitted FLAME expression. | 50 expression PCs, six pose values, and expression transfer through the FLAME decoder. | `photo_flame_expression` stores the expression-only vertex delta transferred to the production head. Neutral suppresses it; `PhotoMatchFLAME` applies it. No guessed PCA-to-FACS conversion is used. |
| Fine wrinkles | Existing atlas high-pass colour and optional scan normal bake; no stable/expression detail separation. | Identity detail code plus expression/jaw-conditioned displacement decoder. | `face_detail.py` stores independent `identity_mm` and `expression_mm` fields and composes them with an explicit expression weight. Photo high-pass evidence is normal-only and is not represented as recovered wrinkles or metric geometry. |
| UV displacement | No portable measured-height bundle. | 256×256 one-channel normal displacement, fixed correction and dense-normal derivation. | Arbitrary-resolution float32 millimetre fields, signed uint16 PNG encoding over ±8 mm, UV-scale-aware tangent normals, confidence and coverage. This is an offline data path; native tessellation/displacement evaluation is not implemented. |
| Detail persistence | Textures and scan normal maps are saved with a build. | Detail remains in the encoded detail vector and generated UV outputs. | `face_detail.npz` plus `detail_manifest.json`, file SHA-256 hashes, normal/displacement PNGs and verification. Photo relief writes its normal, confidence and JSON provenance. |
| Animation compatibility | CPU-authoritative production mesh, FACS, visemes, jaw and eye rig. | FLAME topology is retained; expression and jaw codes condition detail. | Neutral identity is invariant under expression weight zero. The existing rig applies the photo expression delta; detail bundle composition keeps identity and expression layers separate. Dynamic UV-detail sampling in the native shader remains future work. |
| Lighting separation | Existing parametric de-lighting, region colour calibration and native PBR/diffusion renderer. | Regresses 27 SH lighting values and uses them during reconstruction/visualization. | Preserve calibrated albedo and lighting. Relief uses only observed high-pass luminance with masks; it does not claim to solve shape/illumination ambiguity. |
| Texture handling | Subject-specific 2048×2048 skin atlas, observation/inference provenance, eye/mouth/hair exclusions and facial-hair separation. | 50-component FLAME texture decoder at 256×256 plus optional photo extraction and face/eye masks. | Reuse the existing observed high-pass atlas and confidence. `CC_PHOTO_RELIEF_GAIN=0` keeps the previous build; a positive value installs a skin-only tangent normal map without changing albedo or other materials. |

## Where identity information is lost

The existing landmark fit is sparse: eyes, brows, nose and lips constrain the low-dimensional fit, while cheek transitions, eyelid folds and fine skin structure are weakly observed. A 50/15-component fit cannot represent all local anatomy. The photo bake preserves colour variation, but colour is not surface relief and still contains residual illumination. The new representation provides a place for measured stable and expression-dependent residual detail, but this branch does not infer metric mid-frequency anatomy from a single photograph.

The eye/brow landmark warp and existing eye rig remain the anatomical geometry path. This branch does not claim new eyelid, gaze, brow-shape or mixed-pigment-hair recovery.

## Licence and feasibility

`DECA/LICENSE` grants a single-user, non-transferable right for peaceful non-commercial scientific research, education or artistic projects. It prohibits commercial use and reproduction, modification or making the software/model available to third parties without prior written permission; its no-distribution clause also restricts copying, sharing and sublicensing. Commercial licensing is a separate contact with Max Planck. FLAME assets have their own licence.

Therefore DECA is reference-only for this product branch. The local release has no usable trained DECA checkpoint, so its neural reconstruction was not run. The implemented map format, gradient calculations, masking, integrity checks and native expression-delta handling are independent code and require no neural inference at application runtime.

## Integration boundary

- **Now supported:** neutral/photo-matched production geometry; portable layered UV fields; verified normal/displacement assets; opt-in normal-only photo relief; existing CPU and OpenGL normal-map rendering.
- **Requires measured input:** populating `identity_mm` or `expression_mm` with genuine scan or multi-expression correspondence. `pipeline/face_detail.py measured_detail.npz ...` deliberately accepts caller-supplied measured fields rather than synthesizing identity.
- **Deferred:** a native two-layer normal/displacement evaluator, GLB displacement semantics, expression-conditioned photo wrinkle inference, and any redistribution of DECA/FLAME restricted assets.
