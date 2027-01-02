#version 330 core
// ZD-ECN Biophysical Body Skin + Body Hair + Skin Micro-Details + Studio Activewear Shader (GL 3.3 Core)
// Combines Donner & Jensen spectral chromophore LUT, Penner sphere pre-integrated SSS LUT,
// rest-space triplanar Langer/pore micro-relief with LBS deformation gain & Toksvig GGX,
// veins/moles/freckles/scars, Kajiya-Kay vellus & terminal body hair, and rest-space studio apparel.
// BODY_FAST (interactive tier) = dominant-axis relief/pigment taps, SSS LUT on the key light only, one specular
// lobe on key + rim, no Kajiya-Kay sheen (HD 2000: 27.6 -> see docs/phase14_body_report.md).

in vec3 vPos;
in vec3 vNrm;
in vec3 vRestPos;
in vec3 vRestNrm;
in vec3 vR0;
in vec3 vR1;
in vec3 vR2;
in vec4 vAttr;       // x=AO, y=meanCurvature(1/mm), z=ln(bloodRatio), w=ln(melaninRatio)
in float vStretch;
in vec4 vRegionMask; // x=arm, y=leg, z=chestAbdomen, w=backShoulder
in vec3 vToCam;
in float vWeightViz;
uniform int uWeightViz;   // 1 = skin-weight heat map of the inspected joint
uniform int uClay;        // neutral clay (form review, CC-style)

out vec4 FragColor;

uniform sampler2D uSssLut;     // Penner sphere pre-integrated SSS LUT
uniform sampler2D uDetailTex;  // Voronoi Langer furrows + pores normal (xyz) + cavity (a)
uniform sampler2D uPigmentTex; // r=hemoglobin mottling, g=freckles/melanin, b=subdermal veins, a=moles
uniform sampler2D uChromLUT;   // Donner & Jensen spectral chromophore albedo LUT
uniform sampler2D uHairPatchTex; // ZD-ECN anatomical follicle strands (r), patch mask (g), LEADR var (b), tilt (a)

// Spectral & Material Controls
uniform float uBaseCh;
uniform float uChMin, uChLogSpan, uMelMin, uMelLogSpan;
uniform float uMaxCurv;
uniform float uDetailTileM;
uniform float uExposure;

uniform vec4 uSkinCtrlA;   // x: melaninShift, y: hemoglobinShift, z: suntan, w: syncToFaceStrength
uniform vec4 uSkinCtrlB;   // x: microReliefStrength, y: stretchWrinkleGain, z: roughnessScale, w: oiliness
uniform vec4 uSkinCtrlC;   // x: freckles, y: mottling, z: moles, w: veins
uniform vec4 uSkinCtrlD;   // x: scarsStretchMarks, y: muscleDef, z: sssStrength, w: euPheoTint
uniform vec3 uFaceSkinLinear;
uniform vec3 uBodyBaseLinear; // chromophore-LUT albedo at the base tone (unused since the seam calibration)
uniform vec2 uSeamChromo;     // body ln(blood ratio), ln(melanin ratio) at the FLAME neck seam
uniform sampler2D uPhotoDetail; // high-pass photo skin patch cut from the head atlas neck (ratio / 2)
uniform int uHasPhotoDetail;
uniform int uHasSeamCol;
uniform vec3 uSeamCol[12];    // atlas albedo of the FLAME neck's lowest ring per angle (linear)
uniform vec2 uSeamAxis;       // neck axis (x, z) in the SMPL rest frame
uniform float uPhotoTileM;    // physical size of the patch (m)
uniform float uPhotoDetailStrength;

// Body Hair Controls
uniform vec4 uBodyHairA;   // x: globalDensity, y: armHair, z: legHair, w: chestHair
uniform vec4 uBodyHairB;   // x: backHair, y: vellusSheen, z: hairMelanin, w: fiberCoarseness

// Studio Apparel Controls (mode: 0=Activewear, 1=Minimal Swimwear, 2=Bare Skin, 3=Shorts/trunks only)
uniform int uApparelMode;
uniform vec3 uApparelColor;

// Lighting (matched cleanly to face_pbr_fast)
uniform vec3 uKeyDir;
uniform vec3 uKeyColor;
uniform vec3 uFillDir;
uniform vec3 uFillColor;
uniform vec3 uRimDir;
uniform vec3 uRimColor;
uniform float uAmbientStrength;

const float PI = 3.14159265359;

#include "cc_lighting.glsl"
vec3 gLightShadowRGB = vec3(1.0);
float gLightShadowSpec = 1.0;
bool gSkinLut = false;
float gSkinCurvMm = 0.0;
vec3 gSoftN = vec3(0.0, 1.0, 0.0);
vec4 gSpread = vec4(0.0, 0.0, 0.0, -1.0);   // a >= 0: this light has been spread already (ccSkinScatter)
vec3 gFlatN = vec3(0.0, 1.0, 0.0);

const float INV_PI = 0.318309886;
vec3 evalLightStudio(vec3 L, vec3 lightColor, vec3 N, vec3 V, vec3 albedo,
                     float a2, float a2Oil, float kG, float NdotV, float F0,
                     float wrapSSS, float oilMix, float poreSpecAO, float maxFresnel) {   // verbatim from face_pbr_fast.frag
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
    float Dsum = (a2 / (d1 * d1)) * (1.0 - oilMix) + (a2Oil / (d2 * d2)) * oilMix;
    float spec = (Dsum * INV_PI * F * NdotL * poreSpecAO) / max(Gterm, 1e-6);
    vec3 diff = (1.0 - F) * (albedo * INV_PI) * wrappedDiffuse;
    vec3 sss = vec3(1.0, 0.35, 0.22) * (max(0.0, wrappedDiffuse - NdotL) * wrapSSS * 0.48) * albedo;
    if (uShadowOn == 0 && !gSkinLut) return (diff + vec3(spec) + sss) * lightColor;   // baseline expression
    if (gSkinLut) {   // physical skin: dual-normal pre-integrated diffusion matching face_pbr.frag
#ifdef BODY_FAST
        vec3 lit = ccSkinDiffuse(rawNdotL, gSkinCurvMm);
        diff = (1.0 - F) * (albedo * INV_PI) * lit;
#else
        vec3 sharp = ccSkinDiffuse(rawNdotL, gSkinCurvMm), soft = ccSkinDiffuse(dot(gSoftN, L), gSkinCurvMm);
        vec3 lit = mix(sharp, soft, vec3(0.72, 0.42, 0.28));
        diff = (1.0 - F) * (albedo * INV_PI) * lit;
#endif
#ifdef SKIN_SPREAD
        if (gSpread.a >= 0.0) return ((1.0 - F) * (albedo * INV_PI) * gSpread.rgb * ccSkinRelief(lit, dot(gFlatN, L), gSkinCurvMm) + vec3(spec) * gSpread.a) * lightColor;
#endif
        sss = vec3(0.0);
    }
    return ((diff + sss) * gLightShadowRGB + vec3(spec) * gLightShadowSpec) * lightColor;
}

