#version 330 core
// FaceBuilder V5.HAIR.6 Physically Calibrated Cylindrical Cuticle Chiang-LUT Shader
// Key upgrades over V5.HAIR.5:
//  1. Fixed linear->sRGB gamma encoding bug (mix(s1, sqrt(s1), 0.157) approximating
//     x^(1/2.2) instead of x^0.54 -> restores true photographic dark-hair luminance
//     and sunlit copper-mahogany balayage brilliance on `girl/back-1.jpeg`!).
//  2. Progressive root-to-tip balayage intensity on streaked locks while keeping
//     Face5 (eu=9.0, pheo=0.0, streak_eu=9.0, streak_pheo=0.0) strictly neutral black.
//  3. Cylindrical fiber cross-section normal + dual-highlight Marschner/Chiang LUT
//     with zero exp()/pow()/asin() transcendental calls in fragment shader.

in vec3 vWorldPos;
in vec3 vTangent;
in vec3 vSideDir;
in float vUParam;
in float vMeta;
in float vAcross;
in float vCoverage;
in vec4 vLightVol;
in float vViewDepth;

out vec4 FragColor;

uniform vec3 uCamPos;
uniform vec3 uHeadCenter;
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
uniform sampler2D uChiangLut; // 64x64 RGBA16F: R=M_R, G=M_TT, B=M_TRT, A=F
uniform int uAlphaPass;       // 0=SinglePass, 1=Core, 2=SoftHalo, 3=WBOITAccum, 4=WBOITReveal

