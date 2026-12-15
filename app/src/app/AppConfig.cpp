// Editor command line (split out of main.cpp; behaviour unchanged).
#include "cc/app/AppConfig.hpp"

#include "cc/assets/AssetResolver.hpp"
#include "cc/platform/Platform.hpp"
#include "cc/platform/ProjectPaths.hpp"

#include <algorithm>
#include <cstdio>
#include <iostream>

namespace fs = std::filesystem;

namespace cc::app {

std::string resolveExistingPath(const std::vector<std::string>& candidates) {
    for (const auto& c : candidates) {
        if (!c.empty() && fs::exists(c)) {
            return c;
        }
    }
    return "";
}

fb::CameraPreset parsePresetName(const std::string& s) {
    if (s == "left") return fb::CameraPreset::LeftProfile;
    if (s == "right") return fb::CameraPreset::RightProfile;
    if (s == "34" || s == "threequarter") return fb::CameraPreset::ThreeQuarter;
    if (s == "submental" || s == "nostrils") return fb::CameraPreset::SubmentalNostrils;
    if (s == "oral") return fb::CameraPreset::OralCloseUp;
    if (s == "nose") return fb::CameraPreset::NoseCloseUp;
    if (s == "back") return fb::CameraPreset::BackView;
    if (s == "top") return fb::CameraPreset::TopDown;
    if (s == "eyes") return fb::CameraPreset::EyesCloseUp;
    if (s == "lear") return fb::CameraPreset::LeftEarCloseUp;
    if (s == "rear") return fb::CameraPreset::RightEarCloseUp;
    if (s == "photo_front") return fb::CameraPreset::PhotoFront;
    if (s == "photo_left") return fb::CameraPreset::PhotoLeftProfile;
    if (s == "photo_right") return fb::CameraPreset::PhotoRightProfile;
    if (s == "photo_back") return fb::CameraPreset::PhotoBack;
    if (s == "front_legacy") return fb::CameraPreset::FrontLegacyN18;
    if (s == "lear_oblique") return fb::CameraPreset::EarObliqueLeft;
    if (s == "lear_rear") return fb::CameraPreset::EarRearLeft;
    if (s == "rear_oblique") return fb::CameraPreset::EarObliqueRight;
    if (s == "nose_right") return fb::CameraPreset::NoseProfileRight;
    if (s == "nose_submental") return fb::CameraPreset::NoseSubmentalClose;
    return fb::CameraPreset::Front;
}

// Asset folders (see cc/assets/AssetResolver.hpp): --assets <dir> (repeatable) > FB_ASSET_ROOT > user config >
// ../CharacterCreatorAssets > <project>/assets > <exe dir>/assets. Must run before parseArgs, which resolves the
// default head and rig.
void configureAssetRoots(int argc, char** argv, const fs::path& exePath) {
    cc::assets::ResolverConfig rc;
    rc.projectRoot = cc::platform::projectRoot();
    rc.executableDir = exePath.parent_path();
    for (int i = 1; i + 1 < argc; ++i)
        if (std::string(argv[i]) == "--assets") rc.explicitRoots.push_back(cc::platform::fromUtf8(argv[++i]));
    cc::assets::configure(cc::assets::discoverLayers(rc));
    std::cout << "[assets] project root: " << cc::platform::toUtf8(rc.projectRoot) << "\n[assets] layers:\n"
              << cc::assets::describe();
    if (!cc::assets::exists("heads/neutral_studio_head.obj") && !cc::assets::exists("heads/face5_ohp_head.obj"))
        std::cerr << "[assets] WARNING: no character heads found. Point --assets or FB_ASSET_ROOT at the runtime asset "
                     "folder (docs/windows/ASSETS.md); the editor will not substitute placeholder geometry.\n";
}

AppConfig parseArgs(int argc, char** argv, const fs::path& exeDir) {
    AppConfig cfg;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto nextVal = [&](std::string& dst) {
            if (i + 1 < argc) dst = argv[++i];
        };
        if (a == "--assets") { ++i; continue; }   // consumed by configureAssetRoots()
        if (a == "--obj") nextVal(cfg.objPath);
        else if (a == "--rig") nextVal(cfg.rigPath);
        else if (a == "--hair") nextVal(cfg.hairPath);
        else if (a == "--pore-normal") nextVal(cfg.poreNormalPath);
        else if (a == "--shaders") nextVal(cfg.shaderDir);
        else if (a == "--export-dir") nextVal(cfg.exportDir);
        else if (a == "--screenshot") nextVal(cfg.screenshotPath);
        else if (a == "--screenshot-with-ui") nextVal(cfg.screenshotWithUiPath);
        else if (a == "--generate-thumbs") nextVal(cfg.generateThumbsDir);
        else if (a == "--generate-cc5-thumbs") nextVal(cfg.generateCc5ThumbsDir);
        else if (a == "--thumbs-dir") nextVal(cfg.thumbsDir);
        else if (a == "--ui-scale" && i + 1 < argc) cfg.uiScale = std::clamp(std::stof(argv[++i]), 0.75f, 2.5f);
        else if (a == "--screenshot-delay" && i + 1 < argc) cfg.screenshotDelay = std::clamp(std::stoi(argv[++i]), 6, 300);
        else if (a == "--capture-suite") nextVal(cfg.captureSuiteDir);
        else if (a == "--diag-suite") nextVal(cfg.diagSuiteDir);
        else if (a == "--photo-compare") nextVal(cfg.photoCompareDir);
        else if (a == "--verify-export") nextVal(cfg.verifyExportDir);
        else if (a == "--hide-ui") cfg.hideUi = true;
        else if (a == "--wireframe-overlay") cfg.wireframeOverlay = true;
        else if (a == "--no-head") cfg.showHead = false;
        else if (a == "--no-oral") cfg.showOral = false;
        else if (a == "--no-eyes") cfg.showEyes = false;
        else if (a == "--no-lashes") cfg.showLashes = false;
        else if (a == "--no-hair") cfg.showHair = false;
        else if (a == "--no-pore-normal") cfg.enablePoreNormal = false;
        else if (a == "--no-sss") cfg.enableSSS = false;
        else if (a == "--eye-yaw" && i + 1 < argc) cfg.initialEyeYawDeg = std::stof(argv[++i]);
        else if (a == "--eye-pitch" && i + 1 < argc) cfg.initialEyePitchDeg = std::stof(argv[++i]);
        else if (a == "--blink" && i + 1 < argc) cfg.initialBlink = std::stof(argv[++i]);
        else if (a == "--mode" && i + 1 < argc) cfg.initialMode = std::stoi(argv[++i]);
        else if (a == "--preset" && i + 1 < argc) cfg.initialPreset = parsePresetName(argv[++i]);
        else if (a == "--benchmark-frames" && i + 1 < argc) cfg.benchmarkFrames = std::stoi(argv[++i]);
        else if (a == "--hair-original") nextVal(cfg.hairOriginalPath);
        else if (a == "--atlas-original") nextVal(cfg.atlasOriginalPath);
        else if (a == "--photo-dir") nextVal(cfg.photoDir);
        else if (a == "--photo-view") nextVal(cfg.photoView);
        else if (a == "--expr") nextVal(cfg.exprCsv);
        else if (a == "--expr-preset") nextVal(cfg.exprPresetName);
        else if (a == "--identity" && i + 1 < argc) cfg.identityBlend = std::stof(argv[++i]);
        else if (a == "--overlay" && i + 1 < argc) cfg.overlayAlpha = std::stof(argv[++i]);
        else if (a == "--overlay-split" && i + 1 < argc) cfg.overlaySplit = std::stof(argv[++i]);
        else if (a == "--landmarks") cfg.showLandmarks = true;
        else if (a == "--use-original-atlas") cfg.useOriginalAtlas = true;
        else if (a == "--hair-full") cfg.hairFull = true;
        else if (a == "--au") nextVal(cfg.auCsv);
        else if (a == "--smile" && i + 1 < argc) cfg.smileMacro = std::stof(argv[++i]);
        else if (a == "--smile-asym" && i + 1 < argc) cfg.smileAsym = std::stof(argv[++i]);
        else if (a == "--camera-json") nextVal(cfg.cameraJsonPath);
        else if (a == "--camera-hypothesis") nextVal(cfg.cameraHypothesis);
        else if (a == "--export-state") nextVal(cfg.exportStateDir);
        else if (a == "--raw-envelope") cfg.useSafetyEnvelope = false;
        else if (a == "--rig-n16") cfg.useRigN16 = true;
        else if (a == "--rig-n17") cfg.useRigN17 = true;
        else if (a == "--variants-json") nextVal(cfg.variantsJsonPath);
        else if (a == "--dental-json") nextVal(cfg.dentalJsonPath);
        else if (a == "--ear") nextVal(cfg.earVariant);
        else if (a == "--nose") nextVal(cfg.noseVariant);
        else if (a == "--eye") nextVal(cfg.eyeVariant);
        else if (a == "--face") nextVal(cfg.faceVariant);
        else if (a == "--hair-variant") nextVal(cfg.hairVariant);
        else if (a == "--dental") nextVal(cfg.dentalVariant);
        else if (a == "--skin") nextVal(cfg.skinVariant);
        else if (a == "--ablation") nextVal(cfg.ablationId);
        else if (a == "--tooth-only") cfg.isolateMask = 1;
        else if (a == "--gingiva-only") cfg.isolateMask = 2;
        else if (a == "--oral-only") cfg.isolateMask = 3;
        else if (a == "--nose-only") cfg.isolateMask = 4;
        else if (a == "--capture-suite-n18") nextVal(cfg.captureSuiteN18Dir);
        else if (a == "--capture-suite-n19") nextVal(cfg.captureSuiteN19Dir);
        else if (a == "--capture-suite-n110") nextVal(cfg.captureSuiteN110Dir);
        else if (a == "--hair-style" && i + 1 < argc) cfg.hairStyle = std::clamp(std::stoi(argv[++i]), 1, 10);
        else if (a == "--capture-face5-all") nextVal(cfg.captureFace5AllDir);
        else if (a == "--hair-bsdf" && i + 1 < argc) cfg.hairBsdfMode = std::clamp(std::stoi(argv[++i]), 0, 9);
        else if (a == "--legacy-hair") cfg.hairBsdfMode = 8;
        else if (a == "--fbh-style") nextVal(cfg.fbhStyle);
        else if (a == "--body") cfg.body = true;
        else if (a == "--body-preset" && i + 1 < argc) { cfg.body = true; cfg.bodyPreset = std::stoi(argv[++i]); }
        else if (a == "--body-pose" && i + 1 < argc) { cfg.body = true; cfg.bodyPose = std::stoi(argv[++i]); }
        else if (a == "--body-cam" && i + 1 < argc) { cfg.body = true; cfg.bodyCam = std::stoi(argv[++i]); }
        else if (a == "--body-deform" && i + 1 < argc) { cfg.body = true; cfg.bodyDeform = std::stoi(argv[++i]); }
        else if (a == "--body-apparel" && i + 1 < argc) { cfg.body = true; cfg.bodyApparel = std::stoi(argv[++i]); }
        else if (a == "--body-motion") { cfg.body = true; nextVal(cfg.bodyMotion); }
        else if (a == "--body-time" && i + 1 < argc) cfg.bodyTime = std::stof(argv[++i]);
        else if (a == "--body-no-floor") cfg.bodyNoFloor = true;
        else if (a == "--body-garments") { cfg.body = true; nextVal(cfg.bodyGarments); }
        else if (a == "--garment-quality") nextVal(cfg.garmentQuality);
        else if (a == "--body-acc") nextVal(cfg.bodyAccessories);
        else if (a == "--timeline-json") nextVal(cfg.timelineJson);
        else if (a == "--timeline-time" && i + 1 < argc) cfg.timelineTime = std::stof(argv[++i]);
        else if (a == "--ws" && i + 1 < argc) cfg.workspace = std::clamp(std::stoi(argv[++i]), 0, 9);
        else if (a == "--export-glb") nextVal(cfg.exportGlbPath);
        else if (a == "--export-mode" && i + 1 < argc) cfg.exportGlbMode = std::clamp(std::stoi(argv[++i]), 0, 1);
        else if (a == "--e2e") { cfg.body = true; nextVal(cfg.e2eDir); }
        else if (a == "--cloth-static") cfg.clothStatic = true;
        else if (a == "--body-play") cfg.bodyPlay = true;
        else if (a == "--bundle-dir") nextVal(cfg.bundleDir);
        else if (a == "--body-bench") { cfg.body = true; nextVal(cfg.bodyBenchPath); }
        else if (a == "--fbh-capture") nextVal(cfg.fbhCaptureDir);
        else if (a == "--fbh-styles") nextVal(cfg.fbhCaptureStyles);
        else if (a == "--fbh-bench") nextVal(cfg.fbhBenchPath);
        else if (a == "--fbh-gui-bench") nextVal(cfg.fbhGuiBenchPath);
        else if (a == "--fbh-e2e") nextVal(cfg.fbhE2EDir);
        else if (a == "--ui-replay") nextVal(cfg.uiReplayPath);
        else if (a == "--fbh-anim") nextVal(cfg.fbhAnimDir);
        else if (a == "--fbh-quality" && i + 1 < argc) cfg.fbhQuality = std::stoi(argv[++i]);
        else if (a == "--fbh-strands" && i + 1 < argc) cfg.fbhStrands = std::stoi(argv[++i]);
        else if (a == "--allow-research-assets") cfg.allowResearchAssets = true;
        else if (a == "--commercial-export") cfg.commercialExport = true;
        else if (a == "--hair-quality" && i + 1 < argc) cfg.hairQualityTier = std::clamp(std::stoi(argv[++i]), 0, 3);
        else if (a == "--hair-eu" && i + 1 < argc) cfg.hairEumelanin = std::stof(argv[++i]);
        else if (a == "--hair-pheo" && i + 1 < argc) cfg.hairPheomelanin = std::stof(argv[++i]);
        else if (a == "--hair-streak-eu" && i + 1 < argc) cfg.hairStreakEu = std::stof(argv[++i]);
        else if (a == "--hair-streak-pheo" && i + 1 < argc) cfg.hairStreakPheo = std::stof(argv[++i]);
        else if (a == "--hair-beta" && i + 1 < argc) cfg.hairBetaM = std::stof(argv[++i]);
        else if (a == "--no-hair-shadow") cfg.enableHairShadow = false;
        else if (a == "--no-hair-cast-shadow") cfg.enableHairCastShadow = false;
        else if (a == "--capture-uhhr-compare") nextVal(cfg.captureUhhrDir);
        else if (a == "--capture-v5hair2") nextVal(cfg.captureV5Hair2Dir);
        else if (a == "--capture-v5hair2-girl") nextVal(cfg.captureV5Hair2GirlDir);
        else if (a == "--capture-v5hair3") nextVal(cfg.captureV5Hair3Dir);
        else if (a == "--capture-v5hair3-girl") nextVal(cfg.captureV5Hair3GirlDir);
        else if (a == "--capture-v5hair4") nextVal(cfg.captureV5Hair4Dir);
        else if (a == "--capture-v5hair4-girl") nextVal(cfg.captureV5Hair4GirlDir);
        else if (a == "--capture-v5hair5") nextVal(cfg.captureV5Hair5Dir);
        else if (a == "--capture-v5hair5-girl") nextVal(cfg.captureV5Hair5GirlDir);
        else if (a == "--capture-v5hair6") nextVal(cfg.captureV5Hair6Dir);
        else if (a == "--capture-v5hair6-girl") nextVal(cfg.captureV5Hair6GirlDir);
        else if (a == "--capture-v5hair7") nextVal(cfg.captureV5Hair7Dir);
        else if (a == "--capture-v5hair7-girl") nextVal(cfg.captureV5Hair7GirlDir);
        else if (a == "--capture-production") nextVal(cfg.captureV5Hair7Dir);
        else if (a == "--capture-production-girl") nextVal(cfg.captureV5Hair7GirlDir);
        else if (a == "--verify-production-e2e") nextVal(cfg.verifyProductionE2eDir);
        else if (a == "--verify-provenance" && i + 2 < argc) {
            cfg.verifyProvSubject = argv[++i];
            cfg.verifyProvMetaPath = argv[++i];
        }
        else if (a == "--tex-candidate") nextVal(cfg.texCandidate);
        else if (a == "--light-preset") nextVal(cfg.lightPreset);
        else if (a == "--provenance-map") nextVal(cfg.provenancePath);
        else if (a == "--key-az" && i + 1 < argc) cfg.keyAzimuthDeg = std::stof(argv[++i]);
        else if (a == "--key-el" && i + 1 < argc) cfg.keyElevationDeg = std::stof(argv[++i]);
        else if (a == "--fbo" && i + 1 < argc) {
            std::string v = argv[++i];
            size_t xpos = v.find('x');
            if (xpos != std::string::npos) {
                cfg.fboWidth = std::stoi(v.substr(0, xpos));
                cfg.fboHeight = std::stoi(v.substr(xpos + 1));
            }
        }
        else if (a == "--width" && i + 1 < argc) cfg.width = std::stoi(argv[++i]);
        else if (a == "--height" && i + 1 < argc) cfg.height = std::stoi(argv[++i]);
        else if (a == "--ui-left-tab" && i + 1 < argc) cfg.uiLeftTab = std::clamp(std::stoi(argv[++i]), 0, 6);
        else if (a == "--ui-right-tab" && i + 1 < argc) cfg.uiRightTab = std::clamp(std::stoi(argv[++i]), 0, 7);   // 6 Body, 7 Pose & Motion
        else if (a == "--ui-morph-node" && i + 1 < argc) cfg.uiMorphNode = std::clamp(std::stoi(argv[++i]), 0, 9);
        else if (a == "--ui-edit-facial") cfg.uiEditFacial = true;
        else if (a == "--ui-actor-mixer") cfg.uiActorMixer = true;
        else if (a == "--ui-hd-face-control") cfg.uiHdFaceControl = true;
        else if (a == "--ui-expr-tab") cfg.uiExprTab = true;
        else if (a == "--ui-refine-face") cfg.uiRefineFace = true;
        else if (a == "--ui-face-handles") cfg.uiFaceHandles = true;
        else if (a == "--ui-perf-drawer") cfg.uiPerfDrawer = true;
        else if (a == "--bridge") cfg.bridge = true;
        else if (a == "--bridge-socket") { cfg.bridge = true; nextVal(cfg.bridgeSocket); }
        else if (a == "--bridge-out") nextVal(cfg.bridgeOut);
        else if (a == "--vsync" && i + 1 < argc) cfg.vsync = (std::stoi(argv[++i]) != 0) ? 1 : 0;
        else if (a == "--msaa" && i + 1 < argc) cfg.msaaSamples = std::clamp(std::stoi(argv[++i]), 1, 4);
        else if (a == "--adaptive-perf") cfg.adaptivePerf = true;
        else if (a == "--scratch-archetype" && i + 1 < argc) cfg.scratchArchetype = std::clamp(std::stoi(argv[++i]), 0, 7);
        else if (a == "--from-photo") nextVal(cfg.fromPhotoPath);
        else if (a == "--from-photo-meta") nextVal(cfg.fromPhotoMetaPath);
        else if (a == "--from-photo-gender") nextVal(cfg.fromPhotoGender);
    }

