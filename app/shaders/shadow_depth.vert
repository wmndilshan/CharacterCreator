#version 330 core
// key-light shadow map depth pass (cc::rendering::RenderFeatures)
layout(location = 0) in vec3 aPos;
uniform mat4 uLightVP;
uniform mat4 uModel;
void main() { gl_Position = uLightVP * (uModel * vec4(aPos, 1.0)); }
