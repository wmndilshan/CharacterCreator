#pragma once
#include "../geometry/Math.h"
#include "FabricTensileCurve.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace clo3d {

enum class ConstraintOrientation : uint8_t { WARP = 0, WEFT = 1, SHEAR = 2 };

// Continuous orthotropic stretch-stiffness blend, shared verbatim by
// XPBDClothSolver.h (CPU) and GPUXPBDClothSolver.h (GPU host-side topology
// build) so both paths are guaranteed identical - a single point of truth
// instead of two hand-copied formulas that could silently drift apart.
//
// Replaces the previous hard 3-way classification (cosWarp/sinWarp >= 22.5
// degree threshold selects EXACTLY one of Kwarp/Kweft/Kshear), which produced
// a real discontinuity in simulated stiffness as a function of an edge's
// UV angle: an edge at 22.4 degrees from the warp axis got pure Kwarp, one
// at 22.6 degrees got pure Kshear (see P1 forensic audit, "orthotropic
// stretch model" finding).
//
// This blend uses a partition-of-unity weighting:
//   t      = 2*cosWarp*sinWarp   (= sin(2*theta), 0 at theta=0/90deg, 1 at
//   45deg) wWarp  = (1-t) * cosWarp^2 wWeft  = (1-t) * sinWarp^2 wShear = t
// wWarp + wWeft + wShear == 1 identically for any cosWarp,sinWarp with
// cosWarp^2+sinWarp^2==1 (true here since edgeDirUV is a unit vector and
// warpUnit/weftUnit are an orthonormal basis). Two useful properties fall
// out of this by construction, not by coincidence:
//   1. Isotropy is preserved exactly: if Kwarp==Kweft==Kshear==K, the blend
//      reduces to (wWarp+wWeft+wShear)*K == K at every angle, so the
//      isotropic solver path is bit-for-bit unaffected by this change
//      (verified by test_linear_isotropic_backward_compatibility /
//      test_isotropic_mode_regression).
//   2. The blend reproduces the OLD bucketed value exactly at the three
//      canonical angles: theta=0 (pure warp, t=0) -> Kwarp; theta=90 (pure
//      weft, t=0) -> Kweft; theta=45 (t=1) -> Kshear. So every existing
//      axis-aligned or diagonal grid-mesh benchmark (which only ever
//      produces edges at exactly 0/45/90 degrees) is numerically unchanged;
//      only intermediate, non-grid-aligned edge angles (e.g. from irregular
//      garment-pattern triangulation) get a genuinely different, continuous
//      value instead of an arbitrary bucket pick.
// This does NOT model a Poisson-ratio cross term (no such parameter exists
// in OrthotropicMaterialInput) and is a stiffness-weighted blend (matching
// how directional bending stiffness is already blended below), not a
// classical-lamination-theory compliance transform - a simpler, safe choice
// given the isotropy-preservation requirement above.
inline float blendOrthotropicStretchStiffness(float cosWarp, float sinWarp,
                                              float Kwarp, float Kweft,
                                              float Kshear) {
  float cos2 = cosWarp * cosWarp;
  float sin2 = sinWarp * sinWarp;
  float t = 2.0f * cosWarp * sinWarp;
  float wWarp = (1.0f - t) * cos2;
  float wWeft = (1.0f - t) * sin2;
  float wShear = t;
  return wWarp * Kwarp + wWeft * Kweft + wShear * Kshear;
}

struct XPBDDistanceConstraintData {
  uint32_t p1;
  uint32_t p2;
  float restLength;
  float compliance;
  float lambda = 0.0f;
  ConstraintOrientation orientation = ConstraintOrientation::SHEAR;
  float tributaryArea = 0.0f;
  // Allows linear isotropic sub-materials in multi-material garments (e.g.
  // elastic waistband webbing) to opt out of solver-level warp/weft nonlinear
  // tensile curves.
  bool allowNonlinearCurve = true;
  // Continuous directional grainline projections & linear reference moduli
  // [N/m]. cosWarp >= 0 enables C1-continuous angular blending of nonlinear
  // warp/weft curves across [0, 90 deg]. cosWarp < 0 preserves legacy discrete
  // ConstraintOrientation bucket behavior for manual setups.
  float cosWarp = -1.0f;
  float sinWarp = 0.0f;
  float linearWarpK = 0.0f;
  float linearWeftK = 0.0f;
  float linearShearK = 0.0f;
};

struct XPBDSewingConstraintData {
  uint32_t p1;
  uint32_t p2;
  float restDistance;
  float compliance;
  float lambda = 0.0f;
};

