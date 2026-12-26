#include "EntityInterpolator.hpp"

#include <algorithm>
#include <cmath>

namespace PixelNet {

namespace {

constexpr float kTwoPiF = 6.28318530717958647692f;

float LerpAngleShortest(float a, float b, float t) {
    const float diff = std::remainder(b - a, kTwoPiF);
    return a + diff * t;
}

const Protocol::ActorNetState* FindActorState(const Protocol::WorldSnapshot& snap, ActorId id) {
    for (const auto& a : snap.actors) {
        if (a.id == id) return &a;
    }
    return nullptr;
}

} // namespace

void EntityInterpolator::Clear() {
    frames_.clear();
    clockSynced_ = false;
    clockOffsetSec_ = 0.0;
}

void EntityInterpolator::SetInterpDelay(float seconds) {
    interpDelaySec_ = std::clamp(seconds, 0.020f, 0.250f);
}

void EntityInterpolator::PushSnapshot(const Protocol::WorldSnapshot& snap, double localNowSec) {
    if (!frames_.empty() && snap.serverTick <= frames_.back().snapshot.serverTick) {
        return; // 丢弃乱序或重复旧快照
    }

    const double serverSec = static_cast<double>(snap.serverTick) /
                             static_cast<double>(Protocol::kTickRate);
    const double measuredOffset = localNowSec - serverSec;
    if (!clockSynced_) {
        clockOffsetSec_ = measuredOffset;
        clockSynced_ = true;
    } else {
        const double drift = measuredOffset - clockOffsetSec_;
        if (std::abs(drift) > 0.120) {
            clockOffsetSec_ = measuredOffset;
        } else {
            clockOffsetSec_ += drift * 0.05;
        }
    }

    BufferedFrame bf;
    bf.renderTimestamp = serverSec + clockOffsetSec_;
    bf.snapshot = snap;
    frames_.push_back(std::move(bf));
    while (frames_.size() > kMaxSnapshots) {
        frames_.pop_front();
    }
}

bool EntityInterpolator::Sample(double localNowSec, ActorId localActorId, InterpolatedWorld& out) const {
    if (frames_.empty()) {
        out = {};
        return false;
    }

    const double targetTime = localNowSec - static_cast<double>(interpDelaySec_);
    out.valid = true;
    out.latest = frames_.back().snapshot;

    if (frames_.size() == 1 || targetTime >= frames_.back().renderTimestamp) {
        const auto& latest = frames_.back();
        out.actors = latest.snapshot.actors;
        out.grenades = latest.snapshot.grenades;

        // 当网络轻微抖动导致渲染时钟短暂跑在最新帧后面（<= 40ms），做微小速度线性外推减少顿挫
        const double aheadSec = std::clamp(targetTime - latest.renderTimestamp, 0.0, 0.040);
        if (aheadSec > 0.0) {
            for (auto& a : out.actors) {
                if (a.id != localActorId && a.visible && a.active && a.alive) {
                    a.x += a.vx * static_cast<float>(aheadSec);
                    a.y += a.vy * static_cast<float>(aheadSec);
                }
            }
            for (auto& g : out.grenades) {
                g.x += g.vx * static_cast<float>(aheadSec);
                g.y += g.vy * static_cast<float>(aheadSec);
            }
        }
        return true;
    }

    auto applyLatestLocal = [&]() {
        if (localActorId == kInvalidActorId) return;
        const auto* latestLocal = FindActorState(out.latest, localActorId);
        if (!latestLocal) return;
        for (auto& dst : out.actors) {
            if (dst.id == localActorId) {
                dst = *latestLocal;
                return;
            }
        }
        out.actors.push_back(*latestLocal);
    };

    if (targetTime <= frames_.front().renderTimestamp) {
        out.actors = frames_.front().snapshot.actors;
        out.grenades = frames_.front().snapshot.grenades;
        applyLatestLocal();
        return true;
    }

    // 寻找包围 targetTime 的左右两帧 [fA, fB]
    std::size_t idxB = 1;
    while (idxB + 1 < frames_.size() && frames_[idxB].renderTimestamp < targetTime) {
        ++idxB;
    }
    const BufferedFrame& fA = frames_[idxB - 1];
    const BufferedFrame& fB = frames_[idxB];
    const double span = std::max(1e-5, fB.renderTimestamp - fA.renderTimestamp);
    const float alpha = static_cast<float>(std::clamp((targetTime - fA.renderTimestamp) / span, 0.0, 1.0));

    // 默认使用 fB 的状态作为基底，远端存活且当前可见的实体应用双帧插值位姿，本地玩家同步最新权威帧状态
    out.actors = fB.snapshot.actors;
    for (auto& dst : out.actors) {
        if (dst.id == localActorId) continue;
        if (!dst.visible || !dst.active || !dst.alive) continue;
        const auto* srcA = FindActorState(fA.snapshot, dst.id);
        if (!srcA || !srcA->visible || !srcA->active || !srcA->alive) continue;
        // 若距离突变过大（如跨回合重生传回出生点），直接落位而不穿墙拉线
        const float dx = dst.x - srcA->x;
        const float dy = dst.y - srcA->y;
        if (dx * dx + dy * dy > 260.0f * 260.0f) continue;

        dst.x = srcA->x + dx * alpha;
        dst.y = srcA->y + dy * alpha;
        dst.aimAngle = LerpAngleShortest(srcA->aimAngle, dst.aimAngle, alpha);
    }
    applyLatestLocal();

    // 投掷物按同类型最近邻做平滑插值（常见数量走栈缓冲避免每帧堆分配）
    out.grenades = fB.snapshot.grenades;
    const std::size_t nA = fA.snapshot.grenades.size();
    bool usedStack[64]{};
    std::vector<uint8_t> usedHeap;
    if (nA > 64) usedHeap.assign(nA, 0);
    auto isUsed = [&](std::size_t idx) -> bool {
        return nA <= 64 ? usedStack[idx] : (usedHeap[idx] != 0);
    };
    auto markUsed = [&](std::size_t idx) {
        if (nA <= 64) usedStack[idx] = true;
        else usedHeap[idx] = 1;
    };
    for (auto& dstG : out.grenades) {
        std::size_t bestIdx = nA;
        float bestD2 = 240.0f * 240.0f;
        for (std::size_t i = 0; i < nA; ++i) {
            if (isUsed(i)) continue;
            const auto& gA = fA.snapshot.grenades[i];
            if (gA.type != dstG.type) continue;
            const float dx = dstG.x - gA.x;
            const float dy = dstG.y - gA.y;
            const float d2 = dx * dx + dy * dy;
            if (d2 < bestD2) {
                bestD2 = d2;
                bestIdx = i;
            }
        }
        if (bestIdx < nA) {
            markUsed(bestIdx);
            const auto& gA = fA.snapshot.grenades[bestIdx];
            dstG.x = gA.x + (dstG.x - gA.x) * alpha;
            dstG.y = gA.y + (dstG.y - gA.y) * alpha;
            const float spinDiff = std::remainder(dstG.spin - gA.spin, 360.0f);
            dstG.spin = gA.spin + spinDiff * alpha;
        }
    }

    return true;
}

} // namespace PixelNet
