#pragma once
#include "../garment/Material.h"
#include "../geometry/Mesh.h"
#include "../scene/BodySurfaceQuery.h"
#include "XPBDConstraints.h"
#include "XPBDMembrane.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace clo3d {

// A real, executable XPBD cloth solver: distance + bending constraints
// built from actual mesh topology (triangle edges and shared-edge
// triangle pairs), substepped semi-implicit Euler integration with
// gravity, and compliance-based constraint solving (see
// XPBDConstraints.h). This is the class that is actually instantiated and
// stepped by the desktop application's render loop — see
// apps/desktop/src/main.cpp. Previously (per audit/06_physics_audit.md)
// this correct XPBD math existed but was never instantiated anywhere;
// the reachable solver was a different, plain-PBD class that main.cpp
// also never called.
class XPBDClothSolver {
public:
  struct Diagnostics {
    int particleCount = 0;
    int distanceConstraintCount = 0;
    int warpConstraintCount = 0;
    int weftConstraintCount = 0;
    int shearConstraintCount = 0;
    int bendingConstraintCount = 0;
    int stepsExecuted = 0;
    float meanDistanceConstraintError = 0.0f;
    float maxDistanceConstraintError = 0.0f;
    bool converged = false;
    float lastMaxDualResidual = 0.0f;
    int lastIterationsExecuted = 0;
    uint64_t warmStartReuses = 0;
    uint64_t warmStartResets = 0;
  };

  std::vector<Vec3> positions;
  std::vector<Vec3> prevPositions;
  std::vector<Vec3> velocities;
  std::vector<float> invMass;
  std::vector<XPBDDistanceConstraintData> distanceConstraints;
  std::vector<XPBDBendingConstraintData> bendingConstraints;
  std::vector<XPBDSewingConstraintData> sewingConstraints;
  std::vector<XPBDAttachmentConstraintData>
      attachmentConstraints; // cloth-to-cloth attachments (empty by default)
  std::vector<XPBDTetherData>
      tethers; // long-range attachments (empty by default)
  // Stretch and shear per triangle instead of along the edges (XPBDMembrane.h;
  // empty by default). With membranes, only the distance constraints flagged in
  // springActive are solved; the others stay in the list as measured lengths.
  std::vector<XPBDMembraneData> membranes;
  std::vector<uint8_t> springActive; // per distance constraint; used with membranes only

  Vec3 gravity{0.0f, -9.81f, 0.0f};
  int substeps = 4;
  int iterationsPerSubstep = 6;

  // Self-collision: real spatial-hash broad phase + position-based
  // minimum-separation correction (see resolveSelfCollisions below).
  // Previously (audit/06_physics_audit.md §3) no self-collision existed
  // anywhere in the C++ physics tree at all.
  bool selfCollisionEnabled = true;
  float particleRadius =
      0.02f; // meters; minimum allowed particle separation = 2 * particleRadius

  // Optional per-substep callback (substepIndex, substepCount), invoked after
  // constraint projection and self-collision and before velocities are derived.
  // Used by body-collision and surface-attachment code.
  std::function<void(int, int)> substepHook;
  // Optional contact-constraint hooks (unset by default):
  // contactDetectHook(substep, substeps) runs once per substep after
  // prediction, contactSolveHook() after every constraint iteration, so
  // contacts are solved interleaved with the cloth constraints
  // (ClothTriangleCollision self-collision).
  std::function<void(int, int)> contactDetectHook;
  std::function<void()> contactSolveHook;
  bool contactSolveFirst =
      false; // true: contactSolveHook at the start of every iteration (before
             // stretch) instead of last

  // Bending gradient: false (default) = central finite differences
  // (solveBending); true = closed-form gradient of the same constraint
  // (solveBendingAnalytic), ~25x cheaper. See XPBDConstraints.h.
  bool analyticBendingGradient = false;

  // Opt-in dual-residual adaptive iteration stopping (disabled by default for
  // real-time parity). When dualResidualTol > 0 and maxIterationsPerSubstep >
  // iterationsPerSubstep, each substep runs additional Gauss-Seidel sweeps up
  // to maxIterationsPerSubstep until max_i(|C_i + (alpha_i / h^2) * lambda_i|)
  // <= dualResidualTol.
  float dualResidualTol = 0.0f;
  int maxIterationsPerSubstep = 0;

  // Opt-in validated primal-dual multiplier warm-starting across substeps and
  // steps (disabled by default: 0.0f reproduces exact cold-start XPBD). When
  // in (0, 1], multipliers persist with damping factor warmStartFactor after
  // validating constraint counts, rest-state fingerprint, and rescaling by
  // (h / prevH)^2 whenever dt or substeps change.
  float warmStartFactor = 0.0f;

  void resetWarmStart() {
    if (warmStartPrevH_ > 0.0f)
      ++diagnostics.warmStartResets;
    warmStartPrevH_ = 0.0f;
    warmStartDistCount_ = 0;
    warmStartBendCount_ = 0;
    warmStartSewCount_ = 0;
    warmStartAttachCount_ = 0;
    warmStartRestHash_ = 0;
    for (auto &c : distanceConstraints)
      c.lambda = 0.0f;
    for (auto &c : bendingConstraints)
      c.lambda = 0.0f;
    for (auto &c : sewingConstraints)
      c.lambda = 0.0f;
    for (auto &c : attachmentConstraints)
      c.lambda = 0.0f;
  }

  Diagnostics diagnostics;
  std::set<uint64_t> structurallyAdjacent; // pairs directly linked by a
                                           // distance/bending/sewing constraint

