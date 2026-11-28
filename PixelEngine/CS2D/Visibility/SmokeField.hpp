#pragma once

#include "../Tuning.hpp"
#include <cmath>
#include <vector>

namespace SmokeField {

struct Blast {
    float x, y;
    float remaining = Tuning::SmokeBlastSeconds;

    float OpacityLeft(float px, float py) const {
        const float progress = std::clamp(remaining / Tuning::SmokeBlastRefillSeconds, 0.0f, 1.0f);
        const float opening = progress * progress * (3.0f - 2.0f * progress);
        if (opening <= 0.0f) return 1.0f;
        const float radius = Tuning::SmokeBlastRadius * (.55f + .45f * opening);
        const float dx = px - x, dy = py - y;
        const float distance = (dx * dx + dy * dy) / (radius * radius);
        constexpr float core = .85f * .85f;
        const float rim = std::clamp((distance - core) / (1.0f - core), 0.0f, 1.0f);
        return 1.0f - opening * (1.0f - rim * rim * (3.0f - 2.0f * rim));
    }
};

struct Volume {
    float x, y;
    float inverseRadiusSq;
    float opacity;
    const std::vector<Blast>* blasts = nullptr;

    float UndisturbedDensityAt(float px, float py) const {
        const float dx = px - x, dy = py - y;
        const float distanceSq = (dx * dx + dy * dy) * inverseRadiusSq;
        if (distanceSq >= 1.0f) return 0.0f;
        constexpr float coreSq = .62f * .62f;
        const float edge = std::max(0.0f, (distanceSq - coreSq) / (1.0f - coreSq));
        return opacity * (1.0f - edge * edge * (3.0f - 2.0f * edge));
    }

    float DensityAt(float px, float py) const {
        float density = UndisturbedDensityAt(px, py);
        if (blasts && density > 0.0f)
            for (const auto& blast : *blasts) density *= blast.OpacityLeft(px, py);
        return density;
    }
};

inline Volume MakeVolume(float x, float y, float radius, float age, float expandTime, float life,
                         const std::vector<Blast>* blasts = nullptr) {
    const float effectiveRadius = Tuning::SmokeEffectiveRadius(radius, age, expandTime, life);
    const float fadeIn = std::clamp(age / .28f, 0.0f, 1.0f);
    const float fadeOut = std::clamp(life / 2.0f, 0.0f, 1.0f);
    if (effectiveRadius <= .5f) return {x, y, 1.0f, 0.0f};
    const float reach = effectiveRadius + Tuning::SmokeBlastRadius;
    const bool affected = blasts && std::any_of(blasts->begin(), blasts->end(), [&](const Blast& blast) {
        const float dx = blast.x - x, dy = blast.y - y;
        return dx * dx + dy * dy < reach * reach;
    });
    return {x, y, 1.0f / (effectiveRadius * effectiveRadius), fadeIn * fadeOut,
            affected ? blasts : nullptr};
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
        const float px = x + t * dx, py = y + t * dy;
        float density = volume.DensityAt(px, py);
        if (!volume.blasts || inverseLengthSq == 0.0f ||
            density >= volume.UndisturbedDensityAt(px, py)) return 1.0f - density;

        // A clear closest point can still have a dense bank of smoke on either side.
        const float closestX = x + projection * dx - volume.x;
        const float closestY = y + projection * dy - volume.y;
        const float chordSq = 1.0f / volume.inverseRadiusSq - closestX * closestX - closestY * closestY;
        const float half = std::sqrt(std::max(0.0f, chordSq) * inverseLengthSq);
        const float start = std::max(0.0f, projection - half);
        const float end = std::min(1.0f, projection + half);
        const int steps = std::max(1, static_cast<int>(std::ceil((end - start) /
                                                               (5.0f * std::sqrt(inverseLengthSq)))));
        for (int i = 0; i <= steps && density < 1.0f; ++i) {
            const float at = start + (end - start) * static_cast<float>(i) / steps;
            density = std::max(density, volume.DensityAt(x + at * dx, y + at * dy));
        }
        return 1.0f - density;
    }
};

} // namespace SmokeField
