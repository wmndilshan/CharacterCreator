#pragma once
// Hair physics controls: one table shared by the Hair panel, the command bridge (hair.physics) and saved projects.
#include "FBHairStudio.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace fb::hairphys {

struct Field {
    const char* key;
    const char* label;
    float fbh::SimParams::*ptr;
    float lo, hi, def;
    const char* fmt;
    const char* help;
};

inline const std::array<Field, 7>& fields() {
    using P = fbh::SimParams;
    static const std::array<Field, 7> f = {{
        {"hold", "Hold shape", &P::stiffnessScale, 0.0f, 3.0f, 1.0f, "%.2f", "How strongly the hair goes back to the combed shape (gel is high, freshly washed is low)"},
        {"swing", "Swing", &P::swing, 0.2f, 2.5f, 1.0f, "%.2f", "How far and how long the hair moves after the head stops"},
        {"weight", "Weight", &P::gravityScale, 0.0f, 2.5f, 1.0f, "%.2f", "1 hangs as combed, more is heavy or wet hair, 0 floats"},
        {"bend", "Keep curls and bends", &P::bendScale, 0.0f, 1.5f, 1.0f, "%.2f", "How well each lock keeps its own curve while it moves"},
        {"together", "Move together", &P::cohesion, 0.0f, 1.0f, 0.35f, "%.2f", "0 every strand on its own, 1 the hair moves as one sheet"},
        {"friction", "Grip on skin", &P::friction, 0.0f, 0.8f, 0.25f, "%.2f", "How much hair sticks where it lies on the skin and shoulders"},
        {"air", "Air drag", &P::drag, 0.0f, 6.0f, 1.65f, "%.2f", "How much still air slows the hair down"},
    }};
    return f;
}

struct Preset { const char* id; const char* label; float hold, swing, weight, bend, together, friction, air; };
inline const std::array<Preset, 5>& presets() {
    static const std::array<Preset, 5> p = {{
        {"natural", "Natural", 1.0f, 1.0f, 1.0f, 1.0f, 0.35f, 0.25f, 1.65f},
        {"silky", "Silky", 0.55f, 1.6f, 1.0f, 0.7f, 0.50f, 0.12f, 1.0f},
        {"bouncy", "Bouncy curls", 1.3f, 1.7f, 0.9f, 1.4f, 0.25f, 0.20f, 0.8f},
        {"wet", "Wet", 0.6f, 0.6f, 1.6f, 0.6f, 0.85f, 0.60f, 1.2f},
        {"gel", "Styled with gel", 2.8f, 0.4f, 1.0f, 1.5f, 0.70f, 0.40f, 2.5f},
    }};
    return p;
}
inline void applyPreset(FBHairStudio& s, const Preset& p) {
    const float v[7] = {p.hold, p.swing, p.weight, p.bend, p.together, p.friction, p.air};
    for (size_t i = 0; i < fields().size(); ++i) s.simParams.*(fields()[i].ptr) = v[i];
    s.wakeHair();
}
inline const char* presetId(const FBHairStudio& s) {
    for (const Preset& p : presets()) {
        const float v[7] = {p.hold, p.swing, p.weight, p.bend, p.together, p.friction, p.air};
        bool same = true;
        for (size_t i = 0; i < fields().size(); ++i) same &= std::abs(s.simParams.*(fields()[i].ptr) - v[i]) < 0.006f;
        if (same) return p.id;
    }
    return "custom";
}

// wind direction as the angle it blows toward, seen from above: 0 = out of the screen (toward the viewer), 90 = to the
// character's left, 180 = into the face
inline float windAngle(const FBHairStudio& s) { return glm::degrees(std::atan2(s.simParams.windDir.x, s.simParams.windDir.z)); }
inline void setWindAngle(FBHairStudio& s, float deg) { s.simParams.windDir = {std::sin(glm::radians(deg)), 0.0f, std::cos(glm::radians(deg))}; }

inline nlohmann::json toJson(const FBHairStudio& s) {
    nlohmann::json j = {{"on", s.physicsOn}, {"preset", presetId(s)}, {"asleep", s.hairAsleep()}, {"step_ms", s.lastSimMs}};
    for (const Field& f : fields()) j[f.key] = s.simParams.*(f.ptr);
    j["wind"] = {{"speed", s.simParams.windSpeed}, {"direction_deg", windAngle(s)}, {"gusts", s.simParams.gustiness}, {"turbulence", s.simParams.turbulence}};
    return j;
}

// Every value is checked before anything changes. Returns an empty string or what is wrong.
inline std::string applyJson(FBHairStudio& s, const nlohmann::json& a) {
    fbh::SimParams p = s.simParams;
    bool on = s.physicsOn;
    std::string bad;
    auto num = [&](const nlohmann::json& o, const char* k, float lo, float hi, float& out) {
        if (!o.contains(k)) return;
        const auto& v = o[k];
        const double x = v.is_number() ? v.get<double>() : std::nan("");
        if (!(x >= double(lo) - 1e-4 && x <= double(hi) + 1e-4)) { if (bad.empty()) bad = std::string(k) + " must be a number from " + std::to_string(lo) + " to " + std::to_string(hi); return; }
        out = float(x);
    };
    if (a.contains("preset") && a["preset"] != "custom") {   // "custom" is what toJson calls own values: they follow below
        const std::string id = a["preset"].is_string() ? a["preset"].get<std::string>() : "";
        const Preset* pr = nullptr;
        for (const Preset& q : presets()) if (id == q.id) pr = &q;
        if (!pr) return "preset is natural, silky, bouncy, wet or gel";
        const float v[7] = {pr->hold, pr->swing, pr->weight, pr->bend, pr->together, pr->friction, pr->air};
        for (size_t i = 0; i < fields().size(); ++i) p.*(fields()[i].ptr) = v[i];
    }
    for (const Field& f : fields()) num(a, f.key, f.lo, f.hi, p.*(f.ptr));
    if (a.contains("on")) { if (a["on"].is_boolean()) on = a["on"].get<bool>(); else return "on is true or false"; }
    if (a.contains("wind")) {
        const auto& w = a["wind"];
        if (!w.is_object()) return "wind is an object {speed, direction_deg, gusts, turbulence}";
        float dir = glm::degrees(std::atan2(p.windDir.x, p.windDir.z));
        num(w, "speed", 0.0f, 12.0f, p.windSpeed); num(w, "gusts", 0.0f, 1.0f, p.gustiness); num(w, "turbulence", 0.0f, 1.0f, p.turbulence);
        num(w, "direction_deg", -360.0f, 360.0f, dir);
        p.windDir = {std::sin(glm::radians(dir)), 0.0f, std::cos(glm::radians(dir))};
        if (p.windSpeed > 0.0f && !a.contains("on")) on = true;     // wind needs the simulation
    }
    if (!bad.empty()) return bad;
    s.simParams = p;
    s.physicsOn = on;
    s.wakeHair();
    return "";
}

} // namespace fb::hairphys
