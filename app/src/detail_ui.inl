// Panels of the detail tools: eye motion and gaze, eyelashes, teeth chart and smile, face markers, hands and feet, fabric
// by region, and the height ruler. Included by CharacterCreatorUI.cpp after mesh_editor_ui.inl. Buttons run the same typed
// commands as the agent (DetailOps.cpp); sliders edit the same state directly and make one undo step per drag.

namespace detail21 {

static bool run(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, const char* op, const nlohmann::json& args, bool& anyCommit) {
    const DetailOpResult r = detailApply(ctx, act, ui, op, args);
    if (!r.ok) setStudioToast(ui, r.message.c_str(), 4.0f);
    else if (!r.read) anyCommit = true;
    return r.ok;
}
static bool dragged(bool& anyCommit) { const bool e = ImGui::IsItemDeactivatedAfterEdit(); anyCommit |= e; return e; }

// a row of equal chips; returns the one that was clicked, -1 = none
template <class Name, class Tip> static int chips(const char* id, int n, int perRow, int current, Name name, Tip tip) {
    int hit = -1;
    ImGui::PushID(id);
    const float w = std::floor((ImGui::GetContentRegionAvail().x - 3.0f * float(perRow - 1)) / float(perRow));
    for (int i = 0; i < n; ++i) {
        if (i % perRow) ImGui::SameLine(0.0f, 3.0f);
        const bool on = i == current;
        ImGui::PushID(i);
        ImGui::PushStyleColor(ImGuiCol_Button, on ? kColAccentSoft : kColSurface);
        ImGui::PushStyleColor(ImGuiCol_Border, on ? kColAccent : kColBorderCol);
        ImGui::PushStyleColor(ImGuiCol_Text, on ? kColAccentHover : kColTextPrimary);
        if (ImGui::Button(name(i), ImVec2(w, ui20::kDense))) hit = i;
        uiProbeSetSelected(on);
        ImGui::PopStyleColor(3);
        const char* t = tip(i);
        if (t && *t) ui20::tip(name(i), nullptr, t);
        ImGui::PopID();
    }
    ImGui::PopID();
    return hit;
}
template <class Name> static int chips(const char* id, int n, int perRow, int current, Name name) { return chips(id, n, perRow, current, name, [](int) { return ""; }); }

// ------------------------------------------------------------------------------------------------ eyes that move
static void drawEyeMotion(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, bool& anyCommit) {
    if (!ctx.expr) return;
    studioSectionHeader("Eye motion", ctx.fontBold);
    static const ui20::Seg kModes[3] = {{nullptr, "Off", "Eyes still", "The eyes stay where the pose puts them"},
                                        {nullptr, "Idle", "Idle eyes", "Small jumps, short looks away and blinks, as people do. Not part of the pose"},
                                        {nullptr, "Follow", "Eyes follow the pointer", "The eyes look at the mouse pointer over the picture"}};
    const float mw = std::floor((ImGui::GetContentRegionAvail().x - 4.0f) / 3.0f);
    int m = ui.eyeMotion;
    if (ui20::segmented("##EyeMotion", &m, kModes, 3, ui20::kDense, mw)) { ui.eyeMotion = m; if (m) ui.lookAtViewer = false; }
    if (ui.eyeMotion) ImGui::Checkbox("Blinks", &ui.eyeBlinks);

    // gaze pad: the dot is where the character looks, seen from the front (the character's left is on the right)
    ExpressionParams& e = *ctx.expr;
    const float side = std::min(ImGui::GetContentRegionAvail().x, 190.0f), h = std::round(side * 0.66f);
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##GazePad", ImVec2(side, h));
    uiProbeNote("Gaze pad");
    static bool moved = false;
    if (ImGui::IsItemActive()) {
        const ImVec2 mp = ImGui::GetIO().MousePos;
        e.eyeYawDeg = std::clamp(((mp.x - o.x) / side * 2.0f - 1.0f) * 24.0f, -24.0f, 24.0f);
        e.eyePitchDeg = std::clamp((1.0f - (mp.y - o.y) / h * 2.0f) * 16.0f, -16.0f, 16.0f);
        ctx.dirtyGeometry = true;
        ui.lookAtViewer = false;
        moved = true;
    } else if (moved) { moved = false; anyCommit = true; }
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImVec2 b(o.x + side, o.y + h);
    d->AddRectFilled(o, b, kU32InputBg, 5.0f);
    for (int i = 1; i < 6; ++i) d->AddLine(ImVec2(o.x + side * float(i) / 6.0f, o.y), ImVec2(o.x + side * float(i) / 6.0f, b.y), IM_COL32(70, 78, 92, i == 3 ? 200 : 80));
    for (int i = 1; i < 4; ++i) d->AddLine(ImVec2(o.x, o.y + h * float(i) / 4.0f), ImVec2(b.x, o.y + h * float(i) / 4.0f), IM_COL32(70, 78, 92, i == 2 ? 200 : 80));
    d->AddRect(o, b, ImGui::IsItemHovered() ? kU32Accent : kU32Border, 5.0f);
    const ImVec2 dot(o.x + (e.eyeYawDeg / 48.0f + 0.5f) * side, o.y + (0.5f - e.eyePitchDeg / 32.0f) * h);
    d->AddCircleFilled(dot, 6.0f, kU32Accent, 20);
    d->AddCircle(dot, 6.0f, IM_COL32(20, 22, 26, 255), 20, 1.5f);
    ImGui::TextColored(kColTextMuted, "Gaze %.0f / %.0f", e.eyeYawDeg, e.eyePitchDeg);
    ImGui::SameLine();
    if (ImGui::SmallButton("Center gaze")) { e.eyeYawDeg = e.eyePitchDeg = 0.0f; ctx.dirtyGeometry = true; anyCommit = true; }

    // the lids: the same controls as the face board, with one slider for both sides
    struct Lid { const char* label; const char* id; float sign, lo, hi; };
    static const Lid kLids[] = {{"Blink", "eye.close", 1, 0, 1}, {"Widen eyes", "eye.wide", 1, 0, 1}, {"Squint", "eye.squint", 1, 0, 1},
                                {"Lift lower lids", "eye.lowerlid", 1, -0.6f, 1}, {"Raise cheeks", "cheek.raise", 1, 0, 1.5f}};
    ImGui::TextColored(kColTextDisabled, "Eye pose");
    for (const Lid& l : kLids) {
        const int L = faceControlIndex(std::string(l.id) + ".L"), R = faceControlIndex(std::string(l.id) + ".R");
        if (L < 0 || R < 0) continue;
        float v = 0.5f * (faceControlGet(e, L) + faceControlGet(e, R));
        if (studioSlider(l.label, &v, l.lo, l.hi, 0.0f, "%.2f", nullptr, ctx.fontMono)) { faceControlSet(e, L, v, true); ctx.dirtyGeometry = true; }
        dragged(anyCommit);
    }
    for (const char* s : {"eye.close.L", "eye.close.R"}) {
        const int c = faceControlIndex(s);
        float v = faceControlGet(e, c);
        if (studioSlider(s[10] == 'L' ? "Blink left" : "Blink right", &v, 0.0f, 1.0f, 0.0f, "%.2f", nullptr, ctx.fontMono)) { faceControlSet(e, c, v, false); ctx.dirtyGeometry = true; }
        dragged(anyCommit);
    }
    (void)act;
}

// ------------------------------------------------------------------------------------------------ eyelashes
static void drawLashes(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, bool& anyCommit) {
    if (!ctx.lash) return;
    FBLashParams& p = *ctx.lash;
    studioSectionHeader("Eyelashes", ctx.fontBold);
    if (!ctx.lashReady) { ImGui::TextColored(kColTextMuted, "This head has no lash line to grow from."); return; }
    const auto& S = lashStyles();
    // a small drawing of each style: the lid line with its hairs
    const float av = ImGui::GetContentRegionAvail().x, cw = std::floor((av - 8.0f) / 3.0f), ch = 46.0f;
    for (int i = 0; i < int(S.size()); ++i) {
        if (i % 3) ImGui::SameLine(0.0f, 4.0f);
        ImGui::PushID(i);
        const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + cw, a.y + ch);
        if (ImGui::InvisibleButton("##lash", ImVec2(cw, ch))) run(ctx, act, ui, "face.lashes", {{"style", S[size_t(i)].id}}, anyCommit);
        uiProbeNote((std::string("Lashes ") + S[size_t(i)].label).c_str());
        uiProbeSetSelected(p.style == i);
        const bool hov = ImGui::IsItemHovered();
        ImDrawList* d = ImGui::GetWindowDrawList();
        d->AddRectFilled(a, b, IM_COL32(196, 160, 140, 255), 5.0f);
        FBLashParams q;
        applyLashStyle(i, q);
        const auto lid = [&](float t) { return ImVec2(a.x + cw * (0.14f + 0.72f * t), a.y + ch * (0.60f - 0.16f * std::sin(3.14159f * t))); };
        const int n = i == 0 ? 0 : std::clamp(int(15.0f * q.density), 5, 26);
        for (int k = 0; k < n; ++k) {
            const float t = (float(k) + 0.5f) / float(n), out = t - 0.45f;
            const float len = ch * 0.036f * q.upperLengthMm * (0.6f + 0.4f * std::sin(3.14159f * std::pow(t, 0.8f))) * (1.0f + q.flare * std::max(0.0f, t - 0.6f) * 1.8f);
            const ImVec2 r = lid(t), tip(r.x + len * (out * (0.7f + q.sweep)), r.y - len);
            d->AddBezierQuadratic(r, ImVec2(r.x + len * out * 0.9f, r.y - len * 0.35f * (1.0f - 0.6f * q.curl)), tip, IM_COL32(24, 18, 16, 255), 0.7f + 0.6f * q.thickness, 8);
        }
        ImVec2 line[16];
        for (int k = 0; k < 16; ++k) line[k] = lid(float(k) / 15.0f);
        d->AddPolyline(line, 16, IM_COL32(70, 40, 32, 255), 0, 1.6f);
        const ImVec2 ts = ImGui::CalcTextSize(S[size_t(i)].label);
        d->AddRectFilled(ImVec2(a.x, b.y - 15.0f), b, IM_COL32(23, 25, 29, 215), 5.0f, ImDrawFlags_RoundCornersBottom);
        d->PushClipRect(a, b, true);
        d->AddText(ImVec2(a.x + std::max(3.0f, (cw - ts.x) * 0.5f), b.y - 15.0f), kU32TextPrimary, S[size_t(i)].label);
        d->PopClipRect();
        d->AddRect(a, b, p.style == i ? kU32Accent : (hov ? kU32TextMuted : kU32Border), 5.0f, 0, p.style == i ? 2.0f : 1.0f);
        if (hov) ImGui::SetTooltip("%s", S[size_t(i)].help);
        ImGui::PopID();
    }
    if (ImGui::Checkbox("Show eyelashes", &p.enabled)) { ctx.dirtyGeometry = true; anyCommit = true; }
    const FBLashParams def;
    for (const auto& f : kLashFields) {
        char fmt[16];
        std::snprintf(fmt, sizeof fmt, "%%.%df%s%s", *f.unit ? 1 : 2, *f.unit ? " " : "", f.unit);
        if (studioSlider(f.label, &(p.*(f.ptr)), f.lo, f.hi, def.*(f.ptr), fmt, nullptr, ctx.fontMono)) ctx.dirtyGeometry = true;
        dragged(anyCommit);
    }
    bool done = false;
    if (ui20::colorProperty("Dye colour", &p.dyeColor.r, &done)) { if (p.dye < 0.05f) p.dye = 1.0f; ctx.dirtyGeometry = true; }
    if (done) anyCommit = true;
}

