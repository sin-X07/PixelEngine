#pragma once
#include "../Core/MenuChickenLimits.hpp"
#include "../Core/MenuSceneCatalog.hpp"
#include "../CS2D/AimLineStyle.hpp"
#include "../CS2D/Tuning.hpp"
#include "../CS2D/Weapons/WeaponDef.hpp"
#include <string>
#include "../Input/KeyBindings.hpp"

// ============================================================================
// SaveManager — CS2D 单机版存档
//
// 持久化内容:
//   [settings] 灵敏度、分辨率、帧率、全屏
//   [crosshair] 准星颜色/粗细/长度/间隔/中心点
//   [radar]    雷达设置
//
// 落盘位置: exe 同级 cs2d_save.ini（ResolveWritablePath）
// ============================================================================

struct GameSettings {
    KeyBindings bindings;
    bool singlePlayerLlm = false;
    bool combatHintsVisible = true;
    int botDifficulty = 2;
    float mouseSensitivity = 1.0f;
    int   resIdx           = 0;
    bool  fullscreen       = false;
    int   targetFPS        = 60;
    bool  vsync            = false;
    int   renderScalePct   = 100;   // 内部渲染缩放（100 / 75 / 50），与窗口大小解耦

    // 视野 / 开镜（契约 v1.2）
    int   fogOpacityPct          = 100;   // 迷雾透明度 0..100%，只影响视觉，不改可见性
    bool  sniperDelayedScopeClose = false; // 开镜开枪后：开启则按住扳机可延迟关镜
    bool spatialEffects = true;
    int effectsQuality = 2;
    bool reducedShake = false, dimFlash = false;
    float scopeSensitivity        = 1.0f;  // 开镜时的鼠标灵敏度倍率（CS2 zoom_sensitivity_ratio）
    float scopeCrossThickness     = 2.0f;  // 开镜大十字线宽（逻辑像素）
    bool  scopeCrossDynamic       = false; // 开镜大十字是否随移动张开

    // 准星
    int   crossR = 255, crossG = 255, crossB = 255, crossA = 200;
    float crossThickness = 1.5f;
    float crossLength    = 12.0f;
    float crossGap       = 3.0f;
    bool  crossCenterDot = true;
    bool  aimLine        = true;
    AimLineStyle aimLineStyle;
    bool  crossDynamic   = true;   // true=随移动扩散；false=固定准星

    // 雷达
    bool  radarPlayerCentered   = true;
    bool  radarRotateWithPlayer = false;
    bool  radarBlendBg          = false;
    int   radarBgAlpha          = 160;
    int   radarHudSize          = Tuning::DefaultRadarHudSize;
    float radarMapZoom          = 1.0f;

    // 主菜单 3D 自定义（索引 0=T, 1=CT, 2 起为小鸡）
    int   menuColor[MenuChickenLimits::ObjectCount] = {};
    int   menuPose[MenuChickenLimits::ObjectCount] = {};
    int   menuWeapon[2]    = { 0, 0 };
    int   menuScene = 1;
    int   menuChickenCounts[kMenuSceneCount] = { MenuChickenLimits::DefaultCount, MenuChickenLimits::DefaultCount,
                                   MenuChickenLimits::DefaultCount, MenuChickenLimits::DefaultCount };
    int   menuAccessory[MenuChickenLimits::ObjectCount] = {};

    // 赛前武器配装（T / CT 各 15 槽位）
    WeaponDB::MatchLoadouts loadouts = WeaponDB::DefaultMatchLoadouts();
};

class SaveManager {
public:
    SaveManager() = default;

    // 读取 / 写入 cs2d_save.ini
    void Load();
    void Save();
    void MarkDirty(float delaySec = 0.35f);
    void FlushIfDue(float dt);
    void FlushNow();
    bool IsLoaded() const { return loaded_; }

    GameSettings&       MutableSettings()       { return settings_; }
    const GameSettings& GetSettings() const     { return settings_; }

private:
    GameSettings settings_;
    bool loaded_ = false;
    bool dirty_ = false;
    float dirtyTimer_ = 0.0f;
};
