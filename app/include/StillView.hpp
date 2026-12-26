#pragma once
// "Refine when still": once nothing has changed for a moment, the scene is drawn once at the High preview quality and that
// picture is kept in a texture; until something changes only the UI is drawn over it. The live tier returns at once on any
// change, so interaction costs what it did before. Decides when (GL-free) and owns the kept picture.
#include <GL/glew.h>

#include <cstdint>
#include <cstring>
#include <type_traits>

namespace fb {

// FNV-1a over the state the picture depends on (plain structs only: their bytes are compared)
struct StateHash {
    uint64_t h = 1469598103934665603ull;
    void bytes(const void* p, size_t n) {
        const auto* b = static_cast<const unsigned char*>(p);
        for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    }
    template <class T> StateHash& operator<<(const T& v) {
        static_assert(std::is_trivially_copyable<T>::value, "hash plain data only");
        bytes(&v, sizeof(T));
        return *this;
    }
};

class StillView {
public:
    enum class Step { Live, Refine, Keep };   // draw the live scene | draw it once at high quality and store() | show()
    double delayS = 0.45;

    // allowed: the view may be refined at all; held: an item is being dragged or a tool is in use (draw live);
    // touched: a click or key that may have changed something the hash does not see (refine again, keep showing)
    Step step(bool allowed, uint64_t hash, bool held, bool touched, double now) {
        if (!allowed || held || hash != hash_) { hash_ = hash; since_ = now; valid_ = false; stale_ = false; return Step::Live; }
        if (touched) { since_ = now; stale_ = true; }
        const bool due = now - since_ >= delayS;
        if (valid_ && !(stale_ && due)) return Step::Keep;
        return due ? Step::Refine : Step::Live;
    }
    bool refined() const { return valid_; }
    int refines() const { return refines_; }
    double lastRefineMs = 0.0;

    // copy (and resolve) the just drawn viewport of the default framebuffer
    void store(int x, int y, int w, int h) {
        if (!tex_) { glGenTextures(1, &tex_); glGenFramebuffers(1, &fbo_); }
        glBindTexture(GL_TEXTURE_2D, tex_);
        if (w != w_ || h != h_) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            w_ = w; h_ = h;
        }
        glDisable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo_);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex_, 0);
        // a multisampled source must have the same rectangle on both sides: resolve through the same-size blit
        glBlitFramebuffer(x, y, x + w, y + h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        valid_ = glGetError() == GL_NO_ERROR;
        stale_ = false;
        ++refines_;
    }
    GLuint texture() const { return tex_; }
    void destroy() {
        if (fbo_) glDeleteFramebuffers(1, &fbo_);
        if (tex_) glDeleteTextures(1, &tex_);
        fbo_ = tex_ = 0; w_ = h_ = 0; valid_ = false;
    }

private:
    GLuint tex_ = 0, fbo_ = 0;
    int w_ = 0, h_ = 0, refines_ = 0;
    uint64_t hash_ = 0;
    double since_ = 0.0;
    bool valid_ = false, stale_ = false;
};

}  // namespace fb
