#pragma once
#include "../CharacterFrames.hpp"
#include "../../Core/Vec2.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <vector>

namespace BodyGeometry {
constexpr int Resolution = 64;

struct Pose {
    std::array<unsigned char, Resolution * Resolution> alpha{};
    std::vector<Vec2> samples;
    std::vector<unsigned char> headAlpha;
    Vec2 headCenter{};
    int headLeft = CharacterFrames::Width, headTop = CharacterFrames::Width;
    int headRight = 0, headBottom = 0;

    bool HeadAt(int x, int y) const {
        return x >= headLeft && x < headRight && y >= headTop && y < headBottom &&
               headAlpha[y * CharacterFrames::Width + x] >= 32;
    }
    bool HeadAt(Vec2 local) const {
        const float u = (local.x + .5f) * CharacterFrames::Width;
        const float v = (local.y + .5f) * CharacterFrames::Width;
        return u >= 0 && v >= 0 && HeadAt(static_cast<int>(u), static_cast<int>(v));
    }
};

const Pose& Get(int sprite, int slot, bool hurt = false);

inline Vec2 Transform(Vec2 local, float x, float y, float size, float aim, int animation,
                      float timer, bool hurt = false) {
    const float angle = aim + 1.5707963268f;
    // 行走不再有纵向 bobbing：与 DrawCharacter 保持一致，否则人物描边会跟着抖。
    // （角色本体早已去掉该偏移，这里漏改会让 1px 描边按旧的 sin 曲线单独跳动。）
    const float kick = animation == 2 && !hurt ? -std::max(0.0f, 1 - timer * 6) * 1.6f : 0;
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

inline bool Contains(int sprite, int slot, float x, float y, float size, float aim, int animation,
                     float timer, float px, float py, bool hurt = false) {
    const auto center = Transform({0, 0}, x, y, size, aim, animation, timer, hurt);
    const auto point = ToLocal({px, py}, center, size, aim);
    const float u = (point.x + .5f) * Resolution, v = (point.y + .5f) * Resolution;
    return u >= 0 && v >= 0 && u < Resolution && v < Resolution &&
           Get(sprite, slot, hurt).alpha[static_cast<int>(v) * Resolution + static_cast<int>(u)] >= 32;
}
} // namespace BodyGeometry
