#version 330 core
// FaceBuilder Studio HD — Fast-Path + Unified Material Head, Ear, Skin & Oral PBR Shader
// FAST_SKIN_ONLY specializes Material_Skin so uniforms & dual-lobe pore PBR fit cleanly on Intel SNB GT1.

in vec3 vToCam;
in vec3 vNormal;
in vec2 vTexCoord;
in float vAO;
in float vWrinkle;
in float vStrain;
in vec3 vRelC;
in vec3 vHairUvw;
in vec3 vLocalPos;

uniform int uBakedAO;
uniform int uBodyClipEnabled;
out vec4 FragColor;

uniform sampler2D uAlbedoTex;
uniform sampler2D uHeadNormalTex;   // per-head tangent normal map (scan detail or layered identity normal)
uniform sampler2D uFaceDetailExprTex; // layered full-expression tangent normal map (unit 12)
uniform sampler2D uWrinkleTex;      // expression wrinkles: tangent slopes in rg, groove depth in b (WrinkleMap.hpp)
uniform int uHasWrinkles;
uniform vec4 uFaceDetailParams;     // x: idStrength, y: exprWeight, z: hasLayeredExpr (0/1), w: legacyStrength
uniform int uHasHeadNormal;
uniform sampler2D uHeadRoughTex;    // per-head roughness / specular maps (scan detail), relative to their medians
uniform sampler2D uHeadSpecTex;
uniform int uHasHeadRoughSpec;
uniform int uHasTexture;
#ifndef FAST_SKIN_LEAN
uniform sampler2D uPoreNormalTex;
uniform int uHasPoreNormal;
uniform sampler2D uRegionMaskTex;
uniform int uHasRegionMask;
#endif
uniform int uStudioHD;
uniform int uEnableSSS;
uniform float uSSSStrength;
uniform vec3 uBaseColor;
uniform vec3 uEarToneScale;
uniform float uMakeup;      // 1: the skin picture carries makeup, its alpha the finish (Makeup.hpp)

#ifndef FAST_SKIN_LEAN
uniform vec4 uSkinGradeA;   // x: melaninShift, y: hemoglobinWarmth, z: undertoneShift, w: contrast
uniform vec4 uSkinGradeB;   // x: brightness, y: shadowLift, z: roughnessScale, w: oiliness
uniform vec4 uSkinDetail;   // x: poreStrength, y: poreScale, z: specScale, w: freckleContrast
uniform vec4 uSkinReal;     // x: vellusSheen, y: strainWrinkleGain, z: microRoughnessBreakup, w: subsurfaceTranslucency
uniform vec4 uRegionCtrl;   // x: underEyeConcealer, y: blushStrength, z: noseRedness, w: teethGloss
uniform vec3 uBlushColor;
uniform vec4 uLipColor;     // rgb: tint, w: strength
uniform vec4 uLipSurface;   // x: lipRoughness, y: lipCreaseDepth, z: lipWetline, w: teethWhiteness
uniform vec4 uEarCtrl;      // x: earToneMatch, y: earRedness, z: earTranslucency, w: earCavityAO
uniform float uGumPinkness;
uniform vec3 uTeethTint;    // enamel tint
uniform vec3 uGumTint;
uniform vec4 uPlaque;       // rgb: film colour, w: amount
uniform float uLashDarkness;
#endif

#ifndef FAST_SKIN_ONLY
uniform int uMaterialId;
uniform float uRoughness;
uniform float uMaterialAO;
uniform float uWrapSSS;
uniform float uSpecularStrength;
uniform int uCleanTempleBake;
#endif

uniform vec3 uKeyDir;
uniform vec3 uKeyColor;
uniform vec3 uFillDir;
uniform vec3 uFillColor;
uniform vec3 uRimDir;
uniform vec3 uRimColor;
uniform float uAmbientStrength;

uniform int uEnableHairCastShadow;
uniform sampler3D uHairLightVol;

const float INV_PI = 0.31830988618;

vec3 evalLightStudio(vec3 L, vec3 lightColor, vec3 N, vec3 V, vec3 albedo,
                     float a2, float a2Oil, float kG, float NdotV, float F0,
                     float wrapSSS, float oilMix, float poreSpecAO, float maxFresnel) {
    vec3 H = normalize(V + L);
    float rawNdotL = dot(N, L);
    float NdotL = max(rawNdotL, 0.0);
    float wrappedDiffuse = clamp((rawNdotL + wrapSSS) / (1.0 + wrapSSS), 0.0, 1.0);

    float NdotH = max(dot(N, H), 0.0);
    float NdotH2 = NdotH * NdotH;
    float d1 = NdotH2 * (a2 - 1.0) + 1.0;
    float d2 = NdotH2 * (a2Oil - 1.0) + 1.0;

    float omH = clamp(1.0 - max(dot(H, V), 0.0), 0.0, 1.0);
    float om2 = omH * omH;
    float F = min(maxFresnel, F0 + (1.0 - F0) * (om2 * om2 * omH));

    float Gterm = 4.0 * (NdotV * (1.0 - kG) + kG) * (NdotL * (1.0 - kG) + kG);
#ifdef FAST_SKIN_LEAN
    float Dsum = a2 / (d1 * d1);
#else
    float Dsum = (a2 / (d1 * d1)) * (1.0 - oilMix) + (a2Oil / (d2 * d2)) * oilMix;
#endif
    float spec = (Dsum * INV_PI * F * NdotL * poreSpecAO) / max(Gterm, 1e-6);

    vec3 diff = (1.0 - F) * (albedo * INV_PI) * wrappedDiffuse;
    vec3 sss = vec3(1.0, 0.35, 0.22) * (max(0.0, wrappedDiffuse - NdotL) * wrapSSS * 0.48) * albedo;
    return (diff + vec3(spec) + sss) * lightColor;
}