vec3 ACESFilm(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

float D_GGX(float ndh, float a2) {
    float d = ndh * ndh * (a2 - 1.0) + 1.0;
    return a2 / max(PI * d * d, 1e-6);
}

float V_SmithJoint(float ndv, float ndl, float a2) {
    float gv = ndl * sqrt(ndv * ndv * (1.0 - a2) + a2);
    float gl = ndv * sqrt(ndl * ndl * (1.0 - a2) + a2);
    return 0.5 / max(gv + gl, 1e-5);
}

vec4 triplanar(sampler2D t, vec3 p, vec3 w, float scale) {
    return texture(t, p.zy * scale) * w.x
         + texture(t, p.xz * scale) * w.y
         + texture(t, p.xy * scale) * w.z;
}

// Zero-mean 3D smooth value noise in resting body space (breaks periodic tiling & drives micro-roughness breakup)
float bHash3(vec3 p) {
    p = fract(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return fract((p.x + p.y) * p.z);
}
float bNoise3(vec3 p) {
    vec3 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = bHash3(i), n100 = bHash3(i + vec3(1, 0, 0));
    float n010 = bHash3(i + vec3(0, 1, 0)), n110 = bHash3(i + vec3(1, 1, 0));
    float n001 = bHash3(i + vec3(0, 0, 1)), n101 = bHash3(i + vec3(1, 0, 1));
    float n011 = bHash3(i + vec3(0, 1, 1)), n111 = bHash3(i + vec3(1, 1, 1));
    return mix(mix(mix(n000, n100, f.x), mix(n010, n110, f.x), f.y),
               mix(mix(n001, n101, f.x), mix(n011, n111, f.x), f.y), f.z) * 2.0 - 1.0;
}
vec2 bRot2(vec2 p, float cs, float sn) {
    return vec2(p.x * cs - p.y * sn, p.x * sn + p.y * cs);
}
vec3 ccSkinOcclusion(float ao, vec3 albedo) {
    float o = pow(clamp(ao, 0.0, 1.0), 1.7);
    return vec3(o) / (vec3(1.0) - (1.0 - o) * clamp(albedo, 0.0, 0.85));
}

// garments are laid out relative to the shaped rest skeleton (uniforms below), so they follow height and
// proportion changes; no repeating weave pattern (it read as a checkerboard at body scale).
uniform vec4 uGarmentJ0;   // x: neck joint y, y: spine3 y, z: pelvis y, w: knee y
uniform vec4 uGarmentJ1;   // x: shoulder joint |x|, y: shoulder joint y, z: hip joint y, w: spine1 y
uniform vec4 uLegAnat0;    // x: knee |x|, y: knee y, z: knee z, w: ankle y
uniform vec4 uLegAnat1;    // x: ankle |x|, y: ankle z, z: hip |x|, w: hip y

float band(float x, float lo, float hi, float soft) {
    return smoothstep(lo - soft, lo + soft, x) * (1.0 - smoothstep(hi - soft, hi + soft, x));
}

void evalStudioApparel(vec3 rp, out float mask, out vec3 clothColor, out float clothRough) {
    mask = 0.0;
    clothColor = uApparelColor;
    clothRough = 0.80;
    if (uApparelMode == 2) return;

    float ay = rp.y;
    float ax = abs(rp.x);
    float neckY = uGarmentJ0.x, sp3Y = uGarmentJ0.y, pelY = uGarmentJ0.z, kneeY = uGarmentJ0.w;
    float shX = uGarmentJ1.x, shY = uGarmentJ1.y, hipY = uGarmentJ1.z;
    float armpitY = shY - 0.065;
    const float sw = 0.004;    // edge softness (m)
    if (uApparelMode == 0 || uApparelMode == 3) {
        // fitted tank: smooth U neckline (lower in front), armholes tapering into 4-5 cm shoulder straps
        float torsoW = (ay < armpitY) ? 0.26 : mix(0.150, 0.152, smoothstep(armpitY, shY + 0.03, ay));
        float holeW = 0.114;   // straps start outside the FLAME neck flare (|x| <= 0.107 m) so its seam never crosses fabric
        float u = clamp(ax / holeW, 0.0, 1.0);
        float u4 = u * u * u * u;
        float holeBottom = (rp.z > 0.0) ? (neckY - 0.135 + 0.11 * u4) : (neckY - 0.075 + 0.05 * u4);
        float inHole = (1.0 - smoothstep(holeW - sw, holeW + sw, ax)) * smoothstep(holeBottom - sw, holeBottom + sw, ay);
        float top = band(ay, pelY + 0.035, neckY + 0.06, sw) * (1.0 - smoothstep(torsoW - sw, torsoW + sw, ax)) * (1.0 - inHole);
        // bike shorts: waistband just above the pelvis joint down to mid-thigh
        float legY = mix(hipY, kneeY, 0.48);
        float shorts = band(ay, legY, pelY + 0.06, sw) * (1.0 - smoothstep(0.26, 0.27, ax));
        if (uApparelMode == 3) top = 0.0;
        mask = clamp(max(top, shorts), 0.0, 1.0);
        float isShorts = step(top, shorts - 0.01) + step(ay, pelY + 0.035);
        clothColor = mix(uApparelColor, uApparelColor * 0.55, clamp(isShorts, 0.0, 1.0));
        // stitched hems and waistband (slightly darker, smoother)
        float hem = max(max(band(ay, pelY + 0.035, pelY + 0.048, 0.002), band(ay, legY, legY + 0.012, 0.002)),
                        band(ay, pelY + 0.045, pelY + 0.06, 0.002) * isShorts);
        clothColor *= 1.0 - 0.18 * hem;
        clothRough = mix(0.82, 0.62, hem);
    } else if (uApparelMode == 1) {
        // bandeau + high-cut brief
        float chestY = sp3Y + 0.25 * (neckY - sp3Y);
        float topBand = band(ay, chestY - 0.065, chestY + 0.035, sw) * (1.0 - smoothstep(0.155 - sw, 0.155 + sw, ax))
                      * step(ax, shX * 0.95) ;
        float hipCurve = pelY + 0.015 - 0.02 * smoothstep(0.04, 0.17, ax);
        float lowCurve = pelY - 0.145 + 0.105 * smoothstep(0.035, 0.17, ax);
        float brief = band(ay, lowCurve, hipCurve, sw) * (1.0 - smoothstep(0.19, 0.20, ax));
        mask = clamp(max(topBand, brief), 0.0, 1.0);
        clothRough = 0.58;
    }
}

// ---- hands and feet: worked out per pixel from the finger bones in the rest pose, so it stays sharp on the coarse mesh ----
uniform vec4 uDigit[80];        // 4 limbs x 5 digits x (knuckle, middle joint, end joint, tip); w = how tight the cord is
uniform vec4 uLimbLook[4];      // joint creases, joint colour, cords, veins
uniform vec4 uLimbSheen;
uniform vec4 uNail[40];         // 20 x (middle of the root, half width), (direction, length); half width 0 = none
uniform vec2 uLimbGate;         // hands lie beyond this |x|, feet below this y (rest pose)

float lhash(vec2 p) { p = fract(p * vec2(123.34, 456.21)); p += dot(p, p + 45.32); return fract(p.x * p.y); }
float lnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(lhash(i), lhash(i + vec2(1, 0)), f.x), mix(lhash(i + vec2(0, 1)), lhash(i + vec2(1, 1)), f.x), f.y);
}
void limbDetail(vec3 p, vec3 Nr, inout vec3 bump, inout vec3 albedo, inout float rough,
                inout float limbSpecAO, out float limbDistalMask, out float palmBlush) {
    limbDistalMask = 0.0;
    palmBlush = 0.0;
    bool hand = abs(p.x) > uLimbGate.x, foot = p.y < uLimbGate.y;
    if (!hand && !foot) return;
    float edgeFade = foot ? smoothstep(uLimbGate.y, uLimbGate.y - 0.025, p.y)
                          : smoothstep(uLimbGate.x, uLimbGate.x + 0.020, abs(p.x));
    int l = (foot ? 2 : 0) + (p.x < 0.0 ? 1 : 0);
    vec4 look = l == 0 ? uLimbLook[0] : l == 1 ? uLimbLook[1] : l == 2 ? uLimbLook[2] : uLimbLook[3];
    float sheen = l == 0 ? uLimbSheen.x : l == 1 ? uLimbSheen.y : 0.0;
    float size = foot ? 0.52 : 1.0, best = 1e9, second = 1e9;
    int b = 0;
    float cord = 0.0;
    vec3 cordN = vec3(0.0);
    for (int d = 0; d < 5; ++d) {   // the digit whose line is nearest
        vec3 a = uDigit[(l * 5 + d) * 4].xyz, e = uDigit[(l * 5 + d) * 4 + 3].xyz, ax = normalize(e - a), r = p - a;
        float t = dot(r, ax);
        if (d > 0 && abs(t + 0.02) < 0.09) {       // its cord: a soft ridge that fades towards the wrist or ankle
            vec3 sd = normalize(cross(ax, vec3(0, 1, 0)));
            float x = dot(r, sd) / (foot ? 0.0030 : 0.0026);
            float g = exp(-x * x) * uDigit[(l * 5 + d) * 4].w * smoothstep(0.014, -0.006, t) * smoothstep(foot ? -0.105 : -0.075, -0.022, t);
            cord += g;
            cordN += sd * (2.0 * x * g);
        }
        r -= ax * clamp(t, -0.075, 0.13);
        float q = length(r.xz) + 0.25 * abs(r.y);
        if (q < best) { second = best; best = q; b = d; } else second = min(second, q);
    }
    int o = (l * 5 + b) * 4;
    vec3 q0 = uDigit[o].xyz, q1 = uDigit[o + 1].xyz, q2 = uDigit[o + 2].xyz, q3 = uDigit[o + 3].xyz;
    float back = smoothstep(0.05, 0.6, Nr.y), t0 = dot(p - q0, normalize(q1 - q0));
    bool onDigit = t0 > (foot ? 0.002 : 0.012);
    vec3 ax = normalize(q3 - q0), side = normalize(cross(ax, vec3(0, 1, 0)));
    float lat = dot(p - q0, side);
    float dLen = max(length(q3 - q0), 1e-4);
    float alongDigit = clamp(dot(p - q0, ax) / dLen, 0.0, 1.0);
    // Smooth seam-free blend across Voronoi digit boundaries so zero straight lines appear across the dorsal hand
    float seamW = smoothstep(0.0, foot ? 0.008 : 0.016, second - best);
    float dStart = (!foot && b == 0) ? 0.036 : (foot ? 0.002 : 0.012);
    float digitZone = smoothstep(dStart, dStart + (foot ? 0.016 : 0.022), t0);
    limbDistalMask = smoothstep(0.06, 0.42, alongDigit) * digitZone * seamW * (foot ? 0.88 : 1.0) * edgeFade;
    // Warm capillary blush on fingertips, toe tips, heel/ball margins, and palmar pads
    float tipFlush = smoothstep(0.60, 1.0, alongDigit) * digitZone * seamW;
    float palmMask = 1.0 - back;
    float footPad = foot ? clamp((1.0 - smoothstep(0.15, 0.65, Nr.y)) * smoothstep(-0.095, -0.025, t0) * 0.40, 0.0, 0.42) : 0.0;
    float handPalm = (!foot) ? palmMask * smoothstep(0.30, 0.78, -Nr.y) * smoothstep(0.018, -0.048, t0) * 0.42 : 0.0;
    palmBlush = clamp((tipFlush * 0.72 + (foot ? footPad : handPalm)) * edgeFade, 0.0, 1.0);
    albedo *= mix(vec3(1.0), vec3(1.05, 0.84, 0.81), palmBlush * 0.70);
    // Inter-digital web contact AO strictly inside the cleft between adjacent free fingers/toes
    if (foot || b > 0) {
        float webGap = smoothstep(foot ? 0.0052 : 0.0040, foot ? 0.0010 : 0.0008, second - best);
        float webRegion = smoothstep(foot ? -0.004 : 0.006, foot ? 0.012 : 0.022, t0) * (1.0 - smoothstep(0.24, 0.48, alongDigit));
        float webAO = 1.0 - webGap * webRegion * (foot ? 0.34 : 0.22) * edgeFade;
        albedo *= webAO;
        limbSpecAO *= webAO;
    }
    // Palmar/plantar skin is slightly smoother and more hydrated than dorsal skin
    if (!foot) rough *= mix(1.0, 0.86, palmMask * smoothstep(0.35, 0.85, -Nr.y) * smoothstep(0.030, -0.050, t0) * edgeFade);
    // creases and colour over the two finger/toe joints (dorsal & palmar)
    for (int j = 0; j < 2; ++j) {
        vec3 q = j == 0 ? q1 : q2, dir = normalize(j == 0 ? q2 - q0 : q3 - q1);
        float s = dot(p - q, dir) / size, w = dot(p - q, side) / size;
        if (!onDigit || abs(s) > 0.016) continue;
        float amp = (j == 0 ? 1.0 : 0.72) * (foot ? 1.20 : 1.05) * edgeFade, wob = 0.0007 * (lnoise(vec2(w * 700.0, float(b * 7 + j))) - 0.5);
        float c = 0.0, dc = 0.0;
        for (int k = -1; k <= 1; ++k) {      // three bowed dorsal folds
            float x = (s + wob - float(k) * 0.0021 - float(k) * 22.0 * w * w) / 0.00055, g = exp(-x * x) * (k == 0 ? 1.0 : 0.70);
            c += g; dc += -2.0 * x * g;
        }
        float fold = amp * look.x * back * exp(-w * w / 0.000032);
        // Crisp palmar flexion creases (two close lines on the underside)
        float px1 = (s + wob - 0.0009) / 0.00048, px2 = (s + wob + 0.0011) / 0.00052;
        float pc = exp(-px1 * px1) + 0.68 * exp(-px2 * px2);
        float pdc = -2.0 * px1 * exp(-px1 * px1) - 1.36 * px2 * exp(-px2 * px2);
        float under = amp * look.x * palmMask * exp(-w * w / 0.000036);
        float creaseAmt = clamp(0.32 * fold * c + 0.28 * under * pc, 0.0, 0.58);
        albedo *= 1.0 - creaseAmt;
        bump -= dir * (0.42 * fold * dc + 0.32 * under * pdc);
        limbSpecAO *= 1.0 - clamp(creaseAmt * 1.18, 0.0, 0.58);
        float k2 = exp(-(s * s) / 0.000048) * back * amp;
        albedo *= mix(vec3(1.0), vec3(0.90, 0.67, 0.64), min(1.4 * look.y, 1.0) * k2);
        rough = rough * (1.0 - 0.36 * sheen * k2) + 0.14 * creaseAmt;
    }
    if (!foot && b > 0) {                    // knuckles at the back of the hand
        float k0 = exp(-(t0 * t0 + lat * lat) / 0.000080) * back * edgeFade;
        albedo *= mix(vec3(1.0), vec3(0.90, 0.68, 0.65), min(1.5 * look.y, 1.0) * k0);
        rough *= 1.0 - 0.32 * sheen * k0;
    }
    float purePalm = (!foot) ? smoothstep(0.35, 0.85, -Nr.y) * edgeFade : 0.0;
    if (purePalm > 0.02 && t0 < 0.004 && t0 > -0.088) {
        // Major palm flexion arch lines + subtle wrist flexion creases (strictly palmar side); the arch lines are 1-1.5 mm
        // soft folds (0.5 mm read as scratches)
        float uP = t0, vP = dot(p - uDigit[(l * 5 + 2) * 4].xyz, side);
        float heart = exp(-pow((uP + 0.018 + 0.18 * vP * vP * 8.0) / 0.0014, 2.0));
        float head  = exp(-pow((uP + 0.036 - 0.10 * vP) / 0.0015, 2.0));
        float life  = exp(-pow((vP - 0.016 + 0.35 * (uP + 0.03)) / 0.0016, 2.0));
        float wrist1 = exp(-pow((uP + 0.072) / 0.00095, 2.0));
        float wrist2 = exp(-pow((uP + 0.079) / 0.00095, 2.0));
        float pCrease = clamp(((heart + head * 0.88 + life * 0.74) * smoothstep(-0.068, -0.050, t0)
                             + (wrist1 * 0.34 + wrist2 * 0.24) * smoothstep(-0.088, -0.076, t0) * smoothstep(-0.062, -0.070, t0))
                             * purePalm * look.x * seamW, 0.0, 1.0);
        albedo *= 1.0 - 0.24 * pCrease;
        bump -= ax * (pCrease * 0.20);
        limbSpecAO *= 1.0 - 0.46 * pCrease;
    }
    if (back > 0.01 && t0 < 0.030) {         // cords and veins on the back of the hand and foot, laid out for the whole limb: no finger zones
        cordN *= back * edgeFade;
        bump += cordN * (foot ? 0.20 : 0.17);
        albedo *= 1.0 + 0.035 * cord * back * edgeFade;
        vec3 mid = uDigit[(l * 5 + 2) * 4].xyz, mx = normalize(uDigit[(l * 5 + 2) * 4 + 3].xyz - mid), r = p - mid;
        float mt = dot(r, mx), reach = foot ? 0.115 : 0.085;
        vec2 vq = vec2(mt, dot(r, normalize(cross(mx, vec3(0, 1, 0))))) * (foot ? 52.0 : 62.0);
        float n = lnoise(vq * vec2(0.20, 1.0) + 1.3 * lnoise(vq * vec2(0.4, 0.3) + 9.0) + float(l) * 17.0) - 0.5;
        float vein = (1.0 - smoothstep(0.0, 0.085, abs(n))) * look.w * back * edgeFade * smoothstep(0.012, -0.012, mt) * smoothstep(-reach, -0.4 * reach, mt);
        albedo *= mix(vec3(1.0), vec3(0.66, 0.82, 0.90), 0.75 * vein);
    }
    // the skin round the nail: a soft wall at the sides and the root, a thin shadowed groove against the plate
    vec4 nc = uNail[(l * 5 + b) * 2], na = uNail[(l * 5 + b) * 2 + 1];
    if (nc.w > 0.0 && back > 0.01) {
        vec3 r = p - nc.xyz, ns = normalize(cross(na.xyz, vec3(0, 1, 0)));
        vec2 q = vec2(dot(r, ns), min(dot(r, na.xyz) - nc.w, 0.0));
        float len = max(length(q), 1e-5), d = (len - nc.w) * 1000.0 / size, reachN = step(dot(r, na.xyz), na.w + 0.001) * smoothstep(0.02, 0.2, back);   // mm outside the plate
        float wall = exp(-pow((d - 0.9) / 0.65, 2.0)) * reachN, groove = exp(-pow((d + 0.05) / 0.32, 2.0)) * reachN;
        bump += (ns * q.x + na.xyz * q.y) / len * (0.24 * (d - 0.9) / 0.65 * wall);
        albedo *= mix(vec3(1.0), vec3(0.97, 0.86, 0.84), 0.5 * wall) * (1.0 - 0.38 * groove);
        limbSpecAO *= 1.0 - 0.7 * groove;
        rough *= 1.0 - 0.12 * wall;
    }
}

