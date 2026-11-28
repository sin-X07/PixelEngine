#pragma once

#include "../Tuning.hpp"
#include <cmath>

namespace SmokeField {

struct Volume {
    float x, y;
    float inverseRadiusSq;
    float opacity;

    float DensityAt(float px, float py) const {
        const float dx = px - x, dy = py - y;
        const float distanceSq = (dx * dx + dy * dy) * inverseRadiusSq;
        if (distanceSq >= 1.0f) return 0.0f;
        constexpr float coreSq = .62f * .62f;
        const float edge = std::max(0.0f, (distanceSq - coreSq) / (1.0f - coreSq));
        return opacity * (1.0f - edge * edge * (3.0f - 2.0f * edge));
    }
};

inline Volume MakeVolume(float x, float y, float radius, float age, float expandTime, float life) {
    const float effectiveRadius = Tuning::SmokeEffectiveRadius(radius, age, expandTime, life);
    const float fadeIn = std::clamp(age / .28f, 0.0f, 1.0f);
    const float fadeOut = std::clamp(life / 2.0f, 0.0f, 1.0f);
    if (effectiveRadius <= .5f) return {x, y, 1.0f, 0.0f};
    return {x, y, 1.0f / (effectiveRadius * effectiveRadius), fadeIn * fadeOut};
}

struct Ray {
    float x, y, dx, dy, inverseLengthSq;

    Ray(float x1, float y1, float x2, float y2) : x(x1), y(y1), dx(x2 - x1), dy(y2 - y1) {
        const float lengthSq = dx * dx + dy * dy;
        inverseLengthSq = lengthSq > 0.0f ? 1.0f / lengthSq : 0.0f;
    }

    float Transmission(const Volume& volume) const {
        const float projection = ((volume.x - x) * dx + (volume.y - y) * dy) * inverseLengthSq;
        const float t = std::clamp(projection, 0.0f, 1.0f);
        return 1.0f - volume.DensityAt(x + t * dx, y + t * dy);
    }
};

} // namespace SmokeField
