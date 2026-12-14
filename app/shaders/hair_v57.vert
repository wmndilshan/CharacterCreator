#version 330 core
// FaceBuilder Production Dual-Path Minimal-URB Ribbon Vertex Shader
//  - Interactive Tier 0 (uAlphaPass == 0): Evaluates full Chiang LUT R+TT+TRT + Dual-Scattering
//    + 3D HairLightVol shading at the vertex (only ~160k verts vs ~1.8M overdrawn fragments!),
//    giving the fragment shader ZERO texture fetches & ZERO sqrt/inversesqrt -> >35 FPS on SNB GT1!
//  - High-Quality Tiers 1, 2, 3 (uAlphaPass >= 1): Zero vertex texture fetches; passes minimal
//    3-vec4 URB payload to full per-fragment Chiang LUT + post-discard 3D volume fragment shader!

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aTangent;
layout(location = 2) in float aUParam;
layout(location = 3) in float aRadScale;
layout(location = 4) in float aMeta;
layout(location = 5) in float aSide; // -1.0 or +1.0

uniform mat4 uModel;
uniform mat4 uView;
uniform mat4 uProj;
uniform mat3 uNormalMatrix;
uniform vec3 uCamPos;
uniform vec3 uHeadCenter;
uniform vec2 uViewport;
uniform float uWidthRoot;
uniform float uWidthTip;
uniform float uLodWidthScale;

uniform vec3 uKeyDir;
uniform vec3 uKeyColor;
uniform vec3 uFillDir;
uniform vec3 uFillColor;
uniform vec3 uRimDir;
uniform vec3 uRimColor;
uniform float uAmbientStrength;

uniform vec3 uBaseATT;
uniform vec3 uBaseATRT;
uniform vec3 uBaseBounce;
uniform vec3 uStreakATT;
uniform vec3 uStreakATRT;
uniform vec3 uStreakBounce;
uniform int uEnableHairShadow;
uniform sampler3D uHairLightVol;
uniform vec3 uHairVolMin;
uniform vec3 uHairVolMax;
uniform sampler2D uChiangLut;
uniform int uAlphaPass;

out vec4 vPosU;      // Tiers 1..3: xyz=extrudedWorld, w=uParam | Tier 0: xyz=linearHairRadiance, w=uParam
out vec4 vTanSide;   // xyz = Tjit (unit strand-jittered tangent), w = aSide
out vec4 vLightMeta; // x = headOccKey, y = headOccRim, z = vCoverage, w = aMeta

vec3 evalChiangVert(vec3 T, vec3 V, vec3 L, float sinO, float cos2O, vec3 A_TT, vec3 A_TRT, float sheenBoost) {
    float sinI = clamp(dot(T, L), -0.995, 0.995);
    vec4 lut = texture(uChiangLut, vec2(sinI * 0.5 + 0.5, sinO * 0.5 + 0.5));
    float M_R   = lut.r;
    float M_TT  = lut.g;
    float M_TRT = lut.b;
    float F     = lut.a;

    float dotLV_perp = dot(L, V) - sinI * sinO;
    float invLen = inversesqrt(max(1e-8, (1.0 - sinI * sinI) * cos2O));
    float cosPhi = clamp(dotLV_perp * invLen, -1.0, 1.0);
    float c2 = max(0.0, 0.5 * (1.0 + cosPhi));
    float s2 = max(0.0, 0.5 * (1.0 - cosPhi));

    float N_R   = 0.25 * sqrt(c2) * 1.02;
    float N_TT  = 0.5092958 * (s2 * s2 * s2);
    float N_TRT = 0.1591549 * (0.38 + 1.48 * c2) * 1.10;

    float omF = 1.0 - F;
    float f_TT = omF * omF;
    float f_TRT = f_TT * F;
    vec3 specR = vec3(F * (M_R * 1.12 + M_TRT * 0.18 * sheenBoost) * N_R);
    return specR + A_TT * (f_TT * M_TT * N_TT * 1.15) + A_TRT * (f_TRT * M_TRT * N_TRT * 1.65);
}

