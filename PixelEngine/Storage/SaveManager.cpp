#include "SaveManager.hpp"
#include "../Core/IniFile.hpp"
#include "../Core/PathUtils.hpp"
#include "../Core/BuildInfo.hpp"
#include <iostream>
#include <algorithm>

namespace {
// 存档按渠道隔离：dev/beta 用 cs2d_save_dev.ini（beta 为 _beta），避免开发档覆盖玩家档
constexpr int kRadarSizeVersion = 2;
constexpr int kBindingVersion = 3;
const std::string kSaveFile =
    std::string("cs2d_save") + std::string(BuildInfo::SaveSuffix()) + ".ini";
}

void SaveManager::Load() {
    const std::string path = PathUtils::ResolveWritablePath(kSaveFile);
    IniFile ini = IniFile::Load(path);
    if (!ini.IsLoaded()) {
        std::cout << "[Save] 未找到存档，使用默认设置" << std::endl;
        loaded_ = true;
        return;
    }

    settings_.botDifficulty = std::clamp(ini.GetInt("settings", "bot_difficulty", 2), 0, 3);
    settings_.singlePlayerLlm = ini.GetBool("settings", "single_player_llm", false);
    settings_.spatialEffects = ini.GetBool("settings", "spatial_effects", true);
    settings_.effectsQuality = std::clamp(ini.GetInt("settings", "effects_quality", 2), 0, 2);
    settings_.reducedShake = ini.GetBool("settings", "reduced_shake", false);
    settings_.dimFlash = ini.GetBool("settings", "dim_flash", false);
    settings_.combatHintsVisible = ini.GetBool("settings", "combat_hints", true);
    const KeyBindings defaults;
    const int bindingVersion = ini.GetInt("bindings", "version", 0);
    auto readBinding = [&ini](const std::string& id, InputBinding fallback) {
        InputBinding input;
        input.device = static_cast<InputBinding::Device>(
            ini.GetInt("bindings", id + "_device", static_cast<int>(fallback.device)));
        input.code = ini.GetInt("bindings", id + "_code", fallback.code);
        return input.Valid() ? input : fallback;
    };
    for (int i = 0; i < GameActionCount; ++i) {
        InputBinding input = defaults.keys[i];
        if (bindingVersion == 2 && i == static_cast<int>(GameAction::GrenadeFire)) {
            input = readBinding("grenade_molotov", {});
            if (input.device == InputBinding::Device::None)
                input = readBinding("grenade_incendiary", {});
        } else if (bindingVersion >= 2) {
            input = readBinding(ActionIds[i], input);
        } else if (i < 19) {
            input = InputBinding(static_cast<SDL_Scancode>(ini.GetInt("bindings", std::to_string(i), defaults.keys[i].code)));
        } else if (i == static_cast<int>(GameAction::Fire) || i == static_cast<int>(GameAction::Scope)) {
            const bool leftHanded = ini.GetBool("bindings", "left_handed", false);
            const bool fire = i == static_cast<int>(GameAction::Fire);
            input = InputBinding::Mouse(fire != leftHanded ? SDL_BUTTON_LEFT : SDL_BUTTON_RIGHT);
        }
        if (!input.Valid()) input = defaults.keys[i];
        bool duplicate = false;
        for (int j = 0; j < i; ++j) duplicate = duplicate || (input.device != InputBinding::Device::None && settings_.bindings.keys[j] == input);
        settings_.bindings.keys[i] = duplicate ? InputBinding{} : input;
    }

    // ---- 通用设置（全部做有限性与安全范围钳制，抵御损坏存档）----
    settings_.mouseSensitivity = std::clamp(ini.GetFloat("settings", "sensitivity", 1.0f), 0.1f, 5.0f);
    settings_.resIdx           = std::clamp(ini.GetInt  ("settings", "res_idx", 0), 0, 32);
    if (ini.GetInt("settings", "resolution_list_version", 1) < 2) {
        if (settings_.resIdx == 11) settings_.resIdx = 12; // retired 800x600 -> 1024x768
        if (settings_.resIdx > 11) --settings_.resIdx;
    }
    settings_.fullscreen       = ini.GetBool ("settings", "fullscreen", false);
    settings_.targetFPS        = std::clamp(ini.GetInt("settings", "target_fps", 60), 0, 1000);
    settings_.vsync            = ini.GetBool("settings", "vsync", false);
    settings_.renderScalePct   = std::clamp(ini.GetInt  ("settings", "render_scale", 100), 25, 100);
    settings_.fogOpacityPct    = std::clamp(ini.GetInt  ("settings", "fog_opacity", 100), 0, 100);
    settings_.sniperDelayedScopeClose =
        ini.GetBool("settings", "sniper_delayed_scope_close", false);
    settings_.scopeSensitivity    = std::clamp(ini.GetFloat("settings", "scope_sensitivity", 1.0f), 0.1f, 5.0f);
    settings_.scopeCrossThickness = std::clamp(ini.GetFloat("settings", "scope_cross_thickness", 2.0f), 1.0f, 8.0f);
    settings_.scopeCrossDynamic   = ini.GetBool ("settings", "scope_cross_dynamic", false);

    // ---- 准星 ----
    settings_.crossR         = std::clamp(ini.GetInt  ("crosshair", "r", 255), 0, 255);
    settings_.crossG         = std::clamp(ini.GetInt  ("crosshair", "g", 255), 0, 255);
    settings_.crossB         = std::clamp(ini.GetInt  ("crosshair", "b", 255), 0, 255);
    settings_.crossA         = std::clamp(ini.GetInt  ("crosshair", "a", 200), 0, 255);
    settings_.crossThickness = std::clamp(ini.GetFloat("crosshair", "thickness", 1.5f), 0.5f, 10.0f);
    settings_.crossLength    = std::clamp(ini.GetFloat("crosshair", "length", 12.0f), 1.0f, 40.0f);
    settings_.crossGap       = std::clamp(ini.GetFloat("crosshair", "gap", 3.0f), 0.0f, 30.0f);
    settings_.crossCenterDot = ini.GetBool ("crosshair", "center_dot", true);
    settings_.aimLine = ini.GetBool("crosshair", "aim_line", true);
    settings_.crossDynamic   = ini.GetBool ("crosshair", "dynamic", true);

    auto loadColor = [&](const std::string& prefix, SDL_Color fallback) {
        return SDL_Color{
            static_cast<Uint8>(std::clamp(ini.GetInt("aim_line", prefix + "_r", fallback.r), 0, 255)),
            static_cast<Uint8>(std::clamp(ini.GetInt("aim_line", prefix + "_g", fallback.g), 0, 255)),
            static_cast<Uint8>(std::clamp(ini.GetInt("aim_line", prefix + "_b", fallback.b), 0, 255)),
            static_cast<Uint8>(std::clamp(ini.GetInt("aim_line", prefix + "_a", fallback.a), 0, 255))};
    };
    settings_.aimLineStyle = AimLineStyle{};
    auto& line = settings_.aimLineStyle;
    line.solid = loadColor("solid", line.solid);
    line.hidden = loadColor("hidden", line.hidden);
    line.solidThickness = ini.GetFloat("aim_line", "solid_thickness", line.solidThickness);
    line.hiddenThickness = ini.GetFloat("aim_line", "hidden_thickness", line.hiddenThickness);
    line.dashLength = ini.GetFloat("aim_line", "dash_length", line.dashLength);
    line.gapLength = ini.GetFloat("aim_line", "gap_length", line.gapLength);
    line.Normalize();

    // ---- 雷达 ----
    settings_.radarPlayerCentered   = ini.GetBool ("radar", "player_centered", true);
    settings_.radarRotateWithPlayer = ini.GetBool ("radar", "rotate_with_player", false);
    settings_.radarBlendBg          = ini.GetBool ("radar", "blend_bg", false);
    settings_.radarBgAlpha          = std::clamp(ini.GetInt  ("radar", "bg_alpha", 160), 0, 255);
    settings_.radarHudSize = ini.GetInt("radar", "hud_size", Tuning::DefaultRadarHudSize);
    const int radarSizeVersion = ini.GetInt("radar", "hud_size_version", 0);
    if ((radarSizeVersion == 0 && settings_.radarHudSize == 120) ||
        (radarSizeVersion < kRadarSizeVersion && settings_.radarHudSize == 160))
        settings_.radarHudSize = Tuning::DefaultRadarHudSize;
    settings_.radarMapZoom          = ini.GetFloat("radar", "map_zoom", 1.0f);
    if (!std::isfinite(settings_.radarMapZoom) || settings_.radarMapZoom < .5f || settings_.radarMapZoom > 8.0f) {
        settings_.radarMapZoom = 1.0f;
    }
    settings_.radarHudSize = std::clamp(settings_.radarHudSize, Tuning::MinRadarHudSize, Tuning::MaxRadarHudSize);

    // ---- 主菜单 3D 自定义 ----
    const int menuPoseVersion = ini.GetInt("menu", "pose_version", 0);
    for (int i = 0; i < MenuChickenLimits::ObjectCount; ++i) {
        const std::string ck = "color" + std::to_string(i);
        const std::string pk = "pose" + std::to_string(i);
        const std::string ak = "accessory" + std::to_string(i);
        settings_.menuColor[i]     = ini.GetInt("menu", ck.c_str(), 0);
        settings_.menuPose[i]      = ini.GetInt("menu", pk.c_str(), 0);
        settings_.menuAccessory[i] = ini.GetInt("menu", ak.c_str(), 0);
        if (menuPoseVersion < 1) {
            const int oldPose = settings_.menuPose[i];
            settings_.menuPose[i] = i < 2 ? (oldPose == 3 ? 1 : 0)
                                         : (oldPose == 0 || oldPose == 2 ? 0 : 1);
        }
        settings_.menuPose[i] = std::clamp(settings_.menuPose[i], 0, 3);
    }
    settings_.menuScene = std::clamp(ini.GetInt("menu", "scene", 1), 0, kMenuSceneCount-1);
    for (int i = 0; i < kMenuSceneCount; ++i)
        settings_.menuChickenCounts[i] = std::clamp(ini.GetInt("menu", "chickens" + std::to_string(i), MenuChickenLimits::DefaultCount),
                                                  0, MenuChickenLimits::MaxCount);
    settings_.menuWeapon[0] = ini.GetInt("menu", "weapon0", 0);
    settings_.menuWeapon[1] = ini.GetInt("menu", "weapon1", 0);

    // ---- 赛前武器配装（版本化；缺省或损坏自动补全）----
    auto loadTeamLoadout = [&](const char* section, bool isTerrorist) {
        WeaponDB::TeamLoadout raw = WeaponDB::DefaultTeamLoadout(isTerrorist);
        if (!ini.GetSection(section).empty()) {
            const int ver = ini.GetInt(section, "version", 0);
            (void)ver;
            raw.starting = WeaponDB::WeaponFromKey(ini.GetString(section, "starting", ""));
            raw.uniform = ini.GetInt(section, "uniform", 0);
            raw.knife = Knives::FromKey(ini.GetString(section, "knife", "default"));
            for (int i = 0; i < 4; ++i) {
                raw.pistols[i] = WeaponDB::WeaponFromKey(
                    ini.GetString(section, "pistol_" + std::to_string(i + 1), ""));
            }
            for (int i = 0; i < 5; ++i) {
                raw.midtier[i] = WeaponDB::WeaponFromKey(
                    ini.GetString(section, "midtier_" + std::to_string(i + 1), ""));
                raw.rifles[i] = WeaponDB::WeaponFromKey(
                    ini.GetString(section, "rifle_" + std::to_string(i + 1), ""));
            }
        }
        return WeaponDB::SanitizeTeamLoadout(raw, isTerrorist);
    };
    settings_.loadouts.t  = loadTeamLoadout("loadout_t", true);
    settings_.loadouts.ct = loadTeamLoadout("loadout_ct", false);

    loaded_ = true;
    std::cout << "[Save] 已读取存档" << std::endl;
}

