#version 330 core

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aTan;
layout(location = 2) in vec4 aData; // x: side (-1/+1), y: u (0..1), z: seed, w: widthM

uniform mat4 uModel;
uniform mat4 uVP;
uniform mat3 uNormMat;
uniform vec3 uCamPos;
uniform vec2 uViewport;
uniform float uFocalY;
uniform float uWidthMul;

uniform vec3 uKeyDir;
uniform vec3 uKeyColor;
uniform vec3 uFillDir;
uniform vec3 uFillColor;
uniform vec3 uRimDir;
uniform vec3 uRimColor;
uniform float uAmbient;

uniform vec3 uSigma;
uniform vec3 uTintColor;
uniform float uTintMix;

out vec4 vColAlpha;
out float vCross;
flat out float vShade;

vec3 fastExpNeg3(vec3 z) {
    vec3 t = vec3(1.0) - clamp(z * 0.0625, vec3(0.0), vec3(1.0));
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

void main() {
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
    float coverage = clamp(wPx / wDrawPx, 0.0, 1.0);

    cp.xy += nrm * aData.x * (0.5 * wDrawPx) * (2.0 / uViewport) * cp.w;
    gl_Position = cp;

    float u = aData.y;
    // Seeds from 2 up mark the soft shade between the hairs. No branch here: Mesa's compiler for the HD 2000 loses the
    // hairs' alpha when it is written inside an if.
    float shade = step(1.5, aData.z);
    float seed = aData.z - 2.0 * shade;
    float rootEnv = mix(0.45, 1.0, smoothstep(0.0, 0.16, u));       // the root is under the skin's surface: it fades in
    float tipFade = 1.0 - 0.92 * smoothstep(0.35, 1.0, u);      // a brow hair thins out over most of its length
    float hairA = coverage * (0.55 + 0.35 * seed) * rootEnv * tipFade;       // no two are equally dark: a brow is not one shape
    float shadeA = 0.090 * smoothstep(0.0, 0.25, u) * (1.0 - smoothstep(0.55, 1.0, u)) * min(1.0, wPx * 0.5);
    float aOut = mix(hairA, shadeA, shade);
    vCross = aData.x;
    vShade = shade;

    vec3 V = normalize(uCamPos - P);
    vec3 albedo = mix(fastExpNeg3(uSigma * (1.95 + 0.50 * seed)), uTintColor, uTintMix);

    float tk = dot(T, uKeyDir), tf = dot(T, uFillDir);
    float sinK = sqrt(max(0.0, 1.0 - tk * tk));
    float sinF = sqrt(max(0.0, 1.0 - tf * tf));

    // Soft satin eyebrow cuticle sheen (warm-tinted, low glare so dark brows never frost white)
    vec3 Hk = normalize(uKeyDir + V);
    float th = dot(T, Hk);
    float sinH = sqrt(max(0.0, 1.0 - th * th));
    vec3 specTint = mix(albedo, vec3(0.34, 0.24, 0.17), 0.38);
    float s2 = sinH * sinH;
    float s4 = s2 * s2;
    float s16 = s4 * s4 * s4 * s4;
    float specK = (s16 * s4) * 0.032;

    float rootAO = mix(0.58, 1.0, smoothstep(0.0, 0.32, u)) * (0.84 + 0.32 * seed);
    vec3 lin = (albedo * (uKeyColor * sinK * 0.30 + uFillColor * sinF * 0.20 + vec3(uAmbient * 0.38))
                + uKeyColor * specTint * specK) * rootAO;
    vec3 s1 = sqrt(ACESFilm(max(lin, vec3(0.0))));
    vec3 srgb = s1 * (1.135 - 0.135 * s1);
    vColAlpha = vec4(srgb, aOut);
}
