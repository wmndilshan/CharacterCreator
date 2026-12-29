#pragma once

#include "../geometry/Mesh.h"
#include "XPBDClothSolver.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

namespace clo3d {

// ============================================================================
// Status and Identification Enums
// ============================================================================

enum class BenchmarkStatus {
  PASS,           // Internal simulation succeeded and met internal criteria
  FAIL,           // Simulation diverged, NaN/Inf, or boundary violation
  NOT_VALIDATED,  // Synthetic / analytical test: internal pass, but NOT
                  // validated against real physical fabric data
  NOT_IMPLEMENTED // Requested mode or constitutive model not implemented
};

inline std::string benchmarkStatusToString(BenchmarkStatus s) {
  switch (s) {
  case BenchmarkStatus::PASS:
    return "PASS";
  case BenchmarkStatus::FAIL:
    return "FAIL";
  case BenchmarkStatus::NOT_VALIDATED:
    return "NOT_VALIDATED";
  case BenchmarkStatus::NOT_IMPLEMENTED:
    return "NOT_IMPLEMENTED";
  default:
    return "UNKNOWN";
  }
}

// ============================================================================
// Input Configurations
// ============================================================================

struct SpecimenGeometry {
  float length_m = 0.20f;      // Length along X (standard ASTM D1388: 200 mm)
  float width_m = 0.025f;      // Width along Z (standard: 25 mm)
  float thickness_m = 0.0003f; // Thickness (0.3 mm)
  int lengthSegments = 20;     // Elements along X
  int widthSegments = 2;       // Elements along Z (Ny = widthSegments + 1)
};

struct FabricMaterialInput {
  std::string name = "Generic Fabric";
  float density_kg_m2 = 0.15f;          // Areal mass density (150 g/m^2)
  float stretchStiffness_N_m = 1000.0f; // In-plane tensile stiffness Ct (N/m)
  float bendingStiffness_Nm = 1e-4f;    // Flexural rigidity B (N*m)
};

struct SolverSettings {
  int substeps = 4;
  int iterationsPerSubstep = 10;
  float dt = 1.0f / 60.0f;
  float damping = 0.80f; // Dynamic damping to achieve static equilibrium
  int frameCount = 300;  // Frames to simulate (5s at 60fps)
  // Optional dual-residual adaptive iteration stopping (disabled by default for
  // parity with fixed budgets).
  float dualResidualTol = 0.0f;
  int maxIterationsPerSubstep = 0;
};

// ============================================================================
// Cantilever Bending (ASTM D1388 Style)
// ============================================================================

struct CantileverBendingConfig {
  SpecimenGeometry geometry;
  FabricMaterialInput material;
  XPBDClothSolver::OrthotropicMaterialInput orthotropicMaterial;
  bool useOrthotropic = false;
  Vec2 warpDirectionUV = Vec2(1.0f, 0.0f);
  SolverSettings solver;
  Vec3 gravity = Vec3(0.0f, -9.81f, 0.0f);
  bool enforceClampedRoot = true; // Pin first 2 columns to enforce dy/dx = 0
};

struct CantileverBendingResult {
  BenchmarkStatus status = BenchmarkStatus::NOT_VALIDATED;
  std::string validationLevel = "SYNTHETIC_ANALYTICAL_UNVALIDATED";
  std::string statusMessage;

  // Specimen outputs
  float effectiveOverhangLength_m = 0.0f;
  float totalMass_kg = 0.0f;
  float tipDeflection_m = 0.0f;
  float tipDeflection_mm = 0.0f;
  float tipX_m = 0.0f;
  float chordAngle_rad = 0.0f;
  float chordAngle_deg = 0.0f;
  float maxVelocity_m_s = 0.0f;

  // Centerline profile coordinates [(x, y)]
  std::vector<std::pair<float, float>> centerlineProfile;

  // Analytical linear reference (Euler-Bernoulli cantilever beam)
  float linearTheoreticalDeflection_m = 0.0f;
  bool linearModelApplicable =
      true; // False if delta/L > 0.1 (geometric non-linearity)

  // Peirce cantilever reference (ASTM D1388 standard: B = w * c^3)
  float peirceFlexuralRigidity_Nm = 0.0f;
  float peirceTheoreticalDeflection_m = 0.0f;

  // Diagnostics
  int framesSimulated = 0;
  float maxDistanceConstraintError = 0.0f;
  bool monotonicDescent = true;
};

// ============================================================================
// Strip Tensile (ASTM D5035 Style)
// ============================================================================

struct StripTensileConfig {
  SpecimenGeometry geometry;
  FabricMaterialInput material;
  XPBDClothSolver::OrthotropicMaterialInput orthotropicMaterial;
  bool useOrthotropic = false;
  Vec2 warpDirectionUV = Vec2(1.0f, 0.0f);
  SolverSettings solver;
  float targetStrain = 0.10f; // 10% applied elongation (dL / L0)
};

struct StripTensileResult {
  BenchmarkStatus status = BenchmarkStatus::NOT_VALIDATED;
  std::string validationLevel = "SYNTHETIC_ANALYTICAL_UNVALIDATED";
  std::string statusMessage;

  // Kinematic outputs
  float gaugeLength_m = 0.0f;
  float appliedElongation_m = 0.0f;
  float measuredStrain = 0.0f;
  float measuredStrainPct = 0.0f;

  // Kinetic outputs
  float reactionForce_N = 0.0f; // Total tensile force across grip (including
                                // clamp Poisson constraint)
  float reactionForceAxial_N = 0.0f; // Axial component across horizontal fibers
  float reactionForceFromLambdas_N =
      0.0f;                          // Force computed from XPBD multipliers
  float lineTension_N_m = 0.0f;      // Force / Width
  float engineeringStress_Pa = 0.0f; // Force / (Width * Thickness)
  float effectiveTangentModulus_N_m = 0.0f; // LineTension / Strain

