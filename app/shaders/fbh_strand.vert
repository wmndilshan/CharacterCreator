#version 330 core
// FaceBuilder Carbon2 — Unified 2-Varying Zero-Discard Multi-Fiber Sheaf Vertex Shader
// - Portrait GL_LINES fast path: zero extra matrix-multiply, zero noperspective/FragCoord overhead, 1-px GIQ speed
// - Close-Up (<42 cm) & Hero GL_TRIANGLE_STRIP path: camera-facing Multi-Fiber Sheaf ribbons with parallel sub-fibers
// - Single-call ACES+sRGB vertex tonemap + 7-bit 3D lock/weave/crevice micro-AO + 1-bit blunt-cut flag
// - 2-texel-per-guide-node TBO skinning + 5-capsule body clamp + 56^3 RGBA8 Head+Neck SDF clamp

layout(location = 0) in vec4 aOffG;    // offset (guide frame) xyz, global guide param w
layout(location = 1) in vec4 aTanU;    // tangent (guide frame) xyz, u w
layout(location = 2) in vec4 aSeed;    // seed, width, vellus, [bit7: blunt | bits0..6: vertShade]
layout(location = 3) in vec4 aSigma;   // root melanin absorption xyz, highlight weight w
layout(location = 4) in vec4 aOffRest; // rest offset in head space xyz, |offset| w

uniform vec3 uHiSigma;
uniform float uTipLighten;
uniform vec4 uHeadQ;
uniform mat4 uHeadModel;
uniform mat4 uHeadInvModel;
uniform sampler3D uHeadSdfVol;
uniform vec3 uHeadUnionMin, uHeadUnionMax, uHeadUnionInvExt;
uniform vec3 uHeadCtrW;
uniform float uVolOutward;
uniform float uVolScale, uVolOff;
uniform float uSdfSpan, uSdfBias;
uniform vec4 uBodyCapA[5];
uniform vec4 uBodyCapB[5];
uniform int uBodyCapCount;
uniform ivec4 uClampCounts;
uniform float uBodyTopY;

uniform samplerBuffer uGuides;
uniform sampler3D uLightVol;
uniform vec3 uVolMin, uVolMax, uVolInvSpan;
uniform mat4 uView, uProj, uVP;
uniform vec3 uCamPos;
uniform vec2 uViewport;
uniform float uWidthScale;
uniform float uRawWidthScale;
uniform float uMinPx;
uniform vec3 uKeyDir, uKeyColor, uFillDir, uFillColor, uRimDir, uRimColor;
uniform float uAmbient;
uniform float uShadowStrength;
uniform float uSpecScale;
uniform float uTilt;
uniform float uRough;
uniform int uDebugMode;
uniform int uLines;
uniform float uLineWidthPx;
uniform float uSpecCoh;   // P7: highlight tangent blended toward the lock (guide) tangent
uniform float uEnvSpec;  // P9 X67: sky sheen, so hair in the key light's shadow (rear, bun, braids) still shows its fibre structure
uniform vec3 uSkyH;

out vec4 vColAlpha; // rgb: tonemapped sRGB fiber color, a: coverage-conserving alpha
out vec4 vGeom;     // x: ribbon side [-1..1], y: shaft-parallel fiber phase, z: multi-fiber mix [0..1], w: 0

uniform sampler3D uEarVol;          // P9 X72: ear-local exact SDF, both ears stacked in z (RGBA8: normal, distance)
uniform vec3 uEarMin[2], uEarMax[2], uEarInvExt[2];
uniform vec3 uEarInvN;              // 1.0 / texels per ear
uniform float uEarOn;
uniform float uHeadCx;              // head-space centre x: ear side selection

vec4 earSample(int s, vec3 qh) {
    vec3 eMin = (s == 0) ? uEarMin[0] : uEarMin[1];
    vec3 eInv = (s == 0) ? uEarInvExt[0] : uEarInvExt[1];
    vec3 uvw = clamp((qh - eMin) * eInv, 0.0, 1.0);
    vec3 tc = uEarInvN * 0.5 + uvw * (1.0 - uEarInvN);
    tc.z = 0.5 * (tc.z + float(s));
    vec4 raw = texture(uEarVol, tc);
    return vec4(raw.xyz * 2.0 - 1.0, raw.w * 0.024 - 0.012);
}

