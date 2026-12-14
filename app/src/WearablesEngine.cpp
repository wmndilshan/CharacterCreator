#include "WearablesEngine.hpp"
#include "BodySystem.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <sstream>

namespace fb {

namespace {

GLuint compileShaderStage(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = {};
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        std::fprintf(stderr, "WearablesEngine shader compile error:\n%s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

const char* kWearableVertSrc = R"(
#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNrm;
layout(location = 2) in vec2 aUV;

uniform mat4 uView;
uniform mat4 uProj;
uniform vec3 uModelOffset;

out vec3 vWorldPos;
out vec3 vWorldNrm;
out vec2 vUV;

void main() {
    vec3 w = aPos + uModelOffset;
    vWorldPos = w;
    vWorldNrm = aNrm;
    vUV = aUV;
    gl_Position = uProj * uView * vec4(w, 1.0);
}
)";

const char* kWearableFragSrc = R"(
#version 330 core
in vec3 vWorldPos;
in vec3 vWorldNrm;
in vec2 vUV;

out vec4 FragColor;

uniform vec3 uCamPos;
uniform vec3 uKeyDir;
uniform vec3 uKeyColor;
uniform vec3 uFillDir;
uniform vec3 uFillColor;
uniform vec3 uRimDir;
uniform vec3 uRimColor;
uniform float uAmbientStrength;

uniform vec3 uColor;
uniform float uRoughness;
uniform float uMetallic;
uniform float uSheen;
uniform int uFinish;          // 0 cloth, 1 rubber, 2 leather, 3 suede, 4 patent, 5 metal
uniform int uWeave;           // 0 none, 1 knit, 2 twill, 3 plain
uniform float uWeaveScaleMm;
uniform float uWeaveStrength;
uniform float uBumpStrength;
uniform float uBumpScaleMm;
uniform float uAlpha;

const float PI = 3.14159265;

vec3 srgbToLin(vec3 c) { return pow(max(c, vec3(0.0)), vec3(2.2)); }
vec3 ACESFilm(vec3 x) { return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0); }
vec3 toOutSRGB(vec3 c) {
    vec3 s1 = sqrt(clamp(c, 0.0, 1.0));
    return s1 * (1.135 - 0.135 * s1);
}

float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float valueNoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash21(i), hash21(i + vec2(1.0, 0.0)), f.x),
               mix(hash21(i + vec2(0.0, 1.0)), hash21(i + vec2(1.0, 1.0)), f.x), f.y);
}

float ggx(float NdotH, float a) {
    float a2 = a * a;
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / max(PI * d * d, 1e-6);
}

float vis(float NdotV, float NdotL, float a) {
    float k = a * 0.5;
    return 0.25 / max((NdotV * (1.0 - k) + k) * (NdotL * (1.0 - k) + k), 1e-4);
}

vec3 specBRDF(vec3 N, vec3 V, vec3 L, float rough, vec3 f0) {
    vec3 H = normalize(L + V);
    float NdotL = max(dot(N, L), 0.0);
    float NdotV = max(dot(N, V), 1e-3);
    float NdotH = max(dot(N, H), 0.0);
    float a = max(rough * rough, 0.004);
    vec3 F = f0 + (vec3(1.0) - f0) * pow(1.0 - max(dot(H, V), 0.0), 5.0);
    return ggx(NdotH, a) * vis(NdotV, NdotL, a) * F * NdotL;
}

vec3 applyWeave(vec3 albedo, vec2 uv) {
    if (uWeave == 0 || uWeaveStrength <= 0.0) return albedo;
    vec2 p = uv * (1000.0 / max(uWeaveScaleMm, 0.05));
    float fw = max(fwidth(p.x), fwidth(p.y));
    float detail = 1.0 - smoothstep(0.12, 0.35, fw);
    float s = uWeaveStrength;
    if (uWeave == 1) return albedo * (1.0 - 0.5 * s * (0.5 + 0.5 * cos(2.0 * PI * p.x)) * detail);
    if (uWeave == 3) return albedo * (1.0 - 0.5 * s * (0.5 + 0.5 * cos(2.0 * PI * p.x) * cos(2.0 * PI * p.y)) * detail);
    return albedo * (1.0 - 0.5 * s * smoothstep(0.55, 1.0, 0.5 + 0.5 * cos(PI * (p.x + p.y))) * detail);
}

vec3 reliefNormal(vec3 N, vec2 uv) {
    if (uBumpStrength <= 0.0) return N;
    vec2 q = uv * (1000.0 / max(uBumpScaleMm, 0.05));
    float fade = 1.0 - smoothstep(0.25, 0.70, max(fwidth(q.x), fwidth(q.y)));
    if (fade <= 0.0) return N;
    float h = (valueNoise(q) + 0.5 * valueNoise(q * 2.1)) * uBumpScaleMm * 0.001 * uBumpStrength * fade;
    vec3 dpx = dFdx(vWorldPos), dpy = dFdy(vWorldPos);
    float hx = dFdx(h), hy = dFdy(h);
    vec3 r1 = cross(dpy, N), r2 = cross(N, dpx);
    float det = dot(dpx, r1);
    if (abs(det) < 1e-12) return N;
    vec3 g = sign(det) * (hx * r1 + hy * r2);
    return normalize(abs(det) * N - g);
}

