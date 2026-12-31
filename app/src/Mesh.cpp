#include "Mesh.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace fb {

void FaceMeshData::recomputeNormalsAndSyncGPUVertices() {
    const size_t nVerts = currentPositions.size();
    currentNormals.assign(nVerts, glm::vec3(0.0f));
    const bool trackStrain = (restPositions.size() == nVerts);
    std::vector<float> restArea;
    std::vector<float> curArea;
    if (trackStrain) {
        restArea.assign(nVerts, 0.0f);
        curArea.assign(nVerts, 0.0f);
    }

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

        if (trackStrain) {
            const float ca = glm::length(fn);
            const glm::vec3& r0 = restPositions[i0];
            const glm::vec3& r1 = restPositions[i1];
            const glm::vec3& r2 = restPositions[i2];
            const float ra = glm::length(glm::cross(r1 - r0, r2 - r0));
            curArea[i0] += ca; curArea[i1] += ca; curArea[i2] += ca;
            restArea[i0] += ra; restArea[i1] += ra; restArea[i2] += ra;
        }
    }

    vertexStrain.assign(nVerts, 1.0f);
    for (size_t i = 0; i < nVerts; ++i) {
        float len = glm::length(currentNormals[i]);
        if (len > 1e-12f) {
            currentNormals[i] /= len;
        } else {
            currentNormals[i] = glm::vec3(0.0f, 0.0f, 1.0f);
        }
        if (trackStrain && restArea[i] > 1e-10f) {
            const float s = std::sqrt(std::max(curArea[i] / restArea[i], 0.0f));
            vertexStrain[i] = std::isfinite(s) ? std::clamp(s, 0.65f, 1.45f) : 1.0f;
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
            gpuVertices[gi].strain = (sv < vertexStrain.size()) ? vertexStrain[sv] : 1.0f;
        }
    }
}

GPUMesh::~GPUMesh() {
    if (ebo_ != 0) glDeleteBuffers(1, &ebo_);
    if (backEbo_ != 0) glDeleteBuffers(1, &backEbo_);
    if (vbo_ != 0) glDeleteBuffers(1, &vbo_);
    if (restVbo_ != 0) glDeleteBuffers(1, &restVbo_);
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

    // layout(location = 8): float aStrain (matches body_skin.vert convention; 6/7 are restPos/restNormal)
    glEnableVertexAttribArray(8);
    glVertexAttribPointer(8, 1, GL_FLOAT, GL_FALSE, sizeof(RenderVertex),
                          reinterpret_cast<const void*>(offsetof(RenderVertex, strain)));
    uploadRest(data);

    glBindVertexArray(0);

    std::vector<uint32_t> back;
    for (const auto& g : data.drawGroups) {
        if (g.materialName != "Material_Skin") continue;
        for (uint32_t i = g.indexOffset; i + 2 < g.indexOffset + g.indexCount && i + 2 < data.gpuIndices.size(); i += 3) {
            const uint32_t* t = &data.gpuIndices[i];
            if (std::max({data.gpuVertices[t[0]].pos.z, data.gpuVertices[t[1]].pos.z, data.gpuVertices[t[2]].pos.z}) < -0.045f) back.insert(back.end(), t, t + 3);
        }
    }
    backCount_ = static_cast<uint32_t>(back.size());
    if (backCount_) {
        if (backEbo_ == 0) glGenBuffers(1, &backEbo_);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, backEbo_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(back.size() * sizeof(uint32_t)), back.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }

    indexCount_ = static_cast<uint32_t>(data.gpuIndices.size());
    vertexCount_ = static_cast<uint32_t>(data.gpuVertices.size());
    return true;
}

void GPUMesh::uploadRest(const FaceMeshData& data) {
    const auto& P = data.restPositions;
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const void* p, size_t n) { for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const uint8_t*>(p)[i]) * 1099511628211ull; };
    const size_t sizes[3] = {P.size(), data.gpuVertices.size(), data.vertexThin.size()};
    mix(sizes, sizeof(sizes));
    for (size_t i = 0; i < P.size(); i += 5) mix(&P[i], sizeof(glm::vec3));
    for (size_t i = 0; i < data.vertexThin.size(); i += 5) mix(&data.vertexThin[i], sizeof(float));
    const GLsizei stride = 7 * sizeof(float);
    if (restVbo_ == 0) glGenBuffers(1, &restVbo_);
    glBindBuffer(GL_ARRAY_BUFFER, restVbo_);
    if (h != restHash_) {
        std::vector<glm::vec3> nrm(P.size(), glm::vec3(0.0f));
        for (const auto& f : data.sourceFaces) {
            const size_t a = size_t(f.corners[0].vIdx), b = size_t(f.corners[1].vIdx), c = size_t(f.corners[2].vIdx);
            if (a >= P.size() || b >= P.size() || c >= P.size()) continue;
            const glm::vec3 n = glm::cross(P[b] - P[a], P[c] - P[a]);
            nrm[a] += n; nrm[b] += n; nrm[c] += n;
        }
        std::vector<float> buf(data.gpuVertices.size() * 7, 0.0f);
        for (size_t i = 0; i < data.gpuVertices.size(); ++i) {
            const size_t v = (i < data.gpuToSourceVertex.size()) ? data.gpuToSourceVertex[i] : P.size();
            float* o = &buf[i * 7];
            o[3] = -1.0f; o[6] = 1.0f;
            if (v >= P.size()) continue;
            const float l = glm::length(nrm[v]);
            const glm::vec3 n = (l > 1e-12f) ? nrm[v] / l : glm::vec3(0.0f, 0.0f, 1.0f);
            o[0] = P[v].x; o[1] = P[v].y; o[2] = P[v].z;
            if (v < data.vertexThin.size()) o[3] = data.vertexThin[v];
            o[4] = n.x; o[5] = n.y; o[6] = n.z;
        }
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(buf.size() * sizeof(float)), buf.data(), GL_STATIC_DRAW);
        restHash_ = h;
    }
    // layout(location = 6): vec4 aRest, layout(location = 7): vec3 aRestNormal
    glEnableVertexAttribArray(6);
    glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, stride, nullptr);
    glEnableVertexAttribArray(7);
    glVertexAttribPointer(7, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(4 * sizeof(float)));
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

void GPUMesh::drawBackOfHead() const {
    if (vao_ == 0 || backCount_ == 0) return;
    glBindVertexArray(vao_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, backEbo_);
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(backCount_), GL_UNSIGNED_INT, nullptr);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo_);      // the binding belongs to the vertex array
    glBindVertexArray(0);
}

void GPUMesh::drawAll() const {
    if (vao_ == 0 || indexCount_ == 0) return;
    glBindVertexArray(vao_);
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(indexCount_), GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(0);
}

} // namespace fb

