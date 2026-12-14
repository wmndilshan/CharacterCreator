#pragma once

#include <vector>
#include <string>
#include <cmath>
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace clo3d {

// ============================================================================
// Nonlinear Fabric Tensile Constitutive Model
// ============================================================================
//
// Represents the strain-dependent line tension T(epsilon) of textiles
// (in N/m, force per unit specimen width) as a function of engineering strain:
//     epsilon = (L - L0) / L0  [-]
//
// Textiles exhibit pronounced non-linear tensile response:
// 1. Decrimping / Toe Region (epsilon in [0, epsilon_toe]):
//    Yarns straighten with very low resistance (low initial tangent modulus E0).
// 2. Yarn Extension / Linear Region (epsilon > epsilon_toe):
//    Straightened yarn filaments stretch elastically (high tangent modulus E1 >> E0).
// 3. Complete Compression Slack (epsilon <= 0):
//    Fabrics buckle out-of-plane rather than bearing membrane compression:
//    T(epsilon) = 0 for epsilon <= 0.
//
// In XPBD, the distance constraint potential is mapped using the secant stiffness:
//     K_sec(epsilon) = T(epsilon) / epsilon  [N/m]
//     alpha(epsilon) = L0^2 / (K_sec(epsilon) * A_trib)  [m / N or m^2 / J]
//
// As epsilon -> 0+, K_sec -> E0 (initial tangent modulus).
// At knot points, T(epsilon) and K_sec(epsilon) are continuous (C^0), preventing
// solver instability or energy pumping.

struct TensileKnot {
    float strain = 0.0f;       // Dimensionless engineering strain [-]
    float tension_N_m = 0.0f;  // Tensile force per unit width [N/m]

    TensileKnot() = default;
    TensileKnot(float eps, float t) : strain(eps), tension_N_m(t) {}
};

class FabricTensileCurve {
public:
    std::string name;
    std::vector<TensileKnot> knots;
    float fallbackLinearStiffness_N_m = 1000.0f;

    FabricTensileCurve() = default;

    explicit FabricTensileCurve(float constantStiffness_N_m)
        : fallbackLinearStiffness_N_m(constantStiffness_N_m) {}

    FabricTensileCurve(const std::string& curveName,
                       const std::vector<TensileKnot>& inputKnots,
                       float fallbackStiffness = 1000.0f)
        : name(curveName), knots(inputKnots), fallbackLinearStiffness_N_m(fallbackStiffness) {
        validateAndSanitize();
    }

    // Helper to create a decrimping J-curve with specified toe strain and stiffness ratio
    static FabricTensileCurve createDecrimpingCurve(const std::string& name,
                                                    float toeStrain,
                                                    float toeStiffness_N_m,
                                                    float linearStiffness_N_m,
                                                    float maxStrain = 0.20f) {
        FabricTensileCurve curve;
        curve.name = name;
        curve.fallbackLinearStiffness_N_m = linearStiffness_N_m;

        if (toeStrain <= 0.0f) toeStrain = 0.02f;
        if (toeStiffness_N_m <= 0.0f) toeStiffness_N_m = 100.0f;
        if (linearStiffness_N_m <= toeStiffness_N_m) linearStiffness_N_m = toeStiffness_N_m * 5.0f;
        if (maxStrain <= toeStrain) maxStrain = toeStrain * 5.0f;

        float T_toe = toeStiffness_N_m * toeStrain;
        float T_max = T_toe + linearStiffness_N_m * (maxStrain - toeStrain);

        curve.knots = {
            {0.0f, 0.0f},
            {toeStrain, T_toe},
            {maxStrain, T_max}
        };
        curve.validateAndSanitize();
        return curve;
    }

    bool empty() const {
        return knots.size() < 2;
    }

    size_t knotCount() const {
        return knots.size();
    }

    // Validates monotonicity, finiteness, and prepends (0,0) if omitted
    bool validateAndSanitize() {
        if (knots.empty()) return false;

        // Check for non-finite values and negative strains/tensions
        for (const auto& k : knots) {
            if (std::isnan(k.strain) || std::isinf(k.strain) ||
                std::isnan(k.tension_N_m) || std::isinf(k.tension_N_m) ||
                k.strain < 0.0f || k.tension_N_m < 0.0f) {
                knots.clear();
                return false;
            }
        }

        // Sort by strain
        std::sort(knots.begin(), knots.end(), [](const TensileKnot& a, const TensileKnot& b) {
            return a.strain < b.strain;
        });

        // Ensure (0,0) origin knot exists
        if (knots.front().strain > 1e-6f) {
            knots.insert(knots.begin(), {0.0f, 0.0f});
        } else {
            knots.front().strain = 0.0f;
            knots.front().tension_N_m = 0.0f;
        }

        // Remove duplicate or non-increasing strain knots
        std::vector<TensileKnot> clean;
        clean.reserve(knots.size());
        clean.push_back(knots.front());

        for (size_t i = 1; i < knots.size(); ++i) {
            if (knots[i].strain > clean.back().strain + 1e-6f) {
                // Enforce non-negative tension
                float t = std::max(knots[i].tension_N_m, clean.back().tension_N_m);
                clean.push_back({knots[i].strain, t});
            }
        }
        knots = std::move(clean);
        return knots.size() >= 2;
    }

    // Evaluates line tension T(epsilon) in N/m
    float evaluateTension(float strain) const {
        if (std::isnan(strain) || std::isinf(strain)) {
            return 0.0f;
        }

        // 1. Compression handling: complete slack
        if (strain <= 0.0f) {
            return 0.0f;
        }

        // 2. Linear fallback if curve not defined
        if (knots.size() < 2) {
            return fallbackLinearStiffness_N_m * strain;
        }

        // 3. Evaluation within knot range (piecewise-linear interpolation)
        if (strain <= knots.back().strain) {
            for (size_t i = 0; i + 1 < knots.size(); ++i) {
                if (strain >= knots[i].strain && strain <= knots[i + 1].strain) {
                    float dEps = knots[i + 1].strain - knots[i].strain;
                    if (dEps < 1e-7f) return knots[i].tension_N_m;
                    float frac = (strain - knots[i].strain) / dEps;
                    return knots[i].tension_N_m + frac * (knots[i + 1].tension_N_m - knots[i].tension_N_m);
                }
            }
            return knots.back().tension_N_m;
        }

        // 4. Extrapolation beyond final knot: linear continuation with terminal slope
        size_t n = knots.size();
        float dEpsTerm = knots[n - 1].strain - knots[n - 2].strain;
        float dTerm = knots[n - 1].tension_N_m - knots[n - 2].tension_N_m;
        float terminalSlope = (dEpsTerm > 1e-7f) ? (dTerm / dEpsTerm) : fallbackLinearStiffness_N_m;
        if (terminalSlope <= 0.0f) terminalSlope = fallbackLinearStiffness_N_m;

        return knots[n - 1].tension_N_m + terminalSlope * (strain - knots[n - 1].strain);
    }

    // Evaluates secant stiffness K_sec(epsilon) = T(epsilon) / epsilon [N/m]
    float evaluateSecantStiffness(float strain) const {
        if (std::isnan(strain) || std::isinf(strain)) {
            return fallbackLinearStiffness_N_m;
        }

        // Compression: zero secant stiffness (slack)
        if (strain <= 0.0f) {
            return 0.0f;
        }

        if (knots.size() < 2) {
            return fallbackLinearStiffness_N_m;
        }

        // Near-zero strain limit: initial tangent modulus E0
        float dEps0 = knots[1].strain - knots[0].strain;
        float E0 = (dEps0 > 1e-7f) ? ((knots[1].tension_N_m - knots[0].tension_N_m) / dEps0)
                                   : fallbackLinearStiffness_N_m;
        if (E0 <= 0.0f) E0 = fallbackLinearStiffness_N_m;

        if (strain < 1e-5f) {
            return E0;
        }

        float T = evaluateTension(strain);
        float Ksec = T / strain;
        return (Ksec > 0.0f) ? Ksec : E0;
    }

    // Evaluates local tangent stiffness dT/d(strain) [N/m] for Newton-XPBD linearization
    float evaluateTangentStiffness(float strain) const {
        if (std::isnan(strain) || std::isinf(strain)) {
            return fallbackLinearStiffness_N_m;
        }
        if (strain <= 0.0f) {
            return 0.0f;
        }
        if (knots.size() < 2) {
            return fallbackLinearStiffness_N_m;
        }
        if (strain <= knots.back().strain) {
            for (size_t i = 0; i + 1 < knots.size(); ++i) {
                if (strain >= knots[i].strain && strain <= knots[i + 1].strain) {
                    float dEps = knots[i + 1].strain - knots[i].strain;
                    if (dEps < 1e-7f) return fallbackLinearStiffness_N_m;
                    return (knots[i + 1].tension_N_m - knots[i].tension_N_m) / dEps;
                }
            }
        }
        size_t n = knots.size();
        float dEpsTerm = knots[n - 1].strain - knots[n - 2].strain;
        float dTerm = knots[n - 1].tension_N_m - knots[n - 2].tension_N_m;
        float terminalSlope = (dEpsTerm > 1e-7f) ? (dTerm / dEpsTerm) : fallbackLinearStiffness_N_m;
        return (terminalSlope > 0.0f) ? terminalSlope : fallbackLinearStiffness_N_m;
    }

    // Evaluates secant and local tangent stiffness in a single pass over knots
    // with identical arithmetic to separate evaluateSecantStiffness /
    // evaluateTangentStiffness calls.
    void evaluateSecantAndTangent(float strain, float& outSecant, float& outTangent) const {
        if (std::isnan(strain) || std::isinf(strain)) {
            outSecant = fallbackLinearStiffness_N_m;
            outTangent = fallbackLinearStiffness_N_m;
            return;
        }
        if (strain <= 0.0f) {
            outSecant = 0.0f;
            outTangent = 0.0f;
            return;
        }
        if (knots.size() < 2) {
            outSecant = fallbackLinearStiffness_N_m;
            outTangent = fallbackLinearStiffness_N_m;
            return;
        }
        const float dEps0 = knots[1].strain - knots[0].strain;
        float E0 = (dEps0 > 1e-7f) ? ((knots[1].tension_N_m - knots[0].tension_N_m) / dEps0)
                                   : fallbackLinearStiffness_N_m;
        if (E0 <= 0.0f) E0 = fallbackLinearStiffness_N_m;

        float T = 0.0f;
        outTangent = fallbackLinearStiffness_N_m;
        if (strain <= knots.back().strain) {
            bool matched = false;
            for (size_t i = 0; i + 1 < knots.size(); ++i) {
                if (strain >= knots[i].strain && strain <= knots[i + 1].strain) {
                    const float dEps = knots[i + 1].strain - knots[i].strain;
                    if (dEps < 1e-7f) {
                        T = knots[i].tension_N_m;
                        outTangent = fallbackLinearStiffness_N_m;
                    } else {
                        const float dTen = knots[i + 1].tension_N_m - knots[i].tension_N_m;
                        const float frac = (strain - knots[i].strain) / dEps;
                        T = knots[i].tension_N_m + frac * dTen;
                        outTangent = dTen / dEps;
                    }
                    matched = true;
                    break;
                }
            }
            if (!matched) {
                T = knots.back().tension_N_m;
                const size_t n = knots.size();
                const float dEpsTerm = knots[n - 1].strain - knots[n - 2].strain;
                const float dTerm = knots[n - 1].tension_N_m - knots[n - 2].tension_N_m;
                const float terminalSlope = (dEpsTerm > 1e-7f) ? (dTerm / dEpsTerm) : fallbackLinearStiffness_N_m;
                outTangent = (terminalSlope > 0.0f) ? terminalSlope : fallbackLinearStiffness_N_m;
            }
        } else {
            const size_t n = knots.size();
            const float dEpsTerm = knots[n - 1].strain - knots[n - 2].strain;
            const float dTerm = knots[n - 1].tension_N_m - knots[n - 2].tension_N_m;
            float terminalSlope = (dEpsTerm > 1e-7f) ? (dTerm / dEpsTerm) : fallbackLinearStiffness_N_m;
            if (terminalSlope <= 0.0f) terminalSlope = fallbackLinearStiffness_N_m;
            T = knots[n - 1].tension_N_m + terminalSlope * (strain - knots[n - 1].strain);
            outTangent = terminalSlope;
        }
        const float Ksec = T / strain;
        outSecant = (Ksec > 0.0f) ? Ksec : E0;
    }

    // Evaluates XPBD compliance alpha(epsilon) for a constraint with restLength and tributaryArea
    float evaluateCompliance(float strain, float restLength, float tributaryArea) const {
        if (strain <= 0.0f) {
            // Slack in compression: infinite compliance (represented by large sentinel or handled via skipping)
            return std::numeric_limits<float>::infinity();
        }

        float Ksec = evaluateSecantStiffness(strain);
        if (Ksec <= 0.0f || tributaryArea <= 1e-9f || restLength <= 1e-9f) {
            return 1e-7f; // Safe baseline fallback
        }

        return (restLength * restLength) / (Ksec * tributaryArea);
    }
};

} // namespace clo3d
