#include "FaceDetail.hpp"

#include "nlohmann/json.hpp"
#include "stb_image_write.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <vector>

namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::cerr << "FAIL line " << __LINE__ << ": " #c "\n"; ++failures; } } while (0)

static bool near(float a, float b, float eps = 1e-5f) { return std::abs(a - b) <= eps; }

static std::vector<float> referenceNormal(const std::vector<float>& identity, const std::vector<float>& expression,
                                          const std::vector<float>& confidence, const std::vector<float>& coverage,
                                          int w, int h, float weight, float texelU, float texelV) {
    std::vector<float> height(identity.size());
    for (size_t i = 0; i < height.size(); ++i)
        height[i] = (identity[i] + weight * expression[i]) * confidence[i] * coverage[i];
    std::vector<float> normal(height.size() * 3);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        const int xl = std::max(0, x - 1), xr = std::min(w - 1, x + 1);
        const int yt = std::max(0, y - 1), yb = std::min(h - 1, y + 1);
        const double du = (double(height[y * w + xr]) - height[y * w + xl]) / ((xr - xl) * texelU);
        const double dv = -(double(height[yb * w + x]) - height[yt * w + x]) / ((yb - yt) * texelV);
        double nx = -du, ny = -dv, nz = 1.0;
        const double length = std::sqrt(nx * nx + ny * ny + nz * nz);
        nx /= length; ny /= length; nz /= length;
        const size_t i = size_t(y) * w + x;
        const double strength = double(confidence[i]) * coverage[i];
        nx *= strength; ny *= strength; nz = nz * strength + 1.0 - strength;
        const double blended = std::sqrt(nx * nx + ny * ny + nz * nz);
        normal[i * 3] = float(nx / blended);
        normal[i * 3 + 1] = float(ny / blended);
        normal[i * 3 + 2] = float(nz / blended);
    }
    return normal;
}

static void writePng8(const fs::path& path, int w, int h, int channels, const std::vector<unsigned char>& pixels) {
    CHECK(stbi_write_png(path.string().c_str(), w, h, channels, pixels.data(), w * channels) != 0);
}

static std::uint32_t pngCrc32(const unsigned char* data, size_t len) {
    std::uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < len; ++i) {
        c ^= data[i];
        for (int b = 0; b < 8; ++b) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
    }
    return c ^ 0xffffffffu;
}

static void appendBE32(std::vector<unsigned char>& dst, std::uint32_t v) {
    dst.push_back(static_cast<unsigned char>((v >> 24) & 0xffu));
    dst.push_back(static_cast<unsigned char>((v >> 16) & 0xffu));
    dst.push_back(static_cast<unsigned char>((v >> 8) & 0xffu));
    dst.push_back(static_cast<unsigned char>(v & 0xffu));
}

static void appendChunk(std::vector<unsigned char>& png, const char type[4], const std::vector<unsigned char>& payload) {
    appendBE32(png, static_cast<std::uint32_t>(payload.size()));
    const size_t typePos = png.size();
    png.insert(png.end(), type, type + 4);
    png.insert(png.end(), payload.begin(), payload.end());
    appendBE32(png, pngCrc32(png.data() + typePos, 4 + payload.size()));
}

