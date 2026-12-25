#pragma once
#include "../../Core/Types.hpp"

// ============================================================================
// RoundManager — 回合阶段状态机
//
//   Freeze  (冻结, 不可移动, 可购买)
//     ↓
//   Buy     (购买, 不可移动, 可购买)
//     ↓
//   Live    (交战, 决出胜负后继续展示 4 秒)
//     ↓ 下一回合
//   Freeze ...
//
// 胜负判定由 CS2DGame 依据模式规则完成，随后调用 EndRound(winner)。
// ============================================================================

struct RoundConfig {
    float freezeTime       = 2.0f;    // 冻结（可购买）
    float buyTime          = 6.0f;    // 购买期（仍不可移动）
    float roundTime        = 90.0f;   // 交战期
    float endTime          = 4.0f;    // 回合结算展示
    float halftimeDuration = 4.8f;    // 中场换边转场时长
};

class RoundManager {
public:
    void Reset(const RoundConfig& cfg);

    // 推进阶段及已决展示计时，胜负由外部判定。
    void Update(float dt);

    RoundPhase Phase() const        { return phase_; }
    float      PhaseRemaining() const { return phaseTimer_; }
    // 本回合已进行的时间（含冻结/购买期），购买窗口按它计时
    float      Elapsed() const      { return elapsed_; }
    int        RoundNumber() const  { return roundNumber_; }
    Team       LastWinner() const   { return lastWinner_; }

    bool IsFrozen() const {
        return phase_ == RoundPhase::Freeze || phase_ == RoundPhase::Buy ||
               phase_ == RoundPhase::Halftime;
    }
    bool IsHalftime() const { return phase_ == RoundPhase::Halftime; }
    bool IsLive() const { return phase_ == RoundPhase::Live; }
    bool IsDecided() const { return decided_; }
    float DecidedAt() const { return decidedAt_; }
    float ResultRemaining() const { return resultTimer_; }

    // 进入中场换边转场阶段（持续 cfg_.halftimeDuration 秒后自动进入 Freeze）
    void EnterHalftime() { EnterPhase(RoundPhase::Halftime); }
    void SetRoundNumber(int n) { roundNumber_ = (n > 0) ? n : 1; }

    // 立即结束当前回合（外部判定出胜负后调用）
    void EndRound(Team winner);

    // Live 阶段是否已超时（供外部判定"时间到"）
    bool IsTimeUp() const { return timeUp_; }
    void ClearTimeUp()    { timeUp_ = false; }

    void ApplyNetworkState(RoundPhase phase, int roundNumber, Team lastWinner,
                           float phaseRemaining, float elapsed) {
        phase_ = phase;
        roundNumber_ = (roundNumber > 0) ? roundNumber : 1;
        lastWinner_ = lastWinner;
        phaseTimer_ = (phaseRemaining > 0.0f) ? phaseRemaining : 0.0f;
        elapsed_ = (elapsed > 0.0f) ? elapsed : 0.0f;
        decided_ = (lastWinner != Team::None);
    }

    const RoundConfig& Config() const { return cfg_; }

private:
    void EnterPhase(RoundPhase p);

    RoundConfig cfg_;
    RoundPhase  phase_       = RoundPhase::Freeze;
    float       phaseTimer_  = 0.0f;
    int         roundNumber_ = 1;
    float       elapsed_     = 0.0f;   // 本回合累计时间
    Team        lastWinner_  = Team::None;
    bool        timeUp_      = false;
    bool        decided_     = false;
    float       decidedAt_   = 0.0f;
    float       resultTimer_ = 0.0f;
};
