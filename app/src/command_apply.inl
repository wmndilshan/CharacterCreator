// typed internal commands for the AI agent (cmd.catalog / cmd.apply). The agent calls the editor's own
// functions directly (hair studio, expression library, sculpt and nose parameters, body shape/pose/motion/IK,
// accessories, cloth motion, lighting, render tier); it never scrolls or clicks. Included at file scope (tables); the
// commands themselves run on the main thread from the bridge context queue (bridge_dispatch.inl).
namespace apply19 {

struct FloatField { const char* name; const char* group; float lo, hi; };

// sculpt / nose / teeth fields come from the shared table (include/FeatureFields.hpp) that the Feature Editor
// uses, so the agent and the GUI edit identical parameters with identical ranges
static const std::vector<FloatField>& morphFields() {
    static const std::vector<FloatField> f = [] {
        std::vector<FloatField> v;
        for (const auto& x : fb::featureFields()) v.push_back({x.name, x.group, x.lo, x.hi});
        return v;
    }();
    return f;
}

static float* morphPtr(fb::HeadSculptParams& s, fb::NoseParams& n, const std::string& k) { return fb::featurePtr(s, n, k); }

// hair spec fields the agent may set. Every one of them regenerates the groom: the pigment is baked per strand when the
// groom is generated (fbhair/Groom.hpp, strandSigma), so a colour field that only changed the spec left the rendered hair
// unchanged (agent e2e test B, tools/hair_tone.py). `geometry` marks the fields that also move strands.
struct HairField { const char* name; float lo, hi; bool geometry; };
static const std::vector<HairField>& hairFields() {
    static const std::vector<HairField> f = {
        {"lengthTopCm", 0.5f, 65, true}, {"lengthSideCm", 0.5f, 65, true}, {"lengthBackCm", 0.5f, 65, true}, {"layering", 0, 1, true},
        {"bangsLengthCm", 0, 22, true}, {"bangsWidth", 0.2f, 1, true}, {"bangsWispy", 0, 1, true}, {"bangsSweep", -1, 1, true}, {"faceStrands", 0, 1, true}, {"faceStrandsCm", 3, 35, true}, {"faceStrandsThick", 0, 1, true}, {"partOffset", -0.8f, 0.8f, true}, {"hairlineOffsetMm", -12, 12, true},
        {"rootLift", 0, 1, true}, {"bulk", 0, 1, true}, {"taper", 0, 1, true}, {"taperHeightDeg", -30, 40, true},
        {"sideVolume", 0, 2, true}, {"crownVolume", 0, 2, true}, {"shortCurlDamping", 0, 1, true}, {"curlRadiusScale", 0.3f, 2.5f, true}, {"curlPattern", 0.5f, 4.15f, true}, {"curlIrregularity", 0, 1, true},
        {"photoHairStrength", 0, 1, true}, {"clumping", 0, 1, true}, {"flyaways", 0, 0.8f, true}, {"frizz", 0, 0.6f, true},
        {"eumelanin", 0.2f, 12, false}, {"pheomelanin", 0, 3, false}, {"tipLighten", 0, 0.6f, false}, {"pigmentVariation", 0, 0.5f, false},
        {"gray", 0, 1, false},
        // highlight strands: their lengths shift to the highlight pigment (subject profiles use up to 0.92; the Girl
        // default is auburn highlights over a darker base, so a solid colour needs highlightFraction 0)
        {"highlightFraction", 0, 1, false}, {"highlightEumelanin", 0.2f, 12, false}, {"highlightPheomelanin", 0, 3, false}};
    return f;
}

static std::string lc(std::string s) { for (auto& ch : s) ch = char(std::tolower((unsigned char)ch)); return s; }
static int indexOf(const std::vector<std::string>& v, const std::string& s) {
    for (size_t i = 0; i < v.size(); ++i) if (lc(v[i]) == lc(s)) return int(i);
    return -1;
}

// labels the UI shows (CharacterCreatorUI.cpp catalog tables), so the agent and the user name things the same way
static const std::vector<std::pair<std::string, std::string>>& hairStyles() {
    static const std::vector<std::pair<std::string, std::string>> h = {
        {"bob_bangs", "French Bob"}, {"ponytail_low", "Low Ponytail"}, {"wavy_shoulder", "Wavy Lob"}, {"long_curly", "Long Curls"},
        {"long_straight_layered", "Layered Long"}, {"half_up_waves", "Half-Up Waves"}, {"ponytail_high", "High Ponytail"},
        {"chignon_bun", "Classic Chignon"}, {"french_braid", "French Braid"}, {"double_dutch_braids", "Twin Braids"},
        {"twin_pigtails", "Twin Tails"}, {"pixie_short", "Tapered Pixie"}, {"short_afro", "Natural Afro"},
        {"buzz_cut", "Buzz Cut"}, {"crew_cut", "Crew Cut"}, {"side_part", "Side Part"}, {"slick_back", "Slick Back"},
        {"textured_crop", "Textured Crop"}, {"undercut", "Undercut"}, {"curly_top", "Curly Top"}, {"curly_fade", "Curly Fade"}, {"afro_taper", "Tapered Afro"},
        {"medium_flow", "Mid-Length Flow"}, {"man_bun", "Man Bun"}};
    return h;
}
static const std::vector<std::string>& lightNames() {
    static const std::vector<std::string> l = {"Studio Key", "Soft Portrait", "Dramatic Rim", "Side Key", "Golden Hour", "Editorial Cool", "Raking Light", "Beauty Softbox", "Neutral Daylight", "Photo Studio"};
    return l;
}
static const std::vector<std::string>& qualityTiers() {
    static const std::vector<std::string> q = {"Interactive", "Balanced", "High preview", "Still capture"};
    return q;
}

}  // namespace apply19
