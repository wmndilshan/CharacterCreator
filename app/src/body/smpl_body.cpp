#include "smpl_body.hpp"

#include <cmath>
#include <cstring>
#include <fstream>

namespace zdskin {

template <class T>
static bool readBin(const std::string& path, std::vector<T>& out, size_t expect, std::string* err) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) { if (err) *err = "cannot open " + path; return false; }
    size_t bytes = static_cast<size_t>(f.tellg());
    if (bytes != expect * sizeof(T)) { if (err) *err = path + ": size " + std::to_string(bytes) + " != " + std::to_string(expect * sizeof(T)); return false; }
    out.resize(expect);
    f.seekg(0);
    f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(bytes));
    return true;
}

bool SmplModel::load(const std::string& d, std::string* err) {
    if (!readBin(d + "/v_template_f32.bin", v_template, kVerts * 3, err)) return false;
    if (!readBin(d + "/faces_u16.bin", faces, kFaces * 3, err)) return false;
    if (!readBin(d + "/lbs_weights_f32.bin", weights, kVerts * kJoints, err)) return false;
    if (!readBin(d + "/joint_regressor_f32.bin", joint_reg, kJoints * kVerts, err)) return false;
    if (!readBin(d + "/parents_i32.bin", parents, kJoints, err)) return false;
    if (!readBin(d + "/posedirs_207_f32.bin", posedirs, size_t(207) * kVerts * 3, err)) return false;
    {
        std::string e2;
        if (!readBin(d + "/shapedirs_10_f32.bin", shapedirs, size_t(10) * kVerts * 3, &e2)) shapedirs.clear();   // optional
    }
    float zero[10] = {0};
    setBetas(zero);
    return true;
}

void SmplModel::setBetas(const float* b) {
    std::memcpy(betas, b, sizeof(betas));
    v_shaped = v_template;
    if (!shapedirs.empty())
        for (int k = 0; k < 10; ++k) {
            if (b[k] == 0.0f) continue;
            const float* sd = &shapedirs[size_t(k) * kVerts * 3];
            for (int i = 0; i < kVerts * 3; ++i) v_shaped[i] += b[k] * sd[i];
        }
    joints.assign(kJoints * 3, 0.0f);
    for (int j = 0; j < kJoints; ++j)
        for (int v = 0; v < kVerts; ++v) {
            float w = joint_reg[size_t(j) * kVerts + v];
            if (w == 0.0f) continue;
            for (int c = 0; c < 3; ++c) joints[j * 3 + c] += w * v_shaped[v * 3 + c];
        }
}

static float halfToFloat(uint16_t h) {
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 0x1f, m = h & 0x3ff, f;
    if (e == 0) {
        if (m == 0) f = s << 31;
        else { e = 127 - 15 + 1; while (!(m & 0x400)) { m <<= 1; --e; } m &= 0x3ff; f = (s << 31) | (e << 23) | (m << 13); }
    } else if (e == 31) f = (s << 31) | 0x7f800000 | (m << 13);
    else f = (s << 31) | ((e + 112) << 23) | (m << 13);
    float out; std::memcpy(&out, &f, 4); return out;
}

bool ZdEcnNet::load(const std::string& path, std::string* err) {
    const size_t sizes[6] = {64 * 144, 64, 64 * 64, 64, size_t(20670) * 64, 20670};
    size_t total = 0; for (size_t s : sizes) total += s;
    std::vector<uint16_t> raw;
    if (!readBin(path, raw, total, err)) return false;
    std::vector<float>* dst[6] = {&W0, &b0, &W1, &b1, &W2, &b2};
    size_t o = 0;
    for (int i = 0; i < 6; ++i) { dst[i]->resize(sizes[i]); for (size_t k = 0; k < sizes[i]; ++k) (*dst[i])[k] = halfToFloat(raw[o + k]); o += sizes[i]; }
    return true;
}

static inline float gelu(float x) { return 0.5f * x * (1.0f + std::tanh(0.7978845608f * (x + 0.044715f * x * x * x))); }

void ZdEcnNet::forward(const float* x, float* out) const {
    float h0[64], h1[64];
    for (int i = 0; i < 64; ++i) { float s = b0[i]; for (int k = 0; k < 144; ++k) s += W0[i * 144 + k] * x[k]; h0[i] = gelu(s); }
    for (int i = 0; i < 64; ++i) { float s = b1[i]; for (int k = 0; k < 64; ++k) s += W1[i * 64 + k] * h0[k]; h1[i] = gelu(s); }
    for (int i = 0; i < 20670; ++i) { float s = b2[i]; const float* w = &W2[size_t(i) * 64]; for (int k = 0; k < 64; ++k) s += w[k] * h1[k]; out[i] = s; }
}

Mat3 axisAngleToMatrix(float ax, float ay, float az) {
    float th = std::sqrt(ax * ax + ay * ay + az * az);
    if (th < 1e-8f) return {1, 0, 0, 0, 1, 0, 0, 0, 1};
    float x = ax / th, y = ay / th, z = az / th, c = std::cos(th), s = std::sin(th), t = 1 - c;
    return {t * x * x + c, t * x * y - s * z, t * x * z + s * y,
            t * x * y + s * z, t * y * y + c, t * y * z - s * x,
            t * x * z - s * y, t * y * z + s * x, t * z * z + c};
}

