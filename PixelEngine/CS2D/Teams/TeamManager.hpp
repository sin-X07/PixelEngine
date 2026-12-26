#pragma once
#include "../../Core/Types.hpp"

// ============================================================================
// TeamManager — 阵营比分与胜负判定
//
// 只负责比分与"比赛是否结束"；阵营成员与存活统计由 CS2DGame 持有。
// ============================================================================
class TeamManager {
public:
    static constexpr int kHalfRounds = 12;
    static constexpr int kMaxRounds = 24;
    static constexpr int kScoreToWin = 13;
    static constexpr int kShortHalfRounds = 4;
    static constexpr int kShortScoreToWin = kShortHalfRounds + 1;
    static constexpr int kDeciderRound = kShortHalfRounds * 2 + 1;

    void Reset() {
        scoreT_  = 0;
        scoreCT_ = 0;
        completedRounds_ = 0;
        networkFinished_ = false;
    }

    void FinishRound(Team winner) {
        ++completedRounds_;
        AddScore(winner);
    }
    void SwapSides() {
        const int previousT = scoreT_;
        scoreT_ = scoreCT_;
        scoreCT_ = previousT;
    }
    int CompletedRounds() const { return completedRounds_; }
    void SetNetworkFinished(bool finished) { networkFinished_ = finished; }

    void AddScore(Team t) {
        if (t == Team::T)       ++scoreT_;
        else if (t == Team::CT) ++scoreCT_;
    }

    int Score(Team t) const {
        if (t == Team::T)  return scoreT_;
        if (t == Team::CT) return scoreCT_;
        return 0;
    }

    int ScoreT()  const { return scoreT_; }
    int ScoreCT() const { return scoreCT_; }

    void SetScoreToWin(int n, bool shortMatch = false) {
        scoreToWin_ = (n > 0) ? n : 1;
        shortMatch_ = shortMatch;
    }
    bool IsShortMatch() const { return shortMatch_; }
    int HalfRounds() const { return shortMatch_ ? kShortHalfRounds : kHalfRounds; }
    int MaxRounds() const { return shortMatch_ ? kDeciderRound : kMaxRounds; }
    int  ScoreToWin() const { return scoreToWin_; }
    void SetScores(int t, int ct) {
        scoreT_ = (t >= 0) ? t : 0;
        scoreCT_ = (ct >= 0) ? ct : 0;
    }

    bool MatchOver() const {
        return scoreT_ >= scoreToWin_ || scoreCT_ >= scoreToWin_ ||
               completedRounds_ >= MaxRounds() || networkFinished_;
    }

    Team MatchWinner() const {
        if (!MatchOver() || scoreT_ == scoreCT_) return Team::None;
        return scoreT_ > scoreCT_ ? Team::T : Team::CT;
    }

    // 对方阵营（Team::None 时返回 None）
    static Team Opponent(Team t) {
        if (t == Team::T)  return Team::CT;
        if (t == Team::CT) return Team::T;
        return Team::None;
    }

private:
    int scoreT_     = 0;
    int scoreCT_    = 0;
    int scoreToWin_ = kScoreToWin;
    int completedRounds_ = 0;
    bool networkFinished_ = false;
    bool shortMatch_ = false;
};
