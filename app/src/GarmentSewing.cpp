#include "GarmentSewing.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>
#include <vector>

namespace sewing {
namespace {

using json = nlohmann::json;

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    return s.substr(i);
}

uint64_t idOf(const json& j, const char* k) {
    if (!j.is_object() || !j.contains(k)) return 0;
    const json& v = j[k];
    return v.is_number_unsigned() ? v.get<uint64_t>() : v.is_number_integer() ? uint64_t(std::max<int64_t>(0, v.get<int64_t>())) : 0;
}

struct EdgeInfo {
    uint64_t piece = 0, edge = 0;
    std::string pieceName, name;
    float length = 0.0f;
    bool band = false, sewn = false;
};

std::vector<EdgeInfo> edgesOf(const json& pattern, std::map<std::pair<uint64_t, uint64_t>, size_t>& index) {
    std::vector<EdgeInfo> out;
    if (!pattern.is_object() || !pattern.contains("pieces") || !pattern["pieces"].is_array()) return out;
    for (const json& pc : pattern["pieces"]) {
        if (!pc.contains("edges") || !pc["edges"].is_array()) continue;
        for (const json& e : pc["edges"]) {
            EdgeInfo ei;
            ei.piece = idOf(pc, "id");
            ei.edge = idOf(e, "id");
            ei.pieceName = pc.value("name", std::string());
            ei.name = e.value("name", std::string());
            ei.length = e.value("length_m", 0.0f);
            ei.band = e.value("band", false);
            index[{ei.piece, ei.edge}] = out.size();
            out.push_back(std::move(ei));
        }
    }
    return out;
}

// "Bust Dart L a" -> ("bust dart l", 'a'); names without a trailing single a/b give no leg.
bool dartLeg(const std::string& lname, std::string& stem, char& leg) {
    if (lname.size() < 3 || lname[lname.size() - 2] != ' ') return false;
    const char c = lname.back();
    if (c != 'a' && c != 'b') return false;
    stem = lname.substr(0, lname.size() - 2);
    leg = c;
    return true;
}

json endJson(const EdgeInfo& e) {
    return {{"piece", e.piece}, {"piece_name", e.pieceName}, {"edge", e.edge}, {"edge_name", e.name}, {"length_m", e.length}};
}

}  // namespace

bool isOpeningName(const std::string& edgeName) {
    const std::string n = lower(edgeName);
    static const char* kOpen[] = {"hem", "neck", "cuff", "armscye", "armhole", "opening", "waist", "wrist", "ankle", "face", "collar edge"};
    for (const char* k : kOpen)
        if (n.find(k) != std::string::npos) return true;
    return false;
}

