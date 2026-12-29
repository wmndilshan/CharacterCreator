#pragma once
// Collision proxy for an animated (skinned) body, used by the CPU cloth path.
//
// * Separate collision mesh: a subset of the render-mesh triangles (e.g.
// without eyes / mouth interior), compacted
//   to its own vertex array with a map back to render vertices, so it shares
//   the skinning result without sharing topology assumptions.
// * Broad phase: AABB BVH over the proxy triangles. Topology never changes, so
// the tree is built once (median
//   split) and REFIT bottom-up after every pose update - O(triangles), no
//   rebuild per frame.
// * Narrow phase: exact closest point on triangle (TriangleDistance.h,
// Ericson 5.1.5, double precision).
// * Sidedness: the body mesh is open (eyes, mouth) so a global inside/outside
// test is not available. The sign is
//   taken from the barycentrically interpolated, area-weighted vertex normal at
//   the closest point. This is correct near the surface; a particle that has
//   crossed a thin limb's medial axis is classified by the nearer side.
// * Temporal consistency: update() keeps the previous and current pose;
// setInterpolation(alpha) places the proxy
//   at lerp(previous, current, alpha) so XPBD substeps see a body that moves
//   continuously within a frame.
#include "../geometry/Mesh.h"
#include "../geometry/TriangleDistance.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace clo3d {

struct BodyContact {
  bool found = false;
  Vec3 point{0.0f};
  Vec3 normal{0.0f, 1.0f,
              0.0f}; // interpolated outward vertex normal at the closest point
  float signedDistance = 0.0f; // > 0 outside
  uint32_t triangle = 0;
  Vec3 barycentric{1.0f, 0.0f, 0.0f};
};

struct PenetrationStats {
  size_t particles = 0;
  size_t penetrating = 0; // signedDistance < 0
  size_t withinThickness =
      0;                  // signedDistance < thickness (includes penetrating)
  float maxDepth = 0.0f;  // metres, over penetrating particles
  float meanDepth = 0.0f; // metres, over penetrating particles
  bool finite = true;
  float penetratingFraction() const {
    return particles
               ? static_cast<float>(penetrating) / static_cast<float>(particles)
               : 0.0f;
  }
};

struct ProjectionStats {
  size_t corrected = 0;
  size_t sideKept =
      0; // ArmSideRule mode 4: corrections redirected from an outer arm face
  size_t creaseIterations = 0; // exterior hull: extra projections at creases
  float maxCorrection = 0.0f;
  double sumCorrection = 0.0;
  double sumFriction =
      0.0; // total tangential (friction) displacement removed, metres
};

class DeformableBodyCollider {
private:
  struct Node {
    Vec3 lo, hi;
    uint32_t left = 0, right = 0, first = 0, count = 0;
  };
  struct Tree {
    std::vector<uint32_t> order;
    std::vector<Node> nodes;
  };

public:
  // includeTriangle (optional, one flag per render triangle) selects the proxy
  // triangles.
  bool build(const GarmentMesh &renderMesh,
             const std::vector<char> &includeTriangle = {}) {
    *this = DeformableBodyCollider();
    const size_t nt = renderMesh.indices.size() / 3;
    std::vector<int64_t> remap(renderMesh.vertices.size(), -1);
    for (size_t t = 0; t < nt; ++t) {
      if (!includeTriangle.empty() &&
          (t >= includeTriangle.size() || !includeTriangle[t]))
        continue;
      for (int k = 0; k < 3; ++k) {
        const uint32_t v = renderMesh.indices[3 * t + k];
        if (remap[v] < 0) {
          remap[v] = static_cast<int64_t>(sourceVertex_.size());
          sourceVertex_.push_back(v);
        }
        indices_.push_back(static_cast<uint32_t>(remap[v]));
      }
    }
    if (indices_.empty())
      return false;
    current_.resize(sourceVertex_.size());
    for (size_t i = 0; i < sourceVertex_.size(); ++i)
      current_[i] = renderMesh.vertices[sourceVertex_[i]];
    previous_ = current_;
    query_ = current_;
    queryPrev_ = current_;
    buildTree();
    refreshQueryGeometry();
    return true;
  }

  bool valid() const { return !indices_.empty(); }
  size_t vertexCount() const { return current_.size(); }
  size_t triangleCount() const { return indices_.size() / 3; }
  const std::vector<uint32_t> &sourceVertices() const { return sourceVertex_; }
  // Render-mesh vertex index of corner k of proxy triangle t.
  uint32_t triangleRenderVertex(uint32_t t, int k) const {
    return sourceVertex_[indices_[3 * t + k]];
  }
  // Corner k of proxy triangle t at the current query pose.
  const Vec3 &triangleQueryVertex(uint32_t t, int k) const {
    return query_[indices_[3 * t + k]];
  }
  // Proxy vertex k of triangle t, and a proxy vertex's position / normal at the
  // current query pose.
  uint32_t triangleVertex(uint32_t t, int k) const {
    return indices_[3 * t + k];
  }
  const Vec3 &queryVertexPosition(uint32_t v) const { return query_[v]; }
  const Vec3 &queryVertexNormal(uint32_t v) const { return normals_[v]; }
  // Region of a proxy vertex (setVertexRegions, e.g. the skinning segment; -1
  // when not set).
  int8_t vertexRegion(uint32_t v) const {
    return v < vertexRegion_.size() ? vertexRegion_[v] : int8_t(-1);
  }
  // Overlap label of a proxy vertex (configureOverlapParts; -1 when not
  // configured).
  int8_t vertexPart(uint32_t v) const {
    return v < vertexPart_.size() ? vertexPart_[v] : int8_t(-1);
  }

  // New pose from the full render-mesh positions. The previous pose is retained
  // for interpolation.
  void update(const std::vector<Vec3> &renderPositions) {
    previous_.swap(current_);
    for (size_t i = 0; i < sourceVertex_.size(); ++i)
      current_[i] = renderPositions[sourceVertex_[i]];
    alpha_ = 1.0f;
    moving_ = true;
    frameStart_ = true;
    queryPrev_ = query_;
    query_ = current_;
    refreshQueryGeometry();
    if (exteriorHull_)
      updateExteriorMask(); // per frame, for the end-of-frame pose
    else if (overlapEnabled_)
      updateOverlapMask();
  }

  // Discards motion history (after a teleport / reset, or when the body did not
  // move this frame) so the next interpolation does not sweep.
  void snapToCurrent() {
    previous_ = current_;
    query_ = current_;
    queryPrev_ = current_;
    alpha_ = 1.0f;
    moving_ = false;
    refreshQueryGeometry();
  }
  bool moving() const { return moving_; }

  void setInterpolation(float alpha) {
    if (!moving_)
      return; // static body: query geometry already equals the current pose
    alpha = std::clamp(alpha, 0.0f, 1.0f);
    // queryPrev_ is the body at the start of this substep (friction's
    // reference). update() leaves query_ at the END of the new frame, so on the
    // first substep after it query_ is not the start: the start is previous_.
    // Legacy (substepFrictionReference_ off): query_, i.e. on the first substep
    // of every frame friction sees the body move backwards by (1 - alpha) of
    // the frame's motion and drags contact cloth against the motion
    // (SCHOOL_UNIFORM_SPIN_ROOT_CAUSE.md).
    queryPrev_ =
        (substepFrictionReference_ && frameStart_) ? previous_ : query_;
    frameStart_ = false;
    alpha_ = alpha;
    for (size_t i = 0; i < query_.size(); ++i)
      query_[i] = previous_[i] + (current_[i] - previous_[i]) * alpha;
    refreshQueryGeometry();
  }