  // Directional Orthotropic Material Properties
  struct OrthotropicMaterialInput {
    std::string name = "Generic Orthotropic Fabric";
    float density_kg_m2 = 0.20f;
    float stretch_warp_N_m = 1000.0f; // Warp tensile stiffness C_t,warp
    float stretch_weft_N_m = 1000.0f; // Weft tensile stiffness C_t,weft
    // Compliance assigned to diagonal ("bias") mesh edges, i.e. edges whose
    // rest-pose UV direction falls more than 22.5 degrees from both the
    // warp and weft axes. This is NOT a decoupled shear modulus: a
    // diagonal distance constraint measures the length change of the
    // cell diagonal, which responds to axial (warp/weft) strain as well
    // as true shear. An independent derivation (unit cell, first order)
    // gives diagonal strain ~= warp_strain/2 under pure uniaxial warp
    // stretch, ~= shear_angle/2 under pure shear, and = strain under
    // pure equibiaxial stretch - i.e. under the biaxial/drape-dominated
    // deformation typical of garment simulation, this parameter is
    // maximally coupled to axial strain, not isolated to shear. Do not
    // treat calibration/sensitivity results for this parameter as an
    // identified physical shear modulus; see FabricCalibrationBenchmarks.h
    // ::runBiasExtension for the corresponding benchmark-side caveat, and
    // cpp/physics/tests/test_wave5_nonlinear_physics.cpp::
    // test_shear_tensile_coupling_measurement for a direct, measured
    // demonstration of this coupling. A true decoupled shear constraint
    // would need a material-frame, rotation-invariant shear measure
    // (e.g. a triangle-based Baraff-Witkin-style condition on the
    // deformed warp/weft edge directions) - not yet implemented.
    float shear_stiffness_N_m = 250.0f;
    float bending_warp_Nm =
        1e-4f; // Flexural rigidity resisting warp bending B_warp
    float bending_weft_Nm =
        1e-4f; // Flexural rigidity resisting weft bending B_weft
    FabricTensileCurve
        warpCurve; // Optional nonlinear warp tensile curve T(eps)
    FabricTensileCurve
        weftCurve; // Optional nonlinear weft tensile curve T(eps)
  };

  FabricTensileCurve warpTensileCurve;
  FabricTensileCurve weftTensileCurve;

  void setNonlinearTensileCurves(const FabricTensileCurve &warp,
                                 const FabricTensileCurve &weft) {
    warpTensileCurve = warp;
    weftTensileCurve = weft;
    resetWarmStart();
  }

  // Builds particles + constraints from real mesh topology: one
  // distance constraint per unique triangle edge, one bending
  // constraint per pair of triangles sharing an edge (using their
  // opposite vertices). distanceCompliance/bendingCompliance are in
  // XPBD units (m/N, i.e. inverse stiffness); 0 = perfectly rigid.
  void initFromMesh(const GarmentMesh &mesh, float distanceCompliance = 1e-7f,
                    float bendingCompliance = 1e-6f,
                    float particleMassKg = 0.01f) {
    resetWarmStart();
    ++adjVersion_;
    positions = mesh.vertices;
    prevPositions = mesh.vertices;
    velocities.assign(mesh.vertices.size(), Vec3(0.0f));
    invMass.assign(mesh.vertices.size(),
                   particleMassKg > 0.0f ? 1.0f / particleMassKg : 0.0f);
    diagnostics.particleCount = static_cast<int>(positions.size());
    distanceConstraints.clear();
    bendingConstraints.clear();
    sewingConstraints.clear();

    // Unique edges -> distance constraints. Also track which two
    // triangles (and their opposite vertex) share each edge, to build
    // bending constraints.
    struct EdgeKey {
      uint32_t a, b;
      bool operator<(const EdgeKey &o) const {
        if (a != o.a)
          return a < o.a;
        return b < o.b;
      }
    };
    struct EdgeInfo {
      std::vector<uint32_t>
          oppositeVerts; // opposite vertex per adjacent triangle
    };
    std::map<EdgeKey, EdgeInfo> edgeMap;

    auto addEdge = [&](uint32_t v0, uint32_t v1, uint32_t opposite) {
      EdgeKey key{std::min(v0, v1), std::max(v0, v1)};
      edgeMap[key].oppositeVerts.push_back(opposite);
    };

    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
      uint32_t i0 = mesh.indices[i], i1 = mesh.indices[i + 1],
               i2 = mesh.indices[i + 2];
      addEdge(i0, i1, i2);
      addEdge(i1, i2, i0);
      addEdge(i2, i0, i1);
    }

