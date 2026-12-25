// Edit Facial: a map of the general FLAME face onto the current character.
//   * the panel shows the general face (FLAME's mean head, assets/heads/neutral_studio_head.obj) with 24 coloured, numbered areas
//   * the character in the viewport carries the same areas in the same colours. Heads built on the same mesh get them triangle
//     by triangle from the general face; a head with another mesh gets them from its own 68 landmarks
//   * hover, select or pull an area on either one: both show it, and the character moves (drawMuscleMap, drawFaceZonesViewport)
// The areas are polygons between the landmarks, tied to skin triangles, so that they follow shape and expression.
// The control board uses a live picture of the character's own face (faceView, paintFace).
// The motion itself is moveFaceMuscle (FaceMuscles.hpp) on the controls of FaceRig.hpp.

namespace facemap {

struct RingPoint { int lm; float dx, dy; };   // landmark + offset in eye distances: dx away from the middle, dy down
struct Ring { int zone; std::vector<RingPoint> pts; };
// written for the character's right side; the left side mirrors it, zones in the middle are closed by their mirror image
static const std::vector<Ring>& rings() {
    static const std::vector<Ring> r = {
        {0, {{21, .05f, -.02f}, {20, .0f, -.12f}, {20, .0f, -.42f}, {27, .0f, -.62f}}},
        {2, {{20, .02f, -.10f}, {19, .0f, -.08f}, {17, .08f, .02f}, {17, .06f, -.30f}, {19, .0f, -.40f}, {20, .02f, -.42f}}},
        {4, {{36, .07f, .0f}, {37, .02f, -.02f}, {38, .0f, -.02f}, {39, -.04f, -.01f}, {39, .02f, -.17f}, {38, .0f, -.20f}, {37, .02f, -.19f}, {36, .10f, -.12f}}},
        {6, {{41, .10f, .20f}, {40, .02f, .20f}, {31, .20f, -.18f}, {31, .32f, .02f}, {2, -.18f, .02f}, {1, -.12f, -.06f}}},
        {7, {{27, .13f, .06f}, {27, .14f, .24f}, {30, .20f, -.02f}, {31, .11f, .03f}, {33, .0f, .07f}}},
        {8, {{33, .0f, .09f}, {31, .07f, .10f}, {49, .10f, -.07f}, {49, .05f, .02f}, {61, .0f, -.015f}, {62, .0f, -.015f}}},
        {10, {{48, -.06f, .0f}, {49, .06f, -.02f}, {49, .16f, -.16f}, {48, .24f, -.08f}, {48, .24f, .08f}, {59, .16f, .10f}, {48, -.04f, .05f}}},
        {11, {{66, .0f, .02f}, {67, .0f, .02f}, {59, .06f, -.03f}, {59, .04f, .06f}, {58, .02f, .08f}, {57, .0f, .08f}}},
        {12, {{3, -.06f, .10f}, {4, -.05f, .02f}, {5, -.04f, -.03f}, {6, .0f, -.05f}, {6, .08f, -.20f}, {5, -.10f, -.24f}, {4, -.22f, -.16f}, {3, -.20f, .05f}}},
        {13, {{27, .13f, -.02f}, {21, -.02f, .05f}, {21, .04f, -.02f}, {27, .0f, -.20f}}},
        {15, {{36, .07f, .02f}, {41, .02f, .03f}, {40, .0f, .03f}, {39, -.04f, .02f}, {39, .02f, .12f}, {40, .0f, .17f}, {41, .03f, .17f}, {36, .10f, .10f}}},
        {17, {{31, .36f, .07f}, {48, .28f, -.06f}, {48, .28f, .16f}, {4, -.16f, -.20f}, {3, -.12f, -.02f}, {2, -.16f, .08f}}},
        {18, {{57, .0f, .13f}, {58, .10f, .14f}, {59, .10f, .16f}, {7, .06f, -.08f}, {8, .0f, -.05f}}},
        {20, {{31, .02f, .03f}, {31, .10f, .01f}, {31, .13f, -.07f}, {31, .09f, -.16f}, {31, .01f, -.13f}}},
        {23, {{8, .0f, .12f}, {6, .0f, .12f}, {5, .02f, .14f}, {5, .0f, .60f}, {8, .0f, .70f}}},
    };
    return r;
}
static const int kMirrorLm[68] = {16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 26, 25, 24, 23, 22, 21, 20, 19, 18, 17, 27, 28, 29, 30, 35, 34, 33, 32, 31,
                                  45, 44, 43, 42, 47, 46, 39, 38, 37, 36, 41, 40, 54, 53, 52, 51, 50, 49, 48, 59, 58, 57, 56, 55, 64, 63, 62, 61, 60, 67, 66, 65};

struct SurfPoint { glm::uvec3 t; glm::vec3 b; };
struct ZoneTri { SurfPoint p[3]; float a[3]; };
struct Zone { std::vector<ZoneTri> tris; std::vector<std::vector<SurfPoint>> outline; SurfPoint centre; bool ok = false; };

struct Bind {
    const MeshEditor* me = nullptr;        // topology, regions and landmarks of the head the areas lie on
    std::string head;
    size_t nV = 0;
    std::array<Zone, kFaceMuscleCount> zone;
    std::array<glm::vec3, 68> lm;          // rest landmarks
    float iod = 0.062f;
    bool ok = false;
};

using Poly = std::vector<glm::vec2>;
static bool inside(const Poly& p, glm::vec2 q) {
    bool in = false;
    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++)
        if ((p[i].y > q.y) != (p[j].y > q.y) && q.x < (p[j].x - p[i].x) * (q.y - p[i].y) / (p[j].y - p[i].y) + p[i].x) in = !in;
    return in;
}
static float edgeDist(const Poly& p, glm::vec2 q) {
    float d = 1e9f;
    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++) {
        const glm::vec2 e = p[i] - p[j];
        d = std::min(d, glm::length(q - p[j] - e * std::clamp(glm::dot(q - p[j], e) / std::max(1e-12f, glm::dot(e, e)), 0.0f, 1.0f)));
    }
    return inside(p, q) ? d : -d;
}
static Poly rounded(Poly p) {   // corners cut twice: soft shapes instead of facets
    for (int k = 0; k < 2; ++k) {
        Poly q;
        for (size_t i = 0; i < p.size(); ++i) {
            const glm::vec2 a = p[i], b = p[(i + 1) % p.size()];
            q.push_back(glm::mix(a, b, 0.22f)); q.push_back(glm::mix(a, b, 0.78f));
        }
        p = q;
    }
    return p;
}

