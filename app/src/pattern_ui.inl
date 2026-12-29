// 2D Pattern Window (CLO3D-style) on the in-app clo3d garment engine.
//   Canvas: the avatar's front and back silhouettes (engine SMPL body, pattern frame) with all visible outfit pieces
//   laid out cleanly around anatomical zones without overlap (front pieces on FRONT, back pieces on BACK, sleeves flanking
//   shoulders, collars above neckline, bottoms at hip/leg height), filled with their fabric; each seam has one colour on
//   both of its edges; edge lengths, notches, grainlines and internal lines are shown.
//   Tools: Select / move piece, Edit point, Add point, Curve, Segment sewing, Notch, Internal line, Rectangle, Polygon.
//   Right: Object Browser (Fabric / Seams / Pieces) and Property Editor.
// Every edit is a clo3d design command through garment19::run (the same commands the bridge and the agent use).
// Included by CharacterCreatorUI.cpp after garment_ui.inl.
//
// Layouts: "Cutting table" (default) lays every piece flat at real size in rows per garment, the way a pattern is
// cut, so the pieces fill the canvas; "On avatar" places them around the avatar's front and back silhouettes for
// arranging. Sewing is shown the way CLO / Marvelous Designer show it: both edges of a seam carry its colour and
// number, a selected or hovered seam is joined by a connector line, and the sewing check (GarmentSewing.hpp, CLO's
// "Check Sewing Length" with its 5 mm tolerance) marks seams with a length problem in red and unsewn edges that are
// not openings in amber.

// GarmentSewing.hpp is included at the top of CharacterCreatorUI.cpp (this file sits inside its namespaces).
namespace pattern20 {

using garment19::st;
using garment19::run;
using garment19::EdgeRef;

template <typename T>
static T jval(const nlohmann::json& j, const char* key, const T& def) {
    if (!j.is_object()) return def;
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return def;
    try { return it->get<T>(); } catch (...) { return def; }
}

enum Tool { Select, EditPoint, AddPoint, Curve, Sew, Notch, Line, Rect, Poly, ToolCount };
struct ToolDef { const char* icon; const char* name; const char* key; const char* desc; ImGuiKey k; };
static const ToolDef kTools[ToolCount] = {
    {fbicon::kMousePointer2, "Select / Move Pattern", "A", "Click a piece to select it; drag to move it", ImGuiKey_A},
    {fbicon::kPenTool, "Edit Point / Line", "Z", "Drag points; click an edge to select it", ImGuiKey_Z},
    {fbicon::kDiamondPlus, "Add Point", "X", "Click on an edge to insert a point", ImGuiKey_X},
    {fbicon::kSpline, "Edit Curvature", "C", "Drag an edge to curve it (double-click: straighten)", ImGuiKey_C},
    {fbicon::kLink, "Segment Sewing", "N", "Click one edge, then the edge it sews to", ImGuiKey_N},
    {fbicon::kRuler, "Notch", "V", "Click on an edge to add a notch", ImGuiKey_V},
    {fbicon::kWaypoints, "Internal Line", "I", "Click points inside the selected piece; double-click to finish", ImGuiKey_I},
    {fbicon::kSquare, "Rectangle", "S", "Drag a rectangle to create a piece", ImGuiKey_S},
    {fbicon::kShapes, "Polygon", "H", "Click corners; double-click to close the piece", ImGuiKey_H},
};

struct Win {
    bool open = false;
    int tool = Select;
    float scale = 0.0f;                 // px per metre (0: fit on next frame)
    ImVec2 pan{0, 0};                   // screen offset of world (0, 0)
    GLuint silTex = 0;
    int silW = 0, silH = 0;
    float silX0 = 0, silY0 = 0, silCell = 0.005f;
    uint64_t silVersion = ~0ull;
    float backDx = 1.2f;                // world x offset of the back silhouette
    bool docked = true;                 // side-by-side split beside 3D viewport when open
    float splitRatio = 0.55f;           // fraction of center workspace given to 3D viewport
    bool showSil = true, showLen = true, showGrid = true, showSeams = true;
    int lastPatCount = 0;
    uint64_t lastPatSel = 0;
    std::string lastSelId;
    uint64_t multiViewsVersion = ~0ull;
    std::vector<nlohmann::json> multiViews; // cached garmentView() for all visible outfit garments
    // interaction
    bool dragPiece = false, dragVertex = false, dragCurve = false, dragRect = false;
    ImVec2 dragStart{}, rectStartW{};
    EdgeRef curveEdge, sewA;
    ImVec2 curveC1{}, curveC2{};
    std::vector<ImVec2> polyPts;        // Polygon / Internal line in progress (world)
    int lineType = 0;
    int browserTab = 0;
    std::string selFabric;
    uint64_t selSeam = 0;
    char rename[64] = "";
    int layout = 0;                     // 0: cutting table, 1: on the avatar
    bool checkSew = true;               // sewing check overlay (length problems red, missing seams amber)
    bool sewGather = false;             // Segment Sewing: sew the next seam gathered
    uint64_t sewRepVersion = ~0ull;
    std::string sewRepInst;
    nlohmann::json sewRep;              // sewing::sewingReport of the active garment
    std::vector<std::pair<std::string, ImVec2>> rowLabels;   // cutting table: garment name above its row (world)
};
static Win W;

static const ImU32 kSeamPal[] = {IM_COL32(230, 80, 70, 255),  IM_COL32(40, 160, 230, 255), IM_COL32(60, 190, 90, 255),  IM_COL32(240, 160, 40, 255),
                                 IM_COL32(170, 90, 220, 255), IM_COL32(20, 190, 190, 255), IM_COL32(230, 90, 170, 255), IM_COL32(130, 160, 30, 255),
                                 IM_COL32(90, 110, 240, 255), IM_COL32(200, 120, 60, 255), IM_COL32(0, 150, 120, 255),  IM_COL32(220, 60, 110, 255)};

static ImU32 fabricU32(const nlohmann::json& fabrics, const std::string& id, int alpha) {
    const ImVec4 c = garment19::fabricColour(fabrics, id);
    return IM_COL32(int(c.x * 255), int(c.y * 255), int(c.z * 255), alpha);
}

static void refreshSilhouette(GarmentEngine& e) {
    if (W.silVersion == e.version() && W.silTex) return;
    W.silVersion = e.version();
    std::vector<uint8_t> m;
    if (!e.avatarSilhouette(W.silCell, m, W.silW, W.silH, W.silX0, W.silY0)) return;
    std::vector<uint8_t> rgba(m.size() * 4);
    for (size_t i = 0; i < m.size(); ++i) { rgba[4 * i] = 150; rgba[4 * i + 1] = 154; rgba[4 * i + 2] = 160; rgba[4 * i + 3] = m[i] ? 150 : 0; }
    if (!W.silTex) glGenTextures(1, &W.silTex);
    glBindTexture(GL_TEXTURE_2D, W.silTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W.silW, W.silH, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    W.backDx = W.silW * W.silCell + 0.18f;
}

static void refreshMultiViews(GarmentEngine& e, const garment19::StudioState& s) {
    if (W.multiViewsVersion == e.version()) return;
    W.multiViewsVersion = e.version();
    W.multiViews.clear();
    if (!s.outfit.is_object() || !s.outfit.contains("garments") || !s.outfit["garments"].is_array()) return;
    for (const auto& g : s.outfit["garments"]) {
        if (!jval(g, "visible", true)) continue;
        const std::string gid = jval(g, "instanceId", std::string());
        if (gid.empty()) continue;
        nlohmann::json gv = (gid == s.sel && s.view.is_object() && jval(s.view, "ok", false)) ? s.view : e.garmentView(gid);
        if (gv.is_object() && jval(gv, "ok", false) && gv.contains("pattern") && gv["pattern"].is_object() &&
            gv["pattern"].contains("pieces") && gv["pattern"]["pieces"].is_array() && !gv["pattern"]["pieces"].empty()) {
            W.multiViews.push_back(std::move(gv));
        }
    }
}

struct PieceDraw {
    std::string instId;
    std::string kind;
    bool activeGarment = false;
    const nlohmann::json* view = nullptr;
    const nlohmann::json* pc = nullptr;
    uint64_t id = 0;
    float dx = 0.0f, dy = 0.0f;            // display offset on the 2D drafting board
    float bminx = 0, bminy = 0, bmaxx = 0, bmaxy = 0;
    std::vector<ImVec2> outlineW;           // display world coordinates (q + (dx, dy))
};

static bool pointInPoly(const std::vector<ImVec2>& p, ImVec2 q) {
    bool in = false;
    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++)
        if (((p[i].y > q.y) != (p[j].y > q.y)) && (q.x < (p[j].x - p[i].x) * (q.y - p[i].y) / (p[j].y - p[i].y + 1e-12f) + p[i].x)) in = !in;
    return in;
}

static void buildBoardPieces(std::vector<PieceDraw>& out, const std::string& activeInstId, float backDx, float silY0, float silHm) {
    out.clear();
    const float shoulderY = (silHm > 0.5f) ? (silY0 + silHm * 0.84f) : 1.44f;
    const float waistY = (silHm > 0.5f) ? (silY0 + silHm * 0.60f) : 1.02f;
    const bool singleSimpleTwoPiece = [&]() {
        if (W.multiViews.size() != 1) return false;
        const auto& pcs = W.multiViews[0]["pattern"]["pieces"];
        if (pcs.size() != 2) return false;
        const std::string gk = W.multiViews[0].value("garmentKind", std::string());
        if (gk == "revised_skirt" || gk == "aline_skirt" || gk == "jeans" || gk == "shorts" ||
            gk == "boxer_shorts" || gk == "briefs" || gk == "boxer_briefs") return false;
        for (const auto& pc : pcs) {
            const std::string nm = pc.value("name", std::string());
            if (nm.find("Sleeve") != std::string::npos || nm.find("Skirt") != std::string::npos ||
                nm.find("Leg") != std::string::npos || nm.find("Left") != std::string::npos) return false;
            float maxY = -1e9f;
            for (const auto& q : pc["outline"]) maxY = std::max(maxY, q[1].get<float>());
            if (maxY <= 0.70f) return false;
        }
        return true;
    }();

    for (const auto& gv : W.multiViews) {
        const std::string gid = gv.value("instanceId", std::string());
        const std::string gk = gv.value("garmentKind", std::string());
        const bool isAct = (gid == activeInstId);
        const bool isBottomKind = (gk == "jeans" || gk == "shorts" || gk == "boxer_shorts" || gk == "briefs" ||
                                   gk == "boxer_briefs" || gk == "revised_skirt" || gk == "aline_skirt");
        for (const auto& pc : gv["pattern"]["pieces"]) {
            float mnx = 1e9f, mny = 1e9f, mxx = -1e9f, mxy = -1e9f;
            for (const auto& q : pc["outline"]) {
                mnx = std::min(mnx, q[0].get<float>()); mxx = std::max(mxx, q[0].get<float>());
                mny = std::min(mny, q[1].get<float>()); mxy = std::max(mxy, q[1].get<float>());
            }
            if (mnx > mxx) continue;
            const std::string nm = jval(pc, "name", std::string());
            const bool isBack = (pc.contains("placement") && jval(pc["placement"], "back", false)) ||
                                (nm.find("Back") != std::string::npos || nm.find("back") != std::string::npos);
            const bool isLeft = nm.find("Left") != std::string::npos || nm.find("left") != std::string::npos;
            const bool isRight = nm.find("Right") != std::string::npos || nm.find("right") != std::string::npos;
            const bool isSleeve = nm.find("Sleeve") != std::string::npos || nm.find("sleeve") != std::string::npos;
            const bool isCollar = nm.find("Collar") != std::string::npos || nm.find("collar") != std::string::npos;
            const bool isTie = nm.find("Tie") != std::string::npos || nm.find("tie") != std::string::npos;
            const bool isWaist = nm.find("Waist") != std::string::npos || nm.find("Band") != std::string::npos || nm.find("Gusset") != std::string::npos;
            const bool isSkirtPiece = nm.find("Skirt") != std::string::npos || nm.find("skirt") != std::string::npos || isBottomKind;
            const float bxMid = 0.5f * (mnx + mxx);
            float dx = isBack ? backDx : 0.0f;
            float dy = 0.0f;

            if (!singleSimpleTwoPiece) {
                if (isSleeve) {
                    if (isLeft && !isRight) dx = -0.56f - mxx;
                    else dx = backDx + 0.56f - mnx;
                    dy = (shoulderY - 0.02f) - mxy;
                } else if (isCollar) {
                    const float baseX = isBack ? backDx : 0.0f;
                    const float sideX = isBack ? 0.0f : (isLeft ? 0.14f : (isRight ? -0.14f : 0.0f));
                    dx = baseX + sideX - bxMid;
                    dy = (shoulderY + 0.09f) - mny;
                } else if (isTie) {
                    dx = -0.56f - bxMid;
                    dy = (waistY + 0.05f) - mxy;
                } else if (isSkirtPiece) {
                    float sideShift = 0.0f;
                    if (isLeft && !isRight) sideShift = +0.055f;
                    else if (isRight && !isLeft) sideShift = -0.055f;
                    dx = (isBack ? backDx : 0.0f) + sideShift;
                    const float targetTopY = isWaist ? (waistY + 0.02f) : (waistY - 0.12f);
                    dy = targetTopY - mxy;
                } else {
                    float sideShift = 0.0f;
                    if (isLeft && !isRight) sideShift = +0.055f;
                    else if (isRight && !isLeft) sideShift = -0.055f;
                    dx = (isBack ? backDx : 0.0f) + sideShift;
                    dy = (mxy > 0.70f) ? 0.0f : (shoulderY - mxy);
                }
            }

            PieceDraw p;
            p.instId = gid; p.kind = gk; p.activeGarment = isAct; p.view = &gv;
            p.pc = &pc; p.id = pc["id"].get<uint64_t>();
            p.dx = dx; p.dy = dy;
            p.bminx = mnx + dx; p.bmaxx = mxx + dx;
            p.bminy = mny + dy; p.bmaxy = mxy + dy;
            for (const auto& q : pc["outline"]) p.outlineW.push_back(ImVec2(q[0].get<float>() + dx, q[1].get<float>() + dy));
            out.push_back(std::move(p));
        }
    }

    // Final non-overlapping horizontal pass so no two pieces ever overlap on the 2D drafting board
    if (!singleSimpleTwoPiece) {
        const float pad = 0.028f;
        for (size_t i = 0; i < out.size(); ++i) {
            for (int iter = 0; iter < 16; ++iter) {
                bool moved = false;
                for (size_t j = 0; j < i; ++j) {
                    const PieceDraw& a = out[j];
                    PieceDraw& b = out[i];
                    const bool ox = (a.bmaxx + pad > b.bminx) && (b.bmaxx + pad > a.bminx);
                    const bool oy = (a.bmaxy + pad > b.bminy) && (b.bmaxy + pad > a.bminy);
                    if (!ox || !oy) continue;
                    const float aMid = 0.5f * (a.bminx + a.bmaxx);
                    const float bMid = 0.5f * (b.bminx + b.bmaxx);
                    const float dir = (bMid >= aMid) ? 1.0f : -1.0f;
                    const float shift = dir > 0.0f ? (a.bmaxx + pad - b.bminx) : (a.bminx - pad - b.bmaxx);
                    b.dx += shift;
                    b.bminx += shift; b.bmaxx += shift;
                    for (auto& pt : b.outlineW) pt.x += shift;
                    moved = true;
                }
                if (!moved) break;
            }
        }
    }
}

// Cutting table: every piece flat at real size, one block of rows per garment (the active garment first), fronts
// before backs, wrapped at about 1.6 m. Display offsets only: the pattern itself is not moved.
static void buildTablePieces(std::vector<PieceDraw>& out, const std::string& activeInstId) {
    out.clear();
    W.rowLabels.clear();
    const float gap = 0.06f, rowW = 1.6f;
    float top = 0.0f;
    std::vector<const nlohmann::json*> order;
    for (const auto& gv : W.multiViews) if (gv.value("instanceId", std::string()) == activeInstId) order.push_back(&gv);
    for (const auto& gv : W.multiViews) if (gv.value("instanceId", std::string()) != activeInstId) order.push_back(&gv);
    for (const nlohmann::json* gvp : order) {
        const nlohmann::json& gv = *gvp;
        const std::string gid = gv.value("instanceId", std::string());
        std::vector<const nlohmann::json*> pcs;
        for (int pass = 0; pass < 2; ++pass)
            for (const auto& pc : gv["pattern"]["pieces"]) {
                const bool back = pc.contains("placement") && jval(pc["placement"], "back", false);
                if ((pass == 1) == back) pcs.push_back(&pc);
            }
        W.rowLabels.push_back({gv.value("name", gid), ImVec2(0.0f, top + 0.02f)});
        float x = 0.0f, lineH = 0.0f, rowTop = top - 0.06f;
        for (const nlohmann::json* pcp : pcs) {
            const nlohmann::json& pc = *pcp;
            float mnx = 1e9f, mny = 1e9f, mxx = -1e9f, mxy = -1e9f;
            for (const auto& q : pc["outline"]) {
                mnx = std::min(mnx, q[0].get<float>()); mxx = std::max(mxx, q[0].get<float>());
                mny = std::min(mny, q[1].get<float>()); mxy = std::max(mxy, q[1].get<float>());
            }
            if (mnx > mxx) continue;
            const float w = mxx - mnx, h = mxy - mny;
            if (x > 0.0f && x + w > rowW) { rowTop -= lineH + gap; x = 0.0f; lineH = 0.0f; }
            PieceDraw p;
            p.instId = gid; p.kind = gv.value("garmentKind", std::string()); p.activeGarment = gid == activeInstId; p.view = &gv;
            p.pc = &pc; p.id = pc["id"].get<uint64_t>();
            p.dx = x - mnx; p.dy = rowTop - mxy;
            p.bminx = mnx + p.dx; p.bmaxx = mxx + p.dx; p.bminy = mny + p.dy; p.bmaxy = mxy + p.dy;
            for (const auto& q : pc["outline"]) p.outlineW.push_back(ImVec2(q[0].get<float>() + p.dx, q[1].get<float>() + p.dy));
            out.push_back(std::move(p));
            x += w + gap;
            lineH = std::max(lineH, h);
        }
        top = rowTop - lineH - 0.16f;
    }
}

// The sewing check of the active garment, recomputed when the engine changes.
static const nlohmann::json& sewReport(GarmentEngine& e, const std::string& inst) {
    if (W.sewRepVersion != e.version() || W.sewRepInst != inst) {
        W.sewRepVersion = e.version();
        W.sewRepInst = inst;
        W.sewRep = inst.empty() ? nlohmann::json::object() : e.sewingCheck(inst);
    }
    return W.sewRep;
}

static void dashedLine(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 col, float th, float dash = 6.0f) {
    const float len = std::hypot(b.x - a.x, b.y - a.y);
    if (len < 1.0f) return;
    const int n = std::max(1, int(len / dash));
    for (int i = 0; i < n; i += 2) {
        const float t0 = float(i) / n, t1 = std::min(1.0f, float(i + 1) / n);
        dl->AddLine(ImVec2(a.x + (b.x - a.x) * t0, a.y + (b.y - a.y) * t0), ImVec2(a.x + (b.x - a.x) * t1, a.y + (b.y - a.y) * t1), col, th);
    }
}

static ImU32 statusColour(const std::string& st) {
    if (st == "mismatch" || st == "too_long") return IM_COL32(235, 70, 60, 255);
    if (st == "gathered") return IM_COL32(180, 140, 240, 255);
    if (st == "eased") return IM_COL32(230, 180, 60, 255);
    return IM_COL32(70, 200, 120, 255);
}

}  // namespace pattern20