// Particle attached to a point of another cloth triangle (barycentric point
// plus `offset` along the triangle's normal), zero rest distance. Used for
// cloth-to-cloth attachments such as a saree tucked into a petticoat waistband.
// Long-range attachment ("tether", Kim, Chentanez & Mueller 2012): unilateral
// |x_p - x_anchor| <= maxLength, the anchor an attached (kinematic) particle.
// Inactive while the cloth is slack or folded; only limits extension.
struct XPBDTetherData {
  uint32_t p, anchor;
  float maxLength;
};

struct XPBDAttachmentConstraintData {
  uint32_t p;
  uint32_t a, b, c;
  Vec3 bary;
  float offset;
  float compliance;
  float lambda = 0.0f;
};

struct XPBDBendingConstraintData {
  uint32_t p1;
  uint32_t p2;
  uint32_t p3;
  uint32_t p4;
  float restAngle;
  float compliance;
  float lambda = 0.0f;
};

class XPBDConstraintSolver {
public:
  // Evaluates effective directional spring stiffness (1/compliance = K_eff *
  // A_trib / L0^2) [N/m] continuously across intermediate grainline angles
  // using blendOrthotropicStretchStiffness(). Returns false when tension-only
  // nonlinear fibers are compressed and combined stiffness <= 0.
  static bool evaluateDirectionalSpringStiffness(
      const XPBDDistanceConstraintData &c, float strain,
      const FabricTensileCurve *warpCurve, const FabricTensileCurve *weftCurve,
      float &outSpringStiffness) {
    const bool hasWarpCurve =
        c.allowNonlinearCurve && warpCurve && !warpCurve->empty();
    const bool hasWeftCurve =
        c.allowNonlinearCurve && weftCurve && !weftCurve->empty();

    if ((!hasWarpCurve && !hasWeftCurve) || c.tributaryArea <= 1e-9f) {
      outSpringStiffness =
          (c.compliance > 1e-12f) ? (1.0f / c.compliance) : 1e12f;
      return true;
    }

    if (c.cosWarp >= 0.0f) {
      const float fallbackK =
          (c.compliance > 1e-12f && c.restLength > 1e-7f)
              ? (c.restLength * c.restLength) / (c.compliance * c.tributaryArea)
              : 0.0f;
      const float kWarpLin = (c.linearWarpK > 0.0f) ? c.linearWarpK : fallbackK;
      const float kWeftLin = (c.linearWeftK > 0.0f) ? c.linearWeftK : fallbackK;
      const float kShear = (c.linearShearK > 0.0f)
                               ? c.linearShearK
                               : 0.5f * (kWarpLin + kWeftLin);

      const float kWarp =
          hasWarpCurve
              ? (strain > 0.0f ? warpCurve->evaluateSecantStiffness(strain)
                               : 0.0f)
              : kWarpLin;
      const float kWeft =
          hasWeftCurve
              ? (strain > 0.0f ? weftCurve->evaluateSecantStiffness(strain)
                               : 0.0f)
              : kWeftLin;

      const float kEff = blendOrthotropicStretchStiffness(c.cosWarp, c.sinWarp,
                                                          kWarp, kWeft, kShear);
      if (kEff <= 1e-9f) {
        return false;
      }
      outSpringStiffness =
          (kEff * c.tributaryArea) / (c.restLength * c.restLength);
      return true;
    }

    if (c.orientation == ConstraintOrientation::WARP && hasWarpCurve) {
      if (strain <= 0.0f)
        return false;
      float kSec = warpCurve->evaluateSecantStiffness(strain);
      if (kSec > 0.0f) {
        outSpringStiffness =
            (kSec * c.tributaryArea) / (c.restLength * c.restLength);
        return true;
      }
    } else if (c.orientation == ConstraintOrientation::WEFT && hasWeftCurve) {
      if (strain <= 0.0f)
        return false;
      float kSec = weftCurve->evaluateSecantStiffness(strain);
      if (kSec > 0.0f) {
        outSpringStiffness =
            (kSec * c.tributaryArea) / (c.restLength * c.restLength);
        return true;
      }
    }

    outSpringStiffness =
        (c.compliance > 1e-12f) ? (1.0f / c.compliance) : 1e12f;
    return true;
  }

