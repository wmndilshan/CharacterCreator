#version 330 core
// Cheap fragment stage (P6 iteration 4): lighting comes interpolated from the vertex stage; here only the fibre
// streaks, lock-wise uneven tips and soft borders, with triangle waves instead of transcendentals.
in vec3 vCol;
in vec3 vCard;
out vec4 FragColor;
uniform float uOpacity;
uniform float uFibreFreq;

float tri(float x) { return abs(fract(x) - 0.5) * 2.0; }      // 0..1 triangle wave
float h1(float n) { return fract(n * 0.1031 * 97.13 + fract(n * 0.7731) * 31.7); }

void main() {
    float v = vCard.x, u = vCard.y, seed = vCard.z;
    float s = v * uFibreFreq;
    // three incommensurate stripe sets with per-pair phase: many soft fibres, no single periodic comb
    float fibre = clamp(0.20 + 0.45 * tri(s + seed * 3.7) + 0.25 * tri(s * 2.71 + seed * 1.3) + 0.15 * tri(s * 5.13 + seed * 7.9), 0.0, 1.0);
    // uneven, lock-wise ends: each lock across the card ends at its own length
    float lw = s * 0.5;
    float l0 = floor(lw), lf = fract(lw);
    lf = lf * lf * (3.0 - 2.0 * lf);
    float tEnd = 1.0 - 0.38 * mix(h1(seed * 91.7 + l0 * 13.1), h1(seed * 91.7 + (l0 + 1.0) * 13.1), lf);
    float tip = clamp((tEnd - u) * 5.0, 0.0, 1.0);
    float root = clamp(u * 16.7, 0.0, 1.0);            // the scalp base/strands own the root
    float ev = abs(v * 2.0 - 1.0);
    float edge = 1.0 - ev * ev * ev * ev;              // soft card borders
    float a = uOpacity * (0.55 + 0.45 * fibre) * tip * root * edge;
    FragColor = vec4(vCol * (0.80 + 0.30 * fibre) * a, a);
}