    if ((!cfg.fbhBenchPath.empty() || !cfg.fbhGuiBenchPath.empty()) && cfg.width == 1440 && cfg.height == 900) {
        // Authoritative production interactive benchmark resolution: 1280x720 4x MSAA
        cfg.width = 1280;
        cfg.height = 720;
    }

    (void)exeDir;
    fs::path nativeRoot = cc::platform::projectRoot() / "app";   // legacy app/assets research files
    if (cfg.shaderDir.empty()) {
        cfg.shaderDir = resolveExistingPath({
            (nativeRoot / "shaders").string(),
            "shaders",
            "../shaders"
        });
    }
    if (cfg.objPath.empty()) {
        if (cfg.useRigN16) {
            cfg.objPath = resolveExistingPath({
                (nativeRoot / "assets" / "phase_n16_production_assembly.obj").string(),
            });
        } else {
            // Prefer the Opus-HP Face5 head (Carbon3 geometry + photo-baked skin/eyes), then Carbon3 / F5.2 / N1.10;
            // NEVER fall back to the contaminated face5_hairstyles/assets/face5_production_assembly.obj
            cfg.objPath = resolveExistingPath({
                cc::assets::resolve("heads/neutral_studio_head.obj").string(),
                cc::assets::resolve("heads/face5_ohp_head.obj").string(),
                "assets/heads/face5_ohp_head.obj",
                cc::assets::resolve("heads/face5_c3_head.obj").string(),
                "assets/heads/face5_c3_head.obj",
                (nativeRoot / "assets" / "phase_n110_production_assembly.obj").string(),
            });
        }
    }
    bool isFace5OhpObj = (cfg.objPath.find("face5_ohp_head") != std::string::npos);
    bool isGirlOhpObj = (cfg.objPath.find("girl_ohp_head") != std::string::npos);
    bool isFace5C3Obj = isFace5OhpObj || (cfg.objPath.find("face5_c3_head") != std::string::npos);
    bool isGirlC3Obj = isGirlOhpObj || (cfg.objPath.find("girl_c3_head") != std::string::npos);
    bool isFace5Obj = (isFace5C3Obj ||
                       cfg.objPath.find("face5_f52_production_assembly") != std::string::npos ||
                       cfg.objPath.find("er3_face5_head") != std::string::npos);
    bool isGirlN110Obj = (isGirlC3Obj ||
                          cfg.objPath.find("phase_n110_production_assembly") != std::string::npos ||
                          cfg.objPath.find("er3_girl_head") != std::string::npos);
    if (cfg.rigPath.empty()) {
        if (cfg.useRigN16) {
            cfg.rigPath = resolveExistingPath({
                (nativeRoot / "assets" / "phase_n16_native_rig.json").string(),
            });
        } else if (isFace5OhpObj) {
            cfg.rigPath = resolveExistingPath({
                cc::assets::resolve("heads/face5_ohp_rig.json").string(),
                "assets/heads/face5_ohp_rig.json"
            });
        } else if (isGirlOhpObj) {
            cfg.rigPath = resolveExistingPath({
                cc::assets::resolve("heads/girl_ohp_rig.json").string(),
                "assets/heads/girl_ohp_rig.json"
            });
        } else if (isFace5C3Obj) {
            cfg.rigPath = resolveExistingPath({
                cc::assets::resolve("heads/face5_c3_rig.json").string(),
                "assets/heads/face5_c3_rig.json"
            });
        } else if (isGirlC3Obj) {
            cfg.rigPath = resolveExistingPath({
                cc::assets::resolve("heads/girl_c3_rig.json").string(),
                "assets/heads/girl_c3_rig.json"
            });
        } else if (cfg.objPath.find("er3_face5_head") != std::string::npos) {
            cfg.rigPath = resolveExistingPath({""});
        } else if (cfg.objPath.find("er3_girl_head") != std::string::npos) {
            cfg.rigPath = resolveExistingPath({""});
        } else if (isFace5Obj) {
            cfg.rigPath = resolveExistingPath({""});
        } else if (isGirlN110Obj) {
            cfg.rigPath = resolveExistingPath({
                (nativeRoot / "assets" / "phase_n110_native_rig.json").string(),
            });
        }
    }
    if (cfg.rigPath.empty() && !cfg.objPath.empty()) {   // generic: <name>_head.obj -> <name>_rig.json, head.obj -> rig.json
        const fs::path op(cfg.objPath);
        std::string stem = op.stem().string();
        if (stem.size() > 5 && stem.compare(stem.size() - 5, 5, "_head") == 0) stem.resize(stem.size() - 5);
        cfg.rigPath = resolveExistingPath({(op.parent_path() / (stem == "head" ? std::string("rig.json") : stem + "_rig.json")).string()});
    }
    if (cfg.variantsJsonPath.empty() && cfg.objPath.find("phase_n110_production_assembly") != std::string::npos) {
        cfg.variantsJsonPath = resolveExistingPath({
            (nativeRoot / "assets" / "phase_n110_geometry_variants.json").string(),
        });
    }
    if (cfg.dentalJsonPath.empty() && cfg.objPath.find("phase_n110_production_assembly") != std::string::npos) {
        cfg.dentalJsonPath = resolveExistingPath({
            (nativeRoot / "assets" / "phase_n110_dental_candidates.json").string(),
        });
    }
    if (cfg.hairTieJsonPath.empty()) {
        cfg.hairTieJsonPath = resolveExistingPath({
            cc::assets::resolve("hairtie_poses.json").string(),
        });
    }
    if (cfg.provenancePath.empty()) {
        cfg.provenancePath = resolveExistingPath({
            (nativeRoot / "assets" / "phase_n17_provenance_map.png").string(),
        });
    }
    if (cfg.hairPath.empty() && cfg.showHair && cfg.hairBsdfMode != 9) {
        char sbuf[32];
        std::snprintf(sbuf, sizeof(sbuf), "hair_style_%02d.bin", cfg.hairStyle);
        cfg.hairPath = resolveExistingPath({
            cc::assets::resolve(sbuf).string(),
            std::string("") + sbuf,
        });
    }
    if (cfg.poreNormalPath.empty()) {
        cfg.poreNormalPath = resolveExistingPath({
            cc::assets::resolve("skin/pore_micro_normal.png").string(),
            "assets/skin/pore_micro_normal.png",
            (nativeRoot / "assets" / "phase_n15_pore_normal.png").string(),
            (nativeRoot / "assets" / "phase_n14_pore_normal.png").string(),
            (nativeRoot / "assets" / "phase_n13_pore_normal.png").string(),
            (nativeRoot / "assets" / "phase_n12_pore_normal.png").string(),
        });
    }
    return cfg;
}

}  // namespace cc::app
