// Phase 20 preview cache (see include/PreviewService.hpp).
#include "PreviewService.hpp"
#include "nlohmann/json.hpp"
#include "stb_image.h"
#include "stb_image_write.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace fb {
namespace fs = std::filesystem;

void PreviewService::setCacheDir(const std::string& dir) {
    dir_ = dir;
    std::error_code ec;
    fs::create_directories(dir_, ec);
    index_.clear();
    indexOwner_.clear();
    std::ifstream in(fs::path(dir_) / "index.json");
    if (in) {
        nlohmann::json j;
        try { in >> j; } catch (...) { j = nlohmann::json(); }
        // v1 entries ("slot": "key") carry no owner: they stay usable for exact-key hits but are never shown stale
        if (j.is_object() && j.contains("slots") && j["slots"].is_object())
            for (const auto& [slot, k] : j["slots"].items()) {
                try {
                    if (k.is_string()) {
                        index_[slot] = std::stoull(k.get<std::string>(), nullptr, 16);
                    } else if (k.is_object() && k.contains("key")) {
                        index_[slot] = std::stoull(k["key"].get<std::string>(), nullptr, 16);
                        if (k.contains("owner")) indexOwner_[slot] = std::stoull(k["owner"].get<std::string>(), nullptr, 16);
                    }
                } catch (...) {}
            }
    }
}

std::string PreviewService::pathFor(uint64_t key) const {
    char b[32];
    std::snprintf(b, sizeof(b), "%016llx.png", static_cast<unsigned long long>(key));
    return (fs::path(dir_) / b).string();
}

void PreviewService::saveIndex() const {
    if (dir_.empty()) return;
    nlohmann::json s = nlohmann::json::object();
    auto hex = [](uint64_t v) {
        char b[32];
        std::snprintf(b, sizeof(b), "%016llx", static_cast<unsigned long long>(v));
        return std::string(b);
    };
    for (const auto& [slot, k] : index_) {
        auto o = indexOwner_.find(slot);
        s[slot] = {{"key", hex(k)}, {"owner", hex(o != indexOwner_.end() ? o->second : 0)}};
    }
    std::ofstream out(fs::path(dir_) / "index.json.tmp");
    out << nlohmann::json{{"schema", "fb_preview_index_v2"}, {"slots", s}}.dump(1);
    out.close();
    std::error_code ec;
    fs::rename(fs::path(dir_) / "index.json.tmp", fs::path(dir_) / "index.json", ec);
}

void PreviewService::touch(const std::string& slot) {
    auto it = tex_.find(slot);
    if (it == tex_.end()) return;
    lru_.erase(it->second.lru);
    lru_.push_front(slot);
    it->second.lru = lru_.begin();
}

void PreviewService::evictGpu() {
    while (gpuBytes_ > gpuBudget && !lru_.empty()) {
        const std::string victim = lru_.back();
        lru_.pop_back();
        auto it = tex_.find(victim);
        if (it == tex_.end()) continue;
        glDeleteTextures(1, &it->second.tex);
        gpuBytes_ -= it->second.bytes;
        tex_.erase(it);
    }
}

void PreviewService::evictDisk() {
    if (dir_.empty()) return;
    std::vector<std::pair<fs::file_time_type, fs::path>> files;
    size_t total = 0;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir_, ec)) {
        if (e.path().extension() != ".png") continue;
        files.push_back({e.last_write_time(ec), e.path()});
        total += size_t(e.file_size(ec));
    }
    if (total <= diskBudget) return;
    std::sort(files.begin(), files.end());   // oldest first
    for (const auto& [t, p] : files) {
        if (total <= diskBudget * 3 / 4) break;
        const size_t sz = size_t(fs::file_size(p, ec));
        fs::remove(p, ec);
        total -= std::min(total, sz);
    }
}

