// Phase 20 Feature Editor: manual editing of every facial feature (docs/studio_morph_editor.md). Included by
// CharacterCreatorUI.cpp after mesh_editor_ui.inl.
//   * feature list: Head, Brows, Eyes, Nose, Cheeks, Mouth, Teeth, Jaw, Ears, Hair
//   * per feature: rendered presets on this character (starting points), EVERY manual parameter of the shared field table
//     (include/FeatureFields.hpp, the same table the agent's face.morph uses) in physical units, appearance (iris, lips,
//     teeth / gums, brow groom and colour), reset, "Sculpt region" (real mesh sculpt with the feature's regions selected)
//   * viewport handles on the actual surface landmarks (68 iBUG points embedded on the evaluated mesh): drag along the head's
//     own X / Y / Z axes as projected on screen; each axis drives a parameter in physical units, mirrored for left / right
//     handles, with a live readout; one undo step per drag

namespace feature20 {

struct Feature { const char* id; const char* label; const char* icon; const char* group; const char* presetCat; std::vector<std::string> regions; };
static const std::vector<Feature>& features() {
    static const std::vector<Feature> f = {
        {"head", "Head", fbicon::kUser, "head", "Head", {"Skull", "Forehead", "Temple"}},
        {"brows", "Brows", fbicon::kSpline, "brows", nullptr, {"Brow ridge"}},
        {"eyes", "Eyes", fbicon::kEye, "eyes", "Eyes", {"Upper eyelid", "Lower eyelid", "Eye socket"}},
        {"nose", "Nose", fbicon::kTriangleAlert, "nose", "Nose", {"Nose bridge", "Nose tip", "Nose wing", "Nostril sill"}},
        {"cheeks", "Cheeks", fbicon::kCircle, "cheeks", "Cheek", {"Cheek", "Nasolabial"}},
        {"mouth", "Mouth", fbicon::kSmile, "mouth", "Mouth", {"Upper lip", "Lower lip", "Mouth corner"}},
        {"teeth", "Teeth", fbicon::kSquare, "teeth", nullptr, {}},
        {"jaw", "Jaw", fbicon::kShapes, "jaw", "Jaw", {"Chin", "Jawline"}},
        {"ears", "Ears", fbicon::kEar, "ears", "Ear", {"Ear"}},
        {"hair", "Hair", fbicon::kWind, "hair", nullptr, {}}};
    return f;
}

// viewport handle: a surface point (landmarks, or a special anchor) and up to three parameters along head-local X / Y / Z
struct Handle {
    const char* label;
    std::vector<int> lms;      // iBUG-68 landmarks averaged; -1 = top of the skull, -2 = ear region centroid,
                               // -3 / -4 = edge of the upper / lower front teeth, -5 = tip of the upper canine
    int side;                  // 0 centre, +1 subject's left (+X), -1 right: X drags are mirrored so "outward" = +
    const char* fx; float gx;  // field driven by the X drag, gain (field units per mm)
    const char* fy; float gy;
    const char* fz; float gz;
};
static std::vector<Handle> handlesFor(const std::string& id) {
    if (id == "nose") return {{"Tip", {30}, 0, nullptr, 0, "nose.tipRotationDeg", 2.5f, "nose.tipProjectionMm", 1.0f},
                              {"Bridge", {28}, 0, nullptr, 0, "nose.dorsumCurvatureMm", 1.0f, "nose.bridgeHeightMm", 1.0f},
                              {"Wing", {35}, +1, "nose.alarWidthMm", 1.0f, nullptr, 0, "nose.alarFlareMm", 1.0f},
                              {"Wing", {31}, -1, "nose.alarWidthMm", 1.0f, nullptr, 0, "nose.alarFlareMm", 1.0f},
                              {"Nostrils", {33}, 0, "nose.nostrilWidthMm", 0.6f, "nose.nostrilOrientationDeg", 2.0f, "nose.columellaProjectionMm", 1.0f}};
    if (id == "eyes") return {{"Eye", {43, 44, 46, 47}, +1, "eyeSizePct", 2.5f, "upperLidFoldMm", 0.6f, "eyeDepthMm", -1.0f},
                              {"Eye", {37, 38, 40, 41}, -1, "eyeSizePct", 2.5f, "upperLidFoldMm", 0.6f, "eyeDepthMm", -1.0f},
                              {"Outer corner", {45}, +1, "interpupillaryMm", 0.5f, "canthalTiltDeg", 2.5f, nullptr, 0},
                              {"Outer corner", {36}, -1, "interpupillaryMm", 0.5f, "canthalTiltDeg", 2.5f, nullptr, 0}};
    if (id == "brows") return {{"Brow", {24}, +1, nullptr, 0, "brow.verticalOffsetMm", 1.0f, nullptr, 0},
                               {"Brow", {19}, -1, nullptr, 0, "brow.verticalOffsetMm", 1.0f, nullptr, 0},
                               {"Arch", {25}, +1, "brow.archPeakPos", 0.02f, "brow.archHeight", 0.12f, nullptr, 0},
                               {"Arch", {18}, -1, "brow.archPeakPos", 0.02f, "brow.archHeight", 0.12f, nullptr, 0},
                               {"Tail", {26}, +1, "brow.tailLength", 0.05f, "brow.thickness", 0.08f, nullptr, 0},
                               {"Tail", {17}, -1, "brow.tailLength", 0.05f, "brow.thickness", 0.08f, nullptr, 0}};
    if (id == "mouth") return {{"Corner", {54}, +1, "mouthWidthMm", 1.0f, "lipCornerLiftMm", 1.0f, nullptr, 0},
                               {"Corner", {48}, -1, "mouthWidthMm", 1.0f, "lipCornerLiftMm", 1.0f, nullptr, 0},
                               {"Upper lip", {51}, 0, nullptr, 0, "upperLipVolume", 0.18f, "cupidsBow", 0.15f},
                               {"Lower lip", {57}, 0, nullptr, 0, "lowerLipVolume", -0.18f, nullptr, 0},
                               {"Philtrum", {33, 51}, 0, nullptr, 0, nullptr, 0, "philtrumDepthMm", -1.0f}};
    if (id == "jaw") return {{"Jaw angle", {12}, +1, "jawWidthMm", 1.0f, nullptr, 0, "jawlineDefinition", 0.15f},
                             {"Jaw angle", {4}, -1, "jawWidthMm", 1.0f, nullptr, 0, "jawlineDefinition", 0.15f},
                             {"Chin", {8}, 0, nullptr, 0, "chinHeightMm", -1.0f, "chinProjectionMm", 1.0f},
                             {"Chin side", {9}, +1, "chinWidthMm", 1.0f, nullptr, 0, nullptr, 0},
                             {"Chin side", {7}, -1, "chinWidthMm", 1.0f, nullptr, 0, nullptr, 0}};
    if (id == "cheeks") return {{"Cheek", {15, 35, 45}, +1, "cheekFullnessMm", 1.0f, nullptr, 0, "cheekboneProminenceMm", 1.0f},
                                {"Cheek", {1, 31, 36}, -1, "cheekFullnessMm", 1.0f, nullptr, 0, "cheekboneProminenceMm", 1.0f}};
    if (id == "head") return {{"Crown", {-1}, 0, nullptr, 0, "craniumHeightMm", 1.0f, nullptr, 0},
                              {"Temple", {16}, +1, "templeWidthMm", 1.0f, nullptr, 0, nullptr, 0},
                              {"Temple", {0}, -1, "templeWidthMm", 1.0f, nullptr, 0, nullptr, 0}};
    if (id == "ears") return {{"Ear", {-2}, +1, "earProtrusionDeg", 3.0f, "earVerticalMm", 1.0f, "earTiltDeg", 2.5f},
                              {"Ear", {-2}, -1, "earProtrusionDeg", 3.0f, "earVerticalMm", 1.0f, "earTiltDeg", 2.5f}};
    if (id == "teeth") return {{"Upper teeth", {-3}, 0, "teeth.archWidthMm", 1.0f, "teeth.lengthPct", -5.0f, "teeth.upperProtrusionMm", 1.0f},
                               {"Lower teeth", {-4}, 0, "teeth.lowerShiftMm", 1.0f, "teeth.worn", -0.3f, "teeth.lowerProtrusionMm", 1.0f},
                               {"Canine", {-5}, +1, nullptr, 0, "teeth.canineMm", -1.0f, nullptr, 0},
                               {"Canine", {-5}, -1, nullptr, 0, "teeth.canineMm", -1.0f, nullptr, 0}};
    return {};
}

struct FieldRef { float* p = nullptr; float lo = 0, hi = 0; const char* label = ""; const char* unit = ""; bool brow = false; };
static FieldRef fieldRef(CharacterCreatorContext& ctx, const char* name) {
    FieldRef r;
    if (!name) return r;
    if (std::strncmp(name, "brow.", 5) == 0) {
        if (!ctx.brow) return r;
        for (const auto& b : browFields())
            if (std::strcmp(b.name, name) == 0) { r.p = &(ctx.brow->*(b.ptr)); r.lo = b.lo; r.hi = b.hi; r.label = b.label; r.unit = b.unit; r.brow = true; }
        return r;
    }
    if (!ctx.expr || !ctx.nose) return r;
    const FeatureField* f = featureField(name);
    if (!f) return r;
    r.p = featurePtr(ctx.expr->sculpt, *ctx.nose, name);
    r.lo = f->lo; r.hi = f->hi; r.label = f->label; r.unit = f->unit;
    return r;
}

struct DragState { int handle = -1; ImVec2 press; float start[3] = {0, 0, 0}; } drag;

static bool anchorPoint(CharacterCreatorContext& ctx, const Handle& h, glm::vec3& out) {
    const MeshEditor* me = ctx.meshEditor;
    if (!me || !me->ready() || !ctx.meshData || !me->hasLandmarks()) return false;
    const auto& P = ctx.meshData->currentPositions;
    if (P.size() != me->vertexCount()) return false;
    if (h.lms.size() == 1 && h.lms[0] == -1) {   // top of the skull: highest skin vertex
        float best = -1e9f;
        for (size_t i = 0; i < P.size(); ++i)
            if (me->regionName(me->regionOf(int(i))) == "Skull" && P[i].y > best) { best = P[i].y; out = P[i]; }
        return best > -1e8f;
    }
    if (h.lms.size() == 1 && h.lms[0] == -2) {   // ear region centroid on the handle's side
        glm::vec3 c(0.0f); int n = 0;
        for (size_t i = 0; i < P.size(); i += 2)
            if (me->regionName(me->regionOf(int(i))) == "Ear" && (ctx.meshData->restPositions[i].x > 0.0f) == (h.side > 0)) { c += P[i]; ++n; }
        if (!n) return false;
        out = c / float(n);
        return true;
    }
    if (h.lms.size() == 1 && h.lms[0] <= -3) {   // the enamel is 32 equal shells: upper row first, from the character's right
        const auto& ids = ctx.meshData->vertexSubunitIds;
        if (ids.size() != P.size()) return false;
        static std::vector<uint32_t> teeth;
        static const void* owner = nullptr;
        static size_t count = 0;
        if (owner != ctx.meshData || count != P.size()) {
            owner = ctx.meshData; count = P.size(); teeth.clear();
            for (size_t i = 0; i < count; ++i) if (int(ids[i] + 0.5f) == 8) teeth.push_back(uint32_t(i));
        }
        if (teeth.empty() || teeth.size() % 32) return false;
        const size_t per = teeth.size() / 32;
        const bool up = h.lms[0] != -4;
        const std::vector<size_t> which = h.lms[0] == -5 ? std::vector<size_t>{h.side > 0 ? size_t(10) : size_t(5)} : up ? std::vector<size_t>{7, 8} : std::vector<size_t>{23, 24};
        glm::vec3 lo(1e9f), hi(-1e9f);
        for (size_t t : which) for (size_t j = 0; j < per; ++j) { lo = glm::min(lo, P[teeth[t * per + j]]); hi = glm::max(hi, P[teeth[t * per + j]]); }
        out = glm::vec3(0.5f * (lo.x + hi.x), up ? lo.y : hi.y, hi.z);
        return true;
    }
    glm::vec3 c(0.0f);
    for (int l : h.lms) c += me->landmark(P, l);
    out = c / float(h.lms.size());
    return true;
}

}  // namespace feature20