    for (const auto &[key, info] : edgeMap) {
      float restLength =
          glm::length(mesh.vertices[key.a] - mesh.vertices[key.b]);
      if (restLength < 1e-9f)
        continue; // degenerate edge, skip
      distanceConstraints.push_back(
          {key.a, key.b, restLength, distanceCompliance, 0.0f});
      structurallyAdjacent.insert(pairKey(key.a, key.b));

      if (info.oppositeVerts.size() == 2) {
        Vec3 e = mesh.vertices[key.b] - mesh.vertices[key.a];
        float eLen = glm::length(e);
        Vec3 n1 = glm::cross(e, mesh.vertices[info.oppositeVerts[0]] -
                                    mesh.vertices[key.a]);
        Vec3 n2 = glm::cross(
            mesh.vertices[info.oppositeVerts[1]] - mesh.vertices[key.a], e);
        float alt1 = glm::length(n1) / (eLen + 1e-9f);
        float alt2 = glm::length(n2) / (eLen + 1e-9f);
        if (alt1 >= 0.002f && alt2 >= 0.002f) {
          float restAngle = XPBDConstraintSolver::dihedralAngle(
              mesh.vertices[key.a], mesh.vertices[key.b],
              mesh.vertices[info.oppositeVerts[0]],
              mesh.vertices[info.oppositeVerts[1]]);
          bendingConstraints.push_back({key.a, key.b, info.oppositeVerts[0],
                                        info.oppositeVerts[1], restAngle,
                                        bendingCompliance, 0.0f});
        }
      }
    }
  }

  void projectOutsideBody(const BodySurfaceQuery &bodyQuery, float offset) {
    for (size_t i = 0; i < positions.size(); ++i) {
      if (i < invMass.size() && invMass[i] <= 0.0f)
        continue;
      auto &p = positions[i];
      Vec3 normal;
      const Vec3 surface = bodyQuery.closestPoint(p, normal);
      if (glm::dot(p - surface, normal) < offset) {
        p = surface + normal * offset;
        if (i < prevPositions.size())
          prevPositions[i] = p;
        if (i < velocities.size())
          velocities[i] = Vec3(0.0f);
      }
    }
  }

  // Garment support points: shoulder/collar vertices remain attached to the
  // avatar while the rest of the cloth responds to gravity and constraints.
  void pinVerticesAbove(float minimumY) {
    bool changed = false;
    for (size_t i = 0; i < positions.size(); ++i) {
      if (positions[i].y >= minimumY && i < invMass.size()) {
        if (invMass[i] != 0.0f) changed = true;
        invMass[i] = 0.0f;
        if (i < velocities.size())
          velocities[i] = Vec3(0.0f);
        if (i < prevPositions.size())
          prevPositions[i] = positions[i];
      }
    }
    if (changed) resetWarmStart();
  }

  // Initialize from directional orthotropic fabric properties:
  // - stretch_warp_N_m, stretch_weft_N_m, shear_stiffness_N_m
  // - bending_warp_Nm, bending_weft_Nm
  // Maps edges using mesh UV coordinates (with U -> warp, V -> weft).
  void initFromOrthotropicPhysicalProperties(
      const GarmentMesh &mesh, const OrthotropicMaterialInput &mat,
      const Vec2 &warpDirUV = Vec2(1.0f, 0.0f)) {
    resetWarmStart();
    ++adjVersion_;
    positions = mesh.vertices;
    prevPositions = mesh.vertices;
    velocities.assign(mesh.vertices.size(), Vec3(0.0f));
    distanceConstraints.clear();
    bendingConstraints.clear();
    sewingConstraints.clear();
    structurallyAdjacent.clear();

    diagnostics.warpConstraintCount = 0;
    diagnostics.weftConstraintCount = 0;
    diagnostics.shearConstraintCount = 0;

    Vec2 warpUnit = glm::length(warpDirUV) > 1e-6f ? glm::normalize(warpDirUV)
                                                   : Vec2(1.0f, 0.0f);
    Vec2 weftUnit = Vec2(-warpUnit.y, warpUnit.x); // Orthogonal in UV space

    // 1. Barycentric lumped mass from triangle areas
    std::vector<float> vertexMass(mesh.vertices.size(), 0.0f);
    struct TriInfo {
      float area;
    };
    std::vector<TriInfo> triInfos;
    triInfos.reserve(mesh.indices.size() / 3);

    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
      uint32_t i0 = mesh.indices[i], i1 = mesh.indices[i + 1],
               i2 = mesh.indices[i + 2];
      Vec3 v0 = mesh.vertices[i0], v1 = mesh.vertices[i1],
           v2 = mesh.vertices[i2];
      float area = 0.5f * glm::length(glm::cross(v1 - v0, v2 - v0));
      triInfos.push_back({area});

      float triMass = mat.density_kg_m2 * area;
      float perVertMass = triMass / 3.0f;
      vertexMass[i0] += perVertMass;
      vertexMass[i1] += perVertMass;
      vertexMass[i2] += perVertMass;
    }

    invMass.resize(mesh.vertices.size());
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
      float m = std::max(vertexMass[i], 1e-6f);
      invMass[i] = 1.0f / m;
    }

    // 2. Collect triangle topology per edge
    struct EdgeKey {
      uint32_t a, b;
      bool operator<(const EdgeKey &o) const {
        if (a != o.a)
          return a < o.a;
        return b < o.b;
      }
    };
    struct EdgeInfo {
      std::vector<uint32_t> oppositeVerts;
      std::vector<size_t> triIndices;
    };
    std::map<EdgeKey, EdgeInfo> edgeMap;

    auto addEdge = [&](uint32_t v0, uint32_t v1, uint32_t opposite,
                       size_t triIdx) {
      EdgeKey key{std::min(v0, v1), std::max(v0, v1)};
      edgeMap[key].oppositeVerts.push_back(opposite);
      edgeMap[key].triIndices.push_back(triIdx);
    };

    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
      size_t triIdx = i / 3;
      uint32_t i0 = mesh.indices[i], i1 = mesh.indices[i + 1],
               i2 = mesh.indices[i + 2];
      addEdge(i0, i1, i2, triIdx);
      addEdge(i1, i2, i0, triIdx);
      addEdge(i2, i0, i1, triIdx);
    }

    bool hasUVs = (mesh.uvs.size() == mesh.vertices.size());

    // 3. Form distance & bending constraints with orthotropic directional
    // mapping
    for (const auto &[key, info] : edgeMap) {
      float restLength =
          glm::length(mesh.vertices[key.a] - mesh.vertices[key.b]);
      if (restLength < 1e-9f)
        continue;

      float tributaryArea = 0.0f;
      for (size_t t : info.triIndices) {
        tributaryArea += triInfos[t].area;
      }

      // Determine edge orientation in UV space
      Vec2 edgeDirUV;
      if (hasUVs) {
        edgeDirUV = mesh.uvs[key.b] - mesh.uvs[key.a];
      }
      if (glm::length(edgeDirUV) < 1e-7f) {
        // Fallback to planar XZ coordinates (X -> warp, Z -> weft)
        edgeDirUV = Vec2(mesh.vertices[key.b].x - mesh.vertices[key.a].x,
                         mesh.vertices[key.b].z - mesh.vertices[key.a].z);
      }
      if (glm::length(edgeDirUV) > 1e-7f) {
        edgeDirUV = glm::normalize(edgeDirUV);
      } else {
        edgeDirUV = warpUnit;
      }

      // Project onto warp and weft axes
      float cosWarp = std::fabs(glm::dot(edgeDirUV, warpUnit));
      float sinWarp = std::fabs(glm::dot(edgeDirUV, weftUnit));

      // Discrete classification (unchanged 22.5 deg threshold): retained
      // ONLY to (a) select which nonlinear tensile curve, if any,
      // applies during solving (see XPBDConstraintSolver::solveDistance -
      // nonlinear curves are still per-bucket, not continuously blended)
      // and (b) preserve the existing warp/weft/shear diagnostic counts.
      // It no longer determines the LINEAR stiffness value used to
      // build distCompliance below - see blendOrthotropicStretchStiffness.
      ConstraintOrientation orient = ConstraintOrientation::SHEAR;
      if (cosWarp >= 0.92388f) {
        orient = ConstraintOrientation::WARP;
        diagnostics.warpConstraintCount++;
      } else if (sinWarp >= 0.92388f) {
        orient = ConstraintOrientation::WEFT;
        diagnostics.weftConstraintCount++;
      } else {
        diagnostics.shearConstraintCount++;
      }

      float Kshear = (mat.shear_stiffness_N_m > 0.0f)
                         ? mat.shear_stiffness_N_m
                         : 0.5f * (mat.stretch_warp_N_m + mat.stretch_weft_N_m);
      float effectiveStretchK = blendOrthotropicStretchStiffness(
          cosWarp, sinWarp, mat.stretch_warp_N_m, mat.stretch_weft_N_m, Kshear);

      float distCompliance = 1e-7f;
      if (effectiveStretchK > 0.0f && tributaryArea > 1e-9f) {
        distCompliance =
            (restLength * restLength) / (effectiveStretchK * tributaryArea);
      }

      distanceConstraints.push_back({key.a, key.b, restLength, distCompliance,
                                     0.0f, orient, tributaryArea, true, cosWarp,
                                     sinWarp, mat.stretch_warp_N_m,
                                     mat.stretch_weft_N_m, Kshear});
      structurallyAdjacent.insert(pairKey(key.a, key.b));

      // Directional Bending constraint for shared interior edges
      if (info.oppositeVerts.size() == 2) {
        Vec3 e = mesh.vertices[key.b] - mesh.vertices[key.a];
        float eLen = glm::length(e);
        Vec3 n1 = glm::cross(e, mesh.vertices[info.oppositeVerts[0]] -
                                    mesh.vertices[key.a]);
        Vec3 n2 = glm::cross(
            mesh.vertices[info.oppositeVerts[1]] - mesh.vertices[key.a], e);
        float alt1 = glm::length(n1) / (eLen + 1e-9f);
        float alt2 = glm::length(n2) / (eLen + 1e-9f);

        if (alt1 >= 0.002f && alt2 >= 0.002f) {
          float restAngle = XPBDConstraintSolver::dihedralAngle(
              mesh.vertices[key.a], mesh.vertices[key.b],
              mesh.vertices[info.oppositeVerts[0]],
              mesh.vertices[info.oppositeVerts[1]]);

          // Directional bending: folding along a weft-aligned hinge bends the
          // warp fibers (B_warp). Folding along a warp-aligned hinge bends the
          // weft fibers (B_weft). Hinge edge direction in UV: B_effective =
          // B_warp * sinWarp^2 + B_weft * cosWarp^2
          float effectiveB = mat.bending_warp_Nm * (sinWarp * sinWarp) +
                             mat.bending_weft_Nm * (cosWarp * cosWarp);
          if (effectiveB <= 0.0f) {
            effectiveB = std::max(mat.bending_warp_Nm, mat.bending_weft_Nm);
          }

          float bendCompliance = 1e-6f;
          if (effectiveB > 0.0f && eLen > 1e-9f) {
            bendCompliance = (alt1 + alt2) / (2.0f * effectiveB * eLen);
          }

          bendingConstraints.push_back({key.a, key.b, info.oppositeVerts[0],
                                        info.oppositeVerts[1], restAngle,
                                        bendCompliance, 0.0f});
        }
      }
    }

    diagnostics.particleCount = static_cast<int>(mesh.vertices.size());
    diagnostics.distanceConstraintCount =
        static_cast<int>(distanceConstraints.size());
    diagnostics.bendingConstraintCount =
        static_cast<int>(bendingConstraints.size());

    warpTensileCurve = mat.warpCurve;
    weftTensileCurve = mat.weftCurve;
  }

  // Initialize from isotropic physical properties (delegates to orthotropic
  // model with equal parameters)
  void initFromPhysicalProperties(const GarmentMesh &mesh, float density_kg_m2,
                                  float stretchStiffness_N_m,
                                  float bendingStiffness_Nm) {
    OrthotropicMaterialInput mat;
    mat.density_kg_m2 = density_kg_m2;
    mat.stretch_warp_N_m = stretchStiffness_N_m;
    mat.stretch_weft_N_m = stretchStiffness_N_m;
    mat.shear_stiffness_N_m =
        stretchStiffness_N_m; // Isotropic shear spring equal to tensile
    mat.bending_warp_Nm = bendingStiffness_Nm;
    mat.bending_weft_Nm = bendingStiffness_Nm;
    initFromOrthotropicPhysicalProperties(mesh, mat);
  }

  void initFromFabricMaterial(const GarmentMesh &mesh,
                              const FabricMaterial &mat) {
    OrthotropicMaterialInput oMat;
    oMat.name = mat.name;
    oMat.density_kg_m2 = mat.density_kg_m2;
    oMat.stretch_warp_N_m = mat.stretch_warp;
    oMat.stretch_weft_N_m = mat.stretch_weft;
    oMat.shear_stiffness_N_m =
        (mat.shear_stiffness > 0.0f)
            ? mat.shear_stiffness
            : 0.5f * (mat.stretch_warp + mat.stretch_weft);
    oMat.bending_warp_Nm = mat.bending_stiffness;
    oMat.bending_weft_Nm = mat.bending_stiffness;
    initFromOrthotropicPhysicalProperties(mesh, oMat);
  }

  float getTotalMass() const {
    float total = 0.0f;
    for (float invM : invMass) {
      if (invM > 0.0f)
        total += (1.0f / invM);
    }
    return total;
  }

  void pin(uint32_t particleIndex) {
    if (particleIndex < invMass.size()) {
      if (invMass[particleIndex] != 0.0f) {
        invMass[particleIndex] = 0.0f;
        resetWarmStart();
      }
    }
  }

  void addSewingConstraint(uint32_t p1, uint32_t p2, float compliance = 1e-8f) {
    float restDistance = glm::length(positions[p1] - positions[p2]);
    sewingConstraints.push_back({p1, p2, restDistance, compliance, 0.0f});
    structurallyAdjacent.insert(pairKey(p1, p2));
    ++adjVersion_;
    resetWarmStart();
  }

  static uint64_t pairKey(uint32_t a, uint32_t b) {
    if (a > b)
      std::swap(a, b);
    return (static_cast<uint64_t>(a) << 32) | static_cast<uint64_t>(b);
  }

  // Flat, allocation-free spatial-hash broad phase + narrow-phase minimum-separation
  // position correction, avoiding per-substep heap allocations. Bit-identical to the
  // reference unordered_map grid (referenceResolveSelfCollisions in test_xpbd_cloth
  // pins this): same cell rule (p / cellSize), same pair order, the visiting particle's cell
  // taken from its CURRENT position (earlier pairs may have moved it), and the same
  // distance test. The motion tests sit close to their limits and their pass/fail
  // outcome is sensitive to rounding (2026-11-22 regression attribution), so any
  // reformulation here must keep exact parity with the reference.
  void invalidateAdjacencyCache() { ++adjVersion_; }

  void resolveSelfCollisions() {
    if (!selfCollisionEnabled || positions.size() < 2)
      return;
    ensureAdjacencyTable();
    const float cellSize = std::max(particleRadius * 2.0f, 1e-4f);
    auto cellOf = [cellSize](const Vec3 &p) -> std::array<int, 3> {
      return {static_cast<int>(std::floor(p.x / cellSize)),
              static_cast<int>(std::floor(p.y / cellSize)),
              static_cast<int>(std::floor(p.z / cellSize))};
    };
    auto hashCell = [](const std::array<int, 3> &c) -> uint64_t {
      uint64_t h = static_cast<uint64_t>(static_cast<int64_t>(c[0]) & 0x1FFFFF);
      h = (h << 21) |
          static_cast<uint64_t>(static_cast<int64_t>(c[1]) & 0x1FFFFF);
      h = (h << 21) |
          static_cast<uint64_t>(static_cast<int64_t>(c[2]) & 0x1FFFFF);
      return h;
    };
    auto mixSlot = [](uint64_t k) -> uint64_t {
      k ^= k >> 33;
      k *= 0xff51afd7ed558ccdULL;
      k ^= k >> 33;
      return k;
    };

    const size_t n = positions.size();
    size_t tableCap = 16;
    while (tableCap < n * 4)
      tableCap <<= 1;
    const size_t mask = tableCap - 1;
    if (scSlotEpoch_.size() != tableCap) {
      scSlotEpoch_.assign(tableCap, 0u);
      scSlotKeys_.resize(tableCap);
      scSlotHeads_.resize(tableCap);
      scEpoch_ = 0u;
    }
    ++scEpoch_;
    if (scEpoch_ == 0u) {
      std::fill(scSlotEpoch_.begin(), scSlotEpoch_.end(), 0u);
      scEpoch_ = 1u;
    }
    scPartNext_.resize(n);

    // Insert in reverse order so linked lists per cell iterate in ascending index order
    // (preserving exact Gauss-Seidel pair resolution order of the vector grid).
    for (size_t k = n; k > 0; --k) {
      const uint32_t i = static_cast<uint32_t>(k - 1);
      const uint64_t hKey = hashCell(cellOf(positions[i]));
      size_t slot = static_cast<size_t>(mixSlot(hKey)) & mask;
      while (scSlotEpoch_[slot] == scEpoch_ && scSlotKeys_[slot] != hKey) {
        slot = (slot + 1) & mask;
      }
      if (scSlotEpoch_[slot] != scEpoch_) {
        scSlotEpoch_[slot] = scEpoch_;
        scSlotKeys_[slot] = hKey;
        scSlotHeads_[slot] = i;
        scPartNext_[i] = UINT32_MAX;
      } else {
        scPartNext_[i] = scSlotHeads_[slot];
        scSlotHeads_[slot] = i;
      }
    }

    const float minDist = 2.0f * particleRadius;
    for (uint32_t i = 0; i < n; ++i) {
      const float w1 = invMass[i];
      // Current position: particle i may have been moved as the j of an earlier pair.
      const auto c = cellOf(positions[i]);
      for (int dx = -1; dx <= 1; ++dx) {
        for (int dy = -1; dy <= 1; ++dy) {
          for (int dz = -1; dz <= 1; ++dz) {
            const uint64_t nKey =
                hashCell({c[0] + dx, c[1] + dy, c[2] + dz});
            size_t slot = static_cast<size_t>(mixSlot(nKey)) & mask;
            bool found = false;
            while (scSlotEpoch_[slot] == scEpoch_) {
              if (scSlotKeys_[slot] == nKey) {
                found = true;
                break;
              }
              slot = (slot + 1) & mask;
            }
            if (!found)
              continue;
            for (uint32_t j = scSlotHeads_[slot]; j != UINT32_MAX;
                 j = scPartNext_[j]) {
              if (j <= i)
                continue;
              const float w2 = invMass[j];
              const float wSum = w1 + w2;
              if (wSum <= 0.0f)
                continue;
              const Vec3 delta = positions[i] - positions[j];
              const float dist = glm::length(delta);
              if (dist >= minDist || dist < 1e-9f)
                continue;
              if (adjFastContains(pairKey(i, j)))
                continue;
              const Vec3 nDir = delta / dist;
              const float correction = (minDist - dist);
              if (w1 > 0.0f)
                positions[i] += nDir * (correction * (w1 / wSum));
              if (w2 > 0.0f)
                positions[j] -= nDir * (correction * (w2 / wSum));
            }
          }
        }
      }
    }
  }

  // Advances the simulation by dt seconds using `substeps` XPBD
  // substeps, each with `iterationsPerSubstep` Gauss-Seidel constraint
  // iterations. Real integration: this function actually moves
  // `positions` and must be called from the render loop for the
  // simulation to run at all.
  // Optional per-phase timing of step() (milliseconds, accumulated until
  // reset). Off by default; when off the only cost is a branch per phase.
  // Instrumentation only: it does not change the order or content of any
  // computation.
  struct StepProfile {
    double predict = 0, distance = 0, bending = 0, sewing = 0,
           selfCollision = 0, hook = 0, velocity = 0, diagnostics = 0;
    int steps = 0;
    void reset() { *this = StepProfile{}; }
  };
  bool profileEnabled = false;
  StepProfile profile;