vec3 evalLight(vec3 albedo, vec3 N, vec3 V, vec3 L, vec3 rad) {
    float ndl = dot(N, L);
    float diff = clamp((ndl + 0.15) / 1.15, 0.0, 1.0);
    float grazing = pow(1.0 - max(dot(N, V), 0.0), 4.0);
    if (uFinish == 5 || uMetallic > 0.7) {
        vec3 f0 = mix(vec3(0.04), albedo, max(uMetallic, 0.85));
        vec3 baseDiff = albedo * diff * (1.0 - max(uMetallic, 0.85));
        return rad * (baseDiff + specBRDF(N, V, L, max(uRoughness, 0.08), f0));
    }
    if (uFinish == 4) {
        return rad * (albedo * diff + specBRDF(N, V, L, max(uRoughness, 0.05), vec3(0.055)));
    }
    if (uFinish == 3) {
        return rad * (albedo * diff + vec3(uSheen * grazing * clamp(ndl + 0.5, 0.0, 1.0)) * mix(albedo, vec3(1.0), 0.35));
    }
    if (uFinish == 2) {
        return rad * (albedo * diff + specBRDF(N, V, L, max(uRoughness, 0.25), vec3(0.04)));
    }
    if (uFinish == 1) {
        return rad * (albedo * diff + 0.6 * specBRDF(N, V, L, max(uRoughness, 0.45), vec3(0.04)));
    }
    float sheen = uSheen * grazing * clamp(ndl + 0.3, 0.0, 1.0);
    return rad * (albedo * diff + vec3(sheen) * mix(albedo, vec3(1.0), 0.5) +
                  0.25 * specBRDF(N, V, L, max(uRoughness, 0.5), vec3(0.04)));
}

void main() {
    vec3 N = normalize(vWorldNrm);
    if (!gl_FrontFacing) N = -N;
    N = reliefNormal(N, vUV);
    vec3 V = normalize(uCamPos - vWorldPos);
    vec3 albedo = applyWeave(srgbToLin(uColor), vUV);
    if (uFinish == 3) {
        albedo *= 0.88 + 0.24 * valueNoise(vUV * (1000.0 / max(uBumpScaleMm * 3.0, 0.05)));
    }
    vec3 color = evalLight(albedo, N, V, normalize(uKeyDir), uKeyColor)
               + evalLight(albedo, N, V, normalize(uFillDir), uFillColor)
               + evalLight(albedo, N, V, normalize(uRimDir), uRimColor * 0.65);

    float hemi = N.y * 0.5 + 0.5;
    vec3 ground = vec3(0.14, 0.13, 0.13);
    vec3 sky = vec3(0.32, 0.34, 0.38);
    vec3 ambEnv = mix(ground, sky, hemi) * uAmbientStrength;
    float fres = pow(1.0 - max(dot(N, V), 0.0), 5.0);

    if (uFinish == 5 || uMetallic > 0.7) {
        vec3 R = reflect(-V, N);
        color += albedo * mix(ground, sky * 2.4, R.y * 0.5 + 0.5) * uAmbientStrength;
    } else {
        color += albedo * ambEnv;
        if (uFinish == 4 || uAlpha < 0.99) {
            vec3 R = reflect(-V, N);
            color += (0.05 + 0.95 * fres) * mix(ground, sky * 2.2, smoothstep(-0.2, 0.6, R.y));
        }
    }
    float outAlpha = uAlpha;
    if (uAlpha < 0.99) {
        outAlpha = clamp(uAlpha + fres * 0.55, uAlpha, 0.85);
    }
    FragColor = vec4(toOutSRGB(ACESFilm(color)), outAlpha);
}
)";

std::string jsonEsc(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '\\' || c == '"') { o.push_back('\\'); o.push_back(char(c)); }
        else if (c < 0x20) o.push_back(' ');
        else o.push_back(char(c));
    }
    o.push_back('"');
    return o;
}

}  // namespace

WearablesEngine::WearablesEngine() {
    for (int j = 0; j < 24; ++j) lastLocalR_[size_t(j)] = glm::mat3(1.0f);
    footwearDef_.kind = clo3d::FootwearKind::None;
    footwearDef_.sock = clo3d::SockStyle::None;
}

WearablesEngine::~WearablesEngine() {
    for (auto& g : glPool_) {
        if (g->ebo) glDeleteBuffers(1, &g->ebo);
        if (g->vbo) glDeleteBuffers(1, &g->vbo);
        if (g->vao) glDeleteVertexArrays(1, &g->vao);
    }
    if (prog_) glDeleteProgram(prog_);
}

bool WearablesEngine::ensureShaders() {
    if (prog_) return true;
    if (progTried_) return false;
    progTried_ = true;
    GLuint vs = compileShaderStage(GL_VERTEX_SHADER, kWearableVertSrc);
    GLuint fs = compileShaderStage(GL_FRAGMENT_SHADER, kWearableFragSrc);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return false;
    }
    prog_ = glCreateProgram();
    glAttachShader(prog_, vs);
    glAttachShader(prog_, fs);
    glLinkProgram(prog_);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(prog_, GL_LINK_STATUS, &ok);
    if (!ok) {
        glDeleteProgram(prog_);
        prog_ = 0;
        return false;
    }
    return true;
}