// ------------------------------------------------------------------------------------------------ teeth and smile
static void previewButtons(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui) {
    static const ui20::Seg kPrev[4] = {{nullptr, "Pose", "Show the pose", "The mouth as it is posed"},
                                       {nullptr, "Inspect", "Inspect the teeth", "Lips out of the way. Only a look: the pose stays as it is"},
                                       {nullptr, "Smile", "Preview the smile", "This person's smile. Only a look: the pose stays as it is"},
                                       {nullptr, "Laugh", "Preview the laugh", "This person's laugh. Only a look: the pose stays as it is"}};
    ui20::segmented("##MouthPreview", &ui.mouthPreview, kPrev, 4, ui20::kDense, std::floor((ImGui::GetContentRegionAvail().x - 6.0f) / 4.0f));
    if (ui.mouthPreview == 1) studioSlider("Jaw open", &ui.inspectJawDeg, 4.0f, 24.0f, 15.0f, "%.0f deg", nullptr, ctx.fontMono);
}

// The teeth of this head from the front, drawn from the mesh itself, with handles that change the shape.
static void drawTeethChart(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, bool& anyCommit) {
    if (!ctx.meshData || !ctx.expr) return;
    const FaceMeshData& M = *ctx.meshData;
    if (M.vertexSubunitIds.size() != M.currentPositions.size()) return;
    static const void* owner = nullptr;
    static std::vector<uint32_t> teeth;
    static size_t count = 0;
    if (owner != &M || count != M.currentPositions.size()) {
        owner = &M; count = M.currentPositions.size(); teeth.clear();
        for (size_t i = 0; i < count; ++i) if (int(M.vertexSubunitIds[i] + 0.5f) == 8) teeth.push_back(uint32_t(i));
    }
    if (teeth.empty() || teeth.size() % 32) return;
    const size_t per = teeth.size() / 32;
    struct Box { float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f, z = -1e9f; };
    std::array<Box, 32> box;
    for (size_t t = 0; t < 32; ++t)
        for (size_t j = 0; j < per; ++j) {
            const glm::vec3& p = M.currentPositions[teeth[t * per + j]];
            Box& b = box[t];
            b.x0 = std::min(b.x0, p.x); b.x1 = std::max(b.x1, p.x); b.y0 = std::min(b.y0, p.y); b.y1 = std::max(b.y1, p.y); b.z = std::max(b.z, p.z);
        }
    const float w = ImGui::GetContentRegionAvail().x, h = std::round(w * 0.62f), s = w / 0.064f;    // 64 mm across
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##TeethChart", ImVec2(w, h));
    uiProbeNote("Teeth chart");
    const bool active = ImGui::IsItemActive(), hovered = ImGui::IsItemHovered();
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(o, ImVec2(o.x + w, o.y + h), IM_COL32(74, 30, 32, 255), 6.0f);
    d->PushClipRect(o, ImVec2(o.x + w, o.y + h), true);
    // both rows with the same air between them, whatever the jaw does. The chart is a mirror image of nothing: the character's
    // left is on the right, as in the picture
    const float mid = o.y + h * 0.5f, air = 5.0f;
    const float upEdge = std::min(box[7].y0, box[8].y0), loEdge = std::max(box[23].y1, box[24].y1);
    auto X = [&](float x) { return o.x + w * 0.5f + x * s; };
    auto Y = [&](bool up, float y) { return up ? mid - air - (y - upEdge) * s : mid + air + (loEdge - y) * s; };
    const HeadSculptParams& sc = ctx.expr->sculpt;
    const float wh = ctx.lipDental ? std::clamp(ctx.lipDental->teethWhiteness, 0.6f, 1.4f) : 1.0f;
    // the real crowns, back teeth first, lit from the front
    static std::vector<std::array<uint32_t, 3>> tris[32];
    static const void* triOwner = nullptr;
    static size_t triCount = 0;
    if (triOwner != &M || triCount != M.sourceFaces.size()) {
        triOwner = &M; triCount = M.sourceFaces.size();
        std::vector<int> toothOf(count, -1);
        for (size_t i = 0; i < teeth.size(); ++i) toothOf[teeth[i]] = int(i / per);
        for (auto& t : tris) t.clear();
        for (const auto& f : M.sourceFaces) {
            const uint32_t q[3] = {uint32_t(f.corners[0].vIdx), uint32_t(f.corners[1].vIdx), uint32_t(f.corners[2].vIdx)};
            if (q[0] < count && toothOf[q[0]] >= 0) tris[toothOf[q[0]]].push_back({q[0], q[1], q[2]});
        }
    }
    const glm::vec3 enamel = ctx.lipDental ? ctx.lipDental->teethColor : glm::vec3(1.0f);
    const ImDrawListFlags flags = d->Flags;
    d->Flags &= ~ImDrawListFlags_AntiAliasedFill;        // no seams between the triangles
    for (int pass = 7; pass >= 0; --pass)
        for (int t : {7 - pass, 8 + pass, 23 - pass, 24 + pass}) {
            const bool up = t < 16;
            for (const auto& q : tris[t]) {
                const glm::vec3 &A = M.currentPositions[q[0]], &B = M.currentPositions[q[1]], &C = M.currentPositions[q[2]];
                const glm::vec3 n = glm::cross(B - A, C - A);
                const float l = glm::length(n);
                if (l < 1e-14f || n.z <= 0.0f) continue;
                const float lit = wh * (1.0f - 0.07f * float(pass)) * (0.42f + 0.62f * std::max(0.0f, glm::dot(n / l, glm::vec3(0.25f, 0.30f, 0.92f))));
                auto ch = [&](float base, float tint) { return int(std::clamp(base * tint * lit, 0.0f, 255.0f)); };
                d->AddTriangleFilled(ImVec2(X(A.x), Y(up, A.y)), ImVec2(X(B.x), Y(up, B.y)), ImVec2(X(C.x), Y(up, C.y)),
                                     IM_COL32(ch(244, enamel.r), ch(234, enamel.g), ch(212, enamel.b), 255));
            }
        }
    d->Flags = flags;
    // gums: a scalloped edge that follows the neck of each tooth
    const float gum = sc.teethGumLineMm * 0.001f * s;
    const glm::vec3 gc = (ctx.lipDental ? ctx.lipDental->gumColor : glm::vec3(1.0f)) * glm::vec3(204.0f, 108.0f, 112.0f);
    const ImU32 gumCol = IM_COL32(int(std::clamp(gc.r, 0.f, 255.f)), int(std::clamp(gc.g, 0.f, 255.f)), int(std::clamp(gc.b, 0.f, 255.f)), 255);
    for (int row = 0; row < 2; ++row) {
        const bool up = row == 0;
        const float edge = up ? o.y : o.y + h, in = up ? 1.0f : -1.0f;
        ImVec2 last(o.x, Y(up, up ? box[up ? 0 : 16].y1 : box[16].y0) + in * (3.0f + gum));
        for (int i = 0; i < 16; ++i) {
            const Box& bx = box[size_t(up ? i : 16 + i)];
            const float neck = Y(up, up ? bx.y1 : bx.y0) + in * (2.0f + gum), dip = in * std::min(5.0f, 0.10f * h);
            for (int k = 0; k <= 6; ++k) {
                const float u = float(k) / 6.0f, c = 2.0f * u - 1.0f;
                const ImVec2 q(X(glm::mix(bx.x0, bx.x1, u)), neck + dip * c * c);
                if (q.x <= last.x) continue;
                d->AddQuadFilled(ImVec2(last.x, edge), ImVec2(q.x, edge), q, last, gumCol);
                last = q;
            }
        }
        d->AddQuadFilled(ImVec2(last.x, edge), ImVec2(o.x + w, edge), ImVec2(o.x + w, last.y), last, gumCol);
    }

    struct H { const char* label; const char* field; ImVec2 at; float gx, gy; };   // field units per mm of drag
    const float cy = Y(true, box[10].y0);
    const H hs[] = {{"Gap", "teeth.gapMm", ImVec2(X(0.0f), mid - air - 0.0045f * s), 2.0f, 0.0f},
                    {"Worn down", "teeth.worn", ImVec2(X(0.5f * (box[8].x0 + box[8].x1)), mid - air), 0.0f, 0.55f},
                    {"Canines", "teeth.canineMm", ImVec2(X(0.5f * (box[10].x0 + box[10].x1)), cy), 0.0f, -1.0f},
                    {"Tooth length", "teeth.lengthPct", ImVec2(X(0.5f * (box[7].x0 + box[7].x1)), mid - air), 0.0f, -10.0f},
                    {"Gum line", "teeth.gumLineMm", ImVec2(X(0.5f * (box[5].x0 + box[5].x1)), Y(true, box[5].y1) + 4.0f + gum), 0.0f, -1.0f},
                    {"Lower shift", "teeth.lowerShiftMm", ImVec2(X(0.5f * (box[23].x1 + box[24].x0)), mid + air + 0.003f * s), 1.0f, 0.0f},
                    {"Arch width", "teeth.archWidthMm", ImVec2(X(box[12].x1), Y(true, 0.5f * (box[12].y0 + box[12].y1))), 2.0f, 0.0f},
                    {"Upper shift", "teeth.upperShiftMm", ImVec2(X(0.0f), Y(true, box[8].y1) - 14.0f), 1.0f, 0.0f},
                    {"Spacing", "teeth.spacingMm", ImVec2(X(box[9].x1), mid - air - 0.0045f * s), 1.0f, 0.0f},
                    {"Overbite", "teeth.overbiteMm", ImVec2(X(0.5f * (box[6].x0 + box[6].x1)), mid - air), 0.0f, -1.0f},
                    {"Front pair", "teeth.frontPairMm", ImVec2(X(0.5f * (box[8].x0 + box[8].x1)), Y(true, 0.45f * box[8].y0 + 0.55f * box[8].y1)), 0.0f, -1.0f}};
    static int held = -1;
    static float from = 0.0f;
    static ImVec2 press;
    const ImVec2 mp = ImGui::GetIO().MousePos;
    int hot = -1;
    float best = 11.0f;
    if (hovered) for (int i = 0; i < int(std::size(hs)); ++i) { const float q = std::hypot(hs[i].at.x - mp.x, hs[i].at.y - mp.y); if (q < best) { best = q; hot = i; } }
    if (active && held < 0 && hot >= 0 && ImGui::IsMouseClicked(0)) {
        held = hot; press = mp;
        from = *featurePtr(ctx.expr->sculpt, *ctx.nose, hs[hot].field);
    }
    if (held >= 0) {
        const FeatureField* f = featureField(hs[held].field);
        float* v = featurePtr(ctx.expr->sculpt, *ctx.nose, hs[held].field);
        const float mm = 1000.0f / s, nv = std::clamp(from + (mp.x - press.x) * mm * hs[held].gx - (mp.y - press.y) * mm * hs[held].gy, f->lo, f->hi);
        if (*v != nv) { *v = nv; ctx.dirtyGeometry = true; }
        if (!ImGui::IsMouseDown(0)) { held = -1; anyCommit = true; }
    }
    for (int i = 0; i < int(std::size(hs)); ++i) {
        const bool on = i == held || i == hot;
        d->AddCircleFilled(hs[i].at, on ? 6.0f : 4.5f, on ? kU32Accent : IM_COL32(255, 255, 255, 235), 18);
        d->AddCircle(hs[i].at, on ? 6.0f : 4.5f, IM_COL32(30, 24, 26, 255), 18, 1.4f);
        uiProbeRect(std::string("tooth:") + hs[i].label, hs[i].at.x - 5, hs[i].at.y - 5, hs[i].at.x + 5, hs[i].at.y + 5);
    }
    d->PopClipRect();
    d->AddRect(o, ImVec2(o.x + w, o.y + h), kU32Border, 6.0f);
    const int show = held >= 0 ? held : hot;
    if (show >= 0) {
        const FeatureField* f = featureField(hs[show].field);
        ImGui::SetTooltip("%s  %.2f %s", hs[show].label, *featurePtr(ctx.expr->sculpt, *ctx.nose, hs[show].field), f->unit);
    }
    (void)ui;
}

