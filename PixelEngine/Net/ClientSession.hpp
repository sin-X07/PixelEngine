#pragma once
#include <optional>

#include "EntityInterpolator.hpp"
#include "ITransport.hpp"
#include "Protocol.hpp"
#include "SkinSync.hpp"
#include "../CS2D/CS2DGame.hpp"
#include "../Core/IAudioSink.hpp"
#include "../Core/InputCmd.hpp"
#include "../Core/PresentationContract.hpp"

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

// ============================================================================
// ClientSession — 客户端网络会话管理、60Hz 上行冗余与 30Hz 插值状态同步（PIX-48）
//
// 兼容 LoopbackTransport（Listen Server 本地房主）与 EnetTransport（远端 UDP 接入）：
//   - 管理握手（发送带本地 .tmj CRC32 的 ClientHello，接收 ServerWelcome / ServerReject）；
//   - 60Hz 发送含最近 3 帧冗余的 InputBundle 及可靠动作包 ReliableAction；
//   - 消费下行的 WorldSnapshot（驱动 EntityInterpolator 80ms 平滑插值）与 NetSimEventBatch；
//   - 将插值实体、权威游戏状态、子弹视觉段与 SimEvent 精准同步给 CS2DGame 与 CS2DClientView。
// ============================================================================
namespace PixelNet {

enum class ClientConnState : std::uint8_t {
    Disconnected = 0,
    Connecting,
    Handshaking,
    Connected,
    Rejected,
};

class ClientSession {
public:
    Skin::Outfit outfit{};
    std::array<std::uint8_t,2> uniforms{};
    Looks::Receiver appearance;
    ClientSession() = default;
    ~ClientSession() = default;

    ClientSession(const ClientSession&) = delete;
    ClientSession& operator=(const ClientSession&) = delete;

    /// 发起或绑定连接：
    /// 若 needTransportConnect=true，会调用 transport->Connect(host, port)；
    /// 若为已预先 Connect 的传输（或外层已连好），可传 false 仅发送 ClientHello。
    bool Connect(ITransport* transport, const std::string& host, std::uint16_t port,
                 const std::string& mapId, const std::string& mapFilePath,
                 const std::string& playerName, Team preferredTeam = Team::None,
                 bool needTransportConnect = true, std::string reconnectTicket = {});
    void Disconnect();

    void Poll(double nowSec);

    void SendInput(const InputCmd& rawCmd, float localActorX, float localActorY);
    const std::string& CoachOrder() const { return coachOrder_; }
    void SendBuy(const Presentation::BuyRequest& req, bool dropForTeam = false);
    std::optional<Presentation::BuyResult> TakeBuyAndDropResult() {
        auto result = buyAndDropResult_;
        buyAndDropResult_.reset();
        return result;
    }
    void SendRefund(const Presentation::BuyRequest& req);
    void SendSwitchWeapon(int slot, int grenadeIndex = -1);
    void SendCycleWeapon(int steps);
    void SendSelectGrenade(WeaponId id);
    void SendDropWeapon();
    void SendQuickSwitch();
    void SendToggleC4();
    void SendChooseTeam(Team team);
    void SendSetScopeLevel(int level);
    void SendReadyToggle(bool ready);
    void SendLobbyConfig(const std::string& roomName, const std::string& mapId,
                         bool botFill, std::uint8_t botCount, std::uint8_t botDifficulty,
                         bool useLlmCoach,
                         std::uint8_t ctBotCount = 255, std::uint8_t tBotCount = 255,
                         std::uint8_t scoreToWin = 0);
    void SendReturnToLobby();
    void SendStartMatch();
    void SendKickPlayer(ActorId targetActorId);
    void SendChatMessage(const std::string& text, bool teamOnly);
    void SendTacticalPing(Protocol::TacticalPingKind kind, float worldX, float worldY);

    /// 将最新权威与插值世界状态同步到客户端 CS2DGame 镜像并驱动音频/HUD 表现层。
    void ApplyToGame(CS2DGame& game, IAudioSink* audio, double nowSec, float dt,
                     const ActorInput* localInput = nullptr);

    struct ChatFeedItem {
        ActorId     senderId   = kInvalidActorId;
        Team        senderTeam = Team::None;
        bool        teamOnly   = false;
        std::string senderName;
        std::string text;
        double      receivedSec = 0.0;
    };
    struct TacticalPingItem {
        ActorId                  senderId   = kInvalidActorId;
        Team                     senderTeam = Team::None;
        Protocol::TacticalPingKind kind     = Protocol::TacticalPingKind::EnemySpotted;
        float                    x          = 0.0f;
        float                    y          = 0.0f;
        std::string              senderName;
        double                   receivedSec = 0.0;
        double                   expiresSec  = 0.0;
    };

    const std::deque<ChatFeedItem>& ChatMessages() const { return chatMessages_; }
    const std::vector<TacticalPingItem>& ActiveTacticalPings() const { return activePings_; }
    bool ConsumeNewTacticalPingSound() {
        const bool v = pendingPingSound_;
        pendingPingSound_ = false;
        return v;
    }
    bool InLobby() const { return roster_.inLobby; }
    bool HasRoster() const { return hasRoster_; }
    bool IsHost() const { return assignedActorId_ != kInvalidActorId && roster_.hostActorId == assignedActorId_; }

