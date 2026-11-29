#pragma once

#include "Protocol.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

// ============================================================================
// EntityInterpolator — 客户端 30Hz 快照双帧时间插值缓冲（PIX-48）
//
// 维护 ~80ms（可配 66~100ms）插值延迟窗口：
//   - 对远端玩家执行位置线性插值 + 最短弧瞄准角插值（处理 ±pi 环绕）；
//   - 对飞行中投掷物按类型/邻近匹配做位置与自旋角度平滑；
//   - 始终保留最新权威快照的回合、比分、C4、烟雾/火区与掉落物状态。
// ============================================================================
namespace PixelNet {

struct InterpolatedWorld {
    bool valid = false;
    Protocol::WorldSnapshot latest{};
    std::vector<Protocol::ActorNetState> actors;
    std::vector<Protocol::NetGrenade> grenades;
};

class EntityInterpolator {
public:
    static constexpr std::size_t kMaxSnapshots = 16;

    void Clear();

    /// 设置插值延迟（秒），默认 0.080s（80ms）。
    void SetInterpDelay(float seconds);
    float InterpDelay() const { return interpDelaySec_; }

    /// 写入新到达的服务端权威快照与本地单调接收时间（秒）。
    void PushSnapshot(const Protocol::WorldSnapshot& snap, double localNowSec);

    /// 按当前客户端单调时间采样插值后的世界实体状态。
    bool Sample(double localNowSec, ActorId localActorId, InterpolatedWorld& out) const;

    std::size_t BufferedCount() const { return frames_.size(); }
    std::uint32_t LatestServerTick() const {
        return frames_.empty() ? 0 : frames_.back().snapshot.serverTick;
    }

private:
    struct BufferedFrame {
        double renderTimestamp = 0.0;
        Protocol::WorldSnapshot snapshot;
    };

    float interpDelaySec_ = 0.080f;
    bool clockSynced_ = false;
    double clockOffsetSec_ = 0.0; // localNow - serverTime
    std::deque<BufferedFrame> frames_;
};

} // namespace PixelNet