static void drawToothPresets(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, bool& anyCommit) {
    const auto& P = toothPresets();
    const HeadSculptParams& s = ctx.expr->sculpt;
    int cur = -1;
    for (int i = 0; i < int(P.size()); ++i) {
        const auto& t = P[size_t(i)];
        const float d = std::abs(s.teethFrontPairMm - t.frontPair) + std::abs(s.teethRoundness - t.roundness) + std::abs(s.teethSpacingMm - t.spacing) + std::abs(s.teethGapMm - t.gap) +
                        std::abs(s.teethCanineMm - t.canine) + std::abs(s.teethCrowding - t.crowding) + std::abs(s.teethWorn - t.worn) + std::abs(s.teethLengthPct - t.length);
        if (d < 1e-3f) cur = i;
    }
    ImGui::TextColored(kColTextDisabled, "Starting points");
    const int hit = chips("ToothPresets", int(P.size()), 4, cur, [&](int i) { return P[size_t(i)].label; }, [&](int i) { return P[size_t(i)].help; });
    if (hit >= 0) {
        run(ctx, act, ui, "face.teeth", {{"preset", P[size_t(hit)].id}}, anyCommit);
        if (ui.mouthPreview == 0) ui.mouthPreview = 1;
    }
}

static void drawSmile(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, bool& anyCommit) {
    if (!ctx.smile) return;
    studioSectionHeader("Smile style", ctx.fontBold);
    for (const auto& f : kSmileFields) {
        studioSlider(f.label, &(ctx.smile->*(f.ptr)), f.lo, f.hi, 0.0f, "%.2f", nullptr, ctx.fontMono);
        if (ImGui::IsItemActive() && ui.mouthPreview < 2) ui.mouthPreview = 2;     // show what the slider does
        dragged(anyCommit);
    }
    const float w = std::floor((ImGui::GetContentRegionAvail().x - 4.0f) / 2.0f);
    if (ImGui::Button("Use as expression", ImVec2(w, ui20::kDense))) run(ctx, act, ui, "face.smile", {{"apply", ui.mouthPreview == 3 ? "laugh" : "smile"}}, anyCommit);
    ui20::tip("Use as expression", nullptr, "Puts the smile (or the laugh, when that is shown) into the pose, where it can be keyed and exported");
    ImGui::SameLine(0.0f, 4.0f);
    if (ImGui::Button("Reset style", ImVec2(w, ui20::kDense))) run(ctx, act, ui, "face.smile", {{"reset", true}}, anyCommit);
}

