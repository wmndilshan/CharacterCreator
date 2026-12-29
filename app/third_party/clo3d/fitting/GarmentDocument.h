#pragma once
// Persistent Garment Document Model (Phase 10 / M2-M3).
//
// Makes garments persistent, versioned, identifiable, validated, and editable domain
// documents backed deterministically by the registered C++ pattern generators and
// SewnGarmentBuilder. Nothing here alters XPBD equations, collision offsets (8 mm),
// estimated fabric preset values, or registered construction fingerprints.
//
// Separation of concepts:
//   - documentId:               stable UUID/identifier across edits and saves
//   - revision:                 monotonically increasing design revision counter (>= 1)
//   - constructionFingerprint:  deterministic FNV-1a 64-bit hash of SewnGarment geometry+seams
//   - simulation/analysis IDs:  transient runtime job / analysis run identifiers
//
// Authoritative geometry source (M2/M3): parametric generator + SewnGarmentBuilder.
// Free-form 2D CAD curve editing (PatternEditor) remains disconnected until M5.

#include "AvatarGarments.h"
#include "BlouseGarments.h"
#include "BoxerBriefsGarments.h"
#include "BriefsGarments.h"
#include "FabricPresets.h"
#include "MeasuredFabric.h"
#include "PatternModel.h"
#include "SareeBlouseGarments.h"
#include "SchoolUniformGarments.h"
#include "TrouserGarments.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifdef near
#undef near
#endif
#ifdef far
#undef far
#endif
#endif

namespace clo3d::doc {

constexpr const char* kDocumentSchema = "clo3d.garment_document";
// v3 (2026-12-04): editable pattern (garmentKind "pattern"), fabric library (visual and physical kept separate),
// scene / render settings. v2 documents are read and upgraded in memory (migratedFromSchemaVersion = 2).
// v4 (2026-12-04, phase 12): garmentKind "outfit" (several garment instances sharing one fabric library, scene,
// avatar, simulation settings and revision history; docs/engineering/PHASE_12_IMPLEMENTATION_REPORT.md) and the
// registered kinds "aline_skirt" / "fitted_tee". Single-garment v2 / v3 documents read unchanged (no outfit section);
// they are only turned into outfits by an explicit command (wrapSingleGarmentAsOutfit), never implicitly.
constexpr int kCurrentSchemaVersion = 4;
constexpr int kOldestReadableSchemaVersion = 2;

enum class MaterialProvenanceStatus {
    Estimated = 0,
    Synthetic = 1,
    MeasuredUnverified = 2,
    PhysicalDataVerified = 3,
};

inline const char* provenanceToString(MaterialProvenanceStatus st) {
    switch (st) {
        case MaterialProvenanceStatus::Estimated: return "ESTIMATED";
        case MaterialProvenanceStatus::Synthetic: return "SYNTHETIC";
        case MaterialProvenanceStatus::MeasuredUnverified: return "MEASURED_UNVERIFIED";
        case MaterialProvenanceStatus::PhysicalDataVerified: return "PHYSICAL_DATA_VERIFIED";
    }
    return "ESTIMATED";
}

inline bool parseProvenanceString(const std::string& s, MaterialProvenanceStatus& out) {
    if (s == "ESTIMATED") { out = MaterialProvenanceStatus::Estimated; return true; }
    if (s == "SYNTHETIC" || s == "TEST_ONLY") { out = MaterialProvenanceStatus::Synthetic; return true; }
    if (s == "MEASURED_UNVERIFIED" || s == "MEASURED") { out = MaterialProvenanceStatus::MeasuredUnverified; return true; }
    if (s == "PHYSICAL_DATA_VERIFIED") { out = MaterialProvenanceStatus::PhysicalDataVerified; return true; }
    return false;
}

inline std::string fabricPresetIdToString(FabricPresetId id) {
    switch (id) {
        case FabricPresetId::CottonJersey: return "cotton_jersey";
        case FabricPresetId::Denim: return "denim";
        case FabricPresetId::WovenBlouse: return "woven_blouse";
        case FabricPresetId::SilkLike: return "silk_like";
        case FabricPresetId::CottonSaree: return "cotton_saree";
        case FabricPresetId::SyntheticSaree: return "synthetic_saree";
        case FabricPresetId::CottonPetticoat: return "cotton_petticoat";
        case FabricPresetId::ZariBorder: return "zari_border";
        case FabricPresetId::SchoolCotton: return "school_cotton";
        case FabricPresetId::TieWoven: return "tie_woven";
    }
    return "cotton_jersey";
}

inline bool parseFabricPresetId(const std::string& s, FabricPresetId& out) {
    if (s == "cotton_jersey") { out = FabricPresetId::CottonJersey; return true; }
    if (s == "denim") { out = FabricPresetId::Denim; return true; }
    if (s == "woven_blouse") { out = FabricPresetId::WovenBlouse; return true; }
    if (s == "silk_like") { out = FabricPresetId::SilkLike; return true; }
    if (s == "cotton_saree") { out = FabricPresetId::CottonSaree; return true; }
    if (s == "synthetic_saree") { out = FabricPresetId::SyntheticSaree; return true; }
    if (s == "cotton_petticoat") { out = FabricPresetId::CottonPetticoat; return true; }
    if (s == "zari_border") { out = FabricPresetId::ZariBorder; return true; }
    if (s == "school_cotton") { out = FabricPresetId::SchoolCotton; return true; }
    if (s == "tie_woven") { out = FabricPresetId::TieWoven; return true; }
    return false;
}

inline FabricPresetId defaultFabricPresetForKind(const std::string& kind) {
    if (kind == "jeans" || kind == "shorts") return FabricPresetId::Denim;
    if (kind == "boxer_shorts" || kind == "blouse") return FabricPresetId::WovenBlouse;
    if (kind == "school_uniform") return FabricPresetId::SchoolCotton;
    if (kind == "saree_blouse" || kind == "saree_nivi" || kind == "saree_kandyan") return FabricPresetId::SilkLike;
    return FabricPresetId::CottonJersey;
}

inline std::string fitPoseForKind(const std::string& kind) {
    if (kind == "blouse" || kind == "setin_tee" || kind == "school_uniform" ||
        kind == "saree_blouse" || kind == "saree_nivi" || kind == "saree_kandyan") return "a_pose";
    if (kind == "jeans" || kind == "shorts" || kind == "boxer_shorts" || kind == "briefs" || kind == "boxer_briefs")
        return "trouser_fit";
    return "rest_pose";
}

inline int fitPoseClipForKind(const std::string& kind) {
    if (kind == "blouse" || kind == "setin_tee" || kind == "school_uniform" ||
        kind == "saree_blouse" || kind == "saree_nivi" || kind == "saree_kandyan") return MotionController::kAPoseClip;
    if (kind == "jeans" || kind == "shorts" || kind == "boxer_shorts" || kind == "briefs" || kind == "boxer_briefs")
        return MotionController::kTrouserFitClip;
    return -1;
}

inline uint64_t computeSewnFingerprint(const SewnGarment& s) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const void* p, size_t n) {
        const auto* b = static_cast<const unsigned char*>(p);
        for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    };
    for (const auto* m : {&s.flatMesh, &s.placedMesh}) {
        mix(m->vertices.data(), m->vertices.size() * sizeof(Vec3));
        mix(m->indices.data(), m->indices.size() * sizeof(uint32_t));
    }
    mix(s.placedMesh.normals.data(), s.placedMesh.normals.size() * sizeof(Vec3));
    for (const auto& sp : s.sewing) {
        mix(&sp.a, sizeof(sp.a));
        mix(&sp.b, sizeof(sp.b));
        mix(&sp.seam, sizeof(sp.seam));
    }
    return h;
}

inline std::string hex64(uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof(b), "%016llx", static_cast<unsigned long long>(v));
    return b;
}

inline std::string nowIsoUtc() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec);
    return buf;
}

