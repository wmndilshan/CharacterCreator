#pragma once

#include "AnatomyController.hpp"
#include "BodySystem.hpp"
#include "GarmentEngine.hpp"
#include "MeshEditor.hpp"
#include "Timeline.hpp"
#include "MotionLibrary.hpp"
#include "FaceMuscles.hpp"
#include "Camera.hpp"
#include "FBBrowRenderer.hpp"
#include "FBLashRenderer.hpp"
#include "Makeup.hpp"
#include "FBBeardRenderer.hpp"
#include "FBHairStudio.hpp"
#include "StudioParams.hpp"
#include "StudioParts.hpp"

#include "imgui.h"
#include <glm/glm.hpp>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace fb {

constexpr int kWorkspaceCount = 10;   // Phase 15 workspaces

struct CharacterCreatorActions {
    std::function<void(int)> switchSubject;
    std::function<void(int)> applySkinAtlasPreset;   // 0=StudioHD, 1=P4, 2=Carbon3, 3=S110, 4=Custom
    std::function<void(const std::string&)> loadCustomSkinPath;
    std::function<void(int)> applyLightingPreset;
    std::function<void(int)> setDentalCandidate;
    std::function<void()> syncCollider;
    std::function<void(const std::string&)> activatePhotoView;
    std::function<void()> saveBundle;
    std::function<void()> loadBundle;
    std::function<void()> exportObj;
    std::function<void()> saveScreenshot;
    std::function<void(const std::string&)> applyAblation;
    std::function<void(ExpressionPreset)> applyExpressionPreset;
    std::function<void(const fbh::StyleSpec&)> applyHairSpec;
    std::function<void()> resetAll;
    std::function<bool(const std::string&)> importCustomHead;
    std::function<void()> regenerateThumbs;
    std::function<void(int)> startFromScratch;
    std::function<void()> randomizeHuman;
    std::function<void(const std::string&, const std::string&, const std::string&, int)> launchPhotoTo3D;
    std::function<void(int, float)> applyViseme;
    std::function<void(const std::string&)> detectPhotoLandmarks;
    std::function<void(const std::string&, const std::string&, const std::string&, int, const std::string&)> launchPhotoTo3DWithLandmarks;
    // Phase 14 full body
    std::function<void(int)> setBodyCamera;   // 0 full, 1 upper, 2 back, 3 face, 4 three-quarter
    std::function<void()> bodyChanged;
    // Phase 15
    std::function<void()> captureStill;
    std::function<void()> saveTimelineClip;
    std::function<void()> loadTimelineClip;
    std::function<void(int)> exportGlb;
    std::function<std::vector<glm::vec3>()> evaluateWithoutMeshSculpt;   // same character, sculpt layer off       // 0 redistributable (garments + accessories), 1 full character (research licence)
    // From-scratch procedural generators & custom part fitting (UI Drag-and-Drop + Agent)
    std::function<void()> bakeProceduralSkin;
    std::function<void()> bakeProceduralEye;
    std::function<bool(const CustomPartAsset&)> fitCustomPartAsset;
};