// ------------------------------------------------------------------------------------------------ face markers
struct MarkerDrag { int i = -1; float ndcZ = 0.0f; glm::vec3 grab{0.0f}, from{0.0f}; std::vector<glm::vec3> pos, layer; };
static MarkerDrag& markerDrag() { static MarkerDrag s; return s; }

static MeshEditor::MarkerMove markerMove(const CharacterCreatorUIState& ui) { return {ui.markerReachMm, ui.markerSmooth, ui.markerHold, ui.markerSymmetry}; }

static void drawMarkerPanel(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, bool& anyCommit) {
    MeshEditor* me = ctx.meshEditor;
    if (!me || !me->ready() || !ctx.meshData || !ctx.expr) return;
    studioSectionHeader("Face markers", ctx.fontBold);
    if (ImGui::Checkbox("Show markers", &ui.showMarkers) && ui.showMarkers) { ui.featureHandles = false; ui.meshEdit = false; }
    ui20::tip("Show markers", nullptr, "Named points on the face: pull one, or give it an exact position in millimetres");
    if (!ui.showMarkers) return;
    mesh20::syncFromParams(ctx);
    if (ui.marker >= int(me->markers.size())) ui.marker = -1;
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo("##Marker", ui.marker < 0 ? "Pick a marker" : me->markers[size_t(ui.marker)].name.c_str(), ImGuiComboFlags_HeightLargest)) {
        for (size_t i = 0; i < me->markers.size(); ++i) {
            const bool changed = glm::length(me->markerOffsetMm(int(i))) > 0.02f;
            const std::string l = (me->markers[i].pinned ? std::string(fbicon::kPin) + " " : "") + me->markers[i].name + (changed ? "  *" : "") + "##m" + std::to_string(i);
            if (ImGui::Selectable(l.c_str(), int(i) == ui.marker)) ui.marker = int(i);
        }
        ImGui::EndCombo();
    }
    uiProbeNote("Marker");
    if (ui.marker >= 0) {
        MeshEditor::Marker& m = me->markers[size_t(ui.marker)];
        glm::vec3 o = me->markerOffsetMm(ui.marker);
        // a slider starts from the same face each frame of a drag, so the change does not pile up
        static std::vector<glm::vec3> pos0, layer0;
        const char* kAxis[3] = {"Horizontal (mm)", "Vertical (mm)", "Depth (mm)"};
        ImGui::BeginDisabled(m.pinned);
        for (int k = 0; k < 3; ++k) {
            float v = o[k];
            const bool ch = studioSlider(kAxis[k], &v, -12.0f, 12.0f, 0.0f, "%.2f", nullptr, ctx.fontMono);
            if (ImGui::IsItemActivated() || layer0.empty()) { pos0 = ctx.meshData->currentPositions; layer0 = me->layer; }
            if (ch) {
                if (!ImGui::IsItemActive() && !ImGui::IsItemDeactivated()) { pos0 = ctx.meshData->currentPositions; layer0 = me->layer; }
                me->layer = layer0;
                glm::vec3 to = me->markerOffsetMm(ui.marker);
                to[k] = v;
                me->moveMarker(pos0, ui.marker, to, markerMove(ui));
                mesh20::commitLayer(ctx, false);
            }
            dragged(anyCommit);
        }
        ImGui::EndDisabled();
        if (ImGui::Checkbox("Pinned", &m.pinned)) {}
        ui20::tip("Pinned", nullptr, "This point stays where it is while others are moved");
        ImGui::SameLine();
        if (ImGui::SmallButton("Restore")) run(ctx, act, ui, "face.markers", {{"action", "restore"}, {"marker", m.id}}, anyCommit);
        ImGui::SameLine();
        if (ImGui::SmallButton("Remove")) run(ctx, act, ui, "face.markers", {{"action", "remove"}, {"marker", std::string(m.id)}}, anyCommit);
    } else ImGui::TextColored(kColTextDisabled, "Pull a point on the face, or pick one here.");
    studioSlider("Reach (mm)", &ui.markerReachMm, 4.0f, 80.0f, 25.0f, "%.0f", nullptr, ctx.fontMono);
    studioSlider("Smoothing", &ui.markerSmooth, 0.0f, 1.0f, 0.3f, "%.2f", nullptr, ctx.fontMono);
    ImGui::Checkbox("Symmetry##mk", &ui.markerSymmetry);
    ImGui::SameLine();
    ImGui::Checkbox("Hold the other markers", &ui.markerHold);
    ui20::tip("Hold the other markers", nullptr, "Neighbouring points keep their place, so only this part of the face changes");
    const bool sel = me->selectedVertexCount() == 1;
    ImGui::BeginDisabled(!sel);
    if (ImGui::SmallButton("Add marker")) run(ctx, act, ui, "face.markers", {{"action", "add"}, {"vertex", me->selectionVertices().front()}}, anyCommit);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Double-click the face to add a marker there");
    ImGui::SameLine();
    if (ImGui::SmallButton("Restore all")) run(ctx, act, ui, "face.markers", {{"action", "restore_all"}}, anyCommit);
    ui20::tip("Restore all", nullptr, "Takes off every change made with markers and sculpt brushes");
}

