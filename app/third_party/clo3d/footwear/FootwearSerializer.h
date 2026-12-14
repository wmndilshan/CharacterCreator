#pragma once
// Footwear persistence (FOOTWEAR_ARCHITECTURE.md, serialization section).
//
//   Standalone file:  {"format": "clo3d.footwear", "version": 1, ...}
//   In an outfit:     the same object under the optional key "footwear" of an outfit JSON file.
//
// The outfit format (clo3d.saree_outfit, versions 1 and 2) is not changed: it reads only the keys it knows, so it ignores
// "footwear", and a file without the key simply has no footwear. Unknown enum keys fall back to defaults, and a missing field
// keeps the product default from FootwearDefinition::make, so a file written by an older version still loads. A newer major
// version is refused rather than misread.
#include "FootwearDefinition.h"
#include <cmath>
#include <fstream>
#include <nlohmann/json.hpp>

namespace clo3d {

class FootwearSerializer {
public:
    // Version 1 files load: their missing fields keep the product defaults. Version 2 added heel and strap configuration, the sole bevel and spring.
    static constexpr int kVersion = 2;

    static nlohmann::json toJson(const FootwearDefinition& d) {
        using nlohmann::json;
        json j;
        j["format"] = "clo3d.footwear";
        j["version"] = kVersion;
        j["name"] = d.name;
        j["kind"] = footwearKindKey(d.kind);
        j["sock_style"] = sockStyleKey(d.sock);
        j["show_left"] = d.showLeft;
        j["show_right"] = d.showRight;
        j["fit"] = fitToJson(d.fit);
        if (d.rightFit) j["right_fit"] = fitToJson(*d.rightFit);
        j["sock_fit"] = {{"ease", d.sockFit.ease}, {"cuff_ease", d.sockFit.cuffEase}, {"clearance", d.sockFit.clearance},
                         {"friction_scale", d.sockFit.frictionScale}, {"cuff_height_offset", d.sockFit.cuffHeightOffset}, {"cuff_depth", d.sockFit.cuffDepth}, {"spacing", d.sockFit.spacing}};
        j["sock_design"] = {{"material", FootwearMaterials::get(d.sockDesign.material).key}, {"color", v3(d.sockDesign.color)},
                            {"heel_toe_color", v3(d.sockDesign.heelToeColor)}, {"stripe_color", v3(d.sockDesign.stripeColor)},
                            {"stripe_count", d.sockDesign.stripeCount}, {"roughness_offset", d.sockDesign.roughnessOffset}, {"texture_scale", d.sockDesign.textureScale}};
        j["design"] = {{"lace_rows", d.design.laceRows}, {"strap_width", d.design.strapWidth}, {"strap_thickness", d.design.strapThickness},
                       {"buckle", d.design.buckle}, {"stitching", d.design.stitching}, {"tread_grooves", d.design.treadGrooves},
                       {"heel_strap", d.design.heelStrap}, {"toe_cap", d.design.toeCap},
                       {"heel_bevel_deg", d.design.heelBevelDeg}, {"toe_spring", d.design.toeSpring}};
        j["heel"] = {{"heel_height", d.heel.heelHeight}, {"platform_height", d.heel.platformHeight}, {"forefoot_thickness", d.heel.forefootThickness}, {"shank_thickness", d.heel.shankThickness},
                     {"top_width", d.heel.topWidth}, {"tip_width", d.heel.tipWidth}, {"tip_height", d.heel.tipHeight}, {"boxiness", d.heel.boxiness}, {"vamp_front", d.heel.vampFront}, {"wedge_undercut", d.heel.wedgeUndercut}};
        j["pose_foot"] = d.poseFoot;
        j["straps"] = {{"forefoot_straps", d.straps.forefootStraps}, {"forefoot_spacing", d.straps.forefootSpacing}, {"cross_pairs", d.straps.crossPairs}, {"cross_spacing", d.straps.crossSpacing},
                       {"ankle_wraps", d.straps.ankleWraps}, {"calf_wraps", d.straps.calfWraps}, {"wrap_spacing", d.straps.wrapSpacing}, {"heel_strap", d.straps.heelStrap}, {"back_stay", d.straps.backStay},
                       {"front_lacing", d.straps.frontLacing}, {"toe_loop", d.straps.toeLoop}, {"buckle", d.straps.buckle}, {"width", d.straps.width}, {"thickness", d.straps.thickness}};
        json materials = json::object();
        for (int r = 0; r < kFootwearRegionCount; ++r) {
            const FootwearMaterialSlot& s = d.materials[r];
            json m = {{"material", FootwearMaterials::get(s.material).key}, {"roughness_offset", s.roughnessOffset}, {"texture_scale", s.textureScale}};
            if (s.overrideColor) m["color"] = v3(s.color);
            materials[footwearRegionKey(static_cast<FootwearRegion>(r))] = std::move(m);
        }
        j["materials"] = std::move(materials);
        return j;
    }

