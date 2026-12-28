#include "Protocol.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace PixelNet::Protocol {

namespace {

constexpr float kCoordScale   = 4.0f;     // 0.25 px 精度，u16 最大表示 16383.75 px
constexpr float kCoordInv     = 0.25f;
constexpr float kVelScale     = 2.0f;     // 0.5 px/s 精度，i16 最大 ±16383.5 px/s
constexpr float kVelInv       = 0.5f;
constexpr float kAimDistMax   = 4095.0f;
constexpr float kCentiSec     = 100.0f;
constexpr float kDeciSec      = 10.0f;
constexpr float kTwoPiF       = 6.28318530717958647692f;

std::uint16_t PackCoordU16(float v) {
    if (!std::isfinite(v) || v <= 0.0f) return 0;
    const long q = std::lround(static_cast<double>(v) * kCoordScale);
    return static_cast<std::uint16_t>(std::clamp<long>(q, 0, 65535));
}

float UnpackCoordU16(std::uint16_t q) {
    return static_cast<float>(q) * kCoordInv;
}

std::int16_t PackVelI16(float v) {
    if (!std::isfinite(v)) return 0;
    const long q = std::lround(static_cast<double>(v) * kVelScale);
    return static_cast<std::int16_t>(std::clamp<long>(q, -32768, 32767));
}

float UnpackVelI16(std::int16_t q) {
    return static_cast<float>(q) * kVelInv;
}

std::uint16_t PackCentiSecU16(float sec) {
    if (!std::isfinite(sec) || sec <= 0.0f) return 0;
    const long q = std::lround(static_cast<double>(sec) * kCentiSec);
    return static_cast<std::uint16_t>(std::clamp<long>(q, 0, 65535));
}

float UnpackCentiSecU16(std::uint16_t q) {
    return static_cast<float>(q) / kCentiSec;
}

std::uint8_t PackDeciSecU8(float sec) {
    if (!std::isfinite(sec) || sec <= 0.0f) return 0;
    const long q = std::lround(static_cast<double>(sec) * kDeciSec);
    return static_cast<std::uint8_t>(std::clamp<long>(q, 0, 255));
}

float UnpackDeciSecU8(std::uint8_t q) {
    return static_cast<float>(q) / kDeciSec;
}

std::uint8_t PackNormU8(float v) {
    if (!std::isfinite(v)) return 0;
    const long q = std::lround(std::clamp(static_cast<double>(v), 0.0, 1.0) * 255.0);
    return static_cast<std::uint8_t>(std::clamp<long>(q, 0, 255));
}

float UnpackNormU8(std::uint8_t q) {
    return static_cast<float>(q) / 255.0f;
}

std::uint8_t PackSpinU8(float deg) {
    if (!std::isfinite(deg)) return 0;
    float wrapped = std::fmod(deg, 360.0f);
    if (wrapped < 0.0f) wrapped += 360.0f;
    return static_cast<std::uint8_t>(std::lround(wrapped / 360.0f * 255.0f) & 0xFF);
}

float UnpackSpinU8(std::uint8_t q) {
    return static_cast<float>(q) * (360.0f / 255.0f);
}

std::int8_t PackActorIdI8(ActorId id) {
    if (id < 0 || id > 127) return -1;
    return static_cast<std::int8_t>(id);
}

ActorId UnpackActorIdI8(std::int8_t raw) {
    return raw < 0 ? kInvalidActorId : static_cast<ActorId>(raw);
}

bool BeginPacketDecode(const std::vector<std::uint8_t>& packet, MsgType expected, ByteReader& r) {
    const std::uint8_t raw = r.ReadU8();
    return r.Ok() && raw == static_cast<std::uint8_t>(expected) && packet.size() <= kMaxPacketBytes;
}

} // namespace

bool ComputeFileCrc32(const std::string& filePath, std::uint32_t& outCrc32) {
    outCrc32 = 0u;
    if (filePath.empty()) return false;
    std::FILE* f = std::fopen(filePath.c_str(), "rb");
    if (!f) return false;

    std::vector<std::uint8_t> bytes;
    std::uint8_t buf[4096]{};
    while (true) {
        const std::size_t n = std::fread(buf, 1, sizeof(buf), f);
        for (std::size_t i = 0; i < n; ++i) {
            // 规范化跨平台文本换行（Windows CRLF vs macOS/Linux LF），确保同一地图在双端 CRC32 完全一致
            if (buf[i] != '\r') {
                bytes.push_back(buf[i]);
            }
        }
        if (n < sizeof(buf)) break;
    }
    const bool readErr = std::ferror(f) != 0;
    std::fclose(f);
    if (readErr || bytes.empty()) return false;

    outCrc32 = ComputeCrc32(bytes.data(), bytes.size());
    return true;
}

bool PeekMsgType(const std::vector<std::uint8_t>& packet, MsgType& outType) {
    if (packet.empty()) return false;
    const std::uint8_t raw = packet[0];
    if (raw < static_cast<std::uint8_t>(MsgType::ClientHello) ||
        raw > static_cast<std::uint8_t>(MsgType::DressedSnapshot)) {
        return false;
    }
    const std::size_t maxLen = (raw == static_cast<std::uint8_t>(MsgType::NetSimEventBatch))
        ? (kMaxPacketBytes * 4)
        : kMaxPacketBytes;
    if (packet.size() > maxLen) return false;
    outType = static_cast<MsgType>(raw);
    return true;
}

NetInputSample PackInputSample(const InputCmd& cmd, float actorX, float actorY) {
    NetInputSample out;
    out.seq = cmd.seq;
    out.clientTick = cmd.tick;
    out.buttons = cmd.buttons;
    float dx = cmd.aimX;
    float dy = cmd.aimY;
    if (!cmd.Has(InputButton::RelativeAim)) {
        dx -= actorX;
        dy -= actorY;
    }
    const float angle = (dx != 0.0f || dy != 0.0f) ? std::atan2(dy, dx) : 0.0f;
    const float dist = std::hypot(dx, dy);
    out.aimAngleQ = QuantizeAngleU16(angle);
    out.aimDistQ  = QuantizeRangeU16(dist, 0.0f, kAimDistMax);
    return out;
}

InputCmd UnpackInputSample(const NetInputSample& sample, ActorId actorId,
                           float actorX, float actorY) {
    InputCmd cmd;
    cmd.actorId = actorId;
    cmd.seq = sample.seq;
    cmd.tick = sample.clientTick;
    cmd.buttons = sample.buttons;
    const float angle = DequantizeAngleU16(sample.aimAngleQ);
    const float dist  = DequantizeRangeU16(sample.aimDistQ, 0.0f, kAimDistMax);
    const float dx = std::cos(angle) * dist;
    const float dy = std::sin(angle) * dist;
    cmd.hasAimWorld = true;
    if (cmd.Has(InputButton::RelativeAim)) {
        cmd.aimX = dx;
        cmd.aimY = dy;
    } else {
        cmd.aimX = actorX + dx;
        cmd.aimY = actorY + dy;
    }
    return cmd;
}

