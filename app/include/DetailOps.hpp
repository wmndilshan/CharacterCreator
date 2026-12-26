#pragma once
// Typed commands for the detail tools: eye motion, eyelashes, smile and mouth previews, face markers, hands, feet, nails,
// fabric regions, the height ruler. One implementation behind the bridge / AI agent (cmd.apply) and the panels' buttons.
#include "CharacterCreatorUI.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

namespace fb {

struct DetailOpResult {
    bool ok = true;
    bool read = false;            // looked only: no undo step
    std::string code, message;
    nlohmann::json data = nlohmann::json::object();
};

const std::vector<std::string>& detailOpNames();
bool detailHandles(const std::string& op);
DetailOpResult detailApply(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, const std::string& op, const nlohmann::json& args);
nlohmann::json detailCatalog();                                                   // every id, range and preset
nlohmann::json detailState(const CharacterCreatorContext& ctx, const CharacterCreatorUIState& ui);

// hand and foot poses: the built-in ones, then what the user saved (cache/limb_poses.json)
std::vector<LimbPosePreset> limbPoses(bool foot);
const std::vector<std::string>& savedLimbPoses(bool foot);
void setLimbPose(LimbPose& to, const LimbPose& pose, float amount);
void focusLimb(CharacterCreatorContext& ctx, int limb);                           // 0 left hand, 1 right hand, 2 left foot, 3 right foot
float standingHeightM(const CharacterCreatorContext& ctx);                        // floor to the top of this head, as it stands now
nlohmann::json limbMeasures(const BodySystem& body, int limb);                    // centimetres

}  // namespace fb
