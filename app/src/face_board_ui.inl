// HD Face Control: every control of FaceRig.hpp on one board. Rails and pads lie on this character's live face where the muscle
// is; what has no place on the skin (gaze, lips, tongue, neck, head, wrinkles) stands in the columns beside it.
// L is on the right, as when the character looks at you. Drag a knob; double-click lets go; Ctrl while dragging is finer.

namespace faceboard {

static std::string controlName(const FaceControl& c, bool sym) { return std::string(c.label) + (c.side == 'C' ? "" : sym ? "" : c.side == 'L' ? " L" : " R"); }

// one control as a row of the inspector; with symmetry the two sides share the row
static void row(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, int i, bool& commit, const char* flt = nullptr) {
    const FaceControl& c = faceControls()[size_t(i)];
    if (ui.muscleSymmetry && c.side == 'R' && c.k != kRxEyeTurnR && c.k != kRxEyeLiftR) return;
    const bool sym = ui.muscleSymmetry && c.side == 'L' && !(c.kind == FaceControl::Rig && (c.k == kRxEyeTurnL || c.k == kRxEyeLiftL));
    float v = faceControlGet(*ctx.expr, i);
    const std::string lbl = controlName(c, sym);
    ImGui::PushID(c.id);
    if (studioSlider(lbl.c_str(), &v, c.lo, c.hi, 0.0f, c.hi > 10.0f ? "%.1f" : "%.2f", flt, ctx.fontMono)) { faceControlSet(*ctx.expr, i, v, sym); ctx.dirtyGeometry = true; }
    if (ImGui::IsItemDeactivatedAfterEdit()) commit = true;
    ImGui::PopID();
}

static void group(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, const char* name, bool& commit, const char* flt = nullptr) {
    for (int i = 0; i < int(faceControls().size()); ++i) if (!std::strcmp(faceControls()[size_t(i)].group, name)) row(ctx, ui, i, commit, flt);
}

struct Knob {   // a rail (one or two controls against each other) or a pad (two axes)
    const char* xPos; const char* xNeg; const char* yPos; const char* yNeg;   // control ids without side; nullptr = axis unused
    int lm; float dx, dy;                                                     // landmark (character's left) + offset in eye distances
};
static const std::vector<Knob>& knobs() {
    static const std::vector<Knob> k = {
        {nullptr, nullptr, "brow.height", nullptr, 27, 0.0f, -0.68f},
        {nullptr, nullptr, "brow.inner", nullptr, 22, 0.02f, -0.22f},
        {nullptr, nullptr, "brow.lower", nullptr, 24, 0.0f, -0.20f},
        {nullptr, nullptr, "brow.outer", nullptr, 26, 0.02f, -0.22f},
        {nullptr, nullptr, "eye.wide", "eye.close", 43, 0.06f, -0.01f},
        {nullptr, nullptr, "eye.lowerlid", nullptr, 47, -0.06f, 0.14f},
        {nullptr, nullptr, "eye.squint", nullptr, 45, 0.16f, 0.0f},
        {nullptr, nullptr, "cheek.raise", nullptr, 46, 0.04f, 0.40f},
        {"cheek.puff", "cheek.suck", nullptr, nullptr, 54, 0.40f, -0.06f},
        {nullptr, nullptr, "nose.wrinkle", nullptr, 27, 0.10f, 0.30f},
        {"nose.flare", nullptr, "nose.sneer", nullptr, 35, 0.16f, -0.10f},
        {nullptr, nullptr, "cheek.fold", nullptr, 35, 0.34f, 0.12f},
        {"mouth.stretch", "mouth.dimple", "mouth.smile", "mouth.frown", 54, 0.10f, 0.0f},
        {nullptr, nullptr, "mouth.upper", nullptr, 52, 0.05f, -0.06f},
        {nullptr, nullptr, "mouth.lower", nullptr, 56, 0.05f, 0.09f},
        {nullptr, nullptr, "jaw.chin", nullptr, 8, 0.0f, -0.20f},
        {"jaw.side", nullptr, nullptr, "jaw.open", 8, 0.0f, 0.10f},
        {nullptr, nullptr, "ear.up", nullptr, 16, 0.07f, 0.0f},
        {nullptr, nullptr, "neck.tighten", nullptr, 11, -0.10f, 0.34f},
    };
    return k;
}

// a knob inside [-1, 1]^2; both ids may be missing. Drags are absolute from where the knob stood, so nothing drifts.
static void knob(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, ImDrawList* d, const std::string& key, ImVec2 c, float half, int xp, int xn, int yp, int yn, bool mirrorX, bool& commit, const char* title = nullptr) {
    ExpressionParams& ex = *ctx.expr;
    const auto& T = faceControls();
    auto axis = [&](int p, int n) {   // position on the axis, -1..1
        float v = 0.0f;
        if (p >= 0) { const float x = faceControlGet(ex, p); v += x < 0 ? x / std::max(1e-3f, -T[size_t(p)].lo) : x / T[size_t(p)].hi; }
        if (n >= 0) v -= faceControlGet(ex, n) / T[size_t(n)].hi;
        return std::clamp(v, -1.0f, 1.0f);
    };
    auto put = [&](int p, int n, float v) {
        if (p >= 0) faceControlSet(ex, p, v >= 0 ? v * T[size_t(p)].hi : n >= 0 ? 0.0f : -v * T[size_t(p)].lo, ui.muscleSymmetry);
        if (n >= 0) faceControlSet(ex, n, v < 0 ? -v * T[size_t(n)].hi : 0.0f, ui.muscleSymmetry);
    };
    const bool hx = xp >= 0 || xn >= 0, hy = yp >= 0 || yn >= 0;
    const float loX = xn >= 0 || (xp >= 0 && T[size_t(xp)].lo < 0) ? -1.0f : 0.0f, loY = yn >= 0 || (yp >= 0 && T[size_t(yp)].lo < 0) ? -1.0f : 0.0f;
    const float hiX = xp >= 0 ? 1.0f : 0.0f, hiY = yp >= 0 ? 1.0f : 0.0f;
    const float sx = mirrorX ? -1.0f : 1.0f;                       // outwards is to the left for the character's right side
    const float x0 = hx ? std::min(loX * sx, hiX * sx) : -0.0f, x1 = hx ? std::max(loX * sx, hiX * sx) : 0.0f;
    const ImVec2 r0(c.x + x0 * half - (hx ? 0 : 7), c.y - (hy ? hiY * half : 7)), r1(c.x + x1 * half + (hx ? 0 : 7), c.y - (hy ? loY * half : -7));
    ImGui::SetCursorScreenPos(ImVec2(r0.x - 3, r0.y - 3));
    ImGui::PushID(key.c_str());
    ImGui::InvisibleButton("##k", ImVec2(r1.x - r0.x + 6, r1.y - r0.y + 6));
    uiProbeNote(("rig:" + key).c_str());
    static float startX = 0, startY = 0;
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    float vx = hx ? axis(xp, xn) : 0.0f, vy = hy ? axis(yp, yn) : 0.0f;
    if (ImGui::IsItemActivated()) { startX = vx; startY = vy; }
    if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { if (hx) put(xp, xn, 0); if (hy) put(yp, yn, 0); startX = startY = 0; ctx.dirtyGeometry = true; commit = true; }
    else if (act && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1.0f)) {
        const ImVec2 dd = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 1.0f);
        const float k = (ImGui::GetIO().KeyCtrl ? 0.25f : 1.0f) / half;
        const float nx = std::clamp(startX + sx * dd.x * k, loX, hiX), ny = std::clamp(startY - dd.y * k, loY, hiY);
        if (hx && nx != vx) { put(xp, xn, nx); ctx.dirtyGeometry = true; }
        if (hy && ny != vy) { put(yp, yn, ny); ctx.dirtyGeometry = true; }
        vx = nx; vy = ny;
    }
    if (ImGui::IsItemDeactivated()) commit = true;
    const bool used = std::abs(vx) > 0.02f || std::abs(vy) > 0.02f;
    const ImU32 col = act ? IM_COL32(120, 226, 96, 255) : used ? IM_COL32(245, 190, 95, 255) : hov ? IM_COL32(150, 205, 255, 255) : IM_COL32(238, 242, 248, 235);
    const ImU32 rail = hov || act ? IM_COL32(255, 255, 255, 220) : IM_COL32(255, 255, 255, 130);
    if (hx && hy) { d->AddRectFilled(r0, r1, IM_COL32(12, 14, 18, 120), 3.0f); d->AddRect(r0, r1, rail, 3.0f); d->AddLine(ImVec2(r0.x, c.y), ImVec2(r1.x, c.y), IM_COL32(255, 255, 255, 40)); d->AddLine(ImVec2(c.x, r0.y), ImVec2(c.x, r1.y), IM_COL32(255, 255, 255, 40)); }
    else {
        const ImVec2 a = hx ? ImVec2(r0.x, c.y) : ImVec2(c.x, r0.y), b = hx ? ImVec2(r1.x, c.y) : ImVec2(c.x, r1.y);
        d->AddLine(a, b, IM_COL32(12, 14, 18, 170), 4.0f); d->AddLine(a, b, rail, 1.6f);
        d->AddCircleFilled(c, 1.8f, rail);
    }
    const ImVec2 kp(c.x + sx * vx * half, c.y - vy * half);
    d->AddCircleFilled(kp, hov || act ? 6.5f : 5.0f, IM_COL32(12, 14, 18, 200)); d->AddCircleFilled(kp, hov || act ? 5.2f : 3.8f, col);
    if (title) { const ImVec2 ts = ImGui::CalcTextSize(title); d->AddText(ImVec2(c.x - 0.5f * ts.x, r1.y + 4), kU32TextMuted, title); }
    if (hov || act) {
        std::string t;
        for (int i : {yp, yn, xp, xn}) if (i >= 0) {
            char b[160];
            std::snprintf(b, sizeof b, "%s%s  %.2f %s", t.empty() ? "" : "\n", controlName(T[size_t(i)], ui.muscleSymmetry).c_str(), faceControlGet(ex, i), T[size_t(i)].unit);
            t += b;
        }
        ImGui::SetTooltip("%s", t.c_str());
    }
    ImGui::PopID();
}

