#include "BodyMotion.hpp"

#include <glm/gtc/quaternion.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>

namespace fb {

namespace {
constexpr float kPi = 3.14159265358979f;

const char* kJointNames[kBodyJoints] = {
    "Pelvis", "L Hip", "R Hip", "Spine 1", "L Knee", "R Knee", "Spine 2", "L Ankle", "R Ankle", "Spine 3", "L Toes", "R Toes",
    "Neck", "L Collar", "R Collar", "Head", "L Shoulder", "R Shoulder", "L Elbow", "R Elbow", "L Wrist", "R Wrist", "L Hand", "R Hand"};

// Left-side (or central) limits in degrees; right-side joints mirror y and z (see mirrorJoint).
struct Lim { glm::vec3 lo, hi; };
const Lim kLeftLimits[kBodyJoints] = {
    {{-90, -180, -90}, {90, 180, 90}},      // pelvis (root heading is free)
    {{-130, -60, -30}, {40, 60, 75}},       // L hip: x<0 flexion, z>0 abduction
    {{-130, -60, -30}, {40, 60, 75}},       // R hip (mirrored)
    {{-30, -30, -25}, {35, 30, 25}},        // spine 1
    {{0, -15, -10}, {150, 15, 10}},         // L knee: x>0 flexion
    {{0, -15, -10}, {150, 15, 10}},
    {{-30, -30, -25}, {35, 30, 25}},        // spine 2
    {{-45, -30, -25}, {50, 30, 25}},        // L ankle: x<0 dorsiflexion
    {{-45, -30, -25}, {50, 30, 25}},
    {{-30, -30, -25}, {35, 30, 25}},        // spine 3
    {{-60, -15, -15}, {40, 15, 15}},        // L toes
    {{-60, -15, -15}, {40, 15, 15}},
    {{-45, -60, -40}, {45, 60, 40}},        // neck
    {{-25, -25, -15}, {25, 25, 30}},        // L collar: z>0 shrug
    {{-25, -25, -15}, {25, 25, 30}},
    {{-50, -70, -40}, {50, 70, 40}},        // head
    {{-170, -110, -100}, {100, 110, 165}},  // L shoulder: z<0 lowers the arm, z>0 raises it, x<0 swings it forward
    {{-170, -110, -100}, {100, 110, 165}},
    {{-90, -150, -20}, {90, 0, 20}},        // L elbow: y<0 flexion
    {{-90, -150, -20}, {90, 0, 20}},
    {{-90, -60, -80}, {90, 60, 80}},        // L wrist
    {{-90, -60, -80}, {90, 60, 80}},
    {{-40, -30, -60}, {40, 30, 30}},        // L hand (fingers as one unit): z<0 curls them
    {{-40, -30, -60}, {40, 30, 30}},
};

bool isRightJoint(int j) { return j == 2 || j == 5 || j == 8 || j == 11 || j == 14 || j == 17 || j == 19 || j == 21 || j == 23; }

glm::vec3 mirrorEuler(const glm::vec3& e) { return glm::vec3(e.x, -e.y, -e.z); }

float minJerk(float s) {
    s = std::clamp(s, 0.0f, 1.0f);
    return s * s * s * (10.0f + s * (-15.0f + 6.0f * s));
}

// Shoulder rotation + elbow flexion that aims the upper arm along u and the forearm along f (world-ish directions, rest-aligned
// parents). Left arm rest axis +X, flexion Ry(-theta) swings the forearm towards local +Z; right arm rest axis -X, flexion Ry(+theta).
void aimArm(BodyPoseEuler& p, bool left, glm::vec3 u, glm::vec3 f) {
    u = glm::normalize(u);
    f = glm::normalize(f);
    glm::vec3 perp = f - glm::dot(f, u) * u;
    if (glm::length(perp) < 1e-4f) perp = glm::vec3(0, 0, 1) - glm::dot(glm::vec3(0, 0, 1), u) * u;
    glm::vec3 Z = glm::normalize(perp);
    glm::vec3 X = left ? u : -u;
    glm::vec3 Y = glm::cross(Z, X);
    glm::mat3 R(X, Y, Z);
    float theta = glm::degrees(std::acos(std::clamp(glm::dot(u, f), -1.0f, 1.0f)));
    p.e[left ? 16 : 17] = matToEulerDeg(R);
    p.e[left ? 18 : 19] = glm::vec3(0.0f, left ? -theta : theta, 0.0f);
}

// Hip rotation + knee flexion: thigh rest axis -Y, knee flexion Rx(+theta) swings the shin towards -Z.
void aimLeg(BodyPoseEuler& p, bool left, glm::vec3 t, glm::vec3 s) {
    t = glm::normalize(t);
    s = glm::normalize(s);
    glm::vec3 perp = s - glm::dot(s, t) * t;
    if (glm::length(perp) < 1e-4f) perp = glm::vec3(0, 0, -1) - glm::dot(glm::vec3(0, 0, -1), t) * t;
    glm::vec3 Y = -t;
    glm::vec3 Z = -glm::normalize(perp);
    glm::vec3 X = glm::cross(Y, Z);
    glm::mat3 R(X, Y, Z);
    float theta = glm::degrees(std::acos(std::clamp(glm::dot(t, s), -1.0f, 1.0f)));
    p.e[left ? 1 : 2] = matToEulerDeg(R);
    p.e[left ? 4 : 5] = glm::vec3(theta, 0.0f, 0.0f);
}

void relaxedArms(BodyPoseEuler& p, float lowerDeg = 77.0f, float elbowDeg = 12.0f) {
    p.e[16] = glm::vec3(0, 0, -lowerDeg);
    p.e[17] = glm::vec3(0, 0, lowerDeg);
    p.e[18] = glm::vec3(0, -elbowDeg, 0);
    p.e[19] = glm::vec3(0, elbowDeg, 0);
    p.e[22] = glm::vec3(0, 0, -12);
    p.e[23] = glm::vec3(0, 0, 12);
}

BodyPoseEuler relaxedPose() {
    BodyPoseEuler p;
    relaxedArms(p);
    p.e[1] = glm::vec3(0, 0, 3);
    p.e[2] = glm::vec3(0, 0, -3);
    return p;
}

float sinT(double t, float hz, float ph = 0.0f) { return std::sin(float(2.0 * kPi * hz * t) + ph); }

// ---- procedural motion generators: 0..17, matching kProcNames (11..17 ported from ZD_ECN actions.py) ----
const char* kProcNames[] = {
    "Idle (breathing)", "Walk (procedural)", "Run", "Wave", "Talk gestures", "Look around",
    "Dance groove",     "Squat",             "Jumping jacks", "Stretch", "Turntable",
    "Turn 180", "Jump", "Mandiya Dance", "Dance Turn", "Dance Freeze", "Moonwalk", "Pop Hits"
};
const float kProcDur[] = {
    8.0f, 1.1f, 0.72f, 3.0f, 6.0f, 8.0f,
    2.0f, 3.2f, 1.4f,  8.0f, 12.0f,
    2.2f, 1.4f, 3.6f,  2.8f, 3.0f, 2.2f, 2.0f
};
constexpr int kProcCount = int(sizeof(kProcNames) / sizeof(kProcNames[0]));

void breathe(BodyPoseEuler& p, double t, float a) {
    float b = sinT(t, 0.24f);
    p.e[3].x += 0.8f * a * b;
    p.e[6].x += 0.8f * a * b;
    p.e[9].x -= 1.2f * a * b;
    p.e[13].z += 1.2f * a * b;
    p.e[14].z -= 1.2f * a * b;
    p.e[12].x += 0.5f * a * b;
}

BodyPoseEuler proceduralPose(int id, double t, float a, glm::vec3& rootOff) {
    BodyPoseEuler p = relaxedPose();
    rootOff = glm::vec3(0.0f);
    switch (id) {
        case 0: {   // idle: breathing, slow weight shift and glances
            breathe(p, t, a);
            float w = sinT(t, 0.09f);
            p.e[0].z += 2.0f * a * w;
            p.e[3].z -= 1.0f * a * w;
            p.e[9].z -= 0.8f * a * w;
            p.e[4].x += std::max(0.0f, -w) * 8.0f * a;
            p.e[5].x += std::max(0.0f, w) * 8.0f * a;
            p.e[15].y += 6.0f * a * sinT(t, 0.07f, 1.0f);
            p.e[15].x += 2.0f * a * sinT(t, 0.11f, 2.0f);
        } break;
        case 1:     // walk, ~1.8 steps/s
        case 2: {   // run
            const bool run = (id == 2);
            const float ph = float(2.0 * kPi * t / kProcDur[id]);
            const float s = std::sin(ph), c = std::cos(ph);
            const float hipA = (run ? 34.0f : 24.0f) * a, kneeA = (run ? 78.0f : 50.0f) * a;
            p.e[1].x = -hipA * s + (run ? -12.0f : -2.0f);
            p.e[2].x = hipA * s + (run ? -12.0f : -2.0f);
            p.e[4].x = 6.0f + kneeA * std::pow(std::max(0.0f, std::cos(ph + 0.55f)), 1.6f);
            p.e[5].x = 6.0f + kneeA * std::pow(std::max(0.0f, std::cos(ph + 0.55f + kPi)), 1.6f);
            p.e[7].x = 8.0f * a * std::sin(ph - 0.9f);
            p.e[8].x = 8.0f * a * std::sin(ph - 0.9f + kPi);
            p.e[0].y = 6.0f * a * s;
            p.e[0].z = 2.5f * a * std::cos(2.0f * ph);
            p.e[3].y = -3.0f * a * s; p.e[6].y = -3.0f * a * s; p.e[9].y = -3.5f * a * s;
            if (run) { p.e[3].x = 5.0f; p.e[6].x = 4.0f; p.e[9].x = 2.0f; p.e[15].x = -6.0f; }
            const float armA = (run ? 38.0f : 20.0f) * a;
            p.e[16] = glm::vec3(armA * s, 0, run ? -68.0f : -74.0f);
            p.e[17] = glm::vec3(-armA * s, 0, run ? 68.0f : 74.0f);
            const float el = run ? 85.0f : 18.0f;
            p.e[18] = glm::vec3(0, -(el + (run ? 10.0f : 12.0f) * std::max(0.0f, -s)), 0);
            p.e[19] = glm::vec3(0, el + (run ? 10.0f : 12.0f) * std::max(0.0f, s), 0);
            rootOff.y = (run ? 0.035f : 0.012f) * a * std::max(0.0f, std::cos(2.0f * ph));
            (void)c;
        } break;
        case 3: {   // wave with the right hand
            breathe(p, t, a);
            const float sw = 0.38f * a * sinT(t, 1.6f);
            aimArm(p, false, glm::vec3(-0.93f, 0.28f, 0.22f), glm::vec3(0.10f + sw, 0.97f, 0.12f));
            p.e[21] = glm::vec3(0, 0, -10.0f * sinT(t, 1.6f, 0.6f));
            p.e[15].z = -4.0f; p.e[15].y = -6.0f;
        } break;
        case 4: {   // talk gestures
            breathe(p, t, a);
            const float g1 = sinT(t, 0.55f), g2 = sinT(t, 0.37f, 1.3f), g3 = sinT(t, 1.1f, 0.4f);
            aimArm(p, true, glm::vec3(0.30f, -0.92f, 0.22f), glm::vec3(0.25f + 0.25f * a * g1, -0.15f + 0.20f * a * g3, 1.0f));
            aimArm(p, false, glm::vec3(-0.28f, -0.94f, 0.18f), glm::vec3(-0.20f - 0.25f * a * g2, -0.25f + 0.15f * a * g1, 1.0f));
            p.e[20].z = 15.0f * a * g2; p.e[21].z = -15.0f * a * g1;
            p.e[22].z = -20.0f; p.e[23].z = 20.0f;
            p.e[15].x = 4.0f * a * g3; p.e[15].y = 8.0f * a * g1; p.e[12].y = 4.0f * a * g1;
        } break;
        case 5: {   // look around: slow head/neck scans with holds
            breathe(p, t, a);
            const double ph = std::fmod(t / kProcDur[5], 1.0);
            auto ease = [](float x) { return x * x * (3.0f - 2.0f * x); };
            float yaw = 0.0f;
            if (ph < 0.15) yaw = 0.0f;
            else if (ph < 0.30) yaw = 55.0f * ease(float((ph - 0.15) / 0.15));
            else if (ph < 0.45) yaw = 55.0f;
            else if (ph < 0.65) yaw = 55.0f - 110.0f * ease(float((ph - 0.45) / 0.20));
            else if (ph < 0.80) yaw = -55.0f;
            else yaw = -55.0f + 55.0f * ease(float((ph - 0.80) / 0.20));
            yaw *= a;
            p.e[15].y = 0.55f * yaw; p.e[12].y = 0.30f * yaw; p.e[9].y = 0.10f * yaw; p.e[6].y = 0.05f * yaw;
            p.e[15].x = -6.0f * std::sin(float(ph) * 2.0f * kPi) * a;
        } break;
        case 6: {   // dance groove (120 bpm)
            const float ph = float(2.0 * kPi * t / kProcDur[6]);
            const float beat = std::abs(std::sin(ph * 2.0f));
            p.e[4].x = 10.0f + 16.0f * beat * a; p.e[5].x = 10.0f + 16.0f * beat * a;
            p.e[1].x = -8.0f - 10.0f * beat * a; p.e[2].x = -8.0f - 10.0f * beat * a;
            p.e[7].x = -6.0f * beat * a; p.e[8].x = -6.0f * beat * a;
            p.e[0].z = 6.0f * a * std::sin(ph); p.e[0].y = 10.0f * a * std::sin(ph);
            p.e[3].z = -4.0f * a * std::sin(ph); p.e[9].z = -3.0f * a * std::sin(ph);
            p.e[9].y = -8.0f * a * std::sin(ph);
            aimArm(p, true, glm::vec3(0.45f, -0.55f + 0.5f * std::sin(ph), 0.5f), glm::vec3(0.0f, 0.6f, 0.8f));
            aimArm(p, false, glm::vec3(-0.45f, -0.55f - 0.5f * std::sin(ph), 0.5f), glm::vec3(0.0f, 0.6f, 0.8f));
            p.e[15].x = 6.0f * a * std::sin(ph * 2.0f); p.e[15].z = 4.0f * a * std::sin(ph);
        } break;
        case 7: {   // squat
            const float ph = float(std::fmod(t / kProcDur[7], 1.0));
            const float d = a * (0.5f - 0.5f * std::cos(ph * 2.0f * kPi));
            p.e[1].x = -105.0f * d; p.e[2].x = -105.0f * d;
            p.e[1].z = 10.0f * d + 3.0f; p.e[2].z = -10.0f * d - 3.0f;
            p.e[4].x = 120.0f * d; p.e[5].x = 120.0f * d;
            p.e[7].x = -30.0f * d; p.e[8].x = -30.0f * d;
            p.e[3].x = 14.0f * d; p.e[6].x = 10.0f * d; p.e[9].x = 4.0f * d; p.e[15].x = -18.0f * d;
            const glm::vec3 fwd(0.0f, -1.0f + d, d * 1.2f);
            aimArm(p, true, glm::vec3(0.15f, fwd.y, fwd.z + 0.05f), glm::vec3(0.1f, fwd.y + 0.05f, fwd.z + 0.1f));
            aimArm(p, false, glm::vec3(-0.15f, fwd.y, fwd.z + 0.05f), glm::vec3(-0.1f, fwd.y + 0.05f, fwd.z + 0.1f));
        } break;
        case 8: {   // jumping jacks
            const float ph = float(std::fmod(t / kProcDur[8], 1.0));
            const float o = 0.5f - 0.5f * std::cos(ph * 2.0f * kPi);   // 0 closed -> 1 open
            const float up = -72.0f + (150.0f + 72.0f) * o * a;
            p.e[16] = glm::vec3(0, 0, up); p.e[17] = glm::vec3(0, 0, -up);
            p.e[18] = glm::vec3(0, -10.0f, 0); p.e[19] = glm::vec3(0, 10.0f, 0);
            p.e[1].z = 3.0f + 14.0f * o * a; p.e[2].z = -3.0f - 14.0f * o * a;
            p.e[4].x = 8.0f + 10.0f * std::abs(std::sin(ph * 2.0f * kPi)); p.e[5].x = p.e[4].x;
            rootOff.y = 0.07f * a * std::max(0.0f, std::sin(ph * 4.0f * kPi));
        } break;
        case 9: {   // stretch: arms overhead, side bends
            const float ph = float(2.0 * kPi * t / kProcDur[9]);
            const float raise = a * std::clamp(1.4f * (0.5f - 0.5f * std::cos(ph)), 0.0f, 1.0f);
            const float side = a * std::sin(ph * 0.5f);
            p.e[16] = glm::vec3(0, 0, -72.0f + 230.0f * raise); p.e[17] = glm::vec3(0, 0, 72.0f - 230.0f * raise);
            p.e[16].z = std::min(p.e[16].z, 160.0f); p.e[17].z = std::max(p.e[17].z, -160.0f);
            p.e[3].z = -8.0f * side * raise; p.e[6].z = -8.0f * side * raise; p.e[9].z = -6.0f * side * raise;
            p.e[9].x = -6.0f * raise; p.e[15].x = -10.0f * raise;
            breathe(p, t, a);
        } break;
        case 10: {  // turntable presentation (slow root spin)
            breathe(p, t, a);
            p.e[0].y = float(std::fmod(360.0 * t / kProcDur[10], 360.0));
        } break;
        case 11: {  // ZD-ECN Turn 180: oculo-cephalic lead + stepping turn
            const float dur = kProcDur[11];
            const float s = float(std::fmod(std::max(0.0, t), double(dur)) / double(dur));
            const float yaw = 180.0f * minJerk(s < 0.7f ? (s / 0.7f) : (1.0f - (s - 0.7f) / 0.3f));
            const float stepPh = float(2.0 * kPi * s * 2.0);
            const float sinP = std::sin(stepPh);
            const float lead = std::sin(s * kPi);
            p.e[0] = glm::vec3(2.0f * a, yaw, 2.5f * a * sinP);
            p.e[3].y = 6.0f * a * lead; p.e[6].y = 8.0f * a * lead;
            p.e[12].y = 11.0f * a * lead; p.e[15].y = 15.0f * a * lead;
            p.e[1].x = -16.0f * a * std::max(0.0f, sinP);
            p.e[2].x = -16.0f * a * std::max(0.0f, -sinP);
            p.e[4].x = 22.0f * a * std::max(0.0f, sinP);
            p.e[5].x = 22.0f * a * std::max(0.0f, -sinP);
            p.e[16].x = 10.0f * a * sinP; p.e[17].x = -10.0f * a * sinP;
            p.e[18].y = -20.0f; p.e[19].y = 20.0f;
            rootOff.y = 0.015f * a * std::abs(sinP);
        } break;
        case 12: {  // ZD-ECN Jump: crouch anticipation -> ballistic arc -> landing absorption
            const float dur = kProcDur[12];
            const float s = float(std::fmod(std::max(0.0, t), double(dur)) / double(dur));
            if (s < 0.28f) {
                const float c = minJerk(s / 0.28f) * a;
                p.e[1].x = -52.0f * c; p.e[2].x = -52.0f * c;
                p.e[4].x = 76.0f * c;  p.e[5].x = 76.0f * c;
                p.e[7].x = -24.0f * c; p.e[8].x = -24.0f * c;
                p.e[3].x = 12.0f * c;  p.e[15].x = -10.0f * c;
                p.e[16] = glm::vec3(28.0f * c, 0, -68.0f);
                p.e[17] = glm::vec3(28.0f * c, 0, 68.0f);
            } else if (s < 0.78f) {
                const float pAir = (s - 0.28f) / 0.50f;
                const float para = 4.0f * pAir * (1.0f - pAir);
                const float paraA = para * a;
                p.e[1].x = -28.0f * paraA; p.e[2].x = -28.0f * paraA;
                p.e[4].x = 46.0f * paraA;  p.e[5].x = 46.0f * paraA;
                p.e[7].x = 22.0f * paraA;  p.e[8].x = 22.0f * paraA;
                p.e[3].x = -6.0f * paraA;
                aimArm(p, true,  glm::vec3(0.45f, -0.25f + 0.95f * paraA, 0.55f), glm::vec3(0.25f, 0.85f, 0.45f));
                aimArm(p, false, glm::vec3(-0.45f, -0.25f + 0.95f * paraA, 0.55f), glm::vec3(-0.25f, 0.85f, 0.45f));
                rootOff.y = 0.22f * paraA;
            } else {
                const float sLand = (s - 0.78f) / 0.22f;
                const float shock = std::exp(-3.2f * sLand) * std::sin(kPi * std::min(1.0f, sLand * 1.4f)) * a;
                p.e[1].x = -38.0f * shock; p.e[2].x = -38.0f * shock;
                p.e[4].x = 58.0f * shock;  p.e[5].x = 58.0f * shock;
                p.e[3].x = 14.0f * shock;  p.e[12].x = -12.0f * shock;
            }
        } break;
        case 13: {  // ZD-ECN Mandiya Dance: deep plie stance, rhythmic CoM weight shift + sculptural mudra sweeps
            const float dur = kProcDur[13];
            const float s = float(std::fmod(std::max(0.0, t), double(dur)) / double(dur));
            const float ph = float(2.0 * kPi * s * 2.0);
            const float env = minJerk(std::min(1.0f, s / 0.12f)) * minJerk(std::min(1.0f, (1.0f - s) / 0.12f));
            const float bounce = 0.025f * std::pow(std::sin(2.0f * ph), 2.0f) * a * env;
            const float sp = std::sin(ph), cp = std::cos(ph);
            // Deep plie stance
            const float dp = a * (0.45f + 0.55f * env);
            p.e[1] = glm::vec3(-42.0f * dp - 6.0f * std::max(0.0f, sp), -14.0f * dp, 24.0f * dp);
            p.e[2] = glm::vec3(-42.0f * dp - 6.0f * std::max(0.0f, -sp), 14.0f * dp, -24.0f * dp);
            p.e[4].x = 68.0f * dp + 14.0f * std::max(0.0f, sp);
            p.e[5].x = 68.0f * dp + 14.0f * std::max(0.0f, -sp);
            p.e[7].x = -22.0f * dp; p.e[8].x = -22.0f * dp;
            p.e[0] = glm::vec3(4.0f * dp, 4.0f * sp * a, 3.0f * cp * a);
            p.e[3].z = -4.0f * cp * a; p.e[6].x = -3.0f * dp; p.e[9].x = -3.0f * dp;
            p.e[13].z = 4.0f * std::sin(2.0f * ph) * a;
            p.e[14].z = -4.0f * std::sin(2.0f * ph) * a;
            // Sculptural arched Mandiya arms + wrist lag + Drishti gaze
            aimArm(p, true,  glm::vec3(0.88f, -0.15f + 0.18f * std::sin(ph - 0.2f) * a, 0.38f),
                             glm::vec3(0.45f, 0.65f + 0.15f * std::cos(ph - 0.2f) * a, 0.55f));
            aimArm(p, false, glm::vec3(-0.88f, -0.15f - 0.18f * std::sin(ph - 0.2f) * a, 0.38f),
                             glm::vec3(-0.45f, 0.65f - 0.15f * std::cos(ph - 0.2f) * a, 0.55f));
            p.e[20] = glm::vec3(12.0f * std::cos(ph - 0.45f) * a, 0, -24.0f);
            p.e[21] = glm::vec3(-12.0f * std::cos(ph - 0.45f) * a, 0, 24.0f);
            p.e[12].y = 5.0f * cp * a; p.e[15].y = 10.0f * cp * a; p.e[15].z = 6.0f * sp * a;
            rootOff.y = -bounce;
        } break;
        case 14: {  // ZD-ECN Dance Turn: 360 vattam spin in low stance
            const float dur = kProcDur[14];
            const float s = float(std::fmod(std::max(0.0, t), double(dur)) / double(dur));
            const float turnDeg = 360.0f * minJerk(s);
            const float ph = float(2.0 * kPi * s * 3.0);
            const float sp = std::sin(ph);
            p.e[0] = glm::vec3(3.0f * a, turnDeg, 3.0f * sp * a);
            p.e[1] = glm::vec3(-28.0f * a, -8.0f * a, 14.0f * a);
            p.e[2] = glm::vec3(-28.0f * a, 8.0f * a, -14.0f * a);
            p.e[4].x = 46.0f * a + 10.0f * std::max(0.0f, sp);
            p.e[5].x = 46.0f * a + 10.0f * std::max(0.0f, -sp);
            aimArm(p, true,  glm::vec3(0.80f, 0.10f * std::sin(2.0f * ph), 0.52f), glm::vec3(0.35f, 0.72f, 0.55f));
            aimArm(p, false, glm::vec3(-0.80f, -0.10f * std::sin(2.0f * ph), 0.52f), glm::vec3(-0.35f, 0.72f, 0.55f));
            p.e[15].y = 14.0f * std::sin(s * 2.0f * kPi) * a;
            rootOff.y = 0.018f * std::abs(sp) * a;
        } break;
        case 15: {  // ZD-ECN Dance Freeze: heroic statue posture with breathing
            const float dur = kProcDur[15];
            const float s = float(std::fmod(std::max(0.0, t), double(dur)) / double(dur));
            const float set = minJerk(std::min(1.0f, s / 0.25f));
            breathe(p, t, a);
            p.e[1] = glm::vec3(-34.0f * set * a, -12.0f * set * a, 20.0f * set * a);
            p.e[2] = glm::vec3(-34.0f * set * a, 12.0f * set * a, -20.0f * set * a);
            p.e[4].x = 56.0f * set * a; p.e[5].x = 56.0f * set * a;
            p.e[9].x = -8.0f * set * a; p.e[15].x = -6.0f * set * a; p.e[15].y = 8.0f * set * a;
            aimArm(p, true,  glm::vec3(0.58f, -0.78f, -0.02f), glm::vec3(-0.50f, -0.78f, 0.25f));
            aimArm(p, false, glm::vec3(-0.68f, 0.45f, 0.35f), glm::vec3(-0.20f, 0.92f, 0.30f));
        } break;
        case 16: {  // ZD-ECN Moonwalk: alternating flat-glide & toe-pop cadence + smooth torso lean
            const float dur = kProcDur[16];
            const float s = float(std::fmod(std::max(0.0, t), double(dur)) / double(dur));
            const float cyc = s * 2.0f;
            const int k = int(std::floor(cyc)) % 2;
            const float u = cyc - std::floor(cyc);
            const float glide = 0.5f - 0.5f * std::cos(kPi * std::clamp((u - 0.15f) / 0.85f, 0.0f, 1.0f));
            const float toe = minJerk(std::min(1.0f, u / 0.18f));
            const float lFlex = (k == 0) ? (38.0f * (1.0f - glide)) : (42.0f * toe);
            const float rFlex = (k == 1) ? (38.0f * (1.0f - glide)) : (42.0f * toe);
            p.e[1].x = -14.0f * (k == 0 ? 1.0f - glide : toe) * a;
            p.e[2].x = -14.0f * (k == 1 ? 1.0f - glide : toe) * a;
            p.e[4].x = lFlex * a; p.e[5].x = rFlex * a;
            p.e[7].x = (k == 0) ? (-6.0f * glide * a) : (32.0f * toe * a);
            p.e[8].x = (k == 1) ? (-6.0f * glide * a) : (32.0f * toe * a);
            const float ph = cyc * kPi;
            p.e[0] = glm::vec3(4.0f * a, 3.0f * std::sin(ph) * a, 0);
            p.e[3].x = 3.0f * a; p.e[15].x = -4.0f * a;
            p.e[16] = glm::vec3(18.0f * std::cos(ph) * a, 0, -72.0f);
            p.e[17] = glm::vec3(-18.0f * std::cos(ph) * a, 0, 72.0f);
            p.e[18].y = -(28.0f + 12.0f * std::max(0.0f, std::cos(ph)) * a);
            p.e[19].y = 28.0f + 12.0f * std::max(0.0f, -std::cos(ph)) * a;
            rootOff.y = -0.012f * std::pow(std::sin(ph), 2.0f) * a;
        } break;
        case 17: {  // ZD-ECN Pop Hits: crisp snap-and-hold beats with knee dip
            const float dur = kProcDur[17];
            const float s = float(std::fmod(std::max(0.0, t), double(dur)) / double(dur));
            const float fbeat = s * 4.0f;
            const int b = int(std::floor(fbeat)) % 4;
            const float u = fbeat - std::floor(fbeat);
            const float w = minJerk(std::min(1.0f, u / 0.22f));
            auto hitPose = [&](int idx) -> BodyPoseEuler {
                BodyPoseEuler h = relaxedPose();
                switch (idx % 4) {
                    case 0:
                        h.e[0].y = 10.0f * a; h.e[15].y = 18.0f * a;
                        aimArm(h, false, glm::vec3(-0.55f, 0.25f, 0.78f), glm::vec3(-0.15f, 0.92f, 0.30f));
                        break;
                    case 1:
                        h.e[0].z = 5.0f * a; h.e[13].z = 12.0f * a; h.e[14].z = -12.0f * a; h.e[15].y = -18.0f * a;
                        aimArm(h, true,  glm::vec3(0.75f, -0.45f, 0.42f), glm::vec3(0.25f, 0.65f, 0.70f));
                        aimArm(h, false, glm::vec3(-0.75f, -0.45f, 0.42f), glm::vec3(-0.25f, 0.65f, 0.70f));
                        break;
                    case 2:
                        h.e[0].y = -12.0f * a; h.e[9].y = -8.0f * a; h.e[15].y = -14.0f * a;
                        aimArm(h, true,  glm::vec3(0.42f, 0.68f, 0.58f), glm::vec3(0.32f, 0.88f, 0.35f));
                        aimArm(h, false, glm::vec3(-0.62f, -0.35f, 0.68f), glm::vec3(-0.15f, 0.75f, 0.62f));
                        break;
                    default:
                        h.e[3].x = 7.0f * a; h.e[12].x = 8.0f * a; h.e[15].x = 10.0f * a;
                        aimArm(h, true,  glm::vec3(0.60f, -0.60f, 0.48f), glm::vec3(0.45f, 0.40f, 0.80f));
                        aimArm(h, false, glm::vec3(-0.60f, -0.60f, 0.48f), glm::vec3(-0.45f, 0.40f, 0.80f));
                        break;
                }
                return h;
            };
            BodyPoseEuler prev = hitPose((b + 3) % 4), cur = hitPose(b);
            for (int j = 0; j < kBodyJoints; ++j) p.e[j] = glm::mix(prev.e[j], cur.e[j], w);
            const float dip = std::sin(kPi * std::min(1.0f, u / 0.45f)) * a;
            p.e[1].x = -16.0f * dip; p.e[2].x = -16.0f * dip;
            p.e[4].x = 26.0f * dip;  p.e[5].x = 26.0f * dip;
            rootOff.y = -0.025f * dip;
        } break;
        default: break;
    }
    return p;
}

float applyCurve(BlendCurve c, float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    switch (c) {
        case BlendCurve::Linear: return x;
        case BlendCurve::EaseInOut: return x * x * x * (10.0f + x * (-15.0f + 6.0f * x));
        case BlendCurve::Inertial: {
            // Smooth critically-damped feel: rapid initial catch-up with soft settle
            return 1.0f - (1.0f - x) * (1.0f - x) * (1.0f - x) * (1.0f + 2.0f * x);
        }
        case BlendCurve::Smoothstep:
        default:
            return x * x * (3.0f - 2.0f * x);
    }
}

float poseDist(const glm::mat3 a[kBodyJoints], const glm::mat3 b[kBodyJoints]) {
    // Weighted geodesic rotation distance across spine, limbs, pelvis heading ignored
    static constexpr float kW[kBodyJoints] = {
        0.2f, 1.4f, 1.4f, 0.9f, 1.3f, 1.3f, 0.9f, 0.5f, 0.5f, 0.8f, 0.2f, 0.2f,
        0.5f, 0.6f, 0.6f, 0.6f, 1.5f, 1.5f, 1.2f, 1.2f, 0.3f, 0.3f, 0.1f, 0.1f
    };
    float sum = 0.0f;
    for (int j = 0; j < kBodyJoints; ++j) {
        glm::quat qa = glm::quat_cast(a[j]);
        glm::quat qb = glm::quat_cast(b[j]);
        float d = std::min(1.0f, std::abs(glm::dot(qa, qb)));
        sum += kW[j] * 2.0f * std::acos(d);
    }
    return sum;
}

std::string lcStr(std::string s) {
    for (char& c : s) c = char(std::tolower((unsigned char)c));
    return s;
}

}  // namespace

const char* boneMaskName(BoneMask m) {
    switch (m) {
        case BoneMask::UpperBody: return "UpperBody";
        case BoneMask::LowerBody: return "LowerBody";
        case BoneMask::HeadNeck:  return "HeadNeck";
        case BoneMask::RightArm:  return "RightArm";
        case BoneMask::LeftArm:   return "LeftArm";
        default: return "FullBody";
    }
}

float boneMaskWeight(BoneMask mask, int joint) {
    if (joint < 0 || joint >= kBodyJoints) return 0.0f;
    switch (mask) {
        case BoneMask::FullBody: return 1.0f;
        case BoneMask::UpperBody:
            if (joint == 3 || joint == 6 || joint == 9 || joint == 12 || joint == 13 || joint == 14 || joint == 15 || joint >= 16)
                return 1.0f;
            return 0.0f;
        case BoneMask::LowerBody:
            if (joint == 0 || joint == 1 || joint == 2 || joint == 4 || joint == 5 || joint == 7 || joint == 8 || joint == 10 || joint == 11)
                return 1.0f;
            return 0.0f;
        case BoneMask::HeadNeck:
            if (joint == 12 || joint == 15) return 1.0f;
            if (joint == 9) return 0.35f;
            return 0.0f;
        case BoneMask::RightArm:
            if (joint == 14 || joint == 17 || joint == 19 || joint == 21 || joint == 23) return 1.0f;
            return 0.0f;
        case BoneMask::LeftArm:
            if (joint == 13 || joint == 16 || joint == 18 || joint == 20 || joint == 22) return 1.0f;
            return 0.0f;
    }
    return 1.0f;
}

const char* stateNodeKindName(StateNodeKind k) {
    switch (k) {
        case StateNodeKind::Pose: return "pose";
        case StateNodeKind::BlendSpace2D: return "blend2d";
        default: return "clip";
    }
}

const char* blendCurveName(BlendCurve c) {
    switch (c) {
        case BlendCurve::Linear: return "Linear";
        case BlendCurve::EaseInOut: return "EaseInOut";
        case BlendCurve::Inertial: return "Inertial";
        default: return "Smoothstep";
    }
}

const char* condOpName(CondOp op) {
    switch (op) {
        case CondOp::GT: return ">";
        case CondOp::LT: return "<";
        case CondOp::GE: return ">=";
        case CondOp::LE: return "<=";
        case CondOp::EQ: return "==";
        case CondOp::Trigger: return "Trigger";
        default: return "None";
    }
}

const char* smplJointName(int j) { return (j >= 0 && j < kBodyJoints) ? kJointNames[j] : "?"; }

glm::vec3 jointLimitMinDeg(int j) {
    if (j < 0 || j >= kBodyJoints) return glm::vec3(-180.0f);
    const Lim& l = kLeftLimits[j];
    return isRightJoint(j) ? glm::vec3(l.lo.x, -l.hi.y, -l.hi.z) : l.lo;
}
glm::vec3 jointLimitMaxDeg(int j) {
    if (j < 0 || j >= kBodyJoints) return glm::vec3(180.0f);
    const Lim& l = kLeftLimits[j];
    return isRightJoint(j) ? glm::vec3(l.hi.x, -l.lo.y, -l.lo.z) : l.hi;
}

int mirrorJoint(int j) {
    static const int m[kBodyJoints] = {0, 2, 1, 3, 5, 4, 6, 8, 7, 9, 11, 10, 12, 14, 13, 15, 17, 16, 19, 18, 21, 20, 23, 22};
    return (j >= 0 && j < kBodyJoints) ? m[j] : j;
}

glm::mat3 rotX(float d) { float r = glm::radians(d), c = std::cos(r), s = std::sin(r); return glm::mat3(1, 0, 0, 0, c, s, 0, -s, c); }
glm::mat3 rotY(float d) { float r = glm::radians(d), c = std::cos(r), s = std::sin(r); return glm::mat3(c, 0, -s, 0, 1, 0, s, 0, c); }
glm::mat3 rotZ(float d) { float r = glm::radians(d), c = std::cos(r), s = std::sin(r); return glm::mat3(c, s, 0, -s, c, 0, 0, 0, 1); }

glm::mat3 eulerDegToMat(const glm::vec3& e) { return rotX(e.x) * rotY(e.y) * rotZ(e.z); }

glm::vec3 matToEulerDeg(const glm::mat3& m) {
    const float r02 = m[2][0], r12 = m[2][1], r22 = m[2][2], r01 = m[1][0], r00 = m[0][0];
    const float b = std::asin(std::clamp(r02, -1.0f, 1.0f));
    float a, c;
    if (std::abs(r02) < 0.9999f) {
        a = std::atan2(-r12, r22);
        c = std::atan2(-r01, r00);
    } else {
        a = std::atan2(m[1][2], m[1][1]);
        c = 0.0f;
    }
    return glm::degrees(glm::vec3(a, b, c));
}

glm::mat3 axisAngleToMat(const glm::vec3& aa) {
    float th = glm::length(aa);
    if (th < 1e-8f) return glm::mat3(1.0f);
    return glm::mat3_cast(glm::angleAxis(th, aa / th));
}

glm::mat3 slerpMat(const glm::mat3& a, const glm::mat3& b, float t) {
    return glm::mat3_cast(glm::slerp(glm::quat_cast(a), glm::quat_cast(b), t));
}

void mirrorRotations(glm::mat3 R[kBodyJoints]) {
    glm::mat3 tmp[kBodyJoints];
    for (int j = 0; j < kBodyJoints; ++j) {
        int m = mirrorJoint(j);
        glm::quat q = glm::quat_cast(R[m]);
        // Reflection across sagittal YZ plane flips y and z quaternion vector components
        glm::quat qm(q.w, q.x, -q.y, -q.z);
        tmp[j] = glm::mat3_cast(glm::normalize(qm));
    }
    for (int j = 0; j < kBodyJoints; ++j) R[j] = tmp[j];
}

const std::vector<std::string>& posePresetNames() {
    static const std::vector<std::string> n = {"T-Pose",  "A-Pose", "Relaxed",   "Contrapposto",   "Hands on Hips",
                                               "Hero",    "Thinking", "Wave",    "Reach Up",       "Point",
                                               "Shrug",   "Walking Stride", "Running", "Sitting",  "Kneeling"};
    return n;
}

BodyPoseEuler posePreset(int idx) {
    BodyPoseEuler p;
    switch (idx) {
        case 0: break;
        case 1: p.e[16] = glm::vec3(0, 0, -45); p.e[17] = glm::vec3(0, 0, 45); break;
        case 2: p = relaxedPose(); break;
        case 3:
            p = relaxedPose();
            p.e[0] = glm::vec3(0, 6, -4);
            p.e[3].z = 3; p.e[6].z = 3; p.e[9].z = 2; p.e[9].y = -4;
            p.e[1] = glm::vec3(-8, 4, -2); p.e[4].x = 16; p.e[7].x = -4;
            p.e[2] = glm::vec3(0, 0, -5);
            p.e[15] = glm::vec3(2, 10, -3); p.e[12].y = 4;
            p.e[16].z = -76; p.e[17].z = 70; p.e[18].y = -8; p.e[19].y = 18;
            break;
        case 4:
        case 5:
            p = relaxedPose();
            aimArm(p, true, glm::vec3(0.60f, -0.78f, -0.02f), glm::vec3(-0.50f, -0.78f, 0.25f));
            aimArm(p, false, glm::vec3(-0.60f, -0.78f, -0.02f), glm::vec3(0.50f, -0.78f, 0.25f));
            p.e[22].z = -35; p.e[23].z = 35;
            if (idx == 5) {
                p.e[9].x = -8; p.e[6].x = -3; p.e[15].x = -6;
                p.e[1].z = 9; p.e[2].z = -9;
                p.e[13].z = -4; p.e[14].z = 4;
            }
            break;
        case 6:
            p = relaxedPose();
            aimArm(p, false, glm::vec3(-0.22f, -0.86f, 0.46f), glm::vec3(0.55f, 0.83f, 0.0f));
            aimArm(p, true, glm::vec3(0.12f, -0.92f, 0.36f), glm::vec3(-0.92f, 0.05f, 0.40f));
            p.e[15] = glm::vec3(10, 0, 6); p.e[12].x = 6; p.e[9].x = 6;
            p.e[23].z = 30;
            break;
        case 7:
            p = relaxedPose();
            aimArm(p, false, glm::vec3(-0.93f, 0.28f, 0.22f), glm::vec3(0.10f, 0.97f, 0.12f));
            p.e[15] = glm::vec3(0, -6, -4);
            break;
        case 8:
            p.e[16] = glm::vec3(0, 0, 80); p.e[17] = glm::vec3(0, 0, -80);
            p.e[9].x = -6; p.e[15].x = -14;
            break;
        case 9:
            p = relaxedPose();
            aimArm(p, false, glm::vec3(-0.15f, 0.12f, 1.0f), glm::vec3(-0.12f, 0.12f, 1.0f));
            p.e[23] = glm::vec3(0, 0, 25);
            p.e[15].y = -8; p.e[9].y = -6;
            break;
        case 10:
            p = relaxedPose();
            aimArm(p, true, glm::vec3(0.22f, -0.95f, 0.10f), glm::vec3(0.45f, -0.10f, 0.88f));
            aimArm(p, false, glm::vec3(-0.22f, -0.95f, 0.10f), glm::vec3(-0.45f, -0.10f, 0.88f));
            p.e[13].z = 16; p.e[14].z = -16; p.e[15] = glm::vec3(0, 0, 8);
            p.e[20].x = -70; p.e[21].x = -70;
            break;
        case 11:
            p = relaxedPose();
            p.e[1].x = -24; p.e[2].x = 16; p.e[4].x = 6; p.e[5].x = 22; p.e[8].x = 10; p.e[7].x = -8;
            p.e[16].x = 18; p.e[17].x = -18; p.e[18].y = -24; p.e[19].y = 14;
            p.e[0].y = 5; p.e[9].y = -5;
            break;
        case 12:
            p = relaxedPose();
            p.e[1].x = -60; p.e[4].x = 85; p.e[2].x = 22; p.e[5].x = 40; p.e[8].x = 20;
            p.e[3].x = 8; p.e[6].x = 6; p.e[15].x = -8;
            p.e[16] = glm::vec3(36, 0, -70); p.e[17] = glm::vec3(-40, 0, 70);
            p.e[18].y = -90; p.e[19].y = 95;
            p.e[22].z = -45; p.e[23].z = 45;
            break;
        case 13:
            p = relaxedPose();
            p.e[1] = glm::vec3(-90, 0, 6); p.e[2] = glm::vec3(-90, 0, -6);
            p.e[4].x = 90; p.e[5].x = 90;
            aimArm(p, true, glm::vec3(0.18f, -0.85f, 0.50f), glm::vec3(0.05f, -0.25f, 1.0f));
            aimArm(p, false, glm::vec3(-0.18f, -0.85f, 0.50f), glm::vec3(-0.05f, -0.25f, 1.0f));
            p.e[3].x = 4;
            break;
        case 14:
            p = relaxedPose();
            aimLeg(p, true, glm::vec3(0.08f, -0.05f, 1.0f), glm::vec3(0.05f, -1.0f, 0.0f));
            aimLeg(p, false, glm::vec3(-0.08f, -1.0f, -0.05f), glm::vec3(-0.02f, 0.0f, -1.0f));
            p.e[8].x = 40;
            aimArm(p, true, glm::vec3(0.25f, -0.82f, 0.50f), glm::vec3(0.0f, -0.2f, 1.0f));
            break;
        default: break;
    }
    return p;
}

void mirrorPose(BodyPoseEuler& p, bool leftToRight) {
    for (int j = 0; j < kBodyJoints; ++j) {
        int m = mirrorJoint(j);
        if (m == j) continue;
        bool jLeft = !isRightJoint(j);
        if (jLeft == leftToRight) p.e[m] = mirrorEuler(p.e[j]);
    }
}

void clampPoseToLimits(BodyPoseEuler& p) {
    for (int j = 0; j < kBodyJoints; ++j) p.e[j] = glm::clamp(p.e[j], jointLimitMinDeg(j), jointLimitMaxDeg(j));
}

// ---------------------------------------------------------------------------------------------------------------------------
MotionPlayer::MotionPlayer() {
    for (int i = 0; i < kProcCount; ++i) {
        MotionClip c;
        c.name = kProcNames[i];
        c.procId = i;
        c.duration = kProcDur[i];
        clips_.push_back(std::move(c));
    }
}

int MotionPlayer::findClipIndex(const std::string& name) const {
    const std::string want = lcStr(name);
    for (size_t i = 0; i < clips_.size(); ++i)
        if (lcStr(clips_[i].name) == want) return int(i);
    for (size_t i = 0; i < clips_.size(); ++i)
        if (lcStr(clips_[i].name).find(want) != std::string::npos) return int(i);
    return -1;
}

int MotionPlayer::addOrReplaceMocapClip(const std::string& name, std::vector<glm::mat3> frames, std::vector<glm::vec3> rootOffs, float fps) {
    if (frames.empty()) return -1;
    MotionClip c;
    c.name = name;
    c.procId = -1;
    c.fps = std::max(1.0f, fps);
    c.frameCount = int(frames.size() / kBodyJoints);
    c.duration = float(c.frameCount) / c.fps;
    c.frames = std::move(frames);
    c.rootOffs = std::move(rootOffs);
    for (size_t i = 0; i < clips_.size(); ++i) {
        if (lcStr(clips_[i].name) == lcStr(name)) {
            clips_[i] = std::move(c);
            return int(i);
        }
    }
    clips_.push_back(std::move(c));
    return int(clips_.size()) - 1;
}

bool MotionPlayer::loadMocapWithRoot(const std::string& binPath, const std::string& rootBinPath, const std::string& name, float fps, std::string& err) {
    std::ifstream f(binPath, std::ios::binary | std::ios::ate);
    if (!f) { err = "cannot open " + binPath; return false; }
    size_t bytes = size_t(f.tellg());
    if (bytes == 0 || bytes % (72 * sizeof(float)) != 0) { err = binPath + ": size is not a multiple of 72 floats"; return false; }
    std::vector<float> raw(bytes / sizeof(float));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(raw.data()), std::streamsize(bytes));
    int frameCount = int(raw.size() / 72);
    std::vector<glm::mat3> frames(size_t(frameCount) * kBodyJoints);
    glm::vec2 heading(0.0f);
    for (int fr = 0; fr < frameCount; ++fr)
        for (int j = 0; j < kBodyJoints; ++j) {
            const float* a = &raw[size_t(fr) * 72 + size_t(j) * 3];
            frames[size_t(fr) * kBodyJoints + j] = axisAngleToMat(glm::vec3(a[0], a[1], a[2]));
            if (j == 0) {
                glm::vec3 fw = frames[size_t(fr) * kBodyJoints] * glm::vec3(0, 0, 1);
                heading += glm::vec2(fw.x, fw.z);
            }
        }
    float yaw = glm::degrees(std::atan2(heading.x, heading.y));
    glm::mat3 fix = rotY(-yaw);
    for (int fr = 0; fr < frameCount; ++fr) frames[size_t(fr) * kBodyJoints] = fix * frames[size_t(fr) * kBodyJoints];