WearablePartMeshGL* WearablesEngine::nextGlSlot() {
    if (glCursor_ >= glPool_.size()) {
        auto g = std::make_unique<WearablePartMeshGL>();
        glGenVertexArrays(1, &g->vao);
        glGenBuffers(1, &g->vbo);
        glGenBuffers(1, &g->ebo);
        glBindVertexArray(g->vao);
        glBindBuffer(GL_ARRAY_BUFFER, g->vbo);
        const GLsizei stride = 8 * sizeof(float);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(3 * sizeof(float)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(6 * sizeof(float)));
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g->ebo);
        glBindVertexArray(0);
        glPool_.push_back(std::move(g));
    }
    return glPool_[glCursor_++].get();
}

void WearablesEngine::syncBody(const std::vector<float>& vShaped,
                               const std::vector<uint16_t>& faces,
                               const std::vector<float>& restJoints,
                               const std::vector<float>& weights24,
                               const std::vector<float>& posedirs) {
    const size_t nv = vShaped.size() / 3;
    if (nv == 0 || restJoints.size() < 24 * 3 || weights24.size() < nv * 24) return;

    bodyBind_.vertices.resize(nv);
    for (size_t i = 0; i < nv; ++i) {
        bodyBind_.vertices[i] = clo3d::Vec3(vShaped[i * 3], vShaped[i * 3 + 1], vShaped[i * 3 + 2]);
    }
    bodyBind_.indices.assign(faces.begin(), faces.end());
    bodyBind_.uvs.assign(nv, clo3d::Vec2(0.0f));
    bodyBind_.computeNormals();

    bodyRig_.source = clo3d::CharacterRig::Source::AuthoredSkin;
    for (int j = 0; j < clo3d::kSmplJointCount; ++j) {
        bodyRig_.restJoints[j] = clo3d::Vec3(restJoints[size_t(j) * 3],
                                             restJoints[size_t(j) * 3 + 1],
                                             restJoints[size_t(j) * 3 + 2]);
        bodyRig_.jointFromAsset[j] = true;
    }
    bodyRig_.skin.resize(nv);
    bodyRig_.vertexSegment.resize(nv);
    for (size_t i = 0; i < nv; ++i) {
        std::map<int, float> w;
        int bestJ = 0;
        float bestW = -1.0f;
        for (int j = 0; j < clo3d::kSmplJointCount; ++j) {
            const float val = weights24[i * 24 + size_t(j)];
            if (val > 1e-6f) w[j] = val;
            if (val > bestW) { bestW = val; bestJ = j; }
        }
        clo3d::rig_detail::keepTopFour(w, bodyRig_.skin[i]);
        bodyRig_.vertexSegment[i] = static_cast<int8_t>(bestJ);
    }
    bodyRig_.collisionTriangle.assign(faces.size() / 3, 1);
    bodyRig_.poseDirs = posedirs;
    hasBody_ = true;

    rebuildFootwear();
    rebuildAccessories();
}

bool WearablesEngine::setFootwear(clo3d::FootwearKind kind, clo3d::SockStyle sock, std::string* err) {
    footwearDef_ = clo3d::FootwearDefinition::make(kind, sock);
    rebuildFootwear();
    if (err && !footwearStatus_.empty() && footwearDef_.hasRigid() && !footwearAsm_.ok) {
        *err = footwearStatus_;
    }
    return !footwearDef_.hasRigid() || footwearAsm_.ok;
}

bool WearablesEngine::applyFootwearDefinition(const clo3d::FootwearDefinition& def, std::string* err) {
    footwearDef_ = def;
    if (!clo3d::footwearAllowsSocks(footwearDef_.kind)) footwearDef_.sock = clo3d::SockStyle::None;
    footwearDef_.sockFit = clo3d::SockFit::forStyle(footwearDef_.sock);
    rebuildFootwear();
    if (err && footwearDef_.hasRigid() && !footwearAsm_.ok) *err = footwearStatus_;
    return !footwearDef_.hasRigid() || footwearAsm_.ok;
}

void WearablesEngine::clearFootwear() {
    footwearDef_ = clo3d::FootwearDefinition::make(clo3d::FootwearKind::None, clo3d::SockStyle::None);
    footwearAsm_ = clo3d::FootwearAssembly{};
    hasSock_ = false;
    sockBuild_ = clo3d::SockBuild{};
    sockFittedPos_.clear();
    sockDisplayMesh_ = clo3d::GarmentMesh{};
    footwearStatus_ = "Barefoot";
}

