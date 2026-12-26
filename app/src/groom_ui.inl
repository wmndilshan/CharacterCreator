// Manual (XGen-style) groom workflow: Groom panel (Hair tab) + viewport guide tools. Included by CharacterCreatorUI.cpp
// after mesh_editor_ui.inl (uses mesh20::mouseRay / unprojectAt).
//
//   panel     Collection / Description, tool bar (select & move CVs, add guides, sculpt, paint density mask, paint
//             regions), tabs Primitives / Modifiers / Shading / Utilities with ramp editors
//   viewport  guides drawn over the head (active description orange, others muted, selection white), CV drag with the
//             live GPU preview (FBHairStudio::previewManualGuides: driver guides re-derived, every render strand re-skinned
//             in the vertex shader), regeneration on release
// Discrete actions (buttons) call the same typed commands as the AI agent (GroomOps.cpp, op "groom.*").

namespace groom20 {

enum Tool : int { kSelect = 0, kAdd = 1, kSculpt = 2, kPaintMask = 3, kPaintRegion = 4, kPin = 5, kTint = 6 };

struct State {
    int tool = kSelect;
    int brush = 0;                 // fbh::GuideBrush
    float brushRadiusCm = 2.5f;
    float brushStrength = 0.5f;
    bool symmetry = true;
    int paintMode = 1;             // 0 paint (value), 1 erase, 2 smooth
    float paintValue = 1.0f;
    int regionId = 1;
    float tint[3] = {0.62f, 0.18f, 0.16f};
    float tintAmount = 1.0f;
    bool unpin = false, untint = false;
    glm::vec3 grab{0.0f};          // where a brush that works in space took hold
    glm::vec3 stroke{0.0f, 0.0f, 1.0f};
    float addLengthCm = 15.0f;
    int addFlow = 0;
    int addCv = 10;
    int selGuide = -1, selCv = -1;
    int hoverGuide = -1, hoverCv = -1;
    bool dragging = false;
    float dragNdcZ = 0.0f;
    glm::vec3 lastPoint{0.0f};
    bool surfHit = false;
    glm::vec3 hitP{0.0f}, hitN{0.0f};
    bool previewLive = false;      // last drag frame was carried by the GPU preview
    bool showGuides = true;
    int selMod = 0;
    int tab = 0;
    bool startFromStyle = true;
    int startPreset = 0;           // 0 = the hairstyle on the head now, i > 0 = builtin preset i-1
    char saveName[64] = "my_groom";
    std::string msg;
    bool msgErr = false;
};
static State& st() { static State s; return s; }

static const char* kFlowNames[] = {"down", "back", "forward", "left", "right", "radial", "out"};

static fb::GroomOpContext opContext(CharacterCreatorContext& ctx) {
    fb::GroomOpContext c;
    c.studio = ctx.studio;
    c.groomDir = (cc::platform::projectRoot() / "cache" / "grooms").string();
    c.landmark = [&ctx](int i, glm::vec3& out) {
        if (!ctx.meshEditor || !ctx.meshEditor->hasLandmarks() || !ctx.meshData || ctx.meshData->currentPositions.size() != ctx.meshEditor->vertexCount()) return false;
        out = ctx.meshEditor->landmark(ctx.meshData->currentPositions, i);
        return true;
    };
    return c;
}

// run a typed groom command from the panel; the outcome goes to the status line
static bool run(CharacterCreatorContext& ctx, const std::string& op, const nlohmann::json& args = nlohmann::json::object()) {
    fb::GroomOpContext c = opContext(ctx);
    const fb::GroomOpResult r = fb::groomApply(c, op, args);
    State& S = st();
    S.msgErr = !r.ok;
    S.msg = r.ok ? op.substr(6) + " ok" : r.code + ": " + r.message;
    return r.ok;
}

static ImVec2 toScreen(const glm::mat4& mvp, const ViewportMetrics& vm, int fbH, const glm::vec3& p, float* depth = nullptr) {
    const glm::vec4 c = mvp * glm::vec4(p, 1.0f);
    const float top = float(fbH) - float(vm.vy) - float(vm.vh);
    if (depth) *depth = c.w;
    if (c.w <= 1e-6f) return ImVec2(-1e5f, -1e5f);
    return ImVec2(float(vm.vx) + (c.x / c.w * 0.5f + 0.5f) * float(vm.vw), top + (0.5f - c.y / c.w * 0.5f) * float(vm.vh));
}

// ramp editor: drag keys, double-click adds, right-click removes (keeps >= 2). `released` = an edit just finished.
static bool rampEdit(const char* id, fbh::Ramp& r, float w, float h, bool& released, float vmax = 1.0f) {
    released = false;
    ImGui::PushID(id);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##ramp", ImVec2(w, h), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    uiProbeNote(id);
    const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), IM_COL32(52, 56, 64, 255), 3.0f);
    dl->AddRect(p0, ImVec2(p0.x + w, p0.y + h), IM_COL32(90, 96, 108, 255), 3.0f);
    for (int i = 1; i < 4; ++i) dl->AddLine(ImVec2(p0.x + w * float(i) / 4.0f, p0.y), ImVec2(p0.x + w * float(i) / 4.0f, p0.y + h), IM_COL32(70, 75, 85, 255));
    auto scr = [&](float pos, float val) { return ImVec2(p0.x + pos * w, p0.y + h - glm::clamp(val / vmax, 0.0f, 1.0f) * (h - 6.0f) - 3.0f); };
    auto inv = [&](ImVec2 m, float& pos, float& val) {
        pos = glm::clamp((m.x - p0.x) / w, 0.0f, 1.0f);
        val = glm::clamp((p0.y + h - 3.0f - m.y) / (h - 6.0f), 0.0f, 1.0f) * vmax;
    };
    ImVec2 pts[64];
    for (int i = 0; i < 64; ++i) { const float t = float(i) / 63.0f; pts[i] = scr(t, r.eval(t)); }
    dl->AddPolyline(pts, 64, IM_COL32(220, 220, 220, 255), 0, 1.6f);
    ImGuiStorage* stg = ImGui::GetStateStorage();
    const ImGuiID kDrag = ImGui::GetID("##drag");
    int drag = stg->GetInt(kDrag, -1);
    bool changed = false;
    const ImVec2 m = ImGui::GetIO().MousePos;
    int near = -1;
    for (size_t i = 0; i < r.keys.size(); ++i) {
        const ImVec2 k = scr(r.keys[i].pos, r.keys[i].value);
        if (std::abs(k.x - m.x) < 7.0f && std::abs(k.y - m.y) < 7.0f) near = int(i);
    }
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && near < 0) {
        fbh::RampKey k;
        inv(m, k.pos, k.value);
        r.keys.push_back(k);
        r.sortKeys();
        changed = true;
        released = true;
    } else if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        drag = near;
    } else if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && near >= 0 && r.keys.size() > 2) {
        r.keys.erase(r.keys.begin() + near);
        changed = true;
        released = true;
    }
    if (active && drag >= 0 && drag < int(r.keys.size()) && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
        float pos, val;
        inv(m, pos, val);
        const float lo = drag > 0 ? r.keys[size_t(drag - 1)].pos : 0.0f;
        const float hi = drag + 1 < int(r.keys.size()) ? r.keys[size_t(drag + 1)].pos : 1.0f;
        r.keys[size_t(drag)].pos = glm::clamp(pos, lo, hi);
        r.keys[size_t(drag)].value = val;
        changed = true;
    }
    if (ImGui::IsItemDeactivated() && drag >= 0) { released = true; drag = -1; }
    stg->SetInt(kDrag, drag);
    for (size_t i = 0; i < r.keys.size(); ++i) {
        const ImVec2 k = scr(r.keys[i].pos, r.keys[i].value);
        dl->AddCircleFilled(k, 4.5f, int(i) == drag || int(i) == near ? kU32Accent : IM_COL32(235, 235, 235, 255));
    }
    ImGui::PopID();
    if (hovered && near >= 0) ImGui::SetTooltip("pos %.2f  value %.2f\nright-click removes", r.keys[size_t(near)].pos, r.keys[size_t(near)].value);
    else if (hovered) ImGui::SetTooltip("drag keys, double-click to add one");
    return changed;
}

