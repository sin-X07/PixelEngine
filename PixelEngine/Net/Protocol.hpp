#pragma once

#include "ByteStream.hpp"
#include "../CS2D/Weapons/Skin.hpp"
#include "../Core/MatchReport.hpp"
#include "ITransport.hpp"
#include "../Core/ActorTypes.hpp"
#include "../Core/InputCmd.hpp"
#include "../Core/PresentationContract.hpp"
#include "../Core/SimEvents.hpp"
#include "../Core/Types.hpp"
#include "../CS2D/Weapons/WeaponDef.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// ============================================================================
// PixelNet Protocol — 竞技级联机核心协议（PIX-46）
//
// 纯 C++17 值类型 + ByteWriter/ByteReader 显式小端编解码：
//   - 握手：ClientHello / ServerWelcome / ServerReject（强校验 ProtocolVersion + .tmj CRC32）
//   - 60Hz 上行输入：InputBundle（支持最近 3 帧冗余重发）
//   - 可靠指令：ReliableAction（购买/退款/切枪/丢枪/换阵营/准备/聊天/标点）
//   - 30Hz 下行快照：WorldSnapshot（含 lastAckInputSeq 与实体量化，10 人满局 ≤ 900B）
//   - 权威事件与弹道命中同步：NetSimEventBatch（开火事件本地弹道 + 权威命中点，不同步飞行子弹）
// ============================================================================
namespace PixelNet::Protocol {

inline constexpr std::uint16_t kProtocolVersion     = 5;
inline constexpr std::size_t kTicketChars = 32;
inline constexpr std::uint8_t  kTickRate            = 60;
inline constexpr std::uint8_t  kSnapshotRate        = 30;
inline constexpr std::size_t   kInputRedundancyMax  = 3;
inline constexpr std::size_t   kMaxWorldSnapshotBytes = 900;
inline constexpr std::size_t   kMaxPacketBytes        = 1200;
inline constexpr float         kDefaultInterpDelaySec = 0.080f;
inline constexpr std::uint32_t kMaxLagCompTicks       = 15u; // 250ms @ 60Hz 上限防高 Ping 滥用

enum class MsgType : std::uint8_t {
    ClientHello            = 1,
    ServerWelcome          = 2,
    ServerReject           = 3,
    InputBundle            = 4,
    ReliableAction         = 5,
    WorldSnapshot          = 6,
    NetSimEventBatch       = 7,
    RosterUpdate           = 8,
    PingPong               = 9,
    ChatBroadcast          = 10,
    TacticalPingBroadcast  = 11,
    CoachBroadcast         = 12,
    SkinDefinition         = 13,
    DressedSnapshot        = 14,
};

enum class RejectReason : std::uint8_t {
    ProtocolMismatch = 0,
    MapCrcMismatch   = 1,
    ServerFull       = 2,
    BadHandshake     = 3,
};

enum class ActionKind : std::uint8_t {
    Buy          = 0,
    Refund       = 1,
    SwitchWeapon = 2,
    DropWeapon   = 3,
    QuickSwitch  = 4,
    ToggleC4     = 5,
    ChooseTeam   = 6,
    ReadyToggle  = 7,
    Chat         = 8,
    TacticalPing = 9,
    SetScopeLevel = 10,
    CycleWeapon  = 11,
    SelectGrenade = 12,
    BuyAndDrop   = 13,
    LobbyConfig  = 14,
    StartMatch   = 15,
    KickPlayer   = 16,
    ReturnToLobby = 17,
};

enum class TacticalPingKind : std::uint8_t {
    EnemySpotted = 0, // 发现敌人
    Regroup      = 1, // 集合
    AttackPlant  = 2, // 进攻下包
    DefendRetake = 3, // 回防
};

/// 读取文件字节并计算 IEEE 802.3 CRC32（用于校验服务端与客户端 .tmj 地图一致性）。
bool ComputeFileCrc32(const std::string& filePath, std::uint32_t& outCrc32);

struct ClientHello {
    std::uint16_t protocolVersion = kProtocolVersion;
    std::uint32_t mapCrc32        = 0;
    std::string   mapId;
    std::string   playerName;
    Team          preferredTeam   = Team::None;
    std::string   reconnectTicket;
};

struct ServerWelcome {
    std::uint16_t protocolVersion = kProtocolVersion;
    ActorId       assignedActorId = kInvalidActorId;
    std::uint8_t  matchMode       = 2; // BombDefusal
    std::uint8_t  tickRate        = kTickRate;
    std::uint8_t  snapshotRate    = kSnapshotRate;
    std::uint8_t  scoreToWin      = 13;
    std::uint32_t serverTick      = 0;
    std::uint32_t mapCrc32        = 0;
    std::string   mapId;
    std::string   reconnectTicket;
};

struct ServerReject {
    RejectReason  reason                = RejectReason::BadHandshake;
    std::uint16_t serverProtocolVersion = kProtocolVersion;
    std::uint32_t expectedMapCrc32      = 0;
    std::string   message;
};

struct NetInputSample {
    std::uint32_t seq        = 0;
    std::uint32_t clientTick = 0;
    std::uint16_t buttons    = 0;
    std::uint16_t aimAngleQ  = 0;
    std::uint16_t aimDistQ   = 0;
};

struct InputBundle {
    std::uint32_t matchStartTick = 0;
    std::vector<NetInputSample> samples; // 按 seq 从旧到新，1..kInputRedundancyMax
};

/// 从标准化 InputCmd + 玩家世界位置构建紧凑网络输入采样（支持距离/角度量化）。
NetInputSample PackInputSample(const InputCmd& cmd, float actorX, float actorY);
/// 解包为标准化 InputCmd；若携带 RelativeAim 或无世界坐标，按 origin + angle/dist 还原准星世界点。
InputCmd UnpackInputSample(const NetInputSample& sample, ActorId actorId,
                           float actorX = 0.0f, float actorY = 0.0f);

struct ReliableAction {
    ActionKind               kind = ActionKind::Buy;
    Presentation::BuyRequest buyRequest{};
    std::int8_t              switchSlot    = -1;
    std::int8_t              grenadeIndex  = -1;
    Team                     team          = Team::None;
    bool                     ready         = false;
    bool                     teamOnly      = false;
    std::uint8_t             pingKind      = 0;
    ActorId                  targetActorId = kInvalidActorId;
    float                    pingX         = 0.0f;
    float                    pingY         = 0.0f;
    std::string              text;
    std::uint8_t scoreToWin = 0; // 0 = 保持现有赛制
    // LobbyConfig 专用字段（仅 kind == LobbyConfig 时编码）
    std::string              mapId;
    bool                     botFill       = true;
    std::uint8_t             botCount      = 9;
    std::uint8_t             ctBotCount    = 255; // 255=自动平衡；0..5=显式指定 CT 阵营 BOT 数
    std::uint8_t             tBotCount     = 255; // 255=自动平衡；0..5=显式指定 T 阵营 BOT 数
    std::uint8_t             botDifficulty = 1;
    bool                     useLlmCoach   = false;
};

struct ActorNetState {
    std::array<Skin::Ref,3> skins{};
    std::uint8_t uniform=0; // Optional presentation extension, excluded from the base protocol.
    ActorId       id = kInvalidActorId;
    bool          visible = true; // 服务端迷雾裁剪标记：false 表示不可见敌人（坐标与敏感态已脱敏）
    bool          active = false;
    bool          alive = false;
    bool          isHuman = false;
    bool          helmet = false;
    bool          hasDefuseKit = false;
    bool          reloading = false;
    bool          holdingC4 = false;
    bool          scoped = false;
    Team          team = Team::None;
    std::uint8_t  animState = 0;
    std::uint8_t  weaponSlot = 2;
    std::uint8_t  scopeLevel = 0;
    float         x = 0.0f;
    float         y = 0.0f;
    float         vx = 0.0f;
    float         vy = 0.0f;
    float         aimAngle = 0.0f;
    std::uint16_t health = 0;
    std::uint8_t  armor = 0;
    std::array<WeaponId, 3> weapons{WeaponId::None, WeaponId::None, WeaponId::Knife};
    WeaponId      activeGrenade = WeaponId::None;
    std::array<WeaponId, 4> grenades{WeaponId::None, WeaponId::None, WeaponId::None, WeaponId::None};
    std::uint8_t  grenadeSlot = 0;
    std::uint8_t  grenadeCount = 0;
    std::uint16_t ammo = 0;
    std::uint16_t reserve = 0;
    std::uint16_t money = 0;
    std::uint8_t  kills = 0;
    std::uint8_t  deaths = 0;
    std::uint8_t  flashU8 = 0;
    std::uint8_t  reloadProgressU8 = 0;
};

struct NetDecoy {
    float x = 0.0f;
    float y = 0.0f;
};

struct NetGrenade {
    WeaponId type = WeaponId::GrenadeHE;
    float    x = 0.0f;
    float    y = 0.0f;
    float    vx = 0.0f;
    float    vy = 0.0f;
    float    spin = 0.0f;
};

struct NetSmoke {
    float x = 0.0f;
    float y = 0.0f;
    float radius = 120.0f;
    float age = 0.0f;
    float life = 12.0f;
};

struct NetFire {
    float x = 0.0f;
    float y = 0.0f;
    float radius = 72.0f;
    float age = 0.0f;
    float life = 7.0f;
};

struct NetDrop {
    bool     defuseKit = false;
    bool     isGrenade = false;
    WeaponId weapon    = WeaponId::None;
    float    x         = 0.0f;
    float    y         = 0.0f;
    float    rot       = 0.0f;
    Skin::Ref skin;
};

struct WorldSnapshot {
    std::uint32_t serverTick       = 0;
    std::uint32_t lastAckInputSeq  = 0;
    std::uint8_t  roundPhase       = 0;
    std::uint8_t  roundNumber      = 1;
    MatchReport report; // only completed rounds for this recipient
    std::uint8_t  scoreT           = 0;
    std::uint8_t  scoreCT          = 0;
    Team          lastRoundWinner  = Team::None;
    bool          matchOver        = false;
    std::string   coachOrder;
    float         roundRemaining   = 0.0f;
    float         roundElapsed     = 0.0f;