static void keyFaceNow(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, bool all) {
    if (!ctx.timeline) return;
    Timeline& tl = *ctx.timeline;
    const int n = tl.keyChannels(buildCharacterChannels(ctx.expr, nullptr), !all);
    char msg[80];
    std::snprintf(msg, sizeof msg, n ? "%d face channels keyed at frame %d" : "The face has not changed since the last key", n, int(std::lround(tl.time * tl.fps)));
    setStudioToast(ui, msg);
    gHistory.pushIfChanged(ctx);
}

static void wrinkles(CharacterCreatorContext& ctx, bool& commit, const char* flt = nullptr) {
    ExpressionParams& ex = *ctx.expr;
    if (studioSlider("Wrinkles from expression", &ex.wrinkleAuto, 0.0f, 2.0f, 1.0f, "%.2f", flt, ctx.fontMono)) ctx.dirtyGeometry = true;
    if (ImGui::IsItemDeactivatedAfterEdit()) commit = true;
    for (int i = 0; i < kWrinkleRegions; ++i) {
        if (studioSlider(kWrinkleRegion[i].label, &ex.wrinkle[i], 0.0f, 1.0f, 0.0f, "%.2f", flt, ctx.fontMono)) ctx.dirtyGeometry = true;
        if (ImGui::IsItemDeactivatedAfterEdit()) commit = true;
    }
}

}  // namespace faceboard

