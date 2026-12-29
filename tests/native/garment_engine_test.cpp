// headless test of FaceBuilder's in-app garment engine (GarmentEngine + vendored clo3d).
// usage: garment_engine_test <assets/clo3d dir> <out json> [quick]
#include "GarmentEngine.hpp"

#include <chrono>
#include <filesystem>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <set>
#include <thread>
#include <vector>

using nlohmann::json;

static int fails = 0;
static json checks = json::array();
static void check(const std::string& name, bool ok, const json& detail = json()) {
    checks.push_back({{"name", name}, {"pass", ok}, {"detail", detail}});
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", name.c_str());
    if (!ok) { ++fails; std::printf("     %s\n", detail.dump().substr(0, 400).c_str()); }
    std::fflush(stdout);
}

static bool waitFit(fb::GarmentEngine& e, fb::EngineFitResult& r, double timeoutS = 600.0) {
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < timeoutS) {
        if (e.poll(r)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return false;
}

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: %s <assets/clo3d> <out.json> [quick]\n", argv[0]); return 2; }
    fb::GarmentEngine e;
    std::string err;
    check("engine init", e.init(argv[1], err), err);
    e.autoFit = false;
    json out;
    const json lib = e.library();
    json styles = json::array();
    for (const auto& s : lib["styles"]) styles.push_back(s["style"]);
    check("library lists parametric styles + editable pattern + fabric presets + design commands",
          lib["styles"].size() >= 8 && lib["fabric_presets"].size() >= 8 && lib["design_commands"].size() >= 40, styles);
    out["library_styles"] = styles;
    // character shape (not the neutral body): heavier, taller
    const float betas[10] = {1.2f, -0.8f, 0.3f, 0, 0, 0, 0, 0, 0, 0};
    e.setBetas(betas);
    // fabric library edits + two garments
    json r = e.commands(json::array({
        {{"op", "create_fabric"}, {"name", "Blue poplin"}, {"physicalPreset", "woven_blouse"}, {"color", {0.16, 0.35, 0.75}}},
        {{"op", "create_fabric"}, {"name", "Dark denim"}, {"physicalPreset", "denim"}, {"color", {0.08, 0.11, 0.20}}},
    }));
    check("create fabrics", r["ok"].get<bool>(), r);
    const json fabrics = e.fabrics();
    std::string fBlue, fDenim;
    for (const auto& f : fabrics) { if (f["name"] == "Blue poplin") fBlue = f["id"]; if (f["name"] == "Dark denim") fDenim = f["id"]; }
    r = e.commands(json::array({{{"op", "add_garment"}, {"style", "jeans"}, {"fabric", fDenim}},
                                {{"op", "add_garment"}, {"style", "blouse"}, {"fabric", fBlue}}}));
    check("add jeans + blouse (one undo step)", r["ok"].get<bool>() && e.instanceIds().size() == 2, r);
    const auto ids = e.instanceIds();
    const std::string gJeans = ids.size() > 0 ? ids[0] : "", gBlouse = ids.size() > 1 ? ids[1] : "";
    const json gv = e.garmentView(gBlouse);
    out["blouse_view"] = gv;
    check("blouse is a parametric generator with editable parameters", gv.value("control", "") == "parametric_generator" && gv["parameters"].size() > 3, gv["parameters"].size());
    // fit 1
    fb::EngineFitResult fit;
    // preview tier first (live editing), then the final tier
    auto t0 = std::chrono::steady_clock::now();
    e.requestFit("test", "preview");
    {
        fb::EngineFitResult pv;
        check("preview fit finishes", waitFit(e, pv) && pv.ok, pv.error);
        out["fit_preview"] = pv.report;
        out["fit_preview_seconds"] = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    }
    t0 = std::chrono::steady_clock::now();
    e.requestFit("test");
    const bool got = waitFit(e, fit);
    const double fitS = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    check("fit finishes", got && fit.ok, json{{"error", fit.error}, {"code", fit.errorCode}});
    out["fit1"] = fit.report;
    out["fit1_seconds"] = fitS;
    check("fit produced one part per garment with geometry", fit.parts.size() == 2 && !fit.parts[0].idx.empty() && !fit.parts[1].idx.empty() && fit.body.size() == 6890 * 3,
          fit.parts.size());
    if (fit.parts.size() == 2) {
        bool ok = true;
        for (const auto& p : fit.parts) {
            for (uint32_t i : p.idx) ok = ok && i < p.pos.size() / 3;
            ok = ok && p.pos.size() == p.fitPos.size() && p.uv.size() / 2 == p.pos.size() / 3;
        }
        check("per-part index ranges rebased and arrays consistent", ok);
        const auto& blouse = fit.parts[1].instanceId == gBlouse ? fit.parts[1] : fit.parts[0];
        check("blouse carries its library fabric colour", std::abs(blouse.color[2] - 0.75f) < 1e-3f, json{blouse.color[0], blouse.color[1], blouse.color[2]});
        // clo3d's registered fit check is "seam gap < 4 mm, no penetration" at the end of the FIT; the settle into the display
    // pose afterwards is the creator's step (Phase 16 exporter: a few particles at the armpit crease)
    check("fit: seam gap < 4 mm, no body penetration (clo3d fit check)",
              fit.report["fit"]["seam_gap_max_mm"].get<double>() < 4.0 && fit.report["fit"]["penetrating"].get<int>() == 0, fit.report["fit"]);
    check("settled: seam gap < 4 mm, < 0.5 % particles inside the body",
              fit.report["settled"]["seam_gap_max_mm"].get<double>() < 4.0 &&
              fit.report["settled"]["penetrating"].get<double>() < 0.005 * fit.report["fit"]["particles"].get<double>(), fit.report["settled"]);
    }
    check("fit not stale after fit", !e.fitStale());
    {   // fit cache: the same document, shape and quality again -> no simulation
        const std::string cdir = std::string(argv[2]) + ".cache";
        std::filesystem::remove_all(cdir);
        e.setCacheDir(cdir);
        fb::EngineFitResult a, c;
        e.requestFit("cache fill", "preview");
        const bool fa = waitFit(e, a);
        const auto tc = std::chrono::steady_clock::now();
        e.requestFit("cache hit", "preview");
        const bool fc = waitFit(e, c);
        const double cs = std::chrono::duration<double>(std::chrono::steady_clock::now() - tc).count();
        bool same = fa && fc && a.parts.size() == c.parts.size();
        for (size_t i = 0; same && i < a.parts.size(); ++i) same = a.parts[i].pos == c.parts[i].pos && a.parts[i].idx == c.parts[i].idx && a.parts[i].strain == c.parts[i].strain;
        check("fit cache: identical geometry without simulating (< 2 s)", same && c.report.value("cache", "") == "hit" && cs < 2.0,
              json{{"seconds", cs}, {"cache", c.report.value("cache", "")}});
        out["cache_hit_seconds"] = cs;
        e.setCacheDir("");
    }
    // render-only edit: colour -> no refit
    r = e.command({{"op", "update_fabric_visual"}, {"fabric", fBlue}, {"color", {0.7, 0.1, 0.1}}});
    check("fabric colour edit is render-only (no refit)", r["ok"].get<bool>() && !r["refit"].get<bool>() && !e.fitStale(), r);
    // construction edit: parameter -> refit
    std::string pname;
    double pval = 0, pmax = 0, pmin = 0;
    for (const auto& p : gv["parameters"])
        if (p["kind"] == "float" && !p.value("read_only", false) && p["max"].get<double>() > p["min"].get<double>()) {
            pname = p["name"]; pval = p["value"]; pmin = p["min"]; pmax = p["max"];
            if (pname.find("ength") != std::string::npos || pname.find("ase") != std::string::npos) break;
        }
    const double nv = std::min(pmax, pval + 0.25 * (pmax - pmin));
    r = e.command({{"op", "set_garment_parameter"}, {"instance", gBlouse}, {"parameter", pname}, {"value", nv}});
    check("parameter edit (" + pname + ") marks the fit stale", r["ok"].get<bool>() && r["refit"].get<bool>() && e.fitStale(), r);
    out["param_edit"] = {{"parameter", pname}, {"from", pval}, {"to", nv}};
    // invalid argument is rejected with a code, document unchanged
    const uint64_t rev = e.revision();
    r = e.command({{"op", "set_garment_parameter"}, {"instance", gBlouse}, {"parameter", pname}, {"value", pmax * 10 + 5}});
    check("out-of-range parameter rejected with a code; revision unchanged", !r["ok"].get<bool>() && !r["error_code"].get<std::string>().empty() && e.revision() == rev, r);
    // undo / redo
    check("undo restores the parameter", e.undo() && e.garmentView(gBlouse)["parameters"].dump().find(std::to_string(pval).substr(0, 5)) != std::string::npos);
    check("redo re-applies it", e.redo());
    {   // a fresh engine (no fit yet, so no body cached) drafts a designed garment: the command builds the body itself
        fb::GarmentEngine fresh;
        std::string ferr;
        fresh.init(argv[1], ferr);
        fresh.autoFit = false;
        const json fr = fresh.command({{"op", "add_garment"}, {"style", "pattern"}, {"design", {{"type", "skirt"}}}});
        check("composer works before the first fit (body built on demand)", fr.value("ok", false), fr);
    }
    // garment composer (clo3d phases 17-19): a design drafted into an editable, sewn pattern sized from the body
    const json dressDesign = {{"type", "dress"}, {"neckline", "crew"}, {"sleeve_left", "short"}, {"sleeve_right", "short"},
                              {"darts", "waist"}, {"closure", "zip_back"}};
    {
        const json lib = e.library();
        check("library publishes the composer's choices and ranges",
              lib.contains("composer") && lib["composer"]["choices"].contains("type") && lib["composer"]["ranges"].contains("flare"),
              lib.value("composer", json()));
        const uint64_t revBefore = e.revision();
        r = e.command({{"op", "add_garment"}, {"style", "pattern"}, {"design", {{"type", "skirt"}, {"neckline", "v"}}}});
        check("composer refuses a property the type has not (skirt neckline); revision unchanged",
              !r["ok"].get<bool>() && !r["error_code"].get<std::string>().empty() && e.revision() == revBefore, r);
        r = e.command({{"op", "add_garment"}, {"style", "pattern"}, {"design", dressDesign}, {"fabric", fBlue}});
        const std::string gDress = r.value("ok", false) ? r["created"].value("instance", "") : "";
        const json dv = gDress.empty() ? json() : e.garmentView(gDress);
        const bool drafted = !gDress.empty() && dv["pattern"]["pieces"].size() >= 6 && dv["pattern"]["seams"].size() >= 6 &&
                             r["created"].contains("decisions") && !r["created"]["decisions"].empty();
        check("composer drafts a dress (crew, short sleeves, waist darts, back zip) with its decisions", drafted,
              json{{"result", r}, {"pieces", dv.is_object() ? dv["pattern"]["pieces"].size() : 0}});
        check("garment view carries the design", dv.is_object() && dv.contains("design") && dv["design"].value("type", "") == "dress", dv.is_object() ? dv.value("design", json()) : json());
        if (!gDress.empty()) {   // sewing check and sewing by name (GarmentSewing.hpp through the engine commands)
            const json chk = e.command({{"op", "sewing_check"}, {"instance", gDress}});
            check("sewing check of the composed dress: every seam has a status, no length problem",
                  chk.value("ok", false) && chk["seams"].size() == dv["pattern"]["seams"].size() && chk.value("problems", -1) == 0, chk.value("summary", json()));
            json side;
            for (const auto& s : chk["seams"])
                if (!s.value("same_piece", true) && s["a"].value("edge_name", "") == s["b"].value("edge_name", "")) { side = s; break; }
            if (side.is_object()) {
                const uint64_t revSew = e.revision();
                e.command({{"op", "garment_command"}, {"instance", gDress}, {"command", {{"op", "remove_seam"}, {"seam", side["id"]}}}});
                const json chk2 = e.command({{"op", "sewing_check"}, {"instance", gDress}});
                bool suggested = false;
                for (const auto& sg : chk2["suggestions"])
                    suggested |= sg["a"].value("edge_name", "") == side["a"].value("edge_name", "") && sg["b"].value("edge_name", "") == side["b"].value("edge_name", "");
                check("an unsewn side seam is suggested again", suggested, chk2.value("suggestions", json()));
                r = e.command({{"op", "sew_edges"}, {"instance", gDress},
                               {"a", {{"piece", side["a"]["piece_name"]}, {"edge", side["a"]["edge_name"]}}},
                               {"b", {{"piece", side["b"]["piece_name"]}, {"edge", side["b"]["edge_name"]}}}});
                const json chk3 = e.command({{"op", "sewing_check"}, {"instance", gDress}});
                check("sew_edges sews two edges named by piece and edge name", r.value("ok", false) && chk3["seams"].size() == chk["seams"].size(), r);
                r = e.command({{"op", "sew_edges"}, {"instance", gDress}, {"a", {{"piece", "Sleeve"}, {"edge", "Cap"}}}, {"b", {{"piece", 1}, {"edge", 1}}}});
                check("sew_edges refuses an unknown piece and lists the pieces", !r.value("ok", true) && r.value("error_code", "") == "UNKNOWN_EDGE" &&
                      r.value("error", "").find("Bodice") != std::string::npos, r);
                check("undo the sewing steps", e.undo() && e.undo() && e.revision() == revSew);
            } else check("the composed dress has a side seam to unsew", false, chk.value("seams", json()));
        }
        std::set<std::string> opts, perGarment;
        for (const auto& p : e.simulationOptions()) opts.insert(p.value("name", ""));
        if (dv.is_object()) for (const auto& p : dv["parameters"]) perGarment.insert(p.value("name", ""));
        check("the outfit lists the opt-in sewing and contact physics; garments do not",
              opts.count("pressedSeams") && opts.count("contactFriction") && opts.count("joinedSeams") && opts.count("movingFit") &&
                  opts.count("crossingGuard") && opts.count("threadStretch") && !perGarment.count("crossingGuard"),
              json(std::vector<std::string>(opts.begin(), opts.end())));
        const uint64_t revOpt = e.revision();
        r = e.command({{"op", "set_outfit_simulation"}, {"parameter", "gravity"}, {"value", true}});
        check("an unknown outfit simulation option is refused; revision unchanged", !r.value("ok", true) && r.value("error_code", "") == "UNKNOWN_PARAMETER" && e.revision() == revOpt, r);
        r = e.command({{"op", "set_outfit_simulation"}, {"parameter", "crossingGuard"}, {"value", true}});
        bool guardOn = false;
        for (const auto& p : e.simulationOptions()) if (p.value("name", "") == "crossingGuard") guardOn = p["value"].get<bool>();
        check("switch the crossing guard on for the outfit (refit, undoable)", r.value("ok", false) && r.value("refit", false) && guardOn, r);
        check("undo switches it off again", e.undo());
        out["composer_dress"] = {{"created", r.value("created", json())}, {"pieces", dv.is_object() ? dv["pattern"]["pieces"].size() : 0}};
        check("undo removes the drafted dress", e.undo() && e.instanceIds().size() == 2);
    }
    {   // printable pattern: a generator garment (drafted pattern) and the whole outfit with A4 tiles
        const std::string dir = std::string(argv[2]) + ".patterns";
        std::filesystem::remove_all(dir);
        const json pb = e.exportPattern(gBlouse, dir + "/blouse.svg");
        bool sane = pb.value("ok", false) && pb["pieces"].size() >= 4;
        if (sane) for (const auto& p : pb["pieces"]) sane = sane && p["cut_area_m2"].get<double>() > p["stitch_area_m2"].get<double>() && p["stitch_area_m2"].get<double>() > 0.005;
        check("export blouse pattern: pieces with cut area > stitch area (seam allowance)", sane && std::filesystem::file_size(dir + "/blouse.svg") > 2000 &&
                                                                                                    pb.value("approximate", false), pb);
        const json po = e.exportPattern("", dir + "/outfit.svg", {{"tiles", true}, {"title", "test outfit"}});
        check("export outfit pattern with A4 tiles", po.value("ok", false) && po.value("pieces", json::array()).size() > pb.value("pieces", json::array()).size() && !po.value("tiles", json::array()).empty() &&
                                                     std::filesystem::exists(po["tiles"][0].get<std::string>()),
              json{{"pieces", po.value("pieces", json()).size()}, {"tiles", po.value("tiles", json()).size()}, {"error", po.value("error", "")}});
        out["pattern_export"] = {{"blouse", pb}, {"outfit_pieces", po.value("pieces", json()).size()}, {"outfit_tiles", po.value("tiles", json()).size()}};
        const json bad = e.exportPattern("g999", dir + "/none.svg");
        check("export of an unknown garment is refused", !bad.value("ok", true) && bad.value("error_code", "") == "UNKNOWN_INSTANCE", bad);
    }
    if (argc > 3 && std::string(argv[3]) == "quick") {
        out["checks"] = checks;
        std::ofstream(argv[2]) << out.dump(1);
        return fails ? 1 : 0;
    }
    // fit 2 with the edit
    t0 = std::chrono::steady_clock::now();
    e.requestFit("param");
    fb::EngineFitResult fit2;
    check("refit after parameter edit", waitFit(e, fit2) && fit2.ok, fit2.error);
    out["fit2"] = fit2.report;
    out["fit2_seconds"] = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    // pattern-level design: convert jeans? Use a free pattern skirt: template + vertex move + seam inspection
    r = e.command({{"op", "set_garment_visibility"}, {"instance", gJeans}, {"visible", false}});
    r = e.command({{"op", "add_garment"}, {"style", "pattern"}, {"template", "aline_skirt"}, {"name", "Drafted skirt"}, {"fabric", fDenim}});
    check("add free-form pattern skirt from template", r["ok"].get<bool>(), r);
    const std::string gSkirt = r["created"].value("instance", "");
    json sv = e.garmentView(gSkirt);
    out["skirt_pattern_before"] = sv["pattern"];
    check("pattern view exposes pieces with vertex ids and seams", sv["pattern"]["pieces"].size() >= 2 && sv["pattern"]["seams"].size() >= 2, sv["pattern"]["pieces"].size());
    // lengthen the hem: move the two hem vertices of each piece down 8 cm
    json cmds = json::array();
    for (const auto& pc : sv["pattern"]["pieces"]) {
        double minY = 1e9;
        for (const auto& v : pc["vertices"]) minY = std::min(minY, v["p"][1].get<double>());
        for (const auto& v : pc["vertices"])
            if (std::abs(v["p"][1].get<double>() - minY) < 1e-4)
                cmds.push_back({{"op", "garment_command"}, {"instance", gSkirt},
                                {"command", {{"op", "move_vertex"}, {"piece", pc["id"]}, {"vertex", v["id"]}, {"to", {v["p"][0].get<double>(), minY - 0.08}}}}});
    }
    r = e.commands(cmds);
    check("move hem vertices on the 2D pattern (" + std::to_string(cmds.size()) + " commands, atomic)", r["ok"].get<bool>() && cmds.size() >= 4, r);
    out["skirt_pattern_after"] = e.garmentView(gSkirt)["pattern"];
    t0 = std::chrono::steady_clock::now();
    e.requestFit("pattern");
    fb::EngineFitResult fit3;
    check("fit blouse + drafted pattern skirt", waitFit(e, fit3) && fit3.ok, fit3.error);
    out["fit3"] = fit3.report;
    out["fit3_seconds"] = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    // document round trip
    const json dj = e.documentJson();
    fb::GarmentEngine e2;
    e2.init(argv[1], err);
    e2.autoFit = false;
    check("document JSON round trip (save/load)", e2.loadDocumentJson(dj, err) && e2.instanceIds().size() == e.instanceIds().size(), err);
    {   // a composed dress fitted alone, then drafted again with the crossing guard and thread-aligned stretch
        for (const std::string& id : e.instanceIds()) e.command({{"op", "set_garment_visibility"}, {"instance", id}, {"visible", false}});
        r = e.command({{"op", "add_garment"}, {"style", "pattern"}, {"design", dressDesign}, {"fabric", fBlue}});
        const std::string gDress = r.value("ok", false) ? r["created"].value("instance", "") : "";
        check("add composed dress", !gDress.empty(), r);
        t0 = std::chrono::steady_clock::now();
        e.requestFit("composer");
        fb::EngineFitResult fd;
        const bool okd = waitFit(e, fd) && fd.ok;
        check("composed dress fits: seam gap < 4 mm, no body penetration",
              okd && fd.report["fit"]["seam_gap_max_mm"].get<double>() < 4.0 && fd.report["fit"]["penetrating"].get<int>() == 0,
              okd ? fd.report["fit"] : json(fd.error));
        out["fit_dress"] = fd.report;
        out["fit_dress_seconds"] = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        json skirtDesign = {{"type", "skirt"}, {"waist_finish", "band"}, {"gather", 1.3}, {"length", 0.6}};
        r = e.command({{"op", "garment_command"}, {"instance", gDress}, {"command", {{"op", "compose_garment"}, {"design", skirtDesign}}}});
        check("draft the garment again from another design (gathered skirt on a waistband)", r.value("ok", false), r);
        r = e.commands(json::array({{{"op", "set_outfit_simulation"}, {"parameter", "crossingGuard"}, {"value", true}},
                                    {{"op", "set_outfit_simulation"}, {"parameter", "threadStretch"}, {"value", true}}}));
        check("enable crossing guard + thread stretch for the outfit", r.value("ok", false), r);
        t0 = std::chrono::steady_clock::now();
        e.requestFit("composer redesign");
        fb::EngineFitResult fs;
        const bool oks = waitFit(e, fs) && fs.ok;
        check("gathered skirt fits with the opt-in physics: seam gap < 4 mm, no body penetration",
              oks && fs.report["fit"]["seam_gap_max_mm"].get<double>() < 4.0 && fs.report["fit"]["penetrating"].get<int>() == 0,
              oks ? fs.report["fit"] : json(fs.error));
        out["fit_gathered_skirt"] = fs.report;
        out["fit_gathered_skirt_seconds"] = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    }
    out["checks"] = checks;
    std::ofstream(argv[2]) << out.dump(1);
    std::printf("%s %d failures\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
