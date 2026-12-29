#version 330 core
// P10 X80 section shells: an opaque, low-poly elliptical tube inside each woven braid bundle and bun section, at
// ~0.7 of the bundle's fibre envelope (fbh::Groomer::buildShells). Drawn with depth writes before every fibre layer,
// so a section crossing over another hides it (line hair cannot occlude itself: the scalp plait read as two crossing
// fibre directions). Skinning and collision are the lock shader's (fbh_lock.vert), lighting is the same hair model
// along the section tangent, plus the section's own form (normal) and the generator's weave/coil occlusion.

layout(location = 0) in vec4 aOffG;     // offset (guide frame) xyz, global guide param w
layout(location = 1) in vec4 aTanS;     // section tangent (guide frame) xyz, structural shade / 1.2 w
layout(location = 2) in vec4 aNrm;      // surface normal (guide frame) xyz, place around the section w (-1..1)
layout(location = 3) in vec4 aNrmRest;  // surface normal (head space) xyz, section seed w
layout(location = 4) in vec4 aOffRest;  // rest offset in head space xyz, |offset| w

uniform mat4 uVP;
uniform vec4 uHeadQ;
uniform vec3 uCamPos;
uniform float uVolOutward;
uniform vec3 uVolMin;
uniform float uShadowStrength;
uniform vec3 uVolInvSpan;
uniform float uAmbient;
uniform vec3 uHeadCtrW;
uniform float uShellSheen;
uniform vec3 uSigma;
uniform float uShellSpec;
uniform vec3 uKeyDir;
uniform float uTilt;
uniform vec3 uKeyColor;
uniform float uRough;
uniform vec3 uFillDir;
uniform float uEnvSpec;
uniform vec3 uFillColor;
uniform float uEarOn;
uniform vec3 uRimDir;
uniform float uHeadCx;
uniform vec3 uRimColor;
uniform float uBodyTopY;
uniform vec3 uSkyH;
uniform float uSpecScale;
uniform mat4 uHeadInvModel;
uniform mat4 uHeadModel;
uniform vec3 uHeadUnionMin;
uniform float uVolScale;
uniform vec3 uHeadUnionInvExt;
uniform float uVolOff;
uniform float uSdfSpan, uSdfBias;
uniform vec3 uEarMin[2], uEarMax[2];

uniform samplerBuffer uGuides;
uniform sampler3D uLightVol;
uniform sampler3D uHeadSdfVol;
uniform sampler3D uEarVol;
uniform vec3 uHeadUnionMax;
uniform vec3 uEarInvExt[2];
uniform vec3 uEarInvN;              // 1.0 / texels per ear
uniform int uBodyCapCount;
uniform ivec4 uClampCounts;
uniform vec4 uBodyCapA[5];
uniform vec4 uBodyCapB[5];
#ifdef FBH_DEBUG_ON
uniform int uDebugMode;
#endif

out vec3 vCol;
out vec2 vStri;   // x: place around the section, y: section seed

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
    float g = aOffG.w;
    float gi = floor(g);
    float f = g - gi;
    int base = int(gi) * 2;
    vec4 p0c = texelFetch(uGuides, base);
    vec3 p0 = p0c.xyz;
    float nodeClr = p0c.w;
    vec4 q0 = texelFetch(uGuides, base + 1);
    vec4 p1c = texelFetch(uGuides, base + 2);   // offG.w keeps k0 <= M-2: the next node is on the same guide
    vec3 Tg = p1c.xyz - p0;
    vec3 P;
    vec4 q;
