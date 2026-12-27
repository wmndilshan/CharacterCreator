// Phase 20 Pose Editor (Character-Creator-style body map). Included by CharacterCreatorUI.cpp before body_creator_ui.inl.
//   * the live skeleton with handles (BodySystem::moveHandle) and the 24 SMPL joints: click to select, drag to pose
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
    bool pinned[4] = {false, false, true, true};   // feet planted
    glm::vec3 pinTarget[4];
    bool hasClip = false;
    BodyPoseEuler clip;
    float ikMoveCm[3] = {0, 0, 0};
    glm::vec3 ikStart{0.0f};
    int ikStartJoint = -1;
    int view = 0;              // picker: 0 front, 1 side
    int grab = -1, fk = -1;    // handle / joint being pulled
    bool turned = false;
    ImVec2 last{0, 0};
    float scale = 200.0f;
    glm::vec3 mid{0.0f};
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
        static const ui20::Seg kModes[2] = {{nullptr, "IK Mode", "IK Mode", "Pull hands, feet, hips, chest and head"},
                                            {nullptr, "FK Mode", "FK Mode", "Rotate the selected joint"}};
        int m = ui.poseIK ? 0 : 1;
        if (ui20::segmented("##posemode", &m, kModes, 2, ui20::kDense, std::floor((ImGui::GetContentRegionAvail().x - 1.0f) / 2.0f))) ui.poseIK = (m == 0);
    }
    // the picker: the character's own skeleton in its present pose, from the front or the side. Handles are pulled with the
    // mouse: hands and feet reach, hips move the body over pinned feet, chest leans, head turns. In FK mode a joint is turned.
    {
        static const ui20::Seg kViews[2] = {{nullptr, "Front", "Front view", "Pull sideways and up"}, {nullptr, "Side", "Side view", "Pull forwards and up"}};
        ui20::segmented("##poseview", &S.view, kViews, 2, ui20::kDense, std::floor((ImGui::GetContentRegionAvail().x - 1.0f) / 2.0f));
    }
    const float W = ImGui::GetContentRegionAvail().x, H = std::min(W * 1.22f, 390.0f);
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(o, ImVec2(o.x + W, o.y + H), IM_COL32(12, 13, 15, 255), 4.0f);
    ImGui::InvisibleButton("##bodymap", ImVec2(W, H));
    uiProbeNote("Pose body map");
    const bool mapHover = ImGui::IsItemHovered(), mapActive = ImGui::IsItemActive();
    std::array<glm::vec3, 24> J;
    for (int j = 0; j < 24; ++j) J[size_t(j)] = body.jointWorld(j);
    // frame: the whole figure with room to pull, steady while a handle is held
    if (!ImGui::IsAnyItemActive()) for (int c = 0; c < 4; ++c) if (S.pinned[c]) S.pinTarget[c] = J[size_t(kEffector[c])];   // where the pinned limbs stand before the next edit
    const float tall = std::max(1.2f, body.bodyHeightM() * 1.22f);
    if (!mapActive) { S.scale = H / tall; S.mid = glm::vec3(J[0].x, body.floorY() + 0.5f * tall - 0.05f, J[0].z); }
    const float scl = S.scale;
    auto toMap = [&](const glm::vec3& p) { return ImVec2(o.x + 0.5f * W + (S.view ? (p.z - S.mid.z) : (p.x - S.mid.x)) * scl, o.y + 0.5f * H - (p.y - S.mid.y) * scl); };
    auto toWorld = [&](float dx, float dy) { const float a = dx / scl; return S.view ? glm::vec3(0.0f, -dy / scl, a) : glm::vec3(a, -dy / scl, 0.0f); };
    d->PushClipRect(o, ImVec2(o.x + W, o.y + H), true);
    const float fy = toMap(glm::vec3(S.mid.x, body.floorY(), S.mid.z)).y;
    d->AddLine(ImVec2(o.x, fy), ImVec2(o.x + W, fy), IM_COL32(90, 96, 106, 160), 1.0f);
    std::array<ImVec2, 24> q;
    for (int j = 0; j < 24; ++j) q[size_t(j)] = toMap(J[size_t(j)]);
    {   // figure: limbs as tapered capsules, far ones first
        static const float kR[24] = {0.115f, 0.078f, 0.078f, 0.115f, 0.055f, 0.055f, 0.115f, 0.038f, 0.038f, 0.120f, 0.030f, 0.030f, 0.052f, 0.075f, 0.075f, 0.085f, 0.052f, 0.052f, 0.040f, 0.040f, 0.028f, 0.028f, 0.026f, 0.026f};
        std::array<int, 23> ord;
        for (int j = 1; j < 24; ++j) ord[size_t(j - 1)] = j;
        auto depth = [&](int j) { return S.view ? -std::abs(J[size_t(j)].x) * 0.0f + J[size_t(j)].x : J[size_t(j)].z; };
        std::sort(ord.begin(), ord.end(), [&](int a, int b) { return depth(a) < depth(b); });
        for (int j : ord) {
            const int p = kParent[j];
            const ImVec2 a = q[size_t(p)], b = q[size_t(j)];
            const float ra = kR[p] * scl * (j == 1 || j == 2 || j == 13 || j == 14 ? 0.8f : 1.0f), rb = kR[j] * scl, len = std::hypot(b.x - a.x, b.y - a.y);
            const int sh = std::clamp(int(120 + 130 * (depth(j) - (S.view ? J[0].x : J[0].z))), 84, 164);
            const ImU32 c = IM_COL32(sh, sh + 3, sh + 9, 255);
            if (len > 0.5f) {
                const ImVec2 n(-(b.y - a.y) / len, (b.x - a.x) / len);
                d->AddQuadFilled(ImVec2(a.x + n.x * ra, a.y + n.y * ra), ImVec2(b.x + n.x * rb, b.y + n.y * rb), ImVec2(b.x - n.x * rb, b.y - n.y * rb), ImVec2(a.x - n.x * ra, a.y - n.y * ra), c);
            }
            d->AddCircleFilled(a, ra, c, 20); d->AddCircleFilled(b, rb, c, 20);
        }
        const glm::vec3 up = body.jointWorldRot(15) * glm::vec3(0, 1, 0), fw = body.jointWorldRot(15) * glm::vec3(0, 0, 1);
        const ImVec2 hc = toMap(J[15] + up * 0.07f + fw * 0.02f), nose = toMap(J[15] + up * 0.045f + fw * 0.13f);
        d->AddEllipseFilled(hc, ImVec2(0.080f * scl, 0.112f * scl), IM_COL32(150, 153, 160, 255), S.view ? -std::atan2(up.z, up.y) * -1.0f : std::atan2(up.x, up.y));
        d->AddCircleFilled(nose, 2.4f, IM_COL32(60, 64, 72, 255));
        for (int j = 1; j < 24; ++j) d->AddLine(q[size_t(kParent[j])], q[size_t(j)], IM_COL32(28, 31, 36, 190), 1.6f);
    }
    // what is under the pointer: handles first, then joints
    const ImVec2 mp = ImGui::GetIO().MousePos;
    auto handlePos = [&](int h) { return h == BodySystem::kHead ? toMap(J[15] + body.jointWorldRot(15) * glm::vec3(0, 0.07f, 0.02f)) : q[size_t(BodySystem::handleJoint(h))]; };
    int hovH = -1, hovJ = -1;
    if (mapHover && (!mapActive || ImGui::IsItemActivated())) {   // the press itself already counts as active
        float best = 13.0f;
        if (ui.poseIK) for (int h = 0; h < BodySystem::kHandleCount; ++h) { const ImVec2 c = handlePos(h); const float r = std::hypot(mp.x - c.x, mp.y - c.y); if (r < best) { best = r; hovH = h; } }
        best = 9.0f;
        for (int j = 0; j < 24; ++j) { const float r = std::hypot(mp.x - q[size_t(j)].x, mp.y - q[size_t(j)].y); if (r < best) { best = r; hovJ = j; } }
    }
    if (ImGui::IsItemActivated()) {
        S.grab = hovH; S.turned = false;
        const int j = hovH >= 0 ? BodySystem::handleJoint(hovH) : hovJ;
        S.fk = hovH < 0 ? hovJ : -1;
        if (j >= 0) { ui.selJoint = j; S.ikStartJoint = -1; ui.showSkeleton = true; }
        S.last = mp;
    }
    unsigned pins = 0;
    for (int c = 0; c < 4; ++c) if (S.pinned[c]) pins |= 1u << c;
    if (mapActive && (S.grab >= 0 || S.fk >= 0) && (mp.x != S.last.x || mp.y != S.last.y) && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
        const ImVec2 dm(mp.x - S.last.x, mp.y - S.last.y);
        if (S.grab >= 0) {
            // limbs follow the pointer itself (a hand out of reach catches up when the pointer comes back), the rest its motion
            const ImVec2 at = handlePos(S.grab);
            const bool limb = S.grab <= BodySystem::kFootR;
            body.moveHandle(S.grab, limb ? toWorld(mp.x - at.x, mp.y - at.y) : toWorld(dm.x, dm.y), pins);
        } else {
            if (body.motion.active() && !body.layerPoseOnMotion) { body.motion.setClip(-1); body.motion.playing = false; }
            glm::vec3& e = body.pose.e[S.fk];
            if (S.view) e.x += (std::abs(dm.y) > std::abs(dm.x) ? dm.y : -dm.x) * 0.5f;
            else if (ImGui::GetIO().KeyShift) e.y += dm.x * 0.5f;
            else e.z += (std::abs(dm.x) > std::abs(dm.y) ? -dm.x : (J[size_t(S.fk)].x >= J[0].x ? -dm.y : dm.y)) * 0.5f;
            e = glm::clamp(e, jointLimitMinDeg(S.fk), jointLimitMaxDeg(S.fk));
            body.markPoseDirty();
        }
        S.last = mp; S.turned = true;
    }
    if (ImGui::IsItemDeactivated()) { if (S.turned) { anyCommit = true; bodyCommit(act); } S.grab = S.fk = -1; S.turned = false; }
    for (int j = 0; j < 24; ++j) {
        const ImVec2 c = q[size_t(j)];
        const bool sel = ui.selJoint == j;
        if (!ui.poseIK || sel || j == hovJ) {
            d->AddRectFilled(ImVec2(c.x - 4, c.y - 4), ImVec2(c.x + 4, c.y + 4), sel ? IM_COL32(120, 226, 96, 255) : j == hovJ && hovH < 0 ? IM_COL32(96, 186, 250, 255) : IM_COL32(225, 229, 236, 220), 1.5f);
            d->AddRect(ImVec2(c.x - 4, c.y - 4), ImVec2(c.x + 4, c.y + 4), IM_COL32(16, 18, 22, 255), 1.5f);
        }
        uiProbeRect(std::string("posejoint:") + smplJointName(j), c.x - 4, c.y - 4, c.x + 4, c.y + 4);
    }
    static const char* const kHandleLabel[BodySystem::kHandleCount] = {"Left hand", "Right hand", "Left foot", "Right foot", "Hips", "Chest", "Head"};
    if (ui.poseIK) for (int h = 0; h < BodySystem::kHandleCount; ++h) {
        const ImVec2 c = handlePos(h);
        const bool hot = h == S.grab || (S.grab < 0 && h == hovH);
        const ImU32 col = h == S.grab ? IM_COL32(120, 226, 96, 255) : hot ? IM_COL32(96, 186, 250, 255) : IM_COL32(255, 178, 82, 255);
        const float r = hot ? 9.0f : 7.5f;
        if (h == BodySystem::kHips) { d->AddRect(ImVec2(c.x - 15, c.y - 8), ImVec2(c.x + 15, c.y + 8), col, 4.0f, 0, 2.4f); }
        else {
            d->AddCircle(c, r, IM_COL32(16, 18, 22, 255), 22, 4.2f); d->AddCircle(c, r, col, 22, 2.2f);
            d->AddLine(ImVec2(c.x - r - 3, c.y), ImVec2(c.x - r + 2, c.y), col, 2.0f); d->AddLine(ImVec2(c.x + r - 2, c.y), ImVec2(c.x + r + 3, c.y), col, 2.0f);
            d->AddLine(ImVec2(c.x, c.y - r - 3), ImVec2(c.x, c.y - r + 2), col, 2.0f); d->AddLine(ImVec2(c.x, c.y + r - 2), ImVec2(c.x, c.y + r + 3), col, 2.0f);
        }
        if (h < 4 && S.pinned[h]) d->AddText(ImVec2(c.x + 11, c.y - 9), kU32Warn, fbicon::kLock);
        uiProbeRect(std::string("handle:") + BodySystem::handleName(h), c.x - 6, c.y - 6, c.x + 6, c.y + 6);
    }
    if (!S.view && ctx.fontSmall) { ScopedFont sm(ctx.fontSmall); d->AddText(ImVec2(o.x + 7, o.y + 5), kU32TextDisabled, "R"); d->AddText(ImVec2(o.x + W - 15, o.y + 5), kU32TextDisabled, "L"); }
    d->PopClipRect();
    if (hovH >= 0 || hovJ >= 0) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (hovH >= 0) ImGui::SetTooltip("%s\n%s", kHandleLabel[hovH], hovH < 4 ? "Drag: the limb reaches for the pointer" : hovH == BodySystem::kHips ? "Drag: the body moves, pinned hands and feet stay" : hovH == BodySystem::kChest ? "Drag: leans the back" : "Drag: turns and nods the head");
    else if (hovJ >= 0) ImGui::SetTooltip("%s\nDrag to turn%s", smplJointName(hovJ), S.view ? "" : ", Shift twists");
    ImGui::SetCursorScreenPos(ImVec2(o.x, o.y + H + 4.0f));
    {   // pins and recording
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 2.0f));
        const float pw = std::floor((ImGui::GetContentRegionAvail().x - 6.0f) / 4.0f);
        static const char* kShort[4] = {"L hand", "R hand", "L foot", "R foot"};
        for (int c = 0; c < 4; ++c) {
            if (c) ImGui::SameLine();
            char lbl[64];
            std::snprintf(lbl, sizeof(lbl), "%s##Pin %s", kShort[c], smplJointName(kEffector[c]));
            if (ui20::iconLabelButton(S.pinned[c] ? fbicon::kLock : fbicon::kLockOpen, lbl, nullptr, "Pin: keep this hand or foot in place while the hips and chest move",
                                      S.pinned[c], ImVec2(pw, 0.0f))) {
                S.pinned[c] = !S.pinned[c];
                if (S.pinned[c]) S.pinTarget[c] = body.jointWorld(kEffector[c]);
            }
        }
        const float rw = std::floor((ImGui::GetContentRegionAvail().x - 2.0f) / 2.0f);
        if (ui20::iconLabelButton(fbicon::kKeyRound, "Key pose##poseKey", nullptr, "Key the changed joints at the playhead", false, ImVec2(rw, 0.0f)) && ctx.timeline) {
            const int n = ctx.timeline->keyChannels(buildCharacterChannels(nullptr, &body), true);
            char msg[80];
            std::snprintf(msg, sizeof msg, n ? "%d body channels keyed at frame %d" : "The pose has not changed since the last key", n, int(std::lround(ctx.timeline->time * ctx.timeline->fps)));
            setStudioToast(ui, msg);
            anyCommit = true;
        }
        ImGui::SameLine();
        if (ui20::iconLabelButton(fbicon::kCircle, "Record##poseRec", nullptr, "Every change is keyed at the playhead: move the playhead, change the pose, go on", ui.autoKey, ImVec2(rw, 0.0f))) ui.autoKey = !ui.autoKey;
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
        if (ui20::iconButton(fbicon::kPersonStanding, "Untangle limbs", nullptr, "Hands and feet stay, elbows and knees leave the body and take a natural direction", false, ui20::kTool)) {
            body.untangleLimbs(); anyCommit = true; bodyCommit(act);
        }
        ImGui::SameLine();
        if (ui20::iconButton(fbicon::kLayers, "Limbs keep off the body", nullptr, "While you pull a hand or a foot it cannot go into the body", body.ikAvoidBody, ui20::kTool)) body.ikAvoidBody = !body.ikAvoidBody;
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