private:
  std::vector<uint64_t> adjTable_;
  size_t adjMask_ = 0;
  uint64_t adjVersion_ = 1;
  uint64_t adjCachedVersion_ = 0;
  size_t adjCachedSize_ = 0;
  bool adjUseTable_ = false;

  std::vector<uint32_t> scSlotEpoch_;
  std::vector<uint64_t> scSlotKeys_;
  std::vector<uint32_t> scSlotHeads_;
  std::vector<uint32_t> scPartNext_;
  uint32_t scEpoch_ = 0;

  static uint64_t splitmix64(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
  }

  void ensureAdjacencyTable() {
    if (adjCachedVersion_ == adjVersion_ &&
        adjCachedSize_ == structurallyAdjacent.size()) {
      return;
    }
    adjCachedVersion_ = adjVersion_;
    adjCachedSize_ = structurallyAdjacent.size();
    if (structurallyAdjacent.empty()) {
      adjUseTable_ = false;
      return;
    }
    size_t cap = 16;
    while (cap < structurallyAdjacent.size() * 4)
      cap <<= 1;
    adjMask_ = cap - 1;
    adjTable_.assign(cap, UINT64_MAX);
    for (uint64_t key : structurallyAdjacent) {
      if (key == UINT64_MAX)
        continue;
      size_t slot = static_cast<size_t>(splitmix64(key)) & adjMask_;
      while (adjTable_[slot] != UINT64_MAX)
        slot = (slot + 1) & adjMask_;
      adjTable_[slot] = key;
    }
    adjUseTable_ = true;
  }

  bool adjFastContains(uint64_t key) const {
    if (!adjUseTable_)
      return structurallyAdjacent.count(key) != 0;
    if (key == UINT64_MAX)
      return structurallyAdjacent.count(key) != 0;
    size_t slot = static_cast<size_t>(splitmix64(key)) & adjMask_;
    while (adjTable_[slot] != UINT64_MAX) {
      if (adjTable_[slot] == key)
        return true;
      slot = (slot + 1) & adjMask_;
    }
    return false;
  }

  float warmStartPrevH_ = 0.0f;
  size_t warmStartDistCount_ = 0;
  size_t warmStartBendCount_ = 0;
  size_t warmStartSewCount_ = 0;
  size_t warmStartAttachCount_ = 0;
  uint64_t warmStartRestHash_ = 0;

  // Permutation-invariant compatibility signature over all physical state that
  // determines multiplier validity: particle pinning/invMass, tensile curves,
  // constraint counts, connectivity (permuted order still valid since c.lambda
  // travels inside each constraint struct), rest geometry, compliances, and
  // directional stiffness/grainline fields.
  uint64_t computeWarmStartRestHash() const {
    auto mix = [](uint64_t h, uint64_t v) {
      return splitmix64(h ^ v);
    };
    auto fbits = [](float f) -> uint64_t {
      uint32_t b = 0;
      std::memcpy(&b, &f, sizeof(b));
      return static_cast<uint64_t>(b);
    };
    uint64_t h = 14695981039346656037ULL;
    h = mix(h, invMass.size());
    for (size_t i = 0; i < invMass.size(); ++i) {
      h = mix(h, (static_cast<uint64_t>(i) << 32) | fbits(invMass[i]));
    }
    auto mixCurve = [&](const FabricTensileCurve &cv) {
      h = mix(h, fbits(cv.fallbackLinearStiffness_N_m));
      h = mix(h, cv.knots.size());
      for (const auto &k : cv.knots) {
        h = mix(h, (fbits(k.strain) << 32) | fbits(k.tension_N_m));
      }
    };
    mixCurve(warpTensileCurve);
    mixCurve(weftTensileCurve);

    h = mix(h, distanceConstraints.size());
    h = mix(h, bendingConstraints.size());
    h = mix(h, sewingConstraints.size());
    h = mix(h, attachmentConstraints.size());

    // Commutative additive accumulation modulo 2^64 preserves validity across
    // pure constraint array permutations while catching duplicates and edits.
    uint64_t dAcc = 0;
    for (const auto &c : distanceConstraints) {
      uint64_t ch = splitmix64(pairKey(c.p1, c.p2));
      ch = mix(ch, (fbits(c.restLength) << 32) | fbits(c.compliance));
      ch = mix(ch, (static_cast<uint64_t>(c.orientation) << 33) |
                       (c.allowNonlinearCurve ? 1ULL : 0ULL) |
                       (fbits(c.tributaryArea) << 2));
      ch = mix(ch, (fbits(c.cosWarp) << 32) | fbits(c.sinWarp));
      ch = mix(ch, (fbits(c.linearWarpK) << 32) | fbits(c.linearWeftK));
      ch = mix(ch, fbits(c.linearShearK));
      dAcc += ch;
    }
    h = mix(h, dAcc);

    uint64_t bAcc = 0;
    for (const auto &c : bendingConstraints) {
      uint64_t ch = splitmix64(pairKey(c.p1, c.p2));
      ch = mix(ch, pairKey(c.p3, c.p4));
      ch = mix(ch, (fbits(c.restAngle) << 32) | fbits(c.compliance));
      bAcc += ch;
    }
    h = mix(h, bAcc);

    uint64_t sAcc = 0;
    for (const auto &c : sewingConstraints) {
      uint64_t ch = splitmix64(pairKey(c.p1, c.p2));
      ch = mix(ch, (fbits(c.restDistance) << 32) | fbits(c.compliance));
      sAcc += ch;
    }
    h = mix(h, sAcc);

    uint64_t aAcc = 0;
    for (const auto &c : attachmentConstraints) {
      uint64_t ch = splitmix64((static_cast<uint64_t>(c.p) << 32) | c.a);
      ch = mix(ch, (static_cast<uint64_t>(c.b) << 32) | c.c);
      ch = mix(ch, (fbits(c.bary.x) << 32) | fbits(c.bary.y));
      ch = mix(ch, (fbits(c.bary.z) << 32) | fbits(c.offset));
      ch = mix(ch, fbits(c.compliance));
      aAcc += ch;
    }
    h = mix(h, aAcc);
    return h;
  }

