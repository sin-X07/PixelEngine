#pragma once
// ============================================================================
// MapCatalog — 可选地图清单（地图选择界面用）
//
// 新增地图只需要在这里加一条，界面会自动多一张卡片。
// 战术库默认按 id 去 assets/config/coach/<id>.txt 找；
// 需要复用地图形状但换一套战术时，可在 playbook 里覆盖文件名（不含 .txt）。
// ============================================================================

#include <cstddef>
#include "../Core/MenuSceneCatalog.hpp"

struct MapEntry {
    const char* id;         // 内部标识
    const char* name;       // 显示名
    const char* tagline;    // 一句话描述
    const char* tmj;        // 地图文件（相对 exe）
    const char* preview;    // 预览图（相对 exe）
    int         bombSites;  // 包点数量（展示用）
    int         areas;      // 战术区域数量（展示用）
    const char* playbook = nullptr;  // 战术库文件名（不含 .txt）；空=用 id
};

// 取地图对应的战术库 id：playbook 非空则覆盖，否则回退到地图 id。
inline const char* MapPlaybookId(const MapEntry& e) {
    return (e.playbook && e.playbook[0] != '\0') ? e.playbook : e.id;
}

inline const MapEntry kMapCatalog[] = {
    {
        "ancient_ruins",
        "古代遗迹",
        "双包点 · 中路争夺 · 攻防均衡",
        "assets/cs2d/maps/ancient_ruins.tmj",
        "assets/cs2d/tilesets/ancient_ruins.png",
        2, 29
    },
    {
        "dust_2",
        "沙漠Ⅱ",
        "经典沙漠 · 长枪对枪 · 转点路线多",
        "assets/cs2d/maps/dust_2.tmj",
        "assets/cs2d/tilesets/dust_2.png",
        2, 36
    },
    {
        "mirage",
        "荒漠迷城",
        "中路控制 · 双包点 · 转点节奏快",
        "assets/cs2d/maps/mirage.tmj",
        "assets/cs2d/tilesets/mirage.png",
        2, 33
    },
    {
        "inferno",
        "炼狱小镇",
        "意式古镇 · 石板街巷",
        "assets/cs2d/maps/inferno.tmj",
        "assets/cs2d/tilesets/inferno_preview.png",
        2, 53
    },
    {
        "cache",
        "死城之谜",
        "工业厂区 · 混凝土仓库",
        "assets/cs2d/maps/cache.tmj",
        "assets/cs2d/tilesets/cache_preview.png",
        2, 44
    },
    {
        "cobblestone",
        "古堡激战",
        "中世纪古堡 · 石墙庭院",
        "assets/cs2d/maps/cobblestone.tmj",
        "assets/cs2d/tilesets/cobblestone_preview.png",
        2, 54
    },
    {
        "reactor",
        "裂变基地",
        "双厂房 · 冷却通廊",
        "assets/cs2d/maps/reactor.tmj",
        "assets/cs2d/tilesets/reactor_preview.png",
        2, 42
    },
    {
        "riverside",
        "河滨高架",
        "公园长道 · 河堤包夹",
        "assets/cs2d/maps/riverside.tmj",
        "assets/cs2d/tilesets/riverside_preview.png",
        2, 45
    },
    {
        "freight",
        "北环货场",
        "错位车厢 · 横穿铁轨",
        "assets/cs2d/maps/freight.tmj",
        "assets/cs2d/tilesets/freight_preview.png",
        2, 48
    },
};

inline constexpr int kMapCatalogCount =
    static_cast<int>(sizeof(kMapCatalog) / sizeof(kMapCatalog[0]));
