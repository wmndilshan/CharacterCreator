#pragma once
// FaceBuilder hair recovery — groom persistence with fail-loud provenance.
//
// .fbhg = binary groom (guides + render strands + scalp base) with an embedded JSON
// header carrying the style spec, subject id, head mesh hash and generator version.
// Loading refuses a groom whose subject or head hash does not match the request.

#include "Groom.hpp"

#include <cstring>
#include <fstream>

namespace fbh {

static constexpr const char* kGeneratorVersion = "fbhair-recovery-1.0";

struct GroomMeta {
    std::string subjectId;
    std::string headPath;
    uint64_t headHash = 0;
    std::string generator = kGeneratorVersion;
    std::string assetLicence = "facebuilder-generated";
};

enum class LoadStatus { Ok, Missing, Corrupt, SubjectMismatch, HeadMismatch };

inline const char* loadStatusName(LoadStatus s) {
    switch (s) {
        case LoadStatus::Ok: return "ok";
        case LoadStatus::Missing: return "missing";
        case LoadStatus::Corrupt: return "corrupt";
        case LoadStatus::SubjectMismatch: return "subject-mismatch";
        case LoadStatus::HeadMismatch: return "head-mismatch";
    }
    return "?";
}

namespace io_detail {
template <class T> void wvec(std::ofstream& f, const std::vector<T>& v) {
    uint64_t n = v.size();
    f.write(reinterpret_cast<const char*>(&n), 8);
    if (n) f.write(reinterpret_cast<const char*>(v.data()), std::streamsize(n * sizeof(T)));
}
template <class T> bool rvec(std::ifstream& f, std::vector<T>& v, uint64_t maxN = (1ull << 28)) {
    uint64_t n = 0;
    f.read(reinterpret_cast<char*>(&n), 8);
    if (!f.good() || n > maxN) return false;
    v.resize(n);
    if (n) f.read(reinterpret_cast<char*>(v.data()), std::streamsize(n * sizeof(T)));
    return f.good();
}
} // namespace io_detail

inline bool saveGroom(const std::string& path, const Groom& g, const GroomMeta& meta) {
    using namespace io_detail;
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    nlohmann::json j;
    j["schema"] = "fbhg-2";
    j["generator"] = meta.generator;
    j["subject_id"] = meta.subjectId;
    j["head_path"] = meta.headPath;
    j["head_hash"] = meta.headHash;
    j["asset_licence"] = meta.assetLicence;
    j["guide_points"] = g.M;
    j["spec"] = g.spec;
    j["stats"] = {{"strands", g.stats.strands}, {"guides", g.stats.guides}, {"points", g.stats.points},
                  {"penetrating_points", g.stats.penetratingPoints}, {"generate_ms", g.stats.ms}};
    std::string hdr = j.dump();
    f.write("FBHG", 4);
    uint32_t hl = uint32_t(hdr.size());
    f.write(reinterpret_cast<const char*>(&hl), 4);
    f.write(hdr.data(), hl);
    wvec(f, g.guideRest); wvec(f, g.guideRestFrame); wvec(f, g.guideGroup); wvec(f, g.guidePinned);
    wvec(f, g.guideStiff); wvec(f, g.guideLocalStiff); wvec(f, g.guideSegLen);
    wvec(f, g.strandFirst); wvec(f, g.strandCount); wvec(f, g.strandGuide); wvec(f, g.guideStrandBegin);
    wvec(f, g.pos); wvec(f, g.u); wvec(f, g.gParam); wvec(f, g.strandSeed); wvec(f, g.strandWidth);
    wvec(f, g.strandSigma); wvec(f, g.strandVellus);
    wvec(f, g.scalpPos); wvec(f, g.scalpNrm); wvec(f, g.scalpFlow); wvec(f, g.scalpAlpha); wvec(f, g.scalpIdx);
    wvec(f, g.tieCenters); wvec(f, g.tieAxes); wvec(f, g.tieRadii);
    f.write(reinterpret_cast<const char*>(&g.baseSigma), sizeof(g.baseSigma));
    f.write(reinterpret_cast<const char*>(&g.hiSigma), sizeof(g.hiSigma));
    f.write(reinterpret_cast<const char*>(&g.tipLighten), sizeof(g.tipLighten));
    wvec(f, g.strandHighlight);
    wvec(f, g.strandBlunt); // optional trailing block (absent in files written before it existed)
    wvec(f, g.vertShade);   // optional 3D lock/weave micro-AO per render point
    wvec(f, g.scalpSd);     // optional (P7): raw hairline distance + aux factor per scalp vertex
    wvec(f, g.scalpAux);
    wvec(f, g.strandLoose); // optional (P9): escaped fibres, no interior core
    // optional (P10 X80): section shells
    wvec(f, g.shellPos); wvec(f, g.shellNrm); wvec(f, g.shellTan); wvec(f, g.shellShade); wvec(f, g.shellAcross);
    wvec(f, g.shellGroup); wvec(f, g.shellIdx);
    return f.good();
}

// expectSubject / expectHash empty/0 = do not check.
inline LoadStatus loadGroom(const std::string& path, Groom& g, GroomMeta& meta,
                            const std::string& expectSubject = "", uint64_t expectHash = 0) {
    using namespace io_detail;
    std::ifstream f(path, std::ios::binary);
    if (!f) return LoadStatus::Missing;
    char magic[4];
    f.read(magic, 4);
    if (!f.good() || std::memcmp(magic, "FBHG", 4) != 0) return LoadStatus::Corrupt;
    uint32_t hl = 0;
    f.read(reinterpret_cast<char*>(&hl), 4);
    if (!f.good() || hl > (1u << 24)) return LoadStatus::Corrupt;
    std::string hdr(hl, '\0');
    f.read(hdr.data(), hl);
    nlohmann::json j;
    try { j = nlohmann::json::parse(hdr); } catch (...) { return LoadStatus::Corrupt; }
    meta.subjectId = j.value("subject_id", "");
    meta.headPath = j.value("head_path", "");
    meta.headHash = j.value("head_hash", uint64_t(0));
    meta.generator = j.value("generator", "");
    meta.assetLicence = j.value("asset_licence", "");
    if (!expectSubject.empty() && meta.subjectId != expectSubject) return LoadStatus::SubjectMismatch;
    if (expectHash != 0 && meta.headHash != expectHash) return LoadStatus::HeadMismatch;
    g = Groom{};
    g.M = j.value("guide_points", 24);
    try { g.spec = j.at("spec").get<StyleSpec>(); } catch (...) { return LoadStatus::Corrupt; }
    bool ok = rvec(f, g.guideRest) && rvec(f, g.guideRestFrame) && rvec(f, g.guideGroup) && rvec(f, g.guidePinned) &&
              rvec(f, g.guideStiff) && rvec(f, g.guideLocalStiff) && rvec(f, g.guideSegLen) &&
              rvec(f, g.strandFirst) && rvec(f, g.strandCount) && rvec(f, g.strandGuide) && rvec(f, g.guideStrandBegin) &&
              rvec(f, g.pos) && rvec(f, g.u) && rvec(f, g.gParam) && rvec(f, g.strandSeed) && rvec(f, g.strandWidth) &&
              rvec(f, g.strandSigma) && rvec(f, g.strandVellus) &&
              rvec(f, g.scalpPos) && rvec(f, g.scalpNrm) && rvec(f, g.scalpFlow) && rvec(f, g.scalpAlpha) && rvec(f, g.scalpIdx) &&
              rvec(f, g.tieCenters) && rvec(f, g.tieAxes) && rvec(f, g.tieRadii);
    if (!ok) return LoadStatus::Corrupt;
    f.read(reinterpret_cast<char*>(&g.baseSigma), sizeof(g.baseSigma));
    f.read(reinterpret_cast<char*>(&g.hiSigma), sizeof(g.hiSigma));
    f.read(reinterpret_cast<char*>(&g.tipLighten), sizeof(g.tipLighten));
    if (!f.good() || !rvec(f, g.strandHighlight) || g.strandHighlight.size() != g.strandFirst.size()) return LoadStatus::Corrupt;
    if (f.peek() != std::char_traits<char>::eof()) {
        if (!rvec(f, g.strandBlunt) || (!g.strandBlunt.empty() && g.strandBlunt.size() != g.strandFirst.size())) return LoadStatus::Corrupt;
    }
    if (f.peek() != std::char_traits<char>::eof()) {
        if (!rvec(f, g.vertShade) || (!g.vertShade.empty() && g.vertShade.size() != g.pos.size())) return LoadStatus::Corrupt;
    }
    if (f.peek() != std::char_traits<char>::eof()) {
        if (!rvec(f, g.scalpSd) || !rvec(f, g.scalpAux) || g.scalpSd.size() != g.scalpAux.size() ||
            (!g.scalpSd.empty() && g.scalpSd.size() != g.scalpPos.size())) return LoadStatus::Corrupt;
    }
    if (f.peek() != std::char_traits<char>::eof()) {
        if (!rvec(f, g.strandLoose) || (!g.strandLoose.empty() && g.strandLoose.size() != g.strandFirst.size())) return LoadStatus::Corrupt;
    }
    if (f.peek() != std::char_traits<char>::eof()) {
        if (!rvec(f, g.shellPos) || !rvec(f, g.shellNrm) || !rvec(f, g.shellTan) || !rvec(f, g.shellShade) ||
            !rvec(f, g.shellAcross) || !rvec(f, g.shellGroup) || !rvec(f, g.shellIdx)) return LoadStatus::Corrupt;
        size_t ns = g.shellPos.size();
        if (g.shellNrm.size() != ns || g.shellTan.size() != ns || g.shellShade.size() != ns || g.shellAcross.size() != ns ||
            g.shellGroup.size() != ns || g.shellIdx.size() % 3 != 0) return LoadStatus::Corrupt;
        for (uint32_t i : g.shellIdx) if (i >= ns) return LoadStatus::Corrupt;
    }
    // structural validation
    size_t nG = g.guideGroup.size();
    if (g.guideRest.size() != nG * size_t(g.M) || g.guideStrandBegin.size() != nG + 1 ||
        g.strandFirst.size() != g.strandCount.size() || g.pos.size() != g.u.size() || g.pos.size() != g.gParam.size())
        return LoadStatus::Corrupt;
    for (size_t s = 0; s < g.strandFirst.size(); ++s)
        if (size_t(g.strandFirst[s]) + g.strandCount[s] > g.pos.size() || size_t(g.strandGuide[s]) >= nG) return LoadStatus::Corrupt;
    g.stats.strands = int(g.strandFirst.size());
    g.stats.guides = int(nG);
    g.stats.points = int(g.pos.size());
    return LoadStatus::Ok;
}

} // namespace fbh
