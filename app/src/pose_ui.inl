// Phase 20 Pose Editor (Character-Creator-style body map). Included by CharacterCreatorUI.cpp before body_creator_ui.inl.
//   * 2D mannequin with the 24 SMPL joints: click to select (same selection as the viewport rig overlay / rotate gizmo)
//   * FK: pitch / yaw / roll of the selected joint inside its joint limits
//   * IK: wrists and ankles are effectors; "Move" drives BodySystem::solveIK in cm; pins re-solve locked limbs to their stored
//     targets after every IK edit
//   * mirror L->R / R->L (reflection across the mid-sagittal plane: Euler (x, -y, -z)), copy / paste pose, reset joint / pose
// SMPL has no finger joints: the hands are whole-hand targets (joints 22 / 23), not per-finger controls.

namespace pose20 {

struct Lay { float x, y; };
static const Lay kLay[24] = {{0.50f, 0.52f}, {0.57f, 0.55f}, {0.43f, 0.55f}, {0.50f, 0.45f}, {0.58f, 0.72f}, {0.42f, 0.72f},
                             {0.50f, 0.38f}, {0.59f, 0.88f}, {0.41f, 0.88f}, {0.50f, 0.31f}, {0.61f, 0.95f}, {0.39f, 0.95f},
                             {0.50f, 0.22f}, {0.55f, 0.25f}, {0.45f, 0.25f}, {0.50f, 0.11f}, {0.63f, 0.26f}, {0.37f, 0.26f},
                             {0.71f, 0.38f}, {0.29f, 0.38f}, {0.77f, 0.49f}, {0.23f, 0.49f}, {0.81f, 0.55f}, {0.19f, 0.55f}};
static const int kParent[24] = {-1, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 9, 9, 12, 13, 14, 16, 17, 18, 19, 20, 21};
static const int kMirror[24] = {0, 2, 1, 3, 5, 4, 6, 8, 7, 9, 11, 10, 12, 14, 13, 15, 17, 16, 19, 18, 21, 20, 23, 22};
// IK effectors: joint -> chain (0 left arm, 1 right arm, 2 left leg, 3 right leg)
static int chainOf(int j) { return j == 20 ? 0 : j == 21 ? 1 : j == 7 ? 2 : j == 8 ? 3 : -1; }
static const int kEffector[4] = {20, 21, 7, 8};

struct State {
    bool pinned[4] = {false, false, false, false};
    glm::vec3 pinTarget[4];
    bool hasClip = false;
    BodyPoseEuler clip;
    float ikMoveCm[3] = {0, 0, 0};
    glm::vec3 ikStart{0.0f};
    int ikStartJoint = -1;
};
static State& st() { static State s; return s; }

static void resolvePins(BodySystem& b, int except) {
    for (int c = 0; c < 4; ++c)
        if (st().pinned[c] && c != except) b.solveIK(c, st().pinTarget[c], 8);
}

}  // namespace pose20

