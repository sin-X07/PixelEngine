#pragma once
#include <algorithm>
#include <functional>

// These are completed work units, not a time estimate. The next unit's
// label stays visible while its actual CPU/GPU work is being performed.
namespace MatchLoading {
enum class Step {
    Prepare, World, Background, Sprites, Radar, Interface, Complete
};
using Progress = std::function<void(Step)>;
inline constexpr int Total = static_cast<int>(Step::Complete);
inline constexpr int Completed(Step step) { return static_cast<int>(step); }
inline const char* Label(Step step) {
    switch (step) {
    case Step::Prepare:    return "准备本地对局";
    case Step::World:      return "读取地图、构建区域与寻路网格";
    case Step::Background: return "加载地图背景与外围景观";
    case Step::Sprites:    return "加载角色、道具与地图素材";
    case Step::Radar:      return "生成雷达底图与视野资源";
    case Step::Interface:  return "准备界面与出生点预览";
    case Step::Complete:   return "地图已就绪";
    }
    return "";
}
inline void Report(const Progress& progress, Step step) {
    if (progress) progress(step);
}

// Start with the cached previous page and let the map preview reach nearly
// full size before dimming it. This avoids an abrupt black rectangle at t=0.
inline float Ease(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
inline float ZoomBackdropDarkness(float t) { return Ease(t); }
inline float ZoomPreviewDarkness(float t) { return Ease((t - .50f) / .50f); }
inline float RevealDarkness(float t) { return 1.0f - Ease(t); }
} // namespace MatchLoading
