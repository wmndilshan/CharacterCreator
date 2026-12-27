// The Makeup page of the inspector: foundation with concealer, eyes, blush and lips. The cards are pictures of this character
// wearing the style in the colours chosen now. Layout after the makeup panel of Humanoit (MIT, docs/third-party.md).
// Included by CharacterCreatorUI.cpp. Buttons run the same typed command as the agent (face.makeup, DetailOps.cpp).

static bool hasText(const char* s, const std::string& low) {      // the filter: every word may stand anywhere
    std::string t = s;
    for (char& c : t) c = char(std::tolower((unsigned char)c));
    return t.find(low) != std::string::npos;
}

static void drawMakeupTab(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, bool& anyCommit) {
    if (!ctx.makeup) return;
    MakeupParams& m = *ctx.makeup;
    static char filter[48] = {};
    const float w2 = std::floor((ImGui::GetContentRegionAvail().x - 4.0f) / 2.0f);
    if (ui20::iconLabelButton(fbicon::kSparkles, "Default makeup", nullptr, "A light everyday look: even skin, a fine line, a little colour", false, ImVec2(w2, 0.0f)))
        detail21::run(ctx, act, ui, "face.makeup", {{"look", "default"}}, anyCommit);
    ImGui::SameLine(0.0f, 4.0f);
    if (ui20::iconLabelButton(fbicon::kEraser, "Remove all", nullptr, "Bare skin; the chosen colours and values are kept", false, ImVec2(w2, 0.0f)))
        detail21::run(ctx, act, ui, "face.makeup", {{"look", "none"}}, anyCommit);
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##MakeupFilter", "Filter makeup", filter, sizeof(filter));
    uiProbeNote("Filter makeup");
    std::string q = filter;
    for (char& c : q) c = char(std::tolower((unsigned char)c));

    static const char* kTitle[] = {"Foundation", "Eyes", "Blush", "Lips"};
    for (int k = 0; k < int(MakeupPart::Count); ++k) {
        const auto part = MakeupPart(k);
        const auto& S = makeupStyles(part);
        const bool whole = q.empty() || hasText(kTitle[k], q);
        bool some = whole;
        for (const auto& s : S) some |= hasText(s.label, q);
        for (const auto& f : makeupFields()) some |= f.part == part && hasText(f.label, q);
        if (!some) continue;
        ImGui::PushID(k);
        studioSectionHeader(kTitle[k], ctx.fontBold);
        int& style = makeupStyle(m, part);
        if (part == MakeupPart::Foundation) {
            if (whole) {
                bool on = style != 0;
                if (ImGui::Checkbox("Apply foundation", &on)) detail21::run(ctx, act, ui, "face.makeup", {{"foundation", on ? "natural" : "none"}}, anyCommit);
                ImGui::SameLine();
                bool own = m.foundationMatch != 0;
                if (ImGui::Checkbox("Match my skin", &own)) detail21::run(ctx, act, ui, "face.makeup", {{"foundation_match", own}}, anyCommit);
                ui20::tip("Match my skin", nullptr, "The person's own skin colour, only more even");
                // the palette: undertone from rosy to golden down, light to deep across
                const auto P = foundationPalette();
                const float cw = std::floor((ImGui::GetContentRegionAvail().x - 12.0f) / 7.0f);
                for (int i = 0; i < int(P.size()); ++i) {
                    if (i % 7) ImGui::SameLine(0.0f, 2.0f);
                    ImGui::PushID(100 + i);
                    const glm::vec3& c = P[size_t(i)];
                    const bool sel = !m.foundationMatch && glm::length(c - m.foundationColor) < 0.004f;
                    if (ImGui::ColorButton("##shade", ImVec4(c.r, c.g, c.b, 1.0f), ImGuiColorEditFlags_NoAlpha, ImVec2(cw, 15.0f)))
                        detail21::run(ctx, act, ui, "face.makeup", {{"foundation", "natural"}, {"colors", {{"foundation_color", {c.r, c.g, c.b}}}}}, anyCommit);
                    uiProbeNote("Foundation shade");
                    if (sel) ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), kU32Accent, 2.0f, 0, 2.0f);
                    ImGui::PopID();
                }
            }
        } else {
            const float cw = std::floor((ImGui::GetContentRegionAvail().x - 8.0f) / 3.0f);
            int col = 0;
            for (int i = 0; i < int(S.size()); ++i) {
                if (!whole && !hasText(S[size_t(i)].label, q)) continue;
                if (col++ % 3) ImGui::SameLine(0.0f, 4.0f);
                if (previewCard(ctx, 2600 + k * 20 + i, std::string("makeup/") + makeupPartId(part) + "/" + S[size_t(i)].id, 0, S[size_t(i)].label, S[size_t(i)].help, style == i, cw, true))
                    detail21::run(ctx, act, ui, "face.makeup", {{makeupPartId(part), S[size_t(i)].id}}, anyCommit);
            }
        }
        if (whole || std::any_of(makeupFields().begin(), makeupFields().end(), [&](const MakeupField& f) { return f.part == part && hasText(f.label, q); })) {
            ImGui::BeginDisabled(style == 0);
            for (const auto& c : makeupColours()) if (c.part == part) {
                bool done = false;
                if (ui20::colorProperty(c.label, &(m.*(c.ptr)).r, &done) && part == MakeupPart::Foundation) m.foundationMatch = 0;
                anyCommit |= done;
            }
            static const MakeupParams def;
            for (const auto& f : makeupFields()) if (f.part == part && (whole || hasText(f.label, q))) {
                studioSlider(f.label, &(m.*(f.ptr)), f.lo, f.hi, def.*(f.ptr), "%.2f", nullptr, ctx.fontMono);
                detail21::dragged(anyCommit);
            }
            ImGui::EndDisabled();
        }
        ImGui::PopID();
    }
}