  // ---- Overlap-aware outer hull
  // ------------------------------------------------------------------------------
  // A skinned body self-intersects where the upper arm sinks into the torso
  // (measured for SMPL with arms below ~45 deg of abduction, with or without
  // pose correctives). Surface buried inside the other part is not part of the
  // body's outer boundary, and projecting cloth onto it leaves the cloth inside
  // the body. Parts are given per proxy vertex (0 = other, 1 = torso, 2 = left
  // arm, 3 = right arm); `junction` marks vertices of the skin-weight blend
  // zone between arm and torso, which are never culled so no hole can open at
  // the shoulder.
  void configureOverlapParts(const std::vector<int8_t> &proxyVertexPart,
                             const std::vector<char> &proxyJunction) {
    vertexPart_ = proxyVertexPart;
    triPart_.assign(triangleCount(), 0);
    for (size_t t = 0; t < triangleCount(); ++t) {
      const int8_t p0 = proxyVertexPart[indices_[3 * t]],
                   p1 = proxyVertexPart[indices_[3 * t + 1]],
                   p2 = proxyVertexPart[indices_[3 * t + 2]];
      const bool junction = proxyJunction[indices_[3 * t]] ||
                            proxyJunction[indices_[3 * t + 1]] ||
                            proxyJunction[indices_[3 * t + 2]];
      triPart_[t] = (p0 == p1 && p1 == p2 && !junction) ? p0 : 0;
    }
    // Rim triangles: a labelled triangle with a vertex shared by a triangle of
    // another label. The labelled part is open there (e.g. the arm tube at the
    // shoulder), so an inside/outside sign from a closest point on the rim is
    // unreliable and is not used for culling.
    std::vector<int8_t> vertexLabel(current_.size(), -1);
    std::vector<char> vertexMixed(current_.size(), 0);
    for (size_t t = 0; t < triangleCount(); ++t)
      for (int k = 0; k < 3; ++k) {
        int8_t &l = vertexLabel[indices_[3 * t + k]];
        if (l == -1)
          l = triPart_[t];
        else if (l != triPart_[t])
          vertexMixed[indices_[3 * t + k]] = 1;
      }
    rim_.assign(triangleCount(), 0);
    for (size_t t = 0; t < triangleCount(); ++t)
      rim_[t] = vertexMixed[indices_[3 * t]] ||
                vertexMixed[indices_[3 * t + 1]] ||
                vertexMixed[indices_[3 * t + 2]];
    for (int p = 1; p <= 3; ++p) {
      std::vector<uint32_t> tris;
      for (size_t t = 0; t < triangleCount(); ++t)
        if (triPart_[t] == p)
          tris.push_back(static_cast<uint32_t>(t));
      buildTreeOver(partTrees_[p], std::move(tris));
      refit(partTrees_[p]);
    }
    overlapEnabled_ = true;
    updateOverlapMask();
  }

  void setOverlapCulling(bool enabled) {
    overlapEnabled_ = enabled && !triPart_.empty();
    if (!exteriorHull_)
      updateOverlapMask();
  }

  // ---- Exterior hull by winding number (opt-in;
  // SCHOOL_UNIFORM_UNIFIED_COLLISION_DESIGN.md) ------------------- The proxy
  // is a closed, consistently oriented mesh that intersects itself where body
  // parts overlap. Its winding number is 0 outside the body and >= 1 inside it
  // (2 where the arm is sunk into the torso), so "inside the body" is exact
  // without part labels or normals. A triangle is buried when the point 1 mm
  // outside its centroid is inside the body; the remaining triangles are the
  // body's exterior surface (the boundary of the union of the parts). This
  // replaces the label-based overlap mask (updateOverlapMask), which keeps the
  // arm/torso junction band and decides by the other part's interpolated
  // normals: measured on SMPL, it leaves 230-330 buried triangles exposed and
  // calls a quarter to a third of the points inside the body near the armpit
  // outside.
  //
  // Signs: next to a buried region the nearest exterior point can be on the
  // other part's surface (the crease where arm meets torso), and its normal
  // does not say which side a point is on. closest() then decides
  // inside/outside by the winding number ("crease" triangles: exterior
  // triangles sharing a vertex with a buried one).
  void setExteriorHull(bool enabled) {
    exteriorHull_ = enabled;
    if (enabled)
      updateExteriorMask();
    else {
      creaseTri_.clear();
      if (overlapEnabled_)
        updateOverlapMask();
      else
        disabled_.clear();
    }
  }
  bool exteriorHull() const { return exteriorHull_; }
  // Friction reference on the first substep of a frame: the body at the start
  // of the substep (true) instead of the legacy end-of-frame pose (false, the
  // default; see setInterpolation).
  void setSubstepFrictionReference(bool enabled) {
    substepFrictionReference_ = enabled;
  }
  bool substepFrictionReference() const { return substepFrictionReference_; }
  // Diagnostic switch (default on): retarget a point inside the body that is in
  // front of its nearest exterior face.
  void setBehindTarget(bool enabled) { behindTarget_ = enabled; }
  // Optional body region per proxy vertex (0..63, e.g. the skinning segment).
  // With it, the exterior hull only tests vertices that lie inside the bounding
  // box of another region: the burial it finds is where regions overlap; a fold
  // of the skin within one region is then not culled. Without it every vertex
  // is tested.
  void setVertexRegions(const std::vector<int8_t> &proxyVertexRegion) {
    vertexRegion_ = proxyVertexRegion.size() == query_.size()
                        ? proxyVertexRegion
                        : std::vector<int8_t>{};
    if (exteriorHull_)
      updateExteriorMask();
  }
  bool triangleOnCrease(uint32_t t) const {
    return !creaseTri_.empty() && creaseTri_[t];
  }