void WearablesEngine::rebuildFootwear() {
    footwearAsm_ = clo3d::FootwearAssembly{};
    hasSock_ = false;
    sockBuild_ = clo3d::SockBuild{};
    sockFittedPos_.clear();
    sockDisplayMesh_ = clo3d::GarmentMesh{};

    if (!hasBody_) {
        footwearStatus_ = "Body not synced";
        return;
    }

    if (footwearDef_.hasRigid()) {
        footwearAsm_ = clo3d::FootwearFactory::build(footwearDef_, bodyBind_, bodyRig_);
        if (!footwearAsm_.ok) {
            footwearStatus_ = "Footwear error: " + (footwearAsm_.error.empty() ? std::string("unknown build failure") : footwearAsm_.error);
        }
    }

    if (footwearDef_.hasSock()) {
        sockBuild_ = clo3d::SockGarments::build(footwearDef_.sock, footwearDef_.sockFit, footwearDef_.sockDesign, bodyBind_, bodyRig_);
        if (sockBuild_.ok) {
            hasSock_ = true;
            sockFittedPos_ = sockBuild_.sewn.placedMesh.vertices;
            sockDisplayMesh_ = sockBuild_.sewn.placedMesh;
            sockDisplayMesh_.computeNormals();
        }
    }

    if (footwearDef_.hasRigid() && !footwearAsm_.ok) {
        // Keep the diagnostic error message in footwearStatus_.
    } else if (footwearDef_.kind == clo3d::FootwearKind::None && !hasSock_) {
        footwearStatus_ = "Barefoot";
    } else {
        std::string s = clo3d::footwearKindName(footwearDef_.kind);
        if (hasSock_) {
            if (footwearDef_.kind == clo3d::FootwearKind::None) s = clo3d::sockStyleName(footwearDef_.sock);
            else s += std::string(" + ") + clo3d::sockStyleName(footwearDef_.sock);
        }
        footwearStatus_ = s;
    }

    if (hasLastPose_) {
        clo3d::SkeletonPose skel;
        for (int j = 0; j < 24; ++j) skel.local[j] = glm::normalize(glm::quat_cast(lastLocalR_[size_t(j)]));
        skel.rootOffset = lastRootOffset_;
        clo3d::PoseEvaluation eval;
        clo3d::evaluatePose(bodyRig_.restJoints, skel, eval);
        poseAll(skel, eval, bodyBind_.vertices, 0.0f, false);
    } else {
        clo3d::SkeletonPose skel = footwearAsm_.adaptation.compose(clo3d::SkeletonPose{});
        clo3d::PoseEvaluation eval;
        clo3d::evaluatePose(bodyRig_.restJoints, skel, eval);
        poseAll(skel, eval, bodyBind_.vertices, 0.0f, false);
    }
}

