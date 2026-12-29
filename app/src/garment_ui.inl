// Garment Studio (Wardrobe workspace) on the in-app clo3d garment engine (GarmentEngine).
// Every edit below is a clo3d design command (the same ones the automation bridge and the AI agent send):
// add / remove / layer garments, style parameters, fabric library and assignment, 2D pattern pieces (drag vertices,
// insert / remove vertices, sew edges, band edges), conversion of generator garments into editable patterns.
// Construction edits schedule a preview refit (debounced, worker thread); Fit (final) runs clo3d's accurate settings.

static void pattern20NotifyGarmentChanged();
struct Pattern20Ref { bool& open; };
static Pattern20Ref pattern20W();

namespace garment19 {

struct EdgeRef { uint64_t piece = 0, edge = 0; };

struct StudioState {
    std::string sel;                     // selected instance id
    uint64_t seenVersion = 0;
    nlohmann::json lib, outfit, view;    // cached engine views (refreshed when the document version changes)
    std::string viewFor;
    int addStyle = 0, addFabric = 0, addTemplate = 0;
    std::string msg;
    bool msgErr = false;
    size_t lastOutfitCount = 0;
    std::map<std::string, float> editVals;   // slider values being dragged (committed on release)
    uint64_t piece = 0, vertex = 0;
    EdgeRef edgeA, edgeB;                // edge selection for sewing (A, then B)
    bool dragging = false;
    ImVec2 dragStartMouse{};
    float dragStartP[2] = {0, 0};
    float zoom = 1.0f;
    char newFabricName[64] = "New fabric";
    int newFabricPreset = 0;
    // garment composer: only the keys the user set are sent (the composer chooses the rest, e.g. ease for movement)
    nlohmann::json design = {{"type", "dress"}};
    std::vector<std::string> decisions;  // the composer's choices for the last drafted garment, in plain words
    nlohmann::json simOpts;              // outfit cloth-physics switches (refreshed with the document version)
};

static StudioState& st() { static StudioState s; return s; }

static void run(GarmentEngine& e, const nlohmann::json& cmd) {
    StudioState& s = st();
    const nlohmann::json r = e.command(cmd);
    s.msgErr = !r.value("ok", false);
    if (s.msgErr) s.msg = r.value("error_code", std::string()) + ": " + r.value("error", std::string());
    else s.msg = r["summary"].is_string() ? r["summary"].get<std::string>() : r["summary"].dump();
    if (r.contains("created") && r["created"].is_object() && r["created"].contains("instance")) s.sel = r["created"]["instance"];
    if (r.value("ok", false) && r.contains("created") && r["created"].is_object() && r["created"].contains("decisions")) {
        s.decisions.clear();
        for (const auto& d : r["created"]["decisions"]) if (d.is_string()) s.decisions.push_back(d.get<std::string>());
    }
}

// ---- garment composer form (clo3d GarmentComposer): a design for add_garment / compose_garment ----
// Shows only the properties the chosen type has (the composer refuses the others) and records a key only once the user
// sets it. The caller sends st().design.
static void drawDesignForm(CharacterCreatorContext& ctx) {
    StudioState& s = st();
    const nlohmann::json& comp = s.lib.contains("composer") ? s.lib["composer"] : nlohmann::json();
    if (!comp.is_object()) { ImGui::TextColored(kColTextMuted, "The garment composer is not available"); return; }
    nlohmann::json& d = s.design;
    const std::string type = d.value("type", std::string("dress"));
    const bool bodice = type == "top" || type == "dress" || type == "jumpsuit";
    const bool skirt = type == "skirt" || type == "dress";
    const bool legs = type == "trousers" || type == "jumpsuit";
    const bool bottomOnly = type == "skirt" || type == "trousers";
    const float w = ImGui::GetContentRegionAvail().x * 0.55f;
    auto choice = [&](const char* key, const char* label, const std::string& fallback) {
        const auto& opts = comp["choices"].contains(key) ? comp["choices"][key] : nlohmann::json::array();
        const std::string cur = d.value(key, fallback);
        ImGui::SetNextItemWidth(w);
        if (ImGui::BeginCombo(label, cur.c_str())) {
            for (const auto& o : opts) {
                const std::string v = o.get<std::string>();
                if (ImGui::Selectable(v.c_str(), v == cur)) {
                    if (std::string(key) == "type") d = nlohmann::json{{"type", v}};   // another type: start from its defaults
                    else d[key] = v;
                }
            }
            ImGui::EndCombo();
        }
    };
    auto number = [&](const char* key, const char* label, float shown, const char* fmt) {
        if (!comp["ranges"].contains(key)) return;
        const float lo = comp["ranges"][key][0].get<float>(), hi = comp["ranges"][key][1].get<float>();
        float v = d.contains(key) ? d[key].get<float>() : std::clamp(shown, lo, hi);
        if (studioSlider(label, &v, lo, hi, std::clamp(shown, lo, hi), fmt, nullptr, ctx.fontMono)) d[key] = v;
        if (!d.contains(key) && ImGui::IsItemHovered()) ImGui::SetTooltip("Not set: the composer chooses (sized from the body)");
    };
    choice("type", "Design", "dress");
    if (bodice) {
        choice("neckline", "Neckline", "scoop");
        choice("shoulders", "Shoulders", "both");
        // one control for both sleeves; asymmetric sleeves stay available through the command language
        {
            const std::string cur = d.value("sleeve_left", std::string("none"));
            const std::string sh = d.value("shoulders", std::string("both"));
            ImGui::SetNextItemWidth(w);
            if (ImGui::BeginCombo("Sleeves", cur.c_str())) {
                for (const auto& o : comp["choices"]["sleeve_left"]) {
                    const std::string v = o.get<std::string>();
                    if (ImGui::Selectable(v.c_str(), v == cur)) {
                        d["sleeve_left"] = (sh == "right" || sh == "none") ? std::string("none") : v;
                        d["sleeve_right"] = (sh == "left" || sh == "none") ? std::string("none") : v;
                        if (v == "none") d.erase("cuffs");
                    }
                }
                ImGui::EndCombo();
            }
        }
        number("neck_depth", "Neck depth (m)", 0.10f, "%.3f");
        number("chest_ease", "Chest ease", 0.08f, "%.2f");
        choice("bust_dart", "Bust dart", "auto");
        if (d.value("sleeve_left", std::string("none")) != "none" || d.value("sleeve_right", std::string("none")) != "none") choice("cuffs", "Cuffs", "none");
        if (d.value("neckline", std::string("scoop")) == "crew" && d.value("shoulders", std::string("both")) == "both") choice("collar", "Collar", "none");
        else d.erase("collar");
    }
    if (skirt || type == "top") number("length", type == "top" ? "Length below waist (m)" : "Skirt length (m)", type == "top" ? 0.20f : 0.55f, "%.2f");
    if (skirt) {
        number("flare", "Flare (m)", 0.30f, "%.2f");
        number("waist_ease", "Waist ease", 0.08f, "%.2f");
        number("hip_ease", "Hip ease", 0.08f, "%.2f");
        if (d.value("gather", 1.0f) <= 1.0001f) choice("darts", "Waist darts", "none");
        const bool canGather = type == "dress" || d.value("waist_finish", std::string("elastic")) == "band";
        if (canGather && d.value("darts", std::string("none")) == "none") number("gather", "Gathers (waist edge x)", 1.0f, "%.2f");
        else d.erase("gather");
    }
    if (bottomOnly) {
        choice("waist_height", "Waist height", "mid");
        choice("waist_finish", "Waist finish", "elastic");
    }
    if (legs) {
        number("inseam", "Inseam (m)", 0.10f, "%.2f");
        if (d.value("inseam", 0.10f) >= 0.70f) choice("leg_shape", "Leg shape", "straight");
        else d.erase("leg_shape");
        number("leg_ease", "Leg ease", 0.30f, "%.2f");
        number("seat_rise", "Seat rise (m)", 0.04f, "%.3f");
    }
    choice("closure", "Closure", "none");
    if (ImGui::SmallButton("Composer defaults")) d = nlohmann::json{{"type", type}};
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Forget every value set here; the composer sizes the garment from the body");
}

// The composer's decisions for the last drafted garment (sizes, ease, darts...), as a collapsible list.
static void drawDecisions() {
    StudioState& s = st();
    if (s.decisions.empty()) return;
    if (ImGui::TreeNode("Drafting decisions")) {
        for (const auto& d : s.decisions) ImGui::TextWrapped("- %s", d.c_str());
        ImGui::TreePop();
    }
}

static void refresh(GarmentEngine& e) {
    StudioState& s = st();
    if (s.lib.is_null()) s.lib = e.library();
    if (s.seenVersion == e.version() && s.viewFor == s.sel) return;
    s.seenVersion = e.version();
    s.outfit = e.outfitView();
    s.simOpts = e.simulationOptions();
    const auto& gs = s.outfit["garments"];
    if (gs.size() > s.lastOutfitCount && !gs.empty() && gs.back().value("garmentKind", std::string()) == "pattern") {
        s.sel = gs.back().value("instanceId", std::string());
    }
    s.lastOutfitCount = gs.size();
    bool found = false;
    for (const auto& g : gs) found |= g.value("instanceId", std::string()) == s.sel;
    if (!found) s.sel = gs.empty() ? "" : gs[0].value("instanceId", std::string());
    s.view = s.sel.empty() ? nlohmann::json() : e.garmentView(s.sel);
    s.viewFor = s.sel;
    s.editVals.clear();
}

static bool swapOutfit(GarmentEngine& e, BodySystem* body, const std::vector<std::string>& styles, const std::string& fabricId = "") {
    if (styles.empty()) return false;
    nlohmann::json batch = nlohmann::json::array();
    for (const std::string& oid : e.instanceIds())
        batch.push_back({{"op", "remove_garment"}, {"instance", oid}});
    for (size_t idx = 0; idx < styles.size(); ++idx) {
        const std::string& stName = styles[idx];
        nlohmann::json c = {{"op", "add_garment"}, {"style", stName}};
        if (!fabricId.empty()) c["fabric"] = fabricId;
        if (styles.size() >= 2) {
            const bool isBottom = (stName == "jeans" || stName == "shorts" || stName == "revised_skirt" || stName == "aline_skirt");
            c["layer"] = isBottom ? 0 : 1;
        }
        batch.push_back(std::move(c));
    }
    const nlohmann::json r = e.commands(batch);
    StudioState& s = st();
    s.msgErr = !r.value("ok", false);
    if (s.msgErr) {
        s.msg = r.value("error_code", std::string()) + ": " + r.value("error", std::string());
        return false;
    }
    s.msg = "Swapped outfit";
    if (body) {
        body->enabled = true;
        body->look.apparel = 2;
        for (BodyGarment& bg : body->garments()) {
            if (bg.engineInstance.empty() && !bg.procedural) bg.visible = false;
            if (bg.procedural && bg.name == "shoes") bg.visible = false;
        }
        auto hasS = [&](const char* k) {
            for (const auto& stName : styles) if (stName == k) return true;
            return false;
        };
        if (hasS("school_uniform")) {
            body->wearables().setFootwear(clo3d::FootwearKind::SchoolShoe, clo3d::SockStyle::Ankle);
        } else if (hasS("saree_nivi")) {
            body->wearables().setFootwear(clo3d::FootwearKind::AnkleStrapHeel, clo3d::SockStyle::None);
        } else if (hasS("saree_kandyan")) {
            body->wearables().setFootwear(clo3d::FootwearKind::WedgeHeel, clo3d::SockStyle::None);
        } else if (hasS("revised_skirt") || hasS("aline_skirt")) {
            body->wearables().setFootwear(clo3d::FootwearKind::BlockHeelPump, clo3d::SockStyle::None);
        } else if (hasS("jeans")) {
            body->wearables().setFootwear(clo3d::FootwearKind::Sneaker, clo3d::SockStyle::None);
        } else if (hasS("shorts")) {
            body->wearables().setFootwear(clo3d::FootwearKind::Sandal, clo3d::SockStyle::None);
        }
        body->markPoseDirty();
        body->markGarmentsDirty();
    }
    s.sel.clear();
    s.viewFor.clear();
    s.piece = 0; s.vertex = 0; s.edgeA = s.edgeB = {};
    refresh(e);
    if (s.outfit.contains("garments") && !s.outfit["garments"].empty()) {
        s.sel = s.outfit["garments"].back().value("instanceId", std::string());
        s.viewFor.clear();
        refresh(e);
    }
    pattern20NotifyGarmentChanged();
    return true;
}

static std::string kindLabel(const std::string& k) {
    static const std::map<std::string, std::string> m = {
        {"jeans", "Jeans"}, {"shorts", "Shorts"}, {"boxer_shorts", "Boxer shorts"}, {"briefs", "Briefs"}, {"boxer_briefs", "Boxer briefs"},
        {"blouse", "Blouse"}, {"setin_tee", "Set-in sleeve tee"}, {"revised_skirt", "Flared skirt"}, {"pattern", "Custom pattern"},
        {"aline_skirt", "A-line skirt"}, {"fitted_tee", "Grown-on sleeve tee"},
        {"school_uniform", "School uniform"}, {"saree_blouse", "Saree blouse"},
        {"saree_nivi", "Saree (Nivi)"}, {"saree_kandyan", "Saree (Kandyan)"}};
    auto it = m.find(k);
    return it != m.end() ? it->second : k;
}

static ImVec4 fabricColour(const nlohmann::json& fabrics, const std::string& id) {
    for (const auto& f : fabrics)
        if (f.value("id", std::string()) == id && f.contains("visual") && f["visual"].contains("color")) {
            const auto& c = f["visual"]["color"];
            return ImVec4(c[0].get<float>(), c[1].get<float>(), c[2].get<float>(), 1.0f);
        }
    return ImVec4(0.5f, 0.5f, 0.5f, 1.0f);
}

// ---- status / fit controls ----
static void drawFitBar(GarmentEngine& e, CharacterCreatorContext& ctx) {
    const nlohmann::json status = e.status();
    const std::string state = status.value("state", std::string("idle"));
    if (state == "fitting") {
        char buf[96];
        std::snprintf(buf, sizeof buf, "%s  %.0f%%", status.value("phase", std::string()).c_str(), 100.0f * status.value("progress", 0.0f));
        ImGui::ProgressBar(status.value("progress", 0.0f), ImVec2(-1.0f, 0.0f), buf);
        if (ImGui::Button("Cancel fit")) e.cancelFit();
    } else {
        const bool stale = status.value("stale", false);
        ImGui::TextColored(stale ? kColWarn : kColTextMuted, "%s", status.value("garments", 0) == 0 ? "No garments: add one below"
                           : stale ? (status.value("pending_auto_fit", false) ? "Edited: preview refit scheduled" : "Edited: fit is out of date")
                                   : "Fit is up to date");
        if (!status.value("error", std::string()).empty()) ImGui::TextColored(kColError, "%s", status.value("error", std::string()).c_str());
    }
    {   // fit toolbar (icons; accessible names unchanged)
        const float w = std::floor((ImGui::GetContentRegionAvail().x - 6.0f) / 2.0f);
        if (ui20::iconLabelButton(fbicon::kPlay, "Simulate##Simulate (preview)", nullptr, "Preview fit: interactive quality, ~10-30 s", false, ImVec2(w, 0.0f)))
            e.requestFit("Simulate button", "preview");
        ImGui::SameLine(0.0f, 4.0f);
        if (ui20::iconLabelButton(fbicon::kCircleCheck, "Fit final##Fit (final)", nullptr, "Final fit: clo3d accurate solver (minutes)", false, ImVec2(w, 0.0f)))
            e.requestFit("Fit button", "final");
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 0.0f));
        if (ui20::iconButton(fbicon::kUndo2, "Undo garment edit", nullptr, nullptr, false, ui20::kDense, status.value("can_undo", false))) e.undo();
        ImGui::SameLine();
        if (ui20::iconButton(fbicon::kRedo2, "Redo garment edit", nullptr, nullptr, false, ui20::kDense, status.value("can_redo", false))) e.redo();
        ImGui::PopStyleVar();
        ImGui::SameLine(0.0f, 8.0f);
    }
    ImGui::Checkbox("Auto refit after edits (preview)", &e.autoFit);
    if (ctx.body) {
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::Checkbox("3D Seam Colors", &ctx.body->show3DSeams);
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::Checkbox("Garment Details", &ctx.body->showGarmentDetails);
    }
    (void)ctx;
}