static void measure(Bind& B, const MeshEditor& me, const std::vector<glm::vec3>& R) {
    B.me = &me;
    B.nV = R.size();
    for (int l = 0; l < 68; ++l) B.lm[size_t(l)] = me.landmark(R, l);
    glm::vec3 el(0), er(0);
    for (int l = 36; l < 42; ++l) { er += B.lm[size_t(l)] / 6.0f; el += B.lm[size_t(l + 6)] / 6.0f; }
    B.iod = glm::length(el - er);
}

// lay the areas between the landmarks of one head
static void layAreas(Bind& B, const std::vector<glm::vec3>& R) {
    const MeshEditor& me = *B.me;
    // polygons in the frontal plane
    struct ZP { int z; Poly p; float area; };
    std::vector<ZP> polys;
    auto put = [&](int z, Poly p) { p = rounded(p); float a = 0; for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++) a += p[j].x * p[i].y - p[i].x * p[j].y; polys.push_back({z, p, std::abs(a) * 0.5f}); };
    for (const auto& r : rings()) {
        Poly a, b;
        for (const auto& q : r.pts) {
            const glm::vec3 &u = B.lm[size_t(q.lm)], &v = B.lm[size_t(kMirrorLm[q.lm])];
            a.push_back({u.x - q.dx * B.iod, u.y - q.dy * B.iod});
            b.push_back({v.x + q.dx * B.iod, v.y - q.dy * B.iod});
        }
        if (kFaceMuscles[r.zone].mirror != r.zone) { put(r.zone, a); put(r.zone - 1, b); }
        else if (r.zone == 12) { put(12, a); put(12, b); }
        else { a.insert(a.end(), b.rbegin(), b.rend()); put(r.zone, a); }
    }
    // front skin triangles of the rest face
    struct T { glm::uvec3 t; glm::vec2 lo, hi; };
    std::vector<T> front;
    for (const auto& t : me.tris()) {
        if (!me.regionIsSkin(me.regionOf(int(t.x))) || !me.regionIsSkin(me.regionOf(int(t.y))) || !me.regionIsSkin(me.regionOf(int(t.z)))) continue;
        const glm::vec3 &a = R[t.x], &b = R[t.y], &c = R[t.z];
        const glm::vec3 n = glm::cross(b - a, c - a);
        if (n.z <= 0.10f * glm::length(n) || (a.z + b.z + c.z) / 3.0f < B.lm[0].z - 0.02f) continue;
        front.push_back({t, glm::min(glm::vec2(a), glm::min(glm::vec2(b), glm::vec2(c))), glm::max(glm::vec2(a), glm::max(glm::vec2(b), glm::vec2(c)))});
    }
    auto locate = [&](glm::vec2 q, SurfPoint& out) {   // the frontmost skin point at (x, y)
        float best = -1e9f;
        for (const auto& f : front) {
            if (q.x < f.lo.x || q.y < f.lo.y || q.x > f.hi.x || q.y > f.hi.y) continue;
            const glm::vec3 &a = R[f.t.x], &b = R[f.t.y], &c = R[f.t.z];
            const float den = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
            if (std::abs(den) < 1e-14f) continue;
            const float v = ((q.x - a.x) * (c.y - a.y) - (c.x - a.x) * (q.y - a.y)) / den, w = ((b.x - a.x) * (q.y - a.y) - (q.x - a.x) * (b.y - a.y)) / den, u = 1 - v - w;
            if (u < -1e-4f || v < -1e-4f || w < -1e-4f) continue;
            const float z = u * a.z + v * b.z + w * c.z;
            if (z > best) { best = z; out = {f.t, {u, v, w}}; }
        }
        return best > -1e8f;
    };
    for (const auto& zp : polys) {
        Zone& Z = B.zone[size_t(zp.z)];
        glm::vec2 lo(1e9f), hi(-1e9f), mid(0);
        for (const auto& q : zp.p) { lo = glm::min(lo, q); hi = glm::max(hi, q); mid += q / float(zp.p.size()); }
        auto alpha = [&](glm::vec2 q) {
            float a = std::clamp(0.5f + edgeDist(zp.p, q) / 0.0022f, 0.0f, 1.0f);
            for (const auto& o : polys) if (o.z != zp.z && o.area < 0.6f * zp.area) a = std::min(a, std::clamp(0.5f - edgeDist(o.p, q) / 0.0022f, 0.0f, 1.0f));   // smaller zones lie on top
            return a;
        };
        for (const auto& f : front) {
            if (f.hi.x < lo.x - 0.002f || f.hi.y < lo.y - 0.002f || f.lo.x > hi.x + 0.002f || f.lo.y > hi.y + 0.002f) continue;
            const glm::vec3 P[3] = {R[f.t.x], R[f.t.y], R[f.t.z]};
            const float edge = std::max({glm::length(P[0] - P[1]), glm::length(P[1] - P[2]), glm::length(P[2] - P[0])});
            const int n = std::clamp(int(std::ceil(edge / 0.0024f)), 1, 5);
            auto at = [&](int i, int j) { return glm::vec3(float(n - i - j), float(i), float(j)) / float(n); };
            for (int i = 0; i < n; ++i) for (int j = 0; i + j < n; ++j) for (int half = 0; half < 2; ++half) {
                if (half && i + j + 1 >= n) continue;
                const glm::vec3 b[3] = {half ? at(i + 1, j) : at(i, j), half ? at(i + 1, j + 1) : at(i + 1, j), at(i, j + 1)};
                ZoneTri zt;
                float any = 0;
                for (int k = 0; k < 3; ++k) {
                    zt.p[k] = {f.t, b[k]};
                    zt.a[k] = alpha(glm::vec2(P[0] * b[k].x + P[1] * b[k].y + P[2] * b[k].z));
                    any = std::max(any, zt.a[k]);
                }
                if (any > 0.02f) Z.tris.push_back(zt);
            }
        }
        std::vector<SurfPoint> line;
        for (size_t i = 0; i < zp.p.size(); ++i) {
            const glm::vec2 a = zp.p[i], b = zp.p[(i + 1) % zp.p.size()];
            const int n = std::max(1, int(glm::length(b - a) / 0.0028f));
            for (int k = 0; k < n; ++k) { SurfPoint s; if (locate(glm::mix(a, b, float(k) / float(n)), s)) line.push_back(s); }
        }
        if (!line.empty()) line.push_back(line.front());
        Z.outline.push_back(line);
        if (!Z.ok) {
            glm::vec2 c = mid;
            if (!inside(zp.p, c)) c = glm::mix(zp.p[0], mid, 0.5f);
            Z.ok = locate(c, Z.centre);
        }
    }
    B.ok = true;
}

