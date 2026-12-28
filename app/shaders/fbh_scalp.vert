#version 330 core
// Follicle-dense scalp base: smooth Marschner + LightVol evaluated per vertex (~8k vertices).
// P7: the hairline is shaped per fragment from the raw signed hairline distance (aHl.x, metres), which
// interpolates linearly across the coarse head triangles (the P6 per-vertex alpha ramp did not: faceted edge).

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNrm;
layout(location = 2) in vec3 aFlow;
layout(location = 3) in vec2 aHl;    // (signed hairline distance m, ear/style factor)

uniform mat4 uModel, uView, uProj, uVP;
uniform vec3 uCamPos;
uniform vec3 uKeyDir, uKeyColor, uFillDir, uFillColor, uRimDir, uRimColor;
uniform float uAmbient;
uniform float uSpecScale;
uniform float uTilt;
uniform float uRough;
uniform vec3 uSigma;
uniform sampler3D uLightVol;
uniform vec3 uVolMin, uVolMax;
uniform float uShadowStrength;
uniform float uEnvSpec;   // P11 X104: the strands' sky sheen (P9 X67), coherent along the flow
uniform vec3 uSkyH;
uniform float uScalpSheen;   // weight relative to the strands' sheen
uniform float uInset;   // P10 X86 depth prepass: drawn this far inside along the normal (at the skin)

out vec3 vObj;
out vec3 vNrm, vFlow;
out vec2 vHl;
out vec3 vCol;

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

float fastExpNeg(float z) {
    float t = 1.0 - clamp(z * 0.0625, 0.0, 1.0);
    t *= t; t *= t; t *= t; t *= t;
    return t;
}

vec3 fastExpNeg3(vec3 z) {
    vec3 t = vec3(1.0) - clamp(z * 0.0625, vec3(0.0), vec3(1.0));
    t *= t; t *= t; t *= t; t *= t;
    return t;
}

vec3 lobesFast(vec3 T, vec3 V, vec3 L, float bR) {
    float sinI = clamp(dot(T, L), -0.999, 0.999), sinO = clamp(dot(T, V), -0.999, 0.999);
    float cosI = sqrt(1.0 - sinI * sinI), cosO = sqrt(1.0 - sinO * sinO);
    float sH = 0.5 * (sinI + sinO);
    float cosD = max(sqrt(max(0.0, 0.5 * (1.0 + cosI * cosO + sinI * sinO))), 0.28);
    vec3 Lp = L - T * sinI, Vp = V - T * sinO;
    float cosPhi = dot(Lp, Vp) * inversesqrt(max(1e-6, dot(Lp, Lp) * dot(Vp, Vp)));
    float cosHalf = sqrt(clamp(0.5 + 0.5 * cosPhi, 0.0, 1.0));
    float om = 1.0 - cosD * cosHalf;
    float om2 = om * om;
    float F = 0.0465 + 0.9535 * om2 * om2 * om;
    vec3 A = fastExpNeg3(uSigma * (1.5 / cosD));
    float invB = 1.0 / bR;
    float uR = (sH + 2.0 * uTilt) * invB;
    float uTRT = (sH - 3.0 * uTilt) * (0.5 * invB);
    float MR = fastExpNeg(0.5 * uR * uR) * (0.3989423 * invB);
    float MTRT = fastExpNeg(0.5 * uTRT * uTRT) * (0.19947115 * invB);
    return (vec3(MR * 0.25 * cosHalf * F) + MTRT * (1.0 - F) * (1.0 - F) * F * A * A * 1.2) / (cosD * cosD);
}

void main() {
    vec4 w = uModel * vec4(aPos - aNrm * uInset, 1.0);
    mat3 R = mat3(uModel);
    vec3 N = normalize(R * aNrm);
    vec3 T = normalize(R * aFlow);
    vec3 V = normalize(uCamPos - w.xyz);
    vec3 uvw = clamp((w.xyz - uVolMin) / max(uVolMax - uVolMin, vec3(1e-4)), 0.0, 1.0);
    vec4 lv = texture(uLightVol, uvw);
    float sKey = mix(1.0, lv.r, uShadowStrength);
    float ao = mix(1.0, lv.b, uShadowStrength);
    vec3 alb = fastExpNeg3(uSigma * 1.55);
    float bR = max(0.155, uRough * 0.48);
    float wrapK = clamp(dot(N, uKeyDir) * 0.5 + 0.5, 0.0, 1.0);
    // as on the strands: seen against the main light the base glittered white between the hairs along the crest of the head
    float thru = 1.0 - 0.94 * smoothstep(0.05, 0.60, -dot(V, uKeyDir));
    vec3 col = lobesFast(T, V, uKeyDir, bR) * uKeyColor * sKey * wrapK * uSpecScale * 0.42 * thru
             + lobesFast(T, V, uFillDir, bR * 1.6) * uFillColor * 0.24 * ao * uSpecScale
             + alb * (uKeyColor * wrapK * sKey * 0.19 + uFillColor * 0.11 * ao)
             + (alb * 0.52 + vec3(0.008)) * uAmbient * ao;
    // P11 X104 / P13 softened base sky sheen so dark crowns never read as a smooth plastic helmet
    float ths = dot(T, uSkyH);
    float ks = max(0.0, 1.0 - ths * ths);
    ks *= ks; ks *= ks; ks *= ks;
    float interior = smoothstep(0.004, 0.015, aHl.x) * aHl.y;
    col += vec3(0.95, 0.97, 1.0) * (uEnvSpec * 0.26 * uScalpSheen * uAmbient * ks * ao * uSpecScale * interior);
    col = ACESFilm(max(col, vec3(0.0)));
    vec3 s1 = sqrt(clamp(col, 0.0, 1.0));
    vCol = s1 * (1.135 - 0.135 * s1);
    vObj = aPos; vNrm = aNrm; vFlow = aFlow; vHl = aHl;
    gl_Position = uVP * w;
}