#ifndef BODY_FAST
// Anatomical landmark relief (patella/knee, popliteal crease, tibial crest, gastrocnemius,
// ankle malleoli, Achilles tendon, clavicle & sternum) anchored to shaped SMPL joints.
void bodyAnatDetail(vec3 p, vec3 Nr, inout vec3 bump, inout vec3 albedo, inout float rough,
                    inout float specAO, out float bonyMask) {
    bonyMask = 0.0;
    float s = p.x >= 0.0 ? 1.0 : -1.0;
    float musc = clamp(uSkinCtrlD.y, 0.0, 1.5);
    float kneeX = uLegAnat0.x, kneeY = uLegAnat0.y, kneeZ = uLegAnat0.z, ankleY = uLegAnat0.w;
    float ankleX = uLegAnat1.x, ankleZ = uLegAnat1.y, hipX = uLegAnat1.z, hipY = uLegAnat1.w;
    float shinLen = max(kneeY - ankleY, 0.12);
    float thighLen = max(hipY - kneeY, 0.12);
    float legGate = smoothstep(0.025, 0.050, abs(p.x)) * (1.0 - smoothstep(hipY + 0.08, hipY + 0.16, p.y));

    if (legGate > 0.005) {
        float lx = p.x - s * mix(ankleX, hipX, clamp((p.y - ankleY) / max(hipY - ankleY, 0.2), 0.0, 1.0));
        float lz = p.z - mix(ankleZ, kneeZ, clamp((p.y - ankleY) / shinLen, 0.0, 1.0));

        // 1. Patella (kneecap), flanking hollows, horizontal knee creases & popliteal fold
        float ky = p.y - kneeY;
        float kFront = smoothstep(0.12, 0.62, Nr.z);
        float kdx = (p.x - s * kneeX) / 0.032, kdy = (ky - 0.006) / 0.038;
        float patella = exp(-(kdx * kdx + kdy * kdy)) * kFront * legGate;
        float kHalo = exp(-((kdx * kdx) / 2.2 + pow((ky - 0.004) / 0.068, 2.0))) * kFront * legGate;
        float kFlank = kHalo * smoothstep(0.55, 1.35, abs(kdx)) * (1.0 - smoothstep(1.35, 2.2, abs(kdx)));
        float kCrease = (exp(-pow((ky - 0.018) / 0.0038, 2.0)) * 0.65
                       + exp(-pow((ky + 0.010) / 0.0042, 2.0)) * 0.55) * exp(-kdx * kdx * 1.4) * kFront * legGate;
        bump.x -= (-2.0 * kdx / 0.032) * patella * 0.0042;
        bump.y -= (-2.0 * kdy / 0.038) * patella * 0.0036;
        albedo *= mix(vec3(1.0), vec3(1.06, 0.91, 0.89), patella * 0.38);
        albedo *= 1.0 - 0.075 * kFlank - 0.07 * kCrease;
        specAO *= 1.0 - 0.16 * kFlank - 0.22 * kCrease;
        rough = rough * (1.0 - 0.12 * patella) + 0.06 * kCrease;
        bonyMask = max(bonyMask, patella * 0.92);

        float kBack = smoothstep(-0.25, -0.72, Nr.z);
        float pop = exp(-pow(ky / 0.011, 2.0)) * exp(-pow((p.x - s * kneeX) / 0.052, 2.0)) * kBack * legGate;
        bump.y -= (ky / 0.011) * pop * 0.0038;
        albedo *= mix(vec3(1.0), vec3(0.92, 0.82, 0.80), pop * 0.32);
        specAO *= 1.0 - 0.36 * pop;
        rough += 0.08 * pop;

        // 2. Anterior tibial crest (shinbone) & posterior gastrocnemius calf contour
        float tShin = (p.y - ankleY) / shinLen;
        float shinBand = smoothstep(0.06, 0.20, tShin) * (1.0 - smoothstep(0.84, 0.96, tShin)) * legGate;
        if (shinBand > 0.005) {
            float sx = (lx + s * 0.007) / 0.013;
            float shinCrest = exp(-sx * sx) * smoothstep(0.22, 0.72, Nr.z) * shinBand;
            bump.x -= (-2.0 * sx / 0.013) * shinCrest * 0.0018;
            albedo *= mix(vec3(1.0), vec3(1.03, 1.01, 0.98), shinCrest * 0.18);
            bonyMask = max(bonyMask, shinCrest * 0.65);

            float calfZone = smoothstep(0.32, 0.56, tShin) * (1.0 - smoothstep(0.82, 0.96, tShin)) * smoothstep(-0.22, -0.72, Nr.z) * legGate;
            float cx = lx / 0.014;
            float calfGroove = exp(-cx * cx) * calfZone * (0.45 + 0.55 * musc);
            float calfBelly = exp(-pow((abs(lx) - 0.026) / 0.022, 2.0)) * calfZone * (0.4 + 0.6 * musc);
            albedo *= (1.0 - 0.065 * calfGroove) * (1.0 + 0.025 * calfBelly);
            specAO *= 1.0 - 0.18 * calfGroove;
            bump.x -= (2.0 * cx / 0.014) * calfGroove * 0.0016;
        }

        // 3. Ankle malleoli (medial higher +9mm, lateral lower -4mm), retro-malleolar hollows & Achilles tendon
        float ay = p.y - ankleY;
        float ankleBand = exp(-pow(ay / 0.065, 2.0)) * legGate;
        if (ankleBand > 0.005) {
            float mLat = smoothstep(0.15, 0.68, s * Nr.x);
            float mMed = smoothstep(0.15, 0.68, -s * Nr.x);
            float dyMed = (ay - 0.009) / 0.017, dzMed = (lz + 0.006) / 0.019;
            float dyLat = (ay + 0.004) / 0.016, dzLat = (lz + 0.012) / 0.018;
            float domeMed = exp(-(dyMed * dyMed + dzMed * dzMed)) * mMed * legGate;
            float domeLat = exp(-(dyLat * dyLat + dzLat * dzLat)) * mLat * legGate;
            float mal = clamp(domeMed + domeLat, 0.0, 1.0);
            bump.z -= (-2.0 * dzMed / 0.019 * domeMed - 2.0 * dzLat / 0.018 * domeLat) * 0.0030;
            bump.y -= (-2.0 * dyMed / 0.017 * domeMed - 2.0 * dyLat / 0.016 * domeLat) * 0.0024;
            albedo *= mix(vec3(1.0), vec3(1.05, 0.94, 0.92), mal * 0.30);
            bonyMask = max(bonyMask, mal * 0.85);

            float achBack = smoothstep(-0.32, -0.78, Nr.z);
            float achBand = smoothstep(-0.02, 0.015, ay) * (1.0 - smoothstep(0.095, 0.145, ay)) * achBack * legGate;
            float axA = lx / 0.0085;
            float achCord = exp(-axA * axA) * achBand;
            float achHollow = exp(-pow((abs(lx) - 0.020) / 0.012, 2.0)) * achBand;
            bump.x -= (-2.0 * axA / 0.0085) * achCord * 0.0024;
            albedo *= (1.0 + 0.045 * achCord) * (1.0 - 0.11 * achHollow);
            specAO *= 1.0 - 0.28 * achHollow;
            bonyMask = max(bonyMask, achCord * 0.45);
        }

        // 4. Subtle thigh quadriceps / IT-band & warm inner-thigh capillary tint
        float tThigh = (p.y - kneeY) / thighLen;
        float thighBand = smoothstep(0.10, 0.28, tThigh) * (1.0 - smoothstep(0.82, 0.98, tThigh)) * legGate;
        if (thighBand > 0.005) {
            float innerT = smoothstep(0.25, 0.78, -s * Nr.x) * thighBand;
            albedo *= mix(vec3(1.0), vec3(1.04, 0.94, 0.93), innerT * 0.32);
            float quadGroove = exp(-pow((abs(lx) - 0.046) / 0.018, 2.0)) * smoothstep(0.15, 0.65, Nr.z) * thighBand * (0.35 + 0.65 * musc);
            albedo *= 1.0 - 0.040 * quadGroove;
            specAO *= 1.0 - 0.10 * quadGroove;
        }
    }

    // 5. Clavicle ridge, supra/infra-clavicular hollows & central sternum/linea alba
    float shY = uGarmentJ1.y, neckY = uGarmentJ0.x;
    float frontTorso = smoothstep(0.18, 0.68, Nr.z);
    if (frontTorso > 0.01) {
        float clavY = mix(shY, neckY, 0.42) - 0.015 + 0.012 * smoothstep(0.03, 0.13, abs(p.x));
        float clavSpan = smoothstep(0.018, 0.040, abs(p.x)) * (1.0 - smoothstep(0.12, 0.17, abs(p.x)));
        float cd = (p.y - clavY) / 0.012;
        float clavRidge = exp(-cd * cd) * clavSpan * frontTorso;
        float clavHollow = (exp(-pow((p.y - clavY - 0.022) / 0.014, 2.0)) * 0.85
                          + exp(-pow((p.y - clavY + 0.020) / 0.013, 2.0)) * 0.55) * clavSpan * frontTorso;
        bump.y -= (-2.0 * cd / 0.012) * clavRidge * 0.0022;
        albedo *= mix(vec3(1.0), vec3(1.04, 0.96, 0.94), clavRidge * 0.25);
        albedo *= 1.0 - 0.065 * clavHollow;
        specAO *= 1.0 - 0.18 * clavHollow;
        bonyMask = max(bonyMask, clavRidge * 0.72);

        float sternumBand = smoothstep(uGarmentJ0.z + 0.04, uGarmentJ1.w + 0.06, p.y) * (1.0 - smoothstep(neckY - 0.08, neckY - 0.03, p.y));
        float midGroove = exp(-pow(p.x / 0.016, 2.0)) * sternumBand * frontTorso * (0.4 + 0.6 * musc);
        albedo *= 1.0 - 0.042 * midGroove;
        specAO *= 1.0 - 0.12 * midGroove;
    }
}
#endif

