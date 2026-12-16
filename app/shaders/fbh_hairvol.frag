#version 330 core
// Opus-HP P3 hair-mass volume. Few 1-2 px interactive strands leave see-through gaps, so dense curly/afro hair
// read as wire. This pass ray-marches the simulated hair DENSITY volume (alpha of the 32^3 light volume, rebuilt
// from the guides every update) and composites a soft, self-shadowed hair mass under the strands. Rays stop at
// the skin using the head SDF, so the volume never paints over the face. Cost: fragment-only, no vertices.
in vec3 vWorld;
layout(location = 0) out vec4 FragColor;
layout(location = 1) out float HairDepth;   // window depth of the first dense sample
uniform mat4 uVP;

uniform vec3 uCamPos;
uniform vec3 uVolMin, uVolMax;
uniform sampler3D uLightVol;          // r key transmittance, g rim, b AO, a normalised density
uniform sampler3D uHeadSdfVol;        // head-local SDF, a = (d + bias) / span
uniform mat4 uHeadInvModel;
uniform vec3 uHeadUnionMin, uHeadUnionMax;
uniform float uVolScale, uVolOff, uSdfSpan, uSdfBias;
uniform vec3 uKeyColor, uFillColor;
uniform float uAmbient;
uniform vec3 uSigma;                  // melanin absorption (same as scalp base)
uniform float uDensityScale;          // optical depth per metre at density 1
uniform float uDensityLo;             // density below this is empty space (wisps stay strand-only)
uniform float uLockFreq;              // lock-scale breakup frequency (1/m)
uniform float uOpacityMax;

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
    vec3 ro = uCamPos;
    vec3 rd = normalize(vWorld - uCamPos);
    vec3 inv = 1.0 / rd;
    vec3 t0 = (uVolMin - ro) * inv, t1 = (uVolMax - ro) * inv;
    vec3 tmin = min(t0, t1), tmax = max(t0, t1);
    float tn = max(max(max(tmin.x, tmin.y), tmin.z), 0.0);
    float tf = min(min(tmax.x, tmax.y), tmax.z);
    HairDepth = 1.0;
    if (tf <= tn) { FragColor = vec4(0.0); return; }

    const int STEPS = 24;
    float dt = (tf - tn) / float(STEPS);
    // per-pixel jitter (interleaved gradient noise) hides slice banding
    float jit = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    vec3 ext = max(uVolMax - uVolMin, vec3(1e-4));
    vec3 invUnion = 1.0 / max(uHeadUnionMax - uHeadUnionMin, vec3(1e-4));
    vec3 alb = fastExpNeg3(uSigma * 1.55);
    float T = 1.0;
    vec3 C = vec3(0.0);
    for (int i = 0; i < STEPS; ++i) {
        vec3 p = ro + rd * (tn + (float(i) + jit) * dt);
        // stop at the skin (head SDF, head-local)
        vec3 qh = (uHeadInvModel * vec4(p, 1.0)).xyz;
        vec3 us = (qh - uHeadUnionMin) * invUnion;
        if (all(greaterThan(us, vec3(0.0))) && all(lessThan(us, vec3(1.0)))) {
            float sd = texture(uHeadSdfVol, us * uVolScale + uVolOff).a * uSdfSpan - uSdfBias;
            // conservative stop (P5 X45): within half a step of any skin. With ~1 cm steps a ray skipped the
            // few-mm-thick auricle and painted the hair behind it over the ear as jittered dark spots
            if (sd < max(0.0015, 0.5 * dt)) break;
        }
        vec4 lv = texture(uLightVol, (p - uVolMin) / ext);
        float d = max(lv.a - uDensityLo, 0.0) / (1.0 - uDensityLo);
        if (d <= 0.0) continue;
        // lock-scale breakup: soft cells so the mass reads as clumped locks, not fog
        vec3 q = p * uLockFreq;
        float lock = 0.55 + 0.45 * (sin(q.x + 1.7 * sin(q.y * 0.83)) * sin(q.y + 1.3 * sin(q.z * 0.71)) * sin(q.z + 1.1 * sin(q.x * 0.67)));
        float sigma = uDensityScale * d * lock;
        float a = 1.0 - exp(-sigma * dt);
        if (HairDepth >= 1.0 && T * a > 0.02) {
            vec4 cp = uVP * vec4(p, 1.0);
            HairDepth = clamp(cp.z / cp.w * 0.5 + 0.5, 0.0, 1.0);
        }
        vec3 lit = alb * (uKeyColor * lv.r * 0.20 + uFillColor * 0.10 * lv.b) + (alb * 0.52 + vec3(0.009)) * uAmbient * lv.b;
        C += T * a * lit;
        T *= (1.0 - a);
        if (T < 0.03) break;
    }
    float A = (1.0 - T) * uOpacityMax;
    if (A < 0.004) { FragColor = vec4(0.0); HairDepth = 1.0; return; }
    vec3 col = ACESFilm(max(C / max(1.0 - T, 1e-4), vec3(0.0)));
    vec3 s1 = sqrt(clamp(col, 0.0, 1.0));
    col = s1 * (1.135 - 0.135 * s1);
    FragColor = vec4(col * A, A);
}
