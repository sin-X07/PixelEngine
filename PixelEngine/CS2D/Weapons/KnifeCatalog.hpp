#pragma once
#include <string>

// Only the client presentation varies. Simulation and network keep WeaponId::Knife.
// Keys are persistent. Array indices are only used within one running client.
namespace Knives {
struct Model {
    const char* key;
    const char* name;
    const char* profile;
    float length;
    float grip; // distance from handle end as a fraction of sprite length

    std::string Icon() const {
        return length == 0 ? "cs2d/sprites/knife_d.png" : std::string("cs2d/sprites/knives/") + key + "_hud.png";
    }
    std::string Held() const {
        return length == 0 ? "cs2d/sprites/knife.png" : std::string("cs2d/sprites/knives/") + key + "_held.png";
    }
    std::string Sound(bool swing) const {
        return std::string("assets/audio/knives/") + key + (swing ? "_swing.wav" : "_draw.wav");
    }
};

inline constexpr Model catalog[] = {
    {"default", "匕首", "经典直刃", 0, .15f},
    {"butterfly", "蝴蝶刀", "双柄翻转", 11.0f, 0.24f},
    {"m9", "M9 刺刀", "锯背重刃", 12.5f, 0.20f},
    {"skeleton", "骷髅匕首", "镂空轻刃", 10.0f, 0.21f},
    {"karambit", "爪子刀", "弧形钩爪", 9.0f, 0.25f},
    {"bowie", "猎人鲍伊刀", "宽背猎刃", 13.0f, 0.18f},
    {"kukri", "廓尔喀弯刀", "前倾弯刃", 12.8f, 0.19f},
    {"tanto", "战术短刀", "直角刀尖", 10.8f, 0.22f},
    {"stiletto", "意式弹簧刀", "细长尖刃", 10.0f, 0.25f},
    {"flip", "折叠刀", "单轴翻折", 9.8f, 0.24f},
    {"gut", "钩刃刀", "背部钩刃", 10.0f, 0.23f},
    {"survival", "求生刀", "锯齿刀背", 11.4f, 0.20f},
    {"dirk", "十字匕首", "双刃护手", 12.4f, 0.17f},
    {"puukko", "北欧猎刀", "桦木短柄", 9.8f, 0.23f},
    {"cleaver", "战术斩刀", "宽面斩刃", 10.6f, 0.21f},
    {"kris", "波纹匕首", "蛇形波刃", 12.0f, 0.18f},
    {"kunai", "环首苦无", "菱形尖刃", 9.4f, 0.24f},
    {"hunting", "追猎刀", "鱼叉刀背", 11.8f, 0.21f},
    {"trench", "壕沟刀", "指环护手", 10.9f, 0.23f},
    {"razor", "直剃刀", "直刃折柄", 9.6f, 0.26f},
    {"wakizashi", "胁差", "短弧刀身", 14.0f, 0.15f},
};
inline constexpr int count = sizeof(catalog) / sizeof(catalog[0]);
inline constexpr int Validated(int i) { return i >= 0 && i < count ? i : 0; }
inline constexpr const Model& Get(int i) { return catalog[Validated(i)]; }
inline int FromKey(const std::string& key) {
    for (int i = 1; i < count; ++i)
        if (key == catalog[i].key) return i;
    return 0;
}
} // namespace Knives
