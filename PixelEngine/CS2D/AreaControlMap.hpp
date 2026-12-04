#pragma once
// ============================================================================
// AreaControlMap —— 阵营独立、去全知的战术区域控制与信念图（PIX-61）
//
// 设计原则：
//   1. 严格去全知：只消费己方队伍的站位、视野扫描、目击敌人、听声与队友阵亡信息；
//   2. 极轻量（每图 29~36 个区域节点，每帧更新 < 0.05ms），100% 确定性（无随机数）；
//   3. 邻区威胁回潮：仅当 Cleared 区域超时未观察且与 Unknown/EnemyHeld 相邻时才缓慢回升威胁，
//      被己方完全包围的安全大后方保持安全不误报；
//   4. 同时服务 L1/L2 BOT 决策树（安全下包/前线预瞄/残局排点）与 L3 规则/LLM 教练。
// ============================================================================

#include <cstdint>
#include <string>
#include <vector>
#include "CS2DTypes.hpp"

class CS2DWorld;

enum class AreaStatus : std::uint8_t {
    Unknown    = 0,   // 未知（开局默认 / 久未观察回潮）
    Cleared    = 1,   // 已排点安全（队友刚看过/走过且无敌）
    Controlled = 2,   // 已占领控制（当前有队友驻守且无敌）
    Contested  = 3,   // 交火争夺中（己方在内且近期有敌情）
    EnemyHeld  = 4,   // 敌方控制（近期见敌/听声/队友阵亡且无己方）
};

struct AreaBelief {
    std::string name;
    float cx = 0.0f;
    float cy = 0.0f;
    float minX = 0.0f, minY = 0.0f, maxX = 0.0f, maxY = 0.0f;
    std::vector<ObjectDef> rects;
    std::vector<int> neighbors;

    AreaStatus status = AreaStatus::Unknown;
    float threat = 0.5f;             // [0, 1] 敌方威胁概率
    float lastClearedSec = -999.0f;  // 最近确认安全时间
    float lastEnemySec   = -999.0f;  // 最近确认敌情时间
    int   allyCount      = 0;        // 当前帧本区域内己方活人数
};

class AreaControlMap {
public:
    static constexpr float kAdjacencyMarginPx = 36.0f; // 区域矩形扩张容差（像素）
    static constexpr float kFreshEnemySec     = 4.0f;  // 刚见敌/听声/阵亡的强敌情窗口
    static constexpr float kEnemyDecaySec     = 14.0f; // 敌控超时无人复查退回 Unknown
    static constexpr float kClearHoldSec      = 8.0f;  // Cleared 保持安全最短时间
    static constexpr float kCreepRatePerSec   = 0.045f;// 邻区威胁回潮速率（约 10s 回潮至 Unknown）

    void Build(const CS2DWorld* world);
    void Reset();

    int  AreaCount() const { return static_cast<int>(areas_.size()); }
    const std::vector<AreaBelief>& Areas() const { return areas_; }
    const AreaBelief* Area(int idx) const {
        if (idx < 0 || idx >= static_cast<int>(areas_.size())) return nullptr;
        return &areas_[static_cast<size_t>(idx)];
    }

    int FindAreaIndexByName(const std::string& name) const;
    int FindAreaIndexAt(float x, float y) const;

    // 感官事件上报（必须由调用方保证仅上报己方队伍获取到的信息）
    void OnEnemySeen(int areaIdx, float now);
    void OnEnemySeenAt(float x, float y, float now);
    void OnEnemySound(int areaIdx, float now);
    void OnEnemySoundAt(float x, float y, float now);
    void OnAllyDied(int areaIdx, float now);
    void OnAllyDiedAt(float x, float y, float now);

    // 每帧推进：allyCounts / observedClear 长度需与 AreaCount() 一致
    void Update(float dt, float now,
                const std::vector<int>& allyCounts,
                const std::vector<std::uint8_t>& observedClear);

    // 高层战术意识查询
    bool IsSiteSafeToPlant(const std::string& site) const;
    std::vector<int> GetFrontierAreas() const;
    std::vector<int> GetSuspectAreas(int maxCount = 6) const;

    // 给教练层 / 0.5B LLM Digest 用的紧凑单行摘要
    std::string BuildCompactSummary() const;

private:
    std::vector<AreaBelief> areas_;
    int siteAreaIdxA_ = -1;
    int siteAreaIdxB_ = -1;
};
