#version 330 core
// Zero-ALU SIMD16 passthrough fragment shader for portrait GL_LINES (vColAlpha already premultiplied)
in vec4 vColAlpha;
out vec4 FragColor;

void main() {
    FragColor = vColAlpha;
}
