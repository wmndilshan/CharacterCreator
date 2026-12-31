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
    // Longitudinal keratin micro-ridges (subtle surface normal perturbation + tiny tonal variation)
    float ridge = sin(u * 38.0) * 0.5 + sin(u * 67.0 + 1.3) * 0.5;
    float dRidge = cos(u * 38.0) * 0.5 + cos(u * 67.0 + 1.3) * 0.5;
    vec3 bed = uSkin * vec3(1.07, 0.98, 1.02) * mix(vec3(1.06, 1.05, 1.05), vec3(1.0, 0.93, 0.93), smoothstep(0.1, 0.8, v)) * (1.0 + 0.012 * ridge);
    float moonAmt = (k == 1) ? 0.10 : 0.30;
    float moon = (1.0 - smoothstep(0.09, 0.18, v + 0.11 * u * u)) * moonAmt;
    vec3 a = mix(bed, mix(bed, vec3(0.76, 0.70, 0.65), 0.55), moon);
    float smile = 0.98 + 0.11 * u * u;                                   // natural curved onychodermal band
    float freeE = smoothstep(smile - 0.06, smile + 0.04, v);
    vec3 tipCol = mix(uSkin * vec3(1.18, 1.12, 1.05), vec3(0.84, 0.81, 0.76), clamp(0.30 + 0.70 * look.y, 0.0, 1.0));
    a = mix(a, tipCol, freeE * (0.48 + 0.42 * look.y));
    // Soft cuticle & lateral nail-fold contact AO so the plate seats cleanly in the finger/toe bed
    a *= mix(0.50, 1.0, smoothstep(0.0, 0.09, v)) * mix(0.55, 1.0, smoothstep(0.0, 0.14, 1.0 - abs(u)));
    float paint = under ? 0.0 : col.a * smoothstep(0.02, 0.07, v) * smoothstep(0.0, 0.07, 1.0 - abs(u));
    a = mix(a, col.rgb, paint);
    vec3 T = normalize(cross(abs(N.y) < 0.95 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), N));
    N = normalize(N + T * (0.018 * dRidge * (1.0 - 0.6 * paint)));
    float rough = mix(0.46, 0.11, look.x) * mix(1.12, 0.92, paint);
    float a2 = max(rough * rough * rough * rough, 4e-4);
    vec3 dir[3] = vec3[3](normalize(uKeyDir), normalize(uFillDir), normalize(uRimDir));
    vec3 lc[3] = vec3[3](uKeyColor, uFillColor, uRimColor);
    float vis = ccKeyShadow(vPos, N, dir[0]), ndv = max(dot(N, V), 1e-3);
    vec3 c = mix(vec3(0.18, 0.16, 0.16), vec3(0.32, 0.34, 0.38), 0.5 * N.y + 0.5) * a * uAmbientStrength;
    for (int i = 0; i < 3; ++i) {
        float nl = dot(N, dir[i]);
        vec3 H = normalize(dir[i] + V);
        float nh = max(dot(N, H), 0.0), d = nh * nh * (a2 - 1.0) + 1.0;
        float F = 0.042 + 0.958 * pow(1.0 - max(dot(V, H), 0.0), 5.0);
        float spec = a2 / (3.14159 * d * d) * F * 0.25 / max(ndv * 0.6 + 0.1, 0.1) * max(nl, 0.0);
        float wrap = clamp((nl + 0.28) / 1.28, 0.0, 1.0);
        c += (a / 3.14159 * wrap + vec3(min(spec, 3.0))) * lc[i] * (i == 0 ? vis : 1.0);
    }
    // Karis 2014 studio room + softbox wet keratin clearcoat reflection (replaces fake emissive floor)
    vec3 R = reflect(-V, N);
    vec4 q = rough * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
    float a004 = min(q.x * q.x, exp2(-9.28 * ndv)) * q.x + q.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + q.zw;
    vec3 room = mix(vec3(0.10, 0.09, 0.09), vec3(0.62, 0.66, 0.74), smoothstep(-0.35, 0.85, R.y));
    float softbox = pow(max(dot(R, dir[0]), 0.0), 22.0) * vis;
    float foldAO = mix(0.45, 1.0, smoothstep(0.0, 0.16, v)) * mix(0.55, 1.0, smoothstep(0.0, 0.20, 1.0 - abs(u)));
    c += (room * 1.15 + uKeyColor * (softbox * 0.75)) * (0.045 * ab.x + min(ab.y, 0.55)) * uAmbientStrength * (0.55 + 0.45 * look.x) * foldAO;
    c = ccToneMap(c);
    vec3 s = sqrt(clamp(c, 0.0, 1.0));
    FragColor = vec4(uOutputSrgb != 0 ? ccLinearToSrgb(c) : s * (1.135 - 0.135 * s), 1.0);
}
