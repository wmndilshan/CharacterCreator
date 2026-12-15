// clo3d::DeformableBodyCollider exterior hull (app/third_party/clo3d/scene/DeformableBodyCollider.h).
//
// The burial tests of updateExteriorMask() run in parallel (OpenMP). This checks, on a self-intersecting closed proxy
// (two interpenetrating subdivided boxes, the situation of an arm sunk into the torso), that
//   * the mask equals the serial definition evaluated here through the public API, triangle by triangle, and
//   * it is the same from one update to the next and across thread counts (deterministic),
//   * buried triangles are exactly the ones inside the other box (sanity of the fixture).
#include "scene/DeformableBodyCollider.h"

#include <cmath>
#include <cstdio>
#include <vector>
#ifdef _OPENMP
#include <omp.h>
#endif

using clo3d::Vec3;

static int gFail = 0;
#define CHECK(c)                                                                          \
    do {                                                                                  \
        if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); ++gFail; }   \
    } while (0)

// closed, outward-wound box [lo, hi] with n x n quads per face
static void addBox(clo3d::GarmentMesh& m, Vec3 lo, Vec3 hi, int n) {
    auto face = [&](Vec3 o, Vec3 u, Vec3 v) {   // o + s*u + t*v, normal = u x v (outward)
        const uint32_t base = uint32_t(m.vertices.size());
        for (int j = 0; j <= n; ++j)
            for (int i = 0; i <= n; ++i) m.vertices.push_back(o + u * (float(i) / n) + v * (float(j) / n));
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i) {
                const uint32_t a = base + uint32_t(j * (n + 1) + i), b = a + 1, c = a + uint32_t(n + 1), d = c + 1;
                m.indices.insert(m.indices.end(), {a, b, d, a, d, c});
            }
    };
    const Vec3 e = hi - lo;
    const Vec3 X(e.x, 0, 0), Y(0, e.y, 0), Z(0, 0, e.z);
    face(lo, Y, X);                    // -z
    face(lo + Z, X, Y);                // +z
    face(lo, X, Z);                    // -y
    face(lo + Y, Z, X);                // +y
    face(lo, Z, Y);                    // -x
    face(lo + X, Y, Z);                // +x
}

int main() {
    clo3d::GarmentMesh m;
    addBox(m, Vec3(-0.10f, -0.10f, -0.10f), Vec3(0.10f, 0.10f, 0.10f), 14);   // "torso"
    addBox(m, Vec3(0.04f, -0.03f, -0.03f), Vec3(0.30f, 0.03f, 0.03f), 10);    // "arm" sunk into it
    clo3d::DeformableBodyCollider col;
    CHECK(col.build(m));
    col.setExteriorHull(true);
    const size_t nt = col.triangleCount();
    CHECK(nt == m.indices.size() / 3);

    // serial reference: the definition in updateExteriorMask (no vertex regions: every vertex is a candidate)
    std::vector<char> buriedV(col.vertexCount(), 0);
    for (uint32_t v = 0; v < col.vertexCount(); ++v)
        buriedV[v] = col.insideBody(col.queryVertexPosition(v) + col.queryVertexNormal(v) * 0.001f) ? 1 : 0;
    size_t mismatches = 0, culled = 0, insideOther = 0, culledInsideOther = 0;
    for (uint32_t t = 0; t < nt; ++t) {
        const Vec3 a = col.triangleQueryVertex(t, 0), b = col.triangleQueryVertex(t, 1), c = col.triangleQueryVertex(t, 2);
        const Vec3 n = glm::cross(b - a, c - a);
        const float l = glm::length(n);
        bool ref = false;
        if (l >= 1e-20f)
            ref = buriedV[col.triangleVertex(t, 0)] || buriedV[col.triangleVertex(t, 1)] || buriedV[col.triangleVertex(t, 2)] ||
                  col.insideBody((a + b + c) / 3.0f + n * (0.001f / l));
        if (ref != col.triangleCulled(t)) ++mismatches;
        culled += col.triangleCulled(t) ? 1 : 0;
        // fixture sanity: a triangle whose centroid is strictly inside the other box must be culled
        const Vec3 g = (a + b + c) / 3.0f;
        const bool inTorso = std::abs(g.x) < 0.099f && std::abs(g.y) < 0.099f && std::abs(g.z) < 0.099f;
        const bool inArm = g.x > 0.041f && g.x < 0.299f && std::abs(g.y) < 0.029f && std::abs(g.z) < 0.029f;
        const bool armTri = t >= (14 * 14 * 2 * 6);
        if ((armTri && inTorso) || (!armTri && inArm)) {
            ++insideOther;
            culledInsideOther += col.triangleCulled(t) ? 1 : 0;
        }
    }
    std::printf("triangles %zu, culled %zu, inside the other part %zu (culled %zu), mismatches vs serial %zu\n", nt, culled,
                insideOther, culledInsideOther, mismatches);
    CHECK(mismatches == 0);
    CHECK(insideOther > 0 && culledInsideOther == insideOther);
    CHECK(culled < nt / 2);

    // deterministic across updates and thread counts
    std::vector<char> first(nt);
    for (uint32_t t = 0; t < nt; ++t) first[t] = col.triangleCulled(t);
    std::vector<Vec3> pose = m.vertices;
    for (int threads : {1, 2, 4, 8}) {
#ifdef _OPENMP
        omp_set_num_threads(threads);
#else
        (void)threads;
#endif
        col.update(pose);
        size_t diff = 0;
        for (uint32_t t = 0; t < nt; ++t) diff += (first[t] != col.triangleCulled(t)) ? 1 : 0;
        CHECK(diff == 0);
    }

    std::printf(gFail ? "body_collider_test: %d FAILED\n" : "body_collider_test: all passed\n", gFail);
    return gFail ? 1 : 0;
}
