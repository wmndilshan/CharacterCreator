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
    // The full-face skin (pipeline/photo_skin.py) carries the photographed brows; strands on top would draw them twice.
    // The brow toggle in the editor turns the strands back on.
    const bool photoSkin = jm.value("brows_in_skin", false);
    gResearch.browParams.enabled = !photoSkin;
    // A generated skin (pipeline/skin_generate.py) has no hair in it: the brows are strands, placed and combed by the map that
    // was measured on the photo. The map carries their thickness, so that slider starts at its neutral value.
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    if (jm.contains("skin_generated")) {
        gResearch.browParams.enabled = true;
        const std::string f = jm.value("brow_map_png", std::string());
        if (!f.empty() && std::filesystem::exists(f)) {
            int n = 0;
            stbi_set_flip_vertically_on_load(0);         // sampled in image rows, like the beard coverage
            if (unsigned char* d = stbi_load(f.c_str(), &w, &h, &n, 4)) { px.assign(d, d + size_t(w) * size_t(h) * 4); stbi_image_free(d); }
            stbi_set_flip_vertically_on_load(1);
        }
        if (!px.empty()) {
            const fb::FBBrowParams def{};
            gResearch.browParams.thickness = def.thickness;
            gResearch.browParams.density = def.density;
            gResearch.browParams.photoShape = 1.0f;
        }
    }
    if (gResearch.browRenderer) gResearch.browRenderer->setMap(std::move(px), w, h);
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
    // A hair map measured on the photographs (pipeline/photo_hair.py) already knows about ties and beats the hint.
    const bool measured = init && init->contains("fields") && (*init)["fields"].is_object() && (*init)["fields"].contains("photoHair");
    if (!hint.empty() && !measured && (!init || cls == "long")) {
        gFBH->applyPreset(hint);
    } else if (init) {
        const std::string base = init->value("base_style", std::string());
        if (!base.empty()) gFBH->applyPreset(base);
        if (init->contains("fields") && (*init)["fields"].is_object()) {
            nlohmann::json spec = gFBH->spec;
            for (const auto& [k, v] : (*init)["fields"].items())
                if (spec.contains(k) && (v.is_number() ? spec[k].is_number() : v.type() == spec[k].type())) spec[k] = v;
            gFBH->spec = spec.get<fbh::StyleSpec>();
        }
    }
    gFBH->spec.eumelanin = jm.value("hair_eumelanin", gFBH->spec.eumelanin);
    gFBH->spec.pheomelanin = jm.value("hair_pheomelanin", gFBH->spec.pheomelanin);
    gFBH->spec.highlightFraction = jm.value("hair_highlight_fraction", 0.0f);
    gFBH->spec.highlightEumelanin = jm.value("hair_highlight_eumelanin", gFBH->spec.highlightEumelanin);
    gFBH->spec.highlightPheomelanin = jm.value("hair_highlight_pheomelanin", gFBH->spec.highlightPheomelanin);
}

// Layered facial detail runtime: manages verified cc_layered_face_detail_v1 bundles (identity + expression normal layers)
// on texture units 9 (identity) and 12 (full expression), falling back cleanly to static MTL map_Bump or legacy shading.
struct FaceDetailRuntime {
    fb::FaceDetailBundle bundle;
    std::unique_ptr<fb::Texture2D> identityTex;
    std::unique_ptr<fb::Texture2D> exprTex;
    std::string headPath;
    std::string bundleDir;
    std::string lastError;
    double loadMs = 0.0;
    size_t gpuBytes = 0;
    fb::FaceDetailMode mode = fb::FaceDetailMode::Combined;
    float strength = 1.0f;
    float expressionOverride = -1.0f;   // < 0 = automatic expression-driver evaluation
    float lastActiveExprWeight = 0.0f;

    bool valid() const {
        return bundle.valid() && identityTex && identityTex->isValid() && exprTex && exprTex->isValid();
    }

    void clearBundle() {
        identityTex.reset();
        exprTex.reset();
        bundle.clear();
        bundleDir.clear();
        lastError.clear();
        loadMs = 0.0;
        gpuBytes = 0;
        lastActiveExprWeight = 0.0f;
    }

    void clear() {
        clearBundle();
        headPath.clear();
    }

    bool loadFromDir(const std::filesystem::path& dir, const std::string& ownerHead) {
        using Clk = std::chrono::steady_clock;
        const auto t0 = Clk::now();
        clearBundle();
        headPath = ownerHead;
        std::string err;
        fb::FaceDetailBundle cand;
        if (!cand.load(dir, err)) {
            lastError = err;
            std::cerr << "[facedetail] load rejected (" << dir.string() << "): " << err << "\n";
            return false;
        }
        auto idTex = std::make_unique<fb::Texture2D>();
        auto exTex = std::make_unique<fb::Texture2D>();
        const std::string idPath = (dir / "identity_normal.png").string();
        const std::string exPath = (dir / "expression_normal.png").string();
        if (!idTex->loadFromFile(idPath, false, err)) {
            lastError = err;
            std::cerr << "[facedetail] identity texture upload failed: " << err << "\n";
            return false;
        }
        if (!exTex->loadFromFile(exPath, false, err)) {
            lastError = err;
            std::cerr << "[facedetail] expression texture upload failed: " << err << "\n";
            return false;
        }
        bundle = std::move(cand);
        identityTex = std::move(idTex);
        exprTex = std::move(exTex);
        std::error_code ec;
        bundleDir = std::filesystem::weakly_canonical(dir, ec).string();
        if (ec) bundleDir = dir.string();
        loadMs = std::chrono::duration<double, std::milli>(Clk::now() - t0).count();
        // RGBA8 * 2 layers * 4/3 for mipmaps
        gpuBytes = size_t(bundle.width) * size_t(bundle.height) * 4u * 2u * 4u / 3u;
        std::cerr << "[facedetail] loaded " << bundle.width << "x" << bundle.height
                  << " driver=" << bundle.expressionDriver
                  << " from " << bundleDir << " in " << loadMs << " ms\n";
        return true;
    }

