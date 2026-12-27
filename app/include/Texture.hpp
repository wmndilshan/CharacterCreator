#pragma once

#include <GL/glew.h>
#include <cstdint>
#include <string>

namespace fb {

class Texture2D {
public:
    Texture2D() = default;
    ~Texture2D();

    Texture2D(const Texture2D&) = delete;
    Texture2D& operator=(const Texture2D&) = delete;

    bool loadFromFile(const std::string& path, bool srgb, std::string& outError);
    bool loadFromRGBA8(int w, int h, const unsigned char* rgba, bool srgb, bool repeat = false);
    void setWrapRepeat(bool repeat);
    void bind(GLuint unit = 0) const;
    bool isValid() const { return texId_ != 0; }
    GLuint id() const { return texId_; }
    int width() const { return width_; }
    int height() const { return height_; }
    const std::string& path() const { return path_; }
    uint64_t serial() const { return serial_; }   // another number after every load: the GL name can be reused

private:
    GLuint texId_ = 0;
    int width_ = 0;
    int height_ = 0;
    uint64_t serial_ = 0;
    std::string path_;
};

} // namespace fb