inline std::string generateDocumentId() {
    static std::mt19937_64 rng(std::random_device{}() ^
                               static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
    const uint64_t a = rng();
    const uint32_t b = static_cast<uint32_t>(rng() & 0xffffffffu);
    char buf[48];
    std::snprintf(buf, sizeof(buf), "gdoc_%016llx_%08x",
                  static_cast<unsigned long long>(a), static_cast<unsigned int>(b));
    return buf;
}

struct MaterialAssignment {
    std::string presetId = "cotton_jersey";
    bool presetOverride = false;
    MaterialProvenanceStatus provenanceStatus = MaterialProvenanceStatus::Estimated;
    std::string verifiedDatasetPath;
    std::string verifiedDatasetSha256;
    std::string provenanceNote = "Estimated simulation preset - NOT laboratory calibrated";
};

struct AppearanceSettings {
    bool customColor = false;
    Vec3 color{0.16f, 0.30f, 0.62f};
    float roughness = 0.85f;
    bool showDetails = true;
};

struct DocumentSimulationSettings {
    std::string quality = "accurate"; // "accurate" (8 substeps) | "interactive" (4 substeps)
    int substeps = 8;
    int iterations = 6;
    float collisionOffsetM = 0.008f; // Production 8 mm body-cloth offset
    float meshSpacingM = 0.025f;
    // Pattern documents only. Besides keeping cloth particles outside the body, resolve body features that pass between
    // them (BodyClothTriangleContact.h). Opt-in: false reproduces every earlier result, and is not written to files.
    bool surfaceContact = false;
    // Pattern documents only: cloth does not pass through itself (ClothTriangleCollision.h). Opt-in in the same way.
    bool selfCollision = false;
    // Pattern documents only (phase 18): seams bend like pressed cloth instead of hinging freely (ClothSimSettings::seamBending),
    // and the body holds the cloth by friction in proportion to the contact pressure (ClothSimSettings::coulombFriction) with
    // the fabric preset's coefficient. Opt-in in the same way.
    bool pressedSeams = false;
    bool contactFriction = false;
    // Pattern documents only (phase 19): the points sewn into one stitch meet the body as one point
    // (ClothSimSettings::weldSeamContact, in place of the post-collision seam pass), and the garment moves on the body:
    // cloth slips where its tension exceeds what friction can hold (ClothSimSettings::frictionAgainstTension, measured against
    // the skin's motion in every substep) and a closed waist can slide down and tilt (bandRide). Opt-in in the same way.
    bool joinedSeams = false;
    bool movingFit = false;
    // Pattern documents only (phase 20): cloth cannot pass through cloth while the garment moves (ClothSimSettings::crossingGuard,
    // with selfCollision or in an outfit), and stretch and shear are measured along the threads of every triangle instead of
    // along the mesh edges (ClothSimSettings::triangleMembrane). Opt-in in the same way.
    bool crossingGuard = false;
    bool threadStretch = false;
    bool postCollisionSeamPassesOverride = false;
    int postCollisionSeamPasses = 1;
};

struct AvatarReference {
    std::string avatarId = "smpl_neutral";
    std::string assetRelativePath = "avatars/smpl";
    std::string fitPose = "trouser_fit";
    bool requirePoseCorrectives = true;
};

struct ConstructionMetadata {
    uint64_t fingerprint = 0;
    std::string fingerprintHex;
    size_t panelCount = 0;
    size_t seamCount = 0;
    size_t vertexCount = 0;
    size_t triangleCount = 0;
    std::vector<std::string> panelNames;
    std::string authoritativeSource = "parametric_generator";
    std::string patternExtensionNote =
        "M2/M3 parametric generator + SewnGarmentBuilder; free-form 2D CAD curve editing deferred to M5";
};

struct ParameterDelta {
    std::string param;
    nlohmann::json before;
    nlohmann::json after;
};

struct RevisionEntry {
    uint64_t revision = 1;
    std::string timestampIso;
    std::string actor = "user";
    std::string source = "desktop";
    std::string summary;
    std::string fingerprintHex;
    std::vector<ParameterDelta> changes;
};

struct SetInTeeStyle {
    float chestEase = 0.12f;
    // CharacterCreator: neckline, sleeve length and "tucked in": the hem ends inside the waistband of the trousers or skirt,
    // which are fitted without pushing against it (OutfitBuilder), as cloth pressed flat between a waistband and the body
    float neckHalfWidth = 0.075f, frontNeckDepth = 0.07f, sleeveLength = 0.14f;
    bool tuckedIn = false;
};

struct RevisedSkirtStyle {
    float sweep = 0.50f;
    float length = 0.55f;
    float waistEase = 0.05f;
};

// Fabric library entry (schema v3). VISUAL and PHYSICAL are separate on purpose: editing one never changes the other.
//   visual    render-only appearance (colour, roughness, sheen, optional texture asset reference)
//   physical  the simulation material: an ESTIMATED preset (FabricPresets.h), with its provenance; no laboratory data
//             exists, so PHYSICAL_DATA_VERIFIED requires an existing dataset file (the same rule as `material`)
struct FabricVisual {
    Vec3 color{0.16f, 0.30f, 0.62f};
    float roughness = 0.85f;
    float sheen = 0.35f;
    std::string textureAsset;          // path relative to the document's folder (or absolute); not embedded
    float textureScaleM = 0.10f;       // one texture repeat in metres
    float textureRotationDeg = 0.0f;
};
struct FabricPhysical {
    std::string presetId = "cotton_jersey";
    MaterialProvenanceStatus provenanceStatus = MaterialProvenanceStatus::Estimated;
    std::string verifiedDatasetPath;
    std::string provenanceNote = "Estimated simulation preset - NOT laboratory calibrated";
    // A laboratory record (FabricMeasurementData.h, its JSON form) that replaces the preset's values where it has them
    // (MeasuredFabric.h); null: the preset alone. Read by pattern documents and by the pattern garments of an outfit.
    nlohmann::json measurement;
};
struct FabricEntry {
    std::string id, name, category = "woven";
    FabricVisual visual;
    FabricPhysical physical;
};

// Scene / presentation settings (schema v3): render-only, never read by the solver.
struct SceneSettings {
    Vec3 background{0.16f, 0.17f, 0.19f};
    std::string camera = "front";      // front | back | left | right | three_quarter
    float lightIntensity = 1.0f;       // 0.2 - 3.0
    int width = 1280, height = 720;    // render output size
    bool showAvatar = true;
};

struct DocumentMetadata {
    std::string designer = "CLO3D Atelier User";
    std::string notes;
    std::string createdAtIso;
    std::string updatedAtIso;
    int migratedFromSchemaVersion = 0;
};

// Outfit instance placement: a rigid offset of the garment's initial (pre-fit) arrangement around the body's vertical
// axis (x = 0, z = waist centre). Deterministic and serialisable; the fit then resolves contact as for any garment.
// Bounds (validate): |dx|, |dy|, |dz| <= 0.15 m, |yawDeg| <= 45. All zero = the generator's / pattern's own arrangement.
struct InstancePlacement {
    float dx = 0.0f, dy = 0.0f, dz = 0.0f, yawDeg = 0.0f;
    bool identity() const { return dx == 0.0f && dy == 0.0f && dz == 0.0f && yawDeg == 0.0f; }
};

struct GarmentInstance;   // below: an outfit's garment (holds a GarmentDocument as its garment section)

struct GarmentDocument {
    std::string schema = kDocumentSchema;
    int schemaVersion = kCurrentSchemaVersion;
    std::string documentId;
    std::string name;
    uint64_t revision = 1;
    std::string garmentKind;

    TrouserStyle trouserStyle = TrouserStyle::jeans();
    BoxerBriefsStyle boxerBriefsStyle = BoxerBriefsStyle::boxerBriefs();
    BriefsStyle briefsStyle = BriefsStyle::briefs();
    BlouseStyle blouseStyle{};
    SetInTeeStyle setInTeeStyle{};
    RevisedSkirtStyle revisedSkirtStyle{};
    SchoolUniformConfig schoolUniformStyle{};
    SareeBlouseConfig sareeBlouseStyle{};
    int sareePatternFamily = 0;

    MaterialAssignment material;
    AppearanceSettings appearance;
    // Schema v3. pattern: authoritative geometry when garmentKind == "pattern" (empty otherwise).
    pat::PatternData pattern;
    std::vector<FabricEntry> fabrics;
    SceneSettings scene;
    DocumentSimulationSettings simulation;
    AvatarReference avatar;
    ConstructionMetadata construction;
    DocumentMetadata metadata;
    std::vector<RevisionEntry> revisionHistory;
    // Schema v4, garmentKind "outfit" only (empty otherwise): the garment instances, in document order.
    std::vector<GarmentInstance> instances;
    uint64_t nextInstance = 1;
};

// One garment of an outfit. `garment` holds the garment section only (garmentKind, name, style parameters, pattern);
// the outfit owns everything shared - fabric library, scene, avatar, simulation settings, revision history - so a
// garment's own copies of those are not serialised and are re-derived from the outfit (componentDocument below).
struct GarmentInstance {
    std::string instanceId;          // stable "g<N>", never reused within a document
    int layer = 0;                   // 0 = innermost; outer layers are fitted over settled inner ones
    bool visible = true;             // hidden instances are kept in the document but not built or rendered
    std::string fabricId;            // outfit fabric library id; "" = the generator's registered default material
    InstancePlacement placement;
    std::string origin;              // provenance, e.g. "style:jeans", "template:aline_skirt", "converted_from:g1"
    GarmentDocument garment;
};

struct ValidationIssue {
    std::string code;
    std::string field;
    std::string message;
};

struct ValidationResult {
    bool valid = false;
    std::string errorCode;
    std::string errorMessage;
    std::vector<ValidationIssue> issues;

    static ValidationResult ok() { return ValidationResult{true, "", "", {}}; }
    static ValidationResult fail(const std::string& code, const std::string& field, const std::string& msg) {
        ValidationResult r;
        r.valid = false;
        r.errorCode = code;
        r.errorMessage = field.empty() ? msg : (field + ": " + msg);
        r.issues.push_back({code, field, msg});
        return r;
    }
};

struct ParameterSpec {
    std::string name;
    std::string label;
    std::string kind; // "float" | "int" | "bool" | "string"
    std::string unit;
    double minVal = 0.0;
    double maxVal = 0.0;
    nlohmann::json currentValue;
    bool readOnly = false;
};

inline const std::vector<std::string>& supportedGarmentKinds() {
    static const std::vector<std::string> kinds = {
        "jeans", "shorts", "boxer_shorts", "briefs", "boxer_briefs", "blouse", "setin_tee", "revised_skirt", "pattern",
        "aline_skirt", "fitted_tee", "school_uniform", "saree_blouse", "saree_nivi", "saree_kandyan", "outfit"
    };
    return kinds;
}

// Registered (generator-backed) garment styles: every supported kind except the free-form pattern and the outfit.
inline bool isRegisteredStyle(const std::string& kind) {
    return kind != "pattern" && kind != "outfit" &&
           std::find(supportedGarmentKinds().begin(), supportedGarmentKinds().end(), kind) != supportedGarmentKinds().end();
}

inline bool isSupportedGarmentKind(const std::string& kind) {
    const auto& k = supportedGarmentKinds();
    return std::find(k.begin(), k.end(), kind) != k.end();
}

inline GarmentDocument createDefault(const std::string& kind, const std::string& customName = "",
                                     const std::string& actor = "user", const std::string& source = "desktop") {
    GarmentDocument doc;
    doc.documentId = generateDocumentId();
    doc.garmentKind = isSupportedGarmentKind(kind) ? kind : "boxer_briefs";
    doc.revision = 1;
    const std::string ts = nowIsoUtc();
    doc.metadata.createdAtIso = ts;
    doc.metadata.updatedAtIso = ts;

    if (doc.garmentKind == "jeans") {
        doc.name = customName.empty() ? "Jeans" : customName;
        doc.trouserStyle = TrouserStyle::jeans();
    } else if (doc.garmentKind == "shorts") {
        doc.name = customName.empty() ? "Denim Shorts" : customName;
        doc.trouserStyle = TrouserStyle::shorts();
    } else if (doc.garmentKind == "boxer_shorts") {
        doc.name = customName.empty() ? "Boxer Shorts" : customName;
        doc.trouserStyle = TrouserStyle::boxerShorts();
    } else if (doc.garmentKind == "briefs") {
        doc.name = customName.empty() ? "Briefs" : customName;
        doc.briefsStyle = BriefsStyle::briefs();
    } else if (doc.garmentKind == "boxer_briefs") {
        doc.name = customName.empty() ? "Boxer Briefs" : customName;
        doc.boxerBriefsStyle = BoxerBriefsStyle::boxerBriefs();
    } else if (doc.garmentKind == "blouse") {
        doc.name = customName.empty() ? "Women's Blouse" : customName;
        doc.blouseStyle = BlouseStyle{};
        // FaceBuilder: closed placket on by default (Phase 19 measurement: front gap max 28 -> 0 mm after the fit,
        // stretch p95 0.090 -> 0.089; motion: 10 of 11 ZD_ECN clips within limits either way). clo3d's default is off.
        doc.blouseStyle.closedPlacket = true;
    } else if (doc.garmentKind == "setin_tee") {
        doc.name = customName.empty() ? "Set-in Sleeve Tee" : customName;
        doc.setInTeeStyle = SetInTeeStyle{};
    } else if (doc.garmentKind == "revised_skirt") {
        doc.name = customName.empty() ? "Half-Circle Skirt" : customName;
        doc.revisedSkirtStyle = RevisedSkirtStyle{};
    } else if (doc.garmentKind == "aline_skirt") {
        doc.name = customName.empty() ? "A-line Skirt" : customName;   // AvatarGarments::skirt (body-sized, no style parameters)
    } else if (doc.garmentKind == "fitted_tee") {
        doc.name = customName.empty() ? "Grown-on Sleeve Tee" : customName;   // AvatarGarments::fittedTee (body-sized)
    } else if (doc.garmentKind == "school_uniform") {
        doc.name = customName.empty() ? "School Uniform" : customName;
        doc.schoolUniformStyle = SchoolUniformConfig{};
        doc.schoolUniformStyle.collision = SchoolUniformConfig::Collision::Exterior;
    } else if (doc.garmentKind == "saree_blouse") {
        doc.name = customName.empty() ? "Saree Blouse" : customName;
        doc.sareeBlouseStyle = SareeBlouseConfig{};
    } else if (doc.garmentKind == "saree_nivi") {
        doc.name = customName.empty() ? "Saree (Nivi)" : customName;
        doc.sareeBlouseStyle = SareeBlouseConfig{};
        doc.sareePatternFamily = 0;
    } else if (doc.garmentKind == "saree_kandyan") {
        doc.name = customName.empty() ? "Saree (Kandyan)" : customName;
        doc.sareeBlouseStyle = SareeBlouseConfig{};
        doc.sareePatternFamily = 1;
    } else if (doc.garmentKind == "pattern" || doc.garmentKind == "outfit") {
        // Free-form pattern: starts empty (or from createPatternDocument's template); one default library fabric.
        // Outfit: starts without garments; the same one-fabric library (shared by all its instances).
        doc.name = customName.empty() ? (doc.garmentKind == "outfit" ? "Outfit" : "Custom Pattern") : customName;
        doc.construction.authoritativeSource = doc.garmentKind == "outfit" ? "outfit_instances" : "editable_pattern";
        doc.construction.patternExtensionNote = doc.garmentKind == "outfit"
            ? "Garment instances (registered generators or editable patterns), layered by the outfit builder (OutfitBuilder.h)"
            : "Editable pattern pieces, seams and placements (PatternModel.h) + SewnGarmentBuilder";
        FabricEntry f;
        f.id = "fabric_1";
        f.name = "Cotton jersey";
        f.category = "knit";
        f.physical.presetId = "cotton_jersey";
        const FabricPreset& cj = FabricPresets::get(FabricPresetId::CottonJersey);
        f.visual.color = cj.baseColor;
        f.visual.roughness = cj.roughness;
        f.visual.sheen = cj.sheen;
        doc.fabrics.push_back(f);
    }

    const FabricPresetId defFab = defaultFabricPresetForKind(doc.garmentKind);
    doc.material.presetId = fabricPresetIdToString(defFab);
    doc.material.presetOverride = false;
    doc.material.provenanceStatus = MaterialProvenanceStatus::Estimated;
    doc.material.provenanceNote = "Estimated simulation preset - NOT laboratory calibrated";

    const FabricPreset& fp = FabricPresets::get(defFab);
    doc.appearance.color = fp.baseColor;
    doc.appearance.roughness = fp.roughness;
    doc.appearance.showDetails = (doc.garmentKind != "boxer_shorts");

    doc.avatar.fitPose = fitPoseForKind(doc.garmentKind);
    doc.simulation.quality = "accurate";
    doc.simulation.substeps = 8;
    doc.simulation.iterations = 6;
    doc.simulation.collisionOffsetM = 0.008f;
    doc.simulation.meshSpacingM = 0.025f;

    doc.revisionHistory.push_back({1, ts, actor, source, "Created garment document (" + doc.garmentKind + ")", "", {}});
    return doc;
}

inline std::vector<ParameterSpec> listParameters(const GarmentDocument& doc) {
    std::vector<ParameterSpec> out;
    auto addF = [&](const std::string& n, const std::string& lbl, const std::string& u, double lo, double hi, float v, bool ro = false) {
        out.push_back({n, lbl, "float", u, lo, hi, v, ro});
    };
    auto addI = [&](const std::string& n, const std::string& lbl, int lo, int hi, int v) {
        out.push_back({n, lbl, "int", "count", double(lo), double(hi), v, false});
    };
    auto addB = [&](const std::string& n, const std::string& lbl, bool v) {
        out.push_back({n, lbl, "bool", "flag", 0.0, 1.0, v, false});
    };

    if (doc.garmentKind == "jeans" || doc.garmentKind == "shorts" || doc.garmentKind == "boxer_shorts") {
        const TrouserStyle& s = doc.trouserStyle;
        addF("waistDrop", "Waist drop", "m", 0.0, 0.12, s.waistDrop);
        addF("hemY", "Hem height above floor", "m", 0.02, 0.45, s.hemY);
        addF("inseam", "Inseam length (0 = full length)", "m", 0.0, 0.90, s.inseam);
        addF("riseBelowCrotch", "Rise below crotch", "m", 0.01, 0.12, s.riseBelowCrotch);
        addF("waistEase", "Waist ease", "ratio", -0.02, 0.30, s.waistEase);
        addF("hipEase", "Hip ease", "ratio", 0.0, 0.35, s.hipEase);
        addF("thighEase", "Thigh ease", "ratio", 0.0, 0.50, s.thighEase);
        addF("kneeMinGirth", "Minimum knee girth", "m", 0.30, 0.80, s.kneeMinGirth);
        addF("openingGirth", "Hem opening girth", "m", 0.25, 0.80, s.openingGirth);
        addF("openingEase", "Hem opening ease", "ratio", 0.0, 0.60, s.openingEase);
        addF("calfEase", "Calf ease", "ratio", 0.0, 0.40, s.calfEase);
        addF("frontShare", "Front girth share", "ratio", 0.35, 0.60, s.frontShare);
        addF("backLegOffset", "Back leg offset", "m", 0.0, 0.16, s.backLegOffset);
        addF("centreBackRaise", "Centre back raise", "m", 0.0, 0.10, s.centreBackRaise);
        addF("waistbandHeight", "Waistband height", "m", 0.015, 0.08, s.waistbandHeight);
        addB("jeansDetails", "Render denim details", s.jeansDetails);
    } else if (doc.garmentKind == "boxer_briefs") {
        const BoxerBriefsStyle& b = doc.boxerBriefsStyle;
        const TrouserStyle& s = b.trouser;
        addF("waistDrop", "Waist drop", "m", 0.0, 0.12, s.waistDrop);
        addF("inseam", "Inseam length", "m", 0.04, 0.40, s.inseam);
        addF("riseBelowCrotch", "Crotch room below body", "m", 0.01, 0.10, s.riseBelowCrotch);
        addF("waistEase", "Waist ease", "ratio", -0.02, 0.25, s.waistEase);
        addF("hipEase", "Hip ease", "ratio", 0.0, 0.30, s.hipEase);
        addF("thighEase", "Thigh ease", "ratio", 0.0, 0.30, s.thighEase);
        addF("openingEase", "Hem opening ease", "ratio", 0.0, 0.30, s.openingEase);
        addF("centreBackRaise", "Centre back raise", "m", 0.0, 0.08, s.centreBackRaise);
        addF("waistbandHeight", "Waistband height", "m", 0.015, 0.06, s.waistbandHeight);
        addF("frontCut", "Gusset front cut", "m", 0.01, 0.12, b.frontCut);
        addF("backCut", "Gusset back cut", "m", 0.01, 0.14, b.backCut);
        addF("inseamCut", "Gusset inseam cut", "m", 0.01, 0.12, b.inseamCut);
        addF("gussetLengthScale", "Gusset length scale", "ratio", 0.70, 1.60, b.gussetLengthScale);
        addF("gussetTipWidth", "Gusset tip width", "m", 0.0, 0.06, b.gussetTipWidth);
        addF("gussetWidth", "Fixed gusset width (0=auto)", "m", 0.0, 0.12, b.gussetWidth);
        addF("centreFrontExtension", "Centre front waist ext", "m", 0.0, 0.06, b.centreFrontExtension);
        addF("centreBackExtension", "Centre back waist ext", "m", 0.0, 0.08, b.centreBackExtension);
        addF("crotchCurveHeightFront", "Front crotch curve depth", "m", 0.02, 0.18, b.crotchCurveHeightFront);
        addF("crotchCurveHeightBack", "Back crotch curve depth", "m", 0.02, 0.20, b.crotchCurveHeightBack);
        addF("hemBandHeight", "Hem band height", "m", 0.01, 0.06, b.hemBandHeight);
        addF("gussetDrop", "Gusset centre drop", "m", 0.0, 0.04, b.gussetDrop);
        addB("bandOnBody", "Bind waistband on body", b.bandOnBody);
    } else if (doc.garmentKind == "briefs") {
        const BriefsStyle& s = doc.briefsStyle;
        addF("waistDrop", "Waist drop", "m", 0.01, 0.14, s.waistDrop);
        addF("waistEase", "Waist ease", "ratio", -0.04, 0.25, s.waistEase);
        addF("hipEase", "Hip ease", "ratio", 0.0, 0.30, s.hipEase);
        addF("sideSeam", "Side seam length", "m", 0.02, 0.18, s.sideSeam);
        addF("backOffset", "Back width offset", "m", 0.0, 0.08, s.backOffset);
        addF("riseEase", "Rise ease", "ratio", -0.05, 0.25, s.riseEase);
        addF("backRiseEase", "Back rise extra ease", "ratio", 0.0, 0.40, s.backRiseEase);
        addF("gussetLength", "Gusset length", "m", 0.06, 0.22, s.gussetLength);
        addF("gussetFrontWidth", "Gusset front width", "m", 0.03, 0.14, s.gussetFrontWidth);
        addF("gussetMidWidth", "Gusset mid width", "m", 0.03, 0.14, s.gussetMidWidth);
        addF("gussetBackWidth", "Gusset back width", "m", 0.04, 0.18, s.gussetBackWidth);
        addF("gussetFrontReach", "Gusset front reach", "m", 0.02, 0.12, s.gussetFrontReach);
        addF("frontScoop", "Front leg scoop", "ratio", 0.10, 0.70, s.frontScoop);
        addF("backFullness", "Back leg fullness", "ratio", 0.05, 0.60, s.backFullness);
        addF("waistbandHeight", "Waistband height", "m", 0.015, 0.07, s.waistbandHeight);
        addF("bindingHeight", "Leg binding height", "m", 0.008, 0.04, s.bindingHeight);
        addB("bindBandAtStart", "Bind waistband at start", s.bindBandAtStart);
        addB("bindLegOpenings", "Bind leg openings", s.bindLegOpenings);
        addB("bandOnBody", "Bind waistband on body", s.bandOnBody);
    } else if (doc.garmentKind == "blouse") {
        const BlouseStyle& s = doc.blouseStyle;
        addF("chestEase", "Chest ease", "ratio", 0.02, 0.30, s.chestEase);
        addF("waistEase", "Waist ease", "ratio", 0.02, 0.30, s.waistEase);
        addF("hipEase", "Hip ease", "ratio", 0.02, 0.30, s.hipEase);
        addF("hemBelowHip", "Hem below hip", "m", -0.10, 0.20, s.hemBelowHip);
        addF("sleeveEase", "Sleeve ease", "ratio", 0.10, 0.60, s.sleeveEase);
        addF("elbowOvershoot", "Elbow overshoot", "m", -0.05, 0.30, s.elbowOvershoot);
        addF("sleeveTaper", "Sleeve taper", "ratio", 0.0, 0.6, s.sleeveTaper);
        addF("capEase", "Sleeve head fullness", "ratio", -0.06, 0.25, s.capEase);
        addF("shoulderExtend", "Shoulder seam out / in", "m", -0.03, 0.05, s.shoulderExtend);
        addF("shoulderSlope", "Shoulder slope", "m", 0.0, 0.06, s.shoulderSlope);
        addF("collarHeight", "Collar height (0 = no collar)", "m", 0.0, 0.08, s.collarHeight);
        addB("openFront", "Open front (worn as a jacket)", s.openFront);
        addF("neckHalfWidth", "Neck half-width", "m", 0.05, 0.12, s.neckHalfWidth);
        addF("frontNeckDepth", "Front neck depth", "m", 0.04, 0.18, s.frontNeckDepth);
        addI("buttons", "Button count", 3, 12, s.buttons);
        addB("closedPlacket", "Closed placket (front fastened between buttons)", s.closedPlacket);
    } else if (doc.garmentKind == "setin_tee") {
        const SetInTeeStyle& s = doc.setInTeeStyle;
        addF("chestEase", "Chest ease", "ratio", 0.02, 0.35, s.chestEase);
        addF("neckHalfWidth", "Neck half-width", "m", 0.05, 0.13, s.neckHalfWidth);
        addF("frontNeckDepth", "Front neck depth", "m", 0.04, 0.18, s.frontNeckDepth);
        addF("sleeveLength", "Sleeve length", "m", 0.03, 0.30, s.sleeveLength);
        addB("tuckedIn", "Tucked into the waistband", s.tuckedIn);
    } else if (doc.garmentKind == "revised_skirt") {
        addF("sweep", "Skirt sweep (1.0=half circle)", "ratio", 0.25, 1.0, doc.revisedSkirtStyle.sweep);
        addF("length", "Skirt length", "m", 0.25, 0.90, doc.revisedSkirtStyle.length);
        addF("waistEase", "Waist ease", "ratio", 0.0, 0.30, doc.revisedSkirtStyle.waistEase);
    } else if (doc.garmentKind == "school_uniform") {
        const SchoolUniformConfig& s = doc.schoolUniformStyle;
        addF("chestEase", "Chest ease", "ratio", 0.02, 0.30, s.chestEase);
        addF("waistEase", "Waist ease", "ratio", 0.02, 0.30, s.waistEase);
        addF("sleeveEase", "Sleeve ease", "ratio", 0.10, 0.60, s.sleeveEase);
        addF("sleeveLength", "Sleeve length", "m", 0.04, 0.45, s.sleeveLength);
        addF("gather", "Skirt gather", "ratio", 1.0, 3.0, s.gather);
        addF("collarHeight", "Collar height", "m", 0.015, 0.06, s.collarHeight);
        addI("buttons", "Button count", 3, 10, s.buttons);
        addB("closedPlacket", "Closed placket", s.closedPlacket);
        addB("tie", "Include school tie", s.tie);
        addB("tieClip", "Include tie clip", s.tieClip);
    } else if (doc.garmentKind == "saree_blouse" || doc.garmentKind == "saree_nivi" || doc.garmentKind == "saree_kandyan") {
        const SareeBlouseConfig& s = doc.sareeBlouseStyle;
        if (doc.garmentKind != "saree_blouse")
            addI("sareePatternFamily", "Pattern family (0=Zari,1=Floral,2=Geom,3=Plain,4=Mod)", 0, 4, doc.sareePatternFamily);
        addF("chestEase", "Blouse chest ease (-1=auto)", "ratio", -1.0, 0.30, s.chestEase);
        addF("lengthBelowWaist", "Blouse hem below waist", "m", -0.06, 0.06, s.lengthBelowWaist);
        addI("hooks", "Hook count", 1, 8, s.hooks);
    }

    // Shared simulation & resolution fields
    addF("meshSpacingM", "Cloth mesh spacing", "m", 0.015, 0.045, doc.simulation.meshSpacingM);
    addF("collisionOffsetM", "Body collision offset (protected 8mm baseline)", "m", 0.008, 0.008, doc.simulation.collisionOffsetM, true);
    if (doc.garmentKind == "pattern" || doc.garmentKind == "outfit")
        addB("surfaceContact", "Surface contact (skin between cloth points, slower fit)", doc.simulation.surfaceContact);
    if (doc.garmentKind == "pattern" || doc.garmentKind == "outfit")
        addB("selfCollision", "Self-collision (folds do not pass through each other, slower fit)", doc.simulation.selfCollision);
    if (doc.garmentKind == "pattern" || doc.garmentKind == "outfit") {
        addB("pressedSeams", "Seams bend like pressed cloth (off: free hinges)", doc.simulation.pressedSeams);
        addB("contactFriction", "Friction in proportion to contact pressure (off: slip damping)", doc.simulation.contactFriction);
        addB("joinedSeams", "Sewn edges meet the body as one (off: each edge separately)", doc.simulation.joinedSeams);
        addB("movingFit", "Moves on the body: cloth and waist slide when they are pulled (off: the waist is held in place)", doc.simulation.movingFit);
        addB("crossingGuard", "Garments and folds cannot pass through each other while they move (off: they are only pushed apart)", doc.simulation.crossingGuard);
        addB("threadStretch", "Stretch and shear along the threads of the cloth (off: along the edges of the mesh)", doc.simulation.threadStretch);
    }
    return out;
}

inline ValidationResult validateOutfitInstances(const GarmentDocument& outfit);   // defined with the outfit helpers below

// Fabric texture references (Phase 12): a path to a PNG or binary PPM image, relative to the document's folder (or
// absolute, for a manual desktop import). The image is never embedded; ".." segments are refused so a document cannot
// point a reader outside its folder tree by a relative path. Whether the file exists is reported separately (a missing
// texture is a render-time warning, never a document or physics error).
inline bool textureReferenceIssue(const std::string& ref, std::string& why) {
    if (ref.empty()) return false;
    if (ref.size() > 512) { why = "texture reference is longer than 512 characters"; return true; }
    for (unsigned char ch : ref)
        if (ch < 0x20 || ch == 0x7F) { why = "texture reference contains a control character"; return true; }
    std::string seg;
    for (size_t i = 0; i <= ref.size(); ++i) {
        if (i == ref.size() || ref[i] == '/' || ref[i] == '\\') {
            if (seg == "..") { why = "texture reference must not contain '..' segments"; return true; }
            seg.clear();
        } else {
            seg += ref[i];
        }
    }
    std::string ext = std::filesystem::path(ref).extension().string();
    for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (ext != ".png" && ext != ".ppm") { why = "texture must be a .png or .ppm file"; return true; }
    return false;
}

inline ValidationResult validate(const GarmentDocument& doc) {
    if (doc.schema != kDocumentSchema) {
        return ValidationResult::fail("UNSUPPORTED_SCHEMA", "schema",
                                      "Expected schema '" + std::string(kDocumentSchema) + "', got '" + doc.schema + "'");
    }
    if (doc.schemaVersion != kCurrentSchemaVersion) {   // older files are upgraded by fromJson before they get here
        return ValidationResult::fail("UNSUPPORTED_SCHEMA", "schemaVersion",
                                      "Unsupported schemaVersion " + std::to_string(doc.schemaVersion) +
                                          " (supported: " + std::to_string(kCurrentSchemaVersion) + ")");
    }
    if (doc.documentId.empty()) {
        return ValidationResult::fail("MISSING_REQUIRED_FIELD", "documentId", "documentId must be non-empty");
    }
    if (doc.name.empty()) {
        return ValidationResult::fail("MISSING_REQUIRED_FIELD", "name", "Document name must be non-empty");
    }
    if (doc.revision < 1) {
        return ValidationResult::fail("OUT_OF_RANGE", "revision", "revision must be >= 1");
    }
    if (!isSupportedGarmentKind(doc.garmentKind)) {
        return ValidationResult::fail("UNKNOWN_GARMENT", "garmentKind", "Unsupported garmentKind '" + doc.garmentKind + "'");
    }

    FabricPresetId unusedPreset{};
    if (!parseFabricPresetId(doc.material.presetId, unusedPreset)) {
        return ValidationResult::fail("INVALID_MATERIAL", "material.presetId", "Unknown fabric preset '" + doc.material.presetId + "'");
    }
    if (doc.material.provenanceStatus == MaterialProvenanceStatus::PhysicalDataVerified) {
        if (doc.material.verifiedDatasetPath.empty() || !std::filesystem::is_regular_file(doc.material.verifiedDatasetPath)) {
            return ValidationResult::fail(
                "UNVERIFIED_MATERIAL", "material.provenanceStatus",
                "Cannot mark material PHYSICAL_DATA_VERIFIED without an existing verified laboratory dataset file");
        }
    }

    if (doc.simulation.quality != "accurate" && doc.simulation.quality != "interactive") {
        return ValidationResult::fail("INVALID_ARGUMENTS", "simulation.quality", "quality must be 'accurate' or 'interactive'");
    }
    if (doc.simulation.substeps != 4 && doc.simulation.substeps != 8) {
        return ValidationResult::fail("OUT_OF_RANGE", "simulation.substeps", "simulation.substeps must be 4 or 8");
    }
    if (doc.simulation.iterations < 1 || doc.simulation.iterations > 64) {
        return ValidationResult::fail("OUT_OF_RANGE", "simulation.iterations", "simulation.iterations must be in [1, 64]");
    }
    if (!std::isfinite(doc.simulation.collisionOffsetM) || std::fabs(doc.simulation.collisionOffsetM - 0.008f) > 1e-6f) {
        return ValidationResult::fail(
            "OUT_OF_RANGE", "simulation.collisionOffsetM",
            "Body-cloth collision offset must remain 0.008 m (8 mm validated production baseline)");
    }

    // Schema v3: fabric library, scene, pattern.
    {
        std::set<std::string> ids;
        for (const FabricEntry& f : doc.fabrics) {
            if (f.id.empty() || !ids.insert(f.id).second)
                return ValidationResult::fail("INVALID_MATERIAL", "fabrics", "fabric id '" + f.id + "' is empty or not unique");
            if (f.name.empty()) return ValidationResult::fail("INVALID_MATERIAL", "fabrics." + f.id + ".name", "fabric name must be non-empty");
            FabricPresetId pid{};
            if (!parseFabricPresetId(f.physical.presetId, pid))
                return ValidationResult::fail("INVALID_MATERIAL", "fabrics." + f.id + ".physical.presetId", "Unknown fabric preset '" + f.physical.presetId + "'");
            if (f.physical.provenanceStatus == MaterialProvenanceStatus::PhysicalDataVerified &&
                (f.physical.verifiedDatasetPath.empty() || !std::filesystem::is_regular_file(f.physical.verifiedDatasetPath)))
                return ValidationResult::fail("UNVERIFIED_MATERIAL", "fabrics." + f.id + ".physical.provenanceStatus",
                                              "Cannot mark a fabric PHYSICAL_DATA_VERIFIED without an existing verified laboratory dataset file");
            if (!f.physical.measurement.is_null()) {
                FabricSpecimenRecord record;
                clo3d::ValidationResult issues;
                if (!FabricMeasurementParser::parseJSON(f.physical.measurement.dump(), record, issues))
                    return ValidationResult::fail("INVALID_MEASUREMENT", "fabrics." + f.id + ".physical.measurement", issues.issues.empty() ? "unreadable record" : issues.issues.front().message);
                if (f.physical.provenanceStatus == MaterialProvenanceStatus::Estimated ||
                    (!record.isRealPhysicalMeasurement() && record.provenance.dataOrigin != "PUBLISHED_LITERATURE_SUMMARY" && f.physical.provenanceStatus != MaterialProvenanceStatus::Synthetic))
                    return ValidationResult::fail("INVALID_MEASUREMENT", "fabrics." + f.id + ".physical.provenanceStatus", "The status does not match the origin of the fabric's record");
            }
            const Vec3 c = f.visual.color;
            if (!(c.x >= 0.0f && c.x <= 1.0f && c.y >= 0.0f && c.y <= 1.0f && c.z >= 0.0f && c.z <= 1.0f))
                return ValidationResult::fail("OUT_OF_RANGE", "fabrics." + f.id + ".visual.color", "colour components must be in [0, 1]");
            if (!(f.visual.roughness >= 0.0f && f.visual.roughness <= 1.0f) || !(f.visual.sheen >= 0.0f && f.visual.sheen <= 1.0f))
                return ValidationResult::fail("OUT_OF_RANGE", "fabrics." + f.id + ".visual", "roughness and sheen must be in [0, 1]");
            if (!(f.visual.textureScaleM >= 0.005f && f.visual.textureScaleM <= 2.0f) || !std::isfinite(f.visual.textureRotationDeg))
                return ValidationResult::fail("OUT_OF_RANGE", "fabrics." + f.id + ".visual.textureScaleM", "texture scale must be 0.005-2 m");
            if (std::string why; textureReferenceIssue(f.visual.textureAsset, why))
                return ValidationResult::fail("INVALID_TEXTURE_REFERENCE", "fabrics." + f.id + ".visual.textureAsset", why);
        }
        const SceneSettings& sc = doc.scene;
        static const std::set<std::string> cams = {"front", "back", "left", "right", "three_quarter"};
        if (!cams.count(sc.camera)) return ValidationResult::fail("OUT_OF_RANGE", "scene.camera", "camera must be front, back, left, right or three_quarter");
        if (!(sc.lightIntensity >= 0.2f && sc.lightIntensity <= 3.0f)) return ValidationResult::fail("OUT_OF_RANGE", "scene.lightIntensity", "light intensity must be 0.2-3.0");
        if (sc.width < 320 || sc.width > 4096 || sc.height < 240 || sc.height > 4096) return ValidationResult::fail("OUT_OF_RANGE", "scene.size", "render size must be 320x240 - 4096x4096");
        const Vec3 b = sc.background;
        if (!(b.x >= 0.0f && b.x <= 1.0f && b.y >= 0.0f && b.y <= 1.0f && b.z >= 0.0f && b.z <= 1.0f))
            return ValidationResult::fail("OUT_OF_RANGE", "scene.background", "background components must be in [0, 1]");
        if (doc.garmentKind != "pattern" && !doc.pattern.pieces.empty())
            return ValidationResult::fail("INVALID_PATTERN", "pattern", "only garmentKind 'pattern' carries editable pattern pieces");
        if (doc.garmentKind == "pattern") {
            // An empty pattern is a valid document being drafted; it cannot be built (buildGarment reports NO_PIECES).
            ValidationResult r;
            for (const pat::Issue& i : pat::validate(doc.pattern, ids)) {
                if (i.severity != "error" || i.code == "NO_PIECES") continue;
                r.issues.push_back({i.code, "pattern.piece" + std::to_string(i.piece) + (i.edge ? ".edge" + std::to_string(i.edge) : ""), i.message});
            }
            if (!r.issues.empty()) {
                r.valid = false;
                r.errorCode = "INVALID_PATTERN";
                r.errorMessage = r.issues.front().field + ": " + r.issues.front().message + (r.issues.size() > 1 ? " (+" + std::to_string(r.issues.size() - 1) + " more)" : "");
                return r;
            }
        }
    }

    // Schema v4: outfit instances (each validated as its own garment against the shared fabric library).
    if (doc.garmentKind == "outfit") {
        const ValidationResult o = validateOutfitInstances(doc);
        if (!o.valid) return o;
    } else if (!doc.instances.empty()) {
        return ValidationResult::fail("INVALID_OUTFIT", "instances", "only garmentKind 'outfit' carries garment instances");
    }

    // Validate all numeric parameter ranges cleanly without clamping.
    for (const auto& p : listParameters(doc)) {
        if (p.kind == "float") {
            const double v = p.currentValue.get<double>();
            if (!std::isfinite(v) || v < p.minVal - 1e-7 || v > p.maxVal + 1e-7) {
                return ValidationResult::fail("OUT_OF_RANGE", "style." + p.name,
                                              p.name + " value " + std::to_string(v) + " outside [" +
                                                  std::to_string(p.minVal) + ", " + std::to_string(p.maxVal) + "]");
            }
        } else if (p.kind == "int") {
            const int v = p.currentValue.get<int>();
            if (v < static_cast<int>(p.minVal) || v > static_cast<int>(p.maxVal)) {
                return ValidationResult::fail("OUT_OF_RANGE", "style." + p.name,
                                              p.name + " value " + std::to_string(v) + " outside [" +
                                                  std::to_string(static_cast<int>(p.minVal)) + ", " +
                                                  std::to_string(static_cast<int>(p.maxVal)) + "]");
            }
        }
    }
    return ValidationResult::ok();
}

inline ValidationResult validateAssets(const GarmentDocument& doc, const std::string& assetDir) {
    namespace fs = std::filesystem;
    if (assetDir.empty() || !fs::is_directory(assetDir)) {
        return ValidationResult::fail("ASSETS_UNAVAILABLE", "assetDir", "Asset directory not found: " + assetDir);
    }
    const fs::path avatarDir = fs::path(assetDir) / doc.avatar.assetRelativePath;
    if (!fs::is_directory(avatarDir)) {
        return ValidationResult::fail("ASSETS_UNAVAILABLE", "avatar.assetRelativePath",
                                      "Avatar directory not found: " + avatarDir.string());
    }
    if (doc.avatar.requirePoseCorrectives && !fs::is_regular_file(avatarDir / "posedirs_207_f16.bin")) {
        return ValidationResult::fail("ASSETS_UNAVAILABLE", "avatar.poseCorrectives",
                                      "Required SMPL pose correctives missing: " + (avatarDir / "posedirs_207_f16.bin").string());
    }
    if (!fs::is_directory(fs::path(assetDir) / "motions" / "zdecn")) {
        return ValidationResult::fail("ASSETS_UNAVAILABLE", "motions",
                                      "Motion directory not found: " + (fs::path(assetDir) / "motions" / "zdecn").string());
    }
    return ValidationResult::ok();
}

inline ValidationResult setParameter(GarmentDocument& doc, const std::string& param, const nlohmann::json& value,
                                     bool dryRun, const std::string& actor = "user", const std::string& source = "desktop",
                                     ParameterDelta* outDelta = nullptr) {
    // Handle material preset and simulation quality explicitly as typed document settings
    if (param == "material.presetId" || param == "material_preset") {
        if (!value.is_string()) return ValidationResult::fail("INVALID_TYPE", param, "Expected string fabric preset id");
        const std::string nextId = value.get<std::string>();
        FabricPresetId pid{};
        if (!parseFabricPresetId(nextId, pid)) {
            return ValidationResult::fail("INVALID_MATERIAL", param, "Unknown fabric preset '" + nextId + "'");
        }
        const ParameterDelta delta{param, doc.material.presetId, nextId};
        if (outDelta) *outDelta = delta;
        if (!dryRun) {
            doc.material.presetId = nextId;
            doc.material.presetOverride = (pid != defaultFabricPresetForKind(doc.garmentKind));
            doc.material.provenanceStatus = MaterialProvenanceStatus::Estimated;
            doc.material.provenanceNote = "Estimated simulation preset - NOT laboratory calibrated";
            const FabricPreset& fp = FabricPresets::get(pid);
            if (!doc.appearance.customColor) {
                doc.appearance.color = fp.baseColor;
                doc.appearance.roughness = fp.roughness;
            }
            doc.revision++;
            doc.metadata.updatedAtIso = nowIsoUtc();
            doc.revisionHistory.push_back({doc.revision, doc.metadata.updatedAtIso, actor, source,
                                           "Updated material preset to " + nextId, doc.construction.fingerprintHex, {delta}});
        }
        return ValidationResult::ok();
    }
    if (param == "simulation.quality" || param == "quality") {
        if (!value.is_string()) return ValidationResult::fail("INVALID_TYPE", param, "Expected string 'accurate' or 'interactive'");
        const std::string q = value.get<std::string>();
        if (q != "accurate" && q != "interactive") {
            return ValidationResult::fail("OUT_OF_RANGE", param, "quality must be 'accurate' or 'interactive'");
        }
        const ParameterDelta delta{"simulation.quality", doc.simulation.quality, q};
        if (outDelta) *outDelta = delta;
        if (!dryRun) {
            doc.simulation.quality = q;
            doc.simulation.substeps = (q == "accurate") ? 8 : 4;
            doc.revision++;
            doc.metadata.updatedAtIso = nowIsoUtc();
            doc.revisionHistory.push_back({doc.revision, doc.metadata.updatedAtIso, actor, source,
                                           "Set simulation quality to " + q, doc.construction.fingerprintHex, {delta}});
        }
        return ValidationResult::ok();
    }
    if (param == "name") {
        if (!value.is_string() || value.get<std::string>().empty()) {
            return ValidationResult::fail("INVALID_ARGUMENTS", "name", "Document name must be a non-empty string");
        }
        const std::string nextName = value.get<std::string>();
        const ParameterDelta delta{"name", doc.name, nextName};
        if (outDelta) *outDelta = delta;
        if (!dryRun) {
            doc.name = nextName;
            doc.revision++;
            doc.metadata.updatedAtIso = nowIsoUtc();
            doc.revisionHistory.push_back({doc.revision, doc.metadata.updatedAtIso, actor, source,
                                           "Renamed document to '" + nextName + "'", doc.construction.fingerprintHex, {delta}});
        }
        return ValidationResult::ok();
    }

    const auto specs = listParameters(doc);
    const ParameterSpec* spec = nullptr;
    for (const auto& s : specs) if (s.name == param) { spec = &s; break; }
    if (!spec) {
        return ValidationResult::fail("UNKNOWN_PARAMETER", param,
                                      "Parameter '" + param + "' is not defined for garment kind '" + doc.garmentKind + "'");
    }
    if (spec->readOnly) {
        return ValidationResult::fail("OUT_OF_RANGE", param,
                                      "Parameter '" + param + "' is protected at its validated baseline (" + spec->currentValue.dump() + ")");
    }

    nlohmann::json nextVal;
    if (spec->kind == "float") {
        if (!value.is_number()) return ValidationResult::fail("INVALID_TYPE", param, "Expected numeric value");
        const double v = value.get<double>();
        if (!std::isfinite(v) || v < spec->minVal - 1e-7 || v > spec->maxVal + 1e-7) {
            return ValidationResult::fail("OUT_OF_RANGE", param,
                                          param + " value " + std::to_string(v) + " outside valid range [" +
                                              std::to_string(spec->minVal) + ", " + std::to_string(spec->maxVal) + "]");
        }
        nextVal = static_cast<float>(v);
    } else if (spec->kind == "int") {
        if (!value.is_number_integer()) return ValidationResult::fail("INVALID_TYPE", param, "Expected integer value");
        const int v = value.get<int>();
        if (v < static_cast<int>(spec->minVal) || v > static_cast<int>(spec->maxVal)) {
            return ValidationResult::fail("OUT_OF_RANGE", param,
                                          param + " value " + std::to_string(v) + " outside valid range [" +
                                              std::to_string(static_cast<int>(spec->minVal)) + ", " +
                                              std::to_string(static_cast<int>(spec->maxVal)) + "]");
        }
        nextVal = v;
    } else if (spec->kind == "bool") {
        if (!value.is_boolean()) return ValidationResult::fail("INVALID_TYPE", param, "Expected boolean value");
        nextVal = value.get<bool>();
    }

    const ParameterDelta delta{param, spec->currentValue, nextVal};
    if (outDelta) *outDelta = delta;
    if (dryRun) return ValidationResult::ok();

    if (param == "meshSpacingM") {
        doc.simulation.meshSpacingM = nextVal.get<float>();
    } else if (param == "surfaceContact") {
        doc.simulation.surfaceContact = nextVal.get<bool>();
    } else if (param == "selfCollision") {
        doc.simulation.selfCollision = nextVal.get<bool>();
    } else if (param == "pressedSeams") {
        doc.simulation.pressedSeams = nextVal.get<bool>();
    } else if (param == "contactFriction") {
        doc.simulation.contactFriction = nextVal.get<bool>();
    } else if (param == "joinedSeams") {
        doc.simulation.joinedSeams = nextVal.get<bool>();
    } else if (param == "movingFit") {
        doc.simulation.movingFit = nextVal.get<bool>();
    } else if (param == "crossingGuard") {
        doc.simulation.crossingGuard = nextVal.get<bool>();
    } else if (param == "threadStretch") {
        doc.simulation.threadStretch = nextVal.get<bool>();
    } else if (doc.garmentKind == "jeans" || doc.garmentKind == "shorts" || doc.garmentKind == "boxer_shorts") {
        TrouserStyle& s = doc.trouserStyle;
        if (param == "waistDrop") s.waistDrop = nextVal.get<float>();
        else if (param == "hemY") s.hemY = nextVal.get<float>();
        else if (param == "inseam") s.inseam = nextVal.get<float>();
        else if (param == "riseBelowCrotch") s.riseBelowCrotch = nextVal.get<float>();
        else if (param == "waistEase") s.waistEase = nextVal.get<float>();
        else if (param == "hipEase") s.hipEase = nextVal.get<float>();
        else if (param == "thighEase") s.thighEase = nextVal.get<float>();
        else if (param == "kneeMinGirth") s.kneeMinGirth = nextVal.get<float>();
        else if (param == "openingGirth") s.openingGirth = nextVal.get<float>();
        else if (param == "openingEase") s.openingEase = nextVal.get<float>();
        else if (param == "calfEase") s.calfEase = nextVal.get<float>();
        else if (param == "frontShare") s.frontShare = nextVal.get<float>();
        else if (param == "backLegOffset") s.backLegOffset = nextVal.get<float>();
        else if (param == "centreBackRaise") s.centreBackRaise = nextVal.get<float>();
        else if (param == "waistbandHeight") s.waistbandHeight = nextVal.get<float>();
        else if (param == "jeansDetails") s.jeansDetails = nextVal.get<bool>();
    } else if (doc.garmentKind == "boxer_briefs") {
        BoxerBriefsStyle& b = doc.boxerBriefsStyle;
        TrouserStyle& s = b.trouser;
        if (param == "waistDrop") s.waistDrop = nextVal.get<float>();
        else if (param == "inseam") s.inseam = nextVal.get<float>();
        else if (param == "riseBelowCrotch") s.riseBelowCrotch = nextVal.get<float>();
        else if (param == "waistEase") s.waistEase = nextVal.get<float>();
        else if (param == "hipEase") s.hipEase = nextVal.get<float>();
        else if (param == "thighEase") s.thighEase = nextVal.get<float>();
        else if (param == "openingEase") s.openingEase = nextVal.get<float>();
        else if (param == "centreBackRaise") s.centreBackRaise = nextVal.get<float>();
        else if (param == "waistbandHeight") s.waistbandHeight = nextVal.get<float>();
        else if (param == "frontCut") b.frontCut = nextVal.get<float>();
        else if (param == "backCut") b.backCut = nextVal.get<float>();
        else if (param == "inseamCut") b.inseamCut = nextVal.get<float>();
        else if (param == "gussetLengthScale") b.gussetLengthScale = nextVal.get<float>();
        else if (param == "gussetTipWidth") b.gussetTipWidth = nextVal.get<float>();
        else if (param == "gussetWidth") b.gussetWidth = nextVal.get<float>();
        else if (param == "centreFrontExtension") b.centreFrontExtension = nextVal.get<float>();
        else if (param == "centreBackExtension") b.centreBackExtension = nextVal.get<float>();
        else if (param == "crotchCurveHeightFront") b.crotchCurveHeightFront = nextVal.get<float>();
        else if (param == "crotchCurveHeightBack") b.crotchCurveHeightBack = nextVal.get<float>();
        else if (param == "hemBandHeight") b.hemBandHeight = nextVal.get<float>();
        else if (param == "gussetDrop") b.gussetDrop = nextVal.get<float>();
        else if (param == "bandOnBody") b.bandOnBody = nextVal.get<bool>();
    } else if (doc.garmentKind == "briefs") {
        BriefsStyle& s = doc.briefsStyle;
        if (param == "waistDrop") s.waistDrop = nextVal.get<float>();
        else if (param == "waistEase") s.waistEase = nextVal.get<float>();
        else if (param == "hipEase") s.hipEase = nextVal.get<float>();
        else if (param == "sideSeam") s.sideSeam = nextVal.get<float>();
        else if (param == "backOffset") s.backOffset = nextVal.get<float>();
        else if (param == "riseEase") s.riseEase = nextVal.get<float>();
        else if (param == "backRiseEase") s.backRiseEase = nextVal.get<float>();
        else if (param == "gussetLength") s.gussetLength = nextVal.get<float>();
        else if (param == "gussetFrontWidth") s.gussetFrontWidth = nextVal.get<float>();
        else if (param == "gussetMidWidth") s.gussetMidWidth = nextVal.get<float>();
        else if (param == "gussetBackWidth") s.gussetBackWidth = nextVal.get<float>();
        else if (param == "gussetFrontReach") s.gussetFrontReach = nextVal.get<float>();
        else if (param == "frontScoop") s.frontScoop = nextVal.get<float>();
        else if (param == "backFullness") s.backFullness = nextVal.get<float>();
        else if (param == "waistbandHeight") s.waistbandHeight = nextVal.get<float>();
        else if (param == "bindingHeight") s.bindingHeight = nextVal.get<float>();
        else if (param == "bindBandAtStart") s.bindBandAtStart = nextVal.get<bool>();
        else if (param == "bindLegOpenings") s.bindLegOpenings = nextVal.get<bool>();
        else if (param == "bandOnBody") s.bandOnBody = nextVal.get<bool>();
    } else if (doc.garmentKind == "blouse") {
        BlouseStyle& s = doc.blouseStyle;
        if (param == "chestEase") s.chestEase = nextVal.get<float>();
        else if (param == "waistEase") s.waistEase = nextVal.get<float>();
        else if (param == "hipEase") s.hipEase = nextVal.get<float>();
        else if (param == "hemBelowHip") s.hemBelowHip = nextVal.get<float>();
        else if (param == "sleeveEase") s.sleeveEase = nextVal.get<float>();
        else if (param == "elbowOvershoot") s.elbowOvershoot = nextVal.get<float>();
        else if (param == "sleeveTaper") s.sleeveTaper = nextVal.get<float>();
        else if (param == "collarHeight") s.collarHeight = nextVal.get<float>();
        else if (param == "capEase") s.capEase = nextVal.get<float>();
        else if (param == "shoulderExtend") s.shoulderExtend = nextVal.get<float>();
        else if (param == "shoulderSlope") s.shoulderSlope = nextVal.get<float>();
        else if (param == "openFront") s.openFront = nextVal.get<bool>();
        else if (param == "neckHalfWidth") s.neckHalfWidth = nextVal.get<float>();
        else if (param == "frontNeckDepth") s.frontNeckDepth = nextVal.get<float>();
        else if (param == "buttons") s.buttons = nextVal.get<int>();
        else if (param == "closedPlacket") s.closedPlacket = nextVal.get<bool>();
    } else if (doc.garmentKind == "setin_tee") {
        SetInTeeStyle& s = doc.setInTeeStyle;
        if (param == "chestEase") s.chestEase = nextVal.get<float>();
        else if (param == "neckHalfWidth") s.neckHalfWidth = nextVal.get<float>();
        else if (param == "frontNeckDepth") s.frontNeckDepth = nextVal.get<float>();
        else if (param == "sleeveLength") s.sleeveLength = nextVal.get<float>();
        else if (param == "tuckedIn") s.tuckedIn = nextVal.get<bool>();
    } else if (doc.garmentKind == "revised_skirt") {
        if (param == "sweep") doc.revisedSkirtStyle.sweep = nextVal.get<float>();
        else if (param == "length") doc.revisedSkirtStyle.length = nextVal.get<float>();
        else if (param == "waistEase") doc.revisedSkirtStyle.waistEase = nextVal.get<float>();
    } else if (doc.garmentKind == "school_uniform") {
        SchoolUniformConfig& s = doc.schoolUniformStyle;
        if (param == "chestEase") s.chestEase = nextVal.get<float>();
        else if (param == "waistEase") s.waistEase = nextVal.get<float>();
        else if (param == "sleeveEase") s.sleeveEase = nextVal.get<float>();
        else if (param == "sleeveLength") s.sleeveLength = nextVal.get<float>();
        else if (param == "gather") s.gather = nextVal.get<float>();
        else if (param == "collarHeight") s.collarHeight = nextVal.get<float>();
        else if (param == "buttons") s.buttons = nextVal.get<int>();
        else if (param == "closedPlacket") s.closedPlacket = nextVal.get<bool>();
        else if (param == "tie") s.tie = nextVal.get<bool>();
        else if (param == "tieClip") s.tieClip = nextVal.get<bool>();
    } else if (doc.garmentKind == "saree_blouse" || doc.garmentKind == "saree_nivi" || doc.garmentKind == "saree_kandyan") {
        SareeBlouseConfig& s = doc.sareeBlouseStyle;
        if (param == "sareePatternFamily") doc.sareePatternFamily = nextVal.get<int>();
        else if (param == "chestEase") s.chestEase = nextVal.get<float>();
        else if (param == "lengthBelowWaist") s.lengthBelowWaist = nextVal.get<float>();
        else if (param == "hooks") s.hooks = nextVal.get<int>();
    }

    doc.revision++;
    doc.metadata.updatedAtIso = nowIsoUtc();
    doc.revisionHistory.push_back({doc.revision, doc.metadata.updatedAtIso, actor, source,
                                   "Updated " + param + " (" + delta.before.dump() + " -> " + delta.after.dump() + ")",
                                   doc.construction.fingerprintHex, {delta}});
    return ValidationResult::ok();
}

// Builds the garment cleanly through existing registered generators + SewnGarmentBuilder,
// refreshing doc.construction deterministically without modifying simulation physics defaults.
// Pressed seams (simulation.pressedSeams): the stitch line bends like two loose layers of the fabric, its two allowances
// lying behind it. An estimate from the construction, not a measured seam; bonded or topstitched seams are stiffer.
constexpr float kPressedSeamBending = 2.0f;

// Stitching, hems and fasteners of a designed pattern as render-only details (GarmentDetails.h), read from its seams and
// edges: nothing here is simulated, and nothing is drawn that the pattern does not have.
inline void addConstructionDetails(const pat::PatternData& d, AvatarGarment& g) {
    if (!d.design.is_object()) return;
    GarmentDetails& D = g.details;
    std::set<std::pair<uint64_t, uint64_t>> sewn;
    auto name = [&](const pat::SeamEnd& e) {
        const pat::Piece* p = pat::findPiece(d, e.piece);
        const int k = p ? pat::edgeIndex(*p, e.edge) : -1;
        return k < 0 ? std::string() : pat::engineEdgeName(*p, p->edges[static_cast<size_t>(k)]);
    };
    D.addSeamLines(g.sewn, g.pattern);
    D.hardwareColor = Vec3(0.62f, 0.62f, 0.64f);
    D.keepInOutfit = true;
    for (const pat::SeamData& s : d.seams) {
        sewn.insert({s.a.piece, s.a.edge});
        sewn.insert({s.b.piece, s.b.edge});
        if (s.closure != "zip") continue;
        for (const pat::SeamEnd& e : {s.a, s.b}) {   // teeth on the seam, the tape's stitching beside it
            const size_t before = D.strokes.size();
            D.addEdgeOffset(g.sewn, name(e), 0.0015f, [](size_t) { return true; }, 0.002f, 2, 0.003f);   // material 2: metal
            for (size_t k = before; k < D.strokes.size(); ++k) { D.strokes[k].dash = 0.0016f; D.strokes[k].gap = 0.0010f; }
            D.addEdgeOffset(g.sewn, name(e), 0.007f, [](size_t) { return true; }, 0.003f);
        }
    }
    for (const pat::Piece& p : d.pieces)
        for (const pat::EdgeData& e : p.edges) {
            const bool hem = e.name.find("Hem") != std::string::npos;
            if (p.layers > 1) D.addEdgeOffset(g.sewn, pat::engineEdgeName(p, e), 0.003f);          // a double piece is edge-stitched all round
            else if (!sewn.count({p.id, e.id})) D.addEdgeOffset(g.sewn, pat::engineEdgeName(p, e), hem ? 0.02f : 0.006f);
        }
}

// 1 for every triangle whose centre lies within pat::kFacingWidth of a faced edge of its piece; empty without facings.
inline std::vector<uint8_t> facedTriangles(const pat::PatternData& d, const SewnGarment& s) {
    std::vector<uint8_t> out;
    const auto& I = s.flatMesh.indices;
    const auto& V = s.flatMesh.vertices;
    for (size_t panel = 0; panel < d.pieces.size(); ++panel) {
        std::vector<std::pair<Vec2, Vec2>> lines;
        for (const pat::EdgeData& e : d.pieces[panel].edges) {
            if (!e.faced) continue;
            const std::string name = pat::engineEdgeName(d.pieces[panel], e);
            for (const auto& [key, nm] : s.edgeNames) {
                const auto it = s.edgeVertices.find(key);
                if (nm != name || it == s.edgeVertices.end()) continue;
                for (size_t k = 1; k < it->second.size(); ++k)
                    lines.push_back({Vec2(V[it->second[k - 1]].x, V[it->second[k - 1]].y), Vec2(V[it->second[k]].x, V[it->second[k]].y)});
            }
        }
        if (lines.empty()) continue;
        out.resize(I.size() / 3, 0);
        for (size_t t = 0; t < out.size(); ++t) {
            if (s.vertexPanel[I[3 * t]] != panel) continue;
            const Vec3 m = (V[I[3 * t]] + V[I[3 * t + 1]] + V[I[3 * t + 2]]) / 3.0f;
            const Vec2 q(m.x, m.y);
            for (const auto& [a, b] : lines) {
                const Vec2 ab = b - a;
                const float u = std::clamp(glm::dot(q - a, ab) / std::max(1e-12f, glm::dot(ab, ab)), 0.0f, 1.0f);
                if (glm::length(q - (a + ab * u)) < pat::kFacingWidth) { out[t] = 1; break; }
            }
        }
    }
    return out;
}

inline ValidationResult buildGarment(GarmentDocument& doc, const BodyLandmarks& L,
                                       const std::array<Vec3, kSmplJointCount>& aPoseJoints,
                                       AvatarGarment& outGarment) {
    const ValidationResult vr = validate(doc);
    if (!vr.valid) return vr;

    const float sp = doc.simulation.meshSpacingM;
    if (doc.garmentKind == "jeans" || doc.garmentKind == "shorts" || doc.garmentKind == "boxer_shorts") {
        TrouserStyle st = doc.trouserStyle;
        if (doc.material.presetOverride) {
            FabricPresetId pid{};
            parseFabricPresetId(doc.material.presetId, pid);
            st.fabric = pid;
        }
        outGarment = TrouserGarments::build(L, st, sp);
        if (doc.garmentKind == "boxer_shorts" && !doc.material.presetOverride) {
            outGarment.sim.bodyFrictionSubstepReference = false;
        }
    } else if (doc.garmentKind == "boxer_briefs") {
        BoxerBriefsStyle st = doc.boxerBriefsStyle;
        if (doc.material.presetOverride) {
            FabricPresetId pid{};
            parseFabricPresetId(doc.material.presetId, pid);
            st.trouser.fabric = pid;
        }
        outGarment = BoxerBriefsGarments::build(L, st, sp);
    } else if (doc.garmentKind == "briefs") {
        BriefsStyle st = doc.briefsStyle;
        if (doc.material.presetOverride) {
            FabricPresetId pid{};
            parseFabricPresetId(doc.material.presetId, pid);
            st.fabric = pid;
        }
        outGarment = BriefsGarments::build(L, st, sp);
    } else if (doc.garmentKind == "blouse") {
        outGarment = BlouseGarments::blouse(L, aPoseJoints, doc.blouseStyle, sp);
        if (doc.material.presetOverride) {
            FabricPresetId pid{};
            parseFabricPresetId(doc.material.presetId, pid);
            FabricPresets::apply(FabricPresets::get(pid), outGarment.sim);
        }
    } else if (doc.garmentKind == "setin_tee") {
        outGarment = AvatarGarments::setInSleeveTee(L, aPoseJoints, sp, doc.setInTeeStyle.chestEase, [&](SetInSleeveTeeParameters& p) {
            const SetInTeeStyle& s = doc.setInTeeStyle;
            p.neckHalfWidth = s.neckHalfWidth;
            p.frontNeckDepth = s.frontNeckDepth;
            p.sleeveLength = s.sleeveLength;
            p.sleeveHemWidth = p.sleeveWidth * (1.0f - 0.08f * s.sleeveLength / 0.14f);
            if (s.tuckedIn) {   // well inside: the cloth rides up over the chest while it is sewn, and trousers may sit low
                p.hemY = L.waistBandY - 0.14f;
                p.hemX = std::max(p.armpitX * 0.95f, L.hipHalfWidth + 0.05f);
            }
        });
        if (doc.material.presetOverride) {
            FabricPresetId pid{};
            parseFabricPresetId(doc.material.presetId, pid);
            FabricPresets::apply(FabricPresets::get(pid), outGarment.sim);
        }
    } else if (doc.garmentKind == "revised_skirt") {
        outGarment = AvatarGarments::circleSkirt(L, doc.revisedSkirtStyle.sweep,
                                                 doc.revisedSkirtStyle.length,
                                                 doc.revisedSkirtStyle.waistEase, sp);
        if (doc.material.presetOverride) {
            FabricPresetId pid{};
            parseFabricPresetId(doc.material.presetId, pid);
            FabricPresets::apply(FabricPresets::get(pid), outGarment.sim);
        }
    } else if (doc.garmentKind == "aline_skirt" || doc.garmentKind == "fitted_tee") {
        outGarment = doc.garmentKind == "aline_skirt" ? AvatarGarments::skirt(L, sp) : AvatarGarments::fittedTee(L, sp);
        if (doc.material.presetOverride) {
            FabricPresetId pid{};
            parseFabricPresetId(doc.material.presetId, pid);
            FabricPresets::apply(FabricPresets::get(pid), outGarment.sim);
        }
    } else if (doc.garmentKind == "school_uniform") {
        SchoolUniformConfig sc = doc.schoolUniformStyle;
        if (doc.material.presetOverride) {
            FabricPresetId pid{};
            parseFabricPresetId(doc.material.presetId, pid);
            sc.frockFabric = pid;
        }
        outGarment = SchoolUniformGarments::build(L, aPoseJoints, sc, sp);
    } else if (doc.garmentKind == "saree_blouse" || doc.garmentKind == "saree_nivi" || doc.garmentKind == "saree_kandyan") {
        outGarment = SareeBlouseGarments::build(L, aPoseJoints, doc.sareeBlouseStyle, sp);
        if (doc.material.presetOverride) {
            FabricPresetId pid{};
            parseFabricPresetId(doc.material.presetId, pid);
            FabricPresets::apply(FabricPresets::get(pid), outGarment.sim);
        }
    } else if (doc.garmentKind == "outfit") {
        return ValidationResult::fail("OUTFIT_BUILD_REQUIRED", "garmentKind",
                                      "an outfit is built by the outfit builder (OutfitBuilder.h: buildOutfit), not as one garment");
    } else if (doc.garmentKind == "pattern") {
        // Editable pattern -> clo3d::Garment + arrangements -> SewnGarmentBuilder (the registered generators' path).
        std::set<std::string> fabricIds;
        for (const FabricEntry& f : doc.fabrics) fabricIds.insert(f.id);
        const std::vector<pat::Issue> issues = pat::validate(doc.pattern, fabricIds);
        if (pat::hasErrors(issues)) {
            ValidationResult r;
            for (const pat::Issue& i : issues)
                if (i.severity == "error") r.issues.push_back({i.code, "pattern.piece" + std::to_string(i.piece), i.message});
            r.valid = false;
            r.errorCode = r.issues.front().code == "NO_PIECES" ? "NO_PIECES" : "INVALID_PATTERN";
            r.errorMessage = r.issues.front().message;
            return r;
        }
        std::vector<PanelArrangement> arrangements;
        outGarment = AvatarGarment{};
        // Deterministic per-piece search over small rigid meshing rotations (pat::toGarment): panels are meshed
        // independently, so each piece keeps the first angle that minimises the missing boundary segments.
        static const float kAngles[] = {0.0f, 0.37f, 1.13f, 2.71f, 4.19f, 7.3f, 11.9f, 17.0f};
        const size_t np = doc.pattern.pieces.size();
        std::vector<float> angles(np, 0.0f);
        // Designed garments (GarmentComposer.h) use the constrained outline at once: the search meshes the garment up to seven
        // times per piece, close to a minute for a long-sleeved dress at 18 mm.
        bool recoverOutline = !doc.pattern.design.empty();
        std::vector<float> built;
        bool builtRecover = false;
        auto attempt = [&](const std::vector<float>& ang) {
            outGarment.pattern = pat::toGarment(doc.pattern, doc.name, L, arrangements, ang, &aPoseJoints);
            outGarment.sewn = SewnGarmentBuilder::build(outGarment.pattern, arrangements, sp, recoverOutline);
            built = ang;
            builtRecover = recoverOutline;
            return outGarment.sewn.missingBoundarySegments + 1000 * outGarment.sewn.warnings.size();
        };
        size_t best = attempt(angles);
        const std::vector<size_t> missing = outGarment.sewn.panelMissing;
        for (size_t pi = 0; pi < np && best > 0; ++pi) {
            if (pi < missing.size() && missing[pi] == 0) continue;   // meshed completely: no rotation of it can help
            float bestAngle = 0.0f;
            for (size_t k = 1; k < sizeof(kAngles) / sizeof(kAngles[0]) && best > 0; ++k) {
                std::vector<float> trial = angles;
                trial[pi] = kAngles[k];
                const size_t m = attempt(trial);
                if (m < best) { best = m; bestAngle = kAngles[k]; }
            }
            angles[pi] = bestAngle;
        }
        if (best > 0) {   // no rotation reproduces every outline: mesh those pieces with the outline as constraints
            recoverOutline = true;
            std::fill(angles.begin(), angles.end(), 0.0f);
        }
        if (built != angles || builtRecover != recoverOutline) attempt(angles);   // the chosen configuration (deterministic)
        pat::unrotateFlat(doc.pattern, angles, outGarment.sewn);
        { std::vector<PanelArrangement> unused; outGarment.pattern = pat::toGarment(doc.pattern, doc.name, L, unused, {}, &aPoseJoints); }   // engine pattern in the pieces' own frame
        std::string rotText;
        for (float a : angles) { char buf[16]; std::snprintf(buf, sizeof(buf), "%s%.2f", rotText.empty() ? "" : ",", a); rotText += buf; }
        const std::string usedRotation = rotText;
        doc.construction.patternExtensionNote = "Editable pattern pieces, seams and placements (PatternModel.h) + SewnGarmentBuilder; meshing rotation per piece (deg) " +
                                                usedRotation;
        if (outGarment.sewn.recoveredPanels > 0)
            doc.construction.patternExtensionNote += "; " + std::to_string(outGarment.sewn.recoveredPanels) + " piece(s) meshed with constrained outlines";
        // Physical material per piece (the fabric library's ESTIMATED presets): one fabric -> the garment's material;
        // several -> ClothSimSettings::materials with a material index per triangle (the multi-material path the
        // saree outfit uses). Visual appearance is not read here.
        auto fabricFor = [&](const pat::Piece& p) -> const FabricEntry* {
            const std::string& id = p.fabricId.empty() ? (doc.fabrics.empty() ? std::string() : doc.fabrics.front().id) : p.fabricId;
            for (const FabricEntry& f : doc.fabrics) if (f.id == id) return &f;
            return nullptr;
        };
        std::vector<std::string> pieceFabric;
        std::map<std::string, measured::Fabric> records;   // fabrics with a laboratory record, by "measured:<id>"
        for (const pat::Piece& p : doc.pattern.pieces) {
            const FabricEntry* f = fabricFor(p);
            pieceFabric.push_back(f ? f->physical.presetId : doc.material.presetId);
            if (!f || f->physical.measurement.is_null()) continue;
            FabricSpecimenRecord record;
            clo3d::ValidationResult issues;
            FabricPresetId pid{};
            if (!FabricMeasurementParser::parseJSON(f->physical.measurement.dump(), record, issues) || !parseFabricPresetId(f->physical.presetId, pid))
                return ValidationResult::fail("INVALID_MEASUREMENT", "fabrics." + f->id + ".physical.measurement", "unreadable record");
            pieceFabric.back() = "measured:" + f->id;
            records[pieceFabric.back()] = measured::resolve(record, FabricPresets::get(pid));
        }
        FabricPresetId first{};
        const FabricEntry* firstFabric = fabricFor(doc.pattern.pieces.front());
        parseFabricPresetId(firstFabric ? firstFabric->physical.presetId : doc.material.presetId, first);
        FabricPresets::apply(FabricPresets::get(first), outGarment.sim);
        bool mixed = !records.empty();
        if (mixed)   // warp and weft differ: along and across each piece's own grain
            for (const pat::Piece& p : doc.pattern.pieces) outGarment.sim.panelGrainDirUV.push_back(p.grainEnd - p.grainStart);
        for (const std::string& f : pieceFabric) mixed = mixed || f != pieceFabric.front();
        // A piece of several layers is a material of its own: the mass and stiffness of that many loose layers.
        std::vector<std::pair<std::string, int>> pieceCloth;
        for (size_t i = 0; i < pieceFabric.size(); ++i) { pieceCloth.push_back({pieceFabric[i], doc.pattern.pieces[i].layers}); mixed = mixed || doc.pattern.pieces[i].layers != 1; }
        // A facing is one more layer on the triangles within its width of the edge.
        const std::vector<uint8_t> faced = facedTriangles(doc.pattern, outGarment.sewn);
        if (!faced.empty()) {
            mixed = true;
            for (size_t i = 0, n = pieceFabric.size(); i < n; ++i) {
                bool any = false;
                for (const pat::EdgeData& e : doc.pattern.pieces[i].edges) any = any || e.faced;
                if (any) pieceCloth.push_back({pieceFabric[i], doc.pattern.pieces[i].layers + 1});
            }
        }
        if (mixed) {
            std::vector<std::pair<std::string, int>> unique;
            for (const auto& f : pieceCloth) if (std::find(unique.begin(), unique.end(), f) == unique.end()) unique.push_back(f);
            for (const auto& f : unique) {
                FabricPresetId id{};
                parseFabricPresetId(f.first, id);
                const auto record = records.find(f.first);
                ClothSimSettings::PhysicalMaterial m = record != records.end() ? record->second.material : FabricPresets::physical(FabricPresets::get(id));
                const float n = static_cast<float>(f.second);
                if (f.second != 1) { m.density *= n; m.stretchStiffness *= n; m.bendingStiffness *= n; m.stretchWale *= n; m.stretchCourse *= n; m.shearStiffness *= n; m.bendingWale *= n; m.bendingCourse *= n; }
                outGarment.sim.materials.push_back(m);
            }
            const auto& I = outGarment.sewn.flatMesh.indices;
            outGarment.sewn.triangleMaterial.assign(I.size() / 3, 0);
            for (size_t t = 0; t < I.size() / 3; ++t) {
                const uint32_t panel = outGarment.sewn.vertexPanel[I[3 * t]];
                std::pair<std::string, int> cloth = pieceCloth[panel];
                if (!faced.empty() && faced[t]) ++cloth.second;
                const auto it = std::find(unique.begin(), unique.end(), cloth);
                outGarment.sewn.triangleMaterial[t] = static_cast<uint8_t>(it - unique.begin());
            }
        }
        outGarment.sim.thickness = doc.simulation.collisionOffsetM;   // validated: 8 mm
        outGarment.sim.substeps = doc.simulation.substeps;
        outGarment.sim.iterations = doc.simulation.iterations;
        outGarment.sim.bodyFrictionSubstepReference = false;          // the legacy default of every garment not measured otherwise
        if (doc.simulation.surfaceContact) {
            ClothSimSettings::BodyTriangleContactGroup skin;
            skin.enabled = true;
            for (int r = 0; r < kSmplJointCount; ++r) skin.regions.push_back(static_cast<int8_t>(r));
            skin.cloth.assign(outGarment.sewn.flatMesh.vertices.size(), 1);
            skin.maxStep = 0.002f;   // as the school uniform's hand contacts
            outGarment.sim.bodyTriangleGroups.push_back(skin);
        }
        if (doc.simulation.selfCollision) {
            outGarment.sewn.vertexLayer.assign(outGarment.sewn.flatMesh.vertices.size(), 0);
            outGarment.sim.collision.selfLayers = {0};
            outGarment.sim.collision.weldSeams = true;
        }
        if (doc.simulation.pressedSeams) {
            outGarment.sim.seamBending = kPressedSeamBending;
            outGarment.fit.bandSewnTogether = outGarment.fit.bandEvenTension = true;
            outGarment.fit.bindBandAtStart = true;   // held at its height while the rest is sewn up to it; it slipped by up to 6 cm before
            outGarment.sim.postCollisionSeamPasses = 1;
        }
        if (doc.simulation.contactFriction) {
            outGarment.sim.coulombFriction = true;
            const auto record = records.find(pieceFabric.front());
            outGarment.sim.friction = record != records.end() ? record->second.skinFriction : FabricPresets::get(first).skinFriction;
        }
        // Gathered seams: along the stitch line the longer edge is drawn up to the other one (SewnGarment::gathered).
        for (size_t k = 0, seam = 0; k < outGarment.sewn.sewing.size(); ++k) {
            const SewingPair& p = outGarment.sewn.sewing[k];
            seam = p.seam;
            if (seam >= doc.pattern.seams.size() || !doc.pattern.seams[seam].gather || k + 1 >= outGarment.sewn.sewing.size() || outGarment.sewn.sewing[k + 1].seam != p.seam) continue;
            const SewingPair& q = outGarment.sewn.sewing[k + 1];
            const auto& F = outGarment.sewn.flatMesh.vertices;
            const float la = glm::length(F[p.a] - F[q.a]), lb = glm::length(F[p.b] - F[q.b]);
            if (la > lb) outGarment.sewn.gathered.push_back({p.a, q.a, lb});
            else if (lb > la) outGarment.sewn.gathered.push_back({p.b, q.b, la});
        }
        addConstructionDetails(doc.pattern, outGarment);
        bool legPieces = false, sleevePieces = false;
        for (const pat::Piece& p : doc.pattern.pieces) { legPieces = legPieces || p.placement.mode == "leg"; sleevePieces = sleevePieces || p.placement.mode == "sleeve"; }
        // As the registered tees and trousers: one post-collision seam pass closes the seams at the underarm and the inseam.
        if (legPieces || sleevePieces) outGarment.sim.postCollisionSeamPasses = 1;
        if (doc.simulation.joinedSeams) { outGarment.sim.weldSeamContact = true; outGarment.sim.postCollisionSeamPasses = 0; }
        outGarment.sim.crossingGuard = doc.simulation.crossingGuard;
        outGarment.sim.triangleMembrane = doc.simulation.threadStretch;
        if (doc.simulation.movingFit) outGarment.sim.squeezedHalfway = outGarment.sim.collision.layerInnerPoints = true;   // acts between the garments of an outfit
        if (doc.simulation.movingFit) outGarment.sim.bodyFrictionSubstepReference = outGarment.sim.frictionAgainstTension = true;
        if (doc.simulation.movingFit) outGarment.sim.bandRide.enabled = outGarment.fit.bandSewnTogether = outGarment.fit.bandEvenTension = outGarment.fit.bindBandAtStart = true;
        if (legPieces && doc.simulation.movingFit) {
            const SewnGarment& w = outGarment.sewn;
            std::vector<float> middle(doc.pattern.pieces.size(), 0.0f);
            for (size_t i = 0; i < w.placedMesh.vertices.size(); ++i) middle[w.vertexPanel[i]] += w.placedMesh.vertices[i].x;
            auto& side = outGarment.fit.legSide;
            side.assign(w.placedMesh.vertices.size(), 0);
            for (size_t i = 0; i < side.size(); ++i)
                if (doc.pattern.pieces[w.vertexPanel[i]].placement.mode == "leg") side[i] = middle[w.vertexPanel[i]] > 0.0f ? int8_t{1} : int8_t{-1};
            for (int pass = 0; pass < 4; ++pass)   // where the left and the right are sewn together, the crotch seam, the stitch belongs to neither
                for (const SewingPair& s : w.sewing) if (side[s.a] != side[s.b]) side[s.a] = side[s.b] = 0;
            outGarment.fit.legSideBelowY = L.crotchY + 0.02f;
        }
        if (legPieces) {
            outGarment.fit.bindBandAtStart = true;
            // Under the crotch the way out of the body is down, not across to the other thigh (TrouserGarments::build).
            SewnGarment& w = outGarment.sewn;
            for (size_t i = 0; i < w.placedMesh.vertices.size() && i < w.placedMesh.normals.size(); ++i) {
                const Vec3& p = w.placedMesh.vertices[i];
                if (doc.pattern.pieces[w.vertexPanel[i]].placement.mode == "leg" && std::abs(p.x) < 0.02f && p.y < L.crotchY)
                    w.placedMesh.normals[i] = Vec3(0.0f, -1.0f, 0.0f);
            }
        }
        for (const pat::Piece& p : doc.pattern.pieces)
            for (size_t k = 0; k < p.edges.size(); ++k) {
                if (!p.edges[k].band) continue;
                outGarment.fit.bandEdges.push_back(pat::engineEdgeName(p, p.edges[k]));
                if (p.edges[k].name == "Top Edge") outGarment.sim.bandRide.heldEdges.push_back(outGarment.fit.bandEdges.back());
                if (p.layers > 1 || p.edges[k].faced) outGarment.sim.bandRide.firmEdges.push_back(outGarment.fit.bandEdges.back());
                // A trouser waist cut higher at the centre back is bound there at one point, or its seam would stay open.
                const float rise = p.vertices[(k + 1) % p.vertices.size()].p.y - p.vertices[k].p.y;
                if (p.placement.mode == "leg" && std::abs(rise) > 0.001f) outGarment.fit.bandSewnTogether = true;
            }
        outGarment.fitPoseClip = doc.pattern.fitPose == "a_pose" ? MotionController::kAPoseClip
                               : doc.pattern.fitPose == "trouser_fit" ? MotionController::kTrouserFitClip
                               : doc.pattern.fitPose == "a_pose+trouser_fit" ? MotionController::kAPoseTrouserFitClip : -1;
    } else {
        return ValidationResult::fail("UNKNOWN_GARMENT", "garmentKind", "Unsupported garmentKind: " + doc.garmentKind);
    }

    if (!outGarment.sewn.warnings.empty() || outGarment.sewn.missingBoundarySegments != 0 ||
        outGarment.sewn.flatMesh.vertices.empty()) {
        std::string reason = "garment construction reported " + std::to_string(outGarment.sewn.warnings.size()) +
                             " warning(s), " + std::to_string(outGarment.sewn.missingBoundarySegments) +
                             " missing boundary segment(s)";
        if (!outGarment.sewn.warnings.empty()) reason += ": " + outGarment.sewn.warnings.front();
        return ValidationResult::fail("CONSTRUCTION_FAILED", "garment", reason);
    }

    const uint64_t fp = computeSewnFingerprint(outGarment.sewn);
    doc.construction.fingerprint = fp;
    doc.construction.fingerprintHex = hex64(fp);
    doc.construction.panelCount = outGarment.pattern.panels.size();
    doc.construction.seamCount = outGarment.sewn.seamsBuilt;
    doc.construction.vertexCount = outGarment.sewn.flatMesh.vertices.size();
    doc.construction.triangleCount = outGarment.sewn.flatMesh.indices.size() / 3;
    doc.construction.panelNames.clear();
    for (const auto& p : outGarment.pattern.panels) doc.construction.panelNames.push_back(p.name);
    if (!doc.revisionHistory.empty() && doc.revisionHistory.back().fingerprintHex.empty()) {
        doc.revisionHistory.back().fingerprintHex = doc.construction.fingerprintHex;
    }
    return ValidationResult::ok();
}

inline nlohmann::json styleToJson(const GarmentDocument& doc) {
    nlohmann::json j = nlohmann::json::object();
    for (const auto& p : listParameters(doc)) {
        if (p.name == "meshSpacingM" || p.name == "collisionOffsetM" || p.name == "surfaceContact" || p.name == "selfCollision" || p.name == "pressedSeams" || p.name == "contactFriction" || p.name == "joinedSeams" || p.name == "movingFit" || p.name == "crossingGuard" || p.name == "threadStretch") continue;
        j[p.name] = p.currentValue;
    }
    return j;
}

inline nlohmann::json outfitToJson(const GarmentDocument& outfit);                                // outfit helpers below
inline ValidationResult outfitFromJson(const nlohmann::json& section, GarmentDocument& outfit);

inline nlohmann::json toJson(const GarmentDocument& doc) {
    nlohmann::json j;
    j["schema"] = doc.schema;
    j["schemaVersion"] = doc.schemaVersion;
    j["documentId"] = doc.documentId;
    j["name"] = doc.name;
    j["revision"] = doc.revision;
    j["garmentKind"] = doc.garmentKind;
    j["style"] = styleToJson(doc);

    const FabricPreset& fp = FabricPresets::get(
        [&]() { FabricPresetId id{}; parseFabricPresetId(doc.material.presetId, id); return id; }());
    j["material"] = {
        {"presetId", doc.material.presetId},
        {"presetOverride", doc.material.presetOverride},
        {"presetDisplayName", fp.name},
        {"provenanceStatus", provenanceToString(doc.material.provenanceStatus)},
        {"calibrated", false},
        {"verifiedDatasetPath", doc.material.verifiedDatasetPath},
        {"verifiedDatasetSha256", doc.material.verifiedDatasetSha256},
        {"provenanceNote", doc.material.provenanceNote},
        {"estimatedProperties", {
            {"density_kg_m2", fp.density},
            {"stretch_N_m", fp.stretchStiffness},
            {"bending_Nm", fp.bendingStiffness},
            {"friction", fp.friction},
        }},
    };
    j["appearance"] = {
        {"customColor", doc.appearance.customColor},
        {"color", {doc.appearance.color.x, doc.appearance.color.y, doc.appearance.color.z}},
        {"roughness", doc.appearance.roughness},
        {"showDetails", doc.appearance.showDetails},
        {"renderOnly", true},
    };
    j["simulation"] = {
        {"quality", doc.simulation.quality},
        {"substeps", doc.simulation.substeps},
        {"iterations", doc.simulation.iterations},
        {"collisionOffsetM", doc.simulation.collisionOffsetM},
        {"meshSpacingM", doc.simulation.meshSpacingM},
    };
    if (doc.simulation.surfaceContact) j["simulation"]["surfaceContact"] = true;
    if (doc.simulation.selfCollision) j["simulation"]["selfCollision"] = true;
    if (doc.simulation.pressedSeams) j["simulation"]["pressedSeams"] = true;
    if (doc.simulation.contactFriction) j["simulation"]["contactFriction"] = true;
    if (doc.simulation.joinedSeams) j["simulation"]["joinedSeams"] = true;
    if (doc.simulation.movingFit) j["simulation"]["movingFit"] = true;
    if (doc.simulation.crossingGuard) j["simulation"]["crossingGuard"] = true;
    if (doc.simulation.threadStretch) j["simulation"]["threadStretch"] = true;
    j["avatar"] = {
        {"avatarId", doc.avatar.avatarId},
        {"assetRelativePath", doc.avatar.assetRelativePath},
        {"fitPose", doc.avatar.fitPose},
        {"requirePoseCorrectives", doc.avatar.requirePoseCorrectives},
    };
    j["construction"] = {
        {"fingerprint", doc.construction.fingerprintHex},
        {"panelCount", doc.construction.panelCount},
        {"seamCount", doc.construction.seamCount},
        {"vertexCount", doc.construction.vertexCount},
        {"triangleCount", doc.construction.triangleCount},
        {"panelNames", doc.construction.panelNames},
        {"authoritativeSource", doc.construction.authoritativeSource},
        {"patternExtensionNote", doc.construction.patternExtensionNote},
    };
    j["metadata"] = {
        {"designer", doc.metadata.designer},
        {"notes", doc.metadata.notes},
        {"createdAtIso", doc.metadata.createdAtIso},
        {"updatedAtIso", doc.metadata.updatedAtIso},
        {"migratedFromSchemaVersion", doc.metadata.migratedFromSchemaVersion},
    };
    nlohmann::json hist = nlohmann::json::array();
    for (const auto& r : doc.revisionHistory) {
        nlohmann::json ch = nlohmann::json::array();
        for (const auto& d : r.changes) ch.push_back({{"param", d.param}, {"before", d.before}, {"after", d.after}});
        hist.push_back({
            {"revision", r.revision},
            {"timestampIso", r.timestampIso},
            {"actor", r.actor},
            {"source", r.source},
            {"summary", r.summary},
            {"fingerprint", r.fingerprintHex},
            {"changes", ch},
        });
    }
    j["revisionHistory"] = hist;
    // Schema v3 sections.
    nlohmann::json fabrics = nlohmann::json::array();
    for (const FabricEntry& f : doc.fabrics) {
        FabricPresetId pid{};
        parseFabricPresetId(f.physical.presetId, pid);
        const FabricPreset& p = FabricPresets::get(pid);
        fabrics.push_back({
            {"id", f.id}, {"name", f.name}, {"category", f.category},
            {"visual", {{"color", {f.visual.color.x, f.visual.color.y, f.visual.color.z}}, {"roughness", f.visual.roughness},
                        {"sheen", f.visual.sheen}, {"textureAsset", f.visual.textureAsset}, {"textureScaleM", f.visual.textureScaleM},
                        {"textureRotationDeg", f.visual.textureRotationDeg}, {"renderOnly", true}}},
            {"physical", {{"presetId", f.physical.presetId}, {"presetDisplayName", p.name},
                          {"provenanceStatus", provenanceToString(f.physical.provenanceStatus)}, {"calibrated", false},
                          {"verifiedDatasetPath", f.physical.verifiedDatasetPath}, {"provenanceNote", f.physical.provenanceNote},
                          {"estimatedProperties", {{"density_kg_m2", p.density}, {"stretch_N_m", p.stretchStiffness},
                                                   {"bending_Nm", p.bendingStiffness}, {"friction", p.friction}}}}},
        });
        if (!f.physical.measurement.is_null()) fabrics.back()["physical"]["measurement"] = f.physical.measurement;
    }
    j["fabrics"] = fabrics;
    j["scene"] = {{"background", {doc.scene.background.x, doc.scene.background.y, doc.scene.background.z}}, {"camera", doc.scene.camera},
                  {"lightIntensity", doc.scene.lightIntensity}, {"width", doc.scene.width}, {"height", doc.scene.height},
                  {"showAvatar", doc.scene.showAvatar}, {"renderOnly", true}};
    if (doc.garmentKind == "pattern") j["pattern"] = pat::toJson(doc.pattern);
    if (doc.garmentKind == "outfit") j["outfit"] = outfitToJson(doc);
    return j;
}

inline ValidationResult fromJson(const nlohmann::json& root, GarmentDocument& outDoc) {
    if (!root.is_object()) {
        return ValidationResult::fail("INVALID_JSON", "", "Document root must be a JSON object");
    }

    // Detect legacy minimal ProjectFile v1: {"schemaVersion": 1, "name": "..."}
    if (!root.contains("schema") && root.contains("schemaVersion") && root["schemaVersion"].is_number_integer()) {
        const int sv = root["schemaVersion"].get<int>();
        if (sv == 1) {
            const std::string legacyName = root.value("name", std::string());
            if (legacyName.empty()) {
                return ValidationResult::fail("MISSING_REQUIRED_FIELD", "name", "Legacy v1 project requires non-empty name");
            }
            const std::string kind = root.value("garmentKind", std::string("setin_tee"));
            if (!isSupportedGarmentKind(kind)) {
                return ValidationResult::fail("UNKNOWN_GARMENT", "garmentKind", "Unsupported garmentKind '" + kind + "'");
            }
            outDoc = createDefault(kind, legacyName, "migration", "project_v1_migration");
            outDoc.metadata.migratedFromSchemaVersion = 1;
            outDoc.revisionHistory.push_back({
                outDoc.revision, nowIsoUtc(), "system", "migration",
                "Migrated legacy ProjectFile schemaVersion 1 -> 2 (" + outDoc.garmentKind + ")", "", {}
            });
            return validate(outDoc);
        }
        return ValidationResult::fail("UNSUPPORTED_SCHEMA", "schemaVersion",
                                      "Unsupported legacy project schemaVersion " + std::to_string(sv));
    }

    if (!root.contains("schema") || !root["schema"].is_string()) {
        return ValidationResult::fail("UNSUPPORTED_SCHEMA", "schema", "Missing string field 'schema'");
    }
    const std::string schema = root["schema"].get<std::string>();
    if (schema != kDocumentSchema) {
        return ValidationResult::fail("UNSUPPORTED_SCHEMA", "schema", "Unsupported schema '" + schema + "'");
    }
    if (!root.contains("schemaVersion") || !root["schemaVersion"].is_number_integer()) {
        return ValidationResult::fail("UNSUPPORTED_SCHEMA", "schemaVersion", "Missing integer 'schemaVersion'");
    }
    const int sv = root["schemaVersion"].get<int>();
    if (sv < kOldestReadableSchemaVersion || sv > kCurrentSchemaVersion) {
        return ValidationResult::fail("UNSUPPORTED_SCHEMA", "schemaVersion",
                                      "Unsupported schemaVersion " + std::to_string(sv) + " (readable: " +
                                          std::to_string(kOldestReadableSchemaVersion) + "-" + std::to_string(kCurrentSchemaVersion) + ")");
    }
    if (!root.contains("garmentKind") || !root["garmentKind"].is_string()) {
        return ValidationResult::fail("MISSING_REQUIRED_FIELD", "garmentKind", "Missing string 'garmentKind'");
    }
    const std::string kind = root["garmentKind"].get<std::string>();
    if (!isSupportedGarmentKind(kind)) {
        return ValidationResult::fail("UNKNOWN_GARMENT", "garmentKind", "Unsupported garmentKind '" + kind + "'");
    }
    if (!root.contains("documentId") || !root["documentId"].is_string() || root["documentId"].get<std::string>().empty()) {
        return ValidationResult::fail("MISSING_REQUIRED_FIELD", "documentId", "Missing non-empty 'documentId'");
    }
    if (!root.contains("name") || !root["name"].is_string() || root["name"].get<std::string>().empty()) {
        return ValidationResult::fail("MISSING_REQUIRED_FIELD", "name", "Missing non-empty 'name'");
    }
    if (!root.contains("revision") || !root["revision"].is_number_integer() || root["revision"].get<int64_t>() < 1) {
        return ValidationResult::fail("OUT_OF_RANGE", "revision", "revision must be an integer >= 1");
    }

    GarmentDocument doc = createDefault(kind, root["name"].get<std::string>());
    doc.documentId = root["documentId"].get<std::string>();
    doc.revision = root["revision"].get<uint64_t>();
    doc.revisionHistory.clear();

    if (root.contains("style")) {
        if (!root["style"].is_object()) {
            return ValidationResult::fail("INVALID_TYPE", "style", "'style' must be a JSON object");
        }
        GarmentDocument scratch = doc;
        for (const auto& [k, v] : root["style"].items()) {
            const ValidationResult pr = setParameter(scratch, k, v, false);
            if (!pr.valid) return pr;
        }
        doc.trouserStyle = scratch.trouserStyle;
        doc.boxerBriefsStyle = scratch.boxerBriefsStyle;
        doc.briefsStyle = scratch.briefsStyle;
        doc.blouseStyle = scratch.blouseStyle;
        doc.setInTeeStyle = scratch.setInTeeStyle;
        doc.revisedSkirtStyle = scratch.revisedSkirtStyle;
        doc.schoolUniformStyle = scratch.schoolUniformStyle;
        doc.sareeBlouseStyle = scratch.sareeBlouseStyle;
        doc.sareePatternFamily = scratch.sareePatternFamily;
    }

    if (root.contains("material")) {
        if (!root["material"].is_object()) return ValidationResult::fail("INVALID_TYPE", "material", "'material' must be an object");
        const auto& m = root["material"];
        if (m.contains("presetId")) {
            if (!m["presetId"].is_string()) return ValidationResult::fail("INVALID_TYPE", "material.presetId", "Expected string");
            doc.material.presetId = m["presetId"].get<std::string>();
        }
        doc.material.presetOverride = m.value("presetOverride", doc.material.presetOverride);
        if (m.contains("provenanceStatus")) {
            if (!m["provenanceStatus"].is_string()) return ValidationResult::fail("INVALID_TYPE", "material.provenanceStatus", "Expected string");
            MaterialProvenanceStatus pst{};
            if (!parseProvenanceString(m["provenanceStatus"].get<std::string>(), pst)) {
                return ValidationResult::fail("INVALID_MATERIAL", "material.provenanceStatus",
                                              "Unknown provenanceStatus '" + m["provenanceStatus"].get<std::string>() + "'");
            }
            doc.material.provenanceStatus = pst;
        }
        doc.material.verifiedDatasetPath = m.value("verifiedDatasetPath", std::string());
        doc.material.verifiedDatasetSha256 = m.value("verifiedDatasetSha256", std::string());
        doc.material.provenanceNote = m.value("provenanceNote", doc.material.provenanceNote);
    }

    if (root.contains("appearance") && root["appearance"].is_object()) {
        const auto& a = root["appearance"];
        doc.appearance.customColor = a.value("customColor", false);
        if (a.contains("color") && a["color"].is_array() && a["color"].size() == 3) {
            doc.appearance.color = Vec3(a["color"][0].get<float>(), a["color"][1].get<float>(), a["color"][2].get<float>());
        }
        doc.appearance.roughness = a.value("roughness", doc.appearance.roughness);
        doc.appearance.showDetails = a.value("showDetails", doc.appearance.showDetails);
    }

    if (root.contains("simulation")) {
        if (!root["simulation"].is_object()) return ValidationResult::fail("INVALID_TYPE", "simulation", "'simulation' must be an object");
        const auto& sm = root["simulation"];
        if (sm.contains("quality")) {
            if (!sm["quality"].is_string()) return ValidationResult::fail("INVALID_TYPE", "simulation.quality", "Expected string");
            doc.simulation.quality = sm["quality"].get<std::string>();
        }
        if (sm.contains("substeps")) {
            if (!sm["substeps"].is_number_integer()) return ValidationResult::fail("INVALID_TYPE", "simulation.substeps", "Expected int");
            doc.simulation.substeps = sm["substeps"].get<int>();
        }
        if (sm.contains("iterations")) {
            if (!sm["iterations"].is_number_integer()) return ValidationResult::fail("INVALID_TYPE", "simulation.iterations", "Expected int");
            doc.simulation.iterations = sm["iterations"].get<int>();
        }
        if (sm.contains("collisionOffsetM")) {
            if (!sm["collisionOffsetM"].is_number()) return ValidationResult::fail("INVALID_TYPE", "simulation.collisionOffsetM", "Expected number");
            doc.simulation.collisionOffsetM = sm["collisionOffsetM"].get<float>();
        }
        if (sm.contains("meshSpacingM")) {
            if (!sm["meshSpacingM"].is_number()) return ValidationResult::fail("INVALID_TYPE", "simulation.meshSpacingM", "Expected number");
            doc.simulation.meshSpacingM = sm["meshSpacingM"].get<float>();
        }
        if (sm.contains("surfaceContact")) {
            if (!sm["surfaceContact"].is_boolean()) return ValidationResult::fail("INVALID_TYPE", "simulation.surfaceContact", "Expected boolean");
            doc.simulation.surfaceContact = sm["surfaceContact"].get<bool>();
        }
        if (sm.contains("selfCollision")) {
            if (!sm["selfCollision"].is_boolean()) return ValidationResult::fail("INVALID_TYPE", "simulation.selfCollision", "Expected boolean");
            doc.simulation.selfCollision = sm["selfCollision"].get<bool>();
        }
        for (const auto& [key, target] : {std::pair<const char*, bool*>{"pressedSeams", &doc.simulation.pressedSeams}, {"contactFriction", &doc.simulation.contactFriction},
                                          {"joinedSeams", &doc.simulation.joinedSeams}, {"movingFit", &doc.simulation.movingFit},
                                          {"crossingGuard", &doc.simulation.crossingGuard}, {"threadStretch", &doc.simulation.threadStretch}}) {
            if (!sm.contains(key)) continue;
            if (!sm[key].is_boolean()) return ValidationResult::fail("INVALID_TYPE", std::string("simulation.") + key, "Expected boolean");
            *target = sm[key].get<bool>();
        }
    }

    if (root.contains("avatar") && root["avatar"].is_object()) {
        const auto& av = root["avatar"];
        doc.avatar.avatarId = av.value("avatarId", doc.avatar.avatarId);
        doc.avatar.assetRelativePath = av.value("assetRelativePath", doc.avatar.assetRelativePath);
        doc.avatar.fitPose = av.value("fitPose", doc.avatar.fitPose);
        doc.avatar.requirePoseCorrectives = av.value("requirePoseCorrectives", doc.avatar.requirePoseCorrectives);
    }

    if (root.contains("construction") && root["construction"].is_object()) {
        const auto& cs = root["construction"];
        doc.construction.fingerprintHex = cs.value("fingerprint", std::string());
        if (!doc.construction.fingerprintHex.empty()) {
            try { doc.construction.fingerprint = std::stoull(doc.construction.fingerprintHex, nullptr, 16); } catch (...) {}
        }
        doc.construction.panelCount = cs.value("panelCount", size_t(0));
        doc.construction.seamCount = cs.value("seamCount", size_t(0));
        doc.construction.vertexCount = cs.value("vertexCount", size_t(0));
        doc.construction.triangleCount = cs.value("triangleCount", size_t(0));
        if (cs.contains("panelNames") && cs["panelNames"].is_array()) {
            doc.construction.panelNames.clear();
            for (const auto& pn : cs["panelNames"]) if (pn.is_string()) doc.construction.panelNames.push_back(pn.get<std::string>());
        }
    }

    if (root.contains("metadata") && root["metadata"].is_object()) {
        const auto& md = root["metadata"];
        doc.metadata.designer = md.value("designer", doc.metadata.designer);
        doc.metadata.notes = md.value("notes", doc.metadata.notes);
        doc.metadata.createdAtIso = md.value("createdAtIso", doc.metadata.createdAtIso);
        doc.metadata.updatedAtIso = md.value("updatedAtIso", doc.metadata.updatedAtIso);
        doc.metadata.migratedFromSchemaVersion = md.value("migratedFromSchemaVersion", 0);
    }

    if (root.contains("revisionHistory") && root["revisionHistory"].is_array()) {
        for (const auto& r : root["revisionHistory"]) {
            if (!r.is_object()) continue;
            RevisionEntry re;
            re.revision = r.value("revision", uint64_t(1));
            re.timestampIso = r.value("timestampIso", std::string());
            re.actor = r.value("actor", std::string());
            re.source = r.value("source", std::string());
            re.summary = r.value("summary", std::string());
            re.fingerprintHex = r.value("fingerprint", std::string());
            if (r.contains("changes") && r["changes"].is_array()) {
                for (const auto& ch : r["changes"]) {
                    if (ch.is_object() && ch.contains("param")) {
                        re.changes.push_back({ch.value("param", std::string()), ch.value("before", nlohmann::json()), ch.value("after", nlohmann::json())});
                    }
                }
            }
            doc.revisionHistory.push_back(std::move(re));
        }
    }

    // Schema v3 sections (absent in v2 files: defaults).
    auto readVec3 = [](const nlohmann::json& a, Vec3& out) {
        if (!a.is_array() || a.size() != 3 || !a[0].is_number() || !a[1].is_number() || !a[2].is_number()) return false;
        out = Vec3(a[0].get<float>(), a[1].get<float>(), a[2].get<float>());
        return true;
    };
    if (root.contains("fabrics")) {
        if (!root["fabrics"].is_array()) return ValidationResult::fail("INVALID_TYPE", "fabrics", "'fabrics' must be an array");
        doc.fabrics.clear();
        for (const auto& jf : root["fabrics"]) {
            if (!jf.is_object() || !jf.contains("id") || !jf["id"].is_string())
                return ValidationResult::fail("INVALID_TYPE", "fabrics", "each fabric needs a string 'id'");
            FabricEntry f;
            f.id = jf["id"].get<std::string>();
            f.name = jf.value("name", std::string());
            f.category = jf.value("category", f.category);
            if (jf.contains("visual") && jf["visual"].is_object()) {
                const auto& v = jf["visual"];
                if (v.contains("color") && !readVec3(v["color"], f.visual.color))
                    return ValidationResult::fail("INVALID_TYPE", "fabrics." + f.id + ".visual.color", "Expected [r, g, b]");
                f.visual.roughness = v.value("roughness", f.visual.roughness);
                f.visual.sheen = v.value("sheen", f.visual.sheen);
                f.visual.textureAsset = v.value("textureAsset", std::string());
                f.visual.textureScaleM = v.value("textureScaleM", f.visual.textureScaleM);
                f.visual.textureRotationDeg = v.value("textureRotationDeg", f.visual.textureRotationDeg);
            }
            if (jf.contains("physical") && jf["physical"].is_object()) {
                const auto& p = jf["physical"];
                f.physical.presetId = p.value("presetId", f.physical.presetId);
                if (p.contains("provenanceStatus")) {
                    MaterialProvenanceStatus pst{};
                    if (!p["provenanceStatus"].is_string() || !parseProvenanceString(p["provenanceStatus"].get<std::string>(), pst))
                        return ValidationResult::fail("INVALID_MATERIAL", "fabrics." + f.id + ".physical.provenanceStatus", "Unknown provenanceStatus");
                    f.physical.provenanceStatus = pst;
                }
                f.physical.verifiedDatasetPath = p.value("verifiedDatasetPath", std::string());
                f.physical.provenanceNote = p.value("provenanceNote", f.physical.provenanceNote);
                if (p.contains("measurement") && !p["measurement"].is_null()) f.physical.measurement = p["measurement"];
            }
            doc.fabrics.push_back(std::move(f));
        }
    }
    if (root.contains("scene")) {
        if (!root["scene"].is_object()) return ValidationResult::fail("INVALID_TYPE", "scene", "'scene' must be an object");
        const auto& sc = root["scene"];
        if (sc.contains("background") && !readVec3(sc["background"], doc.scene.background))
            return ValidationResult::fail("INVALID_TYPE", "scene.background", "Expected [r, g, b]");
        doc.scene.camera = sc.value("camera", doc.scene.camera);
        doc.scene.lightIntensity = sc.value("lightIntensity", doc.scene.lightIntensity);
        doc.scene.width = sc.value("width", doc.scene.width);
        doc.scene.height = sc.value("height", doc.scene.height);
        doc.scene.showAvatar = sc.value("showAvatar", doc.scene.showAvatar);
    }
    if (kind == "pattern") {
        if (!root.contains("pattern")) return ValidationResult::fail("MISSING_REQUIRED_FIELD", "pattern", "garmentKind 'pattern' requires a 'pattern' section");
        std::string perr;
        if (!pat::fromJson(root["pattern"], doc.pattern, perr)) return ValidationResult::fail("INVALID_PATTERN", "pattern", perr);
    }
    if (kind == "outfit") {
        if (sv < 4) return ValidationResult::fail("UNSUPPORTED_SCHEMA", "garmentKind", "garmentKind 'outfit' needs schemaVersion 4");
        if (!root.contains("outfit")) return ValidationResult::fail("MISSING_REQUIRED_FIELD", "outfit", "garmentKind 'outfit' requires an 'outfit' section");
        const ValidationResult o = outfitFromJson(root["outfit"], doc);   // after the fabric library (instances reference it)
        if (!o.valid) return o;
    } else if (root.contains("outfit")) {
        return ValidationResult::fail("INVALID_OUTFIT", "outfit", "only garmentKind 'outfit' carries an 'outfit' section");
    }
    if ((kind == "aline_skirt" || kind == "fitted_tee") && sv < 4)
        return ValidationResult::fail("UNSUPPORTED_SCHEMA", "garmentKind", "garmentKind '" + kind + "' needs schemaVersion 4");
    if (sv < kCurrentSchemaVersion) {
        doc.metadata.migratedFromSchemaVersion = sv;
        doc.revisionHistory.push_back({doc.revision, nowIsoUtc(), "system", "migration",
                                       "Read schemaVersion " + std::to_string(sv) + " document; upgraded to " + std::to_string(kCurrentSchemaVersion) + " in memory", "", {}});
    }

    const ValidationResult vr = validate(doc);
    if (!vr.valid) return vr;
    outDoc = std::move(doc);
    return ValidationResult::ok();
}

inline ValidationResult saveToFile(const std::string& path, const GarmentDocument& doc) {
    if (path.empty()) return ValidationResult::fail("IO_ERROR", "path", "Save path must be non-empty");
    const ValidationResult vr = validate(doc);
    if (!vr.valid) return vr;

    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path target(path);
    if (target.has_parent_path()) {
        fs::create_directories(target.parent_path(), ec);
        if (ec) {
            return ValidationResult::fail("IO_ERROR", "path", "Failed to create directory: " + ec.message());
        }
    }

    const std::string serialized = toJson(doc).dump(2) + "\n";
    const fs::path tmpPath(path + ".tmp." + hex64(std::chrono::steady_clock::now().time_since_epoch().count()));
    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            return ValidationResult::fail("IO_ERROR", "path", "Cannot open temporary file for writing: " + tmpPath.string());
        }
        out.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
        out.flush();
        if (!out.good()) {
            out.close();
            fs::remove(tmpPath, ec);
            return ValidationResult::fail("IO_ERROR", "path", "Write failed on temporary file: " + tmpPath.string());
        }
    }