    std::vector<glm::vec3> rootOffs;
    if (!rootBinPath.empty()) {
        std::ifstream rf(rootBinPath, std::ios::binary | std::ios::ate);
        if (rf && size_t(rf.tellg()) == size_t(frameCount) * 3 * sizeof(float)) {
            std::vector<float> rraw(size_t(frameCount) * 3);
            rf.seekg(0);
            rf.read(reinterpret_cast<char*>(rraw.data()), std::streamsize(rraw.size() * sizeof(float)));
            rootOffs.resize(size_t(frameCount));
            for (int fr = 0; fr < frameCount; ++fr)
                rootOffs[size_t(fr)] = fix * glm::vec3(rraw[size_t(fr) * 3], rraw[size_t(fr) * 3 + 1], rraw[size_t(fr) * 3 + 2]);   // travel turns with the body
        }
    }
    return addOrReplaceMocapClip(name, std::move(frames), std::move(rootOffs), fps) >= 0;
}

bool MotionPlayer::loadMocap(const std::string& path, const std::string& name, float fps, std::string& err) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) { err = "cannot open " + path; return false; }
    size_t bytes = size_t(f.tellg());
    if (bytes == 0 || bytes % (72 * sizeof(float)) != 0) { err = path + ": size is not a multiple of 72 floats"; return false; }
    std::vector<float> raw(bytes / sizeof(float));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(raw.data()), std::streamsize(bytes));
    MotionClip c;
    c.name = name;
    c.frameCount = int(raw.size() / 72);
    c.fps = fps;
    c.duration = float(c.frameCount) / fps;
    c.frames.resize(size_t(c.frameCount) * kBodyJoints);
    glm::vec2 heading(0.0f);
    for (int fr = 0; fr < c.frameCount; ++fr)
        for (int j = 0; j < kBodyJoints; ++j) {
            const float* a = &raw[size_t(fr) * 72 + size_t(j) * 3];
            c.frames[size_t(fr) * kBodyJoints + j] = axisAngleToMat(glm::vec3(a[0], a[1], a[2]));
            if (j == 0) {
                glm::vec3 fw = c.frames[size_t(fr) * kBodyJoints] * glm::vec3(0, 0, 1);
                heading += glm::vec2(fw.x, fw.z);
            }
        }
    float yaw = glm::degrees(std::atan2(heading.x, heading.y));
    glm::mat3 fix = rotY(-yaw);
    for (int fr = 0; fr < c.frameCount; ++fr) c.frames[size_t(fr) * kBodyJoints] = fix * c.frames[size_t(fr) * kBodyJoints];
    clips_.insert(clips_.begin() + std::min<size_t>(2, clips_.size()), std::move(c));
    return true;
}

