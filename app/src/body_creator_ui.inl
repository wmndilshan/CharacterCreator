// full-body inspector tabs (Body, Pose & Motion) and the viewport body pill.
// Included by CharacterCreatorUI.cpp so it shares the studio widget helpers and palette.

namespace {

void bodyCommit(CharacterCreatorActions& act) {
    if (act.bodyChanged) act.bodyChanged();
}

bool bodyCheckbox(const char* label, bool* v, const char* flt) {
    if (flt && *flt && !containsCI(label, flt)) return false;
    return ImGui::Checkbox(label, v);
}

}  // namespace

static void drawBodyHudPill(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui,
                            const ViewportMetrics& vm) {
    if (!ctx.body || !ctx.body->ready() || vm.vw < 360) return;
    BodySystem& body = *ctx.body;
    ImGui::SetNextWindowPos(ImVec2(float(vm.vx) + 10.0f, vm.topH + 10.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.82f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 5.0f));
    if (ImGui::Begin("##FBBodyPill", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav)) {
        // [body toggle] | [Full Upper Back Face 3/4] | [play] [pose]
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 0.0f));
        if (ui20::iconButton(fbicon::kPersonStanding, "Full Body", nullptr, body.enabled ? "Full body on: click for head only" : "Head only: click to show the full body",
                             body.enabled, ui20::kDense + 2.0f)) {
            body.enabled = !body.enabled;
            bodyCommit(act);
            if (body.enabled && act.setBodyCamera) act.setBodyCamera(0);
            if (!body.enabled && act.setBodyCamera) act.setBodyCamera(3);
        }
        if (body.enabled) {
            ui20::vsep(ui20::kDense + 2.0f);
            // camera presets: one compact View menu (mouse navigation is primary: MMB orbit, Shift+MMB pan, wheel, F, Home,
            // numpad, orientation gizmo)
            {
                char vl[48];
                std::snprintf(vl, sizeof(vl), "%s %s##View", fbicon::kCamera, fbicon::kChevronDown);
                if (ImGui::Button(vl, ImVec2(0.0f, ui20::kDense + 2.0f))) ImGui::OpenPopup("##ViewMenu");
                ui20::tip("View", nullptr, "Camera presets. Navigate with MMB orbit, Shift+MMB pan, wheel zoom, F frame, Home, numpad 1/3/7");
                if (ImGui::BeginPopup("##ViewMenu")) {
                    static const char* kViews[5] = {"Full", "Upper", "Back", "Face", "3/4"};
                    static const char* kKeys[5] = {"Home", "", "Ctrl+Num1", "", ""};
                    for (int i = 0; i < 5; ++i)
                        if (ImGui::MenuItem(kViews[i], kKeys[i]) && act.setBodyCamera) act.setBodyCamera(i);
                    ImGui::EndPopup();
                }
            }
            ImGui::SameLine();
            {   // Phase 20 display: shaded / clay / wire / split and the body subdivision level (CC-style form review)
                char dl[48];
                std::snprintf(dl, sizeof(dl), "%s %s##Display", fbicon::kLayers, fbicon::kChevronDown);
                if (ImGui::Button(dl, ImVec2(0.0f, ui20::kDense + 2.0f))) ImGui::OpenPopup("##DisplayMenu");
                ui20::tip("Display", nullptr, "Shaded, clay, wireframe and split views; body subdivision level");
                if (ImGui::BeginPopup("##DisplayMenu")) {
                    static const char* kModes[4] = {"Shaded", "Clay", "Wireframe", "Split (clay | wire)"};
                    for (int m = 0; m < 4; ++m)
                        if (ImGui::MenuItem(kModes[m], m == 2 ? "W" : nullptr, ui.displayMode == m)) ui.displayMode = m;
                    ImGui::Separator();
                    ImGui::TextColored(kColTextMuted, "Subdivision");
                    // stepper Level 0 / 1 (Level 2 needs 32-bit display indices: not available)
                    const ImVec2 o = ImGui::GetCursorScreenPos();
                    ImDrawList* d = ImGui::GetWindowDrawList();
                    const int cur = body.subdivide ? 1 : 0;
                    d->AddLine(ImVec2(o.x + 12, o.y + 10), ImVec2(o.x + 172, o.y + 10), kU32Border, 2.0f);
                    for (int lv = 0; lv < 3; ++lv) {
                        const ImVec2 c(o.x + 12 + 80.0f * lv, o.y + 10);
                        const bool avail = lv < 2, on = lv == cur;
                        d->AddCircleFilled(c, 7.0f, on ? IM_COL32(120, 200, 60, 255) : kU32PanelBg);
                        d->AddCircle(c, 7.0f, avail ? kU32TextPrimary : kU32TextDisabled, 16, 1.5f);
                        char t[16];
                        std::snprintf(t, sizeof(t), "Level %d", lv);
                        d->AddText(ImVec2(c.x - 18, c.y + 10), avail ? kU32TextPrimary : kU32TextDisabled, t);
                        ImGui::SetCursorScreenPos(ImVec2(c.x - 10, c.y - 10));
                        ImGui::PushID(lv);
                        if (ImGui::InvisibleButton("##lv", ImVec2(36, 34)) && avail && lv != cur) {
                            body.subdivide = (lv == 1);
                            body.markShapeDirty();
                            body.markPoseDirty();
                        }
                        uiProbeNote((std::string("Subdivision Level ") + std::to_string(lv)).c_str());
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip(lv == 0 ? "Level 0: Base mesh (6,890 vertices)" : lv == 1 ? "Level 1: Smooth subdivision (27,554 vertices)"
                                                                                                   : "Level 2: not available (display buffers use 16-bit indices)");
                        ImGui::PopID();
                    }
                    ImGui::SetCursorScreenPos(ImVec2(o.x, o.y + 46));
                    ImGui::Dummy(ImVec2(190, 1));
                    ImGui::EndPopup();
                }
            }
            ui20::vsep(ui20::kDense + 2.0f);
            if (body.motion.active()) {
                if (ui20::iconButton(body.motion.playing ? fbicon::kPause : fbicon::kPlay, body.motion.playing ? "Pause" : "Play", "Space",
                                     "Play / pause the body motion", body.motion.playing, ui20::kDense + 2.0f))
                    body.motion.playing = !body.motion.playing;
                ImGui::SameLine();
            }
            if (ui20::iconButton(fbicon::kBone, "Pose", nullptr, "Open the Pose tab: presets, motions, IK, joints", ui.rightTab == 7, ui20::kDense + 2.0f))
                ui.rightTab = 7;
        }
        ImGui::PopStyleVar();
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

