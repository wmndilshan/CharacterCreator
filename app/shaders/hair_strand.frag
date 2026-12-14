#version 330 core

in vec3 vWorldPos;
in vec3 vTangent;
in vec3 vColor;
in float vUParam;
in float vViewDepth;

out vec4 FragColor;

uniform vec3 uCamPos;
uniform int uRenderMode; // 0=PBR, 1=Clay, 2=Wireframe, 3=Normals, 4=Subunits, 5=Depth

uniform vec3 uKeyDir;
uniform vec3 uKeyColor;
uniform vec3 uFillDir;
uniform vec3 uFillColor;
uniform vec3 uRimDir;
uniform vec3 uRimColor;
uniform float uAmbientStrength;

// UHHR R19 -> FaceBuilder OpenGL 3.3 Core Integration Uniforms
// uHairBsdfMode:
//   0 = Baseline FaceBuilder Kajiya-Kay (exact control)
//   1 = Raw hair-research-cloud uhhr_r19_opengl_harness.cpp (ablation control)
//   2 = Corrected UHHR Chiang 4-Lobe Melanin + 3D Volumetric Deep-Opacity Self-Shadowing
uniform int uHairBsdfMode;
uniform float uHairEumelanin;
uniform float uHairPheomelanin;
uniform float uHairBetaM;
uniform int uEnableHairShadow;
uniform sampler3D uHairDensityTex;
uniform vec3 uHairVolMin;
uniform vec3 uHairVolMax;

const float PI = 3.14159265359;