    ClientConnState State() const { return state_; }
    bool IsConnected() const { return state_ == ClientConnState::Connected; }
    ActorId AssignedActorId() const { return assignedActorId_; }
    const std::string& MapId() const { return welcome_.mapId; }
    std::uint8_t MatchModeRaw() const { return welcome_.matchMode; }
    const std::string& ReconnectTicket() const { return welcome_.reconnectTicket; }
    std::uint8_t ScoreToWin() const { return welcome_.scoreToWin; }
    std::uint32_t LastAckedInputSeq() const { return lastAckedSeq_; }
    float RttMs() const { return smoothedRttMs_; }
    float PacketLossPercent() const;
    float UploadKBps() const { return uploadKBps_; }
    float DownloadKBps() const { return downloadKBps_; }
    float ServerTickMs() const { return serverTickMs_; }
    float InterpDelayMs() const { return interpolator_.InterpDelay() * 1000.0f; }
    std::size_t BufferedSnapshots() const { return interpolator_.BufferedCount(); }
    std::uint32_t ReconcileCount() const { return reconcileCount_; }
    float LastCorrectionPx() const { return lastCorrectionPx_; }
    std::uint32_t OutOfOrderCount() const { return outOfOrderCount_; }
    const std::string& ErrorMessage() const { return errorMessage_; }
    bool ConsumePendingMapLoad() {
        const bool v = mapLoadPending_;
        mapLoadPending_ = false;
        return v;
    }

    EntityInterpolator& Interpolator() { return interpolator_; }
    const EntityInterpolator& Interpolator() const { return interpolator_; }
    const Protocol::RosterUpdate& Roster() const { return roster_; }
    PeerStats GetStats() const {
        return (transport_ && serverPeerId_ != kInvalidPeerId)
            ? transport_->GetPeerStats(serverPeerId_)
            : PeerStats{};
    }

private:
    struct PendingLocalInput {
        std::uint32_t seq = 0;
        InputCmd      cmd{};
        float         dt = 1.0f / 60.0f;
    };

    void ResetMatchBuffers();
    void SendClientHello();
    void SendReliableAction(const Protocol::ReliableAction& action);
    void HandlePacket(const NetEvent& ev, double nowSec);

    ITransport* transport_ = nullptr;
    PeerId serverPeerId_ = 1;
    ClientConnState state_ = ClientConnState::Disconnected;
    std::string desiredMapId_;
    std::uint32_t desiredMapCrc32_ = 0;
    std::string playerName_;
    std::string reconnectTicket_;
    Team preferredTeam_ = Team::None;
    std::string errorMessage_;

    Protocol::ServerWelcome welcome_{};
    ActorId assignedActorId_ = kInvalidActorId;
    bool mapLoadPending_ = false;
    bool helloSent_ = false;
    bool hasRoster_ = false;

    std::uint32_t nextInputSeq_ = 1;
    std::uint32_t clientTick_ = 0;
    std::uint32_t lastAckedSeq_ = 0;
    std::deque<Protocol::NetInputSample> recentInputs_;
    std::deque<PendingLocalInput> unackedInputs_;
    std::uint32_t lastReconciledServerTick_ = 0;
    bool          hasPredictedLocalPos_ = false;
    float         predLocalX_ = 0.0f;
    float         predLocalY_ = 0.0f;
    float         predLocalVx_ = 0.0f;
    float         predLocalVy_ = 0.0f;
    float         visualErrorX_ = 0.0f;
    float         visualErrorY_ = 0.0f;
    int           lastSentScopeLevel_ = -1;

    std::uint32_t nextPingSeq_ = 1;
    double        lastPingSentSec_ = -10.0;
    float         smoothedRttMs_ = 0.0f;
    bool          hasRttSample_ = false;
    float         serverTickMs_ = 0.0f;

    // PIX-55 诊断指标采集（零额外发包开销）
    double        lastBwSampleSec_ = -1.0;
    std::uint64_t lastBwBytesSent_ = 0;
    std::uint64_t lastBwBytesRecv_ = 0;
    float         uploadKBps_ = 0.0f;
    float         downloadKBps_ = 0.0f;
    std::uint32_t lastSnapshotServerTick_ = 0;
    std::deque<std::pair<std::uint32_t, std::uint32_t>> snapshotLossWindow_; // (received, lost)
    std::uint32_t snapshotWindowRecvSum_ = 0;
    std::uint32_t snapshotWindowLostSum_ = 0;
    float         snapshotLossPct_ = 0.0f;
    std::uint32_t outOfOrderCount_ = 0;
    std::uint32_t reconcileCount_ = 0;
    float         lastCorrectionPx_ = 0.0f;

    Protocol::RosterUpdate roster_{};
    EntityInterpolator interpolator_;
    std::optional<Presentation::BuyResult> buyAndDropResult_;
    std::string coachOrder_;
    std::vector<SimEvent> pendingEvents_;
    std::vector<Protocol::BulletImpactEvent> pendingBulletImpacts_;
    std::deque<ChatFeedItem> chatMessages_;
    std::vector<TacticalPingItem> activePings_;
    bool pendingPingSound_ = false;
    std::uint64_t clientVisualSeq_ = 1;
};

} // namespace PixelNet