static void drawBodyShapeTab(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui,
                             const char* flt, bool& anyCommit) {
    BodySystem& body = *ctx.body;
    if (!(flt && *flt)) {
        bool en = body.enabled;
        if (ImGui::Checkbox("Show full body", &en)) {
            body.enabled = en;
            bodyCommit(act);
            if (act.setBodyCamera) act.setBodyCamera(en ? 0 : 3);
        }
        ImGui::SameLine();
        ImGui::TextColored(kColTextMuted, "%zu verts", body.displayVerts());
        // CC4 Body From-Scratch toolbar & Morph Tree filter pills
        if (ui20::badgePill("bdScratch", fbicon::kWandSparkles, "Scratch",
                            "Reset body proportions to neutral human base from scratch", false)) {
            body.applyBodyPreset(0);
            body.enabled = true;
            bodyCommit(act);
            anyCommit = true;
            setStudioToast(ui, "Body reset to neutral scratch base");
        }
        ImGui::SameLine(0.0f, 3.0f);
        if (ui20::badgePill("bdSave", fbicon::kSave, "Save",
                            "Save body proportions & skin look as a Custom Part asset", false)) {
            ui.pendingSavePartKind = "body";
            std::snprintf(ui.newPartName, sizeof(ui.newPartName), "Custom Body");
            ui.showSavePartModal = true;
        }
        ImGui::SameLine(0.0f, 3.0f);
        if (ui20::badgePill("bdSyncSkin", fbicon::kLink, "Sync",
                            "Sync full-body skin tone, freckles and pores from Face Skin",
                            ctx.skinBuilder && ctx.skinBuilder->syncBodySkin)) {
            if (ctx.skinBuilder) syncSkinBuilderToBody(*ctx.skinBuilder, body.look);
            if (act.bodyChanged) act.bodyChanged();
        }
        ImGui::SameLine(0.0f, 3.0f);
        if (ui20::badgePill("bdSubd", fbicon::kLayers, body.subdivide ? "SubD1" : "SubD0",
                            "Toggle smooth mesh subdivision (Level 0 = 6.9k, Level 1 = 27.5k verts)",
                            body.subdivide)) {
            body.subdivide = !body.subdivide;
            body.markShapeDirty();
            body.markPoseDirty();
        }
        static const ui20::Seg kBTree[5] = {
            {nullptr, "All", "Full body morphs, measurements & presets", nullptr},
            {nullptr, "Shape", "Body Presets, Regional Detail Morphs, Measurements & Shape Factors", nullptr},
            {nullptr, "Skin", "Body skin tone, freckles, moles, pores & body hair continuity", nullptr},
            {nullptr, "Cloth", "Body wardrobe & 3D garment fitting", nullptr},
            {nullptr, "Used", "Currently Used: non-default active body morphs", nullptr}
        };
        int btIdx = (ui.bodyTreeSection == 1) ? 1 : (ui.bodyTreeSection == 3 ? 2 : (ui.bodyTreeSection == 4 ? 3 : (ui.bodyTreeSection >= 5 ? 4 : 0)));
        const float btw = std::floor((ImGui::GetContentRegionAvail().x - 8.0f) / 5.0f);
        if (ui20::segmented("##bTree", &btIdx, kBTree, 5, ui20::kDense, btw)) {
            static constexpr int kMap[5] = {0, 1, 3, 4, 5};
            ui.bodyTreeSection = kMap[btIdx];
        }
    }

    const int savedMorphFilter = ui.morphFilterMode;
    if (ui.bodyTreeSection == 5) { gFilterMorphSliders = true; ui.morphFilterMode = 1; }
    else if (ui.bodyTreeSection == 6) { gFilterMorphSliders = true; ui.morphFilterMode = 2; }

    const bool bSearching = (flt && *flt);
    const bool showShapeSec = bSearching || ui.bodyTreeSection == 0 || ui.bodyTreeSection == 1 || ui.bodyTreeSection >= 5;
    const bool showSkinSec  = bSearching || ui.bodyTreeSection == 0 || ui.bodyTreeSection == 3;
    const bool showClothSec = bSearching || ui.bodyTreeSection == 0 || ui.bodyTreeSection == 4;

    if (showShapeSec && !bSearching && ui.bodyTreeSection == 1) detail21::drawLimbs(ctx, act, ui, anyCommit);   // Detail
    if (showShapeSec) {
    studioSectionHeader("Body Presets", ctx.fontBold);
    {
        // silhouettes rendered from the actual body preset geometry (PreviewService "body/<preset>")
        const auto& names = BodySystem::bodyPresetNames();
        float avail = ImGui::GetContentRegionAvail().x;
        float bw = std::floor((avail - 10.0f) / 3.0f);
        int shown = 0;
        for (size_t i = 0; i < names.size(); ++i) {
            if (flt && *flt && !containsCI(names[i].c_str(), flt)) continue;
            if (shown++ % 3 != 0) ImGui::SameLine(0.0f, 5.0f);
            if (previewCard(ctx, 1400 + int(i), "body/" + names[i], 0, names[i].c_str(), "This body preset on the character", false, bw, true)) {
                body.applyBodyPreset(int(i));
                if (!body.enabled) body.enabled = true;
                anyCommit = true;
                bodyCommit(act);
                setStudioToast(ui, ("Body: " + names[i]).c_str());
            }
        }
    }

    // bone lengths and soft tissue: people differ in these at the same height and weight
    studioSectionHeader("Proportions", ctx.fontBold);
    if (!(flt && *flt)) ImGui::TextColored(kColTextMuted, body.hasProportions() ? "0 is an average body, -3 and 3 the edges of real people." : "Not installed: assets/body/proportions.bin");
    for (int i = 0; body.hasProportions() && i < kProportions; ++i) {
        const ProportionDef& def = proportionDefs()[size_t(i)];
        if (flt && *flt && !containsCI(def.label, flt)) continue;
        ImGui::PushID(2100 + i);
        if (studioSlider(def.label, &body.shape.proportion[i], -kProportionRange, kProportionRange, 0.0f, "%.2f", nullptr, ctx.fontMono)) {
            body.markShapeDirty();
            if (!body.enabled) body.enabled = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", def.tip);
        if (ImGui::IsItemDeactivatedAfterEdit()) { body.update(0.0); body.resetShapeTargetsToMeasured(); anyCommit = true; bodyCommit(act); }
        ImGui::PopID();
    }

    // Phase 20 HD-style regional detail morphs: rendered region thumbnail | slider | value (mm along the surface)
    studioSectionHeader("Body Detail", ctx.fontBold);
    for (int r = 0; r < kRegionMorphs; ++r) {
        const RegionMorphDef& def = regionMorphDefs()[size_t(r)];
        if (flt && *flt && !containsCI(def.label, flt)) continue;
        ImGui::PushID(2000 + r);
        bool st = false;
        const GLuint t = previewTexOf(ctx, std::string("bodyreg/") + def.id, true, &st, 0);
        const float th = 40.0f;
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        if (t) ImGui::GetWindowDrawList()->AddImageRounded((ImTextureID)(intptr_t)t, p0, ImVec2(p0.x + th, p0.y + th), ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, th * 0.5f);
        else ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p0.x + th * 0.5f, p0.y + th * 0.5f), th * 0.5f, kU32Surface, 24);
        ImGui::GetWindowDrawList()->AddCircle(ImVec2(p0.x + th * 0.5f, p0.y + th * 0.5f), th * 0.5f, IM_COL32(72, 80, 96, 230), 24, 1.1f);
        ImGui::Dummy(ImVec2(th, th));
        if (t && ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::TextUnformatted(def.label);
            ImGui::Image((ImTextureID)(intptr_t)t, ImVec2(200, 200));
            ImGui::TextColored(kColTextDisabled, "This character with the region at maximum");
            ImGui::EndTooltip();
        }
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::BeginGroup();
        if (studioSlider(def.label, &body.shape.regionMm[r], def.lo, def.hi, 0.0f, "%.1f mm", nullptr, ctx.fontMono)) {
            body.markShapeDirty();
            if (!body.enabled) body.enabled = true;
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) { anyCommit = true; bodyCommit(act); }
        ImGui::EndGroup();
        ImGui::PopID();
    }

    studioSectionHeader("Measurements", ctx.fontBold);
    if (!(flt && *flt)) ImGui::TextColored(kColTextMuted, "Targets are solved jointly across body proportions.");
    {
        static const float kLo[kMeasCount] = {140, 40, 28, 70, 55, 75, 45, 65};
        static const float kHi[kMeasCount] = {205, 140, 46, 135, 130, 135, 70, 105};
        static const char* kFmt[kMeasCount] = {"%.1f cm", "%.1f kg", "%.1f cm", "%.1f cm", "%.1f cm", "%.1f cm", "%.1f cm", "%.1f cm"};
        bool solve = false;
        for (int m = 0; m < kMeasCount; ++m) {
            const char* nm = bodyMeasureName(m);
            if (flt && *flt && !containsCI(nm, flt)) continue;
            ImGui::PushID(4100 + m);
            float v = body.shape.target[size_t(m)];
            float defv = body.measured()[size_t(m)];
            if (studioSlider(nm, &v, kLo[m], kHi[m], v, kFmt[m], nullptr, ctx.fontMono)) {
                body.shape.target[size_t(m)] = v;
                body.shape.lock[size_t(m)] = true;
                solve = true;
            }
            if (ImGui::IsItemActive()) body.interactiveShapeDrag = true;
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                body.solveShapeFromTargets(true);
                anyCommit = true;
                body.interactiveShapeDrag = false;
                bodyCommit(act);
            }
            bool lk = body.shape.lock[size_t(m)];
            if (ImGui::Checkbox("hold", &lk)) { body.shape.lock[size_t(m)] = lk; solve = true; }
            ImGui::SameLine();
            ImGui::TextColored(std::abs(defv - v) > 0.6f ? kColTextMuted : kColAccent, "actual %.1f", defv);
            ImGui::PopID();
        }
        if (solve) {
            body.solveShapeFromTargets();
            if (!body.enabled) body.enabled = true;
        }
        if (!(flt && *flt)) {
            if (ImGui::Button("Targets = actual", ImVec2(130.0f, 22.0f))) body.resetShapeTargetsToMeasured();
            ImGui::SameLine();
            if (ImGui::Button("Neutral shape", ImVec2(110.0f, 22.0f))) { body.applyBodyPreset(0); anyCommit = true; bodyCommit(act); }
        }
    }

    if (!(flt && *flt) && ImGui::CollapsingHeader("Body Shape Factors")) {
        bool ch = false;
        for (int k = 0; k < 10; ++k) {
            char lbl[24];
            std::snprintf(lbl, sizeof(lbl), "Beta %d", k + 1);
            ImGui::PushID(4200 + k);
            if (studioSlider(lbl, &body.shape.betas[k], -4.0f, 4.0f, 0.0f, "%.2f", nullptr, ctx.fontMono)) ch = true;
            if (ImGui::IsItemActive()) body.interactiveShapeDrag = true;
            if (ImGui::IsItemDeactivatedAfterEdit()) { anyCommit = true; body.interactiveShapeDrag = false; bodyCommit(act); }
            ImGui::PopID();
        }
        if (ch) { body.markShapeDirty(); if (!body.enabled) body.enabled = true; }
    }
    } // end showShapeSec

    BodyLook& k = body.look;
    if (showSkinSec) {
    studioSectionHeader("Body Skin", ctx.fontBold);
    {
        int n = 0;
        const zdskin::SkinTonePreset* tp = zdskin::skinTonePresets(&n);
        if (!(flt && *flt) || containsCI("tone", flt)) {
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##bodytone", (k.tonePreset >= 0 && k.tonePreset < n) ? tp[k.tonePreset].name : "?")) {
                for (int i = 0; i < n; ++i)
                    if (ImGui::Selectable(tp[i].name, k.tonePreset == i)) { k.tonePreset = i; anyCommit = true; }
                ImGui::EndCombo();
            }
        }
        bool d = false;
        studioSlider("Match face tone", &k.syncToFace, 0.0f, 1.0f, 1.0f, "%.2f", flt, ctx.fontMono);
        studioSlider("Photo skin detail (from face)", &k.photoDetail, 0.0f, 1.5f, 0.85f, "%.2f", flt, ctx.fontMono);
        studioSlider("Melanin", &k.melanin, -1.5f, 1.5f, 0.0f, "%.2f", flt, ctx.fontMono);
        studioSlider("Hemoglobin", &k.hemoglobin, -1.5f, 1.5f, 0.0f, "%.2f", flt, ctx.fontMono);
        studioSlider("Suntan (limbs)", &k.suntan, 0.0f, 1.5f, 0.25f, "%.2f", flt, ctx.fontMono);
        studioSlider("Warm / cool pigment", &k.euPheo, -1.0f, 1.0f, 0.0f, "%.2f", flt, ctx.fontMono);
        studioSlider("Subsurface scattering", &k.sss, 0.0f, 2.0f, 1.0f, "%.2f", flt, ctx.fontMono);
        studioSlider("Exposure", &k.exposure, 0.6f, 1.4f, 1.0f, "%.2f", flt, ctx.fontMono);
        (void)d;
    }
    studioSectionHeader("Skin Details", ctx.fontBold);
    studioSlider("Micro-relief (pores, lines)", &k.microRelief, 0.0f, 2.0f, 0.45f, "%.2f", flt, ctx.fontMono);
    studioSlider("Pose wrinkle response", &k.stretchWrinkle, 0.0f, 1.0f, 0.6f, "%.2f", flt, ctx.fontMono);
    studioSlider("Roughness", &k.roughness, 0.5f, 1.6f, 1.15f, "%.2f", flt, ctx.fontMono);
    studioSlider("Oiliness", &k.oiliness, 0.0f, 1.5f, 0.12f, "%.2f", flt, ctx.fontMono);
    studioSlider("Freckles", &k.freckles, 0.0f, 1.5f, 0.15f, "%.2f", flt, ctx.fontMono);
    studioSlider("Mottling (redness)", &k.mottling, 0.0f, 1.5f, 0.45f, "%.2f", flt, ctx.fontMono);
    studioSlider("Moles", &k.moles, 0.0f, 1.5f, 0.35f, "%.2f", flt, ctx.fontMono);
    studioSlider("Veins", &k.veins, 0.0f, 1.5f, 0.35f, "%.2f", flt, ctx.fontMono);
    studioSlider("Stretch marks", &k.striae, 0.0f, 1.0f, 0.0f, "%.2f", flt, ctx.fontMono);
    studioSlider("Muscle definition", &k.muscleDef, 0.0f, 1.5f, 0.35f, "%.2f", flt, ctx.fontMono);

    studioSectionHeader("Body Hair", ctx.fontBold);
    studioSlider("Overall density", &k.hairDensity, 0.0f, 1.5f, 0.35f, "%.2f", flt, ctx.fontMono);
    studioSlider("Arms", &k.armHair, 0.0f, 1.5f, 0.6f, "%.2f", flt, ctx.fontMono);
    studioSlider("Legs", &k.legHair, 0.0f, 1.5f, 0.7f, "%.2f", flt, ctx.fontMono);
    studioSlider("Chest & abdomen", &k.chestHair, 0.0f, 1.5f, 0.15f, "%.2f", flt, ctx.fontMono);
    studioSlider("Back & shoulders", &k.backHair, 0.0f, 1.5f, 0.05f, "%.2f", flt, ctx.fontMono);
    studioSlider("Vellus sheen", &k.vellusSheen, 0.0f, 1.0f, 0.35f, "%.2f", flt, ctx.fontMono);
    studioSlider("Hair darkness", &k.hairMelanin, 0.0f, 1.0f, 0.55f, "%.2f", flt, ctx.fontMono);
    studioSlider("Fibre coarseness", &k.hairCoarse, 0.0f, 1.0f, 0.3f, "%.2f", flt, ctx.fontMono);
    } // end showSkinSec

    if (showClothSec) {
    studioSectionHeader("Apparel", ctx.fontBold);
    if (!(flt && *flt) || containsCI("apparel", flt)) {
        static const char* kAp[4] = {"Activewear", "Swimwear", "Trunks", "None"};
        static const int kApMode[4] = {0, 1, 3, 2};
        float avail = ImGui::GetContentRegionAvail().x;
        float bw = std::floor((avail - 9.0f) / 4.0f);
        for (int b = 0; b < 4; ++b) {
            const int i = kApMode[b];
            if (b) ImGui::SameLine(0.0f, 3.0f);
            if (studioTabBtn(kAp[b], k.apparel == i, ImVec2(bw, 22.0f))) { k.apparel = i; anyCommit = true; }
        }
        ui20::colorProperty("Garment colour", &k.apparelColor.x);
    }

    studioSectionHeader("Outfit (CLO3D Atelier garments)", ctx.fontBold);
    if (!(flt && *flt) || containsCI("garment", flt) || containsCI("outfit", flt)) {
        auto& gs = body.garments();
        if (gs.empty()) {
            ImGui::TextColored(kColTextMuted, "No garments: run scripts/build_garment_library.sh");
        } else {
            ImGui::TextColored(kColTextMuted, "Pattern-built, sewn and XPBD-fitted in clo3d; bound to the body here.");
            static const std::map<std::string, std::string> kLabel = {
                {"tee", "Set-in sleeve T-shirt"}, {"blouse", "Blouse"}, {"jeans", "Jeans"}, {"denim_shorts", "Denim shorts"},
                {"boxer_shorts", "Boxer shorts"}, {"briefs", "Briefs"}, {"circle_skirt", "Half-circle skirt"},
                {"school_uniform", "School uniform (frock)"}};
            for (size_t i = 0; i < gs.size(); ++i) {
                BodyGarment& g = gs[i];
                ImGui::PushID(int(7000 + i));
                auto it = kLabel.find(g.name);
                bool v = g.visible;
                if (ImGui::Checkbox(it != kLabel.end() ? it->second.c_str() : g.name.c_str(), &v)) {
                    g.visible = v;
                    if (v && k.apparel == 0) k.apparel = 3;   // the painted tank would show under real garments
                    if (!body.enabled) body.enabled = true;
                    body.markGarmentsDirty();
                    anyCommit = true;
                }
                ImGui::SameLine(ImGui::GetContentRegionAvail().x - 40.0f);
                ui20::colorProperty("Colour##gc", &g.color.x);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Fabric colour (double-click the swatch row to reset)");
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) g.color = g.presetColor;
                ImGui::PopID();
            }
            if (ImGui::Button("Undress all", ImVec2(110.0f, 22.0f))) { for (auto& g : gs) g.visible = false; anyCommit = true; }
            ImGui::SameLine();
            ImGui::TextColored(kColTextMuted, "%.1f ms / pose", body.lastGarmentMs);
        }
    }
    } // end showClothSec

    if (showShapeSec) {
    studioSectionHeader("Deformation & Display", ctx.fontBold);
    if (!(flt && *flt) || containsCI("deform", flt)) {
        static const char* kDm[3] = {"Basic", "Pose Shapes", "HD Neural"};
        float avail = ImGui::GetContentRegionAvail().x;
        float bw = std::floor((avail - 6.0f) / 3.0f);
        for (int i = 0; i < 3; ++i) {
            if (i) ImGui::SameLine(0.0f, 3.0f);
            if (studioTabBtn(kDm[i], body.deformMode == i, ImVec2(bw, 22.0f))) body.deformMode = i;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("HD Neural: anatomy-aware pose deformation correction network");
    }
    bool sub = body.subdivide;
    if (bodyCheckbox("Smooth subdivision (27.5k verts)", &sub, flt)) { body.subdivide = sub; body.markShapeDirty(); }
    bodyCheckbox("Weld neck to body", &body.weldNeck, flt);
    bodyCheckbox("Fast body shading (interactive)", &body.fastShading, flt);
    bodyCheckbox("Studio floor", &body.showFloor, flt);
    if (!(flt && *flt)) {
        ImGui::TextColored(kColTextMuted, "pose %.1f ms  subdiv %.1f ms  upload %.1f ms  weld %.1f ms (%zu v)",
                           body.lastPoseMs, body.lastSubdivMs, body.lastUploadMs, body.lastWeldMs, body.neckWeldVertexCount());
        if (body.deformMode == 2) ImGui::TextColored(kColTextMuted, "Neural correction %.2f mm", body.zdecnMeanCorrectionMm);
    }
    } // end showShapeSec (Deformation & Display)
    ui.morphFilterMode = savedMorphFilter;
    gFilterMorphSliders = false;
}

