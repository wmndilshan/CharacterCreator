#pragma once
// Colours and sole height of the worn footwear, shared by the Wardrobe panel and the footwear.set command.
#include <algorithm>
#include <initializer_list>
#include <string>

#include <nlohmann/json.hpp>

#include "footwear/FootwearDefinition.h"

namespace fb {

// part: upper | toe | laces | sole; false when there is no such part
inline bool tintFootwear(clo3d::FootwearDefinition& d, const std::string& part, const clo3d::Vec3& c) {
    using R = clo3d::FootwearRegion;
    const auto put = [&](std::initializer_list<R> rs) { for (R r : rs) { d.slot(r).overrideColor = true; d.slot(r).color = c; } };
    if (part == "upper") put({R::Upper, R::HeelCounter, R::Strap, R::Tongue, R::Collar});
    else if (part == "toe") put({R::ToeCap});
    else if (part == "laces") put({R::Lace, R::Stitch});
    else if (part == "sole") put({R::Outsole, R::Midsole});
    else return false;
    return true;
}

// {kind, sock, heelHeightMm, sole_mm, colors {part: [r, g, b] sRGB 0..1}} (upperColor and soleColor: the older names);
// an empty string when it is understood
inline std::string readFootwear(const nlohmann::json& a, clo3d::FootwearDefinition& d) {
    d = clo3d::FootwearDefinition::make(clo3d::footwearKindFromKey(a.value("kind", std::string("sneaker"))),
                                        clo3d::sockStyleFromKey(a.value("sock", std::string("none"))));
    const auto mm = [&](const char* k, float lo, float hi, float& to) {
        if (a.contains(k) && a[k].is_number()) to = std::clamp(a[k].get<float>(), lo, hi) * 0.001f;
    };
    mm("heelHeightMm", 15.0f, 120.0f, d.heel.heelHeight);
    mm("sole_mm", 8.0f, 55.0f, d.fit.soleThickness);
    nlohmann::json colors = a.value("colors", nlohmann::json::object());
    if (!colors.is_object()) return "colors is {upper|toe|laces|sole: [r, g, b]}";
    if (a.contains("upperColor")) colors["upper"] = a["upperColor"];
    if (a.contains("soleColor")) colors["sole"] = a["soleColor"];
    for (const auto& [part, c] : colors.items()) {
        bool good = c.is_array() && c.size() == 3;
        for (size_t k = 0; good && k < 3; ++k) good = c[k].is_number() && c[k].get<float>() >= 0.0f && c[k].get<float>() <= 1.0f;
        if (!good || !tintFootwear(d, part, clo3d::Vec3(c[0].get<float>(), c[1].get<float>(), c[2].get<float>())))
            return "colors is {upper|toe|laces|sole: [r, g, b]}, each 0 to 1";
    }
    return {};
}

}   // namespace fb