void PreviewService::upload(const std::string& slot, uint64_t key, uint64_t owner, const unsigned char* rgba, int w, int h) {
    Tex& t = tex_[slot];
    if (!t.tex) {
        glGenTextures(1, &t.tex);
        lru_.push_front(slot);
        t.lru = lru_.begin();
    } else {
        gpuBytes_ -= t.bytes;
        touch(slot);
    }
    glBindTexture(GL_TEXTURE_2D, t.tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    t.key = key;
    t.owner = owner;
    t.bytes = size_t(w) * size_t(h) * 4;
    gpuBytes_ += t.bytes;
    evictGpu();
}

bool PreviewService::loadDisk(const std::string& slot, uint64_t key, uint64_t owner) {
    if (dir_.empty()) return false;
    const std::string p = pathFor(key);
    int w = 0, h = 0, n = 0;
    stbi_set_flip_vertically_on_load(0);
    unsigned char* px = stbi_load(p.c_str(), &w, &h, &n, 4);
    if (!px) return false;
    upload(slot, key, owner, px, w, h);
    stbi_image_free(px);
    ++diskHits_;
    return true;
}

bool PreviewService::has(const std::string& slot, uint64_t key) const {
    auto it = tex_.find(slot);
    return it != tex_.end() && it->second.key == key;
}

GLuint PreviewService::get(const std::string& slot, uint64_t key, bool* stale, int priority, bool queue) {
    auto it = tex_.find(slot);
    if (it != tex_.end() && it->second.key == key) {
        touch(slot);
        if (stale) *stale = false;
        return it->second.tex;
    }
    // exact image on disk (same key): load it, no render. The key covers the head, so the image shows this character.
    if (loadDisk(slot, key, owner_)) {
        index_[slot] = key;
        indexOwner_[slot] = owner_;
        if (stale) *stale = false;
        return tex_[slot].tex;
    }
    // stale-while-revalidate: show the slot's previous image (resident or on disk) and queue the new key, but only an
    // image of the same character; another head's picture would be shown as if it were this one
    if (it == tex_.end()) {
        auto ix = index_.find(slot);
        auto io = indexOwner_.find(slot);
        if (ix != index_.end() && ix->second != key && io != indexOwner_.end() && io->second == owner_ && owner_ != 0)
            loadDisk(slot, ix->second, owner_);
        it = tex_.find(slot);
    }
    const bool sameOwner = it != tex_.end() && it->second.owner == owner_ && owner_ != 0;
    if (stale) *stale = true;
    auto f = failed_.find(slot);
    const bool failedThis = (f != failed_.end() && f->second == key);
    auto q = queuedKey_.find(slot);
    if (queue && !failedThis && (q == queuedKey_.end() || q->second != key)) {
        if (q != queuedKey_.end()) {   // replace the outdated queued request of this slot
            for (auto& j : queue_) if (j.slot == slot) { j.key = key; j.priority = std::max(j.priority, priority); }
        } else if (queue_.size() < maxQueue) {
            queue_.push_back(PreviewJob{slot, key, priority});
        }
        queuedKey_[slot] = key;
    }
    return sameOwner ? it->second.tex : 0;
}

bool PreviewService::next(PreviewJob& job) {
    if (queue_.empty()) return false;
    auto best = std::max_element(queue_.begin(), queue_.end(), [](const PreviewJob& a, const PreviewJob& b) { return a.priority < b.priority; });
    job = *best;
    queue_.erase(best);
    queuedKey_.erase(job.slot);
    return true;
}

void PreviewService::store(const PreviewJob& job, const std::vector<unsigned char>& rgba, int w, int h) {
    // glReadPixels rows are bottom-up: flip once for both the texture and the PNG
    std::vector<unsigned char> top(rgba.size());
    const size_t row = size_t(w) * 4;
    for (int y = 0; y < h; ++y) std::copy_n(&rgba[size_t(h - 1 - y) * row], row, &top[size_t(y) * row]);
    upload(job.slot, job.key, owner_, top.data(), w, h);
    if (!dir_.empty()) {
        stbi_flip_vertically_on_write(0);
        stbi_write_png(pathFor(job.key).c_str(), w, h, 4, top.data(), int(row));
        index_[job.slot] = job.key;
        indexOwner_[job.slot] = owner_;
        saveIndex();
        if (++rendered_ % 32 == 0) evictDisk();
    }
    failed_.erase(job.slot);
}

void PreviewService::fail(const PreviewJob& job) { failed_[job.slot] = job.key; }

void PreviewService::cancelAll() {
    queue_.clear();
    queuedKey_.clear();
}

void PreviewService::cancelPrefix(const std::string& prefix) {
    queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [&](const PreviewJob& j) { return j.slot.rfind(prefix, 0) == 0; }), queue_.end());
    for (auto it = queuedKey_.begin(); it != queuedKey_.end();)
        it = (it->first.rfind(prefix, 0) == 0) ? queuedKey_.erase(it) : std::next(it);
}

size_t PreviewService::pendingPrefix(const std::string& prefix) const {
    size_t n = 0;
    for (const auto& j : queue_) n += (j.slot.rfind(prefix, 0) == 0);
    return n;
}

void PreviewService::releaseGL() {
    for (auto& [s, t] : tex_) if (t.tex) glDeleteTextures(1, &t.tex);
    tex_.clear();
    lru_.clear();
    gpuBytes_ = 0;
}

}  // namespace fb
