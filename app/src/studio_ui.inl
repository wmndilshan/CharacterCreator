// Phase 15 studio UI: workspaces, wardrobe, scene hierarchy, render settings, rig overlay with joint manipulation and the
// animation dock (dope sheet + curve editor). Included by CharacterCreatorUI.cpp (shares its widgets and palette). Every
// control here writes real character state (BodySystem, ExpressionParams, Timeline, lights) - nothing is decorative.

static const char* kWorkspaceNames[kWorkspaceCount] = {"Character", "Face", "Body", "Hair", "Wardrobe",
                                                       "Materials", "Rigging", "Animation", "Rendering", "Scene"};

// ---- per-workspace panel layout ----
static nlohmann::json& layoutDoc() { static nlohmann::json j = nlohmann::json::object(); return j; }
static void saveLayout(CharacterCreatorUIState& ui) {
    nlohmann::json& j = layoutDoc();
    j[std::to_string(ui.workspace)] = {{"left", ui.leftWUser}, {"right", ui.rightWUser}, {"anim", ui.animHUser},
                                       {"showLeft", ui.showLeftDock}, {"showRight", ui.showRightDock},
                                       {"ai", ui.aiWUser}, {"showAI", ui.showAIPanel}, {"editor", ui.animEditor}};
    if (!ui.layoutPath.empty()) {
        std::error_code ec;
        fs::create_directories(fs::path(ui.layoutPath).parent_path(), ec);
        std::ofstream(ui.layoutPath) << j.dump(1);
    }
}
static void loadLayout(CharacterCreatorUIState& ui, int workspace) {
    nlohmann::json& j = layoutDoc();
    if (!ui.layoutLoaded) {
        ui.layoutLoaded = true;
        std::ifstream f(ui.layoutPath);
        if (f) { nlohmann::json r = nlohmann::json::parse(f, nullptr, false); if (r.is_object()) j = r; }
    }
    const std::string k = std::to_string(workspace);
    if (!j.contains(k)) { ui.leftWUser = ui.rightWUser = ui.animHUser = -1.0f; return; }
    ui.leftWUser = j[k].value("left", -1.0f);
    ui.rightWUser = j[k].value("right", -1.0f);
    ui.animHUser = j[k].value("anim", -1.0f);
    ui.showLeftDock = j[k].value("showLeft", true);
    ui.showRightDock = j[k].value("showRight", true);
    ui.aiWUser = j[k].value("ai", -1.0f);
    ui.showAIPanel = j[k].value("showAI", ui.showAIPanel);
    ui.animEditor = j[k].value("editor", ui.animEditor);
}