#ifdef FBH_DEBUG_ON
    if (f > 1e-4 && uDebugMode != 3) {
#else
    if (f > 1e-4) {
#endif
        nodeClr = min(nodeClr, p1c.w);
        vec4 q1 = texelFetch(uGuides, base + 3);
        if (dot(q0, q1) < 0.0) q1 = -q1;
        q = normalize(mix(q0, q1, f));
        P = mix(p0, p1c.xyz, f);
    } else {
        q = q0;
        P = p0;
    }
    vec3 Pguide = P;
    float wRot = clamp(1.0 - (aOffRest.w - 0.004) / 0.016, 0.15, 1.0);
    P += mix(qrot(uHeadQ, aOffRest.xyz), qrot(q, aOffG.xyz), wRot);
    vec3 N = normalize(mix(qrot(uHeadQ, aNrmRest.xyz), qrot(q, aNrm.xyz), wRot));

#ifdef FBH_DEBUG_ON
    if (uDebugMode != 6 && nodeClr < aOffRest.w + 0.0060) {
#else
    if (nodeClr < aOffRest.w + 0.0060) {
#endif
        const float margin = 0.0018;
        vec3 qh = (uHeadInvModel * vec4(P, 1.0)).xyz;
        bool moved = false;
        // P11 X97: the shared clamp (fbh_clamp.glsl), mirrored on the CPU by fbh::clampRenderedPointHead
        if (fbhOnSurface(qh, Pguide, nodeClr)) moved = true;
        if (fbhUnionClamp(qh, Pguide)) moved = true;
        // P9 X72: exact ear-local auricle clamp (nodes near the ears always enter this block: HairSim::computeFrames)
        if (uEarOn > 0.5 && clampEar(qh, Pguide)) moved = true;
        if (moved) P = (uHeadModel * vec4(qh, 1.0)).xyz;
    }


    vec4 cp = uVP * vec4(P, 1.0);
    gl_Position = cp;
    vec3 T = qrot(q, aTanS.xyz);
    vec3 V = normalize(uCamPos - P);
    float shade = clamp(aTanS.w * 1.2, 0.2, 1.1);
    vec3 Pl = P + normalize(P - uHeadCtrW + vec3(1e-5)) * uVolOutward;
    vec3 uvw = clamp((Pl - uVolMin) * uVolInvSpan, 0.0, 1.0);
    vec4 lv = texture(uLightVol, uvw);
    float sKey = mix(1.0, lv.r, uShadowStrength);
    float sRim = mix(1.0, lv.g, uShadowStrength);
    // the shell lies under its own outer fibres: it is the section's shadowed body, a little deeper than the surface
    float ao = mix(1.0, lv.b, uShadowStrength) * shade * 0.85;
    float specAO = mix(0.72, 1.04, clamp((shade - 0.50) / 0.55, 0.0, 1.0)) * smoothstep(0.36, 0.80, shade);
    // section form: a rounded bundle is lit on the side facing the light and darkens into the seams beside it
    float formKey = 0.45 + 0.55 * clamp(dot(N, uKeyDir) * 0.6 + 0.4, 0.0, 1.0);
    float formAmb = 0.55 + 0.45 * clamp(dot(N, V) * 0.7 + 0.3, 0.0, 1.0);
    vec3 albedoMS = fastExpNeg3(uSigma * 1.60);
    float tk = dot(T, uKeyDir), tf = dot(T, uFillDir);
    float sinKey = sqrt(max(0.0, 1.0 - tk * tk)), sinFill = sqrt(max(0.0, 1.0 - tf * tf));
    vec3 lobeKey, lobeRim;
    float seed = aNrmRest.w * 0.5 + 0.5;
    hairLobes2(T, V, uKeyDir, uRimDir, uSigma, uTilt, max(0.090, uRough * 0.42), 0.5, lobeKey, lobeRim);
    vec3 spec = (lobeKey * uKeyColor * sKey * formKey + lobeRim * uRimColor * sRim) * specAO;
    float ths = dot(T, uSkyH);
    float ks = max(0.0, 1.0 - ths * ths);
    ks *= ks; ks *= ks; ks *= ks; ks *= ks; ks *= 0.65;
    // away from the main light the room itself lights the hair, from behind the viewer: hanging hair (tails, buns) was black there
    float room = max(0.0, 1.0 - dot(T, V) * dot(T, V));
    room *= room; room *= room; room *= room;
    ks += 0.80 * room * smoothstep(0.05, 0.65, -dot(V, uKeyDir));
    vec3 skyTint = mix(vec3(0.86, 0.82, 0.78), albedoMS * 1.40 + vec3(0.08, 0.06, 0.05), 0.58);
    spec += skyTint * (uEnvSpec * uShellSheen * uAmbient * ks * mix(1.0, lv.b, uShadowStrength)) * specAO * formAmb;
    vec3 diff = albedoMS * (uKeyColor * sinKey * sKey * 0.30 * shade * formKey + uFillColor * sinFill * 0.20 * ao + vec3(0.14 * uAmbient * ao));
    vec3 amb = (albedoMS * 0.62 + vec3(0.005)) * uAmbient * ao * formAmb * vec3(0.96, 0.95, 0.94);
    vec3 lin = (spec * uSpecScale * uShellSpec + diff + amb) * (0.93 + 0.14 * seed);
    vCol = lin;
    vStri = vec2(aNrm.w * 0.5 + 0.5, seed);
}