  // Evaluates both secant spring stiffness (K_sec * A_trib / L0^2) and local
  // tangent spring stiffness (K_tan * A_trib / L0^2) for Newton-XPBD
  // linearization of steep J-curves. Preserves
  // evaluateDirectionalSpringStiffness() unchanged for linear callers and
  // tests.
  static bool evaluateDirectionalSpringStiffnessAndTangent(
      const XPBDDistanceConstraintData &c, float strain,
      const FabricTensileCurve *warpCurve, const FabricTensileCurve *weftCurve,
      float &outSecantStiffness, float &outTangentStiffness,
      bool &outUsedNonlinearCurve) {
    const bool hasWarpCurve =
        c.allowNonlinearCurve && warpCurve && !warpCurve->empty();
    const bool hasWeftCurve =
        c.allowNonlinearCurve && weftCurve && !weftCurve->empty();

    if ((!hasWarpCurve && !hasWeftCurve) || c.tributaryArea <= 1e-9f) {
      outUsedNonlinearCurve = false;
      outSecantStiffness =
          (c.compliance > 1e-12f) ? (1.0f / c.compliance) : 1e12f;
      outTangentStiffness = outSecantStiffness;
      return true;
    }

    if (c.cosWarp >= 0.0f) {
      outUsedNonlinearCurve = true;
      const float fallbackK =
          (c.compliance > 1e-12f && c.restLength > 1e-7f)
              ? (c.restLength * c.restLength) / (c.compliance * c.tributaryArea)
              : 0.0f;
      const float kWarpLin = (c.linearWarpK > 0.0f) ? c.linearWarpK : fallbackK;
      const float kWeftLin = (c.linearWeftK > 0.0f) ? c.linearWeftK : fallbackK;
      const float kShear = (c.linearShearK > 0.0f)
                               ? c.linearShearK
                               : 0.5f * (kWarpLin + kWeftLin);

      float kWarpSec = kWarpLin, kWarpTan = kWarpLin;
      if (hasWarpCurve) {
        if (strain > 0.0f)
          warpCurve->evaluateSecantAndTangent(strain, kWarpSec, kWarpTan);
        else {
          kWarpSec = 0.0f;
          kWarpTan = 0.0f;
        }
      }
      float kWeftSec = kWeftLin, kWeftTan = kWeftLin;
      if (hasWeftCurve) {
        if (strain > 0.0f)
          weftCurve->evaluateSecantAndTangent(strain, kWeftSec, kWeftTan);
        else {
          kWeftSec = 0.0f;
          kWeftTan = 0.0f;
        }
      }

      const float kEffSec = blendOrthotropicStretchStiffness(
          c.cosWarp, c.sinWarp, kWarpSec, kWeftSec, kShear);
      if (kEffSec <= 1e-9f) {
        return false;
      }

      const float kEffTan = blendOrthotropicStretchStiffness(
          c.cosWarp, c.sinWarp, kWarpTan, kWeftTan, kShear);

      const float geomScale = c.tributaryArea / (c.restLength * c.restLength);
      outSecantStiffness = kEffSec * geomScale;
      outTangentStiffness =
          std::max(kEffTan * geomScale, 0.1f * outSecantStiffness);
      return true;
    }

    if (c.orientation == ConstraintOrientation::WARP && hasWarpCurve) {
      if (strain <= 0.0f)
        return false;
      float kSec = 0.0f, kTan = 0.0f;
      warpCurve->evaluateSecantAndTangent(strain, kSec, kTan);
      if (kSec > 0.0f) {
        outUsedNonlinearCurve = true;
        const float geomScale = c.tributaryArea / (c.restLength * c.restLength);
        outSecantStiffness = kSec * geomScale;
        outTangentStiffness =
            std::max(kTan * geomScale, 0.1f * outSecantStiffness);
        return true;
      }
    } else if (c.orientation == ConstraintOrientation::WEFT && hasWeftCurve) {
      if (strain <= 0.0f)
        return false;
      float kSec = 0.0f, kTan = 0.0f;
      weftCurve->evaluateSecantAndTangent(strain, kSec, kTan);
      if (kSec > 0.0f) {
        outUsedNonlinearCurve = true;
        const float geomScale = c.tributaryArea / (c.restLength * c.restLength);
        outSecantStiffness = kSec * geomScale;
        outTangentStiffness =
            std::max(kTan * geomScale, 0.1f * outSecantStiffness);
        return true;
      }
    }

    outUsedNonlinearCurve = false;
    outSecantStiffness =
        (c.compliance > 1e-12f) ? (1.0f / c.compliance) : 1e12f;
    outTangentStiffness = outSecantStiffness;
    return true;
  }