// ============================================================================
// 握手协议
// ============================================================================

std::vector<std::uint8_t> EncodeClientHello(const ClientHello& msg) {
    ByteWriter w(kMaxPacketBytes);
    w.WriteU8(static_cast<std::uint8_t>(MsgType::ClientHello));
    w.WriteU16(msg.protocolVersion);
    w.WriteU32(msg.mapCrc32);
    w.WriteString(msg.mapId, 64);
    w.WriteString(msg.playerName, 64);
    w.WriteU8(static_cast<std::uint8_t>(msg.preferredTeam));
    w.WriteString(msg.reconnectTicket, kTicketChars);
    return w.TakeBuffer();
}

bool DecodeClientHello(const std::vector<std::uint8_t>& packet, ClientHello& out) {
    ByteReader r(packet);
    if (!BeginPacketDecode(packet, MsgType::ClientHello, r)) return false;
    out.protocolVersion = r.ReadU16();
    out.mapCrc32 = r.ReadU32();
    out.mapId = r.ReadString(64);
    out.playerName = r.ReadString(64);
    const std::uint8_t t = r.ReadU8();
    // Accept a legacy hello only to return an explicit version mismatch.
    if (out.protocolVersion == kProtocolVersion || !r.AtEnd())
        out.reconnectTicket = r.ReadString(kTicketChars);
    else out.reconnectTicket.clear();
    if (!out.reconnectTicket.empty() && out.reconnectTicket.size() != kTicketChars) return false;
    if (!r.Ok() || !r.AtEnd() || t > static_cast<std::uint8_t>(Team::CT)) return false;
    out.preferredTeam = static_cast<Team>(t);
    return true;
}

std::vector<std::uint8_t> EncodeServerWelcome(const ServerWelcome& msg) {
    ByteWriter w(kMaxPacketBytes);
    w.WriteU8(static_cast<std::uint8_t>(MsgType::ServerWelcome));
    w.WriteU16(msg.protocolVersion);
    w.WriteI8(PackActorIdI8(msg.assignedActorId));
    w.WriteU8(msg.matchMode);
    w.WriteU8(msg.tickRate);
    w.WriteU8(msg.snapshotRate);
    w.WriteU8(msg.scoreToWin);
    w.WriteU32(msg.serverTick);
    w.WriteU32(msg.mapCrc32);
    w.WriteString(msg.mapId, 64);
    w.WriteString(msg.reconnectTicket, kTicketChars);
    return w.TakeBuffer();
}

bool DecodeServerWelcome(const std::vector<std::uint8_t>& packet, ServerWelcome& out) {
    ByteReader r(packet);
    if (!BeginPacketDecode(packet, MsgType::ServerWelcome, r)) return false;
    out.protocolVersion = r.ReadU16();
    out.assignedActorId = UnpackActorIdI8(r.ReadI8());
    out.matchMode = r.ReadU8();
    out.tickRate = r.ReadU8();
    out.snapshotRate = r.ReadU8();
    out.scoreToWin = r.ReadU8();
    out.serverTick = r.ReadU32();
    out.mapCrc32 = r.ReadU32();
    out.mapId = r.ReadString(64);
    out.reconnectTicket = r.ReadString(kTicketChars);
    if (!out.reconnectTicket.empty() && out.reconnectTicket.size() != kTicketChars) return false;
    return r.Ok() && r.AtEnd();
}

std::vector<std::uint8_t> EncodeServerReject(const ServerReject& msg) {
    ByteWriter w(kMaxPacketBytes);
    w.WriteU8(static_cast<std::uint8_t>(MsgType::ServerReject));
    w.WriteU8(static_cast<std::uint8_t>(msg.reason));
    w.WriteU16(msg.serverProtocolVersion);
    w.WriteU32(msg.expectedMapCrc32);
    w.WriteString(msg.message, 256);
    return w.TakeBuffer();
}

bool DecodeServerReject(const std::vector<std::uint8_t>& packet, ServerReject& out) {
    ByteReader r(packet);
    if (!BeginPacketDecode(packet, MsgType::ServerReject, r)) return false;
    const std::uint8_t reason = r.ReadU8();
    out.serverProtocolVersion = r.ReadU16();
    out.expectedMapCrc32 = r.ReadU32();
    out.message = r.ReadString(256);
    if (!r.Ok() || !r.AtEnd() || reason > static_cast<std::uint8_t>(RejectReason::BadHandshake)) {
        return false;
    }
    out.reason = static_cast<RejectReason>(reason);
    return true;
}

// ============================================================================
// 60Hz 上行输入包 & 可靠指令包
// ============================================================================

std::vector<std::uint8_t> EncodeInputBundle(const InputBundle& msg) {
    const std::size_t count = std::min(msg.samples.size(), kInputRedundancyMax);
    ByteWriter w(kMaxPacketBytes);
    w.WriteU8(static_cast<std::uint8_t>(MsgType::InputBundle));
    w.WriteU32(msg.matchStartTick);
    w.WriteU8(static_cast<std::uint8_t>(count));
    for (std::size_t i = 0; i < count; ++i) {
        const auto& s = msg.samples[i];
        w.WriteU32(s.seq);
        w.WriteU32(s.clientTick);
        w.WriteU16(s.buttons);
        w.WriteU16(s.aimAngleQ);
        w.WriteU16(s.aimDistQ);
    }
    return w.TakeBuffer();
}

bool DecodeInputBundle(const std::vector<std::uint8_t>& packet, InputBundle& out) {
    ByteReader r(packet);
    if (!BeginPacketDecode(packet, MsgType::InputBundle, r)) return false;
    out.matchStartTick = r.ReadU32();
    const std::uint8_t count = r.ReadU8();
    if (!r.Ok() || count == 0 || count > kInputRedundancyMax) return false;
    out.samples.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        auto& s = out.samples[i];
        s.seq = r.ReadU32();
        s.clientTick = r.ReadU32();
        s.buttons = r.ReadU16();
        s.aimAngleQ = r.ReadU16();
        s.aimDistQ = r.ReadU16();
    }
    return r.Ok() && r.AtEnd();
}

