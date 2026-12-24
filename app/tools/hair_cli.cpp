// fbhair_cli — headless groom generation, exhaustive 100% rendered-strand audit, and preview.
//   fbhair_cli --head <obj> --style <preset|spec.json> [--set fields.json] [--out dir] [--strands N] [--preview] [--sim-test]
#include "fbhair/Groom.hpp"
#include "fbhair/HairIO.hpp"
#include "fbhair/HairSim.hpp"
#include <glm/gtc/matrix_transform.hpp>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <cstdio>
#include <filesystem>
#include <map>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;

static void preview(const fbh::HeadModel& H, const fbh::Groom& g, const std::string& path) {
    const int W = 360, Hh = 420, views = 4;
    std::vector<unsigned char> img(size_t(W * views) * Hh * 3, 30);
    std::vector<float> zb(size_t(W * views) * Hh, -1e9f);
    float sc = 1100.0f;
    auto project = [&](int v, const glm::vec3& p, int& x, int& y, float& z) {
        glm::vec3 d = p - H.C;
        float a = glm::radians(90.0f * v);
        float rx = d.x * std::cos(a) - d.z * std::sin(a);
        float rz = d.x * std::sin(a) + d.z * std::cos(a);
        x = int(W / 2 + rx * sc) + v * W;
        y = int(Hh * 0.40f - d.y * sc);
        z = rz;
    };
    for (const auto& t : H.bvh.tris) {
        if (t.region > 1) continue;
        glm::vec3 c = fbh::toGlm(t.cent);
        for (int v = 0; v < views; ++v) {
            int x, y; float z; project(v, c, x, y, z);
            if (x < v * W || x >= (v + 1) * W || y < 0 || y >= Hh) continue;
            size_t i = size_t(y) * W * views + x;
            if (z > zb[i]) {
                zb[i] = z;
                glm::vec3 n = fbh::toGlm(t.fnorm);
                float a = glm::radians(90.0f * v);
                float l = 0.35f + 0.6f * std::max(0.0f, n.x * std::sin(a) + n.z * std::cos(a));
                img[i * 3 + 0] = (unsigned char)(200 * l); img[i * 3 + 1] = (unsigned char)(160 * l); img[i * 3 + 2] = (unsigned char)(140 * l);
            }
        }
    }
    for (size_t s = 0; s < g.strandFirst.size(); s += 2) {
        uint32_t f = g.strandFirst[s], c = g.strandCount[s];
        for (uint32_t k = 0; k + 1 < c; ++k) {
            glm::vec3 a = g.pos[f + k], b = g.pos[f + k + 1];
            for (int st = 0; st < 4; ++st) {
                glm::vec3 p = glm::mix(a, b, st / 4.0f);
                for (int v = 0; v < views; ++v) {
                    int x, y; float z; project(v, p, x, y, z);
                    if (x < v * W || x >= (v + 1) * W || y < 0 || y >= Hh) continue;
                    size_t i = size_t(y) * W * views + x;
                    if (z >= zb[i] - 0.0005f) {
                        zb[i] = std::max(zb[i], z);
                        float sh = 0.25f + 0.75f * glm::clamp((z + 0.1f) / 0.2f, 0.0f, 1.0f);
                        float u = g.u[f + k];
                        img[i * 3 + 0] = (unsigned char)(60 * sh + 40 * u); img[i * 3 + 1] = (unsigned char)(45 * sh); img[i * 3 + 2] = (unsigned char)(35 * sh);
                    }
                }
            }
        }
    }
    stbi_write_png(path.c_str(), W * views, Hh, 3, img.data(), W * views * 3);
}

