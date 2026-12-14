#version 330 core

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aTangent;
layout(location = 2) in vec3 aColor;
layout(location = 3) in float aUParam;

uniform mat4 uModel;
uniform mat4 uView;
uniform mat4 uProj;
uniform mat3 uNormalMatrix;

out vec3 vWorldPos;
out vec3 vTangent;
out vec3 vColor;
out float vUParam;
out float vViewDepth;

void main() {
    vec4 worldPos = uModel * vec4(aPos, 1.0);
    vWorldPos = worldPos.xyz;
    vTangent = normalize(uNormalMatrix * aTangent);
    vColor = aColor;
    vUParam = aUParam;

    vec4 viewPos = uView * worldPos;
    vViewDepth = -viewPos.z;
    gl_Position = uProj * viewPos;
}

