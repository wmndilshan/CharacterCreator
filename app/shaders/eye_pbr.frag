#version 330 core

in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vTexCoord;
in float vViewDepth;

out vec4 FragColor;

uniform vec3 uCamPos;
uniform vec3 uEyeCenter;
uniform mat4 uModel;
uniform int uRenderMode; // 0=PBR, 1=Clay, 2=Wireframe, 3=Normals, 4=Subunits, 5=Depth

uniform sampler2D uAlbedoTex;
uniform int uHasTexture;
uniform vec3 uWireframeColor;

uniform vec3 uKeyDir;
uniform vec3 uKeyColor;
uniform vec3 uFillDir;
uniform vec3 uFillColor;
uniform vec3 uRimDir;
uniform vec3 uRimColor;
uniform float uAmbientStrength;

uniform vec4 uEyeParamsA; // x: irisBrightness, y: irisScale, z: limbusDarkness, w: corneaWetness
uniform vec4 uEyeParamsB; // x: scleraBrightness, y: scleraWarmth, z: pupilScale, w: refractionStrength
uniform vec3 uIrisTint;

#include "cc_lighting.glsl"

const float PI = 3.14159265359;
const float kCorneaIOR = 1.376;

float DistributionGGX(vec3 N, vec3 H, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float denom = (NdotH * NdotH * (a2 - 1.0) + 1.0);
    return a2 / max(PI * denom * denom, 1e-6);
}

float GeometrySchlickGGX(float NdotV, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return NdotV / max(NdotV * (1.0 - k) + k, 1e-6);
}

vec3 FresnelSchlick(float cosTheta, vec3 F0) {
    float om = clamp(1.0 - cosTheta, 0.0, 1.0);
    float om2 = om * om;
    return F0 + (1.0 - F0) * (om2 * om2 * om);
}