std::vector<std::uint8_t> EncodeReliableAction(const ReliableAction& msg) {
    ByteWriter w(kMaxPacketBytes);
    w.WriteU8(static_cast<std::uint8_t>(MsgType::ReliableAction));
    w.WriteU8(static_cast<std::uint8_t>(msg.kind));
    w.WriteU8(static_cast<std::uint8_t>(msg.buyRequest.kind));
    w.WriteU8(static_cast<std::uint8_t>(msg.buyRequest.weapon));
    w.WriteI8(static_cast<std::int8_t>(std::clamp(msg.buyRequest.armorTier, 0, 2)));
    w.WriteI8(msg.switchSlot);
    w.WriteI8(msg.grenadeIndex);
    w.WriteU8(static_cast<std::uint8_t>(msg.team));
    w.WriteBool(msg.ready);
    w.WriteBool(msg.teamOnly);
    w.WriteU8(msg.pingKind);
    w.WriteI8(PackActorIdI8(msg.targetActorId));
    w.WriteU16(PackCoordU16(msg.pingX));
    w.WriteU16(PackCoordU16(msg.pingY));
    w.WriteString(msg.text, 200);
    if (msg.kind == ActionKind::LobbyConfig) {
        w.WriteU8(msg.scoreToWin);
        w.WriteString(msg.mapId, 48);
        w.WriteBool(msg.botFill);
        w.WriteU8(msg.botCount);
        w.WriteU8(msg.ctBotCount);
        w.WriteU8(msg.tBotCount);
        w.WriteU8(msg.botDifficulty);
        w.WriteBool(msg.useLlmCoach);
    }
    return w.TakeBuffer();
}

bool DecodeReliableAction(const std::vector<std::uint8_t>& packet, ReliableAction& out) {
    ByteReader r(packet);
    if (!BeginPacketDecode(packet, MsgType::ReliableAction, r)) return false;
    const std::uint8_t kind = r.ReadU8();
    const std::uint8_t buyKind = r.ReadU8();
    const std::uint8_t buyWeapon = r.ReadU8();
    const std::int8_t  armorTier = r.ReadI8();
    out.switchSlot = r.ReadI8();
    out.grenadeIndex = r.ReadI8();
    const std::uint8_t teamRaw = r.ReadU8();
    out.ready = r.ReadBool();
    out.teamOnly = r.ReadBool();
    out.pingKind = r.ReadU8();
    out.targetActorId = UnpackActorIdI8(r.ReadI8());
    out.pingX = UnpackCoordU16(r.ReadU16());
    out.pingY = UnpackCoordU16(r.ReadU16());
    out.text = r.ReadString(200);
    if (kind == static_cast<std::uint8_t>(ActionKind::LobbyConfig)) {
        out.scoreToWin = r.ReadU8();
        out.mapId = r.ReadString(48);
        out.botFill = r.ReadBool();
        out.botCount = r.ReadU8();
        out.ctBotCount = r.ReadU8();
        out.tBotCount = r.ReadU8();
        out.botDifficulty = r.ReadU8();
        out.useLlmCoach = r.ReadBool();
    } else {
        out.scoreToWin = 0;
        out.mapId.clear();
        out.botFill = true;
        out.botCount = 9;
        out.ctBotCount = 255;
        out.tBotCount = 255;
        out.botDifficulty = 1;
        out.useLlmCoach = false;
    }

    if (!r.Ok() || !r.AtEnd()) return false;
    if (kind > static_cast<std::uint8_t>(ActionKind::ReturnToLobby)) return false;
    if (buyKind > static_cast<std::uint8_t>(Presentation::BuyKind::DefuseKit)) return false;
    if (teamRaw > static_cast<std::uint8_t>(Team::CT)) return false;

    out.kind = static_cast<ActionKind>(kind);
    out.buyRequest.kind = static_cast<Presentation::BuyKind>(buyKind);
    out.buyRequest.weapon = (buyWeapon < static_cast<std::uint8_t>(WeaponId::Count))
        ? static_cast<WeaponId>(buyWeapon)
        : WeaponId::None;
    out.buyRequest.armorTier = static_cast<int>(armorTier);
    out.team = static_cast<Team>(teamRaw);
    return true;
}

// ============================================================================
// 30Hz 下行快照（<= 900B 紧致编码）
// ============================================================================