struct CharacterCreatorUIState {
    int leftTab = 1;           // 0=Actors, 1=Hair, 2=Eyes, 3=Skin, 4=Eyebrows, 5=Mouth/Teeth, 6=Stage
    int rightTab = 1;          // 0=Summary, 1=Morphs, 2=Skin&Mat, 3=Eyes/Brows/Lips, 4=Hair, 5=Facial, 6=Body, 7=Pose&Motion
    int bodyJointGroup = 3;    // Phase 14 joint editor group
    // Phase 15 studio
    int workspace = 0;         // 0 Character .. 9 Scene (kWorkspaceNames)
    bool showAnimDock = false;
    bool showSkeleton = false;
    int selGarment = -1;
    int selJoint = -1;
    std::string tlSelTrack;
    bool tlCurves = false;
    // Phase 18
    bool showAIPanel = true;          // dockable AI Assistant column (right of the inspector)
    float aiWUser = -1.0f;            // user width (<= 0 automatic)
    int tool = 0;                     // viewport tool: 0 Select 1 Move 2 Rotate 3 Scale 4 Orbit 5 Pan 6 Zoom 7 Pose 8 Sculpt 9 Weight 10 Render
    bool gizmoLocal = true;           // local / world gizmo axes
    bool gizmoSnap = false;           // 15 deg / 1 cm snapping
    int animEditor = 0;               // 0 Timeline 1 Dope Sheet 2 Graph Editor 3 NLA 4 Motion Graph
    bool autoKey = false;             // auto-key: committed channel edits are keyed at the playhead
    std::string dopeFilter;           // channel name filter (Dope Sheet / Graph Editor)
    int dopeGroupMask = 0xFF;         // Body, Face, Eyes, FACS, Root (bit per group)
    std::vector<std::string> graphVisible;   // channels drawn in the Graph Editor (empty: selected track)
    float graphZoomY = 1.0f;
    int nlaSelStrip = -1;
    bool showPerfPanel = false;
    bool showShortcuts = false;       // Help > Keyboard Shortcuts
    bool leftPinned = false;          // Content library pinned open while the AI panel is docked on a narrow window
    bool showLicences = false;        // Help > Licences & Asset Terms
    int wardrobeCat = 0;
    int renderTier = 0;
    bool stillView = true;            // refine the picture while nothing moves (StillView.hpp)
    int pendingWorkspace = -1;   // applied at the next UI frame (CLI --ws)
    // Phase 16 layout: user panel sizes (<= 0 = automatic), persisted per workspace in layoutPath
    float leftWUser = -1.0f, rightWUser = -1.0f, animHUser = -1.0f;
    std::string layoutPath;
    bool layoutLoaded = false;
    bool ikMode = true;          // rigging: dragging a hand/foot uses two-bone IK
    int weightVizJoint = -1;     // rigging: skin-weight heat map of this joint (-1 off)
    char poseName[64] = "my_pose";
    std::string poseDir;
    int morphTreeNode = 0;     // 0=FullHead, 1=Skull, 2=Forehead/Brow, 3=Eye, 4=Ear, 5=Cheek/Jaw, 6=Nose, 7=Mouth, 8=Cavity
    int backdropMode = 0;      // 0=Dark Studio, 1=Warm Studio, 2=Neutral Gray, 3=Solid, 4=Light Studio
    int interactiveTool = 0;   // 0=Orbit, 1=Pan, 2=Zoom
    int hairCategory = 0;      // 0=All, 1=Short, 2=Medium, 3=Long, 4=Updo
    int activeSubjectIdx = 0;
    int activeEyePreset = 0;
    int activeLipPreset = 0;
    bool templateTab = true;   // true=Template grid, false=Custom paths/bundles
    bool showSceneRailTab = false;
    bool showFacialGizmos = false;
    bool showFaceHandles = false;
    // Phase 20 Face Mesh editor state
    bool meshEdit = false;            // viewport in mesh-edit mode (B / Sculpt tool / Face workspace)
    int meshTool = 0;                 // 0 select components, 1 sculpt brush
    bool meshSkinOnly = true;         // picking ignores eyes, lashes, mouth interior, hair cap
    float meshSoftRadiusMm = 0.0f;    // soft-selection falloff radius for transforms (0 = hard)
    float meshMove[3] = {0, 0, 0};    // selection transform fields (mm)
    float meshScale = 1.0f;
    bool meshShowDiag = true;
    bool meshHideHair = true;         // hide the groom while editing (scalp / hairline visible)
    // Phase 20 display (CC-style form review): 0 shaded, 1 clay, 2 shaded + wire, 3 split (clay | wire)
    int displayMode = 0;
    bool poseIK = true;               // Phase 20 Pose Editor: IK (effectors) or FK (joint rotation)
    // Phase 20 Feature Editor
    int feature = 3;                  // Head, Brows, Eyes, Nose, Cheeks, Mouth, Teeth, Jaw, Ears, Hair
    bool featureHandles = true;       // landmark drag handles in the viewport (Sculpt tab)
    bool featureLegacyList = false;   // also show the Phase 12-19 flat parameter list
    bool showOverlayControls = false;
    bool showPerfDrawer = false;
    bool vsyncEnabled = false;
    bool adaptivePerf = false;
    float adaptiveScale = 0.85f;
    bool compareOriginal = false;
    bool showLeftDock = true;
    bool showRightDock = true;
    bool showImportHeadModal = false;
    bool showImportSkinModal = false;
    bool showSaveLoadModal = false;
    bool showCommandPalette = false;
    char commandSearch[128] = "";
    // CC4-style morph tree filters, lock/favorite badges, SkinGen & custom parts library
    std::set<std::string> lockedFields;
    std::set<std::string> favoriteFields;
    int morphFilterMode = 0;       // 0=All, 1=Currently Used, 2=Favorites
    int bodyTreeSection = 0;       // 0=Full Body, 1=Body Detail, 2=Measurements, 3=Skin & Hair, 4=Apparel, 5=Used, 6=Favorites
    bool contentCustomOnly = false;
    int selectedSkinLayer = 0;
    int partFilterKind = 0;        // 0=All kinds in Parts tab
    char newPartName[64] = "";
    bool showSavePartModal = false;
    std::string pendingSavePartKind;
    // Edit Facial interactive muscle/expression face-map panel
    bool showEditFacial = false;
    int editFacialTab = 0;        // 0=Muscle, 1=Expression, 2=Modify
    int editFacialZone = 3;       // 0=Forehead, 1=BrowL, 2=BrowR, 3=Eye, 4=Ear, 5=Nose, 6=Cheek, 7=Mouth, 8=Jaw
    float editFacialIntensity = 1.0f;
    bool editFacialSymmetry = true;
    // ActorMIXER radial blend wheel panel
    bool showActorMixer = false;
    int mixerFeatureMask = 0;     // 0=All Head, 1=Eyes, 2=Nose, 3=Mouth, 4=Ears, 5=Jaw/Skull, 6=Skin/Brow
    float mixerX = 0.0f;
    float mixerY = 0.0f;
    // Bottom timeline / physics bar (hidden by default; open via Window -> Animation Bar)
    bool showTimelineBar = false;
    bool timelinePlaying = false;
    float timelineFrame = 0.0f;
    float uiScale = 1.0f;
    char sculptFilter[64] = "";
    char facFilter[64] = "";
    char contentSearch[64] = "";
    char customHeadPath[256] = "";
    char customSkinPath[256] = "";
    char bundleDir[256] = "artifacts/saved_character";
    std::string thumbsDir = "assets/thumbs";
    char toastText[128] = "";
    float toastTimer = 0.0f;
    bool commercialExport = false;

