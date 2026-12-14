#version 330 core
// Dedicated branch-free lock-ribbon fragment shader (1 RT send on Intel Gen6 SIMD16).
in vec4 vColAlpha;
in vec4 vGeom; // x: side [-1..1], y: fibPhase, z: mfMix [0..1], w: 0

uniform float uFibreK;
uniform float uLockAlpha;

out vec4 FragColor;

void main() {
    if (uFibreK <= 0.0) {
        FragColor = vec4(vColAlpha.rgb, 1.0);
        return;
    }
    float s = vGeom.x;
    float u2 = clamp(s * s, 0.0, 1.0);
    float env = (1.0 - u2) * (1.0 - 0.35 * u2);
    float mf = vGeom.z;
    float fib = abs(fract(s * uFibreK + vGeom.y) * 2.0 - 1.0);
    float edge = mix(1.0, 0.30 + 1.20 * fib, mf * (uFibreK > 4.0 ? 0.50 + 0.50 * u2 : u2));
    float a = clamp(vColAlpha.a * env * edge, 0.0, 1.0) * uLockAlpha;
    vec3 col = vColAlpha.rgb * mix(0.90 + 0.12 * (1.0 - u2), 0.72 + 0.48 * fib, mf);
    FragColor = vec4(col * a, a);
}