static void drawPoseEditor(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui, bool& anyCommit) {
    using namespace pose20;
    if (!ctx.body || !ctx.body->ready()) return;
    BodySystem& body = *ctx.body;
    State& S = st();
    studioSectionHeader("Edit Pose", ctx.fontBold);
    {
        static const ui20::Seg kModes[2] = {{nullptr, "IK Mode", "IK Mode", "Drag effectors (wrists, ankles); pinned limbs stay put"},
                                            {nullptr, "FK Mode", "FK Mode", "Rotate the selected joint"}};
        int m = ui.poseIK ? 0 : 1;
        if (ui20::segmented("##posemode", &m, kModes, 2, ui20::kDense, std::floor((ImGui::GetContentRegionAvail().x - 1.0f) / 2.0f))) ui.poseIK = (m == 0);
    }
    // body map
    const float W = ImGui::GetContentRegionAvail().x, H = std::min(W * 1.15f, 330.0f);
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(o, ImVec2(o.x + W, o.y + H), IM_COL32(12, 13, 15, 255), 4.0f);
    // the figure keeps its proportions: it is laid out in a mapW x H box centred in the panel, so widening the
    // inspector widens the dark backdrop, not the body (it used to stretch the torso and arms sideways)
    const float mapW = std::min(W, H / 1.15f), mapX = o.x + 0.5f * (W - mapW);
    auto P = [&](int j) { return ImVec2(mapX + kLay[j].x * mapW, o.y + kLay[j].y * H); };
    const ImU32 limb = IM_COL32(150, 154, 160, 255);
    for (int j = 1; j < 24; ++j) d->AddLine(P(kParent[j]), P(j), limb, 10.0f);
    d->AddCircleFilled(P(15), H * 0.055f, limb, 24);   // head
    d->AddQuadFilled(ImVec2(P(16).x - 2, P(16).y - 4), ImVec2(P(17).x + 2, P(17).y - 4), ImVec2(P(2).x - 4, P(2).y), ImVec2(P(1).x + 4, P(1).y), limb);
    int hover = -1;
    const ImVec2 mp = ImGui::GetIO().MousePos;
    for (int j = 0; j < 24; ++j) {
        const ImVec2 c = P(j);
        const float r = (j == 10 || j == 11 || j == 22 || j == 23) ? 6.0f : 8.0f;
        if ((mp.x - c.x) * (mp.x - c.x) + (mp.y - c.y) * (mp.y - c.y) < (r + 2) * (r + 2)) hover = j;
    }
    ImGui::InvisibleButton("##bodymap", ImVec2(W, H));
    uiProbeNote("Pose body map");
    if (ImGui::IsItemClicked() && hover >= 0) { ui.selJoint = hover; S.ikStartJoint = -1; ui.showSkeleton = true; }
    for (int j = 0; j < 24; ++j) {
        const ImVec2 c = P(j);
        const bool sel = ui.selJoint == j, eff = ui.poseIK && chainOf(j) >= 0;
        const float r = (j == 10 || j == 11 || j == 22 || j == 23) ? 6.0f : 8.0f;
        d->AddCircleFilled(c, r, sel ? IM_COL32(120, 200, 60, 255) : (j == hover ? IM_COL32(110, 115, 122, 255) : IM_COL32(70, 74, 80, 255)), 20);
        d->AddCircle(c, r, IM_COL32(220, 223, 228, 230), 20, 1.6f);
        if (eff) d->AddText(ImVec2(c.x - 6, c.y - 7), IM_COL32(240, 240, 240, 255), "IK");
        uiProbeRect(std::string("posejoint:") + smplJointName(j), c.x - r, c.y - r, c.x + r, c.y + r);
    }
    if (hover >= 0) ImGui::SetTooltip("%s", smplJointName(hover));
    // pin state shown on the map (lock glyph beside each pinned effector); the toggles are the row under the map
    if (ui.poseIK)
        for (int c = 0; c < 4; ++c)
            if (S.pinned[c]) {
                const ImVec2 at = P(kEffector[c]);
                d->AddText(ImVec2(at.x + (kLay[kEffector[c]].x > 0.5f ? 11.0f : -24.0f), at.y - 8.0f), kU32Warn, fbicon::kLock);
            }
    ImGui::SetCursorScreenPos(ImVec2(o.x, o.y + H + 4.0f));
    if (ui.poseIK) {   // pins: pinned limbs keep their effector in place during IK edits
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 0.0f));
        const float pw = std::floor((ImGui::GetContentRegionAvail().x - 6.0f) / 4.0f);
        static const char* kShort[4] = {"L hand", "R hand", "L foot", "R foot"};
        for (int c = 0; c < 4; ++c) {
            if (c) ImGui::SameLine();
            char lbl[64];
            std::snprintf(lbl, sizeof(lbl), "%s##Pin %s", kShort[c], smplJointName(kEffector[c]));
            if (ui20::iconLabelButton(S.pinned[c] ? fbicon::kLock : fbicon::kLockOpen, lbl, nullptr, "Pin: keep this effector in place during IK edits",
                                      S.pinned[c], ImVec2(pw, 0.0f))) {
                S.pinned[c] = !S.pinned[c];
                if (S.pinned[c]) S.pinTarget[c] = body.jointWorld(kEffector[c]);
            }
        }
        ImGui::PopStyleVar();
    }
    // actions
    {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 0.0f));
        auto mirror = [&](bool leftToRight) {
            BodyPoseEuler& pz = body.pose;
            for (int j = 0; j < 24; ++j) {
                const int m = kMirror[j];
                if (m == j) continue;
                const bool srcIsLeft = (kLay[j].x > 0.5f);   // subject's left joints are drawn on the right
                if (srcIsLeft != leftToRight) continue;
                pz.e[m] = glm::vec3(pz.e[j].x, -pz.e[j].y, -pz.e[j].z);
            }
            body.markPoseDirty();
            anyCommit = true;
            bodyCommit(act);
        };
        if (ui20::iconButton(fbicon::kChevronRight, "Mirror left to right", nullptr, "Copy the subject's left side onto the right (reflected)", false, ui20::kTool)) mirror(true);
        ImGui::SameLine();
        if (ui20::iconButton(fbicon::kChevronLeft, "Mirror right to left", nullptr, "Copy the subject's right side onto the left (reflected)", false, ui20::kTool)) mirror(false);
        ui20::vsep(ui20::kTool);
        if (ui20::iconButton(fbicon::kCopy, "Copy pose", "Ctrl+C", nullptr, false, ui20::kTool)) { S.clip = body.pose; S.hasClip = true; }
        ImGui::SameLine();
        if (ui20::iconButton(fbicon::kClipboardPaste, "Paste pose", "Ctrl+V", nullptr, false, ui20::kTool, S.hasClip)) {
            body.pose = S.clip; body.markPoseDirty(); anyCommit = true; bodyCommit(act);
        }
        ui20::vsep(ui20::kTool);
        if (ui20::iconButton(fbicon::kRotateCcw, "Reset joint", nullptr, "Zero the selected joint", false, ui20::kTool, ui.selJoint >= 0)) {
            body.pose.e[ui.selJoint] = glm::vec3(0.0f); body.markPoseDirty(); anyCommit = true; bodyCommit(act);
        }
        ImGui::SameLine();
        if (ui20::iconButton(fbicon::kRefreshCw, "Reset pose", nullptr, "Rest pose (all joints zero)", false, ui20::kTool)) {
            body.pose = BodyPoseEuler{}; body.markPoseDirty(); anyCommit = true; bodyCommit(act);
        }
        ImGui::PopStyleVar();
    }
    if (ui.selJoint < 0 || ui.selJoint >= 24) { ImGui::TextColored(kColTextDisabled, "Click a joint on the body map or in the viewport"); return; }
    const int j = ui.selJoint;
    ImGui::TextColored(kColTextMuted, "%s  %s", fbicon::kBone, smplJointName(j));
    if (ui.poseIK && chainOf(j) >= 0) {
        const int c = chainOf(j);
        if (S.ikStartJoint != j) { S.ikStartJoint = j; S.ikStart = body.jointWorld(j); S.ikMoveCm[0] = S.ikMoveCm[1] = S.ikMoveCm[2] = 0.0f; }
        bool ch = false;
        static const char* kAx[3] = {"Move X (cm)", "Move Y (cm)", "Move Z (cm)"};
        for (int a = 0; a < 3; ++a) {
            ch |= studioSlider(kAx[a], &S.ikMoveCm[a], -40.0f, 40.0f, 0.0f, "%.1f cm", nullptr, ctx.fontMono);
            if (ImGui::IsItemDeactivatedAfterEdit()) { anyCommit = true; bodyCommit(act); }
        }
        if (ch) {
            const glm::vec3 tgt = S.ikStart + glm::vec3(S.ikMoveCm[0], S.ikMoveCm[1], S.ikMoveCm[2]) * 0.01f;
            body.solveIK(c, tgt, 8);
            if (S.pinned[c]) S.pinTarget[c] = tgt;
            resolvePins(body, c);
            body.markPoseDirty();
        }
    } else {
        const glm::vec3 lo = jointLimitMinDeg(j), hi = jointLimitMaxDeg(j);
        static const char* kAx[3] = {"Pitch (X)", "Yaw (Y)", "Roll (Z)"};
        for (int a = 0; a < 3; ++a) {
            if (studioSlider(kAx[a], &body.pose.e[j][a], lo[a], hi[a], 0.0f, "%.1f\xc2\xb0", nullptr, ctx.fontMono)) {
                body.markPoseDirty();
                resolvePins(body, -1);
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) { anyCommit = true; bodyCommit(act); }
        }
    }
}
