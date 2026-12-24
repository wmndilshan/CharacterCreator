#include "FaceDetail.hpp"

#include "nlohmann/json.hpp"
#include "stb_image.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace fb {
namespace {

class Sha256 {
public:
    Sha256() {
        state_ = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                  0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    }

    void update(const unsigned char* data, size_t size) {
        for (size_t i = 0; i < size; ++i) {
            block_[blockSize_++] = data[i];
            if (blockSize_ == block_.size()) {
                transform(block_.data());
                bitSize_ += 512;
                blockSize_ = 0;
            }
        }
    }

    std::array<unsigned char, 32> finish() {
        const std::uint64_t originalBits = bitSize_ + blockSize_ * 8;
        block_[blockSize_++] = 0x80;
        if (blockSize_ > 56) {
            std::fill(block_.begin() + static_cast<std::ptrdiff_t>(blockSize_), block_.end(), 0);
            transform(block_.data());
            blockSize_ = 0;
        }
        std::fill(block_.begin() + static_cast<std::ptrdiff_t>(blockSize_), block_.begin() + 56, 0);
        for (int i = 0; i < 8; ++i) block_[63 - i] = static_cast<unsigned char>(originalBits >> (i * 8));
        transform(block_.data());
        std::array<unsigned char, 32> digest{};
        for (size_t i = 0; i < state_.size(); ++i) {
            digest[i * 4] = static_cast<unsigned char>(state_[i] >> 24);
            digest[i * 4 + 1] = static_cast<unsigned char>(state_[i] >> 16);
            digest[i * 4 + 2] = static_cast<unsigned char>(state_[i] >> 8);
            digest[i * 4 + 3] = static_cast<unsigned char>(state_[i]);
        }
        return digest;
    }

private:
    static std::uint32_t rotate(std::uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }

    void transform(const unsigned char* block) {
        static constexpr std::array<std::uint32_t, 64> k = {
            0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
            0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
            0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
            0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
            0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
            0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
            0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
            0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
        };
        std::array<std::uint32_t, 64> w{};
        for (size_t i = 0; i < 16; ++i) {
            w[i] = (std::uint32_t(block[i * 4]) << 24) | (std::uint32_t(block[i * 4 + 1]) << 16) |
                   (std::uint32_t(block[i * 4 + 2]) << 8) | std::uint32_t(block[i * 4 + 3]);
        }
        for (size_t i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotate(w[i - 15], 7) ^ rotate(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const std::uint32_t s1 = rotate(w[i - 2], 17) ^ rotate(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
        std::uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
        for (size_t i = 0; i < 64; ++i) {
            const std::uint32_t s1 = rotate(e, 6) ^ rotate(e, 11) ^ rotate(e, 25);
            const std::uint32_t ch = (e & f) ^ (~e & g);
            const std::uint32_t t1 = h + s1 + ch + k[i] + w[i];
            const std::uint32_t s0 = rotate(a, 2) ^ rotate(a, 13) ^ rotate(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t t2 = s0 + maj;
            h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        state_[0] += a; state_[1] += b; state_[2] += c; state_[3] += d;
        state_[4] += e; state_[5] += f; state_[6] += g; state_[7] += h;
    }

    std::array<std::uint32_t, 8> state_{};
    std::array<unsigned char, 64> block_{};
    size_t blockSize_ = 0;
    std::uint64_t bitSize_ = 0;
};

bool safeFileName(const std::string& name) {
    return !name.empty() && name != "." && name != ".." &&
           name.find('/') == std::string::npos && name.find('\\') == std::string::npos &&
           !std::filesystem::path(name).is_absolute();
}

bool loadGray8(const std::filesystem::path& path, int expectedW, int expectedH,
               std::vector<float>& out, std::string& error) {
    int w = 0, h = 0, channels = 0;
    stbi_set_flip_vertically_on_load(0);
    unsigned char* pixels = stbi_load(path.string().c_str(), &w, &h, &channels, 1);
    stbi_set_flip_vertically_on_load(1);
    if (!pixels) {
        error = "cannot load " + path.filename().string() + ": " +
                (stbi_failure_reason() ? stbi_failure_reason() : "unknown image error");
        return false;
    }
    if (w != expectedW || h != expectedH) {
        stbi_image_free(pixels);
        error = path.filename().string() + " resolution does not match the manifest";
        return false;
    }
    const size_t count = size_t(w) * size_t(h);
    out.resize(count);
    for (size_t i = 0; i < count; ++i) out[i] = float(pixels[i]) / 255.0f;
    stbi_image_free(pixels);
    return true;
}

bool loadNormal8(const std::filesystem::path& path, int expectedW, int expectedH,
                 std::vector<float>& out, std::string& error) {
    int w = 0, h = 0, channels = 0;
    stbi_set_flip_vertically_on_load(0);
    unsigned char* pixels = stbi_load(path.string().c_str(), &w, &h, &channels, 3);
    stbi_set_flip_vertically_on_load(1);
    if (!pixels) {
        error = "cannot load " + path.filename().string() + ": " +
                (stbi_failure_reason() ? stbi_failure_reason() : "unknown image error");
        return false;
    }
    if (w != expectedW || h != expectedH) {
        stbi_image_free(pixels);
        error = path.filename().string() + " resolution does not match the manifest";
        return false;
    }
    const size_t count = size_t(w) * size_t(h) * 3;
    out.resize(count);
    for (size_t i = 0; i < count; ++i) out[i] = float(pixels[i]) / 127.5f - 1.0f;
    stbi_image_free(pixels);
    return true;
}

bool loadDisplacement16(const std::filesystem::path& path, int expectedW, int expectedH,
                        std::vector<float>& out, std::string& error) {
    if (!stbi_is_16_bit(path.string().c_str())) {
        error = path.filename().string() + " must be a 16-bit PNG";
        return false;
    }
    int w = 0, h = 0, channels = 0;
    stbi_set_flip_vertically_on_load(0);
    std::uint16_t* pixels = reinterpret_cast<std::uint16_t*>(
        stbi_load_16(path.string().c_str(), &w, &h, &channels, 1));
    stbi_set_flip_vertically_on_load(1);
    if (!pixels) {
        error = "cannot load " + path.filename().string() + ": " +
                (stbi_failure_reason() ? stbi_failure_reason() : "unknown image error");
        return false;
    }
    if (w != expectedW || h != expectedH) {
        stbi_image_free(pixels);
        error = path.filename().string() + " resolution does not match the manifest";
        return false;
    }
    const size_t count = size_t(w) * size_t(h);
    out.resize(count);
    for (size_t i = 0; i < count; ++i) out[i] = FaceDetailBundle::decodeDisplacementMm(pixels[i]);
    stbi_image_free(pixels);
    return true;
}

float normalDifference(const std::vector<float>& a, const std::vector<float>& b) {
    float difference = 0.0f;
    for (size_t i = 0; i < a.size(); ++i) difference = std::max(difference, std::abs(a[i] - b[i]));
    return difference;
}

} // namespace

std::string faceDetailSha256(const std::filesystem::path& path, std::string& error) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "cannot open " + path.string();
        return {};
    }
    Sha256 sha;
    std::array<unsigned char, 65536> buffer{};
    while (input) {
        input.read(reinterpret_cast<char*>(buffer.data()), std::streamsize(buffer.size()));
        const std::streamsize count = input.gcount();
        if (count > 0) sha.update(buffer.data(), size_t(count));
    }
    if (!input.eof()) {
        error = "cannot read " + path.string();
        return {};
    }
    const auto digest = sha.finish();
    std::ostringstream text;
    text << std::hex << std::setfill('0');
    for (unsigned char value : digest) text << std::setw(2) << unsigned(value);
    return text.str();
}

void FaceDetailBundle::clear() { *this = FaceDetailBundle{}; }

bool FaceDetailBundle::valid() const {
    const size_t count = width > 0 && height > 0 ? size_t(width) * size_t(height) : 0;
    return width >= 3 && height >= 3 && count == identityMm.size() && count == expressionMm.size() &&
           count == confidence.size() && count == coverage.size() && count * 3 == identityNormal.size() &&
           count * 3 == expressionNormal.size();
}

bool FaceDetailBundle::load(const std::filesystem::path& directory, std::string& error) {
    clear();
    try {
        namespace fs = std::filesystem;
        const fs::path manifestPath = directory / "detail_manifest.json";
        std::ifstream stream(manifestPath);
        if (!stream) {
            error = "cannot open " + manifestPath.string();
            return false;
        }
        const nlohmann::json manifest = nlohmann::json::parse(stream);
        if (manifest.value("schema", std::string()) != kSchema) {
            error = "unsupported face-detail schema";
            return false;
        }
        if (!manifest.contains("resolution") || !manifest["resolution"].is_array() || manifest["resolution"].size() != 2) {
            error = "face-detail resolution must be [width, height]";
            return false;
        }
        width = manifest["resolution"][0].get<int>();
        height = manifest["resolution"][1].get<int>();
        if (width < 3 || height < 3 || width > 16384 || height > 16384) {
            error = "face-detail resolution must be between 3 and 16384 pixels per axis";
            return false;
        }
        if (manifest.value("units", std::string()) != "displacement=mm along neutral surface normal; texel=mm; mesh=m" ||
            manifest.value("uv_origin", std::string()) != "PNG top-left; tangent +U=image +x; tangent +V=image -y" ||
            manifest.value("neutral_expression_weight", -1.0) != 0.0) {
            error = "face-detail units, UV origin, or neutral expression contract is unsupported";
            return false;
        }
        const auto displacement = manifest.value("displacement_png", nlohmann::json::object());
        if (displacement.value("encoding", std::string()) !=
                "uint16(round(32768 + 32767 * displacement_mm / 8))" ||
            std::abs(displacement.value("range_mm", 0.0) - double(kDisplacementRangeMm)) > 1e-9) {
            error = "unsupported face-detail displacement encoding";
            return false;
        }
        if (!manifest.contains("texel_mm") || !manifest["texel_mm"].is_array() || manifest["texel_mm"].size() != 2) {
            error = "face-detail texel_mm must contain U/V millimetres";
            return false;
        }
        for (size_t i = 0; i < 2; ++i) {
            texelMm[i] = manifest["texel_mm"][i].get<float>();
            if (!std::isfinite(texelMm[i]) || texelMm[i] <= 0.0f) {
                error = "face-detail texel_mm values must be finite and positive";
                return false;
            }
        }
        static constexpr std::array<const char*, 7> required = {
            "face_detail.npz", "identity_normal.png", "expression_normal.png",
            "identity_displacement.png", "expression_displacement.png",
            "detail_confidence.png", "detail_coverage.png"
        };
        if (!manifest.contains("files") || !manifest["files"].is_object()) {
            error = "face-detail manifest has no file checksums";
            return false;
        }
        for (const char* name : required) {
            if (!manifest["files"].contains(name) || !manifest["files"][name].is_string()) {
                error = std::string("face-detail manifest is missing checksum for ") + name;
                return false;
            }
        }
        for (const auto& [name, checksum] : manifest["files"].items()) {
            if (!safeFileName(name) || name == "detail_manifest.json" || !checksum.is_string()) {
                error = "unsafe or invalid face-detail manifest file entry: " + name;
                return false;
            }
            std::string hashError;
            const std::string actual = faceDetailSha256(directory / name, hashError);
            if (actual.empty()) {
                error = hashError;
                return false;
            }
            if (actual != checksum.get<std::string>()) {
                error = "face-detail checksum mismatch: " + name;
                return false;
            }
        }
        const auto provenance = manifest.value("provenance", nlohmann::json::object());
        if (provenance.is_object()) {
            metricDisplacementRecovered = provenance.value("metric_displacement_recovered", false);
            provenanceKind = provenance.value("kind", std::string());
        }
        std::string drv = manifest.value("expression_driver", std::string());
        if (drv.empty() && provenance.is_object()) drv = provenance.value("expression_driver", std::string());
        if (drv.empty()) drv = "photo_flame";
        if (drv != "photo_flame" && drv != "smile" && drv != "brow_raise" && drv != "brow_furrow" &&
            drv != "jaw" && drv != "facs_magnitude" && drv != "none") {
            error = "unsupported face-detail expression_driver: " + drv;
            clear();
            return false;
        }
        expressionDriver = std::move(drv);
        root = directory;
        if (!loadDisplacement16(directory / "identity_displacement.png", width, height, identityMm, error) ||
            !loadDisplacement16(directory / "expression_displacement.png", width, height, expressionMm, error) ||
            !loadGray8(directory / "detail_confidence.png", width, height, confidence, error) ||
            !loadGray8(directory / "detail_coverage.png", width, height, coverage, error) ||
            !loadNormal8(directory / "identity_normal.png", width, height, identityNormal, error) ||
            !loadNormal8(directory / "expression_normal.png", width, height, expressionNormal, error)) {
            clear();
            return false;
        }
        identityMaxAbsMm = 0.0f;
        expressionMaxAbsMm = 0.0f;
        for (size_t i = 0; i < identityMm.size(); ++i) {
            const float mask = confidence[i] * coverage[i];
            identityMaxAbsMm = std::max(identityMaxAbsMm, std::abs(identityMm[i] * mask));
            expressionMaxAbsMm = std::max(expressionMaxAbsMm, std::abs(expressionMm[i] * mask));
        }
        std::vector<float> expected;
        if (!tangentNormal(0.0f, expected, error)) {
            clear();
            return false;
        }
        if (normalDifference(identityNormal, expected) > 0.012f) {
            error = "identity normal PNG disagrees with displacement data";
            clear();
            return false;
        }
        if (!tangentNormal(1.0f, expected, error)) {
            clear();
            return false;
        }
        if (normalDifference(expressionNormal, expected) > 0.012f) {
            error = "expression normal PNG disagrees with displacement data";
            clear();
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        error = std::string("invalid face-detail bundle: ") + e.what();
        clear();
        return false;
    }
}

bool FaceDetailBundle::composeDisplacement(float expressionWeight, std::vector<float>& out, std::string& error) const {
    if (!valid()) {
        error = "face-detail arrays are not initialized";
        return false;
    }
    if (!std::isfinite(expressionWeight) || expressionWeight < 0.0f || expressionWeight > 1.0f) {
        error = "face-detail expression weight must be in [0, 1]";
        return false;
    }
    out.resize(identityMm.size());
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = (identityMm[i] + expressionWeight * expressionMm[i]) * confidence[i] * coverage[i];
    return true;
}

bool FaceDetailBundle::tangentNormal(float expressionWeight, std::vector<float>& out, std::string& error) const {
    std::vector<float> height;
    if (!composeDisplacement(expressionWeight, height, error)) return false;
    out.resize(height.size() * 3);
    auto gradientU = [&](int x, int y) {
        const int left = std::max(0, x - 1), right = std::min(width - 1, x + 1);
        return (double(height[size_t(y) * width + right]) - double(height[size_t(y) * width + left])) /
               (double(right - left) * texelMm[0]);
    };
    auto gradientV = [&](int x, int y) {
        const int top = std::max(0, y - 1), bottom = std::min(this->height - 1, y + 1);
        return -(double(height[size_t(bottom) * width + x]) - double(height[size_t(top) * width + x])) /
               (double(bottom - top) * texelMm[1]);
    };
    for (int y = 0; y < this->height; ++y) for (int x = 0; x < width; ++x) {
        const size_t i = size_t(y) * width + x;
        double nx = -gradientU(x, y), ny = -gradientV(x, y), nz = 1.0;
        const double length = std::max(std::sqrt(nx * nx + ny * ny + 1.0), 1e-12);
        nx /= length; ny /= length; nz /= length;
        const double strength = double(confidence[i]) * coverage[i];
        nx *= strength; ny *= strength; nz = nz * strength + (1.0 - strength);
        const double blendedLength = std::max(std::sqrt(nx * nx + ny * ny + nz * nz), 1e-12);
        out[i * 3] = float(nx / blendedLength);
        out[i * 3 + 1] = float(ny / blendedLength);
        out[i * 3 + 2] = float(nz / blendedLength);
    }
    return true;
}

bool FaceDetailBundle::interpolatedNormal(float expressionWeight, std::vector<float>& out, std::string& error) const {
    if (!valid()) {
        error = "face-detail arrays are not initialized";
        return false;
    }
    if (!std::isfinite(expressionWeight) || expressionWeight < 0.0f || expressionWeight > 1.0f) {
        error = "face-detail expression weight must be in [0, 1]";
        return false;
    }
    out.resize(identityNormal.size());
    for (size_t i = 0; i < out.size(); i += 3) {
        const double x = identityNormal[i] * (1.0f - expressionWeight) + expressionNormal[i] * expressionWeight;
        const double y = identityNormal[i + 1] * (1.0f - expressionWeight) + expressionNormal[i + 1] * expressionWeight;
        const double z = identityNormal[i + 2] * (1.0f - expressionWeight) + expressionNormal[i + 2] * expressionWeight;
        const double length = std::max(std::sqrt(x * x + y * y + z * z), 1e-12);
        out[i] = float(x / length); out[i + 1] = float(y / length); out[i + 2] = float(z / length);
    }
    return true;
}

float FaceDetailBundle::decodeDisplacementMm(std::uint16_t encoded) {
    return (float(encoded) - 32768.0f) * (kDisplacementRangeMm / 32767.0f);
}

float FaceDetailBundle::sampleField(const std::vector<float>& field, int width, int height, float u, float v) {
    if (width <= 0 || height <= 0 || field.size() != size_t(width) * size_t(height)) return 0.0f;
    const float x = std::clamp(u, 0.0f, 1.0f) * float(width - 1);
    const float y = (1.0f - std::clamp(v, 0.0f, 1.0f)) * float(height - 1);
    const int x0 = int(x), y0 = int(y);
    const int x1 = std::min(width - 1, x0 + 1), y1 = std::min(height - 1, y0 + 1);
    const float fx = x - float(x0), fy = y - float(y0);
    const float a = field[size_t(y0) * width + x0] * (1.0f - fx) + field[size_t(y0) * width + x1] * fx;
    const float b = field[size_t(y1) * width + x0] * (1.0f - fx) + field[size_t(y1) * width + x1] * fx;
    return a * (1.0f - fy) + b * fy;
}

float FaceDetailBundle::sampleDisplacementMm(float u, float v, float expressionWeight) const {
    if (!valid()) return 0.0f;
    const float identity = sampleField(identityMm, width, height, u, v);
    const float expression = sampleField(expressionMm, width, height, u, v);
    const float conf = sampleField(confidence, width, height, u, v);
    const float cov = sampleField(coverage, width, height, u, v);
    return (identity + std::clamp(expressionWeight, 0.0f, 1.0f) * expression) * conf * cov;
}

void FaceDetailBundle::composeSlopeNormal(const float* nId, const float* nExpr,
                                          float idWeight, float exprWeight, float* out) {
    const float z0 = std::max(nId[2], 0.20f);
    const float s0x = nId[0] / z0;
    const float s0y = nId[1] / z0;
    float sx = s0x * idWeight;
    float sy = s0y * idWeight;
    if (std::abs(exprWeight) > 1e-4f) {
        const float z1 = std::max(nExpr[2], 0.20f);
        const float s1x = nExpr[0] / z1;
        const float s1y = nExpr[1] / z1;
        sx += (s1x - s0x) * exprWeight;
        sy += (s1y - s0y) * exprWeight;
    }
    const float invLen = 1.0f / std::max(std::sqrt(sx * sx + sy * sy + 1.0f), 1e-12f);
    out[0] = sx * invLen;
    out[1] = sy * invLen;
    out[2] = invLen;
}

bool FaceDetailBundle::composeSlopeNormals(float idWeight, float exprWeight,
                                           std::vector<float>& out, std::string& error) const {
    if (!valid()) {
        error = "face-detail arrays are not initialized";
        return false;
    }
    if (!std::isfinite(idWeight) || !std::isfinite(exprWeight) ||
        idWeight < 0.0f || idWeight > 1.0f || exprWeight < 0.0f || exprWeight > 1.0f) {
        error = "face-detail slope weights must be finite and in [0, 1]";
        return false;
    }
    out.resize(identityNormal.size());
    for (size_t i = 0; i < out.size(); i += 3) {
        composeSlopeNormal(&identityNormal[i], &expressionNormal[i], idWeight, exprWeight, &out[i]);
    }
    return true;
}

void FaceDetailBundle::packNormalBottomUpRGBA8(const std::vector<float>& normals, int width, int height,
                                               std::vector<unsigned char>& outRGBA) {
    if (width <= 0 || height <= 0 || normals.size() != size_t(width) * size_t(height) * 3) {
        outRGBA.clear();
        return;
    }
    outRGBA.resize(size_t(width) * size_t(height) * 4);
    auto enc = [](float v) -> unsigned char {
        return static_cast<unsigned char>(std::clamp(std::nearbyint((v * 0.5f + 0.5f) * 255.0f), 0.0f, 255.0f));
    };
    for (int y = 0; y < height; ++y) {
        const int srcY = height - 1 - y; // PNG row 0 (V=1) -> OpenGL row height-1 (V=1)
        const size_t srcRow = size_t(srcY) * size_t(width) * 3;
        const size_t dstRow = size_t(y) * size_t(width) * 4;
        for (int x = 0; x < width; ++x) {
            outRGBA[dstRow + size_t(x) * 4 + 0] = enc(normals[srcRow + size_t(x) * 3 + 0]);
            outRGBA[dstRow + size_t(x) * 4 + 1] = enc(normals[srcRow + size_t(x) * 3 + 1]);
            outRGBA[dstRow + size_t(x) * 4 + 2] = enc(normals[srcRow + size_t(x) * 3 + 2]);
            outRGBA[dstRow + size_t(x) * 4 + 3] = 255;
        }
    }
}

float FaceDetailBundle::evaluateExpressionWeight(const FaceDetailExprInput& in) const {
    if (expressionDriver == "none") return 0.0f;
    if (expressionDriver == "photo_flame") {
        return (in.isPhotoFlame && in.hasPhotoFlame) ? std::clamp(in.photoFlameWeight, 0.0f, 1.0f) : 0.0f;
    }
    if (expressionDriver == "smile") {
        return std::clamp(std::max({in.smile, in.openSmile, in.facsSmile}), 0.0f, 1.0f);
    }
    if (expressionDriver == "brow_raise") {
        return std::clamp(std::max(std::max(0.0f, in.browRaise), in.facsBrowUp), 0.0f, 1.0f);
    }
    if (expressionDriver == "brow_furrow") {
        return std::clamp(std::max(std::max(0.0f, -in.browRaise), in.facsBrowDown), 0.0f, 1.0f);
    }
    if (expressionDriver == "jaw") {
        return std::clamp(std::max({in.jawDeg / 24.0f, in.speech, in.facsJaw}), 0.0f, 1.0f);
    }
    if (expressionDriver == "facs_magnitude") {
        return std::clamp(std::max({in.smile, in.openSmile, in.purse, in.speech,
                                    in.jawDeg / 24.0f, std::abs(in.browRaise),
                                    in.squint, in.facsMax}), 0.0f, 1.0f);
    }
    return 0.0f;
}

std::filesystem::path findFaceDetailBundleDir(const std::filesystem::path& headObjPath,
                                              const std::string& explicitDir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path headDir = headObjPath.empty() ? fs::path() : headObjPath.parent_path();
    auto hasManifest = [&](const fs::path& d) {
        return !d.empty() && fs::is_regular_file(d / "detail_manifest.json", ec);
    };
    if (!explicitDir.empty()) {
        fs::path cand(explicitDir);
        if (cand.is_relative() && !headDir.empty()) cand = headDir / cand;
        if (hasManifest(cand)) return fs::weakly_canonical(cand, ec);
    }
    if (!headDir.empty()) {
        if (hasManifest(headDir / "face_detail")) return fs::weakly_canonical(headDir / "face_detail", ec);
        if (hasManifest(headDir)) return fs::weakly_canonical(headDir, ec);
    }
    return {};
}

} // namespace fb
