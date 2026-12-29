#pragma once
// Measured fabrics in a document (phase 19, FABRIC_MEASUREMENTS.md).
//
// A fabric of the library can carry a laboratory record (FabricMeasurementData.h). resolve() turns it into the numbers the
// solver takes and says, for every one of them, where it comes from: "measured" (read from the record), "derived" (computed
// from the record by the stated rule) or "estimated" (the record does not have it: the fabric's preset). Nothing is filled in
// silently, and a record never makes a simulation "validated": that needs a comparison of the finished garment with a real one.
//
// The solver's stretch is linear per direction here. The measured curve gives its secant at the largest measured strain up to
// kWorkingStrain, the range a worn garment works in; check() shows what that leaves out by pulling a simulated strip.
#include "../physics/FabricCalibrationBenchmarks.h"
#include "../physics/FabricMeasurementData.h"
#include "FabricPresets.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace clo3d::measured {

inline constexpr float kWorkingStrain = 0.05f;
inline constexpr float kGravity = 9.81f;

struct Property {
    std::string name;      // density, stretch_warp, stretch_weft, shear, bending_warp, bending_weft, skin_friction
    float value = 0.0f;
    std::string unit;
    std::string source;    // measured | derived | estimated
    std::string note;      // test method, or the rule
};

struct Fabric {
    ClothSimSettings::PhysicalMaterial material;
    float skinFriction = 0.4f;
    std::vector<Property> properties;
    std::vector<std::string> warnings;   // contradictions in the record and what it cannot tell
};

namespace detail {
inline std::string number(float v) { char b[40]; std::snprintf(b, sizeof b, "%.4g", v); return b; }

// Force per width (N/m) at a point of a tensile curve; from the force and the strip's width when it is not given.
inline float tension(const DirectionalTensileData& t, const TensileDataPoint& p) {
    if (p.lineTension_N_m > 0.0f) return p.lineTension_N_m;
    float w = 0.0f;
    return !t.specimenWidth.unit.empty() && UnitConverter::toMeters(t.specimenWidth.value, t.specimenWidth.unit, w) && w > 0.0f ? p.force_N / w : 0.0f;
}
inline const DirectionalTensileData* tensile(const FabricSpecimenRecord& r, const std::string& a, const std::string& b) {
    for (const auto& t : r.tensile) if (t.direction == a || t.direction == b) return &t;
    return nullptr;
}
inline const DirectionalBendingData* bending(const FabricSpecimenRecord& r, const std::string& a, const std::string& b) {
    for (const auto& t : r.bending) if (t.direction == a || t.direction == b) return &t;
    return nullptr;
}
}   // namespace detail