    // Build From Photo / Headshot modal + built-in Visual File Browser
    bool showPhotoModal = false;
    char photoFrontPath[512] = "";
    char photoLeftPath[512] = "";
    char photoRightPath[512] = "";
    char photoBackPath[512] = "";    // the back of the head: hair and nape only
    int photoGenderMode = 0;   // 0=Auto, 1=Female, 2=Male
    bool photoBusy = false;
    std::string photoStatusMsg;                  // headline (one line; photo_status.hpp)
    std::vector<std::string> photoStatusDetail;  // per-profile decisions, reasons, inputs: scrollable details box
    std::string photoStatusFull;                 // "Copy details" text (includes the builder's raw summary and paths)
    bool photoStatusError = false;               // the last result was a refusal or failure (warning colour)
    int photoModalRefit = 0;                     // frames left to re-fit the dialog height to new content
    // geometry of the photo dialog as last drawn (studio.get_state photo.dialog): lets tests check clipping/overlap
    struct PhotoDialogLayout {
        bool drawn = false;
        float win[4] = {0, 0, 0, 0};       // x, y, w, h
        float detail[4] = {0, 0, 0, 0};    // details box
        float generate[4] = {0, 0, 0, 0};  // "Generate 3D Human" button (the control below the status)
        float headline[4] = {0, 0, 0, 0};
        float winScrollMaxY = 0.0f;        // > 0: the dialog's own content does not fit (something is hidden)
        float detailScrollMaxY = 0.0f;     // > 0: the details box scrolls (fine; it has a scrollbar)
        float detailContentH = 0.0f;
        int detailLines = 0;
    } photoDialogLayout;

    bool showFileBrowser = false;
    int fileBrowserTarget = 0; // 0=photoFront, 1=photoLeft, 2=photoRight, 3=customObj, 4=customSkin
    std::string fileBrowserDir;
    bool fileBrowserImagesOnly = true;

    // Edit Facial interactive muscle/expression sub-tabs & zone selection
    int editFacialSubTab = 0;  // 0=Muscle Map, 1=Expressions, 2=Visemes, 3=FACS
    int activeMuscleZone = 0;  // 0..10 interactive anatomical regions
    bool muscleSymmetry = true;
    float visemeStrength = 0.85f;
    int activeViseme = -1;
    char facsSearch[64] = "";

