#version 330 core
in vec2 vUV;
out vec4 FragColor;

uniform int uBackdropMode;
uniform vec3 uBgColor;
uniform sampler2D uBlitTex;

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

void main() {
    if (uBackdropMode == 4) {
        FragColor = vec4(texture(uBlitTex, vUV).rgb, 1.0);
        return;
    }
    vec2 center = vec2(0.50, 0.56);
    vec2 d = (vUV - center) * vec2(1.25, 1.0);
    float dist = clamp(length(d) * 1.18, 0.0, 1.0);
    float falloff = smoothstep(0.0, 1.0, dist);
    float radial = 1.0 - falloff;

    vec3 col = uBgColor;
    if (uBackdropMode == 1) {
        // Dark-slate neutral studio vignette (#111318 outer -> #242A37 center glow)
        vec3 outer = vec3(0.068, 0.076, 0.095);
        vec3 inner = vec3(0.145, 0.165, 0.205);
        col = mix(outer, inner, radial * 0.88 + 0.12 * (1.0 - vUV.y));
    } else if (uBackdropMode == 2) {
        // Warm portrait vignette
        vec3 outer = vec3(0.082, 0.074, 0.068);
        vec3 inner = vec3(0.175, 0.155, 0.138);
        col = mix(outer, inner, radial * 0.90);
    } else if (uBackdropMode == 3) {
        // Neutral mid-gray sweep
        vec3 outer = vec3(0.220, 0.232, 0.255);
        vec3 inner = vec3(0.355, 0.368, 0.392);
        col = mix(outer, inner, radial * 0.92);
    } else if (uBackdropMode == 5) {
        // Light seamless paper, a little darker towards the corners
        col = mix(vec3(0.700, 0.705, 0.720), vec3(0.845, 0.848, 0.858), radial);
    }

    // Subtle 8-bit dither to prevent gradient banding
    col += (hash12(gl_FragCoord.xy) - 0.5) / 255.0;
    FragColor = vec4(max(col, vec3(0.0)), 1.0);
}