// Viewport handles of the selected feature (called every frame).
static void drawFeatureHandles(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    using namespace feature20;
    if (!ui.featureHandles || ui.meshEdit || ui.feature < 0 || ui.feature >= int(features().size()) || !ctx.camera) return;
    if (ctx.camera->distance() > 1.05f) return;   // hide fine facial dots when zoomed out to full body
    const auto hs = handlesFor(features()[size_t(ui.feature)].id);
    if (hs.empty()) return;
    const float aspect = float(vm.vw) / float(std::max(1, vm.vh));
    const glm::mat4 mvp = ctx.camera->projectionMatrix(aspect) * ctx.camera->viewMatrix() * ctx.headModel;
    const float top = float(ctx.fbHeight) - float(vm.vy) - float(vm.vh);
    auto proj = [&](const glm::vec3& p, ImVec2& out) {
        const glm::vec4 c = mvp * glm::vec4(p, 1.0f);
        if (c.w <= 1e-5f) return false;
        out = ImVec2(float(vm.vx) + (c.x / c.w * 0.5f + 0.5f) * float(vm.vw), top + (0.5f - c.y / c.w * 0.5f) * float(vm.vh));
        return true;
    };
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* d = ImGui::GetForegroundDrawList();
    const bool overUi = ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow);
    int hot = -1;
    std::vector<ImVec2> sp(hs.size());
    std::vector<bool> ok(hs.size(), false);
    std::vector<glm::vec3> wp(hs.size());
    for (size_t i = 0; i < hs.size(); ++i) {
        if (!anchorPoint(ctx, hs[i], wp[i]) || !proj(wp[i], sp[i])) continue;
        ok[i] = true;
        uiProbeRect(std::string("fhandle:") + features()[size_t(ui.feature)].id + ":" + hs[i].label + (hs[i].side > 0 ? ":L" : hs[i].side < 0 ? ":R" : ""),
                    sp[i].x - 6, sp[i].y - 6, sp[i].x + 6, sp[i].y + 6);
        if (!overUi && std::abs(io.MousePos.x - sp[i].x) < 9 && std::abs(io.MousePos.y - sp[i].y) < 9) hot = int(i);
    }
    if (drag.handle >= 0 || hot >= 0) ImGui::SetNextFrameWantCaptureMouse(true);
    if (hot >= 0 && drag.handle < 0 && ImGui::IsMouseClicked(0)) {
        drag.handle = hot;
        drag.press = io.MousePos;
        const Handle& h = hs[size_t(hot)];
        const char* fs[3] = {h.fx, h.fy, h.fz};
        for (int k = 0; k < 3; ++k) { FieldRef r = fieldRef(ctx, fs[k]); drag.start[k] = r.p ? *r.p : 0.0f; }
    }
    std::string readout;
    if (drag.handle >= 0 && drag.handle < int(hs.size()) && ok[size_t(drag.handle)]) {
        const Handle& h = hs[size_t(drag.handle)];
        const ImVec2 dm(io.MousePos.x - drag.press.x, io.MousePos.y - drag.press.y);
        const char* fs[3] = {h.fx, h.fy, h.fz};
        const float gains[3] = {h.gx, h.gy, h.gz};
        const glm::vec3 axes[3] = {glm::vec3(h.side != 0 ? float(h.side) : 1.0f, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, 0, 1)};
        bool brow = false, geo = false;
        for (int k = 0; k < 3; ++k) {
            if (!fs[k]) continue;
            FieldRef r = fieldRef(ctx, fs[k]);
            if (!r.p) continue;
            ImVec2 a0, a1;
            if (!proj(wp[size_t(drag.handle)], a0) || !proj(wp[size_t(drag.handle)] + axes[k] * 0.001f, a1)) continue;
            const ImVec2 av(a1.x - a0.x, a1.y - a0.y);   // screen pixels per mm along this axis
            const float l2 = av.x * av.x + av.y * av.y;
            if (l2 < 0.06f) continue;                     // axis points at the camera: not draggable from this view
            const float mm = (dm.x * av.x + dm.y * av.y) / l2;
            const float nv = std::clamp(drag.start[k] + gains[k] * mm, r.lo, r.hi);
            if (*r.p != nv) { *r.p = nv; (r.brow ? brow : geo) = true; }
            char b[96];
            std::snprintf(b, sizeof(b), "%s %+.2f %s\n", r.label, nv, r.unit);
            readout += b;
        }
        if (geo) ctx.dirtyGeometry = true;
        if (brow) ctx.dirtyBrows = true;
        if (!ImGui::IsMouseDown(0)) { drag.handle = -1; gHistory.pushIfChanged(ctx); }
    }
    for (size_t i = 0; i < hs.size(); ++i) {
        if (!ok[i]) continue;
        const bool act = int(i) == drag.handle, hv = int(i) == hot;
        d->AddCircleFilled(sp[i], act ? 7.0f : 6.0f, act ? kU32Accent : (hv ? IM_COL32(255, 255, 255, 255) : IM_COL32(232, 235, 240, 210)), 20);
        d->AddCircle(sp[i], act ? 7.0f : 6.0f, IM_COL32(23, 25, 29, 230), 20, 1.5f);
        if (hv || act) {
            const char* lbl = hs[i].label;
            d->AddText(ImVec2(sp[i].x + 10, sp[i].y - 18), IM_COL32(232, 235, 240, 255), lbl);
        }
    }
    if (!readout.empty() && drag.handle >= 0) {
        const ImVec2 at(io.MousePos.x + 16, io.MousePos.y + 12);
        const ImVec2 ts = ImGui::CalcTextSize(readout.c_str());
        d->AddRectFilled(ImVec2(at.x - 6, at.y - 4), ImVec2(at.x + ts.x + 6, at.y + ts.y + 2), IM_COL32(23, 25, 29, 235), 4.0f);
        d->AddText(at, kU32TextPrimary, readout.c_str());
    }
}