// ---- the general face -----------------------------------------------------------------------------------------------
struct General {
    Bind B;
    std::vector<glm::vec3> P, N;
    struct Tri { glm::uvec3 t; uint8_t part; };   // 0 skin, 1 eye, 2 nostril
    std::vector<Tri> front;                       // far to near, seen from the front
};
static const General& general() {
    static General G;
    static MeshEditor me;
    static bool tried = false;
    if (tried) return G;
    tried = true;
    std::ifstream in(cc::assets::resolve("heads/neutral_studio_head.obj"));
    if (!in) return G;
    FaceMeshData m;
    std::string line, mat;
    while (std::getline(in, line)) {
        if (line.rfind("v ", 0) == 0) {
            glm::vec3 p(0.0f);
            if (std::sscanf(line.c_str() + 2, "%f %f %f", &p.x, &p.y, &p.z) == 3) m.restPositions.push_back(p);
        } else if (line.rfind("usemtl ", 0) == 0) {
            mat = line.substr(7);
            while (!mat.empty() && std::isspace((unsigned char)mat.back())) mat.pop_back();
        } else if (line.rfind("f ", 0) == 0) {
            SourceFace f; f.materialName = mat;
            const char* c = line.c_str() + 2;
            for (auto& k : f.corners) {
                char* e = nullptr;
                k.vIdx = int(std::strtol(c, &e, 10)) - 1;
                while (*e && *e != ' ') ++e;
                c = e;
            }
            m.sourceFaces.push_back(f);
        }
    }
    std::string err;
    if (!me.init(m, cc::assets::resolve("heads/neutral_studio_regions.json").string(), err) || !me.hasLandmarks()) return G;
    G.P = m.restPositions;
    G.N.assign(G.P.size(), glm::vec3(0.0f));
    std::vector<std::pair<float, General::Tri>> order;
    const auto& T = me.tris();
    if (T.size() != m.sourceFaces.size()) return G;
    for (size_t i = 0; i < T.size(); ++i) {
        const glm::vec3 &a = G.P[T[i].x], &b = G.P[T[i].y], &c = G.P[T[i].z], n = glm::cross(b - a, c - a);
        G.N[T[i].x] += n; G.N[T[i].y] += n; G.N[T[i].z] += n;
        const std::string& k = m.sourceFaces[i].materialName;
        const int part = k == "Material_Skin" ? 0 : k == "Material_EyeLeft" || k == "Material_EyeRight" ? 1 : k == "Material_NasalVestibule" ? 2 : -1;
        if (part >= 0 && n.z > 0.0f) order.push_back({a.z + b.z + c.z, {T[i], uint8_t(part)}});
    }
    for (auto& n : G.N) n = glm::length(n) > 1e-20f ? glm::normalize(n) : glm::vec3(0, 0, 1);
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& o : order) G.front.push_back(o.second);
    measure(G.B, me, G.P);
    layAreas(G.B, G.P);
    return G;
}

// the areas on the current character
static const Bind& bind(const CharacterCreatorContext& ctx) {
    static Bind B;
    if (!ctx.meshEditor || !ctx.meshData || !ctx.meshEditor->hasLandmarks()) { B.ok = false; return B; }
    const auto& R = ctx.meshData->restPositions;
    if (B.ok && B.head == ctx.headPath && B.nV == R.size()) return B;
    B = Bind{};
    measure(B, *ctx.meshEditor, R);
    B.head = ctx.headPath;
    const General& G = general();
    if (G.B.ok && G.B.nV == B.nV && G.B.me->tris() == B.me->tris()) { B.zone = G.B.zone; B.ok = true; }   // same mesh: triangle by triangle
    else layAreas(B, R);
    return B;
}

