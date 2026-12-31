#version 330 core
#include "cc_lighting.glsl"
in vec3 vP;
in vec3 vN;
uniform vec3 uToLight;
uniform int uSkin;          // 0: something in front of the skin, it only hides
out vec4 FragColor;         // light, shadow, -, view depth (0 = no skin)
void main() {
    if (uSkin == 0) { FragColor = vec4(0.0); return; }
    vec3 N = normalize(vN);
    float vis = ccKeyShadow(vP, N, uToLight);
    FragColor = vec4(max(dot(N, uToLight), 0.0) * vis, vis, 0.0, 1.0 / gl_FragCoord.w);
}