// slider bound to a doc field; regenerates when the edit is committed
static void field(CharacterCreatorContext& ctx, const char* label, float* v, float lo, float hi, const char* fmt, bool& regen, bool log = false) {
    ImGui::SetNextItemWidth(-1.0f);
    char id[96];
    std::snprintf(id, sizeof(id), "##%s", label);
    ImGui::TextColored(kColTextMuted, "%s", label);
    ImGui::SliderFloat(id, v, lo, hi, fmt, log ? ImGuiSliderFlags_Logarithmic : 0);
    uiProbeNote(label);
    if (ImGui::IsItemDeactivatedAfterEdit()) regen = true;
    (void)ctx;
}

// slider with an XGen-style expression toggle: on, the attribute is a per-strand expression (starts as
// rand(lo, hi) around the slider value, like typing rand(0.05, 0.09) into an XGen field). A lone rand keeps a range
// slider; any expression can be typed (docs/architecture/groom_expression_language.md). Invalid text is refused with
// its position and the previous expression stays.
static void exprField(CharacterCreatorContext& ctx, const char* label, const char* key, float* v, fbh::RandExprs& ex, float lo, float hi,
                      const char* fmt, bool& regen, bool log = false) {
    static std::map<std::string, std::string> sBuf, sErr;   // per field (label): text being edited, last compile error
    bool on = ex.has(key);
    ImGui::TextColored(kColTextMuted, "%s", label);
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - 58.0f));
    char cid[112];
    std::snprintf(cid, sizeof(cid), "expr##%s", label);
    if (ImGui::Checkbox(cid, &on)) {
        if (on) ex.setRange(key, glm::vec2(std::max(lo, *v * 0.75f), std::min(hi, *v * 1.25f)));
        else ex.r.erase(key);
        sBuf.erase(label);
        sErr.erase(label);
        regen = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Per-strand expression, e.g. rand(lo, hi), value * rand(0.8, 1.2), lerp(0.6, 1, root_v)");
    uiProbeNote(std::string(label) + " expr");
    char id[96];
    std::snprintf(id, sizeof(id), "##%s", label);
    ImGui::SetNextItemWidth(-1.0f);
    glm::vec2 r;
    bool slider = true;
    if (on && ex.range(key, r)) {
        char flo[32], fhi[32];
        std::snprintf(flo, sizeof(flo), "lo %s", fmt);
        std::snprintf(fhi, sizeof(fhi), "hi %s", fmt);
        if (ImGui::DragFloatRange2(id, &r.x, &r.y, (hi - lo) * 0.002f, lo, hi, flo, fhi, ImGuiSliderFlags_AlwaysClamp)) {
            ex.setRange(key, r);
            sBuf.erase(label);
        }
        *v = 0.5f * (r.x + r.y);
    } else if (!on) {
        ImGui::SliderFloat(id, v, lo, hi, fmt, log ? ImGuiSliderFlags_Logarithmic : 0);
    } else {
        slider = false;   // a general expression: only its text below
    }
    if (slider) {
        uiProbeNote(label);
        if (ImGui::IsItemDeactivatedAfterEdit()) regen = true;
    }
    if (on) {   // the expression text (any expression; Enter or leaving the field applies it)
        auto bit = sBuf.find(label);
        if (bit == sBuf.end()) bit = sBuf.emplace(label, ex.text(key)).first;
        char buf[fbh::Expr::kMaxText + 1];
        std::snprintf(buf, sizeof(buf), "%s", bit->second.c_str());
        char tid[112];
        std::snprintf(tid, sizeof(tid), "##exprtext_%s", label);
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::InputText(tid, buf, sizeof(buf))) bit->second = buf;
        uiProbeNote(std::string(label) + " expression");
        if (ImGui::IsItemDeactivatedAfterEdit() && bit->second != ex.text(key)) {
            fbh::ExprError err;
            if (ex.set(key, bit->second, err)) {
                sErr.erase(label);
                if (ex.range(key, r)) *v = 0.5f * (r.x + r.y);
                regen = true;
            } else {
                char m[256];
                std::snprintf(m, sizeof(m), "%s (at %d) - not applied", err.message.c_str(), err.pos);
                sErr[label] = m;
            }
        }
        const auto eit = sErr.find(label);
        if (eit != sErr.end()) ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.40f, 1.0f), "%s", eit->second.c_str());
    }
    (void)ctx;
}

}  // namespace groom20

