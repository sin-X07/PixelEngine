#include "RoundManager.hpp"

void RoundManager::Reset(const RoundConfig& cfg) {
    cfg_ = cfg;
    roundNumber_ = 1;
    lastWinner_  = Team::None;
    timeUp_      = false;
    EnterPhase(RoundPhase::Freeze);
}

void RoundManager::EnterPhase(RoundPhase p) {
    phase_ = p;
    if (p == RoundPhase::Freeze || p == RoundPhase::Halftime) {
        elapsed_ = 0.0f;
        decided_ = false;
        decidedAt_ = resultTimer_ = 0.0f;
        timeUp_ = false;
    }
    switch (p) {
        case RoundPhase::Freeze:   phaseTimer_ = cfg_.freezeTime;       break;
        case RoundPhase::Buy:      phaseTimer_ = cfg_.buyTime;          break;
        case RoundPhase::Live:     phaseTimer_ = cfg_.roundTime;        timeUp_ = false; break;
        case RoundPhase::Halftime: phaseTimer_ = cfg_.halftimeDuration; break;
        case RoundPhase::Warmup:
        default:                   phaseTimer_ = 0.0f;                  break;
    }
}

void RoundManager::Update(float dt) {
    // 结算阶段结束后进入下一回合
    if (phase_ == RoundPhase::Live && decided_) {
        elapsed_ += dt;
        resultTimer_ -= dt;
        if (resultTimer_ <= 0.0f) {
            ++roundNumber_;
            lastWinner_ = Team::None;
            EnterPhase(RoundPhase::Freeze);
        }
        return;
    }

    elapsed_ += dt;          // 计入本回合用时（购买窗口按此判定）
    phaseTimer_ -= dt;
    if (phaseTimer_ > 0.0f) return;

    switch (phase_) {
        case RoundPhase::Halftime:
            EnterPhase(RoundPhase::Freeze);
            break;
        case RoundPhase::Freeze:
            EnterPhase(RoundPhase::Buy);
            break;
        case RoundPhase::Buy:
            EnterPhase(RoundPhase::Live);
            break;
        case RoundPhase::Live:
            // 时间到：只标记，具体胜负（守方胜/平局）由模式规则决定
            phaseTimer_ = 0.0f;
            timeUp_ = true;
            break;
        default:
            break;
    }
}

void RoundManager::EndRound(Team winner) {
    if (decided_) return;
    lastWinner_ = winner;
    timeUp_ = false;
    decided_ = true;
    decidedAt_ = elapsed_;
    resultTimer_ = cfg_.endTime;
}