// ---- outfit list ----
static void drawOutfit(GarmentEngine& e, CharacterCreatorContext& ctx) {
    StudioState& s = st();
    const auto& gsj = s.outfit["garments"];
    if (gsj.empty()) ImGui::TextColored(kColTextMuted, "The character wears nothing from the garment engine yet.");
    for (size_t i = 0; i < gsj.size(); ++i) {
        const auto& g = gsj[i];
        const std::string id = g.value("instanceId", std::string());
        ImGui::PushID(id.c_str());
        bool vis = g.value("visible", true);
        if (ImGui::Checkbox("##vis", &vis)) run(e, {{"op", "set_garment_visibility"}, {"instance", id}, {"visible", vis}});
        uiProbeNote((g.value("name", std::string()) + " visible").c_str());
        ImGui::SameLine();
        ImGui::ColorButton("##fab", fabricColour(s.outfit["fabrics"], g.value("fabricId", std::string())), ImGuiColorEditFlags_NoTooltip, ImVec2(12, 12));
        ImGui::SameLine();
        const std::string label = g.value("name", std::string()) + "  (" + kindLabel(g.value("garmentKind", std::string())) + ", layer " +
                                  std::to_string(g.value("layer", 0)) + ")";
        if (ImGui::Selectable(label.c_str(), s.sel == id, 0, ImVec2(ImGui::GetContentRegionAvail().x - 98.0f, 0))) {
            s.sel = id; s.viewFor.clear(); pattern20NotifyGarmentChanged();
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("2D")) { s.sel = id; s.viewFor.clear(); pattern20NotifyGarmentChanged(); pattern20W().open = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Edit 2D pattern for this garment");
        ImGui::SameLine();
        if (ImGui::SmallButton("^")) run(e, {{"op", "set_garment_layer"}, {"instance", id}, {"layer", g.value("layer", 0) + 1}});
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Move outward (fitted over lower layers)");
        ImGui::SameLine();
        if (ImGui::SmallButton("v")) run(e, {{"op", "set_garment_layer"}, {"instance", id}, {"layer", std::max(0, g.value("layer", 0) - 1)}});
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) run(e, {{"op", "remove_garment"}, {"instance", id}});
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove garment");
        ImGui::PopID();
    }
    (void)ctx;
}