static Mat3 mul(const Mat3& a, const Mat3& b) {
    Mat3 r{};
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) { float s = 0; for (int k = 0; k < 3; ++k) s += a[i * 3 + k] * b[k * 3 + j]; r[i * 3 + j] = s; }
    return r;
}

void computeVertexNormals(const std::vector<float>& p, const std::vector<uint16_t>& f, std::vector<float>& n) {
    n.assign(p.size(), 0.0f);
    for (size_t t = 0; t < f.size(); t += 3) {
        int a = f[t], b = f[t + 1], c = f[t + 2];
        float e1[3], e2[3];
        for (int k = 0; k < 3; ++k) { e1[k] = p[b * 3 + k] - p[a * 3 + k]; e2[k] = p[c * 3 + k] - p[a * 3 + k]; }
        float fn[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};   // area-weighted
        for (int v : {a, b, c}) for (int k = 0; k < 3; ++k) n[v * 3 + k] += fn[k];
    }
    for (size_t v = 0; v < n.size(); v += 3) {
        float l = std::sqrt(n[v] * n[v] + n[v + 1] * n[v + 1] + n[v + 2] * n[v + 2]);
        if (l > 0) for (int k = 0; k < 3; ++k) n[v + k] /= l;
    }
}

void poseBody(const SmplModel& m, const float* pose, const ZdEcnNet* net, bool use_pb, PosedBody& out) {
    Mat3 R[kJoints];
    for (int j = 0; j < kJoints; ++j) R[j] = axisAngleToMatrix(pose[j * 3], pose[j * 3 + 1], pose[j * 3 + 2]);
    // global transforms
    Mat3 G[kJoints]; float T[kJoints][3];
    for (int j = 0; j < kJoints; ++j) {
        int p = m.parents[j];
        if (j == 0 || p < 0) { G[j] = R[j]; for (int c = 0; c < 3; ++c) T[j][c] = m.joints[c]; continue; }
        G[j] = mul(G[p], R[j]);
        float rel[3]; for (int c = 0; c < 3; ++c) rel[c] = m.joints[j * 3 + c] - m.joints[p * 3 + c];
        for (int r = 0; r < 3; ++r) T[j][r] = T[p][r] + G[p][r * 3] * rel[0] + G[p][r * 3 + 1] * rel[1] + G[p][r * 3 + 2] * rel[2];
    }
    // rest-corrected translation: A_j x = G_j (x - J_j) + T_j
    std::vector<float> shaped = m.v_shaped;
    if (use_pb) {
        float feat[207];
        for (int j = 1; j < kJoints; ++j) for (int k = 0; k < 9; ++k) feat[(j - 1) * 9 + k] = R[j][k] - ((k % 4 == 0) ? 1.0f : 0.0f);
        for (int i = 0; i < 207; ++i) {
            if (feat[i] == 0.0f) continue;
            const float* pd = &m.posedirs[size_t(i) * kVerts * 3];
            for (int v = 0; v < kVerts * 3; ++v) shaped[v] += feat[i] * pd[v];
        }
    }
    out.positions.assign(kVerts * 3, 0.0f);
    out.blend_rot.assign(size_t(kVerts) * 9, 0.0f);
    for (int v = 0; v < kVerts; ++v) {
        float M[9] = {0}, t[3] = {0};
        for (int j = 0; j < kJoints; ++j) {
            float w = m.weights[size_t(v) * kJoints + j];
            if (w == 0.0f) continue;
            for (int k = 0; k < 9; ++k) M[k] += w * G[j][k];
            for (int r = 0; r < 3; ++r)
                t[r] += w * (T[j][r] - (G[j][r * 3] * m.joints[j * 3] + G[j][r * 3 + 1] * m.joints[j * 3 + 1] + G[j][r * 3 + 2] * m.joints[j * 3 + 2]));
        }
        const float* x = &shaped[v * 3];
        for (int r = 0; r < 3; ++r) out.positions[v * 3 + r] = M[r * 3] * x[0] + M[r * 3 + 1] * x[1] + M[r * 3 + 2] * x[2] + t[r];
        std::memcpy(&out.blend_rot[size_t(v) * 9], M, sizeof(M));
    }
    out.zdecn_mean_correction_mm = 0.0f;
    if (net) {
        float x[144];
        for (int j = 0; j < kJoints; ++j) for (int c = 0; c < 2; ++c) for (int r = 0; r < 3; ++r) x[j * 6 + c * 3 + r] = R[j][r * 3 + c];
        std::vector<float> d(20670);
        net->forward(x, d.data());
        double s = 0;
        for (int v = 0; v < kVerts; ++v) {
            float dx = d[v * 3], dy = d[v * 3 + 1], dz = d[v * 3 + 2];
            out.positions[v * 3] += 1e-3f * dx; out.positions[v * 3 + 1] += 1e-3f * dy; out.positions[v * 3 + 2] += 1e-3f * dz;
            s += std::sqrt(dx * dx + dy * dy + dz * dz);
        }
        out.zdecn_mean_correction_mm = float(s / kVerts);
    }
    out.rest_positions = m.v_shaped;
    computeVertexNormals(out.rest_positions, m.faces, out.rest_normals);
    computeVertexNormals(out.positions, m.faces, out.normals);
}

}  // namespace zdskin