inline Fabric resolve(const FabricSpecimenRecord& r, const FabricPreset& preset) {
    using namespace detail;
    Fabric f;
    auto& m = f.material;
    m = FabricPresets::physical(preset);
    m.orthotropic = true;
    f.skinFriction = preset.skinFriction;
    const std::string fallback = std::string("not in the record: preset '") + preset.name + "'";
    auto add = [&](const char* name, float v, const char* unit, const char* source, const std::string& note) { f.properties.push_back({name, v, unit, source, note}); };

    float density = 0.0f;
    if (UnitConverter::toKgPerM2(r.arealDensity.value, r.arealDensity.unit, density) && density > 0.0f) {
        m.density = density;
        add("density", density, "kg/m^2", "measured", r.arealDensity.testMethod);
    } else add("density", m.density, "kg/m^2", "estimated", fallback);

    auto stretch = [&](const char* name, const char* a, const char* b) {
        const DirectionalTensileData* t = tensile(r, a, b);
        const TensileDataPoint* at = nullptr;
        if (t) for (const auto& p : t->rawCurve) if (p.strain > 1e-4f && p.strain <= kWorkingStrain + 1e-4f && tension(*t, p) > 0.0f && (!at || p.strain > at->strain)) at = &p;
        if (!at) { add(name, preset.stretchStiffness, "N/m", "estimated", fallback); return preset.stretchStiffness; }
        const float k = tension(*t, *at) / at->strain;
        add(name, k, "N/m", "derived", "secant of the measured curve at " + number(100.0f * at->strain) + " % strain; " + t->testMethod);
        if (t->secantModulus5pct_N_m > 0.0f && std::fabs(at->strain - 0.05f) < 1e-3f && std::fabs(t->secantModulus5pct_N_m / k - 1.0f) > 0.05f)
            f.warnings.push_back(std::string(a) + ": the record states a 5 % secant modulus of " + number(t->secantModulus5pct_N_m) + " N/m, its own curve gives " + number(k) + " N/m; the curve is used");
        return k;
    };
    m.stretchWale = stretch("stretch_warp", "warp", "wale");
    m.stretchCourse = stretch("stretch_weft", "weft", "course");
    m.stretchStiffness = 0.5f * (m.stretchWale + m.stretchCourse);

    float shear = 0.0f;
    if (!r.shear.shearRigidity.unit.empty() && UnitConverter::toNPerM(r.shear.shearRigidity.value, r.shear.shearRigidity.unit, shear) && shear > 0.0f) {
        m.shearStiffness = shear;
        add("shear", shear, "N/m", "measured", r.shear.testMethod);
    } else {
        m.shearStiffness = 0.1f * m.stretchStiffness;
        add("shear", m.shearStiffness, "N/m", "estimated", "not in the record: a tenth of the mean stretch stiffness, since cloth shears far more easily than it stretches");
        f.warnings.push_back("shear was not measured; how the cloth gives on the bias is an estimate");
    }

    auto bend = [&](const char* name, const char* a, const char* b) {
        const DirectionalBendingData* t = bending(r, a, b);
        float v = 0.0f;
        if (t && !t->flexuralRigidity.unit.empty() && UnitConverter::toNm(t->flexuralRigidity.value, t->flexuralRigidity.unit, v) && v > 0.0f) {
            add(name, v, "N*m", "measured", t->testMethod);
            return v;
        }
        // Cantilever (ASTM D1388): B = w c^3, c half the overhang.
        float overhang = 0.0f;
        if (t && !t->rawOverhangReadings_mm.empty()) { for (float x : t->rawOverhangReadings_mm) overhang += 0.001f * x; overhang /= static_cast<float>(t->rawOverhangReadings_mm.size()); }
        else if (t && !t->overhangLength.unit.empty()) UnitConverter::toMeters(t->overhangLength.value, t->overhangLength.unit, overhang);
        if (overhang > 0.0f && density > 0.0f) {
            v = density * kGravity * std::pow(0.5f * overhang, 3.0f);
            add(name, v, "N*m", "derived", "weight x (overhang / 2)^3; " + t->testMethod);
            return v;
        }
        add(name, preset.bendingStiffness, "N*m", "estimated", fallback);
        return preset.bendingStiffness;
    };
    m.bendingWale = bend("bending_warp", "warp", "wale");
    m.bendingCourse = bend("bending_weft", "weft", "course");
    m.bendingStiffness = 0.5f * (m.bendingWale + m.bendingCourse);

    const FrictionData* skin = nullptr;
    for (const auto& x : r.friction) if (x.against == "skin" && x.coefficient > 0.0f) skin = &x;
    if (skin) { f.skinFriction = skin->coefficient; add("skin_friction", skin->coefficient, "", "measured", skin->testMethod); }
    else add("skin_friction", preset.skinFriction, "", "estimated", fallback);
    return f;
}

inline nlohmann::json propertiesJson(const Fabric& f) {
    nlohmann::json a = nlohmann::json::array();
    for (const Property& p : f.properties) a.push_back({{"name", p.name}, {"value", p.value}, {"unit", p.unit}, {"source", p.source}, {"note", p.note}});
    return a;
}

