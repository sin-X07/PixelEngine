#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

// Pure presentation sampling: use snapshot age / event ID, never dt-dependent
// random state. This keeps the lens, replay and main view on the same frame.
namespace BattlefieldVfx {

inline float Unit(float t) { return std::clamp(t, 0.f, 1.f); }
inline float EaseOut(float t) { const float n = 1.f - Unit(t); return 1.f - n*n*n; }
inline float Fade(float t) { const float n = 1.f - Unit(t); return n*n; }
inline float Noise(std::uint64_t id, unsigned lane) {
    std::uint32_t n = static_cast<std::uint32_t>(id ^ (id >> 32));
    n ^= 0x9e3779b9u * (lane + 1u); n ^= n >> 16; n *= 0x7feb352du;
    n ^= n >> 15; n *= 0x846ca68bu; n ^= n >> 16;
    return static_cast<float>(n & 0xffffu) / 65535.f;
}

inline constexpr int kImpactShardCount = 6;
inline constexpr int kBlastEmberCount = 12;
inline constexpr int kMaxImpactBursts = 48;
inline constexpr int kMaxDecorativeBlasts = 12;

struct Shard { float angle, reach, streak, opacity; };
inline Shard ImpactShard(std::uint64_t id, int i, float progress, float backAngle, bool wall) {
    const float t = Unit(progress);
    const float u = Noise(id, static_cast<unsigned>(i)*3u);
    const float v = Noise(id, static_cast<unsigned>(i)*3u+1u);
    const float spread = wall ? 2.5f : 6.2831853f;
    const float a = backAngle + (static_cast<float>(i) / (kImpactShardCount - 1) - .5f)*spread + (u-.5f)*.48f;
    const float reach = (3.f + 6.5f*v)*EaseOut(t);
    return {a, reach, std::min(reach, 2.2f+3.5f*u)*(.75f+.25f*(1.f-t)), Fade(t)*(.72f+.28f*v)};
}

struct BlastPulse { float radius, width, opacity, haloRadius, haloOpacity; };
inline BlastPulse Shockwave(float age, float total, float scale) {
    const float t = Unit(age / std::max(total*.62f,.001f));
    const float g = Unit(age / std::max(total*.30f,.001f));
    return {scale*(6.f + 49.f*EaseOut(t)), scale*(2.1f + 2.4f*t),
            Fade(t)*std::min(1.f, 0.42f+t*8.f),
            scale*(9.f + 19.f*EaseOut(g)), Fade(g)*.52f};
}

inline Shard BlastEmber(std::uint64_t id, int i, float age, float total, float scale) {
    const float t = Unit(age / std::max(total,.001f));
    const float u = Noise(id, static_cast<unsigned>(i)*2u);
    const float v = Noise(id, static_cast<unsigned>(i)*2u+1u);
    const float angle = (i + u*.84f)*6.2831853f/kBlastEmberCount;
    const float reach = scale*(12.f+v*49.f)*EaseOut(t);
    const float streak = std::min(reach,scale*(2.f + u*6.f))*(1.f-.65f*t);
    return {angle, reach, streak, Fade(t)*(.48f+.52f*v)};
}

struct Trail { float length, opacity; };
inline Trail FlightRibbon(float speed) {
    // Decorative smear follows the already shown sprite only. Not a prediction.
    const float motion = Unit((speed-15.f)/105.f);
    return {motion*11.f, motion*.55f};
}

} // namespace BattlefieldVfx