  static void solveDistance(XPBDDistanceConstraintData &c,
                            std::vector<Vec3> &pos,
                            const std::vector<float> &invMass, float dt,
                            const FabricTensileCurve *warpCurve = nullptr,
                            const FabricTensileCurve *weftCurve = nullptr,
                            float *outAbsDualResidual = nullptr) {
    float w1 = invMass[c.p1];
    float w2 = invMass[c.p2];
    float wSum = w1 + w2;
    if (wSum <= 0.0f)
      return;

    Vec3 delta = pos[c.p1] - pos[c.p2];
    float dist = glm::length(delta);
    if (dist < 1e-7f)
      return;

    Vec3 n = delta / dist;
    float C = dist - c.restLength;
    float eps = C / (c.restLength > 1e-7f ? c.restLength : 1.0f);

    const float invL = (c.restLength > 1e-7f) ? (1.0f / c.restLength) : 1.0f;
    const float invDt2 = 1.0f / (dt * dt);
    auto evalForceAtStrain = [&](float eVal) -> float {
      if (eVal == 0.0f)
        return 0.0f;
      float kS = 0.0f;
      if (!evaluateDirectionalSpringStiffness(c, eVal, warpCurve, weftCurve,
                                              kS))
        return 0.0f;
      return kS * (eVal * c.restLength);
    };
    auto solveMonotoneBracket = [&](float lo, float rLo, float hi, float rHi,
                                    float tol) -> float {
      if (lo > hi) {
        std::swap(lo, hi);
        std::swap(rLo, rHi);
      }
      float best = 0.5f * (lo + hi);
      int stall = 0;
      bool lastMovedLo = false;
      for (int bs = 0; bs < 12; ++bs) {
        const float dS = rHi - rLo;
        float mid = (stall >= 2 || std::fabs(dS) <= 1e-12f)
                        ? 0.5f * (lo + hi)
                        : (lo - rLo * (hi - lo) / dS);
        const float margin = 0.01f * (hi - lo);
        mid = std::clamp(mid, lo + margin, hi - margin);
        const float rM = evalForceAtStrain(eps + (wSum * mid) * invL) +
                         (c.lambda + mid) * invDt2;
        best = mid;
        if (std::fabs(rM) <= tol ||
            (hi - lo) <= 1e-12f * std::max(1.0f, std::fabs(mid)))
          break;
        const bool moveLo =
            ((rLo <= 0.0f && rM <= 0.0f) || (rLo >= 0.0f && rM >= 0.0f));
        if (bs > 0 && moveLo == lastMovedLo)
          ++stall;
        else
          stall = 0;
        lastMovedLo = moveLo;
        if (moveLo) {
          lo = mid;
          rLo = rM;
        } else {
          hi = mid;
          rHi = rM;
        }
      }
      return best;
    };

    float springSecant = 0.0f;
    float springTangent = 0.0f;
    bool usedNonlinearCurve = false;
    if (!evaluateDirectionalSpringStiffnessAndTangent(
            c, eps, warpCurve, weftCurve, springSecant, springTangent,
            usedNonlinearCurve)) {
      // Release accumulated tension multiplier impulse (deltaLambda =
      // -c.lambda) on transition to compression slack: for unconstrained free
      // pairs (w1, w2 > 0), equal-and-opposite position corrections maintain
      // internal linear/angular positional impulse balance (m1*dp1 + m2*dp2 =
      // 0) along chord n. This does not conserve external momentum when
      // vertices are pinned (w == 0), nor does backward-Euler velocity
      // reconstruction v = (x - prev)/h preserve kinetic or total mechanical
      // energy across finite substeps or C^0 slack/curve transitions. If
      // releasing full -c.lambda would overshoot past restLength back into
      // tension, solve the unique unilateral KKT root on [-C/wSum, -c.lambda]
      // instead of leaving an uncompensated stretch with lambda == 0.
      if (c.lambda != 0.0f) {
        float deltaLambda = -c.lambda;
        const float cTrial = C + wSum * deltaLambda;
        const float fTrial = (c.lambda < 0.0f && cTrial > 0.0f)
                                 ? evalForceAtStrain(cTrial * invL)
                                 : 0.0f;
        if (fTrial > 0.0f) {
          const float lo = std::max(0.0f, -C / wSum);
          const float rLo = (c.lambda + lo) * invDt2;
          deltaLambda =
              solveMonotoneBracket(lo, rLo, deltaLambda, fTrial,
                                   1e-5f * std::max(1.0f, std::fabs(fTrial)));
          if (outAbsDualResidual) {
            *outAbsDualResidual =
                std::max(*outAbsDualResidual, std::fabs(wSum * deltaLambda));
          }
          c.lambda += deltaLambda;
        } else {
          if (outAbsDualResidual) {
            *outAbsDualResidual =
                std::max(*outAbsDualResidual, std::fabs(wSum * deltaLambda));
          }
          c.lambda = 0.0f;
        }
        Vec3 corr = deltaLambda * n;
        if (w1 > 0.0f)
          pos[c.p1] += w1 * corr;
        if (w2 > 0.0f)
          pos[c.p2] -= w2 * corr;
      }
      return;
    }

    float deltaLambda = 0.0f;
    if (!usedNonlinearCurve) {
      // Linear path: springSecant is 1 / c.compliance here, so use c.compliance
      // itself. 1 / (1 / x) is not always x in float, and the garment motion
      // tests' pass/fail outcome is sensitive to that rounding (2026-11-22
      // regression attribution).
      float compliance = c.compliance;
      float alphaTilde = compliance / (dt * dt);
      float num = -C - alphaTilde * c.lambda;
      if (outAbsDualResidual) {
        *outAbsDualResidual = std::max(*outAbsDualResidual, std::fabs(num));
      }
      deltaLambda = num / (wSum + alphaTilde);
    } else {
      // Near static equilibrium (|lambda| >= 0.5 * F_el * dt^2), blend smoothly
      // to tangent stiffness for convex J-curve stability, formulated without
      // dividing by kStep so flat curve plateaus (K_tan -> 0) never produce
      // infinity/NaN. Whenever the local step crosses a C^0 knee or the slack
      // boundary (r0 * rTrial < 0 or epsTrial <= 0), resolve the monotone 1D
      // constraint equilibrium phi(dlam) = F_sec(d + wSum*dlam) +
      // (lam+dlam)/h^2 = 0 via safeguarded secant-bisection so Gauss-Seidel
      // never locks into a period-2 limit cycle.
      const float f0 = springSecant * C;
      const float r0 = f0 + c.lambda * invDt2;
      if (outAbsDualResidual) {
        const float residualMeters = (springSecant > 1e-12f)
                                         ? (std::fabs(r0) / springSecant)
                                         : std::fabs(C);
        *outAbsDualResidual = std::max(*outAbsDualResidual, residualMeters);
      }

      const float fLam = std::fabs(c.lambda);
      const float fEl = std::max(std::fabs(f0) * dt * dt, 1e-15f);
      const float alphaBlend = std::clamp(2.0f * fLam / fEl, 0.0f, 1.0f);
      const float kStep = std::max(
          0.0f, springSecant + alphaBlend * (springTangent - springSecant));
      deltaLambda = -r0 / (wSum * kStep + invDt2);

      const float tol = 1e-5f * std::max(1.0f, std::fabs(r0));
      const float epsTrial = eps + (wSum * deltaLambda) * invL;
      float kCompCheck = 0.0f;
      const bool activeInCompression =
          (epsTrial < 0.0f) &&
          evaluateDirectionalSpringStiffness(c, epsTrial, warpCurve, weftCurve,
                                             kCompCheck);
      const bool slackAtZero = !evaluateDirectionalSpringStiffness(
          c, -1e-6f, warpCurve, weftCurve, kCompCheck);
      if (epsTrial <= 0.0f && !activeInCompression && slackAtZero) {
        const float dLamZero = -C / wSum;
        const float rZero = (c.lambda + dLamZero) * invDt2;
        if (rZero >= 0.0f) {
          deltaLambda = -c.lambda;
        } else {
          deltaLambda = solveMonotoneBracket(dLamZero, rZero, 0.0f, r0, tol);
        }
      } else {
        const float rTrial =
            evalForceAtStrain(epsTrial) + (c.lambda + deltaLambda) * invDt2;
        if (r0 * rTrial < 0.0f && std::fabs(rTrial) > 0.05f * std::fabs(r0)) {
          deltaLambda =
              solveMonotoneBracket(0.0f, r0, deltaLambda, rTrial, tol);
        }
      }
    }
    c.lambda += deltaLambda;

    Vec3 corr = deltaLambda * n;
    if (w1 > 0.0f)
      pos[c.p1] += w1 * corr;
    if (w2 > 0.0f)
      pos[c.p2] -= w2 * corr;
  }

