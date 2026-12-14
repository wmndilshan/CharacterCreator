#pragma once
// Accessory persistence (ACCESSORIES_ARCHITECTURE.md, "Persistence").
//
//   Standalone file:  {"format": "clo3d.accessories", "version": 1, "items": [ ... ]}
//   In an outfit:     the same object under the optional key "accessories" of an outfit JSON file.
//
// Compatibility. The outfit format (clo3d.saree_outfit v1/v2) reads only the keys it knows, so it ignores "accessories", exactly as it
// ignores "footwear"; a file without the key has no accessories. Within the accessories object:
//   - a missing field keeps the product default (AccessoryDefinition::make), so older files load;
//   - an item with an unknown kind, a wrong type or out-of-range values is SKIPPED with a warning; the other items still load;
//   - a newer major version is refused as a whole (never misread), which leaves the outfit's garments and footwear untouched.
#include "AccessoryDefinition.h"
#include <fstream>
#include <nlohmann/json.hpp>

namespace clo3d {

struct AccessoryLoadResult {
    bool ok = false;                       // false: the accessories object as a whole was refused (error says why)
    std::string error;
    std::vector<AccessoryDefinition> items;
    std::vector<std::string> warnings;     // one per skipped item
};

class AccessorySerializer {
public:
    static constexpr int kVersion = 1;

    static nlohmann::json toJson(const std::vector<AccessoryDefinition>& items) {
        nlohmann::json j;
        j["format"] = "clo3d.accessories";
        j["version"] = kVersion;
        j["items"] = nlohmann::json::array();
        for (const AccessoryDefinition& d : items) j["items"].push_back(itemToJson(d));
        return j;
    }

    static AccessoryLoadResult fromJson(const nlohmann::json& j) {
        AccessoryLoadResult r;
        if (!j.is_object() || j.value("format", std::string()) != "clo3d.accessories") { r.error = "not a clo3d accessories object"; return r; }
        const int version = j.value("version", 0);
        if (version < 1) { r.error = "accessories object has no version"; return r; }
        if (version > kVersion) { r.error = "accessories version " + std::to_string(version) + " is newer than this build (" + std::to_string(kVersion) + ")"; return r; }
        if (!j.contains("items") || !j["items"].is_array()) { r.error = "accessories object has no item list"; return r; }
        size_t index = 0;
        for (const nlohmann::json& item : j["items"]) {
            AccessoryDefinition d;
            std::string e;
            if (itemFromJson(item, d, e)) r.items.push_back(std::move(d));
            else r.warnings.push_back("item " + std::to_string(index) + " skipped: " + e);
            ++index;
        }
        r.ok = true;
        return r;
    }

    static bool save(const std::vector<AccessoryDefinition>& items, const std::string& path, std::string& error) {
        std::ofstream f(path);
        if (!f) { error = "cannot write " + path; return false; }
        f << toJson(items).dump(2) << "\n";
        return true;
    }
    static AccessoryLoadResult load(const std::string& path) {
        AccessoryLoadResult r;
        std::ifstream f(path);
        if (!f) { r.error = "cannot read " + path; return r; }
        try { return fromJson(nlohmann::json::parse(f)); }
        catch (const std::exception& e) { r.error = std::string("accessories file: ") + e.what(); return r; }
    }

