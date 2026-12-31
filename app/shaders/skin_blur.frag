#version 330 core
// light spreading under the skin, one direction at a time (Jimenez et al. 2015, Separable Subsurface Scattering): red travels
// millimetres, blue hardly any. The width is in millimetres of skin at any distance; a jump in depth is another surface.
// No branches and explicit mip levels, for old GPUs.
in vec2 vUv;
uniform sampler2D uSrc;
uniform sampler2D uLight;   // the first pass's input: its shadow goes along unblurred
uniform vec2 uDir;          // texture units per metre at 1 m, along this pass
uniform vec2 uTexel;
uniform float uFirst;
uniform vec4 uKernel[8];    // rgb weight, metres; [0] the centre, the others count on both sides
out vec4 FragColor;
vec4 src(vec2 uv) { vec4 s = textureLod(uSrc, uv, 0.0); return vec4(mix(s.rgb, s.rrr, uFirst), s.a); }
void main() {
    vec4 c = src(vUv), l = textureLod(uLight, vUv, 0.0);
    // one texel past the outline takes its neighbour's depth, so that the full-size picture finds light there
    vec4 n = max(max(textureLod(uLight, vUv + vec2(uTexel.x, 0.0), 0.0), textureLod(uLight, vUv - vec2(uTexel.x, 0.0), 0.0)),
                 max(textureLod(uLight, vUv + vec2(0.0, uTexel.y), 0.0), textureLod(uLight, vUv - vec2(0.0, uTexel.y), 0.0)));
    float inside = step(1e-4, l.a), z = mix(n.a, l.a, inside);
    vec3 w = uKernel[0].rgb * step(1e-4, c.a), sum = c.rgb * w;
    vec2 d = uDir / max(z, 0.05);
    for (int i = 1; i < 8; ++i) {
        vec2 o = d * uKernel[i].a;
        vec4 a = src(vUv + o), b = src(vUv - o);
        vec2 same = clamp(1.6 - abs(vec2(a.a, b.a) - z) * 130.0, 0.0, 1.0) * step(1e-4, vec2(a.a, b.a));
        sum += uKernel[i].rgb * (a.rgb * same.x + b.rgb * same.y);
        w += uKernel[i].rgb * (same.x + same.y);
    }
    float skin = step(1e-4, z);
    FragColor = vec4(sum / max(w, 1e-4), mix(mix(n.g, l.g, inside), z, uFirst)) * skin;
}