std::array<glm::quat, 24> WearablesEngine::footwearPoseOverlay() const {
    if (footwearDef_.hasRigid() && footwearAsm_.ok && footwearDef_.poseFoot && footwearAsm_.adaptation.active) {
        return footwearAsm_.adaptation.overlay();
    }
    std::array<glm::quat, 24> id;
    id.fill(glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
    return id;
}

float WearablesEngine::footwearSoleLiftM() const {
    if (footwearDef_.hasRigid() && footwearAsm_.ok) {
        const float footGround = std::min(footwearAsm_.feet[0].measurements.groundWorldY,
                                          footwearAsm_.feet[1].measurements.groundWorldY);
        return std::max(0.0f, footGround - footwearAsm_.groundY);
    }
    if (hasSock_) {
        return std::max(0.0f, footwearDef_.sockFit.clearance + 0.001f);
    }
    return 0.0f;
}

int WearablesEngine::addAccessory(const clo3d::AccessoryDefinition& def, std::string* err) {
    if (const std::string e = def.validate(); !e.empty()) {
        if (err) *err = e;
        return -1;
    }
    // Replace existing item of the same kind + side (or singleton head/neck kind) so toggling presets feels intuitive
    const bool singleton = (def.kind == clo3d::AccessoryKind::Spectacles ||
                            def.kind == clo3d::AccessoryKind::Cap ||
                            def.kind == clo3d::AccessoryKind::Necklace);
    int replacedIdx = -1;
    for (int i = 0; i < static_cast<int>(accessoryDefs_.size()); ++i) {
        if (accessoryDefs_[size_t(i)].kind == def.kind &&
            (singleton || accessoryDefs_[size_t(i)].side == def.side)) {
            accessoryDefs_[size_t(i)] = def;
            replacedIdx = i;
            break;
        }
    }
    if (replacedIdx < 0) {
        accessoryDefs_.push_back(def);
        replacedIdx = static_cast<int>(accessoryDefs_.size()) - 1;
    }
    rebuildAccessories();
    if (err && replacedIdx >= 0 && replacedIdx < static_cast<int>(wornAccessories_.size()) &&
        !wornAccessories_[size_t(replacedIdx)].ok()) {
        *err = wornAccessories_[size_t(replacedIdx)].assembly.error;
    }
    return replacedIdx;
}

bool WearablesEngine::updateAccessoryAppearance(int index, const clo3d::AccessoryDefinition& def) {
    if (index < 0 || index >= static_cast<int>(accessoryDefs_.size())) return false;
    accessoryDefs_[size_t(index)].primary = def.primary;
    accessoryDefs_[size_t(index)].secondary = def.secondary;
    accessoryDefs_[size_t(index)].tertiary = def.tertiary;
    accessoryDefs_[size_t(index)].visible = def.visible;
    if (index < static_cast<int>(wornAccessories_.size())) {
        auto& w = wornAccessories_[size_t(index)];
        w.definition.primary = def.primary;
        w.definition.secondary = def.secondary;
        w.definition.tertiary = def.tertiary;
        w.definition.visible = def.visible;
        for (auto& p : w.assembly.parts) {
            if (p.name == "tertiary" || p.name == "dial" || p.name == "hands") {
                p.material = def.tertiary;
            } else if (p.name == "secondary" || p.name == "lens" || p.name == "lenses" ||
                       p.name == "nose_pads" || p.name == "strap" || p.name == "buckle" ||
                       p.name == "keeper" || p.name == "stone" || p.name == "brim" ||
                       p.name == "visor" || p.name == "button" || p.name == "pendant") {
                p.material = def.secondary;
            } else {
                p.material = def.primary;
            }
            if (p.name == "lenses" || p.name == "lens" || p.name == "stone") {
                p.renderable = true;
            }
        }
    }
    return true;
}

bool WearablesEngine::updateAccessoryPlacement(int index, const clo3d::AccessoryPlacement& placement, std::string* err) {
    if (index < 0 || index >= static_cast<int>(accessoryDefs_.size())) return false;
    accessoryDefs_[size_t(index)].placement = placement;
    rebuildAccessories();
    if (err && index < static_cast<int>(wornAccessories_.size()) && !wornAccessories_[size_t(index)].ok()) {
        *err = wornAccessories_[size_t(index)].assembly.error;
    }
    return true;
}

bool WearablesEngine::setAccessoryVisible(int index, bool visible) {
    if (index < 0 || index >= static_cast<int>(accessoryDefs_.size())) return false;
    accessoryDefs_[size_t(index)].visible = visible;
    if (index < static_cast<int>(wornAccessories_.size())) {
        wornAccessories_[size_t(index)].definition.visible = visible;
    }
    return true;
}

bool WearablesEngine::removeAccessory(int index) {
    if (index < 0 || index >= static_cast<int>(accessoryDefs_.size())) return false;
    accessoryDefs_.erase(accessoryDefs_.begin() + index);
    rebuildAccessories();
    return true;
}

void WearablesEngine::clearAccessories() {
    accessoryDefs_.clear();
    wornAccessories_.clear();
    accessoryStatus_ = "None";
}

const clo3d::AccessoryDefinition* WearablesEngine::accessoryDef(int index) const {
    if (index < 0 || index >= static_cast<int>(accessoryDefs_.size())) return nullptr;
    return &accessoryDefs_[size_t(index)];
}

bool WearablesEngine::hasAccessoryKind(clo3d::AccessoryKind kind) const {
    for (const auto& d : accessoryDefs_) {
        if (d.kind == kind && d.visible) return true;
    }
    return false;
}

void WearablesEngine::rebuildAccessories() {
    wornAccessories_.clear();
    if (!hasBody_ || accessoryDefs_.empty()) {
        accessoryStatus_ = accessoryDefs_.empty() ? "None" : "Waiting for body";
        return;
    }
    wornAccessories_ = clo3d::AccessoryFactory::buildOutfit(accessoryDefs_, bodyBind_, bodyRig_);
    int okCount = 0;
    for (auto& w : wornAccessories_) {
        for (auto& p : w.assembly.parts) {
            if (p.name == "lenses" || p.name == "lens" || p.name == "stone") {
                p.renderable = true;   // drawn in pass 2 with Fresnel alpha blend when transparent
            }
        }
        if (w.ok()) ++okCount;
    }
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%d/%zu active", okCount, accessoryDefs_.size());
    accessoryStatus_ = buf;

    if (hasLastPose_) {
        clo3d::SkeletonPose skel;
        for (int j = 0; j < 24; ++j) skel.local[j] = glm::normalize(glm::quat_cast(lastLocalR_[size_t(j)]));
        skel.rootOffset = lastRootOffset_;
        clo3d::PoseEvaluation eval;
        clo3d::evaluatePose(bodyRig_.restJoints, skel, eval);
        poseAll(skel, eval, bodyBind_.vertices, 1.0f / 60.0f, true);
    } else {
        clo3d::PoseEvaluation rest;
        clo3d::evaluatePose(bodyRig_.restJoints, clo3d::SkeletonPose{}, rest);
        poseAll(clo3d::SkeletonPose{}, rest, bodyBind_.vertices, 1.0f / 60.0f, true);
    }
}

void WearablesEngine::setHeadWorldAlignment(const glm::vec3& sellionWorldDelta, const glm::vec3& crownWorldDelta) {
    headSellionDelta_ = sellionWorldDelta;
    headCrownDelta_ = crownWorldDelta;
}

void WearablesEngine::updatePose(const glm::mat3 R[24],
                                 const glm::vec3& rootOffset,
                                 const std::vector<float>& posedBodySmpl,
                                 const glm::vec3& headAlign,
                                 float dt,
                                 bool stepNecklace) {
    if (!hasBody_) return;
    lastHeadAlign_ = headAlign;
    lastRootOffset_ = rootOffset;
    for (int j = 0; j < 24; ++j) lastLocalR_[size_t(j)] = R[j];
    hasLastPose_ = true;

    const bool anyWearable = (footwearDef_.hasRigid() && footwearAsm_.ok) || hasSock_ || !wornAccessories_.empty();
    if (!anyWearable) return;

    clo3d::SkeletonPose skel;
    for (int j = 0; j < 24; ++j) skel.local[j] = glm::normalize(glm::quat_cast(R[j]));
    skel.rootOffset = rootOffset;
    clo3d::PoseEvaluation eval;
    clo3d::evaluatePose(bodyRig_.restJoints, skel, eval);

    const size_t nv = posedBodySmpl.size() / 3;
    std::vector<clo3d::Vec3> smplVerts(nv);
    for (size_t i = 0; i < nv; ++i) {
        smplVerts[i] = clo3d::Vec3(posedBodySmpl[i * 3], posedBodySmpl[i * 3 + 1], posedBodySmpl[i * 3 + 2]);
    }
    poseAll(skel, eval, smplVerts, dt, stepNecklace);
}

void WearablesEngine::poseAll(const clo3d::SkeletonPose& skel,
                              const clo3d::PoseEvaluation& eval,
                              const std::vector<clo3d::Vec3>& posedSmpl,
                              float dt,
                              bool stepNecklace) {
    if (footwearDef_.hasRigid() && footwearAsm_.ok) {
        footwearAsm_.pose(eval, skel, bodyRig_);
    }
    if (hasSock_ && sockBuild_.ok && sockFittedPos_.size() == sockBuild_.skin.size()) {
        sockDisplayMesh_.vertices.resize(sockFittedPos_.size());
        for (size_t i = 0; i < sockFittedPos_.size(); ++i) {
            sockDisplayMesh_.vertices[i] = clo3d::skinPoint(eval, sockBuild_.skin[i], sockFittedPos_[i]);
        }
        sockDisplayMesh_.computeNormals();
        // Weld sewn seams so sock surface lifts cleanly without gaps
        for (int pass = 0; pass < 2; ++pass) {
            for (const auto& sp : sockBuild_.sewn.sewing) {
                if (sp.a >= sockDisplayMesh_.vertices.size() || sp.b >= sockDisplayMesh_.vertices.size()) continue;
                const clo3d::Vec3 m = 0.5f * (sockDisplayMesh_.vertices[sp.a] + sockDisplayMesh_.vertices[sp.b]);
                sockDisplayMesh_.vertices[sp.a] = sockDisplayMesh_.vertices[sp.b] = m;
                const clo3d::Vec3 n = sockDisplayMesh_.normals[sp.a] + sockDisplayMesh_.normals[sp.b];
                sockDisplayMesh_.normals[sp.a] = sockDisplayMesh_.normals[sp.b] = n;
            }
        }
        for (auto& n : sockDisplayMesh_.normals) {
            const float l = glm::length(n);
            n = (l > 1e-6f) ? (n / l) : clo3d::Vec3(0.0f, 1.0f, 0.0f);
        }
    }
    const float clampedDt = stepNecklace ? std::clamp(dt, 0.0f, 1.0f / 30.0f) : 0.0f;
    for (auto& w : wornAccessories_) {
        if (!w.ok() || !w.definition.visible) continue;
        if (w.definition.kind == clo3d::AccessoryKind::Necklace && !stepNecklace) {
            w.assembly.posedFrame = w.assembly.frame.pose(eval);
            continue;
        }
        w.update(eval, posedSmpl, clampedDt);
    }
}

void WearablesEngine::uploadAndDrawMesh(WearablePartMeshGL& gl,
                                        const clo3d::GarmentMesh& mesh,
                                        const glm::vec3& /*modelOffset*/) {
    if (mesh.vertices.empty() || mesh.indices.empty()) return;
    const size_t nv = mesh.vertices.size();
    std::vector<float> buf(nv * 8);
    for (size_t i = 0; i < nv; ++i) {
        const clo3d::Vec3& p = mesh.vertices[i];
        const clo3d::Vec3 n = (i < mesh.normals.size()) ? mesh.normals[i] : clo3d::Vec3(0, 1, 0);
        const clo3d::Vec2 uv = (i < mesh.uvs.size()) ? mesh.uvs[i] : clo3d::Vec2(0.0f);
        float* o = &buf[i * 8];
        o[0] = p.x; o[1] = p.y; o[2] = p.z;
        o[3] = n.x; o[4] = n.y; o[5] = n.z;
        o[6] = uv.x; o[7] = uv.y;
    }

    glBindVertexArray(gl.vao);
    glBindBuffer(GL_ARRAY_BUFFER, gl.vbo);
    const size_t vBytes = buf.size() * sizeof(float);
    if (nv > gl.vertCapacity) {
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(vBytes), buf.data(), GL_DYNAMIC_DRAW);
        gl.vertCapacity = nv;
    } else {
        glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(vBytes), buf.data());
    }

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gl.ebo);
    const size_t iBytes = mesh.indices.size() * sizeof(uint32_t);
    if (mesh.indices.size() > gl.idxCapacity) {
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(iBytes), mesh.indices.data(), GL_DYNAMIC_DRAW);
        gl.idxCapacity = mesh.indices.size();
    } else {
        glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, GLsizeiptr(iBytes), mesh.indices.data());
    }
    gl.indexCount = mesh.indices.size();
    glDrawElements(GL_TRIANGLES, GLsizei(gl.indexCount), GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(0);
}