void SaveManager::Save() {
    IniFile ini;
    ini.SetInt("settings", "bot_difficulty", settings_.botDifficulty);
    ini.SetBool("settings", "single_player_llm", settings_.singlePlayerLlm);
    ini.SetBool("settings", "spatial_effects", settings_.spatialEffects);
    ini.SetInt("settings", "effects_quality", std::clamp(settings_.effectsQuality, 0, 2));
    ini.SetBool("settings", "reduced_shake", settings_.reducedShake);
    ini.SetBool("settings", "dim_flash", settings_.dimFlash);
    ini.SetBool("settings", "combat_hints", settings_.combatHintsVisible);
    ini.SetInt("bindings", "version", kBindingVersion);
    for (int i = 0; i < GameActionCount; ++i) {
        const std::string id = ActionIds[i];
        ini.SetInt("bindings", id + "_device", static_cast<int>(settings_.bindings.keys[i].device));
        ini.SetInt("bindings", id + "_code", settings_.bindings.keys[i].code);
    }

    ini.SetFloat("settings", "sensitivity", settings_.mouseSensitivity);
    ini.SetInt  ("settings", "res_idx",     settings_.resIdx);
    ini.SetInt("settings", "resolution_list_version", 2);
    ini.SetBool ("settings", "fullscreen",  settings_.fullscreen);
    ini.SetInt  ("settings", "target_fps",  settings_.targetFPS);
    ini.SetBool ("settings", "vsync",       settings_.vsync);
    ini.SetInt  ("settings", "render_scale", settings_.renderScalePct);
    ini.SetInt  ("settings", "fog_opacity", settings_.fogOpacityPct);
    ini.SetBool ("settings", "sniper_delayed_scope_close", settings_.sniperDelayedScopeClose);
    ini.SetFloat("settings", "scope_sensitivity", settings_.scopeSensitivity);
    ini.SetFloat("settings", "scope_cross_thickness", settings_.scopeCrossThickness);
    ini.SetBool ("settings", "scope_cross_dynamic", settings_.scopeCrossDynamic);

    ini.SetInt  ("crosshair", "r",          settings_.crossR);
    ini.SetInt  ("crosshair", "g",          settings_.crossG);
    ini.SetInt  ("crosshair", "b",          settings_.crossB);
    ini.SetInt  ("crosshair", "a",          settings_.crossA);
    ini.SetFloat("crosshair", "thickness",  settings_.crossThickness);
    ini.SetFloat("crosshair", "length",     settings_.crossLength);
    ini.SetFloat("crosshair", "gap",        settings_.crossGap);
    ini.SetBool ("crosshair", "center_dot", settings_.crossCenterDot);
    ini.SetBool ("crosshair", "aim_line", settings_.aimLine);
    ini.SetBool ("crosshair", "dynamic",    settings_.crossDynamic);

    auto saveColor = [&](const std::string& prefix, SDL_Color color) {
        ini.SetInt("aim_line", prefix + "_r", color.r);
        ini.SetInt("aim_line", prefix + "_g", color.g);
        ini.SetInt("aim_line", prefix + "_b", color.b);
        ini.SetInt("aim_line", prefix + "_a", color.a);
    };
    auto& line = settings_.aimLineStyle;
    line.Normalize();
    saveColor("solid", line.solid);
    saveColor("hidden", line.hidden);
    ini.SetFloat("aim_line", "solid_thickness", line.solidThickness);
    ini.SetFloat("aim_line", "hidden_thickness", line.hiddenThickness);
    ini.SetFloat("aim_line", "dash_length", line.dashLength);
    ini.SetFloat("aim_line", "gap_length", line.gapLength);

    ini.SetBool ("radar", "player_centered",    settings_.radarPlayerCentered);
    ini.SetBool ("radar", "rotate_with_player", settings_.radarRotateWithPlayer);
    ini.SetBool ("radar", "blend_bg",           settings_.radarBlendBg);
    ini.SetInt  ("radar", "bg_alpha",           settings_.radarBgAlpha);
    ini.SetInt  ("radar", "hud_size",           settings_.radarHudSize);
    ini.SetInt  ("radar", "hud_size_version",   kRadarSizeVersion);
    ini.SetFloat("radar", "map_zoom",           settings_.radarMapZoom);

    // ---- 主菜单 3D 自定义 ----
    ini.SetInt("menu", "pose_version", 1);
    for (int i = 0; i < MenuChickenLimits::ObjectCount; ++i) {
        const std::string ck = "color" + std::to_string(i);
        const std::string pk = "pose" + std::to_string(i);
        const std::string ak = "accessory" + std::to_string(i);
        ini.SetInt("menu", ck.c_str(), settings_.menuColor[i]);
        ini.SetInt("menu", pk.c_str(), settings_.menuPose[i]);
        ini.SetInt("menu", ak.c_str(), settings_.menuAccessory[i]);
    }
    for (int i = 0; i < kMenuSceneCount; ++i)
        ini.SetInt("menu", "chickens" + std::to_string(i), std::clamp(settings_.menuChickenCounts[i], 0, MenuChickenLimits::MaxCount));
    ini.SetInt("menu", "scene", std::clamp(settings_.menuScene, 0, kMenuSceneCount-1));
    ini.SetInt("menu", "weapon0", settings_.menuWeapon[0]);
    ini.SetInt("menu", "weapon1", settings_.menuWeapon[1]);

    // ---- 赛前武器配装（校验后落盘）----
    settings_.loadouts = WeaponDB::SanitizeMatchLoadouts(settings_.loadouts);
    auto saveTeamLoadout = [&](const char* section, const WeaponDB::TeamLoadout& l) {
        ini.SetInt(section, "version", 1);
        ini.Set(section, "starting", WeaponDB::WeaponKey(l.starting));
        ini.SetInt(section, "uniform", l.uniform);
        ini.Set(section, "knife", Knives::Get(l.knife).key);
        for (int i = 0; i < 4; ++i) {
            ini.Set(section, "pistol_" + std::to_string(i + 1),
                    WeaponDB::WeaponKey(l.pistols[i]));
        }
        for (int i = 0; i < 5; ++i) {
            ini.Set(section, "midtier_" + std::to_string(i + 1),
                    WeaponDB::WeaponKey(l.midtier[i]));
            ini.Set(section, "rifle_" + std::to_string(i + 1),
                    WeaponDB::WeaponKey(l.rifles[i]));
        }
    };
    saveTeamLoadout("loadout_t", settings_.loadouts.t);
    saveTeamLoadout("loadout_ct", settings_.loadouts.ct);

    const std::string path = PathUtils::ResolveWritablePath(kSaveFile);
    if (!ini.Save(path)) {
        std::cerr << "[Save] 写入失败: " << path << std::endl;
    }
    dirty_ = false;
    dirtyTimer_ = 0.0f;
}

void SaveManager::MarkDirty(float delaySec) {
    dirty_ = true;
    dirtyTimer_ = std::max(0.0f, delaySec);
}

void SaveManager::FlushIfDue(float dt) {
    if (!dirty_) return;
    dirtyTimer_ -= std::max(0.0f, dt);
    if (dirtyTimer_ <= 0.0f) {
        Save();
    }
}

void SaveManager::FlushNow() {
    if (dirty_) {
        Save();
    }
}
