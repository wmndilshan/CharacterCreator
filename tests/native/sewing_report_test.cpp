// Sewing check (GarmentSewing.hpp) on hand-made pattern views: seam status, openings, suggestions, edges by name.
#include "GarmentSewing.hpp"

#include <cstdio>
#include <string>

using json = nlohmann::json;

static int failures = 0, passes = 0;
static void check(const char* name, bool ok, const std::string& detail = "") {
    std::printf("%s %s%s\n", ok ? "ok  " : "FAIL", name, ok ? "" : ("  " + detail).c_str());
    std::fflush(stdout);
    (ok ? passes : failures)++;
}

static json edge(uint64_t id, const char* name, float len, bool band = false) {
    return {{"id", id}, {"name", name}, {"length_m", len}, {"band", band}};
}

// Front and Back of a tee: sides sewn (left) and unsewn (right), shoulders sewn with a mismatch / gather,
// hems and necklines open; Front also has a bust dart whose legs are unsewn.
static json teePattern() {
    json front = {{"id", 1}, {"name", "Front"}, {"edges", json::array({
        edge(11, "Hem", 0.50f), edge(12, "Left Side", 0.411f), edge(13, "Right Side", 0.411f), edge(14, "Neckline", 0.194f),
        edge(15, "Left Shoulder", 0.130f), edge(16, "Right Shoulder", 0.200f), edge(17, "Bust Dart L a", 0.187f),
        edge(18, "Bust Dart L b", 0.186f), edge(19, "Pocket Edge", 0.10f), edge(20, "Waistband", 0.40f, true)})}};
    json back = {{"id", 2}, {"name", "Back"}, {"edges", json::array({
        edge(21, "Hem", 0.50f), edge(22, "Left Side", 0.411f), edge(23, "Right Side", 0.408f), edge(24, "Neckline", 0.155f),
        edge(25, "Left Shoulder", 0.100f), edge(26, "Right Shoulder", 0.100f), edge(27, "Yoke", 0.30f)})}};
    json seams = json::array({
        {{"id", 101}, {"a", {{"piece", 1}, {"edge", 12}}}, {"b", {{"piece", 2}, {"edge", 22}}}, {"length_a_m", 0.411f}, {"length_b_m", 0.409f}},
        {{"id", 102}, {"a", {{"piece", 1}, {"edge", 15}}}, {"b", {{"piece", 2}, {"edge", 25}}}, {"length_a_m", 0.130f}, {"length_b_m", 0.100f}},
        {{"id", 103}, {"a", {{"piece", 1}, {"edge", 16}}}, {"b", {{"piece", 2}, {"edge", 26}}}, {"length_a_m", 0.200f}, {"length_b_m", 0.100f},
         {"gather", true}},
    });
    return {{"pieces", json::array({front, back})}, {"seams", seams}};
}

static const json* findSeam(const json& r, uint64_t id) {
    for (const auto& s : r["seams"]) if (s["id"].get<uint64_t>() == id) return &s;
    return nullptr;
}

