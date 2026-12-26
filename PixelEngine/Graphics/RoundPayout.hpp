#pragma once
#include "../Core/MatchReport.hpp"
#include <algorithm>
#include <cmath>

namespace Presentation {

// Only the HUD counts up. The spendable balance already includes the reward.
struct RoundPayout {
    struct Frame {
        bool active = false;
        int remaining = 0;
        float spread = 0, transfer = 0, opacity = 0, glow = 0;
    };

    ActorId owner = kInvalidActorId;
    int round = 0, before = 0, reward = 0;
    double started = -1;

    Frame Update(ActorId id, int number, int balance, const MatchReport& report, double now) {
        const bool sameRound = owner == id && round == number;
        owner = id;
        round = number;
        if (report.timeline.empty() || report.timeline.back().number != number) {
            before = balance;
            started = -1;
            return {};
        }
        const auto& cash = report.last;
        if (!sameRound || started < 0) {
            started = now;
            // A final kill or defuse can arrive in the settlement frame. Earlier
            // kills and plant bonuses were already visible in the old balance.
            const int delta = sameRound ? balance - before : cash.result;
            reward = std::clamp(delta, cash.result, cash.Total());
        }
        // The match results screen can open after just 1.2 seconds.
        const float t = float(now - started) * (cash.reset == Earnings::Finished ? 2.f : 1.f);
        auto ease = [t](float from, float to) {
            const float u = std::clamp((t - from) / (to - from), 0.f, 1.f);
            return u * u * (3.f - 2.f * u);
        };
        Frame frame;
        frame.active = true;
        if (reward > 0) {
            frame.transfer = ease(.96f, 1.60f);
            frame.remaining = std::min(balance, reward - int(std::lround(reward * frame.transfer)));
            frame.spread = ease(0, .20f) * (1 - ease(1.60f, 1.86f));
            frame.opacity = ease(.04f, .23f) * (1 - ease(1.49f, 1.60f));
            frame.glow = ease(1.43f, 1.65f) * (1 - ease(1.65f, 2.15f));
        }
        return frame;
    }
};

} // namespace Presentation