  // Winding number of the proxy at p from the signed crossings of a ray (+1
  // leaving through a face, -1 entering). degenerate (optional): set when a
  // crossing is within 1e-6 of a triangle edge (the count may be off by one).
  int rayWinding(const Vec3 &p, const Vec3 &direction,
                 bool *degenerate = nullptr) const {
    const glm::dvec3 o(p), d(glm::normalize(direction));
    const glm::dvec3 inv(1.0 / d.x, 1.0 / d.y, 1.0 / d.z);
    int w = 0;
    if (tree_.nodes.empty())
      return 0;
    uint32_t stack[96];
    int sp = 0;
    stack[sp++] = 0;
    while (sp) {
      const Node &nd = tree_.nodes[stack[--sp]];
      // Slab test.
      double t0 = 0.0, t1 = std::numeric_limits<double>::infinity();
      bool miss = false;
      for (int a = 0; a < 3 && !miss; ++a) {
        double ta = (double(nd.lo[a]) - o[a]) * inv[a],
               tb = (double(nd.hi[a]) - o[a]) * inv[a];
        if (ta > tb)
          std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
        miss = t0 > t1;
      }
      if (miss)
        continue;
      if (nd.count) {
        for (uint32_t k = 0; k < nd.count; ++k) {
          const uint32_t t = tree_.order[nd.first + k];
          const glm::dvec3 a(query_[indices_[3 * t]]),
              b(query_[indices_[3 * t + 1]]), c(query_[indices_[3 * t + 2]]);
          // Moller-Trumbore.
          const glm::dvec3 e1 = b - a, e2 = c - a, pv = glm::cross(d, e2);
          const double det = glm::dot(e1, pv);
          if (std::abs(det) < 1e-18)
            continue;
          const double id = 1.0 / det;
          const glm::dvec3 tv = o - a;
          const double u = glm::dot(tv, pv) * id;
          if (u < 0.0 || u > 1.0)
            continue;
          const glm::dvec3 qv = glm::cross(tv, e1);
          const double v = glm::dot(d, qv) * id;
          if (v < 0.0 || u + v > 1.0)
            continue;
          if (glm::dot(e2, qv) * id <= 0.0)
            continue;
          if (degenerate && (u < 1e-6 || v < 1e-6 || u + v > 1.0 - 1e-6))
            *degenerate = true;
          w += det < 0.0 ? 1 : -1; // det < 0: the ray leaves through the
                                   // outward face (normal . d > 0)
        }
      } else {
        if (sp + 2 > 96)
          break;
        stack[sp++] = nd.left;
        stack[sp++] = nd.right;
      }
    }
    return w;
  }
  // Inside the body (winding number >= 1), majority of three rays in unrelated
  // directions (a ray through an edge or vertex can miscount; three rays rarely
  // all do).
  bool insideBody(const Vec3 &p) const {
    static const Vec3 dirs[3] = {Vec3(0.5773f, 0.6123f, 0.5404f),
                                 Vec3(-0.7071f, 0.2236f, -0.6708f),
                                 Vec3(0.1491f, -0.9487f, 0.2785f)};
    // One ray is exact unless it passes through an edge or a vertex; only then
    // are three rays polled.
    bool degenerate = false;
    const int w = rayWinding(p, dirs[0], &degenerate);
    if (!degenerate)
      return w >= 1;
    int votes = 0;
    for (const Vec3 &d : dirs) {
      votes += rayWinding(p, d) >= 1 ? 1 : 0;
      if (votes == 2)
        return true;
    }
    return false;
  }

  // A triangle is culled when the point 1 mm outside its centroid or outside
  // any of its corners (along the vertex normal) is inside the body: a partly
  // buried triangle is culled whole, so no surface point the cloth is projected
  // onto lies inside another part (measured: keeping partly buried triangles
  // left particles a full collision thickness inside the other part at
  // creases). The cost is a gap of at most one triangle along each crease.
  void updateExteriorMask() {
    const size_t nt = triangleCount();
    disabled_.assign(nt, 0);
    // Candidates (setVertexRegions): a vertex can only be buried inside another
    // region, so only vertices inside the bounding box of a region other than
    // their own are tested. Exact: the box contains that region's volume.
    std::vector<char> candidate(query_.size(), 1);
    if (!vertexRegion_.empty()) {
      constexpr int kRegions = 64;
      Vec3 lo[kRegions], hi[kRegions];
      bool used[kRegions] = {};
      for (int r = 0; r < kRegions; ++r) {
        lo[r] = Vec3(std::numeric_limits<float>::max());
        hi[r] = Vec3(-std::numeric_limits<float>::max());
      }
      for (size_t v = 0; v < query_.size(); ++v) {
        const int r = vertexRegion_[v] & (kRegions - 1);
        used[r] = true;
        lo[r] = glm::min(lo[r], query_[v]);
        hi[r] = glm::max(hi[r], query_[v]);
      }
      const long long nq = static_cast<long long>(query_.size());
#pragma omp parallel for schedule(static) if (nq > 2048)
      for (long long vi = 0; vi < nq; ++vi) {
        const size_t v = static_cast<size_t>(vi);
        const int own = vertexRegion_[v] & (kRegions - 1);
        const Vec3 q = query_[v];
        bool inBox = false;
        for (int r = 0; r < kRegions && !inBox; ++r)
          inBox = used[r] && r != own &&
                  glm::all(glm::greaterThanEqual(q, lo[r] - Vec3(0.002f))) &&
                  glm::all(glm::lessThanEqual(q, hi[r] + Vec3(0.002f)));
        candidate[v] = inBox ? 1 : 0;
      }
    }
    // CharacterCreator: the burial tests below are independent winding-number
    // ray casts that only read the proxy (query_, normals_, tree_), so they run
    // in parallel; each writes its own element, so the mask is identical to the
    // serial loop. This ran once per animated frame and was the largest CPU cost
    // of body animation (about 24 ms on 6,890 SMPL vertices, i7-6700HQ).
    std::vector<char> vertexBuried(query_.size(), 0);
    const long long nqv = static_cast<long long>(query_.size());
#pragma omp parallel for schedule(dynamic, 64) if (nqv > 2048)
    for (long long vi = 0; vi < nqv; ++vi) {
      const size_t v = static_cast<size_t>(vi);
      vertexBuried[v] =
          candidate[v] && insideBody(query_[v] + normals_[v] * 0.001f) ? 1 : 0;
    }
    const long long ntl = static_cast<long long>(nt);
#pragma omp parallel for schedule(dynamic, 64) if (ntl > 4096)
    for (long long ti = 0; ti < ntl; ++ti) {
      const size_t t = static_cast<size_t>(ti);
      const Vec3 a = query_[indices_[3 * t]], b = query_[indices_[3 * t + 1]],
                 c = query_[indices_[3 * t + 2]];
      const Vec3 n = glm::cross(b - a, c - a);
      const float l = glm::length(n);
      if (l < 1e-20f)
        continue;
      const bool anyCandidate = candidate[indices_[3 * t]] ||
                                candidate[indices_[3 * t + 1]] ||
                                candidate[indices_[3 * t + 2]];
      disabled_[t] =
          (vertexBuried[indices_[3 * t]] || vertexBuried[indices_[3 * t + 1]] ||
           vertexBuried[indices_[3 * t + 2]] ||
           (anyCandidate && insideBody((a + b + c) / 3.0f + n * (0.001f / l))))
              ? 1
              : 0;
    }
    // Overlap neighbourhood: exterior triangles within kOverlapRings vertex
    // rings of a culled one. Near them a point can be inside a part whose own
    // surface there is culled, so its nearest exterior face may have it on the
    // outside (measured: hand sunk in the thigh, arm within a collision
    // thickness of the torso). Signs there come from the winding number.
    constexpr int kOverlapRings = 4;
    std::vector<char> nearOverlap(query_.size(), 0);
    for (size_t t = 0; t < nt; ++t)
      if (disabled_[t])
        for (int k = 0; k < 3; ++k)
          nearOverlap[indices_[3 * t + k]] = 1;
    for (int ring = 0; ring < kOverlapRings; ++ring) {
      std::vector<char> grown = nearOverlap;
      for (size_t t = 0; t < nt; ++t)
        if (nearOverlap[indices_[3 * t]] || nearOverlap[indices_[3 * t + 1]] ||
            nearOverlap[indices_[3 * t + 2]])
          for (int k = 0; k < 3; ++k)
            grown[indices_[3 * t + k]] = 1;
      nearOverlap.swap(grown);
    }
    creaseTri_.assign(nt, 0);
    for (size_t t = 0; t < nt; ++t)
      creaseTri_[t] = !disabled_[t] && (nearOverlap[indices_[3 * t]] ||
                                        nearOverlap[indices_[3 * t + 1]] ||
                                        nearOverlap[indices_[3 * t + 2]]);
    if (!armOuter_.empty() || armSideQueries_)
      updateArmFacing();
  }
  bool overlapCulling() const { return overlapEnabled_; }
  size_t culledTriangles() const {
    return static_cast<size_t>(
        std::count(disabled_.begin(), disabled_.end(), 1));
  }
  bool triangleCulled(uint32_t t) const {
    return !disabled_.empty() && disabled_[t];
  }
  // True if the triangle lies on the open boundary of its overlap part (sign of
  // a closest point there is unreliable).
  bool triangleOnPartRim(uint32_t t) const { return !rim_.empty() && rim_[t]; }

