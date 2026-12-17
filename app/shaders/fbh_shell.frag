#version 330 core
// P10 X80 section shell: opaque, fibre-striated along the section (stripes run with the tangent: the place around
// the section varies across it). Tone mapping matches the strand shaders.
in vec3 vCol;
in vec2 vStri;
uniform float uStriate;
out vec4 fragColor;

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
    float a = vStri.x * 6.2831853;
    float s = 0.5 + 0.25 * sin(a * 23.0 + 9.0 * vStri.y) + 0.25 * sin(a * 41.0 + 3.0 * sin(a * 5.0) + 17.0 * vStri.y);
    vec3 lin = vCol * mix(1.0 - uStriate, 1.0 + uStriate, s);
    vec3 c = ACESFilm(max(lin, vec3(0.0)));
    vec3 s1 = sqrt(clamp(c, 0.0, 1.0));
    fragColor = vec4(s1 * (1.135 - 0.135 * s1), 1.0);
}