    bool          bombPlanted      = false;
    bool          bombDropped      = false;
    bool          bombIntel        = false;
    ActorId       bombCarrierId    = kInvalidActorId;
    ActorId       activeDefuserId  = kInvalidActorId;
    float         bombTimer        = 0.0f;
    float         bombX            = 0.0f;
    float         bombY            = 0.0f;
    float         defuseProgress   = 0.0f;
    float         defuseRemaining  = 0.0f;
    float         plantProgress    = 0.0f;
    std::uint16_t visibleActorMask = 0xFFFFu;

    std::vector<ActorNetState> actors;
    std::vector<NetGrenade>    grenades;
    std::vector<NetSmoke>      smokes;
    std::vector<NetFire>       fires;
    std::vector<NetDrop>       drops;
    std::vector<NetDecoy>      decoys;
};

struct BulletImpactEvent {
    std::uint64_t segmentId = 0;
    WeaponId      weapon    = WeaponId::None;
    float         fromX     = 0.0f;
    float         fromY     = 0.0f;
    float         toX       = 0.0f;
    float         toY       = 0.0f;
    ActorId       hitActor  = kInvalidActorId;
    bool          impact    = false;
    std::uint8_t  smokeTravel = 0;
};

struct NetSimEventBatch {
    std::uint32_t                  serverTick = 0;
    std::vector<SimEvent>          events;
    std::vector<BulletImpactEvent> bulletImpacts;
};

struct RosterEntry {
    ActorId        id = kInvalidActorId;
    ControllerKind controller = ControllerKind::Empty;
    Team           team = Team::None;
    std::string    name;
    bool           ready = false;
    bool           isHost = false;
    std::uint16_t  pingMs = 0;
};

struct RosterUpdate {
    std::uint32_t matchStartTick = 0;
    std::uint8_t scoreToWin = 13;
    std::vector<RosterEntry> entries;
    bool          inLobby       = false;
    ActorId       hostActorId   = kInvalidActorId;
    std::string   roomName;
    std::string   mapId;
    bool          botFill       = true;
    std::uint8_t  botCount      = 9;
    std::uint8_t  ctBotCount    = 0;
    std::uint8_t  tBotCount     = 0;
    std::uint8_t  botDifficulty = 1;
    bool          useLlmCoach   = false;
};

struct ChatBroadcast {
    ActorId     senderId   = kInvalidActorId;
    Team        senderTeam = Team::None;
    bool        teamOnly   = false;
    std::string senderName;
    std::string text;
};

struct TacticalPingBroadcast {
    ActorId          senderId   = kInvalidActorId;
    Team             senderTeam = Team::None;
    TacticalPingKind kind       = TacticalPingKind::EnemySpotted;
    float            x          = 0.0f;
    float            y          = 0.0f;
    std::string      senderName;
};

struct CoachBroadcast {
    Team        team  = Team::None;
    bool        isLlm = false;
    std::string style;
    std::string text;
};

struct PingPong {
    bool          isPong          = false;
    std::uint32_t seq             = 0;
    std::uint32_t clientTimestamp = 0;
    std::uint32_t serverTick      = 0;
    std::uint16_t serverTickUs    = 0;
};

bool PeekMsgType(const std::vector<std::uint8_t>& packet, MsgType& outType);

std::vector<std::uint8_t> EncodeClientHello(const ClientHello& msg);
bool DecodeClientHello(const std::vector<std::uint8_t>& packet, ClientHello& out);

std::vector<std::uint8_t> EncodeServerWelcome(const ServerWelcome& msg);
bool DecodeServerWelcome(const std::vector<std::uint8_t>& packet, ServerWelcome& out);

std::vector<std::uint8_t> EncodeServerReject(const ServerReject& msg);
bool DecodeServerReject(const std::vector<std::uint8_t>& packet, ServerReject& out);

std::vector<std::uint8_t> EncodeInputBundle(const InputBundle& msg);
bool DecodeInputBundle(const std::vector<std::uint8_t>& packet, InputBundle& out);

std::vector<std::uint8_t> EncodeReliableAction(const ReliableAction& msg);
bool DecodeReliableAction(const std::vector<std::uint8_t>& packet, ReliableAction& out);

std::vector<std::uint8_t> EncodeWorldSnapshot(const WorldSnapshot& msg);
bool DecodeWorldSnapshot(const std::vector<std::uint8_t>& packet, WorldSnapshot& out);

std::vector<std::uint8_t> EncodeNetSimEventBatch(const NetSimEventBatch& msg);
bool DecodeNetSimEventBatch(const std::vector<std::uint8_t>& packet, NetSimEventBatch& out);

std::vector<std::uint8_t> EncodeRosterUpdate(const RosterUpdate& msg);
bool DecodeRosterUpdate(const std::vector<std::uint8_t>& packet, RosterUpdate& out);

std::vector<std::uint8_t> EncodePingPong(const PingPong& msg);
bool DecodePingPong(const std::vector<std::uint8_t>& packet, PingPong& out);

std::vector<std::uint8_t> EncodeChatBroadcast(const ChatBroadcast& msg);
bool DecodeChatBroadcast(const std::vector<std::uint8_t>& packet, ChatBroadcast& out);

std::vector<std::uint8_t> EncodeTacticalPingBroadcast(const TacticalPingBroadcast& msg);
bool DecodeTacticalPingBroadcast(const std::vector<std::uint8_t>& packet, TacticalPingBroadcast& out);

std::vector<std::uint8_t> EncodeCoachBroadcast(const CoachBroadcast& msg);
bool DecodeCoachBroadcast(const std::vector<std::uint8_t>& packet, CoachBroadcast& out);

} // namespace PixelNet::Protocol
