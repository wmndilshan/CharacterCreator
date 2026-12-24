// What the photo dialog says after a build: a short headline plus wrapped detail lines (which side profiles shaped
// the head, why any were left out, where the geometry came from, which files were used and who started the build).
// Pure (no ImGui, no I/O) so tests/native/photo_status_test.cpp can check it. Reads character_meta.json fields:
//   ok / error                 builder result or refusal
//   profile_status             cc_profile_status_v1 (pipeline/profile_gate.py status): per-side status/step/reason/value
//   profile_summary            older builds: the one-line summary only (parsed as a fallback)
//   photo_views.views.<side>.source  input paths of builds made before profile_status existed
// Never throws: malformed or missing fields degrade to less detail.
#pragma once

#include <nlohmann/json.hpp>

#include <cstdio>
#include <string>
#include <vector>

namespace cc {

struct PhotoInputs {
    std::string front, left, right;
    std::string source;   // "dialog", "agent" (bridge photo.build) or "loaded" (--from-photo-meta); "" = unknown
};

struct PhotoResultView {
    std::string headline;              // one line, always shown
    std::vector<std::string> detail;   // wrapped lines in the scrollable details box ("" = none)
    std::string fullText;              // headline + detail + raw builder text, for "Copy details"
    bool ok = false;
    bool hasProfiles = false;          // side profiles were supplied
    bool profileDropped = false;       // at least one supplied profile did not shape the head
};

namespace photo_status_detail {

inline std::string str(const nlohmann::json& j, const char* k) {
    if (!j.is_object()) return {};
    auto it = j.find(k);
    return (it != j.end() && it->is_string()) ? it->get<std::string>() : std::string();
}

inline std::string baseName(const std::string& p) {
    const size_t s = p.find_last_of("/\\");
    return s == std::string::npos ? p : p.substr(s + 1);
}

inline std::string cap(std::string s) {
    if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] = char(s[0] - 'a' + 'A');
    return s;
}

// "profile not explained by any camera (residual 1.378 x face height > 0.3)" -> "profile not explained by any camera"
inline std::string reasonHead(const std::string& r, bool hasValue) {
    if (!hasValue) return r;
    const size_t p = r.find(" (residual");
    return p == std::string::npos ? r : r.substr(0, p);
}

// split "a; b (x; y); c" at top-level "; " only
inline std::vector<std::string> splitTop(const std::string& s) {
    std::vector<std::string> out;
    int depth = 0;
    size_t start = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '(') ++depth;
        else if (s[i] == ')') depth = depth > 0 ? depth - 1 : 0;
        else if (depth == 0 && s[i] == ';' && i + 1 < s.size() && s[i + 1] == ' ') {
            out.push_back(s.substr(start, i - start));
            start = i + 2;
        }
    }
    if (start < s.size()) out.push_back(s.substr(start));
    return out;
}

struct SideLine { std::string side, status, step, reason; bool hasValue = false; double value = 0, limit = 0; std::string path; };

inline std::vector<SideLine> fromStatus(const nlohmann::json& st) {
    std::vector<SideLine> out;
    auto it = st.find("views");
    if (it == st.end() || !it->is_array()) return out;
    for (const auto& v : *it) {
        if (!v.is_object()) continue;
        SideLine l;
        l.side = str(v, "side");
        l.status = str(v, "status");
        l.step = str(v, "step");
        l.reason = str(v, "reason");
        l.path = str(v, "path");
        if (v.contains("value") && v["value"].is_number() && v.contains("limit") && v["limit"].is_number()) {
            l.hasValue = true;
            l.value = v["value"].get<double>();
            l.limit = v["limit"].get<double>();
        }
        if (!l.side.empty() && !l.status.empty()) out.push_back(l);
    }
    return out;
}

// older metas: "Side profiles - left: used; right: left out (reason)"
inline std::vector<SideLine> fromSummary(std::string s) {
    std::vector<SideLine> out;
    const std::string pre = "Side profiles - ";
    if (s.rfind(pre, 0) == 0) s = s.substr(pre.size());
    for (const auto& part : splitTop(s)) {
        const size_t c = part.find(": ");
        if (c == std::string::npos) continue;
        SideLine l;
        l.side = part.substr(0, c);
        std::string rest = part.substr(c + 2);
        std::string reason;
        const size_t par = rest.find(" (");
        if (par != std::string::npos && rest.back() == ')') {
            reason = rest.substr(par + 2, rest.size() - par - 3);
            rest = rest.substr(0, par);
        }
        l.status = rest == "used" ? "used" : (rest == "left out" ? "left_out" : (rest == "not used" ? "not_used" : rest));
        if (l.status == "used" && !reason.empty()) l.step = "gate_off";
        l.reason = reason;
        out.push_back(l);
    }
    return out;
}

}  // namespace photo_status_detail