int main(int argc, char** argv) {
    std::string head, style = "bob_bangs", outDir, sdfCache = "facebuilder_opus_human_production_phase12/cache/sdf";
    int strands = 72000;
    std::string auditPath, auditProject, setPath;     // --set: fields laid over the style, as a photo build does
    bool doPreview = false, all = false, simTest = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() { return std::string(argv[++i]); };
        if (a == "--head") head = next();
        else if (a == "--style") style = next();
        else if (a == "--set") setPath = next();
        else if (a == "--out") outDir = next();
        else if (a == "--strands") strands = std::stoi(next());
        else if (a == "--audit-project") auditProject = next();
        else if (a == "--audit-json") auditPath = next();
        else if (a == "--preview") doPreview = true;
        else if (a == "--all") all = true;
        else if (a == "--sim-test") simTest = true;
        else if (a == "--sdf-cache") sdfCache = next();
    }
    if (head.empty()) { std::cerr << "--head required\n"; return 2; }
    if (auditProject.empty() != auditPath.empty()) {
        std::cerr << "Use --audit-project dir --audit-json report.json together\n";
        return 2;
    }
    fbh::HeadModel H;
    std::string err;
    auto t0 = std::chrono::steady_clock::now();
    if (!H.load(head, sdfCache, err)) { std::cerr << "ERROR: " << err << "\n"; return 3; }
    double loadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("head %s loaded in %.0f ms hash=%016llx C=(%.3f %.3f %.3f) chinY=%.3f bottom=%.3f earL_ry=%.3f earL_rz=%.3f\n",
                head.c_str(), loadMs, (unsigned long long)H.meshHash, H.C.x, H.C.y, H.C.z, H.chinY, H.meshBottomY,
                H.anat.earL.ry, H.anat.earL.rz);

    // Measure the editor's saved fibres directly. Rebuilding the style from
    // its parameters can select different follicles on the live head.
    if (!auditProject.empty()) {
        fbh::Groom g;
        fbh::GroomMeta meta;
        auto status = fbh::loadGroom((fs::path(auditProject) / "hair.fbhg").string(), g, meta, "", H.meshHash);
        if (status != fbh::LoadStatus::Ok) {
            std::cerr << "Cannot audit groom: " << fbh::loadStatusName(status) << "\n";
            return 4;
        }
        if (g.M < 2 || g.pos.empty() || g.strandFirst.empty()) return 4;
        // The project keeps the canonical head hash even after the native
        // rig has deformed the ears. Audit against the exported live skin.
        v5h7::TriBVH skin;
        auto obj = fs::path(auditProject) / "character_head.obj";
        if (!v5h7::loadOBJ(obj.string(), skin, true) || skin.V.size() != H.bvh.V.size()) return 4;
        std::vector<glm::vec3> vertices;
        std::vector<std::array<int, 3>> faces;
        std::vector<int> regions;
        for (const auto& v : skin.V) vertices.push_back(fbh::toGlm(v));
        for (const auto& t : skin.tris) {
            faces.push_back({int(t.i0), int(t.i1), int(t.i2)});
            regions.push_back(t.region);
        }
        H.loadFromBuffers(vertices, faces, regions, "");
        float minRoot = 1e9f, maxRoot = -1e9f, maxStep = 0, maxGuideStep = 0;
        int earRoots = 0, invalid = 0, penetrating = 0, pinna = 0;
        auto checkCurve = [&](const glm::vec3* p, size_t count, float& longest) {
            if (count < 2) ++invalid;
            for (size_t k = 1; k < count; ++k) {
                float length = glm::length(p[k] - p[k - 1]);
                if (!std::isfinite(length) || length == 0) ++invalid;
                longest = std::max(longest, length);
            }
        };
        for (size_t i = 0; i < g.strandFirst.size(); ++i) {
            size_t first = g.strandFirst[i];
            if (!g.strandCount[i]) return 4;
            const auto& root = g.pos[first];
            checkCurve(&root, g.strandCount[i], maxStep);
            if (invalid) return 4;
            glm::vec3 gradient;
            float dist = H.sdfExact(root, gradient);
            minRoot = std::min(minRoot, dist);
            maxRoot = std::max(maxRoot, dist);
            earRoots += int(H.onAuricle(root));
            // Same exact SDF and fibre parameter cutoff as Groom.hpp.
            for (size_t k = first + 1; k < first + g.strandCount[i]; ++k) {
                if (g.u[k] >= 0.02f && H.sdfExact(g.pos[k], gradient) < -0.0005f) ++penetrating;
                if (H.anat.segmentEntersOuterEarPinna(fbh::toV(g.pos[k-1]), fbh::toV(g.pos[k]), true)) ++pinna;
            }
        }
        for (size_t i = 0; i < g.guideGroup.size(); ++i)
            checkCurve(&g.guideRest[i * g.M], g.M, maxGuideStep);
        nlohmann::json report = {
            {"strands", g.stats.strands}, {"points", g.stats.points}, {"guides", g.stats.guides},
            {"penetrating", penetrating}, {"ear_pinna", pinna}, {"ear_roots", earRoots},
            {"invalid_segments", invalid}, {"min_root_mm", minRoot * 1000}, {"max_root_mm", maxRoot * 1000},
            {"max_step_mm", maxStep * 1000}, {"max_guide_step_mm", maxGuideStep * 1000}
        };
        std::ofstream file(auditPath);
        return (file << report.dump(2) << std::endl) ? 0 : 5;
    }
    if (std::getenv("FBH_EAR_SCALP_PROBE")) { // scalp-base triangles inside the ear outline (y,z ellipse), by depth
        for (int side = 0; side < 2; ++side) {
            const auto& e = side ? H.anat.earR : H.anat.earL;
            std::printf("ear %d: rootLatX %.1f mm, bbox x [%.1f, %.1f] y [%.1f, %.1f] z [%.1f, %.1f] centre (%.1f %.1f %.1f) ry %.1f rz %.1f mm rel C\n",
                        side, e.rootLatX * 1e3, (e.bmin.x - H.C.x) * 1e3, (e.bmax.x - H.C.x) * 1e3, (e.bmin.y - H.C.y) * 1e3,
                        (e.bmax.y - H.C.y) * 1e3, (e.bmin.z - H.C.z) * 1e3, (e.bmax.z - H.C.z) * 1e3, (e.center.x - H.C.x) * 1e3,
                        (e.center.y - H.C.y) * 1e3, (e.center.z - H.C.z) * 1e3, e.ry * 1e3, e.rz * 1e3);
            const auto& m = H.earMask_[side];
            std::printf("   silhouette mask: valid %d, area %.1f cm^2, depth from %.1f to %.1f mm\n", m.valid, m.cells * m.res * m.res * 1e4, m.minLat * 1e3, m.maxLat * 1e3);
            int hist[12] = {0};
            for (const auto& t : H.bvh.tris) {
                if (t.region != 0) continue;
                glm::vec3 c = fbh::toGlm(t.cent);
                if ((c.x >= H.C.x) != (side == 0)) continue;
                float dy = float((c.y - e.center.y) / e.ry), dz = float((c.z - e.center.z) / e.rz);
                if (dy * dy + dz * dz > 1.0f) continue;
                if (H.scalpDist(c, fbh::toGlm(t.fnorm), 0, 0) < -0.002f) continue;
                float ax = std::abs(c.x - H.C.x) - float(e.rootLatX);
                int b = std::clamp(int((ax + 0.030f) / 0.005f), 0, 11);
                hist[b]++;
            }
            for (int b = 0; b < 12; ++b) if (hist[b]) std::printf("   ax-rootLatX in [%+.0f, %+.0f) mm: %d hair-bearing tris\n", -30.0 + 5 * b, -25.0 + 5 * b, hist[b]);
        }
        return 0;
    }
    if (const char* pr = std::getenv("FBH_PROBE")) { // "x,y,z" mm relative to the head centre
        glm::vec3 q; std::sscanf(pr, "%f,%f,%f", &q.x, &q.y, &q.z);
        glm::vec3 p = H.C + q * 1e-3f, g;
        v5h7::Vec3 n;
        { glm::vec3 gq; H.sdfExact(p, gq); std::printf("scalpDist %.2f mm earMaskDist %.2f mm onAuricle %d\n", H.scalpDist(p, gq, 0, 0) * 1e3f, H.earMaskDist(p) * 1e3f, int(H.onAuricle(p))); }
        {
            const auto& V = H.earVol_[p.x >= H.C.x ? 0 : 1];
            glm::vec4 es = V.valid ? V.sample(p) : glm::vec4(0.0f);
            std::printf("ear volume: in box %d (box %.0f..%.0f, %.0f..%.0f, %.0f..%.0f mm rel C, %dx%dx%d) | ear sdf %.2f mm | parity inside %d | build %.0f ms\n",
                        int(V.contains(p)), (V.mn.x - H.C.x) * 1e3f, (V.mx.x - H.C.x) * 1e3f, (V.mn.y - H.C.y) * 1e3f, (V.mx.y - H.C.y) * 1e3f,
                        (V.mn.z - H.C.z) * 1e3f, (V.mx.z - H.C.z) * 1e3f, V.n.x, V.n.y, V.n.z, es.w * 1e3f, int(H.parityInside(p)), H.earVolMs);
        }
        std::printf("corrected %d flipped %d | probe %s: sdfExact %.2f mm | union sdf %.2f mm | bvh signed %.2f mm | lut %.2f mm\n", H.unionCorrected, H.unionFlipped, pr,
                    H.sdfExact(p, g) * 1e3f, H.sdf(p, g) * 1e3f, H.bvh.signedDistance(fbh::toV(p), n) * 1e3, H.bvh.querySDFLUT(fbh::toV(p)) * 1e3);
        return 0;
    }
    std::vector<fbh::StyleSpec> specs;
    auto presets = fbh::builtinPresets();
    if (all) specs = presets;
    else if (fs::exists(style)) {
        std::ifstream f(style);
        specs.push_back(nlohmann::json::parse(f).get<fbh::StyleSpec>());
    } else {
        for (auto& p : presets) if (p.name == style) specs.push_back(p);
        if (specs.empty()) { std::cerr << "unknown style " << style << "\n"; return 4; }
    }
    if (!setPath.empty()) {
        std::ifstream f(setPath);
        const nlohmann::json fields = nlohmann::json::parse(f);
        for (auto& sp : specs) { nlohmann::json j = sp; j.update(fields); const std::string n = sp.name; sp = j.get<fbh::StyleSpec>(); sp.name = n; }
    }
    int failures = 0;
    for (const auto& sp : specs) {
        fbh::GroomSettings gs;
        gs.targetStrands = strands;
        auto g = fbh::generateSettledGroom(H, sp, gs);
        if (const char* dp = std::getenv("FBH_DUMP_GROOM")) { // diagnostic: scalp base + skin + root/points (binary-free text)
            std::ofstream o(std::string(dp) + "_" + sp.name + ".txt");
            o << "C " << H.C.x << " " << H.C.y << " " << H.C.z << "\n";
            for (size_t i = 0; i < g.scalpPos.size(); ++i) o << "sv " << g.scalpPos[i].x << " " << g.scalpPos[i].y << " " << g.scalpPos[i].z << " " << g.scalpAlpha[i] << "\n";
            for (size_t i = 0; i + 2 < g.scalpIdx.size(); i += 3) o << "sf " << g.scalpIdx[i] << " " << g.scalpIdx[i + 1] << " " << g.scalpIdx[i + 2] << "\n";
            for (size_t i = 0; i < H.bvh.V.size(); ++i) { glm::vec3 q = fbh::toGlm(H.bvh.V[i]); o << "hv " << q.x << " " << q.y << " " << q.z << " " << (H.onAuricle(q) ? 1 : 0) << " " << H.earMaskDist(q, true) << "\n"; }
            for (int sd = 0; sd < 2; ++sd) { const auto& m = H.earMask_[sd]; o << "mask " << sd << " " << m.valid << " " << m.y0 << " " << m.z0 << " " << m.res << " " << m.ny << " " << m.nz << " " << m.minLat << " " << m.maxLat << " " << H.anat.earL.rootLatX << "\n"; if (m.valid) { o << "md"; for (float d : m.dist) o << " " << (d <= 0 ? 1 : 0); o << "\n"; } }
            for (const auto& t : H.bvh.tris) o << "hf " << t.i0 << " " << t.i1 << " " << t.i2 << " " << t.region << "\n";
            for (size_t si = 0; si < g.strandFirst.size(); si += 3) { o << "st"; for (uint32_t k = 0; k < g.strandCount[si] && k < 30; ++k) { auto q = g.pos[g.strandFirst[si] + k]; o << " " << q.x << " " << q.y << " " << q.z; } o << "\n"; }
            for (size_t i = 0; i < g.pos.size(); i += 3) o << "p " << g.pos[i].x << " " << g.pos[i].y << " " << g.pos[i].z << "\n";
        }
        if (const char* dp = std::getenv("FBH_DUMP_STRANDS")) { // P10 diagnostic: every render strand (binary, see tools/strand_plot.py)
            std::ofstream o(std::string(dp) + "_" + sp.name + ".bin", std::ios::binary);
            uint32_t ns = uint32_t(g.strandFirst.size()), np = uint32_t(g.pos.size());
            o.write((const char*)&ns, 4); o.write((const char*)&np, 4);
            o.write((const char*)&H.C, 12);
            o.write((const char*)g.strandFirst.data(), ns * 4); o.write((const char*)g.strandCount.data(), ns * 4);
            std::vector<int32_t> grp(ns);
            for (uint32_t i = 0; i < ns; ++i) grp[i] = g.guideGroup[g.strandGuide[i]];
            o.write((const char*)grp.data(), ns * 4);
            std::vector<uint8_t> loose(ns, 0), vel(ns, 0);
            for (uint32_t i = 0; i < ns; ++i) { if (i < g.strandLoose.size()) loose[i] = g.strandLoose[i]; vel[i] = g.strandVellus[i]; }
            o.write((const char*)loose.data(), ns); o.write((const char*)vel.data(), ns);
            o.write((const char*)g.pos.data(), np * 12);
            std::vector<uint8_t> sh(np, 110);
            for (uint32_t i = 0; i < np && i < g.vertShade.size(); ++i) sh[i] = g.vertShade[i];
            o.write((const char*)sh.data(), np);
        }
        for (const auto& is : g.issues) std::printf("  [%s] %s\n", is.fatal ? "FATAL" : "note", is.message.c_str());
        std::printf("   bind: promoted %d, dropped (offset > 6 cm) %d\n", g.stats.promotedGuides, g.stats.droppedLongBind);
        std::printf("   structure: braidStitchRatio=%.3f braidContained=%.3f bunTurns=%.3f bunSpiralFrac=%.3f\n", g.stats.braidStitchRatio, g.stats.braidContained, g.stats.bunTurns, g.stats.bunSpiralFrac);
        std::printf("   sections: shellVerts=%d bunRimGapMm=%.2f\n", g.stats.shellVerts, g.stats.bunRimGapMm);
        std::printf("%-22s strands=%6d guides=%5d points=%8d vellus=%4d  %.0f ms  penetrating=%d earOcc=%d minRoot=%.2fmm\n",
                    sp.name.c_str(), g.stats.strands, g.stats.guides, g.stats.points, g.stats.vellus, g.stats.ms,
                    g.stats.penetratingPoints, g.stats.earPinnaOccludingPts, g.stats.minRootClearanceMm);
        {   // ear-bowl audit: render points lying on/in the auricle (inside the ear outline, lateral of the root);
            // the rim-zone earOcc test does not see strands lying in the concha
            int bowl = 0; std::map<std::string, int> kinds; int shown = 0;
            for (size_t si = 0; si < g.strandFirst.size(); ++si) {
                bool hit = false; uint32_t hk = 0;
                for (uint32_t k = 1; k < g.strandCount[si] && !hit; ++k) {
                    glm::vec3 q = g.pos[g.strandFirst[si] + k];
                    if (H.onAuricle(q, 0.003f)) { hit = true; hk = k; }
                }
                if (!hit) continue;
                bowl++;
                int grp = g.guideGroup[g.strandGuide[si]];
                kinds[std::string(g.strandVellus[si] ? "vellus" : "regular") + " grp" + std::to_string(grp)]++;
                if (std::getenv("FBH_EAROCC_DEBUG") && shown++ < 12) {
                    glm::vec3 r = g.pos[g.strandFirst[si]] - H.C;
                    std::printf("   bowl strand %zu grp %d vel %d k %u/%u root rel C (%.0f %.0f %.0f) mm\n", si, grp, int(g.strandVellus[si]), hk, g.strandCount[si], r.x * 1e3f, r.y * 1e3f, r.z * 1e3f);
                }
            }
            std::printf("   ear-bowl strands: %d", bowl);
            for (auto& kv : kinds) std::printf(" | %s %d", kv.first.c_str(), kv.second);
            std::printf("\n");
        }
        if (std::getenv("FBH_EAROCC_DEBUG")) {
            int shown = 0;
            for (size_t si = 0; si < g.strandFirst.size() && shown < 40; ++si) {
                for (uint32_t k = 1; k < g.strandCount[si]; ++k) {
                    size_t pi = g.strandFirst[si] + k;
                    if (!H.anat.segmentEntersOuterEarPinna(fbh::toV(g.pos[pi - 1]), fbh::toV(g.pos[pi]), true)) continue;
                    const auto& e = (g.pos[pi].x >= H.C.x) ? H.anat.earL : H.anat.earR;
                    glm::vec3 r = g.pos[pi] - fbh::toGlm(e.center);
                    std::printf("   earOcc strand %zu grp %d vellus %d k %u/%u u %.2f rel-ear (%.1f %.1f %.1f) mm root (%.3f %.3f %.3f)\n", si,
                                g.guideGroup[g.strandGuide[si]], int(g.strandVellus[si]), k, g.strandCount[si], g.u[pi],
                                r.x * 1e3f, r.y * 1e3f, r.z * 1e3f, g.pos[g.strandFirst[si]].x, g.pos[g.strandFirst[si]].y, g.pos[g.strandFirst[si]].z);
                    shown++;
                }
            }
        }
        {
            int nV = 0, nR = 0;
            for (size_t si = 0; si < g.strandFirst.size(); ++si) {
                bool hit = false;
                for (uint32_t k = 0; k < g.strandCount[si]; ++k) {
                    glm::vec3 p = g.pos[g.strandFirst[si] + k];
                    if (p.z > H.C.z + 0.075f && p.y < H.C.y - 0.014f && p.y > H.chinY && std::abs(p.x - H.C.x) < 0.045f) { hit = true; break; }
                }
                if (!hit) continue;
                if (g.strandVellus[si]) nV++; else nR++;
            }
            std::printf("   strands crossing face box: regular=%d vellus=%d (front hairline y=%.3f, C.y=%.3f)\n", nR, nV, g.stats.frontHairlineY, H.C.y);
        }
        if (simTest) {
            fbh::HairSim sim;
            sim.init(g, &H);
            sim.alwaysAudit = true;
            sim.reset(glm::mat4(1.0f));
            fbh::SimParams P;
            P.windSpeed = 8.5f;
            P.windDir = glm::normalize(glm::vec3(-0.95f, 0.0f, -0.25f));
            auto renderAudit = [&](const glm::mat4& HM, const char* tag) {
                glm::quat hq = glm::quat_cast(glm::mat3(HM));
                glm::mat4 Hi = glm::inverse(HM);
                int chk = 0, ins = 0; float worst = 0.0f;
                // Exhaustive 100% rendered-strand check (strandStride = 1!)
                #pragma omp parallel for reduction(+:chk,ins) reduction(min:worst) schedule(dynamic, 64)
                for (int st = 0; st < (int)g.strandFirst.size(); ++st) {
                    int gi = g.strandGuide[st];
                    for (uint32_t k = 1; k < g.strandCount[st]; ++k) {
                        size_t pi = g.strandFirst[st] + k;
                        glm::vec3 pw = fbh::evalRenderedStrandPointWorld(g, H, sim, HM, Hi, hq, gi, pi);
                        glm::vec3 gg;
                        float d = H.sdfExact(glm::vec3(Hi * glm::vec4(pw, 1.0f)), gg);
                        chk++;
                        if (d < -0.001f) { ins++; worst = std::min(worst, d); }
                    }
                }
                std::printf("  [%s] EXHAUSTIVE 100%% render pts inside (>1mm): %d / %d (%.5f%%) worst %.2fmm\n",
                            tag, ins, chk, 100.0 * ins / std::max(1, chk), worst * 1000.0f);
            };
            renderAudit(glm::mat4(1.0f), "rest");
            for (int f = 0; f < 90; ++f) {
                float yaw = 35.0f * std::sin(f / 60.0f * 3.2f);
                glm::vec3 piv = H.C + glm::vec3(0, -0.1f, -0.01f);
                glm::mat4 M = glm::translate(glm::mat4(1), piv) * glm::rotate(glm::mat4(1), glm::radians(yaw), glm::vec3(0, 1, 0)) * glm::translate(glm::mat4(1), -piv);
                sim.step(1.0f / 60.0f, M, P, f / 60.0f);
                if (f == 45 || f == 89) renderAudit(M, f == 45 ? "gale+turn f45" : "gale+turn f89");
            }
        }
        if (g.stats.strands == 0 || g.stats.penetratingPoints > g.stats.points / 1000) failures++;
        if (!outDir.empty()) {
            fs::create_directories(outDir);
            if (doPreview) preview(H, g, (fs::path(outDir) / (sp.name + "_preview.png")).string());
            fbh::GroomMeta meta;
            meta.subjectId = "cli";
            meta.headPath = head;
            meta.headHash = H.meshHash;
            fbh::saveGroom((fs::path(outDir) / (sp.name + ".fbhg")).string(), g, meta);
            // raw dump for offline geometry analysis: header {nStrands, nPoints, C.xyz, chinY},
            // then per strand {first, count, group, vellus}, then per point {x, y, z, u}
            std::ofstream d(fs::path(outDir) / (sp.name + ".dump"), std::ios::binary);
            int32_t hdr[2] = {int32_t(g.strandFirst.size()), int32_t(g.pos.size())};
            float hf[4] = {H.C.x, H.C.y, H.C.z, H.chinY};
            d.write((const char*)hdr, sizeof(hdr));
            d.write((const char*)hf, sizeof(hf));
            for (size_t s = 0; s < g.strandFirst.size(); ++s) {
                int32_t r[4] = {int32_t(g.strandFirst[s]), int32_t(g.strandCount[s]), g.guideGroup[g.strandGuide[s]], g.strandVellus[s]};
                d.write((const char*)r, sizeof(r));
            }
            for (size_t i = 0; i < g.pos.size(); ++i) {
                float r[4] = {g.pos[i].x, g.pos[i].y, g.pos[i].z, g.u[i]};
                d.write((const char*)r, sizeof(r));
            }
        }
    }
    return failures ? 1 : 0;
}