// Inspector panel (top of the Sculpt tab).
// the mouth in the middle of the picture, wherever the head is
static void frameTeeth(CharacterCreatorContext& ctx) {
    if (!ctx.camera || !ctx.meshData) return;
    const FaceMeshData& M = *ctx.meshData;
    glm::vec3 lo(1e9f), hi(-1e9f);
    for (size_t i = 0; i < M.currentPositions.size() && i < M.vertexSubunitIds.size(); ++i)
        if (int(M.vertexSubunitIds[i] + 0.5f) == 8) { lo = glm::min(lo, M.currentPositions[i]); hi = glm::max(hi, M.currentPositions[i]); }
    if (hi.x < lo.x) return;
    const glm::vec3 c = glm::vec3(ctx.headModel * glm::vec4(0.5f * (lo.x + hi.x), 0.5f * (lo.y + hi.y), hi.z, 1.0f));
    const glm::vec3 f = glm::vec3(ctx.headModel * glm::vec4(0.0f, 0.0f, 1.0f, 0.0f));
    ctx.camera->setOrbitExact(glm::degrees(std::atan2(f.x, f.z)), 2.0f, 0.24f, c, 26.0f);
}

static void drawMouthMaterial(CharacterCreatorContext& ctx, bool& anyCommit) {
    LipDentalParams& ld = *ctx.lipDental;
    ImGui::TextColored(kColTextDisabled, "Enamel & gums");
    studioSlider("Whiteness", &ld.teethWhiteness, 0.6f, 1.5f, 1.02f, "%.2f", nullptr, ctx.fontMono); anyCommit |= ImGui::IsItemDeactivatedAfterEdit();
    studioSlider("Enamel gloss", &ld.teethGloss, 0.3f, 2.0f, 1.05f, "%.2f", nullptr, ctx.fontMono); anyCommit |= ImGui::IsItemDeactivatedAfterEdit();
    studioSlider("Gum tone", &ld.gumPinkness, 0.5f, 1.5f, 1.0f, "%.2f", nullptr, ctx.fontMono); anyCommit |= ImGui::IsItemDeactivatedAfterEdit();
    studioSlider("Plaque", &ld.plaque, 0.0f, 1.0f, 0.0f, "%.2f", nullptr, ctx.fontMono); anyCommit |= ImGui::IsItemDeactivatedAfterEdit();
    { bool done = false; ui20::colorProperty("Teeth colour", &ld.teethColor.r, &done); anyCommit |= done; }
    { bool done = false; ui20::colorProperty("Gum colour", &ld.gumColor.r, &done); anyCommit |= done; }
    { bool done = false; ui20::colorProperty("Plaque colour", &ld.plaqueColor.r, &done); anyCommit |= done; }
}