// draggable edges of the left/right docks and the animation dock (sizes persist per workspace)
static void drawPanelSplitters(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    const float W = float(std::max(320, ctx.fbWidth)), H = float(std::max(240, ctx.fbHeight));
    struct Sp { const char* id; ImVec2 pos, size; int kind; };
    std::vector<Sp> sps;
    // each handle lies just OUTSIDE its panel (in the viewport gutter): a handle straddling the edge was half covered by the
    // panel window, so grabbing the exact edge of the right panel or the dock hit the panel instead (Phase 16 GUI test)
    if (leftDockVisible(ui, ctx.fbWidth)) sps.push_back({"##splitL", ImVec2(vm.leftW, vm.topH), ImVec2(6.0f, vm.panelH), 0});
    if (ui.showRightDock) sps.push_back({"##splitR", ImVec2(W - vm.aiW - vm.rightW - 6.0f, vm.topH), ImVec2(6.0f, vm.panelH), 1});
    if (ui.showAIPanel) sps.push_back({"##splitAI", ImVec2(W - vm.aiW, vm.topH), ImVec2(6.0f, vm.panelH), 3});
    if (ui.showAnimDock) sps.push_back({"##splitB", ImVec2(0.0f, H - vm.totalBotH - 6.0f), ImVec2(W, 6.0f), 2});
    static float dragStartMouse[4] = {0, 0, 0, 0}, dragStartSize[4] = {0, 0, 0, 0};
    for (const Sp& s : sps) {
        ImGui::SetNextWindowPos(s.pos, ImGuiCond_Always);
        ImGui::SetNextWindowSize(s.size, ImGuiCond_Always);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
        ImGui::SetNextWindowBgAlpha(0.0f);
        if (ImGui::Begin(s.id, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                            ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus)) {
            ImGui::InvisibleButton(s.id, s.size);
            uiProbeNote(s.kind == 0 ? "Left panel edge" : s.kind == 1 ? "Right panel edge" : s.kind == 3 ? "AI panel edge" : "Animation dock edge");
            const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
            if (hot) ImGui::SetMouseCursor(s.kind == 2 ? ImGuiMouseCursor_ResizeNS : ImGuiMouseCursor_ResizeEW);
            if (hot) ImGui::GetWindowDrawList()->AddRectFilled(s.pos, ImVec2(s.pos.x + s.size.x, s.pos.y + s.size.y), IM_COL32(70, 170, 230, 120));
            // size = size at press + pointer travel since the press (summing per-frame deltas drifted when the pointer jumped)
            const ImVec2 m = ImGui::GetIO().MousePos;
            if (ImGui::IsItemActivated()) {
                dragStartMouse[s.kind] = s.kind == 2 ? m.y : m.x;
                dragStartSize[s.kind] = s.kind == 0 ? vm.leftW : s.kind == 1 ? vm.rightW : s.kind == 3 ? vm.aiW : vm.botBarH;
            }
            if (ImGui::IsItemActive()) {
                const float travel = (s.kind == 2 ? m.y : m.x) - dragStartMouse[s.kind];
                if (s.kind == 0) ui.leftWUser = dragStartSize[0] + travel;
                if (s.kind == 1) ui.rightWUser = dragStartSize[1] - travel;
                if (s.kind == 2) ui.animHUser = dragStartSize[2] - travel;
                if (s.kind == 3) ui.aiWUser = dragStartSize[3] - travel;
            }
            if (ImGui::IsItemDeactivated()) saveLayout(ui);
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
    }
}

static void applyWorkspace(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, int ws) {
    ui.workspace = ws;
    loadLayout(ui, ws);
    ui.showAnimDock = (ws == 7);
    ui.showSkeleton = (ws == 6 || ws == 7);
    ui.showRightDock = true;
    const bool bodyOk = ctx.body && ctx.body->ready();
    auto bodyOn = [&]() { if (bodyOk && !ctx.body->enabled) { ctx.body->enabled = true; } };
    switch (ws) {
        case 0: ui.rightTab = 1; ui.morphTreeNode = 9; ui.leftTab = 0; if (bodyOk && ctx.body->enabled && act.setBodyCamera) act.setBodyCamera(4); break;
        case 1: ui.rightTab = 1; ui.morphTreeNode = 0; ui.leftTab = 0; if (act.setBodyCamera) act.setBodyCamera(3); else setStudioCameraView(ctx, 0); break;
        case 2: ui.rightTab = 6; bodyOn(); if (act.setBodyCamera) act.setBodyCamera(0); break;
        case 3: ui.rightTab = 4; ui.leftTab = 1; if (act.setBodyCamera) act.setBodyCamera(3); break;
        case 4: ui.rightTab = 9; bodyOn(); if (act.setBodyCamera) act.setBodyCamera(4); break;
        case 5: ui.rightTab = 2; ui.leftTab = 3; break;
        case 6: ui.rightTab = 7; bodyOn(); if (act.setBodyCamera) act.setBodyCamera(0); break;
        case 7: ui.rightTab = 7; bodyOn(); if (act.setBodyCamera) act.setBodyCamera(4); break;
        case 8: ui.rightTab = 10; break;
        case 9: ui.rightTab = 8; break;
        default: break;
    }
}

static void drawWorkspaceStrip(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui,
                               const ViewportMetrics& vm) {
    const float W = float(std::max(320, ctx.fbWidth));
    ImGui::SetNextWindowPos(ImVec2(0.0f, vm.menuH), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(W, vm.topH - vm.menuH), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 3.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, kColBaseBg);
    if (ImGui::Begin("##FBWorkspaces", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                                    ImGuiWindowFlags_NoScrollWithMouse)) {
        ScopedFont sf(ctx.fontSemibold);
        const float h = vm.topH - vm.menuH - 6.0f;
        // icon + name workspace tabs (names stay visible: they are the primary navigation)
        static const char* kWsIcon[kWorkspaceCount] = {fbicon::kUser, fbicon::kScanFace, fbicon::kPersonStanding, fbicon::kWind,
                                                       fbicon::kShirt, fbicon::kPalette, fbicon::kBone, fbicon::kFilm,
                                                       fbicon::kAperture, fbicon::kListTree};
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 0.0f));
        for (int i = 0; i < kWorkspaceCount; ++i) {
            if (i) ImGui::SameLine();
            const bool on = ui.workspace == i;
            char lbl[96];
            std::snprintf(lbl, sizeof(lbl), "%s %s##%s", kWsIcon[i], kWorkspaceNames[i], kWorkspaceNames[i]);
            ImGui::PushStyleColor(ImGuiCol_Button, on ? kColAccentSoft : ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, on ? kColAccentSoft : kColSurfaceHi);
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Text, on ? kColTextPrimary : kColTextMuted);
            const float w = ImGui::CalcTextSize(lbl, nullptr, true).x + 18.0f;
            ImVec2 p0 = ImGui::GetCursorScreenPos();
            if (ImGui::Button(lbl, ImVec2(w, h))) applyWorkspace(ctx, act, ui, i);
            uiProbeSetSelected(on);
            if (on) ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(p0.x + 4.0f, p0.y + h - 2.0f), ImVec2(p0.x + w - 4.0f, p0.y + h), kU32Accent, 1.0f);
            ImGui::PopStyleColor(4);
            char sc[16];
            std::snprintf(sc, sizeof(sc), "Ctrl+%d", (i + 1) % 10);
            ui20::tip(kWorkspaceNames[i], sc, "Workspace: arranges the panels, inspector tab and camera for this task");
        }
        ImGui::PopStyleVar();
        // status at the right: character + body + clip (+ performance mode). It only draws where it fits after the workspace
        // buttons: long form, else short form, else nothing (at 150 % UI scale it used to overprint the last tabs, Phase 16).
        const float stripEnd = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x;
        const char* perf = ui.adaptivePerf ? "  |  PERFORMANCE MODE (85% res, no MSAA)" : "";
        char st[220], stShort[120];
        std::snprintf(st, sizeof(st), "%s%s%s%s", (ctx.studio && ctx.studio->subject()) ? ctx.studio->subject()->label.c_str() : "Custom head",
                      (ctx.body && ctx.body->enabled) ? "  |  full body" : "  |  head only",
                      (ctx.timeline && ctx.timeline->hasAnimation()) ? "  |  animated" : "", perf);
        std::snprintf(stShort, sizeof(stShort), "%s%s", (ctx.body && ctx.body->enabled) ? "full body" : "head only",
                      ui.adaptivePerf ? "  |  PERF MODE" : "");
        const float room = W - stripEnd - 28.0f;
        const char* text = ImGui::CalcTextSize(st).x <= room ? st : ImGui::CalcTextSize(stShort).x <= room ? stShort : nullptr;
        if (text) {
            ImGui::SameLine(W - ImGui::CalcTextSize(text).x - 16.0f);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(ui.adaptivePerf ? kColAccent : kColTextMuted, "%s", text);
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    // Ctrl+1..0 switch workspaces
    ImGuiIO& io = ImGui::GetIO();
    if (io.KeyCtrl && !io.WantTextInput) {
        for (int i = 0; i < 9; ++i)
            if (ImGui::IsKeyPressed(ImGuiKey(int(ImGuiKey_1) + i), false)) applyWorkspace(ctx, act, ui, i);
        if (ImGui::IsKeyPressed(ImGuiKey_0, false)) applyWorkspace(ctx, act, ui, 9);
    }
}

static const char* garmentLabel(const std::string& n) {
    static const std::map<std::string, std::string> k = {
        {"tee", "Set-in sleeve T-shirt"}, {"blouse", "Blouse"}, {"jeans", "Jeans"}, {"denim_shorts", "Denim shorts"},
        {"boxer_shorts", "Boxer shorts"}, {"briefs", "Briefs"}, {"circle_skirt", "Half-circle skirt"},
        {"school_uniform", "School uniform (frock)"}, {"necklace", "Necklace"}, {"belt", "Leather belt"}, {"shoes", "Shoes"},
        {"glasses", "Glasses"}, {"earrings", "Hoop earrings"}};
    auto it = k.find(n);
    return it != k.end() ? it->second.c_str() : n.c_str();
}