    // Adds (replaces) the "accessories" key of an existing outfit file, leaving every other key as it is.
    static bool embedInOutfit(const std::vector<AccessoryDefinition>& items, const std::string& outfitPath, std::string& error) {
        nlohmann::json j;
        {
            std::ifstream f(outfitPath);
            if (!f) { error = "cannot read " + outfitPath; return false; }
            try { j = nlohmann::json::parse(f); }
            catch (const std::exception& e) { error = std::string("outfit file: ") + e.what(); return false; }
        }
        if (!j.is_object()) { error = "outfit file is not a JSON object"; return false; }
        j["accessories"] = toJson(items);
        std::ofstream f(outfitPath);
        if (!f) { error = "cannot write " + outfitPath; return false; }
        f << j.dump(2) << "\n";
        return true;
    }
    // An outfit without the key is not an error: ok, no items.
    static AccessoryLoadResult loadFromOutfit(const std::string& outfitPath) {
        AccessoryLoadResult r;
        std::ifstream f(outfitPath);
        if (!f) { r.error = "cannot read " + outfitPath; return r; }
        try {
            const nlohmann::json j = nlohmann::json::parse(f);
            if (!j.is_object() || !j.contains("accessories")) { r.ok = true; return r; }
            return fromJson(j["accessories"]);
        } catch (const std::exception& e) { r.error = std::string("outfit file: ") + e.what(); return r; }
    }

private:
    using json = nlohmann::json;
    static json v3(const Vec3& v) { return json::array({v.x, v.y, v.z}); }
    static void readV3(const json& j, const char* key, Vec3& out) {
        if (!j.contains(key)) return;
        const json& a = j[key];
        if (!a.is_array() || a.size() != 3) throw std::runtime_error(std::string(key) + " is not a 3-vector");
        out = Vec3(a[0].get<float>(), a[1].get<float>(), a[2].get<float>());
    }
    template <typename T> static void rd(const json& j, const char* key, T& v) { if (j.contains(key)) v = j.at(key).get<T>(); }

    static json slotToJson(const AccessoryMaterialSlot& s) {
        json m = {{"material", AccessoryMaterials::get(s.material).key}};
        if (s.overrideColor) m["color"] = v3(s.color);
        return m;
    }
    static void slotFromJson(const json& j, AccessoryMaterialSlot& s) {
        if (!j.is_object()) throw std::runtime_error("material slot is not an object");
        s.material = AccessoryMaterials::fromKey(j.value("material", std::string()), s.material);
        if (j.contains("color")) { s.overrideColor = true; readV3(j, "color", s.color); }
    }

    static json itemToJson(const AccessoryDefinition& d) {
        json j;
        j["kind"] = accessoryKindKey(d.kind);
        j["name"] = d.name;
        j["side"] = accessorySideKey(d.side);
        j["visible"] = d.visible;
        j["placement"] = {{"offset", v3(d.placement.offset)}, {"rotation_deg", v3(d.placement.rotationDeg)}};
        j["materials"] = {{"primary", slotToJson(d.primary)}, {"secondary", slotToJson(d.secondary)}, {"tertiary", slotToJson(d.tertiary)}};
        json p;
        switch (d.kind) {
            case AccessoryKind::Spectacles: {
                const SpectaclesParams& s = d.spectacles;
                p = {{"lens_width", s.lensWidth}, {"lens_height", s.lensHeight}, {"bridge_width", s.bridgeWidth}, {"temple_length", s.templeLength},
                     {"lens_shape", s.lensShape}, {"rim_width", s.rimWidth}, {"rim_depth", s.rimDepth}, {"temple_width", s.templeWidth}, {"temple_height", s.templeHeight},
                     {"pantoscopic_tilt_deg", s.pantoscopicTiltDeg}, {"face_form_deg", s.faceFormDeg}, {"lens_centre_below_sellion", s.lensCentreBelowSellion},
                     {"vertical_offset", s.verticalOffset}, {"depth_offset", s.depthOffset}, {"front_clearance", s.frontClearance}, {"pad_clearance", s.padClearance},
                     {"temple_clearance", s.templeClearance}, {"drop_angle_deg", s.dropAngleDeg}, {"bridge_arch", s.bridgeArch}, {"lenses", s.lenses}, {"temple_hug", s.templeHug}};
                break;
            }
            case AccessoryKind::Wristwatch: {
                const WristwatchParams& s = d.watch;
                p = {{"case_shape", watchCaseShapeKey(s.caseShape)}, {"case_diameter", s.caseDiameter}, {"case_thickness", s.caseThickness}, {"bezel_width", s.bezelWidth},
                     {"strap_width", s.strapWidth}, {"strap_thickness", s.strapThickness}, {"strap_clearance", s.strapClearance}, {"case_clearance", s.caseClearance},
                     {"wrist_offset", s.wristOffset}, {"rotation_deg", s.rotationDeg}, {"hour_hand_deg", s.hourHandDeg}, {"minute_hand_deg", s.minuteHandDeg}, {"lug_lead_out", s.lugLeadOut}, {"strap_smoothing", s.strapSmoothing}};
                break;
            }
            case AccessoryKind::Ring: {
                const RingParams& s = d.ring;
                p = {{"style", ringStyleKey(s.style)}, {"band_width", s.bandWidth}, {"band_thickness", s.bandThickness}, {"clearance", s.clearance},
                     {"position_along_finger", s.positionAlongFinger}, {"size_override", s.sizeOverride}, {"setting_size", s.settingSize}};
                break;
            }
            case AccessoryKind::Necklace: {
                const NecklaceParams& s = d.necklace;
                p = {{"style", necklaceStyleKey(s.style)}, {"length", s.length}, {"link_pitch", s.linkPitch}, {"wire_radius", s.wireRadius}, {"clearance", s.clearance},
                     {"pendant", s.pendant}, {"pendant_size", s.pendantSize}, {"bail_length", s.bailLength}, {"settle_seconds", s.settleSeconds},
                     {"substeps", s.substeps}, {"iterations", s.iterations}, {"damping", s.damping}, {"friction", s.friction}, {"contact_radius", s.contactRadius}};
                break;
            }
            case AccessoryKind::Cap: {
                const CapParams& s = d.cap;
                p = {{"band_height_above_brow", s.bandHeightAboveBrow}, {"band_tilt_deg", s.bandTiltDeg}, {"band_ease", s.bandEase}, {"crown_ease", s.crownEase},
                     {"shell_thickness", s.shellThickness}, {"brim_length", s.brimLength}, {"brim_half_angle_deg", s.brimHalfAngleDeg}, {"brim_curve", s.brimCurve},
                     {"brim_tilt_deg", s.brimTiltDeg}, {"brim_thickness", s.brimThickness}, {"button", s.button}, {"temple_channel_depth", s.templeChannelDepth}, {"temple_channel_width", s.templeChannelWidth}};
                break;
            }
            case AccessoryKind::Bangle: {
                const BangleParams& s = d.bangle;
                p = {{"band_width", s.bandWidth}, {"band_thickness", s.bandThickness}, {"clearance", s.clearance}, {"wrist_offset", s.wristOffset}, {"crown", s.crown}};
                break;
            }
            default: break;
        }
        j["params"] = p;
        return j;
    }