static void drawMarkers(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    MeshEditor* me = ctx.meshEditor;
    MarkerDrag& D = markerDrag();
    if (!ui.showMarkers || ui.meshEdit || (ui.rightTab != 0 && ui.rightTab != 1) || !me || !me->ready() || !ctx.meshData || !ctx.camera || !ctx.expr) { D.i = -1; return; }
    if (ctx.camera->distance() > 1.2f || ctx.meshData->currentPositions.size() != me->vertexCount()) return;
    mesh20::syncFromParams(ctx);
    const auto& P = ctx.meshData->currentPositions;
    const float aspect = float(vm.vw) / float(std::max(1, vm.vh));
    const glm::mat4 mvp = ctx.camera->projectionMatrix(aspect) * ctx.camera->viewMatrix() * ctx.headModel;
    const glm::vec3 cam = glm::vec3(glm::inverse(ctx.headModel) * glm::vec4(ctx.camera->position(), 1.0f));
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* d = ImGui::GetBackgroundDrawList();
    const bool overUi = ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) || gGizmoHot;
    int hot = -1;
    float best = 9.0f;
    std::vector<ImVec2> sp(me->markers.size());
    std::vector<uint8_t> seen(me->markers.size(), 0);
    const bool haveN = ctx.meshData->currentNormals.size() == P.size();
    for (size_t i = 0; i < me->markers.size(); ++i) {
        const size_t v = size_t(me->markers[i].v);
        float w = 0.0f;
        sp[i] = groom20::toScreen(mvp, vm, ctx.fbHeight, P[v], &w);
        seen[i] = w > 0.0f && (!haveN || glm::dot(ctx.meshData->currentNormals[v], cam - P[v]) > 0.0f);
        if (!seen[i]) continue;
        const float q = std::hypot(sp[i].x - io.MousePos.x, sp[i].y - io.MousePos.y);
        if (!overUi && !io.KeyAlt && q < best) { best = q; hot = int(i); }
        uiProbeRect("marker:" + me->markers[i].id, sp[i].x - 5, sp[i].y - 5, sp[i].x + 5, sp[i].y + 5);
    }
    if (hot >= 0 || D.i >= 0) ImGui::SetNextFrameWantCaptureMouse(true);
    if (!overUi && hot < 0 && D.i < 0 && ImGui::IsMouseDoubleClicked(0)) {
        glm::vec3 ro, rd;
        if (mesh20::mouseRay(ctx, vm, ro, rd)) {
            me->refit(P);
            const MeshPickHit h = me->pick(P, ro, rd, true);
            if (h.hit) ui.marker = me->addMarker(h.vertex, "");
        }
    }
    if (hot >= 0 && D.i < 0 && ImGui::IsMouseClicked(0)) {
        ui.marker = hot;
        if (!me->markers[size_t(hot)].pinned) {
            D.i = hot;
            D.pos = P; D.layer = me->layer;
            const glm::vec4 c = mvp * glm::vec4(P[size_t(me->markers[size_t(hot)].v)], 1.0f);
            D.ndcZ = c.z / c.w;
            D.grab = mesh20::unprojectAt(ctx, vm, D.ndcZ);
            D.from = me->markerOffsetMm(hot);
        }
    }
    if (D.i >= 0) {
        if (ImGui::IsMouseDown(0)) {
            if (std::abs(io.MouseDelta.x) + std::abs(io.MouseDelta.y) > 0.0f) {
                me->layer = D.layer;
                me->moveMarker(D.pos, D.i, D.from + (mesh20::unprojectAt(ctx, vm, D.ndcZ) - D.grab) * 1000.0f, markerMove(ui));
                mesh20::commitLayer(ctx, false);
            }
        } else { D.i = -1; mesh20::commitLayer(ctx, true); }
    }
    for (size_t i = 0; i < sp.size(); ++i) {
        if (!seen[i]) continue;
        const auto& m = me->markers[i];
        const bool sel = int(i) == ui.marker, on = sel || int(i) == hot;
        const ImU32 col = m.pinned ? IM_COL32(250, 196, 72, 255) : glm::length(me->markerOffsetMm(int(i))) > 0.02f ? IM_COL32(126, 222, 150, 255) : IM_COL32(232, 236, 242, 235);
        d->AddCircleFilled(sp[i], on ? 5.5f : 3.6f, sel ? kU32Accent : col, 16);
        d->AddCircle(sp[i], on ? 5.5f : 3.6f, IM_COL32(20, 22, 26, 230), 16, 1.3f);
        if (on) {
            const glm::vec3 o = me->markerOffsetMm(int(i));
            char t[112];
            std::snprintf(t, sizeof t, "%s  %.1f / %.1f / %.1f mm%s", m.name.c_str(), o.x, o.y, o.z, m.pinned ? "  pinned" : "");
            const ImVec2 a(sp[i].x + 10.0f, sp[i].y - 9.0f), ts = ImGui::CalcTextSize(t);
            d->AddRectFilled(ImVec2(a.x - 4, a.y - 2), ImVec2(a.x + ts.x + 4, a.y + ts.y + 2), IM_COL32(23, 25, 29, 220), 4.0f);
            d->AddText(a, kU32TextPrimary, t);
        }
    }
}