  // Recomputes which torso/arm triangles are buried inside the other part for
  // the current query pose: a triangle is culled when its centroid lies more
  // than 1 mm inside the other part's surface (exact closest point restricted
  // to that part's triangles, sign from interpolated vertex normals). Updates
  // query geometry from current interpolation without refitting unused
  // partTrees_ on every substep; partTrees_ are refit lazily only when
  // overlap/part queries need them.
  void updateOverlapMask() {
    disabled_.assign(overlapEnabled_ ? triangleCount() : 0, 0);
    if (!overlapEnabled_)
      return;
    ensurePartTreesRefit();
    constexpr float kReach =
        0.06f; // deepest arm-in-torso burial measured on SMPL is a few cm
    // Bounding boxes of the labelled parts in the current pose; only triangles
    // inside another part's box (grown by kReach) can be buried in it.
    Vec3 lo[4], hi[4];
    for (int p = 0; p < 4; ++p) {
      lo[p] = Vec3(std::numeric_limits<float>::max());
      hi[p] = Vec3(-std::numeric_limits<float>::max());
    }
    for (size_t t = 0; t < triangleCount(); ++t)
      for (int k = 0; k < 3; ++k) {
        lo[triPart_[t]] =
            glm::min(lo[triPart_[t]], query_[indices_[3 * t + k]]);
        hi[triPart_[t]] =
            glm::max(hi[triPart_[t]], query_[indices_[3 * t + k]]);
      }
    std::vector<char> next(triangleCount(), 0);
    for (size_t t = 0; t < triangleCount(); ++t) {
      const int8_t part = triPart_[t];
      if (part == 0)
        continue;
      const Vec3 c = (query_[indices_[3 * t]] + query_[indices_[3 * t + 1]] +
                      query_[indices_[3 * t + 2]]) /
                     3.0f;
      const int8_t others[2] = {static_cast<int8_t>(part == 1 ? 2 : 1),
                                static_cast<int8_t>(part == 1 ? 3 : 1)};
      for (int8_t other : others) {
        if (glm::any(glm::lessThan(c, lo[other] - Vec3(kReach))) ||
            glm::any(glm::greaterThan(c, hi[other] + Vec3(kReach))))
          continue;
        const BodyContact h = closestInPart(c, kReach, other);
        if (h.found && !rim_[h.triangle] && h.signedDistance < -0.001f) {
          next[t] = 1;
          break;
        }
      }
    }
    disabled_.swap(next);
    if (armSideQueries_)
      updateArmFacing();
  }

  BodyContact
  closest(const Vec3 &p,
          float maxDistance = std::numeric_limits<float>::infinity()) const {
    return closestFiltered(p, maxDistance, -1);
  }

  // Closest point among triangles of one part (overlap mask ignored).
  BodyContact closestInPart(const Vec3 &p, float maxDistance,
                            int8_t part) const {
    return closestFiltered(p, maxDistance, part);
  }
  // Closest point on the exterior surface, skipping the arm's outer faces (mode
  // 4 target; needs enableArmSideQueries).
  BodyContact closestExcludingArmOuter(const Vec3 &p, float maxDistance) const {
    return closestFiltered(p, maxDistance, -1, UINT32_MAX,
                           armOuter_.empty() ? nullptr : &armOuter_);
  }

private:
  BodyContact closestInTree(const Tree &tree, const Vec3 &p,
                            float maxDistance) const {
    return closestFiltered(p, maxDistance, 0, UINT32_MAX, nullptr, &tree);
  }

public:
private:
  // hint: a triangle likely to be (near) the nearest one, e.g. the particle's
  // nearest triangle in the previous query. Its distance seeds the search bound
  // so the BVH prunes more; the result is still the exact nearest point (the
  // hint only wins exact distance ties, which yield the same surface point).
  // exclude (optional, one flag per triangle): further triangles skipped by a
  // full (part < 0) query. treeOverride: traverse this tree instead (as a part
  // query: no overlap mask, no crease sign). behindOnly: only triangles whose
  // plane has p on its inner side (exterior-hull target for a point inside the
  // body).
  BodyContact closestFiltered(const Vec3 &p, float maxDistance, int part,
                              uint32_t hint = UINT32_MAX,
                              const std::vector<char> *exclude = nullptr,
                              const Tree *treeOverride = nullptr,
                              bool behindOnly = false) const {
    BodyContact c;
    if (treeOverride)
      part = 0;
    else if (part >= 0)
      ensurePartTreesRefit();
    // Part queries traverse that part's own tree; full queries the main tree,
    // skipping culled triangles.
    const Tree &tree =
        treeOverride ? *treeOverride
                     : (part >= 0 ? partTrees_[std::clamp(part, 0, 3)] : tree_);
    const std::vector<Node> &nodes_ = tree.nodes;
    const std::vector<uint32_t> &order_ = tree.order;
    if (nodes_.empty())
      return c;
    const glm::dvec3 pd(p);
    double best2 = std::isfinite(maxDistance)
                       ? double(maxDistance) * maxDistance
                       : std::numeric_limits<double>::infinity();
    TriangleClosestPoint bestCp;
    uint32_t bestTri = UINT32_MAX;
    if (part < 0 && !behindOnly && hint < triangleCount() &&
        (disabled_.empty() || !disabled_[hint]) &&
        (!exclude || !(*exclude)[hint])) {
      const glm::dvec3 a(query_[indices_[3 * hint]]),
          b(query_[indices_[3 * hint + 1]]), cc(query_[indices_[3 * hint + 2]]);
      const TriangleClosestPoint cp = closestPointOnTriangle(pd, a, b, cc);
      if (cp.distanceSquared < best2) {
        best2 = cp.distanceSquared;
        bestCp = cp;
        bestTri = hint;
      }
    }
    struct StackItem {
      uint32_t node;
      float d2;
    };
    StackItem stack[96];
    int sp = 0;
    const float rootD2 = boxDistance2(nodes_[0], p);
    if (rootD2 <= best2)
      stack[sp++] = {0u, rootD2};
    while (sp) {
      const StackItem top = stack[--sp];
      if (top.d2 > best2)
        continue;
      const Node &nd = nodes_[top.node];
      if (nd.count) {
        for (uint32_t k = 0; k < nd.count; ++k) {
          const uint32_t t = order_[nd.first + k];
          if (t == bestTri && t == hint)
            continue; // already evaluated as the warm-start candidate
          if (part < 0 && !disabled_.empty() && disabled_[t])
            continue;
          if (part < 0 && exclude && (*exclude)[t])
            continue;
          const Vec3 &fa = query_[indices_[3 * t]];
          const Vec3 &fb = query_[indices_[3 * t + 1]];
          const Vec3 &fc = query_[indices_[3 * t + 2]];
          if (behindOnly &&
              glm::dot(p - fa, glm::cross(fb - fa, fc - fa)) > 0.0f)
            continue;
          // Same pruning rule as for BVH nodes, applied to the triangle's own
          // bounding box.
          {
            const Vec3 lo = glm::min(glm::min(fa, fb), fc),
                       hi = glm::max(glm::max(fa, fb), fc);
            const Vec3 dd = glm::max(glm::max(lo - p, p - hi), Vec3(0.0f));
            if (glm::dot(dd, dd) > best2)
              continue;
          }
          const glm::dvec3 a(fa), b(fb), cc(fc);
          const TriangleClosestPoint cp = closestPointOnTriangle(pd, a, b, cc);
          if (cp.distanceSquared < best2) {
            best2 = cp.distanceSquared;
            bestCp = cp;
            bestTri = t;
          }
        }
      } else {
        uint32_t l = nd.left, r = nd.right;
        float dl = boxDistance2(nodes_[l], p), dr = boxDistance2(nodes_[r], p);
        if (dl < dr) {
          if (dr <= best2 && sp < 96)
            stack[sp++] = {r, dr};
          if (dl <= best2 && sp < 96)
            stack[sp++] = {l, dl};
        } else {
          if (dl <= best2 && sp < 96)
            stack[sp++] = {l, dl};
          if (dr <= best2 && sp < 96)
            stack[sp++] = {r, dr};
        }
      }
    }
    if (bestTri == UINT32_MAX)
      return c;
    c.found = true;
    c.triangle = bestTri;
    c.point = Vec3(bestCp.point);
    c.barycentric = Vec3(bestCp.barycentric);
    const Vec3 n = c.barycentric.x * normals_[indices_[3 * bestTri]] +
                   c.barycentric.y * normals_[indices_[3 * bestTri + 1]] +
                   c.barycentric.z * normals_[indices_[3 * bestTri + 2]];
    const float ln = glm::length(n);
    c.normal = ln > 1e-12f ? n / ln : faceNormal(bestTri);
    const float d = static_cast<float>(std::sqrt(best2));
    c.signedDistance = glm::dot(p - c.point, c.normal) < 0.0f ? -d : d;
    // Exterior hull, overlap neighbourhood: the normal does not tell the side;
    // the winding number does. A point inside the body that is in front of its
    // nearest exterior face is inside another part whose surface there is
    // culled: the nearest exterior face it is behind is the way out (for a
    // point inside the union, the nearest boundary point always has the point
    // on its inner side).
    if (part < 0 && exteriorHull_ && !behindOnly && !creaseTri_.empty() &&
        creaseTri_[bestTri]) {
      const bool inside = insideBody(p);
      c.signedDistance = inside ? -d : d;
      if (inside && behindTarget_ &&
          glm::dot(p - c.point, faceNormal(bestTri)) > 0.0f) {
        BodyContact b = closestFiltered(p, maxDistance, -1, UINT32_MAX, exclude,
                                        nullptr, true);
        if (b.found) {
          b.signedDistance = -std::abs(b.signedDistance);
          return b;
        }
      }
    }
    return c;
  }

public:
  // Surface point of a stored contact at the current interpolated pose (for
  // surface-bound attachments).
  Vec3 surfacePoint(uint32_t triangle, const Vec3 &bary) const {
    return bary.x * query_[indices_[3 * triangle]] +
           bary.y * query_[indices_[3 * triangle + 1]] +
           bary.z * query_[indices_[3 * triangle + 2]];
  }
  Vec3 surfaceNormal(uint32_t triangle, const Vec3 &bary) const {
    const Vec3 n = bary.x * normals_[indices_[3 * triangle]] +
                   bary.y * normals_[indices_[3 * triangle + 1]] +
                   bary.z * normals_[indices_[3 * triangle + 2]];
    const float l = glm::length(n);
    return l > 1e-12f ? n / l : faceNormal(triangle);
  }

