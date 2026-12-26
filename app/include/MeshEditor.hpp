#pragma once
// Phase 20 Face Mesh editor: component selection and sculpting on the real head mesh (all 26,622 vertices / 48k triangles
// of the loaded OBJ, not a set of floating handles).
//   * topology: triangles from the OBJ faces, vertex adjacency, unique edges, per-triangle component (skin / eye / lash /
//     mouth interior / hair cap) from the anatomical region map (assets/heads/<head>_regions.json, pipeline/build_regions.py)
//   * picking: ray vs. the CURRENT deformed mesh through a BVH that is refit (not rebuilt) when the mesh moves; the nearest
//     hit along the ray is the visible surface, so geometry behind the face is never selected. Component filter: skin only
//     (default) or every component.
//   * selection: vertex / edge / face / region modes, add (Shift) / subtract (Ctrl), grow / shrink, soft-selection falloff
//   * sculpt brushes on a dense rest-frame offset layer (stored sparse in HeadSculptParams::meshIdx/meshDelta): grab, draw,
//     inflate, smooth, flatten, pinch; X-symmetry through a mirror vertex map; region locks; per-vertex displacement bound;
//     a fold guard that reverts a step on any triangle whose normal flips
//   * validation: flipped / degenerate triangles, max offset, edge-length distortion vs. the unsculpted mesh
//   * GL overlay: wireframe, selected faces / edges / vertices, soft-selection weights, normals (own tiny shader)
#include "AnatomyController.hpp"
#include "Mesh.hpp"
#include <GL/glew.h>
#include <glm/glm.hpp>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace fb {

struct MeshPickHit {
    bool hit = false;
    int tri = -1;              // triangle index (MeshEditor::tris())
    int vertex = -1;           // nearest corner of the hit triangle (OBJ vertex index)
    int edgeA = -1, edgeB = -1;   // nearest edge of the hit triangle
    glm::vec3 bary{0.0f};
    glm::vec3 pos{0.0f};       // head-local metres
    glm::vec3 normal{0.0f};    // geometric normal of the hit triangle (head-local)
    float t = 0.0f;
    int region = -1;
    bool snapped = false;      // landed on a silhouette / rim vertex the ray passed within snapTolRad (MeshEditor::pick)
};

enum class MeshSelMode : int { Vertex = 0, Edge = 1, Face = 2, Region = 3 };
enum class SculptBrush : int { Grab = 0, Draw = 1, Inflate = 2, Smooth = 3, Flatten = 4, Pinch = 5 };
const char* sculptBrushName(SculptBrush b);

struct MeshValidation {
    int flippedTris = 0;          // vs. the unsculpted mesh (same expression)
    int degenerateTris = 0;       // area < 1e-10 m^2
    float maxOffsetMm = 0.0f;     // largest |offset| of the sculpt layer
    float maxEdgeStretch = 1.0f;  // max edge length ratio sculpted / unsculpted
    float minEdgeStretch = 1.0f;
    int sculptedVertices = 0;
    std::vector<int> flippedTriIds;   // first 64 flipped triangles (diagnostics)
};

class MeshEditor {
public:
    bool init(const FaceMeshData& mesh, const std::string& regionsPath, std::string& err);
    bool ready() const { return ready_; }
    size_t vertexCount() const { return nV_; }
    const std::vector<glm::uvec3>& tris() const { return tris_; }
    size_t edgeCount() const { return edges_.size() / 2; }

    // regions
    int regionCount() const { return int(regionNames_.size()); }
    const std::string& regionName(int r) const;
    int regionOf(int v) const { return (v >= 0 && size_t(v) < vRegion_.size()) ? vRegion_[size_t(v)] : -1; }
    bool regionIsSkin(int r) const;
    std::vector<uint8_t> regionLocked;            // 1 = sculpt brush and transforms leave it untouched
    int mirrorOf(int v) const { return (v >= 0 && size_t(v) < mirror_.size()) ? mirror_[size_t(v)] : -1; }
    float mirrorCoverage() const { return mirrorCoverage_; }

    // landmarks (iBUG-68 embedded on this head's FLAME prefix; model side = inferred surface points, not measurements)
    bool hasLandmarks() const { return lmTri_.size() == 68; }
    glm::vec3 landmark(const std::vector<glm::vec3>& pos, int i) const;
    const glm::uvec3& landmarkTri(int i) const { return lmTri_[size_t(i)]; }
    const glm::vec3& landmarkBary(int i) const { return lmBary_[size_t(i)]; }

