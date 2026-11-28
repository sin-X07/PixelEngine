#pragma once

#include "ITransport.hpp"
#include <memory>

// ============================================================================
// PixelNet LoopbackTransport — 内存零延迟双向直连传输实现
//
// 用于 Listen Server 房主本地闭环与单机统一网络抽象，支持完整 Channel/Stats/断线语义。
// ============================================================================
namespace PixelNet {

class LoopbackTransport : public ITransport {
public:
    LoopbackTransport();
    ~LoopbackTransport() override;

    LoopbackTransport(const LoopbackTransport&) = delete;
    LoopbackTransport& operator=(const LoopbackTransport&) = delete;

    /// 创建一对已互连的内存传输端（outServer 为服务端视角，outClient 为客户端视角）。
    static void CreatePair(std::unique_ptr<LoopbackTransport>& outServer,
                           std::unique_ptr<LoopbackTransport>& outClient,
                           PeerId serverSidePeerId = 1);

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
    struct Bridge;
    explicit LoopbackTransport(std::shared_ptr<Bridge> bridge, bool isServerSide);

    std::shared_ptr<Bridge> bridge_;
    bool isServerSide_ = false;
    bool running_ = false;
    std::uint16_t port_ = 0;
    std::uint8_t channelCount_ = kChannelCount;
};

} // namespace PixelNet