static void writePng16(const fs::path& path, int w, int h, const std::vector<float>& values) {
    // Minimal standard 16-bit grayscale PNG writer (big-endian uint16 samples, stored DEFLATE blocks).
    // stbi_write_png only supports 8-bit output.
    std::vector<unsigned char> raw;
    raw.reserve(size_t(h) * (1 + size_t(w) * 2));
    for (int y = 0; y < h; ++y) {
        raw.push_back(0); // filter type: None
        for (int x = 0; x < w; ++x) {
            const float v = values[size_t(y) * size_t(w) + size_t(x)];
            const std::uint16_t e = std::uint16_t(std::clamp(std::nearbyint(32768.0 + 32767.0 * double(v) / 8.0), 0.0, 65535.0));
            raw.push_back(static_cast<unsigned char>((e >> 8) & 0xffu));
            raw.push_back(static_cast<unsigned char>(e & 0xffu));
        }
    }
    std::vector<unsigned char> z;
    z.push_back(0x78); z.push_back(0x01); // zlib header (DEFLATE, 32K window)
    size_t pos = 0;
    while (pos < raw.size() || pos == 0) {
        const size_t n = std::min<size_t>(65535, raw.size() - pos);
        const bool last = (pos + n == raw.size());
        z.push_back(last ? 0x01 : 0x00);
        const std::uint16_t len = static_cast<std::uint16_t>(n);
        const std::uint16_t nlen = static_cast<std::uint16_t>(~len);
        z.push_back(static_cast<unsigned char>(len & 0xffu));
        z.push_back(static_cast<unsigned char>((len >> 8) & 0xffu));
        z.push_back(static_cast<unsigned char>(nlen & 0xffu));
        z.push_back(static_cast<unsigned char>((nlen >> 8) & 0xffu));
        z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(pos), raw.begin() + static_cast<std::ptrdiff_t>(pos + n));
        pos += n;
        if (last) break;
    }
    std::uint32_t s1 = 1u, s2 = 0u;
    for (unsigned char b : raw) { s1 = (s1 + b) % 65521u; s2 = (s2 + s1) % 65521u; }
    appendBE32(z, (s2 << 16) | s1);

    static constexpr unsigned char sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    std::vector<unsigned char> png(sig, sig + 8);
    std::vector<unsigned char> ihdr;
    appendBE32(ihdr, static_cast<std::uint32_t>(w));
    appendBE32(ihdr, static_cast<std::uint32_t>(h));
    ihdr.push_back(16); // bit depth
    ihdr.push_back(0);  // color type: grayscale
    ihdr.push_back(0);  // compression
    ihdr.push_back(0);  // filter
    ihdr.push_back(0);  // interlace
    appendChunk(png, "IHDR", ihdr);
    appendChunk(png, "IDAT", z);
    appendChunk(png, "IEND", {});
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    CHECK(out.good());
}

static void writeBundle(const fs::path& root) {
    constexpr int w = 5, h = 4;
    fs::create_directories(root);
    std::vector<float> identity(w * h), expression(w * h), confidence(w * h, 1.0f), coverage(w * h, 1.0f);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        const size_t i = size_t(y) * w + x;
        identity[i] = 0.025f * x * x - 0.04f * y;
        expression[i] = 0.03f * x * y - 0.02f * y * y;
    }
    confidence[0] = 0.0f;
    coverage[1] = 128.0f / 255.0f;
    writePng16(root / "identity_displacement.png", w, h, identity);
    writePng16(root / "expression_displacement.png", w, h, expression);
    for (const auto& item : {std::pair{"detail_confidence.png", &confidence}, {"detail_coverage.png", &coverage}}) {
        std::vector<unsigned char> pixels(item.second->size());
        for (size_t i = 0; i < pixels.size(); ++i) pixels[i] = static_cast<unsigned char>(std::nearbyint((*item.second)[i] * 255.0f));
        writePng8(root / item.first, w, h, 1, pixels);
    }
    for (int pass = 0; pass < 2; ++pass) {
        const auto normal = referenceNormal(identity, expression, confidence, coverage, w, h, float(pass), 0.5f, 0.25f);
        std::vector<unsigned char> pixels(normal.size());
        for (size_t i = 0; i < normal.size(); ++i)
            pixels[i] = static_cast<unsigned char>(std::clamp(std::nearbyint((normal[i] * 0.5f + 0.5f) * 255.0f), 0.0f, 255.0f));
        writePng8(root / (pass ? "expression_normal.png" : "identity_normal.png"), w, h, 3, pixels);
    }
    std::ofstream(root / "face_detail.npz", std::ios::binary) << "synthetic PNG-field fixture; no NPZ payload is parsed";
    nlohmann::json manifest = {
        {"schema", fb::FaceDetailBundle::kSchema}, {"resolution", {w, h}},
        {"units", "displacement=mm along neutral surface normal; texel=mm; mesh=m"},
        {"uv_origin", "PNG top-left; tangent +U=image +x; tangent +V=image -y"},
        {"neutral_expression_weight", 0.0},
        {"displacement_png", {{"encoding", "uint16(round(32768 + 32767 * displacement_mm / 8))"}, {"range_mm", 8.0}}},
        {"texel_mm", {0.5, 0.25}}, {"provenance", {{"kind", "synthetic known-field native test"}}},
        {"files", nlohmann::json::object()}
    };
    for (const auto& entry : fs::directory_iterator(root)) {
        std::string error;
        manifest["files"][entry.path().filename().string()] = fb::faceDetailSha256(entry.path(), error);
        CHECK(error.empty());
    }
    std::ofstream(root / "detail_manifest.json") << manifest.dump(2) << "\n";
}

