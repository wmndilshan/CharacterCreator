#version 330 core
in vec4 vColAlpha;
in float vCross;
out vec4 FragColor;
void main() {
    float edge = 1.0 - abs(vCross);
    float prof = smoothstep(0.0, 0.52, edge);
    float tipRim = 0.94 + 0.08 * smoothstep(0.25, 0.90, edge);
    FragColor = vec4(vColAlpha.rgb * tipRim, clamp(vColAlpha.a * prof, 0.0, 1.0));
}