    // HD Face Control & Categorized Expression Library & ActorMIXER & Auto-Blink
    bool showHDFaceControl = false;
    bool faceMapOnFace = true;       // Edit Facial: the muscle zones lie on the character's own face and are pulled there
    int hoverMuscle = -1;            // zone under the pointer, on the face or in the panel map
    int bodyGrab = -1;               // body picker effector being dragged
    int exprCategory = 0;      // 0..5 (01-Happy .. 06-Brows & Eyes)
    int activeExprStyle = -1;
    int mixerWheelPreset = 0;  // 0=Universal, 1=Male, 2=Female
    int mixerSlots[6] = {2, 1, 3, 5, 4, 6};
    bool mixerBlendSkin = true;
    bool lookAtViewer = false;  // the eyes stay on the viewer while the camera or the head turns (GazeTarget.hpp)
    int eyeMotion = 0;         // 0 off, 1 idle, 2 follow the pointer (LivePose.hpp)
    bool eyeBlinks = true;     // blinks while the eyes move by themselves
    int mouthPreview = 0;      // 0 none, 1 inspect the teeth, 2 smile, 3 laugh: a look, never part of the pose
    float inspectJawDeg = 15.0f;
    bool showRuler = false;    // height in cm beside the body
    int limb = 0;              // hands and feet panel: 0 hands, 1 feet
    int limbSide = 2;          // 0 left, 1 right, 2 both
    int limbTab = 0;           // 0 shape, 1 pose, 2 nails, 3 measure
    int limbDigit = -1;        // digit picked in the drawing, -1 = all
    bool showMarkers = false;  // named points of the face, moved by millimetres
    int marker = -1;
    float markerReachMm = 25.0f, markerSmooth = 0.3f;
    bool markerHold = true, markerSymmetry = true;
    std::string fabricGarment, fabricRegion;   // what the fabric panel edits
    int autoBlinkMode = 0;     // 0=Off, 1=Natural(4s), 2=Frequent(2.5s), 3=Slow(6s)

    // Headshot Refine Face (68-point manual landmark editor) & Direct 3D Sculpt Morph
    bool showRefineFace = false;
    int refinePart = 0;        // 0=All, 1=Contour, 2=Eyes/Brows, 3=Nose, 4=Mouth
    float refineZoom = 1.0f;
    float refinePanX = 0.0f;
    float refinePanY = 0.0f;
    float refinePointSize = 5.0f;
    float refineOpacity = 0.80f;
    bool refineSymmetry = true;
    int refineActivePt = -1;
    int refineImgW = 0;
    int refineImgH = 0;
    unsigned int refinePhotoTex = 0;
    bool hasRefineLandmarks = false;
    float refineLmk[68][2] = {};
    float refineLmkOrig[68][2] = {};

    // Additive Facial Feature Construction Morphs (0..1.5 each)
    float featureMorphW[14] = {};
    bool sculptMorphSymmetry = true;
    bool showControlAreas = true;

    // Generalized Motion Graph / State Machine Node Editor (Phase 20)
    int mgSelNode = -1;
    int mgSelEdge = -1;
    int mgDragNode = -1;
    int mgLinkFrom = -1;
    float mgPanX = 0.0f;
    float mgPanY = 0.0f;
    float mgZoom = 1.0f;
    int mgInspectorTab = 0;    // 0=Node/Edge, 1=Params&Layers, 2=LiveAdjust
    char mgVideoPath[256] = "";
    bool openVideoTab = false;        // a video was dropped on the window: show the animation library's Video tab
    char mgGraphPath[256] = "artifacts/saved_character/motion_graph.fbmg.json";
};

struct CharacterCreatorContext {
    int fbWidth = 1440;
    int fbHeight = 900;
    int vpX = 0, vpY = 0, vpW = 1440, vpH = 900;
    double smoothFps = 0.0;
    double meanFps = 0.0;
    double p50Fps = 0.0;
    double fps1PctLow = 0.0;
    double worstFrameMs = 0.0;
    double appFrameMs = 0.0;
    double uiMs = 0.0;
    double cpuSubmitMs = 0.0;
    double simMs = 0.0;
    double gpuHeadMs = 0.0;
    double gpuHairMs = 0.0;
    double peakRssMiB = 0.0;
    int msaaSamples = 4;
    int renderW = 0;
    int renderH = 0;
    int frameCount = 0;
    double lastDrawMs = 0.0;
    double lastDeformMs = 0.0;
    double lastUploadMs = 0.0;
    const char* glRenderer = nullptr;
    size_t meshVerts = 0;
    size_t meshFaces = 0;
    ImFont* fontRegular = nullptr;
    ImFont* fontSemibold = nullptr;
    ImFont* fontBold = nullptr;
    ImFont* fontMono = nullptr;
    ImFont* fontTitle = nullptr;   // app title (18 px)
    ImFont* fontSmall = nullptr;   // metadata (12 px)

