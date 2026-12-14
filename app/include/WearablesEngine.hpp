#pragma once
// Full clo3d Footwear, Socks & Wearables/Accessories integration for FaceBuilder Phase 20.
// Wraps clo3d::FootwearFactory, clo3d::SockGarments, clo3d::AccessoryFactory and renders all parts
// cleanly in OpenGL 3.3 Core with PBR materials (matte cloth, rubber, leather, suede, patent, metal,
// acetate, gemstone/lens).

#include <GL/glew.h>
#include <glm/glm.hpp>

#include <array>
#include <memory>
#include <string>
#include <vector>

#include "accessories/AccessoryFactory.h"
#include "avatar/CharacterRig.h"
#include "avatar/SkeletalPose.h"
#include "footwear/FootwearFactory.h"
#include "footwear/SockGarments.h"

namespace fb {

struct BodyLights;

struct WearablePartMeshGL {
    GLuint vao = 0;
    GLuint vbo = 0;
    GLuint ebo = 0;
    size_t indexCount = 0;
    size_t vertCapacity = 0;
    size_t idxCapacity = 0;
};

struct WornAccessorySummary {
    int index = -1;
    clo3d::AccessoryKind kind = clo3d::AccessoryKind::None;
    clo3d::AccessorySide side = clo3d::AccessorySide::Left;
    std::string name;
    bool visible = true;
    clo3d::AccessoryMaterialId primaryMat = clo3d::AccessoryMaterialId::MatteAcetate;
    glm::vec3 primaryColor{0.08f};
    bool primaryOverride = false;
    clo3d::AccessoryMaterialId secondaryMat = clo3d::AccessoryMaterialId::PolishedSteel;
    glm::vec3 secondaryColor{0.82f};
    bool secondaryOverride = false;
    glm::vec3 offsetMm{0.0f};
    glm::vec3 rotationDeg{0.0f};
};

class WearablesEngine {
public:
    WearablesEngine();
    ~WearablesEngine();

    WearablesEngine(const WearablesEngine&) = delete;
    WearablesEngine& operator=(const WearablesEngine&) = delete;

    // Syncs the SMPL bind geometry & rig whenever body shape or betas change, rebuilding active wearables.
    void syncBody(const std::vector<float>& vShaped,
                  const std::vector<uint16_t>& faces,
                  const std::vector<float>& restJoints,
                  const std::vector<float>& weights24,
                  const std::vector<float>& posedirs);

    // Footwear + Sock configuration
    bool setFootwear(clo3d::FootwearKind kind, clo3d::SockStyle sock = clo3d::SockStyle::None, std::string* err = nullptr);
    bool applyFootwearDefinition(const clo3d::FootwearDefinition& def, std::string* err = nullptr);
    void clearFootwear();

    bool hasFootwear() const { return footwearDef_.kind != clo3d::FootwearKind::None && footwearAsm_.ok; }
    bool hasSocks() const { return hasSock_ && sockBuild_.ok; }
    const clo3d::FootwearDefinition& footwearDef() const { return footwearDef_; }
    clo3d::FootwearDefinition& mutableFootwearDef() { return footwearDef_; }
    bool& showLeftFootwear() { return showLeft_; }
    bool& showRightFootwear() { return showRight_; }

    // Pose overlay (for heeled footwear ankle/foot plantarflexion) & floor lift in metres
    std::array<glm::quat, 24> footwearPoseOverlay() const;
    float footwearSoleLiftM() const;
    const std::string& footwearStatus() const { return footwearStatus_; }

