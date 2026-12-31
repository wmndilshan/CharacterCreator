#version 330 core

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aTexCoord;
layout(location = 3) in float aSubunitId;
layout(location = 4) in float aResearch;
layout(location = 5) in float aAO;
layout(location = 6) in vec4 aRest;        // head at rest, metres; w: ear thinness (-1: not measured)
layout(location = 7) in vec3 aRestNormal;
layout(location = 8) in float aStrain;     // real-time local areal strain (1.0 = rest)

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
out vec4 vRest;
out vec3 vRestN;
out float vStrain;

void main() {
    vec4 worldPos = uModel * vec4(aPos, 1.0);
    vWorldPos = worldPos.xyz;
    vNormal = normalize(uNormalMatrix * aNormal);
    vTexCoord = aTexCoord;
    vSubunitId = aSubunitId;
    vResearch = aResearch;
    vAO = aAO;
    vRest = aRest;
    vRestN = aRestNormal;
    vStrain = (aStrain > 0.01) ? aStrain : 1.0;

    vec4 viewPos = uView * worldPos;
    vViewDepth = -viewPos.z;
    gl_Position = uProj * viewPos;
}

