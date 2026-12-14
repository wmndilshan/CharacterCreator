#pragma once
// Spectral two-layer skin reflectance after Donner & Jensen, "A Spectral BSSRDF for Shading Human Skin", EGSR 2006.
//
// Implemented exactly as published (equations read from the authors' PDF):
//   Eq.3  sigma_a^em(l) = 6.6e10  * l^-3.33  mm^-1 (eumelanin)       l in nm
//   Eq.4  sigma_a^pm(l) = 2.9e14  * l^-4.75  mm^-1 (pheomelanin)
//   Eq.5  sigma_a^base(l) = 0.0244 + 8.53 exp(-(l-154)/66.2) mm^-1
//   Eq.6  sigma_a^epi  = Cm (bm sigma_em + (1-bm) sigma_pm) + (1-Cm) sigma_base
//   Eq.7  sigma_a^derm = Ch (g sigma_oxy + (1-g) sigma_deoxy) + (1-Ch) sigma_base,  g = 0.75
//   Eq.8  sigma_s'(l)  = 14.74 l^-0.22 + 2.2e11 l^-4 mm^-1, halved in the dermis
//   epidermis 0.25 mm, dermis semi-infinite, refractive index 1.4.
// Hemoglobin: Prahl's molar extinction table (whole blood, 150 g/L, 64,500 g/mol).
// Transport: multipole diffusion (Donner & Jensen 2005) integrated over the plane (closed form per dipole) for the epidermal slab,
// dipole for the dermis, layers combined with the adding equation (= DC term of the profile convolution).
// APPROXIMATIONS (documented, not in the paper): total (not radially resolved) reflectance only; the epidermal slab uses the
// air-boundary extrapolation (A for eta = 1.4) on both faces; no surface specular term (that is the renderer's GGX lobes).
#include <array>
#include <vector>

namespace zdskin {

#include "BodySpectralData.inc"

struct SkinChromophores {
    float Cm = 0.02f;       // melanin volume fraction in the epidermis (paper range 0 - 0.5)
    float beta_m = 0.7f;    // eumelanin fraction of melanin (paper range 0 - 1)
    float Ch = 0.005f;      // blood volume fraction in the dermis (paper: 0.001 - 0.1, text up to 0.2)
    float gamma = 0.75f;    // blood oxygenation (paper fixes 0.75)
    float epi_mm = 0.25f;   // epidermis thickness (paper fixes 0.25 mm)
};

using Spectrum = std::array<float, kSpecN>;

inline float specLambda(int i) { return kSpecLambda0 + kSpecStep * i; }
float sigmaEumelanin(float nm);
float sigmaPheomelanin(float nm);
float sigmaBaseline(float nm);
float sigmaBlood(int i, float gamma);              // whole blood absorption at sample i (mm^-1)
float reducedScattering(float nm);                 // Eq. 8 (epidermis)

// total diffuse reflectance of a semi-infinite medium (dipole), and of a slab (multipole, both faces)
float dipoleReflectance(float sigma_a, float sigma_s_reduced, float A);
void multipoleSlab(float sigma_a, float sigma_s_reduced, float d_mm, float A, float& R, float& T);
float boundaryA(float eta);

Spectrum skinReflectance(const SkinChromophores& c);

struct SkinColour { double X, Y, Z, L, a, b, ita_deg; float lin_rgb[3]; };
SkinColour reflectanceToColour(const Spectrum& R);          // D65, CIE 1931 2 deg, Y_white = 100
inline SkinColour skinColour(const SkinChromophores& c) { return reflectanceToColour(skinReflectance(c)); }

struct SkinTonePreset { const char* name; SkinChromophores c; const char* basis; };
// Base (least sun-exposed, least vascular = inner arm) chromophores per tone. The first four are best fits of this model to the
// measured inner-arm means of Xiao et al. 2017 (Table 2); the darker ones are model sweeps that have NO measured counterpart here.
const SkinTonePreset* skinTonePresets(int* count);

// Regional variation expressed as chromophore changes (not RGB multipliers). Ratios come from the same fits
// (renders/spectral/xiao2017_fit.csv): forehead/cheek Ch over inner-arm Ch = 2.7 ... 20 across groups (median of the 8 ratios ~ 11;
// the spread is large because Ch and beta_m trade off in a 3-parameter fit); back-of-hand Cm over inner-arm Cm = 1.32 ... 1.52 (~1.5).
constexpr float kFaceBloodRatio = 11.0f, kSunMelaninRatio = 1.5f;
// Chromophore LUT for one tone: linear sRGB albedo over (u = log Ch / log span, v = log melanin multiplier),
// Ch in [0.001, 0.2], melanin multiplier in [0.5, 2.0]; res x res RGB floats.
constexpr float kLutChMin = 0.001f, kLutChMax = 0.2f, kLutMelMin = 0.5f, kLutMelMax = 2.0f;
std::vector<float> buildChromophoreLUT(const SkinChromophores& base, int res);

}  // namespace zdskin