void MotionPlayer::setClip(int c) {
    if (c == clip) return;
    prevClip_ = clip;
    prevT_ = t;
    blend_ = (prevClip_ >= 0 && blendSec > 0.0f) ? 0.0f : 1.0f;
    clip = c;
    t = 0.0;
}

bool MotionPlayer::update(double dt) {
    bool changed = false;
    if (blend_ < 1.0f) {
        blend_ = std::min(1.0f, blend_ + float(dt) / std::max(0.01f, blendSec));
        if (prevClip_ >= 0) prevT_ += dt * speed;
        changed = true;
    }
    if (!active() || !playing) return changed;
    t += dt * double(speed);
    const double d = duration();
    if (d > 0.0) {
        if (loop) t = std::fmod(t, d);
        else if (t > d) { t = d; playing = false; }
    }
    return true;
}

bool MotionPlayer::sampleClipAt(int ci, double time, glm::mat3 R[kBodyJoints], glm::vec3& rootOffset, float intensityScale,
                                int rangeStartFrame, int rangeEndFrame) const {
    rootOffset = glm::vec3(0.0f);
    if (ci < 0 || ci >= int(clips_.size())) {
        for (int j = 0; j < kBodyJoints; ++j) R[j] = glm::mat3(1.0f);
        return false;
    }
    const MotionClip& c = clips_[size_t(ci)];
    if (c.procId >= 0) {
        BodyPoseEuler p = proceduralPose(c.procId, time, intensityScale, rootOffset);
        for (int j = 0; j < kBodyJoints; ++j) R[j] = eulerDegToMat(p.e[j]);
        return true;
    }
    if (c.frameCount <= 0) {
        for (int j = 0; j < kBodyJoints; ++j) R[j] = glm::mat3(1.0f);
        return false;
    }
    int sF = (rangeStartFrame >= 0) ? std::clamp(rangeStartFrame, 0, c.frameCount - 1) : 0;
    int eF = (rangeEndFrame >= sF) ? std::clamp(rangeEndFrame, sF, c.frameCount - 1) : (c.frameCount - 1);
    int span = std::max(1, eF - sF + 1);
    double fpos = (span == 1) ? 0.0 : std::fmod(std::max(0.0, time) * double(c.fps), double(span));
    int lo = int(std::floor(fpos));
    int f0 = sF + (lo % span);
    int f1 = sF + ((lo + 1) % span);
    float w = float(fpos - lo);
    for (int j = 0; j < kBodyJoints; ++j) {
        const glm::mat3& a = c.frames[size_t(f0) * kBodyJoints + size_t(j)];
        const glm::mat3& b = c.frames[size_t(f1) * kBodyJoints + size_t(j)];
        glm::mat3 m = slerpMat(a, b, w);
        R[j] = (j == 0 || std::abs(intensityScale - 1.0f) < 1e-4f)
                 ? m
                 : slerpMat(glm::mat3(1.0f), m, std::clamp(intensityScale, 0.0f, 1.8f));
    }
    if (c.rootOffs.size() >= size_t(c.frameCount)) {
        rootOffset = glm::mix(c.rootOffs[size_t(f0)], c.rootOffs[size_t(f1)], w) * std::clamp(intensityScale, 0.0f, 1.8f);
    }
    return true;
}