std::vector<std::uint8_t> EncodeWorldSnapshot(const WorldSnapshot& msg) {
    ByteWriter w(kMaxWorldSnapshotBytes);
    w.WriteU8(static_cast<std::uint8_t>(MsgType::WorldSnapshot));
    w.WriteU32(msg.serverTick);
    w.WriteU32(msg.lastAckInputSeq);
    w.WriteU8(msg.roundPhase);
    w.WriteU8(msg.roundNumber);
    const auto& report = msg.report;
    const auto& cash = report.last;
    const auto count = std::min<size_t>(report.timeline.size(), 32);
    w.WriteU8(static_cast<uint8_t>(count));
    if (count) {
        for (int v : {report.assists, report.damage, report.headshots, report.plants, report.defuses,
                      report.clutches, cash.result, cash.kills, cash.objective, cash.capped, cash.next})
            w.WriteU16(static_cast<uint16_t>(std::clamp(v, 0, 65535)));
        w.WriteU8(static_cast<uint8_t>(cash.reset));
        for (size_t i = 0; i < count; ++i) {
            const auto& entry = report.timeline[i];
            w.WriteU8(static_cast<uint8_t>(entry.number));
            w.WriteU8(static_cast<uint8_t>(entry.reason) | (entry.won ? 8 : 0) | (entry.ct ? 16 : 0));
        }
    }
    w.WriteU8(msg.scoreT);
    w.WriteU8(msg.scoreCT);

    const std::uint8_t roundFlags =
        (static_cast<std::uint8_t>(msg.lastRoundWinner) & 0x03u) |
        (msg.matchOver ? 0x04u : 0x00u);
    w.WriteU8(roundFlags);
    w.WriteU16(PackCentiSecU16(msg.roundRemaining));
    w.WriteU16(PackCentiSecU16(msg.roundElapsed));
    w.WriteString(msg.coachOrder, 96);

    const std::uint8_t bombFlags =
        (msg.bombPlanted ? 0x01u : 0x00u) |
        (msg.bombDropped ? 0x02u : 0x00u) |
        (msg.bombIntel   ? 0x04u : 0x00u);
    w.WriteU8(bombFlags);
    w.WriteI8(PackActorIdI8(msg.bombCarrierId));
    w.WriteI8(PackActorIdI8(msg.activeDefuserId));
    w.WriteU16(PackCentiSecU16(msg.bombTimer));
    w.WriteU16(PackCoordU16(msg.bombX));
    w.WriteU16(PackCoordU16(msg.bombY));
    w.WriteU8(PackNormU8(msg.defuseProgress));
    w.WriteU16(PackCentiSecU16(msg.defuseRemaining));
    w.WriteU8(PackNormU8(msg.plantProgress));

    const std::size_t actorCount = std::min<std::size_t>(msg.actors.size(), 16);
    std::uint16_t visibleMask = 0;
    for (std::size_t i = 0; i < actorCount; ++i) {
        if (msg.actors[i].visible) {
            visibleMask |= static_cast<std::uint16_t>(1u << i);
        }
    }
    w.WriteU16(visibleMask);
    w.WriteU8(static_cast<std::uint8_t>(actorCount));
    for (std::size_t i = 0; i < actorCount; ++i) {
        const auto& a = msg.actors[i];
        const bool vis = a.visible;
        w.WriteI8(PackActorIdI8(a.id));
        const std::uint16_t encScope = !vis ? 0u
            : ((a.scopeLevel > 0)
                ? std::min<std::uint16_t>(a.scopeLevel, 2u)
                : (a.scoped ? 1u : 0u));
        const std::uint16_t flags =
            (a.active                ? 0x0001u : 0u) |
            (a.alive                 ? 0x0002u : 0u) |
            (a.isHuman               ? 0x0004u : 0u) |
            ((vis && a.helmet)       ? 0x0008u : 0u) |
            ((vis && a.hasDefuseKit) ? 0x0010u : 0u) |
            ((vis && a.reloading)    ? 0x0020u : 0u) |
            ((vis && a.holdingC4)    ? 0x0040u : 0u) |
            ((static_cast<std::uint16_t>(a.team) & 0x03u) << 7) |
            (((vis ? static_cast<std::uint16_t>(a.animState) : 0u) & 0x03u) << 9) |
            (((vis ? static_cast<std::uint16_t>(a.weaponSlot) : 2u) & 0x07u) << 11) |
            ((encScope & 0x03u) << 14);
        w.WriteU16(flags);
        w.WriteU16(PackCoordU16(vis ? a.x : 0.0f));
        w.WriteU16(PackCoordU16(vis ? a.y : 0.0f));
        w.WriteI16(PackVelI16(vis ? a.vx : 0.0f));
        w.WriteI16(PackVelI16(vis ? a.vy : 0.0f));
        w.WriteU16(QuantizeAngleU16(vis ? a.aimAngle : 0.0f));
        w.WriteU16(vis ? a.health : 0u);
        w.WriteU8(vis ? a.armor : 0u);
        for (int slot = 0; slot < 3; ++slot) {
            const WeaponId wid = vis ? a.weapons[slot]
                : (slot == 2 ? WeaponId::Knife : WeaponId::None);
            w.WriteU8(static_cast<std::uint8_t>(wid));
        }
        const std::uint8_t gCount = vis ? std::min<std::uint8_t>(a.grenadeCount, 4) : 0u;
        const std::uint8_t gSlot  = vis ? std::min<std::uint8_t>(a.grenadeSlot, 3) : 0u;
        const std::uint8_t gMeta = static_cast<std::uint8_t>((gCount & 0x0Fu) | ((gSlot & 0x0Fu) << 4));
        w.WriteU8(gMeta);
        for (std::uint8_t gi = 0; gi < gCount; ++gi) {
            WeaponId gid = a.grenades[gi];
            if (gid == WeaponId::None && gi == 0) gid = a.activeGrenade;
            w.WriteU8(static_cast<std::uint8_t>(gid));
        }
        w.WriteU16(vis ? a.ammo : 0u);
        w.WriteU16(vis ? a.reserve : 0u);
        w.WriteU16(vis ? a.money : 0u);
        w.WriteU8(a.kills);
        w.WriteU8(a.deaths);
        w.WriteU8(vis ? a.flashU8 : 0u);
        w.WriteU8(vis ? a.reloadProgressU8 : 0u);
    }

    // 按剩余字节预算安全裁剪动态物体，确保极端团战也绝不突破 kMaxWorldSnapshotBytes 导致截断残包
    // 尾部 5 个计数段本身占 5 字节（grenades/smokes/fires/drops/decoys 各 1 字节）
    auto fitCount = [&](std::size_t desired, std::size_t maxCap, std::size_t elemBytes, std::size_t trailingHeaders) -> std::size_t {
        const std::size_t used = w.Size();
        const std::size_t overhead = 1 + trailingHeaders;
        if (used + overhead >= kMaxWorldSnapshotBytes) return 0;
        const std::size_t avail = kMaxWorldSnapshotBytes - used - overhead;
        return std::min({desired, maxCap, avail / elemBytes});
    };

    const std::size_t gCount = fitCount(msg.grenades.size(), 12, 10, 4);
    w.WriteU8(static_cast<std::uint8_t>(gCount));
    for (std::size_t i = 0; i < gCount; ++i) {
        const auto& g = msg.grenades[i];
        w.WriteU8(static_cast<std::uint8_t>(g.type));
        w.WriteU16(PackCoordU16(g.x));
        w.WriteU16(PackCoordU16(g.y));
        w.WriteI16(PackVelI16(g.vx));
        w.WriteI16(PackVelI16(g.vy));
        w.WriteU8(PackSpinU8(g.spin));
    }

    const std::size_t sCount = fitCount(msg.smokes.size(), 8, 7, 3);
    w.WriteU8(static_cast<std::uint8_t>(sCount));
    for (std::size_t i = 0; i < sCount; ++i) {
        const auto& s = msg.smokes[i];
        w.WriteU16(PackCoordU16(s.x));
        w.WriteU16(PackCoordU16(s.y));
        w.WriteU8(static_cast<std::uint8_t>(std::clamp(std::lround(s.radius * 0.5f), 0l, 255l)));
        w.WriteU8(PackDeciSecU8(s.age));
        w.WriteU8(PackDeciSecU8(s.life));
    }

    const std::size_t fCount = fitCount(msg.fires.size(), 8, 7, 2);
    w.WriteU8(static_cast<std::uint8_t>(fCount));
    for (std::size_t i = 0; i < fCount; ++i) {
        const auto& f = msg.fires[i];
        w.WriteU16(PackCoordU16(f.x));
        w.WriteU16(PackCoordU16(f.y));
        w.WriteU8(static_cast<std::uint8_t>(std::clamp(std::lround(f.radius * 0.5f), 0l, 255l)));
        w.WriteU8(PackDeciSecU8(f.age));
        w.WriteU8(PackDeciSecU8(f.life));
    }

    const std::size_t dCount = fitCount(msg.drops.size(), 16, 7, 1);
    w.WriteU8(static_cast<std::uint8_t>(dCount));
    for (std::size_t i = 0; i < dCount; ++i) {
        const auto& d = msg.drops[i];
        const std::uint8_t dFlags = (d.defuseKit ? 0x01u : 0u) | (d.isGrenade ? 0x02u : 0u);
        w.WriteU8(dFlags);
        w.WriteU8(static_cast<std::uint8_t>(d.weapon));
        w.WriteU16(PackCoordU16(d.x));
        w.WriteU16(PackCoordU16(d.y));
        w.WriteU8(PackSpinU8(d.rot));
    }

    const std::size_t decCount = fitCount(msg.decoys.size(), 8, 4, 0);
    w.WriteU8(static_cast<std::uint8_t>(decCount));
    for (std::size_t i = 0; i < decCount; ++i) {
        w.WriteU16(PackCoordU16(msg.decoys[i].x));
        w.WriteU16(PackCoordU16(msg.decoys[i].y));
    }

    if (!w.Ok()) return {};
    return w.TakeBuffer();
}