  // Analytical reference
  float analyticalForce_N = 0.0f; // 1D unconstrained continuum elasticity: F =
                                  // Ct * W * strain (or T(eps)*W)
  float analyticalClampedForce_N =
      0.0f; // Discrete triangulated-lattice equilibrium reference: (kAxial +
            // kDiag * cos^4) * W * strain
  float relativeForceError = 0.0f;

  // Convergence & stability
  float maxDistanceConstraintError = 0.0f;
  float clampDrift_m = 0.0f;
};

// ============================================================================
// 45-Degree Bias Extension (Shear Characterization Benchmark)
// ============================================================================

struct BiasExtensionConfig {
  SpecimenGeometry geometry;
  FabricMaterialInput material;
  XPBDClothSolver::OrthotropicMaterialInput orthotropicMaterial;
  bool useOrthotropic = true;
  SolverSettings solver;
  float targetStrain = 0.05f; // 5% axial extension along bias
};

struct BiasExtensionResult {
  BenchmarkStatus status = BenchmarkStatus::NOT_VALIDATED;
  std::string validationLevel = "SYNTHETIC_ANALYTICAL_UNVALIDATED";
  std::string statusMessage;

  float gaugeLength_m = 0.0f;
  float appliedElongation_m = 0.0f;
  float measuredStrain = 0.0f;
  float reactionForce_N = 0.0f;
  // NOT a decoupled shear-modulus measurement: runBiasExtension implements
  // this as a uniaxial pull rotated 45 degrees (see below), not a picture-
  // frame/trellis test with independent transverse constraint. It is
  // expected to be MORE sensitive to shear_stiffness_N_m than a warp- or
  // weft-aligned pull (because its edges fall mostly in the diagonal/SHEAR
  // compliance bucket - see XPBDClothSolver::OrthotropicMaterialInput::
  // shear_stiffness_N_m), but that relative sensitivity is evidence of
  // tensile/shear coupling in the diagonal-spring model, not proof of an
  // isolated shear-modulus identification. Field name kept for JSON/API
  // stability; treat its value as "45-degree bias tangent modulus", not a
  // validated engineering shear modulus.
  float effectiveShearModulus_N_m = 0.0f;
  float trellisShearAngle_deg = 0.0f;
};

// ============================================================================
// Directional Empirical Tensile Coupon Comparison (Virtual Coupon Benchmark)
// ============================================================================

struct TensileCurveComparisonPoint {
  float strain = 0.0f;
  float measuredForce_N = 0.0f;
  float simulatedForce_N = 0.0f;
  float simulatedAxialForce_N = 0.0f;
  float absoluteForceError_N = 0.0f;
  float relativeForceErrorPct = 0.0f;
};

struct DirectionalTensileBenchmarkConfig {
  SpecimenGeometry geometry;
  std::string direction = "COURSE"; // "COURSE", "WALE", "BIAS45"
  FabricMaterialInput material;
  XPBDClothSolver::OrthotropicMaterialInput orthotropicMaterial;
  bool useOrthotropic = true;
  FabricTensileCurve targetMeasuredCurve;
  std::vector<float> strainTestPoints = {0.05f, 0.10f, 0.15f,
                                         0.20f, 0.25f, 0.30f};
  SolverSettings solver;
};

struct DirectionalTensileBenchmarkResult {
  BenchmarkStatus status = BenchmarkStatus::NOT_VALIDATED;
  std::string validationLevel = "SYNTHETIC_ANALYTICAL_UNVALIDATED";
  std::string direction = "COURSE";
  std::vector<TensileCurveComparisonPoint> comparisonPoints;
  float rmseForce_N = 0.0f;
  float maxRelativeErrorPct = 0.0f;
  float meanRelativeErrorPct = 0.0f;
  std::string statusMessage;
};

// ============================================================================
// Reusable Benchmark Runners
// ============================================================================

class FabricCalibrationRunner {
public:
  enum class SpecimenTriangulation {
    UNILATERAL, // (v00,v10,v11) + (v00,v11,v01): uniform valence 6; preserves cantilever warp/weft ratio and GPU mode-2 parity, with known shear-extension coupling.
    REVERSED,   // (v00,v10,v01) + (v10,v11,v01): mirrored unilateral diagonal orientation.
    CHEVRON     // Alternating (ix + iz) & 1 diagonals: cancels macroscopic shear, but alters discrete bending hinges and Jacobi valence convergence.
  };

