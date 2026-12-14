#version 330 core

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aTexCoord;
layout(location = 3) in float aSubunitId;
layout(location = 4) in float aResearch;
layout(location = 5) in float aAO;

uniform mat4 uModel;
uniform mat4 uView;
uniform mat4 uProj;
uniform mat3 uNormalMatrix;

out vec3 vWorldPos;
out vec3 vNormal;
out vec2 vTexCoord;
out float vSubunitId;
out float vViewDepth;
out float vResearch;
out float vAO;

void main() {
    vec4 worldPos = uModel * vec4(aPos, 1.0);
    vWorldPos = worldPos.xyz;
    vNormal = normalize(uNormalMatrix * aNormal);
    vTexCoord = aTexCoord;
    vSubunitId = aSubunitId;
    vResearch = aResearch;
    vAO = aAO;

    vec4 viewPos = uView * worldPos;
    vViewDepth = -viewPos.z;
    gl_Position = uProj * viewPos;
}

