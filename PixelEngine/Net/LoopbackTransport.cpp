#include "LoopbackTransport.hpp"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <utility>
#include <vector>

namespace PixelNet {

struct LoopbackTransport::Bridge {
    struct EndpointState {
        std::vector<NetEvent> inbox;
        PeerStats stats;
    };

    std::mutex mutex;
    PeerId serverSidePeerId = 1;
    static constexpr PeerId kClientSideServerPeerId = 1;

    bool serverListening = false;
    bool serverAlive = false;
    bool clientAlive = false;
    bool connected = false;
    std::uint16_t serverPort = 0;
    std::uint8_t channelCount = kChannelCount;

    EndpointState serverEnd; // 服务端持有，记录对客户端的统计及服务端收件箱
    EndpointState clientEnd; // 客户端持有，记录对服务端的统计及客户端收件箱
};

LoopbackTransport::LoopbackTransport() = default;

LoopbackTransport::LoopbackTransport(std::shared_ptr<Bridge> bridge, bool isServerSide)
    : bridge_(std::move(bridge)), isServerSide_(isServerSide) {}

LoopbackTransport::~LoopbackTransport() {
    Shutdown();
    if (bridge_) {
        std::lock_guard<std::mutex> lock(bridge_->mutex);
        if (isServerSide_) bridge_->serverAlive = false;
        else bridge_->clientAlive = false;
    }
}

void LoopbackTransport::CreatePair(std::unique_ptr<LoopbackTransport>& outServer,
                                   std::unique_ptr<LoopbackTransport>& outClient,
                                   PeerId serverSidePeerId) {
    auto bridge = std::make_shared<Bridge>();
    bridge->serverSidePeerId = (serverSidePeerId != kInvalidPeerId) ? serverSidePeerId : 1;
    bridge->serverAlive = true;
    bridge->clientAlive = true;

    outServer.reset(new LoopbackTransport(bridge, true));
    outClient.reset(new LoopbackTransport(bridge, false));
}

bool LoopbackTransport::StartServer(std::uint16_t port, std::size_t /*maxClients*/,
                                    std::uint8_t channelCount) {
    if (!isServerSide_ && bridge_) return false;
    if (!bridge_) {
        bridge_ = std::make_shared<Bridge>();
        bridge_->serverAlive = true;
        isServerSide_ = true;
    }

    std::lock_guard<std::mutex> lock(bridge_->mutex);
    channelCount_ = std::max<std::uint8_t>(1, channelCount);
    port_ = port;
    running_ = true;
    bridge_->serverPort = port;
    bridge_->channelCount = channelCount_;
    bridge_->serverListening = true;
    bridge_->serverEnd.inbox.clear();
    bridge_->clientEnd.inbox.clear();
    bridge_->serverEnd.stats = {};
    bridge_->clientEnd.stats = {};
    bridge_->connected = false;
    return true;
}

bool LoopbackTransport::Connect(const std::string& /*host*/, std::uint16_t port,
                                std::uint8_t channelCount) {
    if (isServerSide_ || !bridge_) return false;

    std::lock_guard<std::mutex> lock(bridge_->mutex);
    if (!bridge_->serverAlive || !bridge_->serverListening) return false;
    if (bridge_->serverPort != 0 && port != 0 && port != bridge_->serverPort) return false;

    channelCount_ = std::min(std::max<std::uint8_t>(1, channelCount), bridge_->channelCount);
    port_ = bridge_->serverPort;
    running_ = true;
    bridge_->connected = true;

    bridge_->serverEnd.stats = {};
    bridge_->serverEnd.stats.connected = true;
    bridge_->clientEnd.stats = {};
    bridge_->clientEnd.stats.connected = true;

    NetEvent srvConn;
    srvConn.type = NetEventType::Connected;
    srvConn.peer = bridge_->serverSidePeerId;
    bridge_->serverEnd.inbox.push_back(std::move(srvConn));

    NetEvent cliConn;
    cliConn.type = NetEventType::Connected;
    cliConn.peer = Bridge::kClientSideServerPeerId;
    bridge_->clientEnd.inbox.push_back(std::move(cliConn));
    return true;
}

void LoopbackTransport::Shutdown() {
    if (!bridge_) {
        running_ = false;
        return;
    }

    std::lock_guard<std::mutex> lock(bridge_->mutex);
    if (bridge_->connected) {
        bridge_->connected = false;
        bridge_->serverEnd.stats.connected = false;
        bridge_->clientEnd.stats.connected = false;

        if (isServerSide_ && bridge_->clientAlive) {
            NetEvent ev;
            ev.type = NetEventType::Disconnected;
            ev.peer = Bridge::kClientSideServerPeerId;
            ev.reason = DisconnectReason::Normal;
            bridge_->clientEnd.inbox.push_back(std::move(ev));
        } else if (!isServerSide_ && bridge_->serverAlive) {
            NetEvent ev;
            ev.type = NetEventType::Disconnected;
            ev.peer = bridge_->serverSidePeerId;
            ev.reason = DisconnectReason::Normal;
            bridge_->serverEnd.inbox.push_back(std::move(ev));
        }
    }
    if (isServerSide_) {
        bridge_->serverListening = false;
    }
    running_ = false;
}

bool LoopbackTransport::IsRunning() const {
    return running_;
}

bool LoopbackTransport::IsServer() const {
    return isServerSide_;
}

std::uint16_t LoopbackTransport::BoundPort() const {
    return port_;
}

void LoopbackTransport::Poll(std::vector<NetEvent>& outEvents, std::uint32_t /*timeoutMs*/) {
    if (!bridge_) return;
    std::lock_guard<std::mutex> lock(bridge_->mutex);
    auto& myInbox = isServerSide_ ? bridge_->serverEnd.inbox : bridge_->clientEnd.inbox;
    if (myInbox.empty()) return;

    outEvents.reserve(outEvents.size() + myInbox.size());
    for (auto& ev : myInbox) {
        outEvents.push_back(std::move(ev));
    }
    myInbox.clear();
}

bool LoopbackTransport::Send(PeerId peer, Channel channel, DeliveryMode /*mode*/,
                             const void* data, std::size_t size) {
    if (!running_ || !bridge_) return false;
    if (static_cast<std::uint8_t>(channel) >= channelCount_) return false;
    if (size > 0 && !data) return false;

    std::lock_guard<std::mutex> lock(bridge_->mutex);
    if (!bridge_->connected) return false;

    const PeerId expectedTarget =
        isServerSide_ ? bridge_->serverSidePeerId : Bridge::kClientSideServerPeerId;
    if (peer != expectedTarget) return false;
    if (isServerSide_ && !bridge_->clientAlive) return false;
    if (!isServerSide_ && !bridge_->serverAlive) return false;

    auto& myState   = isServerSide_ ? bridge_->serverEnd : bridge_->clientEnd;
    auto& peerState = isServerSide_ ? bridge_->clientEnd : bridge_->serverEnd;

    NetEvent pkt;
    pkt.type = NetEventType::Packet;
    pkt.peer = isServerSide_ ? Bridge::kClientSideServerPeerId : bridge_->serverSidePeerId;
    pkt.channel = channel;
    pkt.payload.resize(size);
    if (size > 0) {
        std::memcpy(pkt.payload.data(), data, size);
    }

    myState.stats.bytesSent += size;
    ++myState.stats.packetsSent;
    peerState.stats.bytesReceived += size;
    ++peerState.stats.packetsReceived;

    constexpr std::size_t kMaxInboxPackets = 4096;
    if (peerState.inbox.size() >= kMaxInboxPackets) {
        return false;
    }
    peerState.inbox.push_back(std::move(pkt));
    return true;
}

void LoopbackTransport::Broadcast(Channel channel, DeliveryMode mode,
                                  const void* data, std::size_t size,
                                  PeerId excludePeer) {
    if (!bridge_) return;
    PeerId target = kInvalidPeerId;
    {
        std::lock_guard<std::mutex> lock(bridge_->mutex);
        target = isServerSide_ ? bridge_->serverSidePeerId : Bridge::kClientSideServerPeerId;
    }
    if (target != excludePeer) {
        Send(target, channel, mode, data, size);
    }
}

void LoopbackTransport::Disconnect(PeerId peer, DisconnectReason reason) {
    if (!bridge_) return;
    std::lock_guard<std::mutex> lock(bridge_->mutex);
    if (!bridge_->connected) return;

    const PeerId expectedTarget =
        isServerSide_ ? bridge_->serverSidePeerId : Bridge::kClientSideServerPeerId;
    if (peer != expectedTarget && !(!isServerSide_ && peer == kInvalidPeerId)) return;

    bridge_->connected = false;
    bridge_->serverEnd.stats.connected = false;
    bridge_->clientEnd.stats.connected = false;

    if (bridge_->serverAlive) {
        NetEvent ev;
        ev.type = NetEventType::Disconnected;
        ev.peer = bridge_->serverSidePeerId;
        ev.reason = reason;
        bridge_->serverEnd.inbox.push_back(std::move(ev));
    }
    if (bridge_->clientAlive) {
        NetEvent ev;
        ev.type = NetEventType::Disconnected;
        ev.peer = Bridge::kClientSideServerPeerId;
        ev.reason = reason;
        bridge_->clientEnd.inbox.push_back(std::move(ev));
    }
}

void LoopbackTransport::Flush() {}

PeerStats LoopbackTransport::GetPeerStats(PeerId peer) const {
    if (!bridge_) return {};
    std::lock_guard<std::mutex> lock(bridge_->mutex);
    const PeerId expectedTarget =
        isServerSide_ ? bridge_->serverSidePeerId : Bridge::kClientSideServerPeerId;
    if (peer != expectedTarget) return {};
    return isServerSide_ ? bridge_->serverEnd.stats : bridge_->clientEnd.stats;
}

std::size_t LoopbackTransport::ConnectedPeerCount() const {
    if (!bridge_) return 0;
    std::lock_guard<std::mutex> lock(bridge_->mutex);
    return bridge_->connected ? 1u : 0u;
}

} // namespace PixelNet