int main() {
    const json r = sewing::sewingReport(teePattern());
    check("report is ok with three seams", r.value("ok", false) && r["seams"].size() == 3, r.dump().substr(0, 300));

    const json* side = findSeam(r, 101);
    check("2 mm difference is matched (CLO 5 mm tolerance)", side && (*side)["status"] == "matched", side ? side->dump() : "");
    check("seam ends carry piece and edge names", side && (*side)["a"]["piece_name"] == "Front" && (*side)["b"]["edge_name"] == "Left Side");
    check("seams are numbered in order", side && (*side)["number"] == 1);

    const json* shoulder = findSeam(r, 102);
    check("30 % longer, not gathered: mismatch with advice", shoulder && (*shoulder)["status"] == "mismatch" && shoulder->contains("advice"),
          shoulder ? shoulder->dump() : "");
    const json* gathered = findSeam(r, 103);
    check("2 : 1 marked gathered: gathered", gathered && (*gathered)["status"] == "gathered", gathered ? gathered->dump() : "");
    check("counts and problems", r["counts"]["matched"] == 1 && r["counts"]["mismatch"] == 1 && r["counts"]["gathered"] == 1 && r["problems"] == 1,
          r["counts"].dump());

    // openings: hems, necklines, band edge; unsewn: right sides, dart legs, pocket edge, yoke
    auto names = [](const json& arr) {
        std::string s;
        for (const auto& e : arr) s += e["piece_name"].get<std::string>() + "/" + e["edge_name"].get<std::string>() + ";";
        return s;
    };
    const std::string open = names(r["openings"]), un = names(r["unsewn"]);
    check("hems, necklines and band edges are openings",
          r["openings"].size() == 5 && open.find("Front/Hem") != std::string::npos && open.find("Back/Neckline") != std::string::npos &&
              open.find("Front/Waistband") != std::string::npos, open);
    check("other unsewn edges are listed", r["unsewn"].size() == 6 && un.find("Front/Right Side") != std::string::npos, un);

    // suggestions: right sides (3 mm apart) and the dart legs; not the hems (openings), not the pocket edge / yoke
    std::string sug;
    for (const auto& s : r["suggestions"])
        sug += s["a"]["piece_name"].get<std::string>() + "/" + s["a"]["edge_name"].get<std::string>() + "+" +
               s["b"]["piece_name"].get<std::string>() + "/" + s["b"]["edge_name"].get<std::string>() + ";";
    check("suggests the unsewn right side seam", sug.find("Front/Right Side+Back/Right Side") != std::string::npos, sug);
    check("suggests closing the dart", sug.find("Front/Bust Dart L a+Front/Bust Dart L b") != std::string::npos, sug);
    check("suggests nothing else (no hems, no unmatched names)", r["suggestions"].size() == 2, sug);

    // a same-name pair whose lengths differ by more than 6 % is not suggested
    json p2 = teePattern();
    p2["pieces"][1]["edges"][2]["length_m"] = 0.30f;   // Back Right Side
    std::string sug2;
    for (const auto& s : sewing::sewingReport(p2)["suggestions"]) sug2 += s["a"]["edge_name"].get<std::string>() + ";";
    check("a 27 % longer edge is not suggested", sug2.find("Right Side") == std::string::npos, sug2);

    // too long for the solver
    json p3 = teePattern();
    p3["seams"][2]["length_a_m"] = 0.30f;
    const json r3 = sewing::sewingReport(p3);
    const json* tl = findSeam(r3, 103);
    check("3 : 1 is too_long even when gathered", tl && (*tl)["status"] == "too_long", tl ? tl->dump() : "");

    // resolveEdge by names (case-insensitive) and by ids; errors list what exists
    uint64_t pc = 0, ed = 0;
    std::string err;
    check("resolve by names", sewing::resolveEdge(teePattern(), {{"piece", "back"}, {"edge", "right side"}}, pc, ed, err) && pc == 2 && ed == 23, err);
    check("resolve by ids", sewing::resolveEdge(teePattern(), {{"piece", 1}, {"edge", 14}}, pc, ed, err) && pc == 1 && ed == 14, err);
    err.clear();
    check("unknown piece lists the pieces", !sewing::resolveEdge(teePattern(), {{"piece", "Sleeve"}, {"edge", "Cap"}}, pc, ed, err) &&
          err.find("Front, Back") != std::string::npos, err);
    err.clear();
    check("unknown edge lists the edges", !sewing::resolveEdge(teePattern(), {{"piece", "Back"}, {"edge", "Cap"}}, pc, ed, err) &&
          err.find("Right Side") != std::string::npos, err);

    check("opening names", sewing::isOpeningName("Left Cuff") && sewing::isOpeningName("Armscye R") && !sewing::isOpeningName("Side Top L"));
    check("empty pattern gives an empty report", sewing::sewingReport(json::object())["seams"].empty());

    std::printf("%d passed, %d failed\n", passes, failures);
    return failures ? 1 : 0;
}
