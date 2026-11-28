#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// ============================================================================
// PixelNet ITransport — 可替换网络传输层抽象接口
//
// 阶段 1 由 LoopbackTransport（内存直连）与 EnetTransport（UDP 混合通道）实现，
// 后续阶段可直接扩展 SteamTransport 等中继后端而不改动协议层与业务会话。
// ============================================================================
namespace PixelNet {

using PeerId = std::uint32_t;
constexpr PeerId kInvalidPeerId = 0;

enum class Channel : std::uint8_t {
    Reliable   = 0, // 握手、买枪、切枪、C4/回合关键事件、KillFeed
    Unreliable = 1, // 60Hz InputCmd 与 30Hz WorldSnapshot
};
constexpr std::uint8_t kChannelCount = 2;

enum class DeliveryMode : std::uint8_t {
    Reliable    = 0, // 可靠有序
    Unreliable  = 1, // 不可靠但按序丢弃过时包
    Unsequenced = 2, // 不可靠无序
};

enum class NetEventType : std::uint8_t {
    Connected    = 0,
    Disconnected = 1,
    Packet       = 2,
};

enum class DisconnectReason : std::uint8_t {
    Normal           = 0,
    Timeout          = 1,
    Kicked           = 2,
    ProtocolMismatch = 3,
    ServerFull       = 4,
    TransportError   = 5,
};

struct NetEvent {
    NetEventType type = NetEventType::Packet;
    PeerId peer = kInvalidPeerId;
    Channel channel = Channel::Reliable;
    DisconnectReason reason = DisconnectReason::Normal;
    std::vector<std::uint8_t> payload;
};

struct PeerStats {
    bool connected = false;
    std::uint32_t rttMs = 0;
    std::uint32_t rttVarianceMs = 0;
    float packetLoss = 0.0f; // 0.0 .. 1.0
    std::uint64_t bytesSent = 0;
    std::uint64_t bytesReceived = 0;
    std::uint64_t packetsSent = 0;
    std::uint64_t packetsReceived = 0;
};

class ITransport {
public:
    virtual ~ITransport() = default;

    /// \param port 监听端口；传 0 允许系统自动分配可用端口，成功后可通过 BoundPort() 查询。
    virtual bool StartServer(std::uint16_t port, std::size_t maxClients,
                             std::uint8_t channelCount = kChannelCount) = 0;
    virtual bool Connect(const std::string& host, std::uint16_t port,
                         std::uint8_t channelCount = kChannelCount) = 0;
    virtual void Shutdown() = 0;

    virtual bool IsRunning() const = 0;
    virtual bool IsServer() const = 0;
    virtual std::uint16_t BoundPort() const = 0;

    /// 将当前可用网络事件**追加**到 outEvents（不清空 outEvents 既有元素，方便组合多个传输实例）。
    virtual void Poll(std::vector<NetEvent>& outEvents, std::uint32_t timeoutMs = 0) = 0;

    virtual bool Send(PeerId peer, Channel channel, DeliveryMode mode,
                      const void* data, std::size_t size) = 0;
    virtual void Broadcast(Channel channel, DeliveryMode mode,
                           const void* data, std::size_t size,
                           PeerId excludePeer = kInvalidPeerId) = 0;

    bool Send(PeerId peer, Channel channel, DeliveryMode mode,
              const std::vector<std::uint8_t>& packet) {
        return Send(peer, channel, mode, packet.data(), packet.size());
    }
    void Broadcast(Channel channel, DeliveryMode mode,
                   const std::vector<std::uint8_t>& packet,
                   PeerId excludePeer = kInvalidPeerId) {
        Broadcast(channel, mode, packet.data(), packet.size(), excludePeer);
    }

    virtual void Disconnect(PeerId peer, DisconnectReason reason = DisconnectReason::Normal) = 0;
    virtual void Flush() = 0;

    virtual PeerStats GetPeerStats(PeerId peer) const = 0;
    virtual std::size_t ConnectedPeerCount() const = 0;
};

} // namespace PixelNet
