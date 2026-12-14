#pragma once
// Trousers sized from SMPL body measurements: full-length regular-fit jeans and denim shorts, both built on the
// five-panel TrouserPatternGenerator block (JEANS_PATTERN_AND_FITTING.md, DENIM_SHORTS_PATTERN_AND_FITTING.md).
//
// Width profiles come from BodyLandmarks' mesh-plane girth profiles (convex-hull perimeter of exact sections):
//   upper (waist to crotch): trunk girth G(y) x (1 + ease(y)), ease blending from waistEase at the waist to hipEase
//   at the hip; below the fullest hip the width is held (trousers hang straight from the seat). Split per side into
//   front frontShare x G'/2 and back (1 - frontShare) x G'/2.
//   leg (crotch to hem): leg girth C(y) x (1 + thighEase); below the knee the style's own rule (jeans: straight from
//   the knee to the opening; shorts: a flared opening). Front leg width C'/2 - k/2, back C'/2 + k/2 (k = backLegOffset),
//   which gives front and back inseams identical shapes and therefore identical lengths.
// The garment is fitted in the bind pose with an elastic waistband (band edge "Waistband Top"), like the skirt.
//
// These are a simplified block from body measurements, not a professionally graded or validated pattern.
#include "AvatarGarments.h"
#include <array>
#include "../pattern/TrouserPatternGenerator.h"
#include "FabricPresets.h"

namespace clo3d {

struct TrouserStyle {
    std::string name = "Jeans";
    float waistDrop = 0.02f;        // pattern waist this far below the measured waistband level (mid/regular rise)
    float hemY = 0.11f;             // hem height above the floor (jeans) ...
    float inseam = 0.0f;            // ... or, when > 0, inseam length below the crotch point (shorts)
    float riseBelowCrotch = 0.045f;  // crotch point below the body's crotch
    // Wearing ease (on top of the collision allowance). Regular-fit jeans on this body: a 0.52 m knee and a 0.46 m
    // opening in simulation terms = 0.47 m / 0.41 m of real cloth once the 5 cm allowance is removed (typical regular
    // straight-leg jeans for a 0.36 m knee). Chosen by measurement (JEANS_PATTERN_AND_FITTING.md): with a 0.47 m knee,
    // Jump/Squat exceeded the 20% stretch limit at the bent knee.
    float waistEase = 0.04f, hipEase = 0.06f, thighEase = 0.16f;
    float kneeMinGirth = 0.52f;     // regular fit: knee girth at least this (includes the collision allowance)
    float openingGirth = 0.46f;     // hem opening (jeans: straight leg, shorts: overridden by openingEase)
    float openingEase = 0.0f;       // shorts: opening = leg girth at hem x (1 + openingEase)
    float calfEase = 0.10f;         // minimum ease anywhere below the knee
    float frontShare = 0.47f;
    // Back leg width minus front leg width (circumference split), constant down the leg so that front and back
    // inseams have identical shapes (and lengths). A back share larger than the front gives the back crotch extension
    // (about 1.6x the front) that the seat needs; the centre-back raise adds back rise.
    float backLegOffset = 0.08f;
    float centreBackRaise = 0.04f;
    float clearance = 0.02f;        // initial placement gap outside the body (> 2 cloth thicknesses: no setup march)
    // Collision allowance: the cloth rests ClothSimSettings::thickness (8 mm) off the skin, which adds 2 pi x 8 mm =
    // 5.0 cm to every girth it wraps. Pattern girth = body girth x (1 + ease) + allowance, so the ease is wearing ease.
    float collisionOffset = 0.008f;
    float waistbandHeight = 0.04f;
    FabricPresetId fabric = FabricPresetId::Denim;   // jeans and shorts: denim
    bool jeansDetails = true;       // render-only denim details (pockets, rivets, fly, belt loops); false: seams, hem, waistband only