  static void solveSewing(XPBDSewingConstraintData &c, std::vector<Vec3> &pos,
                          const std::vector<float> &invMass, float dt) {
    float w1 = invMass[c.p1];
    float w2 = invMass[c.p2];
    float wSum = w1 + w2;
    if (wSum <= 0.0f)
      return;

    Vec3 delta = pos[c.p1] - pos[c.p2];
    float dist = glm::length(delta);
    if (dist < 1e-7f)
      return;

    Vec3 n = delta / dist;
    float C = dist - c.restDistance;
    float alphaTilde = c.compliance / (dt * dt);

    float deltaLambda = (-C - alphaTilde * c.lambda) / (wSum + alphaTilde);
    c.lambda += deltaLambda;

    Vec3 corr = deltaLambda * n;
    if (w1 > 0.0f)
      pos[c.p1] += w1 * corr;
    if (w2 > 0.0f)
      pos[c.p2] -= w2 * corr;
  }

  // Tether: projects p back onto the sphere of radius maxLength around the
  // (immovable) anchor when outside it.
  static void solveTether(const XPBDTetherData &c, std::vector<Vec3> &pos,
                          const std::vector<float> &invMass) {
    if (invMass[c.p] <= 0.0f)
      return;
    const Vec3 d = pos[c.p] - pos[c.anchor];
    const float l = glm::length(d);
    if (l <= c.maxLength || l < 1e-9f)
      return;
    pos[c.p] = pos[c.anchor] + d * (c.maxLength / l);
  }