// ------------------------------------------------------------------------------------------------ hands and feet
// The palm (or the sole) with its digits as the pose bends them; a click picks a digit.
static void digitPicture(const LimbPose& pose, bool foot, bool mirrored, int& digit) {
    const float w = ImGui::GetContentRegionAvail().x, h = 128.0f;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##digits", ImVec2(w, h));
    uiProbeNote(foot ? "Toe picture" : "Finger picture");
    const bool click = ImGui::IsItemClicked();
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(o, ImVec2(o.x + w, o.y + h), kU32InputBg, 6.0f);
    const ImVec2 c(o.x + w * 0.5f, o.y + h * (foot ? 0.66f : 0.74f));
    const float sx = mirrored ? -1.0f : 1.0f;
    const ImU32 skin = IM_COL32(150, 164, 184, 255), edge = IM_COL32(36, 40, 48, 255);
    static const float hx[5] = {-27, -19, -6, 7, 19}, hy[5] = {-6, -32, -35, -32, -25}, hl[5] = {40, 47, 52, 47, 37}, ha[5] = {-48, -9, 0, 8, 17};
    static const float fx[5] = {-17, -4, 6, 14, 21}, fy[5] = {-34, -36, -33, -28, -21}, fl[5] = {26, 21, 18, 15, 13}, fa[5] = {-4, 0, 3, 6, 10};
    if (foot) d->AddEllipseFilled(ImVec2(c.x + sx * 1.0f, c.y - 4.0f), ImVec2(25.0f, 40.0f), skin, 0.0f, 28);
    else d->AddRectFilled(ImVec2(c.x - 26, c.y - 34), ImVec2(c.x + 26, c.y + 22), skin, 13.0f);
    const ImVec2 mp = ImGui::GetIO().MousePos;
    int hot = -1;
    float best = 11.0f;
    for (int i = 0; i < kDigits; ++i) {
        const float* X = foot ? fx : hx; const float* Y = foot ? fy : hy; const float* L = foot ? fl : hl; const float* A = foot ? fa : ha;
        const float rad = foot ? (i == 0 ? 8.5f : 5.5f) : (i == 0 ? 7.5f : 6.2f);
        const float a = glm::radians(A[i] + pose[size_t(i)].spread * (i < 2 ? -1.0f : 1.0f));
        ImVec2 p(c.x + sx * X[i], c.y + Y[i]);
        float bend = 0.0f;
        const ImU32 col = digit == i ? kU32Accent : skin;
        for (int k = 0; k < 3; ++k) {   // seen from the back: a bent joint looks shorter
            bend += 75.0f * pose[size_t(i)].curl + pose[size_t(i)].bend[size_t(k)];
            const float seg = L[i] * (k == 0 ? 0.42f : k == 1 ? 0.32f : 0.26f) * std::max(0.12f, std::cos(glm::radians(std::min(bend, 86.0f))));
            const ImVec2 q(p.x + sx * std::sin(a) * seg, p.y - std::cos(a) * seg);
            d->AddLine(p, q, edge, 2.0f * rad + 2.0f);
            d->AddCircleFilled(q, rad + 1.0f, edge, 14);
            d->AddLine(p, q, col, 2.0f * rad);
            d->AddCircleFilled(q, rad, col, 14);
            const ImVec2 m(0.5f * (p.x + q.x), 0.5f * (p.y + q.y));
            const float dd = std::hypot(m.x - mp.x, m.y - mp.y);
            if (dd < best) { best = dd; hot = i; }
            p = q;
        }
    }
    if (ImGui::IsItemHovered() && hot >= 0) ImGui::SetTooltip("%s", digitName(foot, hot));
    if (click) digit = hot == digit ? -1 : hot;
    d->AddText(ImVec2(o.x + 6, o.y + 5), kU32TextMuted, digit < 0 ? (foot ? "All toes" : "All fingers") : digitName(foot, digit));
}

template <class Shape, class Table>
static void shapeSliders(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, BodySystem& b, std::array<Shape, 2>& shape, const Table& table, bool& anyCommit) {
    const char* group = "";
    const Shape def;
    const size_t from = ui.limbSide == 1 ? 1 : 0;
    for (const auto& f : table) {
        if (std::strcmp(group, f.group)) { group = f.group; ImGui::TextColored(kColTextDisabled, "%s", group); }
        float v = shape[from].*(f.ptr);
        char fmt[20];
        std::snprintf(fmt, sizeof fmt, "%%.%df%s%s", *f.unit ? 1 : 2, *f.unit ? " " : "", std::strcmp(f.unit, "%") ? f.unit : "%%");
        if (studioSlider(f.label, &v, f.lo, f.hi, def.*(f.ptr), fmt, nullptr, ctx.fontMono)) {
            for (size_t i = 0; i < 2; ++i) if (ui.limbSide == 2 || size_t(ui.limbSide) == i) shape[i].*(f.ptr) = v;
            b.markShapeDirty();
        }
        dragged(anyCommit);
    }
}

