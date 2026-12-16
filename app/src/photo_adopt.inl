// Phase 20 likeness: hair and brow appearance of a photo build (character_meta.json from photo_to_character.py).
// Only a confident hairstyle hint from the photos replaces the current style: the old code forced 'wavy_shoulder' /
// 'pixie_short' by gender, which turned a tied ponytail into long loose hair. Colour is applied after the preset (a preset
// carries its own colour): the base tone and the highlight strands measured over every parsed hair pixel of every view.
static void applyPhotoHairAndBrows(const nlohmann::json& jm) {
    gResearch.browParams.eumelanin = jm.value("brow_eumelanin", gResearch.browParams.eumelanin);
    gResearch.browParams.thickness = jm.value("brow_thickness", gResearch.browParams.thickness);   // measured on the parsed brows
    gResearch.browParams.density = jm.value("brow_density", gResearch.browParams.density);
    if (!gFBH) return;
    const std::string hint = jm.value("hair_style_hint", std::string());
    if (!hint.empty()) gFBH->applyPreset(hint);
    // short hair measured on the photos (pipeline/hair_analysis.py hair_init): a short base style chosen by the curl
    // measurement, then the measured region fields (lengths, taper, crown / side volume, curl). Long hair keeps the
    // style-hint path above; the hairstyle fit refines either against renders.
    else if (jm.contains("hair_photo") && jm["hair_photo"].is_object() && jm["hair_photo"].contains("init") && jm["hair_photo"]["init"].is_object()) {
        const auto& init = jm["hair_photo"]["init"];
        const std::string base = init.value("base_style", std::string());
        if (!base.empty()) gFBH->applyPreset(base);
        if (init.contains("fields") && init["fields"].is_object()) {
            nlohmann::json spec = gFBH->spec;
            for (const auto& [k, v] : init["fields"].items())
                if (v.is_number() && spec.contains(k)) spec[k] = v;
            gFBH->spec = spec.get<fbh::StyleSpec>();
        }
    }
    gFBH->spec.eumelanin = jm.value("hair_eumelanin", gFBH->spec.eumelanin);
    gFBH->spec.pheomelanin = jm.value("hair_pheomelanin", gFBH->spec.pheomelanin);
    gFBH->spec.highlightFraction = jm.value("hair_highlight_fraction", 0.0f);
    gFBH->spec.highlightEumelanin = jm.value("hair_highlight_eumelanin", gFBH->spec.highlightEumelanin);
    gFBH->spec.highlightPheomelanin = jm.value("hair_highlight_pheomelanin", gFBH->spec.highlightPheomelanin);
}

// Phase 20 Headshot heads: per-material tangent-space normal maps (MTL map_Bump), loaded linear (not sRGB) and bound
// on texture unit 9 for the face shader (uHeadNormalTex), which perturbs the skin normal at the mesh's own UVs.
template <class TexMap>
static void loadHeadNormalMaps(const fb::FaceMeshData& mesh, TexMap& textures) {
    for (const auto& kv : mesh.materials) if (!kv.second.normalTexPath.empty()) std::cerr << "[headnormal] material " << kv.first << " has map_Bump\n";
    for (const auto& kv : mesh.materials)
        for (const std::string* q : {&kv.second.roughTexPath, &kv.second.specTexPath}) {
            if (q->empty()) continue;
            textures.erase(*q);
            auto t = std::make_unique<fb::Texture2D>();
            std::string e;
            if (t->loadFromFile(*q, false, e)) textures[*q] = std::move(t);
        }
    for (const auto& kv : mesh.materials) {
        const std::string& p = kv.second.normalTexPath;
        if (p.empty()) continue;
        textures.erase(p);                                  // a rebuilt head reuses the path: always reload
        auto tex = std::make_unique<fb::Texture2D>();
        std::string err;
        if (tex->loadFromFile(p, false, err)) { std::cerr << "[headnormal] " << kv.first << ": " << p << "\n"; textures[p] = std::move(tex); }
        else std::cerr << "Warning: normal map load failed: " << err << "\n";
    }
}
template <class TexMap>
static void bindHeadNormalMap(const fb::Shader& sh, const fb::MaterialProps& mat, const TexMap& textures) {
    int has = 0;
    if (!mat.normalTexPath.empty()) {
        auto it = textures.find(mat.normalTexPath);
        if (it != textures.end() && it->second && it->second->isValid()) {
            it->second->bind(9);
            sh.setInt("uHeadNormalTex", 9);
            has = 1;
        }
    }
    sh.setInt("uHasHeadNormal", has);
    // roughness + specular maps (both or neither): units 10 / 11
    int hasRS = 0;
    auto r = textures.find(mat.roughTexPath), s = textures.find(mat.specTexPath);
    if (!mat.roughTexPath.empty() && !mat.specTexPath.empty() && r != textures.end() && s != textures.end() && r->second && s->second &&
        r->second->isValid() && s->second->isValid()) {
        r->second->bind(10); s->second->bind(11);
        sh.setInt("uHeadRoughTex", 10); sh.setInt("uHeadSpecTex", 11);
        hasRS = 1;
    }
    sh.setInt("uHasHeadRoughSpec", hasRS);
}
