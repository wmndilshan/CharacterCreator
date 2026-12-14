// Phase 20 Face Mesh editor UI: viewport picking / selection / sculpt strokes, the floating mesh toolbar and the inspector
// section (brush, selection transform, regions, diagnostics, validation). Included by CharacterCreatorUI.cpp after
// tools_ui.inl. All edits go through MeshEditor onto ExpressionParams::sculpt (meshIdx/meshDelta), so they are part of
// undo, compare, save/load and the typed command API (cmd.apply face.mesh.*).

namespace mesh20 {

struct State {
    MeshPickHit hover;
    bool dragging = false;
    glm::vec3 grabLast{0.0f};       // head-local point under the cursor at the grab depth (previous frame)
    float grabNdcZ = 0.0f;
    uint64_t syncSig = 0;           // signature of the sparse layer the editor last loaded / stored
    MeshValidation lastVal;
    bool haveVal = false;
    int lastMoved = 0;
    int regionSide = 0;             // 0 both, 1 subject's left (+X), 2 right
    char status[160] = {};
};
static State& st() { static State s; return s; }

static uint64_t layerSig(const HeadSculptParams& sc) {
    uint64_t h = 1469598103934665603ull ^ sc.meshIdx.size();
    for (size_t k = 0; k < sc.meshIdx.size(); ++k) {
        h = (h ^ sc.meshIdx[k]) * 1099511628211ull;
        const glm::vec3& d = sc.meshDelta[k];
        h = (h ^ uint64_t(int64_t(d.x * 1e7f) + 3 * int64_t(d.y * 1e7f) + 7 * int64_t(d.z * 1e7f))) * 1099511628211ull;
    }
    return h;
}

// mouse ray in head-local space (vm: GL viewport, origin bottom-left; ImGui mouse: origin top-left)
static bool mouseRay(CharacterCreatorContext& ctx, const ViewportMetrics& vm, glm::vec3& ro, glm::vec3& rd, glm::vec2* ndcOut = nullptr) {
    const ImVec2 mp = ImGui::GetMousePos();
    const float top = float(ctx.fbHeight) - float(vm.vy) - float(vm.vh);
    const float nx = (mp.x - float(vm.vx)) / float(vm.vw) * 2.0f - 1.0f;
    const float ny = 1.0f - (mp.y - top) / float(vm.vh) * 2.0f;
    if (nx < -1.0f || nx > 1.0f || ny < -1.0f || ny > 1.0f) return false;
    const float aspect = float(vm.vw) / float(std::max(1, vm.vh));
    const glm::mat4 inv = glm::inverse(ctx.camera->projectionMatrix(aspect) * ctx.camera->viewMatrix() * ctx.headModel);
    glm::vec4 a = inv * glm::vec4(nx, ny, -1.0f, 1.0f), b = inv * glm::vec4(nx, ny, 1.0f, 1.0f);
    a /= a.w; b /= b.w;
    ro = glm::vec3(a);
    rd = glm::normalize(glm::vec3(b - a));
    if (ndcOut) *ndcOut = glm::vec2(nx, ny);
    return true;
}

static glm::vec3 unprojectAt(CharacterCreatorContext& ctx, const ViewportMetrics& vm, float ndcZ) {
    const ImVec2 mp = ImGui::GetMousePos();
    const float top = float(ctx.fbHeight) - float(vm.vy) - float(vm.vh);
    const float nx = (mp.x - float(vm.vx)) / float(vm.vw) * 2.0f - 1.0f;
    const float ny = 1.0f - (mp.y - top) / float(vm.vh) * 2.0f;
    const float aspect = float(vm.vw) / float(std::max(1, vm.vh));
    const glm::mat4 inv = glm::inverse(ctx.camera->projectionMatrix(aspect) * ctx.camera->viewMatrix() * ctx.headModel);
    glm::vec4 p = inv * glm::vec4(nx, ny, ndcZ, 1.0f);
    return glm::vec3(p) / p.w;
}

static void commitLayer(CharacterCreatorContext& ctx, bool pushHistory) {
    MeshEditor& me = *ctx.meshEditor;
    me.storeLayer(ctx.expr->sculpt);
    st().syncSig = layerSig(ctx.expr->sculpt);
    ctx.dirtyGeometry = true;
    if (pushHistory) gHistory.pushIfChanged(ctx);
}

static void runValidation(CharacterCreatorContext& ctx, CharacterCreatorActions& act) {
    if (!act.evaluateWithoutMeshSculpt || !ctx.meshData) return;
    const std::vector<glm::vec3> u = act.evaluateWithoutMeshSculpt();
    st().lastVal = ctx.meshEditor->validate(ctx.meshData->currentPositions, u);
    st().haveVal = true;
}

// keep the dense editor layer in sync with the parameter layer (undo / redo / load / typed commands change the latter)
static void syncFromParams(CharacterCreatorContext& ctx) {
    MeshEditor& me = *ctx.meshEditor;
    if (me.stroking()) return;
    const uint64_t s = layerSig(ctx.expr->sculpt);
    if (s != st().syncSig) { me.loadLayer(ctx.expr->sculpt); st().syncSig = s; st().haveVal = false; }
}

static void drawBrushRing(CharacterCreatorContext& ctx, const ViewportMetrics& vm, const MeshPickHit& h, float radiusMm, ImU32 col) {
    const float aspect = float(vm.vw) / float(std::max(1, vm.vh));
    const glm::mat4 mvp = ctx.camera->projectionMatrix(aspect) * ctx.camera->viewMatrix() * ctx.headModel;
    const glm::vec3 n = glm::normalize(h.normal);
    const glm::vec3 t = glm::normalize(std::abs(n.y) < 0.9f ? glm::cross(n, glm::vec3(0, 1, 0)) : glm::cross(n, glm::vec3(1, 0, 0)));
    const glm::vec3 b = glm::cross(n, t);
    const float top = float(ctx.fbHeight) - float(vm.vy) - float(vm.vh);
    auto proj = [&](const glm::vec3& p) {
        glm::vec4 c = mvp * glm::vec4(p, 1.0f);
        return ImVec2(float(vm.vx) + (c.x / c.w * 0.5f + 0.5f) * float(vm.vw), top + (0.5f - c.y / c.w * 0.5f) * float(vm.vh));
    };
    ImDrawList* d = ImGui::GetForegroundDrawList();
    const float r = radiusMm * 0.001f;
    ImVec2 pts[48];
    for (int i = 0; i < 48; ++i) {
        const float a = float(i) / 48.0f * 6.2831853f;
        pts[i] = proj(h.pos + (t * std::cos(a) + b * std::sin(a)) * r);
    }
    d->AddPolyline(pts, 48, col, ImDrawFlags_Closed, 1.5f);
    d->AddLine(proj(h.pos), proj(h.pos + n * r * 0.5f), col, 1.5f);
}

}  // namespace mesh20