#ifdef _WIN32
    if (!MoveFileExA(tmpPath.string().c_str(), target.string().c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD err = GetLastError();
        fs::remove(tmpPath, ec);
        return ValidationResult::fail("IO_ERROR", "path",
                                      "Atomic replace failed (Win32 error " + std::to_string(err) + ")");
    }
#else
    fs::rename(tmpPath, target, ec);
    if (ec) {
        fs::remove(tmpPath, ec);
        return ValidationResult::fail("IO_ERROR", "path", "Atomic rename failed: " + ec.message());
    }
#endif
    return ValidationResult::ok();
}

inline ValidationResult loadFromFile(const std::string& path, GarmentDocument& outDoc) {
    if (path.empty()) return ValidationResult::fail("IO_ERROR", "path", "Load path must be non-empty");
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return ValidationResult::fail("IO_ERROR", "path", "Cannot open garment document: " + path);
    }
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string contents = ss.str();
    if (contents.empty()) {
        return ValidationResult::fail("INVALID_JSON", "path", "Document file is empty: " + path);
    }
    nlohmann::json root;
    try {
        root = nlohmann::json::parse(contents);
    } catch (const std::exception& e) {
        return ValidationResult::fail("INVALID_JSON", "path", std::string("Malformed JSON: ") + e.what());
    }
    return fromJson(root, outDoc);
}

