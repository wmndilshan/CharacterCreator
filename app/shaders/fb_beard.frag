#version 330 core
in vec4 vColAlpha;
in float vCross;
out vec4 FragColor;
uniform int uMultiply;
void main() {
    float edge = 1.0 - abs(vCross);
    float prof = smoothstep(0.0, 0.52, edge);
    float tipRim = 0.94 + 0.08 * smoothstep(0.25, 0.90, edge);
    float a = clamp(vColAlpha.a * prof, 0.0, 1.0);
    if (uMultiply == 1) {   // blended as dst * src: overlapping strokes multiply (Beer-Lambert through the hair layer)
        FragColor = vec4(mix(vec3(1.0), vColAlpha.rgb, a), 1.0);
        return;
    }
    FragColor = vec4(vColAlpha.rgb * tipRim, a);
}
