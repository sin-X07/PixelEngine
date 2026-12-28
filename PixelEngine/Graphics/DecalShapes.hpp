#pragma once
#include "../CS2D/Weapons/Skin.hpp"
#include <cmath>

namespace Skin {
inline constexpr const char *decalNames[] = {"星形", "菱形", "圆环", "闪电", "新月", "星芒", "爱心", "王冠",
                                             "六角", "十字", "双箭", "飞翼", "靶心", "日轮", "花朵", "爪印",
                                             "雪花", "山峰", "箭头", "盾牌", "水滴", "行星", "爪痕", "日蚀"};
static_assert(sizeof(decalNames) / sizeof(*decalNames) == Region - Star);

// The selector, placement preview and both sprite views share these silhouettes.
inline bool decalMask(int shape, float x, float y) {
    const float u = std::abs(x), v = std::abs(y), r = x * x + y * y;
    auto disc = [](float a, float b, float radius) { return a * a + b * b < radius * radius; };
    switch (shape) {
    case Star:
        return std::sqrt(r) <= .66f + .32f * std::cos(5 * std::atan2(x, -y));
    case Diamond:
        return u + v <= 1;
    case Ring:
        return r <= 1 && r >= .54f;
    case Bolt:
        return y < .12f && y > -.96f && x > -.57f - .55f * (y - .12f) && x < .08f - .42f * y ||
               y >= -.12f && y < .96f && x < .57f - .55f * (y + .12f) && x > -.08f - .42f * y;
    case Crescent:
        return r < .9f && !disc(x - .36f, y + .24f, .81f);
    case Spark:
        return std::sqrt(u) + std::sqrt(v) <= 1.06f;
    case Heart:
        return disc(u - .39f, y + .29f, .5f) || (y > -.06f && y + .99f * u < .89f && u < .84f);
    case Crown:
        return y > .47f && y < .64f && u < .77f ||
               y < .35f && u < .83f - .22f * y && y > std::min(-.78f + 1.45f * u, .7f - 1.36f * u);
    case Hexagon: {
        float h = std::max(u, .5f * u + .866f * v);
        return h < .86f && h > .57f;
    }
    case Cross:
        return std::min(u, v) < .26f && std::max(u, v) < .94f;
    case Chevron:
        return u < .84f && (std::abs(y + .63f - .67f * u) < .19f || std::abs(y + .02f - .67f * u) < .19f);
    case Wings:
        return u > .055f && u < 1.f && std::abs(y + .67f * u - .14f) < .15f ||
               u > .055f && u < .74f && std::abs(y + .67f * u - .51f) < .11f;
    case Target:
        return r < .075f || (r > .32f && r < .53f) || (r < 1 && r > .15f && std::min(u, v) < .064f);
    case Sun:
        return r < .27f || (r > .4f && std::sqrt(r) < .77f + .22f * std::cos(10 * std::atan2(y, x)));
    case Flower:
        return r > .045f && std::sqrt(r) < .73f + .23f * std::cos(6 * std::atan2(y, x));
    case Paw:
        return disc(u - .25f, y + .57f, .206f) || disc(u - .7f, y + .24f, .18f) || disc(x, y - .25f, .43f) ||
               disc(u - .34f, y - .43f, .292f);
    case Snowflake:
        for (int i = 0; i < 3; ++i) {
            const float a = std::abs(x), b = std::abs(y);
            if ((a < .073f && b < .99f) || (a < .3f && std::abs(b - a - .46f) < .079f))
                return true;
            float next = .5f * x - .866f * y;
            y = .866f * x + .5f * y;
            x = next;
        }
        return false;
    case Mountain:
        return y < .58f && (y > 1.4f * std::abs(x + .24f) - .68f || y > 1.54f * std::abs(x - .45f) - .28f);
    case Arrow:
        return v < .22f && x > -.93f && x < .47f || x > -.05f && x + v * 1.25f < .95f;
    case Shield:
        return y > -.85f + .28f * u && y < .98f - .72f * u && u < .78f - .27f * std::max(y, 0.f);
    case Drop:
        return disc(x, y - .26f, .62f) || (y < .1f && u < .57f * (y + 1));
    case Orbit: {
        float a = .91f * x - .41f * y, b = .41f * x + .91f * y;
        return r < .32f || (a * a + 9 * b * b < 1 && a * a + 14 * b * b > .75f);
    }
    case Claw:
        return v < .83f && std::abs(std::abs(x + .44f * y) - .4f) < .1f * (1 - v) ||
               v < 1 && std::abs(x + .44f * y) < .13f * (1 - v);
    case Eclipse:
        return r < .87f && (y < .03f || (y < .86f && std::fmod(y, .225f) > .097f));
    default:
        return false;
    }
}
} // namespace Skin