inline PhotoResultView describePhotoResult(const nlohmann::json& meta, const PhotoInputs& in) {
    namespace d = photo_status_detail;
    PhotoResultView v;
    char buf[160];
    try {
        v.ok = meta.is_object() && meta.value("ok", false);
        if (!v.ok) {
            const std::string err = d::str(meta, "error");
            const std::string msg = err.empty() ? "Photo reconstruction failed" : err;
            if (msg.size() <= 90) {
                v.headline = msg;
            } else {
                v.headline = "Photo not built - see details";
                v.detail.push_back(msg);
            }
        } else {
            std::vector<d::SideLine> sides;
            if (meta.contains("profile_status") && meta["profile_status"].is_object())
                sides = d::fromStatus(meta["profile_status"]);
            if (sides.empty()) sides = d::fromSummary(d::str(meta, "profile_summary"));
            v.hasProfiles = !sides.empty();
            std::string shortList, usedList, extraList;
            for (const auto& s : sides) {
                const bool used = s.status == "used";
                if (s.status == "extra_view") {      // a three-quarter photo in a side slot: shapes the identity, not the outline
                    extraList += (extraList.empty() ? "" : " + ") + s.side;
                    shortList += (shortList.empty() ? "" : ", ") + s.side + " used as extra view";
                    v.detail.push_back(d::cap(s.side) + " photo: used as an extra view of the face (it is not a side profile)");
                    continue;
                }
                if (!used) v.profileDropped = true;
                if (used) usedList += (usedList.empty() ? "" : " + ") + s.side;
                shortList += (shortList.empty() ? "" : ", ") + s.side + (used ? " used" : (s.status == "not_used" ? " not used" : " left out"));
                std::string line = d::cap(s.side) + " profile: ";
                if (used) line += s.step == "gate_off" ? "used (quality gate off)" : "used";
                else line += s.status == "not_used" ? "not used (the profile fit was rejected)" : "left out";
                v.detail.push_back(line);
                if (!used && !s.reason.empty()) v.detail.push_back("    Reason: " + d::reasonHead(s.reason, s.hasValue));
                if (!used && s.hasValue) {
                    std::snprintf(buf, sizeof(buf), "    Residual %.3f x face height (allowed %.2f)", s.value, s.limit);
                    v.detail.push_back(buf);
                }
            }
            v.headline = "3D Human built from photo";
            if (v.hasProfiles) {
                v.headline += " - " + shortList;
                const std::string plus = extraList.empty() ? "" : " + " + extraList + " extra view" + (extraList.find('+') != std::string::npos ? "s" : "");
                if (usedList.empty()) v.detail.push_back(plus.empty() ? "Geometry: front photo only (no side profile was used)" : "Geometry: front photo" + plus);
                else v.detail.push_back("Geometry: front photo + " + usedList + " profile" + (usedList.find('+') != std::string::npos ? "s" : "") + plus);
            }
        }
        // the face measured from the skin detail two photos share (pipeline/photo_stereo.py), or what kept it from being used
        if (v.ok && meta.contains("photo_stereo") && meta["photo_stereo"].is_object()) {
            const auto& ps = meta["photo_stereo"];
            const std::string why = d::str(ps, "reason");
            if (ps.value("accepted", false))
                v.detail.push_back("Face shape: measured from " + std::to_string(ps.contains("photos") && ps["photos"].is_array() ? ps["photos"].size() : 0) + " photos");
            else if (!why.empty() && why != "one photo" && why != "not run")
                v.detail.push_back("Face shape: estimated, not measured (" + why + ")");
        }
        // photos the identity estimate refused (someone else's face): identity_prior.auto.warnings
        if (v.ok && meta.contains("identity_prior") && meta["identity_prior"].is_object()) {
            const auto& ip = meta["identity_prior"];
            if (ip.contains("auto") && ip["auto"].is_object() && ip["auto"].contains("warnings") && ip["auto"]["warnings"].is_array())
                for (const auto& w : ip["auto"]["warnings"])
                    if (w.is_string()) v.detail.push_back("Warning: " + w.get<std::string>());
        }
        // inputs: what this build actually used, and who started it (the dialog's editable fields are separate)
        std::string l = in.left, r = in.right;
        if (meta.is_object() && meta.contains("profile_status") && meta["profile_status"].is_object())
            for (const auto& s : d::fromStatus(meta["profile_status"])) {
                if (s.side == "left" && l.empty()) l = s.path;
                if (s.side == "right" && r.empty()) r = s.path;
            }
        if (meta.is_object() && meta.contains("photo_views") && meta["photo_views"].is_object()) {
            const auto& pv = meta["photo_views"].value("views", nlohmann::json::object());
            if (l.empty() && pv.contains("left")) l = d::str(pv["left"], "source");
            if (r.empty() && pv.contains("right")) r = d::str(pv["right"], "source");
        }
        std::string f = in.front;
        if (f.empty() && meta.is_object() && meta.contains("photo_views") && meta["photo_views"].is_object()) {
            const auto& pv = meta["photo_views"].value("views", nlohmann::json::object());
            if (pv.contains("front")) f = d::str(pv["front"], "source");
        }
        // front-only builds list their input only when the assistant / bridge started them (the user did not pick it)
        const bool showInputs = v.hasProfiles || in.source == "agent";
        if (showInputs && (!f.empty() || !l.empty() || !r.empty())) {
            const std::string who = in.source == "agent" ? " (started by the assistant / bridge)"
                                  : in.source == "loaded" ? " (loaded build)" : "";
            v.detail.push_back("Inputs" + who + ":");
            if (!f.empty()) v.detail.push_back("    front: " + d::baseName(f));
            if (!l.empty()) v.detail.push_back("    left: " + d::baseName(l));
            if (!r.empty()) v.detail.push_back("    right: " + d::baseName(r));
        }
        v.fullText = v.headline;
        for (const auto& x : v.detail) v.fullText += "\n" + x;
        const std::string raw = d::str(meta, "profile_summary");
        if (!raw.empty()) v.fullText += "\n\nBuilder: " + raw;
        if (!f.empty()) v.fullText += "\nfront: " + f;
        if (!l.empty()) v.fullText += "\nleft: " + l;
        if (!r.empty()) v.fullText += "\nright: " + r;
    } catch (...) {
        if (v.headline.empty()) v.headline = v.ok ? "3D Human built from photo" : "Photo reconstruction failed";
        if (v.fullText.empty()) v.fullText = v.headline;
    }
    return v;
}

}  // namespace cc
