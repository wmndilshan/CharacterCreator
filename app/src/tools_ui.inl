// Phase 18 viewport tools: vertical tool strip with drawn icons (original vector glyphs), transform gizmos operating on the
// same rig state as the joint sliders, timeline and agent (BodySystem::pose), and the Help windows. Included by
// CharacterCreatorUI.cpp after studio_ui.inl.
//   Move   - translates the character root (pose.rootOffset) along X/Y/Z arrows
//   Rotate - rotates the selected joint about its local (or world) X/Y/Z axes; the result is written back as the joint's
//            Euler channels (matToEulerDeg of Gp^T * Rot(axis, angle) * Gp * R_local), clamped to the joint limits
//   Scale  - unavailable: the SMPL pose has no per-bone scale (body proportions are shape parameters on the Body tab)
// Gizmo handles are registered with the UI probe ("gizmo:rotate:X", "gizmo:move:Y", ...) so automation drags the same
// handles a user drags.

static bool gGizmoHot = false;   // a gizmo handle is hovered or dragged: the rig overlay must not start a joint drag

enum Tool18 { kToolSelect = 0, kToolMove, kToolRotate, kToolScale, kToolOrbit, kToolPan, kToolZoom, kToolPose, kToolSculpt, kToolWeight, kToolRender, kToolAI, kToolClothGrab, kToolClothPin, kToolCount };