bool MotionPlayer::sampleClipByName(const std::string& name, double timeSec, glm::mat3 R[kBodyJoints], glm::vec3& rootOffset,
                                    float intensityScale, int rangeStartFrame, int rangeEndFrame) const {
    int ci = findClipIndex(name);
    if (ci < 0) return false;
    return sampleClipAt(ci, timeSec, R, rootOffset, intensityScale, rangeStartFrame, rangeEndFrame);
}

float MotionPlayer::clipDurationByName(const std::string& name, int rangeStartFrame, int rangeEndFrame) const {
    int ci = findClipIndex(name);
    if (ci < 0) return 2.0f;
    const MotionClip& c = clips_[size_t(ci)];
    if (c.procId >= 0) return std::max(0.2f, c.duration);
    int sF = (rangeStartFrame >= 0) ? std::clamp(rangeStartFrame, 0, std::max(0, c.frameCount - 1)) : 0;
    int eF = (rangeEndFrame >= sF) ? std::clamp(rangeEndFrame, sF, std::max(0, c.frameCount - 1)) : std::max(0, c.frameCount - 1);
    int span = std::max(1, eF - sF + 1);
    return std::max(0.15f, float(span) / std::max(1.0f, c.fps));
}

void MotionPlayer::sampleClip(int ci, double time, glm::mat3 R[kBodyJoints], glm::vec3& rootOffset) const {
    sampleClipAt(ci, time, R, rootOffset, intensity);
}