    static bool itemFromJson(const json& j, AccessoryDefinition& out, std::string& error) {
        try {
            if (!j.is_object()) { error = "not an object"; return false; }
            const AccessoryKind kind = accessoryKindFromKey(j.value("kind", std::string()));
            if (kind == AccessoryKind::None) { error = "unknown kind '" + j.value("kind", std::string()) + "'"; return false; }
            AccessoryDefinition d = AccessoryDefinition::make(kind, accessorySideFromKey(j.value("side", std::string("left"))));
            rd(j, "name", d.name);
            rd(j, "visible", d.visible);
            if (j.contains("placement")) { readV3(j["placement"], "offset", d.placement.offset); readV3(j["placement"], "rotation_deg", d.placement.rotationDeg); }
            if (j.contains("materials")) {
                const json& m = j["materials"];
                if (m.contains("primary")) slotFromJson(m["primary"], d.primary);
                if (m.contains("secondary")) slotFromJson(m["secondary"], d.secondary);
                if (m.contains("tertiary")) slotFromJson(m["tertiary"], d.tertiary);
            }
            const json p = j.contains("params") ? j["params"] : json::object();
            if (!p.is_object()) { error = "params is not an object"; return false; }
            switch (kind) {
                case AccessoryKind::Spectacles: {
                    SpectaclesParams& s = d.spectacles;
                    rd(p, "lens_width", s.lensWidth); rd(p, "lens_height", s.lensHeight); rd(p, "bridge_width", s.bridgeWidth); rd(p, "temple_length", s.templeLength);
                    rd(p, "lens_shape", s.lensShape); rd(p, "rim_width", s.rimWidth); rd(p, "rim_depth", s.rimDepth); rd(p, "temple_width", s.templeWidth);
                    rd(p, "temple_height", s.templeHeight); rd(p, "pantoscopic_tilt_deg", s.pantoscopicTiltDeg); rd(p, "face_form_deg", s.faceFormDeg);
                    rd(p, "lens_centre_below_sellion", s.lensCentreBelowSellion); rd(p, "vertical_offset", s.verticalOffset); rd(p, "depth_offset", s.depthOffset);
                    rd(p, "front_clearance", s.frontClearance); rd(p, "pad_clearance", s.padClearance); rd(p, "temple_clearance", s.templeClearance);
                    rd(p, "drop_angle_deg", s.dropAngleDeg); rd(p, "bridge_arch", s.bridgeArch); rd(p, "lenses", s.lenses); rd(p, "temple_hug", s.templeHug);
                    break;
                }
                case AccessoryKind::Wristwatch: {
                    WristwatchParams& s = d.watch;
                    if (p.contains("case_shape")) s.caseShape = watchCaseShapeFromKey(p.at("case_shape").get<std::string>());
                    rd(p, "case_diameter", s.caseDiameter); rd(p, "case_thickness", s.caseThickness); rd(p, "bezel_width", s.bezelWidth); rd(p, "strap_width", s.strapWidth);
                    rd(p, "strap_thickness", s.strapThickness); rd(p, "strap_clearance", s.strapClearance); rd(p, "case_clearance", s.caseClearance);
                    rd(p, "wrist_offset", s.wristOffset); rd(p, "rotation_deg", s.rotationDeg); rd(p, "hour_hand_deg", s.hourHandDeg); rd(p, "minute_hand_deg", s.minuteHandDeg); rd(p, "lug_lead_out", s.lugLeadOut); rd(p, "strap_smoothing", s.strapSmoothing);
                    break;
                }
                case AccessoryKind::Ring: {
                    RingParams& s = d.ring;
                    if (p.contains("style")) s.style = ringStyleFromKey(p.at("style").get<std::string>());
                    rd(p, "band_width", s.bandWidth); rd(p, "band_thickness", s.bandThickness); rd(p, "clearance", s.clearance);
                    rd(p, "position_along_finger", s.positionAlongFinger); rd(p, "size_override", s.sizeOverride); rd(p, "setting_size", s.settingSize);
                    break;
                }
                case AccessoryKind::Necklace: {
                    NecklaceParams& s = d.necklace;
                    if (p.contains("style")) s.style = necklaceStyleFromKey(p.at("style").get<std::string>());
                    rd(p, "length", s.length); rd(p, "link_pitch", s.linkPitch); rd(p, "wire_radius", s.wireRadius); rd(p, "clearance", s.clearance);
                    rd(p, "pendant", s.pendant); rd(p, "pendant_size", s.pendantSize); rd(p, "bail_length", s.bailLength); rd(p, "settle_seconds", s.settleSeconds);
                    rd(p, "substeps", s.substeps); rd(p, "iterations", s.iterations); rd(p, "damping", s.damping); rd(p, "friction", s.friction); rd(p, "contact_radius", s.contactRadius);
                    break;
                }
                case AccessoryKind::Cap: {
                    CapParams& s = d.cap;
                    rd(p, "band_height_above_brow", s.bandHeightAboveBrow); rd(p, "band_tilt_deg", s.bandTiltDeg); rd(p, "band_ease", s.bandEase); rd(p, "crown_ease", s.crownEase);
                    rd(p, "shell_thickness", s.shellThickness); rd(p, "brim_length", s.brimLength); rd(p, "brim_half_angle_deg", s.brimHalfAngleDeg);
                    rd(p, "brim_curve", s.brimCurve); rd(p, "brim_tilt_deg", s.brimTiltDeg); rd(p, "brim_thickness", s.brimThickness); rd(p, "button", s.button); rd(p, "temple_channel_depth", s.templeChannelDepth); rd(p, "temple_channel_width", s.templeChannelWidth);
                    break;
                }
                case AccessoryKind::Bangle: {
                    BangleParams& s = d.bangle;
                    rd(p, "band_width", s.bandWidth); rd(p, "band_thickness", s.bandThickness); rd(p, "clearance", s.clearance); rd(p, "wrist_offset", s.wristOffset); rd(p, "crown", s.crown);
                    break;
                }
                default: break;
            }
            if (const std::string e = d.validate(); !e.empty()) { error = e; return false; }
            out = std::move(d);
            return true;
        } catch (const std::exception& e) {
            error = e.what();
            return false;
        }
    }
};

} // namespace clo3d
