#pragma once

#include "LagHistoryBuffer.hpp"
#include "../CS2D/CS2DSimulation.hpp"
#include "../Net/ITransport.hpp"
#include "../Net/Protocol.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// ============================================================================
// ServerSession — 「一份核心，三种形态」权威仿真与网络会话层（PIX-47）
//
// 既可在无头 CLI 进程 PixelServer 中运行，也可内嵌到 EngineApp 作为 Listen Server：
//   - 可同时挂载多个 ITransport*（如房主 LoopbackTransport + 远端 EnetTransport）；
//   - 管理 Peer <-> ActorId 映射、协议版本与 .tmj CRC32 握手校验、BOT 自动补齐与顶替；
//   - 60Hz 推进 CS2DSimulation::Step()，记录 LagHistoryBuffer（16 Tick）；
//   - 每帧发送可靠 SimEventBatch + 权威弹道命中事件，每 2 Tick（30Hz）下发 WorldSnapshot。
// ============================================================================
struct ServerConfig {
    std::string mapArg    = "dust_2";
    MatchMode   mode      = MatchMode::BombDefusal;
    std::size_t maxPlayers = 10;
    bool        botFill   = true;
    bool        useLlmCoach = false;
    int         scoreToWin = 8;
    std::uint32_t rngSeed = 1;
};

class ServerSession {
public:
    ServerSession() = default;
    ~ServerSession() = default;

    ServerSession(const ServerSession&) = delete;
    ServerSession& operator=(const ServerSession&) = delete;

    bool Init(const ServerConfig& config);
    void Shutdown();

    /// 挂载传输后端（可多次调用，例如同时挂载 Loopback 与 ENet）。不拥有指针所有权。
    void AttachTransport(PixelNet::ITransport* transport);

    /// 推进一帧 60Hz 权威仿真（收集网络包 -> 执行 Step -> 广播事件与 30Hz 快照 -> Flush）。
    void Tick(float dt = 1.0f / 60.0f);

    bool IsInitialized() const { return initialized_; }
    std::uint32_t ServerTick() const { return serverTick_; }
    std::uint32_t MapCrc32() const { return mapCrc32_; }
    const std::string& MapId() const { return sim_.GetMapId(); }
    const std::string& ResolvedMapPath() const { return resolvedMapPath_; }
    std::size_t HumanCount() const { return peerToActor_.size(); }

    const CS2DSimulation&    Simulation() const { return sim_; }
    CS2DSimulation&          MutableSimulation() { return sim_; }
    const LagHistoryBuffer&  LagHistory() const { return lagHistory_; }

private:
    struct PeerKey {
        std::size_t transportIndex = 0;
        PixelNet::PeerId peerId = PixelNet::kInvalidPeerId;
        bool operator==(const PeerKey& o) const {
            return transportIndex == o.transportIndex && peerId == o.peerId;
        }
    };
    struct PeerKeyHash {
        std::size_t operator()(const PeerKey& k) const {
            return (k.transportIndex << 32) ^ static_cast<std::size_t>(k.peerId);
        }
    };
    struct ConnectedClient {
        PeerKey key{};
        ActorId actorId = kInvalidActorId;
        std::uint32_t lastAckInputSeq = 0;
        std::string name;
    };

    void HandleNetEvent(std::size_t transportIndex, const PixelNet::NetEvent& ev);
    void HandleClientHello(std::size_t transportIndex, PixelNet::PeerId peerId,
                           const PixelNet::Protocol::ClientHello& hello);
    void HandleDisconnect(PeerKey key);
    void HandleInputBundle(PeerKey key, const PixelNet::Protocol::InputBundle& bundle);
    void HandleReliableAction(PeerKey key, const PixelNet::Protocol::ReliableAction& action);

    ActorId AllocateActorSlotForHuman(Team preferredTeam, const std::string& name);
    void    ReleaseActorSlot(ActorId actorId);
    void    SendRosterToAll();
    void    SendSnapshotToClient(const ConnectedClient& client,
                                 PixelNet::Protocol::WorldSnapshot baseSnap);
    PixelNet::Protocol::WorldSnapshot BuildBaseSnapshot() const;

    bool initialized_ = false;
    ServerConfig config_{};
    std::string resolvedMapPath_;
    std::uint32_t mapCrc32_ = 0;

    CS2DSimulation sim_;
    LagHistoryBuffer lagHistory_;
    std::uint32_t serverTick_ = 0;
    std::uint64_t lastSentBulletVisualId_ = 0;

    std::vector<PixelNet::ITransport*> transports_;
    std::unordered_map<PeerKey, ConnectedClient, PeerKeyHash> peerToActor_;
    std::unordered_map<ActorId, InputCmd> pendingInputs_;
};