// ---- Outfit documents (schema v4) -----------------------------------------------------------------------------------

constexpr size_t kMaxOutfitInstances = 8;
constexpr int kMaxOutfitLayer = 7;

inline const FabricEntry* findFabric(const GarmentDocument& d, const std::string& id) {
    for (const FabricEntry& f : d.fabrics) if (f.id == id) return &f;
    return nullptr;
}
inline const GarmentInstance* findInstance(const GarmentDocument& d, const std::string& id) {
    for (const GarmentInstance& i : d.instances) if (i.instanceId == id) return &i;
    return nullptr;
}
inline GarmentInstance* findInstance(GarmentDocument& d, const std::string& id) {
    for (GarmentInstance& i : d.instances) if (i.instanceId == id) return &i;
    return nullptr;
}

// The garment of an instance as a complete single-garment document (the form every garment-level operation - build,
// parameters, pattern commands, validation - already understands). Shared sections come from the outfit; the
// instance's fabric becomes the garment's physical material:
//   * registered style: the fabric's ESTIMATED preset replaces the generator's default only when it differs from it
//     (presetOverride), so assigning a fabric with the registered preset leaves the validated construction untouched;
//     the fabric's colour and roughness are the render appearance;
//   * pattern: pieces without their own fabric use the instance's fabric (else the library's first fabric).
inline GarmentDocument componentDocument(const GarmentDocument& outfit, const GarmentInstance& inst) {
    GarmentDocument c = inst.garment;
    c.schema = kDocumentSchema;
    c.schemaVersion = kCurrentSchemaVersion;
    c.documentId = outfit.documentId + "/" + inst.instanceId;
    c.revision = outfit.revision;
    c.fabrics = outfit.fabrics;
    c.scene = outfit.scene;
    c.simulation = outfit.simulation;
    c.avatar = outfit.avatar;
    c.avatar.fitPose = c.garmentKind == "pattern" ? c.pattern.fitPose : fitPoseForKind(c.garmentKind);
    c.metadata = outfit.metadata;
    c.revisionHistory.clear();
    c.instances.clear();
    const FabricEntry* f = inst.fabricId.empty() ? nullptr : findFabric(outfit, inst.fabricId);
    if (c.garmentKind == "pattern") {
        if (f) for (auto& p : c.pattern.pieces) if (p.fabricId.empty()) p.fabricId = f->id;
    } else {
        const std::string def = fabricPresetIdToString(defaultFabricPresetForKind(c.garmentKind));
        c.material = MaterialAssignment{};
        c.material.presetId = def;
        if (f) {
            c.material.presetOverride = f->physical.presetId != def;
            c.material.presetId = f->physical.presetId;
            c.material.provenanceStatus = f->physical.provenanceStatus;
            c.material.verifiedDatasetPath = f->physical.verifiedDatasetPath;
            c.material.provenanceNote = f->physical.provenanceNote;
            c.appearance.customColor = true;
            c.appearance.color = f->visual.color;
            c.appearance.roughness = f->visual.roughness;
        }
    }
    return c;
}

