#version 330 core
// Opus-HP P6 guide-driven hair cards: quad strips spanning neighbouring SIMULATED guides (positions read from the
// same guide buffer the strands use), so the hair mass follows physics/wind exactly and fills the gaps between
// the few strands the HD 2000 can afford, with a silhouette bounded by real guides (no density-volume halo).
// Lighting is evaluated HERE, per guide point (P6 iteration 4): per-fragment lighting made the cards fill-bound.
layout(location = 0) in vec4 aCard;   // x: TBO point index (guide*M+k), y: across-card v (0/1), z: along u (0..1), w: pair seed
uniform samplerBuffer uGuides;        // per point: [2i] = world pos (w: clearance), [2i+1] = frame quat
uniform mat4 uVP;
uniform int uM;
uniform vec3 uCamPos;
uniform vec3 uKeyDir, uKeyColor, uFillColor;
uniform float uAmbient;
uniform vec3 uSigma;
uniform sampler3D uLightVol;
uniform vec3 uVolMin, uVolMax;
uniform float uShadowStrength;
uniform float uSpecK;
out vec3 vCol;
out vec3 vCard;                       // v, u, seed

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
    int idx = int(aCard.x + 0.5);
    vec3 P = texelFetch(uGuides, 2 * idx).xyz;
    int iN = (aCard.z < 0.9999) ? idx + 1 : idx;
    int iP = (aCard.z > 0.0001) ? idx - 1 : idx;
    vec3 T = normalize(texelFetch(uGuides, 2 * iN).xyz - texelFetch(uGuides, 2 * iP).xyz + vec3(1e-6));
    vec3 V = normalize(uCamPos - P);
    vec3 uvw = clamp((P - uVolMin) / max(uVolMax - uVolMin, vec3(1e-4)), 0.0, 1.0);
    vec4 lv = textureLod(uLightVol, uvw, 0.0);
    float sKey = mix(1.0, lv.r, uShadowStrength);
    float ao = mix(1.0, lv.b, uShadowStrength);
    vec3 alb = fastExpNeg3(uSigma * 1.55);
    vec3 L = uKeyDir;
    float TL = dot(T, L), TV = dot(T, V);
    float sinTL = sqrt(max(0.0, 1.0 - TL * TL)), sinTV = sqrt(max(0.0, 1.0 - TV * TV));
    float diff = mix(0.25, 1.0, sinTL);
    float c1 = max(TL * TV + sinTL * sinTV, 0.0);
    float c1_2 = c1 * c1; float c1_4 = c1_2 * c1_2; float c1_16 = c1_4 * c1_4;
    float spec1 = (c1_16 * c1_16 * c1_16 * c1_16 * c1_16) * uSpecK;
    float c2 = max(TL * TV + sinTL * sinTV * 0.98 - 0.06, 0.0);
    float c2_2 = c2 * c2; float c2_4 = c2_2 * c2_2; float c2_16 = c2_4 * c2_4;
    float spec2 = (c2_16 * c2_4 * c2_2) * uSpecK * 0.6;
    vec3 col = alb * (uKeyColor * diff * sKey * 0.20 + uFillColor * 0.10 * ao)
             + (uKeyColor * mix(alb * 3.0, vec3(1.0), 0.35) * spec1 + alb * uKeyColor * spec2 * 4.0) * sKey
             + (alb * 0.52 + vec3(0.009)) * uAmbient * ao;
    col = ACESFilm(max(col, vec3(0.0)));
    vec3 s1 = sqrt(clamp(col, 0.0, 1.0));
    vCol = s1 * (1.135 - 0.135 * s1);
    vCard = aCard.yzw;
    gl_Position = uVP * vec4(P, 1.0);
}
