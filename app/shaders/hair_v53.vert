#version 330 core
// V5.HAIR.3 Ultra-Fast OpenGL 3.3 Core Vertex-Expanded Ribbon Shader
// Optimizations vs V5.HAIR.2:
//  1. Vertex-stage 32^3 volumetric lighting lookup (cuts 3D texture bandwidth ~8x!).
//  2. Width-conserving LOD scaling (uLodWidthScale) preserves full silhouette volume at 25%/50% LOD!

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aTangent;
layout(location = 2) in vec3 aColor;
layout(location = 3) in float aUParam;
layout(location = 4) in float aRadScale;
layout(location = 5) in float aMeta;
layout(location = 6) in float aSide; // -1.0 or +1.0

uniform mat4 uModel;
uniform mat4 uView;
uniform mat4 uProj;
uniform mat3 uNormalMatrix;
uniform vec3 uCamPos;
uniform vec2 uViewport;
uniform float uWidthRoot;
uniform float uWidthTip;
uniform float uLodWidthScale;

uniform int uEnableHairShadow;
uniform sampler3D uHairLightVol;
uniform vec3 uHairVolMin;
uniform vec3 uHairVolMax;

out vec3 vWorldPos;
out vec3 vTangent;
out float vUParam;
out float vMeta;
out float vAcross;
out float vCoverage;
out vec4 vLightVol; // R=visKey, G=visRim, B=volAO, A=density
out float vViewDepth;

void main() {
    vec4 worldPos = uModel * vec4(aPos, 1.0);
    vec3 T = normalize(uNormalMatrix * aTangent);
    vec3 V = normalize(uCamPos - worldPos.xyz);

    vec3 sideWorld = cross(T, V);
    float sl = length(sideWorld);
    sideWorld = (sl > 1e-5) ? (sideWorld / sl) : vec3(1.0, 0.0, 0.0);

    vec4 viewPos = uView * worldPos;
    float depth = max(0.05, -viewPos.z);

    float worldW = mix(uWidthRoot, uWidthTip, smoothstep(0.0, 1.0, aUParam))
                 * max(0.20, aRadScale) * max(1.0, uLodWidthScale);

    float pxPerM = abs(uProj[1][1]) * 0.5 * uViewport.y / depth;
    float pxW = worldW * pxPerM;
    float minPx = 1.05;
    float drawPx = max(pxW, minPx);
    float drawWorldHalf = 0.5 * drawPx / max(1.0, pxPerM);

    vec3 extrudedWorld = worldPos.xyz + sideWorld * (aSide * drawWorldHalf);
    vec4 extView = uView * vec4(extrudedWorld, 1.0);

    // Fetch smooth 32^3 volumetric self-shadow + hair AO ONCE per vertex (zero 3D fetch in fragment!)
    vec4 lv = vec4(1.0, 1.0, 1.0, 0.0);
    if (uEnableHairShadow != 0) {
        vec3 uvw = (worldPos.xyz - uHairVolMin) / max(uHairVolMax - uHairVolMin, vec3(1e-4));
        if (all(greaterThanEqual(uvw, vec3(0.0))) && all(lessThanEqual(uvw, vec3(1.0)))) {
            lv = texture(uHairLightVol, uvw);
        }
    }

    vWorldPos = extrudedWorld;
    vTangent = T;
    vUParam = aUParam;
    vMeta = aMeta;
    vAcross = aSide;
    vCoverage = clamp(pxW / drawPx, 0.45, 1.0);
    vLightVol = lv;
    vViewDepth = -extView.z;
    gl_Position = uProj * extView;
}