static void drawToolIcon(ImDrawList* d, int t, ImVec2 c, ImU32 col) {
    const float s = 8.0f;
    switch (t) {
        case kToolSelect:   // arrow cursor
            d->AddTriangleFilled(ImVec2(c.x - 5, c.y - 8), ImVec2(c.x - 5, c.y + 6), ImVec2(c.x + 6, c.y + 1), col);
            d->AddLine(ImVec2(c.x - 1, c.y + 2), ImVec2(c.x + 3, c.y + 9), col, 2.0f);
            break;
        case kToolMove:     // four-way arrows
            for (int k = 0; k < 4; ++k) {
                const float ax = (k == 0) - (k == 1), ay = (k == 2) - (k == 3);
                const ImVec2 tip(c.x + ax * s, c.y + ay * s);
                d->AddLine(c, tip, col, 1.6f);
                d->AddTriangleFilled(tip, ImVec2(tip.x - ax * 3 + ay * 3, tip.y - ay * 3 + ax * 3), ImVec2(tip.x - ax * 3 - ay * 3, tip.y - ay * 3 - ax * 3), col);
            }
            break;
        case kToolRotate:   // open circle with arrow head
            d->PathArcTo(c, s - 1, 0.6f, 5.6f, 20); d->PathStroke(col, 0, 1.8f);
            d->AddTriangleFilled(ImVec2(c.x + s + 2, c.y - 2), ImVec2(c.x + s - 4, c.y - 2), ImVec2(c.x + s - 1, c.y + 3), col);
            break;
        case kToolScale:    // box with diagonal arrow
            d->AddRect(ImVec2(c.x - s, c.y - 2), ImVec2(c.x + 2, c.y + s), col, 0.0f, 0, 1.5f);
            d->AddLine(ImVec2(c.x - 1, c.y + 1), ImVec2(c.x + s, c.y - s), col, 1.5f);
            d->AddTriangleFilled(ImVec2(c.x + s, c.y - s), ImVec2(c.x + s - 5, c.y - s), ImVec2(c.x + s, c.y - s + 5), col);
            break;
        case kToolOrbit:    // tilted orbit ellipse around a dot
            for (int i = 0; i < 24; ++i) { const float a = i / 24.0f * 6.2832f; d->PathLineTo(ImVec2(c.x + std::cos(a) * s, c.y + std::sin(a) * s * 0.45f)); }
            d->PathStroke(col, ImDrawFlags_Closed, 1.5f);
            d->AddCircleFilled(c, 2.5f, col);
            break;
        case kToolPan:      // hand-free pan glyph: cross with bars
            d->AddLine(ImVec2(c.x - s, c.y), ImVec2(c.x + s, c.y), col, 1.6f);
            d->AddLine(ImVec2(c.x, c.y - s), ImVec2(c.x, c.y + s), col, 1.6f);
            d->AddRect(ImVec2(c.x - 4, c.y - 4), ImVec2(c.x + 4, c.y + 4), col, 1.0f, 0, 1.4f);
            break;
        case kToolZoom:     // magnifier
            d->AddCircle(ImVec2(c.x - 2, c.y - 2), 5.5f, col, 16, 1.8f);
            d->AddLine(ImVec2(c.x + 2, c.y + 2), ImVec2(c.x + 7, c.y + 7), col, 2.4f);
            break;
        case kToolPose:     // bone with two joints
            d->AddLine(ImVec2(c.x - 6, c.y + 6), ImVec2(c.x + 6, c.y - 6), col, 2.0f);
            d->AddCircleFilled(ImVec2(c.x - 6, c.y + 6), 3.0f, col);
            d->AddCircleFilled(ImVec2(c.x + 6, c.y - 6), 3.0f, col);
            break;
        case kToolSculpt:   // brush
            d->AddLine(ImVec2(c.x - 6, c.y + 7), ImVec2(c.x + 4, c.y - 3), col, 2.6f);
            d->AddCircleFilled(ImVec2(c.x + 5, c.y - 5), 3.5f, col);
            break;
        case kToolWeight:   // gradient bars (weight heat map)
            for (int i = 0; i < 4; ++i) d->AddRectFilled(ImVec2(c.x - 8 + i * 4.5f, c.y + 7 - (i + 1) * 3.5f), ImVec2(c.x - 5 + i * 4.5f, c.y + 7), col);
            break;
        case kToolRender:   // camera
            d->AddRect(ImVec2(c.x - 8, c.y - 4), ImVec2(c.x + 8, c.y + 7), col, 2.0f, 0, 1.5f);
            d->AddCircle(ImVec2(c.x, c.y + 1.5f), 3.2f, col, 12, 1.5f);
            d->AddRectFilled(ImVec2(c.x - 4, c.y - 7), ImVec2(c.x + 2, c.y - 4), col);
            break;
        case kToolAI:       // four-point spark
            d->AddQuadFilled(ImVec2(c.x, c.y - 8), ImVec2(c.x + 2.5f, c.y), ImVec2(c.x, c.y + 8), ImVec2(c.x - 2.5f, c.y), col);
            d->AddQuadFilled(ImVec2(c.x - 8, c.y), ImVec2(c.x, c.y - 2.5f), ImVec2(c.x + 8, c.y), ImVec2(c.x, c.y + 2.5f), col);
            d->AddCircleFilled(ImVec2(c.x + 6, c.y - 6), 1.6f, col);
            break;
        case kToolClothGrab: // cloth grab / tug arc
            d->PathArcTo(ImVec2(c.x, c.y + 2), 6.5f, 3.4f, 6.0f, 12); d->PathStroke(col, 0, 1.8f);
            d->AddCircleFilled(ImVec2(c.x, c.y - 5), 2.5f, col);
            break;
        case kToolClothPin:  // pushpin glyph
            d->AddRectFilled(ImVec2(c.x - 4, c.y - 7), ImVec2(c.x + 4, c.y - 3), col, 1.5f);
            d->AddLine(ImVec2(c.x, c.y - 3), ImVec2(c.x, c.y + 7), col, 1.8f);
            break;
    }
}