vec3 ACESFilm(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

vec3 evalChiangV56(vec3 T, vec3 V, vec3 L, vec3 A_TT, vec3 A_TRT, float cylShade, float sheenBoost, float acrossSign) {
    float sinI = clamp(dot(T, L), -0.995, 0.995);
    float sinO = clamp(dot(T, V), -0.995, 0.995);
    vec4 lut = texture(uChiangLut, vec2(sinI * 0.5 + 0.5, sinO * 0.5 + 0.5));
    float M_R   = lut.r;
    float M_TT  = lut.g;
    float M_TRT = lut.b;
    float F     = lut.a;

    vec3 Lp = L - T * sinI;
    vec3 Vp = V - T * sinO;
    float invLen = inversesqrt(max(1e-8, dot(Lp, Lp) * dot(Vp, Vp)));
    float cosPhi = clamp(dot(Lp, Vp) * invLen, -1.0, 1.0);
    float c2 = max(0.0, 0.5 * (1.0 + cosPhi));
    float s2 = max(0.0, 0.5 * (1.0 - cosPhi));

    float cylGlint = 0.84 + 0.30 * clamp(1.0 - abs(vAcross - acrossSign * 0.28), 0.0, 1.0);
    float N_R   = 0.25 * sqrt(c2) * cylShade * cylGlint;
    float N_TT  = 0.5092958 * (s2 * s2 * s2);
    float N_TRT = 0.1591549 * (0.38 + 1.48 * c2) * (0.86 + 0.28 * cylShade);

    float omF = 1.0 - F;
    float f_TT = omF * omF;
    float f_TRT = f_TT * F;
    // Crisp neutral primary cuticle specular (M_R) + pigmented TRT secondary reflection
    vec3 specR = vec3(F * (M_R * 1.12 + M_TRT * 0.18 * sheenBoost) * N_R);
    return specR + A_TT * (f_TT * M_TT * N_TT * 1.15) + A_TRT * (f_TRT * M_TRT * N_TRT * 1.65);
}

void main() {
    bool isVellus = (vMeta < 0.15);
    bool isStreak = (vMeta > 0.85);
    float edgeFade = 1.0 - smoothstep(0.55, 1.0, abs(vAcross));
    float rootFade = smoothstep(0.0, isVellus ? 0.16 : 0.030, vUParam);
    float tipFade  = 1.0 - smoothstep(isVellus ? 0.62 : 0.86, 1.0, vUParam);
    float alpha = clamp(vCoverage * mix(0.60, 1.0, edgeFade) * mix(0.45, 1.0, rootFade) * mix(0.36, 1.0, tipFade), 0.0, 1.0);
    if (isVellus) alpha *= 0.62;

    if (uAlphaPass == 0) {
        if (alpha < 0.30) discard;
    } else if (uAlphaPass == 1) {
        if (isVellus || alpha < 0.42) discard;
    } else if (uAlphaPass == 2 || uAlphaPass == 3 || uAlphaPass == 4) {
        if (alpha >= 0.56 || alpha < 0.03) discard;
    }
    if (uAlphaPass == 4) {
        FragColor = vec4(alpha);
        return;
    }

    vec3 T = normalize(vTangent);
    vec3 radN = normalize(vWorldPos - uHeadCenter);
    vec3 Napprox = normalize(radN - T * dot(radN, T));
    vec3 V = normalize(uCamPos - vWorldPos);
    vec3 sideN = normalize(vSideDir);

    float cylZ = sqrt(clamp(1.0 - 0.72 * vAcross * vAcross, 0.22, 1.0));
    vec3 Ncyl = normalize(Napprox * cylZ + sideN * (vAcross * 0.55));

    float strandJit = clamp((vMeta - 0.15) * 1.42857, 0.0, 1.0);
    vec3 Tjit = normalize(T + Ncyl * ((strandJit - 0.5) * 0.070) + sideN * (vAcross * 0.025));
    float cylShade = 0.66 + 0.44 * cylZ;
    float sheenVar = 0.78 + 0.46 * strandJit;

    // Progressive root-to-tip balayage blend on streaked locks (strictly identity when streak==base, as on Face5!)
    float balayW = isStreak ? smoothstep(0.06, 0.48, vUParam) : 0.0;
    vec3 A_TT   = mix(uBaseATT,    uStreakATT,    balayW);
    vec3 A_TRT  = mix(uBaseATRT,   uStreakATRT,   balayW);
    // Physically neutralize high-eumelanin jet-black dual-scattering (prevents red-channel bias under true sRGB x^0.4545!)
    float jetBlack = smoothstep(0.012, 0.002, uBaseATT.r);
    vec3 baseBnc = mix(uBaseBounce, vec3(dot(uBaseBounce, vec3(0.24, 0.46, 0.30))), 0.88 * jetBlack) * mix(1.0, 0.32, jetBlack);
    vec3 bounce = mix(baseBnc, uStreakBounce, balayW);

    float visKey = vLightVol.r;
    float visRim = vLightVol.g;
    float volAO  = vLightVol.b;
    float rootAO = mix(0.46, 1.0, smoothstep(0.0, 0.18, vUParam));
    float ao = rootAO * mix(0.50, 1.06, volAO);

    vec3 Lkey  = normalize(uKeyDir);
    vec3 Lfill = normalize(uFillDir);
    vec3 Lrim  = normalize(uRimDir);
    float headOccKey = mix(0.22, 1.0, smoothstep(-0.34, 0.36, dot(radN, Lkey)));
    float headOccRim = mix(0.32, 1.0, smoothstep(-0.38, 0.34, dot(radN, Lrim)));
    float keySide = clamp(dot(sideN, Lkey), -1.0, 1.0);
    float rimSide = clamp(dot(sideN, Lrim), -1.0, 1.0);

    vec3 Lo = evalChiangV56(Tjit, V, Lkey, A_TT, A_TRT, cylShade, sheenVar, keySide) * uKeyColor * (visKey * headOccKey * 1.38)
            + evalChiangV56(Tjit, V, Lrim, A_TT, A_TRT, cylShade, sheenVar, rimSide) * uRimColor * (visRim * headOccRim * 1.22);

    // Physical dual-scattering multi-bounce (gives rich sunlit copper-mahogany glow on Girl while staying neutral black on Face5!)
    float sinTKey  = sqrt(max(0.0, 1.0 - dot(Tjit, Lkey)  * dot(Tjit, Lkey)));
    float sinTFill = sqrt(max(0.0, 1.0 - dot(Tjit, Lfill) * dot(Tjit, Lfill)));
    float sf2 = sinTFill * sinTFill;
    float fillSpec = (sf2 * sf2 * sf2) * 0.028 * sheenVar * cylShade;
    Lo += bounce * uKeyColor * (0.19 * sinTKey * visKey * headOccKey * (0.30 + 0.70 * balayW));
    Lo += (bounce * (0.18 + 0.16 * balayW) + vec3(0.006 + fillSpec)) * uFillColor * (sinTFill * 0.58 * volAO);

    float ndv = clamp(abs(dot(Ncyl, V)), 0.0, 1.0);
    float fresSky = (1.0 - ndv) * (1.0 - ndv) * 0.024 * smoothstep(0.28, 0.95, volAO);
    vec3 skyCuticle = (vec3(0.010, 0.011, 0.013) + vec3(0.92, 0.95, 1.00) * fresSky) * (0.72 + 0.56 * strandJit);
    float hemi = 0.5 * Ncyl.y + 0.5;
    vec3 amb = (bounce * (0.13 + 0.22 * balayW) + skyCuticle) * mix(0.58, 1.24, hemi)
             * uAmbientStrength * ao * (0.38 + 0.62 * visKey);
    float rootSoft = mix(0.58, 1.0, smoothstep(0.0, 0.16, vUParam));
    vec3 color = ACESFilm(amb + Lo * (ao * rootSoft));

    // V5.HAIR.6 FIX: True accurate sRGB encode approximating x^(1/2.2) = x^0.4545 via mix(x^0.5, x^0.25, 0.157) (zero pow!)
    vec3 s1 = sqrt(clamp(color, 0.0, 1.0));
    color = mix(s1, sqrt(s1), 0.157);

    if (uAlphaPass == 3) {
        float z = clamp(vViewDepth, 0.05, 5.0);
        float w = alpha * clamp(0.03 / (1e-5 + z * z * z * z * 0.0625), 1e-2, 3e3);
        FragColor = vec4(color * w, w);
    } else if (uAlphaPass == 1 || uAlphaPass == 0) {
        FragColor = vec4(color, 1.0);
    } else {
        FragColor = vec4(color, alpha);
    }
}