static void shapeSliders(CharacterCreatorContext& ctx, const std::string& id, bool& anyCommit, std::initializer_list<const char*> only = {}) {
    for (const auto& x : featureFields()) {
        if (id != x.group) continue;
        if (only.size() && std::none_of(only.begin(), only.end(), [&](const char* n) { return std::strcmp(n, x.name) == 0; })) continue;
        float* p = featurePtr(ctx.expr->sculpt, *ctx.nose, x.name);
        if (!p) continue;
        char fmt[24];
        std::snprintf(fmt, sizeof(fmt), "%%.%df%s%s", std::strcmp(x.unit, "deg") == 0 || std::strcmp(x.unit, "%") == 0 ? 1 : 2,
                      *x.unit ? " " : "", std::strcmp(x.unit, "deg") == 0 ? "\xc2\xb0" : std::strcmp(x.unit, "%") == 0 ? "%%" : x.unit);
        if (picSlider(ctx, x.name, x.label, p, x.lo, x.hi, 0.0f, fmt)) ctx.dirtyGeometry = true;
        if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
    }
}

// Everything about the teeth on one page (the tooth tab of the inspector).
static void drawTeethTab(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, bool& anyCommit) {
    if (!ctx.expr || !ctx.nose || !ctx.lipDental) return;
    detail21::previewButtons(ctx, ui);
    ImGui::Spacing();
    detail21::drawTeethChart(ctx, ui, anyCommit);
    const float w = std::floor((ImGui::GetContentRegionAvail().x - 4.0f) / 2.0f);
    if (ui20::iconLabelButton(fbicon::kFocus, "Frame mouth", nullptr, "Put the mouth in the middle of the picture", false, ImVec2(w, 0.0f))) frameTeeth(ctx);
    ImGui::SameLine(0.0f, 4.0f);
    if (ui20::iconLabelButton(fbicon::kRotateCcw, "Reset teeth", nullptr, "Shape and colours of the teeth back to the start", false, ImVec2(w, 0.0f)))
        detail21::run(ctx, act, ui, "face.teeth", {{"reset", true}}, anyCommit);
    detail21::drawToothPresets(ctx, act, ui, anyCommit);
    studioSectionHeader("Tooth shape", ctx.fontBold);
    shapeSliders(ctx, "teeth", anyCommit, {"teeth.sizePct", "teeth.lengthPct", "teeth.frontPairMm", "teeth.roundness", "teeth.canineMm", "teeth.spacingMm", "teeth.gapMm", "teeth.crowding"});
    studioSectionHeader("Bite and wear", ctx.fontBold);
    shapeSliders(ctx, "teeth", anyCommit, {"teeth.upperDropMm", "teeth.archWidthMm", "teeth.overbiteMm", "teeth.upperProtrusionMm", "teeth.lowerProtrusionMm", "teeth.upperShiftMm", "teeth.lowerShiftMm", "teeth.worn", "teeth.gumLineMm"});
    detail21::drawSmile(ctx, act, ui, anyCommit);
    studioSectionHeader("Material", ctx.fontBold);
    drawMouthMaterial(ctx, anyCommit);
}

