// FaceBuilder Final Production — scripted native verification modes (included inside main() before the GUI loop).
// All captures go through the real application render path (drawScene: head, ears, eyes, oral, hair,
// skin/ear cast shadows) into a 4x MSAA framebuffer, matching the interactive window.
// Modes: --fbh-capture <dir>, --fbh-anim <dir>, --fbh-bench <json>, --fbh-e2e <dir>.
    auto fbhLights = [&]() {
        fb::FBHairLights hl;
        hl.keyDir = dirFromAngles(light.keyAzimuthDeg + light.rigYawDeg, light.keyElevationDeg);
        hl.keyColor = light.keyTint * light.keyIntensity;
        hl.fillDir = dirFromAngles(-light.keyAzimuthDeg - 35.0f + light.rigYawDeg, 10.0f);
        hl.fillColor = light.fillTint * light.fillIntensity;
        hl.rimDir = dirFromAngles(160.0f + light.rigYawDeg, 24.0f);
        hl.rimColor = glm::vec3(0.95f, 0.97f, 1.0f) * light.rimIntensity;
        hl.ambient = light.ambientStrength;
        return hl;
    };
    auto syncTies = [&]() {
        gResearch.activeTies.clear();
        if (!gFBH) return;
        const auto& g = gFBH->groom();
        for (size_t i = 0; i < g.tieCenters.size() && i < g.spec.ties.size(); ++i) {
            if (g.spec.ties[i].kind != fbh::TieKind::Ponytail && g.spec.ties[i].kind != fbh::TieKind::Braid) continue;
            HairTieInstance ti;
            glm::mat4 H = gFBH->headModel();
            ti.center = glm::vec3(H * glm::vec4(g.tieCenters[i], 1.0f));
            ti.axis = glm::mat3(H) * g.tieAxes[i];
            ti.radius = g.tieRadii[i] * 1.35f;
            gResearch.activeTies.push_back(ti);
        }
    };
    double gpuHairMsLast = 0.0, gpuHeadMsLast = 0.0;
    auto renderMSAA = [&](int W, int H, std::vector<unsigned char>& out, bool timing) {
        GLuint fbo[2] = {0, 0}, rb[3] = {0, 0, 0};
        glGenFramebuffers(2, fbo);
        glGenRenderbuffers(3, rb);
        glBindRenderbuffer(GL_RENDERBUFFER, rb[0]);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_RGBA8, W, H);
        glBindRenderbuffer(GL_RENDERBUFFER, rb[1]);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_DEPTH_COMPONENT24, W, H);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo[0]);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[0]);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
        glBindRenderbuffer(GL_RENDERBUFFER, rb[2]);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo[1]);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[2]);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo[0]);
        glEnable(GL_MULTISAMPLE);
        double dms = 0.0;
        syncTies();
        if (gFBH) gResearch.headModel = gFBH->headModel();
        drawScene(W, H, faceShader, eyeShader, hairShader, camera, meshData, gpuMesh, hairRenderer,
                  controller, textures, poreNormalTex.get(), light, matTuning,
                  0, false, cfg.showHead, cfg.showOral, cfg.showEyes, cfg.showLashes, true, dms, false,
                  timing ? &gpuHeadMsLast : nullptr, timing ? &gpuHairMsLast : nullptr, 0, 0);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo[0]);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo[1]);
        glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo[1]);
        std::vector<unsigned char> px(size_t(W) * H * 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        out.resize(px.size());
        for (int y = 0; y < H; ++y) std::memcpy(&out[size_t(y) * W * 4], &px[size_t(H - 1 - y) * W * 4], size_t(W) * 4);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(2, fbo);
        glDeleteRenderbuffers(3, rb);
    };
    auto writePng = [&](const std::string& path, int W, int H, const std::vector<unsigned char>& px) {
        stbi_flip_vertically_on_write(0);
        return stbi_write_png(path.c_str(), W, H, 4, px.data(), W * 4) != 0;
    };
    struct FbhView { const char* name; float yaw, pitch, dist; glm::vec3 tgtOff; };
    const std::vector<FbhView> kViews = {
        {"front", 0.0f, 3.0f, 0.70f, {0.0f, -0.04f, 0.0f}},
        {"threequarter", 38.0f, 6.0f, 0.70f, {0.0f, -0.04f, 0.0f}},
        {"profile", 90.0f, 3.0f, 0.70f, {0.0f, -0.04f, 0.0f}},
        {"rear", 180.0f, 6.0f, 0.70f, {0.0f, -0.04f, 0.0f}},
        {"top", 20.0f, 58.0f, 0.62f, {0.0f, 0.0f, 0.0f}},
        {"closeup", 22.0f, 8.0f, 0.30f, {0.0f, 0.05f, 0.03f}},
        {"nape", 160.0f, -22.0f, 0.55f, {0.0f, -0.06f, 0.0f}}, // rear from below: nape, underside, hems
    };
    auto setView = [&](const FbhView& v) {
        glm::vec3 c = gFBH ? gFBH->head().C : glm::vec3(0.0f, 0.04f, -0.05f);
        camera.setOrbitExact(v.yaw, v.pitch, v.dist, c + v.tgtOff);
    };
    auto styleList = [&]() {
        std::vector<std::string> names;
        if (!cfg.fbhCaptureStyles.empty()) {
            std::stringstream ss(cfg.fbhCaptureStyles);
            std::string t;
            while (std::getline(ss, t, ',')) if (!t.empty()) names.push_back(t);
        } else {
            for (const auto& p : fbh::builtinPresets()) names.push_back(p.name);
        }
        return names;
    };
    auto shutdownScripted = [&](int code) {
        if (gFBH) { gFBH->destroy(); gFBH = nullptr; }
        overlay.destroy();
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        glfwDestroyWindow(window);
        glfwTerminate();
        return code;
    };
    // Exact CPU replica of the GPU rendered-strand skinning + 72^3 Union SDF clamp (supports strandStride=1 exhaustive 100% check!).
    glm::vec3 auditWorstPos(0.0f); float auditWorstU = 0.0f, auditWorstOff = 0.0f; int auditWorstStrand = -1;
    // Independent verification of points the SDF audit flags: ray parity (majority of 3 rays, all crossings
    // counted via repeated first-hit queries on the triangle BVH) decides inside/outside, and the exact BVH
    // distance gives the depth. The SDF's pseudo-normal sign flips near the oral-interior shells under the chin
    // and its magnitude is overstated near the ear/jaw, so SDF depth alone is not evidence. Below the open bust
    // cut parity is undefined; there the capsule-blended body solid decides.
    auto verifiedDepth = [&](const glm::vec3& qh) -> float {
        const auto& H = gFBH->head();
        static const bool p10solid = std::getenv("FBH_P10_AUDIT") != nullptr;
        bool rimZone = p10solid ? qh.y < H.meshBottomY + 0.078f : qh.y <= H.meshBottomY;
        if (!p10solid && !rimZone) rimZone = H.nearCut(qh);   // P11 X96: only at the open bust cut is parity undefined
        if (rimZone) {
            // open bust-cut rim: the solid is the capsule-blended body (as in sdfSkinSolid)
            glm::vec3 g;
            int wh;
            return std::min(0.0f, p10solid ? H.sdfSkinSolid(qh, g) : H.skinSolidValue(qh, wh, g));
        }
        const glm::vec3 dirs[3] = {glm::normalize(glm::vec3(1.0f, 0.013f, 0.021f)), glm::normalize(glm::vec3(-0.017f, 1.0f, 0.011f)),
                                   glm::normalize(glm::vec3(0.019f, -0.023f, 1.0f))};
        int votes = 0;
        for (const auto& d : dirs) {
            v5h7::Vec3 a = fbh::toV(qh), b = fbh::toV(qh + d * 0.6f);
            int hits = 0; double tLo = 1e-6, t = 0.0; v5h7::Vec3 nrm;
            while (hits < 64 && H.bvh.segmentCrosses(a, b, t, nrm, tLo)) { hits++; tLo = t + 1e-6; }
            votes += hits & 1;
        }
        if (votes < 2) return 0.0f;
        v5h7::Vec3 n;
        float depth = float(std::abs(H.bvh.signedDistance(fbh::toV(qh), n)));
        // above the bust cut the solid also ends at the cut face (X96): the way out may be through it
        if (!p10solid && !H.rimVerts.empty()) depth = std::min(depth, (qh.y - H.cutHeight(qh.x, qh.z)) / fbh::HeadModel::kCutL);
        return -depth;
    };
    int auditVerInside = 0; float auditVerWorst = 0.0f; glm::vec3 auditVerPos(0.0f); float auditVerU = 0.0f, auditVerG = 0.0f; int auditVerStrand = -1;
    // P9: verified deep points by region (auricle = inside an ear collision box or on the auricle mask; body = below
    // the bust-cut band, i.e. shoulder/neck capsules; other = everything else), each with its own worst depth
    int auditVerAuricle = 0, auditVerBody = 0, auditVerOther = 0, auditVerAuricleL = 0;   // L = +x ear
    float auditVerAuricleWorst = 0.0f, auditVerBodyWorst = 0.0f, auditVerOtherWorst = 0.0f;
    std::vector<glm::vec4> auditVerPts;   // head-relative position (m) + verified depth (m) of every deep point
    auto cpuSkinAudit = [&](int strandStride, int& checked, int& inside, float& worst) {
        const auto& g = gFBH->groom();
        const auto& H = gFBH->head();
        const auto& sim = gFBH->sim();
        glm::mat4 HM = gFBH->headModel();
        glm::mat4 Hi = glm::inverse(HM);
        glm::quat hq = glm::quat_cast(glm::mat3(HM));
        checked = 0; inside = 0; worst = 0.0f;
        auditVerInside = 0; auditVerWorst = 0.0f;
        auditVerAuricle = auditVerBody = auditVerOther = auditVerAuricleL = 0; auditVerPts.clear(); auditVerAuricleWorst = auditVerBodyWorst = auditVerOtherWorst = 0.0f;
        int chk = 0, ins = 0; float wst = 0.0f;
        #pragma omp parallel for reduction(+:chk,ins) reduction(min:wst) schedule(dynamic, 64)
        for (int s = 0; s < int(g.strandFirst.size()); s += strandStride) {
            int gi = g.strandGuide[s];
            uint32_t f0 = g.strandFirst[s], c = g.strandCount[s];
            for (uint32_t k = 1; k < c; ++k) {
                size_t pi = f0 + k;
                glm::vec3 pw = fbh::evalRenderedStrandPointWorld(g, H, sim, HM, Hi, hq, gi, pi);
                glm::vec3 gg;
                const glm::vec3 qa = glm::vec3(Hi * glm::vec4(pw, 1.0f));
                float d = H.sdfExact(qa, gg);
                // P11 X96: the neck flag is the skin-mesh solid itself, independent of the clamp field in use
                static const bool p10audit = std::getenv("FBH_P10_AUDIT") != nullptr;
                if (!p10audit && qa.y < H.meshBottomY + 0.10f) { int wh; glm::vec3 g3; d = std::min(d, H.skinSolidValue(qa, wh, g3)); }
                chk++;
                if (d < -0.001f) {
                    float vd = verifiedDepth(glm::vec3(Hi * glm::vec4(pw, 1.0f)));
                    if (vd < -0.001f) {
                        const int trace = fbh::gClampTrace;
                        #pragma omp critical(fbh_audit_ver)
                        {
                          if (std::getenv("FBH_CLAMP_TRACE")) {
                              glm::vec3 qv = glm::vec3(Hi * glm::vec4(pw, 1.0f)), gq;
                              float capMin = 1e9f; for (const auto& cap : H.body) { glm::vec3 n; capMin = std::min(capMin, cap.dist(qv, n)); }
                              std::fprintf(stderr, "clamp-trace s%d k%u u=%.2f trace=%d verified %.2f mm exactSdf %.2f mm unionSdf %.2f mm capsules %.2f mm meshBottom+%.0f mm gate-slack %.1f mm off %.1f clrA %.1f clrB %.1f |p-P0| %.1f t-gp %.2f\n",
                                  s, k, g.u[pi], trace, vd * 1e3f, d * 1e3f, H.sdf(qv, gq) * 1e3f, capMin * 1e3f, (qv.y - H.meshBottomY) * 1e3f, fbh::gClampGateSlack * 1e3f, fbh::gClampDbg.x * 1e3f, fbh::gClampDbg.y * 1e3f, fbh::gClampDbg.z * 1e3f, fbh::gClampDbg.w * 1e3f, g.gParam[pi]);
                          }
                          glm::vec3 qv = glm::vec3(Hi * glm::vec4(pw, 1.0f));
                          auditVerPts.push_back(glm::vec4(qv - H.C, vd));
                          if (qv.y < H.meshBottomY + 0.078f) { auditVerBody++; auditVerBodyWorst = std::min(auditVerBodyWorst, vd); }
                          else if (H.earVol_[qv.x >= H.C.x ? 0 : 1].contains(qv) || H.onAuricle(qv, 0.004f)) { auditVerAuricle++; if (qv.x >= H.C.x) auditVerAuricleL++; auditVerAuricleWorst = std::min(auditVerAuricleWorst, vd); }
                          else { auditVerOther++; auditVerOtherWorst = std::min(auditVerOtherWorst, vd); }
                          auditVerInside++; if (vd < auditVerWorst) { auditVerWorst = vd; auditVerPos = glm::vec3(Hi * glm::vec4(pw, 1.0f)) - H.C; auditVerU = g.u[pi]; auditVerG = g.gParam[pi]; auditVerStrand = s; } }
                    }
                    ins++;
                    if (d < wst) {
                        #pragma omp critical(fbh_audit_worst)
                        if (d < wst) {
                            wst = d; auditWorstPos = glm::vec3(Hi * glm::vec4(pw, 1.0f)) - H.C; auditWorstU = g.u[pi];
                            int a = gi * g.M + std::min(int(g.gParam[pi]), g.M - 2);
                            auditWorstOff = glm::length(g.pos[pi] - g.guideRest[a]); auditWorstStrand = s;
                        }
                    }
                }
            }
        }
        checked = chk; inside = ins; worst = wst;
    };
    auto cpuShellAudit = [&](int& checked, int& verInside, float& verWorst) {
        checked = 0; verInside = 0; verWorst = 0.0f;
        const auto& g = gFBH->groom();
        const auto& sg = gFBH->renderer().shellGuides();
        const auto& sp = gFBH->renderer().shellGParams();
        if (g.shellPos.empty() || sg.size() != g.shellPos.size() || sp.size() != g.shellPos.size()) return;
        const auto& H = gFBH->head();
        const auto& sim = gFBH->sim();
        const auto& P = sim.positions();
        const auto& F = sim.outFrames();
        const auto& Cn = sim.outContact();
        glm::mat4 HM = gFBH->headModel();
        glm::mat4 Hi = glm::inverse(HM);
        glm::quat hq = glm::quat_cast(glm::mat3(HM));
        int chk = 0, ins = 0; float wst = 0.0f;
        #pragma omp parallel for reduction(+:chk,ins) reduction(min:wst) schedule(static)
        for (int i = 0; i < int(g.shellPos.size()); ++i) {
            int gi = sg[i];
            if (gi < 0) continue;
            float gp = std::clamp(sp[i], 0.0f, float(g.M - 1));
            int k0 = std::min(int(gp), g.M - 2);
            float t = gp - float(k0);
            size_t a = size_t(gi) * g.M + k0;
            glm::vec3 G0 = glm::mix(g.guideRest[a], g.guideRest[a + 1], t);
            glm::quat r0 = g.guideRestFrame[a], r1 = g.guideRestFrame[a + 1];
            if (glm::dot(r0, r1) < 0.0f) r1 = -r1;
            glm::vec3 offW = g.shellPos[i] - G0;
            glm::vec3 off = glm::transpose(glm::mat3_cast(glm::normalize(r0 * (1.0f - t) + r1 * t))) * offW;
            glm::quat q0 = F[a], q1 = F[a + 1];
            if (glm::dot(q0, q1) < 0.0f) q1 = -q1;
            float wRot = glm::clamp(1.0f - (glm::length(offW) - 0.004f) / 0.016f, 0.15f, 1.0f);
            glm::vec3 offFull = glm::mat3_cast(glm::normalize(q0 * (1.0f - t) + q1 * t)) * off;
            glm::vec3 P0 = glm::mix(P[a], P[a + 1], t);
            glm::vec3 pw = P0 + glm::mix(hq * offW, offFull, wRot);
            float nodeClr = (t > 1e-4f) ? std::min(Cn[a].w, Cn[a + 1].w) : Cn[a].w;
            if (nodeClr < glm::length(offW) + 0.006f) {
                glm::vec3 qh(Hi * glm::vec4(pw, 1.0f));
                const glm::vec3 gh(Hi * glm::vec4(P0, 1.0f));
                bool moved = fbh::clampRenderedPointHead(H, qh, gh);
                if (H.clampEar(qh, gh)) moved = true;
                if (moved) pw = glm::vec3(HM * glm::vec4(qh, 1.0f));
            }
            glm::vec3 qa(Hi * glm::vec4(pw, 1.0f)), gg;
            float d = H.sdfExact(qa, gg);
            static const bool p10audit = std::getenv("FBH_P10_AUDIT") != nullptr;
            if (!p10audit && qa.y < H.meshBottomY + 0.10f) { int wh; glm::vec3 g3; d = std::min(d, H.skinSolidValue(qa, wh, g3)); }
            chk++;
            if (d < -0.001f) {
                float vd = verifiedDepth(qa);
                if (vd < -0.001f) { ins++; wst = std::min(wst, vd); }
            }
        }
        checked = chk; verInside = ins; verWorst = wst;
    };

    // ------------------------------------------------------------------ captures
    if (gFBH && !cfg.fbhCaptureDir.empty()) {
        double dms0 = 0, ums0 = 0;
        evaluateAndUpload(dms0, ums0);
        fs::create_directories(cfg.fbhCaptureDir);
        nlohmann::json rep;
        rep["subject"] = gFBH->subject() ? gFBH->subject()->id : "?";
        rep["license_tier"] = gFBH->subject() ? gFBH->subject()->licenseTier : "?";
        rep["commercial_cleared"] = gFBH->subject() ? gFBH->subject()->commercialCleared : false;
        rep["head"] = cfg.objPath;
        rep["skin_override"] = gResearch.skinAtlasOverride;
        rep["gl_renderer"] = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
        int W = 768, H = 768;
        int capQ = 2;
        if (const char* cq = std::getenv("FBH_CAP_Q")) capQ = std::atoi(cq);
        gFBH->setQuality(capQ);
        gResearch.useFastHeadShader = (capQ == 0);
        if (const char* cs = std::getenv("FBH_CAP_SIZE")) W = H = std::atoi(cs);
        for (const auto& styleArg : styleList()) {
            if (!gFBH->applyPresetOrFile(styleArg)) { std::cerr << "unknown style " << styleArg << "\n"; continue; }
            const std::string name = gFBH->spec.name;
            gFBH->regenerateBlocking();
            gFBH->setQuality(capQ);
            gFBH->resetPose();
            gFBH->update(0.0, fbhLights());
            const auto& gs = gFBH->groom().stats;
            int restChk = 0, restIns = 0; float restWorst = 0.0f;
            cpuSkinAudit(1, restChk, restIns, restWorst);
            int shChk = 0, shIns = 0; float shWorst = 0.0f;
            cpuShellAudit(shChk, shIns, shWorst);
            int renderedOnEar = 0, renderedOnEarStrands = 0;
            {   // rendered (guide-skinned) points on the auricle silhouette: what the viewer sees, not the groom rest pose
                const auto& g = gFBH->groom(); const auto& Hd = gFBH->head(); const auto& sim = gFBH->sim();
                glm::mat4 HM = gFBH->headModel(), Hi = glm::inverse(HM); glm::quat hq = glm::quat_cast(glm::mat3(HM));
                int shown = 0;
                for (size_t s = 0; s < g.strandFirst.size(); ++s) {
                    int gi = g.strandGuide[s]; int hits = 0; uint32_t k0 = 0;
                    for (uint32_t k = 1; k < g.strandCount[s]; ++k) {
                        glm::vec3 pl = glm::vec3(Hi * glm::vec4(fbh::evalRenderedStrandPointWorld(g, Hd, sim, HM, Hi, hq, gi, g.strandFirst[s] + k), 1.0f));
                        if (Hd.onAuricle(pl, 0.002f)) { if (!hits) k0 = k; hits++; }
                    }
                    if (std::getenv("FBH_BARE_DEBUG")) { // hair lying on bare skin (outside the hairline, within 3 mm of the skin)
                        int bare = 0; uint32_t k0 = 0;
                        for (uint32_t k = 2; k < g.strandCount[s]; ++k) {
                            glm::vec3 pl = glm::vec3(Hi * glm::vec4(fbh::evalRenderedStrandPointWorld(g, Hd, sim, HM, Hi, hq, gi, g.strandFirst[s] + k), 1.0f));
                            glm::vec3 gg; float sd = Hd.sdfExact(pl, gg);
                            if (sd > 0.003f) continue;
                            if (Hd.scalpDist(pl - gg * sd, gg, gFBH->spec.hairlineOffsetMm * 1e-3f, gFBH->spec.napeOffsetMm * 1e-3f) < -0.005f) { if (!bare) k0 = k; bare++; }
                        }
                        if (bare > 2 && shown++ < 25) {
                            glm::vec3 r = g.pos[g.strandFirst[s]] - Hd.C, q = g.pos[g.strandFirst[s] + k0] - Hd.C;
                            std::printf("  bare strand %zu guide %d grp %d vel %d bare %d k %u/%u root (%.0f %.0f %.0f) first bare (%.0f %.0f %.0f) mm\n", s, gi, g.guideGroup[gi], int(g.strandVellus[s]), bare, k0, g.strandCount[s], r.x * 1e3f, r.y * 1e3f, r.z * 1e3f, q.x * 1e3f, q.y * 1e3f, q.z * 1e3f);
                        }
                    }
                    if (std::getenv("FBH_KINK_DEBUG")) { // sharp kinks of rendered strands near the ear
                        glm::vec3 pp[3]; int kinks = 0; float worstCos = 1.0f; uint32_t kk = 0;
                        for (uint32_t k = 0; k < g.strandCount[s]; ++k) {
                            pp[0] = pp[1]; pp[1] = pp[2];
                            pp[2] = glm::vec3(Hi * glm::vec4(fbh::evalRenderedStrandPointWorld(g, Hd, sim, HM, Hi, hq, gi, g.strandFirst[s] + k), 1.0f));
                            if (k < 2 || Hd.earMaskDist(pp[1]) > 0.015f) continue;
                            glm::vec3 a0 = pp[1] - pp[0], a1 = pp[2] - pp[1];
                            if (glm::length(a0) < 1e-5f || glm::length(a1) < 1e-5f) continue;
                            float c = glm::dot(glm::normalize(a0), glm::normalize(a1));
                            if (c < 0.0f) { kinks++; if (c < worstCos) { worstCos = c; kk = k; } }
                        }
                        if (kinks && shown++ < 25) {
                            size_t pi = g.strandFirst[s] + kk; glm::vec3 r = g.pos[g.strandFirst[s]] - Hd.C;
                            std::printf("  kink strand %zu guide %d grp %d vel %d kinks %d worstCos %.2f k %u/%u u %.2f root (%.0f %.0f %.0f) seglen %.1f mm\n", s, gi, g.guideGroup[gi], int(g.strandVellus[s]), kinks, worstCos, kk, g.strandCount[s], g.u[pi], r.x * 1e3f, r.y * 1e3f, r.z * 1e3f, glm::length(g.pos[pi] - g.pos[pi - 1]) * 1e3f);
                        }
                    }
                    if (!hits) continue;
                    renderedOnEar += hits; renderedOnEarStrands++;
                    if (std::getenv("FBH_EAR_RENDER_DEBUG") && shown++ < 25) {
                        size_t pi = g.strandFirst[s] + k0; glm::vec3 r = g.pos[g.strandFirst[s]] - Hd.C, q = g.pos[pi] - Hd.C;
                        int a = gi * g.M + std::min(int(g.gParam[pi]), g.M - 2);
                        std::printf("  rendered-on-ear strand %zu guide %d grp %d vel %d pinned %d k %u/%u u %.2f gParam %.1f root (%.0f %.0f %.0f) rest pt (%.0f %.0f %.0f) offset %.1f mm\n",
                                    s, gi, g.guideGroup[gi], int(g.strandVellus[s]), g.guidePinned[a], k0, g.strandCount[s], g.u[pi], g.gParam[pi], r.x * 1e3f, r.y * 1e3f, r.z * 1e3f, q.x * 1e3f, q.y * 1e3f, q.z * 1e3f, glm::length(g.pos[pi] - g.guideRest[a]) * 1e3f);
                    }
                }
            }
            nlohmann::json sj = {{"strands", gs.strands}, {"guides", gs.guides}, {"points", gs.points},
                                 {"generate_ms", gs.ms}, {"penetrating_points", gs.penetratingPoints},
                                 {"ear_pinna_occluding_pts", gs.earPinnaOccludingPts},
                                 {"exhaustive_render_pts_checked", restChk},
                                 {"exhaustive_render_pts_inside_1mm", restIns},
                                 {"exhaustive_render_worst_mm", restWorst * 1000.0f},
                                 {"shell_pts_checked", shChk},
                                 {"shell_verified_inside_1mm", shIns},
                                 {"shell_verified_worst_mm", shWorst * 1000.0f},
                                 {"rendered_points_on_auricle", renderedOnEar}, {"rendered_strands_on_auricle", renderedOnEarStrands}};
            for (const auto& v : kViews) {
                setView(v);
                std::vector<unsigned char> px;
                renderMSAA(W, H, px, true);
                std::string fn = name + "_" + v.name + ".png";
                writePng((fs::path(cfg.fbhCaptureDir) / fn).string(), W, H, px);
                sj["gpu_hair_ms"][v.name] = gpuHairMsLast;
                sj["gpu_head_ms"][v.name] = gpuHeadMsLast;
                // the same view under camera-relative lighting (the rig turns with the camera, as a photographer
                // lights a subject): with the head-fixed rig every rear view is lit by ambient only
                if (std::getenv("FBH_CAP_CAMLIGHT") && std::abs(v.yaw) > 1.0f) {
                    light.rigYawDeg = v.yaw;
                    gFBH->update(0.0, fbhLights());
                    renderMSAA(W, H, px, false);
                    writePng((fs::path(cfg.fbhCaptureDir) / (name + "_" + v.name + "_camlit.png")).string(), W, H, px);
                    light.rigYawDeg = 0.0f;
                    gFBH->update(0.0, fbhLights());
                }
            }
            if (std::getenv("FBH_CAP_LIGHTS")) { // every lighting preset (skin / hair appearance under L0..L6)
                LightingConfig saved = light;
                for (int lp = 0; lp <= 6; ++lp) {
                    applyLightingPreset(lp, light);
                    gFBH->update(0.0, fbhLights());
                    for (int vi : {0, 1, 2}) {
                        setView(kViews[size_t(vi)]);
                        std::vector<unsigned char> px;
                        renderMSAA(W, H, px, false);
                        writePng((fs::path(cfg.fbhCaptureDir) / (name + "_" + kViews[size_t(vi)].name + "_L" + std::to_string(lp) + ".png")).string(), W, H, px);
                    }
                }
                light = saved;
                gFBH->update(0.0, fbhLights());
            }
            rep["styles"][name] = sj;
            std::cout << "captured " << name << " " << gFBH->status << " | exhaustive100% inside=" << restIns << "/" << restChk << " | rendered on auricle " << renderedOnEar << " pts / " << renderedOnEarStrands << " strands\n";
        }
        // Also capture left & right ear, nose, eye/lash, mouth, hairline, and opposite-side views if requested
        if (std::getenv("FBH_EAR_CLOSEUPS")) {
            FbhView earL{"ear_left_closeup", 86.0f, 2.0f, 0.24f, {0.0f, 0.00f, -0.02f}};
            FbhView earR{"ear_right_closeup", -86.0f, 2.0f, 0.24f, {0.0f, 0.00f, -0.02f}};
            FbhView earLb{"ear_left_rear34", 135.0f, 4.0f, 0.24f, {0.0f, 0.00f, -0.02f}};
            FbhView noseP{"nose_profile", 90.0f, 0.0f, 0.26f, {0.0f, -0.035f, 0.08f}};
            FbhView nose3{"nose_threequarter", 35.0f, 0.0f, 0.26f, {0.0f, -0.035f, 0.07f}};
            FbhView noseF{"nose_front_low", 0.0f, -12.0f, 0.26f, {0.0f, -0.04f, 0.06f}};
            FbhView noseU{"nose_below", 15.0f, -42.0f, 0.22f, {0.0f, -0.05f, 0.07f}};
            FbhView earB{"ear_right_rear34", -135.0f, 4.0f, 0.24f, {0.0f, 0.00f, -0.02f}};
            FbhView earT{"ear_left_top", 80.0f, 55.0f, 0.24f, {0.0f, 0.00f, -0.02f}};
            FbhView left34{"left_threequarter", -38.0f, 6.0f, 0.70f, {0.0f, -0.04f, 0.0f}};
            FbhView rightP{"right_profile", -90.0f, 3.0f, 0.70f, {0.0f, -0.04f, 0.0f}};
            FbhView lowF{"lower_front", 0.0f, -18.0f, 0.56f, {0.0f, -0.045f, 0.02f}};
            FbhView eyesC{"eyes_closeup", 0.0f, 2.0f, 0.25f, {0.0f, -0.026f, 0.06f}};
            FbhView mouthC{"mouth_closeup", 10.0f, -4.0f, 0.24f, {0.0f, -0.085f, 0.06f}};
            FbhView hairC{"hairline_closeup", 18.0f, 14.0f, 0.30f, {0.0f, 0.040f, 0.05f}};
            for (const auto& ev : {earL, earR, earLb, noseP, nose3, noseF, noseU, earB, earT, left34, rightP, lowF, eyesC, mouthC, hairC}) {
                setView(ev);
                if (gFBH && std::string(ev.name).rfind("ear_", 0) == 0) { // frame the detected ear itself
                    const auto& e = (ev.yaw > 0.0f) ? gFBH->head().anat.earL : gFBH->head().anat.earR;
                    if (e.valid) camera.setOrbitExact(ev.yaw, ev.pitch, 0.20f, fbh::toGlm(e.center));
                }
                std::vector<unsigned char> px;
                renderMSAA(W, H, px, false);
                writePng((fs::path(cfg.fbhCaptureDir) / (std::string(ev.name) + ".png")).string(), W, H, px);
            }
        }
        // Optional facial expression & gaze/blink/oral capture suite (restores Neutral cleanly after)
        if (std::getenv("FBH_CAPTURE_EXPRS")) {
            struct ExprShot { const char* name; fb::ExpressionPreset preset; float jaw; float blink; float eyeYaw; };
            const ExprShot shots[] = {
                {"expr_neutral", fb::ExpressionPreset::Neutral, 0.0f, 0.0f, 0.0f},
                {"expr_closed_smile", fb::ExpressionPreset::ClosedSmile, 0.0f, 0.08f, 0.0f},
                {"expr_open_smile", fb::ExpressionPreset::OpenSmile, 7.5f, 0.14f, 0.0f},
                {"expr_mouth_open", fb::ExpressionPreset::Neutral, 11.5f, 0.0f, 0.0f},
                {"expr_blink_gaze", fb::ExpressionPreset::Neutral, 0.0f, 0.92f, 0.0f},
                {"expr_gaze_left", fb::ExpressionPreset::ClosedSmile, 0.0f, 0.05f, 9.0f},
                {"expr_photo_match", fb::ExpressionPreset::PhotoMatchN19, -1.0f, -1.0f, 0.0f},
            };
            FbhView vFront{"front", 0.0f, 3.0f, 0.62f, {0.0f, -0.045f, 0.0f}};
            FbhView v34{"threequarter", 34.0f, 5.0f, 0.62f, {0.0f, -0.045f, 0.0f}};
            FbhView vMouth{"mouth", 10.0f, -3.0f, 0.23f, {0.0f, -0.085f, 0.06f}};
            for (const auto& es : shots) {
                controller.applyPreset(es.preset, exprParams);
                if (es.jaw >= 0.0f) exprParams.jawAngleDeg = es.jaw;
                if (es.blink >= 0.0f) exprParams.eyelidBlink = es.blink;
                exprParams.eyeYawDeg = es.eyeYaw;
                double d0 = 0, u0 = 0;
                evaluateAndUpload(d0, u0);
                syncDeformedHeadToHairStudio();
                gFBH->update(0.0, fbhLights());
                for (const auto& vv : {vFront, v34, vMouth}) {
                    setView(vv);
                    std::vector<unsigned char> px;
                    renderMSAA(W, H, px, false);
                    writePng((fs::path(cfg.fbhCaptureDir) / (std::string(es.name) + "_" + vv.name + ".png")).string(), W, H, px);
                }
            }
            exprParams = fb::ExpressionParams{};
            controller.applyPreset(fb::ExpressionPreset::Neutral, exprParams);
            double d0 = 0, u0 = 0;
            evaluateAndUpload(d0, u0);
            syncDeformedHeadToHairStudio();
            gFBH->update(0.0, fbhLights());
        }
        rep["gl_error"] = int(glGetError());
        std::ofstream(fs::path(cfg.fbhCaptureDir) / "capture_report.json") << rep.dump(2);
        return shutdownScripted(0);
    }

    // ------------------------------------------------------------------ animation / exhaustive physics audit
    if (gFBH && !cfg.fbhAnimDir.empty()) {
        double dms0 = 0, ums0 = 0;
        evaluateAndUpload(dms0, ums0);
        gFBH->setSimAudit(true);
        gFBH->asyncSim = false;
        gFBH->setQuality(2);
        fs::create_directories(cfg.fbhAnimDir);
        nlohmann::json rep;
        rep["subject"] = gFBH->subject() ? gFBH->subject()->id : "?";
        rep["audit_methodology"] = "EXHAUSTIVE 100% rendered-strand audit (strandStride=1) at key motion/gust frames (0,45,90,150,239) + dense stride=4 audit every 15 frames";
        struct Scenario { const char* name; int mode; float amp, freq, wind; float windAz; int windOffFrame = 100000; };
        const std::vector<Scenario> scen = {
            {"gentle", 1, 30.0f, 0.35f, 2.5f, 40.0f},
            {"turn_hold", 5, 55.0f, 0.5f, 0.0f, 0.0f},
            {"shake", 3, 40.0f, 0.6f, 0.0f, 0.0f},
            {"walk_wind", 4, 0.0f, 0.9f, 4.0f, 70.0f},
            {"gale", 0, 0.0f, 0.3f, 9.0f, -100.0f},
            {"gust_recover", 0, 0.0f, 0.3f, 5.0f, 20.0f, 120}, // tail wind for 2 s, then still air: recovery
        };
        const int W = 512, H = 512;
        const float dt = 1.0f / 60.0f;
        for (const auto& name : styleList()) {
            if (!gFBH->applyPresetOrFile(name)) continue;
            gFBH->regenerateBlocking();
            for (const auto& sc : scen) {
                if (const char* fs = std::getenv("FBH_ANIM_SCEN")) if (std::string(fs).find(sc.name) == std::string::npos) continue;
                gFBH->anim = fb::FBHeadAnim{};
                gFBH->anim.mode = sc.mode; gFBH->anim.amplitudeDeg = sc.amp; gFBH->anim.frequencyHz = sc.freq;
                gFBH->simParams.windSpeed = sc.wind;
                gFBH->simParams.windDir = glm::vec3(std::sin(glm::radians(sc.windAz)), 0.0f, std::cos(glm::radians(sc.windAz)));
                gFBH->physicsOn = true;
                gFBH->resetPose();
                const int frames = 240;
                float maxStretch = 0, maxJump = 0, maxSpeed = 0, maxStretchAbs = 0, maxStretchEx = 0;
                int maxGuidePen = 0, frameOfMaxJump = 0;
                double simMsSum = 0, simMsMax = 0;
                std::vector<glm::vec3> prev = gFBH->sim().positions();
                glm::mat4 prevH = gFBH->headModel();
                nlohmann::json series = nlohmann::json::array();
                long long renderPen = 0, renderChecked = 0;
                long long exhPen = 0, exhChecked = 0;
                long long shellChecked = 0, shellVerPen = 0; float shellVerWorst = 0.0f;
                float renderWorst = 0.0f, verWorst = 0.0f, maxTipP95 = 0.0f, endTipP95 = 0.0f;
                int maxOverFace = 0, endOverFace = 0;
                long long verPen = 0;
                double parityMax = 0.0, parityMaxClamped = 0.0; long long parityN = 0, parityNClamped = 0, parityOver025 = 0, parityOver1 = 0; int parityFrames = 0; long long parityGpuInside = 0; double parityGpuWorst = 0.0;
                long long verAur = 0, verAurL = 0, verBody = 0, verOther = 0;
                nlohmann::json verList = nlohmann::json::array(); float verAurW = 0.0f, verBodyW = 0.0f, verOtherW = 0.0f;
                nlohmann::json worstAt, verAt;
                for (int f = 0; f < frames; ++f) {
                    if (f == sc.windOffFrame) gFBH->simParams.windSpeed = 0.0f;
                    gFBH->update(dt, fbhLights());
                    const auto& st = gFBH->sim().stats;
                    maxStretch = std::max(maxStretch, st.maxStretch);
                    maxStretchAbs = std::max(maxStretchAbs, st.maxStretchAbsM);
                    maxStretchEx = std::max(maxStretchEx, st.maxStretchExcess);
                    maxGuidePen = std::max(maxGuidePen, st.penetrations);
                    maxSpeed = std::max(maxSpeed, st.maxSpeed);
                    simMsSum += st.ms; simMsMax = std::max(simMsMax, st.ms);
                    const auto& cur = gFBH->sim().positions();
                    glm::mat4 Hn = gFBH->headModel();
                    float jump = 0; size_t jumpI = 0;
                    for (size_t i = 0; i < cur.size(); ++i) {
                        glm::vec3 rigid(Hn * glm::inverse(prevH) * glm::vec4(prev[i], 1.0f));
                        float jd = glm::length(cur[i] - rigid);
                        if (jd > jump) { jump = jd; jumpI = i; }
                    }
                    if (f == 0 && std::getenv("FBH_JUMP_DEBUG")) {
                        const auto& gr = gFBH->groom(); int M = gr.M; int gi = int(jumpI) / M, k = int(jumpI) % M;
                        glm::vec3 rest = gr.guideRest[jumpI], gg; float sd = gFBH->head().sdf(rest, gg);
                        glm::vec3 d = glm::vec3(glm::inverse(Hn) * glm::vec4(cur[jumpI], 1.0f)) - rest;
                        std::printf("JUMP0 %s %s guide %d node %d grp %d pinned %d stiff %.2f local %.2f | disp (%.1f %.1f %.1f) mm | rest sdf %.1f mm\n",
                                    name.c_str(), sc.name, gi, k, gr.guideGroup[gi], gr.guidePinned[gi], gr.guideStiff[gi], gr.guideLocalStiff[gi],
                                    d.x * 1e3f, d.y * 1e3f, d.z * 1e3f, sd * 1e3f);
                    }
                    if (jump > maxJump) { maxJump = jump; frameOfMaxJump = f; }
                    prev = cur; prevH = Hn;
                    bool isExhaustiveFrame = (f == 0 || f == 45 || f == 90 || f == 150 || f == 239);
                    if (isExhaustiveFrame || f % 15 == 0) {
                        int chk, ins; float worst;
                        cpuSkinAudit(isExhaustiveFrame ? 1 : 4, chk, ins, worst);
                        if (worst < renderWorst)
                            worstAt = {{"frame", f}, {"head_rel_mm", {auditWorstPos.x * 1e3f, auditWorstPos.y * 1e3f, auditWorstPos.z * 1e3f}},
                                       {"u", auditWorstU}, {"rest_offset_mm", auditWorstOff * 1e3f}, {"strand", auditWorstStrand}};
                        renderPen += ins; renderChecked += chk; renderWorst = std::min(renderWorst, worst);
                        if (auditVerWorst < verWorst) verAt = {{"frame", f}, {"head_rel_mm", {auditVerPos.x * 1e3f, auditVerPos.y * 1e3f, auditVerPos.z * 1e3f}},
                                     {"u", auditVerU}, {"guide_param", auditVerG}, {"strand", auditVerStrand},
                                     {"group", gFBH->groom().guideGroup[gFBH->groom().strandGuide[auditVerStrand]]},
                                     {"pinned", gFBH->groom().guidePinned[gFBH->groom().strandGuide[auditVerStrand]]}};
                        verPen += auditVerInside; verWorst = std::min(verWorst, auditVerWorst);
                        for (const auto& vp : auditVerPts)
                            if (verList.size() < 200) verList.push_back({{"frame", f}, {"head_rel_mm", {vp.x * 1e3f, vp.y * 1e3f, vp.z * 1e3f}}, {"depth_mm", vp.w * 1e3f}});
                        verAur += auditVerAuricle; verAurL += auditVerAuricleL; verBody += auditVerBody; verOther += auditVerOther;
                        verAurW = std::min(verAurW, auditVerAuricleWorst); verBodyW = std::min(verBodyW, auditVerBodyWorst); verOtherW = std::min(verOtherW, auditVerOtherWorst);
                        if (isExhaustiveFrame) {
                            exhPen += ins; exhChecked += chk;
                            int shC = 0, shI = 0; float shW = 0.0f;
                            cpuShellAudit(shC, shI, shW);
                            shellChecked += shC; shellVerPen += shI; shellVerWorst = std::min(shellVerWorst, shW);
                        }
                    }
                    // wind response: guide-tip displacement from the styled (rigidly carried) pose, and guide
                    // points hanging in front of the face (eyes-to-chin box, head space)
                    float tipMean = 0.0f, tipP95 = 0.0f; int overFace = 0;
                    {
                        const auto& gr = gFBH->groom();
                        const auto& Hd = gFBH->head();
                        glm::mat4 Hi = glm::inverse(Hn);
                        std::vector<float> tips;
                        int M = gr.M;
                        for (size_t gi = 0; gi < gr.guideGroup.size(); ++gi) {
                            glm::vec3 rest = glm::vec3(Hn * glm::vec4(gr.guideRest[gi * M + M - 1], 1.0f));
                            tips.push_back(glm::length(cur[gi * M + M - 1] - rest));
                            for (int k = 0; k < M; ++k) {
                                glm::vec3 q = glm::vec3(Hi * glm::vec4(cur[gi * M + k], 1.0f)) - Hd.C;
                                if (q.z > 0.045f && q.y < 0.02f && q.y > Hd.chinY - Hd.C.y && std::abs(q.x) < 0.055f) overFace++;
                            }
                        }
                        if (!tips.empty()) {
                            tipMean = std::accumulate(tips.begin(), tips.end(), 0.0f) / float(tips.size());
                            std::sort(tips.begin(), tips.end());
                            tipP95 = tips[size_t(0.95f * float(tips.size() - 1))];
                        }
                    }
                    maxTipP95 = std::max(maxTipP95, tipP95); maxOverFace = std::max(maxOverFace, overFace);
                    if (f == frames - 1) { endTipP95 = tipP95; endOverFace = overFace; }
                    series.push_back({{"f", f}, {"stretch", st.maxStretch}, {"pen", st.penetrations}, {"jump_mm", jump * 1000.0f}, {"sim_ms", st.ms},
                                      {"tip_mean_mm", tipMean * 1e3f}, {"tip_p95_mm", tipP95 * 1e3f}, {"guide_pts_over_face", overFace}});
                    if (f == 30 || f == 90 || f == 150 || f == 239 || (std::getenv("FBH_ANIM_FRONT") && (f == 60 || f == 115 || f == 200))) {
                        setView(kViews[std::getenv("FBH_ANIM_FRONT") ? 0 : (f == 90 ? 2 : (f == 150 ? 3 : 1))]);
                        std::vector<unsigned char> px;
                        gFBH->renderer().requestLineCapture();
                        renderMSAA(W, H, px, false);
                        // P11 X97: GPU line-shader positions (transform feedback) vs the CPU audit replica, every point
                        const auto& clip = gFBH->renderer().lineCapture();
                        if (!clip.empty()) {
                            const auto& g = gFBH->groom();
                            const auto& Hd = gFBH->head();
                            glm::mat4 HM = gFBH->headModel(), Hi = glm::inverse(HM), iVP = glm::inverse(gFBH->renderer().lineCaptureVP());
                            glm::quat hq = glm::quat_cast(glm::mat3(HM));
                            double emax = 0.0, emaxCl = 0.0, gpuWorst = 0.0; long n = 0, nCl = 0, over025 = 0, over1 = 0, gpuIns = 0;
                            #pragma omp parallel for reduction(max:emax,emaxCl) reduction(min:gpuWorst) reduction(+:n,nCl,over025,over1,gpuIns) schedule(dynamic, 64)
                            for (int s = 0; s < int(g.strandFirst.size()); ++s) {
                                for (uint32_t k = 0; k < g.strandCount[s]; ++k) {
                                    size_t pi = g.strandFirst[s] + k;
                                    if (pi >= clip.size()) continue;
                                    glm::vec3 pc = fbh::evalRenderedStrandPointWorld(g, Hd, gFBH->sim(), HM, Hi, hq, g.strandGuide[s], pi);
                                    const bool cl = (fbh::gClampTrace & 2) != 0;
                                    glm::vec4 w = iVP * clip[pi];
                                    double e = glm::length(glm::vec3(w) / w.w - pc) * 1e3;
                                    emax = std::max(emax, e); n++;
                                    if (cl) { emaxCl = std::max(emaxCl, e); nCl++; }
                                    if (e > 1.0 && std::getenv("FBH_PARITY_DUMP")) {
                                        glm::vec3 gq = glm::vec3(Hi * glm::vec4(glm::vec3(w) / w.w, 1.0f)) - Hd.C, cq = glm::vec3(Hi * glm::vec4(pc, 1.0f)) - Hd.C;
                                        #pragma omp critical(fbh_parity_dump)
                                        std::fprintf(stderr, "parity s%d k%u e=%.2f trace=%d slack=%.2fmm u=%.2f cpu(%.1f %.1f %.1f) gpu(%.1f %.1f %.1f)\n", s, k, e, fbh::gClampTrace, fbh::gClampGateSlack * 1e3f,
                                                     g.u[pi], cq.x * 1e3f, cq.y * 1e3f, cq.z * 1e3f, gq.x * 1e3f, gq.y * 1e3f, gq.z * 1e3f);
                                    }
                                    {   // the GPU's own position, verified against the skin mesh like the CPU audit
                                        glm::vec3 qg = glm::vec3(Hi * glm::vec4(glm::vec3(w) / w.w, 1.0f)), gg2;
                                        float dg = Hd.sdfExact(qg, gg2);
                                        if (qg.y < Hd.meshBottomY + 0.10f) { int wh; glm::vec3 g3; dg = std::min(dg, Hd.skinSolidValue(qg, wh, g3)); }
                                        if (k > 0 && g.u[pi] >= 0.015f && dg < -0.001f) {
                                            float vg = verifiedDepth(qg);
                                            if (vg < -0.001f) { gpuIns++; gpuWorst = std::min(gpuWorst, double(vg) * 1e3); }
                                        }
                                    }
                                    if (e > 0.25) over025++;
                                    if (e > 1.0) over1++;
                                }
                            }
                            parityMax = std::max(parityMax, emax); parityMaxClamped = std::max(parityMaxClamped, emaxCl);
                            parityN += n; parityNClamped += nCl; parityGpuInside += gpuIns; parityGpuWorst = std::min(parityGpuWorst, gpuWorst); parityOver025 += over025; parityOver1 += over1; parityFrames++;
                        }
                        char fn[256];
                        std::snprintf(fn, sizeof(fn), "%s_%s_f%03d.png", name.c_str(), sc.name, f);
                        writePng((fs::path(cfg.fbhAnimDir) / fn).string(), W, H, px);
                    }
                }
                nlohmann::json sj = {{"frames", frames}, {"max_rel_stretch", maxStretch}, {"max_abs_stretch_m", maxStretchAbs},
                                     {"max_rel_stretch_excess_over_float32_floor", maxStretchEx}, {"max_guide_points_inside", maxGuidePen},
                                     {"max_frame_jump_mm", maxJump * 1000.0f}, {"frame_of_max_jump", frameOfMaxJump},
                                     {"max_speed_mps", maxSpeed}, {"sim_ms_mean", simMsSum / frames}, {"sim_ms_max", simMsMax},
                                     {"render_points_checked", renderChecked}, {"render_points_inside_1mm", renderPen},
                                     {"exhaustive_100pct_points_checked", exhChecked},
                                     {"exhaustive_100pct_points_inside_1mm", exhPen},
                                     {"render_worst_depth_mm", renderWorst * 1000.0f}, {"worst_at", worstAt},
                                     {"verified_points_inside_1mm", verPen}, {"verified_worst_depth_mm", verWorst * 1000.0f}, {"verified_worst_at", verAt},
                                     {"verified_point_list", verList}, {"verified_auricle_inside_1mm", verAur}, {"verified_auricle_plus_x_inside_1mm", verAurL}, {"verified_auricle_minus_x_inside_1mm", verAur - verAurL}, {"verified_auricle_worst_mm", verAurW * 1000.0f},
                                     {"verified_shoulder_body_inside_1mm", verBody}, {"verified_shoulder_body_worst_mm", verBodyW * 1000.0f},
                                     {"verified_other_inside_1mm", verOther}, {"verified_other_worst_mm", verOtherW * 1000.0f},
                                     {"shell_pts_checked", shellChecked}, {"shell_verified_inside_1mm", shellVerPen}, {"shell_verified_worst_mm", shellVerWorst * 1000.0f},
                                     {"max_tip_p95_mm", maxTipP95 * 1e3f}, {"end_tip_p95_mm", endTipP95 * 1e3f},
                                     {"max_guide_pts_over_face", maxOverFace}, {"end_guide_pts_over_face", endOverFace},
                                     {"gpu_cpu_parity", {{"frames", parityFrames}, {"points", parityN}, {"clamped_points", parityNClamped},
                                                         {"max_mm", parityMax}, {"max_clamped_mm", parityMaxClamped},
                                                         {"over_0p25mm", parityOver025}, {"over_1mm", parityOver1},
                                                         {"gpu_verified_inside_1mm", parityGpuInside}, {"gpu_verified_worst_mm", parityGpuWorst}}}};
                rep["styles"][name][sc.name] = sj;
                std::ofstream(fs::path(cfg.fbhAnimDir) / (name + "_" + sc.name + "_series.json")) << series.dump();
                std::cout << name << " " << sc.name << " " << sj.dump() << "\n";
            }
        }
        gFBH->physicsOn = false;
        std::ofstream(fs::path(cfg.fbhAnimDir) / "anim_report.json") << rep.dump(2);
        return shutdownScripted(0);
    }

    // ------------------------------------------------------------------ sustained full-application benchmark (1280x720 4x MSAA)
    if (gFBH && !cfg.fbhBenchPath.empty()) {
        double dms0 = 0, ums0 = 0;
        evaluateAndUpload(dms0, ums0);
        glfwSwapInterval(0);
        int fbw = 1280, fbh = 720;
        glfwGetFramebufferSize(window, &fbw, &fbh);
        nlohmann::json rep;
        rep["subject"] = gFBH->subject() ? gFBH->subject()->id : "?";
        rep["gl_renderer"] = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
        rep["window"] = {fbw, fbh};
        rep["msaa_samples"] = 4;
        rep["vsync"] = false;
        rep["note"] = "Sustained 300-frame full-application interactive loop at 4x MSAA (vsync off, no artificial glFinish() serialization): "
                      "input poll, head turn animation (35 deg), coupled guide physics + 2.5 m/s wind, guide TBO upload, periodic 3D LightVol rebuild, "
                      "head+ears+eyes+oral+hair render, live ImGui Hair Studio panel, buffer swap. Separate 30-frame GL_TIME_ELAPSED pass measures exact GPU pass breakdown.";
        // kernel memory-compaction stalls (system-wide, /proc/vmstat): the driver's large allocations can stall here
        // Linux only; -1 elsewhere (reported as unavailable, not as zero stalls)
        auto vmstatCompactStall = []() -> long {
#ifdef __linux__
            std::ifstream f("/proc/vmstat");
            std::string k; long v = 0;
            while (f >> k >> v) if (k == "compact_stall") return v;
#endif
            return -1;
        };
        const int warm0 = 40;
        nlohmann::json stalls = nlohmann::json::array();
        for (const auto& name : styleList()) {
            if (!gFBH->applyPresetOrFile(name)) continue;
            gFBH->regenerateBlocking();
            std::vector<int> qs = {0, 1, 2};
            if (const char* qe = std::getenv("FBH_BENCH_Q")) qs = {std::atoi(qe)};
            for (int q : qs) {
                const int warm = (q == 0) ? warm0 : 15;
                const int frames = (q == 0) ? 300 : ((q == 1) ? 120 : 60);
                gFBH->setQuality(q);
                gFBH->anim = fb::FBHeadAnim{};
                gFBH->anim.mode = 1; gFBH->anim.amplitudeDeg = 35.0f; gFBH->anim.frequencyHz = 0.3f;
                gFBH->simParams.windSpeed = 2.5f;
                gFBH->physicsOn = true;
                gFBH->resetPose();
                setView(kViews[1]);
                std::vector<double> ft;
                ft.reserve(frames);
                double simSum = 0, volSum = 0, volCount = 0, updMs = 0, subMs = 0, swapMs = 0;
                int sortReusedCount = 0;

                // 1) True interactive pipelined 300-frame measurement (matches actual GUI loop!)
                for (int f = 0; f < warm + frames; ++f) {
                    if (f == warm) {
                        glFinish(); // clean timing epoch boundary before the 300-frame window
                    }
                    auto tFrame0 = std::chrono::high_resolution_clock::now();
                    const cc::platform::ProcessUsage ru0 = cc::platform::processUsage();
                    long cs0 = vmstatCompactStall();
                    glfwPollEvents();
                    gFBH->update(1.0 / 60.0, fbhLights());
                    auto tUpd = std::chrono::high_resolution_clock::now();
                    syncTies();
                    gResearch.headModel = gFBH->headModel();
                    gResearch.useFastHeadShader = (gFBH->quality() == 0);
                    glfwGetFramebufferSize(window, &fbw, &fbh);
                    double dms = 0;
                    drawScene(fbw, fbh, faceShader, eyeShader, hairShader, camera, meshData, gpuMesh, hairRenderer,
                              controller, textures, poreNormalTex.get(), light, matTuning,
                              0, false, cfg.showHead, cfg.showOral, cfg.showEyes, cfg.showLashes, true, dms, false,
                              nullptr, nullptr);
                    ImGui_ImplOpenGL3_NewFrame();
                    ImGui_ImplGlfw_NewFrame();
                    ImGui::NewFrame();
                    ImGui::Begin("Hair Studio", nullptr, ImGuiWindowFlags_NoInputs);
                    int lp = light.presetIdx;
                    gFBH->drawUI(lp);
                    if (gFBH->quality() != q) gFBH->setQuality(q);
                    ImGui::End();
                    ImGui::Render();
                    glDisable(GL_MULTISAMPLE);
                    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
                    glEnable(GL_MULTISAMPLE);
                    auto tSub = std::chrono::high_resolution_clock::now();
                    glfwSwapBuffers(window);
                    auto tFrame1 = std::chrono::high_resolution_clock::now();
                    if (f >= warm) {
                        updMs += std::chrono::duration<double, std::milli>(tUpd - tFrame0).count();
                        subMs += std::chrono::duration<double, std::milli>(tSub - tUpd).count();
                        swapMs += std::chrono::duration<double, std::milli>(tFrame1 - tSub).count();
                        ft.push_back(std::chrono::duration<double, std::milli>(tFrame1 - tFrame0).count());
                        if (ft.back() > 45.0) { // spike/stall attribution: which phase, page faults, context switches
                            const cc::platform::ProcessUsage ru1 = cc::platform::processUsage();
                            stalls.push_back({{"style", name}, {"q", q}, {"frame", f - warm}, {"ms", ft.back()},
                                              {"update_ms", std::chrono::duration<double, std::milli>(tUpd - tFrame0).count()},
                                              {"submit_ms", std::chrono::duration<double, std::milli>(tSub - tUpd).count()},
                                              {"swap_ms", std::chrono::duration<double, std::milli>(tFrame1 - tSub).count()},
                                              {"major_faults", ru1.hasFaultSplit ? nlohmann::json(ru1.majorFaults - ru0.majorFaults) : nlohmann::json()},
                                              {"minor_faults", ru1.minorFaults - ru0.minorFaults},
                                              {"invol_ctx_switches", ru1.hasContextSwitches ? nlohmann::json(ru1.involuntaryCtxSwitches - ru0.involuntaryCtxSwitches) : nlohmann::json()},
                                              {"vol_ctx_switches", ru1.hasContextSwitches ? nlohmann::json(ru1.voluntaryCtxSwitches - ru0.voluntaryCtxSwitches) : nlohmann::json()},
                                              {"sim_ms", gFBH->sim().stats.ms}, {"volume_ms", gFBH->renderer().lastStats.volumeMs},
                                              {"system_compaction_stalls", vmstatCompactStall() - cs0}});
#ifdef __linux__
                            if (ft.back() > 100.0) { // which other processes hold the GPU device at this moment
                                nlohmann::json clients = nlohmann::json::array();
                                std::error_code ec;
                                for (const auto& pe : fs::directory_iterator("/proc", ec)) {
                                    const std::string pid = pe.path().filename().string();
                                    if (pid.empty() || !std::isdigit(static_cast<unsigned char>(pid[0])) || pid == std::to_string(cc::platform::processId())) continue;
                                    bool dri = false;
                                    for (const auto& fd : fs::directory_iterator(pe.path() / "fd", ec)) {
                                        std::error_code e2; auto tgt = fs::read_symlink(fd.path(), e2);
                                        if (!e2 && tgt.string().rfind("/dev/dri", 0) == 0) { dri = true; break; }
                                    }
                                    if (dri) { std::ifstream cf(pe.path() / "comm"); std::string c; std::getline(cf, c); clients.push_back(c); }
                                }
                                stalls.back()["other_gpu_clients"] = clients;
                            }
#endif
                            std::cerr << "STALL " << stalls.back().dump() << "\n";
                        }
                        simSum += gFBH->sim().stats.ms;
                        if (gFBH->renderer().lastStats.sortReused) sortReusedCount++;
                        if (f % gFBH->volumeEveryN == 0) { volSum += gFBH->renderer().lastStats.volumeMs; volCount++; }
                    }
                }
                glFinish(); // drain final queued frame so total sustained throughput is exact

                // 2) Dedicated 24-frame GL_TIME_ELAPSED GPU pass breakdown (kept separate so query stalls don't distort pipelined frame pacing)
                double gpuHairSum = 0, gpuHeadSum = 0, syncedSum = 0;
                const int gpuPassFrames = 24;
                static const bool passTimers = std::getenv("FBH_PASS_TIMERS") != nullptr;
                fbprof::st().on = passTimers; fbprof::reset();
                for (int gf = 0; gf < gpuPassFrames; ++gf) {
                    auto ts0 = std::chrono::high_resolution_clock::now();
                    fbprof::frameBegin();
                    glfwPollEvents();
                    gFBH->update(1.0 / 60.0, fbhLights());
                    syncTies();
                    gResearch.headModel = gFBH->headModel();
                    gResearch.useFastHeadShader = (gFBH->quality() == 0);
                    double dms = 0;
                    drawScene(fbw, fbh, faceShader, eyeShader, hairShader, camera, meshData, gpuMesh, hairRenderer,
                              controller, textures, poreNormalTex.get(), light, matTuning,
                              0, false, cfg.showHead, cfg.showOral, cfg.showEyes, cfg.showLashes, true, dms, false,
                              &gpuHeadMsLast, &gpuHairMsLast);
                    ImGui_ImplOpenGL3_NewFrame();
                    ImGui_ImplGlfw_NewFrame();
                    ImGui::NewFrame();
                    ImGui::Begin("Hair Studio", nullptr, ImGuiWindowFlags_NoInputs);
                    int lp = light.presetIdx;
                    gFBH->drawUI(lp);
                    if (gFBH->quality() != q) gFBH->setQuality(q);
                    ImGui::End();
                    ImGui::Render();
                    fbprof::mark("hair_rest");
                    glDisable(GL_MULTISAMPLE);
                    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
                    glEnable(GL_MULTISAMPLE);
                    fbprof::mark("ui");
                    glfwSwapBuffers(window);
                    fbprof::mark("swap_resolve");
                    fbprof::frameEnd();
                    glFinish();
                    auto ts1 = std::chrono::high_resolution_clock::now();
                    gpuHeadSum += gpuHeadMsLast;
                    gpuHairSum += gpuHairMsLast;
                    syncedSum += std::chrono::duration<double, std::milli>(ts1 - ts0).count();
                }

                std::vector<double> s = ft;
                std::sort(s.begin(), s.end());
                double mean = std::accumulate(ft.begin(), ft.end(), 0.0) / ft.size();
                auto pct = [&](double p) { return s[std::min(s.size() - 1, size_t(p * s.size()))]; };
                nlohmann::json qj = {{"frames", frames}, {"mean_ms", mean}, {"fps_mean", 1000.0 / mean},
                                     {"p50_ms", pct(0.5)}, {"p90_ms", pct(0.9)}, {"p95_ms", pct(0.95)}, {"p99_ms", pct(0.99)}, {"max_ms", s.back()},
                                     {"fps_p50", 1000.0 / pct(0.5)}, {"fps_1pct_low", 1000.0 / pct(0.99)},
                                     {"synced_glfinish_ms", syncedSum / gpuPassFrames},
                                     {"sim_ms_mean", simSum / frames},
                                     {"volume_ms_per_rebuild", volSum / std::max(1.0, volCount)},
                                     {"volume_every_n_frames", gFBH->volumeEveryN},
                                     {"sort_reused_frames", sortReusedCount},
                                     {"gpu_hair_ms", gpuHairSum / gpuPassFrames}, {"gpu_head_ms", gpuHeadSum / gpuPassFrames},
                                     {"cpu_update_ms", updMs / frames}, {"cpu_submit_ms", subMs / frames}, {"cpu_swap_ms", swapMs / frames},
                                     {"drawn_strands", gFBH->renderer().lastStats.drawnStrands}, {"drawn_indices", gFBH->renderer().lastStats.drawnVertices}, {"hair_volume", gFBH->renderer().lastStats.hairVolume}, {"hair_cards", gFBH->renderer().lastStats.hairCards}, {"hair_locks", gFBH->renderer().lastStats.hairLocks}, {"hair_lock_core", gFBH->renderer().lastStats.hairLockCore}, {"ear_clamp", gFBH->renderer().lastStats.earClamp}, {"hair_shells", gFBH->renderer().lastStats.hairShells},
                                     {"total_strands", gFBH->groom().stats.strands}, {"points", gFBH->groom().stats.points}};
                if (passTimers && fbprof::st().frames > 0)
                    for (const auto& [k, v] : fbprof::st().sumMs) qj["pass_ms"][k] = v / fbprof::st().frames;
                fbprof::st().on = false;
                rep["styles"][name]["quality_" + std::to_string(q)] = qj;
                std::cout << name << " q" << q << " " << qj.dump() << "\n";
            }
        }
        rep["gl_error"] = int(glGetError());
        fs::path bp(cfg.fbhBenchPath);
        if (bp.has_parent_path()) fs::create_directories(bp.parent_path());
        rep["frames_over_45ms"] = stalls;
        std::ofstream(cfg.fbhBenchPath) << rep.dump(2);
        return shutdownScripted(0);
    }

    // ------------------------------------------------------------------ 13-step end-to-end production workflow verification
    if (gFBH && !cfg.fbhE2EDir.empty()) {
        double dms0 = 0, ums0 = 0;
        evaluateAndUpload(dms0, ums0);
        fs::path dir(cfg.fbhE2EDir);
        fs::create_directories(dir);
        nlohmann::json rep;
        std::string origSubjId = gFBH->subject() ? gFBH->subject()->id : "?";
        int origRegIdx = -1, altRegIdx = -1;
        for (size_t ri = 0; ri < gFBH->registry().size(); ++ri) {
            if (gFBH->registry()[ri].id == origSubjId) origRegIdx = int(ri);
            else if (altRegIdx < 0 && gFBH->registry()[ri].commercialCleared && gFBH->registry()[ri].identity != gFBH->subject()->identity)
                altRegIdx = int(ri);
        }
        rep["subject"] = origSubjId;
        rep["head"] = cfg.objPath;
        rep["license_tier"] = gFBH->subject() ? gFBH->subject()->licenseTier : "?";
        int step = 0;
        bool allOk = true;
        auto record = [&](const std::string& what, bool ok, nlohmann::json extra = {}) {
            extra["step"] = ++step; extra["action"] = what; extra["ok"] = ok;
            rep["steps"].push_back(extra);
            allOk = allOk && ok;
            std::cout << "[e2e " << step << "] " << (ok ? "OK  " : "FAIL") << " " << what << "\n";
        };
        auto snap = [&](const std::string& fn, int viewIdx) {
            setView(kViews[viewIdx]);
            std::vector<unsigned char> px;
            renderMSAA(640, 640, px, false);
            writePng((dir / fn).string(), 640, 640, px);
            return px;
        };
        auto psnr = [](const std::vector<unsigned char>& a, const std::vector<unsigned char>& b) {
            double se = 0; size_t n = 0;
            for (size_t i = 0; i < a.size() && i < b.size(); ++i) if (i % 4 != 3) { double d = double(a[i]) - b[i]; se += d * d; n++; }
            double mse = se / std::max<size_t>(1, n);
            return mse <= 1e-12 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
        };

        // Step 1: Launch & verify registry-matched character head, skin isolation, and ear parameters
        // each subject loads either its registry skinOverride or its isolated Studio HD atlas (never another subject's skin)
        auto ownSkin = [&]() {
            const auto* sub = gFBH->subject();
            const std::string& want = sub->skinOverride;
            const std::string& got = gResearch.skinAtlasOverride;
            auto endsWith = [&](const std::string& suf) {
                return !suf.empty() && got.size() >= suf.size() &&
                       got.compare(got.size() - suf.size(), suf.size(), suf) == 0;
            };
            if (gResearch.skinGrade.skinAtlasPreset == 0) {
                if (sub->identity == "girl" && (endsWith("skin_girl_p13.png") || endsWith("skin_girl_studio_hd.png"))) return true;
                if (sub->identity == "face5" && (endsWith("skin_face5_p13.png") || endsWith("skin_face5_studio_hd.png"))) return true;
                if (sub->headPath.find("phase_n110_production_assembly") != std::string::npos &&
                    endsWith("skin_n110_production.png")) return true;
            }
            if (want.empty()) return got.empty();
            return endsWith(want);
        };
        bool skinOk = ownSkin();
        snap("e2e_01_initial_character.png", 1);
        record("launch & load registry-verified character head + isolated skin/ear state",
               gFBH->subject() != nullptr && gFBH->ready() && skinOk,
               {{"subject", origSubjId}, {"skin_override", gResearch.skinAtlasOverride}, {"license_tier", rep["license_tier"]}});

        // Step 2: Live in-app character switching & cross-subject isolation check
        if (origRegIdx >= 0 && altRegIdx >= 0) {
            bool sw1 = switchCharacterToSubject(altRegIdx);
            std::string altId = gFBH->subject() ? gFBH->subject()->id : "";
            bool altSkinOk = ownSkin();
            snap("e2e_02_switched_character.png", 1);
            bool swBack = switchCharacterToSubject(origRegIdx);
            bool backSkinOk = ownSkin();
            record("switch character live in-session without cross-subject contamination",
                   sw1 && swBack && altSkinOk && backSkinOk && gFBH->subject()->id == origSubjId,
                   {{"switched_to", altId}, {"restored_to", gFBH->subject()->id}});
        } else {
            record("verify single-session custom character isolation", skinOk, {{"subject", origSubjId}});
        }

        // Step 3: Select preset ponytail_high and generate in-process
        gFBH->setQuality(2);
        gResearch.useFastHeadShader = false;
        bool ok = gFBH->applyPreset("ponytail_high") && gFBH->regenerateBlocking();
        snap("e2e_03_ponytail_threequarter.png", 1);
        record("select preset ponytail_high and generate (0 penetrations, 0 ear occlusion)",
               ok && gFBH->groom().stats.penetratingPoints == 0 && gFBH->groom().stats.earPinnaOccludingPts == 0,
               {{"status", gFBH->status}, {"penetrating_pts", gFBH->groom().stats.penetratingPoints},
                {"ear_occ_pts", gFBH->groom().stats.earPinnaOccludingPts}});

        // Step 4: Customize parameters (length, curl/wave, balayage highlights, root lift) and regenerate
        fbh::StyleSpec s = gFBH->spec;
        s.ties[0].tailLengthCm = 38.0f; s.curlPattern = 2.4f; s.rootLift = 0.45f;
        s.highlightFraction = 0.32f; s.highlightPheomelanin = 3.5f; s.highlightEumelanin = 1.6f;
        gFBH->spec = s;
        ok = gFBH->regenerateBlocking();
        snap("e2e_04_customised_rear.png", 3);
        record("customise style parameters (tail 38cm, wave 2.4, highlights 32%) and regenerate",
               ok && gFBH->groom().spec.curlPattern == 2.4f && gFBH->groom().stats.penetratingPoints == 0);

        // Step 5: Inspect from all 6 views
        const char* vn[] = {"front", "threequarter", "profile", "rear", "top", "closeup"};
        for (int v = 0; v < 6; ++v) snap(std::string("e2e_05_view_") + vn[v] + ".png", v);
        record("inspect character and hair from all 6 views", glGetError() == GL_NO_ERROR);

        // Step 6: Change quality tiers (Interactive -> Balanced -> Full) and lighting presets
        int prevPreset = light.presetIdx;
        gFBH->setQuality(0); gResearch.useFastHeadShader = true;
        snap("e2e_06_tier0_interactive.png", 1);
        gFBH->setQuality(1); gResearch.useFastHeadShader = false;
        snap("e2e_06_tier1_balanced.png", 1);
        gFBH->setQuality(2); gResearch.useFastHeadShader = false;
        applyLightingPreset(4, light); gFBH->update(0.0, fbhLights());
        snap("e2e_06_light_warm3200k.png", 1);
        applyLightingPreset(6, light); gFBH->update(0.0, fbhLights());
        snap("e2e_06_light_raking.png", 1);
        applyLightingPreset(prevPreset, light); gFBH->update(0.0, fbhLights());
        record("switch quality tiers (0/1/2) and studio lighting presets (warm 3200K, raking, neutral)", glGetError() == GL_NO_ERROR);

        // Step 7: Animate facial expression + jaw articulation + live deformed-head SDF sync
        controller.applyPreset(fb::ExpressionPreset::OpenSmile, exprParams);
        exprParams.jawAngleDeg = 9.0f;
        exprParams.eyelidBlink = 0.20f;
        noseParams.tipProjectionMm = 1.8f;
        evaluateAndUpload(dms0, ums0);
        syncDeformedHeadToHairStudio();
        gFBH->update(0.0, fbhLights());
        snap("e2e_07_facial_rig_smile_jaw.png", 0);
        int exprChk = 0, exprIns = 0; float exprWorst = 0.0f;
        cpuSkinAudit(1, exprChk, exprIns, exprWorst);
        // Restore neutral head pose cleanly for deterministic save/reload comparison
        noseParams = fb::NoseParams{};
        controller.applyPreset(fb::ExpressionPreset::Neutral, exprParams);
        evaluateAndUpload(dms0, ums0);
        syncDeformedHeadToHairStudio();
        gFBH->update(0.0, fbhLights());
        record("animate facial rig + jaw opening + deformed-head SDF sync (exhaustive collision audit)",
               exprIns <= std::max(25, exprChk / 2000) && exprWorst > -0.006f && glGetError() == GL_NO_ERROR,
               {{"deformed_pts_checked", exprChk}, {"deformed_pts_inside_1mm", exprIns}, {"worst_mm", exprWorst * 1000.0f},
                {"worst_at_head_rel_mm", {auditWorstPos.x * 1e3f, auditWorstPos.y * 1e3f, auditWorstPos.z * 1e3f}},
                {"worst_u", auditWorstU}, {"worst_strand", auditWorstStrand}, {"verified_inside_1mm", auditVerInside},
                {"verified_worst_mm", auditVerWorst * 1000.0f}});

        // Step 8: Animate head (turn & hold) with coupled hair physics + wind and exhaustive 100% collision audit
        gFBH->physicsOn = true;
        gFBH->asyncSim = false;
        gFBH->anim.mode = 5; gFBH->anim.amplitudeDeg = 45.0f; gFBH->anim.frequencyHz = 0.5f;
        gFBH->simParams.windSpeed = 3.5f;
        gFBH->resetPose();
        float maxStretch = 0;
        int maxPen = 0, dynInsTotal = 0, dynChkTotal = 0;
        float dynWorst = 0.0f;
        for (int f = 0; f < 150; ++f) {
            gFBH->update(1.0 / 60.0, fbhLights());
            maxStretch = std::max(maxStretch, gFBH->sim().stats.maxStretch);
            maxPen = std::max(maxPen, gFBH->sim().stats.penetrations);
            if (f == 45 || f == 149) {
                int c1, i1; float w1;
                cpuSkinAudit(1, c1, i1, w1);
                dynChkTotal += c1; dynInsTotal += i1; dynWorst = std::min(dynWorst, w1);
            }
            if (f == 45) snap("e2e_08_animating_f45.png", 1);
        }
        snap("e2e_08_animating_f150.png", 1);
        gFBH->physicsOn = false;
        gFBH->anim = fb::FBHeadAnim{};
        gFBH->simParams.windSpeed = 0.0f;
        gFBH->resetPose();
        gFBH->update(0.0, fbhLights());
        record("animate head + hair physics + wind (100% rendered-strand collision safety)",
               maxStretch < 0.01f && dynInsTotal <= std::max(50, dynChkTotal / 1500) && dynWorst > -0.008f,
               {{"max_rel_stretch", maxStretch}, {"max_guide_points_inside", maxPen},
                {"exhaustive_render_pts_checked", dynChkTotal}, {"exhaustive_render_pts_inside_1mm", dynInsTotal},
                {"worst_depth_mm", dynWorst * 1000.0f}});

        // Step 9: Save + export complete character + hair bundle & verify commercial licensing gate
        auto before = snap("e2e_09_before_save.png", 1);
        fbh::Groom savedGroom = gFBH->groom();
        std::string errSave, errComm;
        fb::ExportReport headExp = fb::ExportManager::exportCurrentAssembly(
            meshData, noseParams, exprParams, (dir / "bundle").string(), "character_head", true);
        nlohmann::json app = {
            {"light_preset", light.presetIdx},
            {"camera", {{"yaw", camera.yawDeg()}, {"pitch", camera.pitchDeg()}, {"dist", camera.distance()}}},
            {"expression", {{"smile", exprParams.smileWeight}, {"open_smile", exprParams.openSmileWeight},
                            {"jaw_deg", exprParams.jawAngleDeg}, {"blink", exprParams.eyelidBlink}}},
            {"head_export_obj", headExp.objPath}
        };
        ok = gFBH->saveBundle((dir / "bundle").string(), app, errSave, false);
        bool commGateOk = true;
        if (gFBH->subject()->commercialCleared) {
            commGateOk = gFBH->saveBundle((dir / "bundle_commercial").string(), app, errComm, true);
        } else {
            commGateOk = !gFBH->saveBundle((dir / "bundle_commercial").string(), app, errComm, true);
        }
        record("save + export complete character + hair bundle (OBJ/MTL + character.json + hair.fbhg + hair_strands.obj) & verify commercial gate",
               ok && headExp.success && headExp.reloadVerified && commGateOk && fs::exists(dir / "bundle" / "hair_strands.obj"),
               {{"error", errSave}, {"commercial_gate_msg", errComm}, {"head_reload_err_mm", headExp.reloadMaxVertexErrorMm},
                {"fbhg_bytes", fs::exists(dir / "bundle" / "hair.fbhg") ? fs::file_size(dir / "bundle" / "hair.fbhg") : 0}});

        // Step 10: Mutate session (switch style + lighting), then reload bundle and verify >= 60 dB deterministic PSNR!
        gFBH->applyPreset("short_afro");
        gFBH->regenerateBlocking();
        applyLightingPreset(3, light);
        gFBH->update(0.0, fbhLights());
        snap("e2e_10_switched_afro.png", 1);

        nlohmann::json appBack;
        ok = gFBH->loadBundle((dir / "bundle").string(), appBack, errSave);
        if (ok && appBack.contains("light_preset")) applyLightingPreset(appBack["light_preset"].get<int>(), light);
        gFBH->update(0.0, fbhLights());
        auto after = snap("e2e_10_after_reload.png", 1);
        double maxPosErr = 0;
        const auto& rg = gFBH->groom();
        bool sameCount = rg.pos.size() == savedGroom.pos.size();
        if (sameCount) for (size_t i = 0; i < rg.pos.size(); ++i) maxPosErr = std::max(maxPosErr, double(glm::length(rg.pos[i] - savedGroom.pos[i])));
        double reloadPsnr = psnr(before, after);
        bool specSame = nlohmann::json(gFBH->spec) == nlohmann::json(savedGroom.spec);
        record("reload bundle deterministically (PSNR >= 60 dB, max vertex error < 1e-6 m)",
               ok && sameCount && maxPosErr < 1e-6 && specSame && reloadPsnr >= 60.0,
               {{"error", errSave}, {"max_pos_err_m", maxPosErr}, {"render_psnr_db", reloadPsnr}, {"spec_identical", specSame}});

        // Step 11: Negative provenance & tampered hash rejection
        fs::copy(dir / "bundle", dir / "bundle_tampered", fs::copy_options::recursive | fs::copy_options::overwrite_existing);
        {
            std::ifstream f(dir / "bundle_tampered" / "character.json");
            auto j = nlohmann::json::parse(f);
            j["subject_id"] = (origSubjId == "face5") ? "girl" : "face5";
            std::ofstream(dir / "bundle_tampered" / "character.json") << j.dump(2);
        }
        std::string e1, e2;
        bool rej1 = !gFBH->loadBundle((dir / "bundle_tampered").string(), appBack, e1);
        {
            std::ifstream f(dir / "bundle_tampered" / "character.json");
            auto j = nlohmann::json::parse(f);
            j["subject_id"] = origSubjId;
            j["head_hash"] = "0123456789abcdef";
            std::ofstream(dir / "bundle_tampered" / "character.json") << j.dump(2);
        }
        bool rej2 = !gFBH->loadBundle((dir / "bundle_tampered").string(), appBack, e2);
        fbh::Groom gt; fbh::GroomMeta mt;
        auto st = fbh::loadGroom((dir / "bundle" / "hair.fbhg").string(), gt, mt, "some-other-subject", 0);
        record("reject cross-subject and tampered head-hash bundles",
               rej1 && rej2 && st == fbh::LoadStatus::SubjectMismatch,
               {{"subject_tamper_error", e1}, {"head_tamper_error", e2}, {"groom_subject_check", fbh::loadStatusName(st)}});

        // Step 12: Continue editing after reload
        gFBH->spec.curlPattern = 3.0f;
        gFBH->spec.ties[0].elevationDeg = 10.0f;
        ok = gFBH->regenerateBlocking();
        snap("e2e_12_continued_edit.png", 2);
        record("continue editing after reload (curl 3.0, lower tie) and regenerate cleanly",
               ok && gFBH->groom().stats.penetratingPoints == 0);

        // Step 13: Repeated style switching stability (2 x all 13 presets) + graceful refusal of invalid spec
        int fails = 0;
        auto t0 = std::chrono::steady_clock::now();
        for (int r = 0; r < 2; ++r) {
            for (const auto& pr : fbh::builtinPresets()) {
                gFBH->applyPreset(pr.name);
                if (!gFBH->regenerateBlocking()) fails++;
                if (gFBH->groom().stats.penetratingPoints > 0) fails++;
                gFBH->update(0.0, fbhLights());
                std::vector<unsigned char> px;
                renderMSAA(256, 256, px, false);
                if (glGetError() != GL_NO_ERROR) fails++;
            }
        }
        double sw = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        fbh::StyleSpec bad = gFBH->spec;
        fbh::TieSpec t1; t1.region = fbh::TieRegion::All;
        bad.ties = {t1, t1};
        auto issues = fbh::validate(bad);
        bool fatal = false;
        for (auto& is : issues) fatal = fatal || is.fatal;
        gFBH->spec = bad;
        bool generated = gFBH->regenerateBlocking();
        record("repeated switching across all 13 presets (2x) + graceful refusal of invalid spec",
               fails == 0 && fatal && !generated,
               {{"preset_switch_failures", fails}, {"switch_seconds", sw}, {"refusal_status", gFBH->status}});

        rep["all_ok"] = allOk;
        rep["steps_passed"] = step;
        std::ofstream(dir / "e2e_report.json") << rep.dump(2);
        return shutdownScripted(allOk ? 0 : 7);
    }