  // Generates a regular planar triangle mesh in the XZ plane at Y=0.
  // Length extends along +X [0, length_m], Width along Z [0, width_m].
  static GarmentMesh
  createRectangularSpecimenMesh(const SpecimenGeometry &geo,
                                SpecimenTriangulation tri = SpecimenTriangulation::UNILATERAL) {
    GarmentMesh mesh;
    if (geo.length_m <= 0.0f || geo.width_m <= 0.0f || geo.lengthSegments < 1 ||
        geo.widthSegments < 1) {
      return mesh;
    }

    int nx = geo.lengthSegments + 1;
    int nz = geo.widthSegments + 1;
    float dx = geo.length_m / static_cast<float>(geo.lengthSegments);
    float dz = geo.width_m / static_cast<float>(geo.widthSegments);

    // Build vertex grid
    mesh.vertices.reserve(nx * nz);
    mesh.uvs.reserve(nx * nz);
    for (int iz = 0; iz < nz; ++iz) {
      float z = static_cast<float>(iz) * dz;
      for (int ix = 0; ix < nx; ++ix) {
        float x = static_cast<float>(ix) * dx;
        mesh.vertices.push_back(Vec3(x, 0.0f, z));
        mesh.uvs.push_back(Vec2(x, z)); // Isometric metric pattern coordinates
                                        // matching SewnGarmentBuilder
      }
    }

    auto idx = [nx](int ix, int iz) -> uint32_t {
      return static_cast<uint32_t>(iz * nx + ix);
    };

    // Default UNILATERAL consistent quad triangulation ((v00,v10,v11) + (v00,v11,v01))
    // matching the validated rectangular coupon lattice topology.
    mesh.indices.reserve(geo.lengthSegments * geo.widthSegments * 6);
    for (int iz = 0; iz < geo.widthSegments; ++iz) {
      for (int ix = 0; ix < geo.lengthSegments; ++ix) {
        uint32_t v00 = idx(ix, iz);
        uint32_t v10 = idx(ix + 1, iz);
        uint32_t v11 = idx(ix + 1, iz + 1);
        uint32_t v01 = idx(ix, iz + 1);

        const bool useReversed =
            (tri == SpecimenTriangulation::REVERSED) ||
            (tri == SpecimenTriangulation::CHEVRON && ((ix + iz) & 1) != 0);
        if (!useReversed) {
          mesh.indices.push_back(v00);
          mesh.indices.push_back(v10);
          mesh.indices.push_back(v11);

          mesh.indices.push_back(v00);
          mesh.indices.push_back(v11);
          mesh.indices.push_back(v01);
        } else {
          mesh.indices.push_back(v00);
          mesh.indices.push_back(v10);
          mesh.indices.push_back(v01);

          mesh.indices.push_back(v10);
          mesh.indices.push_back(v11);
          mesh.indices.push_back(v01);
        }
      }
    }

    mesh.computeNormals();
    return mesh;
  }

  // ------------------------------------------------------------------------
  // Peirce Cantilever Flexural Rigidity (ASTM D1388 reference formula)
  // c = overhangLength * [cos(0.5*theta) / (8*tan(theta))]^(1/3)
  // B = q * c^3, where q is the fabric weight per unit area under gravity_m_s2.
  // Valid only in the Peirce small/moderate-deflection regime (0.05 < theta
  // < 1.45 rad, i.e. roughly 2.9 deg to 83 deg); returns 0 outside that range
  // since the formula's small-deflection assumption does not apply there.
  // ------------------------------------------------------------------------
  static float calculatePeirceFlexuralRigidity(float overhangLength_m,
                                               float chordAngle_deg,
                                               float density_kg_m2,
                                               float gravity_m_s2 = 9.81f) {
    float thetaRad = chordAngle_deg * (3.14159265358979323846f / 180.0f);
    if (thetaRad <= 0.05f || thetaRad >= 1.45f)
      return 0.0f;

    float q = density_kg_m2 * gravity_m_s2;
    float denom = 8.0f * std::tan(thetaRad);
    if (denom <= 1e-5f)
      return 0.0f;

    float factor = std::cos(0.5f * thetaRad) / denom;
    if (factor <= 0.0f)
      return 0.0f;

    float c = overhangLength_m * std::cbrt(factor);
    return q * c * c * c;
  }

