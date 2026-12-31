#version 330 core
// key light on the skin, before it spreads (cc::rendering::renderSkinScatter)
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
uniform mat4 uViewProj;
uniform mat4 uModel;
out vec3 vP;
out vec3 vN;
void main() {
    vec4 w = uModel * vec4(aPos, 1.0);
    vP = w.xyz;
    vN = mat3(uModel) * aNormal;
    gl_Position = uViewProj * w;
}