// one colour and one number for an area and its mirror image
static glm::vec3 areaColour(int z) {
    static const std::map<int, glm::vec3> c = {
        {0, {236, 94, 80}}, {1, {246, 160, 66}}, {3, {84, 190, 236}}, {5, {250, 208, 84}}, {7, {112, 200, 104}}, {8, {232, 96, 156}}, {9, {158, 112, 226}},
        {11, {186, 54, 104}}, {12, {72, 132, 224}}, {13, {168, 222, 88}}, {14, {40, 156, 172}}, {16, {92, 206, 172}}, {18, {226, 122, 62}}, {19, {248, 236, 150}},
        {21, {236, 240, 250}}, {23, {146, 158, 192}}};
    const auto it = c.find(std::min(z, kFaceMuscles[z].mirror));
    return it != c.end() ? it->second : glm::vec3(200.0f);
}
static int areaNumber(int z) {
    int n = 1;
    for (int k = 0, own = std::min(z, kFaceMuscles[z].mirror); k < own; ++k) if (kFaceMuscles[k].mirror >= k) ++n;
    return n;
}

static glm::vec3 at(const std::vector<glm::vec3>& P, const SurfPoint& s) { return P[s.t.x] * s.b.x + P[s.t.y] * s.b.y + P[s.t.z] * s.b.z; }

// how a face point gets on the screen, and which side of the surface looks at the viewer
struct Proj {
    std::function<bool(const glm::vec3&, ImVec2&, float&)> to;      // screen point and distance (smaller = nearer)
    std::function<bool(const ImVec2&, float)> hidden;               // something of the head lies in front
};

static int hitZone(const Bind& B, const std::vector<glm::vec3>& P, const Proj& pr, const ImVec2& m) {
    for (int s = 0; s < 2; ++s) {   // the eyes: inside the lids
        ImVec2 e[6]; float d; bool ok = true;
        for (int k = 0; k < 6; ++k) ok = pr.to(B.me->landmark(P, (s ? 36 : 42) + k), e[k], d) && ok;
        if (!ok || (pr.hidden && pr.hidden(ImVec2(0.5f * (e[0].x + e[3].x), 0.5f * (e[0].y + e[3].y)), d - 0.004f))) continue;
        Poly q; for (auto& x : e) q.push_back({x.x, x.y});
        if (inside(q, {m.x, m.y})) return s ? 22 : 21;
    }
    int best = -1; float bestD = 1e9f;
    for (int z = 0; z < kFaceMuscleCount; ++z)
        for (const auto& t : B.zone[size_t(z)].tris) {
            ImVec2 s[3]; float d[3]; bool ok = true;
            for (int k = 0; k < 3; ++k) ok = pr.to(at(P, t.p[k]), s[k], d[k]) && ok;
            if (!ok) continue;
            const float den = (s[1].x - s[0].x) * (s[2].y - s[0].y) - (s[2].x - s[0].x) * (s[1].y - s[0].y);
            if (den > -1e-6f) continue;   // turned away (screen y points down)
            const float v = ((m.x - s[0].x) * (s[2].y - s[0].y) - (s[2].x - s[0].x) * (m.y - s[0].y)) / den, w = ((s[1].x - s[0].x) * (m.y - s[0].y) - (m.x - s[0].x) * (s[1].y - s[0].y)) / den, u = 1 - v - w;
            if (u < -0.01f || v < -0.01f || w < -0.01f || u * t.a[0] + v * t.a[1] + w * t.a[2] < 0.45f) continue;
            const float dd = u * d[0] + v * d[1] + w * d[2];
            if (dd < bestD && !(pr.hidden && pr.hidden(m, dd))) { bestD = dd; best = z; }
        }
    return best;
}

static float zoneUse(const ExpressionParams& ex, int z) {
    float use = 0.0f;
    for (int c : faceMuscleControls(z)) {
        const FaceControl& f = faceControls()[size_t(c)];
        if (f.group == std::string("Head") || f.id == std::string("brow.height")) continue;
        const float v = faceControlGet(ex, c);
        use = std::max(use, std::abs(v) / (v < 0 ? std::max(1e-3f, -f.lo) : std::max(1e-3f, f.hi)));
    }
    return std::min(use, 1.0f);
}

static bool zoneSelected(const CharacterCreatorUIState& ui, int z, int k) { return k >= 0 && k < kFaceMuscleCount && (z == k || (ui.muscleSymmetry && kFaceMuscles[k].mirror == z)); }

