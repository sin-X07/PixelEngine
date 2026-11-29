#pragma once

#include "../CS2D/CS2DSimulation.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

// ============================================================================
// LagHistoryBuffer — 服务端延迟补偿（Lag Compensation）Actor 历史环形缓冲
//
// PIX-47：预建 16 Tick（约 266ms @ 60Hz）存活 Actor 位置/碰撞箱历史快照。
// 阶段 1 原型期只稳定记录并支持按 tick 精确检索或线性插值采样（默认旁路不回滚）。
// ============================================================================
class LagHistoryBuffer {
public:
    static constexpr std::size_t kCapacity = 16;

    struct ActorSample {
        ActorId id = kInvalidActorId;
        Team team = Team::None;
        int spriteKey = 0;
        int poseSlot = 2;
        float x = 0.0f;
        float y = 0.0f;
        float size = 16.0f;
        float aimAngle = 0.0f;
        int animState = 0;
        float animTimer = 0.0f;
    };

    struct Frame {
        bool valid = false;
        std::uint32_t tick = 0;
        std::vector<ActorSample> actors;
    };

    void Clear() {
        for (auto& f : frames_) {
            f.valid = false;
            f.tick = 0;
            f.actors.clear();
        }
    }

    void Record(std::uint32_t tick, const CS2DSimulation& sim) {
        Frame& slot = frames_[tick % kCapacity];
        slot.valid = true;
        slot.tick = tick;
        slot.actors.clear();

        const auto& actors = sim.GetActors();
        slot.actors.reserve(actors.size());
        for (const auto& a : actors) {
            if (!a.IsActive() || !a.alive) continue;
            ActorSample s;
            s.id = a.id;
            s.team = a.team;
            s.spriteKey = a.spriteKey;
            s.poseSlot = (a.plantProgress > 0.0f && sim.ActorHasC4(a)) ? 4 : a.weaponSlot;
            s.x = a.x;
            s.y = a.y;
            s.size = a.size;
            s.aimAngle = a.EffectiveAim();
            s.animState = static_cast<int>(a.animState);
            s.animTimer = a.animTimer;
            slot.actors.push_back(s);
        }
    }

    bool FindTick(std::uint32_t tick, Frame& outFrame) const {
        const Frame& slot = frames_[tick % kCapacity];
        if (!slot.valid || slot.tick != tick) return false;
        outFrame = slot;
        return true;
    }

    bool FindActorAtTick(std::uint32_t tick, ActorId id, ActorSample& outSample) const {
        const Frame& slot = frames_[tick % kCapacity];
        if (!slot.valid || slot.tick != tick) return false;
        for (const auto& a : slot.actors) {
            if (a.id == id) {
                outSample = a;
                return true;
            }
        }
        return false;
    }

    std::size_t ValidFrameCount() const {
        std::size_t n = 0;
        for (const auto& f : frames_) {
            if (f.valid) ++n;
        }
        return n;
    }

private:
    std::array<Frame, kCapacity> frames_{};
};
