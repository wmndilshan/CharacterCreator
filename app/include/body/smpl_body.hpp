#pragma once
// Authentic SMPL body (licensed SMPL neutral assets exported by the ZD-ECN workspace) + LBS + pose blendshapes + production ZD-ECN.
// Conventions match zd_ecn_bridge/smpl_eval.py: posedirs (207, 6890*3), target/correction in mm, rot6d = first two matrix columns.
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace zdskin {

struct Vec3 { float x = 0, y = 0, z = 0; };
using Mat3 = std::array<float, 9>;   // row-major

constexpr int kVerts = 6890;
constexpr int kFaces = 13776;
constexpr int kJoints = 24;

struct SmplModel {
    std::vector<float> v_template;     // 6890*3
    std::vector<uint16_t> faces;       // 13776*3
    std::vector<float> weights;        // 6890*24
    std::vector<float> joint_reg;      // 24*6890
    std::vector<int32_t> parents;      // 24
    std::vector<float> posedirs;       // 207*20670
    std::vector<float> joints;         // 24*3 (rest, for the current betas)
    std::vector<float> shapedirs;      // [10, 6890, 3] (optional file shapedirs_10_f32.bin)
    std::vector<float> v_shaped;       // template + shapedirs . betas
    float betas[10] = {0};
    bool load(const std::string& dir, std::string* err);
    // Shape blendshapes (SMPL). Note: the production ZD-ECN was trained on zero-beta targets only; for other shapes its correction is
    // applied unchanged (pose-only input), so its accuracy for non-zero betas is unvalidated.
    void setBetas(const float* b10);
};

struct ZdEcnNet {                     // 144 -> 64 -> 64 -> 20670, GELU(tanh), fp16 weights expanded to fp32
    std::vector<float> W0, b0, W1, b1, W2, b2;
    bool load(const std::string& path, std::string* err);
    void forward(const float* x144, float* out20670) const;
};

struct PosedBody {
    std::vector<float> positions;      // 6890*3 posed (m)
    std::vector<float> normals;        // 6890*3
    std::vector<float> rest_positions; // 6890*3 (template, for triplanar detail)
    std::vector<float> rest_normals;   // 6890*3
    std::vector<float> blend_rot;      // 6890*9 per-vertex LBS-blended rotation (rest -> posed), row-major
    float zdecn_mean_correction_mm = 0.0f;
};

Mat3 axisAngleToMatrix(float ax, float ay, float az);

// pose72: SMPL axis-angle (root first). zdecn may be nullptr (plain LBS + pose blendshapes).
// use_pose_blendshapes=false gives classic LBS; with ZD-ECN the correction approximates the blendshapes (that is what it was trained on).
void poseBody(const SmplModel& m, const float* pose72, const ZdEcnNet* zdecn, bool use_pose_blendshapes, PosedBody& out);
void computeVertexNormals(const std::vector<float>& pos, const std::vector<uint16_t>& faces, std::vector<float>& nrm);

}  // namespace zdskin
