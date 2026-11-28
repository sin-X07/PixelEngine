#pragma once

#include "ITransport.hpp"
#include <memory>

// ============================================================================
// PixelNet EnetTransport — 基于纯 C ENet (UDP) 的可靠/不可靠混合通道实现
//
// 使用 PIMPL 隔离所有 ENet 与 OS socket 头文件，保持公共头文件纯 C++17。
// ============================================================================
namespace PixelNet {

class EnetTransport : public ITransport {
public:
    EnetTransport();
    ~EnetTransport() override;

    EnetTransport(const EnetTransport&) = delete;
    EnetTransport& operator=(const EnetTransport&) = delete;

    bool StartServer(std::uint16_t port, std::size_t maxClients,
                     std::uint8_t channelCount = kChannelCount) override;
    bool Connect(const std::string& host, std::uint16_t port,
                 std::uint8_t channelCount = kChannelCount) override;
    void Shutdown() override;

    bool IsRunning() const override;
    bool IsServer() const override;
    std::uint16_t BoundPort() const override;

    void Poll(std::vector<NetEvent>& outEvents, std::uint32_t timeoutMs = 0) override;

    using ITransport::Send;
    using ITransport::Broadcast;

    bool Send(PeerId peer, Channel channel, DeliveryMode mode,
              const void* data, std::size_t size) override;
    void Broadcast(Channel channel, DeliveryMode mode,
                   const void* data, std::size_t size,
                   PeerId excludePeer = kInvalidPeerId) override;

    void Disconnect(PeerId peer, DisconnectReason reason = DisconnectReason::Normal) override;
    void Flush() override;

    PeerStats GetPeerStats(PeerId peer) const override;
    std::size_t ConnectedPeerCount() const override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace PixelNet
