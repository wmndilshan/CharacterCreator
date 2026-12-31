#version 330 core

in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vTexCoord;
in float vSubunitId;
in float vViewDepth;
in float vResearch;
in float vAO;
in vec4 vRest;    // position on the head at rest (m); w: ear thinness, -1 when not measured
in vec3 vRestN;
in float vStrain;  // real-time local areal strain (1.0 = rest, <1 compressed, >1 stretched)
uniform int uBakedAO; // 1 = per-vertex geometric AO replaces the world-space ear / ala / nostril boxes

out vec4 FragColor;

// Camera & Render Mode
uniform vec3 uCamPos;
uniform float uResearchScale; // N1.4: value mapped to the top of the heat ramp (mode 14: mm, mode 15: 1.0)
uniform int uRenderMode; // 0=Full,1=Clay,2=Wire,3=Normals,4=Subunits,5=Depth,6=FlatNeutral,7=RawTexUnlit,8=DiffuseOnly,9=SpecOnly,10=NoNormalMap,11=NoAO,12=NoSSS,13=UVCoords,30=GradedAlbedoUnlit,31=IrradianceOnWhite(x0.5),32=PreTonemapHDR

// Material Properties (Linear RGB)
uniform sampler2D uAlbedoTex;
uniform int uHasTexture;
uniform sampler2D uPoreNormalTex;
uniform int uHasPoreNormal;
uniform sampler2D uHeadNormalTex;   // per-head tangent normal map (scanned base head detail or layered identity normal)
uniform sampler2D uFaceDetailExprTex; // layered full-expression tangent normal map (unit 12)
uniform sampler2D uWrinkleTex;      // expression wrinkles: tangent slopes in rg, groove depth in b (WrinkleMap.hpp)
uniform int uHasWrinkles;
uniform vec4 uFaceDetailParams;     // x: idStrength, y: exprWeight, z: hasLayeredExpr (0/1), w: legacyStrength
uniform int uHasHeadNormal;
uniform sampler2D uHeadRoughTex;    // per-head roughness / specular maps (scan detail), relative to their medians
uniform sampler2D uHeadSpecTex;
uniform int uHasHeadRoughSpec;
uniform sampler2D uProvenanceTex;
uniform int uHasProvenanceTex;
uniform float uPoreStrength;
uniform int uEnableSSS;
uniform float uSSSStrength;
uniform sampler2D uRegionMaskTex;
uniform int uHasRegionMask;
uniform int uStudioHD;
uniform vec4 uSkinGradeA;
uniform vec4 uSkinGradeB;
uniform vec4 uSkinDetail;
uniform vec4 uSkinReal;    // x: vellusSheen, y: strainWrinkleGain, z: microRoughnessBreakup, w: subsurfaceTranslucency
uniform vec4 uRegionCtrl;
uniform vec3 uBlushColor;
uniform vec4 uLipColor;
uniform vec4 uLipSurface;
uniform float uMakeup;     // 1: the skin picture carries makeup, its alpha the finish (Makeup.hpp)
uniform vec4 uEarCtrl;
uniform float uGumPinkness;
uniform vec3 uTeethTint;    // enamel tint
uniform vec3 uGumTint;
uniform vec4 uPlaque;       // rgb: film colour, w: amount
uniform float uLashDarkness;
uniform int uSkinMode; // N1.8/N1.9: 0 = N1.7 baseline shader (C0), 1 = N1.8 refined PBR shader, 2 = N1.9 oral/vestibule, 3 = N1.10 full
uniform int uMaterialId; // N1.10 deterministic flat material class: 1=Skin, 2=NasalVestibule, 3=TeethEnamel, 4=Gingiva, 5=Tongue, 6=OralCavity/Palate/Cheeks, 9=HairTie, 10=Eyelash, 11=ScalpCap
uniform int uDentalMode; // N1.10: 0=baseline D0..D2, 1=N1.10 physical multi-lobe enamel/gingiva/corridor shader (D3/D5)
uniform int uHairMode;   // N1.10: 0=N1.9 frosted ScalpCap alpha, 1=N1.10 feathered matte hairline tuck
uniform vec3 uBaseColor;
uniform float uRoughness;
uniform float uMetallic;
uniform float uMaterialAO;
uniform float uWrapSSS;
uniform float uSpecularStrength;
uniform vec3 uWireframeColor;

// 3-Point Studio Lighting
uniform vec3 uKeyDir;
uniform vec3 uKeyColor;
uniform vec3 uFillDir;
uniform vec3 uFillColor;
uniform vec3 uRimDir;
uniform vec3 uRimColor;
uniform float uAmbientStrength;

// V5.HAIR.2 Volumetric Hair-on-Skin Cast Shadow & Soft Scalp Hairline AO (1 single 3D texture fetch!)
uniform int uEnableHairCastShadow;
uniform int uFBHMode; // 1 = recovery hair system: no head-specific world-space zones
uniform int uCleanTempleBake; // 1 = clean Girl's legacy baked dark temple smudge relative to uHeadCenter
uniform vec3 uHeadCenter;
uniform vec3 uEarToneScale;   // per-subject ER3 ear skin chromatic/luminance harmonization
uniform sampler3D uHairLightVol;
uniform vec3 uHairVolMin;
uniform vec3 uHairVolMax;

#include "cc_lighting.glsl"
// per-light modulation read by evalLight (key-light shadow, skin diffusion); defaults leave evalLight unchanged
vec3 gLightShadowRGB = vec3(1.0);
float gLightShadowSpec = 1.0;
bool gSkinLut = false;
float gSkinCurvMm = 0.0;
vec3 gSoftN = vec3(0.0, 0.0, 1.0);   // the surface without its pores: light that travels in the skin does not see them
// the thin oil film on top of the skin: a second, sharper reflection (weight, roughness relative to the skin's own)
float gOilMix = 0.16;
float gOilRough = 0.62;
float gLampAlpha = 0.0;    // a large lamp is mirrored as a large spot: its size, added to the width of the highlight
float gSpecAO = 1.0;       // pores and creases reflect less
float gMaxFresnel = 0.28;  // relaxed for wet lips, teeth, gingiva, and tongue

const float PI = 3.14159265359;

float DistributionGGX(vec3 N, vec3 H, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float NdotH2 = NdotH * NdotH;
    float denom = (NdotH2 * (a2 - 1.0) + 1.0);
    denom = PI * denom * denom;
    return a2 / max(denom, 1e-6);
}

float GeometrySchlickGGX(float NdotV, float roughness) {
    float r = (roughness + 1.0);
    float k = (r * r) / 8.0;
    return NdotV / max(NdotV * (1.0 - k) + k, 1e-6);
}

float GeometrySmith(vec3 N, vec3 V, vec3 L, float roughness) {
    float NdotV = max(dot(N, V), 0.0);
    float NdotL = max(dot(N, L), 0.0);
    return GeometrySchlickGGX(NdotV, roughness) * GeometrySchlickGGX(NdotL, roughness);
}