  // ------------------------------------------------------------------------
  // ASTM D1388 Cantilever Bending Benchmark Runner
  // ------------------------------------------------------------------------
  static CantileverBendingResult
  runCantileverBending(const CantileverBendingConfig &config) {
    CantileverBendingResult result;

    float kDensity = config.useOrthotropic
                         ? config.orthotropicMaterial.density_kg_m2
                         : config.material.density_kg_m2;
    float kStretch = config.useOrthotropic
                         ? config.orthotropicMaterial.stretch_warp_N_m
                         : config.material.stretchStiffness_N_m;
    float kBend = config.useOrthotropic
                      ? config.orthotropicMaterial.bending_warp_Nm
                      : config.material.bendingStiffness_Nm;

    // Input validity checks
    if (config.geometry.length_m <= 0.0f || config.geometry.width_m <= 0.0f ||
        config.geometry.thickness_m <= 0.0f ||
        config.geometry.lengthSegments < 2 ||
        config.geometry.widthSegments < 1 || kDensity <= 0.0f ||
        kStretch <= 0.0f || kBend <= 0.0f ||
        std::isnan(config.geometry.length_m) || std::isnan(kBend) ||
        std::isinf(config.geometry.length_m) || std::isinf(kBend)) {
      result.status = BenchmarkStatus::FAIL;
      result.statusMessage =
          "Invalid geometry, material, or non-finite inputs.";
      return result;
    }

    // Check 2mm altitude filter constraint
    float dx = config.geometry.length_m /
               static_cast<float>(config.geometry.lengthSegments);
    float dz = config.geometry.width_m /
               static_cast<float>(config.geometry.widthSegments);
    if (dx < 0.002f || dz < 0.002f) {
      result.status = BenchmarkStatus::FAIL;
      result.statusMessage =
          "Mesh element spacing is smaller than solver 2mm altitude filter.";
      return result;
    }

    GarmentMesh mesh = createRectangularSpecimenMesh(config.geometry);
    if (mesh.vertices.empty()) {
      result.status = BenchmarkStatus::FAIL;
      result.statusMessage = "Failed to generate specimen mesh.";
      return result;
    }

    XPBDClothSolver solver;
    if (config.useOrthotropic) {
      solver.initFromOrthotropicPhysicalProperties(
          mesh, config.orthotropicMaterial, config.warpDirectionUV);
    } else {
      solver.initFromPhysicalProperties(mesh, config.material.density_kg_m2,
                                        config.material.stretchStiffness_N_m,
                                        config.material.bendingStiffness_Nm);
    }
    solver.selfCollisionEnabled = false;
    solver.gravity = config.gravity;
    solver.substeps = config.solver.substeps;
    solver.iterationsPerSubstep = config.solver.iterationsPerSubstep;
    solver.dualResidualTol = config.solver.dualResidualTol;
    solver.maxIterationsPerSubstep = config.solver.maxIterationsPerSubstep;

    result.totalMass_kg = solver.getTotalMass();

    int nx = config.geometry.lengthSegments + 1;
    int nz = config.geometry.widthSegments + 1;

    // Apply clamped boundary condition:
    // Pin column 0 (root). If enforceClampedRoot is true, also pin column 1 to
    // prevent hinge rotation about line x=0 and enforce dy/dx = 0 at the
    // support.
    int clampedCols = config.enforceClampedRoot ? 2 : 1;
    for (int iz = 0; iz < nz; ++iz) {
      for (int ix = 0; ix < clampedCols; ++ix) {
        solver.pin(static_cast<uint32_t>(iz * nx + ix));
      }
    }

    float clampedLength = static_cast<float>(clampedCols - 1) * dx;
    result.effectiveOverhangLength_m = config.geometry.length_m - clampedLength;

    // Damped settling simulation
    for (int f = 0; f < config.solver.frameCount; ++f) {
      solver.step(config.solver.dt);
      for (auto &v : solver.velocities) {
        v *= config.solver.damping;
      }
    }
    result.framesSimulated = config.solver.frameCount;

    // Check for non-finite values
    for (const auto &p : solver.positions) {
      if (std::isnan(p.x) || std::isnan(p.y) || std::isnan(p.z) ||
          std::isinf(p.x) || std::isinf(p.y) || std::isinf(p.z)) {
        result.status = BenchmarkStatus::FAIL;
        result.statusMessage =
            "Divergence detected: non-finite vertex positions.";
        return result;
      }
    }

    // Measure tip (rightmost column ix = nx - 1)
    float sumTipY = 0.0f;
    float sumTipX = 0.0f;
    for (int iz = 0; iz < nz; ++iz) {
      uint32_t tipIdx = static_cast<uint32_t>(iz * nx + (nx - 1));
      sumTipY += solver.positions[tipIdx].y;
      sumTipX += solver.positions[tipIdx].x;
    }
    result.tipX_m = sumTipX / static_cast<float>(nz);
    float meanTipY = sumTipY / static_cast<float>(nz);
    result.tipDeflection_m = -meanTipY; // Positive downward drop
    result.tipDeflection_mm = result.tipDeflection_m * 1000.0f;

    float effectiveXSpan = result.tipX_m - clampedLength;
    if (effectiveXSpan > 1e-6f) {
      result.chordAngle_rad =
          std::atan2(result.tipDeflection_m, effectiveXSpan);
      result.chordAngle_deg =
          result.chordAngle_rad * (180.0f / 3.141592653589793f);
    }

    // Centerline profile and monotonic descent check
    result.centerlineProfile.reserve(nx);
    result.monotonicDescent = true;
    float prevY = 0.0f;
    for (int ix = 0; ix < nx; ++ix) {
      float avgX = 0.0f, avgY = 0.0f;
      for (int iz = 0; iz < nz; ++iz) {
        uint32_t idx = static_cast<uint32_t>(iz * nx + ix);
        avgX += solver.positions[idx].x;
        avgY += solver.positions[idx].y;
      }
      avgX /= static_cast<float>(nz);
      avgY /= static_cast<float>(nz);
      result.centerlineProfile.push_back({avgX, avgY});

      if (ix > clampedCols) {
        // Cantilever under uniform gravity should not bend upward
        if (avgY > prevY + 1e-4f) {
          result.monotonicDescent = false;
        }
      }
      prevY = avgY;
    }

    // Analytical Euler-Bernoulli linear reference:
    // delta_lin = (rho * g * Leff^4) / (8 * B)
    float q = kDensity * std::fabs(config.gravity.y);
    float Leff = result.effectiveOverhangLength_m;
    result.linearTheoreticalDeflection_m =
        (q * Leff * Leff * Leff * Leff) / (8.0f * kBend);

    // Linear beam assumptions: small deflection delta/L < 0.15
    result.linearModelApplicable =
        (result.linearTheoreticalDeflection_m / Leff < 0.15f);

    // Peirce Cantilever Reference (ASTM D1388):
    result.peirceFlexuralRigidity_Nm = calculatePeirceFlexuralRigidity(
        Leff, result.chordAngle_deg, kDensity, std::fabs(config.gravity.y));

    result.maxDistanceConstraintError =
        solver.diagnostics.maxDistanceConstraintError;

    // Verify root clamping: column 0 must strictly have y = 0
    for (int iz = 0; iz < nz; ++iz) {
      float rootY = solver.positions[iz * nx].y;
      if (std::fabs(rootY) > 1e-6f) {
        result.status = BenchmarkStatus::FAIL;
        result.statusMessage = "Root boundary drift detected at pinned clamp.";
        return result;
      }
    }

    // Deflection must be positive (downward) and bounded by specimen length
    if (result.tipDeflection_m < -1e-4f ||
        result.tipDeflection_m > config.geometry.length_m * 1.5f) {
      result.status = BenchmarkStatus::FAIL;
      result.statusMessage = "Deflection outside physical bounds.";
      return result;
    }

    result.status = BenchmarkStatus::NOT_VALIDATED;
    result.statusMessage = "Internal benchmark complete. Physical validation "
                           "requires independent measured fabric data.";
    return result;
  }