// every area in its own colour, the same on both faces; stronger while it works, white line under the pointer or selected
static void drawZones(ImDrawList* d, const Bind& B, const std::vector<glm::vec3>& P, const Proj& pr, const CharacterCreatorContext& ctx, const CharacterCreatorUIState& ui, int hover, bool pulling, float restFill) {
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    auto number = [&](int z, const ImVec2& c, bool strong) {
        char t[8]; std::snprintf(t, sizeof t, "%d", areaNumber(z));
        ImFont* f = ctx.fontSmall ? ctx.fontSmall : ImGui::GetFont();
        const float px = 11.0f;
        const ImVec2 sz = f->CalcTextSizeA(px, FLT_MAX, 0.0f, t), o(std::round(c.x - 0.5f * sz.x), std::round(c.y - 0.5f * sz.y));
        d->AddCircleFilled(c, 7.0f, IM_COL32(18, 20, 24, strong ? 235 : 150), 16);
        d->AddText(f, px, o, IM_COL32(255, 255, 255, strong ? 255 : 215), t);
    };
    std::vector<std::tuple<int, ImVec2, bool>> numbers;
    for (int z = 0; z < kFaceMuscleCount; ++z) {
        const bool sel = zoneSelected(ui, z, ui.activeMuscleZone), hov = zoneSelected(ui, z, hover);
        const float use = zoneUse(*ctx.expr, z);
        const glm::vec3 col = areaColour(z);
        const int r = int(col.r), g = int(col.g), b = int(col.b);
        const float fill = std::min(0.80f, restFill + 0.16f * use + (hov ? 0.18f : 0.0f) + (sel ? (pulling ? 0.22f : 0.10f) : 0.0f));
        const ImU32 edge = sel || hov ? IM_COL32(255, 255, 255, sel ? 245 : 200) : IM_COL32(r, g, b, 190);
        const float wide = sel ? 2.0f : hov ? 1.6f : 1.1f;
        if (z == 21 || z == 22) {   // the eyes are the opening between the lids
            ImVec2 e[6]; float dep = 0; bool ok = true;
            for (int k = 0; k < 6; ++k) ok = pr.to(B.me->landmark(P, (z == 22 ? 36 : 42) + k), e[k], dep) && ok;
            if (!ok || (pr.hidden && pr.hidden(e[1], dep - 0.004f))) continue;
            if (sel || hov) d->AddConvexPolyFilled(e, 6, IM_COL32(r, g, b, 70));
            d->AddPolyline(e, 6, edge, ImDrawFlags_Closed, wide);
            uiProbeRect(std::string(pr.hidden ? "facezone:" : "muscle:") + kFaceMuscles[z].name, 0.5f * (e[0].x + e[3].x) - 5, 0.5f * (e[1].y + e[4].y) - 3, 0.5f * (e[0].x + e[3].x) + 5, 0.5f * (e[1].y + e[4].y) + 3);
            continue;
        }
        const Zone& Z = B.zone[size_t(z)];
        if (!Z.ok) continue;
        {
            for (const auto& t : Z.tris) {
                ImVec2 s[3]; float dep[3]; ImU32 c[3]; bool ok = true, seen = false;
                for (int k = 0; k < 3; ++k) {
                    ok = pr.to(at(P, t.p[k]), s[k], dep[k]) && ok;
                    if (!ok) break;
                    const bool hid = pr.hidden && pr.hidden(s[k], dep[k]);
                    seen |= !hid;
                    c[k] = IM_COL32(r, g, b, hid ? 0 : int(255 * fill * t.a[k]));
                }
                if (!ok || !seen || (s[1].x - s[0].x) * (s[2].y - s[0].y) - (s[2].x - s[0].x) * (s[1].y - s[0].y) >= 0.0f) continue;
                d->PrimReserve(3, 3);
                const unsigned base = d->_VtxCurrentIdx;
                for (int k = 0; k < 3; ++k) d->PrimWriteIdx(ImDrawIdx(base + unsigned(k)));
                for (int k = 0; k < 3; ++k) d->PrimWriteVtx(s[k], uv, c[k]);
            }
        }
        for (const auto& ln : Z.outline) {
            std::vector<ImVec2> run;
            auto flush = [&] { if (run.size() > 1) d->AddPolyline(run.data(), int(run.size()), edge, 0, wide); run.clear(); };
            for (const auto& s : ln) { ImVec2 q; float dep; if (pr.to(at(P, s), q, dep) && !(pr.hidden && pr.hidden(q, dep))) run.push_back(q); else flush(); }
            flush();
        }
        ImVec2 c; float dep;
        if (pr.to(at(P, Z.centre), c, dep) && !(pr.hidden && pr.hidden(c, dep))) {
            numbers.push_back({z, c, sel || hov});
            uiProbeRect(std::string(pr.hidden ? "facezone:" : "muscle:") + kFaceMuscles[z].name, c.x - 5, c.y - 4, c.x + 5, c.y + 4);
        }
    }
    for (const auto& [z, c, strong] : numbers) number(z, c, strong);
}

// ---- the character's face from the front, painted from the live mesh -------------------------------------------------
static GLuint faceTex(const std::string& path) {   // a small display-space copy: the scene's textures are linear
    static std::map<std::string, std::pair<long long, GLuint>> cache;
    std::error_code ec;
    const long long stamp = (long long)std::filesystem::last_write_time(path, ec).time_since_epoch().count();
    auto& e = cache[path];
    if (e.second && e.first == stamp) return e.second;
    if (e.second) glDeleteTextures(1, &e.second);
    e = {stamp, 0};
    int w = 0, h = 0, n = 0;
    stbi_set_flip_vertically_on_load(1);
    unsigned char* px = stbi_load(path.c_str(), &w, &h, &n, 3);
    stbi_set_flip_vertically_on_load(0);
    if (!px) return 0;
    while (w > 1100 && w % 2 == 0 && h % 2 == 0) {   // halve in place
        for (int y = 0; y < h / 2; ++y) for (int x = 0; x < w / 2; ++x) for (int c = 0; c < 3; ++c) {
            const size_t o = (size_t(2 * y) * size_t(w) + size_t(2 * x)) * 3 + size_t(c);
            px[(size_t(y) * size_t(w / 2) + size_t(x)) * 3 + size_t(c)] = (unsigned char)((px[o] + px[o + 3] + px[o + size_t(w) * 3] + px[o + size_t(w) * 3 + 3]) / 4);
        }
        w /= 2; h /= 2;
    }
    glGenTextures(1, &e.second);
    glBindTexture(GL_TEXTURE_2D, e.second);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, w, h, 0, GL_RGB, GL_UNSIGNED_BYTE, px);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glGenerateMipmap(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, 0);
    stbi_image_free(px);
    return e.second;
}

struct FaceView {
    ImVec2 a, b;                 // rectangle
    glm::vec2 mid{0.0f};         // face point in its middle
    float scale = 1.0f;          // pixels per metre
    ImVec2 at(const glm::vec3& p) const { return ImVec2(0.5f * (a.x + b.x) + (p.x - mid.x) * scale, 0.5f * (a.y + b.y) - (p.y - mid.y) * scale); }
    Proj proj() const { const FaceView v = *this; Proj r; r.to = [v](const glm::vec3& p, ImVec2& o, float& d) { o = v.at(p); d = -p.z; return true; }; return r; }
};
static FaceView faceView(const Bind& B, ImVec2 a, ImVec2 b, float heightIod) {
    FaceView v;
    v.a = a; v.b = b;
    v.mid = glm::vec2(B.lm[27].x, 0.55f * B.lm[27].y + 0.45f * B.lm[8].y + 0.10f * B.iod);
    v.scale = (b.y - a.y) / (heightIod * B.iod);
    return v;
}