  // Orthonormal frame at a stored contact (normal = interpolated normal,
  // tangent = first triangle edge projected), for attachments that keep an
  // exact offset from the surface.
  void surfaceFrame(uint32_t triangle, const Vec3 &bary, Vec3 &T, Vec3 &B,
                    Vec3 &N) const {
    N = surfaceNormal(triangle, bary);
    const Vec3 e =
        query_[indices_[3 * triangle + 1]] - query_[indices_[3 * triangle]];
    T = e - N * glm::dot(e, N);
    const float l = glm::length(T);
    T = l > 1e-12f ? T / l
                   : (std::abs(N.x) < 0.9f
                          ? glm::normalize(glm::cross(N, Vec3(1, 0, 0)))
                          : glm::normalize(glm::cross(N, Vec3(0, 1, 0))));
    B = glm::cross(N, T);
  }

  // Pushes free particles (invMass > 0) to at least `thickness` outside the
  // body. If prevPositions is given, position-based friction removes `friction`
  // (0..1) of the particle's tangential motion relative to the body surface
  // over the last substep.
  //
  // Optional cache (performance only, results unchanged): lastTriangle
  // warm-starts each particle's nearest-triangle search; `only` restricts the
  // pass to flagged particles; `corrected` reports which particles were moved.
  struct ProjectionCache {
    std::vector<uint32_t> lastTriangle;
    std::vector<char> corrected;
    const std::vector<char> *only = nullptr;
    // Optional per-particle friction (multi-garment outfits, phase 13): when
    // set, particle i uses (*friction)[i] instead of project()'s scalar
    // `friction`. nullptr (the default): the scalar, unchanged arithmetic.
    const std::vector<float> *friction = nullptr;
    // Coulomb friction (phase 18, opt-in; false: the slip damping above). The
    // friction value is then a coefficient mu: a particle loses at most
    // mu x (its normal correction) of tangential slip, so cloth that is only
    // lightly in contact can slide and cloth pressed on the body sticks.
    bool coulomb = false;
    const std::vector<uint8_t> *coulombPer = nullptr; // or per particle
    // Coulomb friction against the cloth's tension (phase 19, opt-in; null:
    // off). The solver satisfies stretch by displacement, so after it friction
    // would hold cloth however hard it pulls. With `pull` (N, the elastic force
    // on each particle from its true stiffness) a particle is held only as far
    // as fr * N reaches: N is the pull towards the body plus the contact's own
    // force (inertia[i] * correction, at most pressure[i]).
    const std::vector<Vec3> *pull = nullptr;
    const std::vector<float> *inertia = nullptr;  // mass / substep^2, N/m
    const std::vector<float> *pressure = nullptr; // N
    // Cloth squeezed between two parts of the body, an arm against the trunk
    // (phase 19, opt-in): where both offsets do not fit, it rests halfway
    // instead of being pushed off one skin into the other.
    bool halfway = false;
  };

