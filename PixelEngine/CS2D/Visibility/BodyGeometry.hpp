#pragma once
#include "../CharacterFrames.hpp"
#include "../../Core/Vec2.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <vector>

namespace BodyGeometry {
// Coarse samples are only for visibility fraction / AI perception. The actual
// rendered silhouette and all hit tests use the native 512x512 atlas pixels.
constexpr int Resolution = 64;
constexpr int HitResolution = CharacterFrames::Width;
constexpr unsigned char AlphaCutoff = 25; // original outline's inner boundary (alpha > 24)

struct Pose {
    std::array<unsigned char, Resolution * Resolution> alpha{};
    std::vector<Vec2> samples;
    std::vector<unsigned char> bodyAlpha;
    std::vector<unsigned char> headAlpha;
    Vec2 headCenter{};
    int bodyLeft = HitResolution, bodyTop = HitResolution;
    int bodyRight = 0, bodyBottom = 0;
    int headLeft = CharacterFrames::Width, headTop = CharacterFrames::Width;
    int headRight = 0, headBottom = 0;

    bool BodyAt(int x, int y) const {
        return x >= bodyLeft && x < bodyRight && y >= bodyTop && y < bodyBottom &&
               !bodyAlpha.empty() && bodyAlpha[y * HitResolution + x] >= AlphaCutoff;
    }
    bool HeadAt(int x, int y) const {
        return x >= headLeft && x < headRight && y >= headTop && y < headBottom &&
               !headAlpha.empty() && headAlpha[y * HitResolution + x] >= AlphaCutoff && BodyAt(x,y);
    }
    bool HeadAt(Vec2 local) const {
        const float u = (local.x + .5f) * CharacterFrames::Width;
        const float v = (local.y + .5f) * CharacterFrames::Width;
        return u >= 0 && v >= 0 && u < HitResolution && v < HitResolution &&
               HeadAt(static_cast<int>(u), static_cast<int>(v));
    }
};

const Pose& Get(int sprite, int slot);

inline Vec2 Transform(Vec2 local, float x, float y, float size, float aim, int animation,
                      float timer) {
    const float angle = aim + 1.5707963268f;
    // 行走不再有纵向 bobbing：与 DrawCharacter 保持一致，否则人物描边会跟着抖。
    // （角色本体早已去掉该偏移，这里漏改会让 1px 描边按旧的 sin 曲线单独跳动。）
    const float kick = animation == 2 ? -std::max(0.0f, 1 - timer * 6) * 1.6f : 0;
    return {x + kick + size * (local.x * std::cos(angle) - local.y * std::sin(angle)),
            y + size * (local.x * std::sin(angle) + local.y * std::cos(angle))};
}

inline Vec2 ToLocal(Vec2 point, Vec2 center, float size, float aim) {
    const float angle = aim + 1.5707963268f;
    const float dx = (point.x - center.x) / size, dy = (point.y - center.y) / size;
    const float c = std::cos(angle), s = std::sin(angle);
    return {dx * c + dy * s, -dx * s + dy * c};
}

std::optional<float> HeadIntersection(const Pose& pose, Vec2 start, Vec2 end, Vec2 center,
                                      float size, float aim);
std::optional<float> BodyIntersection(const Pose& pose, Vec2 start, Vec2 end, Vec2 center,
                                      float size, float aim);

struct FastSampler {
    const Pose* pose = nullptr;
    Vec2 center{};
    float invSize = 1.0f;
    float cosA = 1.0f;
    float sinA = 0.0f;

    static FastSampler Make(int sprite, int slot, float x, float y, float size, float aim,
                            int animation, float timer) {
        FastSampler fs;
        fs.pose = &Get(sprite, slot);
        fs.center = Transform({0, 0}, x, y, size, aim, animation, timer);
        fs.invSize = (size > 1e-6f) ? (1.0f / size) : 0.0f;
        const float angle = aim + 1.5707963268f;
        fs.cosA = std::cos(angle);
        fs.sinA = std::sin(angle);
        return fs;
    }

    bool Contains(float px, float py) const {
        if (!pose || invSize <= 0.f) return false;
        const float dx = (px - center.x) * invSize;
        const float dy = (py - center.y) * invSize;
        const float lx = dx * cosA + dy * sinA;
        const float ly = -dx * sinA + dy * cosA;
        const float u = (lx + .5f) * HitResolution;
        const float v = (ly + .5f) * HitResolution;
        return u >= 0 && v >= 0 && u < HitResolution && v < HitResolution &&
               pose->BodyAt(static_cast<int>(u), static_cast<int>(v));
    }
};

inline bool Contains(int sprite, int slot, float x, float y, float size, float aim, int animation,
                     float timer, float px, float py) {
    return FastSampler::Make(sprite, slot, x, y, size, aim, animation, timer).Contains(px, py);
}
} // namespace BodyGeometry
