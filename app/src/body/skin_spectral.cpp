#include "skin_spectral.hpp"

#include <cmath>

namespace zdskin {

float sigmaEumelanin(float nm) { return 6.6e10f * std::pow(nm, -3.33f); }
float sigmaPheomelanin(float nm) { return 2.9e14f * std::pow(nm, -4.75f); }
float sigmaBaseline(float nm) { return 0.0244f + 8.53f * std::exp(-(nm - 154.0f) / 66.2f); }
float reducedScattering(float nm) { return 14.74f * std::pow(nm, -0.22f) + 2.2e11f * std::pow(nm, -4.0f); }

float sigmaBlood(int i, float gamma) {
    // Prahl: mu_a [cm^-1] = 2.303 * eps [cm^-1/M] * 150 g/L / 64500 g/mol ; /10 -> mm^-1
    const float k = 2.303f * 150.0f / 64500.0f / 10.0f;
    return k * (gamma * kEpsHbO2[i] + (1.0f - gamma) * kEpsHb[i]);
}

float boundaryA(float eta) {
    float fdr = -1.440f / (eta * eta) + 0.710f / eta + 0.668f + 0.0636f * eta;   // Egan & Hilgeman fit of the diffuse Fresnel reflectance
    return (1.0f + fdr) / (1.0f - fdr);
}

// Closed form: the plane integral of  z (1 + s d) exp(-s d) / (4 pi d^3), d = sqrt(r^2 + z^2),  equals  sign(z) exp(-s |z|) / 2.
static inline double poleIntegral(double z, double s) { return (z >= 0 ? 0.5 : -0.5) * std::exp(-s * std::fabs(z)); }

float dipoleReflectance(float sa, float ss, float A) {
    double st = double(sa) + ss, alpha = ss / st, str = std::sqrt(3.0 * sa * st), D = 1.0 / (3.0 * st);
    double zr = 1.0 / st, zv = -zr - 4.0 * A * D;
    return float(alpha * (poleIntegral(zr, str) - poleIntegral(zv, str)));
}

void multipoleSlab(float sa, float ss, float d, float A, float& R, float& T) {
    double st = double(sa) + ss, alpha = ss / st, str = std::sqrt(3.0 * sa * st), D = 1.0 / (3.0 * st);
    double l = 1.0 / st, zb = 2.0 * A * D;
    double r = 0, t = 0;
    for (int i = -6; i <= 6; ++i) {
        double zr = 2.0 * i * (d + 2.0 * zb) + l, zv = 2.0 * i * (d + 2.0 * zb) - l - 2.0 * zb;
        r += poleIntegral(zr, str) - poleIntegral(zv, str);
        t += poleIntegral(d - zr, str) - poleIntegral(d - zv, str);
    }
    R = float(alpha * r); T = float(alpha * t);
}

Spectrum skinReflectance(const SkinChromophores& c) {
    Spectrum R{};
    const float A_air = boundaryA(1.4f);
    for (int i = 0; i < kSpecN; ++i) {
        float nm = specLambda(i);
        float base = sigmaBaseline(nm);
        float sa_epi = c.Cm * (c.beta_m * sigmaEumelanin(nm) + (1.0f - c.beta_m) * sigmaPheomelanin(nm)) + (1.0f - c.Cm) * base;
        float sa_der = c.Ch * sigmaBlood(i, c.gamma) + (1.0f - c.Ch) * base;
        float ss = reducedScattering(nm);
        float R1, T1;
        multipoleSlab(sa_epi, ss, c.epi_mm, A_air, R1, T1);
        float R2 = dipoleReflectance(sa_der, 0.5f * ss, 1.0f);          // internal interface: no index mismatch
        R[i] = R1 + T1 * T1 * R2 / (1.0f - R1 * R2);
    }
    return R;
}

static void xyzOf(const Spectrum& R, double& X, double& Y, double& Z, double& norm) {
    double sx = 0, sy = 0, sz = 0, sn = 0;
    for (int i = 0; i < kSpecN; ++i) {
        double w = kD65[i];
        sx += R[i] * w * kCmfX[i]; sy += R[i] * w * kCmfY[i]; sz += R[i] * w * kCmfZ[i]; sn += w * kCmfY[i];
    }
    X = 100.0 * sx / sn; Y = 100.0 * sy / sn; Z = 100.0 * sz / sn; norm = sn;
}

SkinColour reflectanceToColour(const Spectrum& R) {
    SkinColour c{};
    double n;
    xyzOf(R, c.X, c.Y, c.Z, n);
    Spectrum one; one.fill(1.0f);
    double Xn, Yn, Zn;
    xyzOf(one, Xn, Yn, Zn, n);                                           // white point of the same tables (D65)
    auto f = [](double t) { return t > 216.0 / 24389.0 ? std::cbrt(t) : (24389.0 / 27.0 * t + 16.0) / 116.0; };
    double fx = f(c.X / Xn), fy = f(c.Y / Yn), fz = f(c.Z / Zn);
    c.L = 116.0 * fy - 16.0; c.a = 500.0 * (fx - fy); c.b = 200.0 * (fy - fz);
    c.ita_deg = std::atan2(c.L - 50.0, c.b) * 180.0 / M_PI;
    double x = c.X / 100.0, y = c.Y / 100.0, z = c.Z / 100.0;
    c.lin_rgb[0] = float(3.2404542 * x - 1.5371385 * y - 0.4985314 * z);
    c.lin_rgb[1] = float(-0.9692660 * x + 1.8760108 * y + 0.0415560 * z);
    c.lin_rgb[2] = float(0.0556434 * x - 0.2040259 * y + 1.0572252 * z);
    return c;
}

const SkinTonePreset* skinTonePresets(int* count) {
    static const SkinTonePreset presets[] = {
        {"caucasian_fit", {0.018f, 0.80f, 0.002f, 0.75f, 0.25f}, "fit to Xiao 2017 Caucasian inner arm (dE 0.41)"},
        {"chinese_fit", {0.027f, 0.30f, 0.006f, 0.75f, 0.25f}, "fit to Xiao 2017 Chinese inner arm (dE 0.42)"},
        {"kurdish_fit", {0.031f, 0.30f, 0.001f, 0.75f, 0.25f}, "fit to Xiao 2017 Kurdish inner arm (dE 0.62)"},
        {"thai_fit", {0.031f, 0.10f, 0.003f, 0.75f, 0.25f}, "fit to Xiao 2017 Thai inner arm (dE 0.59)"},
        {"medium_Cm0.08", {0.080f, 0.70f, 0.004f, 0.75f, 0.25f}, "model sweep, no measured reference"},
        {"dark_Cm0.20", {0.200f, 0.80f, 0.004f, 0.75f, 0.25f}, "model sweep, no measured reference"},
        {"very_dark_Cm0.40", {0.400f, 0.90f, 0.004f, 0.75f, 0.25f}, "model sweep, no measured reference"},
    };
    if (count) *count = int(sizeof(presets) / sizeof(presets[0]));
    return presets;
}

std::vector<float> buildChromophoreLUT(const SkinChromophores& base, int res) {
    std::vector<float> out(size_t(res) * res * 3);
    for (int y = 0; y < res; ++y)
        for (int x = 0; x < res; ++x) {
            SkinChromophores c = base;
            c.Ch = kLutChMin * std::pow(kLutChMax / kLutChMin, x / float(res - 1));
            c.Cm = std::fmin(0.5f, base.Cm * kLutMelMin * std::pow(kLutMelMax / kLutMelMin, y / float(res - 1)));
            SkinColour k = skinColour(c);
            for (int ch = 0; ch < 3; ++ch) out[(size_t(y) * res + x) * 3 + ch] = std::fmax(0.0f, k.lin_rgb[ch]);
        }
    return out;
}

}  // namespace zdskin
