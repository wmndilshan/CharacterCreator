#pragma once
// Data-driven draped textiles (docs/engineering/TEXTILE_DRAPING_ARCHITECTURE.md).
//
// A DrapedTextileDefinition describes an unstitched rectangular textile and how it is laid on the body before
// simulation:
//   fabric        length x width (warp u, weft v), grid spacing: one continuous SareeFabricPanel (UVs in metres);
//   path          key points anchored to body joints (joint + offset in the fitting pose); the textile's centre line
//                 follows a DrapePath through them (snapped to `clearance` above the body), u running along it;
//   folds         lengthwise concertina folds (m layers, foldAcross) and how far they open toward the free ends
//                 (`openStart` / `openEnd`, fractions of the length that hang open at each end);
//   attachments   regions (u range x v range) attached to a garment layer (blouse) or to the body: shoulder pins;
//                 everything else is free cloth;
//   material      fabric preset; decoration uses the same UV-anchored SareeDesign pattern engine as the saree.
// DrapedTextileInitializer turns a definition into placed cloth plus attachment vertex sets. The saree is the most
// complex client of the same primitives (SareeDrape.h: wraps, pleats, fold-up, pallu path); dupatta and shawl below
// are definitions only.
#include "DrapePrimitives.h"
#include "FabricPresets.h"
#include "../garment/SareeFabric.h"
#include <string>
#include <vector>

namespace clo3d {

enum class TextileKind { None = 0, Dupatta = 1, Shawl = 2 };
inline const char* textileKindName(TextileKind k) {
    switch (k) { case TextileKind::Dupatta: return "Dupatta (over both shoulders)"; case TextileKind::Shawl: return "Shawl (around the back and arms)"; default: return "None"; }
}

struct DrapeKey { int joint = kNeck; Vec3 offset{0.0f}; };   // key point = pose joint + offset (metres, world axes)

struct TextileAttachmentRegion {
    std::string name;
    float u0 = 0.0f, u1 = 0.0f, v0 = 0.0f, v1 = 1e9f;   // pattern-space region (metres)
    enum class Target { Blouse = 0, Body = 1 } target = Target::Blouse;
};

struct DrapedTextileDefinition {
    std::string name = "Draped textile";
    TextileKind kind = TextileKind::None;
    SareeDefinition fabric{2.25f, 0.90f, 0.0f, 0.05f};   // length, width, (decorative end region), grid spacing
    std::vector<DrapeKey> path;
    float clearance = 0.035f;     // path distance from the skin (over the blouse)
    int folds = 3;                // lengthwise folds at the path
    float foldSpacing = 0.009f;   // stacked fold layer spacing (>= 2 x self-collision particle radius)
    float openStart = 0.25f, openEnd = 0.25f;   // fraction of the length hanging open at each end
    std::vector<TextileAttachmentRegion> attachments;
    FabricPresetId preset = FabricPresetId::SyntheticSaree;

