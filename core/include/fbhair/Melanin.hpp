#pragma once
// Hair pigment -> absorption used by every hair shading path (strands, scalp/volume base, highlights, beard, brows) and
// by the colour swatches, so a picked shade renders as it looks in the picker.
//
// The physical spectra (d'Eon et al. 2011 / Chiang et al. 2016) are right for one pass through a fibre, but our shaders
// approximate the multiple-scattered colour with a single exp(-sigma * ~1.6) albedo, which over-absorbs blue as the
// concentration rises: there was no neutral brown between orange (eumelanin ~2), red (~4) and red-black (~6), and the
// editor's own "Brown" (5.0 / 0.6) rendered maroon. A per-channel power curve, fitted so the named shades (black, dark
// brown, brown, light brown, dark blonde, blonde, platinum, auburn) reach their usual sRGB hair colours under that
// albedo, keeps the melanin parameters and their order but compresses the chroma. Only eumelanin is compressed;
// pheomelanin stays linear (no red-channel term) so auburn / copper / strawberry keep their red. tools/melanin_fit.py
// refits the constants.
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>

namespace fbh {

// raw spectra, per unit fibre diameter
inline glm::vec3 melaninSpectra(float eu, float pheo) {
    return eu * glm::vec3(0.419f, 0.697f, 1.37f) + pheo * glm::vec3(0.187f, 0.4f, 1.05f);
}

// what the renderers use
inline glm::vec3 melaninSigma(float eu, float pheo) {
    const glm::vec3 e = std::max(eu, 0.0f) * glm::vec3(0.419f, 0.697f, 1.37f);
    const glm::vec3 p = std::max(pheo, 0.0f) * glm::vec3(0.187f, 0.4f, 1.05f);
    return glm::vec3(0.658f * std::pow(e.x, 0.920f), 0.607f * std::pow(e.y, 0.755f) + 0.732f * p.y,
                     0.693f * std::pow(e.z, 0.535f) + 0.384f * p.z);
}

// approximate rendered (linear) fibre colour: the multiple-scattering albedo the strand shader starts from
inline glm::vec3 melaninAlbedo(float eu, float pheo) { return glm::exp(-melaninSigma(eu, pheo) * 1.6f); }

}  // namespace fbh