json sewingReport(const json& pattern) {
    std::map<std::pair<uint64_t, uint64_t>, size_t> index;
    std::vector<EdgeInfo> edges = edgesOf(pattern, index);
    json seams = json::array();
    int counts[5] = {0, 0, 0, 0, 0};   // matched, eased, gathered, mismatch, too_long
    if (pattern.is_object() && pattern.contains("seams") && pattern["seams"].is_array()) {
        int number = 0;
        for (const json& s : pattern["seams"]) {
            ++number;
            const auto ia = index.find({idOf(s["a"], "piece"), idOf(s["a"], "edge")});
            const auto ib = index.find({idOf(s["b"], "piece"), idOf(s["b"], "edge")});
            if (ia == index.end() || ib == index.end()) continue;
            EdgeInfo& a = edges[ia->second];
            EdgeInfo& b = edges[ib->second];
            a.sewn = b.sewn = true;
            const float la = s.value("length_a_m", a.length), lb = s.value("length_b_m", b.length);
            const float lo = std::min(la, lb), hi = std::max(la, lb);
            const float ratio = lo > 1e-6f ? hi / lo : 99.0f;
            const bool gather = s.value("gather", false);
            std::string status, advice;
            if (hi - lo <= kMatchToleranceM) status = "matched";
            else if (ratio > kMaxGatherRatio) {
                status = "too_long";
                advice = "the longer edge is more than 2.5 times the shorter: shorten it, or sew it to a longer edge";
            } else if (gather) status = "gathered";
            else if (ratio <= kEaseRatio) status = "eased";
            else {
                status = "mismatch";
                advice = "lengths differ by " + std::to_string(int(std::lround((hi - lo) * 1000.0f))) +
                         " mm: make them match, or mark the seam gathered if the longer edge should be gathered in";
            }
            counts[status == "matched" ? 0 : status == "eased" ? 1 : status == "gathered" ? 2 : status == "mismatch" ? 3 : 4]++;
            json j = {{"id", idOf(s, "id")}, {"number", number}, {"a", endJson(a)}, {"b", endJson(b)},
                      {"length_a_m", la}, {"length_b_m", lb}, {"difference_mm", (hi - lo) * 1000.0f}, {"ratio", ratio},
                      {"gather", gather}, {"ply", s.value("ply", false)}, {"closure", s.value("closure", std::string())},
                      {"same_piece", a.piece == b.piece}, {"status", status}};
            if (!advice.empty()) j["advice"] = advice;
            seams.push_back(std::move(j));
        }
    }
    json openings = json::array(), unsewn = json::array();
    std::vector<size_t> free;
    for (size_t i = 0; i < edges.size(); ++i) {
        const EdgeInfo& e = edges[i];
        if (e.sewn) continue;
        json j = endJson(e);
        if (e.band) j["band"] = true;
        if (e.band || isOpeningName(e.name)) openings.push_back(std::move(j));
        else { unsewn.push_back(std::move(j)); free.push_back(i); }
    }
    // suggestions: same edge name on two pieces, or a dart's two legs on one piece; lengths within kSuggestRatio
    struct Cand { size_t a, b; float ratio; std::string why; };
    std::vector<Cand> cands;
    for (size_t x = 0; x < free.size(); ++x)
        for (size_t y = x + 1; y < free.size(); ++y) {
            const EdgeInfo& a = edges[free[x]];
            const EdgeInfo& b = edges[free[y]];
            const std::string na = lower(a.name), nb = lower(b.name);
            std::string why;
            if (a.piece != b.piece && na == nb && !na.empty()) why = "same edge name on both pieces";
            else if (a.piece == b.piece) {
                std::string sa, sb;
                char la = 0, lb = 0;
                if (dartLeg(na, sa, la) && dartLeg(nb, sb, lb) && sa == sb && la != lb) why = "the two legs of a dart";
            }
            if (why.empty()) continue;
            const float lo = std::min(a.length, b.length), hi = std::max(a.length, b.length);
            const float ratio = lo > 1e-6f ? hi / lo : 99.0f;
            if (hi - lo > kMatchToleranceM && ratio > kSuggestRatio) continue;
            cands.push_back({free[x], free[y], ratio, why});
        }
    std::sort(cands.begin(), cands.end(), [](const Cand& p, const Cand& q) { return p.ratio < q.ratio; });
    std::set<size_t> used;
    json suggestions = json::array();
    for (const Cand& c : cands) {
        if (used.count(c.a) || used.count(c.b) || suggestions.size() >= 12) continue;
        used.insert(c.a);
        used.insert(c.b);
        const EdgeInfo& a = edges[c.a];
        const EdgeInfo& b = edges[c.b];
        suggestions.push_back({{"a", endJson(a)}, {"b", endJson(b)}, {"difference_mm", std::fabs(a.length - b.length) * 1000.0f},
                               {"reason", c.why}});
    }
    const int problems = counts[3] + counts[4];
    std::string summary = std::to_string(seams.size()) + " seams (" + std::to_string(counts[0]) + " matched, " + std::to_string(counts[1]) +
                          " eased, " + std::to_string(counts[2]) + " gathered, " + std::to_string(problems) + " with a length problem); " +
                          std::to_string(openings.size()) + " openings; " + std::to_string(unsewn.size()) + " other unsewn edges";
    if (!suggestions.empty()) summary += "; " + std::to_string(suggestions.size()) + " suggested seams";
    return {{"ok", true}, {"seams", seams}, {"openings", openings}, {"unsewn", unsewn}, {"suggestions", suggestions},
            {"counts", {{"matched", counts[0]}, {"eased", counts[1]}, {"gathered", counts[2]}, {"mismatch", counts[3]}, {"too_long", counts[4]}}},
            {"problems", problems}, {"summary", summary}};
}

bool resolveEdge(const json& pattern, const json& ref, uint64_t& piece, uint64_t& edge, std::string& error) {
    piece = edge = 0;
    if (!ref.is_object() || !ref.contains("piece") || !ref.contains("edge")) { error = "an edge is given as {piece, edge} (ids or names)"; return false; }
    if (!pattern.is_object() || !pattern.contains("pieces")) { error = "the garment has no editable pattern"; return false; }
    const json* pc = nullptr;
    std::vector<std::string> pieceNames;
    for (const json& p : pattern["pieces"]) {
        pieceNames.push_back(p.value("name", std::string()));
        const bool hit = ref["piece"].is_string() ? lower(p.value("name", std::string())) == lower(ref["piece"].get<std::string>())
                                                  : ref["piece"].is_number() && idOf(p, "id") == idOf(ref, "piece");
        if (hit) { pc = &p; break; }
    }
    if (!pc) {
        std::string list;
        for (const auto& n : pieceNames) list += (list.empty() ? "" : ", ") + n;
        error = "no piece " + ref["piece"].dump() + " (pieces: " + list + ")";
        return false;
    }
    std::vector<std::string> edgeNames;
    for (const json& e : (*pc)["edges"]) {
        edgeNames.push_back(e.value("name", std::string()));
        const bool hit = ref["edge"].is_string() ? lower(e.value("name", std::string())) == lower(ref["edge"].get<std::string>())
                                                 : ref["edge"].is_number() && idOf(e, "id") == idOf(ref, "edge");
        if (hit) { piece = idOf(*pc, "id"); edge = idOf(e, "id"); return true; }
    }
    std::string list;
    for (const auto& n : edgeNames) list += (list.empty() ? "" : ", ") + n;
    error = "piece '" + pc->value("name", std::string()) + "' has no edge " + ref["edge"].dump() + " (edges: " + list + ")";
    return false;
}

}  // namespace sewing