inline nlohmann::json instanceToJson(const GarmentInstance& i) {
    nlohmann::json g = {{"garmentKind", i.garment.garmentKind}, {"name", i.garment.name}, {"style", styleToJson(i.garment)}};
    if (i.garment.garmentKind == "pattern") g["pattern"] = pat::toJson(i.garment.pattern);
    return {{"instanceId", i.instanceId}, {"layer", i.layer}, {"visible", i.visible}, {"fabricId", i.fabricId},
            {"placement", {{"dx", i.placement.dx}, {"dy", i.placement.dy}, {"dz", i.placement.dz}, {"yawDeg", i.placement.yawDeg}}},
            {"origin", i.origin}, {"garment", g}};
}

inline nlohmann::json outfitToJson(const GarmentDocument& outfit) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& i : outfit.instances) arr.push_back(instanceToJson(i));
    return {{"instances", arr}, {"nextInstance", outfit.nextInstance}};
}

inline ValidationResult validateOutfitInstances(const GarmentDocument& outfit) {
    if (outfit.instances.size() > kMaxOutfitInstances)
        return ValidationResult::fail("OUT_OF_RANGE", "instances", "an outfit holds at most " + std::to_string(kMaxOutfitInstances) + " garments");
    std::set<std::string> ids;
    for (const GarmentInstance& i : outfit.instances) {
        const std::string f = "instances." + i.instanceId;
        if (i.instanceId.size() < 2 || i.instanceId.size() > 7 || i.instanceId[0] != 'g' || !std::all_of(i.instanceId.begin() + 1, i.instanceId.end(), ::isdigit))
            return ValidationResult::fail("INVALID_OUTFIT", "instances", "instance id '" + i.instanceId + "' must be g<N>");
        if (!ids.insert(i.instanceId).second) return ValidationResult::fail("INVALID_OUTFIT", f, "duplicate instance id '" + i.instanceId + "'");
        if (std::stoull(i.instanceId.substr(1)) >= outfit.nextInstance)
            return ValidationResult::fail("INVALID_OUTFIT", "outfit.nextInstance", "nextInstance must exceed every instance number");
        if (i.garment.garmentKind == "outfit" || !isSupportedGarmentKind(i.garment.garmentKind))
            return ValidationResult::fail("INVALID_OUTFIT", f + ".garmentKind", "an outfit garment must be a registered style or a pattern (not '" + i.garment.garmentKind + "')");
        if (i.layer < 0 || i.layer > kMaxOutfitLayer) return ValidationResult::fail("OUT_OF_RANGE", f + ".layer", "layer must be 0-" + std::to_string(kMaxOutfitLayer));
        const InstancePlacement& p = i.placement;
        for (float v : {p.dx, p.dy, p.dz})
            if (!std::isfinite(v) || std::fabs(v) > 0.15f + 1e-6f) return ValidationResult::fail("OUT_OF_RANGE", f + ".placement", "placement offsets must be within +-0.15 m");
        if (!std::isfinite(p.yawDeg) || std::fabs(p.yawDeg) > 45.0f + 1e-4f) return ValidationResult::fail("OUT_OF_RANGE", f + ".placement.yawDeg", "placement rotation must be within +-45 degrees");
        if (!i.fabricId.empty() && !findFabric(outfit, i.fabricId))
            return ValidationResult::fail("INVALID_MATERIAL", f + ".fabricId", "unknown fabric '" + i.fabricId + "'");
        if (!i.garment.instances.empty()) return ValidationResult::fail("INVALID_OUTFIT", f, "outfits cannot be nested");
        ValidationResult r = validate(componentDocument(outfit, i));
        if (!r.valid) {
            r.errorMessage = "garment " + i.instanceId + " ('" + i.garment.name + "'): " + r.errorMessage;
            if (!r.issues.empty()) for (auto& is : r.issues) is.field = f + "." + is.field;
            return r;
        }
    }
    return ValidationResult::ok();
}