static void drawToolStrip(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    static const char* kNames[kToolCount] = {"Select (Q)", "Move root (W)", "Rotate joint (E)", "Scale", "Orbit camera", "Pan camera", "Zoom camera",
                                             "Pose (skeleton)", "Mesh edit & sculpt (B)", "Weight paint view", "Render still", "AI Assistant",
                                             "Grab / Tug 3D Cloth", "Pin / Unpin Cloth Vertex"};
    static const char* kProbe[kToolCount] = {"tool:Select", "tool:Move", "tool:Rotate", "tool:Scale", "tool:Orbit", "tool:Pan", "tool:Zoom",
                                             "tool:Pose", "tool:Sculpt", "tool:Weight", "tool:Render", "tool:AI",
                                             "tool:ClothGrab", "tool:ClothPin"};
    const float bs = 30.0f, pad = 4.0f;
    const float x = float(vm.vx) + kSp2, y = vm.topH + 46.0f;
    const float hgt = kToolCount * (bs + 2.0f) + 4 * kSp2 + 2 * pad;
    if (vm.vh < hgt + 60.0f) return;   // viewport too short (tiny window): tools stay in the Rig/Window menus
    ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(bs + 2 * pad, hgt), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 2));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.114f, 0.125f, 0.149f, 0.94f));
    if (ImGui::Begin("##FBToolStrip", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                                   ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoFocusOnAppearing)) {
        ImDrawList* d = ImGui::GetWindowDrawList();
        const int clothMode = ctx.body ? ctx.body->clothToolMode : 0;
        for (int t = 0; t < kToolCount; ++t) {
            if (t == kToolOrbit || t == kToolPose || t == kToolRender || t == kToolClothGrab) ImGui::Dummy(ImVec2(1, kSp2 - 2));
            const bool clothDisabled = (t == kToolClothGrab || t == kToolClothPin) && (!ctx.body || !ctx.body->enabled || !ctx.body->clothDynamics);
            const bool disabled = (t == kToolScale) || clothDisabled;
            const bool active = (t == ui.tool && clothMode == 0) || (t == kToolSculpt && ui.meshEdit) || (t == kToolWeight && ui.weightVizJoint >= 0) ||
                                (t == kToolAI && ui.showAIPanel) || (t == kToolPose && ui.showSkeleton && ui.tool == kToolSelect) ||
                                (t == kToolClothGrab && clothMode == 1) || (t == kToolClothPin && clothMode == 2);
            ImGui::PushID(t);
            if (disabled) ImGui::BeginDisabled();
            const bool hit = ImGui::InvisibleButton("##tool", ImVec2(bs, bs));
            uiProbeNote(kProbe[t]);
            uiProbeSetSelected(active);
            if (disabled) ImGui::EndDisabled();
            const ImVec2 r0 = ImGui::GetItemRectMin(), r1 = ImGui::GetItemRectMax();
            const bool hov = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
            if (active) d->AddRectFilled(r0, r1, kU32SurfaceSel, 5.0f);
            else if (hov && !disabled) d->AddRectFilled(r0, r1, kU32SurfaceHov, 5.0f);
            if (active) d->AddRectFilled(ImVec2(r0.x, r0.y + 6), ImVec2(r0.x + 2, r1.y - 6), kU32Accent);
            {   // Lucide glyphs (drawToolIcon kept as the fallback when the icon font is missing)
                static const char* kGlyph[kToolCount] = {fbicon::kMousePointer2, fbicon::kMove, fbicon::kRotate3d, fbicon::kScale3d,
                                                         fbicon::kOrbit, fbicon::kHand, fbicon::kZoomIn, fbicon::kBone, fbicon::kBrush,
                                                         fbicon::kActivity, fbicon::kCamera, fbicon::kSparkles,
                                                         fbicon::kHandMetal, fbicon::kPin};
                const ImU32 col = disabled ? kU32TextDisabled : (active ? kU32Accent : kU32TextPrimary);
                ImFont* f = ImGui::GetFont();
                if (f && f->IsGlyphInFont(0xE125)) {
                    const ImVec2 ts = ImGui::CalcTextSize(kGlyph[t]);
                    d->AddText(ImVec2(std::floor(0.5f * (r0.x + r1.x - ts.x)), std::floor(0.5f * (r0.y + r1.y - ts.y))), col, kGlyph[t]);
                } else {
                    drawToolIcon(d, t, ImVec2(0.5f * (r0.x + r1.x), 0.5f * (r0.y + r1.y)), col);
                }
            }
            if (hov) ImGui::SetTooltip("%s%s", kNames[t], disabled ? " - unavailable: bone scale is not supported (use Body shape)" : "");
            ImGui::PopID();
            if (!hit) continue;
            switch (t) {
                case kToolSelect: case kToolMove: case kToolRotate: ui.tool = t; if (t != kToolSelect) ui.showSkeleton = true; break;
                case kToolOrbit: case kToolPan: case kToolZoom: ui.tool = t; ui.interactiveTool = t - kToolOrbit; break;
                case kToolPose: ui.showSkeleton = !ui.showSkeleton; ui.tool = kToolSelect; break;
                case kToolSculpt: ui.meshEdit = !ui.meshEdit; if (ui.meshEdit) { ui.rightTab = 1; ui.showRightDock = true; } break;   // real mesh editor
                case kToolWeight: ui.weightVizJoint = ui.weightVizJoint >= 0 ? -1 : (ui.selJoint >= 0 ? ui.selJoint : 16); ui.showSkeleton = true; break;
                case kToolRender: if (act.captureStill) act.captureStill(); setStudioToast(ui, "Still captured"); break;
                case kToolAI: ui.showAIPanel = !ui.showAIPanel; break;
                case kToolClothGrab:
                    if (ctx.body) { ctx.body->clothToolMode = (ctx.body->clothToolMode == 1 ? 0 : 1); ui.meshEdit = false; }
                    break;
                case kToolClothPin:
                    if (ctx.body) { ctx.body->clothToolMode = (ctx.body->clothToolMode == 2 ? 0 : 2); ui.meshEdit = false; }
                    break;
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
    // tool shortcuts (viewport hovered, not typing)
    ImGuiIO& io = ImGui::GetIO();
    if (!io.WantTextInput && !io.KeyCtrl && !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow)) {
        if (ImGui::IsKeyPressed(ImGuiKey_Q, false)) ui.tool = kToolSelect;
        if (ImGui::IsKeyPressed(ImGuiKey_W, false)) { ui.tool = kToolMove; ui.showSkeleton = true; }
        if (ImGui::IsKeyPressed(ImGuiKey_E, false)) { ui.tool = kToolRotate; ui.showSkeleton = true; }
    }
}

static void drawTransformGizmos(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    gGizmoHot = false;
    if (!ctx.body || !ctx.body->enabled || !ctx.camera || (ui.tool != kToolMove && ui.tool != kToolRotate)) return;
    BodySystem& body = *ctx.body;
    const float aspect = vm.vh > 0 ? float(vm.vw) / float(vm.vh) : 1.0f;
    const glm::mat4 VP = ctx.camera->projectionMatrix(aspect) * ctx.camera->viewMatrix();
    auto proj = [&](const glm::vec3& p, ImVec2& out) {
        glm::vec4 c = VP * glm::vec4(p, 1.0f);
        if (c.w <= 1e-4f) return false;
        const glm::vec3 n = glm::vec3(c) / c.w;
        out = ImVec2(float(vm.vx) + (n.x * 0.5f + 0.5f) * float(vm.vw), vm.topH + (0.5f - n.y * 0.5f) * float(vm.vh));
        return true;
    };
    static const int kParents[kBodyJoints] = {-1, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 9, 9, 12, 13, 14, 16, 17, 18, 19, 20, 21};
    static const ImU32 kAxisCol[3] = {IM_COL32(225, 90, 95, 255), IM_COL32(110, 200, 105, 255), IM_COL32(80, 150, 240, 255)};
    static const char* kAxisName[3] = {"X", "Y", "Z"};
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 m = io.MousePos;
    const bool overUi = ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow);
    const glm::vec3 camPos = ctx.camera->position();
    // drag state
    static int dragAxis = -1;
    static bool dragRot = false;
    static float startAngle = 0.0f, startProj = 0.0f, startLn = 1.0f;
    static ImVec2 startCs, startDir;
    static glm::vec3 startE{0.0f}, startRoot{0.0f}, dragAxisW{0.0f};
    static glm::mat3 startR{1.0f}, startGp{1.0f};
    static int dragJoint = -1;
    // constant on-screen gizmo size (like DCC gizmos): world length that projects to `px` pixels at point p
    const glm::vec3 camRight = glm::normalize(glm::cross(ctx.camera->target() - camPos, glm::vec3(0, 1, 0)));
    auto worldForPixels = [&](const glm::vec3& p, float px) {
        ImVec2 a, b;
        if (!proj(p, a) || !proj(p + camRight * 0.1f, b)) return 0.1f;
        return 0.1f * px / std::max(1.0f, std::hypot(b.x - a.x, b.y - a.y));
    };
    auto segDist = [](ImVec2 p, ImVec2 a, ImVec2 b) {
        const float vx = b.x - a.x, vy = b.y - a.y, l2 = std::max(1e-6f, vx * vx + vy * vy);
        const float t = std::clamp(((p.x - a.x) * vx + (p.y - a.y) * vy) / l2, 0.0f, 1.0f);
        return std::hypot(p.x - (a.x + vx * t), p.y - (a.y + vy * t));
    };
    int hoverAxis = -1;
    if (ui.tool == kToolRotate) {
        const int j = ui.selJoint;
        if (j < 0 || j >= kBodyJoints) return;
        const glm::vec3 c = body.jointWorld(j);
        ImVec2 cs;
        if (!proj(c, cs)) return;
        const glm::mat3 Gj = body.jointWorldRot(j);
        const float r = worldForPixels(c, 70.0f);
        float best = 7.0f;
        for (int k = 0; k < 3; ++k) {
            const glm::vec3 a = ui.gizmoLocal ? glm::normalize(Gj[k]) : glm::vec3(k == 0, k == 1, k == 2);
            const glm::vec3 u = glm::normalize(std::abs(a.y) < 0.9f ? glm::cross(a, glm::vec3(0, 1, 0)) : glm::cross(a, glm::vec3(1, 0, 0)));
            const glm::vec3 v = glm::cross(a, u);
            ImVec2 prev, first, grab(-1e9f, 0);
            bool havePrev = false;
            for (int i = 0; i <= 48; ++i) {
                const float th = float(i) / 48.0f * 6.2831853f;
                ImVec2 q;
                if (!proj(c + r * (u * std::cos(th) + v * std::sin(th)), q)) continue;
                if (havePrev) {
                    const float dd = segDist(m, prev, q);
                    if (dd < best && !overUi) { best = dd; hoverAxis = k; }
                } else first = q;
                if (q.x > grab.x) grab = q;   // rightmost ring point: the probe handle (a vertical drag there rotates)
                prev = q; havePrev = true;
            }
            uiProbeRect(std::string("gizmo:rotate:") + kAxisName[k], grab.x - 5, grab.y - 5, grab.x + 5, grab.y + 5);
        }
        for (int k = 0; k < 3; ++k) {   // draw after hit testing so the hovered/dragged ring is highlighted
            const glm::vec3 a = ui.gizmoLocal ? glm::normalize(Gj[k]) : glm::vec3(k == 0, k == 1, k == 2);
            const glm::vec3 u = glm::normalize(std::abs(a.y) < 0.9f ? glm::cross(a, glm::vec3(0, 1, 0)) : glm::cross(a, glm::vec3(1, 0, 0)));
            const glm::vec3 v = glm::cross(a, u);
            const bool hot = (dragRot && dragAxis == k) || (!dragRot && hoverAxis == k);
            for (int i = 0; i <= 48; ++i) {
                ImVec2 q;
                if (proj(c + r * (u * std::cos(i / 48.0f * 6.2831853f) + v * std::sin(i / 48.0f * 6.2831853f)), q)) dl->PathLineTo(q);
            }
            dl->PathStroke(hot ? IM_COL32(255, 230, 120, 255) : kAxisCol[k], 0, hot ? 3.5f : 2.0f);
        }
        if (hoverAxis >= 0 || dragRot) { gGizmoHot = true; ImGui::SetNextFrameWantCaptureMouse(true); }
        if (hoverAxis >= 0 && !dragRot && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (body.motion.active() && !body.layerPoseOnMotion) { body.motion.setClip(-1); body.motion.playing = false; }
            dragRot = true; dragAxis = hoverAxis; dragJoint = j;
            const ImVec2 cp = io.MouseClickedPos[0];
            startAngle = std::atan2(cp.y - cs.y, cp.x - cs.x);
            startE = body.pose.e[j];
            startR = eulerDegToMat(startE);
            startGp = kParents[j] >= 0 ? body.jointWorldRot(kParents[j]) : glm::mat3(1.0f);
            dragAxisW = ui.gizmoLocal ? glm::normalize(Gj[hoverAxis]) : glm::vec3(hoverAxis == 0, hoverAxis == 1, hoverAxis == 2);
        }
        if (dragRot) {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && dragJoint == j) {
                float dA = std::atan2(m.y - cs.y, m.x - cs.x) - startAngle;
                while (dA > 3.14159265f) dA -= 6.2831853f;
                while (dA < -3.14159265f) dA += 6.2831853f;
                // screen y points down: a positive rotation about an axis facing the viewer appears counter-clockwise
                const bool facing = glm::dot(dragAxisW, glm::normalize(camPos - c)) > 0.0f;
                float deg = glm::degrees(facing ? -dA : dA);
                if (ui.gizmoSnap || io.KeyCtrl) deg = std::round(deg / 15.0f) * 15.0f;
                const glm::mat3 Rw = glm::mat3(glm::rotate(glm::mat4(1.0f), glm::radians(deg), dragAxisW));
                const glm::mat3 Rl = glm::transpose(startGp) * Rw * startGp * startR;
                body.pose.e[j] = glm::clamp(matToEulerDeg(Rl), jointLimitMinDeg(j), jointLimitMaxDeg(j));
                char t[64];
                std::snprintf(t, sizeof(t), "%s %+.0f deg", kAxisName[dragAxis], deg);
                dl->AddText(ImVec2(m.x + 14, m.y - 4), IM_COL32(255, 230, 140, 255), t);
                ctx.dirtyGeometry = true;
            } else { dragRot = false; dragAxis = -1; gHistory.pushIfChanged(ctx); }
        }
        return;
    }
    // ---- Move: character root along world axes
    const glm::vec3 c = body.jointWorld(0);
    ImVec2 cs;
    if (!proj(c, cs)) return;
    const float L = worldForPixels(c, 90.0f);
    ImVec2 tips[3];
    float best = 8.0f;
    for (int k = 0; k < 3; ++k) {
        const glm::vec3 a(k == 0, k == 1, k == 2);
        if (!proj(c + a * L, tips[k])) tips[k] = cs;
        const float dd = segDist(m, cs, tips[k]);
        if (dd < best && !overUi) { best = dd; hoverAxis = k; }
        const ImVec2 h(cs.x + (tips[k].x - cs.x) * 0.75f, cs.y + (tips[k].y - cs.y) * 0.75f);   // grab point on the shaft
        uiProbeRect(std::string("gizmo:move:") + kAxisName[k], h.x - 5, h.y - 5, h.x + 5, h.y + 5);
    }
    for (int k = 0; k < 3; ++k) {
        const bool hot = (dragAxis == k && !dragRot) || (dragAxis < 0 && hoverAxis == k);
        const ImU32 col = hot ? IM_COL32(255, 230, 120, 255) : kAxisCol[k];
        dl->AddLine(cs, tips[k], col, hot ? 3.5f : 2.5f);
        const float dx = tips[k].x - cs.x, dy = tips[k].y - cs.y, ln = std::max(1.0f, std::hypot(dx, dy));
        const ImVec2 n(dx / ln, dy / ln);
        dl->AddTriangleFilled(ImVec2(tips[k].x + n.x * 10, tips[k].y + n.y * 10), ImVec2(tips[k].x - n.y * 5, tips[k].y + n.x * 5), ImVec2(tips[k].x + n.y * 5, tips[k].y - n.x * 5), col);
    }
    dl->AddCircleFilled(cs, 4.0f, IM_COL32(240, 240, 240, 255));
    if (hoverAxis >= 0 || dragAxis >= 0) { gGizmoHot = true; ImGui::SetNextFrameWantCaptureMouse(true); }
    if (hoverAxis >= 0 && dragAxis < 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        dragAxis = hoverAxis; dragRot = false;
        startRoot = body.pose.rootOffset;
        const ImVec2 cp = io.MouseClickedPos[0];
        const float dx = tips[dragAxis].x - cs.x, dy = tips[dragAxis].y - cs.y;
        startLn = std::max(1.0f, std::hypot(dx, dy));
        startCs = cs;
        startDir = ImVec2(dx / startLn, dy / startLn);
        startProj = (cp.x - cs.x) * startDir.x + (cp.y - cs.y) * startDir.y;
    }
    if (dragAxis >= 0 && !dragRot) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            // pointer travel along the axis as projected at the drag start (the gizmo itself moves with the root), converted to
            // metres with that projection's on-screen length
            const float along = (m.x - startCs.x) * startDir.x + (m.y - startCs.y) * startDir.y - startProj;
            float metres = along * L / startLn;
            if (ui.gizmoSnap || io.KeyCtrl) metres = std::round(metres * 100.0f) / 100.0f;
            glm::vec3 ro = startRoot;
            ro[dragAxis] = startRoot[dragAxis] + std::clamp(metres, -2.0f, 2.0f);
            body.pose.rootOffset = ro;
            char t[48];
            std::snprintf(t, sizeof(t), "%s %+.3f m", kAxisName[dragAxis], ro[dragAxis] - startRoot[dragAxis]);
            dl->AddText(ImVec2(m.x + 14, m.y - 4), IM_COL32(255, 230, 140, 255), t);
            ctx.dirtyGeometry = true;
        } else { dragAxis = -1; gHistory.pushIfChanged(ctx); }
    }
}

