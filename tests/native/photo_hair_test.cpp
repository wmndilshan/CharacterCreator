// Photographed hair map (fbhair/PhotoHair.hpp): text decoding, sampling, strength, and that it travels with the style.
#include "fbhair/PhotoHair.hpp"
#include "fbhair/StyleSpec.hpp"

#include <cstdio>
#include <string>
#include <vector>

static int gFails = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++gFails; } } while (0)

using fbh::PhotoHair;

static std::string encode(const std::vector<uint8_t>& raw) {
    static const char* k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string s = "ccph1:";
    for (size_t i = 0; i < raw.size(); i += 3) {
        const uint32_t a = raw[i] << 16 | (i + 1 < raw.size() ? raw[i + 1] << 8 : 0) | (i + 2 < raw.size() ? raw[i + 2] : 0);
        s += k[a >> 18]; s += k[a >> 12 & 63]; s += i + 1 < raw.size() ? k[a >> 6 & 63] : '='; s += i + 2 < raw.size() ? k[a & 63] : '=';
    }
    return s;
}

int main() {
    const size_t cells = size_t(PhotoHair::kEl) * PhotoHair::kAz;
    std::vector<uint8_t> raw(12 + PhotoHair::kCh * cells, 0);
    const float centre[3] = {0.01f, 0.02f, 0.03f};
    std::memcpy(raw.data(), centre, 12);
    const uint8_t values[PhotoHair::kCh] = {148, 255, 50, 255, 160, 255, 128, 51};
    for (int c = 0; c < PhotoHair::kCh; ++c) std::fill_n(raw.begin() + 12 + c * cells, cells, values[c]);
    const std::string text = encode(raw);

    const PhotoHair h = PhotoHair::decode(text, 1.0f);
    CHECK(h.valid());
    CHECK(std::abs(h.centre.y - 0.02f) < 1e-7f);
    for (const glm::vec3 d : {glm::vec3(0, 0, 1), glm::vec3(0.02f, 0.3f, -1), glm::vec3(0, 1, 0), glm::vec3(-1, -1, 0)}) {   // across the seam and the poles
        const auto s = h.at(h.centre + d * 0.1f);
        CHECK(std::abs(s.hairline - 0.010f) < 1e-5f);
        CHECK(std::abs(s.hairlineW - 1.0f) < 1e-5f);
        CHECK(std::abs(s.height - 0.020f) < 1e-5f);
        CHECK(std::abs(s.lengthK - 2.0f) < 1e-4f);
        CHECK(std::abs(s.density - 0.2f) < 1e-4f);
        CHECK(std::isfinite(s.flow.x + s.flow.y + s.flow.z));
    }
    CHECK(h.at(h.centre + glm::vec3(0, 0, 0.1f)).flow.x > 0.99f);              // "east" at the face is +x

    const PhotoHair half = PhotoHair::decode(text, 0.5f);
    CHECK(std::abs(half.at(h.centre + glm::vec3(0, 0, 0.1f)).hairlineW - 0.5f) < 1e-5f);
    CHECK(!PhotoHair::decode(text, 0.0f).valid());
    CHECK(!PhotoHair::decode("", 1.0f).valid());
    CHECK(!PhotoHair::decode("ccph1:AAAA", 1.0f).valid());
    CHECK(!PhotoHair::decode("ccph1:" + std::string(text.size() - 6, '!'), 1.0f).valid());
    CHECK(!PhotoHair::decode(text.substr(0, text.size() / 2), 1.0f).valid());

    // colour map and outline table
    std::vector<uint8_t> more = raw;
    more.insert(more.end(), PhotoHair::kTint * cells, 192);                    // twice the style's absorption
    std::string tinted = encode(more);
    tinted.replace(0, 6, "ccph2:");
    const PhotoHair t2 = PhotoHair::decode(tinted, 1.0f);
    CHECK(t2.valid() && std::abs(t2.tint(h.centre + glm::vec3(0, 0, 0.1f)).g - 2.0f) < 1e-4f);
    CHECK(h.tint(h.centre + glm::vec3(0, 0, 0.1f)) == glm::vec3(1.0f));
    CHECK(!t2.outline(t2.centre).x && !t2.outline(t2.centre).none);
    for (int side = 0; side < PhotoHair::kSide; ++side)                        // 60 mm to each side, down to 14 cm below the centre
        for (int i = 0; i < PhotoHair::kRow; ++i) more.push_back(i > 20 ? 1 : side == 3 ? 0 : side == 1 ? 168 : 88);
    std::string outlined = encode(more);
    outlined.replace(0, 6, "ccph3:");
    const PhotoHair t3 = PhotoHair::decode(outlined, 1.0f);
    CHECK(t3.valid());
    const auto o = t3.outline(t3.centre - glm::vec3(0, 0.05f, 0));
    CHECK(o.x && o.back && !o.front && !o.none && std::abs(o.lo + 0.060f) < 1e-5f && std::abs(o.hi - 0.060f) < 1e-5f);
    CHECK(t3.outline(t3.centre - glm::vec3(0, 0.17f, 0)).none && !t3.outline(t3.centre - glm::vec3(0, 0.17f, 0)).x);
    CHECK(!t3.outline(t3.centre + glm::vec3(0, 0.08f, 0)).x);                  // above the table
    CHECK(!PhotoHair::decode("ccph3:" + tinted.substr(6), 1.0f).valid());

    fbh::StyleSpec a;
    a.photoHair = text;
    a.photoHairStrength = 0.7f;
    const fbh::StyleSpec b = nlohmann::json::parse(nlohmann::json(a).dump()).get<fbh::StyleSpec>();
    CHECK(b.photoHair == text && b.photoHairStrength == 0.7f);
    CHECK(nlohmann::json::parse(R"({"density":1.0})").get<fbh::StyleSpec>().photoHair.empty());     // styles saved before this existed

    std::printf(gFails ? "%d failures\n" : "photo_hair_test: all passed\n", gFails);
    return gFails ? 1 : 0;
}