    // Accessories (Spectacles, Baseball cap, Necklace, Wristwatch, Bangle, Ring)
    int addAccessory(const clo3d::AccessoryDefinition& def, std::string* err = nullptr);
    bool updateAccessoryAppearance(int index, const clo3d::AccessoryDefinition& def);
    bool updateAccessoryPlacement(int index, const clo3d::AccessoryPlacement& placement, std::string* err = nullptr);
    bool setAccessoryVisible(int index, bool visible);
    bool removeAccessory(int index);
    void clearAccessories();
    int accessoryCount() const { return static_cast<int>(accessoryDefs_.size()); }
    const clo3d::AccessoryDefinition* accessoryDef(int index) const;
    bool hasAccessoryKind(clo3d::AccessoryKind kind) const;
    const std::string& accessoryStatus() const { return accessoryStatus_; }

    // Updates footwear, socks, and accessories (including Necklace chain dynamics) for the current frame.
    // R: local joint rotations for joints 0..23; rootOffset: final SMPL-space root offset;
    // posedBodySmpl: SMPL vertex positions after skinning + rootOffset (size 6890*3);
    // headAlign: BodySystem world offset (World = SMPL - headAlign).
    void updatePose(const glm::mat3 R[24],
                    const glm::vec3& rootOffset,
                    const std::vector<float>& posedBodySmpl,
                    const glm::vec3& headAlign,
                    float dt,
                    bool stepNecklace = true);

    // Draws all visible footwear, socks, and accessories in GL 3.3 Core.
    void draw(const glm::mat4& view,
              const glm::mat4& proj,
              const glm::vec3& camPos,
              const BodyLights& lights);

    // Optional visible-head bridge/crown adjustment when high-res sculpted head differs from base head mesh
    void setHeadWorldAlignment(const glm::vec3& sellionWorldDelta, const glm::vec3& crownWorldDelta);

    // JSON summary string for automation bridge & tests
    std::string statusJson() const;

private:
    bool ensureShaders();
    void rebuildFootwear();
    void rebuildAccessories();
    void poseAll(const clo3d::SkeletonPose& skel, const clo3d::PoseEvaluation& eval,
                 const std::vector<clo3d::Vec3>& posedSmpl, float dt, bool stepNecklace);
    void uploadAndDrawMesh(WearablePartMeshGL& gl,
                           const clo3d::GarmentMesh& mesh,
                           const glm::vec3& modelOffset);
    void drawSingleSurface(WearablePartMeshGL& gl,
                           const clo3d::GarmentMesh& mesh,
                           const glm::vec3& modelOffset,
                           const glm::vec3& srgbColor,
                           float roughness,
                           float metallic,
                           float sheen,
                           int finish,
                           int weave,
                           float weaveScaleMm,
                           float weaveStrength,
                           float bumpStrength,
                           float bumpScaleMm,
                           float alpha);

    // Cached body asset
    bool hasBody_ = false;
    clo3d::GarmentMesh bodyBind_;
    clo3d::CharacterRig bodyRig_;
    glm::vec3 lastHeadAlign_{0.0f};
    glm::vec3 lastRootOffset_{0.0f};
    std::array<glm::mat3, 24> lastLocalR_{};
    bool hasLastPose_ = false;

    // Footwear + Socks
    clo3d::FootwearDefinition footwearDef_;
    clo3d::FootwearAssembly footwearAsm_;
    bool hasSock_ = false;
    clo3d::SockBuild sockBuild_;
    std::vector<clo3d::Vec3> sockFittedPos_;
    clo3d::GarmentMesh sockDisplayMesh_;
    bool showLeft_ = true;
    bool showRight_ = true;
    std::string footwearStatus_ = "Barefoot";

    // Accessories
    std::vector<clo3d::AccessoryDefinition> accessoryDefs_;
    std::vector<clo3d::WornAccessory> wornAccessories_;
    std::string accessoryStatus_ = "None";

    glm::vec3 headSellionDelta_{0.0f};
    glm::vec3 headCrownDelta_{0.0f};

    // OpenGL resources
    GLuint prog_ = 0;
    bool progTried_ = false;
    std::vector<std::unique_ptr<WearablePartMeshGL>> glPool_;
    size_t glCursor_ = 0;
    WearablePartMeshGL* nextGlSlot();
};

}  // namespace fb
