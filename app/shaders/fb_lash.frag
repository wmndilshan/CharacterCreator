#version 330 core
in vec4 vColAlpha;
in float vCross;
out vec4 FragColor;
void main() {
    FragColor = vec4(vColAlpha.rgb, vColAlpha.a * smoothstep(0.0, 0.6, 1.0 - abs(vCross)));
}