public:
  void step(float dt) {
    if (positions.empty() || substeps <= 0)
      return;
    float h = dt / static_cast<float>(substeps);
    using Clock = std::chrono::steady_clock;
    auto mark = Clock::now();
    auto lap = [&](double &bucket) {
      if (!profileEnabled)
        return;
      const auto now = Clock::now();
      bucket += std::chrono::duration<double, std::milli>(now - mark).count();
      mark = now;
    };

    if (selfCollisionEnabled) {
      ensureAdjacencyTable();
    }
    const float clampWarm = std::clamp(warmStartFactor, 0.0f, 1.0f);
    const bool warmRequested = (clampWarm > 0.0f && h > 1e-8f);
    const uint64_t restHash = warmRequested ? computeWarmStartRestHash() : 0ULL;
    lap(profile.predict);

    for (int s = 0; s < substeps; ++s) {
      for (size_t i = 0; i < positions.size(); ++i) {
        if (invMass[i] <= 0.0f) {
          prevPositions[i] = positions[i];
          continue;
        }
        prevPositions[i] = positions[i];
        velocities[i] += gravity * h;
        positions[i] += velocities[i] * h;
      }

      bool warmValid = false;
      float warmScale = 0.0f;
      if (warmRequested) {
        warmValid = (warmStartPrevH_ > 1e-8f &&
                     warmStartDistCount_ == distanceConstraints.size() &&
                     warmStartBendCount_ == bendingConstraints.size() &&
                     warmStartSewCount_ == sewingConstraints.size() &&
                     warmStartAttachCount_ == attachmentConstraints.size() &&
                     warmStartRestHash_ == restHash);
        if (warmValid) {
          const float hRatio = h / warmStartPrevH_;
          warmScale = clampWarm * hRatio * hRatio;
          if (!std::isfinite(warmScale) || warmScale <= 0.0f ||
              warmScale > 25.0f) {
            warmValid = false;
          }
        }
      }

      if (!warmValid) {
        if (warmStartPrevH_ > 0.0f)
          ++diagnostics.warmStartResets;
        for (auto &c : distanceConstraints)
          c.lambda = 0.0f;
        for (auto &c : bendingConstraints)
          c.lambda = 0.0f;
        for (auto &c : sewingConstraints)
          c.lambda = 0.0f;
        for (auto &c : attachmentConstraints)
          c.lambda = 0.0f;
      } else {
        ++diagnostics.warmStartReuses;
        auto scaleSafe = [warmScale](float &lam) {
          lam = std::isfinite(lam) ? (lam * warmScale) : 0.0f;
        };
        for (auto &c : distanceConstraints)
          scaleSafe(c.lambda);
        for (auto &c : bendingConstraints)
          scaleSafe(c.lambda);
        for (auto &c : sewingConstraints)
          scaleSafe(c.lambda);
        for (auto &c : attachmentConstraints)
          scaleSafe(c.lambda);
      }
      if (warmRequested) {
        warmStartPrevH_ = h;
        warmStartDistCount_ = distanceConstraints.size();
        warmStartBendCount_ = bendingConstraints.size();
        warmStartSewCount_ = sewingConstraints.size();
        warmStartAttachCount_ = attachmentConstraints.size();
        warmStartRestHash_ = restHash;
      } else {
        warmStartPrevH_ = 0.0f;
      }
      for (auto &m : membranes)
        m.lambda = {};
      if (contactDetectHook)
        contactDetectHook(s, substeps);
      lap(profile.predict);

      const bool adaptive = (dualResidualTol > 0.0f &&
                             maxIterationsPerSubstep > iterationsPerSubstep);
      const int iterBudget =
          adaptive ? maxIterationsPerSubstep : iterationsPerSubstep;
      int executedIters = 0;
      float lastDualRes = 0.0f;
      for (int iter = 0; iter < iterBudget; ++iter) {
        ++executedIters;
        if (contactSolveFirst && contactSolveHook)
          contactSolveHook();
        float maxDualRes = 0.0f;
        float *resPtr = adaptive ? &maxDualRes : nullptr;
        if (membranes.empty()) {
          for (auto &c : distanceConstraints)
            XPBDConstraintSolver::solveDistance(c, positions, invMass, h,
                                                &warpTensileCurve,
                                                &weftTensileCurve, resPtr);
        } else {
          for (auto &m : membranes)
            membrane::solve(m, positions, invMass, h);
          for (size_t k = 0; k < springActive.size(); ++k)
            if (springActive[k])
              XPBDConstraintSolver::solveDistance(
                  distanceConstraints[k], positions, invMass, h,
                  &warpTensileCurve, &weftTensileCurve, resPtr);
        }
        lap(profile.distance);
        if (analyticBendingGradient) {
          for (auto &c : bendingConstraints)
            XPBDConstraintSolver::solveBendingAnalytic(c, positions, invMass,
                                                       h);
        } else {
          for (auto &c : bendingConstraints)
            XPBDConstraintSolver::solveBending(c, positions, invMass, h);
        }
        lap(profile.bending);
        for (auto &c : sewingConstraints)
          XPBDConstraintSolver::solveSewing(c, positions, invMass, h);
        for (auto &c : attachmentConstraints)
          XPBDConstraintSolver::solveAttachment(c, positions, invMass, h);
        for (const auto &c : tethers)
          XPBDConstraintSolver::solveTether(c, positions, invMass);
        if (!contactSolveFirst && contactSolveHook)
          contactSolveHook();
        lap(profile.sewing);
        lastDualRes = maxDualRes;
        if (adaptive && executedIters >= iterationsPerSubstep &&
            maxDualRes <= dualResidualTol) {
          break;
        }
      }
      diagnostics.lastMaxDualResidual = lastDualRes;
      diagnostics.lastIterationsExecuted = executedIters;

      resolveSelfCollisions();
      lap(profile.selfCollision);

      // External collision / attachment projection inside the substep, so the
      // velocity update below sees the corrected positions. Unset by default:
      // existing callers keep the previous behaviour exactly.
      if (substepHook)
        substepHook(s, substeps);
      lap(profile.hook);

      for (size_t i = 0; i < positions.size(); ++i) {
        if (invMass[i] <= 0.0f)
          continue;
        velocities[i] = (positions[i] - prevPositions[i]) / h;
      }
      lap(profile.velocity);
    }

    diagnostics.stepsExecuted++;
    updateDiagnostics();
    lap(profile.diagnostics);
    if (profileEnabled)
      profile.steps++;
  }

  void updateDiagnostics() {
    diagnostics.particleCount = static_cast<int>(positions.size());
    diagnostics.distanceConstraintCount =
        static_cast<int>(distanceConstraints.size());
    diagnostics.bendingConstraintCount =
        static_cast<int>(bendingConstraints.size());

    float sumErr = 0.0f, maxErr = 0.0f;
    for (const auto &c : distanceConstraints) {
      float dist = glm::length(positions[c.p1] - positions[c.p2]);
      float err = std::fabs(dist - c.restLength);
      sumErr += err;
      maxErr = std::max(maxErr, err);
    }
    diagnostics.meanDistanceConstraintError =
        distanceConstraints.empty() ? 0.0f
                                    : sumErr / distanceConstraints.size();
    diagnostics.maxDistanceConstraintError = maxErr;
    diagnostics.converged = diagnostics.maxDistanceConstraintError < 1e-3f;
  }
};

} // namespace clo3d
