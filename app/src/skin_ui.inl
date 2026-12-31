// CC4 SkinGen & EyeGen procedural layered generators + unified material studio.
// Included by CharacterCreatorUI.cpp after pictograms.inl.

static void drawEyeGenControls(CharacterCreatorContext& ctx, CharacterCreatorActions& act,
                               CharacterCreatorUIState& ui, bool& anyCommit) {
    if (!ctx.eyeBuilder) return;
    EyeBuilderState& eb = *ctx.eyeBuilder;
    auto syncEye = [&](bool enable) {
        if (enable) eb.useProceduralEye = true;
        eb.dirty = true;
        if (eb.useProceduralEye && ctx.eye) {
            ctx.eye->irisTint = glm::vec3(1.0f);
            ctx.eye->irisBrightness = std::max(ctx.eye->irisBrightness, 1.05f);
        }
        if (act.bakeProceduralEye) act.bakeProceduralEye();
    };

    studioSectionHeader("EyeGen Procedural (From Scratch)", ctx.fontBold);
    if (ui20::badgePill("egScratch", fbicon::kWandSparkles, "Scratch Eye",
                        "Create custom procedural eyes (iris fibres, crypts, collarette, sclera veins) without photo textures",
                        eb.useProceduralEye)) {
        syncEye(true);
        anyCommit = true;
        setStudioToast(ui, "EyeGen: procedural iris activated");
    }
    ImGui::SameLine(0.0f, 4.0f);
    if (ui20::badgePill("egSave", fbicon::kSave, "Save Eye",
                        "Save this custom eye asset into Parts Library to drag onto any head", false)) {
        ui.pendingSavePartKind = "eye";
        std::snprintf(ui.newPartName, sizeof(ui.newPartName), "Custom Eye");
        ui.showSavePartModal = true;
    }
    ImGui::SameLine(0.0f, 6.0f);
    if (ImGui::Checkbox("Procedural", &eb.useProceduralEye)) syncEye(eb.useProceduralEye);

    struct EyeSwatch { const char* name; glm::vec3 base, outer, col; };
    static const EyeSwatch kSw[6] = {
        {"Hazel",      {0.44f, 0.34f, 0.16f}, {0.20f, 0.16f, 0.09f}, {0.66f, 0.50f, 0.24f}},
        {"Emerald",    {0.22f, 0.68f, 0.46f}, {0.09f, 0.34f, 0.24f}, {0.85f, 0.70f, 0.32f}},
        {"Sapphire",   {0.22f, 0.48f, 0.78f}, {0.10f, 0.22f, 0.42f}, {0.68f, 0.76f, 0.84f}},
        {"Amber",      {0.68f, 0.44f, 0.14f}, {0.34f, 0.20f, 0.08f}, {0.86f, 0.66f, 0.26f}},
        {"Dark Brown", {0.22f, 0.14f, 0.09f}, {0.11f, 0.07f, 0.05f}, {0.38f, 0.24f, 0.15f}},
        {"Ice Grey",   {0.52f, 0.58f, 0.64f}, {0.24f, 0.28f, 0.34f}, {0.72f, 0.74f, 0.70f}}
    };
    const float sw = std::max(22.0f, std::floor((ImGui::GetContentRegionAvail().x - 15.0f) / 6.0f));
    for (int i = 0; i < 6; ++i) {
        if (i > 0) ImGui::SameLine(0.0f, 3.0f);
        ImGui::PushID(880 + i);
        if (ImGui::ColorButton("##esw", ImVec4(kSw[i].base.r, kSw[i].base.g, kSw[i].base.b, 1.0f),
                               ImGuiColorEditFlags_NoTooltip, ImVec2(sw, 18.0f))) {
            eb.irisBaseColor = kSw[i].base;
            eb.irisOuterColor = kSw[i].outer;
            eb.collaretteColor = kSw[i].col;
            syncEye(true);
            anyCommit = true;
        }
        ui20::tip(kSw[i].name, nullptr, "Bake procedural iris with this base colour");
        ImGui::PopID();
    }

    bool ec = false;
    if (ui20::colorProperty("Iris Inner Color", &eb.irisBaseColor.r, &ec)) syncEye(true);
    if (ui20::colorProperty("Iris Outer Color", &eb.irisOuterColor.r, &ec)) syncEye(true);
    if (ui20::colorProperty("Collarette Color", &eb.collaretteColor.r, &ec)) syncEye(true);
    if (ui20::colorProperty("Sclera Tint", &eb.scleraColor.r, &ec)) syncEye(true);
    auto eSlide = [&](const char* lbl, float* vp, float lo, float hi, float defV) {
        if (studioSlider(lbl, vp, lo, hi, defV, "%.2f", nullptr, ctx.fontMono)) syncEye(true);
        if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
    };
    eSlide("Crypt Depth",     &eb.cryptDepth,     0.0f, 1.0f, 0.45f);
    eSlide("Iris Fibres",     &eb.fibreDensity,   0.3f, 2.5f, 1.0f);
    eSlide("Limbal Width",    &eb.limbalWidth,    0.05f, 0.55f, 0.22f);
    eSlide("Pupil Radius UV", &eb.pupilRadius,    0.04f, 0.14f, 0.088f);
    eSlide("Sclera Veins",    &eb.scleraVeins,    0.0f, 1.0f, 0.28f);
    if (ec) anyCommit = true;
}