  // Optional arm-side rule for cloth that hangs between the arms and the torso
  // (bodice, skirt). `trunk` flags those particles. Mode 0: off. Mode 1: they
  // do not collide with the arms at all. Mode 2: only the arm surface that
  // faces the torso pushes them, towards the torso, and the torso has the last
  // word. Without this rule, a particle reached by a limb goes to the nearest
  // surface whichever side it came from, so it can be expelled through the arm
  // to its outer side and the cloth then lies over the arm
  // (SCHOOL_UNIFORM_ROLLUP_ROOT_CAUSE.md). Needs configureOverlapParts. Mode 4
  // (side-keeping): the ordinary exterior-surface projection, except that a
  // particle inside the arm whose nearest exterior point is an outer arm face
  // (facing <= minFacing) goes to the nearest other exterior point instead.
  // With the exterior hull that is the crease or the arm's torso side, outside
  // the whole body; maxPush is not used.
  struct ArmSideRule {
    int mode = 0;
    std::vector<uint8_t> trunk;
    float minFacing = 0.0f; // mode 2: an arm surface pushes if normal .
                            // (direction to the torso) exceeds this
    float maxPush = 1.0f; // mode 2: a particle further than this inside the arm
                          // is not pushed (it did not just reach that surface)
  };
  // Builds the arm-free query tree used by the rule (no effect on any other
  // query).
  void enableArmSideQueries(float outerFacing = -0.6f) {
    if (triPart_.empty())
      return;
    armOuterFacing_ = outerFacing;
    if (partTrees_[0].nodes.empty()) {
      std::vector<uint32_t> tris;
      for (size_t t = 0; t < triangleCount(); ++t)
        if (triPart_[t] != 2 && triPart_[t] != 3)
          tris.push_back(static_cast<uint32_t>(t));
      buildTreeOver(partTrees_[0], std::move(tris));
      refit(partTrees_[0]);
    }
    if (!armSideQueries_) {
      // Mode 4: arm triangles by the majority label of their corners (junction
      // band included), and the body without them, for the facing test.
      armTri_.assign(triangleCount(), 0);
      std::vector<uint32_t> rest;
      for (size_t t = 0; t < triangleCount(); ++t) {
        const int8_t a = vertexPart_[indices_[3 * t]],
                     b = vertexPart_[indices_[3 * t + 1]],
                     c = vertexPart_[indices_[3 * t + 2]];
        const int8_t m = (a == b || a == c) ? a : (b == c ? b : 0);
        armTri_[t] = (m == 2 || m == 3) ? 1 : 0;
        if (!armTri_[t])
          rest.push_back(static_cast<uint32_t>(t));
      }
      buildTreeOver(nonArmTree_, std::move(rest));
      refit(nonArmTree_);
      armSideQueries_ = true;
    }
    updateArmFacing();
  }

  // Exterior arm triangles facing away from the rest of the body: normal .
  // (direction from the centroid to the nearest non-arm surface point within 15
  // cm) <= armOuterFacing_. Per frame, for the end-of-frame pose.
  void updateArmFacing() {
    if (!armSideQueries_)
      return;
    armOuter_.assign(triangleCount(), 0);
    // CharacterCreator: independent closest-point queries per triangle (const
    // tree reads, one output element each), so parallel and deterministic.
    const long long ntl = static_cast<long long>(triangleCount());
#pragma omp parallel for schedule(dynamic, 64) if (ntl > 4096)
    for (long long ti = 0; ti < ntl; ++ti) {
      const size_t t = static_cast<size_t>(ti);
      if (!armTri_[t] || (!disabled_.empty() && disabled_[t]))
        continue;
      const Vec3 a = query_[indices_[3 * t]], b = query_[indices_[3 * t + 1]],
                 c = query_[indices_[3 * t + 2]];
      const Vec3 centroid = (a + b + c) / 3.0f;
      const BodyContact h = closestInTree(nonArmTree_, centroid, 0.15f);
      if (!h.found)
        continue;
      const Vec3 to = h.point - centroid;
      const float l = glm::length(to);
      const Vec3 n = faceNormal(static_cast<uint32_t>(t));
      if (l > 1e-6f && glm::dot(n, to) / l <= armOuterFacing_)
        armOuter_[t] = 1;
    }
  }
  bool triangleArmOuter(uint32_t t) const {
    return !armOuter_.empty() && armOuter_[t];
  }
  // Signed distance of proxy vertex v (current query pose) to the body without
  // the arms (needs enableArmSideQueries; +inf if not available or nothing
  // within maxDistance). Used to tell a hand that has room for cloth from one
  // that is sunk in or pressed against the thigh
  // (SCHOOL_UNIFORM_HAND_SKIRT_CONTACT_FEASIBILITY.md).
  float clearanceToNonArm(uint32_t v, float maxDistance) const {
    if (!armSideQueries_ || nonArmTree_.nodes.empty())
      return std::numeric_limits<float>::infinity();
    const BodyContact c = closestInTree(nonArmTree_, query_[v], maxDistance);
    return c.found ? c.signedDistance : std::numeric_limits<float>::infinity();
  }

