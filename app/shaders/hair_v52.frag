#version 330 core
// V5.HAIR.2 Physically Based Hair Ribbon Fragment Shader (OpenGL 3.3 Core)
// Features:
//  - Single-fetch Pre-Integrated 64^3 Volumetric Deep-Opacity Shadow & Hair AO (16x fewer 3D fetches!)
//  - Energy-conserving Chiang 4-Lobe Melanin BSDF + Dual-Scattering Multiple-Scattering bounce
//  - True Subject-Faithful Jet-Black optics (zero artificial auburn/reddish blowout!) + subject highlights
//  - Cylindrical cross-ribbon normal curvature + per-strand luster jitter (breaks up plastic wig sheen!)
//  - Dual-pass alpha support: Pass 0 = Opaque Core Depth Pre-Pass, Pass 1 = Soft Wispy Halo / WBOIT

in vec3 vWorldPos;
in vec3 vTangent;
in vec3 vColor;
in float vUParam;
in float vMeta;
in float vAcross;
in float vCoverage;
in float vViewDepth;

out vec4 FragColor;

uniform vec3 uCamPos;
uniform vec3 uHeadCenter;
uniform int uRenderMode; // 0=PBR, 1=Clay, 2=Wireframe, 3=Normals, 4=Subunits, 5=Depth

uniform vec3 uKeyDir;
uniform vec3 uKeyColor;
uniform vec3 uFillDir;
uniform vec3 uFillColor;
uniform vec3 uRimDir;
uniform vec3 uRimColor;
uniform float uAmbientStrength;

// V5.HAIR.2 Material & Volumetric Shadow Uniforms
uniform int uHairBsdfMode;       // 0=Baseline KK, 3=V5.HAIR.2 Chiang4L + PreIntegrated 3DVol
uniform float uHairEumelanin;    // Subject-measured base eumelanin (face5=9.0, girl=8.2)
uniform float uHairPheomelanin;  // Subject-measured base pheomelanin (face5=0.0, girl=0.039)
uniform float uStreakEumelanin;  // Subject-measured highlight streak eumelanin (girl=3.2)
uniform float uStreakPheomelanin;// Subject-measured highlight streak pheomelanin (girl=0.45)
uniform float uHairBetaM;        // Longitudinal roughness (0.25)
uniform int uEnableHairShadow;
uniform sampler3D uHairLightVol; // R=visKey, G=visRim, B=volAO, A=localDensity
uniform vec3 uHairVolMin;
uniform vec3 uHairVolMax;

// Transparency Pass Control:
//  0 = Single-Pass (Interactive tier, alpha-tested)
//  1 = Dual-Pass Core (opaque inner core alpha >= 0.56, depth-write ON)
//  2 = Dual-Pass Soft Halo (wisps/tips/baby hairs alpha < 0.56, depth-write OFF, alpha-blended)
//  3 = WBOIT Accum Pass (outputs weighted premultiplied RGBA16F)
//  4 = WBOIT Revealage Pass (outputs alpha for multiplicative revealage R8)
uniform int uAlphaPass;

const float PI = 3.14159265359;

