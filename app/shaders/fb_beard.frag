#version 330 core
in vec4 vColAlpha;
in float vCross;
out vec4 FragColor;
uniform int uMultiply;
void main() {
    if (uMultiply == 1) {   // blended as dst * src: Beer-Lambert through the hair layer
        FragColor = vec4(mix(vec3(1.0), vColAlpha.rgb, 1.0 - exp(-max(vColAlpha.a, 0.0))), 1.0);
        return;
    }
    float edge = 1.0 - abs(vCross);
    float prof = smoothstep(0.0, 0.45, edge);
    FragColor = vec4(vColAlpha.rgb * (0.90 + 0.14 * edge), clamp(vColAlpha.a * prof, 0.0, 1.0));
}
