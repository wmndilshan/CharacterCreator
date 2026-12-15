#pragma once
// Typed manual-groom commands (op "groom.*"): the one implementation behind the bridge / AI agent (cmd.apply) and the
// Groom panel's buttons. Every edit goes through FBHairStudio::manualDoc and ends in a regenerate (async; agents wait
// on /hair/busy) unless args.regenerate == false. Guide edits also push a live GPU preview first.
//
// Positions on the head are given as
//   {"az_deg": a, "el_deg": e}   head-spherical: azimuth 0 = face (+z), 90 = subject's left (+x), 180 = back; elevation up
//   {"point": [x, y, z]}         head space, metres
//   {"screen": [u, v]}           viewport coordinates 0..1 (top-left origin), when the context provides a view ray
#include "FBHairStudio.hpp"

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <functional>
#include <string>
#include <vector>

namespace fb {

struct GroomOpContext {
    FBHairStudio* studio = nullptr;
    // iBUG-68 landmark i in head space (brow / lash guide presets); empty when the head has no landmarks
    std::function<bool(int, glm::vec3&)> landmark;
    // view ray (head space) through viewport coordinates u, v in 0..1 (top-left origin)
    std::function<bool(double, double, glm::vec3&, glm::vec3&)> viewRay;
    std::string groomDir;   // where groom.save / groom.load keep named documents
};

struct GroomOpResult {
    bool ok = true;
    std::string code, message;
    nlohmann::json data = nlohmann::json::object();
};

GroomOpResult groomApply(GroomOpContext& c, const std::string& op, const nlohmann::json& args);
nlohmann::json groomState(FBHairStudio& s, bool verbose = false);
const std::vector<std::string>& groomOpNames();

}  // namespace fb
