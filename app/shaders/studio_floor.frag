#version 330 core
in vec3 vWorldPos;
out vec4 FragColor;

uniform vec3 uFloorCenter;
uniform vec3 uFootL;
uniform vec3 uFootR;
uniform vec3 uPelvisPos;

void main() {
    vec2 d = vWorldPos.xz - uFloorCenter.xz;
    float r = length(d);
    float fade = 1.0 - smoothstep(0.65, 2.35, r);
    if (fade < 0.01) discard;

    // Subtle dark studio gradient + subtle radial grid ticks
    vec3 baseCol = mix(vec3(0.068, 0.075, 0.090), vec3(0.112, 0.124, 0.145), fade);

    // Dual-foot soft contact occlusion shadows + gentle center torso shadow
    float dL = length(vWorldPos.xz - uFootL.xz);
    float dR = length(vWorldPos.xz - uFootR.xz);
    float dP = length(vWorldPos.xz - uPelvisPos.xz);
    float hL = smoothstep(0.28, 0.0, max(0.0, uFootL.y - uFloorCenter.y));
    float hR = smoothstep(0.28, 0.0, max(0.0, uFootR.y - uFloorCenter.y));

    float shL = 1.0 - 0.62 * exp(-dL * dL / 0.022) * hL;
    float shR = 1.0 - 0.62 * exp(-dR * dR / 0.022) * hR;
    float shP = 1.0 - 0.28 * exp(-dP * dP / 0.140);
    float shadow = shL * shR * shP;

    // Crisp hairline circular turntable ring on studio floor
    float ring = smoothstep(0.012, 0.002, abs(r - 0.62)) * 0.08 * fade;
    vec3 col = baseCol * shadow + vec3(0.22, 0.45, 0.62) * ring;
    FragColor = vec4(col, fade * 0.92);
}
