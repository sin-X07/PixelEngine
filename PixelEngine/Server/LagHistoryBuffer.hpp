#pragma once

#include "../CS2D/CS2DSimulation.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

// ============================================================================
// LagHistoryBuffer — 服务端延迟补偿（Lag Compensation）Actor 历史环形缓冲
//
// PIX-47/PIX-53：记录最近 16 Tick（~266ms @ 60Hz，最大补偿上限 15 Tick ≈ 250ms）
// 所有存活 Actor 的世界坐标、碰撞半径、武器/身体姿态与朝向；
// 支持精确按整数 Tick 检索或带小数 Tick 的亚帧线性+最短角插值回滚。
// ============================================================================
class LagHistoryBuffer {
public:
    static constexpr std::size_t kCapacity = 16;
    static constexpr std::uint32_t kMaxCompensationTicks = 15;

    struct ActorSample {
        ActorId id = kInvalidActorId;
        Team team = Team::None;
        int spriteKey = 0;
        int weaponSlot = 2;
        int poseSlot = 2;
        float x = 0.0f;
        float y = 0.0f;
        float size = 16.0f;
        float aimAngle = 0.0f;
        float collisionAngle = 0.0f;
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
        hasLatest_ = false;
        latestTick_ = 0;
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
            s.spriteKey = a.AppearanceKey();
            s.weaponSlot = a.weaponSlot;
            s.poseSlot = (a.plantProgress > 0.0f && sim.ActorHasC4(a)) ? 4 : a.weaponSlot;
            s.x = a.x;
            s.y = a.y;
            s.size = a.size;
            s.aimAngle = a.EffectiveAim();
            s.collisionAngle = a.collisionAngle;
            s.animState = static_cast<int>(a.animState);
            s.animTimer = a.animTimer;
            slot.actors.push_back(s);
        }
        hasLatest_ = true;
        latestTick_ = tick;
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

    /// 采样指定小数 Tick 处的所有存活实体，支持相邻帧间位置与最短角线性插值，并自动限制在安全历史窗口内。
    bool SampleInterpolated(float targetTick, std::vector<ActorSample>& outSamples) const {
        outSamples.clear();
        if (!hasLatest_) return false;

        const std::uint32_t minAllowed =
            (latestTick_ > kMaxCompensationTicks) ? (latestTick_ - kMaxCompensationTicks) : 0u;
        const float clamped = std::clamp(targetTick,
                                         static_cast<float>(minAllowed),
                                         static_cast<float>(latestTick_));
        const std::uint32_t t0 = static_cast<std::uint32_t>(std::floor(clamped));
        const std::uint32_t t1 = std::min(latestTick_, t0 + 1u);
        const float alpha = std::clamp(clamped - static_cast<float>(t0), 0.0f, 1.0f);

        const Frame* f0 = nullptr;
        const Frame* f1 = nullptr;
        {
            const Frame& c0 = frames_[t0 % kCapacity];
            if (c0.valid && c0.tick == t0) f0 = &c0;
            const Frame& c1 = frames_[t1 % kCapacity];
            if (c1.valid && c1.tick == t1) f1 = &c1;
        }
        if (!f0 && !f1) return false;
        if (!f0) {
            outSamples = f1->actors;
            return true;
        }
        if (!f1 || f0 == f1 || alpha <= 1e-4f) {
            outSamples = f0->actors;
            return true;
        }
        if (alpha >= 0.9999f) {
            outSamples = f1->actors;
            return true;
        }

        constexpr float kTwoPi = 6.28318530717958647692f;
        auto lerpAngle = [](float a, float b, float t) {
            return a + std::remainder(b - a, kTwoPi) * t;
        };

        outSamples = f1->actors;
        for (auto& dst : outSamples) {
            for (const auto& s0 : f0->actors) {
                if (s0.id == dst.id) {
                    const float dx = dst.x - s0.x;
                    const float dy = dst.y - s0.y;
                    // 若两帧之间发生了重生/瞬移，不强行插值
                    if (dx * dx + dy * dy <= 160.0f * 160.0f) {
                        dst.x = s0.x + dx * alpha;
                        dst.y = s0.y + dy * alpha;
                        dst.aimAngle = lerpAngle(s0.aimAngle, dst.aimAngle, alpha);
                        dst.collisionAngle = lerpAngle(s0.collisionAngle, dst.collisionAngle, alpha);
                        dst.animTimer = s0.animTimer + (dst.animTimer - s0.animTimer) * alpha;
                    }
                    break;
                }
            }
        }
        return true;
    }

    std::uint32_t LatestTick() const { return latestTick_; }

    std::size_t ValidFrameCount() const {
        std::size_t n = 0;
        for (const auto& f : frames_) {
            if (f.valid) ++n;
        }
        return n;
    }

private:
    std::array<Frame, kCapacity> frames_{};
    bool hasLatest_ = false;
    std::uint32_t latestTick_ = 0;
};