static double angleDeg(const std::vector<float>& a, const std::vector<float>& b, size_t i) {
    const double dot = std::clamp(double(a[i]) * b[i] + a[i + 1] * b[i + 1] + a[i + 2] * b[i + 2], -1.0, 1.0);
    return std::acos(dot) * 57.29577951308232;
}

int main() {
    const fs::path root = fs::temp_directory_path() / "cc_face_detail_test";
    fs::remove_all(root);
    writeBundle(root);
    std::string error;
    CHECK(fb::faceDetailSha256(root / "face_detail.npz", error).size() == 64);
    std::ofstream(root / "abc.txt", std::ios::binary) << "abc";
    CHECK(fb::faceDetailSha256(root / "abc.txt", error) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    CHECK(near(fb::FaceDetailBundle::decodeDisplacementMm(32768), 0.0f));
    CHECK(near(fb::FaceDetailBundle::decodeDisplacementMm(65535), 8.0f));
    CHECK(near(fb::FaceDetailBundle::decodeDisplacementMm(0), -8.00024414f));
    const std::vector<float> uvField = {0, 1, 2, 3, 4, 5};
    CHECK(near(fb::FaceDetailBundle::sampleField(uvField, 3, 2, 0.0f, 1.0f), 0.0f));
    CHECK(near(fb::FaceDetailBundle::sampleField(uvField, 3, 2, 1.0f, 0.0f), 5.0f));
    CHECK(near(fb::FaceDetailBundle::sampleField(uvField, 3, 2, 0.5f, 0.5f), 2.5f));

    fb::FaceDetailBundle bundle;
    CHECK(bundle.load(root, error));
    if (!bundle.valid()) {
        std::cerr << "bundle load error: " << error << "\n";
        return 1;
    }
    CHECK(error.empty());
    CHECK(bundle.valid());
    CHECK(bundle.width == 5 && bundle.height == 4);
    CHECK(near(bundle.texelMm[0], 0.5f) && near(bundle.texelMm[1], 0.25f));
    CHECK(bundle.confidence[0] == 0.0f && near(bundle.coverage[1], 128.0f / 255.0f));

    std::vector<float> neutral, half, posed;
    CHECK(bundle.composeDisplacement(0.0f, neutral, error));
    CHECK(bundle.composeDisplacement(0.5f, half, error));
    CHECK(bundle.composeDisplacement(1.0f, posed, error));
    for (size_t i = 0; i < neutral.size(); ++i) {
        const float mask = bundle.confidence[i] * bundle.coverage[i];
        CHECK(near(neutral[i], bundle.identityMm[i] * mask));
        CHECK(near(half[i], (bundle.identityMm[i] + 0.5f * bundle.expressionMm[i]) * mask));
        CHECK(near(posed[i], (bundle.identityMm[i] + bundle.expressionMm[i]) * mask));
    }
    CHECK(neutral[0] == 0.0f && posed[0] == 0.0f);
    CHECK(!bundle.composeDisplacement(-0.01f, half, error));
    CHECK(!bundle.composeDisplacement(1.01f, half, error));
    CHECK(!bundle.composeDisplacement(std::numeric_limits<float>::quiet_NaN(), half, error));
    CHECK(near(bundle.sampleDisplacementMm(1.0f, 0.0f, 0.5f), half.back()));
    CHECK(near(bundle.sampleDisplacementMm(0.0f, 1.0f, 0.5f), half.front()));

    std::vector<float> exact, interpolated;
    CHECK(bundle.tangentNormal(0.5f, exact, error));
    CHECK(bundle.interpolatedNormal(0.5f, interpolated, error));
    double maxAngle = 0.0;
    for (size_t i = 0; i < exact.size(); i += 3) {
        CHECK(near(std::sqrt(exact[i] * exact[i] + exact[i + 1] * exact[i + 1] + exact[i + 2] * exact[i + 2]), 1.0f));
        maxAngle = std::max(maxAngle, angleDeg(exact, interpolated, i));
    }
    std::cout << "half-weight baked-normal interpolation max angular error: " << maxAngle << " deg\n";
    CHECK(maxAngle > 0.0);

    fb::FaceDetailBundle ramp;
    ramp.width = ramp.height = 3;
    ramp.texelMm = {0.5f, 0.5f};
    ramp.identityMm.resize(9); ramp.expressionMm.assign(9, 0.0f);
    ramp.confidence.assign(9, 1.0f); ramp.coverage.assign(9, 1.0f);
    ramp.identityNormal.assign(27, 0.0f); ramp.expressionNormal.assign(27, 0.0f);
    for (int y = 0; y < 3; ++y) for (int x = 0; x < 3; ++x) ramp.identityMm[y * 3 + x] = 2.0f * x;
    CHECK(ramp.tangentNormal(0.0f, exact, error));
    CHECK(near(exact[0], -4.0f / std::sqrt(17.0f)) && near(exact[1], 0.0f) && near(exact[2], 1.0f / std::sqrt(17.0f)));
    for (int y = 0; y < 3; ++y) for (int x = 0; x < 3; ++x) ramp.identityMm[y * 3 + x] = 2.0f * y;
    CHECK(ramp.tangentNormal(0.0f, exact, error));
    CHECK(near(exact[0], 0.0f) && near(exact[1], 4.0f / std::sqrt(17.0f)) && near(exact[2], 1.0f / std::sqrt(17.0f)));
    ramp.confidence[4] = 0.0f;
    CHECK(ramp.tangentNormal(0.0f, exact, error));
    CHECK(near(exact[12], 0.0f) && near(exact[13], 0.0f) && near(exact[14], 1.0f));

    const fs::path corrupt = root.parent_path() / "cc_face_detail_corrupt";
    fs::remove_all(corrupt); fs::copy(root, corrupt, fs::copy_options::recursive);
    std::ofstream(corrupt / "identity_normal.png", std::ios::binary | std::ios::app) << "tampered";
    fb::FaceDetailBundle rejected;
    CHECK(!rejected.load(corrupt, error));
    CHECK(error.find("checksum mismatch") != std::string::npos);

    fs::remove_all(corrupt); fs::copy(root, corrupt, fs::copy_options::recursive);   // fresh copy (MinGW ignores overwrite_existing)
    auto manifest = nlohmann::json::parse(std::ifstream(corrupt / "detail_manifest.json"));
    manifest["resolution"] = {4, 4};
    std::ofstream(corrupt / "detail_manifest.json") << manifest.dump(2);
    CHECK(!rejected.load(corrupt, error));
    CHECK(error.find("resolution") != std::string::npos);

    fs::remove_all(corrupt); fs::copy(root, corrupt, fs::copy_options::recursive);   // fresh copy (MinGW ignores overwrite_existing)
    manifest = nlohmann::json::parse(std::ifstream(corrupt / "detail_manifest.json"));
    manifest["files"]["../face_detail.npz"] = manifest["files"]["face_detail.npz"];
    std::ofstream(corrupt / "detail_manifest.json") << manifest.dump(2);
    CHECK(!rejected.load(corrupt, error));
    CHECK(error.find("unsafe") != std::string::npos);

    fs::remove_all(corrupt); fs::copy(root, corrupt, fs::copy_options::recursive);   // fresh copy (MinGW ignores overwrite_existing)
    fs::remove(corrupt / "detail_coverage.png");
    CHECK(!rejected.load(corrupt, error));

    // Reject an 8-bit PNG disguised as identity_displacement.png (even with valid checksum).
    fs::remove_all(corrupt); fs::copy(root, corrupt, fs::copy_options::recursive);   // fresh copy (MinGW ignores overwrite_existing)
    {
        std::vector<unsigned char> gray8(5 * 4, 128);
        writePng8(corrupt / "identity_displacement.png", 5, 4, 1, gray8);
        auto m8 = nlohmann::json::parse(std::ifstream(corrupt / "detail_manifest.json"));
        std::string hErr;
        m8["files"]["identity_displacement.png"] = fb::faceDetailSha256(corrupt / "identity_displacement.png", hErr);
        std::ofstream(corrupt / "detail_manifest.json") << m8.dump(2);
        CHECK(!rejected.load(corrupt, error));
        CHECK(error.find("16-bit") != std::string::npos);
    }

    // Flat field -> exact neutral tangent normal (0, 0, 1).
    {
        fb::FaceDetailBundle flat;
        flat.width = flat.height = 5;
        flat.texelMm = {0.25f, 0.25f};
        flat.identityMm.assign(25, 0.0f); flat.expressionMm.assign(25, 0.0f);
        flat.confidence.assign(25, 1.0f); flat.coverage.assign(25, 1.0f);
        flat.identityNormal.assign(75, 0.0f); flat.expressionNormal.assign(75, 0.0f);
        std::vector<float> fn;
        CHECK(flat.tangentNormal(0.0f, fn, error));
        for (size_t i = 0; i < fn.size(); i += 3)
            CHECK(near(fn[i], 0.0f) && near(fn[i + 1], 0.0f) && near(fn[i + 2], 1.0f));
    }

    // Gaussian bump outward normal handedness in all 4 quadrants + peak (0, 0, 1).
    {
        constexpr int n = 9;
        fb::FaceDetailBundle g;
        g.width = g.height = n;
        g.texelMm = {0.5f, 0.5f};
        g.identityMm.resize(n * n); g.expressionMm.assign(n * n, 0.0f);
        g.confidence.assign(n * n, 1.0f); g.coverage.assign(n * n, 1.0f);
        g.identityNormal.assign(n * n * 3, 0.0f); g.expressionNormal.assign(n * n * 3, 0.0f);
        for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
            const float dx = float(x - 4), dy = float(y - 4);
            g.identityMm[size_t(y) * n + x] = 1.5f * std::exp(-(dx * dx + dy * dy) / 6.0f);
        }
        std::vector<float> gn;
        CHECK(g.tangentNormal(0.0f, gn, error));
        auto at = [&](int x, int y) { return &gn[(size_t(y) * n + size_t(x)) * 3]; };
        CHECK(near(at(4, 4)[0], 0.0f) && near(at(4, 4)[1], 0.0f) && near(at(4, 4)[2], 1.0f));
        CHECK(at(2, 4)[0] < -0.1f && at(6, 4)[0] > 0.1f); // -U points -X, +U points +X
        CHECK(at(4, 2)[1] > 0.1f && at(4, 6)[1] < -0.1f);  // image top (+V) points +Y, bottom (-V) points -Y
    }

    // Periodic UV seam continuity: u=0 and u=1 slopes match for a periodic cosine wave.
    {
        constexpr int w = 16, h = 4;
        fb::FaceDetailBundle seam;
        seam.width = w; seam.height = h;
        seam.texelMm = {0.2f, 0.2f};
        seam.identityMm.resize(w * h); seam.expressionMm.assign(w * h, 0.0f);
        seam.confidence.assign(w * h, 1.0f); seam.coverage.assign(w * h, 1.0f);
        seam.identityNormal.assign(w * h * 3, 0.0f); seam.expressionNormal.assign(w * h * 3, 0.0f);
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x)
            seam.identityMm[size_t(y) * w + x] = 0.2f * std::cos(2.0f * 3.14159265f * float(x) / float(w - 1));
        std::vector<float> sn;
        CHECK(seam.tangentNormal(0.0f, sn, error));
        const size_t r = size_t(1) * w;
        CHECK(near(sn[(r + 0) * 3 + 0], -sn[(r + w - 1) * 3 + 0], 1e-4f));
    }

    // Slope-space normal composition matches exact tangentNormal(w) tightly across all weights & modes.
    {
        double maxSlopeErr = 0.0;
        for (float w : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
            std::vector<float> ex, sl;
            CHECK(bundle.tangentNormal(w, ex, error));
            CHECK(bundle.composeSlopeNormals(1.0f, w, sl, error));
            for (size_t i = 0; i < ex.size(); i += 3)
                maxSlopeErr = std::max(maxSlopeErr, angleDeg(ex, sl, i));
        }
        std::cout << "slope-space composition max angular error (w in [0,1]): " << maxSlopeErr << " deg\n";
        CHECK(maxSlopeErr < 0.6); // quantization only; exact in float without PNG rounding
        std::vector<float> idOnly, exprZero;
        CHECK(bundle.composeSlopeNormals(1.0f, 0.0f, idOnly, error));
        CHECK(bundle.composeSlopeNormals(0.0f, 0.0f, exprZero, error));
        for (size_t i = 0; i < exprZero.size(); i += 3)
            CHECK(near(exprZero[i], 0.0f) && near(exprZero[i + 1], 0.0f) && near(exprZero[i + 2], 1.0f));
    }

    // Bottom-up packing flips PNG row 0 (V=1) to OpenGL row height-1.
    {
        std::vector<float> n2 = {
            -1.0f, 0.0f, 1.0f,  1.0f, 0.0f, 1.0f, // top row (y=0, V=1)
             0.0f, -1.0f, 1.0f, 0.0f, 1.0f, 1.0f  // bottom row (y=1, V=0)
        };
        std::vector<unsigned char> rgba;
        fb::FaceDetailBundle::packNormalBottomUpRGBA8(n2, 2, 2, rgba);
        CHECK(rgba.size() == 16);
        CHECK(rgba[0] == 128 && rgba[1] == 0);   // GL row 0 = PNG row 1 col 0 (0, -1, 1)
        CHECK(rgba[8] == 0 && rgba[9] == 128);   // GL row 1 = PNG row 0 col 0 (-1, 0, 1)
    }

    // Expression-driver gating: Neutral/blink/gaze stay strictly 0 for photo_flame and declared drivers.
    {
        fb::FaceDetailExprInput neutral;
        CHECK(bundle.expressionDriver == "photo_flame");
        CHECK(bundle.evaluateExpressionWeight(neutral) == 0.0f);
        fb::FaceDetailExprInput pf;
        pf.isPhotoFlame = true; pf.hasPhotoFlame = true; pf.photoFlameWeight = 0.65f;
        CHECK(near(bundle.evaluateExpressionWeight(pf), 0.65f));
        pf.isPhotoFlame = false;
        CHECK(bundle.evaluateExpressionWeight(pf) == 0.0f);
        fb::FaceDetailBundle sm = bundle;
        sm.expressionDriver = "smile";
        fb::FaceDetailExprInput sIn; sIn.smile = 0.42f;
        CHECK(near(sm.evaluateExpressionWeight(sIn), 0.42f));
        CHECK(sm.evaluateExpressionWeight(neutral) == 0.0f);
        sm.expressionDriver = "brow_raise";
        fb::FaceDetailExprInput bIn; bIn.browRaise = 0.7f;
        CHECK(near(sm.evaluateExpressionWeight(bIn), 0.7f));
        bIn.browRaise = -0.5f;
        CHECK(sm.evaluateExpressionWeight(bIn) == 0.0f);
    }

    // Bundle discovery helper finds <head_dir>/face_detail and explicit relative/absolute paths.
    {
        const fs::path fakeHead = root.parent_path() / "cc_fake_head_dir" / "head.obj";
        const fs::path nested = fakeHead.parent_path() / "face_detail";
        fs::remove_all(fakeHead.parent_path());
        fs::create_directories(nested.parent_path());   // fs::copy creates nested (MinGW throws on an existing target dir)
        fs::copy(root, nested, fs::copy_options::recursive);
        CHECK(!fb::findFaceDetailBundleDir(fakeHead).empty());
        CHECK(fs::equivalent(fb::findFaceDetailBundleDir(fakeHead), nested));
        CHECK(fs::equivalent(fb::findFaceDetailBundleDir(fakeHead, "face_detail"), nested));
        fs::remove_all(fakeHead.parent_path());
    }

    fs::remove_all(root); fs::remove_all(corrupt);
    if (failures == 0) std::cout << "face_detail_test: OK\n";
    return failures == 0 ? 0 : 1;
}