// Viewport: hover pick, selection clicks, sculpt strokes, brush ring. Called every frame (before the docks are drawn).
static void drawMeshEditViewport(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    using namespace mesh20;
    ImGuiIO& io = ImGui::GetIO();
    if (!io.WantTextInput && !io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_B, false) && !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow))
        ui.meshEdit = !ui.meshEdit;
    if (!ui.meshEdit || !ctx.meshEditor || !ctx.meshEditor->ready() || !ctx.meshData || !ctx.expr || !ctx.camera) return;
    MeshEditor& me = *ctx.meshEditor;
    const auto& pos = ctx.meshData->currentPositions;
    if (pos.size() != me.vertexCount()) return;
    syncFromParams(ctx);
    me.refit(pos);
    State& S = st();
    me.overlay.softRadiusMm = ui.meshSoftRadiusMm;
    me.overlay.hoverVertex = -1;
    me.overlay.hoverTri = -1;

    glm::vec3 ro, rd;
    const bool overUi = ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) || gGizmoHot;
    const bool inVp = mouseRay(ctx, vm, ro, rd);
    S.hover = (inVp && !overUi) ? me.pick(pos, ro, rd, ui.meshSkinOnly) : MeshPickHit{};
    if (S.hover.hit) { me.overlay.hoverVertex = S.hover.vertex; me.overlay.hoverTri = S.hover.tri; }
    const bool orbitMod = io.KeyAlt;
    // the cursor over the head belongs to the editor (camera: Alt+drag, or drag off the head, or RMB/MMB)
    if ((S.hover.hit || S.dragging) && !orbitMod) ImGui::SetNextFrameWantCaptureMouse(true);

    if (ui.meshTool == 0) {   // select components
        if (S.hover.hit && !orbitMod && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !overUi) {
            me.select(S.hover, io.KeyShift, io.KeyCtrl);
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) me.selectRegion(S.hover.region, io.KeyShift, io.KeyCtrl);
        }
    } else {                  // sculpt
        me.brush.invert = io.KeyCtrl;
        if (!S.dragging && S.hover.hit && !orbitMod && !overUi && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            S.dragging = true;
            me.beginStroke(pos, S.hover);
            const float aspect = float(vm.vw) / float(std::max(1, vm.vh));
            glm::vec4 c = ctx.camera->projectionMatrix(aspect) * ctx.camera->viewMatrix() * ctx.headModel * glm::vec4(S.hover.pos, 1.0f);
            S.grabNdcZ = c.z / c.w;
            S.grabLast = S.hover.pos;
            if (me.brush.type != SculptBrush::Grab) S.lastMoved = me.strokeDab(pos, S.hover, glm::vec3(0.0f));
            commitLayer(ctx, false);
        } else if (S.dragging && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (me.brush.type == SculptBrush::Grab) {
                const glm::vec3 p = unprojectAt(ctx, vm, S.grabNdcZ);
                const glm::vec3 delta = p - S.grabLast;
                if (glm::length(delta) > 1e-6f) { S.lastMoved = me.strokeDab(pos, S.hover, delta); S.grabLast = p; commitLayer(ctx, false); }
            } else if (S.hover.hit) {
                S.lastMoved = me.strokeDab(pos, S.hover, glm::vec3(0.0f));
                commitLayer(ctx, false);
            }
        } else if (S.dragging) {
            S.dragging = false;
            me.endStroke();
            commitLayer(ctx, true);
            runValidation(ctx, act);
            std::snprintf(S.status, sizeof(S.status), "%s stroke: %d vertices%s", sculptBrushName(me.brush.type), S.lastMoved,
                          me.foldReverts() ? " (fold guard reverted some dabs)" : "");
        }
        if (S.hover.hit && !overUi) drawBrushRing(ctx, vm, S.hover, me.brush.radiusMm, me.brush.invert ? kU32Error : kU32Accent);
        // [ / ] brush radius
        if (!io.WantTextInput) {
            if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) me.brush.radiusMm = std::max(1.0f, me.brush.radiusMm / 1.15f);
            if (ImGui::IsKeyPressed(ImGuiKey_RightBracket)) me.brush.radiusMm = std::min(60.0f, me.brush.radiusMm * 1.15f);
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !io.WantTextInput) me.clearSelection();

    // floating mesh toolbar (top-centre of the viewport, clear of the face)
    const float bs = ui20::kDense + 2.0f;
    ImGui::SetNextWindowPos(ImVec2(float(vm.vx) + float(vm.vw) * 0.5f, float(ctx.fbHeight - vm.vy - vm.vh) + 46.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));   // below the camera pill
    ImGui::SetNextWindowBgAlpha(0.92f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 5.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 0.0f));
    if (ImGui::Begin("##FBMeshBar", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                             ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav)) {
        static const ui20::Seg kTools[2] = {{fbicon::kMousePointer2, nullptr, "Select components", "Click: select, Shift: add, Ctrl: subtract, double-click: region"},
                                            {fbicon::kBrush, nullptr, "Sculpt", "Drag on the face; Ctrl inverts, [ ] radius, Alt+drag orbits"}};
        ui20::segmented("##MeshTool", &ui.meshTool, kTools, 2, bs);
        ui20::vsep(bs);
        if (ui.meshTool == 0) {
            static const ui20::Seg kModes[4] = {{fbicon::kCircleDot, nullptr, "Vertex mode", "Select vertices"},
                                                {fbicon::kSpline, nullptr, "Edge mode", "Select edges"},
                                                {fbicon::kShapes, nullptr, "Face mode", "Select triangles"},
                                                {fbicon::kScanFace, nullptr, "Region mode", "Select anatomical regions"}};
            int m = int(me.mode);
            if (ui20::segmented("##SelMode", &m, kModes, 4, bs)) me.mode = MeshSelMode(m);
            ui20::vsep(bs);
            if (ui20::iconButton(fbicon::kPlus, "Grow selection", "Ctrl+Numpad+", nullptr, false, bs)) me.growSelection();
            ImGui::SameLine();
            if (ui20::iconButton(fbicon::kMinus, "Shrink selection", "Ctrl+Numpad-", nullptr, false, bs)) me.shrinkSelection();
            ImGui::SameLine();
            if (ui20::iconButton(fbicon::kX, "Clear selection", "Esc", nullptr, false, bs)) me.clearSelection();
        } else {
            static const ui20::Seg kBrushes[6] = {{fbicon::kHand, nullptr, "Grab", "Drag the surface under the brush"},
                                                  {fbicon::kPenTool, nullptr, "Draw", "Raise along the surface normal (Ctrl: lower)"},
                                                  {fbicon::kCircle, nullptr, "Inflate", "Push along vertex normals (Ctrl: deflate)"},
                                                  {fbicon::kWaves, nullptr, "Smooth", "Relax towards the neighbour average"},
                                                  {fbicon::kSquare, nullptr, "Flatten", "Pull onto the tangent plane"},
                                                  {fbicon::kScaling, nullptr, "Pinch", "Pull towards the brush centre (Ctrl: spread)"}};
            int b = int(me.brush.type);
            if (ui20::segmented("##Brush", &b, kBrushes, 6, bs)) me.brush.type = SculptBrush(b);
        }
        ui20::vsep(bs);
        if (ui20::iconButton(fbicon::kFlipHorizontal2, "X symmetry", nullptr, "Mirror brush and transforms across the mid-sagittal plane", me.brush.symmetry, bs))
            me.brush.symmetry = !me.brush.symmetry;
        ImGui::SameLine();
        if (ui20::iconButton(fbicon::kGrid3x3, "Wireframe", nullptr, "Show the mesh edges (skin)", me.overlay.wire, bs)) me.overlay.wire = !me.overlay.wire;
        ImGui::SameLine();
        if (ui20::iconButton(fbicon::kScanEye, "Skin only", nullptr, "Picking ignores eyes, lashes, mouth interior and hair cap", ui.meshSkinOnly, bs))
            ui.meshSkinOnly = !ui.meshSkinOnly;
        ImGui::SameLine();
        if (ui20::iconButton(fbicon::kAxis3d, "Normals", nullptr, "Draw the normals of the selection (3 mm)", me.overlay.normals, bs)) me.overlay.normals = !me.overlay.normals;
        ImGui::SameLine();
        if (ui20::iconButton(fbicon::kWind, "Hide hair", nullptr, "Hide the groom while editing", ui.meshHideHair, bs)) ui.meshHideHair = !ui.meshHideHair;
        ui20::vsep(bs);
        if (ui20::iconButton(fbicon::kUndo2, "Undo sculpt", "Ctrl+Z", "Undo last mesh edit", false, bs, gHistory.canUndo())) gHistory.undo(ctx, act);
        ImGui::SameLine();
        if (ui20::iconButton(fbicon::kRedo2, "Redo sculpt", "Ctrl+Y", "Redo mesh edit", false, bs, gHistory.canRedo())) gHistory.redo(ctx, act);
        ImGui::SameLine();
        if (ui20::iconButton(fbicon::kSave, "Save Head Part", nullptr, "Save sculpted head into Custom Parts Library", false, bs)) {
            ui.pendingSavePartKind = "head";
            std::snprintf(ui.newPartName, sizeof(ui.newPartName), "Sculpted Head");
            ui.showSavePartModal = true;
        }
        ui20::vsep(bs);
        if (ui20::iconButton(fbicon::kX, "Exit mesh edit", "B", nullptr, false, bs)) ui.meshEdit = false;
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
}