    // Dupatta: 2.25 x 0.9 m (estimated typical size), folded in four lengthwise, centred behind the neck, over both
    // shoulders, both ends hanging in front; pinned at both shoulders.
    static DrapedTextileDefinition dupatta() {
        DrapedTextileDefinition d;
        d.name = "Dupatta";
        d.kind = TextileKind::Dupatta;
        d.fabric = {2.25f, 0.90f, 0.0f, 0.05f};
        d.folds = 4;
        d.path = {{kLeftHip, {0.02f, 0.05f, 0.16f}}, {kLeftCollar, {0.02f, -0.12f, 0.15f}}, {kLeftCollar, {0.03f, 0.07f, 0.0f}},
                  {kNeck, {0.0f, 0.0f, -0.10f}}, {kRightCollar, {-0.03f, 0.07f, 0.0f}}, {kRightCollar, {-0.02f, -0.12f, 0.15f}},
                  {kRightHip, {-0.02f, 0.05f, 0.16f}}};
        // Folded to the ends (a 22 cm band): opened ends (full 0.9 m) hung into the arms' path as they come down from
        // the fitting A-pose (measured: Idle stretch p95 37%).
        d.openStart = d.openEnd = 0.0f;
        // Shoulder pins on the body (framed attachments): pinned to the nearest blouse triangles they followed the
        // sleeve cap as the arm moved (measured: Walk stretch p95 78%, 84 m/s), as the saree pallu pin did.
        // Only the innermost fold layer (top quarter of the width) is pinned: pinning all four stacked layers to the
        // skin pulled them apart as the shoulder deformed (Walk stretch p95 29%).
        const float inner = d.fabric.width * 0.75f - 0.001f;
        d.attachments = {{"Left shoulder pin", 0.0f, 0.0f, inner, 1e9f, TextileAttachmentRegion::Target::Body},
                         {"Right shoulder pin", 0.0f, 0.0f, inner, 1e9f, TextileAttachmentRegion::Target::Body}};
        d.preset = FabricPresetId::SyntheticSaree;
        return d;
    }
    // Shawl / wrap: 2.0 x 0.7 m (estimated), around the upper back and over both upper arms, ends in front, held at
    // the centre of the upper back (one framed pin on its innermost layer; unpinned it slid off the shoulders:
    // measured 0.38 m in Idle, 2 m in Walk).
    static DrapedTextileDefinition shawl() {
        DrapedTextileDefinition d;
        d.name = "Shawl";
        d.kind = TextileKind::Shawl;
        d.fabric = {2.0f, 0.70f, 0.0f, 0.05f};
        d.folds = 2;
        d.path = {{kLeftHip, {0.10f, 0.08f, 0.14f}}, {kLeftShoulder, {0.04f, -0.10f, 0.10f}}, {kLeftShoulder, {0.02f, 0.06f, -0.02f}},
                  {kSpine3, {0.0f, 0.06f, -0.16f}}, {kRightShoulder, {-0.02f, 0.06f, -0.02f}}, {kRightShoulder, {-0.04f, -0.10f, 0.10f}},
                  {kRightHip, {-0.10f, 0.08f, 0.14f}}};
        d.openStart = d.openEnd = 0.35f;
        d.attachments = {{"Back pin", 0.5f * d.fabric.length - 0.05f, 0.5f * d.fabric.length + 0.05f, d.fabric.width * 0.5f - 0.001f, 1e9f,
                          TextileAttachmentRegion::Target::Body}};
        d.preset = FabricPresetId::CottonSaree;
        return d;
    }
    static DrapedTextileDefinition of(TextileKind k) { return k == TextileKind::Shawl ? shawl() : dupatta(); }
};

struct DrapedTextileResult {
    SareeFabricPanel panel;
    std::vector<Vec3> placed, marchDirection;
    std::vector<std::vector<uint32_t>> attachmentVertices;   // per definition attachment region
    float pathLength = 0.0f;
    std::string error;
    bool ok() const { return error.empty(); }
};

class DrapedTextileInitializer {
public:
    static DrapedTextileResult initialize(const DrapedTextileDefinition& def, const std::array<Vec3, kSmplJointCount>& J,
                                          const DeformableBodyCollider& collider) {
        DrapedTextileResult r;
        if (def.path.size() < 2) { r.error = "draped textile needs at least two path keys"; return r; }
        std::vector<Vec3> keys;
        for (const DrapeKey& k : def.path) keys.push_back(J[k.joint] + k.offset);
        const size_t apex = keys.size() / 2;
        drape::DrapePath path = drape::DrapePath::through(keys, collider, def.clearance, apex, 0, Vec3(1.0f, 0.0f, 0.0f));
        r.pathLength = path.len.back();
        const float L = def.fabric.length, W = def.fabric.width;
        // The textile is centred on the path's apex; whatever is longer than the path continues straight down beyond
        // either end (DrapePath::at), whatever is shorter leaves the path ends empty.
        const float apexS = path.len[std::min(path.len.size() - 1, static_cast<size_t>(apex * 24))];
        const float s0 = apexS - 0.5f * L;
        const int m = std::max(1, def.folds);
        std::vector<float> foldV;
        for (int k = 1; k < m; ++k) foldV.push_back(W * k / m);
        r.panel = SareeFabricPanel::build(def.fabric, {}, foldV);
        const SareeFabricPanel& p = r.panel;
        r.placed.resize(p.flat.vertices.size());
        r.marchDirection.resize(p.flat.vertices.size());
        for (size_t ci = 0; ci < p.columns(); ++ci) {
            const float u = p.us[ci];
            // Open toward both ends: 0 folded (at the path middle), 1 fully open.
            const float a = u / L;
            const float open = std::max(drape::smoothstep01((def.openStart - a) / std::max(1e-3f, def.openStart)),
                                        drape::smoothstep01((a - (1.0f - def.openEnd)) / std::max(1e-3f, def.openEnd)));
            const float s = s0 + u;
            for (size_t rj = 0; rj < p.rows(); ++rj) {
                const uint32_t vi = p.index(ci, rj);
                Vec3 x;
                if (s < 0.0f) {   // before the path start: continue straight down from the first sample
                    Vec3 N, T;
                    path.at(0.0f, N, T);
                    const Vec3 c0 = path.p.front() + Vec3(0.0f, s, 0.0f);
                    float down; int f;
                    drape::foldAcross(p.vs[rj], W, m, down, f);
                    const float bw = W / static_cast<float>(m);
                    const float across = (down - 0.5f * bw) * (1.0f - open) + ((W - p.vs[rj]) - 0.5f * W) * open;
                    x = c0 + path.acrossAt(0.0f) * across + N * (static_cast<float>(f) * def.foldSpacing * (1.0f - open));
                } else {
                    x = path.foldedBand(s, p.vs[rj], W, m, def.foldSpacing, open);
                }
                r.placed[vi] = x;
                const BodyContact c = collider.closest(x);
                r.marchDirection[vi] = c.found ? c.normal : Vec3(0, 0, 1);
            }
        }
        // Attachment regions: the shoulder pins of the dupatta sit at the path keys just past each collar key (the
        // shoulder tops, path keys 2 and n-3); explicit u ranges are used when given.
        r.attachmentVertices.resize(def.attachments.size());
        for (size_t a = 0; a < def.attachments.size(); ++a) {
            const TextileAttachmentRegion& reg = def.attachments[a];
            float u0 = reg.u0, u1 = reg.u1;
            if (u1 <= u0) {   // automatic: around the shoulder key (2 for the first pin, n-3 for the second)
                const size_t key = a == 0 ? 2 : keys.size() - 3;
                const float sk = path.len[std::min(path.len.size() - 1, key * 24)];
                u0 = sk - s0 - 0.05f;
                u1 = sk - s0 + 0.05f;
            }
            for (size_t ci = 0; ci < p.columns(); ++ci) {
                if (p.us[ci] < u0 || p.us[ci] > u1) continue;
                for (size_t rj = 0; rj < p.rows(); ++rj)
                    if (p.vs[rj] >= reg.v0 && p.vs[rj] <= reg.v1) r.attachmentVertices[a].push_back(p.index(ci, rj));
            }
        }
        return r;
    }
};

} // namespace clo3d
