#pragma once
/// @file AppConfig.hpp
/// Editor command line: the startup configuration (AppConfig), its parser and the asset-root setup that must run
/// before it. Split out of main.cpp (docs/architecture/MODULE_REFACTOR.md); main() is the only caller.
#include "Camera.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace cc::app {

struct AppConfig {
    std::string objPath;
    std::string rigPath;
    std::string hairPath;
    std::string poreNormalPath;
    std::string shaderDir;
    std::string exportDir = "exports";
    std::string screenshotPath;
    std::string screenshotWithUiPath;
    std::string generateThumbsDir;
    std::string generateCc5ThumbsDir;
    std::string thumbsDir;
    float uiScale = 1.0f;
    int screenshotDelay = 40;
    std::string captureSuiteDir;
    std::string diagSuiteDir;
    std::string photoCompareDir;
    std::string verifyExportDir;
    int initialMode = 0;
    int uiLeftTab = 1;
    int uiRightTab = 1;
    int uiMorphNode = 0;
    bool uiEditFacial = false;
    bool uiActorMixer = false;
    bool uiHdFaceControl = false;
    bool uiExprTab = false;
    bool uiRefineFace = false;
    bool uiFaceHandles = false;
    bool uiPerfDrawer = false;
    bool bridge = false;              // --bridge / --bridge-socket <path>: local automation bridge (AI agent)
    std::string bridgeSocket;
    std::string bridgeOut;            // --bridge-out <dir>: screenshots/trace (default artifacts/bridge)
    int vsync = 0;
    int msaaSamples = 4;
    bool adaptivePerf = false;
    int scratchArchetype = -1;
    std::string fromPhotoPath;
    std::string fromPhotoMetaPath;
    std::string fromPhotoGender = "auto";
    fb::CameraPreset initialPreset = fb::CameraPreset::Front;
    bool hideUi = false;
    bool wireframeOverlay = false;
    bool showHead = true;
    bool showOral = true;
    bool showEyes = true;
    bool showLashes = true;
    bool showHair = true;
    bool enablePoreNormal = true;
    bool enableSSS = true;
    float initialEyeYawDeg = 0.0f;
    float initialEyePitchDeg = 0.0f;
    float initialBlink = 0.0f;
    int benchmarkFrames = 0;
    int width = 1440;
    int height = 900;
    // ---- N1.4 research options ----
    std::string hairOriginalPath;     // N1.3 hair bundle shown when identity blend < 0.5
    std::string atlasOriginalPath;    // N1.3 atlas for texture A/B
    std::string photoDir;             // directory with front-1.jpeg / left-1.jpeg / right-1.jpeg (read-only)
    std::string photoView;            // "front" | "left" | "right": start in the N1.4 fitted photo camera
    std::string exprCsv;              // smile,open_smile,jaw_deg,blink[,purse,speech]
    std::string exprPresetName;       // neutral|smile|open|mouthopen|purse|speech|photo13|photo14
    float identityBlend = 1.0f;
    float overlayAlpha = 0.0f;
    float overlaySplit = -1.0f;
    bool showLandmarks = false;
    bool useOriginalAtlas = false;
    bool hairFull = false;            // scripted captures: full strand count instead of preview LOD
    int fboWidth = 0;                 // off-screen capture size (e.g. 1536x2752 = photo pixel grid)
    int fboHeight = 0;
    float keyAzimuthDeg = 32.0f;
    float keyElevationDeg = 28.0f;
    // ---- N1.5 ----
    std::string auCsv;                // "AU12_L=1.2,AU25=0.8,..."
    float smileMacro = -1.0f;         // >= 0 enables the smile macro at this intensity
    float smileAsym = 0.0f;
    std::string cameraJsonPath;       // explicit camera {R, t, fov_y_deg, image_size} (synthetic benchmark renders)
    std::string cameraHypothesis;     // e.g. "1m", "2.5m": front camera + expression fitted under that distance
    std::string exportStateDir;       // scripted: export the CLI-specified expression state, verify reload, exit
    bool useSafetyEnvelope = true;    // N1.6 C^1 safety envelope (disable with --raw-envelope)
    // ---- N1.7 ----
    bool useRigN16 = false;           // --rig-n16: load N1.6 baseline rig/OBJ and N1.6 lash blink for A/B comparison
    std::string texCandidate;         // --tex-candidate (default T6 for N1.x heads, own MTL skin for Face5) T0|T1|T2|T3|T4|T5|T6
    std::string lightPreset = "L1";   // --light-preset L0..L6; default L1 soft frontal = reference photo conditions
    std::string provenancePath;       // 6-class provenance map PNG
    // ---- N1.8, N1.9 & N1.10 ----
    bool useRigN17 = false;           // --rig-n17: toggle N1.7 A0 baseline rig weights for A/B comparison
    std::string variantsJsonPath;     // phase_n110_geometry_variants.json
    std::string dentalJsonPath;       // phase_n110_dental_candidates.json
    std::string earVariant = "E6";    // --ear E0..E6
    std::string noseVariant = "N8";   // --nose N0..N8 (N8 = N1.10 unfolded nostril sill)
    std::string eyeVariant = "Eye110"; // --eye Eye0|Eye19|Eye110
    std::string faceVariant = "Face19"; // --face Face0|Face19
    std::string hairVariant = "Hair110"; // --hair-variant Hair0|Hair110
    std::string dentalVariant = "D5"; // --dental D0..D5
    std::string skinVariant = "S110"; // --skin S0|S1|S2|S110|C0|C1|C2|C3
    std::string ablationId;           // --ablation A0..A12
    int isolateMask = 0;              // 0=All, 1=TeethOnly, 2=GingivaOnly, 3=OralCavityOnly, 4=NoseSkin+VestibuleOnly
    std::string captureSuiteN18Dir;   // --capture-suite-n18 <dir>
    std::string captureSuiteN19Dir;   // --capture-suite-n19 <dir>
    std::string captureSuiteN110Dir;  // --capture-suite-n110 <dir>: render full N1.10 dental/nasal/ocular/skin/ablation suite
    // ---- Face5 All-10 Hairstyles ----
    int hairStyle = 7;                // --hair-style <1..10>
    std::string hairTieJsonPath;      // hairtie_poses.json
    std::string captureFace5AllDir;   // --capture-face5-all <dir>: render all 10 styles in 4-view + 2x2 sheets
    // ---- UHHR R19 & V5.HAIR Production OpenGL 3.3 Core Integration ----
    std::string fbhStyle;             // --fbh-style <preset|spec.json>
    std::string fbhCaptureDir;        // --fbh-capture <dir>: multi-view native captures of every preset
    std::string fbhCaptureStyles;     // --fbh-styles a,b,c: subset for --fbh-capture/--fbh-bench
    std::string fbhBenchPath;         // --fbh-bench <json>: sustained full-app frame-time benchmark
    std::string fbhGuiBenchPath;      // --fbh-gui-bench <json>: live full CharacterCreatorUI GUI benchmark
    std::string fbhE2EDir;            // --fbh-e2e <dir>: scripted end-to-end workflow verification
    std::string uiReplayPath;         // --ui-replay <script>: feed scripted mouse/keyboard events into the real GUI loop
    std::string fbhAnimDir;           // --fbh-anim <dir>: physics animation capture + metrics
    int fbhQuality = 0;               // --fbh-quality 0|1|2 (interactive launches in the 30+ FPS tier)
    int fbhStrands = 72000;           // --fbh-strands N (matches fbh::GroomSettings)
    bool allowResearchAssets = false; // --allow-research-assets (override blocklist for forensic comparison only)
    bool commercialExport = false;    // --commercial-export (refuse conditional/unregistered assets)
    int hairBsdfMode = 9;             // --hair-bsdf <0=KK, 3=V5.2, ..., 8=V5.7 legacy production, 9=recovery system (default) <0=KK, 3=V5.2, 4=V5.3, 5=V5.4, 6=V5.5, 7=V5.6, 8=V5.7 Production>
    int hairQualityTier = 0;          // --hair-quality <0=interactive(30+FPS), 1=smooth(50%), 2=balanced(100%), 3=ultra(WBOIT)>
    float hairEumelanin = 9.0f;       // --hair-eu <float>
    float hairPheomelanin = 0.0f;     // --hair-pheo <float>
    float hairStreakEu = 9.0f;        // --hair-streak-eu <float>
    float hairStreakPheo = 0.0f;      // --hair-streak-pheo <float>
    float hairBetaM = 0.25f;          // --hair-beta <float>
    bool enableHairShadow = true;     // --no-hair-shadow
    bool enableHairCastShadow = true; // --no-hair-cast-shadow
    std::string captureUhhrDir;       // --capture-uhhr-compare <dir>: controlled GL33 A/B/C optical & groom benchmark
    std::string captureV5Hair2Dir;    // --capture-v5hair2 <dir>: V5.HAIR.2 Face5 suite
    std::string captureV5Hair2GirlDir;// --capture-v5hair2-girl <dir>: V5.HAIR.2 Girl suite
    std::string captureV5Hair3Dir;    // --capture-v5hair3 <dir>: V5.HAIR.3 Face5 visual + 4-tier GPU Pareto suite
    std::string captureV5Hair3GirlDir;// --capture-v5hair3-girl <dir>: V5.HAIR.3 Girl cross-subject + unseen suite
    std::string captureV5Hair4Dir;    // --capture-v5hair4 <dir>: V5.HAIR.4 Face5 visual + sustained Pareto + 60f E2E
    std::string captureV5Hair4GirlDir;// --capture-v5hair4-girl <dir>: V5.HAIR.4 Girl cross-subject + unseen suite
    std::string captureV5Hair5Dir;    // --capture-v5hair5 <dir>: V5.HAIR.5 Face5 visual + Split-Stream + FastHead + Pipelined 60f E2E
    std::string captureV5Hair5GirlDir;// --capture-v5hair5-girl <dir>: V5.HAIR.5 Girl cross-subject + unseen suite
    std::string captureV5Hair6Dir;    // --capture-v5hair6 <dir>: V5.HAIR.6 Face5 visual + TRUE Live Full-App 60f Physics+GPU Suite
    std::string captureV5Hair6GirlDir;// --capture-v5hair6-girl <dir>: V5.HAIR.6 Girl cross-subject + calibrated balayage suite
    std::string captureV5Hair7Dir;    // --capture-v5hair7 <dir>: V5.HAIR.7/Production Face5 visual + Live Full-App 60f
    std::string captureV5Hair7GirlDir;// --capture-v5hair7-girl <dir>: V5.HAIR.7/Production Girl cross-subject suite
    std::string verifyProductionE2eDir;// --verify-production-e2e <dir>: Complete 10-step End-to-End Production Workflow Test
    std::string verifyProvSubject;    // --verify-provenance <subject> <meta_json>: strict negative-control check
    std::string verifyProvMetaPath;
    // Phase 14 full body
    bool body = false;                // --body: start with the full body enabled
    int bodyPreset = -1;              // --body-preset <idx> (BodySystem::bodyPresetNames)
    int bodyPose = -1;                // --body-pose <idx> (posePresetNames)
    int bodyCam = -1;                 // --body-cam <0 full | 1 upper | 2 back | 3 face | 4 three-quarter>
    int bodyDeform = -1;              // --body-deform <0 LBS | 1 LBS+PoseBS | 2 ZD-ECN>
    int bodyApparel = -1;             // --body-apparel <0 activewear | 1 swimwear | 2 none | 3 trunks>
    std::string bodyMotion;           // --body-motion <clip name substring>
    float bodyTime = 0.0f;            // --body-time <seconds into the motion>
    bool bodyNoFloor = false;         // --body-no-floor
    std::string bodyGarments;         // --body-garments tee,jeans,... (clo3d styles built + fitted by the garment engine)
    std::string garmentQuality = "final";   // --garment-quality preview|final (fit tier of --body-garments)
    // Phase 15
    std::string bodyAccessories;      // --body-acc necklace,belt,shoes,glasses,earrings
    std::string timelineJson;         // --timeline-json <clip.json>
    float timelineTime = -1.0f;       // --timeline-time <s>: apply the clip at this time before capturing
    int workspace = -1;               // --ws <0..9>
    std::string exportGlbPath;        // --export-glb <out.glb>
    int exportGlbMode = 0;            // --export-mode 0 (redistributable) | 1 (research: full character)
    std::string e2eDir;               // --e2e <dir>: scripted end-to-end workflows with evidence
    bool clothStatic = false;         // --cloth-static: skin-following attachment only
    std::string bundleDir;            // --bundle-dir <dir>: initial character project directory (GUI tests)
    bool bodyPlay = false;            // --body-play: start the --body-motion clip playing (interactive runs)
    std::string bodyBenchPath;        // --body-bench <json>: per-stage timings over all deform modes and motions
};

/// First candidate path that exists (empty when none does).
std::string resolveExistingPath(const std::vector<std::string>& candidates);
/// --preset name -> camera preset (unknown names: Front).
fb::CameraPreset parsePresetName(const std::string& s);
/// Asset folders (cc/assets/AssetResolver.hpp): --assets <dir> (repeatable) > FB_ASSET_ROOT > user config >
/// ../CharacterCreatorAssets > <project>/assets > <exe dir>/assets. Must run before parseArgs.
void configureAssetRoots(int argc, char** argv, const std::filesystem::path& exePath);
/// Parses the editor command line (see --help in docs) and resolves default head / rig / shader paths.
AppConfig parseArgs(int argc, char** argv, const std::filesystem::path& exeDir);

}  // namespace cc::app
