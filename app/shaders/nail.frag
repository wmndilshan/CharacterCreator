#version 330 core
// Nail plate: translucent horn over a pink bed, pale half moon, white free edge; polish and clear coat on top.
in vec3 vPos, vNrm, vToCam, vUv;
out vec4 FragColor;
uniform vec3 uSkin;             // linear
uniform vec4 uNailColor[2];     // linear polish colour, amount
uniform vec4 uNailLook[2];      // gloss, white tip, length (mm)
uniform vec3 uKeyDir, uKeyColor, uFillDir, uFillColor, uRimDir, uRimColor;
uniform float uAmbientStrength;
#include "cc_lighting.glsl"

void main() {
    int k = vUv.z > 0.5 ? 1 : 0;
    vec4 col = uNailColor[k], look = uNailLook[k];
    vec3 V = normalize(vToCam), N = normalize(vNrm);
    bool under = dot(N, V) < 0.0;
    if (under) N = -N;
    float u = vUv.x, v = vUv.y;
    // fine ridges from cuticle to tip
    float ridge = sin(u * 34.0) * 0.5 + sin(u * 57.0 + 1.3) * 0.5;
    vec3 bed = mix(uSkin, vec3(0.62, 0.33, 0.29) * (0.55 + dot(uSkin, vec3(0.6))), 0.45) * (1.0 + 0.012 * ridge);
    float moon = (1.0 - smoothstep(0.10, 0.17, v + 0.10 * u * u)) * 0.45;
    vec3 a = mix(bed, vec3(0.74, 0.66, 0.60), moon);
    float smile = 1.0 + 0.10 * u * u;                                   // the free edge starts in a curve
    float freeE = smoothstep(smile - 0.05, smile + 0.03, v);
    a = mix(a, mix(vec3(0.66, 0.57, 0.48), vec3(0.88, 0.86, 0.82), look.y), freeE * (0.55 + 0.45 * look.y));
    a *= mix(0.62, 1.0, smoothstep(0.0, 0.07, v)) * mix(0.72, 1.0, smoothstep(0.0, 0.10, 1.0 - abs(u)));   // edge under the skin fold
    float paint = under ? 0.0 : col.a * smoothstep(0.015, 0.05, v) * smoothstep(0.0, 0.05, 1.0 - abs(u));
    a = mix(a, col.rgb, paint);
    float rough = mix(0.62, 0.13, look.x) * mix(1.15, 1.0, paint);
    float a2 = max(rough * rough * rough * rough, 4e-4);
    vec3 dir[3] = vec3[3](normalize(uKeyDir), normalize(uFillDir), normalize(uRimDir));
    vec3 lc[3] = vec3[3](uKeyColor, uFillColor, uRimColor);
    float vis = ccKeyShadow(vPos, N, dir[0]), ndv = max(dot(N, V), 1e-3);
    vec3 c = mix(vec3(0.18, 0.16, 0.16), vec3(0.32, 0.34, 0.38), 0.5 * N.y + 0.5) * a * uAmbientStrength;
    for (int i = 0; i < 3; ++i) {
        float nl = dot(N, dir[i]);
        vec3 H = normalize(dir[i] + V);
        float nh = max(dot(N, H), 0.0), d = nh * nh * (a2 - 1.0) + 1.0;
        float F = 0.045 + 0.955 * pow(1.0 - max(dot(V, H), 0.0), 5.0);
        float spec = a2 / (3.14159 * d * d) * F * 0.25 / max(ndv * 0.6 + 0.1, 0.1) * max(nl, 0.0);
        float wrap = clamp((nl + 0.25) / 1.25, 0.0, 1.0);
        c += (a / 3.14159 * wrap + vec3(min(spec, 3.0))) * lc[i] * (i == 0 ? vis : 1.0);
    }
    c += a * 0.02 + vec3(0.05) * look.x * pow(1.0 - ndv, 4.0);
    c = ccToneMap(c);
    vec3 s = sqrt(clamp(c, 0.0, 1.0));
    FragColor = vec4(uOutputSrgb != 0 ? ccLinearToSrgb(c) : s * (1.135 - 0.135 * s), 1.0);
}