vec3 ACESFilm(vec3 x) {
    float a = 2.51;
    float b = 0.03;
    float c = 2.43;
    float d = 0.59;
    float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

// ----------------------------------------------------------------------------
// Mode 0: Baseline FaceBuilder Kajiya-Kay (preserved verbatim for A/B control)
// ----------------------------------------------------------------------------
vec3 evalKajiyaKay(vec3 L, vec3 lightCol, vec3 T, vec3 V, vec3 Napprox, vec3 baseCol, float uParam) {
    L = normalize(L);
    vec3 H = normalize(L + V);

    float cosTL = dot(T, L);
    float sinTL = sqrt(clamp(1.0 - cosTL * cosTL, 0.0, 1.0));
    float wrapDiff = mix(0.24, 1.0, pow(sinTL, 0.88));

    vec3 T1 = normalize(T - 0.085 * Napprox);
    vec3 T2 = normalize(T + 0.130 * Napprox);
    float cosTH1 = dot(T1, H);
    float cosTH2 = dot(T2, H);
    float sinTH1 = sqrt(clamp(1.0 - cosTH1 * cosTH1, 0.0, 1.0));
    float sinTH2 = sqrt(clamp(1.0 - cosTH2 * cosTH2, 0.0, 1.0));

    float rootSpecDamp = mix(0.28, 1.0, smoothstep(0.05, 0.42, uParam));
    float spec1 = pow(sinTH1, 185.0) * 0.026 * rootSpecDamp;
    float spec2 = pow(sinTH2, 46.0) * 0.052 * rootSpecDamp;

    vec3 diffTerm = baseCol * (wrapDiff * 0.44);
    vec3 specTerm = vec3(0.95, 0.94, 0.92) * spec1 + baseCol * spec2 * 1.10;
    float forward = pow(clamp(dot(-V, L) * 0.5 + 0.5, 0.0, 1.0), 3.0);
    vec3 trans = baseCol * forward * 0.06;

    return (diffTerm + specTerm * sinTL + trans) * lightCol;
}

// ----------------------------------------------------------------------------
// Mode 1: Raw hair-research-cloud uhhr_r19_opengl_harness.cpp (ablation)
// ----------------------------------------------------------------------------
float gLobeRaw(float x, float b) {
    float inv = 1.0 / max(1e-4, b * b);
    return exp(-0.5 * x * x * inv) / (sqrt(2.0 * PI) * max(1e-4, b));
}

vec3 evalRawCloudGL33(vec3 T, vec3 V, vec3 L, vec3 sigma_a, float beta_m) {
    float sin_ti = clamp(dot(T, L), -0.999, 0.999);
    float sin_to = clamp(dot(T, V), -0.999, 0.999);
    float ti = asin(sin_ti), to = asin(sin_to);
    float th_h = 0.5 * (ti + to), cos_td = max(0.05, cos(0.5 * (ti - to)));
    vec3 lp = L - T * sin_ti, vp = V - T * sin_to;
    float cos_phi = clamp(dot(lp, vp) / max(1e-5, length(lp) * length(vp)), -1.0, 1.0);
    float phi = acos(cos_phi);
    float F = 0.0465 + 0.9535 * pow(1.0 - cos_td, 5.0);
    vec3 T_abs = exp(-sigma_a * (1.8 / cos_td));
    float alpha_tilt = 0.035; // Raw cloud harness sign (opposite to Chiang -2.8 deg)
    float M_R = gLobeRaw(th_h - alpha_tilt, beta_m * 0.85);
    float M_TT = gLobeRaw(th_h + 0.5 * alpha_tilt, beta_m * 0.55);
    float M_TRT = gLobeRaw(th_h + 1.5 * alpha_tilt, beta_m * 1.45);
    vec3 A_R = vec3(F), A_TT = (1.0 - F) * (1.0 - F) * T_abs, A_TRT = A_TT * T_abs * F, A_MS = A_TRT * T_abs * 0.35;
    vec3 sum = A_R * (M_R * 0.25 * cos(0.5 * phi)) + A_TT * (M_TT * exp(-3.65 * cos_phi - 3.98))
             + A_TRT * (M_TRT * 0.16 * (0.5 + 0.5 * cos(phi))) + A_MS * (0.18 / PI);
    return min(sum, vec3(0.995));
}

// ----------------------------------------------------------------------------
// Mode 2: Corrected UHHR Chiang 4-Lobe Melanin BSDF (white-furnace verified,
// exact parity with uhhr_r19_pathtracer.cpp) + 3D Volumetric Deep-Opacity Shadow
// ----------------------------------------------------------------------------
float mNormChiang(float x, float b) {
    float s = max(0.05, b);
    return 0.5 * exp(-(x * x) / (2.0 * s * s)) / (sqrt(2.0 * PI) * s);
}

vec3 evalChiang4LobeCorrected(vec3 T, vec3 V, vec3 L, float eu, float pheo, float beta_m, float uParam) {
    float eu_u = max(0.05, eu * (1.04 - 0.12 * uParam));
    vec3 sigma_a = vec3(0.419, 0.697, 1.370) * eu_u + vec3(0.187, 0.400, 1.050) * pheo;
    float sinI = clamp(dot(T, L), -0.995, 0.995);
    float sinO = clamp(dot(T, V), -0.995, 0.995);
    float thI = asin(sinI), thO = asin(sinO), thH = 0.5 * (thI + thO);
    float cosD = cos(0.5 * (thO - thI));
    float alpha = -2.8 * PI / 180.0; // Physical cuticle tilt toward tip

    float M_R    = mNormChiang(thH - alpha,       beta_m * 0.55);
    float M_TT   = mNormChiang(thH + 0.5 * alpha, beta_m * 1.00);
    float M_TRT  = mNormChiang(thH + 1.5 * alpha, beta_m * 1.45);
    float M_TRRT = mNormChiang(thH + 2.0 * alpha, beta_m * 2.00);

    vec3 Lp = normalize(L - T * sinI + vec3(1e-6));
    vec3 Vp = normalize(V - T * sinO + vec3(1e-6));
    float cosPhi = clamp(dot(Lp, Vp), -1.0, 1.0);
    float c2 = max(0.0, 0.5 * (1.0 + cosPhi));
    float s2 = max(0.0, 0.5 * (1.0 - cosPhi));
    float N_R    = 0.25 * sqrt(c2);
    float N_TT   = (8.0 / (5.0 * PI)) * (s2 * s2 * s2);
    float N_TRT  = (1.0 / (2.0 * PI)) * (0.35 + 1.30 * c2);
    float N_TRRT = 1.0 / (2.0 * PI);

    float F = 0.0465 + 0.9535 * pow(clamp(1.0 - abs(cosD), 0.0, 1.0), 5.0);
    float f_R = F;
    float f_TT = (1.0 - F) * (1.0 - F);
    float f_TRT = f_TT * F;
    float f_TRRT = max(0.0, 1.0 - f_R - f_TT - f_TRT);

    vec3 A_TT   = exp(-sigma_a * 1.65);
    vec3 A_TRT  = exp(-sigma_a * 2.55);
    vec3 A_TRRT = exp(-sigma_a * 3.40);

    float cosI = sqrt(max(1e-4, 1.0 - sinI * sinI));
    vec3 f_sum = vec3(f_R * M_R * N_R)
               + A_TT * (f_TT * M_TT * N_TT)
               + A_TRT * (f_TRT * M_TRT * N_TRT)
               + A_TRRT * (f_TRRT * M_TRRT * N_TRRT);
    return f_sum / max(0.18, cosI);
}

// 8-step Volumetric Deep-Opacity Shadow March (Beer-Lambert transmittance exp(-tau))
float evalHairSelfShadow(vec3 worldPos, vec3 lightDir) {
    if (uEnableHairShadow == 0) return 1.0;
    vec3 invExt = 1.0 / max(uHairVolMax - uHairVolMin, vec3(1e-4));
    float tau = 0.0;
    const float stepLen = 0.011;
    for (int i = 1; i <= 8; ++i) {
        vec3 p = worldPos + lightDir * (float(i) * stepLen);
        vec3 uvw = (p - uHairVolMin) * invExt;
        if (all(greaterThanEqual(uvw, vec3(0.0))) && all(lessThanEqual(uvw, vec3(1.0)))) {
            tau += texture(uHairDensityTex, uvw).r * 0.58;
        }
    }
    return mix(0.20, 1.0, exp(-tau));
}

void main() {
    vec3 T = normalize(vTangent);
    vec3 headCenter = vec3(0.0, 0.028, -0.056);
    vec3 radN = normalize(vWorldPos - headCenter);
    vec3 Napprox = normalize(radN - T * dot(radN, T));
    vec3 V = normalize(uCamPos - vWorldPos);

    if (uRenderMode == 2) {
        FragColor = vec4(0.32, 0.78, 0.88, 1.0);
        return;
    }
    if (uRenderMode == 3) {
        FragColor = vec4(T * 0.5 + 0.5, 1.0);
        return;
    }
    if (uRenderMode == 5) {
        float d = clamp(1.0 - (vViewDepth - 0.15) / 0.55, 0.0, 1.0);
        FragColor = vec4(vec3(d), 1.0);
        return;
    }
    if (uRenderMode == 13) {
        FragColor = vec4(vUParam, 0.35, 0.15, 1.0);
        return;
    }

    vec3 baseCol;
    if (uRenderMode == 1 || uRenderMode == 6) {
        baseCol = (uRenderMode == 6) ? vec3(0.32, 0.32, 0.32) : vec3(0.28, 0.26, 0.25);
    } else if (uRenderMode == 4) {
        baseCol = pow(vec3(0.72, 0.42, 0.16), vec3(2.2));
    } else {
        baseCol = pow(clamp(vColor, vec3(0.01), vec3(0.95)), vec3(2.2));
        if (uRenderMode == 7) {
            FragColor = vec4(clamp(vColor, 0.0, 1.0), 1.0);
            return;
        }
    }

    float rootAO = mix(0.55, 1.0, smoothstep(0.0, 0.25, vUParam));
    float tipSoft = mix(1.0, 0.92, smoothstep(0.75, 1.0, vUParam));
    float ao = (uRenderMode == 11) ? 1.0 : (rootAO * tipSoft);

    vec3 color = vec3(0.0);
    if (uHairBsdfMode == 0 || uRenderMode != 0) {
        // Baseline FaceBuilder Kajiya-Kay
        vec3 Lo = vec3(0.0);
        Lo += evalKajiyaKay(uKeyDir,  uKeyColor,  T, V, Napprox, baseCol, vUParam);
        Lo += evalKajiyaKay(uFillDir, uFillColor, T, V, Napprox, baseCol, vUParam);
        Lo += evalKajiyaKay(uRimDir,  uRimColor,  T, V, Napprox, baseCol, vUParam);
        float hemi = 0.5 * Napprox.y + 0.5;
        vec3 ambient = mix(vec3(0.16, 0.14, 0.14), vec3(0.30, 0.30, 0.32), hemi) * baseCol * uAmbientStrength * ao;
        color = ambient + Lo * ao;
    } else if (uHairBsdfMode == 1) {
        // Raw hair-research-cloud GL33 harness (ablation: unshadowed, raw alpha_tilt sign)
        vec3 sigma_a = vec3(0.419, 0.697, 1.370) * uHairEumelanin + vec3(0.187, 0.400, 1.050) * uHairPheomelanin;
        vec3 Lo = evalRawCloudGL33(T, V, normalize(uKeyDir), sigma_a, uHairBetaM) * uKeyColor
                + evalRawCloudGL33(T, V, normalize(uFillDir), sigma_a, uHairBetaM) * uFillColor * 0.55
                + evalRawCloudGL33(T, V, normalize(uRimDir), sigma_a, uHairBetaM) * uRimColor * 0.55;
        vec3 amb = exp(-sigma_a * 0.9) * vec3(0.10, 0.11, 0.13) * uAmbientStrength;
        color = amb + Lo;
    } else {
        // Mode 2: Corrected UHHR Chiang 4-Lobe Melanin + 3D Volumetric Deep-Opacity Self-Shadowing
        // Modulate melanin subtly per-strand from baked strand luminance variance (preserves lock contrast)
        float sv = clamp(dot(vColor, vec3(0.333)) * 12.5, 0.80, 1.24);
        float euLoc = max(0.08, uHairEumelanin * (1.14 - 0.22 * (sv - 0.80) / 0.44));
        vec3 Lkey = normalize(uKeyDir);
        vec3 Lfill = normalize(uFillDir);
        vec3 Lrim = normalize(uRimDir);

        float visKey = evalHairSelfShadow(vWorldPos, Lkey);
        float visRim = evalHairSelfShadow(vWorldPos, Lrim);
        float headOccKey = mix(0.28, 1.0, smoothstep(-0.35, 0.35, dot(radN, Lkey)));

        vec3 Lo = evalChiang4LobeCorrected(T, V, Lkey, euLoc, uHairPheomelanin, uHairBetaM, vUParam) * uKeyColor * (visKey * headOccKey * 1.45)
                + evalChiang4LobeCorrected(T, V, Lfill, euLoc, uHairPheomelanin, uHairBetaM, vUParam) * uFillColor * (0.75 * ao)
                + evalChiang4LobeCorrected(T, V, Lrim, euLoc, uHairPheomelanin, uHairBetaM, vUParam) * uRimColor * (visRim * 1.15);

        // Multiple-scattering indirect hair-to-hair bounce albedo from melanin absorption
        vec3 sigma_a = vec3(0.419, 0.697, 1.370) * euLoc + vec3(0.187, 0.400, 1.050) * uHairPheomelanin;
        vec3 bounceAlb = exp(-sigma_a * 1.15);
        float hemi = 0.5 * Napprox.y + 0.5;
        vec3 amb = (bounceAlb * 0.16 + vec3(0.010, 0.010, 0.012)) * mix(0.65, 1.20, hemi) * uAmbientStrength * ao * (0.45 + 0.55 * visKey);
        color = (amb + Lo * ao) * (0.85 + 0.30 * sv);
    }

    color = ACESFilm(color);
    color = pow(clamp(color, 0.0, 1.0), vec3(1.0 / 2.2));
    FragColor = vec4(color, 1.0);
}