#include "pose_ui.inl"

static void drawBodyPoseTab(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui,
                            const char* flt, bool& anyCommit) {
    BodySystem& body = *ctx.body;
    MotionPlayer& mp = body.motion;
    if (!(flt && *flt)) {
        drawPoseEditor(ctx, act, ui, anyCommit);   // Phase 20
        detail21::drawLimbs(ctx, act, ui, anyCommit);
    }

    // motions and poses are compact two-column icon lists (were walls of text buttons)
    studioSectionHeader("Motion Library", ctx.fontBold);
    if (ImGui::BeginTable("##motions", 2, ImGuiTableFlags_SizingStretchSame)) {
        if (!(flt && *flt) || containsCI("static", flt)) {
            ImGui::TableNextColumn();
            if (ui20::listRow(fbicon::kSquare, "Static pose", !mp.active(), "No motion: the pose stays as edited")) {
                mp.setClip(-1); mp.playing = false; anyCommit = true;
            }
        }
        for (size_t i = 0; i < mp.clips().size(); ++i) {
            const auto& c = mp.clips()[i];
            if (flt && *flt && !containsCI(c.name.c_str(), flt)) continue;
            ImGui::TableNextColumn();
            ImGui::PushID(int(i));
            if (ui20::listRow(fbicon::kFootprints, c.name.c_str(), mp.clip == int(i))) {
                mp.setClip(int(i));
                mp.playing = true;
                if (!body.enabled) { body.enabled = true; if (act.setBodyCamera) act.setBodyCamera(0); }
                if (ctx.studio) ctx.studio->physicsOn = true;   // hair follows the head with dynamics
                anyCommit = true;
                bodyCommit(act);
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (body.motionGraph.loaded() && !(flt && *flt && !containsCI("motion graph", flt))) {
        const bool mgOn = body.useMotionGraph;
        if (ui20::iconLabelButton(fbicon::kWaypoints, mgOn ? "Motion Graph Active" : "Motion State Machine", nullptr,
                                  "Open Blender/Unreal-style Motion Graph, BlendSpaces, and ZD-ECN State Machine", mgOn, ImVec2(-1.0f, 24.0f))) {
            body.useMotionGraph = true;
            mp.setClip(-1);
            mp.playing = false;
            body.motionGraph.playing = true;
            if (!body.enabled) { body.enabled = true; if (act.setBodyCamera) act.setBodyCamera(0); }
            ui.showAnimDock = true;
            ui.animEditor = 4;
            anyCommit = true;
            bodyCommit(act);
        }
    }
    if (mp.active() && !(flt && *flt)) {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 4.0f));
        if (ui20::iconButton(mp.playing ? fbicon::kPause : fbicon::kPlay, mp.playing ? "Pause" : "Play", "Space", nullptr, mp.playing, ui20::kDense)) mp.playing = !mp.playing;
        ImGui::SameLine();
        if (ui20::iconButton(fbicon::kRotateCcw, "Restart", nullptr, "Restart the motion from 0 s", false, ui20::kDense)) { mp.t = 0.0; mp.playing = true; }
        ImGui::SameLine();
        if (ui20::iconButton(fbicon::kRepeat, "Loop motion", nullptr, nullptr, mp.loop, ui20::kDense)) mp.loop = !mp.loop;
        ImGui::SameLine(0.0f, 6.0f);
        float tt = float(mp.t);
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::SliderFloat("##mtime", &tt, 0.0f, std::max(0.01f, mp.duration()), "%.2f s")) { mp.t = tt; body.markPoseDirty(); }
        ImGui::PopStyleVar();
        studioSlider("Speed", &mp.speed, 0.1f, 2.5f, 1.0f, "%.2fx", nullptr, ctx.fontMono);
        studioSlider("Intensity", &mp.intensity, 0.0f, 1.5f, 1.0f, "%.2f", nullptr, ctx.fontMono);
        studioSlider("Cross-fade", &mp.blendSec, 0.0f, 1.5f, 0.35f, "%.2f s", nullptr, ctx.fontMono);
        ImGui::Checkbox("Layer pose edits on motion", &body.layerPoseOnMotion);
        if (ctx.studio) { ImGui::SameLine(); ImGui::Checkbox("Hair dynamics", &ctx.studio->physicsOn); }
    }

    studioSectionHeader("Pose Presets", ctx.fontBold);
    if (ImGui::BeginTable("##poses", 2, ImGuiTableFlags_SizingStretchSame)) {
        const auto& names = posePresetNames();
        for (size_t i = 0; i < names.size(); ++i) {
            if (flt && *flt && !containsCI(names[i].c_str(), flt)) continue;
            ImGui::TableNextColumn();
            ImGui::PushID(int(i) + 1000);
            if (ui20::listRow(fbicon::kPersonStanding, names[i].c_str(), false)) {
                body.pose = posePreset(int(i));
                mp.setClip(-1);
                mp.playing = false;
                if (!body.enabled) { body.enabled = true; if (act.setBodyCamera) act.setBodyCamera(0); }
                anyCommit = true;
                bodyCommit(act);
                setStudioToast(ui, ("Pose: " + names[i]).c_str());
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (body.motionGraph.loaded() && !(flt && *flt && !containsCI("motion graph", flt))) {
        const bool mgOn = body.useMotionGraph;
        if (ui20::iconLabelButton(fbicon::kWaypoints, mgOn ? "Motion Graph Active" : "Motion State Machine", nullptr,
                                  "Open Blender/Unreal-style Motion Graph, BlendSpaces, and ZD-ECN State Machine", mgOn, ImVec2(-1.0f, 24.0f))) {
            body.useMotionGraph = true;
            mp.setClip(-1);
            mp.playing = false;
            body.motionGraph.playing = true;
            if (!body.enabled) { body.enabled = true; if (act.setBodyCamera) act.setBodyCamera(0); }
            ui.showAnimDock = true;
            ui.animEditor = 4;
            anyCommit = true;
            bodyCommit(act);
        }
    }

    studioSectionHeader("Joint Editor", ctx.fontBold);
    if (!(flt && *flt) || containsCI("joint", flt)) {
        struct Grp { const char* name; std::vector<int> joints; };
        static const Grp kGroups[7] = {{"Root", {0}},           {"Spine", {3, 6, 9}},         {"Head", {12, 15}},
                                       {"L Arm", {13, 16, 18, 20, 22}}, {"R Arm", {14, 17, 19, 21, 23}},
                                       {"L Leg", {1, 4, 7, 10}}, {"R Leg", {2, 5, 8, 11}}};
        float avail = ImGui::GetContentRegionAvail().x;
        float gw = std::floor((avail - 9.0f) / 4.0f);
        for (int g = 0; g < 7; ++g) {
            if (g % 4 != 0) ImGui::SameLine(0.0f, 3.0f);
            if (studioTabBtn(kGroups[g].name, ui.bodyJointGroup == g, ImVec2(gw, 22.0f))) ui.bodyJointGroup = g;
        }
        ui.bodyJointGroup = std::clamp(ui.bodyJointGroup, 0, 6);
        ImGui::Spacing();
        if (mp.active() && !body.layerPoseOnMotion)
            ImGui::TextColored(kColAccent, "A motion is driving the body: pick Static pose or enable layering.");
        static const char* kAx[3] = {"Pitch (X)", "Yaw (Y)", "Roll (Z)"};
        for (int j : kGroups[ui.bodyJointGroup].joints) {
            ImGui::TextColored(kColTextPrimary, "%s", smplJointName(j));
            glm::vec3 lo = jointLimitMinDeg(j), hi = jointLimitMaxDeg(j);
            for (int a = 0; a < 3; ++a) {
                if (lo[a] == hi[a]) continue;
                char lbl[48];
                std::snprintf(lbl, sizeof(lbl), "%s##j%d_%d", kAx[a], j, a);
                ImGui::PushID(5000 + j * 3 + a);
                float v = body.pose.e[j][a];
                if (studioSlider(kAx[a], &v, lo[a], hi[a], 0.0f, "%.0f deg", nullptr, ctx.fontMono)) body.pose.e[j][a] = v;
                if (ImGui::IsItemDeactivatedAfterEdit()) { anyCommit = true; bodyCommit(act); }
                ImGui::PopID();
            }
        }
        if (ui.bodyJointGroup == 0) {
            studioSlider("Body turn", &body.pose.e[0].y, -180.0f, 180.0f, 0.0f, "%.0f deg", nullptr, ctx.fontMono);
            ImGui::Checkbox("Ground lock (feet on floor)", &body.groundLock);
        }
        ImGui::Spacing();
        float hw = std::floor((avail - 6.0f) / 3.0f);
        if (ImGui::Button("Mirror L > R", ImVec2(hw, 22.0f))) { mirrorPose(body.pose, true); anyCommit = true; }
        ImGui::SameLine(0.0f, 3.0f);
        if (ImGui::Button("Mirror R > L", ImVec2(hw, 22.0f))) { mirrorPose(body.pose, false); anyCommit = true; }
        ImGui::SameLine(0.0f, 3.0f);
        if (ImGui::Button("Reset group", ImVec2(hw, 22.0f))) {
            for (int j : kGroups[ui.bodyJointGroup].joints) body.pose.e[j] = glm::vec3(0.0f);
            anyCommit = true;
        }
        // ---- Phase 16 rigging tools ----
        studioSectionHeader("Rig Tools", ctx.fontBold);
        ImGui::Checkbox("Skeleton overlay", &ui.showSkeleton);
        ImGui::SameLine();
        ImGui::Checkbox("IK on hands & feet", &ui.ikMode);
        if (ImGui::Button("Reset to rest pose", ImVec2(hw * 1.5f, 22.0f))) { body.pose = BodyPoseEuler{}; anyCommit = true; }
        ImGui::SameLine(0.0f, 3.0f);
        if (ImGui::Button("Relaxed stand", ImVec2(hw * 1.5f, 22.0f))) { body.pose = posePreset(2); anyCommit = true; }
        // skin-weight heat map of the selected joint (or none)
        {
            const char* cur = body.weightViz() >= 0 ? smplJointName(body.weightViz()) : "Off";
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::BeginCombo("Skin weights", cur)) {
                if (ImGui::Selectable("Off", body.weightViz() < 0)) body.setWeightViz(-1);
                for (int j = 0; j < kBodyJoints; ++j)
                    if (ImGui::Selectable(smplJointName(j), body.weightViz() == j)) body.setWeightViz(j);
                ImGui::EndCombo();
            }
            if (ui.selJoint >= 0) { ImGui::SameLine(); if (ImGui::SmallButton("Show selected")) body.setWeightViz(ui.selJoint); }
        }
        ImGui::SetNextItemWidth(150.0f);
        ImGui::InputText("##posename", ui.poseName, sizeof(ui.poseName));
        uiProbeNote("Pose name");
        ImGui::SameLine();
        if (ImGui::Button("Save pose") && !ui.poseDir.empty()) {
            const bool ok = body.savePose(ui.poseDir + "/" + ui.poseName + ".json");
            setStudioToast(ui, ok ? "Pose saved" : "Pose save failed");
        }
        ImGui::SameLine();
        if (ImGui::Button("Load pose") && !ui.poseDir.empty()) {
            const bool ok = body.loadPose(ui.poseDir + "/" + ui.poseName + ".json");
            setStudioToast(ui, ok ? "Pose loaded" : "No pose with that name");
            anyCommit |= ok;
        }
    }
}
