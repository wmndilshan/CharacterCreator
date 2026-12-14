#version 330 core
// V5.HAIR.2 Zero-Geometry-Shader Camera-Facing Tapered Hair Ribbon Vertex Shader
// Runs directly on OpenGL 3.3 Core (fast on Intel HD 2000 SNB GT1 — zero GS overhead!)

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
uniform float uWidthRoot; // meters (e.g. 0.00048 m)
uniform float uWidthTip;  // meters (e.g. 0.00014 m)

out vec3 vWorldPos;
out vec3 vTangent;
out vec3 vColor;
out float vUParam;
out float vMeta;
out float vAcross;
out float vCoverage;
out float vViewDepth;

void main() {
    vec4 worldPos = uModel * vec4(aPos, 1.0);
    vec3 T = normalize(uNormalMatrix * aTangent);
    vec3 V = normalize(uCamPos - worldPos.xyz);

    // Camera-facing ribbon binormal perpendicular to strand tangent & view ray
    vec3 sideWorld = cross(T, V);
    float sl = length(sideWorld);
    sideWorld = (sl > 1e-5) ? (sideWorld / sl) : vec3(1.0, 0.0, 0.0);

    vec4 viewPos = uView * worldPos;
    float depth = max(0.05, -viewPos.z);

    // Physical world width tapers smoothly from root to tip and scales for vellus baby hairs / flyaways!
    float worldW = mix(uWidthRoot, uWidthTip, smoothstep(0.0, 1.0, aUParam)) * max(0.20, aRadScale);

    // Project world width to pixels; enforce minimum 1.15px raster footprint & encode true coverage in alpha!
    float pxPerM = abs(uProj[1][1]) * 0.5 * uViewport.y / depth;
    float pxW = worldW * pxPerM;
    float minPx = 1.15;
    float drawPx = max(pxW, minPx);
    float drawWorldHalf = 0.5 * drawPx / max(1.0, pxPerM);

    vec3 extrudedWorld = worldPos.xyz + sideWorld * (aSide * drawWorldHalf);
    vec4 extView = uView * vec4(extrudedWorld, 1.0);

    vWorldPos = extrudedWorld;
    vTangent = T;
    vColor = aColor;
    vUParam = aUParam;
    vMeta = aMeta;
    vAcross = aSide;
    vCoverage = clamp(pxW / drawPx, 0.14, 1.0);
    vViewDepth = -extView.z;
    gl_Position = uProj * extView;
}