vec3 ACESFilm(vec3 x) {
    float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
    vec3 N = normalize(vNormal);
    if (!gl_FrontFacing) N = -N;
    vec3 V = normalize(uCamPos - vWorldPos);

    if (uRenderMode == 2) {
        FragColor = vec4(uWireframeColor, 1.0);
        return;
    }
    if (uRenderMode == 3) {
        FragColor = vec4(N * 0.5 + 0.5, 1.0);
        return;
    }
    if (uRenderMode == 5) {
        float d = clamp(1.0 - (vViewDepth - 0.15) / 0.55, 0.0, 1.0);
        FragColor = vec4(vec3(d), 1.0);
        return;
    }
    if (uRenderMode == 13) {
        FragColor = vec4(fract(vTexCoord.x), fract(vTexCoord.y), 0.15, 1.0);
        return;
    }

    // eyelid AO direction in head space (uEyeCenter is world space): under head animation a rest-pose centre
    // misplaced the lid occlusion as a dark patch over the eye
    vec3 localDir = normalize(transpose(mat3(uModel)) * (vWorldPos - uEyeCenter));
    vec2 uvCentered = vTexCoord - vec2(0.5);
    float rUV = length(uvCentered);

    // Iris region mask (~ rUV <= 0.258 / irisScale)
    float irisSc = max(uEyeParamsA.y, 0.5);
    float rUVScaled = rUV / irisSc;
    float irisMask = 1.0 - smoothstep(0.236, 0.260, rUVScaled);

    if (uRenderMode == 1 || uRenderMode == 6) {
        vec3 clay = (uRenderMode == 6) ? vec3(0.36, 0.36, 0.36) : vec3(0.32, 0.30, 0.29);
        vec3 diff = clay * (0.35 + 0.65 * max(dot(N, normalize(uKeyDir)), 0.0));
        vec3 col = ACESFilm(diff * 1.15);
        FragColor = vec4(pow(col, vec3(1.0 / 2.2)), 1.0);
        return;
    }
    if (uRenderMode == 4) {
        vec3 subCol = mix(vec3(0.92, 0.94, 0.96), vec3(0.18, 0.72, 0.92), irisMask);
        vec3 col = ACESFilm(subCol * 0.85);
        FragColor = vec4(pow(col, vec3(1.0 / 2.2)), 1.0);
        return;
    }

    // Corneal refraction (test/shaders/eye.frag IOR = 1.376): bends refracted ray inward inside iris chamber
    vec2 uvForIris = vec2(0.5) + uvCentered / irisSc;
    vec2 refractedUV = mix(vTexCoord, uvForIris, irisMask);
    if (rUVScaled < 0.268) {
        vec3 R = refract(-V, N, 1.0 / kCorneaIOR);
        vec2 offsetUV = R.xy * (0.028 * uEyeParamsB.w) * irisMask;
        refractedUV = clamp(refractedUV + offsetUV, vec2(0.002), vec2(0.998));
    }

    vec3 albedo = vec3(0.75, 0.73, 0.70);
    if (uHasTexture == 1) {
        albedo = texture(uAlbedoTex, refractedUV).rgb;
    }
    if (uRenderMode == 7) {
        FragColor = vec4(pow(clamp(albedo, 0.0, 1.0), vec3(1.0 / 2.2)), 1.0);
        return;
    }

    // Apply subtle pupil scale + iris grading + sclera grading (defaults = 1.0, zero change to praised eye look!)
    if (abs(uEyeParamsB.z - 1.0) > 0.01 && rUVScaled < 0.14) {
        float pR = 0.092 * clamp(uEyeParamsB.z, 0.6, 1.5);
        float pDark = 1.0 - smoothstep(pR * 0.75, pR * 1.15, rUVScaled);
        albedo = mix(albedo, vec3(0.012, 0.010, 0.010), pDark * irisMask);
    }
    albedo = mix(albedo * vec3(uEyeParamsB.x * 0.96) * (1.0 + vec3(0.08, 0.02, -0.06) * uEyeParamsB.y),
                 albedo * uIrisTint * uEyeParamsA.x, irisMask);

    // Limbal ring darkening, subtle radial iris chamber depth, warm scleral periphery, symmetrical caruncle warmth
    float limbusBand = smoothstep(0.214, 0.244, rUVScaled) * (1.0 - smoothstep(0.244, 0.274, rUVScaled));
    albedo *= mix(1.0, clamp(1.0 - 0.48 * uEyeParamsA.z, 0.12, 1.0), limbusBand);
    albedo *= mix(1.0, 1.0 - 0.18 * smoothstep(0.11, 0.23, rUVScaled), irisMask);
    float scleraPeriphery = smoothstep(0.275, 0.48, rUV);
    albedo *= mix(vec3(1.0), vec3(0.92, 0.80, 0.75), scleraPeriphery * 0.56);
    float medialZone = smoothstep(0.0035, 0.0105, abs(uEyeCenter.x) - abs(vWorldPos.x)) * smoothstep(0.29, 0.47, rUV);
    albedo = mix(albedo, vec3(0.74, 0.36, 0.34), medialZone * 0.46);

    // Upper eyelid & lateral/medial canthus cast AO + wet lower-lid tear-meniscus specular band
    float lidTopAO = 1.0 - smoothstep(-0.02, 0.36, localDir.y) * 0.72;
    float lowerLidAO = 1.0 - smoothstep(-0.20, -0.45, localDir.y) * 0.26;
    float sideAO = 1.0 - smoothstep(0.36, 0.78, abs(localDir.x)) * 0.40;
    float ao = (uRenderMode == 11) ? 1.0 : (lidTopAO * lowerLidAO * sideAO);
    float tearMeniscus = exp(-((localDir.y + 0.29) * (localDir.y + 0.29)) / 0.0032) * (1.0 - smoothstep(0.45, 0.78, abs(localDir.x)));

    // Diffuse term uses recessed iris normal (slightly flattened toward planar iris face)
    vec3 irisN = normalize(mix(N, normalize(vec3(N.x * 0.55, N.y * 0.55, N.z + 0.65)), irisMask * 0.65));

    vec3 Lo = vec3(0.0);
    vec3 dirs[3] = vec3[3](normalize(uKeyDir), normalize(uFillDir), normalize(uRimDir));
    vec3 cols[3] = vec3[3](uKeyColor, uFillColor, uRimColor);

    // key-light shadow: the upper lid and lashes-free lid margin shadow the eyeball (1.0 exactly when shadows are off)
    float keyVis = ccKeyShadow(vWorldPos, N, dirs[0]);
    for (int i = 0; i < 3; ++i) {
        vec3 L = dirs[i];
        vec3 H = normalize(L + V);
        float NdotL = dot(irisN, L);
        float wrap = clamp((NdotL + 0.18) / 1.18, 0.0, 1.0);
        vec3 diffuse = (uRenderMode == 9) ? vec3(0.0) : (albedo / PI) * wrap;

        // Wet tear-film dual-lobe corneal specular on outer corneal normal N
        float NdotV = max(dot(N, V), 0.001);
        float NdotLc = max(dot(N, L), 0.0);
        vec3 F = FresnelSchlick(max(dot(H, V), 0.0), vec3(0.025));

        float D_sharp = DistributionGGX(N, H, 0.045);
        float G_sharp = GeometrySchlickGGX(NdotV, 0.045) * GeometrySchlickGGX(NdotLc, 0.045);
        vec3 specSharp = (D_sharp * G_sharp * F) / max(4.0 * NdotV * NdotLc, 1e-4) * NdotLc;

        float D_broad = DistributionGGX(N, H, 0.16);
        float G_broad = GeometrySchlickGGX(NdotV, 0.16) * GeometrySchlickGGX(NdotLc, 0.16);
        vec3 specBroad = (D_broad * G_broad * F) / max(4.0 * NdotV * NdotLc, 1e-4) * NdotLc;

        vec3 specTerm = (uRenderMode == 8) ? vec3(0.0)
                      : (specSharp * 0.80 + specBroad * (0.34 + 0.98 * tearMeniscus)) * mix(0.68, 1.48, irisMask) * uEyeParamsA.w;
        Lo += (diffuse + specTerm) * (cols[i] * (i == 0 ? keyVis : 1.0));
    }

    float hemi = 0.5 * N.y + 0.5;
    vec3 ambient = (uRenderMode == 9) ? vec3(0.0) : mix(vec3(0.18, 0.17, 0.17), vec3(0.34, 0.35, 0.38), hemi) * albedo * uAmbientStrength * ao;

    vec3 color = ambient + Lo * ao;
    if (uRenderMode != 8) {
        // the wet cornea mirrors the lamp as a shape and the room as a gradient; without them the eye looks dead. A lamp smaller
        // than about a window pane is drawn as one, since its real image would be a few pixels
        vec3 R = reflect(-V, N), L = normalize(dirs[0] + 0.45 * V);     // drawn a little towards the viewer, so the upper lid does not hide it
        vec3 side = normalize(cross(vec3(0.0, 1.0, 0.0), L) + vec3(1e-5, 0.0, 0.0)), up = cross(L, side);
        float s = clamp(0.6 * uShadowLightSize, 0.13, 0.24);
        vec2 q = abs(vec2(dot(R, side), dot(R, up))) / vec2(s, 1.35 * s);
        float pane = (1.0 - smoothstep(0.80, 1.05, q.x)) * (1.0 - smoothstep(0.80, 1.05, q.y)) * step(0.0, dot(R, L));
        vec3 Fr = FresnelSchlick(max(dot(N, V), 0.0), vec3(0.025)) * uEyeParamsA.w;
        color += Fr * uKeyColor * pane * 0.14 / (s * s) * max(keyVis, 0.55);
        color += Fr * mix(vec3(0.05), vec3(1.5, 1.6, 1.8), smoothstep(-0.25, 0.75, R.y)) * uAmbientStrength * ao;
    }
    color = ccToneMap(color);
    vec3 s1 = sqrt(clamp(color, 0.0, 1.0));
    FragColor = vec4((uOutputSrgb != 0) ? ccLinearToSrgb(color) : mix(s1, sqrt(s1), 0.157), 1.0);
}