// exact mirror of fbh::HeadModel::clampEar (hair/include/fbhair/HeadModel.hpp)
bool clampEar(inout vec3 qh, vec3 Pg) {
    int s = qh.x >= uHeadCx ? 0 : 1;
    vec3 eMin = (s == 0) ? uEarMin[0] : uEarMin[1];
    vec3 eMax = (s == 0) ? uEarMax[0] : uEarMax[1];
    if (any(lessThanEqual(qh, eMin)) || any(greaterThanEqual(qh, eMax))) return false;
    const float mE = 0.0010;
    vec4 sv = earSample(s, qh);
    if (sv.w >= mE) return false;
    int n2 = uClampCounts.x;
    int n4 = uClampCounts.z;
    vec3 q0 = qh;
    for (int it = 0; it < n2; ++it) {
        if (sv.w >= 0.5 * mE) break;
        qh += sv.xyz * (mE - sv.w);
        sv = earSample(s, qh);
    }
    if (sv.w >= 0.5 * mE) return true;
    vec3 gh = (uHeadInvModel * vec4(Pg, 1.0)).xyz;   // guide point (world -> head), only for the deep-plate fallback
    vec3 dg = gh - q0;
    if (dot(dg, dg) < 0.0009 && earSample(s, gh).w >= mE) {
        float lo = 0.0, hi = 1.0;
        for (int it = 0; it < n4; ++it) {
            float mid = 0.5 * (lo + hi);
            if (earSample(s, mix(gh, q0, mid)).w >= mE) lo = mid; else hi = mid;
        }
        qh = mix(gh, q0, lo);
        return true;
    }
    vec3 outD = vec3(s == 0 ? 1.0 : -1.0, 0.0, 0.0);
    qh = q0;
    for (int it = 0; it < n4; ++it) {
        if (earSample(s, qh).w >= mE) break;
        qh += outD * 0.0015;
    }
    return true;
}

vec3 qrot(vec4 q, vec3 v) { return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v); }

vec3 fastExpNeg3(vec3 z) {
    vec3 t = vec3(1.0) - clamp(z * 0.0625, vec3(0.0), vec3(1.0));
    t *= t; t *= t; t *= t; t *= t;
    return t;
}

vec4 fastExpNeg4(vec4 z) {
    vec4 t = vec4(1.0) - clamp(z * 0.0625, vec4(0.0), vec4(1.0));
    t *= t; t *= t; t *= t; t *= t;
    return t;
}

uniform int uToneMapLegacy;   // 0 (default): hue-preserving display mapping (cc_lighting.glsl ccToneMap), 1: legacy per channel
vec3 ACESChannel(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}
vec3 ACESFilm(vec3 x) {
    x = max(x, vec3(0.0));
    vec3 pc = ACESChannel(x);
    float m = max(max(x.r, x.g), x.b);
    if (uToneMapLegacy == 1 || m < 1e-6) return pc;
    float tm = ACESChannel(vec3(m)).r;
    return mix(x * (tm / m), pc, smoothstep(0.82, 1.0, tm));
}

vec3 toSRGBFast(vec3 lin) {
    vec3 c = ACESFilm(max(lin, vec3(0.0)));
    vec3 s1 = sqrt(clamp(c, 0.0, 1.0));
    return s1 * (1.135 - 0.135 * s1);
}