bool DecodeWorldSnapshot(const std::vector<std::uint8_t>& packet, WorldSnapshot& out) {
    ByteReader r(packet);
    if (!BeginPacketDecode(packet, MsgType::WorldSnapshot, r)) return false;

    out.serverTick = r.ReadU32();
    out.lastAckInputSeq = r.ReadU32();
    out.roundPhase = r.ReadU8();
    out.roundNumber = r.ReadU8();
    auto& report = out.report;
    report = {};
    const auto count = r.ReadU8();
    if (count > 32) return false;
    if (count) {
        auto& cash = report.last;
        for (int* v : {&report.assists, &report.damage, &report.headshots, &report.plants, &report.defuses,
                       &report.clutches, &cash.result, &cash.kills, &cash.objective, &cash.capped, &cash.next})
            *v = r.ReadU16();
        const auto reset = r.ReadU8();
        if (reset > Earnings::Finished) return false;
        cash.reset = static_cast<Earnings::Reset>(reset);
        for (int i = 0; i < count; ++i) {
            const auto n = r.ReadU8(), flags = r.ReadU8();
            if (n == 0 || flags >= 32 || (flags & 7) > static_cast<int>(Verdict::Draw)) return false;
            report.timeline.push_back({n, static_cast<Verdict>(flags & 7), bool(flags & 8), bool(flags & 16)});
        }
    }
    out.scoreT = r.ReadU8();
    out.scoreCT = r.ReadU8();

    const std::uint8_t roundFlags = r.ReadU8();
    const std::uint8_t winRaw = roundFlags & 0x03u;
    if (winRaw > static_cast<std::uint8_t>(Team::CT)) return false;
    out.lastRoundWinner = static_cast<Team>(winRaw);
    out.matchOver = (roundFlags & 0x04u) != 0;
    out.roundRemaining = UnpackCentiSecU16(r.ReadU16());
    out.roundElapsed = UnpackCentiSecU16(r.ReadU16());
    out.coachOrder = r.ReadString(96);

    const std::uint8_t bombFlags = r.ReadU8();
    out.bombPlanted = (bombFlags & 0x01u) != 0;
    out.bombDropped = (bombFlags & 0x02u) != 0;
    out.bombIntel   = (bombFlags & 0x04u) != 0;
    out.bombCarrierId = UnpackActorIdI8(r.ReadI8());
    out.activeDefuserId = UnpackActorIdI8(r.ReadI8());
    out.bombTimer = UnpackCentiSecU16(r.ReadU16());
    out.bombX = UnpackCoordU16(r.ReadU16());
    out.bombY = UnpackCoordU16(r.ReadU16());
    out.defuseProgress  = UnpackNormU8(r.ReadU8());
    out.defuseRemaining = UnpackCentiSecU16(r.ReadU16());
    out.plantProgress   = UnpackNormU8(r.ReadU8());

    out.visibleActorMask = r.ReadU16();
    const std::uint8_t actorCount = r.ReadU8();
    if (!r.Ok() || actorCount > 16) return false;
    out.actors.resize(actorCount);
    for (std::size_t i = 0; i < actorCount; ++i) {
        auto& a = out.actors[i];
        a.uniform = 0;
        a.skins = {};
        a.id = UnpackActorIdI8(r.ReadI8());
        a.visible = ((out.visibleActorMask & static_cast<std::uint16_t>(1u << i)) != 0);
        const std::uint16_t flags = r.ReadU16();
        a.active       = (flags & 0x0001u) != 0;
        a.alive        = (flags & 0x0002u) != 0;
        a.isHuman      = (flags & 0x0004u) != 0;
        a.helmet       = (flags & 0x0008u) != 0;
        a.hasDefuseKit = (flags & 0x0010u) != 0;
        a.reloading    = (flags & 0x0020u) != 0;
        a.holdingC4    = (flags & 0x0040u) != 0;
        const std::uint8_t teamRaw = static_cast<std::uint8_t>((flags >> 7) & 0x03u);
        if (teamRaw > static_cast<std::uint8_t>(Team::CT)) return false;
        a.team = static_cast<Team>(teamRaw);
        a.animState  = static_cast<std::uint8_t>((flags >> 9) & 0x03u);
        a.weaponSlot = static_cast<std::uint8_t>((flags >> 11) & 0x07u);
        a.scopeLevel = static_cast<std::uint8_t>((flags >> 14) & 0x03u);
        a.scoped     = (a.scopeLevel > 0);
        a.x = UnpackCoordU16(r.ReadU16());
        a.y = UnpackCoordU16(r.ReadU16());
        a.vx = UnpackVelI16(r.ReadI16());
        a.vy = UnpackVelI16(r.ReadI16());
        a.aimAngle = DequantizeAngleU16(r.ReadU16());
        a.health = r.ReadU16();
        a.armor = r.ReadU8();
        for (int slot = 0; slot < 3; ++slot) {
            const std::uint8_t wid = r.ReadU8();
            a.weapons[slot] = (wid < static_cast<std::uint8_t>(WeaponId::Count))
                ? static_cast<WeaponId>(wid) : WeaponId::None;
        }
        const std::uint8_t gMeta = r.ReadU8();
        a.grenadeCount = gMeta & 0x0Fu;
        a.grenadeSlot  = (gMeta >> 4) & 0x0Fu;
        if (!r.Ok() || a.grenadeCount > 4) return false;
        a.grenades.fill(WeaponId::None);
        for (std::uint8_t gi = 0; gi < a.grenadeCount; ++gi) {
            const std::uint8_t gid = r.ReadU8();
            a.grenades[gi] = (gid < static_cast<std::uint8_t>(WeaponId::Count))
                ? static_cast<WeaponId>(gid) : WeaponId::None;
        }
        if (a.grenadeCount > 0) {
            if (a.grenadeSlot >= a.grenadeCount) a.grenadeSlot = 0;
            a.activeGrenade = a.grenades[a.grenadeSlot];
        } else {
            a.grenadeSlot = 0;
            a.activeGrenade = WeaponId::None;
        }
        a.ammo = r.ReadU16();
        a.reserve = r.ReadU16();
        a.money = r.ReadU16();
        a.kills = r.ReadU8();
        a.deaths = r.ReadU8();
        a.flashU8 = r.ReadU8();
        a.reloadProgressU8 = r.ReadU8();
    }

    const std::uint8_t gCount = r.ReadU8();
    if (!r.Ok() || gCount > 12) return false;
    out.grenades.resize(gCount);
    for (std::size_t i = 0; i < gCount; ++i) {
        auto& g = out.grenades[i];
        const std::uint8_t gId = r.ReadU8();
        g.type = (gId < static_cast<std::uint8_t>(WeaponId::Count))
            ? static_cast<WeaponId>(gId) : WeaponId::GrenadeHE;
        g.x = UnpackCoordU16(r.ReadU16());
        g.y = UnpackCoordU16(r.ReadU16());
        g.vx = UnpackVelI16(r.ReadI16());
        g.vy = UnpackVelI16(r.ReadI16());
        g.spin = UnpackSpinU8(r.ReadU8());
    }

    const std::uint8_t sCount = r.ReadU8();
    if (!r.Ok() || sCount > 8) return false;
    out.smokes.resize(sCount);
    for (std::size_t i = 0; i < sCount; ++i) {
        auto& s = out.smokes[i];
        s.x = UnpackCoordU16(r.ReadU16());
        s.y = UnpackCoordU16(r.ReadU16());
        s.radius = static_cast<float>(r.ReadU8()) * 2.0f;
        s.age = UnpackDeciSecU8(r.ReadU8());
        s.life = UnpackDeciSecU8(r.ReadU8());
    }

    const std::uint8_t fCount = r.ReadU8();
    if (!r.Ok() || fCount > 8) return false;
    out.fires.resize(fCount);
    for (std::size_t i = 0; i < fCount; ++i) {
        auto& f = out.fires[i];
        f.x = UnpackCoordU16(r.ReadU16());
        f.y = UnpackCoordU16(r.ReadU16());
        f.radius = static_cast<float>(r.ReadU8()) * 2.0f;
        f.age = UnpackDeciSecU8(r.ReadU8());
        f.life = UnpackDeciSecU8(r.ReadU8());
    }

    const std::uint8_t dCount = r.ReadU8();
    if (!r.Ok() || dCount > 16) return false;
    out.drops.resize(dCount);
    for (std::size_t i = 0; i < dCount; ++i) {
        auto& d = out.drops[i];
        const std::uint8_t dFlags = r.ReadU8();
        d.defuseKit = (dFlags & 0x01u) != 0;
        d.isGrenade = (dFlags & 0x02u) != 0;
        const std::uint8_t wid = r.ReadU8();
        d.weapon = (wid < static_cast<std::uint8_t>(WeaponId::Count))
            ? static_cast<WeaponId>(wid) : WeaponId::None;
        d.x = UnpackCoordU16(r.ReadU16());
        d.y = UnpackCoordU16(r.ReadU16());
        d.rot = UnpackSpinU8(r.ReadU8());
    }

    const std::uint8_t decCount = r.ReadU8();
    if (!r.Ok() || decCount > 8) return false;
    out.decoys.resize(decCount);
    for (std::size_t i = 0; i < decCount; ++i) {
        out.decoys[i].x = UnpackCoordU16(r.ReadU16());
        out.decoys[i].y = UnpackCoordU16(r.ReadU16());
    }

    return r.Ok() && r.AtEnd();
}

