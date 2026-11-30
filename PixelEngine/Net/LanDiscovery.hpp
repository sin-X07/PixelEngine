#pragma once

#include <cstdint>
#include <string>
#include <vector>

// ============================================================================
// LanDiscovery — 跨平台局域网房间自动发现（UDP 广播 + 单播测延迟，PIX-54）
// ============================================================================
namespace PixelNet {

inline constexpr std::uint16_t kDefaultDiscoveryPort = 27016;

struct LanRoomInfo {
    std::string   roomName;
    std::string   mapId;
    std::string   hostIp;
    std::uint16_t gamePort      = 27015;
    std::uint8_t  humanCount    = 0;
    std::uint8_t  maxPlayers    = 10;
    bool          botFill       = true;
    std::uint8_t  botCount      = 9;
    std::uint8_t  botDifficulty = 1;
    bool          useLlmCoach   = false;
    bool          inLobby       = true;
    std::uint16_t pingMs        = 0;
    double        lastSeenSec   = 0.0;
};

/// 房主 / 服务端侧广播器：定时向局域网广播房间信息并回复客户端探测包。
class LanBeaconAdvertiser {
public:
    LanBeaconAdvertiser() = default;
    ~LanBeaconAdvertiser();

    LanBeaconAdvertiser(const LanBeaconAdvertiser&) = delete;
    LanBeaconAdvertiser& operator=(const LanBeaconAdvertiser&) = delete;

    bool Start(std::uint16_t discoveryPort = kDefaultDiscoveryPort);
    void Stop();
    bool IsRunning() const { return running_; }

    /// 响应局域网探测包，并按周期（~1s）广播当前房间元数据。
    void PollAndBroadcast(double nowSec, const LanRoomInfo& room);

private:
    std::intptr_t sock_ = -1;
    bool running_ = false;
    std::uint16_t discoveryPort_ = kDefaultDiscoveryPort;
    double lastBroadcastSec_ = -10.0;
};

/// 客户端房间浏览器探测器：发送局域网探测请求并维护当前在线房间表。
class LanRoomBrowser {
public:
    LanRoomBrowser() = default;
    ~LanRoomBrowser();

    LanRoomBrowser(const LanRoomBrowser&) = delete;
    LanRoomBrowser& operator=(const LanRoomBrowser&) = delete;

    bool Start(std::uint16_t discoveryPort = kDefaultDiscoveryPort);
    void Stop();
    bool IsRunning() const { return running_; }

    /// 主动向局域网发送一次探测请求（用于“刷新列表”按钮或周期发现）。
    void SendProbe(double nowSec);

    /// 非阻塞收包更新房间列表并清理超过 5 秒未响应的过期房间。
    void Poll(double nowSec);

    const std::vector<LanRoomInfo>& Rooms() const { return rooms_; }
    void ClearRooms() { rooms_.clear(); }

private:
    std::intptr_t sock_ = -1;
    bool running_ = false;
    std::uint16_t discoveryPort_ = kDefaultDiscoveryPort;
    double lastProbeSec_ = -10.0;
    std::vector<LanRoomInfo> rooms_;
};

} // namespace PixelNet