void WearablesEngine::drawSingleSurface(WearablePartMeshGL& gl,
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
                                        float alpha) {
    glUniform3fv(glGetUniformLocation(prog_, "uModelOffset"), 1, &modelOffset[0]);
    glUniform3fv(glGetUniformLocation(prog_, "uColor"), 1, &srgbColor[0]);
    glUniform1f(glGetUniformLocation(prog_, "uRoughness"), roughness);
    glUniform1f(glGetUniformLocation(prog_, "uMetallic"), metallic);
    glUniform1f(glGetUniformLocation(prog_, "uSheen"), sheen);
    glUniform1i(glGetUniformLocation(prog_, "uFinish"), finish);
    glUniform1i(glGetUniformLocation(prog_, "uWeave"), weave);
    glUniform1f(glGetUniformLocation(prog_, "uWeaveScaleMm"), weaveScaleMm);
    glUniform1f(glGetUniformLocation(prog_, "uWeaveStrength"), weaveStrength);
    glUniform1f(glGetUniformLocation(prog_, "uBumpStrength"), bumpStrength);
    glUniform1f(glGetUniformLocation(prog_, "uBumpScaleMm"), bumpScaleMm);
    glUniform1f(glGetUniformLocation(prog_, "uAlpha"), alpha);
    uploadAndDrawMesh(gl, mesh, modelOffset);
}