    Camera* camera = nullptr;
    FBHairStudio* studio = nullptr;
    const AnatomyController* controller = nullptr;
    NoseParams* nose = nullptr;
    ExpressionParams* expr = nullptr;
    SkinGradingParams* skin = nullptr;
    EyeGradingParams* eye = nullptr;
    LipDentalParams* lipDental = nullptr;
    MakeupParams* makeup = nullptr;
    glm::vec3 skinTone{0.6f, 0.4f, 0.3f};    // the person's cheek colour, linear
    SkinBuilderState* skinBuilder = nullptr;
    EyeBuilderState* eyeBuilder = nullptr;
    PartAssetLibrary* partLibrary = nullptr;
    FBBrowParams* brow = nullptr;
    FBBeardParams* beard = nullptr;       // facial hair (FBBeardRenderer)
    const FBBeardParams* beardPhoto = nullptr;   // the photo head's own beard; null without one
    FBBrowRenderer* browRenderer = nullptr;
    FBLashParams* lash = nullptr;         // eyelashes as single hairs
    bool lashReady = false;               // this head has lash roots
    SmileStyle* smile = nullptr;          // how this person smiles
    BodySystem* body = nullptr;
    GarmentEngine* garments = nullptr;   // in-app garment engine
    // Phase 20 Face Mesh editor (component selection + sculpt on the real head mesh)
    MeshEditor* meshEditor = nullptr;
    const FaceMeshData* meshData = nullptr;
    std::vector<glm::vec3>* meshUnsculpted = nullptr;   // the same evaluation without the sculpt layer (validation)
    std::string headPath;                                // OBJ of the loaded head
    // Phase 20 character-specific previews (PreviewService): texture for a slot, *stale when it shows an older key;
    // queue = render it if missing. Hair slots render in a cancellable batch (renderHairPreviews).
    std::function<unsigned(const std::string& slot, bool* stale, int priority, bool queue)> preview;
    std::function<void(const std::vector<std::string>& styles)> renderHairPreviews;
    std::function<void()> cancelPreviews;
    int previewPending = 0;
    bool previewHairBatch = false;
    std::string previewHairStyle;
    Timeline* timeline = nullptr;

    int* lightPresetIdx = nullptr;
    float* keyAzDeg = nullptr;
    float* keyElDeg = nullptr;
    float* keyIntensity = nullptr;
    float* fillIntensity = nullptr;
    float* rimIntensity = nullptr;
    float* ambientStrength = nullptr;
    glm::vec3* keyTint = nullptr;
    glm::vec3* fillTint = nullptr;
    float* rigYawDeg = nullptr;
    glm::vec3* bgColor = nullptr;

    int* renderMode = nullptr;
    bool* studioHD = nullptr;
    bool* enablePoreNormal = nullptr;
    bool* enableSSS = nullptr;
    bool generatedSkin = false;   // a photo head whose skin was generated: marks slider, photograph switch
    bool* showHead = nullptr;
    bool* showOral = nullptr;
    bool* showEyes = nullptr;
    bool* showLashes = nullptr;
    bool* showHair = nullptr;
    bool* wireframeOverlay = nullptr;
    bool* autoSyncCollider = nullptr;

    float* overlayAlpha = nullptr;
    float* overlaySplit = nullptr;
    bool* showLandmarks = nullptr;
    std::string* activePhotoView = nullptr;
    bool hasPhotoFront = false, hasPhotoLeft = false, hasPhotoRight = false, hasPhotoBack = false;

    glm::mat4 headModel{1.0f};
    bool dirtyGeometry = false;
    bool dirtyBrows = false;
    bool dirtyAppearance = false;
    int* researchScalarMode = nullptr;
    int* isolateMask = nullptr;
    int* autoBlinkMode = nullptr;
    std::string statusBanner;
};

void applyCharacterCreatorTheme();
void computeCharacterCreatorViewport(int fbWidth, int fbHeight, const CharacterCreatorUIState& ui,
                                     int& vx, int& vy, int& vw, int& vh);
void drawCharacterCreatorUI(CharacterCreatorContext& ctx, CharacterCreatorActions& act, CharacterCreatorUIState& ui);
void destroyCharacterCreatorUI();
// Phase 16 test introspection: undo stack depth / cursor
int studioHistoryDepth();
int studioHistoryCursor();
uint64_t studioHistoryVersion();             // automation state version
void studioHistoryPush(const CharacterCreatorContext& ctx);
void studioHistoryUndo(CharacterCreatorContext& ctx, CharacterCreatorActions& act);   // internal undo (agent)
void studioHistoryRedo(CharacterCreatorContext& ctx, CharacterCreatorActions& act);
bool studioCanUndo();
bool studioCanRedo();

CustomPartAsset captureCustomPartAsset(const std::string& kind, const std::string& name, const CharacterCreatorContext& ctx);
bool applyAndFitCustomPart(const CustomPartAsset& asset, CharacterCreatorContext& ctx, CharacterCreatorActions& act,
                           const std::set<std::string>* locked = nullptr);

} // namespace fb