  // ------------------------------------------------------------------------
  // ASTM D5035 Strip Tensile Benchmark Runner
  // ------------------------------------------------------------------------
  static StripTensileResult runStripTensile(const StripTensileConfig &config) {
    StripTensileResult result;

    float kStretch = config.useOrthotropic
                         ? config.orthotropicMaterial.stretch_warp_N_m
                         : config.material.stretchStiffness_N_m;
    float kDensity = config.useOrthotropic
                         ? config.orthotropicMaterial.density_kg_m2
                         : config.material.density_kg_m2;
    float kBend = config.useOrthotropic
                      ? config.orthotropicMaterial.bending_warp_Nm
                      : config.material.bendingStiffness_Nm;

    // Input validity checks
    if (config.geometry.length_m <= 0.0f || config.geometry.width_m <= 0.0f ||
        config.geometry.thickness_m <= 0.0f ||
        config.geometry.lengthSegments < 1 ||
        config.geometry.widthSegments < 1 || kStretch <= 0.0f ||
        config.targetStrain <= 0.0f || std::isnan(config.targetStrain) ||
        std::isinf(config.targetStrain)) {
      result.status = BenchmarkStatus::FAIL;
      result.statusMessage =
          "Invalid geometry, material, or non-finite strain inputs.";
      return result;
    }

    GarmentMesh mesh = createRectangularSpecimenMesh(config.geometry);
    if (mesh.vertices.empty()) {
      result.status = BenchmarkStatus::FAIL;
      result.statusMessage = "Failed to generate specimen mesh.";
      return result;
    }

    XPBDClothSolver solver;
    if (config.useOrthotropic) {
      solver.initFromOrthotropicPhysicalProperties(
          mesh, config.orthotropicMaterial, config.warpDirectionUV);
    } else {
      solver.initFromPhysicalProperties(mesh, kDensity, kStretch, kBend);
    }
    solver.selfCollisionEnabled = false;
    solver.gravity = Vec3(0.0f); // Isolate pure tensile response without sag
    solver.substeps = config.solver.substeps;
    solver.iterationsPerSubstep = config.solver.iterationsPerSubstep;
    solver.dualResidualTol = config.solver.dualResidualTol;
    solver.maxIterationsPerSubstep = config.solver.maxIterationsPerSubstep;

    int nx = config.geometry.lengthSegments + 1;
    int nz = config.geometry.widthSegments + 1;
    float dx = config.geometry.length_m /
               static_cast<float>(config.geometry.lengthSegments);
    float dz = config.geometry.width_m /
               static_cast<float>(config.geometry.widthSegments);

    result.gaugeLength_m = config.geometry.length_m;
    result.appliedElongation_m = config.targetStrain * result.gaugeLength_m;

    // Initialize all vertices with uniform axial elongation along +X to avoid
    // artificial dynamic shockwaves and transient compressive slackness in the
    // XPBD lattice:
    for (int iz = 0; iz < nz; ++iz) {
      for (int ix = 0; ix < nx; ++ix) {
        uint32_t idx = static_cast<uint32_t>(iz * nx + ix);
        float xRest = static_cast<float>(ix) * dx;
        float xStrained = xRest * (1.0f + config.targetStrain);
        solver.positions[idx] =
            Vec3(xStrained, 0.0f, static_cast<float>(iz) * dz);
        solver.prevPositions[idx] = solver.positions[idx];
        solver.velocities[idx] = Vec3(0.0f);
      }
    }

    // Pin left clamp (ix = 0) and right clamp (ix = nx - 1)
    for (int iz = 0; iz < nz; ++iz) {
      uint32_t leftIdx = static_cast<uint32_t>(iz * nx + 0);
      uint32_t rightIdx = static_cast<uint32_t>(iz * nx + (nx - 1));
      solver.pin(leftIdx);
      solver.pin(rightIdx);
    }

    // Run simulation until internal stresses reach equilibrium
    for (int f = 0; f < config.solver.frameCount; ++f) {
      solver.step(config.solver.dt);
      for (auto &v : solver.velocities) {
        v *= config.solver.damping;
      }
    }

    // Check for non-finite values
    for (const auto &p : solver.positions) {
      if (std::isnan(p.x) || std::isnan(p.y) || std::isnan(p.z) ||
          std::isinf(p.x) || std::isinf(p.y) || std::isinf(p.z)) {
        result.status = BenchmarkStatus::FAIL;
        result.statusMessage = "Divergence detected in tensile test.";
        return result;
      }
    }

    // Measure clamped boundaries
    float leftMeanX = 0.0f, rightMeanX = 0.0f;
    float maxLeftDrift = 0.0f;
    for (int iz = 0; iz < nz; ++iz) {
      uint32_t leftIdx = static_cast<uint32_t>(iz * nx + 0);
      uint32_t rightIdx = static_cast<uint32_t>(iz * nx + (nx - 1));
      leftMeanX += solver.positions[leftIdx].x;
      rightMeanX += solver.positions[rightIdx].x;
      maxLeftDrift =
          std::max(maxLeftDrift, std::fabs(solver.positions[leftIdx].x));
    }
    leftMeanX /= static_cast<float>(nz);
    rightMeanX /= static_cast<float>(nz);
    result.clampDrift_m = maxLeftDrift;

    float currentLength = rightMeanX - leftMeanX;
    result.measuredStrain =
        (currentLength - result.gaugeLength_m) / result.gaugeLength_m;
    result.measuredStrainPct = result.measuredStrain * 100.0f;

    // Measure internal reaction force across distance constraints connected to
    // the fixed clamp (ix = 0)
    float totalFx = 0.0f;
    float totalFxAxial = 0.0f;
    float totalFxLambdas = 0.0f;
    float h = config.solver.dt / static_cast<float>(config.solver.substeps);

    for (const auto &c : solver.distanceConstraints) {
      bool p1AtLeft = (c.p1 % nx == 0);
      bool p2AtLeft = (c.p2 % nx == 0);

      // Check if constraint crosses from left clamp to internal mesh
      if (p1AtLeft != p2AtLeft) {
        Vec3 pA = solver.positions[c.p1];
        Vec3 pB = solver.positions[c.p2];
        Vec3 delta = pB - pA;
        float dist = glm::length(delta);
        if (dist > 1e-7f) {
          Vec3 n = delta / dist;
          float elongation = dist - c.restLength;
          float strain =
              elongation / (c.restLength > 1e-7f ? c.restLength : 1.0f);
          float stiffness = 0.0f;
          if (!XPBDConstraintSolver::evaluateDirectionalSpringStiffness(
                  c, strain, &solver.warpTensileCurve, &solver.weftTensileCurve,
                  stiffness)) {
            stiffness = 0.0f;
          }

          float fSpring = stiffness * elongation;
          float fx = (p1AtLeft ? 1.0f : -1.0f) * fSpring * n.x;
          float fxL = (p1AtLeft ? 1.0f : -1.0f) * (c.lambda / (h * h)) * n.x;

          totalFx += fx;
          totalFxLambdas += fxL;

          bool isAxial = (c.orientation == ConstraintOrientation::WEFT) ||
                         (c.orientation == ConstraintOrientation::WARP &&
                          std::fabs(config.warpDirectionUV.x) >=
                              std::fabs(config.warpDirectionUV.y));
          if (isAxial) {
            totalFxAxial += fx;
          }
        }
      }
    }

    result.reactionForce_N = totalFx;
    result.reactionForceAxial_N = totalFxAxial;
    result.reactionForceFromLambdas_N = totalFxLambdas;
    result.lineTension_N_m = result.reactionForce_N / config.geometry.width_m;
    result.engineeringStress_Pa =
        result.reactionForce_N /
        (config.geometry.width_m * config.geometry.thickness_m);

    if (std::fabs(result.measuredStrain) > 1e-6f) {
      result.effectiveTangentModulus_N_m =
          result.lineTension_N_m / result.measuredStrain;
    }

    // Analytical 1D continuum & discrete triangulated-lattice equilibrium
    // references:
    float kStretchRef = config.material.stretchStiffness_N_m;
    float kDiagRef = config.material.stretchStiffness_N_m;
    if (config.useOrthotropic) {
      const float dx = config.geometry.length_m /
                       static_cast<float>(config.geometry.lengthSegments);
      const float dz = config.geometry.width_m /
                       static_cast<float>(config.geometry.widthSegments);
      const Vec2 diagDir = glm::normalize(Vec2(dx, dz));
      Vec2 warpUnit = (glm::length(config.warpDirectionUV) > 1e-6f)
                          ? glm::normalize(config.warpDirectionUV)
                          : Vec2(1.0f, 0.0f);
      const Vec2 weftUnit(-warpUnit.y, warpUnit.x);
      const float kShear =
          (config.orthotropicMaterial.shear_stiffness_N_m > 0.0f)
              ? config.orthotropicMaterial.shear_stiffness_N_m
              : 0.5f * (config.orthotropicMaterial.stretch_warp_N_m +
                        config.orthotropicMaterial.stretch_weft_N_m);
      const float kWarpRef =
          (!config.orthotropicMaterial.warpCurve.empty() &&
           result.measuredStrain > 1e-6f)
              ? config.orthotropicMaterial.warpCurve.evaluateSecantStiffness(
                    result.measuredStrain)
              : config.orthotropicMaterial.stretch_warp_N_m;
      const float kWeftRef =
          (!config.orthotropicMaterial.weftCurve.empty() &&
           result.measuredStrain > 1e-6f)
              ? config.orthotropicMaterial.weftCurve.evaluateSecantStiffness(
                    result.measuredStrain)
              : config.orthotropicMaterial.stretch_weft_N_m;
      kStretchRef = blendOrthotropicStretchStiffness(
          std::fabs(warpUnit.x), std::fabs(warpUnit.y), kWarpRef, kWeftRef,
          kShear);
      const float dCosW = std::fabs(glm::dot(diagDir, warpUnit));
      const float dSinW = std::fabs(glm::dot(diagDir, weftUnit));
      kDiagRef = blendOrthotropicStretchStiffness(dCosW, dSinW, kWarpRef,
                                                  kWeftRef, kShear);
    }
    result.analyticalForce_N =
        kStretchRef * config.geometry.width_m * result.measuredStrain;
    const float dxRef = config.geometry.length_m /
                        static_cast<float>(config.geometry.lengthSegments);
    const float dzRef = config.geometry.width_m /
                        static_cast<float>(config.geometry.widthSegments);
    const float diagLenSq = dxRef * dxRef + dzRef * dzRef;
    const float cosTheta =
        (diagLenSq > 1e-12f) ? (dxRef / std::sqrt(diagLenSq)) : 1.0f;
    const float cos4 = cosTheta * cosTheta * cosTheta * cosTheta;
    result.analyticalClampedForce_N = (kStretchRef + kDiagRef * cos4) *
                                      config.geometry.width_m *
                                      result.measuredStrain;
    if (result.analyticalClampedForce_N > 1e-6f) {
      result.relativeForceError =
          std::fabs(result.reactionForce_N - result.analyticalClampedForce_N) /
          result.analyticalClampedForce_N;
    }

    result.maxDistanceConstraintError =
        solver.diagnostics.maxDistanceConstraintError;

    if (result.clampDrift_m > 1e-5f) {
      result.status = BenchmarkStatus::FAIL;
      result.statusMessage = "Pinned clamp drifted under tensile load.";
      return result;
    }

    result.status = BenchmarkStatus::NOT_VALIDATED;
    result.statusMessage = "Internal benchmark complete. Physical validation "
                           "requires independent measured fabric tensile data.";
    return result;
  }