// SIMD4x2 dual-light Marschner R/TT/TRT evaluation (key + rim simultaneously, minimal Gen6 Math-Box ops)
void hairLobes2(vec3 T, vec3 V, vec3 L1, vec3 L2, vec3 sigma, float tilt, float bR, float glint, out vec3 o1, out vec3 o2) {
    vec2 sinI = clamp(vec2(dot(T, L1), dot(T, L2)), -0.999, 0.999);
    float sinO = clamp(dot(T, V), -0.999, 0.999);
    vec2 cosI = sqrt(1.0 - sinI * sinI);
    float cosO = sqrt(1.0 - sinO * sinO);
    vec2 sH = 0.5 * (sinI + sinO);
    vec2 cosD2 = max(0.5 * (1.0 + cosI * cosO + sinI * sinO), vec2(0.0784));
    vec2 invCosD = inversesqrt(cosD2);
    vec2 cosD = cosD2 * invCosD;
    vec3 Vp = V - T * sinO;
    vec3 Lp1 = L1 - T * sinI.x, Lp2 = L2 - T * sinI.y;
    float vv = dot(Vp, Vp);
    vec2 cosPhi = vec2(dot(Lp1, Vp), dot(Lp2, Vp)) * inversesqrt(max(vec2(1e-6), vec2(dot(Lp1, Lp1), dot(Lp2, Lp2)) * vv));
    vec2 cosHalf = sqrt(clamp(0.5 + 0.5 * cosPhi, 0.0, 1.0));
    vec2 om = 1.0 - cosD * cosHalf;
    vec2 om2 = om * om;
    vec2 F = 0.0465 + 0.85 * om2 * om2 * om;
    vec3 A1 = fastExpNeg3(sigma * (1.5 * invCosD.x)), A2 = fastExpNeg3(sigma * (1.5 * invCosD.y));
    float invBR = 1.0 / bR;
    vec3 invBw = vec3(invBR, invBR * 1.8181818, invBR * 0.5);
    vec3 tl = vec3(2.0, -1.0, -3.0) * tilt;
    vec3 ux1 = (vec3(sH.x) + tl) * invBw, ux2 = (vec3(sH.y) + tl) * invBw;
    vec2 az = (1.0 + cosPhi) * (1.0 + cosPhi) * 8.333333;
    vec4 e1 = fastExpNeg4(vec4(0.5 * ux1 * ux1, az.x));
    vec4 e2 = fastExpNeg4(vec4(0.5 * ux2 * ux2, az.y));
    vec3 ib = 0.3989423 * invBw;
    vec2 NR = 0.19 * cosHalf * F;
    vec2 T2 = (1.0 - F) * (1.0 - F);
    vec2 gl = 0.55 + 0.9 * glint * cosHalf;
    vec2 den = min(invCosD * invCosD, vec2(2.38095));
    vec3 M1 = e1.xyz * ib, M2 = e2.xyz * ib;
    o1 = (vec3(M1.x * NR.x) + M1.y * (T2.x * A1 * e1.w * 1.5) + M1.z * (T2.x * F.x * A1 * A1 * gl.x * 2.2)) * den.x;
    o2 = (vec3(M2.x * NR.y) + M2.y * (T2.y * A2 * e2.w * 1.5) + M2.z * (T2.y * F.y * A2 * A2 * gl.y * 2.2)) * den.y;
}

#include "fbh_clamp.glsl"

