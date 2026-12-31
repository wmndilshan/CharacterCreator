#version 330 core
// Compact fast-path vertex shader for q0 interactive head rendering:
// Precomputes affine view-ray, head-relative, and hair-LightVol coordinates per vertex (26k verts vs 500k MSAA samples)
// to eliminate 12 uniform floats and all 17 pull-constant memory sends in face_pbr_fast.frag on Intel Gen6.

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aTexCoord;
layout(location = 4) in float aResearch;   // how much of the expression wrinkles shows here
layout(location = 5) in float aAO;
layout(location = 8) in float aStrain;     // real-time local areal strain (1.0 = rest)

uniform mat4 uModel;
uniform mat4 uView;
uniform mat4 uProj;
uniform mat3 uNormalMatrix;
uniform vec3 uCamPos;
uniform vec3 uHeadCenter;
uniform vec3 uHairVolMin;
uniform vec3 uHairVolInvSpan;

out vec3 vToCam;
out vec3 vNormal;
out vec2 vTexCoord;
out float vAO;
out float vWrinkle;
out float vStrain;
out vec3 vRelC;
out vec3 vHairUvw;
out vec3 vLocalPos;

void main() {
    vec4 worldPos = uModel * vec4(aPos, 1.0);
    vLocalPos = aPos;
    vToCam = uCamPos - worldPos.xyz;
    vNormal = normalize(uNormalMatrix * aNormal);
    vTexCoord = aTexCoord;
    vAO = aAO;
    vWrinkle = aResearch;
    vStrain = (aStrain > 0.01) ? aStrain : 1.0;
    vRelC = worldPos.xyz - uHeadCenter;
    vHairUvw = (worldPos.xyz - uHairVolMin) * uHairVolInvSpan;
    gl_Position = uProj * (uView * worldPos);
}
