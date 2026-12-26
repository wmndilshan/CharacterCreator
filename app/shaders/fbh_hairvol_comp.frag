#version 330 core
// composite the low-resolution hair-mass volume (premultiplied RGBA) over the frame.
// The volume is a smooth 1/8-resolution field on ~1 cm cells: composited as it is, its thin fringe reads as dark fog around
// the hair. Hair ends in curls, not in fog, so the fringe is resolved here at full resolution: the opacity is thresholded
// against a curl-sized cell pattern fixed to the head, which leaves solid mass inside and separate tufts at the outline.
in vec2 vUV;
out vec4 FragColor;
uniform sampler2D uVolTex;
uniform sampler2D uVolDepth;   // window depth of the first dense sample (1 = empty)
uniform mat4 uInvVP, uHeadInv;

float hash(vec3 p) {
    p = fract(p * 0.3183099 + vec3(0.1, 0.17, 0.13));
    p *= 17.0;
    return fract(p.x * p.y * p.z * (p.x + p.y + p.z));
}
float vnoise(vec3 x) {
    vec3 i = floor(x), f = fract(x);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(mix(hash(i), hash(i + vec3(1, 0, 0)), f.x), mix(hash(i + vec3(0, 1, 0)), hash(i + vec3(1, 1, 0)), f.x), f.y),
               mix(mix(hash(i + vec3(0, 0, 1)), hash(i + vec3(1, 0, 1)), f.x), mix(hash(i + vec3(0, 1, 1)), hash(i + vec3(1, 1, 1)), f.x), f.y), f.z);
}
void main() {
    vec4 c = texture(uVolTex, vUV);
    if (c.a < 0.30) discard;
    // nearest-of-2x2 depth: hair in front of the body keeps its edge, hair behind it is fully hidden
    ivec2 sz = textureSize(uVolDepth, 0);
    vec2 t = vUV * vec2(sz) - 0.5;
    ivec2 i0 = clamp(ivec2(floor(t)), ivec2(0), sz - 1), i1 = clamp(i0 + 1, ivec2(0), sz - 1);
    float d = min(min(texelFetch(uVolDepth, i0, 0).r, texelFetch(uVolDepth, ivec2(i1.x, i0.y), 0).r),
                  min(texelFetch(uVolDepth, ivec2(i0.x, i1.y), 0).r, texelFetch(uVolDepth, i1, 0).r));
    if (d >= 1.0) discard;
    gl_FragDepth = d;
    vec4 w = uInvVP * vec4(vec3(vUV, d) * 2.0 - 1.0, 1.0);
    vec3 q = (uHeadInv * vec4(w.xyz / w.w, 1.0)).xyz;
    q += 0.0016 * sin(q.yzx * 900.0);
    float cell = 0.62 * vnoise(q * 330.0) + 0.38 * vnoise(q * 820.0);
    // tufts start where the mass is already half dense: thinner ones lay on the forehead as separate dark flakes
    float a = smoothstep(-0.14, 0.14, c.a - mix(0.66, 0.92, cell)) * smoothstep(0.52, 0.74, c.a);
    a = max(a, smoothstep(0.80, 0.90, c.a)) * c.a;
    if (a < 0.01) discard;
    // the same cells light the mass inside: raised tufts catch light, the gaps between them are deep
    FragColor = vec4(c.rgb / c.a * mix(0.55, 1.30, cell), 1.0) * a;
}