static void drawSkinGenTab(CharacterCreatorContext& ctx, CharacterCreatorActions& act,
                           CharacterCreatorUIState& ui, const char* flt, bool& anyCommit) {
    const bool searching = (flt && *flt);
    SkinBuilderState* sb = ctx.skinBuilder;

    auto triggerBake = [&]() {
        if (!sb) return;
        sb->dirty = true;
        if (act.bakeProceduralSkin) act.bakeProceduralSkin();
        anyCommit = true;
    };

    if (!searching && sb) {
        if (ui20::badgePill("sgScratch", fbicon::kWandSparkles, "Scratch",
                            "Create procedural human skin from scratch (non-photo base tone + editable micro-detail stack)",
                            sb->useProceduralBase)) {
            sb->useProceduralBase = true;
            if (sb->layers.empty()) sb->layers = defaultSkinLayers();
            triggerBake();
            setStudioToast(ui, "SkinGen: procedural base created from scratch");
        }
        ImGui::SameLine(0.0f, 3.0f);
        if (ui20::badgePill("sgBake", fbicon::kRefreshCw, "Bake",
                            "Re-bake procedural SkinGen layer stack into RGBA8 face/head atlas and sync body",
                            sb->dirty)) {
            triggerBake();
        }
        ImGui::SameLine(0.0f, 3.0f);
        if (ui20::badgePill("sgSync", fbicon::kLink, "Sync",
                            "Automatically match full-body skin tone, freckles, moles and pores to Face Skin",
                            sb->syncBodySkin)) {
            sb->syncBodySkin = !sb->syncBodySkin;
            if (sb->syncBodySkin && ctx.body) {
                syncSkinBuilderToBody(*sb, ctx.body->look);
                if (act.bodyChanged) act.bodyChanged();
            }
        }
        ImGui::SameLine(0.0f, 3.0f);
        if (ui20::badgePill("sgSave", fbicon::kSave, "Save",
                            "Save this procedural skin & material setup as a draggable Custom Part asset",
                            false)) {
            ui.pendingSavePartKind = "skin";
            std::snprintf(ui.newPartName, sizeof(ui.newPartName), "Custom Skin");
            ui.showSavePartModal = true;
        }
        ImGui::Spacing();
    }

    if (sb && !searching) {
        studioSectionHeader("SkinGen Base & Fitzpatrick Tone", ctx.fontBold);
        int mode = sb->useProceduralBase ? 1 : 0;
        static const ui20::Seg kModes[2] = {
            {nullptr, "Photo Atlas", "Use subject photo-derived / custom skin texture", nullptr},
            {nullptr, "SkinGen Procedural", "Generate clean procedural multi-layer human skin", nullptr}
        };
        const float sw = std::floor((ImGui::GetContentRegionAvail().x - 3.0f) * 0.5f);
        if (ui20::segmented("##skinMode", &mode, kModes, 2, ui20::kDense, sw)) {
            sb->useProceduralBase = (mode == 1);
            if (sb->useProceduralBase) {
                if (sb->layers.empty()) sb->layers = defaultSkinLayers();
                triggerBake();
            } else if (act.applySkinAtlasPreset && ctx.skin) {
                act.applySkinAtlasPreset(ctx.skin->skinAtlasPreset);
            }
        }

        struct ToneSwatch { const char* name; glm::vec3 rgb; };
        static const ToneSwatch kTones[7] = {
            {"Fair Ivory",     {0.86f, 0.72f, 0.64f}},
            {"Light Rosy",     {0.82f, 0.65f, 0.56f}},
            {"Warm Olive",     {0.75f, 0.57f, 0.45f}},
            {"Golden Tan",     {0.66f, 0.47f, 0.35f}},
            {"Caramel",        {0.54f, 0.37f, 0.26f}},
            {"Deep Umber",     {0.38f, 0.24f, 0.16f}},
            {"Rich Ebony",     {0.24f, 0.15f, 0.10f}}
        };
        ImGui::TextColored(kColTextMuted, "Skin Tone Palette");
        const float swatchW = std::max(20.0f, std::floor((ImGui::GetContentRegionAvail().x - 18.0f) / 7.0f));
        for (int t = 0; t < 7; ++t) {
            if (t > 0) ImGui::SameLine(0.0f, 3.0f);
            ImGui::PushID(700 + t);
            ImVec4 c(kTones[t].rgb.r, kTones[t].rgb.g, kTones[t].rgb.b, 1.0f);
            if (ImGui::ColorButton("##tone", c, ImGuiColorEditFlags_NoTooltip, ImVec2(swatchW, 18.0f))) {
                sb->baseTone = kTones[t].rgb;
                sb->useProceduralBase = true;
                if (sb->layers.empty()) sb->layers = defaultSkinLayers();
                triggerBake();
            }
            ui20::tip(kTones[t].name, nullptr, "Apply base tone & bake procedural SkinGen map");
            ImGui::PopID();
        }
        bool toneCommit = false;
        if (ui20::colorProperty("Base Tone", &sb->baseTone.r, &toneCommit)) {
            sb->useProceduralBase = true;
            sb->dirty = true;
        }
        if (toneCommit) anyCommit = true;

        // SkinGen Layer Stack placed immediately after Base Tone for instant workflow access
        studioSectionHeader("SkinGen Layer Stack", ctx.fontBold);
        if (ui20::badgePill("sgAdd", fbicon::kPlus, "Layer", "Add a procedural SkinGen detail layer (pores, freckles, moles, blush, lines...)", false)) {
            ImGui::OpenPopup("##sgAddLayer");
        }
        if (ImGui::BeginPopup("##sgAddLayer")) {
            struct AddOpt { const char* kind; const char* title; glm::vec3 col; float op; };
            static const AddOpt kOpts[9] = {
                {"pores", "Epidermal Pores", {0.42f, 0.28f, 0.24f}, 0.45f},
                {"freckles", "Freckle Scatter", {0.44f, 0.24f, 0.16f}, 0.35f},
                {"blush", "Cheek & Nose Blush", {0.78f, 0.34f, 0.32f}, 0.32f},
                {"under_eye", "Under-Eye Shading", {0.58f, 0.44f, 0.40f}, 0.26f},
                {"lip_vermilion", "Lip Vermilion Tint", {0.64f, 0.26f, 0.27f}, 0.65f},
                {"moles", "Natural Moles", {0.22f, 0.13f, 0.09f}, 0.55f},
                {"age_lines", "Fine Wrinkles / Lines", {0.36f, 0.24f, 0.20f}, 0.30f},
                {"blemish", "Skin Imperfections", {0.68f, 0.36f, 0.30f}, 0.24f},
                {"body_hair", "Peach Fuzz / Perimeter", {0.38f, 0.28f, 0.22f}, 0.30f}
            };
            for (const auto& o : kOpts) {
                if (ImGui::MenuItem(o.title)) {
                    SkinLayer nl;
                    nl.id = std::string("layer_") + o.kind + "_" + std::to_string(sb->layers.size() + 1);
                    nl.name = o.title;
                    nl.kind = o.kind;
                    nl.visible = true;
                    nl.opacity = o.op;
                    nl.scale = 1.0f;
                    nl.seed = 17 + int(sb->layers.size()) * 13;
                    nl.color = o.col;
                    sb->layers.push_back(nl);
                    ui.selectedSkinLayer = int(sb->layers.size()) - 1;
                    sb->useProceduralBase = true;
                    triggerBake();
                }
            }
            ImGui::EndPopup();
        }
        const int nL = int(sb->layers.size());
        if (nL > 0) {
            ui.selectedSkinLayer = std::clamp(ui.selectedSkinLayer, 0, nL - 1);
            ImGui::SameLine(0.0f, 4.0f);
            if (ui20::miniIconBadge("sgUp", fbicon::kChevronUp, "Move layer up", false, 20.0f) && ui.selectedSkinLayer > 0) {
                std::swap(sb->layers[size_t(ui.selectedSkinLayer)], sb->layers[size_t(ui.selectedSkinLayer - 1)]);
                ui.selectedSkinLayer--;
                triggerBake();
            }
            ImGui::SameLine(0.0f, 2.0f);
            if (ui20::miniIconBadge("sgDn", fbicon::kChevronDown, "Move layer down", false, 20.0f) && ui.selectedSkinLayer + 1 < nL) {
                std::swap(sb->layers[size_t(ui.selectedSkinLayer)], sb->layers[size_t(ui.selectedSkinLayer + 1)]);
                ui.selectedSkinLayer++;
                triggerBake();
            }
            ImGui::SameLine(0.0f, 2.0f);
            if (ui20::miniIconBadge("sgDup", fbicon::kCopy, "Duplicate selected layer", false, 20.0f)) {
                SkinLayer cp = sb->layers[size_t(ui.selectedSkinLayer)];
                cp.id += "_copy";
                cp.name += " Copy";
                cp.seed += 7;
                sb->layers.insert(sb->layers.begin() + ui.selectedSkinLayer + 1, cp);
                ui.selectedSkinLayer++;
                triggerBake();
            }
            ImGui::SameLine(0.0f, 2.0f);
            if (ui20::miniIconBadge("sgDel", fbicon::kTrash2, "Delete selected layer", false, 20.0f) &&
                !sb->layers[size_t(ui.selectedSkinLayer)].locked) {
                sb->layers.erase(sb->layers.begin() + ui.selectedSkinLayer);
                ui.selectedSkinLayer = std::clamp(ui.selectedSkinLayer, 0, std::max(0, int(sb->layers.size()) - 1));
                triggerBake();
            }
        }

        ImGui::PushStyleColor(ImGuiCol_ChildBg, kColBaseBg);
        const float stackH = std::min(148.0f, std::max(54.0f, float(sb->layers.size()) * 22.0f + 8.0f));
        if (ImGui::BeginChild("##SkinLayerList", ImVec2(-1.0f, stackH), true)) {
            for (int li = 0; li < int(sb->layers.size()); ++li) {
                auto& ly = sb->layers[size_t(li)];
                const bool sel = (ui.selectedSkinLayer == li);
                ImGui::PushID(li);
                if (ui20::miniIconBadge("vis", ly.visible ? fbicon::kEye : fbicon::kEyeOff,
                                        ly.visible ? "Hide layer" : "Show layer", ly.visible, 18.0f)) {
                    ly.visible = !ly.visible;
                    sb->useProceduralBase = true;
                    triggerBake();
                }
                ImGui::SameLine(0.0f, 3.0f);
                if (ui20::miniIconBadge("lock", ly.locked ? fbicon::kLock : fbicon::kLockOpen,
                                        ly.locked ? "Unlock layer" : "Lock layer", ly.locked, 18.0f)) {
                    ly.locked = !ly.locked;
                }
                ImGui::SameLine(0.0f, 5.0f);
                ImVec2 dp = ImGui::GetCursorScreenPos();
                ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(dp.x + 5.0f, dp.y + 9.0f), 4.5f,
                    IM_COL32(int(ly.color.r * 255), int(ly.color.g * 255), int(ly.color.b * 255), 255));
                ImGui::Dummy(ImVec2(12.0f, 18.0f));
                ImGui::SameLine(0.0f, 4.0f);
                char rowLbl[128];
                std::snprintf(rowLbl, sizeof(rowLbl), "%s  (%d%%)##row", ly.name.c_str(), int(std::lround(ly.opacity * 100.0f)));
                ImGui::PushStyleColor(ImGuiCol_Header, kColAccentSoft);
                if (ImGui::Selectable(rowLbl, sel, 0, ImVec2(0.0f, 18.0f))) ui.selectedSkinLayer = li;
                ImGui::PopStyleColor();
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();

        if (ui.selectedSkinLayer >= 0 && ui.selectedSkinLayer < int(sb->layers.size())) {
            auto& ly = sb->layers[size_t(ui.selectedSkinLayer)];
            ImGui::TextColored(kColAccent, "Selected Layer: %s", ly.name.c_str());
            if (ly.locked) ImGui::BeginDisabled(true);
            bool colC = false;
            if (ui20::colorProperty("Layer Color", &ly.color.r, &colC)) {
                sb->useProceduralBase = true;
                sb->dirty = true;
            }
            if (colC) anyCommit = true;
            if (studioSlider("Layer Opacity", &ly.opacity, 0.0f, 1.0f, 0.5f, "%.2f", nullptr, ctx.fontMono)) {
                sb->useProceduralBase = true;
                sb->dirty = true;
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
            if (studioSlider("Feature Scale", &ly.scale, 0.3f, 2.5f, 1.0f, "%.2f", nullptr, ctx.fontMono)) {
                sb->useProceduralBase = true;
                sb->dirty = true;
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
            float seedF = float(ly.seed);
            if (studioSlider("Pattern Seed", &seedF, 1.0f, 200.0f, 17.0f, "%.0f", nullptr, ctx.fontMono)) {
                ly.seed = int(std::lround(seedF));
                sb->useProceduralBase = true;
                sb->dirty = true;
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
            if (ly.locked) ImGui::EndDisabled();
        }
    }

    if (ctx.skin && (searching || ImGui::CollapsingHeader("PBR Surface, Subsurface & Tone Grading", ImGuiTreeNodeFlags_DefaultOpen))) {
        auto& sg = *ctx.skin;
        auto trackSkin = [&](const char* lbl, float* v, float mn, float mx, float defVal, const char* fmt) {
            if (studioSlider(lbl, v, mn, mx, defVal, fmt, flt, ctx.fontMono)) {
                if (sb && sb->syncBodySkin && ctx.body) {
                    ctx.body->look.melanin = std::clamp(sg.melaninShift * 0.8f, -0.5f, 1.0f);
                    ctx.body->look.euPheo = std::clamp(sg.hemoglobinWarmth * 0.6f, -0.8f, 0.8f);
                }
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
        };
        if (!searching) {
            if (ctx.enablePoreNormal) ImGui::Checkbox("Micro-Pore Relief", ctx.enablePoreNormal);
            ImGui::SameLine(0.0f, 12.0f);
            if (ctx.enableSSS) ImGui::Checkbox("Subsurface", ctx.enableSSS);
            ImGui::TextColored(kColTextMuted, "Realistic Skin Finish");
            const float fw = std::max(54.0f, std::floor((ImGui::GetContentRegionAvail().x - 8.0f) / 3.0f));
            for (size_t fi = 0; fi < kRealisticSkinFinishes.size(); ++fi) {
                const auto& fp = kRealisticSkinFinishes[fi];
                if (fi % 3 != 0) ImGui::SameLine(0.0f, 4.0f);
                const bool fSel = std::abs(sg.roughnessScale - fp.roughnessScale) < 0.01f &&
                                  std::abs(sg.vellusSheen - fp.vellusSheen) < 0.01f &&
                                  std::abs(sg.strainWrinkleGain - fp.strainWrinkleGain) < 0.01f &&
                                  std::abs(sg.subsurfaceTranslucency - fp.subsurfaceTranslucency) < 0.01f;
                if (studioTabBtn(fp.label, fSel, ImVec2(fw, 20.0f), ctx.fontSemibold)) {
                    applyRealisticSkinFinish(fp, sg);
                    if (ctx.body) {
                        auto& bl = ctx.body->look;
                        bl.roughness = fp.roughnessScale * 0.92f;
                        bl.oiliness = fp.oiliness;
                        bl.sss = fp.sssStrength;
                        bl.vellusSheen = fp.vellusSheen;
                        bl.microRelief = std::clamp(fp.poreStrength * 1.65f, 0.35f, 1.5f);
                        bl.stretchWrinkle = std::clamp(fp.strainWrinkleGain, 0.3f, 1.5f);
                    }
                    anyCommit = true;
                    setStudioToast(ui, (std::string("Skin finish: ") + fp.label).c_str());
                }
                ui20::tip(fp.label, nullptr, fp.tooltip);
            }
        }
        if (ctx.generatedSkin) {
            trackSkin("Photo Marks",          &sg.photoMarks,         0.0f, 2.0f, 1.0f,  "%.2f");
            bool ph = sg.photoSkin >= 0.5f;
            if (!searching && ImGui::Checkbox("Use the photograph as skin", &ph)) { sg.photoSkin = ph ? 1.0f : 0.0f; anyCommit = true; }
            if (!searching) ui20::tip("Use the photograph as skin", nullptr, "Off: clean generated skin with this person's tone, moles and marks. On: the photograph projected on the head");
        }
        trackSkin("Melanin Tone Shift",       &sg.melaninShift,      -0.5f, 0.5f, 0.0f,  "%.2f");
        trackSkin("Hemoglobin Warmth",        &sg.hemoglobinWarmth,  -0.5f, 0.5f, 0.02f, "%.2f");
        trackSkin("Undertone (Olive..Gold)",  &sg.undertoneShift,    -0.5f, 0.5f, 0.0f,  "%.2f");
        trackSkin("Brightness",               &sg.brightness,         0.7f, 1.4f, 1.0f,  "%.2f");
        trackSkin("Contrast",                 &sg.contrast,           0.7f, 1.4f, 1.02f, "%.2f");
        trackSkin("Shadow Lift",              &sg.shadowLift,         0.0f, 1.0f, 0.22f, "%.2f");
        trackSkin("Pore Micro-Relief",        &sg.poreStrength,       0.0f, 1.5f, 0.42f, "%.2f");
        trackSkin("Surface Roughness",        &sg.roughnessScale,     0.6f, 1.5f, 1.08f, "%.2f");
        trackSkin("Specular Balance",         &sg.specScale,          0.2f, 1.6f, 0.72f, "%.2f");
        trackSkin("T-Zone Oiliness",          &sg.oiliness,           0.0f, 1.0f, 0.14f, "%.2f");
        trackSkin("Subsurface Scatter",       &sg.sssStrength,        0.0f, 2.0f, 1.08f, "%.2f");
        trackSkin("Under-Eye Concealer",      &sg.underEyeConcealer,  0.0f, 1.0f, 0.50f, "%.2f");
        trackSkin("Cheek Blush",              &sg.blushStrength,      0.0f, 1.0f, 0.12f, "%.2f");
        trackSkin("Ear Tone Harmonize",       &sg.earToneMatch,       0.0f, 1.0f, 0.38f, "%.2f");
        trackSkin("Ear Translucency",         &sg.earTranslucency,    0.0f, 2.0f, 1.05f, "%.2f");
        trackSkin("Ear Cavity AO",            &sg.earCavityAO,        0.2f, 1.8f, 1.24f, "%.2f");
        trackSkin("Vellus Peach-Fuzz",        &sg.vellusSheen,        0.0f, 1.5f, 0.45f, "%.2f");
        trackSkin("Elasticity Wrinkles",      &sg.strainWrinkleGain,  0.0f, 2.0f, 0.75f, "%.2f");
        trackSkin("Micro-Roughness Breakup",  &sg.microRoughnessBreakup, 0.0f, 1.5f, 0.45f, "%.2f");
        trackSkin("Thin-Tissue Translucency", &sg.subsurfaceTranslucency, 0.0f, 2.0f, 1.00f, "%.2f");
    }

    if (ctx.body && (searching || ImGui::CollapsingHeader("Full-Body Skin Continuity"))) {
        auto trackBodySkin = [&](const char* lbl, float* v, float mn, float mx, float defVal) {
            if (studioSlider(lbl, v, mn, mx, defVal, "%.2f", flt, ctx.fontMono)) {
                ctx.dirtyAppearance = true;
                if (act.bodyChanged) act.bodyChanged();
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
        };
        trackBodySkin("Body Melanin",      &ctx.body->look.melanin,     -0.5f, 1.2f, 0.0f);
        trackBodySkin("Body Freckles",     &ctx.body->look.freckles,     0.0f, 1.5f, 0.0f);
        trackBodySkin("Body Moles",        &ctx.body->look.moles,        0.0f, 1.5f, 0.0f);
        trackBodySkin("Body Hair Density", &ctx.body->look.hairDensity,  0.0f, 1.5f, 0.25f);
        trackBodySkin("Body Micro Relief", &ctx.body->look.microRelief,  0.0f, 2.0f, 0.8f);
    }

    if (ctx.lipDental && (searching || ImGui::CollapsingHeader("Lips & Teeth Material"))) {
        auto& ld = *ctx.lipDental;
        auto trackLD = [&](const char* lbl, float* v, float mn, float mx, float defVal) {
            if (studioSlider(lbl, v, mn, mx, defVal, "%.2f", flt, ctx.fontMono)) {}
            if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
        };
        if (searchShows("Lip Tint", flt)) ui20::colorProperty("Lip tint", &ld.lipTintColor.r);
        trackLD("Lip Tint Opacity",  &ld.lipTintStrength, 0.0f, 1.0f, 0.10f);
        trackLD("Lip Roughness",     &ld.lipRoughness,    0.12f, 0.75f, 0.42f);
        trackLD("Lip Wetline Sheen", &ld.lipWetline,      0.0f, 1.0f, 0.16f);
        trackLD("Teeth Whiteness",   &ld.teethWhiteness,  0.6f, 1.5f, 1.02f);
        trackLD("Gum Pinkness",      &ld.gumPinkness,     0.5f, 1.5f, 1.0f);
    }

    if (!searching && (!sb || !sb->useProceduralBase) && ctx.skin && ImGui::CollapsingHeader("Photo Skin Presets")) {
        static const char* kAtlases[5] = {"Default", "Natural Clean", "Warm Studio", "Fair Matte", "Custom Path..."};
        const float aw = std::floor((ImGui::GetContentRegionAvail().x - 4.0f) * 0.5f);
        for (int i = 0; i < 5; ++i) {
            if (i % 2) ImGui::SameLine(0.0f, 4.0f);
            bool sel = (ctx.skin->skinAtlasPreset == i);
            if (studioTabBtn(kAtlases[i], sel, ImVec2(aw, 22.0f), ctx.fontSemibold)) {
                if (i == 4) ui.showImportSkinModal = true;
                else if (act.applySkinAtlasPreset) act.applySkinAtlasPreset(i);
            }
        }
    }
}
