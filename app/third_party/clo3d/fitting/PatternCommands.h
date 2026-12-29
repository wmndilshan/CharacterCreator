#pragma once
// Design commands on a GarmentDocument (2026-12-04; docs/engineering/UNIFIED_PATTERN_DESIGN_ARCHITECTURE.md).
//
// THE single mutation path for pattern geometry, sewing, construction, placement, the fabric library, fabric
// assignment and scene settings. The desktop pattern workspace, the engine CLI (document_apply_command) and the agent
// tools (preview_design_command / apply_design_command) all call applyDesignCommand(); there is no second set of
// design rules anywhere.
//
// A command is JSON: {"op": "<name>", ...arguments}. applyDesignCommand():
//   1. applies the operation to a COPY of the document (typed argument checks; unknown op / missing or wrong-typed
//      argument / unknown id -> error, nothing changed);
//   2. validates the whole result (doc::validate: pattern geometry, seams, fabric references, ranges);
//   3. dryRun: returns the preview (summary, issues, pattern view) and leaves the document untouched;
//      otherwise commits: revision + 1, a RevisionEntry (actor, source, summary, the command as the change).
// Errors block the commit. Warnings (e.g. an open edge, a 5-25% seam length difference) are reported, not blocking.
// Undo is by document snapshot (the desktop session and the Python DocumentStore keep them), so every command is
// undoable without per-command inverse code.
#include "GarmentComposer.h"
#include "GarmentConversion.h"
#include "GarmentDocument.h"
#include <cmath>
#include <set>
#include <string>