vec3 ACESFilm(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

// same display mapping as cc_lighting.glsl ccToneMap (bound by cc::rendering::bindLightingUniforms)
uniform int uToneMap;
vec3 ccToneMapFast(vec3 x) {
    x = max(x, vec3(0.0));
    vec3 pc = ACESFilm(x);
    if (uToneMap == 0) return pc;
    float m = max(max(x.r, x.g), x.b);
    if (m < 1e-6) return pc;
    float tm = ACESFilm(vec3(m)).r;
    return mix(x * (tm / m), pc, smoothstep(0.82, 1.0, tm));
}

#ifdef FBH_DEBUG_FLAT
uniform int uDebugFlat;
#endif

// Matches measured FLAME ear UVs: right u=[0.12..0.255], left u=[0.735..0.87], v=[0.35..0.615]
// chroma (colour / luminance) of this person's own cheeks, from a small mip of the skin texture: the tone the ears are
// harmonised to. A fixed pale pink made the ears of every tan or dark skinned head look like another person's.
vec3 cheekChroma() {
    vec3 c = textureLod(uAlbedoTex, vec2(0.36, 0.49), 6.0).rgb + textureLod(uAlbedoTex, vec2(0.64, 0.49), 6.0).rgb;
    return c / max(dot(c, vec3(0.2126, 0.7152, 0.0722)), 1e-3) * vec3(1.03, 0.99, 0.97);
}
float earMaskUV(vec2 uv) {
    const float f = 0.012;
    vec2 r = smoothstep(vec2(0.110, 0.345) - f, vec2(0.110, 0.345) + f, uv)
           * (1.0 - smoothstep(vec2(0.195, 0.620) - f, vec2(0.195, 0.620) + f, uv));
    vec2 l = smoothstep(vec2(0.798, 0.345) - f, vec2(0.798, 0.345) + f, uv)
           * (1.0 - smoothstep(vec2(0.885, 0.620) - f, vec2(0.885, 0.620) + f, uv));
    return max(r.x * r.y, l.x * l.y);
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

// tangent frame from screen-space derivatives of position and UV (a real normal map needs the UV-aligned frame)
vec3 perturbByUvNormalMap(vec3 N, vec3 pos, vec2 uv, vec3 mapN) {
    vec3 dp1 = dFdx(pos) * 1000.0;
    vec3 dp2 = dFdy(pos) * 1000.0;
    vec2 duv1 = dFdx(uv);
    vec2 duv2 = dFdy(uv);
    float uvJump = max(dot(duv1, duv1), dot(duv2, duv2));
    if (dot(dp1, dp1) < 1e-8 || dot(dp2, dp2) < 1e-8 || uvJump < 1e-12 || uvJump > 0.25) return N;
    vec3 dp2perp = cross(dp2, N);
    vec3 dp1perp = cross(N, dp1);
    vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;
    float maxTB = max(dot(T, T), dot(B, B));
    if (maxTB < 1e-14) return N;
    float invmax = inversesqrt(maxTB);
    vec3 nOut = normalize(mat3(T * invmax, B * invmax, N) * vec3(mapN.xy, max(mapN.z, 0.25)));
    if (any(isnan(nOut)) || dot(nOut, N) < 0.30) return N;
    return nOut;
}

// Occluded skin is lit by light that bounced off the skin beside it: with albedo a the bounces sum to ao / (1 - (1 - ao) a), so
// hollows turn deep and warm and not grey.
vec3 ccSkinOcclusion(float ao, vec3 albedo) {
    float o = pow(clamp(ao, 0.0, 1.0), 1.7);
    return vec3(o) / (vec3(1.0) - (1.0 - o) * clamp(albedo, 0.0, 0.85));
}
void main() {
    if (uBodyClipEnabled == 1) {
        float collarY = -0.108 + 0.032 * smoothstep(0.046, 0.082, abs(vLocalPos.x)) + 0.014 * smoothstep(-0.072, -0.112, vLocalPos.z);
        if (vLocalPos.y < collarY) discard;
    }
#ifdef FBH_DEBUG_FLAT
    if (uDebugFlat == 1) { FragColor = vec4(0.5); return; }
#endif
    vec3 N = normalize(vNormal);
#ifdef FAST_SKIN_ONLY
    if (!gl_FrontFacing) { FragColor = vec4(0.055, 0.018, 0.020, 1.0); return; }   // the inside of the head, seen past the teeth
#else
    if (!gl_FrontFacing && uMaterialId == 1) { FragColor = vec4(0.055, 0.018, 0.020, 1.0); return; }
#endif
    if (!gl_FrontFacing) N = -N;
#ifdef FAST_SKIN_ONLY
    if (uHasHeadNormal == 1) N = perturbByUvNormalMap(N, vRelC, vTexCoord, evalHeadDetailNormal(vTexCoord));
    float groove = 0.0;
    float fComp = clamp(1.0 - vStrain, 0.0, 0.35);
#ifdef FAST_SKIN_LEAN
    const float fStrainGain = 0.75;
    const float fVellusGain = 0.45;
#else
    float fStrainGain = (uStudioHD != 0) ? clamp(uSkinReal.y, 0.0, 2.0) : 0.0;
    float fVellusGain = (uStudioHD != 0) ? clamp(uSkinReal.x, 0.0, 1.5) : 0.0;
#endif
    float effWrinkle = max(vWrinkle, clamp(fComp * 4.2 * fStrainGain, 0.0, 1.15));
    if (uHasWrinkles == 1 && effWrinkle > 0.01) {
        vec3 wr = texture(uWrinkleTex, vTexCoord).xyz;
        N = perturbByUvNormalMap(N, vRelC, vTexCoord, normalize(vec3((wr.xy * 2.0 - 1.004) * effWrinkle * 2.3, 1.0)));
        groove = wr.z * min(effWrinkle, 1.0);
    }
#endif
    vec3 V = normalize(vToCam);

    float sssMul = (uEnableSSS == 1) ? clamp(uSSSStrength, 0.0, 2.0) : 0.0;
    bool hdOn = (uStudioHD != 0);

#ifdef FAST_SKIN_ONLY
    vec3 albedo = uBaseColor;
    float paint = 0.0;
    if (uHasTexture == 1) {
        vec4 skinTex = texture(uAlbedoTex, vTexCoord);
        paint = (1.0 - skinTex.a) * uMakeup;
        albedo = mix(skinTex.rgb, skinTex.rgb * uBaseColor, 0.10);
    }
    albedo *= vec3(1.0) - groove * vec3(0.34, 0.44, 0.46);   // light is caught in the groove

    vec2 dLip = (vTexCoord - vec2(0.50, 0.402)) * vec2(11.7647, 16.1290);
    float lipMask = 1.0 - smoothstep(0.4624, 1.21, dot(dLip, dLip));
    float earMask = 0.0;
    if (abs(vRelC.x) > 0.054 && vRelC.z < 0.022 && (vTexCoord.x < 0.27 || vTexCoord.x > 0.72)) {
        earMask = earMaskUV(vTexCoord) * smoothstep(0.054, 0.068, abs(vRelC.x));
    }
#ifdef FAST_SKIN_LEAN
    float neckMask = clamp((-0.115 - vRelC.y) * 22.22, 0.0, 1.0);
    float noseMask = clamp((vRelC.z - 0.044) * 55.5, 0.0, 1.0)
                   * clamp((0.024 - abs(vRelC.x)) * 83.3, 0.0, 1.0)
                   * clamp((vRelC.y + 0.022) * 58.8, 0.0, 1.0)
                   * clamp((0.032 - vRelC.y) * 58.8, 0.0, 1.0);
    float tZone = noseMask * 0.85;
    if (hdOn) {
        if (earMask > 0.02) {
            float earL = dot(albedo, vec3(0.2126, 0.7152, 0.0722));
            albedo = mix(albedo, vec3(earL) * cheekChroma() * vec3(1.02, 0.996, 0.993), earMask * 0.76);
        }
        albedo = mix(albedo, mix(albedo * 0.45 + vec3(0.58, 0.24, 0.25) * 0.55, vec3(0.58, 0.24, 0.25), 0.45), lipMask * 0.10);
    }
    float baseR = mix(mix(0.588, 0.524, tZone), 0.599, earMask);
    baseR = mix(baseR, 0.626, neckMask);
    float paintShine = clamp((paint - 0.25) * 1.333, 0.0, 1.0);
    float roughness = mix(clamp(mix(baseR, 0.42, lipMask * 0.88), 0.12, 0.88), 0.24, paintShine * 0.85);
    float specScale = 0.34 * mix(1.0, 1.10, lipMask) * (1.0 + 1.8 * paintShine);
    float oilMix = 0.0;
    float maxFresnel = mix(0.20, 0.34, lipMask);
    float wrapSSS = mix(mix(0.32, 0.37, noseMask), 0.42, lipMask) * sssMul;
    float earCavAO = (hdOn && earMask > 0.02)
                   ? (1.0 - earMask * 0.24 * clamp(0.45 - 0.55 * abs(dot(N, vec3(sign(vRelC.x), 0.0, 0.0))), 0.0, 1.0))
                   : 1.0;
    float thinTransMask = earMask * 0.44 * sssMul;
    float bakedAO = mix(vAO, mix(0.32, 1.0, pow(clamp(vAO, 0.0, 1.0), 0.72)), earMask);
    float ao = ((uBakedAO == 1) ? mix(1.0, bakedAO, 0.85) : 1.0) * earCavAO;
    const float vestDirect = 1.0;
    const float outAlpha = 1.0;
    float poreSpecAO = 1.0 - groove * 0.55;
#else
    float neckMask = smoothstep(-0.115, -0.160, vRelC.y);
    float noseMask = clamp(smoothstep(-0.022, -0.005, vRelC.y) * (1.0 - smoothstep(0.015, 0.032, vRelC.y))
                         * (1.0 - smoothstep(0.012, 0.024, abs(vRelC.x))) * smoothstep(0.044, 0.062, vRelC.z), 0.0, 1.0);
    float poreSpecAO = 1.0;
    vec4 rmask = (hdOn && uHasRegionMask == 1) ? texture(uRegionMaskTex, vTexCoord) : vec4(0.0);
    lipMask = hdOn ? max(rmask.b, lipMask) : lipMask;
    float tZone = hdOn ? max(rmask.r, noseMask * 0.85) : 0.0;
    float ueMask = hdOn ? rmask.g : 0.0;
    float blushMask = hdOn ? rmask.a : 0.0;

    if (hdOn) {
        // Complexion color grading
        float bare = 1.0 - clamp(paint * 4.0, 0.0, 1.0);      // dark paint is not a shadow to lift
        float luma = dot(albedo, vec3(0.2126, 0.7152, 0.0722));
        if (uSkinGradeB.y > 1e-3 && lipMask < 0.35) {
            float shadowZone = clamp((0.30 - luma) / 0.22, 0.0, 1.0) * (1.0 - earMask * 0.6);
            albedo = mix(albedo, max(albedo, vec3(0.32, 0.23, 0.19)), shadowZone * uSkinGradeB.y * 0.60 * bare);
        }
        if (ueMask > 0.02 && uRegionCtrl.x > 1e-3) {
            float darkOrb = clamp((0.28 - luma) / 0.20, 0.0, 1.0);
            albedo = mix(albedo, max(albedo, vec3(0.36, 0.26, 0.21)), ueMask * darkOrb * uRegionCtrl.x * bare);
        }
        vec3 midMean = vec3(luma);
        albedo = mix(midMean, albedo, clamp(uSkinGradeA.w, 0.65, 1.45));
        if (abs(uSkinGradeA.x) > 0.008) {
            albedo = pow(max(albedo, vec3(1e-4)), vec3(1.0 + uSkinGradeA.x * 0.75));
        }
        albedo *= uSkinGradeB.x * (vec3(1.0) + vec3(0.16, -0.04, -0.06) * uSkinGradeA.y
                                   + vec3(0.06, 0.04, -0.10) * uSkinGradeA.z);
        if (abs(uSkinDetail.w - 1.0) > 0.02) {
            float dev = luma - 0.32;
            albedo *= 1.0 + dev * (uSkinDetail.w - 1.0) * 0.45 * (1.0 - lipMask);
        }
        albedo = mix(albedo, albedo * (0.5 + uBlushColor), blushMask * clamp(uRegionCtrl.y, 0.0, 1.0) * 0.55);
        albedo *= mix(vec3(1.0), vec3(1.0 + 0.18 * uRegionCtrl.z, 1.0 - 0.05 * uRegionCtrl.z, 1.0 - 0.08 * uRegionCtrl.z), noseMask);
        float oralPouch = (1.0 - smoothstep(0.35, 1.0, length((vTexCoord - vec2(0.500, 0.405)) / vec2(0.070, 0.055))))
                        * smoothstep(0.109, 0.100, vRelC.z)
                        * smoothstep(0.035, 0.024, abs(vRelC.x));
        albedo = mix(albedo, mix(albedo * 0.45 + uLipColor.rgb * 0.55, uLipColor.rgb, 0.45), lipMask * clamp(uLipColor.w, 0.0, 1.0) * (1.0 - oralPouch));
        albedo = mix(albedo, vec3(0.075, 0.024, 0.028), oralPouch * 0.86);
        if (earMask > 0.02) {
            float earL = dot(albedo, vec3(0.2126, 0.7152, 0.0722));
            vec3 normEar = mix(albedo, vec3(earL) * cheekChroma(), clamp(uEarCtrl.x * 2.0, 0.0, 1.0)) * vec3(1.03, 0.985, 0.97);
            normEar *= vec3(1.0 + 0.18 * uEarCtrl.y, 1.0 - 0.04 * uEarCtrl.y, 1.0 - 0.07 * uEarCtrl.y);
            albedo = mix(albedo, normEar, earMask);
        }
        albedo = clamp(albedo, vec3(0.0), vec3(1.5));

        if (uHasPoreNormal == 1 && uSkinDetail.x > 1e-3) {
            vec2 pUv = (earMask > 0.5) ? (vRelC.zy * (uSkinDetail.y * 2.4)) : (vTexCoord * uSkinDetail.y);
            vec4 pm = texture(uPoreNormalTex, pUv);
            poreSpecAO = mix(0.52, 1.0, pm.a);
            vec3 upRef = (abs(N.y) < 0.96) ? vec3(0.0, 1.0, 0.0) : vec3(0.0, 0.0, 1.0);
            vec3 T = normalize(cross(upRef, N));
            vec3 B = cross(N, T);
            float pStr = uSkinDetail.x * mix(1.0, 0.10, lipMask) * mix(1.0, 0.50, neckMask) * mix(1.0, 0.65, earMask) * (1.0 + 0.25 * tZone);
            vec3 tN = vec3((pm.xy * 2.0 - 1.0) * pStr, max(pm.z * 2.0 - 1.0, 0.25));
            N = normalize(T * tN.x + B * tN.y + N * tN.z);
        }
        if (lipMask > 0.05 && uLipSurface.y > 1e-3) {
            float rx = vRelC.x * (1.0 + 4.0 * abs(vRelC.y + 0.045));
            float sulc = (sin(rx * 2200.0) * 0.034 + sin(rx * 5200.0) * 0.014) * uLipSurface.y * lipMask;
            N = normalize(N + vec3(sulc, 0.0, 0.0));
        }
    }

    float lipWetZ = lipMask * (1.0 - smoothstep(0.008, 0.024, abs(vTexCoord.y - 0.402)));
    float baseR = mix(mix(0.545, 0.485, tZone), 0.515, earMask);
    baseR = mix(baseR, 0.580, neckMask) * (hdOn ? clamp(uSkinGradeB.z, 0.55, 1.6) : 1.0);
    float lipR = hdOn ? mix(clamp(uLipSurface.x * 0.94, 0.18, 0.78), mix(0.26, 0.14, uLipSurface.z), lipWetZ) : 0.360;
    float paintShine = clamp((paint - 0.25) * 1.333, 0.0, 1.0);
    float roughness = mix(clamp(mix(baseR, lipR, lipMask * 0.90), 0.14, 0.88), 0.24, paintShine * 0.85);
    float specScale = (hdOn ? uSkinDetail.z * 0.42 : 0.34) * mix(1.0, 1.12 + 0.40 * uLipSurface.z * (0.4 + 0.6 * lipWetZ), lipMask) * (1.0 + 1.8 * paintShine);
    float oilMix = hdOn ? mix(clamp(0.05 + 0.18 * (0.30 + uSkinGradeB.w) * max(tZone, 0.25), 0.03, 0.34), clamp(0.32 + 0.42 * uLipSurface.z * lipWetZ, 0.25, 0.75), lipMask) : 0.0;
    float maxFresnel = mix(0.20, mix(0.34, 0.48, lipWetZ), lipMask);
    float wrapSSS = mix(mix(0.32, 0.36, noseMask), 0.42, lipMask) * sssMul;
    float earCavAO = (hdOn && earMask > 0.02)
                   ? (1.0 - earMask * 0.16 * clamp(uEarCtrl.w, 0.0, 1.8) * clamp(0.45 - 0.55 * abs(dot(N, vec3(sign(vRelC.x), 0.0, 0.0))), 0.0, 1.0))
                   : 1.0;
    float bakedAO = mix(vAO, mix(0.32, 1.0, pow(clamp(vAO, 0.0, 1.0), 0.72)), earMask);
    float ao = ((uBakedAO == 1) ? mix(1.0, bakedAO, 0.85) : 1.0) * earCavAO;
    float thinTransMask = earMask * (0.36 * (hdOn ? uEarCtrl.z : 1.0)) * sssMul * mix(0.45, 1.0, ao);
    float vestDirect = 1.0;
    const float outAlpha = 1.0;
    poreSpecAO *= 1.0 - groove * 0.55;
#endif
#else
    vec3 albedo = uBaseColor;
    float roughness = clamp(uRoughness, 0.08, 0.96);
    float ao = clamp(uMaterialAO, 0.02, 1.0);
    float wrapSSS = uWrapSSS;
    float specScale = uSpecularStrength;
    float thinTransMask = 0.0;
    float oilMix = 0.0;
    float poreSpecAO = 1.0;
    float maxFresnel = 0.45;
    vec3 texSample = (uHasTexture == 1 && (uMaterialId == 1 || uMaterialId == 12)) ? texture(uAlbedoTex, vTexCoord).rgb : vec3(1.0);

    if (uMaterialId == 1) {
        if (uHasHeadNormal == 1) N = perturbByUvNormalMap(N, vRelC, vTexCoord, evalHeadDetailNormal(vTexCoord));
        if (uHasTexture == 1) albedo = mix(texSample, texSample * uBaseColor, 0.12);
        if (uCleanTempleBake != 2) {
            float templeBox = smoothstep(0.040, 0.052, abs(vRelC.x))
                            * smoothstep(-0.055, -0.042, vRelC.y) * (1.0 - smoothstep(0.020, 0.036, vRelC.y))
                            * smoothstep(0.015, 0.030, vRelC.z) * (1.0 - smoothstep(0.072, 0.088, vRelC.z));
            if (templeBox > 1e-3) {
                float lumaT = dot(albedo, vec3(0.2126, 0.7152, 0.0722));
                float darkSmudge = 1.0 - smoothstep(0.09, 0.22, lumaT);
                vec3 cleanTemple = max(albedo, (uCleanTempleBake == 1) ? vec3(0.49, 0.32, 0.24) : vec3(0.32, 0.20, 0.14));
                albedo = mix(albedo, cleanTemple, templeBox * darkSmudge * 0.90);
            }
        }
        vec2 dLip = (vTexCoord - vec2(0.50, 0.402)) * vec2(11.7647, 16.1290);
        float lipMask = 1.0 - smoothstep(0.4624, 1.21, dot(dLip, dLip));
        float earMask = (abs(vRelC.x) > 0.058 && vRelC.z < 0.022 && (vTexCoord.x < 0.27 || vTexCoord.x > 0.72)) ? earMaskUV(vTexCoord) : 0.0;
        float neckMask = smoothstep(-0.115, -0.160, vRelC.y);
        if (hdOn) {
            float luma = dot(albedo, vec3(0.2126, 0.7152, 0.0722));
            albedo = mix(vec3(luma), albedo, clamp(uSkinGradeA.w, 0.65, 1.45));
            albedo = pow(max(albedo, vec3(1e-4)), vec3(1.0 + uSkinGradeA.x * 0.75));
            albedo *= uSkinGradeB.x * (vec3(1.0) + vec3(0.16, -0.04, -0.06) * uSkinGradeA.y + vec3(0.06, 0.04, -0.10) * uSkinGradeA.z);
            albedo = mix(albedo, mix(albedo * 0.45 + uLipColor.rgb * 0.55, uLipColor.rgb, 0.45), lipMask * clamp(uLipColor.w, 0.0, 1.0));
            if (uHasPoreNormal == 1 && uSkinDetail.x > 1e-3) {
                vec4 pm = texture(uPoreNormalTex, vTexCoord * uSkinDetail.y);
                poreSpecAO = mix(0.52, 1.0, pm.a);
                vec3 upRef = (abs(N.y) < 0.96) ? vec3(0.0, 1.0, 0.0) : vec3(0.0, 0.0, 1.0);
                vec3 T = normalize(cross(upRef, N));
                vec3 B = cross(N, T);
                vec3 tN = vec3((pm.xy * 2.0 - 1.0) * uSkinDetail.x * (1.0 - 0.88 * lipMask), max(pm.z * 2.0 - 1.0, 0.25));
                N = normalize(T * tN.x + B * tN.y + N * tN.z);
            }
        }
        roughness = clamp(mix(mix(0.545, 0.555, earMask), 0.580, neckMask) * uSkinGradeB.z, 0.16, 0.88);
        roughness = mix(roughness, clamp(uLipSurface.x, 0.18, 0.78), lipMask * 0.90);
        specScale = (hdOn ? uSkinDetail.z * 0.46 : 0.34) * mix(1.0, 1.08, lipMask);
        oilMix = hdOn ? 0.12 : 0.0;
        maxFresnel = mix(0.20, 0.34, lipMask);
        wrapSSS = mix(0.32, 0.40, lipMask) * sssMul;
        thinTransMask = earMask * (0.36 * uEarCtrl.z) * sssMul;
        if (uBakedAO == 1) ao *= mix(1.0, vAO, 0.85);
    } else if (uMaterialId == 12) {
        if (uHasTexture == 1) {
            vec3 ts = texSample * uEarToneScale;
            albedo = mix(ts, ts * uBaseColor, 0.10);
        }
        if (hdOn) {
            float luma = dot(albedo, vec3(0.2126, 0.7152, 0.0722));
            albedo = pow(max(albedo, vec3(1e-4)), vec3(1.0 + uSkinGradeA.x * 0.75)) * uSkinGradeB.x;
            float ringFeather = 1.0 - smoothstep(0.062, 0.072, abs(vRelC.x));
            vec3 earTarget = mix(albedo, vec3(luma) * cheekChroma(), clamp(uEarCtrl.x * 2.0 + 0.35 * ringFeather, 0.0, 1.0));
            earTarget *= vec3(1.0 + 0.22 * uEarCtrl.y, 1.0 - 0.04 * uEarCtrl.y, 1.0 - 0.08 * uEarCtrl.y);
            albedo = clamp(earTarget, vec3(0.0), vec3(1.5));
            if (uHasPoreNormal == 1 && uSkinDetail.x > 1e-3) {
                vec4 pm = texture(uPoreNormalTex, vRelC.zy * (uSkinDetail.y * 2.5));
                poreSpecAO = mix(0.55, 1.0, pm.a);
                vec3 upRef = (abs(N.y) < 0.96) ? vec3(0.0, 1.0, 0.0) : vec3(0.0, 0.0, 1.0);
                vec3 T = normalize(cross(upRef, N));
                vec3 B = cross(N, T);
                vec3 tN = vec3((pm.xy * 2.0 - 1.0) * (uSkinDetail.x * 0.55), max(pm.z * 2.0 - 1.0, 0.25));
                N = normalize(T * tN.x + B * tN.y + N * tN.z);
            }
        }
        float pinnaOuter = smoothstep(0.068, 0.090, abs(vRelC.x));
        float cavNormal = clamp(0.45 - 0.55 * abs(dot(N, vec3(sign(vRelC.x), 0.0, 0.0))), 0.0, 1.0);
        ao *= 1.0 - 0.18 * clamp(uEarCtrl.w, 0.0, 1.8) * cavNormal * (1.0 - pinnaOuter * 0.45);
        roughness = clamp(0.540 * uSkinGradeB.z, 0.25, 0.88);
        specScale = (hdOn ? uSkinDetail.z * 0.27 : 0.33);
        maxFresnel = 0.21;
        wrapSSS = 0.31 * sssMul;
        thinTransMask = mix(0.22, 0.54, pinnaOuter) * uEarCtrl.z * sssMul;
    } else if (uMaterialId == 9) {
        albedo = vec3(0.020, 0.020, 0.024);
        roughness = 0.56; specScale = 0.32; wrapSSS = 0.0; maxFresnel = 0.30;
    } else if (uMaterialId == 10) {
        float cylCore = 1.0 - abs(vTexCoord.x - 0.5) * 2.0;
        albedo = vec3(0.018, 0.012, 0.010) * (0.75 + 0.35 * max(cylCore, 0.0)) / max(uLashDarkness, 0.3);
        roughness = 0.34; specScale = 0.34; wrapSSS = 0.0; maxFresnel = 0.35;
    } else if (uMaterialId == 2) {
        if (vTexCoord.y > 0.5) {
            float vd = vTexCoord.x;
            albedo = mix(mix(vec3(0.24, 0.12, 0.10), vec3(0.14, 0.055, 0.050), smoothstep(0.0, 0.55, vd)),
                         vec3(0.042, 0.016, 0.016), smoothstep(0.40, 0.82, vd));
            ao *= mix(0.82, 0.04, smoothstep(0.05, 0.72, vd));
        } else ao *= 0.28;
        roughness = 0.84; specScale = 0.12; wrapSSS = 0.08 * sssMul; maxFresnel = 0.18;
    } else if (uMaterialId == 3) {
        // High-speed physical teeth enamel in q0 + High Tiers!
        float sFrac = clamp(vTexCoord.y, 0.0, 1.0);
        vec3 colCerv = vec3(1.04, 0.98, 0.92);
        vec3 colBody = vec3(1.14, 1.18, 1.32);
        vec3 colInc = vec3(0.90, 0.96, 1.14);
        vec3 enamelGrad = (sFrac < 0.28) ? mix(colCerv, colBody, sFrac / 0.28)
                        : (sFrac < 0.78) ? mix(colBody, colBody * vec3(1.0, 1.01, 1.03), (sFrac - 0.28) / 0.50)
                                         : mix(colBody * vec3(1.0, 1.01, 1.03), colInc, (sFrac - 0.78) / 0.22);
        albedo *= enamelGrad * clamp(uLipSurface.w, 0.5, 1.6) * uTeethTint * mix(vec3(1.0), uPlaque.rgb, uPlaque.w * (1.0 - smoothstep(0.10, 0.30 + 0.45 * uPlaque.w, sFrac)));
        float cornerAO = mix(0.62, 1.0, smoothstep(0.028, 0.011, abs(vRelC.x)));
        float archDepth = smoothstep(0.012, 0.045, vLocalPos.z);
        albedo *= 1.18;
        float upperLipShadow = mix(0.84, 1.0, smoothstep(-0.042, -0.052, vRelC.y));
        ao *= cornerAO * upperLipShadow * mix(0.68, 1.0, smoothstep(0.0, 0.28, sFrac)) * mix(0.32, 1.0, archDepth);
        roughness = 0.14;
        oilMix = 0.48;
        specScale = 1.24 * clamp(uRegionCtrl.w, 0.2, 2.0);
        wrapSSS = 0.26 * sssMul;
        maxFresnel = 0.85;
        float perikym = sin(vLocalPos.y * 3400.0) * 0.014 + sin(vTexCoord.x * 115.0) * 0.016;
        N = normalize(N + vec3(perikym, 0.0, 0.0));
    } else if (uMaterialId == 4) {
        // Gingiva
        float st = sin(vLocalPos.x * 1900.0) * cos(vLocalPos.y * 1900.0);
        float margin = smoothstep(0.45, 1.0, clamp(vTexCoord.y, 0.0, 1.0));
        albedo *= uGumTint * mix(vec3(1.02, 0.86, 0.88), vec3(0.94, 0.72, 0.74), margin) * (0.96 + 0.04 * st)
                * vec3(1.0 + 0.18 * (uGumPinkness - 1.0), 1.0 - 0.12 * (uGumPinkness - 1.0), 1.0);
        float cornerAO = mix(0.42, 1.0, smoothstep(0.028, 0.012, abs(vRelC.x)));
        ao *= cornerAO * 0.82;
        roughness = 0.18;
        oilMix = 0.52;
        specScale = 1.15;
        wrapSSS = 0.54 * sssMul;
        maxFresnel = 0.85;
    } else if (uMaterialId == 5) {
        // Tongue: 3D papillary variation & moist sheen
        float sulcusAO = mix(0.76, 1.0, smoothstep(0.0, 0.007, abs(vLocalPos.x)));
        float centerMask = 1.0 - smoothstep(0.002, 0.011, abs(vLocalPos.x));
        float pap = sin(vLocalPos.x * 1200.0) * cos(vLocalPos.z * 1150.0);
        albedo *= mix(vec3(1.06, 0.78, 0.80), vec3(1.04, 0.90, 0.88), centerMask * 0.6) * (0.93 + 0.07 * pap);
        ao *= sulcusAO * 0.78;
        roughness = 0.42;
        oilMix = 0.38;
        specScale = 0.95;
        wrapSSS = 0.40 * sssMul;
        maxFresnel = 0.80;
        N = normalize(N + vec3(pap * 0.05, 0.0, pap * 0.04));
    } else if (uMaterialId == 6) {
        // Oral cavity & cheeks: warm moist dark mucosa
        albedo = vec3(0.11, 0.036, 0.042);
        ao *= mix(0.28, 0.72, smoothstep(0.035, 0.010, abs(vRelC.x))) * 0.55;
        roughness = 0.38;
        specScale = 0.35;
        wrapSSS = 0.18 * sssMul;
        maxFresnel = 0.45;
    }
    float vestDirect = (uMaterialId == 2) ? ((vTexCoord.y > 0.5) ? mix(0.84, 0.03, smoothstep(0.04, 0.58, vTexCoord.x)) : 0.36) : 1.0;
    float outAlpha = 1.0;
    if (uMaterialId == 10) {
        float edgeDist = abs(vTexCoord.x - 0.5) * 2.0;
        outAlpha = clamp((1.0 - smoothstep(0.30, 1.0, edgeDist)) * (1.0 - 0.84 * smoothstep(0.58, 1.0, vTexCoord.y)) * clamp(uLashDarkness, 0.25, 1.4), 0.0, 0.94);
    }
#endif

    float hairKeyShadow = 1.0;
    float hairSkinAO = 1.0;
#ifdef FAST_SKIN_ONLY
    if (uEnableHairCastShadow != 0 && vRelC.y > -0.145) {
#else
    if ((uMaterialId == 1 || uMaterialId == 12) && uEnableHairCastShadow != 0 && vRelC.y > -0.145) {
#endif
        if (all(greaterThanEqual(vHairUvw, vec3(0.0))) && all(lessThanEqual(vHairUvw, vec3(1.0)))) {
            vec4 hlv = texture(uHairLightVol, vHairUvw);
#ifdef FAST_SKIN_LEAN
            hairKeyShadow = mix(1.0, 0.62, clamp((0.90 - hlv.r) * 1.25, 0.0, 1.0));
            hairSkinAO = mix(0.86, 1.0, clamp((hlv.b - 0.05) * 1.25, 0.0, 1.0));
#else
            hairKeyShadow = mix(1.0, 0.62, smoothstep(0.10, 0.90, 1.0 - hlv.r));
            hairSkinAO = mix(0.86, 1.0, smoothstep(0.05, 0.85, hlv.b));
#endif
        }
    }

#ifdef FAST_SKIN_ONLY
    if (uHasHeadRoughSpec == 1) {
        // the scan's sheen pattern (oilier T-zone, matte cheeks, pore-level variation) modulates the tuned skin values;
        // baked maps are normalised to their face medians (roughness 0.51, specular 0.29) so the overall look is kept
        float rM = texture(uHeadRoughTex, vTexCoord).r, sM = texture(uHeadSpecTex, vTexCoord).r;
        roughness = clamp(roughness * clamp(rM / 0.51, 0.75, 1.25), 0.16, 0.88);
        specScale *= clamp(sM / 0.29, 0.6, 1.6);
    }
#endif
    float a = roughness * roughness;
    float a2 = a * a;
    float a2Oil = max(0.0020, a2 * 0.28);
    float r1 = roughness + 1.0;
    float kG = (r1 * r1) * 0.125;
    float NdotV = max(dot(N, V), 0.0);
    float F0 = 0.04 * specScale;

    vec3 Lk = uKeyDir;
    vec3 Lf = uFillDir;
    vec3 Lr = uRimDir;
    vec3 Lo = evalLightStudio(Lk, uKeyColor, N, V, albedo, a2, a2Oil, kG, NdotV, F0, wrapSSS, oilMix, poreSpecAO, maxFresnel)
            * (hairKeyShadow * vestDirect);
    vec3 diffTerm = albedo * INV_PI;
    vec3 sssTint = vec3(1.0, 0.35, 0.22) * (wrapSSS * 0.48);
    vec2 rawFR = vec2(dot(N, Lf), dot(N, Lr));
    vec2 wrapFR = clamp((rawFR + vec2(wrapSSS)) / (1.0 + wrapSSS), 0.0, 1.0);
    vec2 sssFR = max(vec2(0.0), wrapFR - max(rawFR, vec2(0.0)));
    float omV = 1.0 - NdotV;
    float sheen = F0 * 1.8 + omV * omV * omV * omV * 0.03 * specScale;
    Lo += ((diffTerm * wrapFR.x + sssTint * albedo * sssFR.x) * uFillColor
        + (diffTerm * wrapFR.y + sssTint * albedo * sssFR.y + vec3(sheen * max(rawFR.y, 0.0))) * uRimColor) * vestDirect;

    if (thinTransMask > 1e-4) {
        vec3 transTint = vec3(0.74, 0.31, 0.19) * albedo;
        vec3 Hk = normalize(Lk + N * 0.45);
        float vhK = clamp(dot(V, -Hk), 0.0, 1.0);
        Lo += transTint * uKeyColor * ((vhK * vhK * vhK * 0.55 + clamp(0.45 - dot(N, Lk) * 0.35, 0.0, 1.0) * 0.22) * thinTransMask * hairKeyShadow);
        Lo += transTint * uRimColor * (clamp(0.45 - dot(N, Lr) * 0.35, 0.0, 1.0) * 0.22 * thinTransMask);
    }

    float hemi = 0.5 * N.y + 0.5;
#ifdef FAST_SKIN_ONLY
    vec3 occ = ccSkinOcclusion(ao, albedo);
#else
    vec3 occ = (uMaterialId == 1 || uMaterialId == 12) ? ccSkinOcclusion(ao, albedo) : vec3(ao);
#endif
    vec3 ambient = mix(vec3(0.18, 0.16, 0.16), vec3(0.32, 0.34, 0.38), hemi) * albedo * uAmbientStrength * (occ * hairSkinAO);
#ifdef FAST_SKIN_ONLY
    if (hdOn && fVellusGain > 1e-3) {
        float vRm = omV * omV;
        float vMask = (1.0 - lipMask) * mix(1.0, 0.25, earMask) * mix(1.0, 0.55, neckMask);
        Lo += (uRimColor + uKeyColor * (0.45 * hairKeyShadow)) * (albedo * 0.7 + vec3(0.28, 0.25, 0.22))
            * (vRm * vRm * vMask * fVellusGain * 0.16);
    }
#endif
    vec3 color = ccToneMapFast(ambient + Lo * (occ * hairSkinAO));

    vec3 s1 = sqrt(clamp(color, 0.0, 1.0));
    FragColor = vec4(s1 * (1.135 - 0.135 * s1), outAlpha);
}
