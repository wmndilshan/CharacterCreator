#version 330 core
// FaceBuilder Carbon2 — Zero-Discard Multi-Fiber Sheaf Fragment Kernel
// - Zero `gl_FragCoord`, zero `noperspective`, and zero `discard` keep Intel Gen6 Hi-Z Early-Z & SF/WM at peak speed
// - Portrait GL_LINES fast path: 1-instruction premultiplied output with 4x MSAA hardware coverage
// - Ribbon path (close-up <42 cm & hero q2): resolves shaft-parallel sub-fibers and feathered lock edges

in vec4 vColAlpha;
in vec4 vGeom; // x: side [-1..1], y: fibPhase, z: mfMix [0..1], w: 0

uniform int uLines;
uniform float uFibreK;     // fibre cycles across the ribbon (2.85 strands; ~9 P7 lock ribbons)
uniform float uLockAlpha;  // opacity scale (1 strands)

out vec4 FragColor;

void main() {
    if (uLines == 1) {
        FragColor = vec4(vColAlpha.rgb * vColAlpha.a, vColAlpha.a);
        return;
    }
    if (uFibreK <= 0.0) {
        // P9 X71 interior core: it writes depth, so it must be opaque wherever it is drawn (tapered edges at low alpha
        // hid the fibres behind without covering them)
        FragColor = vec4(vColAlpha.rgb, 1.0);
        return;
    }
    float s = vGeom.x;
    float u2 = clamp(s * s, 0.0, 1.0);
    float env = (1.0 - u2) * (1.0 - 0.35 * u2);
    float mf = vGeom.z;
    float fib = abs(fract(s * uFibreK + vGeom.y) * 2.0 - 1.0);
    float edge = mix(1.0, 0.38 + 1.15 * fib, mf * (uFibreK > 4.0 ? 0.45 + 0.55 * u2 : u2));   // locks: fibres across
    float a = clamp(vColAlpha.a * env * edge, 0.0, 1.0) * uLockAlpha;
    vec3 col = vColAlpha.rgb * mix(0.92 + 0.12 * (1.0 - u2), 0.80 + 0.40 * fib, mf);
    FragColor = vec4(col * a, a);
}