static void drawGarmentMaterial(BodyGarment& g, BodySystem& body, CharacterCreatorContext& ctx, bool& anyCommit) {
    ImGui::PushID(g.name.c_str());
    ui20::colorProperty("Colour", &g.color.x);
    if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
    studioSlider("Roughness", &g.roughness, 0.25f, 1.0f, 0.85f, "%.2f", nullptr, ctx.fontMono);
    studioSlider("Fibre sheen", &g.sheen, 0.0f, 1.0f, 0.35f, "%.2f", nullptr, ctx.fontMono);
    if (!g.procedural) {
        studioSlider("Weave contrast", &g.weaveStrength, 0.0f, 1.0f, 0.35f, "%.2f", nullptr, ctx.fontMono);
        static const char* kWv[4] = {"None", "Knit", "Twill", "Plain"};
        ImGui::SetNextItemWidth(140.0f);
        ImGui::Combo("Weave", &g.weave, kWv, 4);
        static const char* kPat[4] = {"Solid", "Stripes", "Check", "Heather"};
        ImGui::SetNextItemWidth(140.0f);
        if (ImGui::Combo("Fabric pattern", &g.clothPattern, kPat, 4)) anyCommit = true;
        if (g.clothPattern > 0) {
            ui20::colorProperty("Pattern colour", &g.patternColor.x);
            if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
            studioSlider("Pattern scale (cm)", &g.patternScaleCm, 0.5f, 12.0f, 2.5f, "%.1f", nullptr, ctx.fontMono);
        }
        studioSlider("Fold cavity shading", &g.foldShading, 0.0f, 1.5f, 0.85f, "%.2f", nullptr, ctx.fontMono);
        bool dyn = g.dynamic;
        if (ImGui::Checkbox("Live XPBD physics##g_dyn", &dyn)) {
            g.dynamic = dyn;
            if (!dyn) { g.simPos = g.target; g.simPrev = g.target; }
            body.markGarmentsDirty();
            anyCommit = true;
        }
        if (g.dynamic) {
            float stretch = g.stretchStiffness;
            if (studioSlider("Stretch stiffness", &stretch, 100.0f, 3000.0f, 1500.0f, "%.0f", nullptr, ctx.fontMono)) g.stretchStiffness = stretch;
            float bend1e5 = g.bendingStiffness * 1e5f;
            if (studioSlider("Bending (1e-5)", &bend1e5, 0.05f, 15.0f, 0.4f, "%.2f", nullptr, ctx.fontMono)) g.bendingStiffness = bend1e5 * 1e-5f;
            studioSlider("Surface friction", &g.friction, 0.0f, 1.0f, 0.3f, "%.2f", nullptr, ctx.fontMono);
        }
    }
    if (ImGui::Button("Reset colour")) { g.color = g.presetColor; anyCommit = true; }
    ImGui::PopID();
}

