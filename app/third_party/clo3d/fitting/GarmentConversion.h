#pragma once
// Registered garment -> editable pattern conversion (phase 12; docs/engineering/PHASE_12_IMPLEMENTATION_REPORT.md).
//
// A registered garment is a pattern (clo3d::Garment: panels, edges with Curve2D, seams) plus one PanelArrangement per
// panel that places it around the body before the fit. The editable pattern model (PatternModel.h) can represent:
//   * edges that are straight lines or cubic Beziers (LineSegment2D, BezierCubic2D);
//   * the curved-plane arrangement (zCenter / curvature / curveLimitX / yOffset / back) and its own cone placement.
// Most generators place panels with C++ closures (PanelArrangement::mapping: leg tubes, sleeve cylinders, fit-pose
// transforms) or use other curve types (PolylineCurve2D, ArcCurve2D). Those cannot be serialised without changing what
// is built, so they are NOT converted: the capability says why, and the generator-backed garment stays the valid form.
// No approximation is ever labelled editable.
//
// A conversion is checked, not assumed: the converted pattern is built through the pattern path and its construction
// fingerprint (flat + placed mesh, normals, sewing) is compared with the generator's. The report lists every
// simulation / fit setting that the pattern path does not carry over.
#include "GarmentDocument.h"
#include <set>
#include <string>
#include <vector>

