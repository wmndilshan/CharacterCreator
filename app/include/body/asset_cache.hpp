#pragma once
// Versioned on-disk cache for CPU-generated assets (pre-integrated LUT, micro-relief, pigment maps).
// The key is a hash of the generator version string and every parameter that affects the bytes; a mismatch (or a corrupt/short
// file) regenerates and overwrites the entry, so changing an optical parameter invalidates the cache automatically.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace zdskin {

inline uint64_t fnv1a(const void* data, size_t n, uint64_t h = 1469598103934665603ull) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}
inline uint64_t fnv1a(const std::string& s, uint64_t h = 1469598103934665603ull) { return fnv1a(s.data(), s.size(), h); }

struct CacheStats { int hits = 0, misses = 0; double gen_ms = 0, load_ms = 0; };

template <class T, class Gen>
std::vector<T> cachedBlob(const std::string& dir, const std::string& name, uint64_t key, Gen gen, CacheStats* st = nullptr) {
    const uint32_t kMagic = 0x5A44534B;   // 'ZDSK'
    std::string path = dir.empty() ? std::string() : dir + "/" + name + ".zdcache";
    if (!path.empty()) {
        if (FILE* f = std::fopen(path.c_str(), "rb")) {
            uint32_t magic = 0; uint64_t k = 0, count = 0;
            bool ok = std::fread(&magic, 4, 1, f) == 1 && std::fread(&k, 8, 1, f) == 1 && std::fread(&count, 8, 1, f) == 1 && magic == kMagic && k == key;
            std::vector<T> v;
            if (ok && count < (1ull << 31)) {
                v.resize(count);
                ok = std::fread(v.data(), sizeof(T), count, f) == count;
                uint64_t check = 0;
                ok = ok && std::fread(&check, 8, 1, f) == 1 && check == fnv1a(v.data(), v.size() * sizeof(T));
            } else ok = false;
            std::fclose(f);
            if (ok) { if (st) st->hits++; return v; }
        }
    }
    std::vector<T> v = gen();
    if (st) st->misses++;
    if (!path.empty()) {
        // Atomic write via temporary sibling + std::rename so interrupted runs never leave corrupt cache files.
        const std::string tmp = path + ".tmp." + std::to_string(key);
        if (FILE* f = std::fopen(tmp.c_str(), "wb")) {
            uint64_t count = v.size(), check = fnv1a(v.data(), v.size() * sizeof(T));
            bool ok = std::fwrite(&kMagic, 4, 1, f) == 1
                   && std::fwrite(&key, 8, 1, f) == 1
                   && std::fwrite(&count, 8, 1, f) == 1
                   && (v.empty() || std::fwrite(v.data(), sizeof(T), v.size(), f) == v.size())
                   && std::fwrite(&check, 8, 1, f) == 1
                   && std::fflush(f) == 0;
            ok = (std::fclose(f) == 0) && ok;
            if (!ok || std::rename(tmp.c_str(), path.c_str()) != 0) std::remove(tmp.c_str());
        }
    }
    return v;
}

}  // namespace zdskin