static void paintFace(ImDrawList* d, const CharacterCreatorContext& ctx, const FaceView& v, float bright) {
    const FaceMeshData& m = *ctx.meshData;
    struct Tri { float z; uint32_t i[3]; };
    struct Part { GLuint tex; ImU32 tint; std::vector<Tri> t; };
    d->PushClipRect(v.a, v.b, true);
    // skin first, then the eyes and teeth would cover the lids: sort all parts together, split by texture
    static std::vector<std::pair<float, uint32_t>> order;
    static std::vector<uint8_t> partOf;
    order.clear(); partOf.clear();
    std::vector<std::pair<GLuint, glm::vec3>> parts;
    for (const auto& g : m.drawGroups) {
        if (g.materialName == "Material_HairTie" || g.materialName == "Material_ScalpCap") continue;
        const auto it = m.materials.find(g.materialName);
        GLuint tex = 0; glm::vec3 col(0.75f, 0.62f, 0.56f);
        if (it != m.materials.end()) {
            col = glm::pow(glm::max(it->second.baseColor, glm::vec3(0.0f)), glm::vec3(1.0f / 2.2f));
            if (it->second.useTexture && !it->second.diffuseTexPath.empty()) tex = faceTex(it->second.diffuseTexPath);
        }
        if (tex) col = glm::vec3(1.0f);
        parts.push_back({tex, col * bright});
        for (uint32_t k = g.indexOffset; k + 2 < g.indexOffset + g.indexCount; k += 3) {
            const auto &A = m.gpuVertices[m.gpuIndices[k]], &B = m.gpuVertices[m.gpuIndices[k + 1]], &C = m.gpuVertices[m.gpuIndices[k + 2]];
            if ((B.pos.x - A.pos.x) * (C.pos.y - A.pos.y) - (C.pos.x - A.pos.x) * (B.pos.y - A.pos.y) <= 0.0f) continue;
            const float z = A.pos.z + B.pos.z + C.pos.z;
            if (z < -0.12f) continue;
            order.push_back({z, k});
            partOf.resize(std::max(partOf.size(), size_t(k / 3 + 1)), 0);
            partOf[k / 3] = uint8_t(parts.size() - 1);
        }
    }
    std::sort(order.begin(), order.end());
    const ImVec2 white = ImGui::GetFontTexUvWhitePixel();
    size_t i = 0;
    while (i < order.size()) {
        const uint8_t pt = partOf[order[i].second / 3];
        size_t e = i;
        while (e < order.size() && partOf[order[e].second / 3] == pt && e - i < 8000) ++e;
        const GLuint tex = parts[pt].first;
        if (tex) d->PushTexture((ImTextureID)(intptr_t)tex);
        const int n = int(e - i) * 3;
        d->PrimReserve(n, n);
        const unsigned base = d->_VtxCurrentIdx;
        for (int k = 0; k < n; ++k) d->PrimWriteIdx(ImDrawIdx(base + unsigned(k)));
        for (size_t q = i; q < e; ++q) for (uint32_t c = 0; c < 3; ++c) {
            const auto& V = m.gpuVertices[m.gpuIndices[order[q].second + c]];
            const float l = std::clamp(0.34f + 0.52f * std::max(0.0f, glm::dot(V.normal, glm::vec3(-0.35f, 0.42f, 0.84f))) + 0.24f * std::max(0.0f, V.normal.z), 0.0f, 1.08f) * (0.35f + 0.65f * V.ao);
            const glm::vec3 k = glm::clamp(parts[pt].second * l * 255.0f, 0.0f, 255.0f);
            d->PrimWriteVtx(v.at(V.pos), tex ? ImVec2(V.texCoord.x, V.texCoord.y) : white, IM_COL32(int(k.r), int(k.g), int(k.b), 255));
        }
        if (tex) d->PopTexture();
        i = e;
    }
    d->PopClipRect();
}

// the general face as clay, unlit by the scene and always at rest: it is the map, the character is what moves
static void paintGeneral(ImDrawList* d, const General& G, const FaceView& v) {
    static const glm::vec3 tone[3] = {{206, 198, 190}, {226, 226, 224}, {92, 80, 76}};
    const ImVec2 white = ImGui::GetFontTexUvWhitePixel();
    d->PushClipRect(v.a, v.b, true);
    for (size_t i = 0; i < G.front.size(); i += 8000) {
        const size_t e = std::min(G.front.size(), i + 8000);
        const int n = int(e - i) * 3;
        d->PrimReserve(n, n);
        const unsigned base = d->_VtxCurrentIdx;
        for (int k = 0; k < n; ++k) d->PrimWriteIdx(ImDrawIdx(base + unsigned(k)));
        for (size_t q = i; q < e; ++q) for (int c = 0; c < 3; ++c) {
            const uint32_t p = G.front[q].t[c];
            const float l = std::clamp(0.20f + 0.56f * std::max(0.0f, glm::dot(G.N[p], glm::vec3(-0.40f, 0.50f, 0.77f))) + 0.24f * std::max(0.0f, G.N[p].z), 0.0f, 1.0f);
            const glm::vec3 k = tone[G.front[q].part] * l;
            d->PrimWriteVtx(v.at(G.P[p]), white, IM_COL32(int(k.r), int(k.g), int(k.b), 255));
        }
    }
    d->PopClipRect();
}

// the area under the pointer: on the general face in the panel, and on the character
struct Hover { int panel = -1, face = -1, panelFrame = -1; };
static Hover& hover() { static Hover h; return h; }
static int panelHover() { return hover().panelFrame >= ImGui::GetFrameCount() - 1 ? hover().panel : -1; }

// one pull, shared by the panel map and the face in the viewport
struct Pull { int zone = -1; bool onFace = false; };
static Pull& pull() { static Pull p; return p; }