// Simulated tests of a strip of this cloth beside the record's own readings. It answers one question: does the solver, given
// these numbers, pull like the measured specimen? It says nothing about a garment.
inline nlohmann::json check(const FabricSpecimenRecord& r, const Fabric& f) {
    nlohmann::json rows = nlohmann::json::array();
    float worst = 0.0f;
    size_t compared = 0;
    for (const auto& t : r.tensile) {
        const bool warp = t.direction == "warp" || t.direction == "wale", weft = t.direction == "weft" || t.direction == "course";
        if (!warp && !weft) continue;
        for (const auto& p : t.rawCurve) {
            const float want = detail::tension(t, p);
            if (p.strain <= 1e-4f || want <= 0.0f) continue;
            StripTensileConfig c;
            c.useOrthotropic = true;
            auto& m = c.orthotropicMaterial;
            m.density_kg_m2 = f.material.density;
            m.stretch_warp_N_m = f.material.stretchWale;
            m.stretch_weft_N_m = f.material.stretchCourse;
            m.shear_stiffness_N_m = f.material.shearStiffness;
            m.bending_warp_Nm = f.material.bendingWale;
            m.bending_weft_Nm = f.material.bendingCourse;
            c.warpDirectionUV = warp ? Vec2(1.0f, 0.0f) : Vec2(0.0f, 1.0f);
            c.targetStrain = p.strain;
            const StripTensileResult s = FabricCalibrationRunner::runStripTensile(c);
            const float error = s.lineTension_N_m / want - 1.0f;
            rows.push_back({{"test", "strip tensile"}, {"direction", t.direction}, {"strain", p.strain}, {"measured_N_m", want}, {"simulated_N_m", s.lineTension_N_m}, {"relative_error", error}});
            worst = std::max(worst, std::fabs(error));
            ++compared;
        }
    }
    return {{"readings", rows}, {"compared", compared}, {"worst_relative_error", worst},
            {"meaning", "Simulated strip tests with the numbers the garment uses, beside the record's readings. Not a validation of any garment."}};
}

// One record file: the JSON object, or the reason it cannot be used.
inline nlohmann::json readRecord(const std::string& path, std::string& error) {
    error.clear();
    std::ifstream in(path, std::ios::binary);
    if (!in) { error = "cannot read " + path; return nullptr; }
    nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    FabricSpecimenRecord r;
    clo3d::ValidationResult issues;
    if (!j.is_object()) error = path + " is not a JSON object";
    else if (!FabricMeasurementParser::parseJSON(j.dump(), r, issues)) error = issues.issues.empty() ? path + " is not a fabric measurement record" : issues.issues.front().message;
    return error.empty() ? j : nlohmann::json();
}

struct LibraryRecord { std::string id, name, construction, origin, path; };
// The records that come with the application (data/fabrics), by specimen id.
inline std::vector<LibraryRecord> library() {
    std::string root;
#ifdef CLO3D_ASSET_DIR
    root = CLO3D_ASSET_DIR;
#endif
    if (const char* e = std::getenv("CLO3D_ASSET_DIR")) if (*e) root = e;
    std::vector<LibraryRecord> out;
    std::error_code ec;
    for (const auto& f : std::filesystem::directory_iterator(root + "/fabrics", ec)) {
        if (f.path().extension() != ".json") continue;
        std::string error;
        const nlohmann::json j = readRecord(f.path().string(), error);
        if (!error.empty()) continue;
        const nlohmann::json p = j.value("provenance", nlohmann::json::object());
        out.push_back({j.value("specimen_id", std::string()), j.value("name", std::string()), j.value("fabric_construction", std::string()), p.value("data_origin", std::string()), f.path().string()});
    }
    std::sort(out.begin(), out.end(), [](const LibraryRecord& a, const LibraryRecord& b) { return a.id < b.id; });
    return out;
}
inline nlohmann::json libraryRecord(const std::string& id, std::string& error) {
    for (const auto& r : library()) if (r.id == id) return readRecord(r.path, error);
    error = "no fabric record '" + id + "' in the library";
    return nullptr;
}

}   // namespace clo3d::measured
