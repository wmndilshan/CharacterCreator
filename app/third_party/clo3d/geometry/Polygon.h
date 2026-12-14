#pragma once
#include "Math.h"
#include <vector>

namespace clo3d {

struct Polygon2D {
    std::vector<Vec2> points;

    bool isValid() const {
        return points.size() >= 3;
    }

    float area() const {
        if (!isValid()) return 0.0f;
        float a = 0.0f;
        size_t n = points.size();
        for (size_t i = 0; i < n; ++i) {
            size_t j = (i + 1) % n;
            a += points[i].x * points[j].y;
            a -= points[j].x * points[i].y;
        }
        return 0.5f * a;
    }
};

} // namespace clo3d