static void zoneTip(int z) { ImGui::SetMouseCursor(ImGuiMouseCursor_Hand); ImGui::SetTooltip("%s\n%s", kFaceMuscles[z].name, kFaceMuscles[z].motion); }

}  // namespace facemap

// the panel's map: the general face; each of its areas moves the same area of the character
static void drawMuscleMap(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, bool& anyCommit) {
    using namespace facemap;
    const Bind& C = bind(ctx);
    const General& G = general();
    const bool own = !G.B.ok;   // no general head in the assets: the character's own face stands in
    const Bind& B = own ? C : G.B;
    const float w = ImGui::GetContentRegionAvail().x, h = std::min(w * 1.12f, 360.0f);
    const ImVec2 o = ImGui::GetCursorScreenPos(), e(o.x + w, o.y + h);
    ImGui::InvisibleButton("##MuscleMapPad", ImVec2(w, h));
    uiProbeNote("Muscle map");
    const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(o, e, IM_COL32(26, 28, 32, 255), 6.0f);
    if (!C.ok) { d->AddText(ImVec2(o.x + 10, o.y + 10), kU32TextMuted, "This head has no face landmarks."); return; }
    const FaceView v = faceView(B, o, e, 3.75f);
    const Proj pr = v.proj();
    const auto& P = own ? ctx.meshData->currentPositions : G.P;
    if (own) paintFace(d, ctx, v, 0.92f); else paintGeneral(d, G, v);
    const ImVec2 m = ImGui::GetIO().MousePos;
    const int over = hovered && !active ? hitZone(B, P, pr, m) : -1;
    hover().panel = active && pull().zone >= 0 ? pull().zone : over;
    hover().panelFrame = ImGui::GetFrameCount();
    if (ImGui::IsItemActivated()) {
        pull() = {hitZone(B, P, pr, ImGui::GetIO().MouseClickedPos[0]), false};
        if (pull().zone >= 0) ui.activeMuscleZone = pull().zone;
    }
    d->PushClipRect(o, e, true);
    drawZones(d, B, P, pr, ctx, ui, over >= 0 ? over : hover().face, pull().zone >= 0, 0.46f);
    d->PopClipRect();
    if (over >= 0) zoneTip(over);
    if (active && pull().zone >= 0 && !pull().onFace && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.5f)) {
        const ImVec2 dl = ImGui::GetIO().MouseDelta;
        const Zone& Z = B.zone[size_t(pull().zone)];
        const bool right = pull().zone == 22 || (Z.ok && at(P, Z.centre).x < -0.002f);   // outwards is away from the nose
        moveFaceMuscle(*ctx.expr, pull().zone, -dl.y / 120.0f, dl.x / 120.0f * (right ? -1.0f : 1.0f), ui.muscleSymmetry);
        if (dl.x != 0.0f || dl.y != 0.0f) ctx.dirtyGeometry = true;
        d->AddLine(ImGui::GetIO().MouseClickedPos[0], m, IM_COL32(120, 240, 90, 220), 2.0f);
    }
    if (ImGui::IsItemDeactivated() && pull().zone >= 0) { anyCommit = true; pull().zone = -1; }
    if (ctx.fontSmall) {
        ScopedFont sm(ctx.fontSmall);
        d->AddText(ImVec2(o.x + 7, o.y + 5), kU32TextDisabled, "R");
        d->AddText(ImVec2(e.x - 15, o.y + 5), kU32TextDisabled, "L");
        const char* t = own ? "This character" : "General face (FLAME)";
        const ImVec2 sz = ImGui::CalcTextSize(t), q(0.5f * (o.x + e.x - sz.x), e.y - sz.y - 6);
        d->AddRectFilled(ImVec2(q.x - 6, q.y - 2), ImVec2(q.x + sz.x + 6, q.y + sz.y + 2), IM_COL32(18, 20, 24, 200), 4.0f);
        d->AddText(q, IM_COL32(225, 228, 234, 255), t);
    }
}

