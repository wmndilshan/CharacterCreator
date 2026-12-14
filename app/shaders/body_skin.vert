#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNrm;
layout(location = 2) in vec3 aRestPos;
layout(location = 3) in vec3 aRestNrm;
layout(location = 4) in vec3 aR0;
layout(location = 5) in vec3 aR1;
layout(location = 6) in vec3 aR2;
layout(location = 7) in vec4 aAttr;       // x=AO, y=meanCurvature(1/mm), z=ln(bloodRatio), w=ln(melaninRatio)
layout(location = 8) in float aStretch;   // sqrt(area posed / area rest)
layout(location = 9) in vec4 aRegionMask; // x=arm, y=leg, z=chestAbdomen, w=backShoulder
layout(location = 10) in float aWeightViz; // skin weight of the inspected joint

uniform mat4 uModel;
uniform mat3 uNormalMat;
uniform mat4 uView;
uniform mat4 uProj;
uniform vec3 uCamPos;

out vec3 vPos;
out vec3 vNrm;
out vec3 vRestPos;
out vec3 vRestNrm;
out vec3 vR0;
out vec3 vR1;
out vec3 vR2;
out vec4 vAttr;
out float vStretch;
out vec4 vRegionMask;
out vec3 vToCam;
out float vWeightViz;

void main() {
    vec4 wp = uModel * vec4(aPos, 1.0);
    vPos = wp.xyz;
    vToCam = uCamPos - wp.xyz;
    vNrm = normalize(uNormalMat * aNrm);
    vRestPos = aRestPos;
    vRestNrm = normalize(aRestNrm);
    vR0 = uNormalMat * aR0;
    vR1 = uNormalMat * aR1;
    vR2 = uNormalMat * aR2;
    vAttr = aAttr;
    vStretch = aStretch;
    vRegionMask = aRegionMask;
    vWeightViz = aWeightViz;
    gl_Position = uProj * (uView * wp);
}
