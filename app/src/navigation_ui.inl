// Phase 20 mouse-first viewport navigation (docs/studio_viewport_interaction.md). Included by CharacterCreatorUI.cpp.
//   MMB drag orbit, Shift+MMB pan, wheel dolly (GLFW callbacks in main.cpp); LMB drag on empty viewport still orbits
//   (Phase 15-19 behaviour kept for existing users), Alt+LMB orbits over the mesh in mesh-edit mode.
//   F frame selection (mesh selection, else the face), Home frame the character, numpad 1/3/7 front/right/top
//   (Ctrl: back/left/bottom). Orientation gizmo (top-right of the 3D view): click an axis to look along it, drag to orbit.
//   Camera presets (Full / Upper / Back / Face / 3/4) live in the compact View menu of the camera pill.

namespace nav20 {

static void lookAlong(CharacterCreatorContext& ctx, float yaw, float pitch) {
    Camera& c = *ctx.camera;
    c.setOrbitExact(yaw, pitch, c.distance(), c.target(), c.fovDeg());
}

static void frameFace(CharacterCreatorContext& ctx) {
    Camera& c = *ctx.camera;
    const glm::vec3 t = glm::vec3(ctx.headModel * glm::vec4(0.0f, -0.015f, 0.03f, 1.0f));
    c.setOrbitExact(c.yawDeg(), c.pitchDeg(), 0.48f, t, c.fovDeg());
}

static bool frameSelection(CharacterCreatorContext& ctx) {
    if (!ctx.meshEditor || !ctx.meshEditor->ready() || !ctx.meshData) return false;
    const auto vs = ctx.meshEditor->selectionVertices();
    if (vs.empty()) return false;
    const auto& P = ctx.meshData->currentPositions;
    glm::vec3 lo(1e9f), hi(-1e9f);
    for (int v : vs) { lo = glm::min(lo, P[size_t(v)]); hi = glm::max(hi, P[size_t(v)]); }
    const glm::vec3 c = glm::vec3(ctx.headModel * glm::vec4(0.5f * (lo + hi), 1.0f));
    const float r = std::max(0.012f, 0.5f * glm::length(hi - lo));
    Camera& cam = *ctx.camera;
    const float dist = std::clamp(r / std::tan(glm::radians(cam.fovDeg() * 0.5f)) * 1.6f, 0.08f, 2.5f);
    cam.setOrbitExact(cam.yawDeg(), cam.pitchDeg(), dist, c, cam.fovDeg());
    return true;
}

}  // namespace nav20

