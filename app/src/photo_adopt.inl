// Phase 20 likeness: hair and brow appearance of a photo build (character_meta.json from photo_to_character.py).
// Only a confident hairstyle hint from the photos replaces the current style: the old code forced 'wavy_shoulder' /
// 'pixie_short' by gender, which turned a tied ponytail into long loose hair. Colour is applied after the preset (a preset
// carries its own colour): the base tone and the highlight strands measured over every parsed hair pixel of every view.
// A bald photo (hair_photo.front.bald) hides the hair the way hair.set_bald does; a photo with hair shows it again.
// Set here, consumed by the main loop where the interaction state lives (-1 = no request).
static int gPhotoHairVisibleRequest = -1;

static void applyPhotoHairAndBrows(const nlohmann::json& jm) {
    if (jm.contains("hair_photo") && jm["hair_photo"].is_object() && jm["hair_photo"].contains("front") && jm["hair_photo"]["front"].is_object())
        gPhotoHairVisibleRequest = jm["hair_photo"]["front"].value("bald", false) ? 0 : 1;
    gResearch.browParams.eumelanin = jm.value("brow_eumelanin", gResearch.browParams.eumelanin);
    gResearch.browParams.thickness = jm.value("brow_thickness", gResearch.browParams.thickness);   // measured on the parsed brows
    gResearch.browParams.density = jm.value("brow_density", gResearch.browParams.density);
    if (!gFBH) return;
    // Hairstyle from the photo measurements (pipeline/hair_analysis.py hair_init): length class from the side views,
    // a base parameter set chosen by class and curl, then every measured region field. The side-silhouette style
    // hint (appearance_hints) only wins for long hair, where it can see a tie the class cannot; a short or
    // medium measurement rules out a hanging tail. The appearance fit refines either against renders.
    const std::string hint = jm.value("hair_style_hint", std::string());
    const nlohmann::json* init = nullptr;
    if (jm.contains("hair_photo") && jm["hair_photo"].is_object() && jm["hair_photo"].contains("init") && jm["hair_photo"]["init"].is_object())
        init = &jm["hair_photo"]["init"];
    const std::string cls = init ? init->value("class", std::string()) : std::string();
    if (!hint.empty() && (!init || cls == "long")) {
        gFBH->applyPreset(hint);
    } else if (init) {
        const std::string base = init->value("base_style", std::string());
        if (!base.empty()) gFBH->applyPreset(base);
        if (init->contains("fields") && (*init)["fields"].is_object()) {
            nlohmann::json spec = gFBH->spec;
            for (const auto& [k, v] : (*init)["fields"].items())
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