    // picking (positions = current deformed head-local mesh; call refit when they changed)
    void refit(const std::vector<glm::vec3>& pos);
    // snapTolRad > 0 (about half a pixel, see pixelAngle) lets a ray that passes a silhouette / rim vertex by less than that
    // angle select it when nothing nearer was hit and the vertex is visible; 0 = exact ray / triangle test only.
    MeshPickHit pick(const std::vector<glm::vec3>& pos, const glm::vec3& ro, const glm::vec3& rd, bool skinOnly,
                     float snapTolRad = 0.0f) const;
    // view ray through NDC (x, y) of proj * view * model, in model (head-local) space, computed in double precision
    static void viewRay(const glm::mat4& proj, const glm::mat4& view, const glm::mat4& model, double ndcX, double ndcY,
                        glm::vec3& ro, glm::vec3& rd);
    // NDC x, y and clip w of a model-space point (double precision)
    static glm::dvec3 projectNdc(const glm::mat4& proj, const glm::mat4& view, const glm::mat4& model, const glm::vec3& p);
    // angle subtended by one pixel at the centre of a viewport of heightPx with vertical field of view fovYDeg
    static float pixelAngle(float fovYDeg, int heightPx) {
        return 2.0f * std::tan(0.5f * fovYDeg * 0.017453292f) / float(heightPx > 0 ? heightPx : 1);
    }

    // selection
    MeshSelMode mode = MeshSelMode::Vertex;
    std::vector<uint8_t> selV;                    // per vertex
    std::vector<uint8_t> selF;                    // per triangle
    std::vector<uint64_t> selE;                   // packed (min << 32 | max)
    void clearSelection();
    void select(const MeshPickHit& h, bool add, bool subtract);
    void selectRegion(int r, bool add, bool subtract);
    void selectAll(bool skinOnly);
    void growSelection();
    void shrinkSelection();
    int selectedVertexCount() const;
    int selectedFaceCount() const;
    std::vector<int> selectionVertices() const;   // union of selected vertices / edge ends / face corners
    glm::vec3 selectionCentroid(const std::vector<glm::vec3>& pos) const;
    // soft selection: weight 1 on the selection, smooth falloff to 0 at radiusMm (surface-coherent: Euclidean distance limited
    // to vertices reachable through the mesh within 1.6 x radius)
    std::vector<float> softWeights(const std::vector<glm::vec3>& pos, float radiusMm) const;

    // sculpt layer (dense, rest frame)
    std::vector<glm::vec3> layer;
    void loadLayer(const HeadSculptParams& sc);
    void storeLayer(HeadSculptParams& sc) const;  // sparse, |d| > 1e-7 m

    struct Brush {
        SculptBrush type = SculptBrush::Draw;
        float radiusMm = 10.0f;
        float strength = 0.5f;          // 0..1
        bool symmetry = true;
        bool invert = false;            // Ctrl: draw inwards / deflate
        float maxOffsetMm = 15.0f;      // per-vertex bound
        bool frontOnly = true;          // skip vertices facing away from the hit normal (no back-of-lip / back-of-ear bleed)
    } brush;
    void beginStroke(const std::vector<glm::vec3>& pos, const MeshPickHit& h);
    // one dab at h (Draw/Inflate/Smooth/Flatten/Pinch) or a drag by delta (Grab, head-local metres). Returns vertices moved.
    int strokeDab(const std::vector<glm::vec3>& pos, const MeshPickHit& h, const glm::vec3& grabDelta);
    void endStroke();
    bool stroking() const { return stroking_; }
    int foldReverts() const { return foldReverts_; }
    // selection transform with soft falloff (head-local metres / scale about the selection centroid)
    int transformSelection(const std::vector<glm::vec3>& pos, const glm::vec3& translate, float scale, float softRadiusMm);

