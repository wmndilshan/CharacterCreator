#version 330 core
// P7 scalp base: per-fragment hairline. Object-space pattern (moves with the head):
//  - irregular hairline: the signed distance is perturbed by ~8 mm value noise (+-uHlJitter)
//  - transition zone: individual hair strokes (columns across the growth direction, segments along it) whose
//    presence probability follows the follicle density ramp, so skin shows between hairs near the edge
//  - inside: per-column fibre striation instead of a flat painted cap
in vec3 vObj;
in vec3 vNrm, vFlow;
in vec2 vHl;
in vec3 vCol;
out vec4 FragColor;
uniform int uDepthOnly;   // P10 X86: depth prepass (opaque-interior triangles, chosen at upload)

uniform float uHlInner;    // m: distance inside the hairline where coverage is complete
uniform float uHlOuter;    // m: (negative) distance outside the hairline where the last strokes end
uniform vec3 uPart;        // parting: x, head centre z, on
uniform float uHlJitter;   // m: amplitude of hairline irregularity
uniform float uColFreq;    // P7 lattice parameters, unused since P9 X73 (kept so the uniform API is unchanged)
uniform float uSegFreq;    // segments per metre along the flow (stroke length)
uniform float uStriate;    // inside fibre contrast

float h31(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yzx + 33.33);
    return fract((p.x + p.y) * p.z);
}
float vnoise(vec3 p) {
    vec3 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = mix(mix(h31(i), h31(i + vec3(1, 0, 0)), f.x), mix(h31(i + vec3(0, 1, 0)), h31(i + vec3(1, 1, 0)), f.x), f.y);
    float b = mix(mix(h31(i + vec3(0, 0, 1)), h31(i + vec3(1, 0, 1)), f.x), mix(h31(i + vec3(0, 1, 1)), h31(i + vec3(1, 1, 1)), f.x), f.y);
    return mix(a, b, f.z);
}

// P9 X73: follicle strokes by continuous stochastic placement (X111: sin-less ALU hash, zero Gen6 Math-Box SIN sends).
vec3 h33(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.xxy + p.yxx) * p.zyx);
}

void main() {
    if (uDepthOnly != 0) { FragColor = vec4(0.0); return; }
    float px = max(length(fwidth(vObj)), 1e-5);           // metres per pixel (uniform control flow)
    float edgeAux = smoothstep(0.015, 0.72, vHl.y);
    if (vHl.y < 0.015 || vHl.x + 1.16 * uHlJitter <= uHlOuter) { FragColor = vec4(0.0); return; }
    vec3 N = normalize(vNrm);
    vec3 T = vFlow - N * dot(vFlow, N);
    T *= inversesqrt(max(dot(T, T), 1e-10));
    vec3 B = cross(N, T);

    // irregular hairline (single-octave fast value noise + fine hash). P10 X87: interior skips noise completely.
    float dens = edgeAux, sd = vHl.x;
    if (vHl.x <= uHlInner) {
        // the irregularity fades out toward the full base: it met it in a step, a hard scalloped edge behind the first hairs
        sd = vHl.x + uHlJitter * (1.0 - smoothstep(0.5 * (uHlOuter + uHlInner), uHlInner, vHl.x)) * ((vnoise(vObj * 125.0) - 0.5) * 1.65 + (h31(floor(vObj * 340.0)) - 0.5) * 0.45);
        dens = min(edgeAux, smoothstep(uHlOuter, uHlInner, sd));
        if (dens <= 1e-5) { FragColor = vec4(0.0); return; }
        dens = dens * sqrt(dens);
    }
    if (uPart.z > 0.5) {      // skin shows along a parting (the curve of Groom.hpp partWobble), closing toward the crown
        float dx = abs(vObj.x - uPart.x - 0.0011 * sin(vObj.z * 95.0) - 0.0005 * sin(vObj.z * 260.0 + 1.0)) + 0.0010 * (vnoise(vObj * 700.0) - 0.5);
        float w = smoothstep(uPart.y + 0.002, uPart.y + 0.030, vObj.z);
        dens *= mix(1.0, 0.42 + 0.58 * smoothstep(0.0, 0.0017, dx), w);
    }
    float a;
    if (dens > 0.995) {
        a = 1.0;
    } else {
        // 9-step flow-aligned stochastic follicle march (3x fewer Gen6 SIMD16 iterations vs P12's 26-step loop)
        const float cell = 0.00075;
        const float invCell = 1.0 / cell;
        const float stepL = 0.00058;
        float invPx = 1.0 / px;
        float L = mix(0.0022, 0.0072, dens);
        float halfW = 0.000038;
        float wDraw = max(halfW, 0.5 * px);
        float wAlpha = min(1.0, halfW / wDraw);
        float trans = 1.0;
        vec3 baseCell = vObj * invCell;
        vec3 stepCell = T * (stepL * invCell);
        vec3 lastCell = vec3(-1e9);
        for (int k = 0; k < 9; ++k) {
            vec3 c = floor(baseCell - stepCell * float(k));
            if (c == lastCell) continue;
            lastCell = c;
            vec3 r = h33(c);
            if (r.z > dens * 1.18) continue;
            vec3 dq = vObj - (c + r) * cell;
            dq -= N * dot(dq, N);
            float along = dot(dq, T), across = abs(dot(dq, B));
            float Lk = L * (0.65 + 0.70 * fract(r.x * 7.13));
            if (along < -0.0002 || along > Lk) continue;
            float cov = clamp((wDraw - across) * invPx + 0.5, 0.0, 1.0) * wAlpha;
            cov *= 1.0 - smoothstep(0.50 * Lk, Lk, along);
            trans *= 1.0 - cov;
            if (trans < 0.02) break;
        }
        a = (1.0 - trans) * smoothstep(uHlOuter - 0.0030, uHlOuter + 0.0010, sd);
        // between the strokes the skin darkens slowly and unevenly, with the roots under it: a steep step here was a painted cap
        float root = 0.60 + 0.8 * vnoise(vObj * vec3(900.0));
        a = max(a, clamp(mix(0.40, 1.0, dens) * dens * mix(root, 1.0, dens), 0.0, 1.0));
    }
    a *= edgeAux;
    if (a < 0.004) { FragColor = vec4(0.0); return; }
    // Branch-free, ALU-only directional fibre striation (replaces 8-tap 3D vnoise on every opaque scalp fragment)
    float acrossCoord = dot(vObj, B) * 620.0;
    float alongCoord = dot(vObj, T) * 42.0;
    float wave = abs(fract(acrossCoord + h31(floor(vec3(acrossCoord * 0.25, alongCoord, 1.7))) * 0.7) * 2.0 - 1.0) - 0.5;
    float stri = 1.0 + uStriate * 1.15 * wave;
    vec3 col = vCol * stri;
    FragColor = vec4(col * a, a);
}