void main() {
    vec3 N = normalize(vNrm);
    if (!gl_FrontFacing) N = -N;
    vec3 Nr = normalize(vRestNrm);
    vec3 V = normalize(vToCam);

    float ao = clamp(vAttr.x, 0.08, 1.0);
    float curv = clamp(vAttr.y / max(uMaxCurv, 1e-4), 0.0, 1.0);
    vec3 w = pow(abs(Nr), vec3(4.0));
    w /= max(w.x + w.y + w.z, 1e-5);

    // 1. Rest-space multi-scale triplanar micro-relief (Langer's furrows + pores + meso grain) transported by LBS rotation
    vec3 Nd = N;
    float cavity = 0.0;
    float toks = 0.0;
    float sc = 1.0 / max(uDetailTileM, 0.01);
#ifdef BODY_FAST
    vec4 sx = (w.x > w.y && w.x > w.z) ? texture(uDetailTex, vRestPos.zy * sc)
            : ((w.y > w.z) ? texture(uDetailTex, vRestPos.xz * sc) : texture(uDetailTex, vRestPos.xy * sc));
    vec4 sy = sx, sz = sx;
#else
    vec2 dJit = vec2(bNoise3(vRestPos * 9.0), bNoise3(vRestPos * 9.0 + 4.7)) * 0.08;
    vec4 sx = texture(uDetailTex, vRestPos.zy * sc + dJit);
    vec4 sy = texture(uDetailTex, vRestPos.xz * sc + dJit);
    vec4 sz = texture(uDetailTex, vRestPos.xy * sc + dJit);
    // Medium-scale rotated skin grain (~88 mm tile) keeps torso, thighs, shins, calves & arms tactile at 1-2.5 m
    float scM = sc * 0.27;
    vec4 mx = texture(uDetailTex, bRot2(vRestPos.zy * scM, 0.7986, 0.6018) + vec2(0.19, 0.43));
    vec4 my = texture(uDetailTex, bRot2(vRestPos.xz * scM, 0.7986, 0.6018) + vec2(0.19, 0.43));
    vec4 mz = texture(uDetailTex, bRot2(vRestPos.xy * scM, 0.7986, 0.6018) + vec2(0.19, 0.43));
#endif
    vec3 tx = sx.xyz * 2.0 - 1.0;
    vec3 ty = sy.xyz * 2.0 - 1.0;
    vec3 tz = sz.xyz * 2.0 - 1.0;
    float lenAvg = length(tx) * w.x + length(ty) * w.y + length(tz) * w.z;
    toks = clamp((1.0 - lenAvg) / max(lenAvg, 1e-3), 0.0, 1.0);

    // Areal deformation coupling: compressed skin deepens micro-wrinkles & triggers slight dermal flush
    float stretchGain = mix(1.0, clamp(1.0 / max(vStretch * vStretch, 1e-3), 0.5, 2.5), uSkinCtrlB.y);
    float compFlush = clamp(1.0 - vStretch, 0.0, 0.45) * uSkinCtrlB.y;
#ifdef BODY_FAST
    float dg = uSkinCtrlB.x * stretchGain;
#else
    float dg = uSkinCtrlB.x * 1.45 * stretchGain;
    // the medium layer is the same cells 3.7x larger: at 1-2.5 m it stands in for the unresolved real ones, close up it
    // reads as 2 mm reptile scales, so it fades out once a pixel covers less than ~0.3 mm
    float medW = smoothstep(0.15e-3, 0.5e-3, length(fwidth(vRestPos)));
    float dgM = uSkinCtrlB.x * 0.38 * medW;
    tx.xy = tx.xy * dg + (mx.xy * 2.0 - 1.0) * dgM;
    ty.xy = ty.xy * dg + (my.xy * 2.0 - 1.0) * dgM;
    tz.xy = tz.xy * dg + (mz.xy * 2.0 - 1.0) * dgM;
#endif
    if (dg > 1e-3) {
#ifdef BODY_FAST
        tx.xy *= dg; ty.xy *= dg; tz.xy *= dg;
#endif
        vec3 bx = vec3(tx.xy + Nr.zy, abs(tx.z) * Nr.x);
        vec3 by = vec3(ty.xy + Nr.xz, abs(ty.z) * Nr.y);
        vec3 bz = vec3(tz.xy + Nr.xy, abs(tz.z) * Nr.z);
        vec3 nRestDetail = normalize(bx.zyx * w.x + by.xzy * w.y + bz.xyz * w.z);
        vec3 dlt = nRestDetail - Nr;
        Nd = normalize(N + vec3(dot(vR0, dlt), dot(vR1, dlt), dot(vR2, dlt)));
    }
#ifdef BODY_FAST
    cavity = (sx.a * w.x + sy.a * w.y + sz.a * w.z) * uSkinCtrlB.x;
#else
    cavity = ((sx.a * w.x + sy.a * w.y + sz.a * w.z) * (1.0 - 0.22 * medW) + (mx.a * w.x + my.a * w.y + mz.a * w.z) * 0.22 * medW) * uSkinCtrlB.x;
#endif

    // Subtle muscle definition micro-shading along convexity & arm/torso/thigh zones
    float muscMask = clamp(vRegionMask.x + vRegionMask.y + 0.8 * vRegionMask.z + 0.9 * vRegionMask.w, 0.0, 1.0);
    float muscleAO = mix(1.0, clamp(0.86 + 0.24 * curv, 0.72, 1.12), uSkinCtrlD.y * muscMask);
    ao *= muscleAO;

    // 2. Donner & Jensen Spectral Chromophore Albedo + Mottling, Freckles, Veins, Moles & Scars
    // Domain-warp & rotate pigment lookup to prevent visible periodic dot grids across torso/arms/legs.
#ifdef BODY_FAST
    vec2 puvBase = (w.x > w.y && w.x > w.z) ? vRestPos.zy : ((w.y > w.z) ? vRestPos.xz : vRestPos.xy);
    vec2 fastWarp = sin(puvBase.yx * 27.0 + vec2(0.7, 1.9)) * 0.018;
    vec2 puv = puvBase + fastWarp;
    vec2 puvR = bRot2(puv, 0.7986, 0.6018);
    vec4 pg = texture(uPigmentTex, puv * (1.0 / 0.28));
    vec4 pf = texture(uPigmentTex, puvR * (1.0 / 0.145) + vec2(0.31, 0.19));
#else
    vec3 pwWarp = vec3(bNoise3(vRestPos * 5.5), bNoise3(vRestPos * 5.5 + 7.1), bNoise3(vRestPos * 5.5 + 13.3)) * 0.045;
    vec3 pRestW = vRestPos + pwWarp;
    vec4 pg = triplanar(uPigmentTex, pRestW, w, 1.0 / 0.28);
    vec3 pRotW = vec3(bRot2(pRestW.xz, 0.7986, 0.6018), pRestW.y).xzy + vec3(0.11, 0.07, 0.19);
    vec4 pf = triplanar(uPigmentTex, pRotW, w, 1.0 / 0.145);
#endif

#ifdef BODY_FAST
    float blotch = fastWarp.x * 28.0, spot = 0.0;
#else
    float blotch = bNoise3(vRestPos * 26.0), spot = bNoise3(vRestPos * 120.0 + 5.3);
    blotch += pwWarp.x * 14.0;
#endif
    float lnCh = vAttr.z + uSkinCtrlC.y * (0.85 * blotch + 0.60 * spot) + uSkinCtrlA.y * 0.9 + compFlush * 0.55 + uSkinCtrlC.y * 1.15 * (pg.r - 0.45);
    float lnCm = vAttr.w + uSkinCtrlC.y * 0.28 * (spot - 0.7 * blotch) + uSkinCtrlA.x * 1.1 + uSkinCtrlA.z * 0.65 * (vRegionMask.x + vRegionMask.y + 0.4 * vRegionMask.w)
               + uSkinCtrlC.x * 1.35 * max(0.0, pf.g - 0.42);
    float ch = clamp(uBaseCh * exp(lnCh), uChMin, 0.2);
    vec2 cuv = vec2(log(max(ch, 1e-6) / uChMin) / uChLogSpan,
                    log(clamp(exp(lnCm), uMelMin, 2.5) / uMelMin) / uMelLogSpan);
    vec3 albedo = texture(uChromLUT, clamp(cuv, 0.0, 1.0)).rgb;

    // Warm/cool eu-vs-pheomelanin balance
    albedo *= vec3(1.0 + 0.08 * uSkinCtrlD.w, 1.0 - 0.02 * uSkinCtrlD.w, 1.0 - 0.06 * uSkinCtrlD.w);

    // Phase 14 seam calibration: the ratio is taken against the body's OWN chromophores at the neck seam, so the body albedo
    // equals the head atlas there exactly and regional variation (hands, knees, sun) is relative to the neck
    if (uSkinCtrlA.w > 1e-3 && dot(uFaceSkinLinear, vec3(1.0)) > 0.02) {
        float chS = clamp(uBaseCh * exp(uSeamChromo.x + uSkinCtrlA.y * 0.9), uChMin, 0.2);
        vec2 suv = vec2(log(chS / uChMin) / uChLogSpan,
                        log(clamp(exp(uSeamChromo.y + uSkinCtrlA.x * 1.1), uMelMin, 2.5) / uMelMin) / uMelLogSpan);
        vec3 seamRef = texture(uChromLUT, clamp(suv, 0.0, 1.0)).rgb
                     * vec3(1.0 + 0.08 * uSkinCtrlD.w, 1.0 - 0.02 * uSkinCtrlD.w, 1.0 - 0.06 * uSkinCtrlD.w);
        vec3 ratio = clamp(uFaceSkinLinear / max(seamRef, vec3(0.02)), vec3(0.3), vec3(3.0));
        // approaching the seam the per-angle ring colour replaces the neck mean, so the tone is continuous all around
        if (uHasSeamCol == 1) {
            float th = atan(vRestPos.x - uSeamAxis.x, vRestPos.z - uSeamAxis.y);
            float fb = (th + 3.14159265) / 6.2831853 * 12.0 - 0.5;
            int b0 = int(mod(floor(fb), 12.0)), b1 = int(mod(floor(fb) + 1.0, 12.0));
            vec3 ring = mix(uSeamCol[b0], uSeamCol[b1], fract(fb));
            float near = smoothstep(uGarmentJ0.x - 0.24, uGarmentJ0.x - 0.05, vRestPos.y)
                       * (1.0 - smoothstep(0.11, 0.18, length(vRestPos.xz - uSeamAxis)));
            ratio = mix(ratio, clamp(ring / max(seamRef, vec3(0.02)), vec3(0.3), vec3(3.0)), near);
        }
        albedo = mix(albedo, albedo * ratio, clamp(uSkinCtrlA.w, 0.0, 1.0));
    }
    // photographic micro-variation from the subject's own neck skin, tiled with domain-warped dual rotation
    // so zero diamond/X wallpaper grid appears across torso, arms, hands, legs, or feet.
    if (uHasPhotoDetail == 1 && uPhotoDetailStrength > 1e-3) {
        float ps = 1.0 / max(uPhotoTileM, 0.005);
#ifdef BODY_FAST
        vec2 duv = bRot2(puv * ps, 0.7986, 0.6018) + fastWarp * 6.0;
        vec3 pd = texture(uPhotoDetail, duv).rgb;
#else
        vec2 warp = vec2(bNoise3(vRestPos * 14.0), bNoise3(vRestPos * 14.0 + 11.7)) * 0.22;
        vec2 wz = bRot2(vRestPos.zy * ps, 0.7986, 0.6018) + warp;
        vec2 wy = bRot2(vRestPos.xz * ps, 0.7986, 0.6018) + warp;
        vec2 wx = bRot2(vRestPos.xy * ps, 0.7986, 0.6018) + warp;
        vec3 pdA = texture(uPhotoDetail, wz).rgb * w.x + texture(uPhotoDetail, wy).rgb * w.y + texture(uPhotoDetail, wx).rgb * w.z;
        vec2 wz2 = bRot2(vRestPos.zy * (ps * 0.73), 0.6018, -0.7986) + vec2(0.41, 0.67) - warp * 0.7;
        vec2 wy2 = bRot2(vRestPos.xz * (ps * 0.73), 0.6018, -0.7986) + vec2(0.41, 0.67) - warp * 0.7;
        vec2 wx2 = bRot2(vRestPos.xy * (ps * 0.73), 0.6018, -0.7986) + vec2(0.41, 0.67) - warp * 0.7;
        vec3 pdB = texture(uPhotoDetail, wz2).rgb * w.x + texture(uPhotoDetail, wy2).rgb * w.y + texture(uPhotoDetail, wx2).rgb * w.z;
        vec3 pd = mix(pdA, pdB, 0.5);
#endif
        albedo *= mix(vec3(1.0), pd * 2.0, uPhotoDetailStrength * 0.72);
    }

    // Subtle anatomical regional blush, bony-prominence sheen & landmark relief (patella, shin, calf, malleoli, Achilles, clavicle)
    float bonyMask = 0.0;
    float anatRough = 1.0;
    float limbSpecAO = 1.0;
    vec3 anatBump = vec3(0.0);
#ifndef BODY_FAST
    bodyAnatDetail(vRestPos, Nr, anatBump, albedo, anatRough, limbSpecAO, bonyMask);
#endif

    // Subcutaneous veins (blue-green venous branching weighted toward forearms, wrists, shins, calves, ankles)
    float veinDistal = clamp(vRegionMask.x * 0.85 + vRegionMask.y * 0.72 + 0.25, 0.0, 1.0);
    float veinAmt = clamp(pg.b * uSkinCtrlC.w * veinDistal, 0.0, 0.55);
    albedo = mix(albedo, albedo * vec3(0.68, 0.80, 0.89), veinAmt);

    float limbRough = anatRough;
    float limbDistalMask = 0.0;
    float palmBlush = 0.0;
    {
        vec3 bump = anatBump;
        limbDetail(vRestPos, Nr, bump, albedo, limbRough, limbSpecAO, limbDistalMask, palmBlush);
        if (dot(bump, bump) > 1e-8) Nd = normalize(Nd + vec3(dot(vR0, bump), dot(vR1, bump), dot(vR2, bump)));
    }

    // Melanocytic nevi (scattered discrete moles gated by sparse organic hash so they never repeat on a grid)
    float moleSparse = smoothstep(0.55, 0.88, bHash3(floor(vRestPos * 9.5) + 3.1));
    float moleAmt = clamp((pf.a - 0.42) * 1.65 * uSkinCtrlC.z * moleSparse, 0.0, 0.82);
    albedo = mix(albedo, albedo * vec3(0.28, 0.19, 0.15), moleAmt);

    // Subtle hypertrophic scar / stretch-mark striae
    float roughMod = 1.0;
    if (uSkinCtrlD.x > 1e-3) {
        float striae = pow(max(0.0, sin((vRestPos.x * 185.0 + sin(vRestPos.y * 28.0) * 1.8))), 6.0);
        float flankZone = smoothstep(0.04, 0.14, abs(vRestPos.x)) * (1.0 - smoothstep(0.06, 0.22, abs(vRestPos.y + 0.16)));
        float scarZone = striae * flankZone * uSkinCtrlD.x;
        albedo = mix(albedo, albedo * vec3(1.18, 0.96, 0.96) + vec3(0.04, 0.02, 0.02), scarZone * 0.55);
        roughMod = mix(1.0, 0.62, scarZone);
    }

    // the SMPL AO was baked with the (hidden) SMPL head and chin in place, which shades the neck base the head covers;
    // soften deep finger/armpit crevices slightly so bent fingers and limbs keep readable warm skin tone.
    {
        float seamNear = smoothstep(uGarmentJ0.x - 0.22, uGarmentJ0.x - 0.06, vRestPos.y)
                       * (1.0 - smoothstep(0.11, 0.18, length(vRestPos.xz - uSeamAxis)));
        ao = mix(1.0, ao, mix(0.54, 0.44, limbDistalMask));
        ao = mix(ao, max(ao, 0.97), seamNear);
        cavity *= 1.0 - 0.65 * seamNear;
    }
    albedo *= 1.0 - 0.14 * cavity;

    // 3. Studio Activewear / Apparel Mask first so clothed pixels skip body hair & LEADR work on HD 2000
    float clothMask = 0.0;
    vec3 clothColor = uApparelColor;
    float clothRough = 0.78;
    evalStudioApparel(vRestPos, clothMask, clothColor, clothRough);
    float neckBlendClean = smoothstep(uGarmentJ0.x + 0.04, uGarmentJ0.x + 0.07, vRestPos.y);
    clothMask *= (1.0 - neckBlendClean);

    // 4. ZD-ECN Anatomical Body Hair Patch Layer (follicle strands + organic patch mask + scar/mole suppression)
    float regDensity = vRegionMask.x * uBodyHairA.y
                     + vRegionMask.y * uBodyHairA.z
                     + vRegionMask.z * uBodyHairA.w
                     + vRegionMask.w * uBodyHairB.x;
    float bodyHairCov = clamp(uBodyHairA.x * regDensity, 0.0, 1.5);
    float hairSpecBoost = 0.0;
    float leadrVar = 0.0;
    vec3 tHair = vec3(0.0, -0.94, 0.34);
    float fiberMask = 0.0;
    float hairFree = 1.0 - clamp(moleAmt * 0.85 + clamp(uSkinCtrlD.x * 0.6, 0.0, 0.9), 0.0, 1.0);
    if (clothMask < 0.98 && (bodyHairCov > 1e-3 || uBodyHairB.y > 1e-3)) {
        float hpScale = mix(16.0, 9.5, clamp(uBodyHairB.w, 0.0, 1.0));
#ifdef BODY_FAST
        vec4 hp = texture(uHairPatchTex, puv * hpScale);
#else
        vec4 hp = triplanar(uHairPatchTex, vRestPos, w, hpScale);
#endif
        float tiltRad = 0.36 + (hp.a - 0.5) * 0.55;
        tHair = normalize((vec3(0.0, -0.95, 0.12) + cross(vec3(0.0, 0.0, 1.0), N) * 0.22) * cos(tiltRad) + N * sin(tiltRad));
        float strands = hp.r * (0.45 + 0.75 * hp.g);
        fiberMask = clamp(strands * bodyHairCov * hairFree, 0.0, 0.72);
        vec3 hairTint = mix(vec3(0.46, 0.38, 0.30), vec3(0.035, 0.025, 0.020), clamp(uBodyHairB.z, 0.0, 1.0));
        albedo = mix(albedo, hairTint * (0.42 + 0.58 * albedo), fiberMask * 0.68);
        hairSpecBoost = fiberMask * 0.22 + uBodyHairB.y * 0.16 * hp.g * hairFree;
        leadrVar = hp.b * 0.045 * clamp(uSkinCtrlB.x, 0.0, 1.5);
    }

    vec3 surfAlbedo = mix(albedo, clothColor, clothMask);
    float sssMul = clamp(uSkinCtrlD.z, 0.0, 2.0) * (1.0 - clothMask);

    // 5+6. Lighting: HumanPro-matched dual-normal chromatic SSS, dual-lobe sebum/dermal specular,
    // Toksvig micro-plateau glint preservation, Karis 2014 studio softbox IBL, fingertip/toe translucency & vellus rim sheen.
    vec3 dirs[3] = vec3[3](normalize(uKeyDir), normalize(uFillDir), normalize(uRimDir));
#ifdef BODY_FAST
    float mesoRough = fastWarp.x * 1.4;
#else
    float mesoRough = blotch * 0.040 + spot * 0.022;
#endif
    float rScale = clamp(uSkinCtrlB.z * roughMod * limbRough, 0.4, 1.8);
#ifdef BODY_FAST
    float baseBodyR = 0.56 * rScale + mesoRough * (1.0 - clothMask) - bonyMask * 0.04 * (1.0 - clothMask);
    float roughness = mix(clamp(baseBodyR, 0.26, 0.92), clothRough, clothMask);
    float ra = roughness * roughness;
    float a2 = ra * ra + leadrVar * (1.0 - clothMask);
    float a2Oil = max(0.0020, a2 * 0.28);
    float specScale = 0.62 * (1.0 - 0.80 * clothMask);
    float oilMix = clamp(0.06 + uSkinCtrlB.w * 0.30, 0.05, 0.34) * (1.0 - clothMask);
    float bodySpecAO = (1.0 - 0.55 * clamp(cavity, 0.0, 1.0)) * limbSpecAO;
#else
    float baseBodyR = 0.60 * rScale + mesoRough * (1.0 - clothMask) - bonyMask * 0.045 * (1.0 - clothMask);
    float roughness = mix(clamp(baseBodyR, 0.28, 0.92), clothRough, clothMask);
    float ra = roughness * roughness;
    float a2 = ra * ra + (leadrVar + toks * 0.06) * (1.0 - clothMask);
    float rOil = clamp(roughness * 0.56, 0.24, 0.42);
    float a2Oil = rOil * rOil * rOil * rOil + leadrVar * 0.25 * (1.0 - clothMask);
    float specScale = 0.70 * (1.0 - 0.80 * clothMask);
    float oilMix = clamp(0.05 + uSkinCtrlB.w * 0.26 + bonyMask * 0.05, 0.04, 0.22) * (1.0 - clothMask);
    float bodySpecAO = (1.0 - 0.65 * clamp(cavity, 0.0, 1.0)) * limbSpecAO;
#endif
    float rr1 = roughness + 1.0;
    float kG = rr1 * rr1 * 0.125;
    float NdotV = max(dot(Nd, V), 0.0);
    float F0 = 0.04 * specScale;
    float wrapSSS = 0.34 * sssMul;
#ifdef SKIN_SPREAD
    bool spread = uSkinScatterOn == 1 && uSkinModel == 1 && clothMask < 0.5;
    if (spread) { gSpread = ccSkinScatter(); gFlatN = N; }
    float keyVis = spread ? gSpread.a : ccKeyShadow(vPos, N, dirs[0]);
#else
    float keyVis = ccKeyShadow(vPos, N, dirs[0]);
#endif
    gSoftN = N;
    gSkinLut = uSkinModel == 1 && clothMask < 0.5;
    gSkinCurvMm = max(vAttr.y, 0.0) * (1.0 + 0.35 * sssMul) + limbDistalMask * 0.018 + (vRegionMask.x + vRegionMask.y) * 0.004 * sssMul;
    gLightShadowRGB = gSkinLut ? ccPenumbraRGB(keyVis) : vec3(keyVis);
    gLightShadowSpec = keyVis;
    vec3 Lo = evalLightStudio(dirs[0], uKeyColor, Nd, V, surfAlbedo, a2, a2Oil, kG, NdotV, F0, wrapSSS, oilMix,
                              bodySpecAO, 0.30);
    vec3 diffTerm = surfAlbedo * 0.318309886;
    vec3 sssTint = vec3(1.0, 0.35, 0.22) * (wrapSSS * 0.48);
    vec2 rawFR = vec2(dot(Nd, dirs[1]), dot(Nd, dirs[2]));
    vec2 wrapFR = clamp((rawFR + vec2(wrapSSS)) / (1.0 + wrapSSS), 0.0, 1.0);
    vec2 sssFR = max(vec2(0.0), wrapFR - max(rawFR, vec2(0.0)));
    float omV = 1.0 - NdotV;
    float sheen = F0 * 1.8 + omV * omV * omV * omV * 0.03 * specScale;
    if (gSkinLut) {
#ifdef BODY_FAST
        Lo += diffTerm * ccSkinDiffuse(rawFR.x, gSkinCurvMm) * uFillColor
            + (diffTerm * ccSkinDiffuse(rawFR.y, gSkinCurvMm) + vec3(sheen * max(rawFR.y, 0.0))) * uRimColor;
#else
        vec3 sFill = mix(ccSkinDiffuse(rawFR.x, gSkinCurvMm), ccSkinDiffuse(dot(gSoftN, dirs[1]), gSkinCurvMm), vec3(0.72, 0.42, 0.28));
        vec3 sRim  = mix(ccSkinDiffuse(rawFR.y, gSkinCurvMm), ccSkinDiffuse(dot(gSoftN, dirs[2]), gSkinCurvMm), vec3(0.72, 0.42, 0.28));
        Lo += diffTerm * sFill * uFillColor
            + (diffTerm * sRim + vec3(sheen * max(rawFR.y, 0.0))) * uRimColor;
#endif
    } else {
        Lo += (diffTerm * wrapFR.x + sssTint * surfAlbedo * sssFR.x) * uFillColor
            + (diffTerm * wrapFR.y + sssTint * surfAlbedo * sssFR.y + vec3(sheen * max(rawFR.y, 0.0))) * uRimColor;
    }
    // Thin-tissue warm subsurface transmission on fingers, finger webs, and toes
    if (limbDistalMask > 1e-3 && clothMask < 0.5 && sssMul > 1e-3) {
        float tMask = limbDistalMask * 0.26 * sssMul * mix(0.4, 1.0, ao);
        vec3 tTint = vec3(0.76, 0.30, 0.18) * surfAlbedo;
        vec3 Hk = normalize(dirs[0] + Nd * 0.45), Hr = normalize(dirs[2] + Nd * 0.45);
        float vhK = clamp(dot(V, -Hk), 0.0, 1.0), vhR = clamp(dot(V, -Hr), 0.0, 1.0);
        Lo += tTint * uKeyColor * ((vhK * vhK * vhK * 0.5 + clamp(0.40 - dot(Nd, dirs[0]) * 0.35, 0.0, 1.0) * 0.16) * tMask * keyVis);
        Lo += tTint * uRimColor * ((vhR * vhR * vhR * 0.5 + clamp(0.40 - dot(Nd, dirs[2]) * 0.35, 0.0, 1.0) * 0.18) * tMask);
    }
    float hemi = 0.5 * Nd.y + 0.5;
#ifdef BODY_FAST
    vec3 occ = vec3(ao);
    vec3 sky = (clothMask < 0.5) ? vec3(0.35, 0.335, 0.325) : vec3(0.32, 0.34, 0.38);
    vec3 ground = (clothMask < 0.5) ? vec3(0.20, 0.16, 0.14) : vec3(0.18, 0.16, 0.16);
#else
    vec3 occ = (clothMask < 0.5) ? ccSkinOcclusion(ao, surfAlbedo) : vec3(ao);
    vec3 sky = (clothMask < 0.5) ? vec3(0.32, 0.305, 0.295) : vec3(0.32, 0.34, 0.38);
    vec3 ground = (clothMask < 0.5) ? vec3(0.145, 0.110, 0.100) : vec3(0.18, 0.16, 0.16);
#endif
    vec3 ambient = mix(ground, sky, hemi) * surfAlbedo * uAmbientStrength * occ;
    vec3 color = ambient + Lo * occ;
    vec3 spec = vec3(0.0);
    float ndv = max(NdotV, 1e-4);

#ifndef BODY_FAST
    // Karis 2014 analytic studio room + key softbox reflection for natural shoulder/arm/thigh/knee/shin/hand sheen
    if (clothMask < 0.5 && specScale > 1e-3) {
        vec3 R = reflect(-V, Nd);
        vec4 q = roughness * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
        float a004 = min(q.x * q.x, exp2(-9.28 * NdotV)) * q.x + q.y;
        vec2 ab = vec2(-1.04, 1.04) * a004 + q.zw;
        vec3 room = mix(vec3(0.09, 0.08, 0.08), vec3(0.62, 0.66, 0.74), smoothstep(-0.35, 0.85, R.y));
        float softbox = pow(max(dot(R, dirs[0]), 0.0), 14.0) * keyVis;
        color += (room + uKeyColor * (softbox * 0.18)) * (0.040 * specScale * ab.x + min(ab.y, 0.32) * specScale) * uAmbientStrength * bodySpecAO * ao * ao;
    }

    // Warm skin-matched body vellus/peach-fuzz grazing backscatter (suppressed on palms/soles/cloth)
    if (clothMask < 0.5 && uBodyHairB.y > 1e-3) {
        float rimPow = pow(1.0 - ndv, 3.4);
        float fwdRim = 0.35 + 0.65 * pow(clamp(dot(-V, dirs[2]) * 0.5 + 0.5, 0.0, 1.0), 1.4);
        float fwdKey = 0.25 + 0.75 * pow(clamp(dot(-V, dirs[0]) * 0.5 + 0.5, 0.0, 1.0), 1.6);
        vec3 vTint = mix(vec3(0.95, 0.86, 0.78), surfAlbedo * 1.3 + vec3(0.14), 0.45);
        vec3 vLight = uKeyColor * (fwdKey * smoothstep(-0.2, 0.55, dot(N, dirs[0])) * keyVis)
                    + uRimColor * (fwdRim * smoothstep(-0.2, 0.55, dot(N, dirs[2])) * 1.15)
                    + sky * (0.25 * uAmbientStrength);
        spec += vTint * vLight * (rimPow * clamp(uBodyHairB.y, 0.0, 1.5) * 0.16 * (1.0 - palmBlush * 0.75));
    }
#endif

    // Kajiya-Kay body hair / vellus grazing sheen (optimized for both Full and BODY_FAST)
    if (hairSpecBoost > 1e-4 && clothMask < 0.5) {
#ifdef BODY_FAST
        float peach = pow(1.0 - ndv, 2.2) * (0.40 + 0.60 * max(dot(N, dirs[2]), 0.0));
        float hairLobe = pow(max(0.0, 1.0 - abs(dot(tHair, normalize(dirs[0] + V)))), 12.0) * 0.18;
        vec3 vellusCol = mix(vec3(0.86, 0.78, 0.70), vec3(0.42, 0.35, 0.28), clamp(uBodyHairB.z, 0.0, 1.0));
        spec += (hairLobe + peach * 0.18) * hairSpecBoost * vellusCol;
#else
        float tdl = clamp(dot(tHair, dirs[0]), -0.98, 0.98);
        float tdv = clamp(dot(tHair, V), -0.98, 0.98);
        float sinTH = max(0.0, sqrt(1.0 - tdl * tdl) * sqrt(1.0 - tdv * tdv) - tdl * tdv);
        float peach = pow(1.0 - ndv, 2.2) * (0.45 + 0.55 * max(dot(N, dirs[2]), 0.0));
        vec3 vellusCol = mix(vec3(0.86, 0.78, 0.70), vec3(0.42, 0.35, 0.28), clamp(uBodyHairB.z, 0.0, 1.0));
        spec += (pow(sinTH, 16.0) * 0.20 + peach * 0.18) * hairSpecBoost * vellusCol;
#endif
    }

    color += spec * (1.0 - 0.55 * cavity) * ao;
    color *= uExposure;

    // Match face_pbr_fast ACES + sRGB curve
    vec3 mapped = ccToneMap(color);
    vec3 s1 = sqrt(clamp(mapped, 0.0, 1.0));
    FragColor = vec4((uOutputSrgb != 0) ? ccLinearToSrgb(mapped) : s1 * (1.135 - 0.135 * s1), 1.0);
    if (uClay == 1) {   // Phase 20 clay: grey albedo, key + fill + soft rim, AO; no skin colour, no specular sheen
        vec3 Nc = normalize(N);
        float k = max(dot(Nc, normalize(uKeyDir)), 0.0);
        float f = max(dot(Nc, normalize(uFillDir)), 0.0);
        float r = pow(1.0 - max(dot(Nc, normalize(vToCam)), 0.0), 3.0);
        vec3 c = vec3(0.62, 0.61, 0.59) * (0.18 + 0.72 * k + 0.22 * f) * mix(1.0, vAttr.x, 0.6) + vec3(0.10) * r;
        FragColor = vec4(sqrt(clamp(c, 0.0, 1.0)), 1.0);
    }
    if (uWeightViz == 1) {   // blue (0) -> green -> yellow -> red (1), lit by the key light
        float w = clamp(vWeightViz, 0.0, 1.0);
        vec3 heat = w < 0.33 ? mix(vec3(0.05, 0.10, 0.45), vec3(0.10, 0.70, 0.30), w / 0.33)
                  : (w < 0.66 ? mix(vec3(0.10, 0.70, 0.30), vec3(0.95, 0.85, 0.10), (w - 0.33) / 0.33)
                              : mix(vec3(0.95, 0.85, 0.10), vec3(0.90, 0.10, 0.05), (w - 0.66) / 0.34));
        float lam = 0.45 + 0.55 * max(dot(N, normalize(uKeyDir)), 0.0);
        FragColor = vec4(heat * lam, 1.0);
    }
}