static Pattern20Ref pattern20W() { return Pattern20Ref{pattern20::W.open}; }
static void pattern20NotifyGarmentChanged() {
    pattern20::W.scale = 0.0f;
    pattern20::W.sewA = {};
    pattern20::W.polyPts.clear();
    pattern20::W.lastPatCount = -1;
    pattern20::W.multiViewsVersion = ~0ull;
}
static bool pattern20DockedOpen() { return pattern20::W.open && pattern20::W.docked; }
static float pattern20SplitRatio() { return pattern20::W.splitRatio; }

static void drawPatternWindow(CharacterCreatorContext& ctx, const ViewportMetrics& vm) {
    using namespace pattern20;
    if (!W.open || !ctx.garments) return;
    GarmentEngine& e = *ctx.garments;
    garment19::refresh(e);
    garment19::StudioState& s = st();
    // Auto-select the active visible garment when selection is empty or points to a hidden garment
    if (s.outfit.is_object() && s.outfit.contains("garments") && s.outfit["garments"].is_array() && !s.outfit["garments"].empty()) {
        bool selVisible = false;
        std::string firstVisible, firstVisPat;
        for (const auto& g : s.outfit["garments"]) {
            const std::string gid = jval(g, "instanceId", std::string());
            const bool vis = jval(g, "visible", true);
            if (gid == s.sel && vis) selVisible = true;
            if (vis && firstVisible.empty()) firstVisible = gid;
            if (vis && firstVisPat.empty() && jval(g, "garmentKind", std::string()) == "pattern") firstVisPat = gid;
        }
        if (s.sel.empty() || !selVisible) {
            const std::string nextId = !firstVisPat.empty() ? firstVisPat : firstVisible;
            if (!nextId.empty() && nextId != s.sel) {
                s.sel = nextId;
                s.viewFor.clear();
                garment19::refresh(e);
            }
        }
    }
    if (s.sel != W.lastSelId) {
        W.lastSelId = s.sel;
        W.scale = 0.0f;
        W.sewA = {};
        W.polyPts.clear();
        s.piece = 0; s.vertex = 0; s.edgeA = s.edgeB = {};
    }
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const bool useDocked = W.docked && vm.patternW >= 360.0f;
    ImGuiWindowFlags winFlags = ImGuiWindowFlags_NoCollapse;
    if (useDocked) {
        const float px = float(vm.vx + vm.vw);
        ImGui::SetNextWindowPos(ImVec2(px, vm.topH), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(vm.patternW, vm.panelH), ImGuiCond_Always);
        winFlags |= ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize;
    } else {
        ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x * 0.40f, vp->Pos.y + 64.0f), ImGuiCond_Appearing);
        ImGui::SetNextWindowSize(ImVec2(vp->Size.x * 0.59f, vp->Size.y - 100.0f), ImGuiCond_Appearing);
    }
    if (!ImGui::Begin("2D Pattern Window", &W.open, winFlags)) { ImGui::End(); return; }
    refreshSilhouette(e);
    refreshMultiViews(e, s);

    const bool hasView = s.view.is_object() && jval(s.view, "ok", false);
    const bool editable = hasView && jval(s.view, "control", std::string()) == "editable_pattern" && s.view.contains("pattern") && s.view["pattern"].is_object();
    const bool hasPattern = !W.multiViews.empty() ||
                            (hasView && s.view.contains("pattern") && s.view["pattern"].is_object() && s.view["pattern"].contains("pieces"));

    const float silWm = W.silW * W.silCell, silHm = W.silH * W.silCell;
    std::vector<PieceDraw> pieces;
    if (hasPattern) {
        if (W.layout == 0) buildTablePieces(pieces, s.sel);
        else buildBoardPieces(pieces, s.sel, W.backDx, W.silY0, silHm);
        const int pCnt = int(pieces.size());
        if (pCnt != W.lastPatCount) { W.lastPatCount = pCnt; W.scale = 0.0f; }
    }

    auto ensureEditableInst = [&]() -> std::string {
        if (editable) return s.sel;
        if (!hasView || !s.view.contains("pattern") || s.sel.empty()) return "";
        const bool conv = s.view.contains("conversion") && jval(s.view["conversion"], "convertible", false);
        run(e, {{"op", "convert_garment_to_pattern"}, {"instance", s.sel}, {"keepOriginal", false}, {"approximate", !conv}});
        s.viewFor.clear();
        W.multiViewsVersion = ~0ull;
        garment19::refresh(e);
        refreshMultiViews(e, s);
        return s.sel;
    };
    auto gcmd = [&](const nlohmann::json& inner) {
        const std::string targetInst = ensureEditableInst();
        if (targetInst.empty()) return;
        run(e, {{"op", "garment_command"}, {"instance", targetInst}, {"command", inner}});
        W.multiViewsVersion = ~0ull;
    };

    // ---- header: garment, swap style, view toggles, 3D seams/arrange, apply 3D, dock toggle, status ----
    {
        ImGui::SetNextItemWidth(132.0f);
        const std::string cur = hasView ? jval(s.view, "name", std::string("(none)")) : "(none)";
        if (ImGui::BeginCombo("##pwgarment", cur.c_str())) {
            if (s.outfit.is_object() && s.outfit.contains("garments") && s.outfit["garments"].is_array()) {
                for (const auto& g : s.outfit["garments"]) {
                    const std::string id = jval(g, "instanceId", std::string());
                    if (ImGui::Selectable((jval(g, "name", id) + "##" + id).c_str(), id == s.sel)) {
                        s.sel = id; s.viewFor.clear(); garment19::refresh(e); pattern20NotifyGarmentChanged();
                    }
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::TextColored(s.msgErr ? kColError : kColTextMuted, "%s", s.msg.c_str());
        uiProbeNote(std::string("pattern status: ") + s.msg);

        if (ui20::iconLabelButton(fbicon::kLayoutDashboard, "Table##Cutting table layout", nullptr,
                                  "Every piece flat at real size, in rows per garment", W.layout == 0)) { W.layout = 0; W.scale = 0.0f; W.lastPatCount = -1; }
        ImGui::SameLine(0.0f, 2.0f);
        if (ui20::iconLabelButton(fbicon::kPersonStanding, "On Avatar##On-avatar layout", nullptr,
                                  "Pieces around the avatar's front and back silhouettes, to arrange them (drag a piece to move it)",
                                  W.layout == 1)) { W.layout = 1; W.scale = 0.0f; W.lastPatCount = -1; }
        ImGui::SameLine(0.0f, 6.0f);
        if (ui20::iconButton(fbicon::kFocus, "Fit pattern view", "F", "Fit every piece in the canvas")) W.scale = 0.0f;
        ImGui::SameLine(0.0f, 2.0f);
        if (ui20::iconButton(fbicon::kPersonStanding, "Show avatar silhouette", nullptr, nullptr, W.showSil)) W.showSil = !W.showSil;
        ImGui::SameLine(0.0f, 2.0f);
        if (ui20::iconButton(fbicon::kGrid3x3, "Show grid", nullptr, nullptr, W.showGrid)) W.showGrid = !W.showGrid;
        ImGui::SameLine(0.0f, 2.0f);
        if (ui20::iconButton(fbicon::kRuler, "Show lengths", nullptr, "Edge lengths in cm", W.showLen)) W.showLen = !W.showLen;
        ImGui::SameLine(0.0f, 2.0f);
        if (ui20::iconButton(fbicon::kLink, "Show sewing lines", nullptr, "Seam colours and numbers on both sewn edges", W.showSeams)) W.showSeams = !W.showSeams;
        ImGui::SameLine(0.0f, 2.0f);
        if (ui20::iconButton(fbicon::kCircleCheck, "Check sewing", nullptr,
                             "Seams whose two edges differ by more than 5 mm in red; unsewn edges that are not openings in amber", W.checkSew))
            W.checkSew = !W.checkSew;
        if (ctx.body) {
            ImGui::SameLine(0.0f, 4.0f);
            if (ui20::iconLabelButton(fbicon::kPalette, "Seams##3D Seams", nullptr, "Show matching seam colours on the 3D garment mesh", ctx.body->show3DSeams))
                ctx.body->show3DSeams = !ctx.body->show3DSeams;
            ImGui::SameLine(0.0f, 3.0f);
            if (ui20::iconLabelButton(fbicon::kLayers, "3D Arrange##3D Arrange", nullptr, "Toggle pre-simulation 3D panel arrangement view", ctx.body->show3DArrangement)) {
                ctx.body->show3DArrangement = !ctx.body->show3DArrangement;
                ctx.body->markGarmentsDirty();
            }
        }
        ImGui::SameLine(0.0f, 3.0f);
        const nlohmann::json gst = e.status();
        const bool fitStale = jval(gst, "stale", false);
        if (ui20::iconLabelButton(fbicon::kPlay, fitStale ? "Fit 3D*##Fit 3D" : "Fit 3D##Fit 3D", nullptr,
                                  "Simulate & refit the 2D pattern changes onto the 3D character", fitStale, ImVec2(0, 0), hasView)) {
            if (ctx.body && ctx.body->show3DArrangement) { ctx.body->show3DArrangement = false; ctx.body->markGarmentsDirty(); }
            e.requestFit("2D Pattern Window Apply", "preview");
        }
        ImGui::SameLine(0.0f, 4.0f);
        if (ui20::iconButton(fbicon::kUndo2, "Undo pattern edit", "Ctrl+Z", nullptr, false, ui20::kTool, e.canUndo())) e.undo();
        ImGui::SameLine(0.0f, 2.0f);
        if (ui20::iconButton(fbicon::kRedo2, "Redo pattern edit", "Ctrl+Y", nullptr, false, ui20::kTool, e.canRedo())) e.redo();
        ImGui::SameLine(0.0f, 4.0f);
        if (ui20::iconButton(fbicon::kPanelRight, W.docked ? "Float Pattern Window##pwdock" : "Dock Pattern Window##pwdock",
                             nullptr, W.docked ? "Detach 2D Pattern Window as a floating dialog" : "Dock side-by-side beside the 3D viewport", W.docked)) {
            W.docked = !W.docked;
            W.scale = 0.0f;
        }
        if (!editable && hasView) {
            ImGui::SameLine(0.0f, 4.0f);
            const bool conv = s.view.contains("conversion") && jval(s.view["conversion"], "convertible", false);
            if (ui20::iconLabelButton(fbicon::kScissors, conv ? "Convert##Convert garment to editable pattern"
                                                              : "Draft##Convert garment to editable pattern",
                                      nullptr,
                                      conv ? "Turns the generator garment into editable 2D pieces (or edit any piece directly)"
                                           : "Drafts editable 2D pattern pieces using approximate curved-plane/cone placement (or edit any piece directly)",
                                      false)) {
                run(e, {{"op", "convert_garment_to_pattern"}, {"instance", s.sel}, {"keepOriginal", false}, {"approximate", !conv}});
                W.multiViewsVersion = ~0ull;
            }
        }
    }

    const ImVec2 area = ImGui::GetContentRegionAvail();
    const float toolW = 40.0f;
    const float sideW = (area.x < 620.0f) ? std::min(210.0f, std::max(185.0f, area.x * 0.34f)) : std::min(272.0f, std::max(210.0f, area.x * 0.30f));
    const float canvasW = std::max(180.0f, area.x - toolW - sideW - 12.0f);
    // ---- tool strip ----
    ImGui::BeginChild("##pwtools", ImVec2(toolW, area.y), false);
    for (int t = 0; t < ToolCount; ++t) {
        if (ui20::iconButton(kTools[t].icon, kTools[t].name, kTools[t].key, kTools[t].desc, W.tool == t, 34.0f, hasPattern || t == Select)) {
            W.tool = t; W.polyPts.clear(); W.sewA = {};
        }
        if (t == 0 || t == 5 || t == 6) { ImGui::Dummy(ImVec2(1, 4)); }
    }
    ImGui::EndChild();
    ImGui::SameLine(0.0f, 4.0f);

    // ---- canvas ----
    const ImVec2 c0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##PatternCanvas", ImVec2(canvasW, area.y), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    uiProbeNote("Pattern canvas");
    const bool hov = ImGui::IsItemHovered();
    const ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(c0, ImVec2(c0.x + canvasW, c0.y + area.y), true);
    dl->AddRectFilled(c0, ImVec2(c0.x + canvasW, c0.y + area.y), IM_COL32(24, 27, 33, 255));
    // fit: union of silhouettes and all placed board pieces
    const bool useSil = W.layout == 1 && W.silTex;
    if (W.scale <= 0.0f) {
        float x0 = useSil ? W.silX0 : -1.0f, y1 = useSil ? (W.silY0 + silHm) : 1.8f;
        float worldW = useSil ? (W.backDx + silWm) : 2.0f, worldH = useSil ? silHm : 2.0f;
        if (!pieces.empty()) {
            float pMinX = useSil ? W.silX0 : 1e9f;
            float pMaxX = useSil ? (W.silX0 + W.backDx + silWm) : -1e9f;
            float pMinY = useSil ? W.silY0 : 1e9f;
            float pMaxY = useSil ? (W.silY0 + silHm) : (W.layout == 0 ? 0.08f : -1e9f);
            for (const auto& p : pieces) {
                pMinX = std::min(pMinX, p.bminx); pMaxX = std::max(pMaxX, p.bmaxx);
                pMinY = std::min(pMinY, p.bminy); pMaxY = std::max(pMaxY, p.bmaxy);
            }
            if (pMaxX > pMinX && pMaxY > pMinY) {
                const float padM = useSil ? 0.20f : 0.07f;
                x0 = pMinX - padM;
                y1 = pMaxY + padM;
                worldW = (pMaxX - pMinX) + 2.0f * padM;
                worldH = (pMaxY - pMinY) + 2.0f * padM;
            }
        }
        W.scale = std::min((canvasW - 56.0f) / worldW, (area.y - 56.0f) / worldH);
        W.pan = ImVec2((canvasW - worldW * W.scale) * 0.5f - x0 * W.scale + 9.0f, (area.y - worldH * W.scale) * 0.5f + y1 * W.scale + 9.0f);
    }
    auto S = [&](float x, float y) { return ImVec2(c0.x + W.pan.x + x * W.scale, c0.y + W.pan.y - y * W.scale); };
    auto Wd = [&](ImVec2 q) { return ImVec2((q.x - c0.x - W.pan.x) / W.scale, -(q.y - c0.y - W.pan.y) / W.scale); };
    if (hov && std::abs(io.MouseWheel) > 1e-3f) {
        const ImVec2 before = Wd(io.MousePos);
        W.scale = std::clamp(W.scale * (io.MouseWheel > 0 ? 1.12f : 0.89f), 40.0f, 6000.0f);
        const ImVec2 after = S(before.x, before.y);
        W.pan.x += io.MousePos.x - after.x; W.pan.y += io.MousePos.y - after.y;
    }
    if (hov && ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) { W.pan.x += io.MouseDelta.x; W.pan.y += io.MouseDelta.y; }
    if (W.showGrid) {   // dark CAD drafting grid (10 cm minor, 50 cm major, X=0 center datum)
        const ImVec2 w0 = Wd(c0), w1 = Wd(ImVec2(c0.x + canvasW, c0.y + area.y));
        for (int i = int(std::floor(w0.x * 10)); i <= int(std::ceil(w1.x * 10)); ++i) {
            const float x = S(i * 0.1f, 0).x;
            dl->AddLine(ImVec2(x, c0.y + 18.0f), ImVec2(x, c0.y + area.y), i % 5 ? IM_COL32(34, 38, 48, 255) : IM_COL32(45, 51, 64, 255));
        }
        for (int i = int(std::floor(w1.y * 10)); i <= int(std::ceil(w0.y * 10)); ++i) {
            const float y = S(0, i * 0.1f).y;
            dl->AddLine(ImVec2(c0.x + 18.0f, y), ImVec2(c0.x + canvasW, y), i % 5 ? IM_COL32(34, 38, 48, 255) : IM_COL32(45, 51, 64, 255));
        }
        const ImVec2 o = S(0, 0);
        dl->AddLine(ImVec2(o.x, c0.y + 18.0f), ImVec2(o.x, c0.y + area.y), IM_COL32(74, 136, 216, 130), 1.2f);
    }
    if (W.layout == 0)
        for (const auto& [name, at] : W.rowLabels) dl->AddText(ctx.fontBold, 15.0f, S(at.x, at.y), IM_COL32(170, 182, 204, 235), name.c_str());
    if (useSil && W.showSil) {
        for (int k = 0; k < 2; ++k) {
            const float dx = k ? W.backDx : 0.0f;
            dl->AddImage((ImTextureID)(intptr_t)W.silTex, S(W.silX0 + dx, W.silY0 + silHm), S(W.silX0 + dx + silWm, W.silY0), ImVec2(0, 0), ImVec2(1, 1), IM_COL32(190, 200, 215, 165));
            dl->AddText(S(W.silX0 + dx + silWm * 0.5f - 0.05f, W.silY0 + silHm + 0.06f), IM_COL32(150, 162, 182, 235), k ? "BACK" : "FRONT");
        }
    }
    if (!hasPattern || !hasView) {
        dl->PopClipRect();
        if (s.sel.empty()) {
            const ImVec2 savedPos = ImGui::GetCursorScreenPos();
            ImGui::SetCursorScreenPos(ImVec2(c0.x + 28.0f, c0.y + 32.0f));
            ImGui::BeginGroup();
            ImGui::TextColored(kColTextPrimary, "No active simulated garment in Wardrobe yet.");
            ImGui::TextColored(kColTextMuted, "Load a studio outfit or start a blank pattern to sync 2D & 3D:");
            if (ImGui::Button("Load Tee + Jeans##pwload0")) garment19::swapOutfit(e, ctx.body, {"jeans", "fitted_tee"});
            ImGui::SameLine();
            if (ImGui::Button("Load Blouse + Skirt##pwload1")) garment19::swapOutfit(e, ctx.body, {"revised_skirt", "blouse"});
            ImGui::SameLine();
            if (ImGui::Button("Load School Uniform##pwload2")) garment19::swapOutfit(e, ctx.body, {"school_uniform"});
            if (ImGui::Button("Load Saree (Nivi)##pwload3")) garment19::swapOutfit(e, ctx.body, {"saree_nivi"});
            ImGui::SameLine();
            if (ImGui::Button("New Blank Pattern##pwload4")) run(e, {{"op", "add_garment"}, {"style", "pattern"}, {"template", "blank"}});
            ImGui::EndGroup();
            ImGui::SetCursorScreenPos(savedPos);
        } else {
            dl->AddText(ImVec2(c0.x + 28, c0.y + 28), IM_COL32(175, 184, 200, 255),
                        "2D pattern unavailable for this garment.");
        }
    } else {
        const nlohmann::json& pat = s.view["pattern"];
        static const nlohmann::json kEmptyArr = nlohmann::json::array();
        const nlohmann::json& fabrics = (s.outfit.is_object() && s.outfit.contains("fabrics") && s.outfit["fabrics"].is_array()) ? s.outfit["fabrics"] : kEmptyArr;
        if (!editable) {
            const char* badge = "Parametric live pattern: drag or edit any piece to convert & refit 3D";
            const ImVec2 bts = ImGui::CalcTextSize(badge);
            dl->AddRectFilled(ImVec2(c0.x + 24, c0.y + 24), ImVec2(c0.x + 38 + bts.x, c0.y + 44), IM_COL32(22, 34, 48, 225), 5.0f);
            dl->AddText(ImVec2(c0.x + 31, c0.y + 27), IM_COL32(138, 202, 248, 255), badge);
        }

        const ImVec2 mw = Wd(io.MousePos);
        const float pickR = 8.0f / W.scale;
        // hit tests: vertex & edge (on active garment), piece (across ALL visible outfit garments!)
        uint64_t hv = 0, hvP = 0;
        EdgeRef he;
        float heT = 0.0f, bv = pickR, be = pickR * 0.9f;
        uint64_t hp = 0;
        std::string hpInst;
        for (const auto& p : pieces) {
            const nlohmann::json& gv = *p.view;
            const nlohmann::json& ggeo = gv["edge_geometry"];
            const std::string pk = std::to_string(p.id);
            if (p.activeGarment) {
                if (W.tool == EditPoint)
                    for (const auto& vx : (*p.pc)["vertices"]) {
                        const float d = std::hypot(vx["p"][0].get<float>() + p.dx - mw.x, vx["p"][1].get<float>() + p.dy - mw.y);
                        if (d < bv) { bv = d; hv = vx["id"].get<uint64_t>(); hvP = p.id; }
                    }
                if (ggeo.contains(pk))
                    for (const auto& [ek, pts] : ggeo[pk].items()) {
                        float total = 0.0f;
                        for (size_t k = 0; k + 1 < pts.size(); ++k) total += std::hypot(pts[k + 1][0].get<float>() - pts[k][0].get<float>(), pts[k + 1][1].get<float>() - pts[k][1].get<float>());
                        float acc = 0.0f;
                        for (size_t k = 0; k + 1 < pts.size(); ++k) {
                            const ImVec2 a(pts[k][0].get<float>() + p.dx, pts[k][1].get<float>() + p.dy);
                            const ImVec2 b(pts[k + 1][0].get<float>() + p.dx, pts[k + 1][1].get<float>() + p.dy);
                            const float vx = b.x - a.x, vy = b.y - a.y, l2 = std::max(vx * vx + vy * vy, 1e-12f), l = std::sqrt(l2);
                            const float t = std::clamp(((mw.x - a.x) * vx + (mw.y - a.y) * vy) / l2, 0.0f, 1.0f);
                            const float d = std::hypot(a.x + t * vx - mw.x, a.y + t * vy - mw.y);
                            if (d < be) { be = d; he = {p.id, std::stoull(ek)}; heT = total > 0 ? (acc + t * l) / total : 0.5f; }
                            acc += l;
                        }
                    }
            }
            if (pointInPoly(p.outlineW, mw)) { hp = p.id; hpInst = p.instId; }
        }
        if (!hov) { hv = 0; he = {}; hp = 0; hpInst.clear(); }

        // sewing check of the active garment: seam status, suggested partners of the first Segment Sewing edge
        const nlohmann::json& rep = sewReport(e, s.sel);
        std::map<uint64_t, std::string> seamStatus;
        std::set<std::pair<uint64_t, uint64_t>> suggestPartner;
        if (rep.value("ok", false)) {
            for (const auto& sm : rep["seams"]) seamStatus[sm["id"].get<uint64_t>()] = sm.value("status", std::string());
            if (W.sewA.piece)
                for (const auto& sg : rep["suggestions"]) {
                    const std::pair<uint64_t, uint64_t> ea{sg["a"]["piece"].get<uint64_t>(), sg["a"]["edge"].get<uint64_t>()};
                    const std::pair<uint64_t, uint64_t> eb{sg["b"]["piece"].get<uint64_t>(), sg["b"]["edge"].get<uint64_t>()};
                    if (ea == std::make_pair(W.sewA.piece, W.sewA.edge)) suggestPartner.insert(eb);
                    if (eb == std::make_pair(W.sewA.piece, W.sewA.edge)) suggestPartner.insert(ea);
                }
        }
        std::map<std::pair<uint64_t, uint64_t>, std::pair<ImVec2, float>> edgeMid;   // active garment: screen midpoint, length (m)
        std::map<uint64_t, std::vector<ImVec2>> seamMids;                            // active garment: seam id -> both edge midpoints
        std::map<uint64_t, int> seamNumber;
        uint64_t hovSeam = 0;

        // ---- draw all visible pieces ----
        for (const auto& p : pieces) {
            const nlohmann::json& gv = *p.view;
            const nlohmann::json& gpat = gv["pattern"];
            const nlohmann::json& ggeo = gv["edge_geometry"];
            std::map<std::pair<uint64_t, uint64_t>, int> seamOf;
            for (size_t i = 0; i < gpat["seams"].size(); ++i) {
                const auto& sm = gpat["seams"][i];
                seamOf[{sm["a"]["piece"].get<uint64_t>(), sm["a"]["edge"].get<uint64_t>()}] = int(i);
                seamOf[{sm["b"]["piece"].get<uint64_t>(), sm["b"]["edge"].get<uint64_t>()}] = int(i);
            }
            const bool sel = p.activeGarment && s.piece == p.id;
            const bool hovThis = (hp == p.id && hpInst == p.instId);
            std::vector<ImVec2> poly;
            ImVec2 shift(0, 0);
            if (W.dragPiece && sel) shift = ImVec2(io.MousePos.x - W.dragStart.x, io.MousePos.y - W.dragStart.y);
            for (const auto& q : p.outlineW) { ImVec2 sp = S(q.x, q.y); poly.push_back(ImVec2(sp.x + shift.x, sp.y + shift.y)); }
            if (poly.size() >= 3) {
                if (sel) dl->AddPolyline(poly.data(), int(poly.size()), IM_COL32(90, 170, 240, 130), ImDrawFlags_Closed, 7.0f);
                const int fillA = p.activeGarment ? (hovThis ? 195 : 155) : (hovThis ? 145 : 95);
                dl->AddConcavePolyFilled(poly.data(), int(poly.size()), fabricU32(fabrics, (*p.pc).value("fabricId", std::string()), fillA));
            }
            // grainline indicator (vertical arrow inside piece)
            {
                const float gcx = 0.5f * (p.bminx + p.bmaxx), gcy = 0.5f * (p.bminy + p.bmaxy);
                const float gHalf = 0.28f * std::max(0.02f, p.bmaxy - p.bminy);   // grainline: double arrow along the warp
                if (gHalf * W.scale > 12.0f) {
                    const ImU32 gc = IM_COL32(225, 232, 244, p.activeGarment ? 150 : 90);
                    const ImVec2 ga = S(gcx, gcy - gHalf), gb = S(gcx, gcy + gHalf);
                    const ImVec2 a(ga.x + shift.x, ga.y + shift.y), b(gb.x + shift.x, gb.y + shift.y);
                    dl->AddLine(a, b, gc, 1.2f);
                    dl->AddTriangleFilled(b, ImVec2(b.x - 4.0f, b.y + 8.0f), ImVec2(b.x + 4.0f, b.y + 8.0f), gc);
                    dl->AddTriangleFilled(a, ImVec2(a.x - 4.0f, a.y - 8.0f), ImVec2(a.x + 4.0f, a.y - 8.0f), gc);
                }
            }
            const std::string pk = std::to_string(p.id);
            for (const auto& ed : (*p.pc)["edges"]) {
                const uint64_t eid = ed["id"].get<uint64_t>();
                const std::string ek = std::to_string(eid);
                if (!ggeo.contains(pk) || !ggeo[pk].contains(ek)) continue;
                const auto& pts = ggeo[pk][ek];
                std::vector<ImVec2> sp;
                for (const auto& q : pts) {
                    ImVec2 a = S(q[0].get<float>() + p.dx, q[1].get<float>() + p.dy);
                    sp.push_back(ImVec2(a.x + shift.x, a.y + shift.y));
                }
                if (p.activeGarment && W.dragCurve && W.curveEdge.piece == p.id && W.curveEdge.edge == eid && sp.size() >= 2) {
                    const ImVec2 a = sp.front(), b = sp.back();
                    const ImVec2 dd(io.MousePos.x - W.dragStart.x, io.MousePos.y - W.dragStart.y);
                    const ImVec2 c1 = S(W.curveC1.x + p.dx, W.curveC1.y + p.dy), c2 = S(W.curveC2.x + p.dx, W.curveC2.y + p.dy);
                    sp.clear();
                    for (int k = 0; k <= 24; ++k) {
                        const float t = k / 24.0f, u = 1 - t;
                        const ImVec2 q1(c1.x + dd.x / 0.75f, c1.y + dd.y / 0.75f), q2(c2.x + dd.x / 0.75f, c2.y + dd.y / 0.75f);
                        sp.push_back(ImVec2(u * u * u * a.x + 3 * u * u * t * q1.x + 3 * u * t * t * q2.x + t * t * t * b.x,
                                            u * u * u * a.y + 3 * u * u * t * q1.y + 3 * u * t * t * q2.y + t * t * t * b.y));
                    }
                }
                auto it = seamOf.find({p.id, eid});
                const bool sewnE = it != seamOf.end();
                const bool sewn = sewnE && W.showSeams;
                const uint64_t sid = sewnE ? gpat["seams"][size_t(it->second)]["id"].get<uint64_t>() : 0;
                std::string stat;
                if (p.activeGarment && sid) { auto ss = seamStatus.find(sid); if (ss != seamStatus.end()) stat = ss->second; }
                const bool problem = W.checkSew && (stat == "mismatch" || stat == "too_long");
                const bool missing = W.checkSew && p.activeGarment && !sewnE && !ed.value("band", false) && !sewing::isOpeningName(ed.value("name", std::string()));
                const bool selSeamE = p.activeGarment && sid && sid == W.selSeam;
                const bool suggested = p.activeGarment && W.tool == Sew && W.sewA.piece && suggestPartner.count({p.id, eid});
                const bool isSelE = p.activeGarment && s.edgeA.piece == p.id && s.edgeA.edge == eid;
                const bool isHov = p.activeGarment && he.piece == p.id && he.edge == eid && hv == 0 && W.tool != Select;
                const bool isSewA = p.activeGarment && W.sewA.piece == p.id && W.sewA.edge == eid;
                if (p.activeGarment && sid && he.piece == p.id && he.edge == eid) hovSeam = sid;
                ImU32 col = p.activeGarment ? IM_COL32(170, 178, 192, 255) : IM_COL32(125, 134, 148, 200);
                float th = p.activeGarment ? 1.5f : 1.1f;
                if (sewn) { col = kSeamPal[it->second % 12]; th = p.activeGarment ? 2.6f : 1.7f; }
                if (ed.value("band", false)) col = IM_COL32(220, 150, 40, 255);
                if (selSeamE) { dl->AddPolyline(sp.data(), int(sp.size()), IM_COL32(255, 255, 255, 80), 0, 9.0f); th = 3.6f; }
                if (problem) dl->AddPolyline(sp.data(), int(sp.size()), IM_COL32(235, 70, 60, 120), 0, 7.0f);
                if (suggested) dl->AddPolyline(sp.data(), int(sp.size()), IM_COL32(70, 200, 120, 150), 0, 9.0f);
                if (isHov || isSelE || isSewA) { col = isSewA ? IM_COL32(255, 60, 200, 255) : IM_COL32(20, 120, 230, 255); th = 3.4f; }
                dl->AddPolyline(sp.data(), int(sp.size()), col, 0, th);
                if (missing && !(isHov || isSelE || isSewA))
                    for (size_t k = 0; k + 1 < sp.size(); ++k) dashedLine(dl, sp[k], sp[k + 1], IM_COL32(240, 170, 40, 255), 2.2f, 5.0f);
                if (p.activeGarment && sp.size() >= 2) {
                    const size_t hh = sp.size() / 2;
                    const ImVec2 mid = sp.size() % 2 ? sp[hh] : ImVec2(0.5f * (sp[hh - 1].x + sp[hh].x), 0.5f * (sp[hh - 1].y + sp[hh].y));
                    edgeMid[{p.id, eid}] = {mid, ed.value("length_m", 0.0f)};
                    if (sid) { seamMids[sid].push_back(mid); seamNumber[sid] = it->second + 1; }
                    if (sewn) {   // seam number on both of its edges, red ring when its lengths do not match
                        char nb[8];
                        std::snprintf(nb, sizeof nb, "%d", it->second + 1);
                        const ImVec2 ts = ImGui::CalcTextSize(nb);
                        const float r = std::max(7.0f, ts.x * 0.5f + 4.0f);
                        dl->AddCircleFilled(mid, r, col, 16);
                        if (problem) dl->AddCircle(mid, r + 2.5f, IM_COL32(235, 70, 60, 255), 16, 2.2f);
                        dl->AddText(ImVec2(mid.x - ts.x * 0.5f, mid.y - ts.y * 0.5f), IM_COL32(14, 16, 22, 255), nb);
                    }
                }
                for (const auto& nt : ed["notches"]) {
                    const float t = nt.get<float>();
                    const size_t k = std::min(sp.size() - 2, size_t(t * (sp.size() - 1)));
                    const float f = t * (sp.size() - 1) - k;
                    const ImVec2 a = sp[k], b = sp[k + 1], m(a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f);
                    const float l = std::max(1e-3f, std::hypot(b.x - a.x, b.y - a.y));
                    dl->AddLine(m, ImVec2(m.x + (b.y - a.y) / l * 9, m.y - (b.x - a.x) / l * 9), IM_COL32(235, 240, 248, 240), 2.0f);
                }
                if (p.activeGarment && ((W.showLen && (isHov || isSelE)) || (W.showLen && s.piece == p.id && W.tool == Select))) {
                    char b[48];
                    auto sit = seamOf.find({p.id, eid});
                    if (sit != seamOf.end()) {
                        const auto& sm = gpat["seams"][size_t(sit->second)];
                        std::snprintf(b, sizeof(b), "%.1f / %.1f cm", sm.value("length_a_m", 0.0f) * 100, sm.value("length_b_m", 0.0f) * 100);
                    } else std::snprintf(b, sizeof(b), "%.1f cm", ed.value("length_m", 0.0f) * 100.0f);
                    const size_t hh = sp.size() / 2;
                    const ImVec2 m = sp.size() % 2 ? sp[hh] : ImVec2(0.5f * (sp[hh - 1].x + sp[hh].x), 0.5f * (sp[hh - 1].y + sp[hh].y));
                    const ImVec2 ts = ImGui::CalcTextSize(b);
                    dl->AddRectFilled(ImVec2(m.x + 4, m.y - 9), ImVec2(m.x + 10 + ts.x, m.y + 9), IM_COL32(18, 21, 28, 230), 3.0f);
                    dl->AddText(ImVec2(m.x + 7, m.y - 7), sewn ? col : IM_COL32(225, 232, 244, 255), b);
                }
            }
            if (gv.contains("internal_lines") && gv["internal_lines"].contains(pk))
                for (const auto& ln : gv["internal_lines"][pk]) {
                    std::vector<ImVec2> sp;
                    for (const auto& q : ln["points"]) { ImVec2 a = S(q[0].get<float>() + p.dx, q[1].get<float>() + p.dy); sp.push_back(ImVec2(a.x + shift.x, a.y + shift.y)); }
                    const std::string ty = ln.value("type", std::string("marking"));
                    const ImU32 lc = ty == "fold" ? IM_COL32(40, 120, 200, 255) : (ty == "dart" ? IM_COL32(200, 60, 60, 255) : IM_COL32(95, 102, 115, 220));
                    if (ty == "fold" || ty == "marking") {
                        for (size_t k = 0; k + 1 < sp.size(); ++k)
                            for (int j = 0; j < 20; j += 2)
                                dl->AddLine(ImVec2(sp[k].x + (sp[k + 1].x - sp[k].x) * j / 20.0f, sp[k].y + (sp[k + 1].y - sp[k].y) * j / 20.0f),
                                            ImVec2(sp[k].x + (sp[k + 1].x - sp[k].x) * (j + 1) / 20.0f, sp[k].y + (sp[k + 1].y - sp[k].y) * (j + 1) / 20.0f), lc, 1.4f);
                    } else dl->AddPolyline(sp.data(), int(sp.size()), lc, 0, 1.6f);
                }
            if (p.activeGarment && (W.tool == EditPoint || W.tool == AddPoint))
                for (const auto& vx : (*p.pc)["vertices"]) {
                    const uint64_t vid = vx["id"].get<uint64_t>();
                    ImVec2 sp = S(vx["p"][0].get<float>() + p.dx, vx["p"][1].get<float>() + p.dy);
                    if (W.dragVertex && s.vertex == vid && s.piece == p.id) sp = ImVec2(sp.x + io.MousePos.x - W.dragStart.x, sp.y + io.MousePos.y - W.dragStart.y);
                    sp.x += shift.x; sp.y += shift.y;
                    const bool on = (hv == vid && hvP == p.id) || (s.vertex == vid && s.piece == p.id);
                    dl->AddRectFilled(ImVec2(sp.x - 3.5f, sp.y - 3.5f), ImVec2(sp.x + 3.5f, sp.y + 3.5f), on ? IM_COL32(20, 120, 230, 255) : IM_COL32(255, 255, 255, 255));
                    dl->AddRect(ImVec2(sp.x - 3.5f, sp.y - 3.5f), ImVec2(sp.x + 3.5f, sp.y + 3.5f), IM_COL32(40, 44, 50, 255));
                    uiProbeRect("patvertex:" + std::to_string(p.id) + ":" + std::to_string(vid), sp.x - 4, sp.y - 4, sp.x + 4, sp.y + 4);
                }
            const ImVec2 c = S(0.5f * (p.bminx + p.bmaxx), 0.5f * (p.bminy + p.bmaxy));
            const std::string nm = (*p.pc).value("name", std::string());
            const ImVec2 ts = ImGui::CalcTextSize(nm.c_str());
            dl->AddRectFilled(ImVec2(c.x - ts.x * 0.5f - 5.0f + shift.x, c.y - ts.y * 0.5f - 2.0f + shift.y),
                              ImVec2(c.x + ts.x * 0.5f + 5.0f + shift.x, c.y + ts.y * 0.5f + 2.0f + shift.y),
                              p.activeGarment ? IM_COL32(16, 19, 25, 205) : IM_COL32(20, 24, 32, 160), 4.0f);
            dl->AddText(ImVec2(c.x - ts.x * 0.5f + shift.x, c.y - ts.y * 0.5f + shift.y),
                        p.activeGarment ? IM_COL32(238, 242, 248, 255) : IM_COL32(180, 188, 202, 220), nm.c_str());
            if (p.activeGarment && (p.bmaxy - p.bminy) * W.scale > 60.0f) {   // finished size under the name
                char dim[40];
                std::snprintf(dim, sizeof dim, "%.0f x %.0f cm", (p.bmaxx - p.bminx) * 100.0f, (p.bmaxy - p.bminy) * 100.0f);
                const ImVec2 ds = ImGui::CalcTextSize(dim);
                dl->AddText(ImVec2(c.x - ds.x * 0.5f + shift.x, c.y + ts.y * 0.5f + 3.0f + shift.y), IM_COL32(160, 170, 188, 220), dim);
            }
            if (p.activeGarment) uiProbeRect("patpiece:" + nm, c.x - 6, c.y - 6, c.x + 6, c.y + 6);
            if (p.activeGarment && ggeo.contains(pk))
                for (const auto& [ek, pts] : ggeo[pk].items()) {
                    const size_t n = pts.size(), h = n / 2;
                    const float mx = n % 2 ? pts[h][0].get<float>() : 0.5f * (pts[h - 1][0].get<float>() + pts[h][0].get<float>());
                    const float my = n % 2 ? pts[h][1].get<float>() : 0.5f * (pts[h - 1][1].get<float>() + pts[h][1].get<float>());
                    const ImVec2 q = S(mx + p.dx, my + p.dy);
                    uiProbeRect("patedge:" + nm + ":" + ek, q.x - 4, q.y - 4, q.x + 4, q.y + 4);
                }
        }
        // connector of the selected or hovered seam (CLO / MD show which two edges are sewn together)
        for (const uint64_t sid : {W.selSeam, hovSeam}) {
            auto it = seamMids.find(sid);
            if (!sid || it == seamMids.end() || it->second.size() < 2) continue;
            const ImVec2 a = it->second[0], b = it->second[1];
            const std::string st = seamStatus.count(sid) ? seamStatus[sid] : std::string("matched");
            const ImU32 cc = statusColour(st);
            dashedLine(dl, a, b, cc, 2.0f, 7.0f);
            dl->AddCircleFilled(a, 3.5f, cc);
            dl->AddCircleFilled(b, 3.5f, cc);
            if (rep.value("ok", false))
                for (const auto& sm : rep["seams"])
                    if (sm["id"].get<uint64_t>() == sid) {
                        char lb[96];
                        std::snprintf(lb, sizeof lb, "Seam %d  %.1f / %.1f cm  %s", seamNumber[sid], sm.value("length_a_m", 0.0f) * 100.0f,
                                      sm.value("length_b_m", 0.0f) * 100.0f, st.c_str());
                        const ImVec2 m(0.5f * (a.x + b.x), 0.5f * (a.y + b.y)), ls = ImGui::CalcTextSize(lb);
                        dl->AddRectFilled(ImVec2(m.x - ls.x * 0.5f - 6, m.y - 11), ImVec2(m.x + ls.x * 0.5f + 6, m.y + 11), IM_COL32(16, 19, 25, 235), 5.0f);
                        dl->AddRect(ImVec2(m.x - ls.x * 0.5f - 6, m.y - 11), ImVec2(m.x + ls.x * 0.5f + 6, m.y + 11), cc, 5.0f);
                        dl->AddText(ImVec2(m.x - ls.x * 0.5f, m.y - 8), IM_COL32(232, 238, 248, 255), lb);
                    }
        }
        // Segment Sewing preview: the first edge joined to the mouse or to the edge under it, with both lengths
        if (W.tool == Sew && W.sewA.piece) {
            auto ia = edgeMid.find({W.sewA.piece, W.sewA.edge});
            if (ia != edgeMid.end()) {
                auto ib = (he.piece && !(he.piece == W.sewA.piece && he.edge == W.sewA.edge)) ? edgeMid.find({he.piece, he.edge}) : edgeMid.end();
                const ImVec2 a = ia->second.first, b = ib != edgeMid.end() ? ib->second.first : io.MousePos;
                ImU32 cc = IM_COL32(255, 60, 200, 255);
                char lb[96] = "";
                if (ib != edgeMid.end()) {
                    const float la = ia->second.second, lbm = ib->second.second, lo = std::min(la, lbm), hi = std::max(la, lbm);
                    const float ratio = lo > 1e-6f ? hi / lo : 99.0f;
                    cc = hi - lo <= sewing::kMatchToleranceM ? statusColour("matched")
                       : ratio <= sewing::kEaseRatio ? statusColour("eased")
                       : (W.sewGather && ratio <= sewing::kMaxGatherRatio) ? statusColour("gathered") : statusColour("mismatch");
                    std::snprintf(lb, sizeof lb, "%.1f cm  to  %.1f cm   (%+.0f mm)%s", la * 100.0f, lbm * 100.0f, (lbm - la) * 1000.0f,
                                  W.sewGather ? "  gathered" : "");
                }
                dashedLine(dl, a, b, cc, 2.2f, 7.0f);
                dl->AddCircleFilled(a, 4.0f, cc);
                if (lb[0]) {
                    const ImVec2 ls = ImGui::CalcTextSize(lb), m(io.MousePos.x + 14.0f, io.MousePos.y + 14.0f);
                    dl->AddRectFilled(ImVec2(m.x - 5, m.y - 3), ImVec2(m.x + ls.x + 5, m.y + ls.y + 3), IM_COL32(16, 19, 25, 235), 5.0f);
                    dl->AddRect(ImVec2(m.x - 5, m.y - 3), ImVec2(m.x + ls.x + 5, m.y + ls.y + 3), cc, 5.0f);
                    dl->AddText(m, IM_COL32(232, 238, 248, 255), lb);
                }
            }
        }
        // in-progress polygon / internal line / rectangle
        if (!W.polyPts.empty()) {
            std::vector<ImVec2> sp;
            for (const auto& q : W.polyPts) sp.push_back(S(q.x, q.y));
            sp.push_back(io.MousePos);
            dl->AddPolyline(sp.data(), int(sp.size()), IM_COL32(20, 120, 230, 255), 0, 1.8f);
            for (const auto& q : sp) dl->AddCircleFilled(q, 3.0f, IM_COL32(20, 120, 230, 255));
        }
        if (W.dragRect) dl->AddRect(S(W.rectStartW.x, W.rectStartW.y), io.MousePos, IM_COL32(20, 120, 230, 255), 0, 0, 1.8f);
        dl->PopClipRect();

        // ---- interaction ----
        const bool click = hov && ImGui::IsMouseClicked(0), dbl = hov && ImGui::IsMouseDoubleClicked(0);
        if (click && hp && !hpInst.empty() && hpInst != s.sel) {
            s.sel = hpInst; s.viewFor.clear();
            garment19::refresh(e);
            W.lastSelId = s.sel;
            s.piece = hp; s.vertex = 0; s.edgeA = s.edgeB = {};
        }
        auto pieceOff = [&](uint64_t id) {
            for (const auto& p : pieces) if (p.activeGarment && p.id == id) return ImVec2(p.dx, p.dy);
            return ImVec2(0.0f, 0.0f);
        };
        switch (W.tool) {
            case Select:
                if (click) {
                    s.piece = hp; s.vertex = 0; s.edgeA = s.edgeB = {};
                    if (hp && W.layout == 1) { W.dragPiece = true; W.dragStart = io.MousePos; }   // arranging happens on the avatar
                }
                if (W.dragPiece && !ImGui::IsMouseDown(0)) {
                    W.dragPiece = false;
                    const float dx = (io.MousePos.x - W.dragStart.x) / W.scale, dy = -(io.MousePos.y - W.dragStart.y) / W.scale;
                    if (std::abs(dx) + std::abs(dy) > 0.002f) gcmd({{"op", "translate_piece"}, {"piece", s.piece}, {"offset", {dx, dy}}});
                }
                break;
            case EditPoint:
                if (click) {
                    if (hv) {
                        s.piece = hvP; s.vertex = hv; W.dragVertex = true; W.dragStart = io.MousePos;
                        for (const auto& p : pieces) if (p.activeGarment && p.id == hvP) for (const auto& vx : (*p.pc)["vertices"])
                            if (vx["id"].get<uint64_t>() == hv) { s.dragStartP[0] = vx["p"][0]; s.dragStartP[1] = vx["p"][1]; }
                    } else if (he.piece) {
                        s.piece = he.piece; s.edgeA = he; s.vertex = 0;
                        W.selSeam = hovSeam;
                    }
                    else { s.vertex = 0; s.edgeA = {}; }
                }
                if (W.dragVertex && !ImGui::IsMouseDown(0)) {
                    W.dragVertex = false;
                    const float dx = (io.MousePos.x - W.dragStart.x) / W.scale, dy = -(io.MousePos.y - W.dragStart.y) / W.scale;
                    if (std::abs(dx) + std::abs(dy) > 0.001f)
                        gcmd({{"op", "move_vertex"}, {"piece", s.piece}, {"vertex", s.vertex}, {"to", {s.dragStartP[0] + dx, s.dragStartP[1] + dy}}});
                }
                break;
            case AddPoint:
                if (click && he.piece) gcmd({{"op", "insert_vertex"}, {"piece", he.piece}, {"edge", he.edge}, {"t", std::clamp(heT, 0.05f, 0.95f)}});
                break;
            case Curve:
                if (dbl && he.piece) { gcmd({{"op", "set_edge_curve"}, {"piece", he.piece}, {"edge", he.edge}, {"controls", nullptr}}); break; }
                if (click && he.piece) {
                    for (const auto& p : pieces) if (p.activeGarment && p.id == he.piece) {
                        const auto& pc = *p.pc;
                        for (const auto& ed : pc["edges"]) if (ed["id"].get<uint64_t>() == he.edge) {
                            ImVec2 a, b;
                            for (const auto& vx : pc["vertices"]) {
                                if (vx["id"].get<uint64_t>() == ed.value("from", 0ull)) a = ImVec2(vx["p"][0].get<float>(), vx["p"][1].get<float>());
                                if (vx["id"].get<uint64_t>() == ed.value("to", 0ull)) b = ImVec2(vx["p"][0].get<float>(), vx["p"][1].get<float>());
                            }
                            if (ed.value("curved", false) && ed.contains("c1")) {
                                W.curveC1 = ImVec2(ed["c1"][0].get<float>(), ed["c1"][1].get<float>());
                                W.curveC2 = ImVec2(ed["c2"][0].get<float>(), ed["c2"][1].get<float>());
                            } else {
                                W.curveC1 = ImVec2(a.x + (b.x - a.x) / 3, a.y + (b.y - a.y) / 3);
                                W.curveC2 = ImVec2(a.x + 2 * (b.x - a.x) / 3, a.y + 2 * (b.y - a.y) / 3);
                            }
                        }
                    }
                    W.curveEdge = he; W.dragCurve = true; W.dragStart = io.MousePos;
                }
                if (W.dragCurve && !ImGui::IsMouseDown(0)) {
                    W.dragCurve = false;
                    const float dx = (io.MousePos.x - W.dragStart.x) / W.scale / 0.75f, dy = -(io.MousePos.y - W.dragStart.y) / W.scale / 0.75f;
                    if (std::abs(dx) + std::abs(dy) > 0.002f)
                        gcmd({{"op", "set_edge_curve"}, {"piece", W.curveEdge.piece}, {"edge", W.curveEdge.edge},
                              {"controls", {{W.curveC1.x + dx, W.curveC1.y + dy}, {W.curveC2.x + dx, W.curveC2.y + dy}}}});
                }
                break;
            case Sew:
                if (click && he.piece) {
                    if (!W.sewA.piece) W.sewA = he;
                    else if (!(W.sewA.piece == he.piece && W.sewA.edge == he.edge)) {
                        nlohmann::json add = {{"op", "add_seam"}, {"a", {{"piece", W.sewA.piece}, {"edge", W.sewA.edge}}}, {"b", {{"piece", he.piece}, {"edge", he.edge}}}};
                        if (W.sewGather) add["gather"] = true;
                        gcmd(add);
                        W.sewA = {};
                    }
                } else if (click) W.sewA = {};
                break;
            case Notch:
                if (click && he.piece) gcmd({{"op", "add_notch"}, {"piece", he.piece}, {"edge", he.edge}, {"t", std::clamp(heT, 0.02f, 0.98f)}});
                break;
            case Line: {
                static const char* types[] = {"dart", "fold", "pleat", "marking"};
                if (click && (s.piece || hp)) {
                    if (W.polyPts.empty() && hp) s.piece = hp;
                    if (!dbl) W.polyPts.push_back(ImVec2(mw.x, mw.y));
                }
                if ((dbl || ImGui::IsKeyPressed(ImGuiKey_Enter)) && W.polyPts.size() >= 2 && s.piece) {
                    const ImVec2 off = pieceOff(s.piece);
                    nlohmann::json pts = nlohmann::json::array();
                    for (const auto& q : W.polyPts) pts.push_back({q.x - off.x, q.y - off.y});
                    gcmd({{"op", "add_internal_line"}, {"piece", s.piece}, {"type", types[W.lineType]}, {"points", pts}});
                    W.polyPts.clear();
                }
                break;
            }
            case Rect:
                if (click) { W.dragRect = true; W.rectStartW = mw; }
                if (W.dragRect && !ImGui::IsMouseDown(0)) {
                    W.dragRect = false;
                    float x0 = std::min(W.rectStartW.x, mw.x), x1 = std::max(W.rectStartW.x, mw.x), y0 = std::min(W.rectStartW.y, mw.y), y1 = std::max(W.rectStartW.y, mw.y);
                    const bool back = W.layout == 1 && x0 > W.backDx - 0.1f;
                    if (back) { x0 -= W.backDx; x1 -= W.backDx; }
                    if (W.layout == 0) {   // the table is display only: a new piece starts centred at chest height
                        const float w = x1 - x0, h = y1 - y0;
                        x0 = -0.5f * w; x1 = 0.5f * w; y0 = 1.0f; y1 = 1.0f + h;
                    }
                    if (x1 - x0 >= 0.02f && y1 - y0 >= 0.02f) {
                        const std::string targetInst = ensureEditableInst();
                        const nlohmann::json r = targetInst.empty() ? nlohmann::json{{"ok", false}, {"error", "No editable garment"}}
                            : e.command({{"op", "garment_command"}, {"instance", targetInst},
                                         {"command", {{"op", "add_piece"}, {"name", "Rectangle " + std::to_string(pat["pieces"].size() + 1)},
                                                      {"width", x1 - x0}, {"height", y1 - y0}, {"origin", {x0, y0}}}}});
                        s.msg = r.value("ok", false) ? "Added a rectangle piece" : r.value("error", std::string());
                        s.msgErr = !r.value("ok", false);
                        if (r.value("ok", false) && back && r.contains("created") && r["created"].contains("piece"))
                            gcmd({{"op", "set_placement"}, {"piece", r["created"]["piece"]}, {"back", true}});
                        W.multiViewsVersion = ~0ull;
                    }
                }
                break;
            case Poly:
                if (click && !dbl) W.polyPts.push_back(mw);
                if ((dbl || ImGui::IsKeyPressed(ImGuiKey_Enter)) && W.polyPts.size() >= 3) {
                    const bool back = W.layout == 1 && W.polyPts[0].x > W.backDx - 0.1f;
                    float ox = back ? W.backDx : 0.0f, oy = 0.0f;
                    if (W.layout == 0) {   // centred at chest height, as for rectangles
                        float mnx = 1e9f, mxx = -1e9f, mny = 1e9f;
                        for (const auto& q : W.polyPts) { mnx = std::min(mnx, q.x); mxx = std::max(mxx, q.x); mny = std::min(mny, q.y); }
                        ox = 0.5f * (mnx + mxx); oy = mny - 1.0f;
                    }
                    nlohmann::json pts = nlohmann::json::array();
                    for (const auto& q : W.polyPts) pts.push_back({q.x - ox, q.y - oy});
                    const std::string targetInst = ensureEditableInst();
                    const nlohmann::json r = targetInst.empty() ? nlohmann::json{{"ok", false}, {"error", "No editable garment"}}
                        : e.command({{"op", "garment_command"}, {"instance", targetInst},
                                     {"command", {{"op", "add_piece"}, {"name", "Piece " + std::to_string(pat["pieces"].size() + 1)}, {"shape", "polygon"}, {"points", pts}}}});
                    s.msg = r.value("ok", false) ? "Added a polygon piece" : r.value("error", std::string());
                    s.msgErr = !r.value("ok", false);
                    if (r.value("ok", false) && back && r.contains("created") && r["created"].contains("piece"))
                        gcmd({{"op", "set_placement"}, {"piece", r["created"]["piece"]}, {"back", true}});
                    W.polyPts.clear();
                    W.multiViewsVersion = ~0ull;
                }
                break;
            default: break;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) { W.polyPts.clear(); W.sewA = {}; W.dragRect = false; }
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !io.WantTextInput) {
            for (int t = 0; t < ToolCount; ++t) if (ImGui::IsKeyPressed(kTools[t].k) && !io.KeyCtrl) { W.tool = t; W.polyPts.clear(); W.sewA = {}; }
            if (ImGui::IsKeyPressed(ImGuiKey_F)) W.scale = 0.0f;
            if (ImGui::IsKeyPressed(ImGuiKey_Delete) && s.piece && W.tool == Select) { gcmd({{"op", "delete_piece"}, {"piece", s.piece}}); s.piece = 0; }
        }
        // top & left CAD centimetre rulers + dark hint pill
        dl->AddRectFilled(c0, ImVec2(c0.x + canvasW, c0.y + 18.0f), IM_COL32(28, 32, 40, 240));
        dl->AddRectFilled(c0, ImVec2(c0.x + 18.0f, c0.y + area.y), IM_COL32(28, 32, 40, 240));
        dl->AddLine(ImVec2(c0.x + 18.0f, c0.y + 18.0f), ImVec2(c0.x + canvasW, c0.y + 18.0f), IM_COL32(55, 62, 76, 255));
        dl->AddLine(ImVec2(c0.x + 18.0f, c0.y + 18.0f), ImVec2(c0.x + 18.0f, c0.y + area.y), IM_COL32(55, 62, 76, 255));
        const ImVec2 rw0 = Wd(c0), rw1 = Wd(ImVec2(c0.x + canvasW, c0.y + area.y));
        const int lblEvery = (0.1f * W.scale >= 7.5f) ? 5 : ((0.1f * W.scale >= 3.5f) ? 10 : 20);
        for (int i = int(std::floor(rw0.x * 10)); i <= int(std::ceil(rw1.x * 10)); ++i) {
            const float x = S(i * 0.1f, 0).x;
            if (x < c0.x + 20.0f || x > c0.x + canvasW) continue;
            const bool maj = (i % 5) == 0;
            dl->AddLine(ImVec2(x, c0.y + (maj ? 8.0f : 13.0f)), ImVec2(x, c0.y + 18.0f), IM_COL32(130, 140, 158, maj ? 220 : 120));
            if (i % lblEvery == 0) { char tb[16]; std::snprintf(tb, sizeof(tb), "%d", i * 10); dl->AddText(ImVec2(x + 2.0f, c0.y + 2.0f), IM_COL32(145, 155, 174, 210), tb); }
        }
        for (int i = int(std::floor(rw1.y * 10)); i <= int(std::ceil(rw0.y * 10)); ++i) {
            const float y = S(0, i * 0.1f).y;
            if (y < c0.y + 20.0f || y > c0.y + area.y) continue;
            const bool maj = (i % 5) == 0;
            dl->AddLine(ImVec2(c0.x + (maj ? 8.0f : 13.0f), y), ImVec2(c0.x + 18.0f, y), IM_COL32(130, 140, 158, maj ? 220 : 120));
        }
        const char* hint = W.tool == Sew && W.sewA.piece ? "Now click the edge to sew it to: green edges are suggested partners (Esc cancels)"
                         : (W.tool == Select && W.layout == 0) ? "Click a piece to select it; switch to On Avatar to drag pieces into place"
                         : kTools[W.tool].desc;
        const ImVec2 hts = ImGui::CalcTextSize(hint);
        dl->AddRectFilled(ImVec2(c0.x + 22, c0.y + area.y - 26), ImVec2(c0.x + 34 + hts.x, c0.y + area.y - 4), IM_COL32(18, 21, 28, 225), 5.0f);
        dl->AddText(ImVec2(c0.x + 28, c0.y + area.y - 22), IM_COL32(198, 208, 224, 255), hint);
    }

    // ---- Object Browser + Property Editor ----
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::BeginChild("##pwside", ImVec2(sideW, area.y), false);
    {
        static const ui20::Seg tabs[] = {{fbicon::kSwatchBook, "Fabric", "Fabric list", nullptr}, {fbicon::kLink, "Seams", "Seam list", nullptr},
                                         {fbicon::kLayers, "Pieces", "Pattern pieces", nullptr}};
        ui20::sectionTitle(fbicon::kListTree, "Object Browser", ctx.fontBold);
        ui20::segmented("##pwtabs", &W.browserTab, tabs, 3, 26.0f, std::floor((sideW - 4) / 3));
        ImGui::BeginChild("##pwbrowser", ImVec2(sideW, area.y * 0.42f), true);
        static const nlohmann::json kEmptyArr2 = nlohmann::json::array();
        const nlohmann::json& fabrics = (s.outfit.is_object() && s.outfit.contains("fabrics") && s.outfit["fabrics"].is_array()) ? s.outfit["fabrics"] : kEmptyArr2;
        const bool curHasPat = hasView && s.view.contains("pattern") && s.view["pattern"].is_object();
        if (W.browserTab == 0) {
            if (ui20::iconLabelButton(fbicon::kPlus, "Add##Add fabric", nullptr, "New fabric (cotton jersey preset; change it below)"))
                run(e, {{"op", "create_fabric"}, {"name", "Fabric " + std::to_string(fabrics.size() + 1)}, {"physicalPreset", "cotton_jersey"}});
            ImGui::SameLine();
            const bool canAssign = !W.selFabric.empty() && s.piece && curHasPat;
            if (ui20::iconLabelButton(fbicon::kCheck, "Assign##Assign fabric to piece", nullptr, "Assign the selected fabric to the selected piece", false,
                                      ImVec2(0, 0), canAssign))
                gcmd({{"op", "assign_fabric"}, {"fabric", W.selFabric}, {"piece", s.piece}});
            for (const auto& f : fabrics) {
                const std::string fid = f.value("id", std::string());
                ImGui::PushID(fid.c_str());
                const ImVec2 o = ImGui::GetCursorScreenPos();
                const bool on = W.selFabric == fid;
                if (ImGui::Selectable("##fab", on, 0, ImVec2(0, 30))) W.selFabric = fid;
                uiProbeNote("Fabric " + f.value("name", fid));
                ImDrawList* d = ImGui::GetWindowDrawList();
                d->AddRectFilled(ImVec2(o.x + 4, o.y + 3), ImVec2(o.x + 28, o.y + 27), fabricU32(fabrics, fid, 255), 3.0f);
                d->AddRect(ImVec2(o.x + 4, o.y + 3), ImVec2(o.x + 28, o.y + 27), IM_COL32(90, 96, 106, 255), 3.0f);
                d->AddText(ImVec2(o.x + 36, o.y + 7), kU32TextPrimary, f.value("name", fid).c_str());
                ImGui::PopID();
            }
        } else if (W.browserTab == 1 && curHasPat) {
            // Seams: the sewing check of this garment (numbers match the badges on the canvas), suggestions, unsewn edges
            const nlohmann::json& rep = sewReport(e, s.sel);
            auto sewBatch = [&](const std::vector<nlohmann::json>& inner, const char* what) {
                const std::string inst = ensureEditableInst();
                if (inst.empty() || inner.empty()) return;
                nlohmann::json list = nlohmann::json::array();
                for (const auto& c : inner) list.push_back({{"op", "garment_command"}, {"instance", inst}, {"command", c}});
                const nlohmann::json r = e.commands(list);
                s.msgErr = !r.value("ok", false);
                s.msg = s.msgErr ? r.value("error", std::string()) : std::string(what);
                W.multiViewsVersion = ~0ull;
            };
            auto endRef = [](const nlohmann::json& end) { return nlohmann::json{{"piece", end["piece"]}, {"edge", end["edge"]}}; };
            if (!rep.value("ok", false)) {
                ImGui::TextColored(kColTextMuted, "No sewing to check for this garment.");
            } else {
                const int problems = rep.value("problems", 0);
                ImGui::PushStyleColor(ImGuiCol_Text, problems ? kColWarn : kColTextMuted);
                ImGui::TextWrapped("%s", rep.value("summary", std::string()).c_str());
                ImGui::PopStyleColor();
                if (!editable) ImGui::TextColored(kColTextDisabled, "Drafted from a generator garment: sewing it converts it to an editable pattern.");
                if (!rep["suggestions"].empty()) {
                    ImGui::TextColored(ImVec4(0.45f, 0.82f, 0.55f, 1.0f), "%s Suggested seams", fbicon::kLink);
                    std::vector<nlohmann::json> all;
                    int k = 0;
                    for (const auto& sg : rep["suggestions"]) {
                        ImGui::PushID(1000 + k++);
                        const nlohmann::json add = {{"op", "add_seam"}, {"a", endRef(sg["a"])}, {"b", endRef(sg["b"])}};
                        all.push_back(add);
                        if (ui20::iconButton(fbicon::kPlus, "Sew suggested seam", nullptr, sg.value("reason", std::string()).c_str(), false, ui20::kDense))
                            sewBatch({add}, "Sewed a suggested seam");
                        ImGui::SameLine(0.0f, 6.0f);
                        ImGui::TextWrapped("%s %s + %s %s", sg["a"].value("piece_name", std::string()).c_str(), sg["a"].value("edge_name", std::string()).c_str(),
                                           sg["b"].value("piece_name", std::string()).c_str(), sg["b"].value("edge_name", std::string()).c_str());
                        ImGui::PopID();
                    }
                    if (ui20::iconLabelButton(fbicon::kCheck, "Sew all suggested##Sew all suggested seams", nullptr, "Sew every suggested seam (one undo step)"))
                        sewBatch(all, "Sewed the suggested seams");
                    ImGui::Separator();
                }
                for (const auto& sm : rep["seams"]) {
                    const uint64_t sid = sm["id"].get<uint64_t>();
                    const int num = sm.value("number", 0);
                    const std::string st = sm.value("status", std::string());
                    ImGui::PushID(int(sid));
                    const ImVec2 o = ImGui::GetCursorScreenPos();
                    const bool on = W.selSeam == sid;
                    if (ImGui::Selectable("##seam", on, 0, ImVec2(0, 36))) W.selSeam = on ? 0 : sid;
                    uiProbeNote("Seam " + std::to_string(num) + " " + st);
                    ImDrawList* d = ImGui::GetWindowDrawList();
                    char nb[8];
                    std::snprintf(nb, sizeof nb, "%d", num);
                    d->AddCircleFilled(ImVec2(o.x + 13, o.y + 18), 9.0f, kSeamPal[(num - 1 + 12) % 12], 16);
                    const ImVec2 ns = ImGui::CalcTextSize(nb);
                    d->AddText(ImVec2(o.x + 13 - ns.x * 0.5f, o.y + 18 - ns.y * 0.5f), IM_COL32(14, 16, 22, 255), nb);
                    const std::string line1 = sm["a"].value("piece_name", std::string()) + " " + sm["a"].value("edge_name", std::string()) +
                                              "  \xe2\x86\x94  " + sm["b"].value("piece_name", std::string()) + " " + sm["b"].value("edge_name", std::string());
                    d->AddText(ImVec2(o.x + 28, o.y + 2), kU32TextPrimary, line1.c_str());
                    char line2[96];
                    std::snprintf(line2, sizeof line2, "%.1f / %.1f cm   %s", sm.value("length_a_m", 0.0f) * 100.0f, sm.value("length_b_m", 0.0f) * 100.0f, st.c_str());
                    d->AddText(ImVec2(o.x + 28, o.y + 18), statusColour(st), line2);
                    if (on) {
                        if (sm.contains("advice")) { ImGui::PushStyleColor(ImGuiCol_Text, kColWarn); ImGui::TextWrapped("%s", sm.value("advice", std::string()).c_str()); ImGui::PopStyleColor(); }
                        if (ui20::iconLabelButton(fbicon::kUnlink, "Unsew##Unsew seam", nullptr, "Remove this seam")) {
                            sewBatch({{{"op", "remove_seam"}, {"seam", sid}}}, "Seam removed");
                            W.selSeam = 0;
                        }
                        ImGui::SameLine(0.0f, 4.0f);
                        const bool g = sm.value("gather", false);
                        if (ui20::iconLabelButton(fbicon::kRibbon, g ? "Not gathered##Seam gather" : "Gathered##Seam gather", nullptr,
                                                  "Gather the longer edge into the shorter one (up to 2.5 : 1)", g)) {
                            sewBatch({{{"op", "remove_seam"}, {"seam", sid}},
                                      {{"op", "add_seam"}, {"a", endRef(sm["a"])}, {"b", endRef(sm["b"])}, {"gather", !g}}},
                                     g ? "Seam no longer gathered" : "Seam gathered");
                            W.selSeam = 0;
                        }
                    }
                    ImGui::PopID();
                }
                if (!rep["unsewn"].empty()) {
                    char hdr[64];
                    std::snprintf(hdr, sizeof hdr, "Unsewn edges (%zu)##pwunsewn", rep["unsewn"].size());
                    if (ImGui::CollapsingHeader(hdr))
                        for (const auto& u : rep["unsewn"])
                            ImGui::TextColored(kColWarn, "%s %s  %.1f cm", u.value("piece_name", std::string()).c_str(), u.value("edge_name", std::string()).c_str(),
                                               u.value("length_m", 0.0f) * 100.0f);
                }
            }
        } else if (W.browserTab == 2 && curHasPat) {
            for (const auto& pc : s.view["pattern"]["pieces"]) {
                const uint64_t pid = pc["id"].get<uint64_t>();
                ImGui::PushID(int(pid));
                const ImVec2 o = ImGui::GetCursorScreenPos();
                if (ImGui::Selectable("##pc", s.piece == pid, 0, ImVec2(0, 24))) { s.piece = pid; W.tool = Select; }
                ImDrawList* d = ImGui::GetWindowDrawList();
                d->AddRectFilled(ImVec2(o.x + 4, o.y + 4), ImVec2(o.x + 20, o.y + 20), fabricU32(fabrics, pc.value("fabricId", std::string()), 255), 2.0f);
                char b[96];
                std::snprintf(b, sizeof(b), "%s  (%s, %.0f cm\xc2\xb2)", jval(pc, "name", std::string()).c_str(),
                              (pc.contains("placement") && jval(pc["placement"], "back", false)) ? "back" : "front", jval(pc, "area_m2", 0.0f) * 1e4f);
                d->AddText(ImVec2(o.x + 28, o.y + 4), kU32TextPrimary, b);
                ImGui::PopID();
            }
        }
        ImGui::EndChild();

        ui20::sectionTitle(fbicon::kSlidersHorizontal, "Property Editor", ctx.fontBold);
        ImGui::BeginChild("##pwprops", ImVec2(sideW, 0), true);
        const nlohmann::json* selPc = nullptr;
        if (curHasPat) for (const auto& pc : s.view["pattern"]["pieces"]) if (pc["id"].get<uint64_t>() == s.piece) selPc = &pc;
        if (W.tool == Sew) {
            ImGui::PushStyleColor(ImGuiCol_Text, kColTextMuted);
            ImGui::TextWrapped("Click an edge, then the edge it is sewn to. Green edges match the first one; the line turns red when the lengths differ too much.");
            ImGui::PopStyleColor();
            ImGui::Checkbox("Sew gathered (longer edge gathered in)", &W.sewGather);
            ImGui::Separator();
        }
        if (W.tool == Line) {
            static const ui20::Seg lt[] = {{nullptr, "Dart", "Dart line", nullptr}, {nullptr, "Fold", "Fold line", nullptr},
                                           {nullptr, "Pleat", "Pleat line", nullptr}, {nullptr, "Mark", "Marking line", nullptr}};
            ImGui::TextColored(kColTextMuted, "Internal line type");
            ui20::segmented("##lt", &W.lineType, lt, 4, 24.0f, std::floor((sideW - 20) / 4));
        }
        if (s.edgeA.piece && selPc) {
            for (const auto& ed : (*selPc)["edges"]) if (ed["id"].get<uint64_t>() == s.edgeA.edge) {
                ImGui::Text("Edge  %s", ed.value("name", std::string()).c_str());
                ImGui::TextColored(kColTextMuted, "Length %.1f cm \xc2\xb7 %s", ed.value("length_m", 0.0f) * 100.0f, ed.value("curved", false) ? "curved" : "straight");
                float sa = ed.value("seamAllowanceMm", 10.0f);
                if (studioSlider("Seam allowance", &sa, 0.0f, 40.0f, 10.0f, "%.0f mm", nullptr, ctx.fontMono) || ImGui::IsItemDeactivatedAfterEdit())
                    if (ImGui::IsItemDeactivatedAfterEdit()) gcmd({{"op", "set_seam_allowance"}, {"piece", s.edgeA.piece}, {"edge", s.edgeA.edge}, {"mm", sa}});
                const bool band = ed.value("band", false);
                if (ui20::iconLabelButton(fbicon::kRibbon, band ? "Unset band##Edge band" : "Make band##Edge band", nullptr, "Waistband / hem band edge (binds to the body)"))
                    gcmd({{"op", "set_band_edge"}, {"piece", s.edgeA.piece}, {"edge", s.edgeA.edge}, {"band", !band}});
                if (jval(ed, "sewnBySeam", uint64_t(0)))
                    if (ui20::iconLabelButton(fbicon::kUnlink, "Unsew##Remove seam on edge", nullptr, nullptr))
                        gcmd({{"op", "remove_seam"}, {"seam", jval(ed, "sewnBySeam", uint64_t(0))}});
                ImGui::Separator();
            }
        }
        if (selPc) {
            ImGui::Text("Pattern  %s", selPc->value("name", std::string()).c_str());
            ImGui::TextColored(kColTextMuted, "%zu points \xc2\xb7 %zu edges \xc2\xb7 %.0f cm\xc2\xb2", (*selPc)["vertices"].size(), (*selPc)["edges"].size(),
                               selPc->value("area_m2", 0.0f) * 1e4f);
            ImGui::SetNextItemWidth(-60.0f);
            ImGui::InputTextWithHint("##rn", "New name", W.rename, sizeof W.rename);
            ImGui::SameLine();
            if (ImGui::Button("Rename") && W.rename[0]) { gcmd({{"op", "rename_piece"}, {"piece", s.piece}, {"name", std::string(W.rename)}}); W.rename[0] = 0; }
            const std::string fid = selPc->value("fabricId", std::string());
            ImGui::SetNextItemWidth(-1);
            std::string fname = fid;
            for (const auto& f : fabrics) if (jval(f, "id", std::string()) == fid) fname = jval(f, "name", fid);
            if (ImGui::BeginCombo("##pcfab", ("Fabric: " + fname).c_str())) {
                for (const auto& f : fabrics)
                    if (ImGui::Selectable(jval(f, "name", std::string()).c_str(), jval(f, "id", std::string()) == fid))
                        gcmd({{"op", "assign_fabric"}, {"fabric", jval(f, "id", std::string())}, {"piece", s.piece}});
                ImGui::EndCombo();
            }
            const bool back = selPc->contains("placement") && jval((*selPc)["placement"], "back", false);
            int side = back ? 1 : 0;
            static const ui20::Seg sides[] = {{nullptr, "Front", "Arranged on the front", nullptr}, {nullptr, "Back", "Arranged on the back", nullptr}};
            if (ui20::segmented("##pcside", &side, sides, 2, 24.0f, std::floor((sideW - 20) / 2))) gcmd({{"op", "set_placement"}, {"piece", s.piece}, {"back", side == 1}});
            if (ui20::iconButton(fbicon::kRotateCcw, "Rotate piece 15 degrees", nullptr, nullptr)) gcmd({{"op", "rotate_piece"}, {"piece", s.piece}, {"degrees", 15.0}});
            ImGui::SameLine(0, 2);
            if (ui20::iconButton(fbicon::kFlipHorizontal2, "Mirror piece", nullptr, "Flip across its vertical axis")) gcmd({{"op", "mirror_piece"}, {"piece", s.piece}});
            ImGui::SameLine(0, 2);
            if (ui20::iconButton(fbicon::kCopy, "Symmetric copy", nullptr, "Mirrored copy beside it"))
                gcmd({{"op", "duplicate_piece"}, {"piece", s.piece}, {"mirror", true}, {"offset", {0.05, 0.0}}});
            ImGui::SameLine(0, 2);
            if (ui20::iconButton(fbicon::kTrash2, "Delete piece", "Del", nullptr)) { gcmd({{"op", "delete_piece"}, {"piece", s.piece}}); s.piece = 0; }
        } else if (!W.selFabric.empty()) {
            for (const auto& f : fabrics) if (jval(f, "id", std::string()) == W.selFabric) {
                ImGui::Text("Fabric  %s", jval(f, "name", std::string()).c_str());
                ImVec4 c = garment19::fabricColour(fabrics, W.selFabric);
                float col[3] = {c.x, c.y, c.z};
                ui20::colorProperty("Fabric colour", col);
                if (ImGui::IsItemDeactivatedAfterEdit()) run(e, {{"op", "update_fabric_visual"}, {"fabric", W.selFabric}, {"color", {col[0], col[1], col[2]}}});
                float rough = f.contains("visual") ? jval(f["visual"], "roughness", 0.8f) : 0.8f;
                studioSlider("Roughness", &rough, 0.05f, 1.0f, 0.8f, "%.2f", nullptr, ctx.fontMono);
                if (ImGui::IsItemDeactivatedAfterEdit()) run(e, {{"op", "update_fabric_visual"}, {"fabric", W.selFabric}, {"roughness", rough}});
                const std::string preset = f.contains("physical") ? jval(f["physical"], "presetId", std::string()) : std::string();
                ImGui::SetNextItemWidth(-1);
                if (ImGui::BeginCombo("##fabphys", ("Physical: " + preset).c_str())) {
                    if (s.lib.is_object() && s.lib.contains("fabric_presets") && s.lib["fabric_presets"].is_array()) {
                        for (const auto& p : s.lib["fabric_presets"])
                            if (ImGui::Selectable(jval(p, "name", std::string()).c_str(), jval(p, "id", std::string()) == preset))
                                run(e, {{"op", "update_fabric_physical"}, {"fabric", W.selFabric}, {"physicalPreset", jval(p, "id", std::string())}});
                    }
                    ImGui::EndCombo();
                }
                ImGui::TextColored(kColTextDisabled, "Physical presets are estimated, not lab-calibrated.");
            }
        } else {
            ImGui::TextColored(kColTextMuted, "Select a piece, an edge or a fabric.");
        }
        if (curHasPat && !s.view["pattern"]["issues"].empty()) {
            const auto& issues = s.view["pattern"]["issues"];
            bool hasErr = false;
            for (const auto& is : issues) if (is.value("severity", std::string()) == "error") hasErr = true;
            ImGui::Separator();
            char hdr[64];
            std::snprintf(hdr, sizeof(hdr), "Pattern Notes (%zu)##pwiss", issues.size());
            if (ImGui::CollapsingHeader(hdr, hasErr ? ImGuiTreeNodeFlags_DefaultOpen : 0)) {
                for (const auto& is : issues)
                    ImGui::TextColored(is.value("severity", std::string()) == "error" ? kColError : kColWarn, "%s %s", fbicon::kTriangleAlert, is.value("message", std::string()).c_str());
            }
        }
        ImGui::EndChild();
    }
    ImGui::EndChild();
    ImGui::End();
}
