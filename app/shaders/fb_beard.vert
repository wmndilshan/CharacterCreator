#version 330 core

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aTan;
layout(location = 2) in vec4 aData; // hair: x side (+-1, +-2 grey), y u (0..1), z layer 0..15 + seed, w width (m)
                                    // undercoat: z hair density (0..1), w hair length (m)
layout(location = 3) in vec3 aNrm;  // skin normal at the root

uniform mat4 uModel;
uniform mat4 uVP;
uniform mat3 uNormMat;
uniform vec3 uCamPos;
uniform vec2 uViewport;
uniform float uFocalY;
uniform float uWidthMul;
uniform float uAlphaMul;   // facial hair: opacity gain (stubble is mostly sub-pixel)
uniform float uAlphaMax;

uniform vec3 uKeyDir;
uniform vec3 uKeyColor;
uniform vec3 uFillDir;
uniform vec3 uFillColor;
uniform vec3 uRimDir;
uniform vec3 uRimColor;
uniform float uAmbient;

uniform vec3 uSigma;
uniform vec3 uSigmaGrey;
uniform float uLengthM;
uniform vec3 uTintColor;
uniform int uMultiply;     // 1: undercoat; the colour is the transmittance through the hair layer
uniform int uToneMapLegacy;   // 0 (default): hue-preserving display mapping (cc_lighting.glsl ccToneMap), 1: legacy per channel

out vec4 vColAlpha;
out float vCross;

vec3 fastExpNeg3(vec3 z) {
    vec3 t = vec3(1.0) - clamp(z * 0.0625, vec3(0.0), vec3(1.0));
    t *= t; t *= t; t *= t; t *= t;
    return t;
}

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

void main() {
    if (uMultiply == 1) {
        vec4 wp = uModel * vec4(aPos, 1.0);
        gl_Position = uVP * wp;
        // the undercoat of a short patch is thinner than that of the full length; grazing views look through more hair
        float n = aData.w / max(uLengthM, 1e-5);
        vColAlpha = vec4(uTintColor, uAlphaMul * aData.z * mix(0.55, 1.0, clamp(n, 0.0, 1.0)));
        vCross = 0.0;
        return;
    }
    vec3 P = (uModel * vec4(aPos, 1.0)).xyz;
    vec3 T = normalize(uNormMat * aTan);

    vec4 cp = uVP * vec4(P, 1.0);
    vec4 ct = uVP * vec4(P + T * 0.001, 1.0);
    vec2 sp = cp.xy / max(cp.w, 1e-5);
    vec2 st = ct.xy / max(ct.w, 1e-5);
    vec2 d = (st - sp) * uViewport;
    float dl = length(d);
    vec2 dir = dl > 1e-5 ? (d / dl) : vec2(1.0, 0.0);
    vec2 nrm = vec2(-dir.y, dir.x);

    float wPx = (aData.w * uWidthMul * uFocalY) / max(cp.w, 1e-4);
    float wDrawPx = max(wPx, 0.90);
    float coverage = clamp((wPx / wDrawPx) * 1.45, 0.0, 1.0);

    cp.xy += nrm * sign(aData.x) * (0.5 * wDrawPx) * (2.0 / uViewport) * cp.w;
    gl_Position = cp;

    float u = aData.y;
    float layer = floor(aData.z) / 15.0, seed = fract(aData.z);
    bool grey = abs(aData.x) > 1.5;
    float lenK = smoothstep(0.002, 0.010, uLengthM);
    // a longer hair leaves the skin inside the coat: only stubble fades in at its root
    float rootEnv = mix(mix(0.45, 0.80, lenK), 1.0, smoothstep(0.0, 0.25, u));
    float tipFade = 1.0 - mix(0.55, 0.80, lenK) * smoothstep(0.55, 1.0, u);
    float aOut = clamp(coverage * rootEnv * tipFade * uAlphaMul, 0.0, uAlphaMax);

    vec3 V = normalize(uCamPos - P);
    vec3 N = normalize(uNormMat * aNrm);
    vec3 albedo = fastExpNeg3((grey ? uSigmaGrey : uSigma) * (0.95 + 0.45 * seed));

    // fibre lighting (Kajiya-Kay diffuse, two shifted Marschner-like lobes) over the coat lit as a volume: the skin
    // normal gives the beard its form, the depth in the coat its self-shadowing
    float tk = dot(T, uKeyDir), tf = dot(T, uFillDir), tr = dot(T, uRimDir);
    float sinK = sqrt(max(0.0, 1.0 - tk * tk)), sinF = sqrt(max(0.0, 1.0 - tf * tf)), sinR = sqrt(max(0.0, 1.0 - tr * tr));
    float wrapK = mix(0.12, 1.0, clamp(dot(N, uKeyDir) * 0.6 + 0.4, 0.0, 1.0));
    float wrapF = mix(0.30, 1.0, clamp(dot(N, uFillDir) * 0.5 + 0.5, 0.0, 1.0));
    float wrapR = clamp(dot(N, uRimDir) * 0.8 + 0.2, 0.0, 1.0);
    float height = clamp(layer * mix(0.35, 1.0, u) + 0.25 * u, 0.0, 1.0);
    float ao = mix(1.0, mix(0.34, 1.12, smoothstep(0.0, 0.85, height)), lenK) * mix(0.72, 1.0, smoothstep(0.0, 0.35, u));

    vec3 Ts = normalize(T + N * 0.06 * (seed - 0.5));
    vec3 Hk = normalize(uKeyDir + V);
    float th1 = dot(normalize(Ts - N * 0.05), Hk), th2 = dot(normalize(Ts + N * 0.10), Hk);
    float s1 = pow(max(0.0, 1.0 - th1 * th1), 45.0), s2 = pow(max(0.0, 1.0 - th2 * th2), 12.0);
    vec3 spec = vec3(0.055) * s1 + mix(sqrt(albedo), vec3(dot(sqrt(albedo), vec3(0.333))), 0.7) * 0.075 * s2;      // gloss of dark hair is grey, not red

    vec3 lin = albedo * (uKeyColor * sinK * wrapK * 0.36 + uFillColor * sinF * wrapF * 0.22 + vec3(uAmbient * 0.38))
             + uKeyColor * spec * wrapK * (0.45 + 0.9 * seed)
             + uRimColor * (albedo * 0.35 + 0.030) * sinR * sinR * wrapR;
    lin *= ao;
    vec3 q1 = sqrt(ACESFilm(max(lin, vec3(0.0))));
    vec3 srgb = q1 * (1.135 - 0.135 * q1);
    vColAlpha = vec4(srgb, aOut);
    vCross = sign(aData.x);
}