    static bool fromJson(const nlohmann::json& j, FootwearDefinition& out, std::string& error) {
        try {
            if (j.value("format", std::string()) != "clo3d.footwear") { error = "not a clo3d footwear definition"; return false; }
            const int version = j.value("version", 0);
            if (version < 1) { error = "footwear definition has no version"; return false; }
            if (version > kVersion) { error = "footwear definition version " + std::to_string(version) + " is newer than this build (" + std::to_string(kVersion) + ")"; return false; }
            FootwearDefinition d = FootwearDefinition::make(footwearKindFromKey(j.value("kind", std::string("none"))), sockStyleFromKey(j.value("sock_style", std::string("none"))));
            d.name = j.value("name", d.name);
            d.showLeft = j.value("show_left", true);
            d.showRight = j.value("show_right", true);
            if (j.contains("fit")) readFit(j["fit"], d.fit);
            if (j.contains("right_fit")) { FootwearFit f = d.fit; readFit(j["right_fit"], f); d.rightFit = f; }
            if (j.contains("sock_fit")) {
                const auto& s = j["sock_fit"];
                d.sockFit.ease = s.value("ease", d.sockFit.ease);
                d.sockFit.cuffEase = s.value("cuff_ease", d.sockFit.cuffEase);
                d.sockFit.clearance = s.value("clearance", d.sockFit.clearance);
                d.sockFit.frictionScale = s.value("friction_scale", d.sockFit.frictionScale);
                d.sockFit.cuffHeightOffset = s.value("cuff_height_offset", d.sockFit.cuffHeightOffset);
                d.sockFit.cuffDepth = s.value("cuff_depth", d.sockFit.cuffDepth);
                d.sockFit.spacing = s.value("spacing", d.sockFit.spacing);
            }
            if (j.contains("sock_design")) {
                const auto& s = j["sock_design"];
                d.sockDesign.material = FootwearMaterials::fromKey(s.value("material", std::string()), d.sockDesign.material);
                readV3(s, "color", d.sockDesign.color);
                readV3(s, "heel_toe_color", d.sockDesign.heelToeColor);
                readV3(s, "stripe_color", d.sockDesign.stripeColor);
                d.sockDesign.stripeCount = s.value("stripe_count", d.sockDesign.stripeCount);
                d.sockDesign.roughnessOffset = s.value("roughness_offset", d.sockDesign.roughnessOffset);
                d.sockDesign.textureScale = s.value("texture_scale", d.sockDesign.textureScale);
            }
            if (j.contains("design")) {
                const auto& s = j["design"];
                d.design.laceRows = s.value("lace_rows", d.design.laceRows);
                d.design.strapWidth = s.value("strap_width", d.design.strapWidth);
                d.design.strapThickness = s.value("strap_thickness", d.design.strapThickness);
                d.design.buckle = s.value("buckle", d.design.buckle);
                d.design.stitching = s.value("stitching", d.design.stitching);
                d.design.treadGrooves = s.value("tread_grooves", d.design.treadGrooves);
                d.design.heelStrap = s.value("heel_strap", d.design.heelStrap);
                d.design.toeCap = s.value("toe_cap", d.design.toeCap);
                d.design.heelBevelDeg = s.value("heel_bevel_deg", d.design.heelBevelDeg);
                d.design.toeSpring = s.value("toe_spring", d.design.toeSpring);
            }
            d.poseFoot = j.value("pose_foot", d.poseFoot);
            if (j.contains("heel")) {
                const auto& h = j["heel"];
                d.heel.heelHeight = h.value("heel_height", d.heel.heelHeight);
                d.heel.platformHeight = h.value("platform_height", d.heel.platformHeight);
                d.heel.forefootThickness = h.value("forefoot_thickness", d.heel.forefootThickness);
                d.heel.shankThickness = h.value("shank_thickness", d.heel.shankThickness);
                d.heel.topWidth = h.value("top_width", d.heel.topWidth);
                d.heel.tipWidth = h.value("tip_width", d.heel.tipWidth);
                d.heel.tipHeight = h.value("tip_height", d.heel.tipHeight);
                d.heel.boxiness = h.value("boxiness", d.heel.boxiness);
                d.heel.vampFront = h.value("vamp_front", d.heel.vampFront);
                d.heel.wedgeUndercut = h.value("wedge_undercut", d.heel.wedgeUndercut);
            }
            if (j.contains("straps")) {
                const auto& s = j["straps"];
                d.straps.forefootStraps = s.value("forefoot_straps", d.straps.forefootStraps);
                d.straps.forefootSpacing = s.value("forefoot_spacing", d.straps.forefootSpacing);
                d.straps.crossPairs = s.value("cross_pairs", d.straps.crossPairs);
                d.straps.crossSpacing = s.value("cross_spacing", d.straps.crossSpacing);
                d.straps.ankleWraps = s.value("ankle_wraps", d.straps.ankleWraps);
                d.straps.calfWraps = s.value("calf_wraps", d.straps.calfWraps);
                d.straps.wrapSpacing = s.value("wrap_spacing", d.straps.wrapSpacing);
                d.straps.heelStrap = s.value("heel_strap", d.straps.heelStrap);
                d.straps.backStay = s.value("back_stay", d.straps.backStay);
                d.straps.frontLacing = s.value("front_lacing", d.straps.frontLacing);
                d.straps.toeLoop = s.value("toe_loop", d.straps.toeLoop);
                d.straps.buckle = s.value("buckle", d.straps.buckle);
                d.straps.width = s.value("width", d.straps.width);
                d.straps.thickness = s.value("thickness", d.straps.thickness);
            }
            std::string invalid;
            if (!validate(d, invalid)) { error = "footwear definition: " + invalid; return false; }
            if (j.contains("materials")) {
                const auto& ms = j["materials"];
                for (int r = 0; r < kFootwearRegionCount; ++r) {
                    const char* key = footwearRegionKey(static_cast<FootwearRegion>(r));
                    if (!ms.contains(key)) continue;
                    const auto& m = ms[key];
                    FootwearMaterialSlot& s = d.materials[r];
                    s.material = FootwearMaterials::fromKey(m.value("material", std::string()), s.material);
                    s.roughnessOffset = m.value("roughness_offset", s.roughnessOffset);
                    s.textureScale = m.value("texture_scale", s.textureScale);
                    s.overrideColor = m.contains("color");
                    if (s.overrideColor) readV3(m, "color", s.color);
                }
            }
            out = std::move(d);
            return true;
        } catch (const std::exception& e) {
            error = std::string("footwear definition: ") + e.what();
            return false;
        }
    }