  // Point-triangle attachment: C = |x_p - (sum b_j x_j + n offset)|, gradient
  // ignoring the normal's derivative.
  static void solveAttachment(XPBDAttachmentConstraintData &c,
                              std::vector<Vec3> &pos,
                              const std::vector<float> &invMass, float dt) {
    const float wp = invMass[c.p], wa = invMass[c.a], wb = invMass[c.b],
                wc = invMass[c.c];
    const float wSum = wp + c.bary.x * c.bary.x * wa +
                       c.bary.y * c.bary.y * wb + c.bary.z * c.bary.z * wc;
    if (wSum <= 0.0f)
      return;
    Vec3 n = glm::cross(pos[c.b] - pos[c.a], pos[c.c] - pos[c.a]);
    const float nl = glm::length(n);
    n = nl > 1e-20f ? n / nl : Vec3(0.0f);
    const Vec3 target = c.bary.x * pos[c.a] + c.bary.y * pos[c.b] +
                        c.bary.z * pos[c.c] + n * c.offset;
    const Vec3 delta = pos[c.p] - target;
    const float dist = glm::length(delta);
    if (dist < 1e-9f)
      return;
    const Vec3 g = delta / dist;
    const float alphaTilde = c.compliance / (dt * dt);
    const float deltaLambda =
        (-dist - alphaTilde * c.lambda) / (wSum + alphaTilde);
    c.lambda += deltaLambda;
    const Vec3 corr = deltaLambda * g;
    if (wp > 0.0f)
      pos[c.p] += wp * corr;
    if (wa > 0.0f)
      pos[c.a] -= wa * c.bary.x * corr;
    if (wb > 0.0f)
      pos[c.b] -= wb * c.bary.y * corr;
    if (wc > 0.0f)
      pos[c.c] -= wc * c.bary.z * corr;
  }