void MotionPlayer::sample(glm::mat3 R[kBodyJoints], glm::vec3& rootOffset) const {
    sampleClip(clip, t, R, rootOffset);
    if (blend_ < 1.0f) {
        glm::mat3 P[kBodyJoints];
        glm::vec3 po;
        sampleClip(prevClip_, prevT_, P, po);
        float s = blend_ * blend_ * (3.0f - 2.0f * blend_);
        for (int j = 0; j < kBodyJoints; ++j) R[j] = slerpMat(P[j], R[j], s);
        rootOffset = glm::mix(po, rootOffset, s);
    }
}

// ---------------------------------------------------------------------------------------------------------------------------
// Generalized Blender/Unreal-style State Machine & Motion Graph Player
// ---------------------------------------------------------------------------------------------------------------------------
MotionGraphPlayer::MotionGraphPlayer() {
    for (int j = 0; j < kBodyJoints; ++j) blendFromR_[j] = glm::mat3(1.0f);
}

int MotionGraphPlayer::nodeIndexById(int id) const {
    for (size_t i = 0; i < nodes_.size(); ++i)
        if (nodes_[i].id == id) return int(i);
    return -1;
}

int MotionGraphPlayer::edgeIndexById(int id) const {
    for (size_t i = 0; i < edges_.size(); ++i)
        if (edges_[i].id == id) return int(i);
    return -1;
}

int MotionGraphPlayer::findNodeByName(const std::string& name) const {
    const std::string want = lcStr(name);
    for (const auto& n : nodes_)
        if (lcStr(n.name) == want) return n.id;
    for (const auto& n : nodes_)
        if (lcStr(n.name).find(want) != std::string::npos) return n.id;
    return -1;
}

int MotionGraphPlayer::addNode(MotionGraphNode n) {
    if (n.id <= 0 || nodeIndexById(n.id) >= 0) n.id = nextNodeId_++;
    else nextNodeId_ = std::max(nextNodeId_, n.id + 1);
    if (n.name.empty()) n.name = "State_" + std::to_string(n.id);
    if (n.canvasX == 120.0f && n.canvasY == 120.0f && !nodes_.empty()) {
        n.canvasX = 120.0f + float(nodes_.size() % 4) * 200.0f;
        n.canvasY = 80.0f + float(nodes_.size() / 4) * 120.0f;
    }
    nodes_.push_back(std::move(n));
    if (nodes_.size() == 1) curNode_ = nodes_.front().id;
    revision_++;
    return nodes_.back().id;
}

bool MotionGraphPlayer::updateNode(int id, const MotionGraphNode& n) {
    int idx = nodeIndexById(id);
    if (idx < 0) return false;
    int keepId = nodes_[size_t(idx)].id;
    nodes_[size_t(idx)] = n;
    nodes_[size_t(idx)].id = keepId;
    revision_++;
    return true;
}

bool MotionGraphPlayer::removeNode(int id) {
    if (nodes_.size() <= 1) return false;
    int idx = nodeIndexById(id);
    if (idx < 0) return false;
    nodes_.erase(nodes_.begin() + idx);
    edges_.erase(std::remove_if(edges_.begin(), edges_.end(), [id](const MotionGraphEdge& e) {
                     return e.fromNode == id || e.toNode == id;
                 }),
                 edges_.end());
    pathQueue_.clear();
    if (curNode_ == id) {
        curNode_ = nodes_.front().id;
        stateTime_ = 0.0;
        dwellTime_ = 0.0;
    }
    if (targetNode_ == id) targetNode_ = -1;
    revision_++;
    return true;
}

int MotionGraphPlayer::addEdge(MotionGraphEdge e) {
    if (nodeIndexById(e.fromNode) < 0 || nodeIndexById(e.toNode) < 0 || e.fromNode == e.toNode) return -1;
    if (e.id <= 0 || edgeIndexById(e.id) >= 0) e.id = nextEdgeId_++;
    else nextEdgeId_ = std::max(nextEdgeId_, e.id + 1);
    e.blendSec = std::clamp(e.blendSec, 0.05f, 3.0f);
    edges_.push_back(std::move(e));
    revision_++;
    return edges_.back().id;
}

bool MotionGraphPlayer::updateEdge(int id, const MotionGraphEdge& e) {
    int idx = edgeIndexById(id);
    if (idx < 0) return false;
    int keepId = edges_[size_t(idx)].id;
    edges_[size_t(idx)] = e;
    edges_[size_t(idx)].id = keepId;
    revision_++;
    return true;
}

bool MotionGraphPlayer::removeEdge(int id) {
    int idx = edgeIndexById(id);
    if (idx < 0) return false;
    edges_.erase(edges_.begin() + idx);
    pathQueue_.clear();
    revision_++;
    return true;
}

void MotionGraphPlayer::setParam(const std::string& name, float value, float minVal, float maxVal) {
    for (auto& p : params_) {
        if (lcStr(p.name) == lcStr(name)) {
            p.value = std::clamp(value, p.minVal, p.maxVal);
            return;
        }
    }
    MotionParam mp;
    mp.name = name;
    mp.minVal = std::min(minVal, value);
    mp.maxVal = std::max(maxVal, value);
    mp.value = value;
    mp.isTrigger = false;
    params_.push_back(std::move(mp));
}

void MotionGraphPlayer::fireTrigger(const std::string& name) {
    for (auto& p : params_) {
        if (lcStr(p.name) == lcStr(name)) {
            p.isTrigger = true;
            p.fired = true;
            return;
        }
    }
    MotionParam mp;
    mp.name = name;
    mp.isTrigger = true;
    mp.fired = true;
    params_.push_back(std::move(mp));
}

float MotionGraphPlayer::getParam(const std::string& name, float def) const {
    const std::string want = lcStr(name);
    for (const auto& p : params_)
        if (lcStr(p.name) == want) return p.value;
    return def;
}

bool MotionGraphPlayer::evalCondition(const MotionGraphEdge& e) const {
    if (e.condOp == CondOp::None) return false;
    const std::string want = lcStr(e.condParam);
    for (const auto& p : params_) {
        if (lcStr(p.name) != want) continue;
        switch (e.condOp) {
            case CondOp::Trigger: return p.fired;
            case CondOp::GT: return p.value > e.condValue;
            case CondOp::LT: return p.value < e.condValue;
            case CondOp::GE: return p.value >= e.condValue;
            case CondOp::LE: return p.value <= e.condValue;
            case CondOp::EQ: return std::abs(p.value - e.condValue) <= 0.05f;
            default: return false;
        }
    }
    return false;
}

float MotionGraphPlayer::nodeDurationSec(int nodeIdx) const {
    if (nodeIdx < 0 || nodeIdx >= int(nodes_.size())) return 2.0f;
    const MotionGraphNode& nd = nodes_[size_t(nodeIdx)];
    if (nd.kind == StateNodeKind::Pose) return 2.0f;
    if (nd.kind == StateNodeKind::BlendSpace2D && !nd.blendChildren.empty() && library_) {
        return library_->clipDurationByName(nd.blendChildren.front().clipName);
    }
    if (!nd.clipName.empty() && library_) {
        return library_->clipDurationByName(nd.clipName, nd.startFrame, nd.endFrame > nd.startFrame ? nd.endFrame : -1);
    }
    if (!frames_.empty() && nd.endFrame >= nd.startFrame) {
        return std::max(0.25f, float(nd.endFrame - nd.startFrame + 1) / std::max(1.0f, fps_));
    }
    return 2.0f;
}