    // Values that would produce broken geometry or non-finite results are refused rather than built.
    static bool validate(const FootwearDefinition& d, std::string& why) {
        auto finite = [](float v) { return std::isfinite(v); };
        for (const FootwearFit* f : {&d.fit, d.rightFit ? &*d.rightFit : &d.fit}) {
            if (!finite(f->soleThickness) || f->soleThickness < 0.002f || f->soleThickness > 0.12f) { why = "sole thickness out of range"; return false; }
            if (!finite(f->toeClearance) || f->toeClearance < 0.0f || f->toeClearance > 0.06f) { why = "toe clearance out of range"; return false; }
            if (!finite(f->heelClearance) || f->heelClearance < 0.0f || f->heelClearance > 0.04f) { why = "heel clearance out of range"; return false; }
        }
        const HeelDesign& h = d.heel;
        if (!finite(h.heelHeight) || h.heelHeight < 0.01f || h.heelHeight > 0.16f) { why = "heel height out of range"; return false; }
        if (!finite(h.platformHeight) || h.platformHeight < 0.0f || h.platformHeight >= h.heelHeight) { why = "platform must be lower than the heel"; return false; }
        if (!finite(h.topWidth) || !finite(h.tipWidth) || h.tipWidth <= 0.0f || h.topWidth < h.tipWidth) { why = "heel widths out of range"; return false; }
        const StrapDesign& s = d.straps;
        if (s.forefootStraps < 0 || s.forefootStraps > 6 || s.crossPairs < 0 || s.crossPairs > 8 || s.ankleWraps < 0 || s.ankleWraps > 6 || s.calfWraps < 0 || s.calfWraps > 12) { why = "strap counts out of range"; return false; }
        if (!finite(s.width) || s.width <= 0.0f || s.width > 0.05f || !finite(s.thickness) || s.thickness <= 0.0f || s.thickness > 0.01f) { why = "strap dimensions out of range"; return false; }
        return true;
    }

