#pragma once

#include "LagHistoryBuffer.hpp"
#include "../CS2D/CS2DSimulation.hpp"
#include "../Net/ITransport.hpp"
#include "../Net/Protocol.hpp"
#include "../Net/SkinSync.hpp"

#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class LLMBotController;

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
    std::string roomName  = "爆破房间";
    MatchMode   mode      = MatchMode::BombDefusal;
    std::size_t maxPlayers = 10;
    bool        botFill   = true;
    std::uint8_t botCount = 10;
    std::uint8_t ctBotCount = 255; // 255=自动平衡；0..5=显式指定 CT 阵营 BOT 数
    std::uint8_t tBotCount  = 255; // 255=自动平衡；0..5=显式指定 T 阵营 BOT 数
    std::uint8_t botDifficulty = 1;
    bool        useLlmCoach = false;
    bool        startInLobby = false;
    int         scoreToWin = TeamManager::kScoreToWin;
    std::uint32_t rngSeed = 1;
};

class ServerSession {
public:
    ServerSession();
    ~ServerSession();

    ServerSession(const ServerSession&) = delete;
    ServerSession& operator=(const ServerSession&) = delete;

    bool Init(const ServerConfig& config);
    void Shutdown();

    /// 挂载传输后端（可多次调用，例如同时挂载 Loopback 与 ENet）。不拥有指针所有权。
    void AttachTransport(PixelNet::ITransport* transport);

    /// 推进一帧 60Hz 权威仿真（收集网络包 -> 执行 Step -> 广播事件与 30Hz 快照 -> Flush）。
    void Tick(float dt = 1.0f / 60.0f);

    bool IsInitialized() const { return initialized_; }
    bool InLobby() const { return inLobby_; }
    ActorId HostActorId() const { return hostActorId_; }
    const std::string& RoomName() const { return config_.roomName; }
    const ServerConfig& Config() const { return config_; }
    std::uint32_t ServerTick() const { return serverTick_; }
    std::uint32_t MapCrc32() const { return mapCrc32_; }
    const std::string& MapId() const { return sim_.GetMapId(); }
    const std::string& ResolvedMapPath() const { return resolvedMapPath_; }
    std::size_t HumanCount() const { return peerToActor_.size(); }
    std::size_t ReservedReconnectCount() const { return reconnectSlots_.size(); }
    float LastTickMs() const { return static_cast<float>(lastTickUs_) * 0.001f; }
    float SmoothedTickMs() const { return smoothedTickUs_ * 0.001f; }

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
            std::size_t h1 = std::hash<std::size_t>{}(k.transportIndex);
            std::size_t h2 = std::hash<PixelNet::PeerId>{}(k.peerId);
            return h1 ^ (h2 + 0x9e3779b9u + (h1 << 6) + (h1 >> 2));
        }
    };
    struct ConnectedClient {
        PeerKey key{};
        ActorId actorId = kInvalidActorId;
        std::uint32_t lastAckInputSeq = 0;
        float rttMs = 0.0f;
        std::string name;
        std::string reconnectTicket;
        bool ready = false;
        bool isHost = false;
        double lastChatSec = -10.0;
        std::deque<double> recentChatTimes;
        double lastPingActionSec = -10.0;
        PixelNet::Looks::Sender appearance;
    };
    struct ReconnectSlot {
        MatchReport report, settled;
        RoundTracking tracking;
        int round = 0;
        ActorId actorId = kInvalidActorId;
        Team    team    = Team::None;
        int     money   = 800;
        int     kills   = 0;
        int     deaths  = 0;
        double  expiresAtSec = 0.0;
    };

    static constexpr float kFogGraceSeconds = 0.15f;
    static constexpr float kHearingEventMaxDist = 1040.0f;
    static constexpr float kFootstepHearingMaxDist = 340.0f;
    static constexpr double kReconnectHoldSeconds = 120.0;
    static constexpr double kChatMinIntervalSec = 0.75;
    static constexpr double kPingMinIntervalSec = 0.50;

    void HandleNetEvent(std::size_t transportIndex, const PixelNet::NetEvent& ev);
    void HandleClientHello(std::size_t transportIndex, PixelNet::PeerId peerId,
                           const PixelNet::Protocol::ClientHello& hello);
    void HandleDisconnect(PeerKey key, bool wasKicked = false);
    void HandleInputBundle(PeerKey key, const PixelNet::Protocol::InputBundle& bundle);
    void HandleReliableAction(PeerKey key, const PixelNet::Protocol::ReliableAction& action);
    void ApplyLobbyBotAllocation();
    bool ReloadMapInLobby(const std::string& newMapId);
    void StartMatchFromLobby();
    void SendChatToClients(const PixelNet::Protocol::ChatBroadcast& msg);
    void SendTacticalPingToTeam(const PixelNet::Protocol::TacticalPingBroadcast& msg);
    void SendCoachBroadcastToTeam(const PixelNet::Protocol::CoachBroadcast& msg);
    void ConfigureCoachLlm();
    void ShutdownCoachLlm();

    ActorId AllocateActorSlotForHuman(Team preferredTeam, const std::string& name);
    void    ReleaseActorSlot(ActorId actorId);
    void    SendRosterToAll();
    void    UpdateTeamVisibilityGrace(float dt, bool resetAll);
    bool    IsActorVisibleToClient(const ConnectedClient& client, const CS2DSimulation::Player& target) const;
    void BuildSnapshotForClient(
        const ConnectedClient& client,
        const PixelNet::Protocol::WorldSnapshot& baseSnap,
        PixelNet::Protocol::WorldSnapshot& outSnap) const;
    void    SendSnapshotToClient(const ConnectedClient& client,
                                 const PixelNet::Protocol::WorldSnapshot& baseSnap);
    void    SendEventBatchToClient(
        const ConnectedClient& client,
        const std::vector<SimEvent>& simEvents,
        const std::vector<PixelNet::Protocol::BulletImpactEvent>& newImpacts) const;
    PixelNet::Protocol::WorldSnapshot BuildBaseSnapshot() const;

    bool initialized_ = false;
    bool inLobby_ = false;
    ActorId hostActorId_ = kInvalidActorId;
    ServerConfig config_{};
    std::string resolvedMapPath_;
    std::uint32_t mapCrc32_ = 0;

    CS2DSimulation sim_;
    std::unique_ptr<LLMBotController> llmCoach_;
    LagHistoryBuffer lagHistory_;
    std::uint32_t matchStartTick_ = 0;
    std::uint32_t serverTick_ = 0;
    double serverClockSec_ = 0.0;
    double lastRosterSyncSec_ = 0.0;
    std::uint64_t lastSentBulletVisualId_ = 0;
    std::array<std::array<float, kMaxActors>, 2> teamVisibleGrace_{};

    std::vector<PixelNet::ITransport*> transports_;
    std::unordered_map<PeerKey, ConnectedClient, PeerKeyHash> peerToActor_;
    std::unordered_map<PeerKey, double, PeerKeyHash> pendingHandshakes_;
    std::unordered_set<PeerKey, PeerKeyHash> kickedPeers_;
    std::unordered_map<std::string, ReconnectSlot> reconnectSlots_;
    std::unordered_map<ActorId, InputCmd> pendingInputs_;
    std::unordered_map<ActorId, std::deque<InputCmd>> pendingInputQueues_;
    PixelNet::Protocol::WorldSnapshot clientSnapScratch_;
    std::uint32_t lastTickUs_ = 0;
    float smoothedTickUs_ = 0.0f;
};