float MotionGraphPlayer::currentNormalizedTime() const {
    int idx = nodeIndexById(curNode_);
    if (idx < 0) return 0.0f;
    float dur = std::max(0.05f, nodeDurationSec(idx));
    return std::clamp(float(std::fmod(std::max(0.0, stateTime_), double(dur))) / dur, 0.0f, 1.0f);
}

void MotionGraphPlayer::sampleNodeAtTime(int nodeIdx, double timeSec, glm::mat3 R[kBodyJoints], glm::vec3& rootOffset) const {
    rootOffset = glm::vec3(0.0f);
    for (int j = 0; j < kBodyJoints; ++j) R[j] = glm::mat3(1.0f);
    if (nodeIdx < 0 || nodeIdx >= int(nodes_.size())) return;
    const MotionGraphNode& nd = nodes_[size_t(nodeIdx)];
    const float sc = std::clamp(intensity * nd.intensity, 0.0f, 1.8f);

    if (nd.kind == StateNodeKind::Pose) {
        BodyPoseEuler pe = posePreset(nd.poseIndex);
        for (int j = 0; j < kBodyJoints; ++j) {
            glm::mat3 m = eulerDegToMat(pe.e[j]);
            R[j] = (j == 0 || std::abs(sc - 1.0f) < 1e-4f) ? m : slerpMat(glm::mat3(1.0f), m, sc);
        }
        rootOffset = pe.rootOffset;
    } else if (nd.kind == StateNodeKind::BlendSpace2D && !nd.blendChildren.empty() && library_) {
        float px = getParam(nd.paramX, 0.0f);
        float py = getParam(nd.paramY, 0.0f);
        float wSum = 0.0f;
        std::vector<float> weights(nd.blendChildren.size(), 0.0f);
        for (size_t i = 0; i < nd.blendChildren.size(); ++i) {
            float d2 = (px - nd.blendChildren[i].x) * (px - nd.blendChildren[i].x) +
                       (py - nd.blendChildren[i].y) * (py - nd.blendChildren[i].y);
            float wi = 1.0f / (d2 + 0.025f);
            weights[i] = wi;
            wSum += wi;
        }
        glm::quat accQ[kBodyJoints];
        for (int j = 0; j < kBodyJoints; ++j) accQ[j] = glm::quat(0, 0, 0, 0);
        glm::vec3 accRoot(0.0f);
        for (size_t i = 0; i < nd.blendChildren.size(); ++i) {
            float wi = weights[i] / std::max(1e-6f, wSum);
            if (wi < 0.01f) continue;
            glm::mat3 cR[kBodyJoints];
            glm::vec3 cRoot(0.0f);
            library_->sampleClipByName(nd.blendChildren[i].clipName, timeSec * nd.blendChildren[i].speed, cR, cRoot, sc);
            for (int j = 0; j < kBodyJoints; ++j) {
                glm::quat q = glm::quat_cast(cR[j]);
                if (i > 0 && glm::dot(accQ[j], q) < 0.0f) q = -q;
                accQ[j] += q * wi;
            }
            accRoot += cRoot * wi;
        }
        for (int j = 0; j < kBodyJoints; ++j) {
            float len = glm::length(accQ[j]);
            R[j] = (len > 1e-6f) ? glm::mat3_cast(accQ[j] / len) : glm::mat3(1.0f);
        }
        rootOffset = accRoot;
    } else {
        bool sampled = false;
        int sf = nd.startFrame;
        int ef = (nd.endFrame > nd.startFrame) ? nd.endFrame : -1;
        if (library_ && !nd.clipName.empty()) {
            sampled = library_->sampleClipByName(nd.clipName, timeSec, R, rootOffset, sc, sf, ef);
        } else if (library_ && !primaryClipName_.empty() && ef >= sf) {
            sampled = library_->sampleClipByName(primaryClipName_, timeSec, R, rootOffset, sc, sf, ef);
        }
        if (!sampled && !frames_.empty()) {
            int f0 = std::clamp(nd.startFrame, 0, frameCount_ - 1);
            int f1 = std::clamp(nd.endFrame >= f0 ? nd.endFrame : frameCount_ - 1, f0, frameCount_ - 1);
            int span = std::max(1, f1 - f0 + 1);
            double fp = std::fmod(std::max(0.0, timeSec) * double(fps_), double(span));
            int a = f0 + (int(std::floor(fp)) % span);
            int b = f0 + ((int(std::floor(fp)) + 1) % span);
            float u = float(fp - std::floor(fp));
            for (int j = 0; j < kBodyJoints; ++j) {
                glm::mat3 m = slerpMat(frames_[size_t(a) * kBodyJoints + j], frames_[size_t(b) * kBodyJoints + j], u);
                R[j] = (j == 0 || std::abs(sc - 1.0f) < 1e-4f) ? m : slerpMat(glm::mat3(1.0f), m, sc);
            }
            if (rootOffs_.size() >= size_t(frameCount_))
                rootOffset = glm::mix(rootOffs_[size_t(a)], rootOffs_[size_t(b)], u) * sc;
        }
    }

    if (nd.mirror) mirrorRotations(R);
    if (nd.boneMask != BoneMask::FullBody) {
        for (int j = 0; j < kBodyJoints; ++j) {
            float mw = boneMaskWeight(nd.boneMask, j);
            if (mw < 0.999f) R[j] = slerpMat(glm::mat3(1.0f), R[j], mw);
        }
    }
}

double MotionGraphPlayer::findBestEntryTime(int dstNodeIdx, const glm::mat3 curR[kBodyJoints], float& outCost) const {
    float dur = nodeDurationSec(dstNodeIdx);
    const int kCand = 12;
    double bestT = 0.0;
    float bestD = 1e9f;
    glm::mat3 tmpR[kBodyJoints];
    glm::vec3 tmpRoot;
    for (int i = 0; i < kCand; ++i) {
        double ct = (double(i) / double(kCand)) * double(dur);
        sampleNodeAtTime(dstNodeIdx, ct, tmpR, tmpRoot);
        float d = poseDist(curR, tmpR);
        if (d < bestD) { bestD = d; bestT = ct; }
    }
    outCost = bestD;
    return bestT;
}

int MotionGraphPlayer::autoConnectByPoseMatch(float maxCost) {
    int added = 0;
    const int N = int(nodes_.size());
    for (int i = 0; i < N; ++i) {
        float durA = nodeDurationSec(i);
        glm::mat3 rEnd[kBodyJoints];
        glm::vec3 rootTmp;
        sampleNodeAtTime(i, std::max(0.0, double(durA) - 0.1), rEnd, rootTmp);
        for (int j = 0; j < N; ++j) {
            if (i == j) continue;
            bool exists = false;
            for (const auto& e : edges_)
                if (e.fromNode == nodes_[size_t(i)].id && e.toNode == nodes_[size_t(j)].id) { exists = true; break; }
            if (exists) continue;
            float cost = 1e9f;
            findBestEntryTime(j, rEnd, cost);
            if (cost <= maxCost) {
                MotionGraphEdge ed;
                ed.fromNode = nodes_[size_t(i)].id;
                ed.toNode = nodes_[size_t(j)].id;
                ed.cost = std::round(cost * 100.0f) / 100.0f;
                ed.blendSec = std::clamp(0.22f + 0.08f * cost, 0.18f, 0.55f);
                ed.curve = BlendCurve::Smoothstep;
                ed.autoMatchEntry = true;
                ed.kind = "motion_match";
                addEdge(ed);
                ++added;
            }
        }
    }
    return added;
}

void MotionGraphPlayer::loadPreset(const std::string& presetName) {
    presetName_ = presetName;
    nodes_.clear();
    edges_.clear();
    params_.clear();
    pathQueue_.clear();
    nextNodeId_ = 1;
    nextEdgeId_ = 1;
    targetNode_ = -1;
    stateTime_ = 0.0;
    dwellTime_ = 0.0;
    inBlend_ = false;
    upperLayer_.enabled = false;
    upperLayer_.time = 0.0;
    adjustments_.reset();

    // Standard blackboard parameters
    setParam("speed", 0.35f, 0.0f, 1.5f);
    setParam("energy", 0.50f, 0.0f, 1.0f);
    setParam("turn", 0.0f, -1.0f, 1.0f);
    {
        MotionParam t1{"do_wave", 0.0f, 0.0f, 1.0f, true, false};
        MotionParam t2{"do_dance", 0.0f, 0.0f, 1.0f, true, false};
        MotionParam t3{"do_jump", 0.0f, 0.0f, 1.0f, true, false};
        params_.push_back(t1);
        params_.push_back(t2);
        params_.push_back(t3);
    }

    auto mkClip = [&](const std::string& nm, const std::string& clip, float cx, float cy, float spd = 1.0f, bool lp = true) {
        MotionGraphNode nd;
        nd.name = nm;
        nd.kind = StateNodeKind::Clip;
        nd.clipName = clip;
        nd.speed = spd;
        nd.loop = lp;
        nd.canvasX = cx;
        nd.canvasY = cy;
        nd.mapX = std::clamp(cx / 900.0f, 0.08f, 0.92f);
        nd.mapY = std::clamp(cy / 420.0f, 0.10f, 0.90f);
        return addNode(nd);
    };
    auto mkEdge = [&](int a, int b, float bSec, BlendCurve cv, bool ex, float exT, const std::string& p, CondOp op, float val) {
        MotionGraphEdge e;
        e.fromNode = a; e.toNode = b;
        e.blendSec = bSec; e.curve = cv;
        e.hasExitTime = ex; e.exitTime = exT;
        e.condParam = p; e.condOp = op; e.condValue = val;
        e.cost = 0.35f + bSec;
        return addEdge(e);
    };

    const std::string lp = lcStr(presetName);
    if (lp.find("blank") != std::string::npos) {
        name_ = "Custom State Machine";
        curNode_ = mkClip("Idle", "Idle (breathing)", 160.0f, 140.0f);
        autoExplore = false;
        return;
    }
    if (lp.find("zd") != std::string::npos || lp.find("performance") != std::string::npos) {
        name_ = "ZD-ECN Performance Machine";
        int nIdle = mkClip("Idle", "Idle (breathing)", 28.0f, 64.0f);
        int nWalk = mkClip("Walk In", "Walk (procedural)", 215.0f, 18.0f);
        int nMand = mkClip("Mandiya Dance", "Mandiya Dance", 410.0f, 18.0f);
        int nTurn = mkClip("Dance Turn", "Dance Turn", 605.0f, 64.0f);
        int nPop  = mkClip("Pop Hits", "Pop Hits", 410.0f, 114.0f);
        int nFrz  = mkClip("Dance Freeze", "Dance Freeze", 215.0f, 114.0f);
        mkEdge(nIdle, nWalk, 0.30f, BlendCurve::Smoothstep, false, 0.9f, "speed", CondOp::GT, 0.2f);
        mkEdge(nWalk, nMand, 0.35f, BlendCurve::EaseInOut, true, 0.92f, "", CondOp::None, 0.0f);
        mkEdge(nMand, nTurn, 0.32f, BlendCurve::Smoothstep, true, 0.94f, "", CondOp::None, 0.0f);
        mkEdge(nTurn, nPop,  0.30f, BlendCurve::Inertial, true, 0.92f, "", CondOp::None, 0.0f);
        mkEdge(nPop,  nFrz,  0.28f, BlendCurve::EaseInOut, true, 0.92f, "", CondOp::None, 0.0f);
        mkEdge(nFrz,  nIdle, 0.45f, BlendCurve::Smoothstep, true, 0.90f, "", CondOp::None, 0.0f);
        mkEdge(nIdle, nMand, 0.35f, BlendCurve::Smoothstep, false, 0.9f, "do_dance", CondOp::Trigger, 1.0f);
        mkEdge(nPop,  nMand, 0.30f, BlendCurve::Smoothstep, false, 0.9f, "do_dance", CondOp::Trigger, 1.0f);
        curNode_ = nMand;
        autoExplore = true;
        return;
    }

    // Default: "Locomotion & Dance" rich Blender/Unreal state machine combining BlendSpace2D, MediaPipe Dance, and ZD-ECN moves
    name_ = "Generalized Locomotion & Dance Graph";
    int nIdle = mkClip("Idle", "Idle (breathing)", 28.0f, 64.0f);
    MotionGraphNode bs;
    bs.name = "Locomotion 2D";
    bs.kind = StateNodeKind::BlendSpace2D;
    bs.paramX = "speed";
    bs.paramY = "energy";
    bs.canvasX = 215.0f;
    bs.canvasY = 18.0f;
    bs.blendChildren = {
        {"Idle (breathing)", 0.0f, 0.15f, 1.0f},
        {"Walk (procedural)", 0.48f, 0.30f, 1.0f},
        {"Run", 1.15f, 0.55f, 1.0f},
        {"Dance groove", 0.45f, 0.92f, 1.0f},
    };
    int nLoco = addNode(bs);
    int nMp = mkClip("MediaPipe Dance",
                     (library_ && library_->findClipIndex("Dance (MediaPipe)") >= 0) ? "Dance (MediaPipe)" : "Dance groove",
                     410.0f, 18.0f);
    int nMand = mkClip("Mandiya Dance", "Mandiya Dance", 410.0f, 114.0f);
    int nWave = mkClip("Wave Greet", "Wave", 215.0f, 114.0f, 1.0f, false);
    int nTurn = mkClip("Spin / Turn", "Dance Turn", 605.0f, 64.0f);

    mkEdge(nIdle, nLoco, 0.28f, BlendCurve::Smoothstep, false, 0.9f, "speed", CondOp::GT, 0.12f);
    mkEdge(nLoco, nIdle, 0.35f, BlendCurve::Smoothstep, false, 0.9f, "speed", CondOp::LT, 0.08f);
    mkEdge(nLoco, nMp,   0.32f, BlendCurve::EaseInOut, false, 0.9f, "energy", CondOp::GT, 0.78f);
    mkEdge(nMp,   nMand, 0.35f, BlendCurve::Smoothstep, false, 0.9f, "", CondOp::None, 0.0f);
    mkEdge(nMand, nTurn, 0.30f, BlendCurve::Inertial,   false, 0.9f, "", CondOp::None, 0.0f);
    mkEdge(nTurn, nMp,   0.32f, BlendCurve::Smoothstep, true,  0.92f, "", CondOp::None, 0.0f);
    mkEdge(nMp,   nLoco, 0.35f, BlendCurve::Smoothstep, false, 0.9f, "energy", CondOp::LT, 0.35f);
    mkEdge(nIdle, nWave, 0.25f, BlendCurve::Inertial,   false, 0.9f, "do_wave", CondOp::Trigger, 1.0f);
    mkEdge(nWave, nIdle, 0.30f, BlendCurve::Smoothstep, true,  0.90f, "", CondOp::None, 0.0f);
    mkEdge(nIdle, nMp,   0.35f, BlendCurve::Smoothstep, false, 0.9f, "do_dance", CondOp::Trigger, 1.0f);
    curNode_ = nMp;
    autoExplore = true;
}