    static bool save(const FootwearDefinition& d, const std::string& path, std::string& error) {
        std::ofstream f(path);
        if (!f) { error = "cannot write " + path; return false; }
        f << toJson(d).dump(2) << "\n";
        return true;
    }
    static bool load(const std::string& path, FootwearDefinition& d, std::string& error) {
        std::ifstream f(path);
        if (!f) { error = "cannot read " + path; return false; }
        try { return fromJson(nlohmann::json::parse(f), d, error); }
        catch (const std::exception& e) { error = std::string("footwear file: ") + e.what(); return false; }
    }

    // Adds the definition to an existing outfit JSON file under "footwear", leaving every other key as it is.
    static bool embedInOutfit(const FootwearDefinition& d, const std::string& outfitPath, std::string& error) {
        nlohmann::json j;
        {
            std::ifstream f(outfitPath);
            if (!f) { error = "cannot read " + outfitPath; return false; }
            try { j = nlohmann::json::parse(f); }
            catch (const std::exception& e) { error = std::string("outfit file: ") + e.what(); return false; }
        }
        j["footwear"] = toJson(d);
        std::ofstream f(outfitPath);
        if (!f) { error = "cannot write " + outfitPath; return false; }
        f << j.dump(2) << "\n";
        return true;
    }
    // hasFootwear is false for an outfit written without footwear, which is not an error.
    static bool loadFromOutfit(const std::string& outfitPath, FootwearDefinition& d, bool& hasFootwear, std::string& error) {
        hasFootwear = false;
        std::ifstream f(outfitPath);
        if (!f) { error = "cannot read " + outfitPath; return false; }
        try {
            const nlohmann::json j = nlohmann::json::parse(f);
            if (!j.contains("footwear")) return true;
            hasFootwear = true;
            return fromJson(j["footwear"], d, error);
        } catch (const std::exception& e) { error = std::string("outfit file: ") + e.what(); return false; }
    }

private:
    static nlohmann::json v3(const Vec3& v) { return nlohmann::json::array({v.x, v.y, v.z}); }
    static void readV3(const nlohmann::json& j, const char* key, Vec3& out) {
        if (!j.contains(key) || !j[key].is_array() || j[key].size() != 3) return;
        out = Vec3(j[key][0].get<float>(), j[key][1].get<float>(), j[key][2].get<float>());
    }
    static nlohmann::json fitToJson(const FootwearFit& f) {
        return {{"size_delta", f.sizeDelta}, {"length_adjust", f.lengthAdjust}, {"width_adjust", f.widthAdjust}, {"heel_clearance", f.heelClearance},
                {"toe_clearance", f.toeClearance}, {"instep_clearance", f.instepClearance}, {"ankle_clearance", f.ankleClearance},
                {"sole_edge_margin", f.soleEdgeMargin}, {"sole_thickness", f.soleThickness}, {"footbed_clearance", f.footbedClearance}, {"footbed_window", f.footbedWindow}, {"position_offset", v3(f.positionOffset)}};
    }
    static void readFit(const nlohmann::json& j, FootwearFit& f) {
        f.sizeDelta = j.value("size_delta", f.sizeDelta);
        f.lengthAdjust = j.value("length_adjust", f.lengthAdjust);
        f.widthAdjust = j.value("width_adjust", f.widthAdjust);
        f.heelClearance = j.value("heel_clearance", f.heelClearance);
        f.toeClearance = j.value("toe_clearance", f.toeClearance);
        f.instepClearance = j.value("instep_clearance", f.instepClearance);
        f.ankleClearance = j.value("ankle_clearance", f.ankleClearance);
        f.soleEdgeMargin = j.value("sole_edge_margin", f.soleEdgeMargin);
        f.soleThickness = j.value("sole_thickness", f.soleThickness);
        f.footbedClearance = j.value("footbed_clearance", f.footbedClearance);
        f.footbedWindow = j.value("footbed_window", f.footbedWindow);
        readV3(j, "position_offset", f.positionOffset);
    }
};

} // namespace clo3d