void WearablesEngine::draw(const glm::mat4& view,
                           const glm::mat4& proj,
                           const glm::vec3& camPos,
                           const BodyLights& lights) {
    if (!hasBody_) return;
    const bool anyFoot = footwearDef_.hasRigid() && footwearAsm_.ok;
    const bool anySock = hasSock_ && sockBuild_.ok && !sockDisplayMesh_.vertices.empty();
    bool anyAcc = false;
    for (const auto& w : wornAccessories_) anyAcc |= (w.ok() && w.definition.visible);
    if (!anyFoot && !anySock && !anyAcc) return;
    if (!ensureShaders()) return;

    glCursor_ = 0;
    glUseProgram(prog_);
    glUniformMatrix4fv(glGetUniformLocation(prog_, "uView"), 1, GL_FALSE, &view[0][0]);
    glUniformMatrix4fv(glGetUniformLocation(prog_, "uProj"), 1, GL_FALSE, &proj[0][0]);
    glUniform3fv(glGetUniformLocation(prog_, "uCamPos"), 1, &camPos[0]);
    glUniform3fv(glGetUniformLocation(prog_, "uKeyDir"), 1, &lights.keyDir[0]);
    glUniform3fv(glGetUniformLocation(prog_, "uKeyColor"), 1, &lights.keyColor[0]);
    glUniform3fv(glGetUniformLocation(prog_, "uFillDir"), 1, &lights.fillDir[0]);
    glUniform3fv(glGetUniformLocation(prog_, "uFillColor"), 1, &lights.fillColor[0]);
    glUniform3fv(glGetUniformLocation(prog_, "uRimDir"), 1, &lights.rimDir[0]);
    glUniform3fv(glGetUniformLocation(prog_, "uRimColor"), 1, &lights.rimColor[0]);
    glUniform1f(glGetUniformLocation(prog_, "uAmbientStrength"), lights.ambient);

    glEnable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    const glm::vec3 worldOff = -lastHeadAlign_;

    // 1. Socks
    if (anySock) {
        const clo3d::SockDesign& d = footwearDef_.sockDesign;
        const auto& matPreset = clo3d::FootwearMaterials::get(d.material).render;
        constexpr float kSockLift = 0.0030f;
        for (clo3d::FootSide side : clo3d::kFootSides) {
            if (side == clo3d::FootSide::Left ? !showLeft_ : !showRight_) continue;
            for (int r = 0; r < clo3d::kSockRegionCount; ++r) {
                const auto& rr = sockBuild_.renderRegions[static_cast<size_t>(side)][size_t(r)];
                if (rr.empty()) continue;
                clo3d::FootwearRenderMaterial m = matPreset;
                m.roughness = std::clamp(m.roughness + d.roughnessOffset, 0.05f, 1.0f);
                m.weaveScaleMm *= d.textureScale;
                m.color = d.color;
                switch (static_cast<clo3d::SockRegion>(r)) {
                    case clo3d::SockRegion::Cuff:
                        m.weaveScaleMm *= 2.6f;
                        m.weaveStrength = std::min(1.0f, m.weaveStrength * 3.2f);
                        break;
                    case clo3d::SockRegion::Heel:
                    case clo3d::SockRegion::Toe:
                        m.color = d.heelToeColor;
                        m.weaveStrength *= 1.3f;
                        break;
                    case clo3d::SockRegion::Stripe:
                        m.color = d.stripeColor;
                        break;
                    default: break;
                }
                clo3d::GarmentMesh rm;
                rm.vertices.resize(rr.vertices.size());
                rm.normals.resize(rr.vertices.size());
                rm.uvs.resize(rr.vertices.size());
                rm.indices = rr.indices;
                for (size_t i = 0; i < rr.vertices.size(); ++i) {
                    const auto& v = rr.vertices[i];
                    const clo3d::Vec3 n = glm::normalize(sockDisplayMesh_.normals[v.a] +
                                                         (sockDisplayMesh_.normals[v.b] - sockDisplayMesh_.normals[v.a]) * v.t +
                                                         clo3d::Vec3(1e-6f));
                    rm.normals[i] = n;
                    rm.vertices[i] = sockDisplayMesh_.vertices[v.a] +
                                     (sockDisplayMesh_.vertices[v.b] - sockDisplayMesh_.vertices[v.a]) * v.t +
                                     n * kSockLift;
                    rm.uvs[i] = sockDisplayMesh_.uvs[v.a] +
                                (sockDisplayMesh_.uvs[v.b] - sockDisplayMesh_.uvs[v.a]) * v.t;
                }
                drawSingleSurface(*nextGlSlot(), rm, worldOff,
                                  glm::vec3(m.color.x, m.color.y, m.color.z),
                                  m.roughness, m.metallic, m.sheen,
                                  static_cast<int>(m.finish), m.weave, m.weaveScaleMm, m.weaveStrength,
                                  m.bumpStrength, m.bumpScaleMm, 1.0f);
            }
        }
    }

    // 2. Rigid / hybrid footwear
    if (anyFoot) {
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(-1.2f, -2.5f);
        for (clo3d::FootSide side : clo3d::kFootSides) {
            if (side == clo3d::FootSide::Left ? !showLeft_ : !showRight_) continue;
            const clo3d::FootwearFootBuild& f = footwearAsm_.foot(side);
            for (const clo3d::FootwearPart& p : f.parts) {
                if (p.posed.indices.empty()) continue;
                const clo3d::FootwearRenderMaterial m = footwearDef_.slot(p.region).resolve();
                drawSingleSurface(*nextGlSlot(), p.posed, worldOff,
                                  glm::vec3(m.color.x, m.color.y, m.color.z),
                                  m.roughness, m.metallic, m.sheen,
                                  static_cast<int>(m.finish), m.weave, m.weaveScaleMm, m.weaveStrength,
                                  m.bumpStrength, m.bumpScaleMm, 1.0f);
            }
        }
        glDisable(GL_POLYGON_OFFSET_FILL);
    }

    // 3. Opaque accessories pass, then transparent lens/stone pass
    for (int pass = 0; pass < 2; ++pass) {
        const bool drawTrans = (pass == 1);
        if (drawTrans) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glDepthMask(GL_FALSE);
        }
        for (const auto& w : wornAccessories_) {
            if (!w.ok() || !w.definition.visible) continue;
            glm::vec3 headCorr(0.0f);
            if (w.definition.kind == clo3d::AccessoryKind::Spectacles) headCorr = headSellionDelta_;
            else if (w.definition.kind == clo3d::AccessoryKind::Cap) headCorr = headCrownDelta_;

            for (const auto& p : w.assembly.parts) {
                if (p.posed.indices.empty()) continue;
                const auto& mat = clo3d::AccessoryMaterials::get(p.material.material);
                if (mat.transparent != drawTrans) continue;
                const clo3d::Vec3 col = p.material.resolvedColor();
                const float alpha = mat.transparent ? (p.material.material == clo3d::AccessoryMaterialId::LensTinted ? 0.62f : 0.24f) : 1.0f;
                const float sheen = (mat.finish == 3) ? 0.35f : 0.0f;
                drawSingleSurface(*nextGlSlot(), p.posed, worldOff + headCorr,
                                  glm::vec3(col.x, col.y, col.z),
                                  mat.roughness, mat.metallic, sheen,
                                  mat.finish, 0, 1.0f, 0.0f, 0.0f, 1.0f, alpha);
            }
        }
        if (drawTrans) {
            glDepthMask(GL_TRUE);
            glDisable(GL_BLEND);
        }
    }

    glUseProgram(0);
}