bool MotionGraphPlayer::loadGraph(const std::string& graphJsonPath, std::string& err) {
    namespace fs = std::filesystem;
    std::ifstream gf(graphJsonPath);
    if (!gf) { err = "cannot open motion graph: " + graphJsonPath; return false; }
    nlohmann::json j;
    try { j = nlohmann::json::parse(gf); } catch (const std::exception& e) { err = e.what(); return false; }

    nodes_.clear();
    edges_.clear();
    params_.clear();
    nextNodeId_ = 1;
    nextEdgeId_ = 1;

    // Case 1: New generalized .fbmg.json state machine format
    if (j.value("schema", std::string()) == "facebuilder-motion-graph-2") {
        presetName_ = j.value("preset", std::string("Custom"));
        name_ = j.value("name", fs::path(graphJsonPath).stem().string());
        fps_ = std::max(1.0f, j.value("fps", 30.0f));
        autoExplore = j.value("auto_explore", autoExplore);
        speed = j.value("speed", 1.0f);
        intensity = j.value("intensity", 1.0f);
        if (j.contains("params") && j["params"].is_array()) {
            for (const auto& pj : j["params"]) {
                MotionParam mp;
                mp.name = pj.value("name", "param");
                mp.value = pj.value("value", 0.0f);
                mp.minVal = pj.value("min", 0.0f);
                mp.maxVal = pj.value("max", 1.0f);
                mp.isTrigger = pj.value("trigger", false);
                params_.push_back(std::move(mp));
            }
        }
        if (j.contains("upper_layer")) {
            const auto& ul = j["upper_layer"];
            upperLayer_.enabled = ul.value("enabled", false);
            upperLayer_.clipName = ul.value("clip", std::string("Wave"));
            upperLayer_.mask = BoneMask(std::clamp(ul.value("mask", 1), 0, 5));
            upperLayer_.weight = ul.value("weight", 0.85f);
            upperLayer_.speed = ul.value("speed", 1.0f);
        }
        if (j.contains("nodes") && j["nodes"].is_array()) {
            for (const auto& nj : j["nodes"]) {
                MotionGraphNode nd;
                nd.id = nj.value("id", nextNodeId_);
                nd.name = nj.value("name", "State");
                std::string ks = nj.value("kind", std::string("clip"));
                nd.kind = (ks == "pose") ? StateNodeKind::Pose : ((ks == "blend2d") ? StateNodeKind::BlendSpace2D : StateNodeKind::Clip);
                nd.clipName = nj.value("clip", std::string());
                nd.poseIndex = nj.value("pose_index", 2);
                nd.startFrame = nj.value("start_frame", 0);
                nd.endFrame = nj.value("end_frame", 0);
                nd.speed = nj.value("speed", 1.0f);
                nd.intensity = nj.value("intensity", 1.0f);
                nd.loop = nj.value("loop", true);
                nd.mirror = nj.value("mirror", false);
                nd.boneMask = BoneMask(std::clamp(nj.value("bone_mask", 0), 0, 5));
                nd.canvasX = nj.value("canvas_x", 120.0f);
                nd.canvasY = nj.value("canvas_y", 120.0f);
                nd.paramX = nj.value("param_x", std::string("speed"));
                nd.paramY = nj.value("param_y", std::string("energy"));
                if (nj.contains("blend_children") && nj["blend_children"].is_array()) {
                    for (const auto& cj : nj["blend_children"]) {
                        nd.blendChildren.push_back({cj.value("clip", std::string()), cj.value("x", 0.0f), cj.value("y", 0.0f), cj.value("speed", 1.0f)});
                    }
                }
                addNode(std::move(nd));
            }
        }
        if (j.contains("edges") && j["edges"].is_array()) {
            for (const auto& ej : j["edges"]) {
                MotionGraphEdge ed;
                ed.id = ej.value("id", nextEdgeId_);
                ed.fromNode = ej.value("from_node", 0);
                ed.toNode = ej.value("to_node", 0);
                ed.blendSec = ej.value("blend_sec", 0.30f);
                ed.curve = BlendCurve(std::clamp(ej.value("curve", 0), 0, 3));
                ed.hasExitTime = ej.value("has_exit_time", false);
                ed.exitTime = ej.value("exit_time", 0.90f);
                ed.autoMatchEntry = ej.value("auto_match", true);
                ed.condParam = ej.value("cond_param", std::string());
                ed.condOp = CondOp(std::clamp(ej.value("cond_op", 0), 0, 6));
                ed.condValue = ej.value("cond_value", 0.5f);
                ed.priority = ej.value("priority", 0);
                ed.cost = ej.value("cost", 1.0f);
                addEdge(std::move(ed));
            }
        }
        curNode_ = nodes_.empty() ? 0 : j.value("current_node", nodes_.front().id);
        if (nodeIndexById(curNode_) < 0 && !nodes_.empty()) curNode_ = nodes_.front().id;
        stateTime_ = 0.0; dwellTime_ = 0.0; targetNode_ = -1; pathQueue_.clear(); inBlend_ = false;
        revision_++;
        return loaded();
    }

    // Case 2: MediaPipe cluster graph JSON (e.g. motion_dance_mp_graph.json or newly extracted video)
    presetName_ = "MediaPipe Dance Clusters";
    name_ = j.value("name", fs::path(graphJsonPath).stem().string());
    fps_ = std::max(1.0f, j.value("fps", 30.0f));
    const fs::path baseDir = fs::path(graphJsonPath).parent_path();
    const fs::path binPath = baseDir / j.value("mocap_bin", std::string());
    std::ifstream bf(binPath, std::ios::binary | std::ios::ate);
    if (!bf) { err = "cannot open mocap bin: " + binPath.string(); return false; }
    const size_t bytes = size_t(bf.tellg());
    if (bytes == 0 || bytes % (72 * sizeof(float)) != 0) { err = "bad mocap bin size"; return false; }
    std::vector<float> raw(bytes / sizeof(float));
    bf.seekg(0);
    bf.read(reinterpret_cast<char*>(raw.data()), std::streamsize(bytes));

    frameCount_ = int(raw.size() / 72);
    frames_.resize(size_t(frameCount_) * kBodyJoints);
    glm::vec2 heading(0.0f);
    for (int fr = 0; fr < frameCount_; ++fr) {
        for (int k = 0; k < kBodyJoints; ++k) {
            const float* a = &raw[size_t(fr) * 72 + size_t(k) * 3];
            frames_[size_t(fr) * kBodyJoints + k] = axisAngleToMat(glm::vec3(a[0], a[1], a[2]));
            if (k == 0) {
                glm::vec3 fw = frames_[size_t(fr) * kBodyJoints] * glm::vec3(0, 0, 1);
                heading += glm::vec2(fw.x, fw.z);
            }
        }
    }
    const float yaw = glm::degrees(std::atan2(heading.x, heading.y));
    const glm::mat3 fix = rotY(-yaw);
    for (int fr = 0; fr < frameCount_; ++fr) frames_[size_t(fr) * kBodyJoints] = fix * frames_[size_t(fr) * kBodyJoints];

    rootOffs_.assign(size_t(frameCount_), glm::vec3(0.0f));
    if (j.contains("root_bin")) {
        const fs::path rp = baseDir / j.value("root_bin", std::string());
        std::ifstream rf(rp, std::ios::binary | std::ios::ate);
        if (rf && size_t(rf.tellg()) == size_t(frameCount_) * 3 * sizeof(float)) {
            std::vector<float> rraw(size_t(frameCount_) * 3);
            rf.seekg(0);
            rf.read(reinterpret_cast<char*>(rraw.data()), std::streamsize(rraw.size() * sizeof(float)));
            for (int fr = 0; fr < frameCount_; ++fr)
                rootOffs_[size_t(fr)] = glm::vec3(rraw[size_t(fr) * 3], rraw[size_t(fr) * 3 + 1], rraw[size_t(fr) * 3 + 2]);
        }
    }
    if (library_) {
        primaryClipName_ = name_;
        library_->addOrReplaceMocapClip(primaryClipName_, frames_, rootOffs_, fps_);
    }

    for (const auto& nj : j["nodes"]) {
        MotionGraphNode nd;
        nd.id = nj.value("id", nextNodeId_);
        nd.name = nj.value("name", "State");
        nd.kind = StateNodeKind::Clip;
        nd.clipName = primaryClipName_;
        nd.startFrame = std::clamp(nj.value("start_frame", 0), 0, frameCount_ - 1);
        nd.endFrame = std::clamp(nj.value("end_frame", 0), 0, frameCount_ - 1);
        nd.repFrame = std::clamp(nj.value("rep_frame", 0), 0, frameCount_ - 1);
        nd.count = nj.value("count", std::max(1, nd.endFrame - nd.startFrame + 1));
        nd.mapX = nj.value("map_x", 0.5f);
        nd.mapY = nj.value("map_y", 0.5f);
        nd.canvasX = 80.0f + nd.mapX * 720.0f;
        nd.canvasY = 60.0f + nd.mapY * 300.0f;
        if (nj.contains("frames") && nj["frames"].is_array()) {
            for (const auto& f : nj["frames"]) nd.frames.push_back(std::clamp(f.get<int>(), 0, frameCount_ - 1));
        }
        addNode(std::move(nd));
    }
    for (const auto& ej : j["edges"]) {
        MotionGraphEdge ed;
        ed.fromNode = ej.value("from_node", 0);
        ed.toNode = ej.value("to_node", 0);
        if (ed.fromNode == ed.toNode) continue;
        ed.fromFrame = std::clamp(ej.value("from_frame", 0), 0, frameCount_ - 1);
        ed.toFrame = std::clamp(ej.value("to_frame", 0), 0, frameCount_ - 1);
        ed.cost = ej.value("cost", 1.0f);
        ed.blendFrames = std::max(2, ej.value("blend_frames", 8));
        ed.blendSec = std::clamp(float(ed.blendFrames) / fps_, 0.12f, 0.8f);
        ed.kind = ej.value("kind", std::string("blend"));
        addEdge(std::move(ed));
    }
    frameNode_.assign(size_t(frameCount_), nodes_.empty() ? 0 : nodes_.front().id);
    if (j.contains("frame_node") && j["frame_node"].is_array() && !nodes_.empty()) {
        for (size_t i = 0; i < std::min(frameNode_.size(), j["frame_node"].size()); ++i)
            frameNode_[i] = std::clamp(j["frame_node"][i].get<int>(), 0, int(nodes_.size()) - 1);
    }
    setParam("speed", 0.5f, 0.0f, 1.5f);
    setParam("energy", 0.7f, 0.0f, 1.0f);
    curFrame_ = 0;
    curNode_ = nodes_.empty() ? 0 : nodes_.front().id;
    targetNode_ = -1;
    stateTime_ = 0.0;
    dwellTime_ = 0.0;
    pathQueue_.clear();
    inBlend_ = false;
    revision_++;
    return loaded();
}

