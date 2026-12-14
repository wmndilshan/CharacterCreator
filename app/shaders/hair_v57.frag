#version 330 core
// FaceBuilder Production Dual-Path Fragment Shader:
//  - Interactive Tier 0 (uAlphaPass == 0): ZERO texture fetches, ZERO inversesqrt, ZERO divisions!
//    Modulates vertex-evaluated Chiang LUT + 3D Volume radiance by per-pixel cylindrical cross-section.
//  - Production Tiers 1, 2, 3 (uAlphaPass >= 1): Full per-fragment post-discard 3D-Volume + 2D Chiang-LUT!

in vec4 vPosU;      // Tiers 1..3: xyz=vWorldPos, w=vUParam | Tier 0: xyz=vHairRad, w=vUParam
in vec4 vTanSide;   // xyz = Tjit, w = vAcross
in vec4 vLightMeta; // x = headOccKey, y = headOccRim, z = vCoverage, w = vMeta

out vec4 FragColor;

uniform vec3 uCamPos;
uniform int uRenderMode;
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
uniform sampler2D uChiangLut; // 64x64 RGBA16F: R=M_R, G=M_TT, B=M_TRT, A=F
uniform int uAlphaPass;       // 0=InteractiveVertexShaded, 1=Core, 2=SoftHalo, 3=WBOITAccum, 4=WBOITReveal