inline ValidationResult fromJson(const nlohmann::json& root, GarmentDocument& outDoc);

// Parses the "outfit" section (strict; the outfit's fabric library must already be read). Each garment section is
// read by the single-garment reader (fromJson) as a complete document with the outfit's shared sections, so a garment
// inside an outfit is checked by exactly the same rules as a garment document of its own.
inline ValidationResult outfitFromJson(const nlohmann::json& section, GarmentDocument& outfit) {
    if (!section.is_object()) return ValidationResult::fail("INVALID_TYPE", "outfit", "'outfit' must be an object");
    if (!section.contains("instances") || !section["instances"].is_array())
        return ValidationResult::fail("MISSING_REQUIRED_FIELD", "outfit.instances", "'outfit.instances' must be an array");
    if (!section.contains("nextInstance") || !section["nextInstance"].is_number_integer() || section["nextInstance"].get<int64_t>() < 1)
        return ValidationResult::fail("MISSING_REQUIRED_FIELD", "outfit.nextInstance", "'outfit.nextInstance' must be a positive integer");
    outfit.nextInstance = section["nextInstance"].get<uint64_t>();
    outfit.instances.clear();
    nlohmann::json fabrics = nlohmann::json::array();
    {
        const nlohmann::json full = toJson(outfit);
        fabrics = full["fabrics"];
    }
    for (const auto& ji : section["instances"]) {
        if (!ji.is_object()) return ValidationResult::fail("INVALID_TYPE", "outfit.instances", "each instance must be an object");
        GarmentInstance inst;
        auto str = [&](const char* k, std::string& out, bool required) -> bool {
            if (!ji.contains(k)) return !required;
            if (!ji[k].is_string()) return false;
            out = ji[k].get<std::string>();
            return true;
        };
        if (!str("instanceId", inst.instanceId, true)) return ValidationResult::fail("MISSING_REQUIRED_FIELD", "outfit.instances.instanceId", "string 'instanceId' required");
        const std::string f = "instances." + inst.instanceId;
        if (!str("fabricId", inst.fabricId, false) || !str("origin", inst.origin, false))
            return ValidationResult::fail("INVALID_TYPE", f, "'fabricId' and 'origin' must be strings");
        if (!ji.contains("layer") || !ji["layer"].is_number_integer()) return ValidationResult::fail("INVALID_TYPE", f + ".layer", "integer 'layer' required");
        inst.layer = ji["layer"].get<int>();
        if (!ji.contains("visible") || !ji["visible"].is_boolean()) return ValidationResult::fail("INVALID_TYPE", f + ".visible", "boolean 'visible' required");
        inst.visible = ji["visible"].get<bool>();
        if (ji.contains("placement")) {
            const auto& p = ji["placement"];
            if (!p.is_object()) return ValidationResult::fail("INVALID_TYPE", f + ".placement", "'placement' must be an object");
            for (const auto& [k, v] : p.items()) {
                if (!v.is_number()) return ValidationResult::fail("INVALID_TYPE", f + ".placement." + k, "placement values must be numbers");
                const float x = v.get<float>();
                if (k == "dx") inst.placement.dx = x; else if (k == "dy") inst.placement.dy = x; else if (k == "dz") inst.placement.dz = x;
                else if (k == "yawDeg") inst.placement.yawDeg = x;
                else return ValidationResult::fail("INVALID_OUTFIT", f + ".placement." + k, "unknown placement field '" + k + "'");
            }
        }
        if (!ji.contains("garment") || !ji["garment"].is_object()) return ValidationResult::fail("MISSING_REQUIRED_FIELD", f + ".garment", "object 'garment' required");
        const auto& g = ji["garment"];
        for (const auto& [k, v] : g.items())
            if (k != "garmentKind" && k != "name" && k != "style" && k != "pattern")
                return ValidationResult::fail("INVALID_OUTFIT", f + ".garment." + k,
                                              "a garment section holds garmentKind, name, style and pattern only (shared sections belong to the outfit)");
        if (g.contains("garmentKind") && g["garmentKind"].is_string() && g["garmentKind"].get<std::string>() == "outfit")
            return ValidationResult::fail("INVALID_OUTFIT", f + ".garmentKind", "outfits cannot be nested");
        nlohmann::json wrapper = g;
        wrapper["schema"] = kDocumentSchema;
        wrapper["schemaVersion"] = kCurrentSchemaVersion;
        wrapper["documentId"] = outfit.documentId + "/" + inst.instanceId;
        wrapper["revision"] = 1;
        wrapper["fabrics"] = fabrics;
        GarmentDocument component;
        ValidationResult r = fromJson(wrapper, component);
        if (!r.valid) {
            for (auto& is : r.issues) is.field = f + "." + is.field;
            r.errorMessage = "garment " + inst.instanceId + ": " + r.errorMessage;
            return r;
        }
        component.fabrics.clear();           // shared: the outfit's library
        component.revisionHistory.clear();   // shared: the outfit's history
        inst.garment = std::move(component);
        outfit.instances.push_back(std::move(inst));
    }
    return ValidationResult::ok();
}