static void drawLimbs(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, bool& anyCommit) {
    if (!ctx.body || !ctx.body->ready()) return;
    BodySystem& b = *ctx.body;
    HandFootState& S = b.limbs;
    studioSectionHeader("Hands and feet", ctx.fontBold);
    static const ui20::Seg kPart[2] = {{fbicon::kHand, "Hands", "Hands", nullptr}, {fbicon::kFootprints, "Feet", "Feet", nullptr}};
    static const ui20::Seg kSide[3] = {{nullptr, "Left", "Left side", "The character's left"}, {nullptr, "Right", "Right side", "The character's right"}, {nullptr, "Both", "Both sides", nullptr}};
    static const ui20::Seg kTabs[4] = {{nullptr, "Shape", "Limb shape", nullptr}, {nullptr, "Pose", "Limb pose", nullptr}, {nullptr, "Nails", "Nails", nullptr}, {nullptr, "Measure", "Limb measures", nullptr}};
    const float av = ImGui::GetContentRegionAvail().x;
    ui20::segmented("##Limb", &ui.limb, kPart, 2, ui20::kDense, std::floor((av - 2.0f) / 2.0f));
    ui20::segmented("##LimbSide", &ui.limbSide, kSide, 3, ui20::kDense, std::floor((av - 4.0f) / 3.0f));
    ui20::segmented("##LimbTab", &ui.limbTab, kTabs, 4, ui20::kDense, std::floor((av - 6.0f) / 4.0f));
    const bool foot = ui.limb == 1;
    if (foot && b.shod()) {
        ImGui::TextColored(kColTextMuted, "Shoes hide the feet.");
        for (auto& g : b.garments())
            if (g.visible && g.name == "shoes") {
                ImGui::SameLine();
                if (ImGui::SmallButton("Take the shoes off")) { g.visible = false; anyCommit = true; }
            }
    }
    const char* side = ui.limbSide == 0 ? "left" : ui.limbSide == 1 ? "right" : "both";
    const char* op = foot ? "body.foot" : "body.hand";
    {
        if (ui20::iconLabelButton(fbicon::kFocus, foot ? "Look at the foot##Focus limb" : "Look at the hand##Focus limb", nullptr, "Moves the camera close")) focusLimb(ctx, (foot ? 2 : 0) + (ui.limbSide == 1 ? 1 : 0));
        ImGui::SameLine(0.0f, 4.0f);
        if (ui.limbTab < 2 && ui20::iconLabelButton(fbicon::kRotateCcw, ui.limbTab == 1 ? "Rest pose" : "Reset shape", nullptr, "Undoable")) run(ctx, act, ui, op, {{"side", side}, {"reset", ui.limbTab == 1 ? "pose" : "shape"}}, anyCommit);
        if (ui.limbSide != 2 && ui.limbTab < 2) {
            if (ui20::iconLabelButton(fbicon::kFlipHorizontal2, "Copy to the other side", nullptr, "Shape and pose")) run(ctx, act, ui, op, {{"copy_from", side}}, anyCommit);
        }
    }
    if (ui.limbTab == 0) {
        if (foot) shapeSliders(ctx, ui, b, S.foot, footFields(), anyCommit);
        else shapeSliders(ctx, ui, b, S.hand, handFields(), anyCommit);
    } else if (ui.limbTab == 1) {
        auto& pose = foot ? S.toes : S.fingers;
        const auto all = limbPoses(foot);
        const int hit = chips("##LimbPoses", int(all.size()), 3, -1, [&](int i) { return all[size_t(i)].label; });
        static char name[40] = "";
        const auto isSaved = [&](const std::string& n) { const auto& v = savedLimbPoses(foot); return std::find(v.begin(), v.end(), n) != v.end(); };
        if (hit >= 0) {
            const std::string id = all[size_t(hit)].id;
            run(ctx, act, ui, op, {{"side", side}, {"pose", id}}, anyCommit);
            std::snprintf(name, sizeof name, "%s", isSaved(id) ? id.c_str() : "");
        }
        const size_t from = ui.limbSide == 1 ? 1 : 0;
        digitPicture(pose[from], foot, from == 1, ui.limbDigit);
        const int d0 = ui.limbDigit < 0 ? 2 : ui.limbDigit;
        const char* names[5] = {"Curl", "Spread", "Knuckle", "Middle joint", "End joint"};
        for (int k = 0; k < 5; ++k) {
            const DigitPose& p = pose[from][size_t(d0)];
            float v = k == 0 ? p.curl : k == 1 ? p.spread : p.bend[size_t(k - 2)];
            const float lo = k == 0 ? -0.25f : k == 1 ? -15.0f : -60.0f, hi = k == 0 ? 1.0f : k == 1 ? 25.0f : 90.0f;
            if (studioSlider(names[k], &v, lo, hi, 0.0f, k ? "%.0f deg" : "%.2f", nullptr, ctx.fontMono)) {
                for (size_t i = 0; i < 2; ++i) {
                    if (ui.limbSide != 2 && size_t(ui.limbSide) != i) continue;
                    for (int d = 0; d < kDigits; ++d) {
                        if (ui.limbDigit >= 0 && d != ui.limbDigit) continue;
                        DigitPose& q = pose[i][size_t(d)];
                        if (k == 0) q.curl = v; else if (k == 1) q.spread = v; else q.bend[size_t(k - 2)] = v;
                    }
                }
            }
            dragged(anyCommit);
        }
        ImGui::SetNextItemWidth(av - 110.0f);
        ImGui::InputTextWithHint("##PoseName", "Name of this pose", name, sizeof name);
        uiProbeNote("Limb pose name");
        ImGui::SameLine(0.0f, 4.0f);
        ImGui::BeginDisabled(!name[0]);
        if (ImGui::Button("Save current", ImVec2(-1.0f, 0.0f)) && run(ctx, act, ui, op, {{"side", side}, {"save_pose", std::string(name)}}, anyCommit)) { setStudioToast(ui, "Pose saved"); name[0] = 0; }
        ImGui::EndDisabled();
        if (isSaved(name) && ImGui::SmallButton("Delete this saved pose") && run(ctx, act, ui, op, {{"side", side}, {"delete_pose", std::string(name)}}, anyCommit)) name[0] = 0;
    } else if (ui.limbTab == 2) {
        NailStyle& n = foot ? S.toenails : S.fingernails;
        const char* which = foot ? "toes" : "fingers";
        if (ImGui::Checkbox("Show nails", &n.enabled)) { b.markShapeDirty(); anyCommit = true; }
        const int hit = chips("##NailShapes", int(NailShape::Count), 3, n.shape, [](int i) { return nailShapeId(i); });
        if (hit >= 0) run(ctx, act, ui, "body.nails", {{"which", which}, {"shape", nailShapeId(hit)}}, anyCommit);
        const NailStyle def = foot ? HandFootState{}.toenails : NailStyle{};
        for (const auto& f : kNailFields) {
            char fmt[20];
            std::snprintf(fmt, sizeof fmt, "%%.%df%s%s", *f.unit ? 1 : 2, *f.unit ? " " : "", std::strcmp(f.unit, "%") ? f.unit : "%%");
            if (studioSlider(f.label, &(n.*(f.ptr)), f.lo, f.hi, def.*(f.ptr), fmt, nullptr, ctx.fontMono)) b.markShapeDirty();
            dragged(anyCommit);
        }
        bool done = false;
        if (ui20::colorProperty("Polish colour", &n.color.r, &done)) { if (n.polish < 0.05f) n.polish = 1.0f; b.markShapeDirty(); }
        if (done) anyCommit = true;
        static const glm::vec3 kPolish[8] = {{0.72f, 0.10f, 0.16f}, {0.45f, 0.05f, 0.12f}, {0.93f, 0.62f, 0.62f}, {0.95f, 0.90f, 0.86f}, {0.10f, 0.10f, 0.12f}, {0.16f, 0.26f, 0.52f}, {0.10f, 0.42f, 0.36f}, {0.78f, 0.62f, 0.32f}};
        for (int i = 0; i < 8; ++i) {
            if (i) ImGui::SameLine(0.0f, 4.0f);
            ImGui::PushID(i);
            if (ImGui::ColorButton("##polish", ImVec4(kPolish[i].r, kPolish[i].g, kPolish[i].b, 1.0f), ImGuiColorEditFlags_NoTooltip, ImVec2(24, 18))) run(ctx, act, ui, "body.nails", {{"which", which}, {"color", {kPolish[i].r, kPolish[i].g, kPolish[i].b}}}, anyCommit);
            ImGui::PopID();
        }
    } else {
        for (int i = 0; i < 2; ++i) {
            if (ui.limbSide != 2 && ui.limbSide != i) continue;
            const nlohmann::json m = limbMeasures(b, (foot ? 2 : 0) + i);
            ImGui::TextColored(kColTextMuted, i ? "Right" : "Left");
            auto row = [](const char* l, float cm) { ImGui::Text("%s", l); ImGui::SameLine(150.0f); ImGui::Text("%.1f cm", cm); };
            row(foot ? "Ankle to big toe" : "Wrist to middle tip", m.value(foot ? "ankle_to_toe_cm" : "wrist_to_tip_cm", 0.0f));
            row("Across the knuckles", m.value("knuckle_width_cm", 0.0f));
            for (int d = 0; d < kDigits; ++d) row(digitName(foot, d), m[foot ? "toe_length_cm" : "finger_length_cm"].value(digitName(foot, d), 0.0f));
        }
        ImGui::TextColored(kColTextDisabled, "Measured along the joints of this body.");
    }
}

