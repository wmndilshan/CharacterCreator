#pragma once

#include <GL/glew.h>
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace fb {

class Shader {
public:
    Shader() = default;
    ~Shader();

    Shader(const Shader&) = delete;
    Shader& operator=(const Shader&) = delete;

    // defines: extra lines inserted after #version in both stages (shader variants)
    bool loadFromFiles(const std::string& vertPath, const std::string& fragPath, std::string& outError,
                       const std::string& defines = "");
    void destroy() {
        if (programId_ != 0) {
            glDeleteProgram(programId_);
            programId_ = 0;
        }
    }
    void use() const;
    GLuint id() const { return programId_; }
    // P11: outputs captured by transform feedback (set before loadFromFiles; linked interleaved)
    std::vector<std::string> tfVaryings;

    void setInt(const char* name, int val) const;
    void setFloat(const char* name, float val) const;
    void setVec2(const char* name, const glm::vec2& v) const {
        GLint loc = glGetUniformLocation(programId_, name);
        if (loc >= 0) glUniform2fv(loc, 1, &v[0]);
    }
    void setVec3(const char* name, const glm::vec3& v) const;
    void setVec4(const char* name, const glm::vec4& v) const {
        GLint loc = glGetUniformLocation(programId_, name);
        if (loc >= 0) glUniform4fv(loc, 1, &v[0]);
    }
    void setMat3(const char* name, const glm::mat3& m) const;
    void setMat4(const char* name, const glm::mat4& m) const;

private:
    GLuint programId_ = 0;
    static bool compileStage(GLenum type, const std::string& src, GLuint& outShader, std::string& outError);
};

} // namespace fb

