#pragma once
#include <cstdint>
#include <vector>
#include <array>
#include "ActorTypes.hpp"

enum class Verdict : uint8_t { Elimination, Timeout, Detonated, Defused, Draw };
inline const char* VerdictName(Verdict v) {
    switch (v) {
        case Verdict::Timeout: return "守方拖到超时";
        case Verdict::Detonated: return "炸弹引爆";
        case Verdict::Defused: return "拆包成功";
        case Verdict::Draw: return "平局";
        default: return "全歼对方";
    }
}
struct RoundEntry {
    int number = 0;
    Verdict reason = Verdict::Elimination;
    bool won = false, ct = false;
};
struct Earnings {
    int result = 0, kills = 0, objective = 0, capped = 0;
    int next = 0;
    enum Reset { Carry, Half, Decider, Finished } reset = Carry;
    int Total() const { return result + kills + objective; }
};
struct MatchReport {
    int assists = 0, damage = 0, headshots = 0, plants = 0, defuses = 0, clutches = 0;
    Earnings last;
    std::vector<RoundEntry> timeline;
};
struct RoundTracking {
    Earnings cash;
    std::array<int,kMaxActors> damageBy{};
    bool outnumbered = false;
};