vec3 ACESFilm(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

vec3 evalChiangV57(vec3 T, vec3 V, vec3 L, float sinO, float cos2O, vec3 A_TT, vec3 A_TRT, float cylShade, float sheenBoost, float across) {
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

    float cylGlint = 0.86 + 0.28 * (1.0 - 0.65 * abs(across));
    float N_R   = 0.25 * sqrt(c2) * cylShade * cylGlint;
    float N_TT  = 0.5092958 * (s2 * s2 * s2);
    float N_TRT = 0.1591549 * (0.38 + 1.48 * c2) * (0.86 + 0.28 * cylShade);

    float omF = 1.0 - F;
    float f_TT = omF * omF;
    float f_TRT = f_TT * F;
    vec3 specR = vec3(F * (M_R * 1.12 + M_TRT * 0.18 * sheenBoost) * N_R);
    return specR + A_TT * (f_TT * M_TT * N_TT * 1.15) + A_TRT * (f_TRT * M_TRT * N_TRT * 1.65);
}

void main() {
    float vUParam   = vPosU.w;
    float vAcross   = vTanSide.w;
    float vCoverage = vLightMeta.z;
    float vMeta     = vLightMeta.w;

    bool isVellus = (vMeta < 0.15);
    float edgeFade = 1.0 - smoothstep(0.55, 1.0, abs(vAcross));
    float rootFade = smoothstep(0.0, isVellus ? 0.16 : 0.030, vUParam);
    float tipFade  = 1.0 - smoothstep(isVellus ? 0.62 : 0.86, 1.0, vUParam);
    float alpha = clamp(vCoverage * mix(0.60, 1.0, edgeFade) * mix(0.45, 1.0, rootFade) * mix(0.36, 1.0, tipFade), 0.0, 1.0);
    if (isVellus) alpha *= 0.62;

    if (uAlphaPass == 0) {
        if (alpha < 0.30) discard;
        // Zero-Texture, Zero-Sqrt Cylindrical Modulation of Vertex-Evaluated Chiang + 3D Volume Radiance!
        float cylFast = 0.74 + 0.34 * (1.0 - 0.62 * vAcross * vAcross);
        vec3 col = ACESFilm(vPosU.xyz * cylFast);
        vec3 s1 = sqrt(clamp(col, 0.0, 1.0));
        FragColor = vec4(mix(s1, sqrt(s1), 0.157), 1.0);
        return;
    } else if (uAlphaPass == 1) {
        if (isVellus || alpha < 0.42) discard;
    } else if (uAlphaPass == 2 || uAlphaPass == 3 || uAlphaPass == 4) {
        if (alpha >= 0.56 || alpha < 0.03) discard;
    }
    if (uAlphaPass == 4) {
        FragColor = vec4(alpha);
        return;
    }

    bool isStreak = (vMeta > 0.85);
    vec3 Tjit = vTanSide.xyz * (1.5 - 0.5 * dot(vTanSide.xyz, vTanSide.xyz));
    vec3 dV   = uCamPos - vPosU.xyz;
    float invDistV = inversesqrt(max(1e-8, dot(dV, dV)));
    vec3 V    = dV * invDistV;

    float cylZ = sqrt(clamp(1.0 - 0.72 * vAcross * vAcross, 0.22, 1.0));
    float strandJit = clamp((vMeta - 0.15) * 1.42857, 0.0, 1.0);
    float cylShade = 0.66 + 0.44 * cylZ;
    float sheenVar = 0.78 + 0.46 * strandJit;

    float balayW = isStreak ? smoothstep(0.06, 0.48, vUParam) : 0.0;
    vec3 A_TT   = mix(uBaseATT,    uStreakATT,    balayW);
    vec3 A_TRT  = mix(uBaseATRT,   uStreakATRT,   balayW);
    float jetBlack = smoothstep(0.012, 0.002, uBaseATT.r);
    vec3 baseBnc = mix(uBaseBounce, vec3(dot(uBaseBounce, vec3(0.24, 0.46, 0.30))), 0.88 * jetBlack) * mix(1.0, 0.32, jetBlack);
    vec3 bounce = mix(baseBnc, uStreakBounce, balayW);

    vec3 lv = vec3(1.0);
    if (uEnableHairShadow != 0) {
        vec3 uvw = clamp((vPosU.xyz - uHairVolMin) / max(uHairVolMax - uHairVolMin, vec3(1e-4)), 0.0, 1.0);
        lv = texture(uHairLightVol, uvw).rgb;
    }
    float visKeyOcc = lv.r * vLightMeta.x;
    float visRimOcc = lv.g * vLightMeta.y;
    float volAO     = lv.b;
    float rootAO    = mix(0.46, 1.0, smoothstep(0.0, 0.18, vUParam));
    float ao        = rootAO * mix(0.50, 1.06, volAO);

    float sinO  = clamp(dot(Tjit, V), -0.995, 0.995);
    float cos2O = max(1e-6, 1.0 - sinO * sinO);

    vec3 Lo = evalChiangV57(Tjit, V, uKeyDir, sinO, cos2O, A_TT, A_TRT, cylShade, sheenVar, vAcross) * uKeyColor * (visKeyOcc * 1.38)
            + evalChiangV57(Tjit, V, uRimDir, sinO, cos2O, A_TT, A_TRT, cylShade, sheenVar, vAcross) * uRimColor * (visRimOcc * 1.22);

    float sinTKey  = sqrt(max(0.0, 1.0 - dot(Tjit, uKeyDir)  * dot(Tjit, uKeyDir)));
    float sinTFill = sqrt(max(0.0, 1.0 - dot(Tjit, uFillDir) * dot(Tjit, uFillDir)));
    float sf2 = sinTFill * sinTFill;
    float fillSpec = (sf2 * sf2 * sf2) * 0.028 * sheenVar * cylShade;
    Lo += bounce * uKeyColor * (0.19 * sinTKey * visKeyOcc * (0.30 + 0.70 * balayW));
    Lo += (bounce * (0.18 + 0.16 * balayW) + vec3(0.006 + fillSpec)) * uFillColor * (sinTFill * 0.58 * volAO);

    float fresSky = (1.0 - cylZ * 0.85) * (1.0 - cylZ * 0.85) * 0.024 * smoothstep(0.28, 0.95, volAO);
    vec3 skyCuticle = (vec3(0.010, 0.011, 0.013) + vec3(0.92, 0.95, 1.00) * fresSky) * (0.72 + 0.56 * strandJit);
    vec3 amb = (bounce * (0.13 + 0.22 * balayW) + skyCuticle) * 0.92
             * uAmbientStrength * ao * (0.38 + 0.62 * lv.r);
    float rootSoft = mix(0.58, 1.0, smoothstep(0.0, 0.16, vUParam));
    vec3 color = ACESFilm(amb + Lo * (ao * rootSoft));

    vec3 s1 = sqrt(clamp(color, 0.0, 1.0));
    color = mix(s1, sqrt(s1), 0.157);

    if (uAlphaPass == 3) {
        float z = clamp(1.0 / max(0.2, invDistV), 0.05, 5.0);
        float w = alpha * clamp(0.03 / (1e-5 + z * z * z * z * 0.0625), 1e-2, 3e3);
        FragColor = vec4(color * w, w);
    } else if (uAlphaPass == 1) {
        FragColor = vec4(color, 1.0);
    } else {
        FragColor = vec4(color, alpha);
    }
}
