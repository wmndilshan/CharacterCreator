#version 330 core
in vec2 vUV;
out vec4 FragColor;

uniform sampler2D uAccumTex;
uniform sampler2D uRevealTex;

void main() {
    vec4 accum = texture(uAccumTex, vUV);
    float reveal = texture(uRevealTex, vUV).r;
    if (accum.a < 1e-4) discard;
    vec3 avgCol = accum.rgb / max(accum.a, 1e-5);
    FragColor = vec4(avgCol, clamp(1.0 - reveal, 0.0, 1.0));
}