void main() {
#ifdef FBH_DEBUG_ON
    if (uDebugMode == 4) {
        gl_Position = uVP * vec4(aOffG.xyz * 4.0 + vec3(0.0, 0.05, -0.05) + vec3(float(gl_VertexID & 1) * 0.0004), 1.0);
        vColAlpha = vec4(aSigma.xyz * 0.01, 0.3);
        vGeom = vec4(0.0);
        return;
    }
#endif
    // ---- skin from 2-texel-per-node guide TBO
    float g = aOffG.w;
    float gi = floor(g);
    float f = g - gi;
    int base = int(gi) * 2;
    vec4 p0c = texelFetch(uGuides, base);
    vec3 p0 = p0c.xyz;
    float nodeClr = p0c.w;
    vec4 q0 = texelFetch(uGuides, base + 1);
    vec3 Tg = texelFetch(uGuides, base + 2).xyz - p0c.xyz;   // offG.w keeps k0 <= M-2: same guide
    vec3 P;
    vec4 q;
#ifdef FBH_DEBUG_ON
    if (f > 1e-4 && uDebugMode != 3) {
#else
    if (f > 1e-4) {
#endif
        vec4 p1c = texelFetch(uGuides, base + 2);
        vec3 p1 = p1c.xyz;
        nodeClr = min(nodeClr, p1c.w);
        vec4 q1 = texelFetch(uGuides, base + 3);
        if (dot(q0, q1) < 0.0) q1 = -q1;
        q = normalize(mix(q0, q1, f));
        P = mix(p0, p1, f);
    } else {
        q = q0;
        P = p0;
    }
    vec3 P0 = P;
    float wRot = clamp(1.0 - (aOffRest.w - 0.004) / 0.016, 0.15, 1.0);
    vec3 off = mix(qrot(uHeadQ, aOffRest.xyz), qrot(q, aOffG.xyz), wRot);
    P += off;

    float u = clamp(aTanU.w, 0.0, 1.0);
    // Exact analytic 5-capsule shoulder/torso union clamp FIRST + LLC-resident 56^3 RGBA8 Head+Neck SDF clamp SECOND
#ifdef FBH_DEBUG_ON
    if (u >= 0.015 && uDebugMode != 6 && nodeClr < aOffRest.w + 0.016) {
#else
    if (u >= 0.015 && nodeClr < aOffRest.w + 0.016) {
#endif
        const float margin = 0.0018;
        vec3 qh = (uHeadInvModel * vec4(P, 1.0)).xyz;
        vec3 qh0 = qh;
        bool moved = false;
        // P11 X97: the shared clamp (fbh_clamp.glsl), mirrored on the CPU by fbh::clampRenderedPointHead
        if (fbhOnSurface(qh, P0, nodeClr)) moved = true;
        if (fbhUnionClamp(qh, P0)) moved = true;
        // P9 X72: exact ear-local auricle clamp (nodes near the ears always enter this block: HairSim::computeFrames)
        if (uEarOn > 0.5 && clampEar(qh, P0)) moved = true;
        if (moved) {
            P = (uHeadModel * vec4(qh, 1.0)).xyz;
        }
    }

    vec3 T = normalize(qrot(q, aTanU.xyz));
    float seed = aSeed.x;
    bool vellus = aSeed.z > 0.5;
    float rawW = aSeed.w * 255.0;
    bool blunt = rawW >= 127.5;
    float shade7 = (blunt ? (rawW - 128.0) : rawW) / 110.0;
    float microAO = clamp(shade7, 0.36, 1.06);

    // ---- projection & coverage-conserving width
    vec4 cp = uVP * vec4(P, 1.0);
    float pxPerM = 0.5 * uViewport.y * uProj[1][1] / max(cp.w, 1e-4);
    float taper = blunt ? mix(1.0, 0.65, smoothstep(0.84, 1.0, u)) : mix(1.0, 0.28, smoothstep(0.55, 1.0, u));

    // Vellus baby hairs NEVER inflate with LOD uWidthScale; 16% halo wisps stay delicate single fibers
    bool isFineWisp = (!vellus) && (fract(seed * 19.37) < 0.16);
    float baseWidthM = aSeed.y * (255.0 / 400.0 * 1e-3) * taper;
    float widthM = baseWidthM * (vellus ? uRawWidthScale : (isFineWisp ? mix(uRawWidthScale, uWidthScale, 0.28) : uWidthScale));
    float wPx = widthM * pxPerM;

    float coverage;
    if (uLines == 1) {
        coverage = clamp(wPx / uLineWidthPx, 0.0, 1.0);
        vGeom = vec4(0.0);
    } else {
        vec4 ct = uVP * vec4(P + T * 0.002, 1.0);
        vec2 sp = cp.xy / max(cp.w, 1e-5), st = ct.xy / max(ct.w, 1e-5);
        vec2 d = (st - sp) * uViewport;
        float dl = length(d);
        vec2 dir = dl > 1e-5 ? d / dl : vec2(1.0, 0.0);
        vec2 nrm = vec2(-dir.y, dir.x);
        float side = ((gl_VertexID & 1) == 0) ? -1.0 : 1.0;
        float wDrawPx = max(wPx, uMinPx);
        coverage = clamp(wPx / wDrawPx, 0.0, 1.0);
        cp.xy += nrm * side * (0.5 * wDrawPx) * (2.0 / uViewport) * cp.w;
        float mfMix = vellus ? 0.0 : clamp((wDrawPx - 1.45) / 1.50, 0.0, 1.0);
        float fibPhase = u * 0.28 + seed * 11.3;
        vGeom = vec4(side, fibPhase, mfMix, 0.0);
    }

    gl_Position = cp;
#ifdef FBH_DEBUG_ON
    if (uDebugMode == 5) gl_Position.xy = vec2(0.0);
#endif

    float alpha = coverage * (uLines == 1 ? 1.12 : 1.44);
    alpha *= 1.0 - (blunt ? 0.34 * smoothstep(0.88, 1.0, u) : 0.76 * smoothstep(0.78, 1.0, u));
    alpha *= mix(0.35, 1.0, smoothstep(0.0, 0.022, u));
    if (vellus) alpha *= 0.38;
    float aOut = clamp(alpha, 0.0, 1.0);

#ifdef FBH_DEBUG_ON
    if (uDebugMode == 1) { vColAlpha = vec4(vec3(0.1), aOut); return; }
#endif

    // ---- Marschner R/TT/TRT lighting + outward-offset LightVol + 3D Lock/Weave Micro-AO
    vec3 V = normalize(uCamPos - P);
    vec3 Pl = P + normalize(P - uHeadCtrW + vec3(1e-5)) * uVolOutward;
    vec3 uvw = clamp((Pl - uVolMin) * uVolInvSpan, 0.0, 1.0);
#ifdef FBH_DEBUG_ON
    vec4 lv = (uDebugMode == 7) ? vec4(0.8, 0.8, 0.8, 1.0) : texture(uLightVol, uvw);
#else
    vec4 lv = texture(uLightVol, uvw);
#endif
    float sKey = mix(1.0, lv.r, uShadowStrength);
    float sRim = mix(1.0, lv.g, uShadowStrength);
    float ao = mix(1.0, lv.b, uShadowStrength) * microAO;
    // P9 X66: woven / coiled crevices (microAO < 0.8) also shadow the highlight; dark hair is lit almost only by it
    float specAO = mix(0.72, 1.04, clamp((microAO - 0.50) / 0.55, 0.0, 1.0)) * smoothstep(0.36, 0.80, microAO);
    float tilt = uTilt * (0.75 + 0.5 * seed);
    float bR = max(0.090, uRough * 0.42 * (0.85 + 0.30 * fract(seed * 7.13)));
    float glint = fract(seed * 13.7);
    vec3 sigma = mix(aSigma.xyz, uHiSigma, aSigma.w * smoothstep(0.12, 0.55, u)) * (1.0 - 0.6 * uTipLighten * u);
    vec3 albedoMS = fastExpNeg3(sigma * 1.60);
    float tk = dot(T, uKeyDir), tf = dot(T, uFillDir);
    float sinKey = sqrt(max(0.0, 1.0 - tk * tk));
    float sinFill = sqrt(max(0.0, 1.0 - tf * tf));
    vec3 lobeKey, lobeRim;
    float rawShade = aSeed.w * 255.0;
    bool ownT = (aSeed.z > 0.1 && aSeed.z < 0.5) && fract(floor((rawShade >= 127.5 ? rawShade - 128.0 : rawShade) + 0.5) * 0.5) > 0.25;
    vec3 Ts = normalize(mix(T, Tg * inversesqrt(max(dot(Tg, Tg), 1e-12)) * sign(dot(Tg, T) + 1e-6), ownT ? 0.0 : uSpecCoh));
    hairLobes2(Ts, V, uKeyDir, uRimDir, sigma, tilt, bR, glint, lobeKey, lobeRim);
    // light from behind reaches the eye through many fibres, not one: at full strength the crown of dark hair turned grey
    lobeRim *= 1.0 - 0.82 * smoothstep(0.10, 0.75, -dot(V, uRimDir));
    lobeKey *= 1.0 - 0.82 * smoothstep(0.10, 0.75, -dot(V, uKeyDir));   // the same for the main light, seen from behind the head
    vec3 spec = (lobeKey * uKeyColor * sKey + lobeRim * uRimColor * sRim) * specAO;
    // dark fibres absorb what bounces between them: their lit side is not brighter in proportion, else black hair greys on top
    vec3 diff = albedoMS * (uKeyColor * sinKey * sKey * (1.0 - 0.75 * sKey * (1.0 - albedoMS.r)) * 0.30 * microAO + uFillColor * sinFill * 0.20 * ao + vec3(0.14 * uAmbient * ao));
    vec3 amb = (albedoMS * 0.62 + vec3(0.005)) * uAmbient * ao * vec3(0.96, 0.95, 0.94);
    float rootOcc = mix(0.55, 1.0, smoothstep(0.0, 0.12, u));
    float strandVar = 0.91 + 0.18 * fract(seed * 3.31);

    vec3 Hs = uSkyH;
    bool sleekFeeder = (aSeed.z > 0.1 && aSeed.z < 0.5) && !ownT;
    float ths = dot(Ts, Hs) + (fract(seed * 5.71) - 0.5) * (sleekFeeder ? 0.06 : 0.30);
    float ks = max(0.0, 1.0 - ths * ths);
    ks *= ks; ks *= ks; ks *= ks; ks *= ks; ks *= 0.65;
    // away from the main light the room itself lights the hair, from behind the viewer: hanging hair (tails, buns) was black there
    float room = max(0.0, 1.0 - dot(Ts, V) * dot(Ts, V));
    room *= room; room *= room; room *= room;
    ks += 0.80 * room * smoothstep(0.05, 0.65, -dot(V, uKeyDir));
    vec3 skyTint = mix(vec3(0.86, 0.82, 0.78), albedoMS * 1.40 + vec3(0.08, 0.06, 0.05), 0.58);
    spec += skyTint * (uEnvSpec * (ownT ? 0.76 : 0.50) * uAmbient * ks * mix(1.0, lv.b, uShadowStrength)) * specAO;
    // weak shine on every hair adds up to a grey veil over dark hair: there only the bright bands are kept
    float shine = max(spec.r, max(spec.g, spec.b)) * uSpecScale;
    spec *= mix(shine / (shine + 0.10), 1.0, smoothstep(0.02, 0.22, albedoMS.r));
    vec3 totLin = (spec * uSpecScale + diff + amb) * rootOcc * strandVar;
    vColAlpha = vec4(toSRGBFast(totLin), aOut);
}
