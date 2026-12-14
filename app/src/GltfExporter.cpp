#include "GltfExporter.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstring>
#include <fstream>

namespace fb {

namespace {
using nlohmann::json;

struct Bin {
    std::vector<uint8_t> data;
    json views = json::array(), accessors = json::array();
    size_t append(const void* p, size_t n, int target) {   // returns bufferView index (4-byte aligned)
        while (data.size() % 4) data.push_back(0);
        const size_t off = data.size();
        data.insert(data.end(), static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n);
        json v = {{"buffer", 0}, {"byteOffset", off}, {"byteLength", n}};
        if (target) v["target"] = target;
        views.push_back(v);
        return views.size() - 1;
    }
    int accessor(const void* p, size_t count, size_t compBytes, int compType, const char* type, int comps, int target,
                 const float* mn = nullptr, const float* mx = nullptr, bool normalized = false) {
        const size_t v = append(p, count * compBytes * size_t(comps), target);
        json a = {{"bufferView", v}, {"componentType", compType}, {"count", count}, {"type", type}};
        if (normalized) a["normalized"] = true;
        if (mn && mx) {
            json jmn = json::array(), jmx = json::array();
            for (int i = 0; i < comps; ++i) { jmn.push_back(mn[i]); jmx.push_back(mx[i]); }
            a["min"] = jmn;
            a["max"] = jmx;
        }
        accessors.push_back(a);
        return int(accessors.size() - 1);
    }
};

json primitiveJson(Bin& bin, const GltfPrimitive& p, GltfExportStats& st) {
    glm::vec3 mn(1e30f), mx(-1e30f);
    for (const auto& v : p.pos) { mn = glm::min(mn, v); mx = glm::max(mx, v); }
    json attrs;
    attrs["POSITION"] = bin.accessor(p.pos.data(), p.pos.size(), 4, 5126, "VEC3", 3, 34962, &mn.x, &mx.x);
    if (p.nrm.size() == p.pos.size()) {
        std::vector<glm::vec3> n(p.nrm);
        for (auto& v : n) { float l = glm::length(v); v = l > 1e-12f ? v / l : glm::vec3(0, 1, 0); }
        attrs["NORMAL"] = bin.accessor(n.data(), n.size(), 4, 5126, "VEC3", 3, 34962);
    }
    if (p.uv.size() == p.pos.size()) attrs["TEXCOORD_0"] = bin.accessor(p.uv.data(), p.uv.size(), 4, 5126, "VEC2", 2, 34962);
    json prim = {{"attributes", attrs}, {"mode", 4}};
    prim["indices"] = bin.accessor(p.idx.data(), p.idx.size(), 4, 5125, "SCALAR", 1, 34963);
    if (p.material >= 0) prim["material"] = p.material;
    st.vertices += p.pos.size();
    st.triangles += p.idx.size() / 3;
    st.primitives++;
    return prim;
}
}  // namespace

bool writeGlb(const std::string& path, const std::vector<GltfMaterial>& materials, const std::vector<GltfMeshNode>& nodes,
              const GltfSkinnedMesh* skinned, const std::string& generator, const std::string& assetExtrasJson,
              GltfExportStats& st, std::string& err) {
    st = GltfExportStats{};
    Bin bin;
    json root;
    root["asset"] = {{"version", "2.0"}, {"generator", generator}};
    if (!assetExtrasJson.empty()) {
        json ex = json::parse(assetExtrasJson, nullptr, false);
        if (!ex.is_discarded()) root["asset"]["extras"] = ex;
    }
    // materials + images
    json jm = json::array(), jt = json::array(), ji = json::array(), js = json::array();
    for (const GltfMaterial& m : materials) {
        json pbr = {{"baseColorFactor", {m.baseColor.r, m.baseColor.g, m.baseColor.b, m.baseColor.a}},
                    {"metallicFactor", m.metallic}, {"roughnessFactor", m.roughness}};
        if (!m.textureFile.empty()) {
            std::ifstream f(m.textureFile, std::ios::binary);
            std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            if (bytes.size() > 8) {
                const bool png = bytes[0] == 0x89 && bytes[1] == 'P';
                const bool jpg = bytes[0] == 0xFF && bytes[1] == 0xD8;
                if (png || jpg) {
                    const size_t v = bin.append(bytes.data(), bytes.size(), 0);
                    ji.push_back({{"bufferView", v}, {"mimeType", png ? "image/png" : "image/jpeg"}});
                    if (js.empty()) js.push_back({{"magFilter", 9729}, {"minFilter", 9987}, {"wrapS", 10497}, {"wrapT", 10497}});
                    jt.push_back({{"source", ji.size() - 1}, {"sampler", 0}});
                    pbr["baseColorTexture"] = {{"index", jt.size() - 1}};
                    st.images++;
                }
            }
        }
        json mj = {{"name", m.name}, {"pbrMetallicRoughness", pbr}};
        if (m.doubleSided) mj["doubleSided"] = true;
        jm.push_back(mj);
    }
    json jn = json::array(), jmesh = json::array(), sceneNodes = json::array();
    for (const GltfMeshNode& n : nodes) {
        json prims = json::array();
        for (const GltfPrimitive& p : n.prims) if (!p.pos.empty() && !p.idx.empty()) prims.push_back(primitiveJson(bin, p, st));
        if (prims.empty()) continue;
        jmesh.push_back({{"name", n.name}, {"primitives", prims}});
        jn.push_back({{"name", n.name}, {"mesh", jmesh.size() - 1}, {"extras", {{"licence", n.licence}, {"source", n.source}}}});
        sceneNodes.push_back(jn.size() - 1);
        st.meshes++;
    }
    json jskins = json::array(), janims = json::array();
    if (skinned && !skinned->prim.pos.empty()) {
        const GltfSkinnedMesh& s = *skinned;
        const size_t nj = s.jointNames.size();
        // joint nodes: local translation = rest offset from the parent
        const size_t jointBase = jn.size();
        for (size_t j = 0; j < nj; ++j) {
            const glm::vec3 t = s.parents[j] < 0 ? s.restJoints[j] : s.restJoints[j] - s.restJoints[size_t(s.parents[j])];
            jn.push_back({{"name", s.jointNames[j]}, {"translation", {t.x, t.y, t.z}}});
        }
        for (size_t j = 0; j < nj; ++j) {
            json ch = json::array();
            for (size_t k = 0; k < nj; ++k) if (s.parents[k] == int(j)) ch.push_back(jointBase + k);
            if (!ch.empty()) jn[jointBase + j]["children"] = ch;
        }
        std::vector<glm::mat4> ibm(nj);
        for (size_t j = 0; j < nj; ++j) { ibm[j] = glm::mat4(1.0f); ibm[j][3] = glm::vec4(-s.restJoints[j], 1.0f); }
        const int ibmAcc = bin.accessor(ibm.data(), nj, 4, 5126, "MAT4", 16, 0);
        json jointsArr = json::array();
        for (size_t j = 0; j < nj; ++j) jointsArr.push_back(jointBase + j);
        jskins.push_back({{"name", s.name + "_skin"}, {"joints", jointsArr}, {"inverseBindMatrices", ibmAcc}, {"skeleton", jointBase}});
        json prim = primitiveJson(bin, s.prim, st);
        prim["attributes"]["JOINTS_0"] = bin.accessor(s.joints.data(), s.joints.size(), 2, 5123, "VEC4", 4, 34962);
        prim["attributes"]["WEIGHTS_0"] = bin.accessor(s.weights.data(), s.weights.size(), 4, 5126, "VEC4", 4, 34962);
        jmesh.push_back({{"name", s.name}, {"primitives", json::array({prim})}});
        jn.push_back({{"name", s.name}, {"mesh", jmesh.size() - 1}, {"skin", jskins.size() - 1},
                      {"extras", {{"licence", s.licence}, {"source", s.source}}}});
        sceneNodes.push_back(jointBase);   // skeleton root
        sceneNodes.push_back(jn.size() - 1);
        st.meshes++;
        st.joints = nj;
        // animation
        const size_t nf = s.rotations.size();
        if (nf >= 2) {
            std::vector<float> times(nf);
            for (size_t f = 0; f < nf; ++f) times[f] = float(f) / s.fps;
            const float tmin = times.front(), tmax = times.back();
            const int tAcc = bin.accessor(times.data(), nf, 4, 5126, "SCALAR", 1, 0, &tmin, &tmax);
            json samplers = json::array(), channels = json::array();
            for (size_t j = 0; j < nj; ++j) {
                std::vector<glm::vec4> q(nf);
                for (size_t f = 0; f < nf; ++f) { const glm::quat& r = s.rotations[f][j]; q[f] = glm::vec4(r.x, r.y, r.z, r.w); }
                const int a = bin.accessor(q.data(), nf, 4, 5126, "VEC4", 4, 0);
                samplers.push_back({{"input", tAcc}, {"output", a}, {"interpolation", "LINEAR"}});
                channels.push_back({{"sampler", samplers.size() - 1}, {"target", {{"node", jointBase + j}, {"path", "rotation"}}}});
            }
            if (s.rootTranslation.size() == nf) {
                std::vector<glm::vec3> tr(nf);
                for (size_t f = 0; f < nf; ++f) tr[f] = s.restJoints[0] + s.rootTranslation[f];
                const int a = bin.accessor(tr.data(), nf, 4, 5126, "VEC3", 3, 0);
                samplers.push_back({{"input", tAcc}, {"output", a}, {"interpolation", "LINEAR"}});
                channels.push_back({{"sampler", samplers.size() - 1}, {"target", {{"node", jointBase}, {"path", "translation"}}}});
            }
            janims.push_back({{"name", s.animationName}, {"samplers", samplers}, {"channels", channels}});
            st.animFrames = nf;
        }
    }
    if (sceneNodes.empty()) { err = "nothing to export"; return false; }
    while (bin.data.size() % 4) bin.data.push_back(0);
    root["scene"] = 0;
    root["scenes"] = json::array({{{"name", "Character Creator character"}, {"nodes", sceneNodes}}});
    root["nodes"] = jn;
    root["meshes"] = jmesh;
    if (!jm.empty()) root["materials"] = jm;
    if (!ji.empty()) { root["images"] = ji; root["textures"] = jt; root["samplers"] = js; }
    if (!jskins.empty()) root["skins"] = jskins;
    if (!janims.empty()) root["animations"] = janims;
    root["bufferViews"] = bin.views;
    root["accessors"] = bin.accessors;
    root["buffers"] = json::array({{{"byteLength", bin.data.size()}}});
    std::string js_ = root.dump();
    while (js_.size() % 4) js_.push_back(' ');
    const uint32_t total = 12 + 8 + uint32_t(js_.size()) + 8 + uint32_t(bin.data.size());
    std::ofstream o(path, std::ios::binary);
    if (!o) { err = "cannot write " + path; return false; }
    auto u32 = [&](uint32_t v) { o.write(reinterpret_cast<const char*>(&v), 4); };
    u32(0x46546C67); u32(2); u32(total);
    u32(uint32_t(js_.size())); u32(0x4E4F534A); o.write(js_.data(), std::streamsize(js_.size()));
    u32(uint32_t(bin.data.size())); u32(0x004E4942); o.write(reinterpret_cast<const char*>(bin.data.data()), std::streamsize(bin.data.size()));
    st.nodes = jn.size();
    st.bytes = total;
    return bool(o);
}

}  // namespace fb