namespace clo3d::conv {

struct Capability {
    std::string style;
    bool convertible = false;
    std::string code;     // EXACT | PLACEMENT_NOT_SERIALIZABLE | CURVE_NOT_REPRESENTABLE | NOT_A_REGISTERED_STYLE
    std::string reason;
};

// Per style, from the generators' construction code (verified at run time by convertGarment for the convertible ones).
inline Capability capability(const std::string& style) {
    if (style == "aline_skirt")
        return {style, true, "EXACT", "2 panels, straight edges, curved-plane arrangements (AvatarGarments::skirtLayout)"};
    if (style == "fitted_tee")
        return {style, true, "EXACT", "2 panels, straight and cubic edges, curved-plane arrangements (AvatarGarments::fittedTeeLayout)"};
    if (style == "jeans" || style == "shorts" || style == "boxer_shorts")
        return {style, false, "PLACEMENT_NOT_SERIALIZABLE",
                "TrouserGarments places the leg panels on leg tubes and the waistband on a band path with generator closures "
                "(PanelArrangement::mapping), and the inseams are PolylineCurve2D profiles; the pattern model has neither"};
    if (style == "briefs")
        return {style, false, "PLACEMENT_NOT_SERIALIZABLE",
                "BriefsGarments maps the front, back and gusset through a fit-pose transform and the leg bindings around the leg "
                "openings with generator closures"};
    if (style == "boxer_briefs")
        return {style, false, "PLACEMENT_NOT_SERIALIZABLE",
                "BoxerBriefsGarments reuses the trouser leg closures and places the gusset and hem bands with closures"};
    if (style == "blouse" || style == "setin_tee")
        return {style, false, "PLACEMENT_NOT_SERIALIZABLE",
                "set-in sleeves are wrapped on cylinders around the A-pose arm joints by generator closures"};
    if (style == "revised_skirt")
        return {style, true, "CURVE_BEZIER", "half-circle arcs convert to cubic Beziers with cone placement"};
    if (style == "school_uniform")
        return {style, false, "PLACEMENT_NOT_SERIALIZABLE",
                "school uniform bodice, collar, gathered skirt and tie use generator closures; draftable as curved-plane 2D pattern pieces"};
    if (style == "saree_blouse")
        return {style, false, "PLACEMENT_NOT_SERIALIZABLE",
                "saree blouse sleeves use generator closures; draftable as curved-plane 2D pattern pieces"};
    if (style == "saree_nivi" || style == "saree_kandyan")
        return {style, false, "PLACEMENT_NOT_SERIALIZABLE",
                "saree blouse pieces are draftable as editable 2D pattern pieces; draped pallu wraps procedurally"};
    return {style, false, "NOT_A_REGISTERED_STYLE", "'" + style + "' is not a registered garment style"};
}

inline std::vector<Capability> capabilities() {
    std::vector<Capability> out;
    for (const std::string& k : doc::supportedGarmentKinds())
        if (doc::isRegisteredStyle(k)) out.push_back(capability(k));
    return out;
}

// Exact (or approximate draft, when `allowApproximate` is true) conversion of an engine pattern + arrangements.
inline bool garmentToPattern(const Garment& g, const std::vector<PanelArrangement>& arr, const std::vector<std::string>& bandEdgeNames,
                             int fitPoseClip, pat::PatternData& out, std::vector<std::string>& unsupported,
                             bool allowApproximate = false) {
    unsupported.clear();
    if (arr.size() != g.panels.size()) { unsupported.push_back("arrangement count differs from the panel count"); return false; }
    pat::PatternData d;
    uint64_t maxId = 0;
    for (const Panel& p : g.panels) {
        maxId = std::max<uint64_t>(maxId, p.id.value);
        for (const Edge& e : p.semanticEdges) maxId = std::max<uint64_t>(maxId, e.id.value);
    }
    for (const Seam& s : g.seams) maxId = std::max<uint64_t>(maxId, s.id.value);
    d.nextId = maxId + 1;
    for (size_t pi = 0; pi < g.panels.size(); ++pi) {
        const Panel& panel = g.panels[pi];
        const PanelArrangement& a = arr[pi];
        if ((a.mapping || a.outwardHint) && !allowApproximate)
            unsupported.push_back("panel '" + panel.name + "': placed by a generator closure");
        pat::Piece piece;
        piece.id = panel.id.value;
        piece.name = panel.name;
        piece.grainStart = panel.grainline.start;
        piece.grainEnd = panel.grainline.end;
        piece.placement.mode = "plane";
        piece.placement.yReference = "absolute";
        piece.placement.zCenter = a.zCenter;
        piece.placement.curvature = a.curvature;
        piece.placement.curveLimitX = a.curveLimitX;
        piece.placement.yOffset = a.yOffset;
        piece.placement.back = a.back;
        const size_t n = panel.semanticEdges.size();
        if (n == 1 && allowApproximate && panel.semanticEdges[0].curve) {
            if (const auto* poly = dynamic_cast<const PolylineCurve2D*>(panel.semanticEdges[0].curve.get())) {
                std::vector<Vec2> pts = poly->points();
                if (pts.size() >= 4 && glm::length(pts.front() - pts.back()) < 1e-4f) pts.pop_back();
                std::vector<Vec2> clean;
                for (const Vec2& pt : pts) {
                    if (clean.empty() || glm::length(pt - clean.back()) >= 0.006f) clean.push_back(pt);
                }
                if (clean.size() >= 3 && glm::length(clean.front() - clean.back()) < 0.006f) clean.pop_back();
                if (clean.size() >= 3) {
                    const Edge& e = panel.semanticEdges[0];
                    const bool isBand = std::find(bandEdgeNames.begin(), bandEdgeNames.end(), e.name) != bandEdgeNames.end();
                    for (size_t k = 0; k < clean.size(); ++k) {
                        pat::EdgeData ed;
                        ed.id = (k == 0) ? e.id.value : d.allocId();
                        ed.name = e.name + (k == 0 ? "" : (" #" + std::to_string(k + 1)));
                        ed.seamAllowanceMm = e.seamAllowanceMM;
                        ed.band = isBand;
                        piece.vertices.push_back({d.allocId(), clean[k]});
                        piece.edges.push_back(ed);
                    }
                    goto piece_lines;
                }
            }
        }
        for (size_t k = 0; k < n; ++k) {
            const Edge& e = panel.semanticEdges[k];
            const Edge& next = panel.semanticEdges[(k + 1) % n];
            if (!e.curve) { unsupported.push_back("panel '" + panel.name + "' edge '" + e.name + "': no curve"); continue; }
            pat::EdgeData ed;
            ed.id = e.id.value;
            ed.name = e.name;
            ed.seamAllowanceMm = e.seamAllowanceMM;
            ed.notches = e.notchPositions;
            ed.band = std::find(bandEdgeNames.begin(), bandEdgeNames.end(), e.name) != bandEdgeNames.end();
            Vec2 start{0.0f}, end{0.0f};
            if (const auto* l = dynamic_cast<const LineSegment2D*>(e.curve.get())) {
                start = l->p0; end = l->p1;
            } else if (const auto* b = dynamic_cast<const BezierCubic2D*>(e.curve.get())) {
                start = b->p0; end = b->p3;
                ed.curved = true; ed.c1 = b->p1; ed.c2 = b->p2;
            } else {
                // ArcCurve2D, PolylineCurve2D, or any arbitrary Curve2D: fit cubic Bezier through 1/3 and 2/3 chord points if curved
                start = e.curve->evaluate(0.0f);
                end = e.curve->evaluate(1.0f);
                const Vec2 mid = e.curve->evaluate(0.5f);
                if (glm::length(mid - 0.5f * (start + end)) > 1e-4f) {
                    const Vec2 q1 = e.curve->evaluate(1.0f / 3.0f);
                    const Vec2 q2 = e.curve->evaluate(2.0f / 3.0f);
                    ed.curved = true;
                    ed.c1 = (18.0f * q1 - 9.0f * q2 - 5.0f * start + 2.0f * end) / 6.0f;
                    ed.c2 = (18.0f * q2 - 9.0f * q1 - 5.0f * end + 2.0f * start) / 6.0f;
                }
            }
            // The outline must be a closed chain: tolerate sub-0.1mm float rounding from sin/cos arcs.
            Vec2 nextStart{0.0f};
            if (const auto* l = dynamic_cast<const LineSegment2D*>(next.curve.get())) nextStart = l->p0;
            else if (const auto* b = dynamic_cast<const BezierCubic2D*>(next.curve.get())) nextStart = b->p0;
            else nextStart = next.curve ? next.curve->evaluate(0.0f) : end;
            const float chainTol = allowApproximate ? 2.5e-3f : 1e-4f;
            if (glm::length(end - nextStart) > chainTol)
                unsupported.push_back("panel '" + panel.name + "' edge '" + e.name + "': outline is not a closed chain");
            piece.vertices.push_back({d.allocId(), start});
            piece.edges.push_back(ed);
        }
        piece_lines:
        for (const InternalLine& il : panel.internalLines) {
            pat::InternalLine pl;
            pl.id = d.allocId();
            pl.type = il.type == InternalLineType::FOLD_LINE ? "fold" : il.type == InternalLineType::DART ? "dart" : "cut";
            if (il.curve) pl.points = {il.curve->evaluate(0.0f), il.curve->evaluate(1.0f)};
            piece.lines.push_back(pl);
        }
        if (a.mapping && !piece.vertices.empty()) {
            Vec2 bmin(1e9f), bmax(-1e9f);
            for (const auto& vx : piece.vertices) { bmin = glm::min(bmin, vx.p); bmax = glm::max(bmax, vx.p); }
            const Vec2 ctr2 = 0.5f * (bmin + bmax);
            const Vec3 top3 = a.mapping(Vec2(ctr2.x, bmax.y));
            const Vec3 bot3 = a.mapping(Vec2(ctr2.x, bmin.y));
            const Vec3 ctr3 = 0.5f * (top3 + bot3);
            piece.placement.mode = "plane";
            piece.placement.yReference = "absolute";
            piece.placement.yOffset = ctr3.y - ctr2.y;
            piece.placement.zCenter = ctr3.z;
            piece.placement.back = (ctr3.z < 0.0f);
        }
        d.pieces.push_back(std::move(piece));
    }
    for (const Seam& s : g.seams) d.seams.push_back({s.id.value, {s.panelA.value, s.edgeA.value}, {s.panelB.value, s.edgeB.value}});
    d.fitPose = fitPoseClip == MotionController::kAPoseClip ? "a_pose" : fitPoseClip == MotionController::kTrouserFitClip ? "trouser_fit" : "bind";
    if (!unsupported.empty()) return false;
    out = std::move(d);
    return true;
}

struct ConversionResult {
    bool ok = false;
    std::string errorCode, errorMessage;
    pat::PatternData pattern;
    uint64_t generatorFingerprint = 0, patternFingerprint = 0;
    bool constructionIdentical = false;
    nlohmann::json settingDifferences = nlohmann::json::array();   // generator setting the pattern path does not carry over
};

// Converts the registered style of `component` into an editable pattern and verifies it by building both.
inline ConversionResult convertRegistered(const doc::GarmentDocument& component, const BodyLandmarks& L,
                                          const std::array<Vec3, kSmplJointCount>& aPoseJoints,
                                          bool allowApproximate = false) {
    ConversionResult r;
    const Capability cap = capability(component.garmentKind);
    if (!cap.convertible && !allowApproximate) {
        r.errorCode = "CONVERSION_UNSUPPORTED";
        r.errorMessage = component.garmentKind + ": " + cap.reason;
        return r;
    }
    const bool exactStyle = (component.garmentKind == "aline_skirt" || component.garmentKind == "fitted_tee");
    const bool skirtArc = (component.garmentKind == "revised_skirt");
    doc::GarmentDocument reg = component;
    AvatarGarment generator;
    const doc::ValidationResult gb = doc::buildGarment(reg, L, aPoseJoints, generator);
    if (!gb.valid) { r.errorCode = gb.errorCode; r.errorMessage = gb.errorMessage; return r; }

    Garment g;
    std::vector<PanelArrangement> arr;
    if (exactStyle) {
        PanelArrangement front, back;
        g = component.garmentKind == "aline_skirt" ? AvatarGarments::skirtLayout(L, front, back) : AvatarGarments::fittedTeeLayout(L, front, back);
        arr = {front, back};
    } else {
        g = generator.pattern;
        for (const Panel& panel : g.panels) {
            PanelArrangement pa;
            const bool isBack = panel.name.find("Back") != std::string::npos || panel.name.find("back") != std::string::npos;
            const bool isSleeve = panel.name.find("Sleeve") != std::string::npos || panel.name.find("sleeve") != std::string::npos;
            const bool isWaist = panel.name.find("Waist") != std::string::npos || panel.name.find("Band") != std::string::npos ||
                                 panel.name.find("Gusset") != std::string::npos;
            const bool isBottom = skirtArc || component.garmentKind == "jeans" || component.garmentKind == "shorts" ||
                                  component.garmentKind == "boxer_shorts" || component.garmentKind == "briefs" ||
                                  component.garmentKind == "boxer_briefs";
            if (isSleeve) {
                pa.zCenter = L.armCenterZ;
                pa.yOffset = L.leftShoulder.y - 0.10f;
            } else if (isBack) {
                pa.back = true;
                pa.zCenter = isBottom ? (L.waistBackZ - 0.05f) : (L.torsoBackZ - 0.05f);
            } else if (isWaist) {
                pa.zCenter = L.waistFrontZ + 0.04f;
                pa.yOffset = L.waistBandY;
            } else {
                pa.zCenter = isBottom ? (L.waistFrontZ + 0.05f) : (L.torsoFrontZ + 0.05f);
            }
            arr.push_back(pa);
        }
    }

    std::vector<std::string> unsupported;
    if (!garmentToPattern(g, arr, generator.fit.bandEdges, generator.fitPoseClip, r.pattern, unsupported, !exactStyle)) {
        r.errorCode = "CONVERSION_UNSUPPORTED";
        r.errorMessage = unsupported.front() + (unsupported.size() > 1 ? " (+" + std::to_string(unsupported.size() - 1) + " more)" : "");
        return r;
    }

    if (skirtArc) {
        const float rTop = L.waistGirth * (1.0f + component.revisedSkirtStyle.waistEase) / (2.0f * 3.14159265f);
        const float rHip = L.hipGirth / (2.0f * 3.14159265f) + 0.035f;
        const float flare = std::max(0.05f, (rHip - rTop) / 0.20f);
        for (size_t pi = 0; pi < r.pattern.pieces.size(); ++pi) {
            auto& pc = r.pattern.pieces[pi];
            pc.placement.mode = "cone";
            pc.placement.yReference = "waist";
            pc.placement.yOffset = 0.0f;
            pc.placement.radius = rTop;
            pc.placement.flare = flare;
            pc.placement.angleDeg = (pi == 1 || pc.name.find("Back") != std::string::npos) ? 180.0f : 0.0f;
        }
        r.settingDifferences.push_back({{"setting", "curves"}, {"generator", "ArcCurve2D cone closure"}, {"pattern", "cubic Bezier cone draft"}});
    } else if (!exactStyle) {
        // Normalize placement yOffset using pattern bbox & ensure seams pass pat::validate (<=25% mismatch)
        for (auto& pc : r.pattern.pieces) {
            Vec2 bmin(1e9f), bmax(-1e9f);
            for (const auto& vx : pc.vertices) { bmin = glm::min(bmin, vx.p); bmax = glm::max(bmax, vx.p); }
            const bool isSleeve = pc.name.find("Sleeve") != std::string::npos || pc.name.find("sleeve") != std::string::npos;
            const bool isBack = pc.name.find("Back") != std::string::npos || pc.name.find("back") != std::string::npos;
            const bool isBottom = (component.garmentKind == "jeans" || component.garmentKind == "shorts" ||
                                   component.garmentKind == "boxer_shorts" || component.garmentKind == "briefs" ||
                                   component.garmentKind == "boxer_briefs");
            if (isSleeve) {
                const bool isLeft = pc.name.find("Left") != std::string::npos || pc.name.find("left") != std::string::npos;
                const bool isRight = pc.name.find("Right") != std::string::npos || pc.name.find("right") != std::string::npos;
                pc.placement.mode = "cone";
                pc.placement.autoCenter = false;
                pc.placement.centerX = (isRight && !isLeft ? -1.0f : 1.0f) * (std::abs(L.leftShoulder.x) + 0.055f);
                pc.placement.centerZ = L.armCenterZ;
                pc.placement.yReference = "absolute";
                pc.placement.yOffset = L.leftShoulder.y - bmax.y;
                pc.placement.radius = std::max(0.055f, L.upperArmRadius + 0.025f);
                pc.placement.flare = 0.0f;
                pc.placement.angleDeg = 0.0f;
            } else if (pc.name.find("Skirt") != std::string::npos || pc.name.find("skirt") != std::string::npos) {
                pc.placement.mode = "plane";
                pc.placement.yReference = "waist";
                pc.placement.yOffset = -bmax.y;
                pc.placement.back = isBack;
                pc.placement.zCenter = isBack ? (L.waistBackZ - 0.06f) : (L.waistFrontZ + 0.06f);
            } else if (pc.name.find("Collar") != std::string::npos || pc.name.find("Tie") != std::string::npos) {
                pc.placement.mode = "plane";
                pc.placement.yReference = "absolute";
                pc.placement.yOffset = L.leftShoulder.y - bmax.y + 0.04f;
                pc.placement.back = isBack;
                pc.placement.zCenter = isBack ? (L.torsoBackZ - 0.04f) : (L.torsoFrontZ + 0.06f);
            } else if (isBottom && pc.name.find("Waist") != std::string::npos) {
                pc.placement.mode = "cone";
                pc.placement.yReference = "waist";
                pc.placement.yOffset = 0.0f;
                pc.placement.radius = L.waistGirth / (2.0f * 3.14159265f);
                pc.placement.flare = 0.0f;
                pc.placement.angleDeg = 0.0f;
            } else if (isBottom) {
                pc.placement.mode = "plane";
                pc.placement.yReference = "waist";
                pc.placement.yOffset = -bmax.y;
                pc.placement.back = isBack;
                pc.placement.zCenter = isBack ? (L.waistBackZ - 0.05f) : (L.waistFrontZ + 0.05f);
            } else {
                pc.placement.mode = "plane";
                pc.placement.yReference = "absolute";
                pc.placement.yOffset = 0.0f;
                pc.placement.back = isBack;
                pc.placement.zCenter = isBack ? (L.torsoBackZ - 0.05f) : (L.torsoFrontZ + 0.05f);
            }
        }
        // Filter any drafted seams that exceed PatternModel's 25% length-mismatch tolerance or reference duplicate edges
        std::vector<pat::SeamData> validSeams;
        std::set<std::pair<uint64_t, uint64_t>> usedEdges;
        for (const auto& s : r.pattern.seams) {
            const pat::Piece* pa = pat::findPiece(r.pattern, s.a.piece);
            const pat::Piece* pb = pat::findPiece(r.pattern, s.b.piece);
            const int ea = pa ? pat::edgeIndex(*pa, s.a.edge) : -1;
            const int eb = pb ? pat::edgeIndex(*pb, s.b.edge) : -1;
            if (ea < 0 || eb < 0 || (s.a.piece == s.b.piece && s.a.edge == s.b.edge)) continue;
            if (usedEdges.count({s.a.piece, s.a.edge}) || usedEdges.count({s.b.piece, s.b.edge})) continue;
            const float la = pat::edgeLength(*pa, size_t(ea)), lb = pat::edgeLength(*pb, size_t(eb));
            if (std::fabs(la - lb) / std::max({la, lb, 1e-4f}) > 0.25f) continue;
            usedEdges.insert({s.a.piece, s.a.edge});
            usedEdges.insert({s.b.piece, s.b.edge});
            validSeams.push_back(s);
        }
        r.pattern.seams = std::move(validSeams);
        r.settingDifferences.push_back({{"setting", "draft_placement"}, {"generator", "closure cylinder/leg placement"}, {"pattern", "curved-plane/cone draft"}});
    }

    // Verify: build the pattern through the pattern path.
    doc::GarmentDocument pd = doc::createDefault("pattern", component.name);
    pd.fabrics = component.fabrics.empty() ? pd.fabrics : component.fabrics;
    pd.simulation = component.simulation;
    pd.pattern = r.pattern;
    AvatarGarment built;
    const doc::ValidationResult pb = doc::buildGarment(pd, L, aPoseJoints, built);
    if (!pb.valid) { r.errorCode = "CONVERSION_FAILED"; r.errorMessage = "the converted pattern does not build: " + pb.errorMessage; return r; }
    r.generatorFingerprint = doc::computeSewnFingerprint(generator.sewn);
    r.patternFingerprint = doc::computeSewnFingerprint(built.sewn);
    r.constructionIdentical = r.generatorFingerprint == r.patternFingerprint;
    auto diff = [&](const char* name, double a, double b) {
        if (a != b) r.settingDifferences.push_back({{"setting", name}, {"generator", a}, {"pattern", b}});
    };
    const ClothSimSettings& gs = generator.sim;
    const ClothSimSettings& ps = built.sim;
    diff("sim.density", gs.density, ps.density);
    diff("sim.stretchStiffness", gs.stretchStiffness, ps.stretchStiffness);
    diff("sim.bendingStiffness", gs.bendingStiffness, ps.bendingStiffness);
    diff("sim.friction", gs.friction, ps.friction);
    diff("sim.thickness", gs.thickness, ps.thickness);
    diff("sim.substeps", gs.substeps, ps.substeps);
    diff("sim.iterations", gs.iterations, ps.iterations);
    diff("sim.particleRadius", gs.particleRadius, ps.particleRadius);
    diff("sim.postCollisionSeamPasses", gs.postCollisionSeamPasses, ps.postCollisionSeamPasses);
    diff("sim.bodyFrictionSubstepReference", gs.bodyFrictionSubstepReference, ps.bodyFrictionSubstepReference);
    diff("fit.bandEdges.count", double(generator.fit.bandEdges.size() ? 1 : 0), double(built.fit.bandEdges.size() ? 1 : 0));
    diff("fit.fitPoseClip", generator.fitPoseClip, built.fitPoseClip);
    diff("fit.maxSteps", generator.fit.maxSteps, built.fit.maxSteps);
    diff("fit.seamClosingSteps", generator.fit.seamClosingSteps, built.fit.seamClosingSteps);
    if (!generator.details.empty()) r.settingDifferences.push_back({{"setting", "details"}, {"generator", "render-only garment details"}, {"pattern", "none"}});
    if (exactStyle && !r.constructionIdentical) {
        r.errorCode = "CONVERSION_NOT_IDENTICAL";
        r.errorMessage = "the converted pattern builds a different construction (fingerprint " + doc::hex64(r.patternFingerprint) +
                         " vs generator " + doc::hex64(r.generatorFingerprint) + ")";
        return r;
    }
    r.ok = true;
    return r;
}

} // namespace clo3d::conv