// ---------------------------------------------------------------------------------------------------- viewport
static void drawGroomViewport(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    using namespace groom20;
    if (ui.rightTab != 4 || ui.meshEdit || !ctx.studio || !ctx.studio->manualMode() || !ctx.camera) return;
    FBHairStudio& studio = *ctx.studio;
    const fbh::GroomSurface* Sp = studio.groomSurface();
    if (!Sp) return;
    const fbh::GroomSurface& S = *Sp;
    auto& doc = studio.manualDoc;
    fbh::GroomDescription* D = doc.activeDesc();
    State& G = st();
    ImGuiIO& io = ImGui::GetIO();
    const float aspect = float(vm.vw) / float(std::max(1, vm.vh));
    const glm::mat4 vp = ctx.camera->projectionMatrix(aspect) * ctx.camera->viewMatrix();
    const glm::mat4 mvp = vp * ctx.headModel;
    const glm::vec3 camHead = glm::vec3(glm::inverse(ctx.headModel) * glm::vec4(ctx.camera->position(), 1.0f));
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const bool overUi = ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) || gGizmoHot;
    const bool orbit = io.KeyAlt;
    glm::vec3 ro, rd;
    const bool inVp = mesh20::mouseRay(ctx, vm, ro, rd);
    G.surfHit = inVp && !overUi && S.raycast(ro, rd, G.hitP, G.hitN);

    // ---- density mask / region display while painting (head vertices facing the camera)
    if (D && (G.tool == kPaintMask || G.tool == kPaintRegion)) {
        static const ImU32 kReg[6] = {IM_COL32(150, 150, 150, 200), IM_COL32(220, 60, 50, 220), IM_COL32(50, 90, 230, 220),
                                      IM_COL32(60, 190, 90, 220), IM_COL32(230, 190, 40, 220), IM_COL32(170, 70, 200, 220)};
        const bool regOk = D->region.size() == S.V.size();
        for (size_t i = 0; i < S.V.size(); i += 2) {
            if (glm::dot(S.N[i], camHead - S.V[i]) <= 0.0f) continue;
            const ImVec2 q = toScreen(mvp, vm, ctx.fbHeight, S.V[i]);
            ImU32 col;
            if (G.tool == kPaintMask) {
                const int v = int(255.0f * fbh::maskAt(S, *D, i));
                col = IM_COL32(v, v, v, 150);
            } else col = kReg[(regOk ? D->region[i] : 0) % 6];
            dl->AddRectFilled(ImVec2(q.x - 1.0f, q.y - 1.0f), ImVec2(q.x + 1.0f, q.y + 1.0f), col);
        }
    }

    // ---- guides of the active description
    G.hoverGuide = G.hoverCv = -1;
    float hoverD = 9.0f;
    const ImVec2 mouse = io.MousePos;
    for (size_t di = 0; di < doc.descs.size(); ++di) {
        const auto& d = doc.descs[di];
        const bool act = int(di) == doc.active;
        // like XGen: only the active description's guides are drawn (the others are just strands)
        if (!d.visible || !act || !G.showGuides) continue;
        for (size_t gi = 0; gi < d.guides.size(); ++gi) {
            const auto& g = d.guides[gi];
            if (g.cv.size() < 2) continue;
            const bool back = glm::dot(g.n, camHead - g.cv[0]) < 0.0f;
            const bool sel = act && int(gi) == G.selGuide;
            const ImU32 col = sel ? IM_COL32(255, 255, 255, 255)
                                  : g.pinned ? (back ? IM_COL32(90, 200, 250, 90) : IM_COL32(90, 200, 250, 255))
                                  : act ? (back ? IM_COL32(245, 170, 40, 90) : IM_COL32(245, 170, 40, 255))
                                        : (back ? IM_COL32(120, 160, 200, 60) : IM_COL32(120, 160, 200, 170));
            ImVec2 pts[64];
            const int n = std::min<int>(64, int(g.cv.size()));
            for (int k = 0; k < n; ++k) pts[k] = toScreen(mvp, vm, ctx.fbHeight, g.cv[size_t(k)]);
            dl->AddPolyline(pts, n, col, 0, sel ? 2.6f : 1.6f);
            if (act && G.tool == kSelect && !back) {
                for (int k = 0; k < n; ++k) {
                    const float dd = std::hypot(pts[k].x - mouse.x, pts[k].y - mouse.y);
                    if (dd < hoverD && !overUi && inVp) { hoverD = dd; G.hoverGuide = int(gi); G.hoverCv = k; }
                    if (sel || int(gi) == G.hoverGuide) dl->AddCircleFilled(pts[k], k == G.selCv && sel ? 4.5f : 3.0f, k == 0 ? IM_COL32(80, 200, 120, 255) : col);
                }
            }
        }
    }
    if (G.hoverGuide >= 0 && D && size_t(G.hoverGuide) < D->guides.size()) {
        const ImVec2 q = toScreen(mvp, vm, ctx.fbHeight, D->guides[size_t(G.hoverGuide)].cv[size_t(G.hoverCv)]);
        dl->AddCircle(q, 7.0f, kU32Accent, 16, 2.0f);
    }
    if (!D || overUi || orbit) {
        if (G.dragging && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) { G.dragging = false; studio.requestRegenerate(); }
        return;
    }
    // a brush that works in space takes hold of the hair under the pointer, also where it hangs free of the head
    const bool space = G.tool == kSculpt && fbh::guideBrushInSpace(fbh::GuideBrush(G.brush));
    glm::vec3 hold = G.hitP;
    bool canHold = G.surfHit;
    if (space && !G.dragging && inVp) {
        canHold = fbh::guidePointNearRay(*D, ro, rd, G.brushRadiusCm * 0.01f, hold);
        if (canHold) ImGui::GetForegroundDrawList()->AddCircle(toScreen(mvp, vm, ctx.fbHeight, hold), 6.0f, kU32Accent, 16, 2.0f);
    }
    const bool wantMouse = (space && canHold) || (G.tool == kSelect && (G.hoverGuide >= 0 || G.dragging)) || (G.tool != kSelect && (G.surfHit || G.dragging));
    if (wantMouse) ImGui::SetNextFrameWantCaptureMouse(true);

    auto brushRing = [&](float radiusCm, ImU32 col) {
        if (!G.surfHit) return;
        const glm::vec3 n = glm::normalize(G.hitN);
        const glm::vec3 t = glm::normalize(std::abs(n.y) < 0.9f ? glm::cross(n, glm::vec3(0, 1, 0)) : glm::cross(n, glm::vec3(1, 0, 0)));
        const glm::vec3 b = glm::cross(n, t);
        ImVec2 pts[48];
        for (int i = 0; i < 48; ++i) {
            const float a = float(i) / 48.0f * 6.2831853f;
            pts[i] = toScreen(mvp, vm, ctx.fbHeight, G.hitP + (t * std::cos(a) + b * std::sin(a)) * radiusCm * 0.01f);
        }
        ImGui::GetForegroundDrawList()->AddPolyline(pts, 48, col, ImDrawFlags_Closed, 1.6f);
    };

    switch (G.tool) {
        case kSelect: {
            if (!G.dragging && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                if (G.hoverGuide >= 0) {
                    G.selGuide = G.hoverGuide;
                    G.selCv = G.hoverCv;
                    G.dragging = true;
                    const glm::vec4 c = mvp * glm::vec4(D->guides[size_t(G.selGuide)].cv[size_t(G.selCv)], 1.0f);
                    G.dragNdcZ = c.z / c.w;
                } else {
                    G.selGuide = G.selCv = -1;
                }
            } else if (G.dragging && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                if (G.selGuide >= 0 && size_t(G.selGuide) < D->guides.size() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1.0f)) {
                    const glm::vec3 p = mesh20::unprojectAt(ctx, vm, G.dragNdcZ);
                    fbh::moveGuideCV(S, D->guides[size_t(G.selGuide)], G.selCv, p);
                    G.previewLive = studio.previewManualGuides();   // GPU re-skins every strand from the edited guides
                }
            } else if (G.dragging) {
                G.dragging = false;
                studio.requestRegenerate();
            }
            if (G.selGuide >= 0 && !io.WantTextInput && (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false))) {
                run(ctx, "groom.guide.delete", {{"ids", {G.selGuide}}});
                G.selGuide = G.selCv = -1;
            }
        } break;
        case kAdd: {
            brushRing(0.4f, kU32Accent);
            if (G.surfHit && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                nlohmann::json a = {{"point", {G.hitP.x, G.hitP.y, G.hitP.z}}, {"length_cm", G.addLengthCm}, {"cv_count", G.addCv}};
                if (D->kind == fbh::DescKind::Scalp || D->kind == fbh::DescKind::Custom) a["flow"] = kFlowNames[G.addFlow];
                if (run(ctx, "groom.guide.add", a)) { G.selGuide = int(D->guides.size()) - 1; G.selCv = int(D->guides.back().cv.size()) - 1; }
            }
        } break;
        case kSculpt: {
            brushRing(G.brushRadiusCm, kU32Accent);
            if (canHold && !G.dragging && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                G.dragging = true;
                G.grab = hold;
                const glm::vec4 c = mvp * glm::vec4(hold, 1.0f);
                G.dragNdcZ = c.z / c.w;
                G.lastPoint = mesh20::unprojectAt(ctx, vm, G.dragNdcZ);
            } else if (G.dragging && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                const glm::vec3 p = mesh20::unprojectAt(ctx, vm, G.dragNdcZ);
                const glm::vec3 delta = p - G.lastPoint;
                const auto brush = fbh::GuideBrush(G.brush);
                const bool moved = glm::length(delta) > 1e-5f;
                if (moved) G.stroke = glm::normalize(delta);
                if (space) {
                    if (moved || brush != fbh::GuideBrush::Grab) {
                        const float k = brush == fbh::GuideBrush::Grab ? std::max(0.3f, G.brushStrength) : std::min(1.0f, G.brushStrength * std::min(0.05f, io.DeltaTime) * 10.0f);
                        fbh::sculptGuides(S, *D, G.grab, G.brushRadiusCm * 0.01f, brush, delta, k, G.symmetry, D->kind == fbh::DescKind::Scalp ? 0.0015f : 0.0003f);
                        G.grab += delta;
                        G.previewLive = studio.previewManualGuides();
                    }
                } else if (brush == fbh::GuideBrush::Part) {
                    if (G.surfHit && moved) {
                        fbh::sculptGuides(S, *D, G.hitP, G.brushRadiusCm * 0.01f, brush, G.stroke, G.brushStrength * std::min(1.0f, glm::length(delta) / 0.01f),
                                          G.symmetry, D->kind == fbh::DescKind::Scalp ? 0.0015f : 0.0003f);
                        G.previewLive = studio.previewManualGuides();
                    }
                } else if (G.surfHit && (moved || brush != fbh::GuideBrush::Comb)) {
                    const float k = brush == fbh::GuideBrush::Comb ? 1.0f : G.brushStrength * std::min(0.05f, io.DeltaTime) * 6.0f;
                    fbh::sculptGuides(S, *D, G.hitP, G.brushRadiusCm * 0.01f, brush, delta * 1.5f, brush == fbh::GuideBrush::Comb ? G.brushStrength : k,
                                      G.symmetry, D->kind == fbh::DescKind::Scalp ? 0.0015f : 0.0003f);
                    G.previewLive = studio.previewManualGuides();
                }
                G.lastPoint = p;
            } else if (G.dragging) {
                G.dragging = false;
                studio.requestRegenerate();
            }
            if (!io.WantTextInput) {
                if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) G.brushRadiusCm = std::max(0.3f, G.brushRadiusCm / 1.15f);
                if (ImGui::IsKeyPressed(ImGuiKey_RightBracket)) G.brushRadiusCm = std::min(20.0f, G.brushRadiusCm * 1.15f);
            }
        } break;
        case kPin: {
            brushRing(G.brushRadiusCm, IM_COL32(250, 200, 80, 255));
            if (G.surfHit && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                const float R = G.brushRadiusCm * 0.01f;
                const glm::vec3 m(2.0f * S.C.x - G.hitP.x, G.hitP.y, G.hitP.z);
                for (auto& g : D->guides)
                    if (!g.cv.empty() && (glm::length(g.cv[0] - G.hitP) < R || (G.symmetry && glm::length(g.cv[0] - m) < R))) g.pinned = !G.unpin;
            }
        } break;
        case kTint: {
            brushRing(G.brushRadiusCm, G.untint ? IM_COL32(240, 240, 240, 255) : ImGui::GetColorU32(ImVec4(G.tint[0], G.tint[1], G.tint[2], 1.0f)));
            if (G.surfHit && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                G.dragging = true;
                const glm::vec3 col(G.tint[0], G.tint[1], G.tint[2]);
                const float amt = G.untint ? 0.0f : G.tintAmount, k = std::min(1.0f, 0.3f + G.brushStrength);
                fbh::paintTint(S, *D, G.hitP, G.hitN, G.brushRadiusCm * 0.01f, col, amt, k);
                if (G.symmetry) fbh::paintTint(S, *D, glm::vec3(2.0f * S.C.x - G.hitP.x, G.hitP.y, G.hitP.z), glm::vec3(-G.hitN.x, G.hitN.y, G.hitN.z), G.brushRadiusCm * 0.01f, col, amt, k);
                doc.surfaceVerts = S.V.size();
            } else if (G.dragging && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                G.dragging = false;
                studio.requestRegenerate();
            }
        } break;
        case kPaintMask:
        case kPaintRegion: {
            brushRing(G.brushRadiusCm, G.tool == kPaintRegion ? IM_COL32(230, 80, 70, 255) : IM_COL32(240, 240, 240, 255));
            if (G.surfHit && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                G.dragging = true;
                if (G.tool == kPaintMask)
                    fbh::paintMask(S, *D, G.hitP, G.hitN, G.brushRadiusCm * 0.01f, G.paintValue,
                                   G.paintMode == 1 ? fbh::PaintMode::Erase : G.paintMode == 2 ? fbh::PaintMode::Smooth : fbh::PaintMode::Paint,
                                   std::min(1.0f, G.brushStrength * 0.5f));
                else
                    fbh::paintRegion(S, *D, G.hitP, G.hitN, G.brushRadiusCm * 0.01f, G.regionId);
                doc.surfaceVerts = S.V.size();
            } else if (G.dragging && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                G.dragging = false;
                studio.requestRegenerate();
            }
            if (!io.WantTextInput) {
                if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) G.brushRadiusCm = std::max(0.3f, G.brushRadiusCm / 1.15f);
                if (ImGui::IsKeyPressed(ImGuiKey_RightBracket)) G.brushRadiusCm = std::min(20.0f, G.brushRadiusCm * 1.15f);
            }
        } break;
        default: break;
    }
}

