#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

#include "EnetTransport.hpp"

#include <enet/enet.h>

#ifndef _WIN32
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace PixelNet {

namespace {

std::mutex gEnetInitMutex;
int gEnetInitRefCount = 0;

bool AcquireEnetRuntime() {
    std::lock_guard<std::mutex> lock(gEnetInitMutex);
    if (gEnetInitRefCount == 0) {
        if (enet_initialize() != 0) {
            return false;
        }
    }
    ++gEnetInitRefCount;
    return true;
}

void ReleaseEnetRuntime() {
    std::lock_guard<std::mutex> lock(gEnetInitMutex);
    if (gEnetInitRefCount > 0) {
        --gEnetInitRefCount;
        if (gEnetInitRefCount == 0) {
            enet_deinitialize();
        }
    }
}

enet_uint32 ToEnetPacketFlags(DeliveryMode mode) {
    switch (mode) {
        case DeliveryMode::Reliable:    return ENET_PACKET_FLAG_RELIABLE;
        case DeliveryMode::Unreliable:  return 0u;
        case DeliveryMode::Unsequenced: return ENET_PACKET_FLAG_UNSEQUENCED;
    }
    return ENET_PACKET_FLAG_RELIABLE;
}

DisconnectReason ToDisconnectReason(enet_uint32 raw) {
    if (raw <= static_cast<enet_uint32>(DisconnectReason::TransportError)) {
        return static_cast<DisconnectReason>(raw);
    }
    return DisconnectReason::Normal;
}

Channel ToChannel(enet_uint8 channelId) {
    return (channelId == static_cast<enet_uint8>(Channel::Unreliable))
        ? Channel::Unreliable
        : Channel::Reliable;
}

std::uint16_t QuerySocketBoundPort(ENetHost* host, std::uint16_t fallback) {
    if (!host) return fallback;
    sockaddr_in sin{};
#ifdef _WIN32
    int len = static_cast<int>(sizeof(sin));
#else
    socklen_t len = static_cast<socklen_t>(sizeof(sin));
#endif
    if (getsockname(host->socket, reinterpret_cast<sockaddr*>(&sin), &len) == 0) {
        return ntohs(sin.sin_port);
    }
    return fallback;
}

} // namespace

struct EnetTransport::Impl {
    struct PeerEntry {
        PeerId id = kInvalidPeerId;
        ENetPeer* peer = nullptr;
        bool connected = false;
        bool hasLocalDisconnectReason = false;
        DisconnectReason localDisconnectReason = DisconnectReason::Normal;
        std::uint64_t bytesSent = 0;
        std::uint64_t bytesReceived = 0;
        std::uint64_t packetsSent = 0;
        std::uint64_t packetsReceived = 0;
    };

    bool runtimeAcquired = false;
    ENetHost* host = nullptr;
    bool isServer = false;
    std::uint16_t boundPort = 0;
    std::uint8_t channelCount = kChannelCount;
    PeerId nextPeerId = 1;
    std::unordered_map<PeerId, std::unique_ptr<PeerEntry>> peers;

    ~Impl() { Shutdown(); }

    PeerEntry* EntryFromEnetPeer(ENetPeer* p) const {
        return p ? static_cast<PeerEntry*>(p->data) : nullptr;
    }

    void Shutdown() {
        if (host) {
            for (auto& kv : peers) {
                if (kv.second && kv.second->peer) {
                    enet_peer_disconnect_now(kv.second->peer,
                                             static_cast<enet_uint32>(DisconnectReason::Normal));
                    kv.second->peer->data = nullptr;
                }
            }
            enet_host_flush(host);
            enet_host_destroy(host);
            host = nullptr;
        }
        peers.clear();
        isServer = false;
        boundPort = 0;
        nextPeerId = 1;
        if (runtimeAcquired) {
            ReleaseEnetRuntime();
            runtimeAcquired = false;
        }
    }
};

EnetTransport::EnetTransport() : impl_(std::make_unique<Impl>()) {}
EnetTransport::~EnetTransport() = default;

bool EnetTransport::StartServer(std::uint16_t port, std::size_t maxClients,
                                std::uint8_t channelCount) {
    Shutdown();
    if (maxClients == 0) return false;
    if (!AcquireEnetRuntime()) return false;
    impl_->runtimeAcquired = true;

    impl_->channelCount = std::max<std::uint8_t>(1, channelCount);
    ENetAddress address{};
    address.host = ENET_HOST_ANY;
    address.port = port;

    impl_->host = enet_host_create(&address, maxClients, impl_->channelCount, 0, 0);
    if (!impl_->host) {
        Shutdown();
        return false;
    }

    impl_->isServer = true;
    impl_->nextPeerId = 1;
    impl_->boundPort = (port == 0)
        ? QuerySocketBoundPort(impl_->host, impl_->host->address.port)
        : port;
    return true;
}

bool EnetTransport::Connect(const std::string& host, std::uint16_t port,
                            std::uint8_t channelCount) {
    Shutdown();
    if (host.empty() || port == 0) return false;
    if (!AcquireEnetRuntime()) return false;
    impl_->runtimeAcquired = true;

    impl_->channelCount = std::max<std::uint8_t>(1, channelCount);
    impl_->host = enet_host_create(nullptr, 1, impl_->channelCount, 0, 0);
    if (!impl_->host) {
        Shutdown();
        return false;
    }

    ENetAddress address{};
    if (enet_address_set_host(&address, host.c_str()) != 0) {
        Shutdown();
        return false;
    }
    address.port = port;

    ENetPeer* serverPeer = enet_host_connect(impl_->host, &address, impl_->channelCount, 0);
    if (!serverPeer) {
        Shutdown();
        return false;
    }
    enet_peer_ping_interval(serverPeer, 1000);
    enet_peer_timeout(serverPeer, 32, 15000, 30000);

    auto entry = std::make_unique<Impl::PeerEntry>();
    entry->id = 1;
    entry->peer = serverPeer;
    entry->connected = false;
    serverPeer->data = entry.get();
    impl_->peers[1] = std::move(entry);

    impl_->isServer = false;
    impl_->boundPort = QuerySocketBoundPort(impl_->host, 0);
    return true;
}

void EnetTransport::Shutdown() {
    if (impl_) impl_->Shutdown();
}

bool EnetTransport::IsRunning() const {
    return impl_ && impl_->host != nullptr;
}

bool EnetTransport::IsServer() const {
    return impl_ && impl_->host != nullptr && impl_->isServer;
}

std::uint16_t EnetTransport::BoundPort() const {
    return impl_ ? impl_->boundPort : 0;
}

void EnetTransport::Poll(std::vector<NetEvent>& outEvents, std::uint32_t timeoutMs) {
    if (!impl_ || !impl_->host) return;

    ENetEvent enetEv{};
    std::uint32_t waitMs = timeoutMs;
    constexpr int kMaxEventsPerPoll = 256;
    int processed = 0;
    while (processed < kMaxEventsPerPoll && enet_host_service(impl_->host, &enetEv, waitMs) > 0) {
        waitMs = 0;
        ++processed;
        switch (enetEv.type) {
            case ENET_EVENT_TYPE_CONNECT: {
                auto* entry = impl_->EntryFromEnetPeer(enetEv.peer);
                if (!entry) {
                    auto created = std::make_unique<Impl::PeerEntry>();
                    created->id = impl_->nextPeerId++;
                    created->peer = enetEv.peer;
                    entry = created.get();
                    enetEv.peer->data = entry;
                    impl_->peers[entry->id] = std::move(created);
                    enet_peer_ping_interval(enetEv.peer, 1000);
                    enet_peer_timeout(enetEv.peer, 32, 15000, 30000);
                }
                entry->connected = true;

                NetEvent ev;
                ev.type = NetEventType::Connected;
                ev.peer = entry->id;
                outEvents.push_back(std::move(ev));
                break;
            }
            case ENET_EVENT_TYPE_RECEIVE: {
                auto* entry = impl_->EntryFromEnetPeer(enetEv.peer);
                const PeerId pid = entry ? entry->id : kInvalidPeerId;
                const std::size_t payloadLen = enetEv.packet ? enetEv.packet->dataLength : 0;
                if (entry) {
                    entry->bytesReceived += payloadLen;
                    ++entry->packetsReceived;
                }

                NetEvent ev;
                ev.type = NetEventType::Packet;
                ev.peer = pid;
                ev.channel = ToChannel(enetEv.channelID);
                if (payloadLen > 0 && enetEv.packet->data) {
                    ev.payload.assign(enetEv.packet->data, enetEv.packet->data + payloadLen);
                }
                outEvents.push_back(std::move(ev));

                if (enetEv.packet) {
                    enet_packet_destroy(enetEv.packet);
                }
                break;
            }
            case ENET_EVENT_TYPE_DISCONNECT: {
                auto* entry = impl_->EntryFromEnetPeer(enetEv.peer);
                PeerId pid = kInvalidPeerId;
                DisconnectReason reason = ToDisconnectReason(enetEv.data);
                if (entry) {
                    pid = entry->id;
                    if (entry->hasLocalDisconnectReason && enetEv.data == 0) {
                        reason = entry->localDisconnectReason;
                    }
                    if (enetEv.peer) enetEv.peer->data = nullptr;
                    impl_->peers.erase(pid);
                }

                NetEvent ev;
                ev.type = NetEventType::Disconnected;
                ev.peer = pid;
                ev.reason = reason;
                outEvents.push_back(std::move(ev));
                break;
            }
            case ENET_EVENT_TYPE_NONE:
            default:
                break;
        }
    }
}

bool EnetTransport::Send(PeerId peer, Channel channel, DeliveryMode mode,
                         const void* data, std::size_t size) {
    if (!impl_ || !impl_->host) return false;
    const auto chanId = static_cast<enet_uint8>(channel);
    if (chanId >= impl_->channelCount) return false;
    if (size > 0 && !data) return false;

    auto it = impl_->peers.find(peer);
    if (it == impl_->peers.end() || !it->second || !it->second->connected || !it->second->peer) {
        return false;
    }

    ENetPacket* packet = enet_packet_create(data, size, ToEnetPacketFlags(mode));
    if (!packet) return false;

    if (enet_peer_send(it->second->peer, chanId, packet) != 0) {
        enet_packet_destroy(packet);
        return false;
    }

    it->second->bytesSent += size;
    ++it->second->packetsSent;
    return true;
}

void EnetTransport::Broadcast(Channel channel, DeliveryMode mode,
                              const void* data, std::size_t size,
                              PeerId excludePeer) {
    if (!impl_ || !impl_->host) return;
    const auto chanId = static_cast<enet_uint8>(channel);
    if (chanId >= impl_->channelCount) return;
    if (size > 0 && !data) return;

    ENetPacket* sharedPacket = nullptr;
    for (const auto& kv : impl_->peers) {
        if (!kv.second || !kv.second->connected || !kv.second->peer) continue;
        if (kv.first == excludePeer) continue;
        if (!sharedPacket) {
            sharedPacket = enet_packet_create(data, size, ToEnetPacketFlags(mode));
            if (!sharedPacket) return;
        }
        if (enet_peer_send(kv.second->peer, chanId, sharedPacket) == 0) {
            kv.second->bytesSent += size;
            ++kv.second->packetsSent;
        }
    }
    // ENet 自动对每次成功发送递增 referenceCount；若没有任何 peer 接收，手动释放防泄漏
    if (sharedPacket && sharedPacket->referenceCount == 0) {
        enet_packet_destroy(sharedPacket);
    }
}

void EnetTransport::Disconnect(PeerId peer, DisconnectReason reason) {
    if (!impl_ || !impl_->host) return;
    auto it = impl_->peers.find(peer);
    if (it == impl_->peers.end() || !it->second || !it->second->peer) return;

    it->second->hasLocalDisconnectReason = true;
    it->second->localDisconnectReason = reason;
    enet_peer_disconnect_later(it->second->peer, static_cast<enet_uint32>(reason));
}

void EnetTransport::Flush() {
    if (impl_ && impl_->host) {
        enet_host_flush(impl_->host);
    }
}

PeerStats EnetTransport::GetPeerStats(PeerId peer) const {
    if (!impl_ || !impl_->host) return {};
    auto it = impl_->peers.find(peer);
    if (it == impl_->peers.end() || !it->second) return {};

    const auto& entry = *it->second;
    PeerStats st;
    st.connected = entry.connected;
    st.bytesSent = entry.bytesSent;
    st.bytesReceived = entry.bytesReceived;
    st.packetsSent = entry.packetsSent;
    st.packetsReceived = entry.packetsReceived;
    if (entry.peer && entry.connected) {
        st.rttMs = entry.peer->roundTripTime;
        st.rttVarianceMs = entry.peer->roundTripTimeVariance;
        st.packetLoss = static_cast<float>(entry.peer->packetLoss) /
                        static_cast<float>(ENET_PEER_PACKET_LOSS_SCALE);
    }
    return st;
}

std::size_t EnetTransport::ConnectedPeerCount() const {
    if (!impl_) return 0;
    std::size_t count = 0;
    for (const auto& kv : impl_->peers) {
        if (kv.second && kv.second->connected) ++count;
    }
    return count;
}

} // namespace PixelNet