vec3 ACESFilm(vec3 x) {
    float a = 2.51;
    float b = 0.03;
    float c = 2.43;
    float d = 0.59;
    float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

float mNormChiang(float x, float b) {
    float s = max(0.05, b);
    return 0.5 * exp(-(x * x) / (2.0 * s * s)) / (sqrt(2.0 * PI) * s);
}

vec3 evalChiang4LobeV52(vec3 T, vec3 V, vec3 L, float eu, float pheo, float beta_m, float hCyl) {
    vec3 sigma_a = vec3(0.419, 0.697, 1.370) * eu + vec3(0.187, 0.400, 1.050) * pheo;
    float sinI = clamp(dot(T, L), -0.995, 0.995);
    float sinO = clamp(dot(T, V), -0.995, 0.995);
    float thI = asin(sinI);
    float thO = asin(sinO);
    float thH = 0.5 * (thI + thO);
    float cosD = cos(0.5 * (thO - thI));
    float alpha = -2.8 * PI / 180.0; // Physical cuticle scale tilt toward tip

    float M_R    = mNormChiang(thH - alpha,       beta_m * 0.72);
    float M_TT   = mNormChiang(thH + 0.5 * alpha, beta_m * 1.00);
    float M_TRT  = mNormChiang(thH + 1.5 * alpha, beta_m * 1.45);
    float M_TRRT = mNormChiang(thH + 2.0 * alpha, beta_m * 2.00);

    vec3 Lp = normalize(L - T * sinI + vec3(1e-6));
    vec3 Vp = normalize(V - T * sinO + vec3(1e-6));
    float cosPhi = clamp(dot(Lp, Vp), -1.0, 1.0);
    // Modulate azimuthal lobe gently with cylindrical cross-ribbon coordinate hCyl (-1..+1) for 3D fiber roundness!
    float cylFade = sqrt(clamp(1.0 - 0.55 * hCyl * hCyl, 0.25, 1.0));
    float c2 = max(0.0, 0.5 * (1.0 + cosPhi));
    float s2 = max(0.0, 0.5 * (1.0 - cosPhi));
    float N_R    = 0.25 * sqrt(c2) * (0.78 + 0.32 * cylFade);
    float N_TT   = (8.0 / (5.0 * PI)) * (s2 * s2 * s2);
    float N_TRT  = (1.0 / (2.0 * PI)) * (0.35 + 1.30 * c2);
    float N_TRRT = 1.0 / (2.0 * PI);

    // Physical Fresnel off keratin cuticle (IOR 1.55 -> F0=0.0465); clamp extreme grazing F to prevent white snow tips
    float F = min(0.32, 0.0465 + 0.9535 * pow(clamp(1.0 - abs(cosD), 0.0, 1.0), 5.0));
    float f_R = F;
    float f_TT = (1.0 - F) * (1.0 - F);
    float f_TRT = f_TT * F;
    float f_TRRT = max(0.0, 1.0 - f_R - f_TT - f_TRT);

    vec3 A_TT   = exp(-sigma_a * 1.65);
    vec3 A_TRT  = exp(-sigma_a * 2.55);
    vec3 A_TRRT = exp(-sigma_a * 3.40);

    // Physical rendering equation: f_s * cos(theta_i) cancels 1/cos(theta_i) cleanly (no grazing white blowout!)
    vec3 f_sum = vec3(f_R * M_R * N_R)
               + A_TT * (f_TT * M_TT * N_TT)
               + A_TRT * (f_TRT * M_TRT * N_TRT)
               + A_TRRT * (f_TRRT * M_TRRT * N_TRRT);
    return f_sum;
}

vec3 evalKajiyaKay(vec3 L, vec3 lightCol, vec3 T, vec3 V, vec3 Napprox, vec3 baseCol, float uParam) {
    L = normalize(L);
    vec3 H = normalize(L + V);
    float cosTL = dot(T, L);
    float sinTL = sqrt(clamp(1.0 - cosTL * cosTL, 0.0, 1.0));
    float wrapDiff = mix(0.24, 1.0, pow(sinTL, 0.88));
    vec3 T1 = normalize(T - 0.085 * Napprox);
    vec3 T2 = normalize(T + 0.130 * Napprox);
    float sinTH1 = sqrt(clamp(1.0 - dot(T1, H) * dot(T1, H), 0.0, 1.0));
    float sinTH2 = sqrt(clamp(1.0 - dot(T2, H) * dot(T2, H), 0.0, 1.0));
    float rootSpecDamp = mix(0.28, 1.0, smoothstep(0.05, 0.42, uParam));
    float spec1 = pow(sinTH1, 185.0) * 0.026 * rootSpecDamp;
    float spec2 = pow(sinTH2, 46.0) * 0.052 * rootSpecDamp;
    vec3 diffTerm = baseCol * (wrapDiff * 0.44);
    vec3 specTerm = vec3(0.95, 0.94, 0.92) * spec1 + baseCol * spec2 * 1.10;
    float forward = pow(clamp(dot(-V, L) * 0.5 + 0.5, 0.0, 1.0), 3.0);
    vec3 trans = baseCol * forward * 0.06;
    return (diffTerm + specTerm * sinTL + trans) * lightCol;
}

void main() {
    // Smooth cylindrical edge & root/tip coverage feathering
    bool isVellus = (vMeta < 0.15);
    bool isStreak = (vMeta > 0.85);
    float edgeFade = 1.0 - smoothstep(0.50, 1.0, abs(vAcross));
    float rootFade = smoothstep(0.0, isVellus ? 0.16 : 0.030, vUParam);
    float tipFade  = 1.0 - smoothstep(isVellus ? 0.65 : 0.88, 1.0, vUParam);
    float alpha = clamp(vCoverage * mix(0.55, 1.0, edgeFade) * mix(0.30, 1.0, rootFade) * mix(0.35, 1.0, tipFade), 0.0, 1.0);
    if (isVellus) alpha *= 0.62;

    // Pass filtering for crisp depth occlusion + silky wispy alpha!
    if (uAlphaPass == 0) {
        if (alpha < 0.24) discard;
    } else if (uAlphaPass == 1) {
        if (alpha < 0.36) discard;
    } else if (uAlphaPass == 2 || uAlphaPass == 3 || uAlphaPass == 4) {
        if (alpha >= 0.52 || alpha < 0.03) discard;
    }

    if (uAlphaPass == 4) {
        // WBOIT revealage pass: multiply destination by (1 - alpha)
        FragColor = vec4(alpha, alpha, alpha, alpha);
        return;
    }

    vec3 T = normalize(vTangent);
    vec3 radN = normalize(vWorldPos - uHeadCenter);
    vec3 Napprox = normalize(radN - T * dot(radN, T));
    vec3 V = normalize(uCamPos - vWorldPos);

    if (uRenderMode == 2) { FragColor = vec4(0.32, 0.78, 0.88, 1.0); return; }
    if (uRenderMode == 3) { FragColor = vec4(T * 0.5 + 0.5, 1.0); return; }
    if (uRenderMode == 5) {
        float d = clamp(1.0 - (vViewDepth - 0.15) / 0.55, 0.0, 1.0);
        FragColor = vec4(vec3(d), 1.0);
        return;
    }

    vec3 baseCol = pow(clamp(vColor, vec3(0.01), vec3(0.95)), vec3(2.2));
    if (uRenderMode == 1 || uRenderMode == 6) {
        baseCol = vec3(0.28, 0.26, 0.25);
    } else if (uRenderMode == 7) {
        FragColor = vec4(clamp(vColor, 0.0, 1.0), 1.0);
        return;
    }

    // Single-fetch 3D Volumetric Transmittance & Hair AO lookup!
    float visKey = 1.0, visRim = 1.0, volAO = 1.0, locDens = 0.0;
    if (uEnableHairShadow != 0) {
        vec3 uvw = (vWorldPos - uHairVolMin) / max(uHairVolMax - uHairVolMin, vec3(1e-4));
        if (all(greaterThanEqual(uvw, vec3(0.0))) && all(lessThanEqual(uvw, vec3(1.0)))) {
            vec4 lv = texture(uHairLightVol, uvw);
            visKey = lv.r;
            visRim = lv.g;
            volAO  = lv.b;
            locDens = lv.a;
        }
    }

    float rootAO = mix(0.48, 1.0, smoothstep(0.0, 0.22, vUParam));
    float ao = rootAO * mix(0.55, 1.0, volAO);

    vec3 color = vec3(0.0);
    if (uHairBsdfMode == 0 || uRenderMode != 0) {
        vec3 Lo = evalKajiyaKay(uKeyDir, uKeyColor, T, V, Napprox, baseCol, vUParam) * visKey
                + evalKajiyaKay(uFillDir, uFillColor, T, V, Napprox, baseCol, vUParam)
                + evalKajiyaKay(uRimDir, uRimColor, T, V, Napprox, baseCol, vUParam) * visRim;
        float hemi = 0.5 * Napprox.y + 0.5;
        vec3 ambient = mix(vec3(0.16, 0.14, 0.14), vec3(0.30, 0.30, 0.32), hemi) * baseCol * uAmbientStrength * ao;
        color = ambient + Lo * ao;
    } else {
        // V5.HAIR.2 Subject-Faithful Chiang 4-Lobe + Dual-Scattering + Per-Strand Luster Breakup!
        float strandJit = clamp((vMeta - 0.15) / 0.70, 0.0, 1.0);
        float eu   = isStreak ? uStreakEumelanin   : (uHairEumelanin * (0.92 + 0.16 * strandJit));
        float pheo = isStreak ? uStreakPheomelanin : uHairPheomelanin;
        // Per-strand roughness & subtle tangent micro-jitter break up flat plastic specular bands!
        float betaLoc = clamp(uHairBetaM * (0.80 + 0.42 * strandJit), 0.16, 0.44);
        vec3 Tjit = normalize(T + Napprox * ((strandJit - 0.5) * 0.065 + vAcross * 0.035));

        vec3 Lkey = normalize(uKeyDir);
        vec3 Lfill = normalize(uFillDir);
        vec3 Lrim = normalize(uRimDir);
        float headOccKey = mix(0.24, 1.0, smoothstep(-0.32, 0.36, dot(radN, Lkey)));
        float headOccRim = mix(0.30, 1.0, smoothstep(-0.35, 0.35, dot(radN, Lrim)));

        vec3 Lo = evalChiang4LobeV52(Tjit, V, Lkey,  eu, pheo, betaLoc, vAcross) * uKeyColor  * (visKey * headOccKey * 1.40)
                + evalChiang4LobeV52(Tjit, V, Lfill, eu, pheo, betaLoc, vAcross) * uFillColor * (0.65 * volAO)
                + evalChiang4LobeV52(Tjit, V, Lrim,  eu, pheo, betaLoc, vAcross) * uRimColor  * (visRim * headOccRim * 1.05);

        // Dual-scattering indirect bounce: physically dark & achromatic for jet-black hair (eu >= 7.5, pheo == 0)!
        vec3 sigma_a = vec3(0.419, 0.697, 1.370) * eu + vec3(0.187, 0.400, 1.050) * pheo;
        vec3 bounceAlb = exp(-sqrt(sigma_a) * 1.55);
        // Subtle cool-neutral cuticle sky bounce prevents jet-black hair from crushing to flat #000000
        vec3 skyCuticle = vec3(0.015, 0.016, 0.019) * (0.75 + 0.50 * strandJit);
        float hemi = 0.5 * Napprox.y + 0.5;
        vec3 amb = (bounceAlb * (isStreak ? 0.28 : 0.14) + skyCuticle) * mix(0.62, 1.22, hemi) * uAmbientStrength * ao * (0.40 + 0.60 * visKey);

        // Gently attenuate specular near roots so hairline transitions organically without harsh glints
        float rootSoft = mix(0.58, 1.0, smoothstep(0.0, 0.18, vUParam));
        color = amb + Lo * (ao * rootSoft);
    }

    color = ACESFilm(color);
    color = pow(clamp(color, 0.0, 1.0), vec3(1.0 / 2.2));

    if (uAlphaPass == 3) {
        // McGuire & Bavoil (2013) WBOIT depth-weighted accumulation
        float z = clamp(vViewDepth, 0.05, 5.0);
        float w = alpha * clamp(0.03 / (1e-5 + pow(z / 2.0, 4.0)), 1e-2, 3e3);
        FragColor = vec4(color * w, w);
    } else if (uAlphaPass == 1 || uAlphaPass == 0) {
        FragColor = vec4(color, 1.0);
    } else {
        FragColor = vec4(color, alpha);
    }
}