std::string WearablesEngine::statusJson() const {
    std::ostringstream os;
    const bool footOk = footwearDef_.hasRigid() && footwearAsm_.ok;
    os << "{\"hasBody\":" << (hasBody_ ? "true" : "false")
       << ",\"footwear\":{\"kind\":" << jsonEsc(clo3d::footwearKindKey(footwearDef_.kind))
       << ",\"name\":" << jsonEsc(footwearDef_.name)
       << ",\"active\":" << (footOk ? "true" : "false")
       << ",\"heeled\":" << (clo3d::footwearIsHeeled(footwearDef_.kind) ? "true" : "false")
       << ",\"sock\":" << jsonEsc(clo3d::sockStyleKey(footwearDef_.sock))
       << ",\"sockActive\":" << (hasSock_ ? "true" : "false")
       << ",\"soleLiftMm\":" << (footwearSoleLiftM() * 1000.0f)
       << ",\"heelHeightMm\":" << (footwearDef_.heel.heelHeight * 1000.0f)
       << ",\"groundY\":" << footwearAsm_.groundY
       << ",\"vertices\":" << (footOk ? footwearAsm_.vertexCount() : size_t(0))
       << ",\"status\":" << jsonEsc(footwearStatus_)
       << "},\"accessories\":[";
    for (size_t i = 0; i < accessoryDefs_.size(); ++i) {
        if (i) os << ",";
        const auto& d = accessoryDefs_[i];
        const bool ok = i < wornAccessories_.size() && wornAccessories_[i].ok();
        const size_t verts = ok ? wornAccessories_[i].assembly.vertexCount() : size_t(0);
        os << "{\"index\":" << i
           << ",\"kind\":" << jsonEsc(clo3d::accessoryKindKey(d.kind))
           << ",\"name\":" << jsonEsc(clo3d::accessoryKindName(d.kind))
           << ",\"side\":" << jsonEsc(clo3d::accessorySideKey(d.side))
           << ",\"visible\":" << (d.visible ? "true" : "false")
           << ",\"ok\":" << (ok ? "true" : "false")
           << ",\"vertices\":" << verts << "}";
    }
    os << "]}";
    return os.str();
}

}  // namespace fb