// Explicit migration: a single-garment document (any readable version) becomes a one-garment outfit (instance g1),
// keeping its id, revision history, fabric library and scene. Never applied implicitly on load.
inline ValidationResult wrapSingleGarmentAsOutfit(const GarmentDocument& single, GarmentDocument& out,
                                                   const std::string& actor = "user", const std::string& source = "desktop") {
    if (single.garmentKind == "outfit") return ValidationResult::fail("INVALID_OUTFIT", "garmentKind", "the document is already an outfit");
    GarmentDocument o = createDefault("outfit", single.name, actor, source);
    o.documentId = single.documentId;
    o.revision = single.revision + 1;
    o.revisionHistory = single.revisionHistory;
    o.metadata = single.metadata;
    o.scene = single.scene;
    o.simulation = single.simulation;
    o.avatar = single.avatar;
    if (!single.fabrics.empty()) o.fabrics = single.fabrics;
    GarmentInstance inst;
    inst.instanceId = "g1";
    inst.origin = "wrapped_document:" + single.garmentKind;
    inst.garment = single;
    inst.garment.fabrics.clear();
    inst.garment.revisionHistory.clear();
    if (single.garmentKind != "pattern" && single.material.presetOverride) {
        // Keep the explicit physical material as a library fabric (ESTIMATED preset; visual from the appearance).
        FabricEntry f;
        f.id = "fabric_" + std::to_string(o.fabrics.size() + 1);
        f.name = "Material of " + single.name;
        f.physical.presetId = single.material.presetId;
        FabricPresetId pid{};
        parseFabricPresetId(f.physical.presetId, pid);
        const FabricPreset& fp = FabricPresets::get(pid);
        f.visual.color = single.appearance.customColor ? single.appearance.color : fp.baseColor;
        f.visual.roughness = single.appearance.customColor ? single.appearance.roughness : fp.roughness;
        f.visual.sheen = fp.sheen;
        o.fabrics.push_back(f);
        inst.fabricId = f.id;
    }
    o.instances.push_back(std::move(inst));
    o.nextInstance = 2;
    o.revisionHistory.push_back({o.revision, nowIsoUtc(), actor, source, "Converted the single-garment document into an outfit (garment g1)", "", {}});
    const ValidationResult v = validate(o);
    if (!v.valid) return v;
    out = std::move(o);
    return ValidationResult::ok();
}