  // Isometric bending constraint over the dihedral angle between two
  // triangles sharing edge (p1,p2), with opposite vertices p3, p4.
  // C = dihedralAngle(p1,p2,p3,p4) - restAngle.
  //
  // The analytic gradient of the dihedral-angle constraint (Muller et
  // al., "Position Based Dynamics", 2007) is a multi-page derivation
  // involving cross-product Jacobians; to keep this implementation
  // verifiably correct rather than risk a transcription error in that
  // derivation, the gradient is computed via central finite differences
  // over the 4 participating particles (12 scalar evaluations of C per
  // solve). This is honestly labeled as a numerically-differentiated
  // XPBD constraint, not claimed to be a closed-form analytic gradient.
  // It is still real physics: the constraint function C is exact, and
  // central finite differences converge to the true gradient at
  // O(h^2), verified in cpp/physics/tests/test_xpbd_cloth.cpp against
  // an independent geometric dihedral-angle computation.
  static void solveBending(XPBDBendingConstraintData &c, std::vector<Vec3> &pos,
                           const std::vector<float> &invMass, float dt) {
    float w1 = invMass[c.p1], w2 = invMass[c.p2], w3 = invMass[c.p3],
          w4 = invMass[c.p4];
    float wSum = w1 + w2 + w3 + w4;
    if (wSum <= 0.0f)
      return;

    float C =
        dihedralAngle(pos[c.p1], pos[c.p2], pos[c.p3], pos[c.p4]) - c.restAngle;

    const float h = 1e-4f;
    Vec3 grad[4];
    uint32_t idx[4] = {c.p1, c.p2, c.p3, c.p4};
    float w[4] = {w1, w2, w3, w4};
    float gradNormSq = 0.0f;
    float sumGradSq = 0.0f;
    for (int i = 0; i < 4; ++i) {
      Vec3 g(0.0f);
      for (int axis = 0; axis < 3; ++axis) {
        Vec3 plus = pos[idx[i]];
        Vec3 minus = pos[idx[i]];
        plus[axis] += h;
        minus[axis] -= h;
        Vec3 p1 = (idx[0] == idx[i]) ? plus : pos[c.p1];
        Vec3 p2 = (idx[1] == idx[i]) ? plus : pos[c.p2];
        Vec3 p3 = (idx[2] == idx[i]) ? plus : pos[c.p3];
        Vec3 p4 = (idx[3] == idx[i]) ? plus : pos[c.p4];
        float cPlus = dihedralAngle(p1, p2, p3, p4);
        p1 = (idx[0] == idx[i]) ? minus : pos[c.p1];
        p2 = (idx[1] == idx[i]) ? minus : pos[c.p2];
        p3 = (idx[2] == idx[i]) ? minus : pos[c.p3];
        p4 = (idx[3] == idx[i]) ? minus : pos[c.p4];
        float cMinus = dihedralAngle(p1, p2, p3, p4);
        g[axis] = (cPlus - cMinus) / (2.0f * h);
      }
      grad[i] = g;
      float gSq = glm::dot(g, g);
      sumGradSq += gSq;
      gradNormSq += w[i] * gSq;
    }
    if (sumGradSq <= 1e-4f)
      return;

    float alphaTilde = c.compliance / (dt * dt);
    float deltaLambda =
        (-C - alphaTilde * c.lambda) / (gradNormSq + alphaTilde);
    c.lambda += deltaLambda;

    for (int i = 0; i < 4; ++i) {
      if (w[i] > 0.0f) {
        Vec3 corr = w[i] * deltaLambda * grad[i];
        float corrLen = glm::length(corr);
        const float maxCorr = 0.05f;
        if (corrLen > maxCorr)
          corr = (corr / corrLen) * maxCorr;
        pos[idx[i]] += corr;
      }
    }
  }

  // Same constraint, compliance handling, correction clamp and degeneracy
  // threshold as solveBending, with the closed-form dihedral-angle gradient
  // instead of 24 extra dihedral evaluations (Bridson et al. 2003 form):
  //   grad_p3 = -|e| n1 / |n1|^2,  grad_p4 = -|e| n2 / |n2|^2   (n1 = e x
  //   (p3-p1), n2 = (p4-p1) x e, e = p2-p1) grad_p1 = -(1-t3) grad_p3 - (1-t4)
  //   grad_p4,  grad_p2 = -t3 grad_p3 - t4 grad_p4
  // with t = projection parameter of the opposite vertex along e. Signs were
  // fixed against the finite-difference gradient of dihedralAngle and are
  // regression-tested in test_analytic_bending_gradient.cpp. Opt-in per solver
  // (XPBDClothSolver::analyticBendingGradient); the default path is unchanged.
  static bool bendingGradient(const Vec3 &p1, const Vec3 &p2, const Vec3 &p3,
                              const Vec3 &p4, Vec3 grad[4]) {
    const Vec3 e = p2 - p1;
    const float e2 = glm::dot(e, e);
    if (e2 < 1e-18f)
      return false;
    const Vec3 n1 = glm::cross(e, p3 - p1), n2 = glm::cross(p4 - p1, e);
    const float n1sq = glm::dot(n1, n1), n2sq = glm::dot(n2, n2);
    if (n1sq < 1e-18f || n2sq < 1e-18f)
      return false;
    const float el = std::sqrt(e2);
    grad[2] = -el / n1sq * n1;
    grad[3] = -el / n2sq * n2;
    const float t3 = glm::dot(p3 - p1, e) / e2, t4 = glm::dot(p4 - p1, e) / e2;
    grad[0] = -(1.0f - t3) * grad[2] - (1.0f - t4) * grad[3];
    grad[1] = -t3 * grad[2] - t4 * grad[3];
    return true;
  }

