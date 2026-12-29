#pragma once
// Whole-file writes that never leave a half-written file behind (phase 15; EDITING_LIFECYCLE_AND_RECOVERY.md).
//
// atomicWriteFile() writes a temporary file next to the target, flushes it to the disk and then renames it over the
// target. A crash, a kill or a full disk at any point leaves either the previous file or the new one, never a mix; a
// leftover "<name>.tmp.<n>" is ignored by every reader. A rename refused because another program (virus scanner,
// indexer) has the target open for a moment is retried briefly.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#undef near
#undef far
#endif

namespace clo3d {

inline bool readFileBytes(const std::filesystem::path& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return !f.bad();
}

inline bool atomicWriteFile(const std::filesystem::path& target, const std::string& bytes, std::string& error) {
    namespace fs = std::filesystem;
    if (target.empty() || !target.has_filename()) { error = "no file name given"; return false; }
    std::error_code ec;
    if (fs::is_directory(target, ec)) { error = "cannot write " + target.string() + ": it is a folder"; return false; }
    if (target.has_parent_path()) {
        fs::create_directories(target.parent_path(), ec);
        if (ec) { error = "cannot create " + target.parent_path().string() + ": " + ec.message(); return false; }
    }
    static std::atomic<uint64_t> counter{0};
    fs::path tmp = target;
    tmp += ".tmp." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "." + std::to_string(++counter);
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) { error = "cannot write " + target.string(); return false; }
        f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        f.close();
        if (!f) { fs::remove(tmp, ec); error = "writing " + target.string() + " failed (disk full?)"; return false; }
    }
#ifdef _WIN32
    {   // the content must be on the disk before the rename makes it the file
        HANDLE h = CreateFileW(tmp.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) { FlushFileBuffers(h); CloseHandle(h); }
    }
    DWORD code = 0;
    for (int attempt = 0; attempt < 6; ++attempt) {
        if (MoveFileExW(tmp.wstring().c_str(), target.wstring().c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        code = GetLastError();
        if (code != ERROR_ACCESS_DENIED && code != ERROR_SHARING_VIOLATION && code != ERROR_LOCK_VIOLATION) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    error = "cannot replace " + target.string() + " (Windows error " + std::to_string(code) + ")";
    fs::remove(tmp, ec);
    return false;
#else
    fs::rename(tmp, target, ec);
    if (ec) { error = "cannot replace " + target.string() + ": " + ec.message(); fs::remove(tmp, ec); return false; }
    return true;
#endif
}

inline uint64_t fnv1a64(const std::string& bytes) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : bytes) { h ^= c; h *= 1099511628211ull; }
    return h;
}

} // namespace clo3d