// the same zones on the character: hover lights a zone, a drag pulls the muscle under it
static void drawFaceZonesViewport(CharacterCreatorContext& ctx, CharacterCreatorUIState& ui, const ViewportMetrics& vm) {
    using namespace facemap;
    const bool on = ui.showRightDock && ui.rightTab == 5 && ui.editFacialSubTab <= 1 && ui.faceMapOnFace && !ui.meshEdit && ctx.expr && ctx.camera && ctx.camera->distance() < 1.3f;
    if (!on) { if (pull().onFace) pull() = {}; ui.hoverMuscle = hover().face = -1; return; }
    const Bind& B = bind(ctx);
    if (!B.ok) return;
    const auto& P = ctx.meshData->currentPositions;
    const float top = float(ctx.fbHeight) - float(vm.vy) - float(vm.vh);
    const glm::mat4 MVP = ctx.camera->projectionMatrix(float(vm.vw) / float(std::max(1, vm.vh))) * ctx.camera->viewMatrix() * ctx.headModel;
    Proj pr;
    pr.to = [&](const glm::vec3& p, ImVec2& o, float& d) {
        const glm::vec4 c = MVP * glm::vec4(p, 1.0f);
        if (c.w < 1e-4f) return false;
        o = ImVec2(float(vm.vx) + (c.x / c.w * 0.5f + 0.5f) * float(vm.vw), top + (0.5f - 0.5f * c.y / c.w) * float(vm.vh));
        d = c.w;
        return true;
    };
    // coarse depth of the head, so that the nose hides the cheek behind it
    constexpr int kCell = 5;
    static std::vector<float> depth;
    const int gw = vm.vw / kCell + 2, gh = vm.vh / kCell + 2;
    depth.assign(size_t(gw) * size_t(gh), 1e9f);
    {
        static std::vector<glm::vec3> s;
        s.resize(P.size());
        const int n = int(P.size());
        #pragma omp parallel for schedule(static)
        for (int i = 0; i < n; ++i) { ImVec2 q; float d; s[size_t(i)] = pr.to(P[size_t(i)], q, d) ? glm::vec3((q.x - float(vm.vx)) / kCell, (q.y - top) / kCell, d) : glm::vec3(-1e6f); }
        for (const auto& t : ctx.meshEditor->tris()) {
            if (!ctx.meshEditor->regionIsSkin(ctx.meshEditor->regionOf(int(t.x)))) continue;
            const glm::vec3 &a = s[t.x], &b = s[t.y], &c = s[t.z];
            const float den = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
            if (den > -1e-9f || a.x < -1e5f || b.x < -1e5f || c.x < -1e5f) continue;
            const int x0 = std::max(0, int(std::floor(std::min({a.x, b.x, c.x})))), x1 = std::min(gw - 1, int(std::ceil(std::max({a.x, b.x, c.x}))));
            const int y0 = std::max(0, int(std::floor(std::min({a.y, b.y, c.y})))), y1 = std::min(gh - 1, int(std::ceil(std::max({a.y, b.y, c.y}))));
            for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
                const float v = ((float(x) - a.x) * (c.y - a.y) - (c.x - a.x) * (float(y) - a.y)) / den, w = ((b.x - a.x) * (float(y) - a.y) - (float(x) - a.x) * (b.y - a.y)) / den;
                if (v < 0 || w < 0 || v + w > 1) continue;
                float& z = depth[size_t(y) * size_t(gw) + size_t(x)];
                z = std::min(z, a.z + v * (b.z - a.z) + w * (c.z - a.z));
            }
        }
    }
    pr.hidden = [&](const ImVec2& q, float d) {
        const int x = int(std::lround((q.x - float(vm.vx)) / kCell)), y = int(std::lround((q.y - top) / kCell));
        if (x < 0 || y < 0 || x >= gw || y >= gh) return true;
        return depth[size_t(y) * size_t(gw) + size_t(x)] < d - 0.006f;
    };
    ImGuiIO& io = ImGui::GetIO();
    const bool inView = io.MousePos.x >= float(vm.vx) && io.MousePos.x < float(vm.vx + vm.vw) && io.MousePos.y >= top && io.MousePos.y < top + float(vm.vh);
    const bool free = inView && !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) && !ImGui::IsAnyItemActive();
    const int over = pull().zone < 0 && free ? hitZone(B, P, pr, io.MousePos) : -1;
    hover().face = pull().onFace ? pull().zone : over;
    const int fromPanel = panelHover();
    ui.hoverMuscle = over >= 0 ? over : fromPanel;
    ImDrawList* d = ImGui::GetBackgroundDrawList();
    d->PushClipRect(ImVec2(float(vm.vx), top), ImVec2(float(vm.vx + vm.vw), top + float(vm.vh)));
    drawZones(d, B, P, pr, ctx, ui, ui.hoverMuscle, pull().zone >= 0, 0.17f);
    if (fromPanel >= 0) {   // name the area that the general face points at
        ImVec2 c; float dep;
        const bool eye = fromPanel == 21 || fromPanel == 22;
        if ((eye || B.zone[size_t(fromPanel)].ok) && pr.to(eye ? B.me->landmark(P, fromPanel == 22 ? 37 : 43) : at(P, B.zone[size_t(fromPanel)].centre), c, dep)) {
            const char* t = kFaceMuscles[fromPanel].name;
            const ImVec2 sz = ImGui::CalcTextSize(t), q(c.x + 13.0f, c.y - 0.5f * sz.y);
            d->AddRectFilled(ImVec2(q.x - 5, q.y - 3), ImVec2(q.x + sz.x + 5, q.y + sz.y + 3), IM_COL32(18, 20, 24, 225), 4.0f);
            d->AddText(q, IM_COL32(255, 255, 255, 255), t);
        }
    }
    if (over >= 0 || pull().onFace) ImGui::SetNextFrameWantCaptureMouse(true);
    if (over >= 0) {
        zoneTip(over);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { pull() = {over, true}; ui.activeMuscleZone = over; }
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { resetFaceMuscle(*ctx.expr, over, ui.muscleSymmetry); ctx.dirtyGeometry = true; gHistory.pushIfChanged(ctx); }
    }
    if (pull().onFace) {
        const int z = pull().zone;
        const ImVec2 dl = io.MouseDelta;
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1.0f) && (dl.x != 0.0f || dl.y != 0.0f)) {
                // the head's own sideways direction on the screen, so that a pull stays right when the head is turned
                const glm::vec3 c = z >= 21 && z <= 22 ? ctx.meshEditor->landmark(P, z == 22 ? 37 : 43) : at(P, B.zone[size_t(z)].centre);
                ImVec2 p0, px; float t;
                pr.to(c, p0, t); pr.to(c + glm::vec3(0.01f, 0, 0), px, t);
                ImVec2 ax(px.x - p0.x, px.y - p0.y);
                const float len = std::hypot(ax.x, ax.y);
                const float out = (c.x < -0.002f ? -1.0f : 1.0f) * (len > 1e-3f ? (dl.x * ax.x + dl.y * ax.y) / len : dl.x);
                moveFaceMuscle(*ctx.expr, z, -dl.y / 130.0f, out / 130.0f, ui.muscleSymmetry);
                ctx.dirtyGeometry = true;
            }
            d->AddLine(io.MouseClickedPos[0], io.MousePos, IM_COL32(120, 240, 90, 200), 2.0f);
            d->AddCircleFilled(io.MousePos, 4.0f, IM_COL32(120, 240, 90, 255));
        } else { pull() = {}; gHistory.pushIfChanged(ctx); }
    }
    d->PopClipRect();
}
