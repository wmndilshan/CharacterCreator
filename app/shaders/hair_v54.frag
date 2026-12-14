#version 330 core
// FaceBuilder V5.HAIR.4 Physically-Motivated Dual-Scale Cuticle Chiang-LUT Shader
// Key upgrades over V5.HAIR.3:
//  1. Dual-Scale Achromatic Cuticle R-Lobe (sharp primary glossy ribbon + soft micro-cuticle
//     sheen) + Grazing Fresnel Sky-Dome Reflection -> makes dark black curls, braids, and
//     waves immediately readable in rear/3Q views WITHOUT shifting jet-black hair brown/grey!
//  2. Smooth follicle-to-shaft alpha transition + root-cap softness.
//  3. Zero asin/cos/exp/pow in BSDF (2 LUT fetches + CPU pre-computed melanin uniforms).

in vec3 vWorldPos;
in vec3 vTangent;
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
uniform sampler2D uChiangLut; // 64x64 RGBA16F: R=M_R_sharp, G=M_TT, B=M_TRT, A=F
uniform int uAlphaPass;       // 0=SinglePass, 1=Core, 2=SoftHalo, 3=WBOITAccum, 4=WBOITReveal

vec3 ACESFilm(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

vec3 evalChiangV54(vec3 T, vec3 V, vec3 L, vec3 A_TT, vec3 A_TRT, float cylFade, float sheenBoost) {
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

    // Dual-scale cuticle reflection: crisp primary highlight (M_R) + broad micro-cuticle sheen (M_TRT*0.32)
    // Strictly achromatic (neutral white) so pure jet-black hair stays pure black with legible 3D curl crests!
    float N_R   = 0.25 * sqrt(c2) * cylFade;
    float N_TT  = 0.5092958 * (s2 * s2 * s2);
    float N_TRT = 0.1591549 * (0.35 + 1.30 * c2);

    float omF = 1.0 - F;
    float f_TT = omF * omF;
    float f_TRT = f_TT * F;
    vec3 specR = vec3(F * (M_R * 1.18 + M_TRT * 0.24 * sheenBoost) * N_R);
    return specR + A_TT * (f_TT * M_TT * N_TT) + A_TRT * (f_TRT * M_TRT * N_TRT);
}

void main() {
    bool isVellus = (vMeta < 0.15);
    bool isStreak = (vMeta > 0.85);
    float edgeFade = 1.0 - smoothstep(0.55, 1.0, abs(vAcross));
    float rootFade = smoothstep(0.0, isVellus ? 0.16 : 0.032, vUParam);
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

    float strandJit = clamp((vMeta - 0.15) * 1.42857, 0.0, 1.0);
    // Subtle fiber-to-fiber cuticle orientation jitter breaks up synthetic plastic banding!
    vec3 Tjit = normalize(T + Napprox * ((strandJit - 0.5) * 0.075 + vAcross * 0.036));
    float cylFade = 0.74 + 0.36 * sqrt(clamp(1.0 - 0.58 * vAcross * vAcross, 0.25, 1.0));
    float sheenVar = 0.78 + 0.46 * strandJit;

    vec3 A_TT   = isStreak ? uStreakATT    : uBaseATT;
    vec3 A_TRT  = isStreak ? uStreakATRT   : uBaseATRT;
    vec3 bounce = isStreak ? uStreakBounce : uBaseBounce;

    float visKey = vLightVol.r;
    float visRim = vLightVol.g;
    float volAO  = vLightVol.b;
    // Preserve deep shadow troughs while keeping outer curl crests crisp & readable in dark rear views!
    float rootAO = mix(0.42, 1.0, smoothstep(0.0, 0.20, vUParam));
    float ao = rootAO * mix(0.48, 1.06, volAO);

    vec3 Lkey  = normalize(uKeyDir);
    vec3 Lfill = normalize(uFillDir);
    vec3 Lrim  = normalize(uRimDir);
    float headOccKey = mix(0.22, 1.0, smoothstep(-0.34, 0.36, dot(radN, Lkey)));
    float headOccRim = mix(0.32, 1.0, smoothstep(-0.38, 0.34, dot(radN, Lrim)));

    // 2 LUT fetches (Key + Rim) + Fill wrap-bounce + Grazing Rim/Sky Cuticle Fresnel!
    vec3 Lo = evalChiangV54(Tjit, V, Lkey, A_TT, A_TRT, cylFade, sheenVar) * uKeyColor * (visKey * headOccKey * 1.48)
            + evalChiangV54(Tjit, V, Lrim, A_TT, A_TRT, cylFade, sheenVar) * uRimColor * (visRim * headOccRim * 1.28);

    float sinTFill = sqrt(max(0.0, 1.0 - dot(Tjit, Lfill) * dot(Tjit, Lfill)));
    float sf2 = sinTFill * sinTFill;
    float fillSpec = (sf2 * sf2 * sf2) * 0.032 * sheenVar;
    Lo += (bounce * 0.19 + vec3(0.008 + fillSpec)) * uFillColor * (sinTFill * 0.65 * volAO);

    // Neutral sky-dome cuticle Fresnel sheen on outer locks (enhances dark curl/braid depth without warming blacks!)
    float ndv = clamp(abs(dot(Napprox, V)), 0.0, 1.0);
    float fresSky = (1.0 - ndv) * (1.0 - ndv) * 0.030 * smoothstep(0.30, 0.95, volAO);
    vec3 skyCuticle = (vec3(0.014, 0.015, 0.018) + vec3(0.92, 0.95, 1.00) * fresSky) * (0.72 + 0.56 * strandJit);
    float hemi = 0.5 * Napprox.y + 0.5;
    vec3 amb = (bounce * (isStreak ? 0.28 : 0.13) + skyCuticle) * mix(0.58, 1.26, hemi)
             * uAmbientStrength * ao * (0.36 + 0.64 * visKey);
    float rootSoft = mix(0.54, 1.0, smoothstep(0.0, 0.16, vUParam));
    vec3 color = ACESFilm(amb + Lo * (ao * rootSoft));

    // Fast accurate sRGB encode
    vec3 s1 = sqrt(clamp(color, 0.0, 1.0));
    color = mix(s1, sqrt(s1) * s1, 0.14);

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
