#pragma once
// Sewing check of an editable pattern (the "pattern" object of GarmentEngine::garmentView, clo3d patternView).
// Pure JSON in, JSON out, so the 2D Pattern Window, the bridge and the agent read the same answer.
//
// What it reports, the way CLO's "Check Sewing Length" and Marvelous Designer's sewing display do:
//   seams       every seam: both ends by name, both lengths, the difference and a status
//                 matched   lengths within 5 mm (CLO's default tolerance)
//                 eased     the longer edge is up to 12 % longer: ordinary ease (sleeve caps, princess seams)
//                 gathered  marked gathered and within clo3d's 2.5 : 1 limit
//                 mismatch  longer by more than that, not gathered: the longer edge puckers or the seam pulls
//                 too_long  more than 2.5 : 1, the solver cannot sew it
//   openings    unsewn edges that are meant to stay open (hem, neckline, cuff, armhole, waist opening, ...)
//   unsewn      every other unsewn edge: a seam may be missing
//   suggestions pairs of unsewn edges that look like they belong together: the same edge name on two pieces
//               ("Left Side" on Front and Back) or a dart's two legs ("Bust Dart L a" / "Bust Dart L b"), with
//               lengths within 6 %. Openings are never suggested.
#include <cstdint>
#include <string>
#include <nlohmann/json.hpp>

namespace sewing {

constexpr float kMatchToleranceM = 0.005f;   // CLO Check Sewing Length default
constexpr float kEaseRatio = 1.12f;
constexpr float kMaxGatherRatio = 2.5f;      // clo3d pat::kMaxGather
constexpr float kSuggestRatio = 1.06f;

// True for edge names that are openings of a garment (never sewn shut, never suggested).
bool isOpeningName(const std::string& edgeName);

nlohmann::json sewingReport(const nlohmann::json& pattern);

// Resolves {piece, edge} given as ids (numbers) or names (strings, case-insensitive) against a pattern view.
bool resolveEdge(const nlohmann::json& pattern, const nlohmann::json& ref, uint64_t& piece, uint64_t& edge, std::string& error);

}  // namespace sewing
