#pragma once
#include "Math.h"
#include <vector>
#include <memory>
#include <algorithm>
#include <cmath>

namespace clo3d {

enum class CurveType { LINE_SEGMENT, BEZIER_CUBIC, ARC };

class Curve2D {
public:
    virtual ~Curve2D() = default;
    virtual CurveType getType() const = 0;
    virtual Vec2 evaluate(float t) const = 0; // t in [0, 1]
    virtual float length() const = 0;
    virtual std::vector<Vec2> sample(int segments = 10) const {
        std::vector<Vec2> pts;
        pts.reserve(segments + 1);
        for (int i = 0; i <= segments; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(segments);
            pts.push_back(evaluate(t));
        }
        return pts;
    }
};

class LineSegment2D : public Curve2D {
public:
    Vec2 p0;
    Vec2 p1;

    LineSegment2D(Vec2 start, Vec2 end) : p0(start), p1(end) {}

    CurveType getType() const override { return CurveType::LINE_SEGMENT; }

    Vec2 evaluate(float t) const override {
        return p0 + t * (p1 - p0);
    }

    float length() const override {
        return glm::length(p1 - p0);
    }
};

class BezierCubic2D : public Curve2D {
public:
    Vec2 p0, p1, p2, p3;

    BezierCubic2D(Vec2 start, Vec2 ctrl1, Vec2 ctrl2, Vec2 end)
        : p0(start), p1(ctrl1), p2(ctrl2), p3(end) {}

    CurveType getType() const override { return CurveType::BEZIER_CUBIC; }

    Vec2 evaluate(float t) const override {
        float u = 1.0f - t;
        float tt = t * t;
        float uu = u * u;
        float uuu = uu * u;
        float ttt = tt * t;

        Vec2 p = uuu * p0;
        p += 3.0f * uu * t * p1;
        p += 3.0f * u * tt * p2;
        p += ttt * p3;
        return p;
    }

    float length() const override {
        // Approximate length using 10 subdivisions
        float len = 0.0f;
        Vec2 prev = p0;
        for (int i = 1; i <= 10; ++i) {
            Vec2 curr = evaluate(static_cast<float>(i) / 10.0f);
            len += glm::length(curr - prev);
            prev = curr;
        }
        return len;
    }
};

// Open polyline through the given points, parameterised by arc length (t in [0, 1]). Used for pattern edges that
// follow sampled measurement profiles (e.g. a trouser inseam whose width follows the measured leg girth).
class PolylineCurve2D : public Curve2D {
public:
    explicit PolylineCurve2D(std::vector<Vec2> points) : pts_(std::move(points)) {
        cum_.assign(pts_.size(), 0.0f);
        for (size_t i = 1; i < pts_.size(); ++i) cum_[i] = cum_[i - 1] + glm::length(pts_[i] - pts_[i - 1]);
    }
    CurveType getType() const override { return CurveType::LINE_SEGMENT; }
    float length() const override { return cum_.empty() ? 0.0f : cum_.back(); }
    Vec2 evaluate(float t) const override {
        if (pts_.size() < 2) return pts_.empty() ? Vec2(0.0f) : pts_[0];
        const float target = std::clamp(t, 0.0f, 1.0f) * length();
        size_t i = 1;
        while (i + 1 < pts_.size() && cum_[i] < target) ++i;
        const float span = std::max(cum_[i] - cum_[i - 1], 1e-12f);
        return pts_[i - 1] + (pts_[i] - pts_[i - 1]) * ((target - cum_[i - 1]) / span);
    }
    const std::vector<Vec2>& points() const { return pts_; }

private:
    std::vector<Vec2> pts_;
    std::vector<float> cum_;
};

} // namespace clo3d