  ProjectionStats project(std::vector<Vec3> &positions,
                          const std::vector<float> &invMass, float thickness,
                          const std::vector<Vec3> *prevPositions = nullptr,
                          float friction = 0.0f,
                          ProjectionCache *cache = nullptr,
                          const ArmSideRule *armSide = nullptr) const {
    ProjectionStats s;
    const float searchRadius = thickness + queryMargin_;
    if (cache) {
      if (cache->lastTriangle.size() != positions.size())
        cache->lastTriangle.assign(positions.size(), UINT32_MAX);
      cache->corrected.assign(positions.size(), 0);
    }
    // Parallel projection (Phase 19, upstreamed from FaceBuilder): per-particle projections are independent (each writes only positions[i] and cache index i), so
    // they run in parallel; the statistics are merged afterwards. The lazily refitted part trees are refreshed once,
    // up front, so the concurrent queries only read the collider.
    ensurePartTreesRefit();
    auto one = [&](size_t i, ProjectionStats &s) {
      if (i < invMass.size() && invMass[i] <= 0.0f)
        return;
      if (cache && cache->only && !(*cache->only)[i])
        return;
      Vec3 &p = positions[i];
      const bool trunk = armSide != nullptr && armSide->mode != 0 &&
                         i < armSide->trunk.size() && armSide->trunk[i] &&
                         overlapEnabled_;
      const bool sideKeeping = trunk && armSide->mode == 4;
      if (trunk && (armSide->mode == 2 || armSide->mode == 3))
        projectOntoInnerArmFace(p, thickness, searchRadius, armSide->minFacing,
                                armSide->maxPush, armSide->mode == 3, s, cache,
                                i);
      // Modes 1-3, trunk cloth: the arms are handled above, and the torso under
      // an arm is real surface for it (the overlap mask describes the hull seen
      // from outside the arm, which this cloth is not). Mode 4: the ordinary
      // exterior-surface query; only when it would put a particle that is
      // inside the arm onto the arm's outer face is the target the nearest
      // exterior point that is not an outer arm face instead (the crease or the
      // arm's torso side): the cloth leaves the body on the side it came from.
      BodyContact c = (trunk && !sideKeeping)
                          ? closestFiltered(p, searchRadius, 0)
                          : (cache ? closestFiltered(p, searchRadius, -1,
                                                     cache->lastTriangle[i])
                                   : closest(p, searchRadius));
      if (cache && c.found && (!trunk || sideKeeping))
        cache->lastTriangle[i] = c.triangle;
      bool inside = false;
      if (sideKeeping && c.found && c.signedDistance < 0.0f &&
          triangleArmOuter(c.triangle)) {
        const BodyContact alt = closestExcludingArmOuter(p, searchRadius);
        if (alt.found) {
          c = alt;
          inside = true;
          ++s.sideKept;
        }
      }
      if (!c.found || (!inside && c.signedDistance >= thickness))
        return;
      if (cache)
        cache->corrected[i] = 1;
      const Vec3 corrected = c.point + c.normal * thickness;
      const float magnitude = glm::length(corrected - p);
      p = corrected;
      const float fr = (cache && cache->friction && i < cache->friction->size())
                           ? (*cache->friction)[i]
                           : friction;
      if (prevPositions && fr > 0.0f && i < prevPositions->size()) {
        const Vec3 bodyNow = c.point;
        const Vec3 bodyBefore =
            c.barycentric.x * queryPrev_[indices_[3 * c.triangle]] +
            c.barycentric.y * queryPrev_[indices_[3 * c.triangle + 1]] +
            c.barycentric.z * queryPrev_[indices_[3 * c.triangle + 2]];
        Vec3 relative = (p - (*prevPositions)[i]) - (bodyNow - bodyBefore);
        relative -= c.normal * glm::dot(relative, c.normal);
        if (cache && (cache->coulomb ||
                      (cache->coulombPer && i < cache->coulombPer->size() &&
                       (*cache->coulombPer)[i]))) {
          const float slip = glm::length(relative);
          float held = std::min(slip, fr * magnitude);
          if (cache->pull) {
            const Vec3 &f = (*cache->pull)[i];
            const float in = -glm::dot(f, c.normal);
            const float along = glm::length(f + c.normal * in);
            const float grip =
                fr * (std::max(in, 0.0f) + std::min((*cache->inertia)[i] * magnitude, (*cache->pressure)[i]));
            if (along > grip)
              held *= grip / along;
          }
          if (slip > 1e-12f)
            p -= relative * (held / slip);
          s.sumFriction += held;
        } else {
        p -= relative * std::clamp(fr, 0.0f, 1.0f);
        s.sumFriction +=
            glm::length(relative) * std::clamp(fr, 0.0f, 1.0f);
        }
      }
      // Exterior hull, contact at a crease: the offset along one face's normal
      // can end inside the other part. The free space at a concave crease is
      // locally the intersection of the two half-spaces outside the faces, so
      // alternating projections (each to `thickness` from the then-nearest
      // exterior point, along the closest-point direction) converge into it.
      if (exteriorHull_ && !creaseTri_.empty() && creaseTri_[c.triangle]) {
        for (int k = 0; k < 4; ++k) {
          const BodyContact h = closestFiltered(
              p, searchRadius, -1, UINT32_MAX,
              sideKeeping && !armOuter_.empty() ? &armOuter_ : nullptr);
          if (!h.found || h.signedDistance >= thickness * 0.999f)
            break;
          Vec3 dir = p - h.point;
          const float l = glm::length(dir);
          dir = l > 1e-7f ? dir / l * (h.signedDistance < 0.0f ? -1.0f : 1.0f)
                          : h.normal;
          p = h.point + dir * thickness;
          ++s.creaseIterations;
        }
      }
      if (cache && cache->halfway) {
        const BodyContact o = closestFiltered(p, searchRadius, -1, c.triangle);
        if (o.found && o.signedDistance < thickness * 0.98f &&
            glm::dot(o.normal, c.normal) < -0.3f)
          p += o.normal * (0.5f * (thickness - o.signedDistance));
      }
      s.corrected++;
      s.maxCorrection = std::max(s.maxCorrection, magnitude);
      s.sumCorrection += magnitude;
    };
#pragma omp parallel if (positions.size() > 512)
    {
      ProjectionStats local;
#pragma omp for schedule(dynamic, 64) nowait
      for (long i = 0; i < static_cast<long>(positions.size()); ++i)
        one(static_cast<size_t>(i), local);
#pragma omp critical(clo3d_project_stats)
      {
        s.corrected += local.corrected;
        s.sideKept += local.sideKept;
        s.creaseIterations += local.creaseIterations;
        s.maxCorrection = std::max(s.maxCorrection, local.maxCorrection);
        s.sumCorrection += local.sumCorrection;
        s.sumFriction += local.sumFriction;
      }
    }
    return s;
  }

  PenetrationStats measure(const std::vector<Vec3> &positions,
                           float thickness = 0.0f,
                           const std::vector<float> *invMass = nullptr) const {
    // Unbounded nearest-surface query: a measurement must not miss particles
    // that are deep inside the body.
    PenetrationStats s;
    double sum = 0.0;
    for (size_t i = 0; i < positions.size(); ++i) {
      if (invMass && i < invMass->size() && (*invMass)[i] <= 0.0f)
        continue;
      const Vec3 &p = positions[i];
      if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
        s.finite = false;
        continue;
      }
      s.particles++;
      const BodyContact c = closest(p);
      if (!c.found)
        continue;
      if (c.signedDistance < thickness)
        s.withinThickness++;
      if (c.signedDistance < 0.0f) {
        s.penetrating++;
        s.maxDepth = std::max(s.maxDepth, -c.signedDistance);
        sum += -c.signedDistance;
      }
    }
    s.meanDepth =
        s.penetrating ? static_cast<float>(sum / s.penetrating) : 0.0f;
    return s;
  }

  // Particles deeper than this inside the surface are not found by the bounded
  // search used by project()/measure().
  void setQueryMargin(float metres) { queryMargin_ = std::max(metres, 0.005f); }
  float queryMargin() const { return queryMargin_; }