// ---- add garment ----
static void drawAdd(GarmentEngine& e, CharacterCreatorContext& ctx) {
    StudioState& s = st();
    const auto& styles = s.lib["styles"];
    std::vector<std::string> names;
    for (const auto& x : styles) names.push_back(kindLabel(x.value("style", std::string())));
    s.addStyle = std::clamp(s.addStyle, 0, int(names.size()) - 1);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.55f);
    if (ImGui::BeginCombo("Garment type", names.empty() ? "" : names[size_t(s.addStyle)].c_str(), ImGuiComboFlags_HeightLargest)) {
        for (size_t i = 0; i < names.size(); ++i)
            if (ImGui::Selectable(names[i].c_str(), int(i) == s.addStyle)) s.addStyle = int(i);
        ImGui::EndCombo();
    }
    const std::string style = styles.empty() ? "" : styles[size_t(s.addStyle)].value("style", std::string());
    std::vector<std::string> fab = {"Registered default"};
    std::vector<std::string> fabIds = {""};
    for (const auto& f : s.outfit["fabrics"]) { fab.push_back(f.value("name", std::string())); fabIds.push_back(f.value("id", std::string())); }
    s.addFabric = std::clamp(s.addFabric, 0, int(fab.size()) - 1);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.55f);
    if (ImGui::BeginCombo("Fabric##add", fab[size_t(s.addFabric)].c_str())) {
        for (size_t i = 0; i < fab.size(); ++i)
            if (ImGui::Selectable(fab[i].c_str(), int(i) == s.addFabric)) s.addFabric = int(i);
        ImGui::EndCombo();
    }
    if (style == "pattern") {
        static const char* kT[3] = {"Blank (draft pieces yourself)", "A-line skirt (sized from the body)",
                                    "Designed (composer: darts, gathers, cuffs, collar, zip)"};
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.55f);
        ImGui::Combo("Template", &s.addTemplate, kT, 3);
        if (s.addTemplate == 2) drawDesignForm(ctx);
    }
    if (ImGui::Button("Add garment")) {
        nlohmann::json c = {{"op", "add_garment"}, {"style", style}};
        if (!fabIds[size_t(s.addFabric)].empty()) c["fabric"] = fabIds[size_t(s.addFabric)];
        if (style == "pattern") {
            if (s.addTemplate == 2) c["design"] = s.design;
            else c["template"] = s.addTemplate == 1 ? "aline_skirt" : "blank";
        }
        run(e, c);
        pattern20NotifyGarmentChanged();
    }
    if (style == "pattern" && s.addTemplate == 2) drawDecisions();
    ImGui::SameLine();
    if (ImGui::Button("Swap outfit") && !style.empty() && style != "pattern") {
        swapOutfit(e, ctx.body, {style}, fabIds[size_t(s.addFabric)]);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Replace the active outfit with this garment and sync 2D/3D view");
    (void)ctx;
}

