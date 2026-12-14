#version 330 core
// N1.4 photo / landmark overlay: positions are already in normalised device coordinates of the active viewport.
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUV;
out vec2 vUV;
void main() {
    vUV = aUV;
    gl_Position = vec4(aPos, 0.0, 1.0);
    gl_PointSize = 7.0;
}
