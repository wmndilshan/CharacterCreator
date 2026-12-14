#include "Mesh.hpp"

#include <cmath>
#include <cstddef>

namespace fb {

void FaceMeshData::recomputeNormalsAndSyncGPUVertices() {
    const size_t nVerts = currentPositions.size();
    currentNormals.assign(nVerts, glm::vec3(0.0f));

    // Area-weighted smooth vertex normals (cross product magnitude is 2 * triangle area)
    for (const auto& f : sourceFaces) {
        const uint32_t i0 = static_cast<uint32_t>(f.corners[0].vIdx);
        const uint32_t i1 = static_cast<uint32_t>(f.corners[1].vIdx);
        const uint32_t i2 = static_cast<uint32_t>(f.corners[2].vIdx);
        if (i0 >= nVerts || i1 >= nVerts || i2 >= nVerts) continue;

        const glm::vec3& p0 = currentPositions[i0];
        const glm::vec3& p1 = currentPositions[i1];
        const glm::vec3& p2 = currentPositions[i2];
        const glm::vec3 fn = glm::cross(p1 - p0, p2 - p0);
        currentNormals[i0] += fn;
        currentNormals[i1] += fn;
        currentNormals[i2] += fn;
    }

    for (size_t i = 0; i < nVerts; ++i) {
        float len = glm::length(currentNormals[i]);
        if (len > 1e-12f) {
            currentNormals[i] /= len;
        } else {
            currentNormals[i] = glm::vec3(0.0f, 0.0f, 1.0f);
        }
    }

    const size_t nGpu = gpuVertices.size();
    for (size_t gi = 0; gi < nGpu; ++gi) {
        uint32_t sv = gpuToSourceVertex[gi];
        if (sv < nVerts) {
            gpuVertices[gi].pos = currentPositions[sv];
            gpuVertices[gi].normal = currentNormals[sv];
            if (sv < vertexSubunitIds.size()) {
                gpuVertices[gi].subunitId = vertexSubunitIds[sv];
            }
            gpuVertices[gi].research = (sv < vertexResearch.size()) ? vertexResearch[sv] : 0.0f;
            gpuVertices[gi].ao = (sv < vertexAO.size()) ? vertexAO[sv] : 1.0f;
        }
    }
}

GPUMesh::~GPUMesh() {
    if (ebo_ != 0) glDeleteBuffers(1, &ebo_);
    if (vbo_ != 0) glDeleteBuffers(1, &vbo_);
    if (vao_ != 0) glDeleteVertexArrays(1, &vao_);
}

bool GPUMesh::upload(const FaceMeshData& data) {
    if (data.gpuVertices.empty() || data.gpuIndices.empty()) {
        return false;
    }

    if (vao_ == 0) glGenVertexArrays(1, &vao_);
    if (vbo_ == 0) glGenBuffers(1, &vbo_);
    if (ebo_ == 0) glGenBuffers(1, &ebo_);

    glBindVertexArray(vao_);

    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(data.gpuVertices.size() * sizeof(RenderVertex)),
                 data.gpuVertices.data(),
                 GL_DYNAMIC_DRAW);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(data.gpuIndices.size() * sizeof(uint32_t)),
                 data.gpuIndices.data(),
                 GL_STATIC_DRAW);

    // layout(location = 0): vec3 aPos
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(RenderVertex),
                          reinterpret_cast<const void*>(offsetof(RenderVertex, pos)));

    // layout(location = 1): vec3 aNormal
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(RenderVertex),
                          reinterpret_cast<const void*>(offsetof(RenderVertex, normal)));

    // layout(location = 2): vec2 aTexCoord
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(RenderVertex),
                          reinterpret_cast<const void*>(offsetof(RenderVertex, texCoord)));

    // layout(location = 3): float aSubunitId
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(RenderVertex),
                          reinterpret_cast<const void*>(offsetof(RenderVertex, subunitId)));

    // layout(location = 4): float aResearch (N1.4)
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, sizeof(RenderVertex),
                          reinterpret_cast<const void*>(offsetof(RenderVertex, research)));

    // layout(location = 5): float aAO (baked geometric occlusion)
    glEnableVertexAttribArray(5);
    glVertexAttribPointer(5, 1, GL_FLOAT, GL_FALSE, sizeof(RenderVertex),
                          reinterpret_cast<const void*>(offsetof(RenderVertex, ao)));

    glBindVertexArray(0);

    indexCount_ = static_cast<uint32_t>(data.gpuIndices.size());
    vertexCount_ = static_cast<uint32_t>(data.gpuVertices.size());
    return true;
}

void GPUMesh::updateDynamicVertices(const FaceMeshData& data) {
    if (vao_ == 0 || vbo_ == 0 || data.gpuVertices.size() != vertexCount_) {
        return;
    }
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferSubData(GL_ARRAY_BUFFER, 0,
                    static_cast<GLsizeiptr>(data.gpuVertices.size() * sizeof(RenderVertex)),
                    data.gpuVertices.data());
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void GPUMesh::drawGroup(const MaterialDrawGroup& group) const {
    if (vao_ == 0 || group.indexCount == 0) return;
    glBindVertexArray(vao_);
    const void* byteOffset = reinterpret_cast<const void*>(
        static_cast<uintptr_t>(group.indexOffset) * sizeof(uint32_t));
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(group.indexCount), GL_UNSIGNED_INT, byteOffset);
    glBindVertexArray(0);
}

void GPUMesh::drawAll() const {
    if (vao_ == 0 || indexCount_ == 0) return;
    glBindVertexArray(vao_);
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(indexCount_), GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(0);
}

} // namespace fb