// ============================================================================
// 可靠 SimEvent + 权威命中批次
// ============================================================================

std::vector<std::uint8_t> EncodeNetSimEventBatch(const NetSimEventBatch& msg) {
    ByteWriter w(kMaxPacketBytes * 4);
    w.WriteU8(static_cast<std::uint8_t>(MsgType::NetSimEventBatch));
    w.WriteU32(msg.serverTick);

    const std::size_t evCount = std::min<std::size_t>(msg.events.size(), 64);
    w.WriteU8(static_cast<std::uint8_t>(evCount));
    for (std::size_t i = 0; i < evCount; ++i) {
        const auto& ev = msg.events[i];
        w.WriteU8(static_cast<std::uint8_t>(ev.type));
        w.WriteI8(PackActorIdI8(ev.actorId));
        w.WriteI8(PackActorIdI8(ev.targetId));
        w.WriteU8(static_cast<std::uint8_t>(ev.weapon));
        w.WriteU8(static_cast<std::uint8_t>(ev.team));
        w.WriteU8(static_cast<std::uint8_t>(ev.victimTeam));
        w.WriteFloat(ev.x);
        w.WriteFloat(ev.y);
        w.WriteFloat(ev.dirX);
        w.WriteFloat(ev.dirY);
        w.WriteFloat(ev.amount);
        w.WriteI16(static_cast<std::int16_t>(std::clamp(ev.intParam, -32768, 32767)));
        const std::uint8_t flags =
            (ev.flagA ? 0x01u : 0u) | (ev.flagB ? 0x02u : 0u) |
            (ev.flagC ? 0x04u : 0u) | (ev.flagD ? 0x08u : 0u);
        w.WriteU8(flags);
        w.WriteU8(static_cast<std::uint8_t>(ev.grenadeKind));
        w.WriteU8(static_cast<std::uint8_t>(ev.bombKind));
        w.WriteU8(static_cast<std::uint8_t>(ev.roundKind));
        w.WriteU8(static_cast<std::uint8_t>(ev.scopeReason));

        const bool includeDetails = (ev.type == SimEventType::KillFeed || ev.type == SimEventType::BuyResult);
        w.WriteBool(includeDetails);
        if (includeDetails) {
            w.WriteU8(static_cast<std::uint8_t>(ev.buyRequest.kind));
            w.WriteU8(static_cast<std::uint8_t>(ev.buyRequest.weapon));
            w.WriteI8(static_cast<std::int8_t>(ev.buyRequest.armorTier));
            w.WriteU8(static_cast<std::uint8_t>(ev.buyResult.code));
            w.WriteI32(ev.buyResult.moneyAfter);
            w.WriteI32(ev.buyResult.quantityAfter);
            w.WriteU64(ev.killEventId);
            w.WriteU64(ev.equipmentId);
            w.WriteString(ev.killerName, 64);
            w.WriteString(ev.victimName, 64);
            w.WriteString(ev.text, 128);
        }
    }

    const std::size_t impCount = std::min<std::size_t>(msg.bulletImpacts.size(), 64);
    w.WriteU8(static_cast<std::uint8_t>(impCount));
    for (std::size_t i = 0; i < impCount; ++i) {
        const auto& b = msg.bulletImpacts[i];
        w.WriteU64(b.segmentId);
        w.WriteU8(static_cast<std::uint8_t>(b.weapon));
        w.WriteFloat(b.fromX);
        w.WriteFloat(b.fromY);
        w.WriteFloat(b.toX);
        w.WriteFloat(b.toY);
        w.WriteI8(PackActorIdI8(b.hitActor));
        w.WriteBool(b.impact);
        w.WriteU8(b.smokeTravel);
    }

    return w.TakeBuffer();
}