// ---- selected garment: parameters, fabric, conversion ----
static void drawSelected(GarmentEngine& e, CharacterCreatorContext& ctx) {
    StudioState& s = st();
    const nlohmann::json& v = s.view;
    if (!v.is_object() || !v.value("ok", false)) return;
    const std::string id = s.sel;
    ImGui::TextColored(kColTextMuted, "%s, %s", kindLabel(v.value("garmentKind", std::string())).c_str(),
                       v.value("control", std::string()) == "editable_pattern" ? "editable 2D pattern" : "parametric pattern generator");
    // fabric assignment
    std::vector<std::string> fab = {"Registered default"}, fabIds = {""};
    for (const auto& f : s.outfit["fabrics"]) { fab.push_back(f.value("name", std::string())); fabIds.push_back(f.value("id", std::string())); }
    const std::string cur = v.value("fabricId", std::string());
    size_t ci = 0;
    for (size_t i = 0; i < fabIds.size(); ++i) if (fabIds[i] == cur) ci = i;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.55f);
    if (ImGui::BeginCombo("Fabric", fab[ci].c_str())) {
        for (size_t i = 0; i < fab.size(); ++i)
            if (ImGui::Selectable(fab[i].c_str(), i == ci))
                run(e, {{"op", "assign_garment_fabric"}, {"instance", id}, {"fabric", fabIds[i].empty() ? nlohmann::json() : nlohmann::json(fabIds[i])}});
        ImGui::EndCombo();
    }
    // style parameters (generator garments): slider edits commit on release -> design command -> refit
    for (const auto& p : v["parameters"]) {
        const std::string name = p.value("name", std::string()), kind = p.value("kind", std::string());
        if (p.value("read_only", false)) continue;
        std::string label = p.value("label", name);
        if (!p.value("unit", std::string()).empty()) label += " (" + p.value("unit", std::string()) + ")";
        if (kind == "float" || kind == "int") {
            const float mn = p.value("min", 0.0f), mx = p.value("max", 1.0f);
            if (!(mx > mn)) continue;
            auto it = s.editVals.find(name);
            float val = it != s.editVals.end() ? it->second : p["value"].get<float>();
            if (studioSlider(label.c_str(), &val, mn, mx, p["value"].get<float>(), kind == "int" ? "%.0f" : "%.3f", nullptr, ctx.fontMono))
                s.editVals[name] = val;
            if (ImGui::IsItemDeactivatedAfterEdit() && s.editVals.count(name)) {
                nlohmann::json value = kind == "int" ? nlohmann::json(int(std::lround(s.editVals[name]))) : nlohmann::json(s.editVals[name]);
                run(e, {{"op", "set_garment_parameter"}, {"instance", id}, {"parameter", name}, {"value", value}});
                s.editVals.erase(name);
            }
        } else if (kind == "bool") {
            bool b = p["value"].get<bool>();
            if (ImGui::Checkbox(label.c_str(), &b)) run(e, {{"op", "set_garment_parameter"}, {"instance", id}, {"parameter", name}, {"value", b}});
        }
    }
    if (v.contains("conversion") && v["conversion"].is_object()) {
        const auto& cv = v["conversion"];
        const bool conv = cv.contains("convertible") && !cv["convertible"].is_null() && cv.value("convertible", false);
        const bool draftable = cv.contains("draftable") && !cv["draftable"].is_null() && cv.value("draftable", false);
        if (conv) {
            if (ImGui::Button("Convert to editable pattern"))
                run(e, {{"op", "convert_garment_to_pattern"}, {"instance", id}, {"keepOriginal", false}});
        } else if (draftable) {
            if (ImGui::Button("Draft editable pattern"))
                run(e, {{"op", "convert_garment_to_pattern"}, {"instance", id}, {"keepOriginal", true}, {"approximate", true}});
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Drafts editable 2D pattern pieces (approximates cylinder/tube placements as curved planes; original kept hidden)");
        } else {
            ImGui::BeginDisabled(true);
            ImGui::Button("Convert to editable pattern");
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                const std::string reason = (cv.contains("reason") && cv["reason"].is_string()) ? cv["reason"].get<std::string>() : std::string();
                ImGui::SetTooltip("%s", reason.c_str());
            }
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Duplicate")) run(e, {{"op", "duplicate_garment"}, {"instance", id}});
    // printable 1:1 pattern: stitch + cut lines (seam allowance), notches, seam marks, grain, 100 mm calibration square
    {
        static bool tiles = false;
        if (ImGui::Button("Export pattern (SVG 1:1)")) {
            std::string fname = v.value("name", id);
            for (char& c : fname) if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_')) c = '_';
            const std::string path = "artifacts/patterns/" + fname + ".svg";
            const nlohmann::json r = e.exportPattern(id, path, {{"tiles", tiles}, {"title", v.value("name", id) + " - sewing pattern"}});
            s.msgErr = !r.value("ok", false);
            if (s.msgErr) s.msg = r.value("error_code", std::string()) + ": " + r.value("error", std::string());
            else {
                s.msg = "Pattern written to " + path + " (" + std::to_string(r["pieces"].size()) + " pieces";
                if (tiles) s.msg += ", " + std::to_string(r["tiles"].size()) + " A4 tiles";
                if (r.value("approximate", false)) s.msg += ", drafted from the generator";
                s.msg += ")";
            }
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Writes a printable pattern at real size: cut and stitch lines, notches, seam numbers, grainlines and a 100 mm square to check the print scale");
        ImGui::SameLine();
        ImGui::Checkbox("A4 tiles", &tiles);
    }
    // a garment drafted by the composer can be drafted again from a changed design
    if (v.contains("design") && v["design"].is_object() && ImGui::TreeNode("Design (garment composer)")) {
        static std::string loadedFor;
        static bool replaceEdits = false;
        if (loadedFor != id) {
            s.design = v["design"];
            s.design.erase("edited");
            loadedFor = id;
            replaceEdits = false;
        }
        drawDesignForm(ctx);
        const bool edited = v["design"].value("edited", false);
        if (edited) {
            ImGui::Checkbox("Replace hand edits", &replaceEdits);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pieces were changed by hand; drafting again replaces them");
        }
        ImGui::BeginDisabled(edited && !replaceEdits);
        if (ImGui::Button("Draft again")) {
            nlohmann::json inner = {{"op", "compose_garment"}, {"design", s.design}};
            if (edited) inner["replace_edits"] = true;
            run(e, {{"op", "garment_command"}, {"instance", id}, {"command", inner}});
            loadedFor.clear();   // reload the stored design (it may have gained the composer's normalised keys)
            pattern20NotifyGarmentChanged();
        }
        ImGui::EndDisabled();
        drawDecisions();
        ImGui::TreePop();
    }
}

// ---- outfit cloth physics (clo3d opt-in features; every garment of the outfit is simulated with them) ----
static void drawPhysics(GarmentEngine& e) {
    StudioState& s = st();
    ImGui::PushStyleColor(ImGuiCol_Text, kColTextMuted);
    ImGui::TextWrapped("Off by default. They apply to pattern garments (designed, drafted or converted); a change refits the outfit.");
    ImGui::PopStyleColor();
    if (!s.simOpts.is_array()) return;
    for (const auto& o : s.simOpts) {
        const std::string name = o.value("name", std::string());
        bool on = o.contains("value") && o["value"].is_boolean() && o["value"].get<bool>();
        if (ImGui::Checkbox(o.value("label", name).c_str(), &on)) run(e, {{"op", "set_outfit_simulation"}, {"parameter", name}, {"value", on}});
    }
    if (ImGui::Button("Export outfit pattern (SVG 1:1, A4 tiles)")) {
        const nlohmann::json r = e.exportPattern("", "artifacts/patterns/outfit.svg", {{"tiles", true}, {"title", "Outfit - sewing pattern"}});
        s.msgErr = !r.value("ok", false);
        s.msg = s.msgErr ? r.value("error_code", std::string()) + ": " + r.value("error", std::string())
                         : "Pattern written to artifacts/patterns/outfit.svg (" + std::to_string(r["pieces"].size()) + " pieces, " +
                               std::to_string(r["tiles"].size()) + " A4 tiles in artifacts/patterns/outfit_tiles)";
    }
}

// ---- 2D pattern editor (editable pattern garments) ----
static void drawPattern(GarmentEngine& e, CharacterCreatorContext& ctx) {
    StudioState& s = st();
    const nlohmann::json& v = s.view;
    if (!v.is_object() || !v.contains("pattern")) return;
    const nlohmann::json& pat = v["pattern"];
    const nlohmann::json& geo = v["edge_geometry"];
    const std::string id = s.sel;
    auto gcmd = [&](const nlohmann::json& inner) { run(e, {{"op", "garment_command"}, {"instance", id}, {"command", inner}}); };
    // layout: pieces side by side (display offset only; pattern coordinates are untouched)
    struct PieceBox { uint64_t id; float ox; float minx, miny, maxx, maxy; };
    std::vector<PieceBox> boxes;
    float cursor = 0.0f, gMinY = 1e9f, gMaxY = -1e9f;
    for (const auto& pc : pat["pieces"]) {
        float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
        for (const auto& q : pc["outline"]) {
            minx = std::min(minx, q[0].get<float>()); maxx = std::max(maxx, q[0].get<float>());
            miny = std::min(miny, q[1].get<float>()); maxy = std::max(maxy, q[1].get<float>());
        }
        if (minx > maxx) continue;
        boxes.push_back({pc["id"].get<uint64_t>(), cursor - minx, minx, miny, maxx, maxy});
        cursor += (maxx - minx) + 0.08f;
        gMinY = std::min(gMinY, miny); gMaxY = std::max(gMaxY, maxy);
    }
    const float canvasH = 320.0f;
    const ImVec2 c0 = ImGui::GetCursorScreenPos();
    const float cw = ImGui::GetContentRegionAvail().x;
    ImGui::InvisibleButton("##patcanvas", ImVec2(cw, canvasH), ImGuiButtonFlags_MouseButtonLeft);
    uiProbeNote("Pattern canvas");
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(c0, ImVec2(c0.x + cw, c0.y + canvasH), IM_COL32(24, 27, 33, 255), 4.0f);
    if (boxes.empty()) {
        dl->AddText(ImVec2(c0.x + 10, c0.y + 10), IM_COL32(160, 168, 180, 255), "Empty pattern: add a piece below");
    }
    const float worldW = std::max(cursor - 0.08f, 0.1f), worldH = std::max(gMaxY - gMinY, 0.1f);
    const float scale = s.zoom * std::min((cw - 30.0f) / worldW, (canvasH - 30.0f) / worldH);
    auto toScreen = [&](const PieceBox& b, float x, float y) { return ImVec2(c0.x + 15.0f + (x + b.ox) * scale, c0.y + 15.0f + (gMaxY - y) * scale); };
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    // hit tests
    uint64_t hoverV = 0, hoverVP = 0;
    EdgeRef hoverE;
    float bestV = 9.0f, bestE = 7.0f;
    for (const auto& b : boxes) {
        const nlohmann::json* pc = nullptr;
        for (const auto& x : pat["pieces"]) if (x["id"].get<uint64_t>() == b.id) pc = &x;
        if (!pc) continue;
        for (const auto& vx : (*pc)["vertices"]) {
            const ImVec2 sp = toScreen(b, vx["p"][0].get<float>(), vx["p"][1].get<float>());
            const float d = std::hypot(sp.x - mouse.x, sp.y - mouse.y);
            if (d < bestV) { bestV = d; hoverV = vx["id"].get<uint64_t>(); hoverVP = b.id; }
        }
        const std::string pk = std::to_string(b.id);
        if (geo.contains(pk))
            for (const auto& [ek, pts] : geo[pk].items())
                for (size_t k = 0; k + 1 < pts.size(); ++k) {
                    const ImVec2 a = toScreen(b, pts[k][0].get<float>(), pts[k][1].get<float>()), c = toScreen(b, pts[k + 1][0].get<float>(), pts[k + 1][1].get<float>());
                    const float vx = c.x - a.x, vy = c.y - a.y, l2 = std::max(vx * vx + vy * vy, 1e-6f);
                    const float t = std::clamp(((mouse.x - a.x) * vx + (mouse.y - a.y) * vy) / l2, 0.0f, 1.0f);
                    const float d = std::hypot(a.x + t * vx - mouse.x, a.y + t * vy - mouse.y);
                    if (d < bestE) { bestE = d; hoverE = {b.id, std::stoull(ek)}; }
                }
    }
    if (!hovered) { hoverV = 0; hoverE = {}; }
    // draw pieces
    std::map<std::pair<uint64_t, uint64_t>, ImVec2> edgeMid;
    for (const auto& b : boxes) {
        const nlohmann::json* pc = nullptr;
        for (const auto& x : pat["pieces"]) if (x["id"].get<uint64_t>() == b.id) pc = &x;
        if (!pc) continue;
        std::vector<ImVec2> poly;
        for (const auto& q : (*pc)["outline"]) poly.push_back(toScreen(b, q[0].get<float>(), q[1].get<float>()));
        const bool selPiece = s.piece == b.id;
        if (poly.size() >= 3) dl->AddConvexPolyFilled(poly.data(), int(poly.size()), selPiece ? IM_COL32(72, 169, 230, 40) : IM_COL32(90, 100, 120, 30));
        const std::string pk = std::to_string(b.id);
        for (const auto& ed : (*pc)["edges"]) {
            const uint64_t eid = ed["id"].get<uint64_t>();
            const std::string ek = std::to_string(eid);
            if (!geo.contains(pk) || !geo[pk].contains(ek)) continue;
            const auto& pts = geo[pk][ek];
            const bool sewn = ed.value("sewnBySeam", 0) != 0, band = ed.value("band", false);
            const bool isA = s.edgeA.piece == b.id && s.edgeA.edge == eid, isB = s.edgeB.piece == b.id && s.edgeB.edge == eid;
            const bool hov = hoverE.piece == b.id && hoverE.edge == eid && hoverV == 0;
            ImU32 col = sewn ? IM_COL32(120, 200, 140, 255) : IM_COL32(200, 206, 216, 255);
            if (band) col = IM_COL32(226, 172, 88, 255);
            if (isA) col = IM_COL32(72, 169, 230, 255);
            if (isB) col = IM_COL32(230, 110, 200, 255);
            for (size_t k = 0; k + 1 < pts.size(); ++k)
                dl->AddLine(toScreen(b, pts[k][0].get<float>(), pts[k][1].get<float>()), toScreen(b, pts[k + 1][0].get<float>(), pts[k + 1][1].get<float>()),
                            col, (hov || isA || isB) ? 3.0f : 1.6f);
            const auto& mid = pts[pts.size() / 2];
            edgeMid[{b.id, eid}] = toScreen(b, mid[0].get<float>(), mid[1].get<float>());
        }
        for (const auto& vx : (*pc)["vertices"]) {
            const uint64_t vid = vx["id"].get<uint64_t>();
            ImVec2 sp = toScreen(b, vx["p"][0].get<float>(), vx["p"][1].get<float>());
            if (s.dragging && s.vertex == vid && s.piece == b.id)
                sp = ImVec2(sp.x + mouse.x - s.dragStartMouse.x, sp.y + mouse.y - s.dragStartMouse.y);
            const bool hv = hoverV == vid && hoverVP == b.id, sv = s.vertex == vid && s.piece == b.id;
            dl->AddCircleFilled(sp, hv || sv ? 5.0f : 3.5f, sv ? IM_COL32(72, 169, 230, 255) : hv ? IM_COL32(255, 255, 255, 255) : IM_COL32(180, 186, 196, 255));
        }
        const ImVec2 lp = toScreen(b, b.minx, b.maxy);
        dl->AddText(ImVec2(lp.x, lp.y - 14.0f), IM_COL32(200, 206, 216, 255), (*pc).value("name", std::string()).c_str());
    }
    // seams: dashed connectors between sewn edge midpoints
    for (const auto& sm : pat["seams"]) {
        const auto a = edgeMid.find({sm["a"]["piece"].get<uint64_t>(), sm["a"]["edge"].get<uint64_t>()});
        const auto b = edgeMid.find({sm["b"]["piece"].get<uint64_t>(), sm["b"]["edge"].get<uint64_t>()});
        if (a == edgeMid.end() || b == edgeMid.end()) continue;
        const ImVec2 p0 = a->second, p1 = b->second;
        for (int k = 0; k < 12; k += 2)
            dl->AddLine(ImVec2(p0.x + (p1.x - p0.x) * k / 12.0f, p0.y + (p1.y - p0.y) * k / 12.0f),
                        ImVec2(p0.x + (p1.x - p0.x) * (k + 1) / 12.0f, p0.y + (p1.y - p0.y) * (k + 1) / 12.0f), IM_COL32(120, 200, 140, 160), 1.0f);
    }
    // interaction: click a vertex (drag to move it), click an edge (A then B for sewing)
    if (hovered && ImGui::IsMouseClicked(0)) {
        if (hoverV) {
            s.piece = hoverVP; s.vertex = hoverV; s.dragging = true; s.dragStartMouse = mouse;
            for (const auto& x : pat["pieces"])
                if (x["id"].get<uint64_t>() == hoverVP)
                    for (const auto& vx : x["vertices"])
                        if (vx["id"].get<uint64_t>() == hoverV) { s.dragStartP[0] = vx["p"][0]; s.dragStartP[1] = vx["p"][1]; }
        } else if (hoverE.piece) {
            s.piece = hoverE.piece; s.vertex = 0;
            if (!s.edgeA.piece || (s.edgeB.piece && !ImGui::GetIO().KeyShift)) { s.edgeA = hoverE; s.edgeB = {}; }
            else if (!(s.edgeA.piece == hoverE.piece && s.edgeA.edge == hoverE.edge)) s.edgeB = hoverE;
        } else {
            s.vertex = 0; s.edgeA = s.edgeB = {};
        }
    }
    if (s.dragging && ImGui::IsMouseReleased(0)) {
        s.dragging = false;
        const float dx = (mouse.x - s.dragStartMouse.x) / scale, dy = -(mouse.y - s.dragStartMouse.y) / scale;
        if (std::abs(dx) + std::abs(dy) > 0.002f)
            gcmd({{"op", "move_vertex"}, {"piece", s.piece}, {"vertex", s.vertex}, {"to", {s.dragStartP[0] + dx, s.dragStartP[1] + dy}}});
    }
    if (hovered && ImGui::GetIO().MouseWheel != 0.0f) s.zoom = std::clamp(s.zoom * (ImGui::GetIO().MouseWheel > 0 ? 1.1f : 0.9f), 0.3f, 4.0f);
    ImGui::TextColored(kColTextMuted, "Drag vertices. Click an edge, then another, to sew them. Green: sewn, amber: band.");
    // actions
    if (s.edgeA.piece && s.edgeB.piece) {
        if (ImGui::Button("Sew selected edges"))
            gcmd({{"op", "add_seam"}, {"a", {{"piece", s.edgeA.piece}, {"edge", s.edgeA.edge}}}, {"b", {{"piece", s.edgeB.piece}, {"edge", s.edgeB.edge}}}});
        ImGui::SameLine();
    }
    if (s.edgeA.piece) {
        uint64_t seam = 0;
        bool band = false;
        for (const auto& pc : pat["pieces"])
            if (pc["id"].get<uint64_t>() == s.edgeA.piece)
                for (const auto& ed : pc["edges"])
                    if (ed["id"].get<uint64_t>() == s.edgeA.edge) { seam = ed.value("sewnBySeam", 0ull); band = ed.value("band", false); }
        if (seam && ImGui::Button("Unsew edge")) gcmd({{"op", "remove_seam"}, {"seam", seam}});
        if (seam) ImGui::SameLine();
        if (ImGui::Button(band ? "Unset band" : "Make band")) gcmd({{"op", "set_band_edge"}, {"piece", s.edgeA.piece}, {"edge", s.edgeA.edge}, {"band", !band}});
        ImGui::SameLine();
        if (!seam && ImGui::Button("Split edge")) gcmd({{"op", "insert_vertex"}, {"piece", s.edgeA.piece}, {"edge", s.edgeA.edge}, {"t", 0.5}});
    }
    if (s.vertex) {
        if (ImGui::Button("Remove vertex")) { gcmd({{"op", "remove_vertex"}, {"piece", s.piece}, {"vertex", s.vertex}}); s.vertex = 0; }
        ImGui::SameLine();
    }
    if (s.piece) {
        if (ImGui::Button("Mirror copy")) gcmd({{"op", "duplicate_piece"}, {"piece", s.piece}, {"mirror", true}, {"offset", {0.0, 0.0}}});
        ImGui::SameLine();
        if (ImGui::Button("Delete piece")) { gcmd({{"op", "delete_piece"}, {"piece", s.piece}}); s.piece = 0; s.edgeA = s.edgeB = {}; }
    }
    if (ImGui::Button("Add rectangle piece")) gcmd({{"op", "add_piece"}, {"name", "Panel " + std::to_string(pat["pieces"].size() + 1)}, {"width", 0.40}, {"height", 0.50}});
    if (!pat["issues"].empty()) {
        for (const auto& is : pat["issues"])
            ImGui::TextColored(is.value("severity", std::string()) == "error" ? kColError : kColWarn, "%s", is.value("message", std::string()).c_str());
    }
    (void)ctx;
}

// ---- fabric library ----
static void drawFabrics(GarmentEngine& e, CharacterCreatorContext& ctx) {
    StudioState& s = st();
    std::vector<std::string> presetIds;
    for (const auto& p : s.lib["fabric_presets"]) presetIds.push_back(p.value("id", std::string()));
    for (const auto& f : s.outfit["fabrics"]) {
        const std::string fid = f.value("id", std::string());
        ImGui::PushID(fid.c_str());
        ImVec4 c = fabricColour(s.outfit["fabrics"], fid);
        float col[3] = {c.x, c.y, c.z};
        ui20::colorProperty("Fabric colour", col);
        if (ImGui::IsItemDeactivatedAfterEdit()) run(e, {{"op", "update_fabric_visual"}, {"fabric", fid}, {"color", {col[0], col[1], col[2]}}});
        ImGui::SameLine();
        ImGui::TextUnformatted(f.value("name", std::string()).c_str());
        ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.55f);
        const std::string preset = (f.contains("physical") && f["physical"].is_object() && f["physical"].contains("presetId") && f["physical"]["presetId"].is_string())
                                         ? f["physical"]["presetId"].get<std::string>()
                                         : std::string();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        if (ImGui::BeginCombo("##phys", preset.c_str())) {
            for (const auto& pid : presetIds)
                if (ImGui::Selectable(pid.c_str(), pid == preset)) run(e, {{"op", "update_fabric_physical"}, {"fabric", fid}, {"physicalPreset", pid}});
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
    ImGui::InputText("##newfab", s.newFabricName, sizeof s.newFabricName);
    ImGui::SameLine();
    s.newFabricPreset = std::clamp(s.newFabricPreset, 0, std::max(0, int(presetIds.size()) - 1));
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    if (!presetIds.empty() && ImGui::BeginCombo("##newfabpreset", presetIds[size_t(s.newFabricPreset)].c_str())) {
        for (size_t i = 0; i < presetIds.size(); ++i)
            if (ImGui::Selectable(presetIds[i].c_str(), int(i) == s.newFabricPreset)) s.newFabricPreset = int(i);
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("New fabric") && !presetIds.empty())
        run(e, {{"op", "create_fabric"}, {"name", std::string(s.newFabricName)}, {"physicalPreset", presetIds[size_t(s.newFabricPreset)]}});
    ImGui::TextColored(kColTextMuted, "Physical presets are ESTIMATED (not laboratory calibrated).");
    (void)ctx;
}

// ---- fit report ----
static void drawReport(GarmentEngine& e, CharacterCreatorContext& ctx) {
    if (ctx.body) {
        ImGui::Checkbox("Show fit map (stretch)", &ctx.body->showStrainMap);
        if (ctx.body->showStrainMap) {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x * 0.6f;
            const ImU32 cols[4] = {IM_COL32(26, 64, 230, 255), IM_COL32(38, 204, 77, 255), IM_COL32(242, 217, 38, 255), IM_COL32(230, 26, 26, 255)};
            for (int k = 0; k < 3; ++k)
                dl->AddRectFilledMultiColor(ImVec2(p.x + w * k / 3.0f, p.y), ImVec2(p.x + w * (k + 1) / 3.0f, p.y + 8.0f), cols[k], cols[k + 1], cols[k + 1], cols[k]);
            ImGui::Dummy(ImVec2(w, 9.0f));
            ImGui::TextColored(kColTextMuted, "0 %%      5 %%      10 %%      20 %%+ stretch");
        }
    }
    const nlohmann::json r = e.lastReport();
    if (!r.contains("garments")) { ImGui::TextColored(kColTextMuted, "No fit yet."); return; }
    if (r.contains("fit")) {
        const auto& f = r["fit"];
        ImGui::TextColored(kColTextMuted, "%s fit: %d steps, seam gap max %.2f mm, stretch p95 %.1f%%, %d/%d inside body",
                           r.value("quality", std::string()).c_str(), f.value("steps", 0), f.value("seam_gap_max_mm", 0.0f),
                           100.0f * f.value("stretch_p95", 0.0f), f.value("penetrating", 0), f.value("particles", 0));
        if (r.contains("ms") && r["ms"].is_object()) {
            const auto& ms = r["ms"];
            const double tot = (ms.contains("total") && ms["total"].is_number()) ? ms["total"].get<double>() : 0.0;
            const double fit = (ms.contains("fit") && ms["fit"].is_number()) ? ms["fit"].get<double>() : 0.0;
            const double stl = (ms.contains("settle") && ms["settle"].is_number()) ? ms["settle"].get<double>() : 0.0;
            ImGui::TextColored(kColTextMuted, "%.1f s total (fit %.1f s, settle %.1f s)", tot / 1000.0, fit / 1000.0, stl / 1000.0);
        }
    }
    for (const auto& g : r["garments"]) {
        const auto& m = g["metrics"];
        const float sp = m.value("stretch_p95", 0.0f);
        ImGui::TextColored(sp > 0.10f ? kColWarn : kColTextMuted, "%s: stretch p95 %.1f%%, seam gap %.2f mm, %zu particles",
                           g.value("name", std::string()).c_str(), 100.0f * sp, m.value("seam_gap_max_mm", 0.0f), m.value("particles", size_t(0)));
    }
    (void)ctx;
}

}  // namespace garment19

static void drawGarmentStudio(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, bool& anyCommit) {
    using namespace garment19;
    GarmentEngine& e = *ctx.garments;
    refresh(e);
    StudioState& s = st();
    studioSectionHeader("Garment Engine (clo3d)", ctx.fontBold);
    if (ui20::iconLabelButton(fbicon::kLayoutDashboard, "2D Pattern Window##Open 2D Pattern Window", nullptr,
                              "CLO-style pattern window: pieces on the avatar silhouette, sewing, notches, internal lines, fabrics",
                              pattern20W().open, ImVec2(ImGui::GetContentRegionAvail().x * 0.62f, 0.0f)))
        pattern20W().open = !pattern20W().open;
    ImGui::SameLine(0.0f, 4.0f);
    if (ui20::badgePill("gScratchPat", fbicon::kFilePlus, "Blank Pattern",
                        "Create a new garment pattern from scratch on the body and open the 2D Pattern Window", false)) {
        run(e, {{"op", "add_garment"}, {"style", "pattern"}, {"template", "blank"}});
        pattern20W().open = true;
    }
    ImGui::PushStyleColor(ImGuiCol_Text, kColTextMuted);
    ImGui::TextWrapped("Garments are 2D patterns sewn and simulated on this character's body (clo3d XPBD solver).");
    ImGui::PopStyleColor();
    drawFitBar(e, ctx);
    if (!s.msg.empty()) ImGui::TextColored(s.msgErr ? kColError : kColTextMuted, "%s", s.msg.c_str());
    studioSectionHeader("Outfit", ctx.fontBold);
    drawOutfit(e, ctx);
    studioSectionHeader("Add Garment", ctx.fontBold);
    drawAdd(e, ctx);
    if (!s.sel.empty() && s.view.is_object() && s.view.value("ok", false)) {
        studioSectionHeader(("Garment: " + s.view.value("name", std::string())).c_str(), ctx.fontBold);
        drawSelected(e, ctx);
        if (s.view.value("control", std::string()) == "editable_pattern") {
            studioSectionHeader("2D Pattern", ctx.fontBold);
            drawPattern(e, ctx);
        }
    }
    studioSectionHeader("Fabrics", ctx.fontBold);
    drawFabrics(e, ctx);
    studioSectionHeader("Cloth Physics", ctx.fontBold);
    drawPhysics(e);
    studioSectionHeader("Fit Report", ctx.fontBold);
    drawReport(e, ctx);
    (void)ui;
    (void)anyCommit;
}