    // named points of the face that can be moved by exact millimetres. A marker is one skin vertex; where it is comes from the
    // sculpt layer, so undo, save and the brushes all agree with it.
    struct Marker { std::string id, name; int v = -1; bool pinned = false; bool custom = false; };
    std::vector<Marker> markers;
    void buildMarkers(const std::vector<glm::vec3>& restPos);          // the standard set, from the landmarks
    int markerIndex(const std::string& id) const;
    int addMarker(int vertex, const std::string& name);                // returns the index
    glm::vec3 markerOffsetMm(int i) const { return layer[size_t(markers[size_t(i)].v)] * 1000.0f; }
    struct MarkerMove {
        float reachMm = 25.0f;        // how far the surface follows
        float smoothing = 0.3f;       // [0, 1] evens out the change
        bool stabilise = true;        // the other markers hold their place
        bool symmetry = true;
    };
    // the marker ends exactly at this offset from the unsculpted face; pinned markers stay put. Returns vertices moved
    int moveMarker(const std::vector<glm::vec3>& pos, int i, const glm::vec3& offsetMm, const MarkerMove& o);

    // validation of the sculpted mesh against the same mesh without the layer
    MeshValidation validate(const std::vector<glm::vec3>& sculpted, const std::vector<glm::vec3>& unsculpted) const;

    // overlay (MVP = proj * view * headModel)
    struct Overlay {
        bool wire = true, selection = true, soft = true, normals = false;
        glm::vec4 wireColor{0.55f, 0.75f, 0.95f, 0.28f};   // Phase 20 display modes draw it dark like the body wire
        float softRadiusMm = 0.0f;
        int hoverVertex = -1, hoverTri = -1;
    } overlay;
    void drawOverlay(const glm::mat4& mvp, const std::vector<glm::vec3>& pos, const std::vector<glm::vec3>& normals);
    void releaseGL();

private:
    bool ready_ = false;
    size_t nV_ = 0;
    std::vector<glm::uvec3> tris_;
    std::vector<uint8_t> triSkin_;
    std::vector<uint8_t> triClass_;               // 0 skin, 1 blocking (eyes, mouth interior), 2 see-through (lashes, hair cap/tie)
    std::vector<std::vector<uint32_t>> adj_;      // vertex -> neighbour vertices
    std::vector<std::vector<uint32_t>> vTris_;    // vertex -> incident triangles
    std::vector<uint32_t> edges_;                 // unique edges, pairs
    std::vector<int> vRegion_;
    std::vector<int> mirror_;
    float mirrorCoverage_ = 0.0f;
    std::vector<std::string> regionNames_;
    std::vector<uint8_t> regionSkin_;
    std::vector<glm::uvec3> lmTri_;
    std::vector<glm::vec3> lmBary_;

    // BVH (fixed topology, refit bounds)
    struct Node { glm::vec3 lo, hi; int left = -1, right = -1, start = 0, count = 0; };
    std::vector<Node> nodes_;
    std::vector<uint32_t> triOrder_;
    void buildBVH(const std::vector<glm::vec3>& pos);
    int intersect(const std::vector<glm::vec3>& pos, const glm::vec3& ro, const glm::vec3& rd, bool skinOnly, float tMax,
                  int excludeV, float& tOut, glm::vec3& baryOut) const;
    int buildNode(const std::vector<glm::vec3>& cent, int start, int count, int depth);

    // stroke state
    bool stroking_ = false;
    int foldReverts_ = 0;
    std::vector<uint32_t> grabIds_;
    std::vector<float> grabW_;
    std::vector<int> grabMirror_;
    std::vector<glm::vec3> strokeN0_;              // per-triangle normals at stroke start (fold guard)
    std::vector<glm::vec3> restN_;                 // per-triangle normals of the unsculpted rest mesh (fold guard across strokes)
    std::vector<float> surfaceDistance(const std::vector<glm::vec3>& pos, int from, float maxM) const;   // over the mesh, > maxM = unreached
    bool editable(uint32_t v) const;
    void addOffset(uint32_t v, const glm::vec3& d);
    void foldGuard(const std::vector<glm::vec3>& pos, const std::vector<uint32_t>& moved, const std::vector<glm::vec3>& before);

    // GL
    GLuint prog_ = 0, vao_ = 0, vboPos_ = 0, vboCol_ = 0, eboWire_ = 0, eboDyn_ = 0;
    GLint locMvp_ = -1, locCol_ = -1, locUseVC_ = -1, locPt_ = -1;
    size_t wireCount_ = 0;
    bool ensureGL();
};

}  // namespace fb