inline std::vector<ParameterDelta> diffParameters(const GarmentDocument& a, const GarmentDocument& b) {
    std::vector<ParameterDelta> diffs;
    const auto pa = listParameters(a);
    const auto pb = listParameters(b);
    for (const auto& sa : pa) {
        for (const auto& sb : pb) {
            if (sa.name == sb.name && sa.currentValue != sb.currentValue) {
                diffs.push_back({sa.name, sa.currentValue, sb.currentValue});
            }
        }
    }
    if (a.material.presetId != b.material.presetId) {
        diffs.push_back({"material.presetId", a.material.presetId, b.material.presetId});
    }
    if (a.simulation.quality != b.simulation.quality) {
        diffs.push_back({"simulation.quality", a.simulation.quality, b.simulation.quality});
    }
    // Schema v3: summarised (piece/seam counts and per-piece fabric), full sections compared for any change.
    if (pat::toJson(a.pattern) != pat::toJson(b.pattern)) {
        auto summary = [](const GarmentDocument& d) {
            nlohmann::json pcs = nlohmann::json::array();
            for (const auto& p : d.pattern.pieces) pcs.push_back({{"id", p.id}, {"name", p.name}, {"vertices", p.vertices.size()}, {"fabricId", p.fabricId}});
            return nlohmann::json{{"pieces", pcs}, {"seams", d.pattern.seams.size()}};
        };
        diffs.push_back({"pattern", summary(a), summary(b)});
    }
    if (toJson(a)["fabrics"] != toJson(b)["fabrics"]) diffs.push_back({"fabrics", toJson(a)["fabrics"], toJson(b)["fabrics"]});
    if (toJson(a)["scene"] != toJson(b)["scene"]) diffs.push_back({"scene", toJson(a)["scene"], toJson(b)["scene"]});
    // Schema v4: per-instance differences (added / removed garments, then each garment's own parameter diff and its
    // outfit attributes), keyed "instances.<id>...".
    if (a.garmentKind == "outfit" || b.garmentKind == "outfit") {
        auto find = [](const GarmentDocument& d, const std::string& id) -> const GarmentInstance* {
            for (const auto& i : d.instances) if (i.instanceId == id) return &i;
            return nullptr;
        };
        for (const auto& ia : a.instances) {
            const GarmentInstance* ib = find(b, ia.instanceId);
            const std::string key = "instances." + ia.instanceId;
            if (!ib) { diffs.push_back({key, instanceToJson(ia), nullptr}); continue; }
            if (ia.garment.garmentKind != ib->garment.garmentKind) { diffs.push_back({key + ".garmentKind", ia.garment.garmentKind, ib->garment.garmentKind}); continue; }
            for (auto d : diffParameters(componentDocument(a, ia), componentDocument(b, *ib))) {
                if (d.param == "fabrics" || d.param == "scene") continue;   // outfit-level, reported once above
                d.param = key + "." + d.param;
                diffs.push_back(std::move(d));
            }
            const nlohmann::json ja = instanceToJson(ia), jb = instanceToJson(*ib);
            for (const char* f : {"layer", "visible", "fabricId", "placement"})
                if (ja[f] != jb[f]) diffs.push_back({key + "." + f, ja[f], jb[f]});
            if (ia.garment.name != ib->garment.name) diffs.push_back({key + ".name", ia.garment.name, ib->garment.name});
        }
        for (const auto& ib : b.instances)
            if (!find(a, ib.instanceId)) diffs.push_back({"instances." + ib.instanceId, nullptr, instanceToJson(ib)});
    }
    return diffs;
}

} // namespace clo3d::doc