bool MotionGraphPlayer::saveGraph(const std::string& graphJsonPath, std::string& err) const {
    nlohmann::json j;
    j["schema"] = "facebuilder-motion-graph-2";
    j["preset"] = presetName_;
    j["name"] = name_;
    j["fps"] = fps_;
    j["auto_explore"] = autoExplore;
    j["speed"] = speed;
    j["intensity"] = intensity;
    j["current_node"] = curNode_;

    nlohmann::json pj = nlohmann::json::array();
    for (const auto& p : params_)
        pj.push_back({{"name", p.name}, {"value", p.value}, {"min", p.minVal}, {"max", p.maxVal}, {"trigger", p.isTrigger}});
    j["params"] = pj;

    j["upper_layer"] = {{"enabled", upperLayer_.enabled}, {"clip", upperLayer_.clipName},
                        {"mask", int(upperLayer_.mask)}, {"weight", upperLayer_.weight}, {"speed", upperLayer_.speed}};

    nlohmann::json nj = nlohmann::json::array();
    for (const auto& n : nodes_) {
        nlohmann::json bc = nlohmann::json::array();
        for (const auto& c : n.blendChildren)
            bc.push_back({{"clip", c.clipName}, {"x", c.x}, {"y", c.y}, {"speed", c.speed}});
        nj.push_back({{"id", n.id}, {"name", n.name}, {"kind", stateNodeKindName(n.kind)}, {"clip", n.clipName},
                      {"pose_index", n.poseIndex}, {"start_frame", n.startFrame}, {"end_frame", n.endFrame},
                      {"speed", n.speed}, {"intensity", n.intensity}, {"loop", n.loop}, {"mirror", n.mirror},
                      {"bone_mask", int(n.boneMask)}, {"canvas_x", n.canvasX}, {"canvas_y", n.canvasY},
                      {"param_x", n.paramX}, {"param_y", n.paramY}, {"blend_children", bc}});
    }
    j["nodes"] = nj;

    nlohmann::json ej = nlohmann::json::array();
    for (const auto& e : edges_) {
        ej.push_back({{"id", e.id}, {"from_node", e.fromNode}, {"to_node", e.toNode}, {"blend_sec", e.blendSec},
                      {"curve", int(e.curve)}, {"has_exit_time", e.hasExitTime}, {"exit_time", e.exitTime},
                      {"auto_match", e.autoMatchEntry}, {"cond_param", e.condParam}, {"cond_op", int(e.condOp)},
                      {"cond_value", e.condValue}, {"priority", e.priority}, {"cost", e.cost}});
    }
    j["edges"] = ej;

    std::ofstream f(graphJsonPath);
    if (!f) { err = "cannot write " + graphJsonPath; return false; }
    f << j.dump(2);
    return true;
}

void MotionGraphPlayer::computePath(int dstId) {
    pathQueue_.clear();
    const int K = int(nodes_.size());
    const int srcIdx = nodeIndexById(curNode_);
    const int dstIdx = nodeIndexById(dstId);
    if (srcIdx < 0 || dstIdx < 0 || dstId == curNode_) { targetNode_ = -1; return; }
    std::vector<float> dist(size_t(K), 1e9f);
    std::vector<int> prev(size_t(K), -1);
    std::vector<bool> vis(size_t(K), false);
    dist[size_t(srcIdx)] = 0.0f;
    for (int it = 0; it < K; ++it) {
        int u = -1;
        for (int i = 0; i < K; ++i) if (!vis[size_t(i)] && (u < 0 || dist[size_t(i)] < dist[size_t(u)])) u = i;
        if (u < 0 || dist[size_t(u)] > 1e8f) break;
        vis[size_t(u)] = true;
        int uid = nodes_[size_t(u)].id;
        for (const auto& e : edges_) {
            if (e.fromNode != uid) continue;
            int vi = nodeIndexById(e.toNode);
            if (vi >= 0) {
                float nd = dist[size_t(u)] + std::max(0.05f, e.cost) + 0.05f;
                if (nd < dist[size_t(vi)]) { dist[size_t(vi)] = nd; prev[size_t(vi)] = u; }
            }
        }
    }
    if (prev[size_t(dstIdx)] < 0) return;
    std::vector<int> rev;
    for (int v = dstIdx; v != srcIdx && v >= 0; v = prev[size_t(v)]) rev.push_back(nodes_[size_t(v)].id);
    std::reverse(rev.begin(), rev.end());
    pathQueue_ = std::move(rev);
    targetNode_ = dstId;
}

void MotionGraphPlayer::requestNode(int dstId) {
    if (!loaded()) return;
    if (dstId == curNode_) { targetNode_ = -1; pathQueue_.clear(); return; }
    computePath(dstId);
    if (pathQueue_.empty()) {
        // Fallback: direct cross-fade if no directed path exists yet
        jumpToNode(dstId);
    }
}

void MotionGraphPlayer::jumpToNode(int dstId) {
    int dstIdx = nodeIndexById(dstId);
    if (!loaded() || dstIdx < 0) return;
    int curIdx = nodeIndexById(curNode_);
    if (curIdx >= 0) sampleNodeAtTime(curIdx, stateTime_, blendFromR_, blendFromRoot_);
    curNode_ = dstId;
    stateTime_ = 0.0;
    dwellTime_ = 0.0;
    targetNode_ = -1;
    pathQueue_.clear();
    inBlend_ = true;
    blendDurSec_ = std::max(0.08f, float(blendFrames) / std::max(1.0f, fps_));
    blendElapsedSec_ = 0.0f;
    blendCurve_ = BlendCurve::Smoothstep;
    revision_++;
}

void MotionGraphPlayer::startEdgeTransition(const MotionGraphEdge& e) {
    int curIdx = nodeIndexById(curNode_);
    int dstIdx = nodeIndexById(e.toNode);
    if (dstIdx < 0) return;
    if (curIdx >= 0) {
        sample(blendFromR_, blendFromRoot_);
    }
    curNode_ = e.toNode;
    float dummyCost = 0.0f;
    stateTime_ = e.autoMatchEntry ? findBestEntryTime(dstIdx, blendFromR_, dummyCost) : 0.0;
    dwellTime_ = 0.0;
    inBlend_ = true;
    blendDurSec_ = std::max(0.06f, e.blendSec > 0.0f ? e.blendSec : float(blendFrames) / std::max(1.0f, fps_));
    blendElapsedSec_ = 0.0f;
    blendCurve_ = e.curve;
    revision_++;
}

bool MotionGraphPlayer::update(double dt) {
    if (!loaded() || !playing) return false;
    const double effDt = std::max(0.0, dt) * double(std::clamp(speed * adjustments_.speedScale, 0.05f, 4.0f));
    if (effDt <= 0.0) return false;

    int curIdx = nodeIndexById(curNode_);
    if (curIdx < 0 && !nodes_.empty()) { curIdx = 0; curNode_ = nodes_[0].id; }
    if (curIdx < 0) return false;

    const float nodeSpd = std::max(0.05f, nodes_[size_t(curIdx)].speed);
    const double dtNode = effDt * double(nodeSpd);
    stateTime_ += dtNode;
    dwellTime_ += effDt;

    if (upperLayer_.enabled) upperLayer_.time += effDt * double(upperLayer_.speed);

    if (inBlend_) {
        blendElapsedSec_ += float(effDt);
        if (blendElapsedSec_ >= blendDurSec_) inBlend_ = false;
    }

    const float dur = std::max(0.05f, nodeDurationSec(curIdx));
    const float normT = float(stateTime_ / double(dur));
    if (nodes_[size_t(curIdx)].loop && stateTime_ >= double(dur)) {
        stateTime_ = std::fmod(stateTime_, double(dur));
    } else if (!nodes_[size_t(curIdx)].loop && stateTime_ > double(dur)) {
        stateTime_ = double(dur);
    }

    // 1. Evaluate triggers & blackboard parameter conditions (highest priority first)
    const MotionGraphEdge* bestCondEdge = nullptr;
    for (const auto& e : edges_) {
        if (e.fromNode != curNode_) continue;
        if (evalCondition(e)) {
            if (!bestCondEdge || e.priority > bestCondEdge->priority) bestCondEdge = &e;
        }
    }
    if (bestCondEdge) {
        // Consume fired trigger if triggered
        if (bestCondEdge->condOp == CondOp::Trigger) {
            for (auto& p : params_) if (lcStr(p.name) == lcStr(bestCondEdge->condParam)) p.fired = false;
        }
        startEdgeTransition(*bestCondEdge);
    } else if (!pathQueue_.empty()) {
        // 2. Follow explicit user/AI Dijkstra path
        int nextId = pathQueue_.front();
        const MotionGraphEdge* edgeToNext = nullptr;
        for (const auto& e : edges_) {
            if (e.fromNode == curNode_ && e.toNode == nextId) { edgeToNext = &e; break; }
        }
        if (edgeToNext && dwellTime_ >= 0.25) {
            startEdgeTransition(*edgeToNext);
            pathQueue_.erase(pathQueue_.begin());
            if (pathQueue_.empty()) targetNode_ = -1;
        }
    } else {
        // 3. Exit-time automatic transitions (always active when configured) or Auto-Explore
        const MotionGraphEdge* exitEdge = nullptr;
        for (const auto& e : edges_) {
            if (e.fromNode == curNode_ && e.hasExitTime && e.condOp == CondOp::None && normT >= e.exitTime) {
                exitEdge = &e;
                break;
            }
        }
        if (exitEdge) {
            startEdgeTransition(*exitEdge);
        } else if (autoExplore && dwellTime_ > 2.6) {
            std::vector<const MotionGraphEdge*> out;
            for (const auto& e : edges_)
                if (e.fromNode == curNode_ && e.condOp == CondOp::None) out.push_back(&e);
            if (!out.empty()) {
                size_t pick = size_t(std::lround(dwellTime_ * 17.0) + curNode_) % out.size();
                startEdgeTransition(*out[pick]);
            }
        }
    }

    // Keep legacy frameCount_ / curFrame_ consistent for telemetry & BodySystem pose-hash updates
    curFrame_ = int(std::lround(stateTime_ * double(fps_))) % std::max(1, frameCount_ > 0 ? frameCount_ : 120);
    revision_++;
    return true;
}

void MotionGraphPlayer::sample(glm::mat3 R[kBodyJoints], glm::vec3& rootOffset) const {
    if (!loaded()) {
        rootOffset = glm::vec3(0.0f);
        for (int j = 0; j < kBodyJoints; ++j) R[j] = glm::mat3(1.0f);
        return;
    }
    int curIdx = nodeIndexById(curNode_);
    if (curIdx < 0) curIdx = 0;
    sampleNodeAtTime(curIdx, stateTime_, R, rootOffset);

    if (inBlend_ && blendDurSec_ > 1e-4f) {
        float u = std::clamp(blendElapsedSec_ / blendDurSec_, 0.0f, 1.0f);
        float s = applyCurve(blendCurve_, u);
        for (int j = 0; j < kBodyJoints; ++j) R[j] = slerpMat(blendFromR_[j], R[j], s);
        rootOffset = glm::mix(blendFromRoot_, rootOffset, s);
    }

    if (upperLayer_.enabled && upperLayer_.weight > 1e-3f && library_) {
        glm::mat3 layR[kBodyJoints];
        glm::vec3 layRoot;
        if (library_->sampleClipByName(upperLayer_.clipName, upperLayer_.time, layR, layRoot, intensity)) {
            for (int j = 0; j < kBodyJoints; ++j) {
                float w = boneMaskWeight(upperLayer_.mask, j) * std::clamp(upperLayer_.weight, 0.0f, 1.0f);
                if (w > 1e-3f) R[j] = slerpMat(R[j], layR[j], w);
            }
        }
    }
}

}  // namespace fb