    void loadForHead(const std::string& headObjPath, const std::string& explicitDir = "") {
        clearBundle();
        headPath = headObjPath;
        mode = fb::FaceDetailMode::Combined;
        strength = 1.0f;
        expressionOverride = -1.0f;
        const std::filesystem::path found = fb::findFaceDetailBundleDir(headObjPath, explicitDir);
        if (!found.empty()) loadFromDir(found, headObjPath);
    }

    float evalExprWeight(const fb::ExpressionParams& expr, bool hasPhotoFlame) const {
        if (expressionOverride >= 0.0f) return std::clamp(expressionOverride, 0.0f, 1.0f);
        if (!bundle.valid()) return 0.0f;
        fb::FaceDetailExprInput in;
        in.isPhotoFlame = (expr.preset == fb::ExpressionPreset::PhotoMatchFLAME);
        in.hasPhotoFlame = hasPhotoFlame;
        in.photoFlameWeight = expr.photoFlameWeight;
        in.smile = expr.smileWeight;
        in.openSmile = expr.openSmileWeight;
        in.purse = expr.lipPurseWeight;
        in.speech = expr.speechWeight;
        in.jawDeg = expr.jawAngleDeg;
        in.browRaise = expr.browRaise;
        in.squint = expr.squintWeight;
        for (float v : expr.facs) in.facsMax = std::max(in.facsMax, std::abs(v));
        in.facsSmile = std::max(expr.facs[2], expr.facs[3]);
        in.facsBrowUp = std::max(expr.facs[10], expr.facs[11]);
        in.facsBrowDown = std::max(0.0f, expr.facs[12]);
        in.facsJaw = std::max(0.0f, expr.facs[0]);
        return bundle.evaluateExpressionWeight(in);
    }
};

static FaceDetailRuntime gFaceDetail;
static fb::WrinkleMap gWrinkles;      // expression wrinkles of the loaded head (unit 5; unit 13 is uShadowMap!)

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
static void bindHeadNormalMap(const fb::Shader& sh, const fb::MaterialProps& mat, const TexMap& textures,
                              const fb::ExpressionParams& expr, bool hasPhotoFlame) {
    int has = 0;
    glm::vec4 fdParams(0.0f, 0.0f, 0.0f, 1.0f);
    const bool wr = mat.name == "Material_Skin" && gWrinkles.ready();
    if (wr) {
        glActiveTexture(GL_TEXTURE0 + 5);
        glBindSampler(5, 0);
        glBindTexture(GL_TEXTURE_2D, gWrinkles.texture());
        glActiveTexture(GL_TEXTURE0);
    }
    sh.setInt("uWrinkleTex", 5);
    sh.setInt("uHasWrinkles", wr ? 1 : 0);
    if (mat.name == "Material_Skin" &&
        (gFaceDetail.mode == fb::FaceDetailMode::Disabled || gFaceDetail.strength <= 1e-4f)) {
        gFaceDetail.lastActiveExprWeight = 0.0f;
        sh.setInt("uHasHeadNormal", 0);
        sh.setVec4("uFaceDetailParams", glm::vec4(0.0f));
    } else if (mat.name == "Material_Skin" && gFaceDetail.valid()) {
        const float exprW = gFaceDetail.evalExprWeight(expr, hasPhotoFlame);
        gFaceDetail.lastActiveExprWeight = exprW;
        float idS = 0.0f, exprS = 0.0f;
        switch (gFaceDetail.mode) {
            case fb::FaceDetailMode::IdentityOnly:   idS = gFaceDetail.strength; exprS = 0.0f; break;
            case fb::FaceDetailMode::ExpressionOnly: idS = 0.0f; exprS = gFaceDetail.strength * exprW; break;
            case fb::FaceDetailMode::Combined:       idS = gFaceDetail.strength; exprS = gFaceDetail.strength * exprW; break;
            case fb::FaceDetailMode::Disabled:       break;
        }
        if (idS > 1e-4f || exprS > 1e-4f) {
            gFaceDetail.identityTex->bind(9);
            sh.setInt("uHeadNormalTex", 9);
            gFaceDetail.exprTex->bind(12);
            sh.setInt("uFaceDetailExprTex", 12);
            fdParams = glm::vec4(idS, exprS, 1.0f, 0.0f);
            has = 1;
        } else {
            fdParams = glm::vec4(0.0f);
        }
        sh.setInt("uHasHeadNormal", has);
        sh.setVec4("uFaceDetailParams", fdParams);
    } else {
        if (!mat.normalTexPath.empty()) {
            auto it = textures.find(mat.normalTexPath);
            if (it != textures.end() && it->second && it->second->isValid()) {
                it->second->bind(9);
                sh.setInt("uHeadNormalTex", 9);
                const float str = (mat.name == "Material_Skin") ? gFaceDetail.strength : 1.0f;
                fdParams = glm::vec4(0.0f, 0.0f, 0.0f, str);
                has = 1;
            }
        }
        sh.setInt("uHasHeadNormal", has);
        sh.setVec4("uFaceDetailParams", fdParams);
    }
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
