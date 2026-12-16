#include "Shader.hpp"

#include <glm/gtc/type_ptr.hpp>
#include <fstream>
#include <sstream>
#include <vector>

namespace fb {

Shader::~Shader() {
    if (programId_ != 0) {
        glDeleteProgram(programId_);
        programId_ = 0;
    }
}

bool Shader::compileStage(GLenum type, const std::string& src, GLuint& outShader, std::string& outError) {
    outShader = glCreateShader(type);
    const char* cstr = src.c_str();
    glShaderSource(outShader, 1, &cstr, nullptr);
    glCompileShader(outShader);

    GLint success = GL_FALSE;
    glGetShaderiv(outShader, GL_COMPILE_STATUS, &success);
    if (!success) {
        GLint logLen = 0;
        glGetShaderiv(outShader, GL_INFO_LOG_LENGTH, &logLen);
        std::vector<char> buf(static_cast<size_t>(logLen > 1 ? logLen : 1));
        glGetShaderInfoLog(outShader, logLen, nullptr, buf.data());
        outError = std::string(buf.data());
        glDeleteShader(outShader);
        outShader = 0;
        return false;
    }
    return true;
}

bool Shader::loadFromFiles(const std::string& vertPath, const std::string& fragPath, std::string& outError,
                           const std::string& defines) {
    auto readFile = [&](const std::string& path, std::string& content) -> bool {
        std::ifstream ifs(path);
        if (!ifs.is_open()) {
            outError = "Failed to open shader file: " + path;
            return false;
        }
        std::ostringstream oss;
        oss << ifs.rdbuf();
        content = oss.str();
        // P11: `#include "file"` (one level, same directory) so the hair shaders share one collision clamp
        for (size_t pos = content.find("#include \""); pos != std::string::npos; pos = content.find("#include \"", pos)) {
            size_t q = content.find('"', pos + 10), eol = content.find('\n', pos);
            std::string inc = content.substr(pos + 10, q - pos - 10);
            std::string dir = path.substr(0, path.find_last_of("/\\") + 1);   // both separators: fs::path joins with '\\' on Windows
            std::ifstream is(dir + inc);
            if (!is.is_open()) { outError = "Failed to open shader include: " + dir + inc + " (from " + path + ")"; return false; }
            std::ostringstream os;
            os << is.rdbuf();
            content.replace(pos, (eol == std::string::npos ? content.size() : eol) - pos, os.str());
        }
        return true;
    };

    std::string vertSrc, fragSrc;
    if (!readFile(vertPath, vertSrc) || !readFile(fragPath, fragSrc)) {
        return false;
    }
    if (!defines.empty()) {
        for (std::string* src : {&vertSrc, &fragSrc}) {
            size_t eol = src->find('\n');
            if (eol != std::string::npos) src->insert(eol + 1, defines);
        }
    }

    GLuint vs = 0, fs = 0;
    std::string stageErr;
    if (!compileStage(GL_VERTEX_SHADER, vertSrc, vs, stageErr)) {
        outError = "Vertex shader compile error (" + vertPath + "): " + stageErr;
        return false;
    }
    if (!compileStage(GL_FRAGMENT_SHADER, fragSrc, fs, stageErr)) {
        glDeleteShader(vs);
        outError = "Fragment shader compile error (" + fragPath + "): " + stageErr;
        return false;
    }

    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    if (!tfVaryings.empty()) {
        std::vector<const char*> names;
        for (const auto& v : tfVaryings) names.push_back(v.c_str());
        glTransformFeedbackVaryings(prog, GLsizei(names.size()), names.data(), GL_INTERLEAVED_ATTRIBS);
    }
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint linked = GL_FALSE;
    glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        GLint logLen = 0;
        glGetProgramiv(prog, GL_INFO_LOG_LENGTH, &logLen);
        std::vector<char> buf(static_cast<size_t>(logLen > 1 ? logLen : 1));
        glGetProgramInfoLog(prog, logLen, nullptr, buf.data());
        outError = std::string("Shader program link error: ") + buf.data();
        glDeleteProgram(prog);
        return false;
    }

    if (programId_ != 0) {
        glDeleteProgram(programId_);
    }
    programId_ = prog;
    return true;
}

void Shader::use() const {
    glUseProgram(programId_);
}

void Shader::setInt(const char* name, int val) const {
    GLint loc = glGetUniformLocation(programId_, name);
    if (loc >= 0) glUniform1i(loc, val);
}

void Shader::setFloat(const char* name, float val) const {
    GLint loc = glGetUniformLocation(programId_, name);
    if (loc >= 0) glUniform1f(loc, val);
}

void Shader::setVec3(const char* name, const glm::vec3& v) const {
    GLint loc = glGetUniformLocation(programId_, name);
    if (loc >= 0) glUniform3fv(loc, 1, glm::value_ptr(v));
}

void Shader::setMat3(const char* name, const glm::mat3& m) const {
    GLint loc = glGetUniformLocation(programId_, name);
    if (loc >= 0) glUniformMatrix3fv(loc, 1, GL_FALSE, glm::value_ptr(m));
}

void Shader::setMat4(const char* name, const glm::mat4& m) const {
    GLint loc = glGetUniformLocation(programId_, name);
    if (loc >= 0) glUniformMatrix4fv(loc, 1, GL_FALSE, glm::value_ptr(m));
}

} // namespace fb