void main() {
    vec4 worldPos = uModel * vec4(aPos, 1.0);
    vec3 T = normalize(uNormalMatrix * aTangent);
    vec3 dV = uCamPos - worldPos.xyz;
    vec3 V = dV * inversesqrt(max(1e-8, dot(dV, dV)));

    vec3 sideWorld = cross(T, V);
    float sl2 = dot(sideWorld, sideWorld);
    sideWorld = (sl2 > 1e-10) ? (sideWorld * inversesqrt(sl2)) : vec3(1.0, 0.0, 0.0);

    vec4 viewPos = uView * worldPos;
    float depth = max(0.05, -viewPos.z);

    float rootTap = mix(0.26, 1.0, smoothstep(0.0, 0.036, aUParam));
    float tipTap  = mix(1.0, 0.40, smoothstep(0.76, 1.0, aUParam));
    float worldW = mix(uWidthRoot, uWidthTip, smoothstep(0.0, 1.0, aUParam))
                 * rootTap * tipTap * max(0.20, aRadScale) * max(1.0, uLodWidthScale);

    float pxPerM = abs(uProj[1][1]) * 0.5 * uViewport.y / depth;
    float pxW = worldW * pxPerM;
    float drawPx = max(pxW, 1.05);
    float drawWorldHalf = 0.5 * drawPx / max(1.0, pxPerM);

    vec3 extrudedWorld = worldPos.xyz + sideWorld * (aSide * drawWorldHalf);
    vec4 extView = uView * vec4(extrudedWorld, 1.0);

    vec3 dRad = extrudedWorld - uHeadCenter;
    vec3 radN = dRad * inversesqrt(max(1e-8, dot(dRad, dRad)));
    vec3 dNap = radN - T * dot(radN, T);
    vec3 Napprox = dNap * inversesqrt(max(1e-8, dot(dNap, dNap)));
    float strandJit = clamp((aMeta - 0.15) * 1.42857, 0.0, 1.0);
    vec3 dTj = T + Napprox * ((strandJit - 0.5) * 0.070) + sideWorld * (aSide * 0.025);
    vec3 Tjit = dTj * inversesqrt(max(1e-8, dot(dTj, dTj)));

    float headOccKey = mix(0.22, 1.0, smoothstep(-0.34, 0.36, dot(radN, uKeyDir)));
    float headOccRim = mix(0.32, 1.0, smoothstep(-0.38, 0.34, dot(radN, uRimDir)));

    if (uAlphaPass == 0) {
        // Tier 0 Ultra-Fast Interactive Path: Full physically based Chiang LUT + 3D Volume at the vertex!
        bool isStreak = (aMeta > 0.85);
        float sheenVar = 0.78 + 0.46 * strandJit;
        float balayW = isStreak ? smoothstep(0.06, 0.48, aUParam) : 0.0;
        vec3 A_TT  = mix(uBaseATT,  uStreakATT,  balayW);
        vec3 A_TRT = mix(uBaseATRT, uStreakATRT, balayW);
        float jetBlack = smoothstep(0.012, 0.002, uBaseATT.r);
        vec3 baseBnc = mix(uBaseBounce, vec3(dot(uBaseBounce, vec3(0.24, 0.46, 0.30))), 0.88 * jetBlack) * mix(1.0, 0.32, jetBlack);
        vec3 bounce = mix(baseBnc, uStreakBounce, balayW);

        vec3 lv = vec3(1.0);
        if (uEnableHairShadow != 0) {
            vec3 uvw = clamp((extrudedWorld - uHairVolMin) / max(uHairVolMax - uHairVolMin, vec3(1e-4)), 0.0, 1.0);
            lv = texture(uHairLightVol, uvw).rgb;
        }
        float visKeyOcc = lv.r * headOccKey;
        float visRimOcc = lv.g * headOccRim;
        float volAO     = lv.b;
        float rootAO    = mix(0.46, 1.0, smoothstep(0.0, 0.18, aUParam));
        float ao        = rootAO * mix(0.50, 1.06, volAO);

        float sinO  = clamp(dot(Tjit, V), -0.995, 0.995);
        float cos2O = max(1e-6, 1.0 - sinO * sinO);

        vec3 Lo = evalChiangVert(Tjit, V, uKeyDir, sinO, cos2O, A_TT, A_TRT, sheenVar) * uKeyColor * (visKeyOcc * 1.38)
                + evalChiangVert(Tjit, V, uRimDir, sinO, cos2O, A_TT, A_TRT, sheenVar) * uRimColor * (visRimOcc * 1.22);

        float sinTKey  = sqrt(max(0.0, 1.0 - dot(Tjit, uKeyDir)  * dot(Tjit, uKeyDir)));
        float sinTFill = sqrt(max(0.0, 1.0 - dot(Tjit, uFillDir) * dot(Tjit, uFillDir)));
        float sf2 = sinTFill * sinTFill;
        float fillSpec = (sf2 * sf2 * sf2) * 0.028 * sheenVar;
        Lo += bounce * uKeyColor * (0.19 * sinTKey * visKeyOcc * (0.30 + 0.70 * balayW));
        Lo += (bounce * (0.18 + 0.16 * balayW) + vec3(0.006 + fillSpec)) * uFillColor * (sinTFill * 0.58 * volAO);

        vec3 skyCuticle = vec3(0.015, 0.016, 0.019) * (0.72 + 0.56 * strandJit);
        vec3 amb = (bounce * (0.13 + 0.22 * balayW) + skyCuticle) * 0.92 * uAmbientStrength * ao * (0.38 + 0.62 * lv.r);
        float rootSoft = mix(0.58, 1.0, smoothstep(0.0, 0.16, aUParam));
        vPosU = vec4(amb + Lo * (ao * rootSoft), aUParam);
    } else {
        vPosU = vec4(extrudedWorld, aUParam);
    }

    vTanSide = vec4(Tjit, aSide);
    vLightMeta = vec4(headOccKey, headOccRim, clamp(pxW / drawPx, 0.44, 1.0), aMeta);
    gl_Position = uProj * extView;
}