static void drawHelpWindows(CharacterCreatorUIState& ui) {
    if ((ui.showShortcuts || ui.showLicences) && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) { ui.showShortcuts = ui.showLicences = false; return; }
    if (ui.showShortcuts) {
        ImGui::SetNextWindowSize(ImVec2(420, 0), ImGuiCond_Appearing);
        if (ImGui::Begin("Keyboard Shortcuts", &ui.showShortcuts, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize)) {
            static const char* kRows[][2] = {{"Ctrl+Z / Ctrl+Y", "Undo / Redo"}, {"Ctrl+S", "Save character"}, {"Tab", "Viewport focus (hide docks)"},
                {"1 .. 6", "Camera views"}, {"Q / W / E", "Select / Move root / Rotate joint"}, {"Ctrl (while dragging a gizmo)", "Snap 15 deg / 1 cm"},
                {"Dope Sheet: A / Alt+A", "Select all / none"}, {"Dope Sheet: X or Delete", "Delete selected keys"},
                {"Ctrl+C / Ctrl+V / Ctrl+D", "Copy / paste at playhead / duplicate keys"}, {"T (editor hovered)", "Key context menu (interpolation)"},
                {"Ctrl+Wheel / Wheel", "Zoom / pan the time axis"}, {"Alt (handle drag)", "Free Bezier handle (break alignment)"}, {"Home", "Frame all"}};
            if (ImGui::BeginTable("##sc", 2, ImGuiTableFlags_RowBg)) {
                for (auto& r : kRows) { ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextColored(kColAccent, "%s", r[0]); ImGui::TableNextColumn(); ImGui::TextUnformatted(r[1]); }
                ImGui::EndTable();
            }
        }
        ImGui::End();
    }
    if (ui.showLicences) {
        ImGui::SetNextWindowSize(ImVec2(520, 0), ImGuiCond_Appearing);
        if (ImGui::Begin("Licences & Asset Terms", &ui.showLicences, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::PushTextWrapPos(500);
            ImGui::TextColored(kColWarn, "Research use only - not for commercial use");
            ImGui::TextWrapped("Head: FLAME 2020 (MPI non-commercial licence). Body: SMPL (non-commercial). Procedural motions: original; "
                               "the CMU-derived walk is research data. Garments are built in the user's clo3d repository on the SMPL body and are "
                               "therefore SMPL-conditioned (not redistributable as standalone assets).");
            ImGui::Spacing();
            ImGui::TextWrapped("Exports: 'Garments + accessories (redistributable)' contains no FLAME/SMPL geometry; 'Full character' is "
                               "research-licensed. Every glTF node carries extras.licence.");
            ImGui::Spacing();
            ImGui::TextWrapped("UI font: Inter 4.1 (SIL Open Font License 1.1). Dear ImGui (MIT), GLFW (zlib), stb (public domain).");
            ImGui::TextWrapped("AI images (optional provider) are 2D references with a provenance ledger; never 3D assets.");
            ImGui::PopTextWrapPos();
        }
        ImGui::End();
    }
}