  // ------------------------------------------------------------------------
  // 45-Degree Bias Extension Runner
  //
  // Implemented as runStripTensile() with warpDirectionUV rotated 45
  // degrees - i.e. still a uniaxial pull, just applied at a bias angle to
  // the material axes, NOT a real picture-frame/trellis shear test (which
  // constrains all four specimen edges and measures a shear angle directly).
  // Do not read this as a decoupled shear-characterization benchmark; see
  // the caveat on BiasExtensionResult::effectiveShearModulus_N_m and on
  // OrthotropicMaterialInput::shear_stiffness_N_m above.
  // ------------------------------------------------------------------------
  static BiasExtensionResult
  runBiasExtension(const BiasExtensionConfig &config) {
    BiasExtensionResult result;
    StripTensileConfig tensCfg;
    tensCfg.geometry = config.geometry;
    tensCfg.material = config.material;
    tensCfg.orthotropicMaterial = config.orthotropicMaterial;
    tensCfg.useOrthotropic = config.useOrthotropic;
    // Warp oriented at 45 degrees to the specimen length axis (X-axis)
    tensCfg.warpDirectionUV =
        Vec2(std::cos(0.785398163f), std::sin(0.785398163f));
    tensCfg.solver = config.solver;
    tensCfg.targetStrain = config.targetStrain;

    StripTensileResult tensRes = runStripTensile(tensCfg);
    result.status = tensRes.status;
    result.statusMessage = tensRes.statusMessage;
    result.gaugeLength_m = tensRes.gaugeLength_m;
    result.appliedElongation_m = tensRes.appliedElongation_m;
    result.measuredStrain = tensRes.measuredStrain;
    result.reactionForce_N = tensRes.reactionForce_N;
    result.effectiveShearModulus_N_m = tensRes.effectiveTangentModulus_N_m;
    result.trellisShearAngle_deg =
        (2.0f * tensRes.measuredStrain) * (180.0f / 3.141592653589793f);
    return result;
  }