static void drawViewportNav(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    if (!ctx.camera || vm.vw < 200 || vm.vh < 160) return;
    ImGuiIO& io = ImGui::GetIO();
    Camera& cam = *ctx.camera;
    const bool typing = io.WantTextInput;
    const bool overUi = ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow);
    if (!typing && !overUi) {
        if (ImGui::IsKeyPressed(ImGuiKey_F, false) && !io.KeyCtrl) { if (!nav20::frameSelection(ctx)) nav20::frameFace(ctx); }
        if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) {
            if (ctx.body && ctx.body->enabled && act.setBodyCamera) act.setBodyCamera(0); else nav20::frameFace(ctx);
        }
        const float s = io.KeyCtrl ? -1.0f : 1.0f;
        if (ImGui::IsKeyPressed(ImGuiKey_Keypad1, false)) nav20::lookAlong(ctx, io.KeyCtrl ? 180.0f : 0.0f, 0.0f);
        if (ImGui::IsKeyPressed(ImGuiKey_Keypad3, false)) nav20::lookAlong(ctx, 90.0f * s, 0.0f);
        if (ImGui::IsKeyPressed(ImGuiKey_Keypad7, false)) nav20::lookAlong(ctx, cam.yawDeg(), 89.0f * s);
        if (ImGui::IsKeyPressed(ImGuiKey_Keypad4, false)) cam.orbit(-15.0f, 0.0f);
        if (ImGui::IsKeyPressed(ImGuiKey_Keypad6, false)) cam.orbit(15.0f, 0.0f);
        if (ImGui::IsKeyPressed(ImGuiKey_Keypad8, false)) cam.orbit(0.0f, -15.0f);
        if (ImGui::IsKeyPressed(ImGuiKey_Keypad2, false)) cam.orbit(0.0f, 15.0f);
    }

    // orientation gizmo: world axes rotated by the view, top-right corner of the 3D view
    const float R = 34.0f;
    const float top = float(ctx.fbHeight) - float(vm.vy) - float(vm.vh);
    const ImVec2 c(float(vm.vx + vm.vw) - R - 18.0f, top + R + 18.0f);
    const glm::mat3 V = glm::mat3(cam.viewMatrix());
    struct Ax { glm::vec3 d; ImU32 col; const char* lbl; float yaw, pitch; };
    const Ax axes[6] = {{{1, 0, 0}, IM_COL32(222, 92, 96, 255), "X", 90.0f, 0.0f},   {{-1, 0, 0}, IM_COL32(222, 92, 96, 150), "-X", -90.0f, 0.0f},
                        {{0, 1, 0}, IM_COL32(118, 196, 98, 255), "Y", 0.0f, 89.0f},  {{0, -1, 0}, IM_COL32(118, 196, 98, 150), "-Y", 0.0f, -89.0f},
                        {{0, 0, 1}, IM_COL32(88, 150, 232, 255), "Z", 0.0f, 0.0f},   {{0, 0, -1}, IM_COL32(88, 150, 232, 150), "-Z", 180.0f, 0.0f}};
    ImGui::SetNextWindowPos(ImVec2(c.x - R - 10.0f, c.y - R - 10.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(2.0f * R + 20.0f, 2.0f * R + 20.0f), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    if (ImGui::Begin("##FBViewGizmo", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                               ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove)) {
        ImDrawList* d = ImGui::GetWindowDrawList();
        const ImVec2 mp = io.MousePos;
        const bool hoverDisc = (mp.x - c.x) * (mp.x - c.x) + (mp.y - c.y) * (mp.y - c.y) < (R + 8.0f) * (R + 8.0f);
        d->AddCircleFilled(c, R + 8.0f, hoverDisc ? IM_COL32(45, 49, 56, 200) : IM_COL32(35, 38, 44, 140), 32);
        int order[6] = {0, 1, 2, 3, 4, 5};
        float depth[6];
        ImVec2 tip[6];
        for (int i = 0; i < 6; ++i) {
            const glm::vec3 v = V * axes[i].d;
            depth[i] = v.z;
            tip[i] = ImVec2(c.x + v.x * R, c.y - v.y * R);
        }
        std::sort(order, order + 6, [&](int a, int b) { return depth[a] < depth[b]; });   // far first
        int hot = -1;
        for (int k = 5; k >= 0; --k) {
            const int i = order[k];
            const float dx = mp.x - tip[i].x, dy = mp.y - tip[i].y;
            if (dx * dx + dy * dy < 81.0f) { hot = i; break; }
        }
        for (int k = 0; k < 6; ++k) {
            const int i = order[k];
            const bool pos = (i % 2) == 0;
            if (pos) d->AddLine(c, tip[i], axes[i].col, 2.0f);
            d->AddCircleFilled(tip[i], pos ? 8.0f : 6.0f, axes[i].col, 16);
            if (hot == i) d->AddCircle(tip[i], 9.5f, IM_COL32(255, 255, 255, 230), 16, 1.5f);
            if (pos) {
                const ImVec2 ts = ImGui::CalcTextSize(axes[i].lbl);
                d->AddText(ImVec2(tip[i].x - ts.x * 0.5f, tip[i].y - ts.y * 0.5f), IM_COL32(20, 22, 26, 255), axes[i].lbl);
            }
        }
        ImGui::SetCursorScreenPos(ImVec2(c.x - R - 8.0f, c.y - R - 8.0f));
        ImGui::InvisibleButton("##gizmo", ImVec2(2.0f * R + 16.0f, 2.0f * R + 16.0f));
        uiProbeNote("View gizmo");
        static bool dragged = false;
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
            cam.orbit(io.MouseDelta.x * 0.4f, io.MouseDelta.y * 0.4f);
            dragged = true;
        }
        if (ImGui::IsItemDeactivated()) {
            if (!dragged && hot >= 0) nav20::lookAlong(ctx, axes[hot].yaw, axes[hot].pitch);
            dragged = false;
        }
        if (ImGui::IsItemHovered() && !ImGui::IsItemActive())
            ImGui::SetTooltip(hot >= 0 ? "View along %s (click)" : "Drag to orbit, click an axis to align  (numpad 1/3/7, F frame, Home)", hot >= 0 ? axes[hot].lbl : "");
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar();
}