// ------------------------------------------------------------------------------------------------ fabric by region
static void drawFabric(BodyGarment& g, BodySystem& b, CharacterCreatorContext& ctx, bool& anyCommit) {
    static CharacterCreatorActions noAct;
    CharacterCreatorUIState& ui = *gActiveUi;
    if (ui.fabricGarment != g.name) { ui.fabricGarment = g.name; ui.fabricRegion.clear(); }
    const auto regions = BodySystem::fabricRegionNames(g);
    if (std::find(regions.begin(), regions.end(), ui.fabricRegion) == regions.end()) ui.fabricRegion.clear();
    const std::string key = BodySystem::fabricKey(g);
    auto label = [&](const std::string& r) -> std::string {
        std::string s = r.empty() ? "Whole" : r;
        std::replace(s.begin(), s.end(), '_', ' ');
        s[0] = char(std::toupper((unsigned char)s[0]));
        const auto it = b.fabric.find(key);
        return s + (it != b.fabric.end() && it->second.count(r) ? " *" : "");
    };
    if (regions.size() > 1) {
        ImGui::TextColored(kColTextDisabled, "Region");
        const int cur = int(std::find(regions.begin(), regions.end(), ui.fabricRegion) - regions.begin());
        std::vector<std::string> ls;
        for (const auto& r : regions) ls.push_back(label(r));
        if (regions.size() <= 6) {
            const int hit = chips("##FabRegion", int(regions.size()), 3, cur, [&](int i) { return ls[size_t(i)].c_str(); });
            if (hit >= 0) ui.fabricRegion = regions[size_t(hit)];
        } else {
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##FabRegionC", ls[size_t(cur)].c_str(), ImGuiComboFlags_HeightLarge)) {
                for (size_t i = 0; i < regions.size(); ++i) if (ImGui::Selectable((ls[i] + "##r" + std::to_string(i)).c_str(), int(i) == cur)) ui.fabricRegion = regions[i];
                ImGui::EndCombo();
            }
            uiProbeNote("Fabric region");
        }
    }
    auto set = [&](nlohmann::json a) { a["garment"] = g.name; a["region"] = ui.fabricRegion; run(ctx, noAct, ui, "fabric.set", a, anyCommit); };
    ImGui::TextColored(kColTextDisabled, "Fabric");
    const auto& P = fabricPresets();
    const int hit = chips("##FabPreset", int(P.size()), 4, -1, [&](int i) { return P[size_t(i)].label; });
    if (hit >= 0) set({{"preset", P[size_t(hit)].id}});

    const FabricValues base = [&] { FabricValues v = b.fabricBase(g); return v; }();
    FabricValues v = b.fabricOf(g, ui.fabricRegion);
    auto put = [&](const std::string& id, float x) { b.fabric[key][ui.fabricRegion][id] = x; };
    static const glm::vec3 kDye[14] = {{0.93f, 0.92f, 0.89f}, {0.60f, 0.60f, 0.61f}, {0.16f, 0.17f, 0.19f}, {0.05f, 0.05f, 0.06f}, {0.13f, 0.18f, 0.30f}, {0.27f, 0.38f, 0.55f}, {0.55f, 0.68f, 0.80f},
                                       {0.52f, 0.12f, 0.15f}, {0.78f, 0.35f, 0.28f}, {0.85f, 0.64f, 0.62f}, {0.24f, 0.33f, 0.22f}, {0.50f, 0.52f, 0.34f}, {0.80f, 0.66f, 0.40f}, {0.42f, 0.29f, 0.20f}};
    bool done = false;
    if (ui20::colorProperty("Dye", &v.color.r, &done)) { put("color.r", v.color.r); put("color.g", v.color.g); put("color.b", v.color.b); }
    if (done) anyCommit = true;
    const float sw = std::floor((ImGui::GetContentRegionAvail().x - 6.0f * 3.0f) / 7.0f);
    for (int i = 0; i < 14; ++i) {
        if (i % 7) ImGui::SameLine(0.0f, 3.0f);
        ImGui::PushID(500 + i);
        if (ImGui::ColorButton("##dye", ImVec4(kDye[i].r, kDye[i].g, kDye[i].b, 1.0f), ImGuiColorEditFlags_NoTooltip, ImVec2(sw, 16.0f))) set({{"color", {kDye[i].r, kDye[i].g, kDye[i].b}}});
        ImGui::PopID();
    }
    auto choice = [&](const char* lbl, const std::vector<const char*>& names, float cur, const char* arg) {
        const int c = std::clamp(int(cur + 0.5f), 0, int(names.size()) - 1);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
        if (ImGui::BeginCombo(lbl, names[size_t(c)])) {
            for (size_t i = 0; i < names.size(); ++i) if (ImGui::Selectable(names[i], int(i) == c)) set({{arg, names[i]}});
            ImGui::EndCombo();
        }
        uiProbeNote(lbl);
    };
    choice("Weave", weaveNames(), v.weave, "weave");
    choice("Print", printNames(), v.pattern, "print");
    if (v.pattern > 0.5f) {
        if (ui20::colorProperty("Print colour", &v.patternColor.r, &done)) { put("pattern_color.r", v.patternColor.r); put("pattern_color.g", v.patternColor.g); put("pattern_color.b", v.patternColor.b); }
        if (done) anyCommit = true;
    }
    const char* group = "";
    for (const auto& f : fabricFields()) {
        if (!std::strcmp(f.group, "Print") && v.pattern < 0.5f) continue;
        if (!std::strcmp(f.group, "Weave") && v.weave < 0.5f) continue;
        if (std::strcmp(group, f.group)) { group = f.group; ImGui::TextColored(kColTextDisabled, "%s", group); }
        char fmt[20];
        std::snprintf(fmt, sizeof fmt, "%%.%df%s%s", !std::strcmp(f.unit, "deg") ? 0 : *f.unit ? 1 : 2, *f.unit ? " " : "", f.unit);
        if (studioSlider(f.label, &(v.*(f.ptr)), f.lo, f.hi, base.*(f.ptr), fmt, nullptr, ctx.fontMono)) put(f.id, v.*(f.ptr));
        dragged(anyCommit);
    }
    const auto it = b.fabric.find(key);
    if (it != b.fabric.end()) {
        if (ImGui::SmallButton(ui.fabricRegion.empty() ? "Back to the original fabric" : "Same as the whole garment")) set({{"reset", true}});
        if (it->second.size() > 1) { ImGui::SameLine(); if (ImGui::SmallButton("Reset every region")) set({{"reset_all", true}, {"reset", true}}); }
    }
}

// ------------------------------------------------------------------------------------------------ height ruler
static void drawRuler(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    if (!ui.showRuler || !ctx.body || !ctx.body->ready() || !ctx.body->enabled || !ctx.camera) return;
    const BodySystem& b = *ctx.body;
    const glm::mat4 vp = ctx.camera->projectionMatrix(float(vm.vw) / float(std::max(1, vm.vh))) * ctx.camera->viewMatrix();
    const float H = standingHeightM(ctx), y0 = b.floorY();
    // stands beside the body, on the right of the picture, at the depth of the body
    const float yaw = glm::radians(ctx.camera->yawDeg());
    const glm::vec3 right(std::cos(yaw), 0.0f, -std::sin(yaw)), hips = b.jointWorld(0), at = glm::vec3(hips.x, y0, hips.z) + right * 0.46f;
    auto P = [&](float up, float out) { return groom20::toScreen(vp, vm, ctx.fbHeight, at + glm::vec3(0, up, 0) + right * out); };
    ImDrawList* d = ImGui::GetBackgroundDrawList();
    const float top = float(ctx.fbHeight) - float(vm.vy) - float(vm.vh);
    d->PushClipRect(ImVec2(float(vm.vx), top), ImVec2(float(vm.vx + vm.vw), top + float(vm.vh)), true);
    const float px10 = std::abs(P(0.1f, 0).y - P(0.0f, 0).y);      // pixels in ten centimetres
    const ImU32 line = IM_COL32(214, 220, 230, 230), soft = IM_COL32(214, 220, 230, 120);
    const int last = int(std::ceil(H * 100.0f / 10.0f)) * 10;
    d->AddLine(P(0, 0), P(float(last) * 0.01f, 0), line, 1.5f);
    const int step = px10 > 60.0f ? 1 : px10 > 14.0f ? 5 : 10, text = px10 > 26.0f ? 10 : px10 > 12.0f ? 20 : 50;
    for (int cm = 0; cm <= last; cm += step) {
        const bool big = cm % 10 == 0;
        const ImVec2 a = P(float(cm) * 0.01f, 0), e = P(float(cm) * 0.01f, big ? 0.035f : cm % 5 == 0 ? 0.022f : 0.012f);
        d->AddLine(a, e, big ? line : soft, big ? 1.5f : 1.0f);
        if (cm % text == 0 && std::abs(float(cm) * 0.01f - H) * px10 * 10.0f > 15.0f) { char t[12]; std::snprintf(t, sizeof t, "%d", cm); d->AddText(ImVec2(e.x + 4.0f, e.y - 7.0f), line, t); }
    }
    const ImVec2 h0 = groom20::toScreen(vp, vm, ctx.fbHeight, glm::vec3(hips.x, y0 + H, hips.z)), h1 = P(H, 0.0f);
    d->AddLine(h0, h1, kU32Accent, 1.5f);
    char t[32];
    std::snprintf(t, sizeof t, "%.1f cm", H * 100.0f);
    const ImVec2 ts = ImGui::CalcTextSize(t), p(h1.x + 16.0f, h1.y - ts.y * 0.5f);
    d->AddRectFilled(ImVec2(p.x - 6, p.y - 3), ImVec2(p.x + ts.x + 6, p.y + ts.y + 3), IM_COL32(23, 25, 29, 235), 4.0f);
    d->AddText(p, kU32Accent, t);
    d->PopClipRect();
    uiProbeRect("ruler:height", p.x - 6, p.y - 3, p.x + ts.x + 6, p.y + ts.y + 3);
}

}  // namespace detail21
