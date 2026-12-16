#pragma once
// Phase 20 character-specific preview cache (docs/studio_visual_preset_pipeline.md, docs/studio_thumbnail_cache.md).
//
// A "slot" names one preview ("hair/ponytail_low/primary", "morph/Angular Nose", "expr/Warm Smile", "body/Athletic").
// The caller computes a deterministic 64-bit key from everything that changes the image (subject, head geometry and
// sculpt signature, the preset, hair spec, camera framing, lighting, renderer version, size). get() returns the texture of
// the newest image for the slot together with whether it is stale (its key differs from the requested one); stale or
// missing slots are queued (one job per slot, newest key wins, bounded queue). The renderer (main.cpp) pops jobs with
// next() on the GL thread, renders the controlled preview scene into its own FBO, and hands the pixels to store().
// Images persist in <cacheDir>/<key>.png with an index (slot -> key, owner); the GPU side is an LRU of textures with a byte
// budget, and the disk side is evicted by age when it exceeds its budget.
// Owner: the character (head + skin) an image shows. setOwner() names the current character; an outdated image is only
// shown while its replacement renders when it shows the same character, never another head from an earlier session.
#include <GL/glew.h>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace fb {

struct PreviewJob {
    std::string slot;
    uint64_t key = 0;
    int priority = 0;          // higher first (visible cards > hover detail > prefetch)
};

class PreviewService {
public:
    void setCacheDir(const std::string& dir);
    void setOwner(uint64_t owner) { owner_ = owner; }   // the character on screen (see above)
    uint64_t owner() const { return owner_; }
    // texture for the slot (0 = none yet); *stale = the shown image was made for another key; queues work when needed
    GLuint get(const std::string& slot, uint64_t key, bool* stale = nullptr, int priority = 0, bool queue = true);
    bool has(const std::string& slot, uint64_t key) const;
    bool next(PreviewJob& job);                       // pop the highest-priority pending job (GL thread)
    void store(const PreviewJob& job, const std::vector<unsigned char>& rgba, int w, int h);   // rows bottom-up (glReadPixels)
    void fail(const PreviewJob& job);
    void cancelAll();                                 // drop queued jobs (rendered images stay cached)
    void cancelPrefix(const std::string& slotPrefix);
    size_t pending() const { return queue_.size(); }
    size_t pendingPrefix(const std::string& prefix) const;
    int rendered() const { return rendered_; }
    int diskHits() const { return diskHits_; }
    size_t gpuBytes() const { return gpuBytes_; }
    size_t gpuBudget = 48u << 20;                     // textures resident on the GPU
    size_t diskBudget = 256u << 20;                   // PNGs on disk
    size_t maxQueue = 256;
    void releaseGL();
    std::string pathFor(uint64_t key) const;

private:
    struct Tex { GLuint tex = 0; uint64_t key = 0, owner = 0; size_t bytes = 0; std::list<std::string>::iterator lru; };
    std::string dir_;
    std::unordered_map<std::string, Tex> tex_;            // slot -> resident texture (newest image of the slot)
    std::list<std::string> lru_;                         // front = most recent
    std::unordered_map<std::string, uint64_t> index_;     // slot -> key of the newest image on disk
    std::unordered_map<std::string, uint64_t> indexOwner_; // slot -> owner of that image (0 = unknown: never shown stale)
    uint64_t owner_ = 0;
    std::deque<PreviewJob> queue_;
    std::map<std::string, uint64_t> queuedKey_;          // slot -> queued key
    std::map<std::string, uint64_t> failed_;             // slot -> key that failed (not retried until the key changes)
    size_t gpuBytes_ = 0;
    int rendered_ = 0, diskHits_ = 0;
    bool loadDisk(const std::string& slot, uint64_t key, uint64_t owner);
    void upload(const std::string& slot, uint64_t key, uint64_t owner, const unsigned char* rgbaTopDown, int w, int h);
    void touch(const std::string& slot);
    void evictGpu();
    void evictDisk();
    void saveIndex() const;
};

// FNV-1a helpers for cache keys
inline uint64_t hashBytes(uint64_t h, const void* p, size_t n) {
    const unsigned char* b = static_cast<const unsigned char*>(p);
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}
inline uint64_t hashStr(uint64_t h, const std::string& s) { return hashBytes(h, s.data(), s.size()); }
template <class T> inline uint64_t hashPod(uint64_t h, const T& v) { return hashBytes(h, &v, sizeof(T)); }
constexpr uint64_t kHashSeed = 1469598103934665603ull;

}  // namespace fb