static void drawFeatureEditor(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, bool& anyCommit) {
    using namespace feature20;
    const auto& F = features();
    if (ui.feature < 0 || ui.feature >= int(F.size())) ui.feature = 3;
    studioSectionHeader("Feature", ctx.fontBold);
    {   // two rows of feature chips
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 2.0f));
        const float w = std::floor((ImGui::GetContentRegionAvail().x - 8.0f) / 5.0f);
        for (int i = 0; i < int(F.size()); ++i) {
            if (i % 5) ImGui::SameLine();
            const bool on = ui.feature == i;
            char lbl[64];
            std::snprintf(lbl, sizeof(lbl), "%s##feat_%s", F[size_t(i)].label, F[size_t(i)].id);
            ImGui::PushStyleColor(ImGuiCol_Button, on ? kColAccentSoft : kColSurface);
            ImGui::PushStyleColor(ImGuiCol_Border, on ? kColAccent : kColBorderCol);
            ImGui::PushStyleColor(ImGuiCol_Text, on ? kColAccentHover : kColTextPrimary);
            if (ImGui::Button(lbl, ImVec2(w, ui20::kDense)) && ui.feature != i) {
                const bool was = std::strcmp(F[size_t(ui.feature)].id, "teeth") == 0, now = std::strcmp(F[size_t(i)].id, "teeth") == 0;
                ui.feature = i;
                if (now) { ui.mouthPreview = 1; frameTeeth(ctx); }      // straight to the teeth, lips out of the way
                else if (was && ui.mouthPreview == 1) ui.mouthPreview = 0;
            }
            uiProbeNote((std::string("Feature ") + F[size_t(i)].label).c_str());
            if (on) uiProbeSetSelected(true);
            ImGui::PopStyleColor(3);
        }
        ImGui::PopStyleVar();
    }
    const Feature& f = F[size_t(ui.feature)];
    const std::string id = f.id;
    auto partKindOf = [&](const std::string& fid) -> std::string {
        if (fid == "eyes") return "eye";
        if (fid == "ears") return "ear";
        if (fid == "brows") return "eyebrows";
        if (fid == "mouth") return "lips";
        if (fid == "teeth") return "teeth";
        if (fid == "nose") return "nose";
        if (fid == "hair") return "hair";
        return "head";
    };
    // Compact CC4 interactive action & filter badges (Scratch / Save / Handles / Sculpt / Reset | All / Used / Fav)
    {
        if (ui20::badgePill("ftScratch", fbicon::kWandSparkles, "Scratch",
                            "Initialize or reset this anatomical feature from scratch (enables procedural EyeGen/Hair/Skin where applicable)",
                            false)) {
            for (const auto& x : featureFields()) {
                if (id == x.group && !ui.lockedFields.count(x.label)) {
                    if (float* p = featurePtr(ctx.expr->sculpt, *ctx.nose, x.name)) *p = 0.0f;
                }
            }
            if (id == "eyes" && ctx.eyeBuilder) {
                ctx.eyeBuilder->useProceduralEye = true;
                ctx.eyeBuilder->dirty = true;
            } else if (id == "brows" && ctx.brow) {
                const bool en = ctx.brow->enabled;
                *ctx.brow = FBBrowParams{};
                ctx.brow->enabled = en;
                ctx.dirtyBrows = true;
            }
            ctx.dirtyGeometry = true;
            anyCommit = true;
            setStudioToast(ui, (std::string("Scratch builder ready: ") + f.label).c_str());
        }
        ImGui::SameLine(0.0f, 3.0f);
        if (ui20::badgePill("ftSave", fbicon::kSave, "Save",
                            "Save this custom feature as a reusable library part to drag onto any head", false)) {
            ui.pendingSavePartKind = partKindOf(id);
            std::snprintf(ui.newPartName, sizeof(ui.newPartName), "Custom %s", f.label);
            ui.showSavePartModal = true;
        }
        ImGui::SameLine(0.0f, 3.0f);
        if (ui20::iconButton(fbicon::kCrosshair, "Handles##Feature handles", nullptr,
                             "Drag handles on the face to edit this feature", ui.featureHandles,
                             ui20::kDense, !handlesFor(id).empty()))
            ui.featureHandles = !ui.featureHandles;
        uiProbeNote("Feature handles");
        ImGui::SameLine(0.0f, 3.0f);
        if (ui20::iconButton(fbicon::kBrush, "Sculpt##Sculpt region", "B",
                             "Sculpt the real mesh with this feature's regions selected", false,
                             ui20::kDense, !f.regions.empty() && ctx.meshEditor && ctx.meshEditor->ready())) {
            MeshEditor& me = *ctx.meshEditor;
            me.clearSelection();
            for (int r = 1; r < me.regionCount(); ++r)
                for (const auto& rn : f.regions) if (me.regionName(r) == rn) me.selectRegion(r, true, false);
            ui.meshEdit = true;
            ui.meshTool = 1;
            ui.meshSoftRadiusMm = 6.0f;
        }
        uiProbeNote("Sculpt region");
        ImGui::SameLine(0.0f, 3.0f);
        if (ui20::iconButton(fbicon::kRotateCcw, "Reset##Reset feature", nullptr,
                             "Reset every unlocked parameter of this feature (undoable)", false, ui20::kDense)) {
            for (const auto& x : featureFields())
                if (id == x.group && !ui.lockedFields.count(x.label))
                    if (float* p = featurePtr(ctx.expr->sculpt, *ctx.nose, x.name)) *p = 0.0f;
            if (id == "brows" && ctx.brow) {
                const bool en = ctx.brow->enabled; const int pr = ctx.brow->preset;
                *ctx.brow = FBBrowParams{}; ctx.brow->enabled = en; ctx.brow->preset = pr; ctx.dirtyBrows = true;
            }
            ctx.dirtyGeometry = true;
            anyCommit = true;
        }
        uiProbeNote("Reset feature");
        ImGui::SameLine(0.0f, 3.0f);
        if (ui20::iconButton(fbicon::kFocus, "Focus##Focus feature", nullptr,
                             "Frame the camera directly onto this facial feature for close-up manual editing", false, ui20::kDense)) {
            const int vIdx = (id == "eyes" || id == "brows") ? 5 : id == "ears" ? 6 : 1;
            if (id == "teeth" || id == "mouth") frameTeeth(ctx); else setStudioCameraView(ctx, vIdx);
        }
        ImGui::Spacing();
        static const ui20::Seg kMFilt[3] = {
            {nullptr, "All", "Show all morph parameters", nullptr},
            {nullptr, "Used", "CC4 Currently Used: show only non-default active morphs", nullptr},
            {nullptr, "Fav", "CC4 Favorites: show pinned favorite morphs", nullptr}
        };
        const float fw = std::floor((ImGui::GetContentRegionAvail().x - 6.0f) / 3.0f);
        ui20::segmented("##mFilt", &ui.morphFilterMode, kMFilt, 3, ui20::kDense, fw);
    }
    if (id != "hair" && id != "teeth" && id != "brows") detail21::drawMarkerPanel(ctx, act, ui, anyCommit);
    // presets of this feature (rendered on this character)
    if (f.presetCat) {
        const float av = ImGui::GetContentRegionAvail().x, cw = std::floor((av - 5.0f) / 2.0f);
        int col = 0;
        for (int fi = 0; fi < int(kFeatureMorphPresets.size()); ++fi) {
            const auto& fp = kFeatureMorphPresets[size_t(fi)];
            if (std::string(fp.category) != f.presetCat) continue;
            if (col++ == 0) ImGui::TextColored(kColTextDisabled, "Presets (starting points)");
            if ((col - 1) % 2) ImGui::SameLine(0.0f, 5.0f);
            const float w = featureMorphWeight(fi, *ctx.expr);
            char badge[16] = {};
            if (w > 0.001f) std::snprintf(badge, sizeof(badge), "%.0f%%", w * 100.0f);
            previewTexOf(ctx, std::string("morph_base/") + fp.name, true, nullptr, 0);   // "before" render for the hover comparison (low priority)
            if (previewCard(ctx, 600 + fi, std::string("morph/") + fp.name, 0, fp.name, "This character with the preset at 100%", w > 0.001f, cw, true,
                            {std::string("morph_base/") + fp.name}, badge)) {
                setFeatureMorphWeight(fi, w > 0.001f ? 0.0f : 1.0f, *ctx.expr, *ctx.nose);
                ctx.dirtyGeometry = true;
                anyCommit = true;
            }
        }
    }
    if (id == "teeth") {
        detail21::previewButtons(ctx, ui);
        detail21::drawTeethChart(ctx, ui, anyCommit);
        detail21::drawToothPresets(ctx, act, ui, anyCommit);
    }
    // manual shape parameters (shared table)
    gFilterMorphSliders = true;
    if (id != "hair" && id != "brows") {
        ImGui::TextColored(kColTextDisabled, "Shape");
        for (const auto& x : featureFields()) {
            if (id != x.group) continue;
            float* p = featurePtr(ctx.expr->sculpt, *ctx.nose, x.name);
            if (!p) continue;
            char fmt[24];
            std::snprintf(fmt, sizeof(fmt), "%%.%df%s%s", std::strcmp(x.unit, "deg") == 0 || std::strcmp(x.unit, "%") == 0 ? 1 : 2,
                          *x.unit ? " " : "", std::strcmp(x.unit, "deg") == 0 ? "\xc2\xb0" : x.unit);
            if (picSlider(ctx, x.name, x.label, p, x.lo, x.hi, 0.0f, fmt)) ctx.dirtyGeometry = true;
            if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
        }
    }
    // appearance / groom
    if (id == "brows" && ctx.brow) {
        ImGui::TextColored(kColTextDisabled, "Shape & groom");
        for (const auto& b : browFields()) {
            if (std::strcmp(b.name, "brow.eumelanin") == 0 || std::strcmp(b.name, "brow.pheomelanin") == 0) continue;
            float* p = &(ctx.brow->*(b.ptr));
            const float def = FBBrowParams{}.*(b.ptr);
            char fmt[20];
            std::snprintf(fmt, sizeof(fmt), "%%.2f%s%s", *b.unit ? " " : "", b.unit);
            if (picSlider(ctx, b.name, b.label, p, b.lo, b.hi, def, fmt)) ctx.dirtyBrows = true;
            if (ImGui::IsItemDeactivatedAfterEdit()) anyCommit = true;
        }
        if (ui20::melaninPicker("Brow colour", &ctx.brow->eumelanin, &ctx.brow->pheomelanin, 12.0f, 6.0f)) ctx.dirtyBrows = true;
    }
    if (id == "eyes") { detail21::drawEyeMotion(ctx, act, ui, anyCommit); detail21::drawLashes(ctx, act, ui, anyCommit); }
    if (id == "eyes" && ctx.eye) {
        ImGui::TextColored(kColTextDisabled, "Iris & sclera");
        EyeGradingParams& eg = *ctx.eye;
        ui20::colorProperty("Iris tint", &eg.irisTint.r);
        studioSlider("Iris size", &eg.irisScale, 0.8f, 1.25f, 1.0f, "%.2f", nullptr, ctx.fontMono);
        studioSlider("Pupil size", &eg.pupilScale, 0.65f, 1.4f, 1.0f, "%.2f", nullptr, ctx.fontMono);
        studioSlider("Iris brightness", &eg.irisBrightness, 0.5f, 1.6f, 0.8f, "%.2f", nullptr, ctx.fontMono);
        studioSlider("Limbal ring", &eg.limbusDarkness, 0.0f, 2.0f, 1.22f, "%.2f", nullptr, ctx.fontMono);
        studioSlider("Sclera brightness", &eg.scleraBrightness, 0.7f, 1.3f, 0.94f, "%.2f", nullptr, ctx.fontMono);
        studioSlider("Cornea wetness", &eg.corneaWetness, 0.2f, 2.0f, 0.95f, "%.2f", nullptr, ctx.fontMono);
        drawEyeGenControls(ctx, act, ui, anyCommit);
    }
    if ((id == "mouth" || id == "teeth") && ctx.lipDental) {
        LipDentalParams& ld = *ctx.lipDental;
        if (id == "mouth") {
            ImGui::TextColored(kColTextDisabled, "Lips");
            ui20::colorProperty("Lip tint", &ld.lipTintColor.r);
            studioSlider("Tint strength", &ld.lipTintStrength, 0.0f, 1.0f, 0.10f, "%.2f", nullptr, ctx.fontMono);
            studioSlider("Lip roughness", &ld.lipRoughness, 0.12f, 0.75f, 0.42f, "%.2f", nullptr, ctx.fontMono);
            studioSlider("Crease depth", &ld.lipCreaseDepth, 0.0f, 1.5f, 0.65f, "%.2f", nullptr, ctx.fontMono);
            studioSlider("Wet line", &ld.lipWetline, 0.0f, 1.0f, 0.16f, "%.2f", nullptr, ctx.fontMono);
        } else {
            drawMouthMaterial(ctx, anyCommit);
        }
    }
    if (id == "mouth") detail21::previewButtons(ctx, ui);
    if (id == "mouth" || id == "teeth") detail21::drawSmile(ctx, act, ui, anyCommit);
    if (id == "hair" && ctx.studio) { drawHairBuilder(ctx, anyCommit); drawFacialHair(ctx, anyCommit); }   // as in the Hair tab
    gFilterMorphSliders = false;
    ImGui::Spacing();
    ImGui::Checkbox("Show all parameters (legacy list)", &ui.featureLegacyList);
}