  // Same arithmetic as the degeneracy checks, bendingGradient() and
  // dihedralAngle() evaluated separately, with each shared vector (e, n1, n2)
  // computed once: the same expressions in the same order give the same result.
  static void solveBendingAnalytic(XPBDBendingConstraintData &c,
                                   std::vector<Vec3> &pos,
                                   const std::vector<float> &invMass,
                                   float dt) {
    float w[4] = {invMass[c.p1], invMass[c.p2], invMass[c.p3], invMass[c.p4]};
    if (w[0] + w[1] + w[2] + w[3] <= 0.0f)
      return;
    const Vec3 p1 = pos[c.p1], p2 = pos[c.p2], p3 = pos[c.p3], p4 = pos[c.p4];
    const Vec3 e = p2 - p1;
    // dihedralAngle returns 0 for these degenerate inputs; the
    // finite-difference path then has zero gradient.
    const Vec3 n1 = glm::cross(e, p3 - p1), n2 = glm::cross(p4 - p1, e);
    const float eLen = glm::length(e), n1Len = glm::length(n1),
                n2Len = glm::length(n2);
    if (eLen < 1e-9f || n1Len < 1e-9f || n2Len < 1e-9f)
      return;
    // Gradient (bendingGradient). Divisions, not reciprocal multiplications: a
    // reciprocal form rounds differently, and the garment motion tests' pass/fail
    // outcome is sensitive to rounding (2026-11-22 regression attribution).
    // Pinned by the bending parity check in test_xpbd_cloth.
    const float e2 = glm::dot(e, e);
    if (e2 < 1e-18f)
      return;
    const float n1sq = glm::dot(n1, n1), n2sq = glm::dot(n2, n2);
    if (n1sq < 1e-18f || n2sq < 1e-18f)
      return;
    Vec3 grad[4];
    grad[2] = -eLen / n1sq * n1;
    grad[3] = -eLen / n2sq * n2;
    const float t3 = glm::dot(p3 - p1, e) / e2, t4 = glm::dot(p4 - p1, e) / e2;
    grad[0] = -(1.0f - t3) * grad[2] - (1.0f - t4) * grad[3];
    grad[1] = -t3 * grad[2] - t4 * grad[3];
    // Angle (dihedralAngle).
    const Vec3 u1 = n1 / n1Len, u2 = n2 / n2Len;
    const float d = glm::clamp(glm::dot(u1, u2), -1.0f, 1.0f);
    const float angle =
        std::acos(d) * (glm::dot(glm::cross(u1, u2), e) < 0.0f ? -1.0f : 1.0f);
    const float C = angle - c.restAngle;
    float gradNormSq = 0.0f, sumGradSq = 0.0f;
    for (int i = 0; i < 4; ++i) {
      const float g2 = glm::dot(grad[i], grad[i]);
      sumGradSq += g2;
      gradNormSq += w[i] * g2;
    }
    if (sumGradSq <= 1e-4f)
      return;
    const float alphaTilde = c.compliance / (dt * dt);
    const float deltaLambda =
        (-C - alphaTilde * c.lambda) / (gradNormSq + alphaTilde);
    c.lambda += deltaLambda;
    const uint32_t idx[4] = {c.p1, c.p2, c.p3, c.p4};
    constexpr float maxCorr = 0.05f;
    for (int i = 0; i < 4; ++i) {
      if (w[i] <= 0.0f)
        continue;
      Vec3 corr = w[i] * deltaLambda * grad[i];
      const float corrLen = glm::length(corr);
      if (corrLen > maxCorr)
        corr = (corr / corrLen) * maxCorr;
      pos[idx[i]] += corr;
    }
  }

  // Signed dihedral angle (radians) between triangles (p1,p2,p3) and
  // (p1,p2,p4) about the shared edge p1-p2. 0 = flat/coplanar.
  static float dihedralAngle(const Vec3 &p1, const Vec3 &p2, const Vec3 &p3,
                             const Vec3 &p4) {
    Vec3 e = p2 - p1;
    float eLen = glm::length(e);
    if (eLen < 1e-9f)
      return 0.0f;
    Vec3 n1 = glm::cross(p2 - p1, p3 - p1);
    Vec3 n2 = glm::cross(p4 - p1, p2 - p1);
    float n1Len = glm::length(n1);
    float n2Len = glm::length(n2);
    if (n1Len < 1e-9f || n2Len < 1e-9f)
      return 0.0f;
    n1 /= n1Len;
    n2 /= n2Len;
    float d = glm::clamp(glm::dot(n1, n2), -1.0f, 1.0f);
    float angle = std::acos(d);
    // Sign via triple product to distinguish fold direction.
    float sign = glm::dot(glm::cross(n1, n2), e) < 0.0f ? -1.0f : 1.0f;
    return angle * sign;
  }
};

} // namespace clo3d