vec3 FresnelSchlick(float cosTheta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 ACESFilm(vec3 x) {
    float a = 2.51;
    float b = 0.03;
    float c = 2.43;
    float d = 0.59;
    float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

vec4 gSpread = vec4(0.0, 0.0, 0.0, -1.0);   // a >= 0: this light has been spread already (ccSkinScatter)
vec3 gFlatN = vec3(0.0);
vec3 evalLight(vec3 L, vec3 lightColor, vec3 N, vec3 V, vec3 albedo, float roughness, float metallic, float wrapSSS, float specScale) {
    L = normalize(L);
    vec3 H = normalize(V + L);

    float rawNdotL = dot(N, L);
    float NdotL = max(rawNdotL, 0.0);
    // Subtle wrap diffuse to approximate epidermal subsurface scattering
    float wrappedDiffuse = clamp((rawNdotL + wrapSSS) / (1.0 + wrapSSS), 0.0, 1.0);

    vec3 F0 = mix(vec3(0.04 * specScale), albedo, metallic);
    // the oil film mirrors the lamp more sharply than the skin under it: it takes less of the lamp's width
    float oilRough = max(0.20, roughness * gOilRough);
    if (gLampAlpha > 0.0) {
        oilRough = min(sqrt(oilRough * oilRough + 0.30 * gLampAlpha), 0.95);
        roughness = min(sqrt(roughness * roughness + gLampAlpha), 0.95);
    }
    // Dual-lobe human skin micro-specular (84% broad epidermal lobe + 16% fine pore/sebum lobe)
    float D = (metallic < 0.01)
            ? mix(DistributionGGX(N, H, roughness), DistributionGGX(N, H, oilRough), gOilMix)
            : DistributionGGX(N, H, roughness);
    float G = GeometrySmith(N, V, L, roughness);
    vec3 F = FresnelSchlick(max(dot(H, V), 0.0), F0);
    if (uStudioHD != 0 && metallic < 0.01 && wrapSSS > 0.15) {
        F = min(F, vec3(gMaxFresnel));
    }

    vec3 numerator = D * G * F;
    float denom = 4.0 * max(dot(N, V), 0.0) * max(NdotL, 0.0) + 1e-4;
    vec3 specular = (numerator / denom) * NdotL * gSpecAO;

    vec3 kD = (vec3(1.0) - F) * (1.0 - metallic);
    vec3 diffuse = kD * (albedo / PI) * wrappedDiffuse;

    // Warm scatter tint in the terminator zone when wrapSSS > 0
    vec3 scatterTint = vec3(1.0, 0.35, 0.22) * max(0.0, wrappedDiffuse - NdotL) * wrapSSS * 0.48 * albedo;

    if (uShadowOn == 0 && !gSkinLut) {
        return (diffuse + specular + scatterTint) * lightColor;   // baseline expression, bit for bit
    }
    if (gSkinLut) {
        // physical skin: pre-integrated diffusion replaces the wrap term and the terminator tint
        // red travels millimetres and leaves the skin smooth, blue hardly any and shows every pore
        vec3 sharp = ccSkinDiffuse(rawNdotL, gSkinCurvMm), soft = ccSkinDiffuse(dot(gSoftN, L), gSkinCurvMm);
        vec3 lit = mix(sharp, soft, vec3(0.72, 0.42, 0.28));
#ifdef SKIN_SPREAD
        if (gSpread.a >= 0.0) return (kD * (albedo / PI) * gSpread.rgb * ccSkinRelief(lit, dot(gFlatN, L), gSkinCurvMm) + specular * gSpread.a) * lightColor;
#endif
        diffuse = kD * (albedo / PI) * lit;
        scatterTint = vec3(0.0);
    }
    return ((diffuse + scatterTint) * gLightShadowRGB + specular * gLightShadowSpec) * lightColor;
}

vec3 subunitColor(int id) {
    if (id == 1) return vec3(0.20, 0.50, 0.90); // Bridge / Radix
    if (id == 2) return vec3(0.10, 0.78, 0.88); // Dorsum
    if (id == 3) return vec3(0.95, 0.25, 0.20); // Tip / Pronasale
    if (id == 4) return vec3(0.25, 0.82, 0.38); // Alae
    if (id == 5) return vec3(0.96, 0.80, 0.16); // Columella
    if (id == 6) return vec3(0.75, 0.20, 0.88); // Nostril Rim / Vestibule
    if (id == 7) return vec3(0.86, 0.38, 0.45); // Lips
    if (id == 8) return vec3(0.94, 0.92, 0.86); // Teeth
    if (id == 9) return vec3(0.72, 0.30, 0.35); // Gingiva
    if (id == 10) return vec3(0.80, 0.34, 0.38); // Tongue
    if (id == 11) return vec3(0.45, 0.16, 0.20); // Oral Cavity
    if (id == 12) return vec3(0.18, 0.72, 0.92); // 3D Eyes
    if (id == 13) return vec3(0.18, 0.20, 0.24); // Hair Tie
    if (id == 14) return vec3(0.85, 0.55, 0.25); // Eyelashes
    if (id == 15) return vec3(0.16, 0.12, 0.10); // Scalp Cap Hair Base
    return vec3(0.70, 0.68, 0.65);               // Cranium / Facial Skin
}

vec3 evalHeadDetailNormal(vec2 uv) {
    vec3 n0 = texture(uHeadNormalTex, uv).xyz * 2.0 - 1.0;
    if (uFaceDetailParams.z > 0.5) {
        vec2 s0 = n0.xy / max(n0.z, 0.20);
        vec2 s = s0 * uFaceDetailParams.x;
        if (uFaceDetailParams.y > 1e-4) {
            vec3 n1 = texture(uFaceDetailExprTex, uv).xyz * 2.0 - 1.0;
            vec2 s1 = n1.xy / max(n1.z, 0.20);
            s += (s1 - s0) * uFaceDetailParams.y;
        }
        return normalize(vec3(s, 1.0));
    }
    return normalize(vec3(n0.xy * uFaceDetailParams.w, max(n0.z, 0.25)));
}

vec3 perturbNormalFromPoreMap(vec3 N, vec3 pos, vec2 uv, vec3 mapN, float strength) {
    // Scale meters -> millimeters to avoid GPU float underflow in cross/dot products
    vec3 dp1 = dFdx(pos) * 1000.0;
    vec3 dp2 = dFdy(pos) * 1000.0;
    vec2 duv1 = dFdx(uv);
    vec2 duv2 = dFdy(uv);
    float uvJump = max(dot(duv1, duv1), dot(duv2, duv2));
    if (dot(dp1, dp1) < 1e-8 || dot(dp2, dp2) < 1e-8 || uvJump < 1e-10 || uvJump > 0.25) {
        return N;
    }
    vec3 dp2perp = cross(dp2, N);
    vec3 dp1perp = cross(N, dp1);
    vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;
    float maxTB = max(dot(T, T), dot(B, B));
    if (maxTB < 1e-14) {
        return N;
    }
    float invmax = inversesqrt(maxTB);
    mat3 TBN = mat3(T * invmax, B * invmax, N);
    vec3 ts = normalize(vec3(mapN.xy * strength, max(mapN.z, 0.25)));
    vec3 nOut = normalize(TBN * ts);
    if (any(isnan(nOut)) || dot(nOut, N) < 0.30) {
        return N;
    }
    return nOut;
}

// Skin relief laid out in millimetres of the resting head, seen from its three sides. In texture coordinates the same pores came
// out stretched wherever the layout is (side of the face, ears), like cracked leather. rgb: slope along the axes, a: cavity
float gReliefLen = 1.0;   // how much of the relief the mip level averaged away
vec4 skinRelief(vec3 p, vec3 w) {
    vec4 x = texture(uPoreNormalTex, p.zy), y = texture(uPoreNormalTex, p.xz + 0.31), z = texture(uPoreNormalTex, p.xy + 0.67);
    vec2 sx = x.xy * 2.0 - 1.0, sy = y.xy * 2.0 - 1.0, sz = z.xy * 2.0 - 1.0;
    gReliefLen = dot(w, vec3(length(x.xyz * 2.0 - 1.0), length(y.xyz * 2.0 - 1.0), length(z.xyz * 2.0 - 1.0)));
    return vec4(w.x * vec3(0.0, sx.y, sx.x) + w.y * vec3(sy.x, 0.0, sy.y) + w.z * vec3(sz.xy, 0.0), dot(w, vec3(x.a, y.a, z.a)));
}
// tilt N by a slope given in the axes of the resting head: works in any pose, since only its change across the screen is used
vec3 tiltByRestSlope(vec3 N, vec3 slope) {
    vec3 dpx = dFdx(vWorldPos) * 1000.0, dpy = dFdy(vWorldPos) * 1000.0;
    float hx = dot(slope, dFdx(vRest.xyz)) * 1000.0, hy = dot(slope, dFdy(vRest.xyz)) * 1000.0;
    vec3 r1 = cross(dpy, N), r2 = cross(N, dpx);
    float det = dot(dpx, r1);
    vec3 n = normalize(abs(det) * N + sign(det) * (hx * r1 + hy * r2));
    return (abs(det) < 1e-9 || any(isnan(n)) || dot(n, N) < 0.30) ? N : n;
}

vec3 evalThinTransmission(vec3 L, vec3 lightCol, vec3 N, vec3 V, float thicknessMask, vec3 transTint) {
    if (thicknessMask <= 1e-4) return vec3(0.0);
    vec3 H = normalize(L + N * 0.45);
    float VdotH = pow(clamp(dot(V, -H), 0.0, 1.0), 3.0);
    float wrapBack = clamp(0.45 - dot(N, L) * 0.35, 0.0, 1.0);
    return transTint * lightCol * (VdotH * 0.55 + wrapBack * 0.22) * thicknessMask;
}

// Auricle mask in UV space (shared FLAME-derived layout: right ear u 0.084-0.189, left ear u 0.804-0.910,
// v 0.371-0.554). The former world-space box (|x| > 5.4-6.6 cm) also covered the skin behind the ear and gave
// the whole side of the head the ear's red translucency: a vertical orange strip in rear/nape views (P4 X40).
// chroma (colour / luminance) of this person's own cheeks, from a small mip of the skin texture: the tone the ears are
// harmonised to. A fixed pale pink made the ears of every tan or dark skinned head look like another person's.
vec3 cheekChroma() {
    vec3 c = textureLod(uAlbedoTex, vec2(0.36, 0.49), 6.0).rgb + textureLod(uAlbedoTex, vec2(0.64, 0.49), 6.0).rgb;
    return c / max(dot(c, vec3(0.2126, 0.7152, 0.0722)), 1e-3);
}
float earMaskUV(vec2 uv) {
    const float f = 0.012;
    vec2 r = smoothstep(vec2(0.110, 0.345) - f, vec2(0.110, 0.345) + f, uv) * (1.0 - smoothstep(vec2(0.195, 0.620) - f, vec2(0.195, 0.620) + f, uv));
    vec2 l = smoothstep(vec2(0.798, 0.345) - f, vec2(0.798, 0.345) + f, uv) * (1.0 - smoothstep(vec2(0.885, 0.620) - f, vec2(0.885, 0.620) + f, uv));
    return max(r.x * r.y, l.x * l.y);
}

// Occluded skin is lit by light that bounced off the skin beside it: with albedo a the bounces sum to ao / (1 - (1 - ao) a), so
// hollows turn deep and warm and not grey.
vec3 ccSkinOcclusion(float ao, vec3 albedo) {
    float o = pow(clamp(ao, 0.0, 1.0), 1.7);
    return vec3(o) / (vec3(1.0) - (1.0 - o) * clamp(albedo, 0.0, 0.85));
}

// Fast zero-mean 3D value noise in resting head space for organic sebum/roughness breakup & subtle subdermal mottling
float skinHash3(vec3 p) {
    p = fract(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return fract((p.x + p.y) * p.z);
}
float skinValueNoise(vec3 p) {
    vec3 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = skinHash3(i), n100 = skinHash3(i + vec3(1, 0, 0));
    float n010 = skinHash3(i + vec3(0, 1, 0)), n110 = skinHash3(i + vec3(1, 1, 0));
    float n001 = skinHash3(i + vec3(0, 0, 1)), n101 = skinHash3(i + vec3(1, 0, 1));
    float n011 = skinHash3(i + vec3(0, 1, 1)), n111 = skinHash3(i + vec3(1, 1, 1));
    return mix(mix(mix(n000, n100, f.x), mix(n010, n110, f.x), f.y),
               mix(mix(n001, n101, f.x), mix(n011, n111, f.x), f.y), f.z) * 2.0 - 1.0;
}
vec2 skinMicroNoise(vec3 restPos) {
    float meso = skinValueNoise(restPos * 85.0);                // ~12 mm dermal/sebum patch variation
    float fine = skinValueNoise(restPos * 380.0 + 13.7);        // ~2.6 mm fine grain breakup
    return vec2(meso, fine);
}
void main() {
    if (!gl_FrontFacing && uMaterialId == 1 && uRenderMode == 0) {   // the inside of the head, seen past the teeth
        FragColor = vec4(0.055, 0.018, 0.020, 1.0);
        return;
    }
    vec3 N = normalize(vNormal);
    if (!gl_FrontFacing) {
        N = -N;
    }
    vec3 V = normalize(uCamPos - vWorldPos);
    vec3 Ngeo = N;                                                   // before normal / pore maps
    float skinCurvMm = ccCurvatureFromDerivatives(Ngeo, vWorldPos); // uniform control flow (derivatives)

    if (uRenderMode == 2) {
        FragColor = vec4(uWireframeColor, 1.0);
        return;
    }
    if (uRenderMode == 3) {
        vec3 nCol = N * 0.5 + 0.5;
        FragColor = vec4(nCol, 1.0);
        return;
    }
    if (uRenderMode == 5) {
        float d = clamp(1.0 - (vViewDepth - 0.15) / 0.55, 0.0, 1.0);
        FragColor = vec4(vec3(d), 1.0);
        return;
    }
    if (uRenderMode >= 14 && uRenderMode <= 25 && uRenderMode != 20) {
        // N1.4..N1.8 research visualisation:
        // 14 = identity displacement (mm), 15 = evidence confidence, 16 = dynamic deformation heat (mm),
        // 17 = engineering edge-strain heat (0..0.45), 18 = short-edge inspection (<0.50 mm),
        // 19 = collision/safety clearance overlay, 21 = N1.8 G7 strain margin, 22 = Ear subunits,
        // 23 = Ear protrusion/clearance, 24 = Nose subunits, 25 = Candidate delta diff vs N1.7 baseline (mm)
        float rawRatio = vResearch / max(uResearchScale, 1e-6);
        float t = clamp(rawRatio, 0.0, 1.0);
        vec3 c0 = vec3(0.10, 0.12, 0.35);
        vec3 c1 = vec3(0.10, 0.65, 0.75);
        vec3 c2 = vec3(0.95, 0.85, 0.20);
        vec3 c3 = vec3(0.90, 0.15, 0.10);
        vec3 heat = (t < 0.333) ? mix(c0, c1, t / 0.333) : ((t < 0.666) ? mix(c1, c2, (t - 0.333) / 0.333) : mix(c2, c3, (t - 0.666) / 0.334));
        if (uRenderMode == 22 || uRenderMode == 24) {
            // Discrete subunit classification color ramp
            int rIdx = int(floor(vResearch + 0.5));
            if (rIdx <= 0) heat = vec3(0.28, 0.30, 0.34);
            else if (rIdx == 1) heat = vec3(0.20, 0.55, 0.92);
            else if (rIdx == 2) heat = vec3(0.15, 0.82, 0.85);
            else if (rIdx == 3) heat = vec3(0.96, 0.72, 0.22);
            else if (rIdx == 4) heat = vec3(0.92, 0.32, 0.55);
            else if (rIdx == 5) heat = vec3(0.55, 0.88, 0.34);
            else if (rIdx == 6) heat = vec3(0.92, 0.22, 0.22);
            else if (rIdx == 7) heat = vec3(0.70, 0.45, 0.92);
            else heat = vec3(0.98, 0.52, 0.20);
        } else if ((uRenderMode == 17 || uRenderMode == 21) && rawRatio > 1.0) {
            heat = vec3(1.0, 0.08, 0.85); // Highlight G7 > 0.45 strain violation in bright magenta
        }
        float shade = 0.55 + 0.45 * max(dot(normalize(vNormal), normalize(uCamPos - vWorldPos)), 0.0);
        FragColor = vec4(heat * shade, 1.0);
        return;
    }
    if (uRenderMode == 20) {
        // Mode 20: N1.7 6-Class Texel Provenance Overlay on 3D mesh
        vec3 pCol = (uHasProvenanceTex == 1) ? texture(uProvenanceTex, vTexCoord).rgb : subunitColor(int(vSubunitId + 0.5));
        float shade = 0.62 + 0.38 * max(dot(normalize(vNormal), normalize(uCamPos - vWorldPos)), 0.0);
        FragColor = vec4(pCol * shade, 1.0);
        return;
    }
    if (uRenderMode == 13) {
        FragColor = vec4(fract(vTexCoord.x), fract(vTexCoord.y), 0.15, 1.0);
        return;
    }
    if (uRenderMode == 26) {
        // Mode 26: Deterministic Per-Material ID Diagnostic (proves zero shared-vertex interpolation bleed!)
        vec3 mc = vec3(0.55);
        if (uMaterialId == 1) mc = vec3(0.22, 0.72, 0.88);      // Material_Skin
        else if (uMaterialId == 2) mc = vec3(0.92, 0.18, 0.75); // Material_NasalVestibule
        else if (uMaterialId == 3) mc = vec3(0.96, 0.94, 0.82); // Material_TeethEnamel
        else if (uMaterialId == 4) mc = vec3(0.92, 0.36, 0.45); // Material_Gingiva
        else if (uMaterialId == 5) mc = vec3(0.85, 0.22, 0.28); // Material_Tongue
        else if (uMaterialId == 6) mc = vec3(0.96, 0.62, 0.18); // Material_InnerCheeks / Palate / Floor
        else if (uMaterialId == 9) mc = vec3(0.20, 0.22, 0.26); // HairTie
        else if (uMaterialId == 10) mc = vec3(0.95, 0.82, 0.20);// Eyelash
        else if (uMaterialId == 11) mc = vec3(0.45, 0.30, 0.88);// ScalpCap
        else if (uMaterialId == 12) mc = vec3(0.28, 0.88, 0.52);// Material_EarSkin (dedicated non-facial UV island)
        float shade = 0.60 + 0.40 * max(dot(N, V), 0.0);
        FragColor = vec4(mc * shade, 1.0);
        return;
    }
    if (uRenderMode == 27) {
        // Mode 27: Oral/Nasal Tangent & Curvature Stress Inspection
        vec3 nCol = N * 0.5 + 0.5;
        float rim = 1.0 - max(dot(N, V), 0.0);
        FragColor = vec4(mix(nCol, vec3(1.0, 0.25, 0.10), pow(rim, 3.0) * 0.35), 1.0);
        return;
    }

    vec3 albedo = uBaseColor;
    float roughness = clamp(uRoughness, 0.06, 0.98);
    float metallic = clamp(uMetallic, 0.0, 1.0);
    float ao = clamp(uMaterialAO, 0.02, 1.0);
    float paintCover = 0.0, paintShine = 0.0;    // makeup
    float wrapSSS = uWrapSSS;
    float specScale = uSpecularStrength;
    float thinTransMask = 0.0;
    float vellusMask = 0.0;
    float skinComp = 0.0;
    float skinStretch = 0.0;
    float skinMesoNoise = 0.0;
    float skinFineNoise = 0.0;
    float effWrinkle = vResearch;
    float strainGain = (uStudioHD != 0) ? clamp(uSkinReal.y, 0.0, 2.0) : 0.0;
    float microBreakup = (uStudioHD != 0 && uSkinModel == 1) ? clamp(uSkinReal.z, 0.0, 1.5) : 0.0;
    float skinUpperLidRim = 0.0;
    float skinLipMask = 0.0;
    float skinEarMask = 0.0;
    float skinNeckMask = 0.0;
    float skinAlaMask = 0.0;
    float skinLipWetZone = 0.0;
    float skinLipValley = 0.0;
    float wrGroove = 0.0;
    vec3 wrSample = vec3(0.5, 0.5, 0.0);
    bool wrSampled = false;

    bool isPbrFamily = (uRenderMode == 0 || (uRenderMode >= 7 && uRenderMode <= 12) || (uRenderMode >= 30 && uRenderMode <= 32));
    if (uRenderMode == 1 || uRenderMode == 6) {
        // Mode 1: Neutral Clay; Mode 6: Pure Flat Neutral (no texture, no normal map, no AO, no SSS)
        albedo = (uRenderMode == 6) ? vec3(0.36, 0.36, 0.36) : vec3(0.32, 0.30, 0.29);
        roughness = (uRenderMode == 6) ? 0.65 : 0.72;
        metallic = 0.0;
        wrapSSS = 0.0;
        specScale = (uRenderMode == 6) ? 0.0 : 0.35;
        ao = (uRenderMode == 1 && uMaterialId == 2) ? 0.35 : 1.0;
    } else if (uRenderMode == 4) {
        vec3 sc = subunitColor(int(vSubunitId + 0.5));
        albedo = pow(sc, vec3(2.2));
        roughness = 0.55;
        wrapSSS = 0.05;
        ao = 1.0;
    } else if (isPbrFamily) {
        // Modes 0, 7..12: PBR Textured & Skin Forensics Diagnostic Modes
        if (uHasTexture == 1 && (uMaterialId == 1 || uMaterialId == 12)) {
            // Note: uAlbedoTex uploaded as GL_SRGB8_ALPHA8 so OpenGL hardware decodes sRGB -> Linear RGB automatically!
            vec4 skinTex = texture(uAlbedoTex, vTexCoord);
            vec3 texSample = skinTex.rgb;
            float paint = (1.0 - skinTex.a) * uMakeup;
            paintCover = clamp(paint * 4.0, 0.0, 1.0);
            paintShine = clamp((paint - 0.25) / 0.75, 0.0, 1.0);
            if (uMaterialId == 12) {
                texSample *= uEarToneScale;
            }
            albedo = mix(texSample, texSample * uBaseColor, 0.12);
            float sVal = clamp(vStrain, 0.65, 1.45);
            skinComp = clamp(1.0 - sVal, 0.0, 0.35);
            skinStretch = clamp(sVal - 1.0, 0.0, 0.35);
            effWrinkle = max(vResearch, clamp(skinComp * 4.5 * strainGain, 0.0, 1.15));
            if (uRenderMode == 7) {
                // Mode 7: Raw Texture Unlit (encode linear back to sRGB without lighting/AO/normals/SSS)
                FragColor = vec4(pow(clamp(texSample, 0.0, 1.0), vec3(1.0 / 2.2)), 1.0);
                return;
            }
            if (uHasWrinkles == 1 && uMaterialId == 1 && effWrinkle > 0.01) {
                wrSample = texture(uWrinkleTex, vTexCoord).xyz;
                wrSampled = true;
                wrGroove = wrSample.z * min(effWrinkle, 1.0);
                albedo *= vec3(1.0) - wrGroove * vec3(0.34, 0.44, 0.46);
            }
            if (uMaterialId == 1 && uStudioHD != 0) {
                vec4 rmask = (uHasRegionMask == 1) ? texture(uRegionMaskTex, vTexCoord) : vec4(0.0);
                float lipUVd = length((vTexCoord - vec2(0.50, 0.402)) / vec2(0.085, 0.062));
                float lipM = max(rmask.b, 1.0 - smoothstep(0.68, 1.10, lipUVd));
                float luma = dot(albedo, vec3(0.2126, 0.7152, 0.0722));
                if (uSkinGradeB.y > 1e-3 && lipM < 0.35) {
                    float shadowZ = clamp((0.30 - luma) / 0.22, 0.0, 1.0);
                    albedo = mix(albedo, max(albedo, vec3(0.32, 0.23, 0.19)), shadowZ * uSkinGradeB.y * 0.60 * (1.0 - paintCover));
                }
                if (rmask.g > 0.02 && uRegionCtrl.x > 1e-3) {
                    float darkOrb = clamp((0.28 - luma) / 0.20, 0.0, 1.0);
                    albedo = mix(albedo, max(albedo, vec3(0.36, 0.26, 0.21)), rmask.g * darkOrb * uRegionCtrl.x * (1.0 - paintCover));
                }
                albedo = mix(vec3(luma), albedo, clamp(uSkinGradeA.w, 0.65, 1.45));
                albedo = pow(max(albedo, vec3(1e-4)), vec3(1.0 + uSkinGradeA.x * 0.75));
                albedo *= uSkinGradeB.x * (vec3(1.0) + vec3(0.16, -0.04, -0.06) * uSkinGradeA.y + vec3(0.06, 0.04, -0.10) * uSkinGradeA.z);
                if (abs(uSkinDetail.w - 1.0) > 0.02) {
                    albedo *= 1.0 + (luma - 0.32) * (uSkinDetail.w - 1.0) * 0.45 * (1.0 - lipM);
                }
                albedo = mix(albedo, albedo * (0.5 + uBlushColor), rmask.a * clamp(uRegionCtrl.y, 0.0, 1.0) * 0.55);
                vec2 dN = (vTexCoord - vec2(0.4965, 0.5677)) / vec2(0.056, 0.070);
                float nM = 1.0 - smoothstep(0.65, 1.15, dot(dN, dN));
                albedo *= mix(vec3(1.0), vec3(1.0 + 0.18 * uRegionCtrl.z, 1.0 - 0.05 * uRegionCtrl.z, 1.0 - 0.08 * uRegionCtrl.z), nM);
                albedo = mix(albedo, mix(albedo * 0.45 + uLipColor.rgb * 0.55, uLipColor.rgb, 0.45), lipM * clamp(uLipColor.w, 0.0, 1.0));
                float eM = smoothstep(0.054, 0.068, abs(vRest.x)) * earMaskUV(vTexCoord);
                if (eM > 0.02) {
                    // the ear's average colour becomes the cheeks', its own unevenness stays (mip 3 avoids dark hair/border bleed)
                    vec3 own = textureLod(uAlbedoTex, vTexCoord, 3.0).rgb;
                    own /= max(dot(own, vec3(0.2126, 0.7152, 0.0722)), 1e-3);
                    vec3 ne = albedo * mix(vec3(1.0), cheekChroma() / max(own, vec3(1e-2)), clamp(uEarCtrl.x * 2.0, 0.0, 1.0));
                    ne *= vec3(1.03, 0.985, 0.97);
                    float red = uEarCtrl.y * 1.35 * (vRest.w < 0.0 ? 1.0 : vRest.w);      // blood shows where the ear is thin
                    ne *= vec3(1.0 + 0.20 * red, 1.0 - 0.30 * red, 1.0 - 0.36 * red);
                    albedo = mix(albedo, ne, eM);
                }
                albedo = clamp(albedo, vec3(0.0), vec3(1.5));
            }
            if (uMaterialId == 1 && uCleanTempleBake != 2) {
                // Clean baked photographic hair-shadow smudge on bare lateral forehead/temple skin (brighten-only!)
                vec3 relC = vWorldPos - uHeadCenter;
                float templeArt = smoothstep(0.040, 0.052, abs(relC.x))
                                * smoothstep(-0.055, -0.042, relC.y) * (1.0 - smoothstep(0.020, 0.036, relC.y))
                                * smoothstep(0.015, 0.030, relC.z) * (1.0 - smoothstep(0.072, 0.088, relC.z));
                float tLuma = dot(albedo, vec3(0.2126, 0.7152, 0.0722));
                float darkHairBake = templeArt * (1.0 - smoothstep(0.09, 0.22, tLuma));
                vec3 cleanSkinLin = max(albedo, (uCleanTempleBake == 1) ? vec3(0.49, 0.32, 0.24) : vec3(0.32, 0.20, 0.14));
                albedo = mix(albedo, cleanSkinLin, darkHairBake * 0.90);
            }
        } else if (uRenderMode == 7) {
            FragColor = vec4(pow(clamp(albedo, 0.0, 1.0), vec3(1.0 / 2.2)), 1.0);
            return;
        }

        float sssMul = (uEnableSSS == 1 && uRenderMode != 12 && uRenderMode != 8) ? clamp(uSSSStrength, 0.0, 2.0) : 0.0;

        // Detect anatomical regions seamlessly in UV/world space using continuous C^inf masks
        vec4 rmaskS = (uStudioHD != 0 && uHasRegionMask == 1) ? texture(uRegionMaskTex, vTexCoord) : vec4(0.0);
        float lipUVDist = length((vTexCoord - vec2(0.50, 0.402)) / vec2(0.085, 0.062));
        float lipUVTight = 1.0 - smoothstep(0.62, 1.04, length((vTexCoord - vec2(0.50, 0.402)) / vec2(0.072, 0.048)));
        float lipMask = (uStudioHD != 0 && uHasRegionMask == 1) ? max(rmaskS.b, lipUVTight * 0.75) : (1.0 - smoothstep(0.68, 1.10, lipUVDist));
        float earMask = smoothstep(0.054, 0.068, abs(vRest.x)) * earMaskUV(vTexCoord);
        float neckMask = smoothstep(-0.086, -0.125, vWorldPos.y);
        float tZoneMask = smoothstep(0.030, 0.062, vWorldPos.y) * (1.0 - smoothstep(0.024, 0.056, abs(vWorldPos.x)));
        float submentalAO = 1.0 - 0.14 * smoothstep(-0.072, -0.095, vWorldPos.y) * (1.0 - smoothstep(-0.095, -0.128, vWorldPos.y));

        // Nasal pyramid & alar/tip masks in UV space (shared FLAME-derived layout). The former world-space boxes
        // were tuned on one head: on a head with a more projecting upper lip they covered the lip and gave it the
        // nose's thin-tissue translucency (a glowing box under the nose). Ellipses fitted to the tuned region.
        vec2 dNose = (vTexCoord - vec2(0.4965, 0.5677)) / vec2(0.056, 0.070);
        vec2 dAla  = (vTexCoord - vec2(0.4932, 0.5460)) / vec2(0.040, 0.026);
        float noseMask = 1.0 - smoothstep(0.65, 1.15, dot(dNose, dNose));
        float alaTipMask = 1.0 - smoothstep(0.65, 1.15, dot(dAla, dAla));

        if (uMaterialId == 1) {
            // Strict Material_Skin isolation: ZERO interpolated cross-material bleed onto lips or nostrils!
            float pinnaOuter = smoothstep(0.068, 0.088, abs(vWorldPos.x));
            float baseSkinR = mix(0.472, 0.428, max(tZoneMask * 0.65, alaTipMask * 0.80));
            baseSkinR = mix(baseSkinR, 0.465, earMask * (0.35 + 0.65 * pinnaOuter));
            baseSkinR = mix(baseSkinR, 0.535, neckMask);
            // Soften upper-lid rim specular glare slightly in periorbital zone; keep hydrated natural vermilion lips
            float upperLidRim = (1.0 - smoothstep(0.014, 0.022, abs(abs(vWorldPos.x) - 0.0315)))
                              * smoothstep(0.020, 0.0245, vWorldPos.y) * (1.0 - smoothstep(0.0275, 0.034, vWorldPos.y))
                              * smoothstep(0.029, 0.035, vWorldPos.z);
            skinUpperLidRim = upperLidRim;
            skinLipMask = lipMask;
            skinEarMask = earMask;
            skinNeckMask = neckMask;
            skinAlaMask = alaTipMask;
            float lipWetZone = lipMask * (1.0 - smoothstep(0.008, 0.024, abs(vTexCoord.y - 0.402)))
                             * (1.0 - smoothstep(0.045, 0.075, abs(vTexCoord.x - 0.50)));
            skinLipWetZone = lipWetZone;
            roughness = mix(mix(baseSkinR, 0.365, lipMask * 0.90), 0.64, upperLidRim * (uSkinMode >= 2 ? 0.90 : 0.0));
            if (uStudioHD != 0) {
                float lipDryR = clamp(uLipSurface.x * 0.94, 0.16, 0.78);
                float lipWetR = mix(0.26, 0.14, clamp(uLipSurface.z, 0.0, 1.0));
                float lipR = mix(lipDryR, lipWetR, lipWetZone);
                roughness = clamp(mix(baseSkinR * uSkinGradeB.z, lipR, lipMask * 0.92), 0.12, 0.88);
                // Oil: most on the nose, forehead and chin, less on the cheekbones, none on the neck and the lids; and never even,
                // so a slow pattern breaks it up. The film carries the visible shine, the skin below stays soft.
                vec2 fUV = vTexCoord - vec2(0.4985, 0.0);
                float oilZone = max(max(noseMask, alaTipMask),
                                max(0.75 * (1.0 - smoothstep(0.35, 1.25, length((fUV - vec2(0.0, 0.755)) / vec2(0.150, 0.070)))),
                                max(0.55 * (1.0 - smoothstep(0.30, 1.20, length((vec2(abs(fUV.x), fUV.y) - vec2(0.150, 0.545)) / vec2(0.060, 0.050)))),
                                    0.45 * (1.0 - smoothstep(0.30, 1.20, length((fUV - vec2(0.0, 0.305)) / vec2(0.055, 0.045)))))));
                float slow = (uHasPoreNormal == 1) ? clamp((textureLod(uPoreNormalTex, vTexCoord * 2.3, 5.0).a - 0.93) * 14.0, -1.0, 1.0) : 0.0;
                float oil = clamp((0.55 + uSkinGradeB.w) * (0.35 + 1.15 * oilZone) * (1.0 + 0.45 * slow), 0.0, 1.0) * (1.0 - 0.8 * neckMask);
                // the sharp edge of the brow ridge would collect the whole lamp in one line
                oil *= 0.25 + 0.75 * smoothstep(0.4, 1.3, length((fUV - vec2(0.0, 0.330)) / vec2(0.075, 0.032)));
                float lipOilMix = mix(0.30, clamp(0.45 + 0.40 * uLipSurface.z, 0.35, 0.85), lipWetZone);
                gOilMix = mix(0.05 + 0.40 * oil, lipOilMix, lipMask);
                gOilRough = mix(mix(0.64, 0.46, oil), mix(0.40, 0.26, lipWetZone), lipMask);
                roughness = clamp(roughness - 0.05 * oil * (1.0 - lipMask) + 0.03 * slow, 0.12, 0.88);
                specScale = mix(uSkinDetail.z * 1.35, uSkinDetail.z * 0.72 * (1.05 + 0.45 * uLipSurface.z * (0.4 + 0.6 * lipWetZone)), lipMask);
                gMaxFresnel = mix(0.28, 0.50, lipMask * lipWetZone);
                if (uHasHeadRoughSpec == 1) {
                    // match face_pbr_fast.frag: median-normalized scan roughness/specular breakup
                    float rM = texture(uHeadRoughTex, vTexCoord).r;
                    float sM = texture(uHeadSpecTex, vTexCoord).r;
                    roughness = clamp(roughness * clamp(rM / 0.51, 0.75, 1.25), 0.12, 0.90);
                    specScale *= clamp(sM / 0.29, 0.6, 1.6);
                }
                if (microBreakup > 1e-3) {
                    vec2 mn = skinMicroNoise(vRest.xyz);
                    skinMesoNoise = mn.x;
                    skinFineNoise = mn.y;
                    roughness = clamp(roughness + (0.055 * mn.x + 0.025 * mn.y) * microBreakup * (1.0 - 0.7 * lipMask), 0.12, 0.90);
                    gOilMix = clamp(gOilMix * (1.0 + 0.42 * mn.x * microBreakup), 0.02, 0.85);
                }
                roughness = clamp(roughness + (skinComp * 0.07 - skinStretch * 0.04) * strainGain, 0.12, 0.90);
            } else {
                specScale = mix(mix(0.41, 0.40, max(tZoneMask * 0.5, noseMask * 0.6)), 0.44, lipMask);
            }
            specScale *= (1.0 - 0.52 * upperLidRim * (uSkinMode >= 2 ? 1.0 : 0.0));
            wrapSSS = mix(mix(0.32, 0.35, noseMask), 0.42, lipMask) * sssMul;
            roughness = mix(roughness, 0.24, paintShine * 0.85);
            specScale *= 1.0 + 1.8 * paintShine;
            if (lipMask > 0.02 && uRenderMode != 10) {
                // Multi-scale anatomical radial vermilion sulci locked to resting head coordinates
                float creaseGain = (uStudioHD != 0 ? clamp(uLipSurface.y, 0.0, 1.5) : 0.65) * (1.0 - 0.65 * lipWetZone);
                float lipWarp = skinValueNoise(vRest.xyz * 110.0) * 0.0011;
                float radialX = vRest.x * (1.0 + 4.5 * abs(vRest.y + 0.045)) + lipWarp;
                float c1 = abs(sin(radialX * 1100.0));                // ~2.85 mm spacing: sharp troughs, rounded pillows
                float c2 = abs(sin(radialX * 2600.0 + lipWarp * 18.0)); // fine secondary micro-lines
                float pillowGrain = skinValueNoise(vRest.xyz * 520.0) * 0.15;
                float lipHeight = (c1 * 0.72 + c2 * 0.28 + pillowGrain) * creaseGain;
                float lipValley = clamp((0.46 - c1) / 0.46, 0.0, 1.0) * (1.0 - 0.65 * lipWetZone);
                float lipPillow = clamp((c1 - 0.55) / 0.45, 0.0, 1.0);
                skinLipValley = lipValley * creaseGain;
                float slopeX = (cos(radialX * 1100.0) * (sin(radialX * 1100.0) >= 0.0 ? 1.0 : -1.0) * 0.45
                              + cos(radialX * 2600.0 + lipWarp * 18.0) * (sin(radialX * 2600.0 + lipWarp * 18.0) >= 0.0 ? 1.0 : -1.0) * 0.18)
                             * creaseGain * lipMask;
                N = tiltByRestSlope(N, vec3(slopeX * 0.00045 + lipHeight * 0.00008, 0.0, 0.0));
                if (uStudioHD != 0) {
                    gSpecAO *= mix(1.0, 0.44, lipValley * lipMask * min(creaseGain, 1.2));
                    roughness = clamp(mix(roughness, 0.60, lipValley * lipMask * 0.75) - 0.06 * lipPillow * lipMask * (0.4 + 0.6 * lipWetZone), 0.12, 0.90);
                }
            }

            if (uSkinMode >= 1) {
                // Refined pinna SSS & 3D anatomical concha/antihelix/scapha cartilage relief shading
                float conchaBowl = (1.0 - smoothstep(0.062, 0.077, abs(vWorldPos.x)))
                                 * smoothstep(0.012, -0.014, vWorldPos.z)
                                 * (1.0 - smoothstep(0.018, 0.032, abs(vWorldPos.y + 0.012)));
                // Subtle cartilage cavity AO when normal faces medially/anteriorly inside concha & scapha sulcus
                float cavNormal = clamp(0.45 - 0.55 * abs(dot(N, vec3(sign(vWorldPos.x), 0.0, 0.0))), 0.0, 1.0);
                float earAO = 1.0 - earMask * (0.18 * conchaBowl + 0.12 * cavNormal * (1.0 - pinnaOuter * 0.5));
                float alarSulcus = 1.0 - 0.08 * noseMask * smoothstep(0.012, 0.017, abs(vWorldPos.x)) * (1.0 - smoothstep(-0.005, 0.005, vWorldPos.y));
                // Smooth deep-nostril entrance shadow only inside actual downward-facing nostril openings
                float nostrilOpening = smoothstep(-0.011, -0.017, vWorldPos.y)
                                     * (1.0 - smoothstep(-0.019, -0.023, vWorldPos.y))
                                     * smoothstep(0.0035, 0.0055, abs(vWorldPos.x))
                                     * (1.0 - smoothstep(0.0115, 0.0145, abs(vWorldPos.x)))
                                     * smoothstep(0.052, 0.060, vWorldPos.z)
                                     * clamp((-N.y - 0.25) / 0.55, 0.0, 1.0);
                float nostrilAO = 1.0 - ((uSkinMode == 2) ? 0.38 : 0.52) * nostrilOpening;
                // baked geometric occlusion (concha, scapha, helix fold, alar crease, nostril rim, lid crease)
                // Soften the ear's vAO floor so narrow helix/scapha folds do not read as black cartoon ink lines.
                if (uStudioHD == 1) {
                    float oralPouch = (1.0 - smoothstep(0.35, 1.0, length((vTexCoord - vec2(0.500, 0.405)) / vec2(0.070, 0.055))))
                                    * smoothstep(0.052, 0.044, vWorldPos.z)
                                    * smoothstep(0.035, 0.024, abs(vWorldPos.x));
                    albedo = mix(albedo, vec3(0.075, 0.024, 0.028), oralPouch * 0.86);
                    ao *= (1.0 - 0.62 * oralPouch);
                }
                if (uBakedAO == 1) {
                    float bakedAO = mix(vAO, mix(0.32, 1.0, pow(clamp(vAO, 0.0, 1.0), 0.72)), earMask);
                    ao *= submentalAO * mix(1.0, bakedAO, 0.85);
                } else {
                    ao *= submentalAO * earAO * alarSulcus * nostrilAO;
                }
                float earThin = (vRest.w < 0.0)
                              ? earMask * mix(0.22, 0.56, pinnaOuter)
                              : 0.50 * vRest.w * earMask * smoothstep(0.058, 0.068, abs(vRest.x));
                if (uStudioHD != 0) earThin *= uEarCtrl.z;
                if (uStudioHD != 0 && uSkinModel == 1) {
                    float lipThin = lipMask * 0.08;
                    thinTransMask = max(max(earThin, alaTipMask * 0.38), lipThin) * sssMul * clamp(uSkinReal.w, 0.0, 2.0) * mix(0.45, 1.0, ao);
                    float vellusFuzz = 0.75 + 0.25 * skinFineNoise;
                    vellusMask = (1.0 - lipMask) * (1.0 - upperLidRim) * (1.0 - alaTipMask * 0.90)
                               * mix(1.0, 0.22, earMask) * mix(1.0, 0.55, neckMask)
                               * (1.0 - paintCover * 0.75) * vellusFuzz;
                } else {
                    thinTransMask = max(earThin, alaTipMask * 0.38) * sssMul * mix(0.45, 1.0, ao);
                }
            } else {
                thinTransMask = max(earMask * 0.44, alaTipMask * 0.38) * sssMul;
                ao *= submentalAO * ((uBakedAO == 1) ? mix(1.0, vAO, 0.85) : 1.0);
            }
        } else if (uMaterialId == 2) {
            // Internal Material_NasalVestibule mesh: smooth curved entrance-to-mucosa-to-airway falloff (~17mm deep)
            if (vTexCoord.y > 0.5) {
                float vd = vTexCoord.x;
                vec3 vestWarm = mix(vec3(0.42, 0.24, 0.20), vec3(0.26, 0.10, 0.09), smoothstep(0.0, 0.36, vd));
                albedo = mix(vestWarm, vec3(0.05, 0.02, 0.02), smoothstep(0.32, 0.78, vd));
                ao *= mix(0.84, 0.03, smoothstep(0.0, 0.62, vd));
            } else {
                float vestEntrance = smoothstep(-0.002, -0.018, vWorldPos.y) * smoothstep(0.048, 0.064, vWorldPos.z);
                ao *= mix(0.06, 0.56, vestEntrance);
            }
            roughness = 0.82;
            specScale = 0.14;
            wrapSSS = 0.06 * sssMul;
        } else if (uMaterialId == 3) {
            // Teeth Enamel (uDentalMode == 1 enables multi-lobe natural translucent enamel + subtle cervical warmth)
            float oralFront = smoothstep(-0.006, 0.046, vWorldPos.z);
            float cornerAO = mix(0.68, 1.0, smoothstep(0.030, 0.014, abs(vWorldPos.x)));
            float sFrac = clamp(vTexCoord.y, 0.0, 1.0);
            if (uDentalMode >= 1) {
                // Anatomical cervical ivory -> clean pearl body -> cool translucent bluish-grey incisal opalescence
                vec3 colCerv = vec3(1.04, 0.98, 0.92);
                vec3 colBody = vec3(1.14, 1.18, 1.32);
                vec3 colInc  = vec3(0.90, 0.96, 1.14);
                vec3 enamelGrad = (sFrac < 0.28) ? mix(colCerv, colBody, sFrac / 0.28)
                                : (sFrac < 0.78) ? mix(colBody, colBody * vec3(1.0, 1.01, 1.03), (sFrac - 0.28) / 0.50)
                                                 : mix(colBody * vec3(1.0, 1.01, 1.03), colInc, (sFrac - 0.78) / 0.22);
                float cervicalShadow = mix(0.68, 1.0, smoothstep(0.0, 0.28, sFrac));
                float upperLipShadow = mix(0.84, 1.0, smoothstep(-0.036, -0.044, vWorldPos.y));
                float archDepth = smoothstep(0.012, 0.045, vRest.z);
                float sideGrazing = mix(0.74, 1.0, smoothstep(0.0, 0.45, abs(Ngeo.z)));
                albedo *= enamelGrad * (uStudioHD != 0 ? clamp(uLipSurface.w, 0.5, 1.6) * uTeethTint * mix(vec3(1.0), uPlaque.rgb, uPlaque.w * (1.0 - smoothstep(0.10, 0.30 + 0.45 * uPlaque.w, sFrac))) : vec3(1.0));
                ao *= mix(0.28, 1.0, archDepth) * mix(0.55, 1.0, cornerAO) * cervicalShadow * upperLipShadow * sideGrazing;
                albedo *= 1.18;                  // subtle internal enamel bounce
                roughness = 0.14;
                gOilMix = 0.48;
                gOilRough = 0.34;
                gMaxFresnel = 0.85;
                specScale = 1.24 * (uStudioHD != 0 ? clamp(uRegionCtrl.w, 0.2, 2.0) : 1.0);
                wrapSSS = 0.26 * sssMul;
                // Rest-space horizontal perikymata + subtle vertical labial developmental lobes
                float pNoise = skinValueNoise(vRest.xyz * 200.0);
                float perikym = sin(vRest.y * 3400.0 + pNoise * 1.5) * 0.016;
                float labialLobe = sin(vTexCoord.x * 115.0) * 0.018;
                N = tiltByRestSlope(N, vec3(labialLobe * 0.0005, perikym * 0.0005, 0.0));
            } else {
                float interdental = 0.95 + 0.05 * cos(vWorldPos.x * 820.0);
                float incisal = clamp((abs(vWorldPos.y + 0.041) - 0.001) / 0.006, 0.0, 1.0);
                albedo *= mix(vec3(0.96, 0.92, 0.88), vec3(0.99, 0.98, 0.96), incisal);
                ao *= mix(0.18, 1.0, oralFront) * cornerAO * interdental;
                roughness = 0.19;
                specScale = 1.12;
                wrapSSS = 0.15 * sssMul;
            }
        } else if (uMaterialId == 4) {
            // Gingiva: moist translucent capillary mucosa with scalloped cervical contact AO
            float oralFront = smoothstep(-0.006, 0.044, vWorldPos.z);
            float cornerAO = mix(0.42, 1.0, smoothstep(0.028, 0.012, abs(vWorldPos.x)));
            float upperLipShadow = mix(0.58, 0.96, smoothstep(-0.032, -0.040, vWorldPos.y));
            if (uDentalMode >= 1) {
                float stipple = skinValueNoise(vRest.xyz * 620.0);
                float margin = smoothstep(0.45, 1.0, clamp(vTexCoord.y, 0.0, 1.0));
                vec3 vascCol = mix(vec3(1.02, 0.86, 0.88), vec3(0.94, 0.72, 0.74), margin);
                albedo *= uGumTint * vascCol * (0.96 + 0.05 * stipple);
                ao *= mix(0.22, 1.0, oralFront) * cornerAO * upperLipShadow;
                roughness = 0.18;
                gOilMix = 0.52;
                gOilRough = 0.32;
                gMaxFresnel = 0.85;
                specScale = 1.15;
                wrapSSS = 0.54 * sssMul;
                float stX = skinValueNoise(vRest.xyz * 620.0 + vec3(1.7, 0.0, 0.0));
                float stY = skinValueNoise(vRest.xyz * 620.0 + vec3(0.0, 1.7, 0.0));
                N = tiltByRestSlope(N, vec3((stX - stipple) * 0.00045, (stY - stipple) * 0.00045, 0.0));
            } else {
                albedo *= vec3(0.96, 0.87, 0.89);
                ao *= mix(0.14, 1.0, oralFront) * cornerAO * upperLipShadow;
                roughness = 0.22;
                specScale = 1.02;
                wrapSSS = 0.42 * sssMul;
            }
        } else if (uMaterialId == 5) {
            // Tongue: 3D rest-space filiform/fungiform papillae grain (no UVs on tongue) + patchy wet saliva glints
            float oralFront = smoothstep(-0.006, 0.044, vWorldPos.z);
            float sulcusAO = mix(0.76, 1.0, smoothstep(0.0, 0.007, abs(vRest.x)));
            float centerMask = 1.0 - smoothstep(0.002, 0.011, abs(vRest.x));
            float p1 = skinValueNoise(vRest.xyz * 750.0);
            float p2 = skinValueNoise(vRest.xyz * 1650.0 + 7.3);
            float pGrain = p1 * 0.6 + p2 * 0.4;
            vec3 marginTint = vec3(1.06, 0.78, 0.80);
            vec3 dorsumTint = vec3(1.04, 0.90, 0.88);
            albedo *= mix(marginTint, dorsumTint, centerMask * (0.55 + 0.25 * p1)) * (0.92 + 0.10 * pGrain);
            ao *= mix(0.14, 1.0, oralFront) * sulcusAO;
            roughness = 0.44;
            gOilMix = clamp(0.42 * (0.55 + 0.45 * p1), 0.12, 0.68);
            gOilRough = 0.24;
            gMaxFresnel = 0.80;
            specScale = 0.95;
            wrapSSS = 0.40 * sssMul;
            float gx = skinValueNoise(vRest.xyz * 750.0 + vec3(1.3, 0.0, 0.0)) - p1;
            float gz = skinValueNoise(vRest.xyz * 750.0 + vec3(0.0, 0.0, 1.3)) - p1;
            N = tiltByRestSlope(N, vec3(gx * 0.0009, (p2) * 0.0005, gz * 0.0009));
        } else if (uMaterialId == 6) {
            // Oral Cavity (InnerCheeks, HardPalate, SoftPalate, OralFloor): warm moist dark mucosa
            float oralFront = smoothstep(-0.010, 0.044, vWorldPos.z);
            float buccalAO = mix(0.42, 0.92, smoothstep(0.035, 0.010, abs(vWorldPos.x)));
            if (uStudioHD == 1) {
                albedo = vec3(0.11, 0.036, 0.042);
                ao *= mix(0.16, 0.55, oralFront) * mix(0.28, 0.72, buccalAO);
                roughness = 0.38;
                specScale = 0.35;
                gMaxFresnel = 0.45;
                wrapSSS = 0.18 * sssMul;
            } else {
                albedo = (uDentalMode >= 1) ? mix(albedo, vec3(0.32, 0.11, 0.13), 0.42) : albedo;
                ao *= mix(0.14, 0.72, oralFront) * buccalAO;
                roughness = (uDentalMode >= 1) ? 0.36 : uRoughness;
                specScale = (uDentalMode >= 1) ? 0.55 : uSpecularStrength;
                wrapSSS = 0.22 * sssMul;
            }
        } else if (uMaterialId == 9) {
            // Elastic hair tie
            albedo = vec3(0.020, 0.020, 0.024);
            roughness = 0.56;
            specScale = 0.32;
            wrapSSS = 0.0;
        } else if (uMaterialId == 10) {
            // Individual tapered keratin cilia: warm espresso-black with subtle cylindrical sheen
            float cylCore = 1.0 - abs(vTexCoord.x - 0.5) * 2.0;
            albedo = vec3(0.016, 0.011, 0.009) * (0.75 + 0.35 * max(cylCore, 0.0));
            roughness = 0.34;
            specScale = 0.34;
            wrapSSS = 0.0;
        } else if (uMaterialId == 11) {
            // Conformal Scalp Cap: matte dark espresso root volume (eliminates frosted gray specular sheen!)
            float az = atan(vWorldPos.x, vWorldPos.z - 0.015);
            float strandGrain = 0.88 + 0.20 * sin(az * 140.0 + vWorldPos.y * 180.0);
            albedo = vec3(0.011, 0.008, 0.007) * strandGrain;
            roughness = (uHairMode >= 1) ? 0.88 : 0.64;
            specScale = (uHairMode >= 1) ? 0.03 : 0.16;
            wrapSSS = 0.0;
        } else if (uMaterialId == 12) {
            // Dedicated Material_EarSkin (ER3 local [0,1]^2 ear UV island):
            // Zero facial lipMask UV contamination + 3D world-space cartilage cavity AO + helical translucency!
            vec3 relP = vWorldPos - uHeadCenter;
            float pinnaOuter = smoothstep(0.068, 0.090, abs(relP.x));
            float cavNormal = clamp(0.45 - 0.55 * abs(dot(N, vec3(sign(relP.x), 0.0, 0.0))), 0.0, 1.0);
            float earAO = 1.0 - (0.14 * cavNormal * (1.0 - pinnaOuter * 0.45));
            roughness = 0.495;
            specScale = 0.40;
            wrapSSS = 0.31 * sssMul;
            thinTransMask = mix(0.20, 0.52, pinnaOuter) * sssMul;
            ao *= earAO;
        }

        // a scanned base head's own detail normal map (pores, wrinkles, ear folds) or layered face detail at the mesh UVs
        if (uRenderMode != 10 && uHasWrinkles == 1 && uMaterialId == 1 && effWrinkle > 0.01) {
            vec3 wr = wrSampled ? wrSample : texture(uWrinkleTex, vTexCoord).xyz;
            wrGroove = wr.z * min(effWrinkle, 1.0);
            N = perturbNormalFromPoreMap(N, vWorldPos, vTexCoord, normalize(vec3((wr.xy * 2.0 - 1.004) * effWrinkle * 2.3, 1.0)), 1.0);
            if (uStudioHD != 0) {
                gSpecAO *= mix(1.0, 0.42, clamp(wrGroove * 1.45, 0.0, 1.0));
                roughness = clamp(roughness + wrGroove * 0.14, 0.12, 0.90);
            }
        }
        if (uRenderMode != 10 && uHasHeadNormal == 1 && uMaterialId == 1) {
            vec3 hn = evalHeadDetailNormal(vTexCoord);
            N = perturbNormalFromPoreMap(N, vWorldPos, vTexCoord, hn, 1.0);
        }
        gSoftN = N;
        // Apply seamless pore detail normal across external facial/nasal skin AND 3D-scaled pore detail on Material_EarSkin!
        if (uRenderMode != 10 && uHasPoreNormal == 1 && uPoreStrength > 1e-3 && uHasTexture == 1 && (uMaterialId == 1 || uMaterialId == 12)) {
            if (uMaterialId == 1) {
                vec2 poreUV = vTexCoord * 14.0;
                vec4 mapSample;
                vec3 mapN;
                // the grain between pores and folds, about a millimetre: all that is left of the relief at arm's length
                // three times as large it is also the open pores one sees in a face, 0.3-0.5 mm wide and a good millimetre apart
                vec4 wide = vec4(0.0, 0.0, 0.0, 1.0);
                float reliefLen = 1.0;
                // a head with a relief of its own for every area of the face (skin_regions.py) says in alpha how much of the
                // tiled pores each area keeps, and needs no enlarged ones: those put one crackle over the whole face
                float ownRelief = uHasHeadNormal == 1 && uFaceDetailParams.z < 0.5 ? texture(uHeadNormalTex, vTexCoord).a : 1.0;
                float wideOn = smoothstep(0.92, 0.98, ownRelief);
                if (uStudioHD != 0) {
                    vec3 w = pow(abs(vRestN) + 1e-4, vec3(6.0));
                    w /= w.x + w.y + w.z;
                    vec3 q = vRest.xyz * (uSkinDetail.y / 0.369);      // the texture layout spans 369 mm of face
                    wide = mix(vec4(0.0, 0.0, 0.0, 1.0), skinRelief(q * 0.31 + 0.37, w), wideOn);
                    mapSample = skinRelief(q, w);
                    reliefLen = gReliefLen;
                    mapN = mapSample.xyz + 1.25 * wide.xyz;
                } else {
                    mapSample = texture(uPoreNormalTex, poreUV);
                    mapN = mapSample.xyz * 2.0 - 1.0;
                }
                float sillFade = 1.0 - 0.80 * smoothstep(-0.010, -0.017, vWorldPos.y)
                                            * (1.0 - smoothstep(0.012, 0.018, abs(vWorldPos.x)))
                                            * smoothstep(0.050, 0.058, vWorldPos.z);
                float regionScale = mix(1.0, 0.12, lipMask) * mix(1.0, 0.55, neckMask) * sillFade;
                float pEff = (uStudioHD != 0 ? uSkinDetail.x * 2.6 : uPoreStrength);
                if (uStudioHD != 0) {     // open pores on the nose and the inner cheeks, fine ones elsewhere
                    vec2 ck = (vec2(abs(vTexCoord.x - 0.4985), vTexCoord.y) - vec2(0.100, 0.520)) / vec2(0.080, 0.065);
                    regionScale *= 0.75 + 0.75 * max(noseMask, 1.0 - smoothstep(0.35, 1.2, length(ck)));
                    pEff *= clamp(1.0 + skinComp * 1.35 * strainGain - skinStretch * 0.60 * strainGain, 0.65, 1.65);
                }
                regionScale *= mix(1.0, 0.85, earMask);
                regionScale *= mix(ownRelief / 0.9, 1.0, wideOn);
                N = (uStudioHD != 0) ? tiltByRestSlope(N, mapN * (pEff * regionScale)) : perturbNormalFromPoreMap(N, vWorldPos, poreUV, mapN, pEff * regionScale);
                if (uStudioHD != 0) {
                    ao *= mix(0.45, 1.0, mapSample.a);
                    float pit = (1.0 - wide.a) * clamp(uSkinDetail.x * 2.4, 0.0, 2.0) * regionScale;
                    albedo *= exp(-pit * vec3(0.55, 0.85, 1.0));          // what sits in a pore is darker and browner than the skin
                    gSpecAO *= mix(1.0, smoothstep(0.55, 1.0, mapSample.a), 0.75 * clamp(pEff * 1.6, 0.0, 1.0));
                    // seen from afar the pores average out of the normal map; what they did to the highlight stays, as roughness
                    float len = clamp(reliefLen, 0.70, 1.0);
                    roughness = clamp(sqrt(roughness * roughness + (1.0 - len) * 0.55 * pEff * regionScale), 0.12, 0.90);
                }
            } else {
                // 3D sagittal world-space pore coordinates so local [0,1]^2 ear UVs never magnify pores 10x!
                vec2 earPoreUV = vWorldPos.zy * (uStudioHD != 0 ? uSkinDetail.y * 2.6 : 38.0);
                vec3 mapN = texture(uPoreNormalTex, earPoreUV).xyz * 2.0 - 1.0;
                float pEff = (uStudioHD != 0 ? uSkinDetail.x : uPoreStrength);
                N = perturbNormalFromPoreMap(N, vWorldPos, earPoreUV, mapN, pEff * 0.55);
            }
        }

        // Backface of closed outer skin shell stays deeply shadowed; InnerCheeks seen obliquely stays warm-shaded
        if (!gl_FrontFacing && (uMaterialId == 1 || uMaterialId == 12)) {
            ao *= 0.04;
        }
        if (uRenderMode == 11) {
            ao = 1.0;
        }
    }

    if (uRenderMode == 8) {
        specScale = 0.0;
    }

    vec3 Lo = vec3(0.0);
    if (uRenderMode == 9) {
        // Specular-only diagnostic: zero diffuse albedo contribution
        vec3 specAlb = vec3(0.0);
        Lo += evalLight(uKeyDir,  uKeyColor,  N, V, specAlb, roughness, 0.0, 0.0, specScale);
        Lo += evalLight(uFillDir, uFillColor, N, V, specAlb, roughness, 0.0, 0.0, specScale);
        Lo += evalLight(uRimDir,  uRimColor,  N, V, specAlb, roughness, 0.0, 0.0, specScale);
        vec3 color = ACESFilm(Lo);
        color = pow(color, vec3(1.0 / 2.2));
        FragColor = vec4(color, 1.0);
        return;
    }

    // V5.HAIR.2 Hair-on-Skin Volumetric Cast Shadow + Soft Hairline Follicle Root Shading!
    float hairKeyShadow = 1.0;
    float hairSkinAO = 1.0;
    if (isPbrFamily && (uMaterialId == 1 || uMaterialId == 12) && uEnableHairCastShadow != 0) {
        vec3 hUvw = (vWorldPos - uHairVolMin) / max(uHairVolMax - uHairVolMin, vec3(1e-4));
        if (all(greaterThanEqual(hUvw, vec3(0.0))) && all(lessThanEqual(hUvw, vec3(1.0)))) {
            vec4 hlv = texture(uHairLightVol, hUvw);
            // V5.HAIR.6 Clean Forehead-Safe Cast Shadow + Deep Follicle Scalp Root Undercoat!
            // Gate bare pre-auricular lower-temple cast shadow by local hair density so the 32^3 voxel grid
            // never casts a boxy diagonal shadow onto bare temple skin below the hairline in 3/4 views!
            float bareTempleZone = smoothstep(0.046, 0.058, abs(vWorldPos.x))
                                 * (1.0 - smoothstep(0.028, 0.044, vWorldPos.y))
                                 * smoothstep(-0.028, -0.010, vWorldPos.z);
            if (uFBHMode == 1) bareTempleZone = 0.0;
            float castDensityGate = mix(1.0, smoothstep(0.06, 0.28, hlv.a), bareTempleZone);
            float hairCastRaw = smoothstep(0.08, 0.85, 1.0 - hlv.r) * castDensityGate;
            hairKeyShadow = mix(1.0, 0.56, hairCastRaw);
            // V5.HAIR.7 Continuous Supra-Auricular & Retro-Auricular Follicle Root Undercoat:
            // Eliminates the horizontal texture cutoff at y=0.035m above/behind the ear while keeping the ear pinna 100% untouched!
            float scalpDens = smoothstep(0.02, 0.36, hlv.a);
            float inEarPinna = smoothstep(0.074, 0.078, abs(vWorldPos.x))
                             * (1.0 - smoothstep(0.022, 0.028, vWorldPos.y))
                             * smoothstep(-0.062, -0.052, vWorldPos.z)
                             * (1.0 - smoothstep(-0.022, -0.015, vWorldPos.z));
            float crownScalp = (smoothstep(0.022, 0.068, vWorldPos.y) * smoothstep(0.022, -0.012, vWorldPos.z)
                              + smoothstep(-0.010, -0.048, vWorldPos.z) * smoothstep(-0.022, 0.015, vWorldPos.y))
                             * (1.0 - inEarPinna);
            float rootUndercoat = clamp(scalpDens * clamp(crownScalp, 0.0, 1.0), 0.0, 1.0);
            hairSkinAO = mix(0.68, 1.0, smoothstep(0.05, 0.88, hlv.b)) * (1.0 - 0.64 * rootUndercoat);
            if (uFBHMode == 1) {
                // recovery system: roots are drawn by the scalp base layer; skin only receives a soft
                // light-volume shadow and a mild occlusion (no head-specific crown/temple zones)
                rootUndercoat = 0.0;
                hairKeyShadow = mix(1.0, 0.62, smoothstep(0.10, 0.90, 1.0 - hlv.r));
                hairSkinAO = mix(0.86, 1.0, smoothstep(0.05, 0.85, hlv.b));
            }
            albedo *= (1.0 - 0.78 * rootUndercoat);
            specScale *= (1.0 - 0.72 * rootUndercoat);
        }
    }

    float vestDirect = 1.0;
    if (isPbrFamily && uMaterialId == 2) {
        vestDirect = (vTexCoord.y > 0.5) ? mix(0.72, 0.02, smoothstep(0.0, 0.46, vTexCoord.x)) : 0.30;
    }
    if (uRenderMode == 30) {   // colour calibration: the albedo the lighting receives, after grading, no lighting
        FragColor = vec4(ccLinearToSrgb(clamp(albedo, 0.0, 1.0)), 1.0);
        return;
    }
    vec3 shadeAlbedo = albedo;
    if (isPbrFamily && uMaterialId == 1 && uStudioHD != 0 && uSkinModel == 1) {
        if (skinComp > 1e-4 && strainGain > 1e-4) {
            shadeAlbedo *= mix(vec3(1.0), vec3(1.07, 0.95, 0.93), clamp(skinComp * 0.55 * strainGain, 0.0, 0.35));
        }
        if (microBreakup > 1e-3) {
            shadeAlbedo *= vec3(1.0) + vec3(0.032, -0.012, -0.016) * skinMesoNoise * microBreakup * (1.0 - skinLipMask);
        }
        if (skinLipValley > 1e-4 && skinLipMask > 0.02) {
            shadeAlbedo *= mix(vec3(1.0), vec3(0.92, 0.72, 0.72), clamp(skinLipValley * skinLipMask * 0.55, 0.0, 0.42));
        }
        shadeAlbedo = clamp(shadeAlbedo, vec3(0.0), vec3(1.5));
    }
    if (isPbrFamily && (uMaterialId == 1 || uMaterialId == 12) && uShadowOn != 0) gLampAlpha = clamp(0.06 + 0.45 * (uShadowLightSize - 0.10), 0.0, 0.2);
#ifdef SKIN_SPREAD
    bool spread = uSkinScatterOn == 1 && isPbrFamily && (uMaterialId == 1 || uMaterialId == 12);
    vec4 under = spread ? ccSkinScatter() : vec4(0.0);
    float keyVis = spread ? under.a : ccKeyShadow(vWorldPos, Ngeo, normalize(uKeyDir));
    if (spread) { gSpread = under; gFlatN = Ngeo; }
#else
    float keyVis = ccKeyShadow(vWorldPos, Ngeo, normalize(uKeyDir));
#endif
    // Upper lip naturally casts a soft shadow onto the top of the teeth
    if (isPbrFamily && uMaterialId == 3) keyVis = mix(0.35, 1.0, keyVis);
    gSkinLut = uSkinModel == 1 && isPbrFamily && (uMaterialId == 1 || uMaterialId == 12);
    gSkinCurvMm = skinCurvMm;
    gLightShadowRGB = gSkinLut ? ccPenumbraRGB(keyVis) : vec3(keyVis);
    gLightShadowSpec = keyVis;
    Lo += evalLight(uKeyDir,  uKeyColor,  N, V, shadeAlbedo, roughness, metallic, wrapSSS, specScale) * (hairKeyShadow * vestDirect);
    gSpread.a = -1.0;
    gLightShadowRGB = vec3(1.0);
    gLightShadowSpec = 1.0;
    Lo += evalLight(uFillDir, uFillColor, N, V, shadeAlbedo, roughness, metallic, wrapSSS, specScale) * vestDirect;
    Lo += evalLight(uRimDir,  uRimColor,  N, V, shadeAlbedo, roughness, metallic, wrapSSS, specScale) * vestDirect;
    gSkinLut = false;

    if (thinTransMask > 1e-4) {
        vec3 transTint = (uSkinModel == 1 ? vec3(0.76, 0.30, 0.18) : vec3(0.74, 0.31, 0.19)) * shadeAlbedo;
        Lo += evalThinTransmission(uKeyDir, uKeyColor, N, V, thinTransMask, transTint) * hairKeyShadow;
        Lo += evalThinTransmission(uRimDir, uRimColor, N, V, thinTransMask, transTint);
    }

    // Subtle hemisphere sky/ground ambient modulated by cavity AO and hair-cast scalp AO
    float hemi = 0.5 * N.y + 0.5;
    vec3 occ = vec3(ao);
    if (isPbrFamily && uStudioHD != 0 && (uMaterialId == 1 || uMaterialId == 12)) occ = ccSkinOcclusion(ao, shadeAlbedo);
    vec3 sky = vec3(0.32, 0.34, 0.38), ground = vec3(0.18, 0.16, 0.16);
    // skin in shade is lit by the skin and hair around it as much as by the room: warm, not grey
    if (isPbrFamily && uStudioHD != 0 && (uMaterialId == 1 || uMaterialId == 12)) { sky = vec3(0.35, 0.335, 0.325); ground = vec3(0.20, 0.16, 0.14); }
    vec3 ambient = mix(ground, sky, hemi) * shadeAlbedo * uAmbientStrength * (occ * hairSkinAO);
    if (uRenderMode == 6) {
        ambient = vec3(0.18) * albedo * uAmbientStrength;
    }

    vec3 directOcc = (isPbrFamily && uMaterialId == 1 && uSkinModel == 1)
                   ? mix(vec3(1.0), occ, mix(0.76, 0.35, skinEarMask))
                   : occ;
    vec3 color = ambient + Lo * (directOcc * hairSkinAO);
    if (isPbrFamily && uStudioHD != 0 && specScale > 0.0 && (uMaterialId == 1 || uMaterialId == 12 || uMaterialId == 3 || uMaterialId == 4 || uMaterialId == 5)) {
        // the room around the lamps, reflected: a broad soft sheen towards grazing angles that a point light cannot give
        // (analytic environment BRDF, Karis 2014)
        float nv = max(dot(N, V), 0.0);
        vec3 R = reflect(-V, N);
        vec4 q = roughness * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
        float a004 = min(q.x * q.x, exp2(-9.28 * nv)) * q.x + q.y;
        vec2 ab = vec2(-1.04, 1.04) * a004 + q.zw;
        vec3 room = mix(vec3(0.10, 0.09, 0.09), vec3(0.62, 0.66, 0.74), smoothstep(-0.35, 0.85, R.y));
        bool isOralWet = (uMaterialId == 3 || uMaterialId == 4 || uMaterialId == 5);
        if (isOralWet) {
            float oralVis = smoothstep(0.012, 0.044, vRest.z);
            float softbox = pow(max(dot(R, normalize(uKeyDir)), 0.0), 18.0);
            vec3 wetEnv = room * 1.15 + uKeyColor * (softbox * 0.65);
            color += wetEnv * (0.045 * specScale * ab.x + min(ab.y, 0.55) * specScale) * uAmbientStrength * ao * ao * oralVis;
        } else {
            color += room * (0.040 * specScale * ab.x + min(ab.y, 0.35) * specScale) * uAmbientStrength * gSpecAO * ao * ao * hairSkinAO;
        }
        if (uMaterialId == 1 && uSkinModel == 1 && vellusMask > 1e-3 && uSkinReal.x > 1e-3) {
            float rimPow = pow(1.0 - nv, 3.6);
            vec3 vellusCol = mix(vec3(0.96, 0.87, 0.79), shadeAlbedo * 1.35 + vec3(0.14), 0.45);
            vec3 LkN = normalize(uKeyDir), LrN = normalize(uRimDir);
            float fwdKey = 0.25 + 0.75 * pow(clamp(dot(-V, LkN) * 0.5 + 0.5, 0.0, 1.0), 1.6);
            float fwdRim = 0.35 + 0.65 * pow(clamp(dot(-V, LrN) * 0.5 + 0.5, 0.0, 1.0), 1.4);
            float keyWrap = smoothstep(-0.25, 0.55, dot(Ngeo, LkN));
            float rimWrap = smoothstep(-0.25, 0.55, dot(Ngeo, LrN));
            vec3 vellusLight = uKeyColor * (fwdKey * keyWrap * hairKeyShadow * keyVis)
                             + uRimColor * (fwdRim * rimWrap * 1.15)
                             + sky * (0.28 * uAmbientStrength);
            color += vellusCol * vellusLight * (rimPow * vellusMask * clamp(uSkinReal.x, 0.0, 1.5) * 0.22 * ao * hairSkinAO);
        }
    }
    if (uRenderMode == 31 && isPbrFamily) {
        // colour calibration: diffuse irradiance on a white Lambertian (same lights, shadow, AO, no specular), x0.5
        gLightShadowRGB = vec3(keyVis);
        vec3 E = evalLight(uKeyDir, uKeyColor, N, V, vec3(1.0), roughness, 0.0, wrapSSS, 0.0) * hairKeyShadow;
        gLightShadowRGB = vec3(1.0);
        E += evalLight(uFillDir, uFillColor, N, V, vec3(1.0), roughness, 0.0, wrapSSS, 0.0);
        E += evalLight(uRimDir, uRimColor, N, V, vec3(1.0), roughness, 0.0, wrapSSS, 0.0);
        E = E * (ao * hairSkinAO) + mix(vec3(0.18, 0.16, 0.16), vec3(0.32, 0.34, 0.38), hemi) * uAmbientStrength * (ao * hairSkinAO);
        FragColor = vec4(ccLinearToSrgb(clamp(E * 0.5, 0.0, 1.0)), 1.0);
        return;
    }
    if (uRenderMode == 32) {   // colour calibration: scene-referred colour before tone mapping (clamped, exact sRGB)
        FragColor = vec4(ccLinearToSrgb(clamp(color, 0.0, 1.0)), 1.0);
        return;
    }

    // Tone mapping & sRGB gamma encoding
    color = ccToneMap(color);
    color = (uOutputSrgb != 0) ? ccLinearToSrgb(color) : pow(color, vec3(1.0 / 2.2));

    float outAlpha = 1.0;
    if (isPbrFamily && uMaterialId == 10) {
        // Zero-discard feathered individual cilium opacity (root-grounded, soft lateral edges & tapered tip)
        float edgeDist = abs(vTexCoord.x - 0.5) * 2.0;
        float tipFade = 1.0 - smoothstep(0.58, 1.0, vTexCoord.y);
        float rootGround = smoothstep(0.0, 0.07, vTexCoord.y);
        outAlpha = clamp((1.0 - smoothstep(0.30, 1.0, edgeDist)) * (0.16 + 0.84 * tipFade) * (0.68 + 0.32 * rootGround), 0.0, 0.94);
    } else if (isPbrFamily && uMaterialId == 11) {
        if (uHairMode >= 1) {
            // Keep ScalpCap strictly behind exposed forehead & temple skin without hardware early-Z discard penalty!
            float crownCover = smoothstep(0.56, 0.84, vTexCoord.x);
            float postFade = 1.0 - smoothstep(-0.004, 0.012, vWorldPos.z);
            outAlpha = crownCover * postFade * 0.98;
        } else {
            outAlpha = smoothstep(0.02, 0.92, vTexCoord.x) * 0.94;
        }
    }
    FragColor = vec4(color, outAlpha);
}