namespace clo3d::doc {

struct CommandResult {
    bool ok = false;
    std::string errorCode, errorMessage;
    std::string summary;
    std::vector<pat::Issue> issues;      // after the command (errors + warnings)
    uint64_t revisionBefore = 0, revisionAfter = 0;
    nlohmann::json created = nlohmann::json::object();   // ids created by the command (piece, edge, vertex, seam, fabric)
};

inline const std::vector<std::string>& designCommandOps() {
    static const std::vector<std::string> ops = {
        // pattern geometry
        "add_piece", "delete_piece", "rename_piece", "duplicate_piece", "mirror_piece", "translate_piece", "rotate_piece",
        "move_vertex", "insert_vertex", "remove_vertex", "set_edge_curve", "rename_edge",
        // construction details
        "set_seam_allowance", "add_notch", "remove_notch", "add_internal_line", "remove_internal_line", "set_grainline", "set_band_edge", "set_edge_facing", "set_piece_layers",
        // sewing
        "add_seam", "remove_seam",
        // arrangement / fitting
        "set_placement", "set_fit_pose",
        // drafting from a design description and the avatar's measurements (GarmentComposer.h)
        "compose_garment",
        // fabric library and assignment
        "create_fabric", "update_fabric_visual", "update_fabric_physical", "set_fabric_measurement", "rename_fabric", "delete_fabric", "assign_fabric",
        // scene / presentation
        "set_scene",
        // outfits (garmentKind "outfit", schema v4)
        "add_garment", "remove_garment", "duplicate_garment", "rename_garment", "set_garment_parameter", "set_garment_visibility",
        "set_garment_layer", "set_garment_placement", "nudge_garment", "reset_garment_placement", "assign_garment_fabric",
        "garment_command", "convert_garment_to_pattern",
    };
    return ops;
}

inline bool isOutfitOp(const std::string& op) {
    static const std::set<std::string> ops = {"add_garment", "remove_garment", "duplicate_garment", "rename_garment", "set_garment_parameter",
                                              "set_garment_visibility", "set_garment_layer", "set_garment_placement", "nudge_garment",
                                              "reset_garment_placement", "assign_garment_fabric", "garment_command", "convert_garment_to_pattern"};
    return ops.count(op) > 0;
}

// Body context for commands that size or verify geometry on the avatar (pattern templates, pattern conversion).
// Commands that need it fail with BODY_REQUIRED when it is absent; no command guesses a body.
struct DesignContext {
    const BodyLandmarks* landmarks = nullptr;
    const std::array<Vec3, kSmplJointCount>* aPoseJoints = nullptr;
};

namespace cmd_detail {

struct Fail { std::string code, message; };

inline const nlohmann::json& arg(const nlohmann::json& c, const char* k) {
    if (!c.contains(k)) throw Fail{"MISSING_ARGUMENT", std::string("missing argument '") + k + "'"};
    return c.at(k);
}
inline uint64_t idArg(const nlohmann::json& c, const char* k) {
    const auto& v = arg(c, k);
    if (!v.is_number_unsigned() && !(v.is_number_integer() && v.get<int64_t>() > 0)) throw Fail{"INVALID_TYPE", std::string("'") + k + "' must be a positive integer id"};
    return v.get<uint64_t>();
}
inline float numArg(const nlohmann::json& c, const char* k) {
    const auto& v = arg(c, k);
    if (!v.is_number()) throw Fail{"INVALID_TYPE", std::string("'") + k + "' must be a number"};
    const double d = v.get<double>();
    if (!std::isfinite(d)) throw Fail{"OUT_OF_RANGE", std::string("'") + k + "' must be finite"};
    return static_cast<float>(d);
}
inline std::string strArg(const nlohmann::json& c, const char* k) {
    const auto& v = arg(c, k);
    if (!v.is_string() || v.get<std::string>().empty()) throw Fail{"INVALID_TYPE", std::string("'") + k + "' must be a non-empty string"};
    return v.get<std::string>();
}
inline bool boolArg(const nlohmann::json& c, const char* k) {
    const auto& v = arg(c, k);
    if (!v.is_boolean()) throw Fail{"INVALID_TYPE", std::string("'") + k + "' must be a boolean"};
    return v.get<bool>();
}
inline Vec2 vecArg(const nlohmann::json& c, const char* k) {
    Vec2 out;
    if (!pat::j2v(arg(c, k), out) || !std::isfinite(out.x) || !std::isfinite(out.y)) throw Fail{"INVALID_TYPE", std::string("'") + k + "' must be [x, y] (metres)"};
    return out;
}
inline Vec3 colorArg(const nlohmann::json& c, const char* k) {
    const auto& v = arg(c, k);
    if (!v.is_array() || v.size() != 3 || !v[0].is_number() || !v[1].is_number() || !v[2].is_number()) throw Fail{"INVALID_TYPE", std::string("'") + k + "' must be [r, g, b] in 0-1"};
    return Vec3(v[0].get<float>(), v[1].get<float>(), v[2].get<float>());
}
inline pat::Piece& piece(pat::PatternData& d, const nlohmann::json& c, const char* k = "piece") {
    pat::Piece* p = pat::findPiece(d, idArg(c, k));
    if (!p) throw Fail{"UNKNOWN_PIECE", "no piece with id " + std::to_string(c.at(k).get<uint64_t>())};
    return *p;
}
inline int edge(const pat::Piece& p, const nlohmann::json& c, const char* k = "edge") {
    const int e = pat::edgeIndex(p, idArg(c, k));
    if (e < 0) throw Fail{"UNKNOWN_EDGE", "piece '" + p.name + "' has no edge " + std::to_string(c.at(k).get<uint64_t>())};
    return e;
}
inline void requirePattern(const GarmentDocument& d) {
    if (d.garmentKind != "pattern") throw Fail{"NOT_A_PATTERN_DOCUMENT", "pattern commands need garmentKind 'pattern' (this is a parametric '" + d.garmentKind + "' document: edit its parameters instead)"};
}
inline FabricEntry& fabric(GarmentDocument& d, const std::string& id) {
    for (auto& f : d.fabrics) if (f.id == id) return f;
    throw Fail{"UNKNOWN_FABRIC", "no fabric '" + id + "' in the library"};
}
inline void transformPiece(pat::Piece& p, const std::function<Vec2(const Vec2&)>& T) {
    for (auto& v : p.vertices) v.p = T(v.p);
    for (auto& e : p.edges) if (e.curved) { e.c1 = T(e.c1); e.c2 = T(e.c2); }
    for (auto& l : p.lines) for (auto& q : l.points) q = T(q);
    p.grainStart = T(p.grainStart);
    p.grainEnd = T(p.grainEnd);
}
inline Vec2 centroid(const pat::Piece& p) {
    Vec2 c(0.0f);
    for (const auto& v : p.vertices) c += v.p;
    return c / static_cast<float>(std::max<size_t>(1, p.vertices.size()));
}
// Reverses a piece's vertex order (after a mirror) so outlines stay counter-clockwise; edge k keeps its id and data
// (its two vertices swap, so the control points swap too).
inline void reverseOrientation(pat::Piece& p) {
    const size_t n = p.vertices.size();
    std::vector<pat::Vertex> v(n);
    std::vector<pat::EdgeData> e(n);
    for (size_t k = 0; k < n; ++k) v[k] = p.vertices[(n - k) % n];
    // old edge j: vertices j -> j+1; new edge k: new vertices k -> k+1 = old (n-k) -> (n-k-1) = old edge (n-k-1)
    for (size_t k = 0; k < n; ++k) {
        e[k] = p.edges[(2 * n - k - 1) % n];
        if (e[k].curved) std::swap(e[k].c1, e[k].c2);
        for (float& t : e[k].notches) t = 1.0f - t;
    }
    p.vertices = v;
    p.edges = e;
}

// Drafts `design` (GarmentComposer.h) into `target`, with its fabrics in `library`'s library. Keys given in `design` are
// laid over the design the pattern was drafted from, so an adjustment only names what changes.
inline compose::Draft composeInto(GarmentDocument& library, pat::PatternData& target, const nlohmann::json& design, const DesignContext* ctx) {
    if (!ctx || !ctx->landmarks) throw Fail{"BODY_REQUIRED", "a garment is drafted from the avatar's measurements; no body context was given"};
    if (!design.is_object()) throw Fail{"INVALID_TYPE", "'design' must be an object"};
    nlohmann::json merged = design;
    if (target.design.is_object() && (!design.contains("type") || design["type"] == target.design.value("type", std::string()))) {
        merged = target.design;
        for (const auto& [k, v] : design.items()) merged[k] = v;
    }
    merged.erase("edited");
    compose::Design d;
    std::string err;
    if (!compose::parse(merged, d, err)) throw Fail{"INVALID_DESIGN", err};
    compose::Draft draft = compose::draft(d, *ctx->landmarks, target.nextId);
    if (!draft.ok) throw Fail{"INVALID_DESIGN", draft.error};
    draft.pattern.design = merged;
    // Fabrics the design asks for become library entries of their own (kept when the design is drafted again).
    auto entry = [&](const std::string& preset, bool hasColor, const Vec3& color, const char* name, bool bottom) -> std::string {
        std::string id;
        for (const pat::Piece& p : target.pieces) {
            const bool low = p.name.find("Leg") != std::string::npos || p.name.rfind("Skirt", 0) == 0;
            if (p.fabricId.rfind("design_", 0) == 0 && (low == bottom || d.type == "skirt" || d.type == "trousers")) id = p.fabricId;
        }
        if (id == "" ) { int k = 1; do { id = "design_" + std::to_string(k++); } while (std::any_of(library.fabrics.begin(), library.fabrics.end(), [&](const FabricEntry& f) { return f.id == id; })); }
        auto it = std::find_if(library.fabrics.begin(), library.fabrics.end(), [&](const FabricEntry& f) { return f.id == id; });
        if (it == library.fabrics.end()) {
            FabricEntry f = library.fabrics.empty() ? FabricEntry{} : library.fabrics.front();
            f.id = id;
            f.name = name;
            f.visual = FabricVisual{};
            library.fabrics.push_back(f);
            it = library.fabrics.end() - 1;
        }
        if (!preset.empty() || it->visual.color == FabricVisual{}.color) {
            if (!preset.empty()) it->physical.presetId = preset;
            FabricPresetId pid{};
            parseFabricPresetId(it->physical.presetId, pid);
            const FabricPreset& p = FabricPresets::get(pid);
            it->visual.color = p.baseColor;
            it->visual.roughness = p.roughness;
            it->visual.sheen = p.sheen;
        }
        if (hasColor) it->visual.color = color;
        return id;
    };
    if (!d.fabric.empty() || d.hasColor) {
        const std::string id = entry(d.fabric, d.hasColor, d.color, "Garment fabric", false);
        for (auto& p : draft.pattern.pieces) p.fabricId = id;
    }
    if (!d.bottomFabric.empty() || d.hasBottomColor) {
        const std::string id = entry(d.bottomFabric.empty() ? d.fabric : d.bottomFabric, d.hasBottomColor || d.hasColor, d.hasBottomColor ? d.bottomColor : d.color, "Lower fabric", true);
        for (auto& p : draft.pattern.pieces)
            if (std::find(draft.bottomPieces.begin(), draft.bottomPieces.end(), p.id) != draft.bottomPieces.end()) p.fabricId = id;
    }
    target = draft.pattern;
    return draft;
}

} // namespace cmd_detail

inline nlohmann::json issuesToJson(const std::vector<pat::Issue>& is) {
    nlohmann::json a = nlohmann::json::array();
    for (const auto& i : is) a.push_back({{"severity", i.severity}, {"code", i.code}, {"piece", i.piece}, {"edge", i.edge}, {"message", i.message}});
    return a;
}

inline std::vector<pat::Issue> patternIssues(const GarmentDocument& d) {
    std::set<std::string> ids;
    for (const auto& f : d.fabrics) ids.insert(f.id);
    if (d.garmentKind == "outfit") {
        // Issues of every pattern garment of the outfit, tagged with its instance id.
        std::vector<pat::Issue> all;
        for (const auto& i : d.instances) {
            if (i.garment.garmentKind != "pattern") continue;
            for (pat::Issue is : pat::validate(i.garment.pattern, ids)) { is.message = i.instanceId + ": " + is.message; all.push_back(is); }
        }
        return all;
    }
    return d.garmentKind == "pattern" ? pat::validate(d.pattern, ids) : std::vector<pat::Issue>{};
}

// Read-only view of a pattern for editors and agents: pieces with outlines, vertices, edges (length, endpoints,
// sewn-to), seams with lengths, the fabric library and the issues.
inline nlohmann::json patternView(const GarmentDocument& d) {
    nlohmann::json pieces = nlohmann::json::array();
    std::map<std::pair<uint64_t, uint64_t>, uint64_t> sewnBy;
    for (const auto& s : d.pattern.seams) { sewnBy[{s.a.piece, s.a.edge}] = s.id; sewnBy[{s.b.piece, s.b.edge}] = s.id; }
    const nlohmann::json pj = pat::toJson(d.pattern);
    for (size_t pi = 0; pi < d.pattern.pieces.size(); ++pi) {
        const pat::Piece& p = d.pattern.pieces[pi];
        nlohmann::json vs = nlohmann::json::array(), es = nlohmann::json::array(), ol = nlohmann::json::array();
        for (const auto& v : p.vertices) vs.push_back({{"id", v.id}, {"p", pat::v2j(v.p)}});
        for (size_t k = 0; k < p.edges.size() && k < p.vertices.size(); ++k) {
            const auto& e = p.edges[k];
            const auto it = sewnBy.find({p.id, e.id});
            es.push_back({{"id", e.id}, {"name", e.name}, {"from", p.vertices[k].id}, {"to", p.vertices[(k + 1) % p.vertices.size()].id},
                          {"length_m", pat::edgeLength(p, k)}, {"curved", e.curved}, {"band", e.band}, {"seamAllowanceMm", e.seamAllowanceMm},
                          {"notches", e.notches}, {"sewnBySeam", it == sewnBy.end() ? 0 : it->second}});
        }
        for (const Vec2& q : pat::outline(p)) ol.push_back(pat::v2j(q));
        pieces.push_back({{"id", p.id}, {"name", p.name}, {"area_m2", std::fabs(pat::signedArea(pat::outline(p)))}, {"fabricId", p.fabricId},
                          {"vertices", vs}, {"edges", es}, {"outline", ol}, {"placement", pj["pieces"][pi]["placement"]},
                          {"internalLines", p.lines.size()}});
    }
    nlohmann::json seams = nlohmann::json::array();
    for (const auto& s : d.pattern.seams) {
        const pat::Piece* pa = pat::findPiece(d.pattern, s.a.piece);
        const pat::Piece* pb = pat::findPiece(d.pattern, s.b.piece);
        const int ea = pa ? pat::edgeIndex(*pa, s.a.edge) : -1, eb = pb ? pat::edgeIndex(*pb, s.b.edge) : -1;
        seams.push_back({{"id", s.id}, {"a", {{"piece", s.a.piece}, {"edge", s.a.edge}}}, {"b", {{"piece", s.b.piece}, {"edge", s.b.edge}}},
                         {"length_a_m", ea >= 0 ? pat::edgeLength(*pa, ea) : 0.0f}, {"length_b_m", eb >= 0 ? pat::edgeLength(*pb, eb) : 0.0f},
                         {"direction", "chosen by SewnGarmentBuilder from the 3D arrangement"},
                         // CharacterCreator: the seam's kind, so editors and agents can tell an eased or gathered seam from a mismatch
                         {"gather", s.gather}, {"ply", s.ply}, {"closure", s.closure}});
    }
    const nlohmann::json full = toJson(d);
    return {{"garmentKind", d.garmentKind}, {"editable", d.garmentKind == "pattern"}, {"pieces", pieces}, {"seams", seams},
            {"fitPose", d.pattern.fitPose}, {"fabrics", full["fabrics"]}, {"scene", full["scene"]}, {"issues", issuesToJson(patternIssues(d))}};
}

namespace cmd_detail {
inline void applyOutfitOp(GarmentDocument& next, const std::string& op, const nlohmann::json& c, CommandResult& r, const DesignContext* ctx,
                          const std::string& actor, const std::string& source);   // below
}

inline CommandResult applyDesignCommand(GarmentDocument& doc, const nlohmann::json& c, bool dryRun,
                                        const std::string& actor = "user", const std::string& source = "desktop",
                                        const DesignContext* ctx = nullptr) {
    using namespace cmd_detail;
    CommandResult r;
    r.revisionBefore = r.revisionAfter = doc.revision;
    GarmentDocument next = doc;
    pat::PatternData& d = next.pattern;
    try {
        if (!c.is_object()) throw Fail{"INVALID_COMMAND", "a command must be a JSON object"};
        const std::string op = strArg(c, "op");
        if (std::find(designCommandOps().begin(), designCommandOps().end(), op) == designCommandOps().end())
            throw Fail{"UNKNOWN_COMMAND", "unknown design command '" + op + "'"};
        const bool sceneOrFabric = op == "set_scene" || op == "create_fabric" || op == "update_fabric_visual" || op == "update_fabric_physical" || op == "set_fabric_measurement" ||
                                   op == "rename_fabric" || op == "delete_fabric";
        if (isOutfitOp(op)) {
            if (next.garmentKind != "outfit") throw Fail{"NOT_AN_OUTFIT", "'" + op + "' applies to outfit documents (garmentKind 'outfit')"};
            applyOutfitOp(next, op, c, r, ctx, actor, source);
        } else if (!sceneOrFabric && next.garmentKind == "outfit") {
            throw Fail{"USE_GARMENT_COMMAND", "pattern operations on an outfit address one garment: {\"op\": \"garment_command\", \"instance\": \"g<N>\", \"command\": {...}}"};
        } else if (!sceneOrFabric) {
            requirePattern(next);
        }

        if (op == "add_piece") {
            const std::string name = strArg(c, "name");
            const std::string shape = c.value("shape", std::string("rectangle"));
            std::vector<Vec2> pts;
            if (shape == "rectangle") {
                const float w = numArg(c, "width"), h = numArg(c, "height");
                if (!(w >= 0.02f && w <= 2.5f && h >= 0.02f && h <= 2.5f)) throw Fail{"OUT_OF_RANGE", "width and height must be 0.02-2.5 m"};
                const Vec2 o = c.contains("origin") ? vecArg(c, "origin") : Vec2(-0.5f * w, -h);   // default: top edge at y = 0, centred
                pts = {o, o + Vec2(w, 0.0f), o + Vec2(w, h), o + Vec2(0.0f, h)};
            } else if (shape == "polygon") {
                const auto& a = arg(c, "points");
                if (!a.is_array() || a.size() < 3 || a.size() > 200) throw Fail{"INVALID_TYPE", "'points' must be 3-200 [x, y] pairs"};
                for (const auto& q : a) { Vec2 v; if (!pat::j2v(q, v)) throw Fail{"INVALID_TYPE", "each point must be [x, y]"}; pts.push_back(v); }
            } else throw Fail{"INVALID_ARGUMENT", "shape must be 'rectangle' or 'polygon'"};
            pat::Piece p = pat::makePolygonPiece(d, name, pts);
            if (c.contains("fabric")) { const std::string f = strArg(c, "fabric"); fabric(next, f); p.fabricId = f; }
            if (c.contains("angleDeg")) p.placement.angleDeg = numArg(c, "angleDeg");
            if (c.contains("radius")) p.placement.radius = numArg(c, "radius");
            r.created = {{"piece", p.id}, {"edges", nlohmann::json::array()}, {"vertices", nlohmann::json::array()}};
            for (const auto& e : p.edges) r.created["edges"].push_back(e.id);
            for (const auto& v : p.vertices) r.created["vertices"].push_back(v.id);
            r.summary = "Added piece '" + name + "' (" + std::to_string(pts.size()) + " vertices)";
            d.pieces.push_back(std::move(p));
        } else if (op == "delete_piece") {
            pat::Piece& p = piece(d, c);
            const uint64_t id = p.id;
            const std::string name = p.name;
            const size_t before = d.seams.size();
            d.seams.erase(std::remove_if(d.seams.begin(), d.seams.end(), [&](const pat::SeamData& s) { return s.a.piece == id || s.b.piece == id; }), d.seams.end());
            d.pieces.erase(std::remove_if(d.pieces.begin(), d.pieces.end(), [&](const pat::Piece& q) { return q.id == id; }), d.pieces.end());
            r.summary = "Deleted piece '" + name + "' and " + std::to_string(before - d.seams.size()) + " seam(s) on it";
        } else if (op == "rename_piece") {
            pat::Piece& p = piece(d, c);
            const std::string name = strArg(c, "name");
            r.summary = "Renamed piece '" + p.name + "' to '" + name + "'";
            p.name = name;
        } else if (op == "duplicate_piece" || op == "mirror_piece") {
            pat::Piece& src = piece(d, c);
            const std::string axis = c.value("axis", std::string("x"));   // mirror across the vertical (x) or horizontal (y) axis through the centroid
            if (axis != "x" && axis != "y") throw Fail{"INVALID_ARGUMENT", "axis must be 'x' or 'y'"};
            const bool mirror = op == "mirror_piece" || c.value("mirror", false);
            const bool inPlace = op == "mirror_piece" && !c.value("copy", false);
            pat::Piece p = src;
            if (!inPlace) {   // fresh ids for the copy
                p.id = d.allocId();
                p.name = c.contains("name") ? strArg(c, "name") : src.name + (mirror ? " (mirror)" : " (copy)");
                for (auto& v : p.vertices) v.id = d.allocId();
                for (auto& e : p.edges) e.id = d.allocId();
                for (auto& l : p.lines) l.id = d.allocId();
            }
            if (mirror) {
                const Vec2 cc = centroid(p);
                transformPiece(p, [&](const Vec2& q) { return axis == "x" ? Vec2(2.0f * cc.x - q.x, q.y) : Vec2(q.x, 2.0f * cc.y - q.y); });
                reverseOrientation(p);
            }
            if (c.contains("offset")) { const Vec2 o = vecArg(c, "offset"); transformPiece(p, [&](const Vec2& q) { return q + o; }); }
            if (inPlace) {
                // Seams keep working: edge ids are unchanged by reverseOrientation.
                src = p;
                r.summary = "Mirrored piece '" + p.name + "' across its " + axis + " axis";
            } else {
                r.created = {{"piece", p.id}};
                r.summary = std::string(mirror ? "Mirrored copy" : "Copy") + " of '" + src.name + "' added as '" + p.name + "'";
                d.pieces.push_back(std::move(p));
            }
        } else if (op == "translate_piece") {
            pat::Piece& p = piece(d, c);
            const Vec2 o = vecArg(c, "offset");
            transformPiece(p, [&](const Vec2& q) { return q + o; });
            r.summary = "Moved piece '" + p.name + "' by (" + std::to_string(o.x) + ", " + std::to_string(o.y) + ") m";
        } else if (op == "rotate_piece") {
            pat::Piece& p = piece(d, c);
            const float deg = numArg(c, "degrees");
            const float a = deg * 3.14159265f / 180.0f, cs = std::cos(a), sn = std::sin(a);
            const Vec2 cc = centroid(p);
            transformPiece(p, [&](const Vec2& q) { const Vec2 v = q - cc; return cc + Vec2(cs * v.x - sn * v.y, sn * v.x + cs * v.y); });
            r.summary = "Rotated piece '" + p.name + "' by " + std::to_string(deg) + " deg";
        } else if (op == "move_vertex") {
            pat::Piece& p = piece(d, c);
            const int k = pat::vertexIndex(p, idArg(c, "vertex"));
            if (k < 0) throw Fail{"UNKNOWN_VERTEX", "piece '" + p.name + "' has no such vertex"};
            const Vec2 to = vecArg(c, "to");
            const Vec2 delta = to - p.vertices[k].p;
            // Control points of the two adjacent curved edges move with the vertex (the curve keeps its shape locally).
            const size_t n = p.vertices.size();
            if (p.edges[k].curved) p.edges[k].c1 += delta;
            if (p.edges[(k + n - 1) % n].curved) p.edges[(k + n - 1) % n].c2 += delta;
            p.vertices[k].p = to;
            r.summary = "Moved a vertex of '" + p.name + "' to (" + std::to_string(to.x) + ", " + std::to_string(to.y) + ")";
        } else if (op == "insert_vertex") {
            // Splits edge e at t: the first part keeps the edge id (and its seam); the second part gets a new id.
            pat::Piece& p = piece(d, c);
            const int k = edge(p, c);
            const float t = c.contains("t") ? numArg(c, "t") : 0.5f;
            if (!(t > 0.02f && t < 0.98f)) throw Fail{"OUT_OF_RANGE", "t must be in (0.02, 0.98)"};
            for (const auto& s : d.seams)
                if ((s.a.piece == p.id && s.a.edge == p.edges[k].id) || (s.b.piece == p.id && s.b.edge == p.edges[k].id))
                    throw Fail{"EDGE_SEWN", "edge is sewn (seam " + std::to_string(s.id) + "): remove the seam before splitting it"};
            const Vec2 at = pat::edgePoint(p, k, t);
            pat::Vertex v{d.allocId(), at};
            pat::EdgeData second = p.edges[k];
            second.id = d.allocId();
            second.name = p.edges[k].name + "b";
            second.notches.clear();
            if (p.edges[k].curved) {   // de Casteljau split of the cubic
                const Vec2 a = p.vertices[k].p, b = p.vertices[(k + 1) % p.vertices.size()].p;
                const Vec2 q0 = glm::mix(a, p.edges[k].c1, t), q1 = glm::mix(p.edges[k].c1, p.edges[k].c2, t), q2 = glm::mix(p.edges[k].c2, b, t);
                const Vec2 r0 = glm::mix(q0, q1, t), r1 = glm::mix(q1, q2, t);
                p.edges[k].c1 = q0; p.edges[k].c2 = r0;
                second.c1 = r1; second.c2 = q2;
            }
            std::vector<float> keep;
            for (float x : p.edges[k].notches) { if (x < t) keep.push_back(x / t); else if (x > t) second.notches.push_back((x - t) / (1.0f - t)); }
            p.edges[k].notches = keep;
            p.vertices.insert(p.vertices.begin() + k + 1, v);
            p.edges.insert(p.edges.begin() + k + 1, second);
            r.created = {{"vertex", v.id}, {"edge", second.id}};
            r.summary = "Split edge '" + p.edges[k].name + "' of '" + p.name + "' at t = " + std::to_string(t);
        } else if (op == "remove_vertex") {
            // Joins the two edges at the vertex into one straight edge (the first edge's id survives).
            pat::Piece& p = piece(d, c);
            const int k = pat::vertexIndex(p, idArg(c, "vertex"));
            if (k < 0) throw Fail{"UNKNOWN_VERTEX", "piece '" + p.name + "' has no such vertex"};
            if (p.vertices.size() <= 3) throw Fail{"TOO_FEW_VERTICES", "a piece needs at least 3 vertices"};
            const size_t n = p.vertices.size();
            const size_t prevE = (k + n - 1) % n, nextE = k;
            for (const auto& s : d.seams)
                for (const auto& e : {s.a, s.b})
                    if (e.piece == p.id && (e.edge == p.edges[prevE].id || e.edge == p.edges[nextE].id))
                        throw Fail{"EDGE_SEWN", "an edge at this vertex is sewn (seam " + std::to_string(s.id) + "): remove the seam first"};
            p.edges[prevE].curved = false;
            p.edges[prevE].notches.clear();
            p.vertices.erase(p.vertices.begin() + k);
            p.edges.erase(p.edges.begin() + nextE);
            r.summary = "Removed a vertex of '" + p.name + "' (edges joined)";
        } else if (op == "set_edge_curve") {
            pat::Piece& p = piece(d, c);
            const int k = edge(p, c);
            const auto& v = arg(c, "controls");
            if (v.is_null()) { p.edges[k].curved = false; r.summary = "Straightened edge '" + p.edges[k].name + "'"; }
            else {
                if (!v.is_array() || v.size() != 2) throw Fail{"INVALID_TYPE", "'controls' must be [[x, y], [x, y]] or null"};
                Vec2 c1, c2;
                if (!pat::j2v(v[0], c1) || !pat::j2v(v[1], c2)) throw Fail{"INVALID_TYPE", "'controls' must be [[x, y], [x, y]]"};
                p.edges[k].curved = true; p.edges[k].c1 = c1; p.edges[k].c2 = c2;
                r.summary = "Curved edge '" + p.edges[k].name + "' of '" + p.name + "'";
            }
        } else if (op == "rename_edge") {
            pat::Piece& p = piece(d, c);
            const int k = edge(p, c);
            const std::string name = strArg(c, "name");
            for (const auto& e : p.edges) if (e.name == name && e.id != p.edges[k].id) throw Fail{"DUPLICATE_NAME", "piece '" + p.name + "' already has an edge named '" + name + "'"};
            r.summary = "Renamed edge '" + p.edges[k].name + "' to '" + name + "'";
            p.edges[k].name = name;
        } else if (op == "set_seam_allowance") {
            pat::Piece& p = piece(d, c);
            const float mm = numArg(c, "mm");
            if (c.contains("edge")) { p.edges[edge(p, c)].seamAllowanceMm = mm; r.summary = "Set a seam allowance of '" + p.name + "' to " + std::to_string(mm) + " mm"; }
            else { for (auto& e : p.edges) e.seamAllowanceMm = mm; r.summary = "Set all seam allowances of '" + p.name + "' to " + std::to_string(mm) + " mm"; }
        } else if (op == "add_notch" || op == "remove_notch") {
            pat::Piece& p = piece(d, c);
            const int k = edge(p, c);
            const float t = numArg(c, "t");
            auto& ns = p.edges[k].notches;
            if (op == "add_notch") { ns.push_back(t); std::sort(ns.begin(), ns.end()); r.summary = "Added a notch on '" + p.edges[k].name + "' at t = " + std::to_string(t); }
            else {
                const auto it = std::find_if(ns.begin(), ns.end(), [&](float x) { return std::fabs(x - t) < 1e-3f; });
                if (it == ns.end()) throw Fail{"UNKNOWN_NOTCH", "no notch at t = " + std::to_string(t)};
                ns.erase(it);
                r.summary = "Removed a notch on '" + p.edges[k].name + "'";
            }
        } else if (op == "add_internal_line") {
            pat::Piece& p = piece(d, c);
            const std::string type = strArg(c, "type");
            if (type != "dart" && type != "fold" && type != "marking" && type != "pleat") throw Fail{"INVALID_ARGUMENT", "type must be dart, fold, pleat or marking"};
            const auto& a = arg(c, "points");
            if (!a.is_array() || a.size() < 2 || a.size() > 64) throw Fail{"INVALID_TYPE", "'points' must be 2-64 [x, y] pairs"};
            pat::InternalLine l;
            l.id = d.allocId();
            l.type = type;
            for (const auto& q : a) { Vec2 v; if (!pat::j2v(q, v)) throw Fail{"INVALID_TYPE", "each point must be [x, y]"}; l.points.push_back(v); }
            r.created = {{"line", l.id}};
            r.summary = "Added a " + type + " line to '" + p.name + "' (construction marking; not simulated)";
            p.lines.push_back(l);
        } else if (op == "remove_internal_line") {
            pat::Piece& p = piece(d, c);
            const uint64_t id = idArg(c, "line");
            const size_t n = p.lines.size();
            p.lines.erase(std::remove_if(p.lines.begin(), p.lines.end(), [&](const pat::InternalLine& l) { return l.id == id; }), p.lines.end());
            if (p.lines.size() == n) throw Fail{"UNKNOWN_LINE", "no internal line " + std::to_string(id)};
            r.summary = "Removed an internal line of '" + p.name + "'";
        } else if (op == "set_grainline") {
            pat::Piece& p = piece(d, c);
            p.grainStart = vecArg(c, "start");
            p.grainEnd = vecArg(c, "end");
            if (glm::length(p.grainEnd - p.grainStart) < 0.01f) throw Fail{"OUT_OF_RANGE", "grainline must be at least 1 cm long"};
            r.summary = "Set the grainline of '" + p.name + "'";
        } else if (op == "set_band_edge") {
            pat::Piece& p = piece(d, c);
            const int k = edge(p, c);
            p.edges[k].band = boolArg(c, "band");
            r.summary = std::string(p.edges[k].band ? "Marked" : "Unmarked") + " edge '" + p.edges[k].name + "' of '" + p.name + "' as a body band";
        } else if (op == "set_edge_facing") {
            pat::Piece& p = piece(d, c);
            const int k = edge(p, c);
            p.edges[k].faced = boolArg(c, "faced");
            r.summary = "edge '" + p.edges[k].name + "' of '" + p.name + "' " + (p.edges[k].faced ? "has a facing" : "has no facing");
        } else if (op == "set_piece_layers") {
            pat::Piece& p = piece(d, c);
            const float n = numArg(c, "layers");
            if (n != std::floor(n) || n < 1.0f || n > 4.0f) throw Fail{"OUT_OF_RANGE", "'layers' must be 1, 2, 3 or 4"};
            p.layers = static_cast<int>(n);
            r.summary = "'" + p.name + "' is made of " + std::to_string(p.layers) + (p.layers == 1 ? " layer" : " layers") + " of cloth";
        } else if (op == "add_seam") {
            const auto& a = arg(c, "a");
            const auto& b = arg(c, "b");
            pat::Piece& pa = piece(d, a, "piece");
            const int ea = edge(pa, a, "edge");
            pat::Piece& pb = piece(d, b, "piece");
            const int eb = edge(pb, b, "edge");
            pat::SeamData s{d.allocId(), {pa.id, pa.edges[ea].id}, {pb.id, pb.edges[eb].id}, c.contains("ply") && boolArg(c, "ply"), c.contains("gather") && boolArg(c, "gather"), c.contains("closure") ? strArg(c, "closure") : std::string()};
            r.created = {{"seam", s.id}};
            r.summary = "Sewed '" + pa.name + "/" + pa.edges[ea].name + "' to '" + pb.name + "/" + pb.edges[eb].name + "'";
            d.seams.push_back(s);
        } else if (op == "remove_seam") {
            const uint64_t id = idArg(c, "seam");
            const size_t n = d.seams.size();
            d.seams.erase(std::remove_if(d.seams.begin(), d.seams.end(), [&](const pat::SeamData& s) { return s.id == id; }), d.seams.end());
            if (d.seams.size() == n) throw Fail{"UNKNOWN_SEAM", "no seam " + std::to_string(id)};
            r.summary = "Removed seam " + std::to_string(id);
        } else if (op == "set_placement") {
            pat::Piece& p = piece(d, c);
            pat::Placement& pl = p.placement;
            if (c.contains("mode")) pl.mode = strArg(c, "mode");
            for (const char* k : {"radius", "flare", "angleDeg", "centerX", "centerZ", "yOffset", "zCenter", "curvature", "curveLimitX", "capHeight", "rise", "legShare", "clearance"})
                if (c.contains(k)) {
                    const float v = numArg(c, k);
                    std::string key = k;
                    if (key == "radius") pl.radius = v; else if (key == "flare") pl.flare = v; else if (key == "angleDeg") pl.angleDeg = v;
                    else if (key == "centerX") pl.centerX = v; else if (key == "centerZ") pl.centerZ = v; else if (key == "yOffset") pl.yOffset = v;
                    else if (key == "zCenter") pl.zCenter = v; else if (key == "curvature") pl.curvature = v; else if (key == "curveLimitX") pl.curveLimitX = v;
                    else if (key == "capHeight") pl.capHeight = v; else if (key == "rise") pl.rise = v; else if (key == "legShare") pl.legShare = v; else pl.clearance = v;
                }
            if (c.contains("autoCenter")) pl.autoCenter = boolArg(c, "autoCenter");
            if (c.contains("back")) pl.back = boolArg(c, "back");
            if (c.contains("side")) pl.side = numArg(c, "side") < 0.0f ? -1 : 1;
            if (c.contains("yReference")) pl.yReference = strArg(c, "yReference");
            r.summary = "Changed the placement of '" + p.name + "' (" + pl.mode + ")";
        } else if (op == "compose_garment") {
            // Drafting again replaces every piece: work done by hand is only given up when that is asked for.
            const bool byHand = !d.pieces.empty() && (!d.design.is_object() || d.design.value("edited", false));
            if (byHand && !(c.contains("replace_edits") && boolArg(c, "replace_edits")))
                throw Fail{"HAND_EDITS", "the pattern has pieces drawn or changed by hand; drafting the design again would replace them (replace_edits: true does)"};
            const compose::Draft draft = composeInto(next, d, arg(c, "design"), ctx);
            r.created = {{"pieces", nlohmann::json::array()}, {"decisions", draft.decisions}, {"design", d.design}};
            for (const auto& p : d.pieces) r.created["pieces"].push_back({{"id", p.id}, {"name", p.name}});
            r.summary = "Drafted a " + d.design.value("type", std::string()) + " from its design (" + std::to_string(d.pieces.size()) + " pieces, " + std::to_string(d.seams.size()) + " seams)";
        } else if (op == "set_fit_pose") {
            d.fitPose = strArg(c, "pose");
            r.summary = "Fit pose set to " + d.fitPose;
        } else if (op == "create_fabric") {
            FabricEntry f;
            f.name = strArg(c, "name");
            f.id = c.contains("id") ? strArg(c, "id") : "";
            if (f.id.empty()) { int k = 1; do { f.id = "fabric_" + std::to_string(k++); } while (std::any_of(next.fabrics.begin(), next.fabrics.end(), [&](const FabricEntry& x) { return x.id == f.id; })); }
            f.category = c.value("category", f.category);
            f.physical.presetId = c.value("physicalPreset", f.physical.presetId);
            FabricPresetId pid{};
            if (!parseFabricPresetId(f.physical.presetId, pid)) throw Fail{"INVALID_MATERIAL", "unknown physical preset '" + f.physical.presetId + "'"};
            const FabricPreset& p = FabricPresets::get(pid);
            f.visual.color = c.contains("color") ? colorArg(c, "color") : p.baseColor;
            f.visual.roughness = c.contains("roughness") ? numArg(c, "roughness") : p.roughness;
            f.visual.sheen = p.sheen;
            if (c.contains("textureAsset")) f.visual.textureAsset = strArg(c, "textureAsset");
            r.created = {{"fabric", f.id}};
            r.summary = "Created fabric '" + f.name + "' (" + f.id + "; physical: ESTIMATED preset " + f.physical.presetId + ")";
            next.fabrics.push_back(f);
        } else if (op == "update_fabric_visual") {
            // Visual only: the physical preset and provenance are untouched.
            FabricEntry& f = fabric(next, strArg(c, "fabric"));
            if (c.contains("color")) f.visual.color = colorArg(c, "color");
            if (c.contains("roughness")) f.visual.roughness = numArg(c, "roughness");
            if (c.contains("sheen")) f.visual.sheen = numArg(c, "sheen");
            if (c.contains("textureAsset")) { const auto& t = c.at("textureAsset"); if (t.is_null()) f.visual.textureAsset.clear(); else f.visual.textureAsset = strArg(c, "textureAsset"); }
            if (c.contains("textureScaleM")) f.visual.textureScaleM = numArg(c, "textureScaleM");
            if (c.contains("textureRotationDeg")) f.visual.textureRotationDeg = numArg(c, "textureRotationDeg");
            r.summary = "Changed the appearance of fabric '" + f.name + "' (render-only)";
        } else if (op == "update_fabric_physical") {
            // Physical only: the appearance is untouched. Only ESTIMATED presets can be chosen here; a verified status
            // needs a dataset file (validated) and is never set implicitly.
            FabricEntry& f = fabric(next, strArg(c, "fabric"));
            const std::string preset = strArg(c, "physicalPreset");
            FabricPresetId pid{};
            if (!parseFabricPresetId(preset, pid)) throw Fail{"INVALID_MATERIAL", "unknown physical preset '" + preset + "'"};
            f.physical.presetId = preset;
            f.physical.provenanceStatus = MaterialProvenanceStatus::Estimated;
            f.physical.provenanceNote = "Estimated simulation preset - NOT laboratory calibrated";
            f.physical.verifiedDatasetPath.clear();
            f.physical.measurement = nullptr;
            r.summary = "Fabric '" + f.name + "' now simulates as ESTIMATED preset " + preset;
        } else if (op == "set_fabric_measurement") {
            // A laboratory record for a fabric (null: back to the preset alone). What the record does not have stays the
            // preset's estimate; its origin is kept and never raised to "verified" here.
            FabricEntry& f = fabric(next, strArg(c, "fabric"));
            nlohmann::json given = arg(c, "record");
            if (given.is_string()) {   // the id of a record of the library
                std::string error;
                given = measured::libraryRecord(given.get<std::string>(), error);
                if (!error.empty()) throw Fail{"INVALID_MEASUREMENT", error};
            }
            if (given.is_null()) {
                f.physical.measurement = nullptr;
                f.physical.provenanceStatus = MaterialProvenanceStatus::Estimated;
                f.physical.provenanceNote = "Estimated simulation preset - NOT laboratory calibrated";
                r.summary = "Fabric '" + f.name + "' simulates as ESTIMATED preset " + f.physical.presetId + " again";
            } else {
                FabricSpecimenRecord record;
                clo3d::ValidationResult issues;
                if (!given.is_object() || !FabricMeasurementParser::parseJSON(given.dump(), record, issues))
                    throw Fail{"INVALID_MEASUREMENT", issues.issues.empty() ? "'record' must be a fabric measurement record" : issues.issues.front().message};
                const bool real = record.isRealPhysicalMeasurement(), published = record.provenance.dataOrigin == "PUBLISHED_LITERATURE_SUMMARY";
                f.physical.measurement = FabricMeasurementParser::serializeToJSON(record);
                f.physical.provenanceStatus = real || published ? MaterialProvenanceStatus::MeasuredUnverified : MaterialProvenanceStatus::Synthetic;
                f.physical.verifiedDatasetPath.clear();
                f.physical.provenanceNote = "Record " + record.specimenId + ", " + (record.provenance.laboratoryOrSource.empty() ? std::string("source not given") : record.provenance.laboratoryOrSource) +
                                            (record.provenance.auditReason.empty() ? std::string() : ": " + record.provenance.auditReason);
                FabricPresetId pid{};
                parseFabricPresetId(f.physical.presetId, pid);
                const measured::Fabric m = measured::resolve(record, FabricPresets::get(pid));
                size_t known = 0;
                for (const auto& p : m.properties) known += p.source != "estimated";
                r.created = {{"fabric", f.id}, {"properties", measured::propertiesJson(m)}, {"warnings", m.warnings}, {"provenanceStatus", provenanceToString(f.physical.provenanceStatus)}};
                r.summary = "Fabric '" + f.name + "' uses record " + record.specimenId + ": " + std::to_string(known) + " of " + std::to_string(m.properties.size()) + " values from it, the rest estimated (" +
                            provenanceToString(f.physical.provenanceStatus) + ")";
            }
        } else if (op == "rename_fabric") {
            FabricEntry& f = fabric(next, strArg(c, "fabric"));
            const std::string name = strArg(c, "name");
            r.summary = "Renamed fabric '" + f.name + "' to '" + name + "'";
            f.name = name;
        } else if (op == "delete_fabric") {
            const std::string id = strArg(c, "fabric");
            fabric(next, id);
            for (const auto& p : d.pieces) if (p.fabricId == id) throw Fail{"FABRIC_IN_USE", "fabric '" + id + "' is assigned to piece '" + p.name + "'"};
            for (const auto& i : next.instances) {
                if (i.fabricId == id) throw Fail{"FABRIC_IN_USE", "fabric '" + id + "' is assigned to garment " + i.instanceId};
                for (const auto& p : i.garment.pattern.pieces)
                    if (p.fabricId == id) throw Fail{"FABRIC_IN_USE", "fabric '" + id + "' is assigned to piece '" + p.name + "' of garment " + i.instanceId};
            }
            if ((next.garmentKind == "pattern" || next.garmentKind == "outfit") && next.fabrics.size() == 1)
                throw Fail{"FABRIC_IN_USE", "a pattern or outfit document keeps at least one fabric (the default)"};
            next.fabrics.erase(std::remove_if(next.fabrics.begin(), next.fabrics.end(), [&](const FabricEntry& f) { return f.id == id; }), next.fabrics.end());
            r.summary = "Deleted fabric '" + id + "'";
        } else if (op == "assign_fabric") {
            const std::string id = strArg(c, "fabric");
            const FabricEntry& f = fabric(next, id);
            if (c.contains("piece")) { pat::Piece& p = piece(d, c); p.fabricId = id; r.summary = "Assigned fabric '" + f.name + "' to '" + p.name + "'"; }
            else { for (auto& p : d.pieces) p.fabricId = id; r.summary = "Assigned fabric '" + f.name + "' to all " + std::to_string(d.pieces.size()) + " pieces"; }
        } else if (op == "set_scene") {
            SceneSettings& s = next.scene;
            if (c.contains("background")) s.background = colorArg(c, "background");
            if (c.contains("camera")) s.camera = strArg(c, "camera");
            if (c.contains("lightIntensity")) s.lightIntensity = numArg(c, "lightIntensity");
            if (c.contains("width")) s.width = static_cast<int>(numArg(c, "width"));
            if (c.contains("height")) s.height = static_cast<int>(numArg(c, "height"));
            if (c.contains("showAvatar")) s.showAvatar = boolArg(c, "showAvatar");
            r.summary = "Updated the scene (camera " + s.camera + ")";
        }
        if (d.design.is_object() && !sceneOrFabric && op != "compose_garment" && op != "assign_fabric" && next.garmentKind == "pattern") d.design["edited"] = true;
    } catch (const Fail& f) {
        r.ok = false;
        r.errorCode = f.code;
        r.errorMessage = f.message;
        return r;
    } catch (const std::exception& e) {
        r.ok = false;
        r.errorCode = "INVALID_COMMAND";
        r.errorMessage = e.what();
        return r;
    }

    r.issues = patternIssues(next);
    const ValidationResult vr = validate(next);
    if (!vr.valid) {
        r.ok = false;
        r.errorCode = vr.errorCode;
        r.errorMessage = vr.errorMessage;
        return r;
    }
    r.ok = true;
    if (dryRun) return r;
    next.revision++;
    next.metadata.updatedAtIso = nowIsoUtc();
    next.revisionHistory.push_back({next.revision, next.metadata.updatedAtIso, actor, source, r.summary, next.construction.fingerprintHex,
                                    {{std::string("command.") + c.at("op").get<std::string>(), nullptr, c}}});
    doc = std::move(next);
    r.revisionAfter = doc.revision;
    return r;
}

// ---- outfit operations (schema v4) ------------------------------------------------------------------------------

namespace cmd_detail {

inline GarmentInstance& instance(GarmentDocument& d, const nlohmann::json& c) {
    const std::string id = strArg(c, "instance");
    GarmentInstance* i = findInstance(d, id);
    if (!i) throw Fail{"UNKNOWN_INSTANCE", "no garment '" + id + "' in the outfit"};
    return *i;
}

inline std::string allocInstanceId(GarmentDocument& d) { return "g" + std::to_string(d.nextInstance++); }

// Style parameters of a garment (the shared simulation / resolution parameters are the outfit's, not a garment's).
inline bool isStyleParameter(const GarmentDocument& g, const std::string& name) {
    if (name == "meshSpacingM" || name == "collisionOffsetM" || name == "surfaceContact" || name == "selfCollision" || name == "pressedSeams" || name == "contactFriction" || name == "joinedSeams" || name == "movingFit" || name == "crossingGuard" || name == "threadStretch") return false;
    for (const auto& p : listParameters(g)) if (p.name == name) return true;
    return false;
}

inline void applyOutfitOp(GarmentDocument& next, const std::string& op, const nlohmann::json& c, CommandResult& r, const DesignContext* ctx,
                          const std::string& actor, const std::string& source) {
    if (op == "add_garment") {
        if (next.instances.size() >= kMaxOutfitInstances) throw Fail{"OUT_OF_RANGE", "an outfit holds at most " + std::to_string(kMaxOutfitInstances) + " garments"};
        const std::string style = strArg(c, "style");
        if (!isRegisteredStyle(style) && style != "pattern")
            throw Fail{"UNKNOWN_STYLE", "unknown garment style '" + style + "' (list_garment_styles shows the library)"};
        GarmentInstance inst;
        inst.garment = createDefault(style, c.contains("name") ? strArg(c, "name") : "", actor, source);
        inst.origin = "style:" + style;
        if (style == "pattern") {
            if (c.contains("design")) {
                const compose::Draft draft = composeInto(next, inst.garment.pattern, c.at("design"), ctx);
                r.created["decisions"] = draft.decisions;
                if (!c.contains("name")) inst.garment.name = "Designed " + inst.garment.pattern.design.value("type", std::string());
                inst.origin = "design";
            } else if (c.contains("pattern")) {
                std::string perr;
                if (!pat::fromJson(c.at("pattern"), inst.garment.pattern, perr)) throw Fail{"INVALID_PATTERN", perr};
                inst.origin = "pattern_data";
            } else {
                const std::string tmpl = c.value("template", std::string("blank"));
                if (tmpl == "aline_skirt") {
                    if (!ctx || !ctx->landmarks) throw Fail{"BODY_REQUIRED", "the aline_skirt template is sized from the avatar; no body context was given"};
                    inst.garment.pattern = pat::templateAlineSkirt(*ctx->landmarks);
                    if (!c.contains("name")) inst.garment.name = "A-line Skirt (pattern)";
                } else if (tmpl != "blank") {
                    throw Fail{"UNKNOWN_TEMPLATE", "template must be 'aline_skirt' or 'blank'"};
                }
                inst.origin = "template:" + tmpl;
            }
        } else if (c.contains("template") || c.contains("pattern") || c.contains("design")) {
            throw Fail{"INVALID_ARGUMENTS", "'template', 'pattern' and 'design' apply to style 'pattern' only"};
        }
        if (c.contains("parameters")) {
            const auto& ps = c.at("parameters");
            if (!ps.is_object()) throw Fail{"INVALID_TYPE", "'parameters' must be an object"};
            for (const auto& [k, v] : ps.items()) {
                if (!isStyleParameter(inst.garment, k)) throw Fail{"UNKNOWN_PARAMETER", "'" + k + "' is not a style parameter of " + style};
                const ValidationResult pr = setParameter(inst.garment, k, v, false, actor, source);
                if (!pr.valid) throw Fail{pr.errorCode, pr.errorMessage};
            }
        }
        if (c.contains("fabric")) inst.fabricId = strArg(c, "fabric");
        int maxLayer = -1;
        for (const auto& i : next.instances) maxLayer = std::max(maxLayer, i.layer);
        inst.layer = c.contains("layer") ? static_cast<int>(numArg(c, "layer")) : std::min(maxLayer + 1, kMaxOutfitLayer);
        inst.garment.fabrics.clear();
        inst.garment.revisionHistory.clear();
        inst.instanceId = allocInstanceId(next);
        r.created["instance"] = inst.instanceId;
        r.summary = "Added garment " + inst.instanceId + " '" + inst.garment.name + "' (" + style + ", layer " + std::to_string(inst.layer) + ")";
        next.instances.push_back(std::move(inst));
    } else if (op == "remove_garment") {
        const std::string id = instance(next, c).instanceId;
        next.instances.erase(std::remove_if(next.instances.begin(), next.instances.end(), [&](const GarmentInstance& i) { return i.instanceId == id; }), next.instances.end());
        r.summary = "Removed garment " + id;
    } else if (op == "duplicate_garment") {
        if (next.instances.size() >= kMaxOutfitInstances) throw Fail{"OUT_OF_RANGE", "an outfit holds at most " + std::to_string(kMaxOutfitInstances) + " garments"};
        GarmentInstance copy = instance(next, c);
        const std::string from = copy.instanceId;
        copy.instanceId = allocInstanceId(next);
        copy.garment.name = c.contains("name") ? strArg(c, "name") : copy.garment.name + " copy";
        copy.origin = "duplicated_from:" + from;
        r.created = {{"instance", copy.instanceId}};
        r.summary = "Duplicated garment " + from + " as " + copy.instanceId;
        next.instances.push_back(std::move(copy));
    } else if (op == "rename_garment") {
        GarmentInstance& i = instance(next, c);
        const std::string name = strArg(c, "name");
        r.summary = "Renamed garment " + i.instanceId + " to '" + name + "'";
        i.garment.name = name;
    } else if (op == "set_garment_parameter") {
        GarmentInstance& i = instance(next, c);
        const std::string p = strArg(c, "parameter");
        if (!isStyleParameter(i.garment, p))
            throw Fail{"UNKNOWN_PARAMETER", "'" + p + "' is not a style parameter of garment " + i.instanceId + " (" + i.garment.garmentKind +
                                                "); materials are assigned with assign_garment_fabric"};
        ParameterDelta delta;
        const ValidationResult pr = setParameter(i.garment, p, arg(c, "value"), false, actor, source, &delta);
        if (!pr.valid) throw Fail{pr.errorCode, pr.errorMessage};
        r.summary = "Set " + p + " of garment " + i.instanceId + " to " + arg(c, "value").dump();
    } else if (op == "set_garment_visibility") {
        GarmentInstance& i = instance(next, c);
        i.visible = boolArg(c, "visible");
        r.summary = std::string(i.visible ? "Showed" : "Hid") + " garment " + i.instanceId;
    } else if (op == "set_garment_layer") {
        GarmentInstance& i = instance(next, c);
        const float l = numArg(c, "layer");
        if (l != std::floor(l)) throw Fail{"INVALID_TYPE", "'layer' must be an integer"};
        i.layer = static_cast<int>(l);
        r.summary = "Garment " + i.instanceId + " moved to layer " + std::to_string(i.layer);
    } else if (op == "set_garment_placement" || op == "nudge_garment") {
        GarmentInstance& i = instance(next, c);
        const bool rel = op == "nudge_garment";
        bool any = false;
        for (const char* k : {"dx", "dy", "dz", "yawDeg"}) {
            if (!c.contains(k)) continue;
            any = true;
            const float v = numArg(c, k);
            float& f = std::string(k) == "dx" ? i.placement.dx : std::string(k) == "dy" ? i.placement.dy : std::string(k) == "dz" ? i.placement.dz : i.placement.yawDeg;
            f = rel ? f + v : v;
        }
        if (!any) throw Fail{"MISSING_ARGUMENT", "give at least one of dx, dy, dz (m) and yawDeg"};
        char buf[160];
        std::snprintf(buf, sizeof(buf), "Placed garment %s at offset (%.3f, %.3f, %.3f) m, yaw %.1f deg", i.instanceId.c_str(), i.placement.dx, i.placement.dy,
                      i.placement.dz, i.placement.yawDeg);
        r.summary = buf;
    } else if (op == "reset_garment_placement") {
        GarmentInstance& i = instance(next, c);
        i.placement = InstancePlacement{};
        r.summary = "Garment " + i.instanceId + " returned to its own arrangement";
    } else if (op == "assign_garment_fabric") {
        GarmentInstance& i = instance(next, c);
        const auto& v = arg(c, "fabric");
        if (v.is_null()) {
            i.fabricId.clear();
            r.summary = "Garment " + i.instanceId + " uses its registered default material again";
        } else {
            const std::string id = strArg(c, "fabric");
            const FabricEntry* f = findFabric(next, id);
            if (!f) throw Fail{"UNKNOWN_FABRIC", "no fabric '" + id + "'"};
            const std::string before = componentDocument(next, i).material.presetId;
            i.fabricId = id;
            const std::string after = componentDocument(next, i).material.presetId;
            r.summary = "Assigned fabric '" + f->name + "' to garment " + i.instanceId +
                        (i.garment.garmentKind == "pattern" ? " (pieces without their own fabric)"
                                                            : (before == after ? " (physical preset unchanged: " + after + ")"
                                                                               : " (physical preset " + before + " -> " + after + ", ESTIMATED)"));
        }
    } else if (op == "garment_command") {
        GarmentInstance& i = instance(next, c);
        const auto& inner = arg(c, "command");
        if (!inner.is_object() || !inner.contains("op") || !inner["op"].is_string()) throw Fail{"INVALID_COMMAND", "'command' must be a design command object"};
        const std::string iop = inner["op"].get<std::string>();
        if (isOutfitOp(iop) || iop == "set_scene" || iop == "create_fabric" || iop == "update_fabric_visual" || iop == "update_fabric_physical" || op == "set_fabric_measurement" ||
            iop == "rename_fabric" || iop == "delete_fabric")
            throw Fail{"INVALID_COMMAND", "'" + iop + "' is an outfit-level command; send it directly, not inside garment_command"};
        if (i.garment.garmentKind != "pattern")
            throw Fail{"NOT_EDITABLE", "garment " + i.instanceId + " is generator-controlled (" + i.garment.garmentKind +
                                           "); change its style parameters, or convert it with convert_garment_to_pattern where supported"};
        GarmentDocument component = componentDocument(next, i);
        component.pattern = i.garment.pattern;   // the garment's own pieces (without the instance fabric filled in)
        const CommandResult ir = applyDesignCommand(component, inner, false, actor, source, ctx);
        if (!ir.ok) throw Fail{ir.errorCode, "garment " + i.instanceId + ": " + ir.errorMessage};
        i.garment.pattern = component.pattern;
        if (iop == "compose_garment") next.fabrics = component.fabrics;   // the design's own fabrics join the outfit's library
        r.created = ir.created;
        r.summary = i.instanceId + ": " + ir.summary;
    } else if (op == "convert_garment_to_pattern") {
        if (next.instances.size() >= kMaxOutfitInstances && c.value("keepOriginal", true))
            throw Fail{"OUT_OF_RANGE", "an outfit holds at most " + std::to_string(kMaxOutfitInstances) + " garments"};
        GarmentInstance& src = instance(next, c);
        if (!ctx || !ctx->landmarks || !ctx->aPoseJoints) throw Fail{"BODY_REQUIRED", "conversion builds both forms on the avatar; no body context was given"};
        const bool keep = c.contains("keepOriginal") ? boolArg(c, "keepOriginal") : true;
        const bool approx = c.value("approximate", false);
        const conv::ConversionResult cr = conv::convertRegistered(componentDocument(next, src), *ctx->landmarks, *ctx->aPoseJoints, approx);
        if (!cr.ok) throw Fail{cr.errorCode, cr.errorMessage};
        GarmentInstance out;
        out.garment = createDefault("pattern", src.garment.name + " (pattern)", actor, source);
        out.garment.pattern = cr.pattern;
        out.garment.fabrics.clear();
        out.garment.revisionHistory.clear();
        out.layer = src.layer;
        out.placement = src.placement;
        out.fabricId = src.fabricId;
        if (out.fabricId.empty()) {
            // The generator's default material as a library fabric, so the pattern simulates with the same ESTIMATED preset.
            const std::string def = fabricPresetIdToString(defaultFabricPresetForKind(src.garment.garmentKind));
            for (const auto& f : next.fabrics) if (f.physical.presetId == def) { out.fabricId = f.id; break; }
            if (out.fabricId.empty()) {
                FabricEntry f;
                int k = 1;
                do { f.id = "fabric_" + std::to_string(k++); } while (findFabric(next, f.id));
                FabricPresetId pid{};
                parseFabricPresetId(def, pid);
                const FabricPreset& fp = FabricPresets::get(pid);
                f.name = fp.name;
                f.physical.presetId = def;
                f.visual.color = fp.baseColor;
                f.visual.roughness = fp.roughness;
                f.visual.sheen = fp.sheen;
                next.fabrics.push_back(f);
                out.fabricId = f.id;
            }
        }
        out.origin = "converted_from:" + src.instanceId;
        const std::string srcId = src.instanceId;
        if (keep) src.visible = false;
        else next.instances.erase(std::remove_if(next.instances.begin(), next.instances.end(), [&](const GarmentInstance& i) { return i.instanceId == srcId; }), next.instances.end());
        out.instanceId = allocInstanceId(next);
        r.created = {{"instance", out.instanceId},
                     {"conversion", {{"constructionIdentical", cr.constructionIdentical}, {"generatorFingerprint", hex64(cr.generatorFingerprint)},
                                     {"patternFingerprint", hex64(cr.patternFingerprint)}, {"settingDifferences", cr.settingDifferences}}}};
        r.summary = "Converted garment " + srcId + " into editable pattern garment " + out.instanceId + " (construction identical; " +
                    std::to_string(cr.settingDifferences.size()) + " simulation/fit setting difference(s) reported)" + (keep ? "; original kept hidden" : "; original removed");
        next.instances.push_back(std::move(out));
    }
}

} // namespace cmd_detail

// Read-only view of an outfit for editors and agents: garments with their construction identity, style parameters
// (registered) or piece summary (pattern), conversion capability, fabric library, scene and issues.
inline nlohmann::json outfitView(const GarmentDocument& d) {
    nlohmann::json gs = nlohmann::json::array();
    for (const auto& i : d.instances) {
        const GarmentDocument comp = componentDocument(d, i);
        nlohmann::json params = nlohmann::json::array();
        for (const auto& p : listParameters(i.garment)) {
            if (p.name == "meshSpacingM" || p.name == "collisionOffsetM" || p.name == "surfaceContact" || p.name == "selfCollision" || p.name == "pressedSeams" || p.name == "contactFriction" || p.name == "joinedSeams" || p.name == "movingFit" || p.name == "crossingGuard" || p.name == "threadStretch") continue;
            params.push_back({{"name", p.name}, {"label", p.label}, {"kind", p.kind}, {"unit", p.unit}, {"min", p.minVal}, {"max", p.maxVal}, {"value", p.currentValue}});
        }
        const conv::Capability cap = conv::capability(i.garment.garmentKind);
        nlohmann::json g = instanceToJson(i);
        g.erase("garment");
        g["name"] = i.garment.name;
        g["garmentKind"] = i.garment.garmentKind;
        g["control"] = i.garment.garmentKind == "pattern" ? "editable_pattern" : "parametric_generator";
        g["parameters"] = params;
        g["fitPose"] = comp.avatar.fitPose;
        g["physicalPreset"] = i.garment.garmentKind == "pattern" ? "" : comp.material.presetId;
        if (i.garment.garmentKind == "pattern") {
            nlohmann::json pcs = nlohmann::json::array();
            for (const auto& p : i.garment.pattern.pieces)
                pcs.push_back({{"id", p.id}, {"name", p.name}, {"vertices", p.vertices.size()}, {"fabricId", p.fabricId.empty() ? i.fabricId : p.fabricId}});
            g["pieces"] = pcs;
            g["seams"] = i.garment.pattern.seams.size();
        } else {
            g["conversion"] = {{"convertible", cap.convertible}, {"code", cap.code}, {"reason", cap.reason}};
        }
        gs.push_back(g);
    }
    const nlohmann::json full = toJson(d);
    return {{"garmentKind", d.garmentKind}, {"documentId", d.documentId}, {"name", d.name}, {"revision", d.revision}, {"garments", gs},
            {"fabrics", full["fabrics"]}, {"scene", full["scene"]}, {"issues", issuesToJson(patternIssues(d))}};
}

// The garment library: every registered style with its parameters, fit pose, default ESTIMATED material and
// conversion capability, plus the pattern style and its templates.
inline nlohmann::json garmentLibrary() {
    nlohmann::json styles = nlohmann::json::array();
    for (const std::string& k : supportedGarmentKinds()) {
        if (k == "outfit") continue;
        const GarmentDocument g = createDefault(k);
        nlohmann::json params = nlohmann::json::array();
        for (const auto& p : listParameters(g)) {
            if (p.name == "meshSpacingM" || p.name == "collisionOffsetM" || p.name == "surfaceContact" || p.name == "selfCollision" || p.name == "pressedSeams" || p.name == "contactFriction" || p.name == "joinedSeams" || p.name == "movingFit" || p.name == "crossingGuard" || p.name == "threadStretch") continue;
            params.push_back({{"name", p.name}, {"label", p.label}, {"kind", p.kind}, {"unit", p.unit}, {"min", p.minVal}, {"max", p.maxVal}, {"default", p.currentValue}});
        }
        const conv::Capability cap = conv::capability(k);
        nlohmann::json s = {{"style", k}, {"name", g.name}, {"control", k == "pattern" ? "editable_pattern" : "parametric_generator"},
                            {"fitPose", k == "pattern" ? "bind (changeable: set_fit_pose)" : fitPoseForKind(k)}, {"parameters", params}};
        if (k == "pattern") s["templates"] = {"blank", "aline_skirt"};
        else {
            s["defaultPhysicalPreset"] = g.material.presetId;
            s["conversion"] = {{"convertible", cap.convertible}, {"code", cap.code}, {"reason", cap.reason}};
        }
        styles.push_back(s);
    }
    return {{"styles", styles}, {"materialsNote", "all physical presets are ESTIMATED (not laboratory calibrated)"}};
}

// An outfit document, optionally with garments ({"style": ..., ...} as add_garment arguments) added atomically.
inline CommandResult createOutfitDocument(const std::string& name, const nlohmann::json& garments, GarmentDocument& out, const DesignContext* ctx,
                                          const std::string& actor = "user", const std::string& source = "desktop") {
    CommandResult r;
    GarmentDocument d = createDefault("outfit", name, actor, source);
    if (!garments.is_null()) {
        if (!garments.is_array()) { r.errorCode = "INVALID_TYPE"; r.errorMessage = "'garments' must be an array"; return r; }
        for (const auto& g : garments) {
            nlohmann::json cmd = g;
            if (!cmd.is_object()) { r.errorCode = "INVALID_TYPE"; r.errorMessage = "each garment must be an object"; return r; }
            cmd["op"] = "add_garment";
            const CommandResult a = applyDesignCommand(d, cmd, false, actor, source, ctx);
            if (!a.ok) return a;
        }
        // Creation is one revision.
        const RevisionEntry first = d.revisionHistory.front();
        d.revisionHistory = {first};
        d.revisionHistory.back().summary = "Created outfit document with " + std::to_string(d.instances.size()) + " garment(s)";
        d.revision = 1;
    }
    const ValidationResult v = validate(d);
    if (!v.valid) { r.errorCode = v.errorCode; r.errorMessage = v.errorMessage; return r; }
    out = std::move(d);
    r.ok = true;
    r.revisionAfter = 1;
    r.summary = "Created outfit '" + out.name + "' with " + std::to_string(out.instances.size()) + " garment(s)";
    return r;
}

// A pattern document from a template, sized from the body (only "aline_skirt" today) or empty ("blank").
inline ValidationResult createPatternDocument(const std::string& templateName, const BodyLandmarks& L, GarmentDocument& out,
                                              const std::string& name = "", const std::string& actor = "user", const std::string& source = "desktop") {
    if (templateName != "aline_skirt" && templateName != "blank")
        return ValidationResult::fail("UNKNOWN_TEMPLATE", "template", "template must be 'aline_skirt' or 'blank'");
    GarmentDocument d = createDefault("pattern", name.empty() ? (templateName == "blank" ? "Custom Pattern" : "A-line Skirt") : name, actor, source);
    if (templateName == "aline_skirt") {
        d.pattern = pat::templateAlineSkirt(L);
        d.revisionHistory.back().summary = "Created pattern document from template aline_skirt (2 pieces, 2 seams, waist band)";
    }
    const ValidationResult v = validate(d);
    if (!v.valid) return v;
    out = std::move(d);
    return ValidationResult::ok();
}

} // namespace clo3d::doc
