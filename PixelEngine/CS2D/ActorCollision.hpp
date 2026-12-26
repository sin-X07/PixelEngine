#pragma once

#include "../Core/Vec2.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

namespace ActorCollision {

// Stable torso/helmet envelope in frame coordinates, shared by both teams.
// The raised hands and the space between the arms sit outside this hull.
inline constexpr std::array<Vec2, 12> Torso{{
    {-.088f, -.075f}, {.088f, -.075f}, {.152f, -.018f}, {.205f, .072f},
    {.207f, .215f}, {.158f, .340f}, {.064f, .402f}, {-.064f, .402f},
    {-.158f, .340f}, {-.207f, .215f}, {-.205f, .072f}, {-.152f, -.018f}
}};

struct Bounds {
    float left, top, right, bottom;

    bool Overlaps(const Bounds& other) const {
        return left < other.right && right > other.left &&
               top < other.bottom && bottom > other.top;
    }

    Bounds Swept(Vec2 motion) const {
        return {left + std::min(0.f, motion.x), top + std::min(0.f, motion.y),
                right + std::max(0.f, motion.x), bottom + std::max(0.f, motion.y)};
    }
};

struct Polygon {
    std::array<Vec2, Torso.size()> points{};
    std::size_t count = 0;
    Bounds bounds{};
};

inline Polygon Actor(float x, float y, float size, float aim) {
    Polygon hull;
    hull.count = Torso.size();
    hull.bounds = {x, y, x, y};
    const float angle = aim + 1.5707963268f;
    const float c = std::cos(angle) * size, s = std::sin(angle) * size;
    for (std::size_t i = 0; i < Torso.size(); ++i) {
        const auto local = Torso[i];
        const Vec2 p{x + local.x * c - local.y * s, y + local.x * s + local.y * c};
        hull.points[i] = p;
        hull.bounds.left = std::min(hull.bounds.left, p.x);
        hull.bounds.top = std::min(hull.bounds.top, p.y);
        hull.bounds.right = std::max(hull.bounds.right, p.x);
        hull.bounds.bottom = std::max(hull.bounds.bottom, p.y);
    }
    return hull;
}

inline Polygon Rectangle(float x, float y, float w, float h) {
    Polygon hull;
    hull.count = 4;
    hull.points = {{{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}}};
    hull.bounds = {x, y, x + w, y + h};
    return hull;
}

// Each exposed quarter circle uses two chords. Connected tile edges stay straight.
inline Polygon RoundedWall(float x, float y, float w, float h, unsigned mask) {
    if (!mask) return Rectangle(x,y,w,h);
    Polygon hull;
    hull.bounds = {x,y,x+w,y+h};
    const float radius = std::min({3.5f,w*.24f,h*.24f});
    const Vec2 corners[] = {{x,y},{x+w,y},{x+w,y+h},{x,y+h}};
    const Vec2 inward[] = {{1,1},{-1,1},{-1,-1},{1,-1}};
    for (unsigned i=0; i<4; ++i) {
        const Vec2 p=corners[i], n=inward[i];
        if (!(mask & (1u<<i))) { hull.points[hull.count++]=p; continue; }
        const Vec2 a{p.x,p.y+n.y*radius}, b{p.x+n.x*radius,p.y};
        hull.points[hull.count++] = i%2 ? b : a;
        hull.points[hull.count++] = {p.x+n.x*radius*.292893f,p.y+n.y*radius*.292893f};
        hull.points[hull.count++] = i%2 ? a : b;
    }
    return hull;
}

inline float Dot(Vec2 a, Vec2 b) { return a.x * b.x + a.y * b.y; }

inline std::array<float, 2> Project(const Polygon& hull, Vec2 axis) {
    std::array<float, 2> limits{Dot(hull.points[0], axis), Dot(hull.points[0], axis)};
    for (std::size_t i = 1; i < hull.count; ++i) {
        const float value = Dot(hull.points[i], axis);
        limits[0] = std::min(limits[0], value);
        limits[1] = std::max(limits[1], value);
    }
    return limits;
}

// Sweep against the separating axes of both convex shapes. A flush contact
// permits tangential motion, and the earliest overlap clips the movement.
inline float Sweep(const Polygon& moving, const Polygon& obstacle, Vec2 motion, Vec2* normal=nullptr) {
    if (!moving.bounds.Swept(motion).Overlaps(obstacle.bounds)) return 1.0f;
    float first = -std::numeric_limits<float>::infinity();
    float last = std::numeric_limits<float>::infinity();
    for (const auto* hull : {&moving, &obstacle}) {
        for (std::size_t i = 0; i < hull->count; ++i) {
            const auto a = hull->points[i], b = hull->points[(i + 1) % hull->count];
            const Vec2 axis{a.y - b.y, b.x - a.x};
            const float axisLen = std::hypot(axis.x, axis.y);
            if (axisLen <= 1e-6f) continue;
            const auto from = Project(moving, axis), to = Project(obstacle, axis);
            const float speed = Dot(motion, axis);
            const float tolerance = 0.0005f * axisLen;
            const float low = to[0] - from[1], high = to[1] - from[0];
            if (std::abs(speed) < 1e-6f * axisLen) {
                if (low >= -tolerance || high <= tolerance) return 1.0f;
                continue;
            }
            const float start = low / speed, end = high / speed;
            const float entry = std::min(start,end);
            if (entry > first) {
                first = entry;
                if (normal) {
                    const float scale = (speed>0 ? -1.f : 1.f) / axisLen;
                    *normal = {axis.x*scale,axis.y*scale};
                }
            }
            last = std::min(last, std::max(start, end));
            if (first >= last || last <= 0.0f || first >= 1.0f) return 1.0f;
        }
    }
    // Let a pre-existing penetration back out through its nearer side.
    if ((motion.x != 0 || motion.y != 0) && first < 0.0f && last <= -first) return 1.0f;
    return std::max(0.0f, first);
}

inline bool Overlaps(const Polygon& a, const Polygon& b) {
    return Sweep(a, b, {}) == 0.0f;
}

} // namespace ActorCollision
