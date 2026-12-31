#version 330 core
// One lash = a ribbon that always faces the camera; colour is worked out per vertex.
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aTan;
layout(location = 2) in vec4 aData; // side (-1/+1), u root..tip, seed, width (m)

uniform mat4 uModel, uVP;
uniform mat3 uNormMat;
uniform vec3 uCamPos;
uniform vec2 uViewport;
uniform float uFocalY;
uniform vec3 uKeyDir, uKeyColor, uFillDir, uFillColor;
uniform float uAmbient, uRoughness, uDyeMix;
uniform vec3 uSigma, uDye;
uniform int uToneMapLegacy;

out vec4 vColAlpha;
out float vCross;

vec3 acesChannel(vec3 x) { return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0); }
vec3 toneMap(vec3 x) {   // as cc_lighting.glsl ccToneMap
    x = max(x, vec3(0.0));
    vec3 pc = acesChannel(x);
    float m = max(max(x.r, x.g), x.b);
    if (uToneMapLegacy == 1 || m < 1e-6) return pc;
    float tm = acesChannel(vec3(m)).r;
    return mix(x * (tm / m), pc, smoothstep(0.82, 1.0, tm));
}

void main() {
    vec3 P = (uModel * vec4(aPos, 1.0)).xyz;
    vec3 T = normalize(uNormMat * aTan);
    vec4 cp = uVP * vec4(P, 1.0), ct = uVP * vec4(P + T * 0.0005, 1.0);
    vec2 d = (ct.xy / max(ct.w, 1e-5) - cp.xy / max(cp.w, 1e-5)) * uViewport;
    float dl = length(d);
    vec2 dir = dl > 1e-6 ? d / dl : vec2(1.0, 0.0);
    float wPx = aData.w * uFocalY / max(cp.w, 1e-4);
    float wDraw = max(wPx, 1.0);
    float cover = clamp(1.25 * wPx / wDraw, 0.0, 1.0);   // thinner than a pixel: fainter, not thicker
    cp.xy += vec2(-dir.y, dir.x) * aData.x * (0.5 * wDraw + 0.5) * (2.0 / uViewport) * cp.w;
    gl_Position = cp;

    float u = aData.y;
    vec3 V = normalize(uCamPos - P);
    vec3 albedo = mix(exp(-uSigma * (1.1 + 0.35 * aData.z)), uDye, uDyeMix);
    float tk = dot(T, uKeyDir), tf = dot(T, uFillDir);
    float sinK = sqrt(max(0.0, 1.0 - tk * tk)), sinF = sqrt(max(0.0, 1.0 - tf * tf));
    float th = dot(T, normalize(uKeyDir + V));
    float e = mix(90.0, 6.0, clamp(uRoughness, 0.0, 1.0));
    // a ribbon has no far side: only the part of the lash turned to the lamp mirrors it, and roots stand in the lid's shade. Without
    // this a strong side lamp turned dark lashes white.
    vec3 across = normalize(V - T * dot(V, T) + 1e-5);
    float spec = pow(max(0.0, 1.0 - th * th), 0.5 * e) * mix(0.022, 0.005, uRoughness) * clamp(0.5 + 0.5 * dot(across, uKeyDir), 0.0, 1.0) * smoothstep(0.1, 0.7, u);
    float ao = mix(0.55, 1.0, smoothstep(0.0, 0.35, u));
    vec3 lin = (albedo * (uKeyColor * sinK * 0.30 + uFillColor * sinF * 0.20 + vec3(uAmbient * 0.36)) + uKeyColor * spec) * ao;
    vec3 s = sqrt(toneMap(lin));
    vColAlpha = vec4(s * (1.135 - 0.135 * s), cover * mix(0.96, 0.62, smoothstep(0.55, 1.0, u)));
    vCross = aData.x;
}