private:
  // Mode 2 of ArmSideRule: moves p off the arm's torso-facing surface. A
  // particle whose nearest arm surface faces away from the torso is left where
  // it is: it is inside the arm or beyond it, and pushing it would put it over
  // the arm.
  void projectOntoInnerArmFace(Vec3 &p, float thickness, float searchRadius,
                               float minFacing, float maxPush, bool walkBack,
                               ProjectionStats &s, ProjectionCache *cache,
                               size_t i) const {
    const auto nearestArm = [&](const Vec3 &q) {
      BodyContact a = closestFiltered(q, searchRadius, 2);
      const BodyContact b = closestFiltered(q, searchRadius, 3);
      if (b.found &&
          (!a.found || std::abs(b.signedDistance) < std::abs(a.signedDistance)))
        a = b;
      return a;
    };
    BodyContact a = nearestArm(p);
    if (!a.found || a.signedDistance >= thickness)
      return;
    if (!walkBack && thickness - a.signedDistance > maxPush)
      return;
    const BodyContact torso = closestFiltered(a.point, 1.0f, 1);
    if (!torso.found)
      return;
    const Vec3 toTorso = torso.point - a.point;
    const float toTorsoLength = glm::length(toTorso);
    if (toTorsoLength > 1e-6f &&
        glm::dot(a.normal, toTorso) / toTorsoLength <= minFacing) {
      // Nearest surface is the far side of the arm. Mode 3: only if the
      // particle is inside the arm, walk it across towards the torso, up to the
      // arm's largest width, until the nearest arm surface is one that may push
      // it.
      if (!walkBack || a.signedDistance >= 0.0f)
        return;
      const Vec3 step = (toTorso / toTorsoLength) * 0.01f;
      Vec3 q = p;
      bool found = false;
      for (int k = 0; k < 12 && !found; ++k) {
        q += step;
        const BodyContact h = nearestArm(q);
        if (!h.found)
          break;
        const BodyContact t = closestFiltered(h.point, 1.0f, 1);
        if (!t.found)
          break;
        const Vec3 d = t.point - h.point;
        const float dl = glm::length(d);
        if (dl > 1e-6f && glm::dot(h.normal, d) / dl > minFacing) {
          a = h;
          found = true;
        }
      }
      if (!found)
        return;
    }
    const Vec3 corrected = a.point + a.normal * thickness;
    s.maxCorrection = std::max(s.maxCorrection, glm::length(corrected - p));
    s.sumCorrection += glm::length(corrected - p);
    s.corrected++;
    p = corrected;
    if (cache)
      cache->corrected[i] = 1;
  }

  static float boxDistance2(const Node &n, const Vec3 &p) {
    const Vec3 d = glm::max(glm::max(n.lo - p, p - n.hi), Vec3(0.0f));
    return glm::dot(d, d);
  }

  Vec3 faceNormal(uint32_t t) const {
    const Vec3 a = query_[indices_[3 * t]], b = query_[indices_[3 * t + 1]],
               c = query_[indices_[3 * t + 2]];
    const Vec3 n = glm::cross(b - a, c - a);
    const float l = glm::length(n);
    return l > 1e-20f ? n / l : Vec3(0, 1, 0);
  }

  void buildTree() {
    const uint32_t nt = static_cast<uint32_t>(indices_.size() / 3);
    std::vector<uint32_t> all(nt);
    for (uint32_t i = 0; i < nt; ++i)
      all[i] = i;
    buildTreeOver(tree_, std::move(all));
  }

  void buildTreeOver(Tree &tree, std::vector<uint32_t> triangles) {
    tree.order = std::move(triangles);
    tree.nodes.clear();
    if (tree.order.empty())
      return;
    tree.nodes.reserve(2 * tree.order.size());
    buildNode(tree, 0, static_cast<uint32_t>(tree.order.size()));
  }

  uint32_t buildNode(Tree &tree, uint32_t first, uint32_t count) {
    const uint32_t idx = static_cast<uint32_t>(tree.nodes.size());
    tree.nodes.emplace_back();
    if (count <= 4) {
      tree.nodes[idx].first = first;
      tree.nodes[idx].count = count;
      return idx;
    }
    Vec3 clo(std::numeric_limits<float>::max()),
        chi(-std::numeric_limits<float>::max());
    for (uint32_t k = 0; k < count; ++k) {
      const Vec3 c = centroid(tree.order[first + k]);
      clo = glm::min(clo, c);
      chi = glm::max(chi, c);
    }
    const Vec3 ext = chi - clo;
    const int axis =
        ext.x >= ext.y && ext.x >= ext.z ? 0 : (ext.y >= ext.z ? 1 : 2);
    const uint32_t mid = first + count / 2;
    std::nth_element(tree.order.begin() + first, tree.order.begin() + mid,
                     tree.order.begin() + first + count,
                     [&](uint32_t a, uint32_t b) {
                       return centroid(a)[axis] < centroid(b)[axis];
                     });
    const uint32_t l = buildNode(tree, first, mid - first);
    const uint32_t r = buildNode(tree, mid, first + count - mid);
    tree.nodes[idx].left = l;
    tree.nodes[idx].right = r;
    return idx;
  }

  Vec3 centroid(uint32_t t) const {
    return (current_[indices_[3 * t]] + current_[indices_[3 * t + 1]] +
            current_[indices_[3 * t + 2]]) /
           3.0f;
  }

  // Children always have larger indices than their parent, so a reverse sweep
  // refits bottom-up.
  void refit(Tree &tree) const {
    for (size_t n = tree.nodes.size(); n-- > 0;) {
      Node &nd = tree.nodes[n];
      if (nd.count) {
        Vec3 lo(std::numeric_limits<float>::max()),
            hi(-std::numeric_limits<float>::max());
        for (uint32_t k = 0; k < nd.count; ++k) {
          const uint32_t t = tree.order[nd.first + k];
          for (int j = 0; j < 3; ++j) {
            lo = glm::min(lo, query_[indices_[3 * t + j]]);
            hi = glm::max(hi, query_[indices_[3 * t + j]]);
          }
        }
        nd.lo = lo;
        nd.hi = hi;
      } else {
        nd.lo = glm::min(tree.nodes[nd.left].lo, tree.nodes[nd.right].lo);
        nd.hi = glm::max(tree.nodes[nd.left].hi, tree.nodes[nd.right].hi);
      }
    }
  }

  void ensurePartTreesRefit() const {
    if (!partTreesDirty_)
      return;
    for (Tree &t : partTrees_)
      refit(t);
    partTreesDirty_ = false;
  }

  void refit() {
    refit(tree_);
    partTreesDirty_ = true;
  }

  void refreshQueryGeometry() {
    if (normals_.size() != query_.size())
      normals_.assign(query_.size(), Vec3(0.0f));
    else
      std::fill(normals_.begin(), normals_.end(), Vec3(0.0f));
    for (size_t t = 0; t + 2 < indices_.size(); t += 3) {
      const Vec3 a = query_[indices_[t]], b = query_[indices_[t + 1]],
                 c = query_[indices_[t + 2]];
      const Vec3 n = glm::cross(b - a, c - a);
      normals_[indices_[t]] += n;
      normals_[indices_[t + 1]] += n;
      normals_[indices_[t + 2]] += n;
    }
    for (auto &n : normals_) {
      const float l = glm::length(n);
      if (l > 1e-20f)
        n /= l;
    }
    refit();
  }

  std::vector<uint32_t> sourceVertex_;
  std::vector<uint32_t> indices_;
  std::vector<Vec3> previous_, current_, query_, queryPrev_, normals_;
  Tree tree_;                 // all proxy triangles
  mutable Tree partTrees_[4]; // per overlap part (index 1 torso, 2 left arm, 3
                              // right arm); empty unless configured
  mutable bool partTreesDirty_ = false;
  std::vector<int8_t> triPart_; // per proxy triangle: 0 other / junction, 1
                                // torso, 2 left arm, 3 right arm
  std::vector<char> disabled_; // per proxy triangle: buried inside another part
                               // (overlap culling)
  std::vector<char>
      rim_; // per proxy triangle: on the open boundary of its part
  std::vector<int8_t>
      vertexPart_; // per proxy vertex: overlap label before junction handling
  std::vector<int8_t>
      vertexRegion_; // per proxy vertex: body region (e.g. skinning segment),
                     // exterior-hull prefilter
  bool exteriorHull_ = false; // winding-number exterior hull instead of the
                              // label-based overlap mask
  bool behindTarget_ = true;
  bool substepFrictionReference_ =
      false;                    // see setInterpolation (off: legacy behaviour)
  bool frameStart_ = false;     // update() ran and no substep interpolation yet
  std::vector<char> creaseTri_; // exterior triangles sharing a vertex with a
                                // buried one (sign by winding number)
  bool armSideQueries_ = false;
  std::vector<char>
      armTri_; // per proxy triangle: arm by the majority label of its corners
  std::vector<char> armOuter_; // per proxy triangle: exterior arm face turned
                               // away from the rest of the body
  Tree nonArmTree_;            // every triangle that is not armTri_
  float armOuterFacing_ = -0.6f;
  bool overlapEnabled_ = false;
  float alpha_ = 1.0f;
  bool moving_ = false;
  float queryMargin_ = 0.10f; // search radius beyond the thickness; 4 cm let
                              // fast motions tunnel past it
};

} // namespace clo3d