// Inspector section (Sculpt tab): brush, selection transform, regions, diagnostics, validation.
static void drawMeshEditPanel(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, const char* flt) {
    using namespace mesh20;
    if (flt && *flt && !containsCI("mesh", flt) && !containsCI("sculpt", flt) && !containsCI("region", flt)) return;
    if (!ctx.meshEditor || !ctx.meshEditor->ready() || !ctx.meshData) return;
    MeshEditor& me = *ctx.meshEditor;
    State& S = st();
    studioSectionHeader("Face Mesh", ctx.fontBold);
    {
        char lbl[96];
        std::snprintf(lbl, sizeof(lbl), "%s  %s##Mesh edit", ui.meshEdit ? fbicon::kCheck : fbicon::kScanFace, ui.meshEdit ? "Editing mesh" : "Edit mesh");
        ImGui::PushStyleColor(ImGuiCol_Button, ui.meshEdit ? kColAccentSoft : kColSurface);
        if (ImGui::Button(lbl, ImVec2(-1.0f, ui20::kTool))) ui.meshEdit = !ui.meshEdit;
        uiProbeSetSelected(ui.meshEdit);
        ImGui::PopStyleColor();
        ui20::tip("Mesh edit", "B", "Select and sculpt the real head mesh (vertices, edges, faces, regions)");
    }
    ScopedFont mf(ctx.fontMono);
    ImGui::TextColored(kColTextMuted, "%zu verts  %zu tris  %zu edges  %d regions", me.vertexCount(), me.tris().size(), me.edgeCount(), me.regionCount());
    if (!ui.meshEdit) return;

    if (ui.meshTool == 1) {
        ImGui::TextColored(kColTextMuted, "Brush: %s", sculptBrushName(me.brush.type));
        studioSlider("Radius (mm)", &me.brush.radiusMm, 1.0f, 60.0f, 10.0f, "%.1f", nullptr, ctx.fontMono);
        studioSlider("Strength", &me.brush.strength, 0.02f, 1.0f, 0.5f, "%.2f", nullptr, ctx.fontMono);
        studioSlider("Max offset (mm)", &me.brush.maxOffsetMm, 1.0f, 40.0f, 15.0f, "%.0f", nullptr, ctx.fontMono);
        ImGui::Checkbox("Front-facing only", &me.brush.frontOnly);
        ui20::tip("Front-facing only", nullptr, "Skip vertices facing away from the brush (no bleed to the back of lips or ears)");
    } else {
        const int nv = me.selectedVertexCount();
        ImGui::TextColored(kColTextMuted, "Selected: %d verts, %d faces, %zu edges", nv, me.selectedFaceCount(), me.selE.size());
        studioSlider("Soft radius (mm)", &ui.meshSoftRadiusMm, 0.0f, 50.0f, 0.0f, "%.1f", nullptr, ctx.fontMono);
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::DragFloat3("##meshmove", ui.meshMove, 0.05f, -20.0f, 20.0f, "%.2f mm");
        uiProbeNote("Move selection (mm)");
        ui20::tip("Move selection (mm)", nullptr, "X (subject's left), Y (up), Z (forward), head space");
        studioSlider("Scale", &ui.meshScale, 0.5f, 1.5f, 1.0f, "%.3f", nullptr, ctx.fontMono);
        const bool can = nv > 0;
        if (ui20::iconLabelButton(fbicon::kMove, "Apply transform", nullptr, "Move / scale the selection with soft falloff", false, ImVec2(-1.0f, 0.0f), can)) {
            const glm::vec3 t(ui.meshMove[0] * 0.001f, ui.meshMove[1] * 0.001f, ui.meshMove[2] * 0.001f);
            S.lastMoved = me.transformSelection(ctx.meshData->currentPositions, t, ui.meshScale, ui.meshSoftRadiusMm);
            commitLayer(ctx, true);
            runValidation(ctx, act);
            std::snprintf(S.status, sizeof(S.status), "Transform: %d vertices", S.lastMoved);
        }
    }

    // regions
    if (ImGui::CollapsingHeader("Regions")) {
        static const char* kSide[3] = {"Both sides", "Left", "Right"};
        ImGui::SetNextItemWidth(120.0f);
        ImGui::Combo("##side", &S.regionSide, kSide, 3);
        uiProbeNote("Region side");
        if (ImGui::BeginTable("##regions", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn("lock", ImGuiTableColumnFlags_WidthFixed, 22.0f);
            ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("n", ImGuiTableColumnFlags_WidthFixed, 44.0f);
            std::vector<int> counts(size_t(me.regionCount()), 0);
            for (size_t i = 0; i < me.vertexCount(); ++i) { const int r = me.regionOf(int(i)); if (r >= 0 && r < me.regionCount()) ++counts[size_t(r)]; }
            for (int r = 1; r < me.regionCount(); ++r) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(r);
                const bool locked = me.regionLocked[size_t(r)] != 0;
                char lk[96];
                std::snprintf(lk, sizeof(lk), "%s##Lock %s", locked ? fbicon::kLock : fbicon::kLockOpen, me.regionName(r).c_str());
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
                ImGui::PushStyleColor(ImGuiCol_Text, locked ? kColWarn : kColTextDisabled);
                if (ImGui::SmallButton(lk)) me.regionLocked[size_t(r)] = locked ? 0 : 1;
                ImGui::PopStyleColor(2);
                ImGui::TableNextColumn();
                if (ImGui::Selectable(me.regionName(r).c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
                    me.selectRegion(r, ImGui::GetIO().KeyShift, ImGui::GetIO().KeyCtrl);
                    if (S.regionSide != 0) {
                        const auto& rest = ctx.meshData->restPositions;
                        for (size_t i = 0; i < me.vertexCount(); ++i)
                            if (me.regionOf(int(i)) == r && ((S.regionSide == 1) != (rest[i].x > 0.0f))) me.selV[i] = 0;
                    }
                    me.mode = MeshSelMode::Vertex;
                }
                ImGui::TableNextColumn();
                ImGui::TextColored(me.regionIsSkin(r) ? kColTextMuted : kColTextDisabled, "%d", counts[size_t(r)]);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }

    // diagnostics (picking + validation)
    if (ui.meshShowDiag && ImGui::CollapsingHeader("Diagnostics", ImGuiTreeNodeFlags_DefaultOpen)) {
        const MeshPickHit& h = S.hover;
        const std::string head = fs::path(ctx.headPath).filename().string();
        ImGui::TextColored(kColTextMuted, "Mesh     %s", head.c_str());
        if (h.hit) {
            ImGui::Text("Vertex   %d   Tri %d", h.vertex, h.tri);
            ImGui::Text("Region   %s", me.regionName(h.region).c_str());
            ImGui::Text("Pos mm   %6.1f %6.1f %6.1f", h.pos.x * 1000.0f, h.pos.y * 1000.0f, h.pos.z * 1000.0f);
            ImGui::Text("Normal   %5.2f %5.2f %5.2f", h.normal.x, h.normal.y, h.normal.z);
            const glm::vec3 off = (h.vertex >= 0 && size_t(h.vertex) < me.layer.size()) ? me.layer[size_t(h.vertex)] : glm::vec3(0.0f);
            ImGui::Text("Offset   %5.2f mm  (mirror v%d)", glm::length(off) * 1000.0f, me.mirrorOf(h.vertex));
        } else {
            ImGui::TextColored(kColTextDisabled, "Hover the face to inspect");
        }
        ImGui::Text("Influence %.1f mm  %s", ui.meshTool == 1 ? me.brush.radiusMm : ui.meshSoftRadiusMm,
                    ui.meshTool == 1 ? sculptBrushName(me.brush.type) : "soft selection");
        ImGui::Text("Channel  sculpt.mesh (%zu verts)", ctx.expr->sculpt.meshIdx.size());
        if (S.status[0]) ImGui::TextColored(kColGood, "%s", S.status);
        if (ui20::iconLabelButton(fbicon::kCircleCheck, "Validate", nullptr, "Flipped / degenerate triangles and edge stretch vs. the unsculpted mesh",
                                  false, ImVec2(0.0f, 0.0f))) runValidation(ctx, act);
        ImGui::SameLine();
        if (ui20::iconLabelButton(fbicon::kTrash2, "Clear sculpt", nullptr, "Remove the whole mesh sculpt layer (undoable)", false, ImVec2(0.0f, 0.0f),
                                  !ctx.expr->sculpt.meshIdx.empty())) {
            std::fill(me.layer.begin(), me.layer.end(), glm::vec3(0.0f));
            commitLayer(ctx, true);
            S.haveVal = false;
        }
        if (S.haveVal) {
            const MeshValidation& v = S.lastVal;
            const bool ok = v.flippedTris == 0 && v.degenerateTris == 0;
            ImGui::TextColored(ok ? kColGood : kColError, "%s flipped %d  degenerate %d", ok ? "OK" : "FAIL", v.flippedTris, v.degenerateTris);
            ImGui::Text("max offset %.2f mm  edge x%.2f..x%.2f  (%d verts)", v.maxOffsetMm, v.minEdgeStretch, v.maxEdgeStretch, v.sculptedVertices);
        }
    }
}