static void drawHDFaceControlWindow(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui) {
    using namespace faceboard;
    if (!ui.showHDFaceControl || !ctx.expr) return;
    const ViewportMetrics vm = computeViewportMetrics(ctx.fbWidth, ctx.fbHeight, ui);
    const float W = std::min(960.0f, float(ctx.fbWidth) - 40.0f), H = std::min(680.0f, float(vm.panelH) - 16.0f);
    ImGui::SetNextWindowPos(ImVec2(std::max(8.0f, float(ctx.fbWidth) - W - 12.0f), vm.topH + 8.0f), ImGuiCond_Appearing);
    ImGui::SetNextWindowSize(ImVec2(W, H), ImGuiCond_Appearing);
    ImGui::SetNextWindowSizeConstraints(ImVec2(620, 420), ImVec2(4000, 4000));
    if (ImGui::Begin("HD Face Control", &ui.showHDFaceControl, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        bool commit = false;
        ExpressionParams& ex = *ctx.expr;
        // header
        ImGui::Checkbox("Both sides", &ui.muscleSymmetry); uiProbeNote("Mirror Symmetry");
        gHistory.symFacs = ui.muscleSymmetry;
        ImGui::SameLine(0, 12);
        if (ImGui::Button("Reset all", ImVec2(84, 0))) { faceControlsReset(ex); for (float& w : ex.wrinkle) w = 0.0f; ui.activeViseme = ui.activeExprStyle = -1; ctx.dirtyGeometry = true; commit = true; }
        ImGui::SameLine(0, 4);
        if (ImGui::Button("Set key", ImVec2(76, 0))) keyFaceNow(ctx, ui, false);
        ui20::tip("Set key", nullptr, "Key the changed face channels at the playhead");
        ImGui::SameLine(0, 12);
        static const char* const kVis[8] = {"AA", "EE", "IH", "OH", "OO", "FV", "MBP", "SH"};
        for (int i = 0; i < 8; ++i) {
            if (i) ImGui::SameLine(0, 2); else ImGui::SameLine(0, 4);
            ImGui::PushID(700 + i);
            if (studioTabBtn(kVis[i], ui.activeViseme == i, ImVec2(36, 22), ctx.fontSmall)) { ui.activeViseme = i; if (act.applyViseme) act.applyViseme(i, ui.visemeStrength); commit = true; }
            ImGui::PopID();
        }
        const ImVec2 av = ImGui::GetContentRegionAvail();
        const float side = std::clamp(av.x * 0.255f, 170.0f, 260.0f), mid = av.x - 2 * side - 12.0f;
        // left column: head, gaze, tongue, neck
        if (ImGui::BeginChild("##hdLeft", ImVec2(side, av.y))) {
            studioSectionHeader("Eyes", ctx.fontBold);
            group(ctx, ui, "Eyes", commit);
            studioSectionHeader("Tongue", ctx.fontBold);
            group(ctx, ui, "Tongue", commit);
            studioSectionHeader("Head & neck", ctx.fontBold);
            group(ctx, ui, "Head", commit); group(ctx, ui, "Neck", commit); group(ctx, ui, "Ears", commit);
        }
        ImGui::EndChild();
        ImGui::SameLine(0, 6);
        // the face
        if (ImGui::BeginChild("##hdFace", ImVec2(mid, av.y), 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
            const facemap::Bind& B = facemap::bind(ctx);
            const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + mid, a.y + av.y);
            ImDrawList* d = ImGui::GetWindowDrawList();
            d->AddRectFilled(a, b, IM_COL32(26, 28, 32, 255), 6.0f);
            if (B.ok) {
                const facemap::FaceView v = facemap::faceView(B, a, b, std::max(3.7f, 2.75f * av.y / mid));
                facemap::paintFace(d, ctx, v, 0.62f);
                const float half = std::clamp(0.115f * B.iod * v.scale, 11.0f, 26.0f);
                auto id = [&](const char* base, char s) { if (!base) return -1; const int i = faceControlIndex(std::string(base) + "." + s); return i >= 0 ? i : faceControlIndex(base); };
                for (const auto& k : knobs()) {
                    const char* main = k.yPos ? k.yPos : k.xPos ? k.xPos : k.yNeg;
                    const bool sided = faceControlIndex(std::string(main) + ".L") >= 0;
                    for (int s = 0; s < (sided ? 2 : 1); ++s) {
                        const char sd = s ? 'R' : 'L';
                        glm::vec3 p = B.lm[size_t(s ? facemap::kMirrorLm[k.lm] : k.lm)];
                        p.x += (s ? -k.dx : k.dx) * B.iod; p.y -= k.dy * B.iod;
                        const ImVec2 c = v.at(p);
                        if (c.x < a.x + 10 || c.x > b.x - 10 || c.y < a.y + 10 || c.y > b.y - 10) continue;
                        knob(ctx, ui, d, std::string(main) + (sided ? std::string(".") + sd : ""), c, half, id(k.xPos, sd), id(k.xNeg, sd), id(k.yPos, sd), id(k.yNeg, sd), s == 1, commit);
                    }
                }
                // corner pads
                auto C = [](const char* i) { return faceControlIndex(i); };
                const float pd = 24.0f, bx = a.x + 40, ex1 = b.x - 40;
                knob(ctx, ui, d, "pad.head", ImVec2(bx, a.y + 40), pd, C("head.turn"), -1, -1, C("head.nod"), false, commit, "Head");
                knob(ctx, ui, d, "pad.look", ImVec2(ex1, a.y + 40), pd, C("eye.look.side"), -1, C("eye.look.up"), -1, false, commit, "Look");
                knob(ctx, ui, d, "pad.mouth", ImVec2(bx, b.y - 48), pd, C("mouth.side"), -1, C("mouth.updown"), -1, false, commit, "Mouth");
                knob(ctx, ui, d, "pad.lips", ImVec2(ex1, b.y - 48), pd, C("lips.funnel"), C("lips.pucker"), C("lips.toward"), -1, false, commit, "Pucker | Funnel");
                ScopedFont sm(ctx.fontSmall);
                d->AddText(ImVec2(a.x + 8, a.y + 0.5f * av.y), kU32TextDisabled, "R"); d->AddText(ImVec2(b.x - 16, a.y + 0.5f * av.y), kU32TextDisabled, "L");
            }
        }
        ImGui::EndChild();
        ImGui::SameLine(0, 6);
        if (ImGui::BeginChild("##hdRight", ImVec2(side, av.y))) {
            studioSectionHeader("Lips", ctx.fontBold);
            group(ctx, ui, "Lips", commit);
            for (const char* i : {"mouth.side", "mouth.updown", "mouth.wide", "mouth.pull.L", "mouth.pull.R", "jaw.forward"}) row(ctx, ui, faceControlIndex(i), commit);
            studioSectionHeader("Wrinkles", ctx.fontBold);
            wrinkles(ctx, commit);
        }
        ImGui::EndChild();
        if (commit) gHistory.pushIfChanged(ctx);
    }
    ImGui::End();
}