static void drawWardrobeTab(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, const char* flt,
                            bool& anyCommit) {
    BodySystem& body = *ctx.body;
    auto& gs = body.garments();
    if (flt && *flt) {   // while searching, only matching garments, accessories and cloth sliders (no prose, no tabs)
        studioSectionHeader("Wardrobe", ctx.fontBold);
        for (BodyGarment& g : gs) {
            if (!searchShows(garmentLabel(g.name), flt)) continue;
            bool v = g.visible;
            if (ImGui::Checkbox(garmentLabel(g.name), &v)) { g.visible = v; if (!body.enabled) body.enabled = true; body.markGarmentsDirty(); anyCommit = true; }
        }
        for (auto& a : body.headAccessories())
            if (searchShows(garmentLabel(a.name), flt)) ImGui::Checkbox(garmentLabel(a.name), &a.visible);
        studioSectionHeader("Live XPBD Cloth", ctx.fontBold);
        studioSlider("Wind speed (m/s)", &body.windStrength, 0.0f, 12.0f, 0.0f, "%.1f", flt, ctx.fontMono);
        studioSlider("Wind angle (deg)", &body.windAzimuthDeg, -180.0f, 180.0f, 25.0f, "%.0f", flt, ctx.fontMono);
        studioSlider("Damping", &body.clothDamping, 0.0f, 0.2f, 0.02f, "%.3f", flt, ctx.fontMono);
        studioSlider("Swing in motion", &body.clothSwing, 0.0f, 1.0f, 0.35f, "%.2f", flt, ctx.fontMono);
        studioSlider("Stiffness", &body.clothStiffnessScale, 0.2f, 3.0f, 1.0f, "%.2f", flt, ctx.fontMono);
        studioSlider("Bending", &body.clothBendingScale, 0.1f, 4.0f, 1.0f, "%.2f", flt, ctx.fontMono);
        return;
    }

    studioSectionHeader("Ready-to-Wear Outfits (XPBD)", ctx.fontBold);
    if (ctx.garments) {
        const auto& gsj = garment19::st().outfit.contains("garments") ? garment19::st().outfit["garments"] : nlohmann::json::array();
        auto hasKindOn = [&](const char* k) {
            for (const auto& g : gsj)
                if (g.value("visible", true) && g.value("garmentKind", std::string()) == k) return true;
            return false;
        };
        const float bw = std::floor((ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f);
        const float bh = 30.0f;
        struct EngineOutfitCard { const char* label; const char* key; std::vector<std::string> styles; };
        const EngineOutfitCard kOutfits[6] = {
            {"Blouse + Skirt", "blouse", {"revised_skirt", "blouse"}},
            {"Tee + Jeans", "jeans", {"jeans", "fitted_tee"}},
            {"School Uniform", "school_uniform", {"school_uniform"}},
            {"Saree (Nivi)", "saree_nivi", {"saree_nivi"}},
            {"Saree (Kandyan)", "saree_kandyan", {"saree_kandyan"}},
            {"Tee + Shorts", "shorts", {"shorts", "fitted_tee"}}
        };
        for (int oi = 0; oi < 6; ++oi) {
            if (oi % 2 == 1) ImGui::SameLine(0.0f, 8.0f);
            const bool active = hasKindOn(kOutfits[oi].key);
            if (studioTabBtn(kOutfits[oi].label, active, ImVec2(bw, bh), ctx.fontSemibold)) {
                garment19::swapOutfit(*ctx.garments, ctx.body, kOutfits[oi].styles);
                anyCommit = true;
            }
        }
    } else {
        auto hasGarmentOn = [&](const char* pat) {
            for (const auto& g : gs) if (g.visible && g.name.find(pat) != std::string::npos) return true;
            return false;
        };
        const float bw = std::floor((ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f);
        const float bh = 30.0f;
        struct OutfitCard { const char* label; int preset; const char* key; };
        static const OutfitCard kOutfits[4] = {
            {"Blouse + Skirt", 1, "Pleated"},
            {"Tee + Jeans", 2, "Jeans"},
            {"School Uniform", 3, "School"},
            {"Tee + Shorts", 4, "Shorts"}
        };
        for (int oi = 0; oi < 4; ++oi) {
            if (oi % 2 == 1) ImGui::SameLine(0.0f, 8.0f);
            const bool active = hasGarmentOn(kOutfits[oi].key);
            if (studioTabBtn(kOutfits[oi].label, active, ImVec2(bw, bh), ctx.fontSemibold)) {
                body.applyOutfitPreset(kOutfits[oi].preset);
                anyCommit = true;
            }
        }
    }

    if (ctx.garments) {
        drawGarmentStudio(ctx, ui, anyCommit);
        if (ImGui::CollapsingHeader("Ready-to-Wear Pieces & Materials")) {
            body.ensureReadyGarmentsLoaded(false);
            for (size_t i = 0; i < gs.size(); ++i) {
                BodyGarment& g = gs[i];
                if (g.procedural) continue;
                ImGui::PushID(int(7150 + i));
                bool v = g.visible;
                std::string lbl = std::string(garmentLabel(g.name)) + (!g.engineInstance.empty() ? " [Engine]" : "");
                if (ImGui::Checkbox(lbl.c_str(), &v)) {
                    g.visible = v;
                    if (v && body.look.apparel == 0) body.look.apparel = 3;
                    if (!body.enabled) body.enabled = true;
                    if (v) ui.selGarment = int(i);
                    body.markGarmentsDirty();
                    anyCommit = true;
                }
                ImGui::SameLine(ImGui::GetContentRegionAvail().x - 58.0f);
                ImGui::ColorButton("##sw", ImVec4(g.color.r, g.color.g, g.color.b, 1.0f), ImGuiColorEditFlags_NoTooltip, ImVec2(14, 14));
                ImGui::SameLine();
                if (ImGui::SmallButton(ui.selGarment == int(i) ? "Editing" : "Edit")) ui.selGarment = int(i);
                ImGui::PopID();
            }
        }
    } else {
        studioSectionHeader("Garments (CLO3D Atelier)", ctx.fontBold);
        ImGui::PushStyleColor(ImGuiCol_Text, kColTextMuted);
        ImGui::TextWrapped("Pattern-built, sewn and simulated in clo3d XPBD with full-body collision and fabric response.");
        ImGui::PopStyleColor();
        static const char* kCats[4] = {"All", "Tops", "Bottoms", "Underwear"};
        for (int c = 0; c < 4; ++c) {
            if (c) ImGui::SameLine(0.0f, 3.0f);
            const float cw = std::max(64.0f, ImGui::CalcTextSize(kCats[c]).x + 14.0f), ch = ImGui::GetFrameHeight();   // scales with the UI font
            if (studioTabBtn(kCats[c], ui.wardrobeCat == c, ImVec2(cw, ch))) ui.wardrobeCat = c;
        }
        for (size_t i = 0; i < gs.size(); ++i) {
            BodyGarment& g = gs[i];
            if (g.procedural) continue;
            if (ui.wardrobeCat == 1 && g.layer != 2) continue;
            if (ui.wardrobeCat == 2 && g.layer != 1) continue;
            if (ui.wardrobeCat == 3 && g.layer != 0) continue;
            if (flt && *flt && !containsCI(garmentLabel(g.name), flt)) continue;
            ImGui::PushID(int(7100 + i));
            bool v = g.visible;
            if (ImGui::Checkbox(garmentLabel(g.name), &v)) {   // labelled: addressable by tests and readable by screen readers
                g.visible = v;
                if (v && body.look.apparel == 0) body.look.apparel = 3;
                if (!body.enabled) body.enabled = true;
                if (v) ui.selGarment = int(i);
                body.markGarmentsDirty();
                anyCommit = true;
            }
            ImGui::SameLine(ImGui::GetContentRegionAvail().x - 58.0f);
            ImGui::ColorButton("##sw", ImVec4(g.color.r, g.color.g, g.color.b, 1.0f), ImGuiColorEditFlags_NoTooltip, ImVec2(14, 14));
            ImGui::SameLine();
            if (ImGui::SmallButton(ui.selGarment == int(i) ? "Editing" : "Edit")) ui.selGarment = int(i);
            ImGui::PopID();
        }
    }
    studioSectionHeader("Footwear & Socks", ctx.fontBold);
    {
        auto& we = body.wearables();
        auto& fdef = we.mutableFootwearDef();
        int curKind = static_cast<int>(fdef.kind);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        if (ImGui::BeginCombo("##FootwearKind", clo3d::footwearKindName(fdef.kind))) {
            for (int k = 0; k < clo3d::kFootwearKindCount; ++k) {
                const auto fk = static_cast<clo3d::FootwearKind>(k);
                const bool sel = (k == curKind);
                if (ImGui::Selectable(clo3d::footwearKindName(fk), sel)) {
                    we.setFootwear(fk, fdef.sock);
                    if (!body.enabled) body.enabled = true;
                    body.markPoseDirty();
                    anyCommit = true;
                }
                if (sel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        const bool sockOk = clo3d::footwearAllowsSocks(fdef.kind);
        ImGui::BeginDisabled(!sockOk);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
        if (ImGui::BeginCombo("##SockStyle", clo3d::sockStyleName(fdef.sock))) {
            for (int s = 0; s < clo3d::kSockStyleCount; ++s) {
                const auto ss = static_cast<clo3d::SockStyle>(s);
                const bool sel = (s == static_cast<int>(fdef.sock));
                if (ImGui::Selectable(clo3d::sockStyleName(ss), sel)) {
                    we.setFootwear(fdef.kind, ss);
                    if (!body.enabled) body.enabled = true;
                    body.markPoseDirty();
                    anyCommit = true;
                }
                if (sel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::Checkbox("L##fwL", &we.showLeftFootwear());
        ImGui::SameLine();
        ImGui::Checkbox("R##fwR", &we.showRightFootwear());
        if (we.hasFootwear()) {
            auto& upSlot = fdef.slot(clo3d::FootwearRegion::Upper);
            auto upMat = upSlot.resolve();
            float upCol[3] = {upMat.color.x, upMat.color.y, upMat.color.z};
            if (ui20::colorProperty("Upper Colour##fw", upCol)) {
                upSlot.overrideColor = true;
                upSlot.color = clo3d::Vec3(upCol[0], upCol[1], upCol[2]);
                fdef.slot(clo3d::FootwearRegion::HeelCounter).overrideColor = true;
                fdef.slot(clo3d::FootwearRegion::HeelCounter).color = upSlot.color;
                fdef.slot(clo3d::FootwearRegion::Strap).overrideColor = true;
                fdef.slot(clo3d::FootwearRegion::Strap).color = upSlot.color;
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
            auto& soleSlot = fdef.slot(clo3d::FootwearRegion::Outsole);
            auto soleMat = soleSlot.resolve();
            float soleCol[3] = {soleMat.color.x, soleMat.color.y, soleMat.color.z};
            if (ui20::colorProperty("Sole Colour##fw", soleCol)) {
                soleSlot.overrideColor = true;
                soleSlot.color = clo3d::Vec3(soleCol[0], soleCol[1], soleCol[2]);
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
            if (clo3d::footwearIsHeeled(fdef.kind)) {
                float hMm = fdef.heel.heelHeight * 1000.0f;
                if (studioSlider("Heel Height (mm)##fw", &hMm, 25.0f, 110.0f, 65.0f, "%.0f", flt, ctx.fontMono)) {
                    fdef.heel.heelHeight = hMm * 0.001f;
                    we.applyFootwearDefinition(fdef);
                    body.markPoseDirty();
                    anyCommit = true;
                }
            }
        }
        ImGui::TextColored(kColTextMuted, "Status: %s", we.footwearStatus().c_str());
    }

    studioSectionHeader("Wearables & Accessories", ctx.fontBold);
    {
        auto& we = body.wearables();
        static int accSide = 0;
        if (studioTabBtn("Left##was", accSide == 0, ImVec2(54.0f, 22.0f))) accSide = 0;
        ImGui::SameLine(0.0f, 4.0f);
        if (studioTabBtn("Right##was", accSide == 1, ImVec2(54.0f, 22.0f))) accSide = 1;
        static const clo3d::AccessoryKind kKinds[6] = {
            clo3d::AccessoryKind::Spectacles, clo3d::AccessoryKind::Cap, clo3d::AccessoryKind::Necklace,
            clo3d::AccessoryKind::Wristwatch, clo3d::AccessoryKind::Bangle, clo3d::AccessoryKind::Ring
        };
        const float aw = std::floor((ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f);
        for (int ki = 0; ki < 6; ++ki) {
            if (ki % 2 == 1) ImGui::SameLine(0.0f, 8.0f);
            const auto ak = kKinds[ki];
            const bool active = we.hasAccessoryKind(ak);
            std::string btnLbl = std::string(clo3d::accessoryKindName(ak)) + "##wadd";
            if (studioTabBtn(btnLbl.c_str(), active, ImVec2(aw, 24.0f), ctx.fontSemibold)) {
                const auto side = accSide == 0 ? clo3d::AccessorySide::Left : clo3d::AccessorySide::Right;
                clo3d::AccessoryDefinition d = clo3d::AccessoryDefinition::make(ak, side);
                we.addAccessory(d);
                if (!body.enabled) body.enabled = true;
                body.markPoseDirty();
                anyCommit = true;
            }
        }
        const int nAcc = we.accessoryCount();
        for (int ai = 0; ai < nAcc; ++ai) {
            const clo3d::AccessoryDefinition* dp = we.accessoryDef(ai);
            if (!dp) break;
            clo3d::AccessoryDefinition d = *dp;
            ImGui::PushID(8400 + ai);
            bool vis = d.visible;
            std::string itemLbl = std::string(clo3d::accessoryKindName(d.kind));
            if (d.kind == clo3d::AccessoryKind::Wristwatch || d.kind == clo3d::AccessoryKind::Bangle || d.kind == clo3d::AccessoryKind::Ring) {
                itemLbl += std::string(" (") + clo3d::accessorySideKey(d.side) + ")";
            }
            if (ImGui::Checkbox(itemLbl.c_str(), &vis)) {
                we.setAccessoryVisible(ai, vis);
                anyCommit = true;
            }
            const auto pCol = d.primary.resolvedColor();
            float c3[3] = {pCol.x, pCol.y, pCol.z};
            ImGui::SameLine(ImGui::GetContentRegionAvail().x - 92.0f);
            if (ImGui::ColorEdit3("##wcol", c3, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel)) {
                d.primary.overrideColor = true;
                d.primary.color = clo3d::Vec3(c3[0], c3[1], c3[2]);
                we.updateAccessoryAppearance(ai, d);
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
            ImGui::SameLine();
            if (ImGui::SmallButton("Remove##wrm")) {
                we.removeAccessory(ai);
                ImGui::PopID();
                anyCommit = true;
                break;
            }
            ImGui::PopID();
        }
        if (nAcc > 0 && ImGui::SmallButton("Clear Wearables##wclr")) {
            we.clearAccessories();
            anyCommit = true;
        }
    }

    studioSectionHeader("Accessories", ctx.fontBold);
    ImGui::TextColored(kColTextMuted, "Original procedural geometry (no third-party assets).");
    for (size_t i = 0; i < gs.size(); ++i) {
        BodyGarment& g = gs[i];
        if (!g.procedural) continue;
        ImGui::PushID(int(7200 + i));
        bool v = g.visible;
        if (ImGui::Checkbox(garmentLabel(g.name), &v)) { g.visible = v; if (!body.enabled) body.enabled = true; body.markGarmentsDirty(); anyCommit = true; }
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - 60.0f);
        if (ImGui::SmallButton("Edit")) ui.selGarment = int(i);
        ImGui::PopID();
    }
    auto& ha = body.headAccessories();
    for (size_t i = 0; i < ha.size(); ++i) {
        ImGui::PushID(int(7300 + i));
        ImGui::Checkbox(garmentLabel(ha[i].name), &ha[i].visible);
        if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - 60.0f);
        ui20::colorProperty("Colour##hc", &ha[i].color.x);
        ImGui::PopID();
    }
    if (ui.selGarment >= 0 && ui.selGarment < int(gs.size())) {
        studioSectionHeader((std::string("Material: ") + garmentLabel(gs[size_t(ui.selGarment)].name)).c_str(), ctx.fontBold);
        drawGarmentMaterial(gs[size_t(ui.selGarment)], body, ctx, anyCommit);
    }
    studioSectionHeader("Live XPBD Cloth Physics", ctx.fontBold);
    bool dyn = body.clothDynamics;
    if (ImGui::Checkbox("Enable XPBD Cloth", &dyn)) { body.clothDynamics = dyn; body.markGarmentsDirty(); }
    if (dyn) {
        ImGui::SameLine();
        if (ImGui::SmallButton(body.clothPlaying ? "Pause##cp" : "Play##cp")) body.clothPlaying = !body.clothPlaying;
        ImGui::SameLine();
        if (ImGui::SmallButton("Reset Drape")) body.resetClothDrape();
        ImGui::SameLine();
        if (ImGui::SmallButton("All Dynamic")) body.setAllGarmentsDynamic(true);

        // 3D Viewport cloth tools (Grab / Tug, Pin / Unpin)
        ImGui::TextColored(kColTextMuted, "3D Cloth Interaction");
        {
            static const ui20::Seg kCTSegs[3] = {
                {nullptr, "Off", "Disable direct 3D cloth drag/pin", nullptr},
                {fbicon::kHandMetal, "Grab / Tug", "Pull & tug simulated folds in 3D", nullptr},
                {fbicon::kPin, "Pin / Unpin", "Lock vertices in 3D space", nullptr}
            };
            const float cw = std::floor((ImGui::GetContentRegionAvail().x - 4.0f) / 3.0f);
            ui20::segmented("##clothToolSeg", &body.clothToolMode, kCTSegs, 3, 24.0f, cw);
        }
        if (body.clothToolMode == 2) {
            if (ImGui::SmallButton("Clear All Pins")) body.clearClothPins();
        }
        if (body.clothToolMode > 0) {
            ImGui::TextColored(kColAccent, "%s", body.clothToolMode == 1
                ? "Drag cloth directly in the 3D viewport to pull/tug folds (Alt+drag orbits)."
                : "Click cloth vertices in the 3D viewport to pin or unpin them in space.");
        }

        studioSlider("Wind speed (m/s)", &body.windStrength, 0.0f, 12.0f, 0.0f, "%.1f", nullptr, ctx.fontMono);
        studioSlider("Wind azimuth (deg)", &body.windAzimuthDeg, -180.0f, 180.0f, 25.0f, "%.0f", nullptr, ctx.fontMono);
        studioSlider("Wind turbulence", &body.windTurbulence, 0.0f, 1.0f, 0.45f, "%.2f", nullptr, ctx.fontMono);
        studioSlider("Gravity scale", &body.clothGravityScale, 0.0f, 2.0f, 1.0f, "%.2f", nullptr, ctx.fontMono);
        studioSlider("Stiffness scale", &body.clothStiffnessScale, 0.2f, 3.0f, 1.0f, "%.2f", nullptr, ctx.fontMono);
        studioSlider("Bending scale", &body.clothBendingScale, 0.1f, 4.0f, 1.0f, "%.2f", nullptr, ctx.fontMono);
        studioSlider("Body friction", &body.clothFriction, 0.0f, 1.0f, 0.35f, "%.2f", nullptr, ctx.fontMono);
        studioSlider("Damping", &body.clothDamping, 0.0f, 0.2f, 0.02f, "%.3f", nullptr, ctx.fontMono);
        studioSlider("Swing in motion", &body.clothSwing, 0.0f, 1.0f, 0.35f, "%.2f", nullptr, ctx.fontMono);
        float sub = float(body.clothSubsteps);
        if (studioSlider("Substeps", &sub, 1.0f, 6.0f, 2.0f, "%.0f", nullptr, ctx.fontMono)) body.clothSubsteps = int(sub);
        float it = float(body.clothIterations);
        if (studioSlider("Solver iterations", &it, 2.0f, 16.0f, 3.0f, "%.0f", nullptr, ctx.fontMono)) body.clothIterations = int(it);

        const auto cs = body.clothStats();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, kColInputBg);
        if (ImGui::BeginChild("##ClothTelCard", ImVec2(-1.0f, 44.0f), true, ImGuiWindowFlags_NoScrollbar)) {
            ScopedFont mf(ctx.fontMono);
            const ImVec4 perfCol = cs.stepMs <= 8.0f ? kColGood : (cs.stepMs <= 14.0f ? kColWarn : kColError);
            ImGui::TextColored(perfCol, "XPBD %.2f ms", cs.stepMs);
            ImGui::SameLine(0.0f, 10.0f);
            ImGui::TextColored(kColTextMuted, "|  %d/%d dyn  |  %d pins", cs.dynamic, cs.visible, cs.pins);
            ImGui::TextColored(kColTextMuted, "Clearance: mean %.1f mm, max %.1f mm", cs.meanDevMm, cs.maxDevMm);
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    } else {
        ImGui::PushStyleColor(ImGuiCol_Text, kColTextMuted);
        ImGui::TextWrapped("Mode: skin-following attachment for every garment (XPBD paused)");
        ImGui::PopStyleColor();
    }
    if (ImGui::Button("Undress all", ImVec2(110.0f, 22.0f))) { body.applyOutfitPreset(0); for (auto& a : ha) a.visible = false; anyCommit = true; }
    (void)act;
}

static void drawSceneTab(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, bool& anyCommit) {
    studioSectionHeader("Scene Hierarchy", ctx.fontBold);
    auto vis = [&](const char* label, bool* v) { if (v) { if (ImGui::Checkbox(label, v)) anyCommit = true; } };
    if (ImGui::TreeNodeEx("Character", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (ImGui::TreeNodeEx("Head", ImGuiTreeNodeFlags_DefaultOpen)) {
            vis("Skin", ctx.showHead); vis("Eyes", ctx.showEyes); vis("Lashes", ctx.showLashes); vis("Mouth interior", ctx.showOral);
            vis("Hair", ctx.showHair);
            ImGui::TreePop();
        }
        if (ctx.body && ctx.body->ready() && ImGui::TreeNodeEx("Body", ImGuiTreeNodeFlags_DefaultOpen)) {
            BodySystem& b = *ctx.body;
            if (ImGui::Checkbox("Body", &b.enabled)) anyCommit = true;
            ImGui::Checkbox("Floor", &b.showFloor);
            ImGui::Checkbox("Skeleton overlay", &ui.showSkeleton);
            auto& gs = b.garments();
            if (ImGui::TreeNodeEx("Clothing & accessories", ImGuiTreeNodeFlags_DefaultOpen)) {
                for (size_t i = 0; i < gs.size(); ++i) {
                    ImGui::PushID(int(7400 + i));
                    if (ImGui::Checkbox("##v", &gs[i].visible)) { b.markGarmentsDirty(); anyCommit = true; }
                    ImGui::SameLine();
                    if (ImGui::Selectable(garmentLabel(gs[i].name), ui.selGarment == int(i))) { ui.selGarment = int(i); }
                    ImGui::PopID();
                }
                for (auto& a : b.headAccessories()) ImGui::Checkbox(garmentLabel(a.name), &a.visible);
                ImGui::TreePop();
            }
            ImGui::TreePop();
        }
        ImGui::TreePop();
    }
    if (ImGui::TreeNodeEx("Lights", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (ctx.keyIntensity) studioSlider("Key intensity", ctx.keyIntensity, 0.0f, 6.0f, 2.6f, "%.2f", nullptr, ctx.fontMono);
        if (ctx.keyAzDeg) studioSlider("Key azimuth", ctx.keyAzDeg, -180.0f, 180.0f, 0.0f, "%.0f deg", nullptr, ctx.fontMono);
        if (ctx.keyElDeg) studioSlider("Key elevation", ctx.keyElDeg, -30.0f, 80.0f, 30.0f, "%.0f deg", nullptr, ctx.fontMono);
        if (ctx.fillIntensity) studioSlider("Fill intensity", ctx.fillIntensity, 0.0f, 3.0f, 0.6f, "%.2f", nullptr, ctx.fontMono);
        if (ctx.rimIntensity) studioSlider("Rim intensity", ctx.rimIntensity, 0.0f, 3.0f, 0.5f, "%.2f", nullptr, ctx.fontMono);
        if (ctx.ambientStrength) studioSlider("Ambient", ctx.ambientStrength, 0.0f, 1.5f, 0.3f, "%.2f", nullptr, ctx.fontMono);
        ImGui::TreePop();
    }
    if (ctx.body && ui.selGarment >= 0 && ui.selGarment < int(ctx.body->garments().size())) {
        studioSectionHeader("Selected", ctx.fontBold);
        drawGarmentMaterial(ctx.body->garments()[size_t(ui.selGarment)], *ctx.body, ctx, anyCommit);
    }
    (void)act;
}

static void drawRenderTab(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, bool& anyCommit) {
    // segmented tiers, a lighting-rig list, segmented backdrops and icon capture actions (were clipped text-button rows)
    studioSectionHeader("Quality Tier", ctx.fontBold);
    float avail = ImGui::GetContentRegionAvail().x;
    {
        static const ui20::Seg kTiers[4] = {{fbicon::kGauge, "Live", "Interactive", "q0 hair, fast body shader"}, {nullptr, "Balanced", "Balanced", nullptr},
                                            {nullptr, "High", "High preview", nullptr}, {fbicon::kAperture, "Final", "Still capture", "Full shaders, q2 hair"}};
        int t = ui.renderTier;
        if (ui20::segmented("##tiers", &t, kTiers, 4, ui20::kDense, std::floor((avail - 3.0f) / 4.0f))) {
            ui.renderTier = t;
            if (ctx.studio) ctx.studio->setQuality(std::min(t, 2));
            if (ctx.body) ctx.body->fastShading = (t == 0);
            if (ctx.studioHD) *ctx.studioHD = (t >= 1);
            cc::rendering::features().shadow.resolution = cc::rendering::shadowResolutionForTier(t);
            anyCommit = true;
        }
    }
    ImGui::Checkbox("Refine when still", &ui.stillView);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Shows the High quality picture while nothing moves; the live tier returns as soon as you do something");
    studioSectionHeader("Lighting", ctx.fontBold);
    if (ctx.lightPresetIdx && ImGui::BeginTable("##lights", 2, ImGuiTableFlags_SizingStretchSame)) {
        for (int li = 0; li < int(kLightNames.size()); ++li) {
            ImGui::TableNextColumn();
            ImGui::PushID(li);
            if (ui20::listRow(fbicon::kSun, kLightNames[li], *ctx.lightPresetIdx == li) && act.applyLightingPreset) {
                act.applyLightingPreset(li);
                anyCommit = true;
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (ctx.rigYawDeg) studioSlider("Rig rotation", ctx.rigYawDeg, -180.0f, 180.0f, 0.0f, "%.0f\xc2\xb0", nullptr, ctx.fontMono);
    if (ctx.keyTint) ui20::colorProperty("Key colour", &ctx.keyTint->x);
    if (ctx.body) studioSlider("Body exposure", &ctx.body->look.exposure, 0.6f, 1.4f, 1.0f, "%.2f", nullptr, ctx.fontMono);
    studioSectionHeader("Shadows & Skin", ctx.fontBold);
    {
        auto& F = cc::rendering::features();
        if (!F.ready) {
            ImGui::TextDisabled("Unavailable: %s", F.error.c_str());
        } else {
            ImGui::Checkbox("Key-light shadows", &F.shadow.enabled);
            if (F.shadow.enabled) {
                studioSlider("Light size", &F.shadow.lightSize, 0.0f, 0.5f, 0.10f, "%.2f", nullptr, ctx.fontMono);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Angular half-size of the key light (tan): larger = softer, wider penumbrae");
                studioSlider("Max penumbra (mm)", &F.shadow.maxPenumbraMm, 0.5f, 10.0f, 3.0f, "%.1f", nullptr, ctx.fontMono);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Widest shadow-edge radius in world space; bounds the soft-shadow filter");
                studioSlider("Shadow strength", &F.shadow.strength, 0.0f, 1.0f, 1.0f, "%.2f", nullptr, ctx.fontMono);
                ImGui::TextDisabled("%d px map, %.2f mm/texel, %.2f ms GPU", F.allocatedRes, F.fit.texelWorld * 1000.0f, F.lastShadowGpuMs);
            }
            bool phys = F.skin.model == 1;
            if (ImGui::Checkbox("Physical skin diffusion", &phys)) F.skin.model = phys ? 1 : 0;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pre-integrated scattering (d'Eon-Luebke skin profile) on face and body; off = legacy wrap shading");
            if (phys) studioSlider("Penumbra scatter", &F.skin.penumbraScatter, 0.0f, 2.0f, 1.0f, "%.2f", nullptr, ctx.fontMono);
            ImGui::Checkbox("Exact sRGB output", &F.colour.exactSrgb);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("One sRGB encoding for face, eyes, body and garments (off = legacy per-shader curves)");
        }
    }
    studioSectionHeader("Backdrop & Stage", ctx.fontBold);
    {
        static const ui20::Seg kBgs[4] = {{nullptr, "Slate", "Dark slate", nullptr}, {nullptr, "Warm", "Warm portrait", nullptr},
                                          {nullptr, "Studio", "Neutral studio", nullptr}, {nullptr, "Minimal", "Minimal", nullptr}};
        ui20::segmented("##bgs", &ui.backdropMode, kBgs, 4, ui20::kDense, std::floor((avail - 3.0f) / 4.0f));
    }
    if (ctx.body) ImGui::Checkbox("Studio floor", &ctx.body->showFloor);
    studioSectionHeader("Capture", ctx.fontBold);
    const float hw = std::floor((avail - 4.0f) / 2.0f);
    if (ui20::iconLabelButton(fbicon::kRotateCcw, "Turntable##Turntable preview", nullptr, "Play the turntable motion", false, ImVec2(hw, 0.0f)) && ctx.body) {
        auto& mp = ctx.body->motion;
        for (size_t i = 0; i < mp.clips().size(); ++i) if (mp.clips()[i].name == "Turntable") { mp.setClip(int(i)); mp.playing = true; }
        ctx.body->enabled = true;
    }
    ImGui::SameLine(0.0f, 4.0f);
    if (ui20::iconLabelButton(fbicon::kCamera, "Still##Capture still (PNG)", "F12", "Render the viewport at full shader quality to PNG", false, ImVec2(hw, 0.0f)) &&
        act.captureStill) act.captureStill();
}

// ---------------------------------------------------------------------------------------------------------------------
// Rig overlay: skeleton, joint picking (click) and screen-space rotation (drag: yaw/pitch, Shift+drag: roll)
// ---------------------------------------------------------------------------------------------------------------------
static void drawRigOverlay(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    if (!ui.showSkeleton || !ctx.body || !ctx.body->enabled || !ctx.camera) return;
    BodySystem& body = *ctx.body;
    const float aspect = vm.vh > 0 ? float(vm.vw) / float(vm.vh) : 1.0f;
    const glm::mat4 VP = ctx.camera->projectionMatrix(aspect) * ctx.camera->viewMatrix();
    auto proj = [&](const glm::vec3& p, ImVec2& out) {
        glm::vec4 c = VP * glm::vec4(p, 1.0f);
        if (c.w <= 1e-4f) return false;
        glm::vec3 n = glm::vec3(c) / c.w;
        out = ImVec2(float(vm.vx) + (n.x * 0.5f + 0.5f) * float(vm.vw), vm.topH + (0.5f - n.y * 0.5f) * float(vm.vh));
        return true;
    };
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImVec2 sp[kBodyJoints];
    bool ok[kBodyJoints];
    static const int kParents[kBodyJoints] = {-1, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 9, 9, 12, 13, 14, 16, 17, 18, 19, 20, 21};
    for (int j = 0; j < kBodyJoints; ++j) ok[j] = proj(body.jointWorld(j), sp[j]);
    // draw over the 3D image but under the ImGui windows (foreground would cover the panels)
    for (int j = 1; j < kBodyJoints; ++j)
        if (ok[j] && ok[kParents[j]]) dl->AddLine(sp[kParents[j]], sp[j], IM_COL32(90, 200, 255, 170), 2.0f);
    ImGuiIO& io = ImGui::GetIO();
    const bool inViewport = io.MousePos.x >= float(vm.vx) && io.MousePos.x <= float(vm.vx + vm.vw) && io.MousePos.y >= vm.topH &&
                            io.MousePos.y <= vm.topH + float(vm.vh);
    int hover = -1;
    float best = 11.0f;
    for (int j = 0; j < kBodyJoints; ++j) {
        if (!ok[j]) continue;
        const float d = std::hypot(io.MousePos.x - sp[j].x, io.MousePos.y - sp[j].y);
        if (d < best) { best = d; hover = j; }
    }
    for (int j = 0; j < kBodyJoints; ++j) {
        if (!ok[j]) continue;
        uiProbeRect(std::string("joint:") + smplJointName(j), sp[j].x - 4.0f, sp[j].y - 4.0f, sp[j].x + 4.0f, sp[j].y + 4.0f);
        const bool sel = (ui.selJoint == j);
        dl->AddCircleFilled(sp[j], sel ? 7.0f : 5.0f, sel ? IM_COL32(255, 196, 64, 255) : (hover == j ? IM_COL32(255, 255, 255, 230) : IM_COL32(90, 200, 255, 220)));
    }
    static bool dragging = false;
    static ImVec2 lastMouse;
    const bool hoveringUi = ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow);
    if (inViewport && !hoveringUi && hover >= 0) ImGui::SetNextFrameWantCaptureMouse(true);   // keep the camera from orbiting
    if (inViewport && !hoveringUi && hover >= 0 && !gGizmoHot && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        ui.selJoint = hover;
        dragging = ui.tool != kToolMove && ui.tool != kToolRotate;   // with a transform tool a click only selects
        lastMouse = io.MousePos;
        if (body.motion.active() && !body.layerPoseOnMotion) { body.motion.setClip(-1); body.motion.playing = false; }
        // jump the joint editor to this joint's group
        static const int kGroupOf[kBodyJoints] = {0, 5, 6, 1, 5, 6, 1, 5, 6, 1, 5, 6, 2, 3, 4, 2, 3, 4, 3, 4, 3, 4, 3, 4};
        ui.bodyJointGroup = kGroupOf[hover];
    }
    static float ikErrMm = -1.0f;
    if (dragging) {
        ImGui::SetNextFrameWantCaptureMouse(true);
        const bool endEffector = ui.selJoint == 20 || ui.selJoint == 21 || ui.selJoint == 7 || ui.selJoint == 8;
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && ui.selJoint >= 0 && ui.ikMode && endEffector) {
            // IK: the mouse ray meets the camera-parallel plane through the effector; two-bone IK reaches for that point
            const glm::mat4 inv = glm::inverse(VP);
            const float nx = (io.MousePos.x - float(vm.vx)) / float(vm.vw) * 2.0f - 1.0f;
            const float ny = 1.0f - (io.MousePos.y - vm.topH) / float(vm.vh) * 2.0f;
            glm::vec4 p0 = inv * glm::vec4(nx, ny, -1.0f, 1.0f), p1 = inv * glm::vec4(nx, ny, 1.0f, 1.0f);
            const glm::vec3 o = glm::vec3(p0) / p0.w, dir = glm::normalize(glm::vec3(p1) / p1.w - o);
            const glm::vec3 eff = body.jointWorld(ui.selJoint);
            const glm::vec3 fwd = glm::normalize(ctx.camera->target() - ctx.camera->position());
            const float den = glm::dot(dir, fwd);
            if (std::abs(den) > 1e-5f) {
                const glm::vec3 tgt = o + dir * (glm::dot(eff - o, fwd) / den);
                ikErrMm = 1000.0f * body.solveIK(BodySystem::ikChainForJoint(ui.selJoint), tgt, 3);
            }
            lastMouse = io.MousePos;
        } else if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && ui.selJoint >= 0) {
            const float dx = io.MousePos.x - lastMouse.x, dy = io.MousePos.y - lastMouse.y;
            lastMouse = io.MousePos;
            glm::vec3& e = body.pose.e[ui.selJoint];
            if (io.KeyShift) e.z += dx * 0.5f;
            else { e.y += dx * 0.5f; e.x += dy * 0.5f; }
            e = glm::clamp(e, jointLimitMinDeg(ui.selJoint), jointLimitMaxDeg(ui.selJoint));
        } else {
            dragging = false;
            gHistory.pushIfChanged(ctx);
        }
    }
    if (ui.selJoint >= 0 && ok[ui.selJoint]) {
        char t[96];
        const glm::vec3 e = body.pose.e[ui.selJoint];
        const bool eff = ui.ikMode && BodySystem::ikChainForJoint(ui.selJoint) >= 0 && (ui.selJoint == 20 || ui.selJoint == 21 || ui.selJoint == 7 || ui.selJoint == 8);
        if (eff) std::snprintf(t, sizeof(t), "%s  IK effector (drag)  target error %.1f mm", smplJointName(ui.selJoint), ikErrMm < 0 ? 0.0f : ikErrMm);
        else std::snprintf(t, sizeof(t), "%s  P %.0f  Y %.0f  R %.0f  (drag; Shift = roll)", smplJointName(ui.selJoint), e.x, e.y, e.z);
        dl->AddText(ImVec2(sp[ui.selJoint].x + 10.0f, sp[ui.selJoint].y - 18.0f), IM_COL32(255, 220, 140, 255), t);
    }
    (void)act;
}

// ---------------------------------------------------------------------------------------------------------------------
// Animation dock: transport, keying, dope sheet (drag keys in time), curve editor (drag keys in value)
// ---------------------------------------------------------------------------------------------------------------------
// the animation dock (Timeline / Dope Sheet / Graph Editor / NLA) is in animation_ui.inl
