#pragma once
#include <cstddef>

// Menu environments are not gameplay maps. Keep their independent catalog,
// labels and persisted indices stable across map-pool changes.
struct MenuSceneEntry {
    const char* asset;
    const char* name;
};
inline constexpr MenuSceneEntry kMenuScenes[] = {
    {"ancient_ruins", "古代遗迹"},
    {"dust_2", "沙漠Ⅱ"},
    {"mirage", "荒漠迷城"},
    {"training_town", "训练小镇"}
};
inline constexpr int kMenuSceneCount = static_cast<int>(sizeof(kMenuScenes) / sizeof(kMenuScenes[0]));
inline constexpr int kTrainingMenuScene = 3;