    static TrouserStyle jeans() { return TrouserStyle{}; }
    // Boxer shorts (GARMENT_LIBRARY_UNDERWEAR.md): the same five-panel block with a short leg, loose ease and a 3.5 cm
    // elastic waistband, in lightweight woven cotton (the WovenBlouse preset, estimated; classic boxer shorts are woven
    // poplin). Measured: in cotton jersey (1500 N/m) stretch p95 exceeded 20% in Jump (21.1%) and Dance mandiya (23.7%).
    // A simplified block, not a graded underwear pattern: no
    // fly opening, no gusset, no separate yoke.
    static TrouserStyle boxerShorts() {
        TrouserStyle s;
        s.name = "Boxer shorts";
        s.waistDrop = 0.03f;
        s.inseam = 0.09f;
        // Measured: more seat ease and crotch room (hipEase 0.18, riseBelowCrotch 0.06) made Dance mandiya worse
        // (22.8% -> 27.7% stretch p95: the extra cloth bunches in the deep plie), so the shorts' values are kept.
        s.hipEase = 0.12f;
        s.thighEase = 0.30f;
        s.openingEase = 0.34f;
        s.waistbandHeight = 0.035f;
        s.fabric = FabricPresetId::WovenBlouse;
        s.jeansDetails = false;
        return s;
    }
    static TrouserStyle shorts() {
        TrouserStyle s;
        s.name = "Denim shorts";
        s.inseam = 0.15f;
        s.hipEase = 0.08f;
        s.thighEase = 0.20f;
        s.openingEase = 0.24f;
        return s;
    }
};

class TrouserGarments {
public:
    // Builds the block (widths from the body), the sewn garment and the fit settings.
    // Panel arrangements (2D -> 3D placement in the trouser fitting pose) of the block's five panels, in the order of
    // TrouserPatternGenerator::generate: front-left, front-right, back-left, back-right, waistband. Shared with garments that
    // build on the trouser block with their own panel outlines (BoxerBriefsGarments): a leg mapping accepts any point of its
    // panel's pattern frame. Extracted unchanged from build() (2026-11-11; trouser fingerprints identical before and after).
    static std::array<PanelArrangement, 5> arrangements(const BodyLandmarks& L, const TrouserStyle& st, const TrouserBlock& b) {
        const float waistY = L.waistBandY - st.waistDrop;
        const GirthProfile& T = L.trunk;
        const GirthProfile& G = L.leftLeg;
        const float pi = 3.14159265f;
        const float clr = st.clearance;
        const float blendTop = b.riseDepth - 0.06f;
        const float crotchY = L.crotchY;

        // Trunk sections are closer to rounded rectangles than to the ellipse inscribed in their bounding box (which
        // cuts the seat and waist corners by a few millimetres), so the trunk and waistband use a superellipse of
        // exponent kSuper through the bounding-box extremes plus clearance.
        constexpr float kSuper = 2.5f;
        // Point at arc-length fraction f of the quarter superellipse from the side (f = 0: (a, 0)) to the front/back
        // (f = 1: (0, c)). Arc-length parameterisation keeps the placement close to isometric around the girth.
        auto superQuarter = [=](float a, float c, float f) {
            constexpr int n = 48;
            std::array<Vec2, n + 1> q;
            std::array<float, n + 1> len{};
            for (int k = 0; k <= n; ++k) {
                const float psi = 0.5f * pi * static_cast<float>(k) / n;
                q[k] = Vec2(a * std::pow(std::max(0.0f, std::cos(psi)), 2.0f / kSuper), c * std::pow(std::max(0.0f, std::sin(psi)), 2.0f / kSuper));
                if (k > 0) len[k] = len[k - 1] + glm::length(q[k] - q[k - 1]);
            }
            const float target = std::clamp(f, 0.0f, 1.0f) * len[n];
            int k = 1;
            while (k < n && len[k] < target) ++k;
            const float t = (target - len[k - 1]) / std::max(1e-9f, len[k] - len[k - 1]);
            return q[k - 1] + (q[k] - q[k - 1]) * t;
        };
        auto trunkPoint = [=, &T](float y, float u, float side, float front) {
            const float yy = std::clamp(y, crotchY + 0.01f, T.topY);
            const float a = T.sample(T.halfX, yy) + clr, c = T.sample(T.halfZ, yy) + clr, cz = T.sample(T.cz, yy);
            const Vec2 e = superQuarter(a, c, u);
            return Vec3(side * e.x, y, cz + front * e.y);
        };
        // Leg: ellipse around the measured leg centre whose perimeter is the pattern leg girth, at least as wide as the
        // measured half-extent plus clearance. Near the crotch this crosses the bind-pose midline (the thighs touch);
        // the fitting-pose rotation below moves it back and the posed point is kept on its own side of the midline.
        auto legPoint = [=, &G](float y, float d, float u, float side, float front) {
            const float yy = std::clamp(y, G.bottomY(), G.topY);
            const float girth = b.legWidth(true, d) + b.legWidth(false, d);   // front + back = full leg girth
            const float r = girth / (2.0f * pi);
            const float cx = G.sample(G.cx, yy), cz = G.sample(G.cz, yy);
            const float hx = G.sample(G.halfX, yy) + clr, hz = G.sample(G.halfZ, yy) + clr;
            const float rx = std::max(hx, std::min(r, 2.0f * r - hz));
            const float rz = std::max(hz, 2.0f * r - rx);                  // ellipse perimeter ~ pi (rx + rz)
            // Front panel covers the arc fraction wf / C from the outseam forward, the back wb / C backward; they meet at
            // the inseam slightly in front of the inner side (wf < wb).
            const float share = (front > 0.0f ? b.legWidth(true, d) : b.legWidth(false, d)) / girth;
            const float phi = front * u * 2.0f * pi * share;
            return Vec3(side * (cx + rx * std::cos(phi)), y, cz + rz * std::sin(phi));
        };

        // Fitting pose (MotionController::kTrouserFitClip): each thigh rotated about its hip joint by the abduction
        // angle. Placement rotates leg-region points the same way, with a weight that blends from 0 at the hip joint
        // height to 1 four centimetres below the crotch (as linear blend skinning moves the upper thigh).
        const float abduction = ProceduralClipLibrary::kTrouserFitAbduction;
        const Vec3 hip = L.leftHip;
        const float wTop = hip.y, wBottom = crotchY - 0.04f;
        auto poseWeight = [=](float y) {
            float t = std::clamp((wTop - y) / (wTop - wBottom), 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        };
        auto toFitPose = [=](const Vec3& p, float side, float sign) {
            const float a = sign * side * abduction * poseWeight(p.y);
            const float dx = p.x - side * hip.x, dy = p.y - hip.y;
            return Vec3(side * hip.x + std::cos(a) * dx - std::sin(a) * dy, hip.y + std::sin(a) * dx + std::cos(a) * dy, p.z);
        };

        auto legPanel = [&](float side, bool frontPanel) {
            PanelArrangement a;
            const float front = frontPanel ? 1.0f : -1.0f;
            auto bindPlace = [=](const Vec2& q) {
                const float d = -q.y;   // negative in the raised centre-back region above the side-seam waist
                const float w = std::max(1e-4f, TrouserPatternGenerator::innerWidth(b, frontPanel, d));
                const float u = std::clamp(std::abs(q.x) / w, 0.0f, 1.0f);
                const float y = waistY - d;
                if (d <= blendTop) return trunkPoint(y, u, side, front);
                if (d >= b.riseDepth) return legPoint(y, d, u, side, front);
                float t = (d - blendTop) / (b.riseDepth - blendTop);
                t = t * t * (3.0f - 2.0f * t);
                // Wrap from the front (back) of the trunk under the crotch along an arc bulging outward and down rather
                // than the straight chord, which would cut through the convex pubic (seat) surface.
                const Vec3 bulge = glm::normalize(Vec3(0.0f, -0.5f, front)) * (0.035f * std::sin(pi * t) * u * u);
                return trunkPoint(y, u, side, front) * (1.0f - t) + legPoint(y, b.riseDepth, u, side, front) * t + bulge;
            };
            a.mapping = [=](const Vec2& q) {
                Vec3 p = toFitPose(bindPlace(q), side, 1.0f);
                if (side * p.x < 0.004f) p.x = side * 0.004f;   // own side of the midline (crotch region)
                return p;
            };
            a.outwardHint = [=, &T, &G](const Vec3& placed) {
                const Vec3 x = toFitPose(placed, side, -1.0f);   // approximately back to the bind pose
                if (x.y > crotchY + 0.03f) return Vec3(x.x, 0.0f, x.z - T.sample(T.cz, x.y));
                const float yy = std::clamp(x.y, G.bottomY(), G.topY);
                return Vec3(x.x - side * G.sample(G.cx, yy), 0.0f, x.z - G.sample(G.cz, yy));
            };
            return a;
        };

        PanelArrangement band;
        {
            const float fl = b.waistEdgeLength(true), bl = b.waistEdgeLength(false), raise = b.centreBackRaise;
            band.mapping = [=, &T](const Vec2& q) {
                // Lower edge x: 0 = centre front, fl = left side, fl+bl = centre back, fl+2bl = right side, 2(fl+bl) = CF.
                float f, sx, sz;
                if (q.x <= fl) { f = 1.0f - q.x / fl; sx = 1.0f; sz = 1.0f; }
                else if (q.x <= fl + bl) { f = (q.x - fl) / bl; sx = 1.0f; sz = -1.0f; }
                else if (q.x <= fl + 2.0f * bl) { f = 1.0f - (q.x - fl - bl) / bl; sx = -1.0f; sz = -1.0f; }
                else { f = (q.x - fl - 2.0f * bl) / fl; sx = -1.0f; sz = 1.0f; }
                const float y = waistY + q.y + (sz < 0.0f ? raise * f : 0.0f);   // back waist rises toward CB
                const float a = T.sample(T.halfX, waistY) + clr, c = T.sample(T.halfZ, waistY) + clr, cz = T.sample(T.cz, waistY);
                const Vec2 e = superQuarter(a, c, f);
                return Vec3(sx * e.x, y, cz + sz * e.y);
            };
            band.outwardHint = [=, &T](const Vec3& x) { return Vec3(x.x, 0.0f, x.z - T.sample(T.cz, waistY)); };
        }
        // Panel order matches TrouserPatternGenerator::generate: FL, FR, BL, BR, waistband.
        return {legPanel(1.0f, true), legPanel(-1.0f, true), legPanel(1.0f, false), legPanel(-1.0f, false), band};
    }

    static AvatarGarment build(const BodyLandmarks& L, const TrouserStyle& st, float spacing = 0.025f) {
        AvatarGarment g;
        const TrouserBlock b = block(L, st);
        g.pattern = TrouserPatternGenerator::generate(b);
        const float crotchY = L.crotchY;
        const std::array<PanelArrangement, 5> arr = arrangements(L, st, b);
        g.sewn = SewnGarmentBuilder::build(g.pattern, {arr[0], arr[1], arr[2], arr[3], arr[4]}, spacing);
        // Initial-penetration direction under the crotch. GarmentSimulation marches placed vertices that start within
        // two cloth thicknesses of the body along placedMesh.normals until clear. Under the crotch (|x| < 2 cm, below
        // the body's crotch) the gap between the thighs is narrower than that even in the fitting pose, and the
        // garment normal there points across the midline, so the march would carry those vertices through the other
        // thigh. Marching them straight down instead keeps them between the legs; the fit then pulls them back up.
        for (size_t i = 0; i < g.sewn.placedMesh.vertices.size() && i < g.sewn.placedMesh.normals.size(); ++i) {
            const Vec3& p = g.sewn.placedMesh.vertices[i];
            if (g.sewn.vertexPanel[i] < 4 && std::abs(p.x) < 0.02f && p.y < crotchY) g.sewn.placedMesh.normals[i] = Vec3(0.0f, -1.0f, 0.0f);
        }
        if (st.jeansDetails) addDetails(g, b);
        else addPlainDetails(g);
        FabricPresets::apply(FabricPresets::get(st.fabric), g.sim);
        // One post-collision seam pass, as both tees: closes the inseam where the thighs pinch it (measured: Walk inseam
        // gap 20.8 -> 0.0 mm, Spin 25.4 -> 0.0 mm).
        g.sim.postCollisionSeamPasses = 1;
        g.fit.bandEdges = {"Waistband Top"};
        g.fit.bindBandAtStart = true;
        g.fitPoseClip = MotionController::kTrouserFitClip;
        return g;
    }

    // Render-only jeans/shorts details in pattern space (left panels; right panels mirrored): seam lines, hem,
    // inseam (flat-felled look, back panels), seat seam and waistband topstitching, J-stitched fly, scoop front
    // pockets with rivets, back patch pockets, seven belt loops and the waistband button. None of it is simulated.
    static void addDetails(AvatarGarment& g, const TrouserBlock& b) {
        GarmentDetails& D = g.details;
        const SewnGarment& s = g.sewn;
        D.addSeamLines(s, g.pattern);
        for (float off : {0.010f, 0.016f}) D.addEdgeOffset(s, "Hem", off);
        auto backs = [](size_t p) { return p == 2 || p == 3; };
        auto all = [](size_t) { return true; };
        for (float off : {0.006f, 0.012f}) D.addEdgeOffset(s, "Inseam", off, backs, 0.02f);
        for (float off : {0.006f, 0.012f}) D.addEdgeOffset(s, "Centre Back", off, backs, 0.005f);
        for (const char* e : {"Waistband Top", "Band Front Left", "Band Back Left", "Band Back Right", "Band Front Right"})
            D.addEdgeOffset(s, e, 0.004f, all, 0.004f);
        const float wf0 = b.upperWidth(true, 0.0f);
        for (int side = 0; side < 2; ++side) {
            const float m = side == 0 ? 1.0f : -1.0f;   // pattern x mirror for the right panels
            const size_t front = side == 0 ? 0 : 1, back = side == 0 ? 2 : 3;
            auto P = [&](float x, float y) { return Vec2(m * x, y); };      // front panels: left non-mirrored
            auto PB = [&](float x, float y) { return Vec2(-m * x, y); };    // back panels: left is the mirrored one
            // Front scoop pocket opening (quadratic from the waist to the side seam), double stitched, two rivets.
            const float px = std::min(0.11f, 0.45f * wf0), py = 0.075f;
            for (float off : {0.0f, 0.006f}) {
                std::vector<Vec2> c;
                for (int k = 0; k <= 16; ++k) {
                    const float t = static_cast<float>(k) / 16.0f;
                    const Vec2 a(-px + off, -0.004f), ctl(-px + off, -py + off), z(-0.004f, -py + off);
                    const Vec2 q = a * ((1 - t) * (1 - t)) + ctl * (2.0f * t * (1 - t)) + z * (t * t);
                    c.push_back(P(q.x, q.y));
                }
                D.addStroke(s, front, c);
            }
            D.addDisc(s, front, P(-px + 0.004f, -0.008f), 0.0035f, 0.0015f);
            D.addDisc(s, front, P(-0.008f, -py + 0.002f), 0.0035f, 0.0015f);
            // Back patch pocket (pentagon): outline as a seam line, then a double topstitch inside it.
            const float cx = -0.5f * b.upperWidth(false, 0.12f) - 0.01f, top = -0.07f, hw = 0.07f, depth = 0.145f;
            for (float inset : {0.0f, 0.004f, 0.010f}) {
                const std::vector<Vec2> poly = {PB(cx - hw + inset, top - inset), PB(cx + hw - inset, top - inset),
                                                PB(cx + hw - inset, top - depth + 0.025f), PB(cx, top - depth + inset),
                                                PB(cx - hw + inset, top - depth + 0.025f), PB(cx - hw + inset, top - inset)};
                const bool outline = inset == 0.0f;
                D.addStroke(s, back, GarmentDetails::resample(poly, 0.004f), outline ? 1 : 0, outline ? 0.0010f : 0.0012f, 0.003f,
                            outline ? 0.0f : 0.0015f);
            }
        }
        // J-stitched fly on the front-left panel, 3.5 cm from centre front, ending above the crotch curve.
        {
            const float flyEnd = std::min(0.17f, b.riseDepth - b.crotchCurveHeightFront);
            std::vector<Vec2> c;
            for (float d = 0.004f; d <= flyEnd - 0.03f; d += 0.01f) c.push_back(Vec2(-TrouserPatternGenerator::innerWidth(b, true, d) + 0.035f, -d));
            for (int k = 1; k <= 8; ++k) {
                const float a = 1.5707963f * static_cast<float>(k) / 8.0f;
                const float d = flyEnd - 0.03f + 0.03f * std::sin(a);
                c.push_back(Vec2(-TrouserPatternGenerator::innerWidth(b, true, d) + 0.004f + 0.031f * std::cos(a), -d));
            }
            D.addStroke(s, 0, c);
        }
        // Belt loops and button on the waistband (band x: 0 = CF, fl = left side, fl+bl = CB, ...).
        const float fl = b.waistEdgeLength(true), bl = b.waistEdgeLength(false), hb = b.waistbandHeight;
        for (float x : {0.07f, fl - 0.03f, fl + 0.55f * bl, fl + bl, fl + 1.45f * bl, fl + 2.0f * bl + 0.03f, 2.0f * (fl + bl) - 0.07f})
            D.addStrip(s, 4, Vec2(x, 0.003f), Vec2(x, hb - 0.003f), 0.011f, 0.0025f);
        D.addDisc(s, 4, Vec2(0.016f, 0.5f * hb), 0.0085f, 0.003f);
    }

    // Render-only details of an unstructured garment (boxer shorts): seam lines, a twin-needle hem and the waistband's
    // two elastic-casing stitch rows. None of it is simulated.
    static void addPlainDetails(AvatarGarment& g) {
        GarmentDetails& D = g.details;
        const SewnGarment& s = g.sewn;
        D.addSeamLines(s, g.pattern);
        for (float off : {0.008f, 0.014f}) D.addEdgeOffset(s, "Hem", off);
        auto all = [](size_t) { return true; };
        for (const char* e : {"Waistband Top", "Band Front Left", "Band Back Left", "Band Back Right", "Band Front Right"})
            D.addEdgeOffset(s, e, 0.005f, all, 0.004f);
    }

    // Body friction reference: per-garment opt-in (GARMENT_BODY_FRICTION_ROLLOUT.md), jeans and shorts decided separately.
    static AvatarGarment jeans(const BodyLandmarks& L, float spacing = 0.025f) { AvatarGarment g = build(L, TrouserStyle::jeans(), spacing); g.sim.bodyFrictionSubstepReference = false; return g; }   // off: Accurate Jump out of limits
    static AvatarGarment shorts(const BodyLandmarks& L, float spacing = 0.025f) { AvatarGarment g = build(L, TrouserStyle::shorts(), spacing); g.sim.bodyFrictionSubstepReference = false; return g; }   // off: Interactive Squat out of limits
    static AvatarGarment boxerShorts(const BodyLandmarks& L, float spacing = 0.025f) { AvatarGarment g = build(L, TrouserStyle::boxerShorts(), spacing); g.sim.bodyFrictionSubstepReference = false; return g; }   // off: not evaluated

    // The measured block. Exposed for tests and documentation.
    static TrouserBlock block(const BodyLandmarks& L, const TrouserStyle& st) {
        TrouserBlock b;
        b.name = st.name;
        b.waistbandHeight = st.waistbandHeight;
        b.centreBackRaise = st.centreBackRaise;
        const float waistY = L.waistBandY - st.waistDrop;
        b.riseDepth = waistY - L.crotchY + st.riseBelowCrotch;
        const float hemY = st.inseam > 0.0f ? L.crotchY - st.riseBelowCrotch - st.inseam : st.hemY;
        b.length = waistY - hemY;
        const float step = b.sampleStep;
        const float allowance = 2.0f * 3.14159265f * st.collisionOffset;
        auto wear = [=](float bodyGirth, float ease) { return bodyGirth * (1.0f + ease) + allowance; };

        // Upper: ease ramps from the waist to the hip over 10 cm; width held below the fullest girth.
        float held = 0.0f;
        for (float d = 0.0f; d <= b.riseDepth + 0.5f * step; d += step) {
            const float y = std::max(waistY - d, L.crotchY);
            const float ease = st.waistEase + (st.hipEase - st.waistEase) * std::clamp(d / 0.10f, 0.0f, 1.0f);
            const float gp = wear(L.trunk.girthAt(y), ease);
            held = d < 0.03f ? gp : std::max(held, gp);
            b.upperFront.push_back(st.frontShare * 0.5f * held);
            b.upperBack.push_back((1.0f - st.frontShare) * 0.5f * held);
        }

        // Leg.
        const GirthProfile& G = L.leftLeg;
        float kneeY = 0.47f, kneeG = 1e9f;
        for (float y = 0.56f; y >= 0.38f; y -= 0.005f)
            if (G.girthAt(y) < kneeG) { kneeG = G.girthAt(y); kneeY = y; }
        const float kneeC = std::max(st.kneeMinGirth, wear(kneeG, st.thighEase));
        const float opening = st.openingEase > 0.0f ? wear(G.girthAt(hemY), st.openingEase) : st.openingGirth;
        std::vector<float> C;
        for (float d = b.riseDepth; d <= b.length + 0.5f * step; d += step) {
            const float y = waistY - d;
            float c;
            if (st.inseam > 0.0f) {
                // Shorts: thigh ease, widening linearly to the flared opening at the hem.
                const float t = std::clamp((d - b.riseDepth) / std::max(1e-3f, b.length - b.riseDepth), 0.0f, 1.0f);
                c = std::max(wear(G.girthAt(y), st.thighEase), wear(G.girthAt(L.crotchY - 0.01f), st.thighEase) * (1.0f - t) + opening * t);
            } else if (y > kneeY) {
                // Thigh: tapers from the thigh to the knee width.
                c = std::max(wear(G.girthAt(y), st.thighEase), kneeC);
            } else {
                const float t = std::clamp((kneeY - y) / std::max(1e-3f, kneeY - hemY), 0.0f, 1.0f);
                c = std::max(kneeC + (opening - kneeC) * t, wear(G.girthAt(y), st.calfEase));
            }
            C.push_back(c);
        }
        // Thigh to knee never widens downward (regular fit; avoids a bulge where the section reaches the knee).
        if (st.inseam <= 0.0f)
            for (size_t i = 1; i < C.size(); ++i) {
                const float y = waistY - b.riseDepth - step * static_cast<float>(i);
                if (y > kneeY) C[i] = std::min(C[i], C[i - 1]);
            }
        for (float c : C) {
            b.legFront.push_back(0.5f * c - 0.5f * st.backLegOffset);
            b.legBack.push_back(0.5f * c + 0.5f * st.backLegOffset);
        }
        return b;
    }
};

} // namespace clo3d
