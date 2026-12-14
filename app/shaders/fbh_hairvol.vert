#version 330 core
// Hair-mass volume proxy: the hair light/density volume's world bounding box.
layout(location = 0) in vec3 aPos;   // unit cube [0,1]^3
uniform mat4 uVP;
uniform vec3 uVolMin, uVolMax;
out vec3 vWorld;
void main() {
    vWorld = mix(uVolMin, uVolMax, aPos);
    gl_Position = uVP * vec4(vWorld, 1.0);
}