// ---------------------------------------------------------------------------------------------------- panel
// The page the Hair tab shows: 0 style builder, 1 guide groom (drawGroomPanel), 2 facial hair (drawFacialHair).
static int drawHairModeSwitch(CharacterCreatorContext& ctx) {
    using namespace groom20;
    static bool facial = false;
    if (!ctx.studio) return 2;
    FBHairStudio& s = *ctx.studio;
    facial = facial && ctx.beard;
    int mode = facial ? 2 : s.manualMode() ? 1 : 0;
    static const ui20::Seg kModes[3] = {{fbicon::kScissors, "Style", "Style builder", "Procedural hairstyle from a few shape controls"},
                                        {fbicon::kSpline, "Guides", "Guide groom", "Manual groom: place and sculpt guide curves, generate strands from them (XGen-style)"},
                                        {fbicon::kSmile, "Beard", "Facial hair", "Beards, moustaches and stubble: pick a style, shape it, brush it on the face, save it"}};
    if (ui20::segmented("##HairMode", &mode, kModes, ctx.beard ? 3 : 2, ui20::kDense)) {
        facial = mode == 2;
        if (mode == 1) {
            if (!s.manualMode()) {
                nlohmann::json a = {{"from", st().startFromStyle && (!s.groom().manual || st().startPreset > 0) ? "style" : "empty"}, {"reset", true}};
                const auto presets = fbh::builtinPresets();
                if (st().startFromStyle && st().startPreset > 0 && st().startPreset <= int(presets.size())) a["style"] = presets[size_t(st().startPreset - 1)].name;
                if (!run(ctx, "groom.begin", a) && a["from"] == "style") run(ctx, "groom.begin", {{"from", "empty"}, {"reset", true}});
            }
        } else if (mode == 0 && s.manualMode()) run(ctx, "groom.exit");
    }
    if (facial) { ImGui::Spacing(); return 2; }
    if (!s.manualMode()) {
        ImGui::Checkbox("start from this style", &st().startFromStyle);
        ui20::tip("Start from this style", nullptr, "A new guide groom starts from a hairstyle: its guides carry the cut and flow, its texture "
                  "(curl, clumps, frizz, volume, colour) becomes modifiers (off: empty groom)");
        if (st().startFromStyle) {
            static std::vector<std::string> labels;
            if (labels.empty()) {
                labels.push_back("Hairstyle on the head");
                for (const auto& p : fbh::builtinPresets()) labels.push_back(p.name);
            }
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##GroomStartPreset", labels[size_t(std::clamp(st().startPreset, 0, int(labels.size()) - 1))].c_str())) {
                for (size_t i = 0; i < labels.size(); ++i)
                    if (ImGui::Selectable(labels[i].c_str(), int(i) == st().startPreset)) st().startPreset = int(i);
                ImGui::EndCombo();
            }
            uiProbeNote("Groom start preset");
        }
    }
    ImGui::Spacing();
    return s.manualMode() ? 1 : 0;
}