bool DecodeNetSimEventBatch(const std::vector<std::uint8_t>& packet, NetSimEventBatch& out) {
    ByteReader r(packet);
    if (packet.size() > kMaxPacketBytes * 4) return false;
    const std::uint8_t header = r.ReadU8();
    if (!r.Ok() || header != static_cast<std::uint8_t>(MsgType::NetSimEventBatch)) return false;
    out.serverTick = r.ReadU32();

    const std::uint8_t evCount = r.ReadU8();
    if (!r.Ok() || evCount > 64) return false;
    out.events.resize(evCount);
    for (std::size_t i = 0; i < evCount; ++i) {
        auto& ev = out.events[i];
        const std::uint8_t t = r.ReadU8();
        if (t > static_cast<std::uint8_t>(SimEventType::RecoilImpulse)) return false;
        ev.type = static_cast<SimEventType>(t);
        ev.actorId = UnpackActorIdI8(r.ReadI8());
        ev.targetId = UnpackActorIdI8(r.ReadI8());
        const std::uint8_t wid = r.ReadU8();
        ev.weapon = (wid < static_cast<std::uint8_t>(WeaponId::Count))
            ? static_cast<WeaponId>(wid) : WeaponId::None;
        const std::uint8_t tm = r.ReadU8();
        const std::uint8_t vtm = r.ReadU8();
        if (tm > static_cast<std::uint8_t>(Team::CT) || vtm > static_cast<std::uint8_t>(Team::CT)) {
            return false;
        }
        ev.team = static_cast<Team>(tm);
        ev.victimTeam = static_cast<Team>(vtm);
        ev.x = r.ReadFloat();
        ev.y = r.ReadFloat();
        ev.dirX = r.ReadFloat();
        ev.dirY = r.ReadFloat();
        ev.amount = r.ReadFloat();
        if (!std::isfinite(ev.x) || !std::isfinite(ev.y) ||
            !std::isfinite(ev.dirX) || !std::isfinite(ev.dirY) ||
            !std::isfinite(ev.amount)) {
            return false;
        }
        ev.intParam = static_cast<int>(r.ReadI16());
        const std::uint8_t flags = r.ReadU8();
        ev.flagA = (flags & 0x01u) != 0;
        ev.flagB = (flags & 0x02u) != 0;
        ev.flagC = (flags & 0x04u) != 0;
        ev.flagD = (flags & 0x08u) != 0;
        const std::uint8_t gk = r.ReadU8();
        const std::uint8_t bk = r.ReadU8();
        const std::uint8_t rk = r.ReadU8();
        const std::uint8_t sr = r.ReadU8();
        if (gk > static_cast<std::uint8_t>(GrenadeEventKind::ExplodeDecoy) ||
            bk > static_cast<std::uint8_t>(BombEventKind::StopAllObjectiveAudio) ||
            rk > static_cast<std::uint8_t>(RoundEventKind::HalftimeStart) ||
            sr > static_cast<std::uint8_t>(Presentation::ScopeResetReason::ShotFired)) {
            return false;
        }
        ev.grenadeKind = static_cast<GrenadeEventKind>(gk);
        ev.bombKind = static_cast<BombEventKind>(bk);
        ev.roundKind = static_cast<RoundEventKind>(rk);
        ev.scopeReason = static_cast<Presentation::ScopeResetReason>(sr);

        const bool hasDetails = r.ReadBool();
        if (hasDetails) {
            ev.buyRequest.kind = static_cast<Presentation::BuyKind>(r.ReadU8());
            const std::uint8_t bWid = r.ReadU8();
            ev.buyRequest.weapon = (bWid < static_cast<std::uint8_t>(WeaponId::Count))
                ? static_cast<WeaponId>(bWid) : WeaponId::None;
            ev.buyRequest.armorTier = static_cast<int>(r.ReadI8());
            ev.buyResult.request = ev.buyRequest;
            ev.buyResult.code = static_cast<Presentation::BuyCode>(r.ReadU8());
            ev.buyResult.moneyAfter = r.ReadI32();
            ev.buyResult.quantityAfter = r.ReadI32();
            ev.killEventId = r.ReadU64();
            ev.equipmentId = r.ReadU64();
            ev.killerName = r.ReadString(64);
            ev.victimName = r.ReadString(64);
            ev.text = r.ReadString(128);
        }
    }

    const std::uint8_t impCount = r.ReadU8();
    if (!r.Ok() || impCount > 64) return false;
    out.bulletImpacts.resize(impCount);
    for (std::size_t i = 0; i < impCount; ++i) {
        auto& b = out.bulletImpacts[i];
        b.segmentId = r.ReadU64();
        const std::uint8_t wid = r.ReadU8();
        b.weapon = (wid < static_cast<std::uint8_t>(WeaponId::Count))
            ? static_cast<WeaponId>(wid) : WeaponId::None;
        b.fromX = r.ReadFloat();
        b.fromY = r.ReadFloat();
        b.toX = r.ReadFloat();
        b.toY = r.ReadFloat();
        if (!std::isfinite(b.fromX) || !std::isfinite(b.fromY) ||
            !std::isfinite(b.toX) || !std::isfinite(b.toY)) {
            return false;
        }
        b.hitActor = UnpackActorIdI8(r.ReadI8());
        b.impact = r.ReadBool();
        b.smokeTravel = r.ReadU8();
    }

    return r.Ok() && r.AtEnd();
}

// ============================================================================
// 名单同步 / PingPong
// ============================================================================

std::vector<std::uint8_t> EncodeRosterUpdate(const RosterUpdate& msg) {
    const std::size_t count = std::min<std::size_t>(msg.entries.size(), 16);
    ByteWriter w(kMaxPacketBytes);
    w.WriteU8(static_cast<std::uint8_t>(MsgType::RosterUpdate));
    w.WriteU32(msg.matchStartTick);
    w.WriteU8(msg.scoreToWin);
    w.WriteBool(msg.inLobby);
    w.WriteI8(PackActorIdI8(msg.hostActorId));
    w.WriteString(msg.roomName, 64);
    w.WriteString(msg.mapId, 48);
    w.WriteBool(msg.botFill);
    w.WriteU8(msg.botCount);
    w.WriteU8(msg.ctBotCount);
    w.WriteU8(msg.tBotCount);
    w.WriteU8(msg.botDifficulty);
    w.WriteBool(msg.useLlmCoach);
    w.WriteU8(static_cast<std::uint8_t>(count));
    for (std::size_t i = 0; i < count; ++i) {
        const auto& e = msg.entries[i];
        w.WriteI8(PackActorIdI8(e.id));
        w.WriteU8(static_cast<std::uint8_t>(e.controller));
        w.WriteU8(static_cast<std::uint8_t>(e.team));
        std::uint8_t flags = 0;
        if (e.ready) flags |= 1u << 0;
        if (e.isHost) flags |= 1u << 1;
        w.WriteU8(flags);
        w.WriteU16(e.pingMs);
        w.WriteString(e.name, 48);
    }
    return w.TakeBuffer();
}

