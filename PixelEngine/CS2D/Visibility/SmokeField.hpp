#pragma once

#include "../Tuning.hpp"
#include <algorithm>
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

struct BulletHole {
    float x1 = 0.0f, y1 = 0.0f;
    float x2 = 0.0f, y2 = 0.0f;
    float age = 0.0f;
    float radius = Tuning::SmokeBulletHoleRadius;
    float strength = .95f;
    float lifetime = Tuning::SmokeBulletHoleSeconds;

    void SetDistance(float distance, bool pellet) {
        const float u = std::clamp((distance - Tuning::SmokeHoleNear) /
                                   (Tuning::SmokeHoleFar - Tuning::SmokeHoleNear), 0.f, 1.f);
        const float proximity = (1.f - u) * (1.f - u);
        const float maximum = pellet ? Tuning::SmokeBulletHoleShotgunRadius : Tuning::SmokeBulletHoleRadius;
        radius = 1.1f + (maximum - 1.1f) * proximity;
        strength = (.12f + .83f * proximity) * (pellet ? .68f : 1.f);
        lifetime = (.17f + (Tuning::SmokeBulletHoleSeconds - .17f) * proximity) * (pellet ? .8f : 1.f);
    }

    float OpacityLeft(float px, float py, float* wake = nullptr) const {
        if (age <= 0.f || age >= lifetime || radius <= 0.f) return 1.f;
        const float bound = wake ? radius * 1.8f : radius;
        if (px < std::min(x1,x2)-bound || px > std::max(x1,x2)+bound ||
            py < std::min(y1,y2)-bound || py > std::max(y1,y2)+bound) return 1.f;
        const float dx = x2-x1, dy = y2-y1;
        const float lenSq = dx*dx + dy*dy;
        const float t = lenSq > .0001f
            ? std::clamp(((px-x1)*dx + (py-y1)*dy) / lenSq, 0.f, 1.f) : 0.f;
        const float ex = px-x1-dx*t, ey = py-y1-dy*t;
        const float d2 = ex*ex + ey*ey;
        if (d2 >= bound*bound) return 1.f;

        // Entry opens first. Smoke curls back from the edges of a tapered wake.
        const float elapsed = age - .018f*t;
        if (elapsed <= 0.f) return 1.f;
        const float attack = std::min(elapsed / .032f, 1.f);
        const float u = std::clamp((age/lifetime - .16f) / .84f, 0.f, 1.f);
        const float open = attack * (1.f - u*u*(3.f-2.f*u));
        const float r = radius * (1.f-.31f*t) * (.3f+.7f*open);
        // Visual only. A rolling rim of displaced vapor must not alter sight tests.
        if (wake) {
            const float side = (dx*ey - dy*ex) < 0.f ? -1.f : 1.f;
            const float drift = .5f + .5f * std::sin(px*.25f + py*.18f + side*age*19.f);
            const float band = std::sqrt(d2) / r - (.79f + .35f*drift + .24f*u);
            const float roll = std::max(0.f, 1.f - 2.4f*band*band);
            *wake = std::max(*wake, roll * open * strength * (.35f + .65f*drift));
        }
        if (d2 >= r*r) return 1.f;
        const float rim = d2 / (r*r);
        return 1.f - strength * open * (1.f-rim) * (1.f-rim);
    }
};

struct Volume {
    float x, y;
    float inverseRadiusSq;
    float opacity;
    const std::vector<Blast>* blasts = nullptr;
    const std::vector<BulletHole>* bulletHoles = nullptr;

    float UndisturbedDensityAt(float px, float py) const {
        const float dx = px - x, dy = py - y;
        const float distanceSq = (dx * dx + dy * dy) * inverseRadiusSq;
        if (distanceSq >= 1.0f) return 0.0f;
        constexpr float coreSq = .62f * .62f;
        const float edge = std::max(0.0f, (distanceSq - coreSq) / (1.0f - coreSq));
        return opacity * (1.0f - edge * edge * (3.0f - 2.0f * edge));
    }

    float DensityAt(float px, float py, float* wake = nullptr) const {
        float density = UndisturbedDensityAt(px, py);
        if (density <= 0.0f) return 0.0f;
        float holeScale = 1.0f;
        if (blasts)
            for (const auto& blast : *blasts) holeScale = std::min(holeScale, blast.OpacityLeft(px, py));
        if (bulletHoles)
            for (const auto& hole : *bulletHoles) holeScale = std::min(holeScale, hole.OpacityLeft(px, py, wake));
        return density * holeScale;
    }
};

inline Volume MakeVolume(float x, float y, float radius, float age, float expandTime, float life,
                         const std::vector<Blast>* blasts = nullptr,
                         const std::vector<BulletHole>* bulletHoles = nullptr) {
    const float effectiveRadius = Tuning::SmokeEffectiveRadius(radius, age, expandTime, life);
    const float fadeIn = std::clamp(age / .28f, 0.0f, 1.0f);
    const float fadeOut = std::clamp(life / 2.0f, 0.0f, 1.0f);
    if (effectiveRadius <= .5f) return {x, y, 1.0f, 0.0f};
    const float reach = effectiveRadius + Tuning::SmokeBlastRadius;
    const bool affectedBlast = blasts && std::any_of(blasts->begin(), blasts->end(), [&](const Blast& blast) {
        const float dx = blast.x - x, dy = blast.y - y;
        return dx * dx + dy * dy < reach * reach;
    });
    const bool affectedBullet = bulletHoles && std::any_of(bulletHoles->begin(), bulletHoles->end(),
        [&](const BulletHole& h) {
            if (h.age <= 0.0f || h.age >= h.lifetime) return false;
            const float mx = 0.5f * (h.x1 + h.x2), my = 0.5f * (h.y1 + h.y2);
            const float halfLen = 0.5f * std::hypot(h.x2 - h.x1, h.y2 - h.y1);
            const float bound = effectiveRadius + h.radius + halfLen;
            const float dx = mx - x, dy = my - y;
            return dx * dx + dy * dy < bound * bound;
        });
    return {x, y, 1.0f / (effectiveRadius * effectiveRadius), fadeIn * fadeOut,
            affectedBlast ? blasts : nullptr, affectedBullet ? bulletHoles : nullptr};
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
        const bool hasHoles = (volume.blasts != nullptr) || (volume.bulletHoles != nullptr);
        if (!hasHoles || inverseLengthSq == 0.0f ||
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