static void drawGroomPanel(CharacterCreatorContext& ctx, bool& anyCommit) {
    using namespace groom20;
    FBHairStudio& s = *ctx.studio;
    auto& doc = s.manualDoc;
    State& G = st();
    const float avail = ImGui::GetContentRegionAvail().x;
    bool regen = false;

    // ---- Collection / Description (XGen header)
    {
        std::vector<std::string> colls;
        for (const auto& d : doc.descs) if (std::find(colls.begin(), colls.end(), d.collection) == colls.end()) colls.push_back(d.collection);
        fbh::GroomDescription* A = doc.activeDesc();
        ImGui::TextColored(kColTextMuted, "Collection");
        ImGui::SameLine(84.0f);
        ImGui::SetNextItemWidth(avail - 84.0f);
        if (ImGui::BeginCombo("##Collection", A ? A->collection.c_str() : "(none)")) {
            for (const auto& c : colls) {
                const bool sel = A && A->collection == c;
                if (ImGui::Selectable(c.c_str(), sel))
                    for (size_t i = 0; i < doc.descs.size(); ++i) if (doc.descs[i].collection == c) { doc.active = int(i); break; }
            }
            ImGui::EndCombo();
        }
        uiProbeNote("Collection");
        ImGui::TextColored(kColTextMuted, "Description");
        ImGui::SameLine(84.0f);
        ImGui::SetNextItemWidth(avail - 84.0f - 3.0f * (ui20::kDense + 4.0f));
        if (ImGui::BeginCombo("##Description", A ? A->name.c_str() : "(none)")) {
            for (size_t i = 0; i < doc.descs.size(); ++i) {
                if (A && doc.descs[i].collection != A->collection) continue;
                if (ImGui::Selectable(doc.descs[i].name.c_str(), int(i) == doc.active)) { doc.active = int(i); G.selGuide = G.selCv = -1; }
            }
            ImGui::EndCombo();
        }
        uiProbeNote("Description");
        ImGui::SameLine(0.0f, 4.0f);
        if (ui20::iconButton(fbicon::kPlus, "New description", nullptr, "Add a description: head hair, brows, lashes or custom", false, ui20::kDense))
            ImGui::OpenPopup("##NewDesc");
        if (ImGui::BeginPopup("##NewDesc")) {
            const char* kinds[] = {"scalp", "brows", "lashes", "custom"};
            const char* labels[] = {"Head hair (scalp)", "Eyebrows", "Eyelashes", "Custom (skin)"};
            for (int i = 0; i < 4; ++i)
                if (ImGui::MenuItem(labels[i])) { run(ctx, "groom.description.add", {{"kind", kinds[i]}, {"regenerate", false}}); G.selGuide = G.selCv = -1; }
            ImGui::EndPopup();
        }
        ImGui::SameLine(0.0f, 4.0f);
        if (A && ui20::iconButton(A->visible ? fbicon::kEye : fbicon::kEyeOff, "Toggle description visibility", nullptr, "Show or hide this description's strands", !A->visible, ui20::kDense)) {
            A->visible = !A->visible;
            regen = true;
        }
        ImGui::SameLine(0.0f, 4.0f);
        if (A && ui20::iconButton(fbicon::kTrash2, "Delete description", nullptr, "Remove this description and its guides", false, ui20::kDense))
            run(ctx, "groom.description.remove", {{"name", A->name}});
    }
    fbh::GroomDescription* D = doc.activeDesc();
    if (!D) {
        ImGui::TextColored(kColTextMuted, "No description: add one with +");
        return;
    }

    // ---- tool bar
    ImGui::Spacing();
    {
        static const ui20::Seg kTools[7] = {
            {fbicon::kMousePointer2, nullptr, "Select / move guide CVs", "Click a CV, drag to move it (the strands follow live on the GPU); Del deletes the guide"},
            {fbicon::kPlus, nullptr, "Add guides", "Click on the head to plant a guide"},
            {fbicon::kHand, nullptr, "Sculpt guides", "Comb, grab, part, puff, pinch, grow, cut and scissors; [ ] radius"},
            {fbicon::kPaintbrush, nullptr, "Paint density mask", "Paint where strands grow (white) and where not (black)"},
            {fbicon::kPalette, nullptr, "Paint regions", "Region map: strands only follow guides of their own region (clean partings)"},
            {fbicon::kPin, nullptr, "Pin guides", "Brushes leave pinned guides alone"},
            {fbicon::kDroplets, nullptr, "Tint", "Paint a dye: strands take the colour of the place they grow from"}};
        ui20::segmented("##GroomTool", &G.tool, kTools, 7, ui20::kTool);
        if (ui20::iconButton(fbicon::kRefreshCw, "Generate primitives", nullptr, "Regenerate the strands from the guides now", false, ui20::kTool)) run(ctx, "groom.generate");
        ImGui::SameLine(0.0f, 4.0f);
        if (ui20::iconButton(fbicon::kFlipHorizontal2, "Mirror guides", nullptr, "Mirror the guides on the subject's left onto the right", false, ui20::kTool))
            run(ctx, "groom.guide.mirror", {{"from", "left"}});
        ImGui::SameLine(0.0f, 4.0f);
        if (ui20::iconButton(G.showGuides ? fbicon::kEye : fbicon::kEyeOff, "Show guides", nullptr, "Show or hide the guide curves in the viewport", !G.showGuides, ui20::kTool))
            G.showGuides = !G.showGuides;
    }
    switch (G.tool) {
        case kAdd:
            ImGui::SetNextItemWidth(avail * 0.45f);
            ImGui::SliderFloat("Length cm##add", &G.addLengthCm, 0.2f, 70.0f, "%.1f", ImGuiSliderFlags_Logarithmic);
            if (D->kind == fbh::DescKind::Scalp || D->kind == fbh::DescKind::Custom) {
                ImGui::SetNextItemWidth(avail * 0.45f);
                ImGui::Combo("Flow##add", &G.addFlow, kFlowNames, IM_ARRAYSIZE(kFlowNames));
            }
            ImGui::SetNextItemWidth(avail * 0.45f);
            ImGui::SliderInt("CVs##add", &G.addCv, 3, 32);
            break;
        case kSculpt: {
            static const char* kBrushes[] = {"Comb", "Grow", "Smooth", "Puff", "Shorten", "Grab", "Part", "Pinch", "Scissors"};
            static const char* kTips[] = {"Turns the hair rooted under the brush", "Makes the hair longer", "Takes out kinks", "Lifts the hair at the roots",
                                          "Makes the hair shorter everywhere under the brush", "Pulls a piece of hair where you take hold of it, also away from the head",
                                          "Draw a line: the hair falls to both sides of it", "Gathers the hair under the brush into one lock", "Cuts the hair where the brush touches it"};
            static const int kOrder[] = {0, 5, 6, 3, 2, 7, 1, 4, 8};
            const float bw = std::floor((avail - 6.0f) / 3.0f);
            for (int q = 0; q < 9; ++q) {
                if (q % 3) ImGui::SameLine(0.0f, 3.0f);
                const int i = kOrder[q];
                const bool on = G.brush == i;
                ImGui::PushStyleColor(ImGuiCol_Button, on ? kColAccentSoft : kColSurface);
                ImGui::PushStyleColor(ImGuiCol_Border, on ? kColAccent : kColBorderCol);
                if (ImGui::Button((std::string(kBrushes[i]) + "##gbrush").c_str(), ImVec2(bw, ui20::kDense))) G.brush = i;
                uiProbeSetSelected(on);
                ImGui::PopStyleColor(2);
                ui20::tip(kBrushes[i], nullptr, kTips[i]);
            }
            ImGui::SetNextItemWidth(avail * 0.45f);
            ImGui::SliderFloat("Radius cm##sculpt", &G.brushRadiusCm, 0.3f, 20.0f, "%.1f");
            ImGui::SetNextItemWidth(avail * 0.45f);
            ImGui::SliderFloat("Strength##sculpt", &G.brushStrength, 0.0f, 1.0f, "%.2f");
            ImGui::Checkbox("Symmetry (X)", &G.symmetry);
        } break;
        case kPin: {
            int pinned = 0;
            for (const auto& g : D->guides) pinned += g.pinned;
            ImGui::Checkbox("Unpin", &G.unpin);
            ImGui::SameLine();
            ImGui::Checkbox("Symmetry (X)##pin", &G.symmetry);
            ImGui::SetNextItemWidth(avail * 0.45f);
            ImGui::SliderFloat("Radius cm##pin", &G.brushRadiusCm, 0.3f, 20.0f, "%.1f");
            if (ImGui::Button("Pin all")) run(ctx, "groom.guide.pin", {{"all", true}, {"on", true}});
            ImGui::SameLine();
            if (ImGui::Button("Unpin all")) run(ctx, "groom.guide.pin", {{"all", true}, {"on", false}});
            ImGui::SameLine();
            ImGui::TextColored(kColTextMuted, "%d of %zu pinned", pinned, D->guides.size());
        } break;
        case kTint: {
            ui20::colorProperty("Dye", G.tint);
            ImGui::SetNextItemWidth(avail * 0.45f);
            ImGui::SliderFloat("Amount##tint", &G.tintAmount, 0.05f, 1.0f, "%.2f");
            ImGui::SetNextItemWidth(avail * 0.45f);
            ImGui::SliderFloat("Radius cm##tint", &G.brushRadiusCm, 0.3f, 20.0f, "%.1f");
            ImGui::Checkbox("Take the dye out", &G.untint);
            ImGui::SameLine();
            ImGui::Checkbox("Symmetry (X)##tint", &G.symmetry);
            if (ImGui::Button("Remove all dye")) run(ctx, "groom.tint.clear");
        } break;
        case kPaintMask: {
            static const char* kModes[] = {"Paint", "Erase", "Smooth"};
            ImGui::SetNextItemWidth(avail * 0.45f);
            ImGui::Combo("Mode##mask", &G.paintMode, kModes, 3);
            if (G.paintMode == 0) { ImGui::SetNextItemWidth(avail * 0.45f); ImGui::SliderFloat("Value##mask", &G.paintValue, 0.0f, 1.0f, "%.2f"); }
            ImGui::SetNextItemWidth(avail * 0.45f);
            ImGui::SliderFloat("Radius cm##mask", &G.brushRadiusCm, 0.3f, 20.0f, "%.1f");
            if (ImGui::Button("Flood fill")) run(ctx, "groom.mask.fill", {{"value", 1.0}});
            ImGui::SameLine();
            if (ImGui::Button("Flood erase")) run(ctx, "groom.mask.fill", {{"value", 0.0}});
            ImGui::SameLine();
            if (ImGui::Button("No mask")) run(ctx, "groom.mask.clear");
        } break;
        case kPaintRegion: {
            ImGui::SetNextItemWidth(avail * 0.45f);
            ImGui::SliderInt("Region id", &G.regionId, 0, 5);
            ImGui::SetNextItemWidth(avail * 0.45f);
            ImGui::SliderFloat("Radius cm##reg", &G.brushRadiusCm, 0.3f, 20.0f, "%.1f");
            if (ImGui::Button("Centre parting split")) run(ctx, "groom.region.split", {{"offset_cm", 0.0}});
            ImGui::SameLine();
            if (ImGui::Button("Clear regions")) run(ctx, "groom.region.clear");
        } break;
        default:
            ImGui::TextColored(kColTextDisabled, "%zu guides  |  Alt+drag orbits the camera", D->guides.size());
            break;
    }

    // ---- tabs
    ImGui::Spacing();
    static const ui20::Seg kTabs[4] = {{nullptr, "Primitives", "Primitives", nullptr}, {nullptr, "Modifiers", "Modifiers", nullptr},
                                       {nullptr, "Shading", "Shading", nullptr}, {nullptr, "Utilities", "Utilities", nullptr}};
    ui20::segmented("##GroomTabs", &G.tab, kTabs, 4, ui20::kDense, (avail - 3.0f) / 4.0f);
    ImGui::Separator();

    if (G.tab == 0) {
        ui20::sectionTitle(fbicon::kSparkles, "Generator Attributes", ctx.fontBold);
        static const char* kAreas[] = {"Randomly across the surface", "Near the guides", "Along the guide line"};
        int area = int(D->area);
        ImGui::TextColored(kColTextMuted, "Generate primitives");
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::Combo("##GenArea", &area, kAreas, 3)) { D->area = fbh::GenArea(area); regen = true; }
        int seed = int(D->seed);
        ImGui::TextColored(kColTextMuted, "Generator seed");
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::InputInt("##Seed", &seed)) { D->seed = uint32_t(std::max(0, seed)); regen = true; }
        field(ctx, D->area == fbh::GenArea::AlongGuides ? "Density (per cm)" : "Density (per cm2)", &D->density, 0.5f, 2000.0f, "%.1f", regen, true);
        if (D->area != fbh::GenArea::Surface) field(ctx, "Near radius mm", &D->nearRadiusMm, 0.1f, 30.0f, "%.1f", regen);
        {   // XGen-style total count: sets the density from the area the last build covered
            static int totalCount = 0;
            int built = 0;
            for (const auto& st : ctx.studio->manualStats()) if (st.name == D->name) built = st.strands;
            if (totalCount <= 0) totalCount = std::max(1000, built);
            ImGui::TextColored(kColTextMuted, "Total count (sets density; built: %d)", built);
            ImGui::SetNextItemWidth(-70.0f);
            ImGui::InputInt("##TotalCount", &totalCount, 1000, 10000);
            uiProbeNote("Total count");
            totalCount = std::clamp(totalCount, 1, 200000);
            ImGui::SameLine();
            if (ImGui::Button("Set##TotalCount", ImVec2(-1.0f, 0.0f)))
                run(ctx, "groom.description.set", {{"description", D->name}, {"values", {{"count", totalCount}}}});
            uiProbeNote("Set total count");
        }
        ImGui::TextColored(kColTextDisabled, "Mask: %s", D->mask.empty() ? "none (everywhere)" : "painted");

        ui20::sectionTitle(fbicon::kSpline, "Primitive Attributes", ctx.fontBold);
        ImGui::TextColored(kColTextMuted, "Modifier CV count");
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::SliderInt("##CvCount", &D->cvCount, 3, 96);
        if (ImGui::IsItemDeactivatedAfterEdit()) regen = true;
        exprField(ctx, "Length", "length_scale", &D->lengthScale, D->expr, 0.05f, 4.0f, "%.3f", regen);
        exprField(ctx, "Width mm", "width_mm", &D->widthMm, D->expr, 0.005f, 0.6f, "%.3f", regen, true);
        ImGui::TextColored(kColTextMuted, "Width ramp (root -> tip)");
        bool rel = false;
        rampEdit("Width ramp", D->widthRamp, avail, 64.0f, rel, 1.0f);
        regen |= rel;
        if (D->kind == fbh::DescKind::Scalp || D->kind == fbh::DescKind::Custom)
            field(ctx, "Volume mm (root lift / body)", &D->volumeMm, 0.0f, 40.0f, "%.1f", regen);
        if (D->kind == fbh::DescKind::Scalp)
            field(ctx, "Hairline softness", &D->hairlineSoftness, 0.0f, 1.0f, "%.2f", regen);
        field(ctx, "Stiffness", &D->stiffness, 0.0f, 1.0f, "%.2f", regen);
        if (ImGui::Checkbox("Simulate (dynamics)", &D->simulate)) regen = true;

        ui20::sectionTitle(fbicon::kWandSparkles, "Guide Tools", ctx.fontBold);
        static float setLen = 15.0f;
        static int rebuildCv = 10;
        if (ImGui::Button("Rebuild...")) ImGui::OpenPopup("##Rebuild");
        if (ImGui::BeginPopup("##Rebuild")) {
            ImGui::SliderInt("CVs", &rebuildCv, 2, 64);
            if (ImGui::Button("Rebuild all")) { run(ctx, "groom.guide.rebuild", {{"cv_count", rebuildCv}}); ImGui::CloseCurrentPopup(); }
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Normalize")) run(ctx, "groom.guide.normalize");
        ImGui::SameLine();
        if (ImGui::Button("Set Length...")) ImGui::OpenPopup("##SetLen");
        if (ImGui::BeginPopup("##SetLen")) {
            ImGui::SliderFloat("cm", &setLen, 0.2f, 70.0f, "%.1f", ImGuiSliderFlags_Logarithmic);
            if (ImGui::Button(G.selGuide >= 0 ? "Selected guide" : "All guides")) {
                nlohmann::json a = {{"length_cm", setLen}};
                if (G.selGuide >= 0) a["ids"] = {G.selGuide};
                run(ctx, "groom.guide.set_length", a);
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        if (ImGui::Button("Auto guides...")) ImGui::OpenPopup("##AutoGuides");
        if (ImGui::BeginPopup("##AutoGuides")) {
            static float spacing = 2.5f, len = 15.0f;
            if (D->kind == fbh::DescKind::Scalp || D->kind == fbh::DescKind::Custom) {
                ImGui::SliderFloat("Spacing cm", &spacing, 0.8f, 6.0f, "%.1f");
                ImGui::SliderFloat("Length cm", &len, 1.0f, 60.0f, "%.1f");
                ImGui::Combo("Flow", &G.addFlow, kFlowNames, IM_ARRAYSIZE(kFlowNames));
                if (ImGui::Button("Scalp grid (replace)")) {
                    run(ctx, "groom.guide.auto", {{"pattern", "scalp_grid"}, {"spacing_cm", spacing}, {"length_cm", len}, {"flow", kFlowNames[G.addFlow]}});
                    ImGui::CloseCurrentPopup();
                }
            } else {
                const char* pat = D->kind == fbh::DescKind::Brows ? "brows" : "lashes";
                ImGui::TextColored(kColTextMuted, "From the face landmarks");
                if (ImGui::Button(D->kind == fbh::DescKind::Brows ? "Brow guides (replace)" : "Lash guides (replace)")) {
                    run(ctx, "groom.guide.auto", {{"pattern", pat}});
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        if (G.selGuide >= 0 && ImGui::Button("Delete guide")) { run(ctx, "groom.guide.delete", {{"ids", {G.selGuide}}}); G.selGuide = G.selCv = -1; }
        ImGui::SameLine();
        if (!D->guides.empty() && ImGui::Button("Delete all")) { run(ctx, "groom.guide.delete", {{"ids", "all"}}); G.selGuide = G.selCv = -1; }

        ui20::sectionTitle(fbicon::kPalette, "Region Control", ctx.fontBold);
        ImGui::TextColored(kColTextDisabled, "Region map: %s", D->region.empty() ? "none (one region)" : "painted");
        if (ImGui::Button("Centre parting split##prim")) run(ctx, "groom.region.split", {{"offset_cm", 0.0}});
        ImGui::SameLine();
        if (ImGui::Button("Clear##regprim")) run(ctx, "groom.region.clear");
    } else if (G.tab == 1) {
        ui20::sectionTitle(fbicon::kLayers, "Modifiers", ctx.fontBold);
        for (size_t i = 0; i < D->modifiers.size(); ++i) {
            auto& m = D->modifiers[i];
            ImGui::PushID(int(i));
            if (ImGui::Checkbox("##en", &m.enabled)) regen = true;
            ImGui::SameLine();
            if (ImGui::Selectable(m.name.c_str(), G.selMod == int(i))) G.selMod = int(i);
            ImGui::PopID();
        }
        if (ImGui::Button("+ Clump")) run(ctx, "groom.modifier.add", {{"type", "clump"}});
        ImGui::SameLine();
        if (ImGui::Button("+ Noise")) run(ctx, "groom.modifier.add", {{"type", "noise"}});
        ImGui::SameLine();
        if (ImGui::Button("+ Cut")) run(ctx, "groom.modifier.add", {{"type", "cut"}});
        ImGui::SameLine();
        if (ImGui::Button("+ Curl")) run(ctx, "groom.modifier.add", {{"type", "curl"}});
        ImGui::SameLine();
        if (ImGui::Button("+ Frizz")) run(ctx, "groom.modifier.add", {{"type", "frizz"}});
        G.selMod = std::clamp(G.selMod, 0, std::max(0, int(D->modifiers.size()) - 1));
        if (!D->modifiers.empty()) {
            auto& m = D->modifiers[size_t(G.selMod)];
            if (ImGui::Button("Up") && G.selMod > 0) { run(ctx, "groom.modifier.move", {{"name", m.name}, {"index", G.selMod - 1}}); G.selMod--; }
            ImGui::SameLine();
            if (ImGui::Button("Down") && G.selMod + 1 < int(D->modifiers.size())) { run(ctx, "groom.modifier.move", {{"name", m.name}, {"index", G.selMod + 1}}); G.selMod++; }
            ImGui::SameLine();
            if (ImGui::Button("Remove")) { run(ctx, "groom.modifier.remove", {{"name", D->modifiers[size_t(G.selMod)].name}}); }
            if (G.selMod < int(D->modifiers.size())) {
                auto& mm = D->modifiers[size_t(G.selMod)];
                bool r2 = false;
                switch (mm.type) {
                    case fbh::ModType::Clump:
                        ui20::sectionTitle(fbicon::kMagnet, "Clump Effect", ctx.fontBold);
                        exprField(ctx, "Clump", "clump", &mm.clump, mm.expr, 0.0f, 1.0f, "%.2f", regen);
                        if (ImGui::Checkbox("Use guides as clumps", &mm.clumpUseGuides)) regen = true;
                        uiProbeNote("Use guides as clumps");
                        ImGui::TextColored(kColTextMuted, "Clump scale (root -> tip)");
                        rampEdit("Clump scale", mm.clumpScale, avail, 64.0f, r2);
                        regen |= r2;
                        if (!mm.clumpUseGuides) field(ctx, "Clumps per cm2", &mm.clumpDensity, 0.05f, 100.0f, "%.2f", regen, true);
                        field(ctx, "Clump variance", &mm.clumpVariance, 0.0f, 1.0f, "%.2f", regen);
                        break;
                    case fbh::ModType::Noise:
                        ui20::sectionTitle(fbicon::kWaves, "Noise Modifier", ctx.fontBold);
                        exprField(ctx, "Magnitude cm", "magnitude_cm", &mm.magnitude, mm.expr, 0.0f, 10.0f, "%.2f", regen);
                        field(ctx, "Frequency", &mm.frequency, 0.0f, 50.0f, "%.2f", regen);
                        ImGui::TextColored(kColTextMuted, "Magnitude scale (root -> tip)");
                        rampEdit("Magnitude scale", mm.magScale, avail, 64.0f, r2);
                        regen |= r2;
                        field(ctx, "Correlation", &mm.correlation, 0.0f, 1.0f, "%.2f", regen);
                        field(ctx, "Preserve length", &mm.preserveLength, 0.0f, 1.0f, "%.2f", regen);
                        break;
                    case fbh::ModType::Cut:
                        ui20::sectionTitle(fbicon::kScissors, "Cut Modifier", ctx.fontBold);
                        exprField(ctx, "Amount", "amount", &mm.cutAmount, mm.expr, 0.0f, 0.95f, "%.2f", regen);
                        field(ctx, "Randomness", &mm.cutRandom, 0.0f, 1.0f, "%.2f", regen);
                        break;
                    case fbh::ModType::Curl:
                        ui20::sectionTitle(fbicon::kRotateCcw, "Curl Modifier", ctx.fontBold);
                        exprField(ctx, "Radius mm", "radius_mm", &mm.curlRadiusMm, mm.expr, 0.0f, 30.0f, "%.1f", regen);
                        exprField(ctx, "Period cm (0 = use turns)", "period_cm", &mm.curlPeriodCm, mm.expr, 0.0f, 30.0f, "%.2f", regen);
                        if (mm.curlPeriodCm <= 0.0f) field(ctx, "Turns", &mm.curlCount, 0.0f, 40.0f, "%.1f", regen);
                        field(ctx, "Ringlet coherence", &mm.curlCoherence, 0.0f, 1.0f, "%.2f", regen);
                        field(ctx, "Ringlet size mm", &mm.curlGroupMm, 1.0f, 40.0f, "%.1f", regen);
                        ImGui::TextColored(kColTextMuted, "Curl scale (root -> tip)");
                        rampEdit("Curl scale", mm.curlScale, avail, 64.0f, r2);
                        regen |= r2;
                        ImGui::TextColored(kColTextDisabled, "Curls need a high Modifier CV count (60-90)");
                        break;
                    case fbh::ModType::Frizz:
                        ui20::sectionTitle(fbicon::kWind, "Frizz Modifier", ctx.fontBold);
                        exprField(ctx, "Magnitude mm", "magnitude_mm", &mm.frizzMm, mm.expr, 0.0f, 20.0f, "%.2f", regen);
                        field(ctx, "Frequency##frizz", &mm.frizzFrequency, 0.0f, 50.0f, "%.1f", regen);
                        field(ctx, "Strands affected", &mm.frizzFraction, 0.0f, 1.0f, "%.2f", regen);
                        field(ctx, "Flyaways", &mm.flyawayFraction, 0.0f, 1.0f, "%.3f", regen);
                        ImGui::TextColored(kColTextMuted, "Frizz scale (root -> tip)");
                        rampEdit("Frizz scale", mm.frizzScale, avail, 64.0f, r2);
                        regen |= r2;
                        break;
                }
            }
        }
    } else if (G.tab == 2) {
        ui20::sectionTitle(fbicon::kPalette, "Pigment", ctx.fontBold);
        static bool pickerEdit = false;
        if (ui20::melaninPicker("Strand colour", &D->eumelanin, &D->pheomelanin, 12.0f, 3.0f)) pickerEdit = true;
        if (pickerEdit && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) { pickerEdit = false; regen = true; }
        field(ctx, "Darkness (eumelanin)", &D->eumelanin, 0.0f, 14.0f, "%.2f", regen);
        field(ctx, "Warmth (pheomelanin)", &D->pheomelanin, 0.0f, 6.0f, "%.2f", regen);
        field(ctx, "Strand variation", &D->pigmentVariation, 0.0f, 0.6f, "%.2f", regen);
        field(ctx, "Highlight amount", &D->highlightFraction, 0.0f, 1.0f, "%.2f", regen);
        if (D->highlightFraction > 0.001f) {
            field(ctx, "Highlight darkness", &D->highlightEumelanin, 0.0f, 14.0f, "%.2f", regen);
            field(ctx, "Highlight warmth", &D->highlightPheomelanin, 0.0f, 6.0f, "%.2f", regen);
        }
        if (ImGui::Button("Apply colour")) regen = true;
        // strand shading (the renderer; live, every groom): commands so the agent and the panel agree
        ui20::sectionTitle(fbicon::kSparkles, "Render", ctx.fontBold);
        auto& hr = s.renderer();
        auto rs = [&](const char* label, const char* key, float* v, float lo, float hi) {
            ImGui::TextColored(kColTextMuted, "%s", label);
            ImGui::SetNextItemWidth(-1.0f);
            char id[64];
            std::snprintf(id, sizeof(id), "##r_%s", key);
            float x = *v;
            if (ImGui::SliderFloat(id, &x, lo, hi, "%.2f")) run(ctx, "groom.render", {{"values", {{key, x}}}});
            uiProbeNote(label);
        };
        rs("Specular", "specular", &hr.specularScale, 0.0f, 3.0f);
        rs("Roughness", "roughness", &hr.roughness, 0.1f, 0.9f);
        rs("Cuticle tilt deg", "cuticle_tilt_deg", &hr.cuticleTiltDeg, 0.0f, 10.0f);
        rs("Self shadow", "self_shadow", &hr.shadowStrength, 0.0f, 2.0f);
        rs("Strand width scale", "width_scale", &hr.widthScale, 0.3f, 3.0f);
        rs("Sky sheen", "sky_sheen", &hr.envSpecular, 0.0f, 1.5f);
        bool sc = hr.drawScalpBase, vl = hr.manualHairVolume, lr = hr.drawLocks;
        if (ImGui::Checkbox("Scalp layer", &sc)) run(ctx, "groom.render", {{"values", {{"scalp_layer", sc}}}});
        ImGui::SameLine();
        if (ImGui::Checkbox("Volume layer", &vl)) run(ctx, "groom.render", {{"values", {{"volume_layer", vl}}}});
        ImGui::SameLine();
        if (ImGui::Checkbox("Lock ribbons", &lr)) run(ctx, "groom.render", {{"values", {{"lock_ribbons", lr}}}});
    } else {
        ui20::sectionTitle(fbicon::kSave, "Groom file", ctx.fontBold);
        ImGui::SetNextItemWidth(avail * 0.6f);
        ImGui::InputText("##GroomName", G.saveName, sizeof(G.saveName));
        ImGui::SameLine();
        if (ImGui::Button("Save")) run(ctx, "groom.save", {{"name", G.saveName}});
        ImGui::SameLine();
        if (ImGui::Button("Load")) run(ctx, "groom.load", {{"name", G.saveName}});
        ui20::sectionTitle(fbicon::kGauge, "Last build", ctx.fontBold);
        const auto& gs = s.groom().stats;
        if (s.groom().manual)
            ImGui::TextColored(kColTextMuted, "%d strands  %d drivers  %d pts  %.0f ms\npenetrating points %d", gs.strands, gs.guides, gs.points, float(gs.ms), gs.penetratingPoints);
        for (const auto& d : s.manualStats())
            ImGui::TextColored(kColTextDisabled, "%s: %d strands, %d guides, %d drivers", d.name.c_str(), d.strands, d.guides, d.drivers);
        for (const auto& w : s.manualWarnings()) ImGui::TextColored(kColWarn, "%s", w.c_str());
        ImGui::TextColored(kColTextDisabled, "GPU preview: %s", s.manualPreviewValid() ? "live (guide edits re-skin on the GPU)" : "needs a rebuild");
    }

    if (s.busy()) ImGui::TextColored(kColTextMuted, "Generating primitives\xe2\x80\xa6");
    if (!G.msg.empty()) ImGui::TextColored(G.msgErr ? kColError : kColTextDisabled, "%s", G.msg.c_str());
    if (regen) { s.requestRegenerate(); anyCommit = true; }
}