bool DecodeRosterUpdate(const std::vector<std::uint8_t>& packet, RosterUpdate& out) {
    ByteReader r(packet);
    if (!BeginPacketDecode(packet, MsgType::RosterUpdate, r)) return false;
    out.matchStartTick = r.ReadU32();
    out.scoreToWin = r.ReadU8();
    out.inLobby = r.ReadBool();
    out.hostActorId = UnpackActorIdI8(r.ReadI8());
    out.roomName = r.ReadString(64);
    out.mapId = r.ReadString(48);
    out.botFill = r.ReadBool();
    out.botCount = r.ReadU8();
    out.ctBotCount = r.ReadU8();
    out.tBotCount = r.ReadU8();
    out.botDifficulty = r.ReadU8();
    out.useLlmCoach = r.ReadBool();
    const std::uint8_t count = r.ReadU8();
    if (!r.Ok() || count > 16) return false;
    out.entries.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        auto& e = out.entries[i];
        e.id = UnpackActorIdI8(r.ReadI8());
        const std::uint8_t ctrl = r.ReadU8();
        const std::uint8_t tm   = r.ReadU8();
        const std::uint8_t flags = r.ReadU8();
        e.pingMs = r.ReadU16();
        if (ctrl > static_cast<std::uint8_t>(ControllerKind::Bot) ||
            tm > static_cast<std::uint8_t>(Team::CT)) {
            return false;
        }
        e.controller = static_cast<ControllerKind>(ctrl);
        e.team = static_cast<Team>(tm);
        e.ready = (flags & (1u << 0)) != 0;
        e.isHost = (flags & (1u << 1)) != 0;
        e.name = r.ReadString(48);
    }
    return r.Ok() && r.AtEnd();
}

std::vector<std::uint8_t> EncodePingPong(const PingPong& msg) {
    ByteWriter w(kMaxPacketBytes);
    w.WriteU8(static_cast<std::uint8_t>(MsgType::PingPong));
    w.WriteBool(msg.isPong);
    w.WriteU32(msg.seq);
    w.WriteU32(msg.clientTimestamp);
    w.WriteU32(msg.serverTick);
    w.WriteU16(msg.serverTickUs);
    return w.TakeBuffer();
}

bool DecodePingPong(const std::vector<std::uint8_t>& packet, PingPong& out) {
    ByteReader r(packet);
    if (!BeginPacketDecode(packet, MsgType::PingPong, r)) return false;
    out.isPong = r.ReadBool();
    out.seq = r.ReadU32();
    out.clientTimestamp = r.ReadU32();
    out.serverTick = r.ReadU32();
    out.serverTickUs = r.Remaining() >= 2 ? r.ReadU16() : 0;
    return r.Ok() && r.AtEnd();
}

std::vector<std::uint8_t> EncodeChatBroadcast(const ChatBroadcast& msg) {
    ByteWriter w(kMaxPacketBytes);
    w.WriteU8(static_cast<std::uint8_t>(MsgType::ChatBroadcast));
    w.WriteI8(PackActorIdI8(msg.senderId));
    w.WriteU8(static_cast<std::uint8_t>(msg.senderTeam));
    w.WriteBool(msg.teamOnly);
    w.WriteString(msg.senderName, 48);
    w.WriteString(msg.text, 200);
    return w.TakeBuffer();
}

bool DecodeChatBroadcast(const std::vector<std::uint8_t>& packet, ChatBroadcast& out) {
    ByteReader r(packet);
    if (!BeginPacketDecode(packet, MsgType::ChatBroadcast, r)) return false;
    out.senderId = UnpackActorIdI8(r.ReadI8());
    const std::uint8_t tm = r.ReadU8();
    out.teamOnly = r.ReadBool();
    out.senderName = r.ReadString(48);
    out.text = r.ReadString(200);
    if (!r.Ok() || !r.AtEnd() || tm > static_cast<std::uint8_t>(Team::CT)) return false;
    out.senderTeam = static_cast<Team>(tm);
    return true;
}

std::vector<std::uint8_t> EncodeTacticalPingBroadcast(const TacticalPingBroadcast& msg) {
    ByteWriter w(kMaxPacketBytes);
    w.WriteU8(static_cast<std::uint8_t>(MsgType::TacticalPingBroadcast));
    w.WriteI8(PackActorIdI8(msg.senderId));
    w.WriteU8(static_cast<std::uint8_t>(msg.senderTeam));
    w.WriteU8(static_cast<std::uint8_t>(msg.kind));
    w.WriteU16(PackCoordU16(msg.x));
    w.WriteU16(PackCoordU16(msg.y));
    w.WriteString(msg.senderName, 48);
    return w.TakeBuffer();
}

bool DecodeTacticalPingBroadcast(const std::vector<std::uint8_t>& packet, TacticalPingBroadcast& out) {
    ByteReader r(packet);
    if (!BeginPacketDecode(packet, MsgType::TacticalPingBroadcast, r)) return false;
    out.senderId = UnpackActorIdI8(r.ReadI8());
    const std::uint8_t tm = r.ReadU8();
    const std::uint8_t kindRaw = r.ReadU8();
    out.x = UnpackCoordU16(r.ReadU16());
    out.y = UnpackCoordU16(r.ReadU16());
    out.senderName = r.ReadString(48);
    if (!r.Ok() || !r.AtEnd() ||
        tm > static_cast<std::uint8_t>(Team::CT) ||
        kindRaw > static_cast<std::uint8_t>(TacticalPingKind::DefendRetake)) {
        return false;
    }
    out.senderTeam = static_cast<Team>(tm);
    out.kind = static_cast<TacticalPingKind>(kindRaw);
    return true;
}

std::vector<std::uint8_t> EncodeCoachBroadcast(const CoachBroadcast& msg) {
    ByteWriter w(kMaxPacketBytes);
    w.WriteU8(static_cast<std::uint8_t>(MsgType::CoachBroadcast));
    w.WriteU8(static_cast<std::uint8_t>(msg.team));
    w.WriteBool(msg.isLlm);
    w.WriteString(msg.style, 24);
    w.WriteString(msg.text, 160);
    return w.TakeBuffer();
}

bool DecodeCoachBroadcast(const std::vector<std::uint8_t>& packet, CoachBroadcast& out) {
    ByteReader r(packet);
    if (!BeginPacketDecode(packet, MsgType::CoachBroadcast, r)) return false;
    const std::uint8_t tm = r.ReadU8();
    out.isLlm = r.ReadBool();
    out.style = r.ReadString(24);
    out.text = r.ReadString(160);
    if (!r.Ok() || !r.AtEnd() || tm > static_cast<std::uint8_t>(Team::CT)) return false;
    out.team = static_cast<Team>(tm);
    return true;
}

} // namespace PixelNet::Protocol
