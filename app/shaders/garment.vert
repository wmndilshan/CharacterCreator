#version 330 core
// CLO3D Atelier garment (positions/normals already in world space, rebuilt per pose on the CPU)
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNrm;
layout(location = 2) in vec2 aUv;   // pattern-space metres
layout(location = 3) in float aStrain;   // fitted stretch (0.1 = 10 %), engine garments only (else 0)
layout(location = 4) in vec2 aClothMeta; // x = live cloth-to-body clearance (m), y = smooth vertex fold AO

uniform mat4 uModel;   // identity for body-bound garments, the head transform for head accessories
uniform mat4 uView;
uniform mat4 uProj;
uniform vec3 uCamPos;

out vec3 vNrm;
out vec2 vUv;
out vec3 vToCam;
out float vStrain;
out vec3 vWorldPos;
out float vClearance;
out float vFoldAO;

void main() {
    vec4 wp = uModel * vec4(aPos, 1.0);
    vNrm = mat3(uModel) * aNrm;
    vUv = aUv;
    vStrain = aStrain;
    vToCam = uCamPos - wp.xyz;
    vWorldPos = wp.xyz;
    vClearance = aClothMeta.x;
    vFoldAO = aClothMeta.y;
    gl_Position = uProj * (uView * wp);
}