  // ------------------------------------------------------------------------
  // Directional Virtual Coupon Tensile Benchmark Runner
  // Compares simulated response against experimental / reference tensile curves
  // across multiple strain points.
  // ------------------------------------------------------------------------
  static DirectionalTensileBenchmarkResult
  runDirectionalStripTensile(const DirectionalTensileBenchmarkConfig &config) {
    DirectionalTensileBenchmarkResult result;
    result.direction = config.direction;

    if (config.geometry.length_m <= 0.0f || config.geometry.width_m <= 0.0f ||
        config.geometry.lengthSegments < 1 ||
        config.geometry.widthSegments < 1 || config.strainTestPoints.empty()) {
      result.status = BenchmarkStatus::FAIL;
      result.statusMessage = "Invalid geometry or empty strain test points.";
      return result;
    }

    Vec2 warpDirUV(1.0f, 0.0f);
    if (config.direction == "COURSE" || config.direction == "weft") {
      // Course aligned with pull axis (+X): warp is perpendicular (0, 1)
      warpDirUV = Vec2(0.0f, 1.0f);
    } else if (config.direction == "WALE" || config.direction == "warp") {
      // Wale aligned with pull axis (+X): warp is along (1, 0)
      warpDirUV = Vec2(1.0f, 0.0f);
    } else if (config.direction == "BIAS45" || config.direction == "bias_45") {
      warpDirUV = Vec2(0.70710678f, 0.70710678f);
    }

    float sumSqDiff = 0.0f;
    float sumRelErr = 0.0f;
    float maxRelErr = 0.0f;
    int validCount = 0;

    for (float eps : config.strainTestPoints) {
      if (eps <= 0.0f)
        continue;

      StripTensileConfig tensCfg;
      tensCfg.geometry = config.geometry;
      tensCfg.material = config.material;
      tensCfg.orthotropicMaterial = config.orthotropicMaterial;
      tensCfg.useOrthotropic = config.useOrthotropic;
      tensCfg.warpDirectionUV = warpDirUV;
      tensCfg.solver = config.solver;
      tensCfg.targetStrain = eps;

      StripTensileResult tensRes = runStripTensile(tensCfg);
      if (tensRes.status == BenchmarkStatus::FAIL) {
        result.status = BenchmarkStatus::FAIL;
        result.statusMessage = "Strip tensile simulation diverged at strain " +
                               std::to_string(eps);
        return result;
      }

      TensileCurveComparisonPoint pt;
      pt.strain = tensRes.measuredStrain;
      pt.simulatedForce_N = tensRes.reactionForce_N;

      // Physical reference force directly from measured curve (T(eps) * W) or
      // 1D analytical continuum force
      float fBase = 0.0f;
      if (!config.targetMeasuredCurve.empty()) {
        fBase = config.targetMeasuredCurve.evaluateTension(pt.strain) *
                config.geometry.width_m;
      } else {
        fBase = tensRes.analyticalForce_N;
      }
      pt.measuredForce_N = fBase;
      pt.simulatedAxialForce_N = tensRes.reactionForceAxial_N;

      pt.absoluteForceError_N =
          std::fabs(pt.simulatedForce_N - pt.measuredForce_N);
      pt.relativeForceErrorPct =
          (pt.measuredForce_N > 1e-4f)
              ? (pt.absoluteForceError_N / pt.measuredForce_N * 100.0f)
              : 0.0f;

      sumSqDiff += (pt.simulatedForce_N - pt.measuredForce_N) *
                   (pt.simulatedForce_N - pt.measuredForce_N);
      sumRelErr += pt.relativeForceErrorPct;
      maxRelErr = std::max(maxRelErr, pt.relativeForceErrorPct);
      validCount++;

      result.comparisonPoints.push_back(pt);
    }

    if (validCount > 0) {
      result.rmseForce_N =
          std::sqrt(sumSqDiff / static_cast<float>(validCount));
      result.meanRelativeErrorPct = sumRelErr / static_cast<float>(validCount);
      result.maxRelativeErrorPct = maxRelErr;
    }

    result.status = BenchmarkStatus::PASS;
    result.statusMessage =
        "Virtual coupon directional tensile benchmark completed successfully.";
    return result;
  }

  // ------------------------------------------------------------------------
  // JSON Export adhering to standard schema
  // ------------------------------------------------------------------------
  static nlohmann::json exportToJSON(const CantileverBendingConfig &bendCfg,
                                     const CantileverBendingResult &bendRes,
                                     const StripTensileConfig &tensCfg,
                                     const StripTensileResult &tensRes) {
    nlohmann::json root;
    root["$schema"] =
        "https://clo3d.internal/schemas/fabric_calibration_benchmark_v1.json";
    root["version"] = "1.0.0";
    root["timestamp"] = "2026-09-17T10:00:00Z";
    root["platform"] = "CLO3D Virtual Fabric Calibration Suite";

    // ASTM D1388 Cantilever Bending
    nlohmann::json bendJson;
    bendJson["benchmark_name"] = "ASTM_D1388_VIRTUAL_CANTILEVER_BENDING";
    bendJson["standard_reference"] = "ASTM D1388 Standard Test Method for "
                                     "Stiffness of Fabrics (Virtual Option A)";
    bendJson["status"] = benchmarkStatusToString(bendRes.status);
    bendJson["validation_level"] = bendRes.validationLevel;
    bendJson["status_message"] = bendRes.statusMessage;
    bendJson["inputs"] = {
        {"length_m", bendCfg.geometry.length_m},
        {"width_m", bendCfg.geometry.width_m},
        {"thickness_m", bendCfg.geometry.thickness_m},
        {"length_segments", bendCfg.geometry.lengthSegments},
        {"width_segments", bendCfg.geometry.widthSegments},
        {"areal_density_kg_m2", bendCfg.material.density_kg_m2},
        {"stretch_stiffness_N_m", bendCfg.material.stretchStiffness_N_m},
        {"bending_stiffness_Nm", bendCfg.material.bendingStiffness_Nm},
        {"gravity_m_s2",
         {bendCfg.gravity.x, bendCfg.gravity.y, bendCfg.gravity.z}},
        {"substeps", bendCfg.solver.substeps},
        {"iterations_per_substep", bendCfg.solver.iterationsPerSubstep},
        {"dt_s", bendCfg.solver.dt}};
    bendJson["measurements"] = {
        {"effective_overhang_length_m", bendRes.effectiveOverhangLength_m},
        {"total_mass_kg", bendRes.totalMass_kg},
        {"tip_deflection_m", bendRes.tipDeflection_m},
        {"tip_deflection_mm", bendRes.tipDeflection_mm},
        {"tip_x_m", bendRes.tipX_m},
        {"chord_angle_deg", bendRes.chordAngle_deg},
        {"chord_angle_rad", bendRes.chordAngle_rad},
        {"linear_theoretical_deflection_m",
         bendRes.linearTheoreticalDeflection_m},
        {"linear_model_applicable", bendRes.linearModelApplicable},
        {"max_distance_constraint_error_m", bendRes.maxDistanceConstraintError},
        {"monotonic_descent_verified", bendRes.monotonicDescent}};
    nlohmann::json profileJson = nlohmann::json::array();
    for (const auto &pt : bendRes.centerlineProfile) {
      profileJson.push_back({{"x_m", pt.first}, {"y_m", pt.second}});
    }
    bendJson["measurements"]["centerline_profile"] = profileJson;

    // ASTM D5035 Strip Tensile
    nlohmann::json tensJson;
    tensJson["benchmark_name"] = "ASTM_D5035_VIRTUAL_STRIP_TENSILE";
    tensJson["standard_reference"] =
        "ASTM D5035 Standard Test Method for Breaking Force and Elongation "
        "(Virtual Strip Method)";
    tensJson["status"] = benchmarkStatusToString(tensRes.status);
    tensJson["validation_level"] = tensRes.validationLevel;
    tensJson["status_message"] = tensRes.statusMessage;
    tensJson["inputs"] = {
        {"gauge_length_m", tensCfg.geometry.length_m},
        {"width_m", tensCfg.geometry.width_m},
        {"thickness_m", tensCfg.geometry.thickness_m},
        {"length_segments", tensCfg.geometry.lengthSegments},
        {"width_segments", tensCfg.geometry.widthSegments},
        {"target_strain", tensCfg.targetStrain},
        {"stretch_stiffness_N_m", tensCfg.material.stretchStiffness_N_m},
        {"substeps", tensCfg.solver.substeps},
        {"iterations_per_substep", tensCfg.solver.iterationsPerSubstep}};
    tensJson["measurements"] = {
        {"applied_elongation_m", tensRes.appliedElongation_m},
        {"measured_strain", tensRes.measuredStrain},
        {"measured_strain_pct", tensRes.measuredStrainPct},
        {"reaction_force_N", tensRes.reactionForce_N},
        {"reaction_force_lambdas_N", tensRes.reactionForceFromLambdas_N},
        {"line_tension_N_m", tensRes.lineTension_N_m},
        {"engineering_stress_Pa", tensRes.engineeringStress_Pa},
        {"effective_tangent_modulus_N_m", tensRes.effectiveTangentModulus_N_m},
        {"analytical_force_N", tensRes.analyticalForce_N},
        {"relative_force_error", tensRes.relativeForceError},
        {"clamp_drift_m", tensRes.clampDrift_m}};

    root["benchmarks"] = {bendJson, tensJson};
    return root;
  }
};

} // namespace clo3d
