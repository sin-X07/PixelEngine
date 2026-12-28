#include "ServerSession.hpp"
#include "../CS2D/MapCatalog.hpp"
#include "../Core/PathUtils.hpp"
#include "../LLM/LLMBotController.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#else
#include <fstream>
#endif

ServerSession::ServerSession() = default;
ServerSession::~ServerSession() { Shutdown(); }

namespace {

// Only sent in the private welcome. Never put a ticket in roster/chat or logs.
std::string NewReconnectTicket() {
    unsigned char bytes[PixelNet::Protocol::kTicketChars / 2];
#ifdef _WIN32
    if (BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return {};
#else
    std::ifstream rng("/dev/urandom", std::ios::binary);
    if (!rng.read(reinterpret_cast<char*>(bytes), sizeof(bytes))) return {};
#endif
    constexpr char hex[] = "0123456789abcdef";
    std::string ticket;
    for (auto byte : bytes) {
        ticket += hex[byte >> 4];
        ticket += hex[byte & 15];
    }
    return ticket;
}

std::string ResolveMapPathFromArg(const std::string& mapArg) {
    if (mapArg.empty()) {
        return PathUtils::ResolveAppPath("assets/cs2d/maps/dust_2.tmj");
    }
    if (mapArg.find('/') != std::string::npos || mapArg.find('\\') != std::string::npos ||
        (mapArg.size() >= 4 && mapArg.substr(mapArg.size() - 4) == ".tmj")) {
        return PathUtils::ResolveAppPath(mapArg);
    }
    for (int i = 0; i < kMapCatalogCount; ++i) {
        if (mapArg == kMapCatalog[i].id) {
            return PathUtils::ResolveAppPath(kMapCatalog[i].tmj);
        }
    }
    return PathUtils::ResolveAppPath("assets/cs2d/maps/" + mapArg + ".tmj");
}

} // namespace

bool ServerSession::Init(const ServerConfig& config) {
    Shutdown();
    config_ = config;
    resolvedMapPath_ = ResolveMapPathFromArg(config_.mapArg);

    if (!PixelNet::Protocol::ComputeFileCrc32(resolvedMapPath_, mapCrc32_)) {
        std::cerr << "[PixelServer] 无法读取地图文件 CRC32: " << resolvedMapPath_ << std::endl;
        return false;
    }

    sim_.SetMatchMode(config_.mode, config_.scoreToWin);
    sim_.SetRngSeed(config_.rngSeed);
    sim_.SetBotDifficulty(std::clamp<int>(config_.botDifficulty, 0, 3));
    sim_.SetCoachBroadcastCallback(
        [this](Team team, const std::string& style, const std::string& text, bool isLlm) {
            PixelNet::Protocol::CoachBroadcast msg;
            msg.team = team;
            msg.isLlm = isLlm;
            msg.style = style;
            msg.text = text;
            SendCoachBroadcastToTeam(msg);
        });
    ConfigureCoachLlm();

    if (!sim_.LoadMapHeadless(resolvedMapPath_, true)) {
        std::cerr << "[PixelServer] 地图加载失败: " << resolvedMapPath_ << std::endl;
        return false;
    }

    // 服务端没有预设本地人类客户端；初始全部槽位按 botFill/botCount 设为 BOT 或 Empty 等待接入。
    if (config_.startInLobby || !config_.botFill ||
        config_.ctBotCount != 255 || config_.tBotCount != 255 ||
        config_.botCount < static_cast<std::uint8_t>(std::min<std::size_t>(sim_.GetActors().size(), config_.maxPlayers))) {
        ApplyLobbyBotAllocation();
        if (!config_.startInLobby && sim_.GetMatchMode() == MatchMode::BombDefusal) {
            sim_.AssignBombCarrier();
        }
    } else {
        auto& actors = sim_.GetActors();
        for (auto& actor : actors) {
            if (actor.IsHuman()) {
                const Team keepTeam = actor.team;
                sim_.SetActorController(actor.id, ControllerKind::Bot, 0,
                                        actor.team == Team::CT ? "哨兵" : "行者");
                actor.team = keepTeam;
            }
        }
    }

    (void)sim_.DrainEvents();
    lastSentBulletVisualId_ = 0;
    for (const auto& bv : sim_.GetBulletVisuals()) {
        lastSentBulletVisualId_ = std::max(lastSentBulletVisualId_, bv.id);
    }

    matchStartTick_ = 0;
    serverTick_ = 0;
    serverClockSec_ = 0.0;
    lastRosterSyncSec_ = 0.0;
    inLobby_ = config_.startInLobby;
    hostActorId_ = kInvalidActorId;
    reconnectSlots_.clear();
    lagHistory_.Clear();
    lagHistory_.Record(serverTick_, sim_);
    teamVisibleGrace_[0].fill(0.0f);
    teamVisibleGrace_[1].fill(0.0f);
    UpdateTeamVisibilityGrace(0.0f, false);
    sim_.SetLagCompensation(
        [this](float targetTick, std::vector<CS2DSimulation::LagActorPose>& out) {
            std::vector<LagHistoryBuffer::ActorSample> samples;
            if (!lagHistory_.SampleInterpolated(targetTick, samples)) return false;
            out.clear();
            out.reserve(samples.size());
            for (const auto& s : samples) {
                CS2DSimulation::LagActorPose p;
                p.id = s.id;
                p.x = s.x;
                p.y = s.y;
                p.size = s.size;
                p.aimAngle = s.aimAngle;
                p.collisionAngle = s.collisionAngle;
                p.animState = s.animState;
                p.animTimer = s.animTimer;
                p.spriteKey = s.spriteKey;
                p.poseSlot = s.poseSlot;
                out.push_back(p);
            }
            return true;
        },
        serverTick_);
    initialized_ = true;
    return true;
}

void ServerSession::Shutdown() {
    ShutdownCoachLlm();
    sim_.SetCoachBroadcastCallback({});
    for (auto* t : transports_) {
        if (t && t->IsRunning()) {
            t->Shutdown();
        }
    }
    transports_.clear();
    peerToActor_.clear();
    pendingHandshakes_.clear();
    kickedPeers_.clear();
    reconnectSlots_.clear();
    pendingInputs_.clear();
    pendingInputQueues_.clear();
    lagHistory_.Clear();
    teamVisibleGrace_[0].fill(0.0f);
    teamVisibleGrace_[1].fill(0.0f);
    sim_.SetLagCompensation({}, 0);
    initialized_ = false;
    inLobby_ = false;
    hostActorId_ = kInvalidActorId;
    matchStartTick_ = 0;
    serverTick_ = 0;
    serverClockSec_ = 0.0;
    lastRosterSyncSec_ = 0.0;
    lastTickUs_ = 0;
    smoothedTickUs_ = 0.0f;
}

void ServerSession::AttachTransport(PixelNet::ITransport* transport) {
    if (!transport) return;
    if (std::find(transports_.begin(), transports_.end(), transport) == transports_.end()) {
        transports_.push_back(transport);
    }
}

void ServerSession::Tick(float dt) {
    if (!initialized_) return;
    const auto tickStart = std::chrono::steady_clock::now();
    serverClockSec_ += std::max(0.0f, dt);

    // 清理超时（>120s）的断线槽位保留记录
    for (auto it = reconnectSlots_.begin(); it != reconnectSlots_.end();) {
        if (serverClockSec_ >= it->second.expiresAtSec) {
            it = reconnectSlots_.erase(it);
        } else {
            ++it;
        }
    }

    // 1. 收集并处理所有已挂载传输层的事件
    for (std::size_t ti = 0; ti < transports_.size(); ++ti) {
        PixelNet::ITransport* t = transports_[ti];
        if (!t || !t->IsRunning()) continue;
        std::vector<PixelNet::NetEvent> events;
        t->Poll(events, 0);
        for (const auto& ev : events) {
            HandleNetEvent(ti, ev);
        }
    }

    // 清理超过 5 秒未发 ClientHello 的半开连接，防占坑 DoS
    for (auto it = pendingHandshakes_.begin(); it != pendingHandshakes_.end(); ) {
        if ((serverClockSec_ - it->second) >= 5.0) {
            const auto ti = it->first.transportIndex;
            const auto pid = it->first.peerId;
            it = pendingHandshakes_.erase(it);
            if (ti < transports_.size() && transports_[ti] && transports_[ti]->IsRunning()) {
                transports_[ti]->Disconnect(pid, PixelNet::DisconnectReason::Timeout);
            }
        } else {
            ++it;
        }
    }

    // 大厅等待阶段：不推进局内战斗仿真，仅定时同步名单与 Ping 延迟
    if (inLobby_) {
        if (!peerToActor_.empty() && (serverClockSec_ - lastRosterSyncSec_) >= 1.0) {
            SendRosterToAll();
            lastRosterSyncSec_ = serverClockSec_;
        }
        for (auto* t : transports_) {
            if (t && t->IsRunning()) {
                t->Flush();
            }
        }
        const auto tickEnd = std::chrono::steady_clock::now();
        const auto elapsedUs = static_cast<std::uint32_t>(std::max<std::int64_t>(
            0, std::chrono::duration_cast<std::chrono::microseconds>(tickEnd - tickStart).count()));
        lastTickUs_ = elapsedUs;
        smoothedTickUs_ = (smoothedTickUs_ <= 0.0f)
            ? static_cast<float>(elapsedUs)
            : (smoothedTickUs_ + (static_cast<float>(elapsedUs) - smoothedTickUs_) * 0.15f);
        return;
    }

    // 2. 收集本帧已连接的真人输入（优先消费弱网丢失后补传的关键动作队列），并挂载延迟补偿历史 Tick
    std::vector<InputCmd> stepCmds;
    stepCmds.reserve(peerToActor_.size());
    for (const auto& kv : peerToActor_) {
        const ActorId id = kv.second.actorId;
        auto qIt = pendingInputQueues_.find(id);
        if (qIt != pendingInputQueues_.end() && !qIt->second.empty()) {
            pendingInputs_[id] = qIt->second.front();
            qIt->second.pop_front();
        }
        auto it = pendingInputs_.find(id);
        if (it != pendingInputs_.end()) {
            InputCmd cmd = it->second;
            if (serverTick_ > 0 && lagHistory_.ValidFrameCount() > 1) {
                const float rttSec = std::clamp(kv.second.rttMs * 0.001f, 0.0f, 0.250f);
                const float compSec = rttSec + PixelNet::Protocol::kDefaultInterpDelaySec;
                const float compTicks = std::clamp(
                    compSec * static_cast<float>(PixelNet::Protocol::kTickRate),
                    0.0f,
                    static_cast<float>(LagHistoryBuffer::kMaxCompensationTicks));
                cmd.hasLagComp = true;
                cmd.lagCompTargetTick = std::max(0.0f, static_cast<float>(serverTick_) - compTicks);
            }
            stepCmds.push_back(cmd);
            // 单帧一次性动作（切枪/丢枪/买枪/开镜）在消费一次后清掉，避免重复触发
            it->second.Set(InputButton::Drop, false);
            it->second.Set(InputButton::QuickSwitch, false);
            it->second.Set(InputButton::ToggleC4, false);
            it->second.Set(InputButton::ScopeToggle, false);
            it->second.switchSlot = -1;
            it->second.grenadeIndex = -1;
            it->second.buyWeapon = 0;
            it->second.buyArmorTier = 0;
            it->second.buyKit = false;
        }
    }

    // 3. 推进权威仿真步进（启用延迟补偿采样源，复用静态线程局部采样缓冲消除热路径堆分配）
    sim_.SetLagCompensation(
        [this](float targetTick, std::vector<CS2DSimulation::LagActorPose>& out) {
            static thread_local std::vector<LagHistoryBuffer::ActorSample> samples;
            if (!lagHistory_.SampleInterpolated(targetTick, samples)) return false;
            out.clear();
            out.reserve(samples.size());
            for (const auto& s : samples) {
                CS2DSimulation::LagActorPose p;
                p.id = s.id;
                p.x = s.x;
                p.y = s.y;
                p.size = s.size;
                p.aimAngle = s.aimAngle;
                p.collisionAngle = s.collisionAngle;
                p.animState = s.animState;
                p.animTimer = s.animTimer;
                p.spriteKey = s.spriteKey;
                p.poseSlot = s.poseSlot;
                out.push_back(p);
            }
            return true;
        },
        serverTick_);
    const int previousRound = sim_.GetRoundNumber();
    sim_.Step(dt, stepCmds);
    ++serverTick_;
    lagHistory_.Record(serverTick_, sim_);

    // 4. 更新战争迷雾 150ms 视野宽限，并按客户端阵营/听距裁剪后下发可靠事件批次
    auto simEvents = sim_.DrainEvents();
    std::vector<PixelNet::Protocol::BulletImpactEvent> newImpacts;
    for (const auto& bv : sim_.GetBulletVisuals()) {
        if (bv.id > lastSentBulletVisualId_) {
            PixelNet::Protocol::BulletImpactEvent imp;
            imp.segmentId = bv.id;
            imp.weapon = bv.weapon;
            imp.smokeTravel = bv.smokeTravel;
            imp.fromX = bv.fromX;
            imp.fromY = bv.fromY;
            imp.toX = bv.toX;
            imp.toY = bv.toY;
            imp.impact = bv.impact;
            newImpacts.push_back(imp);
            lastSentBulletVisualId_ = bv.id;
        }
    }

    bool forceSnap = false;
    for (const auto& ev : simEvents) {
        if (ev.type == SimEventType::RoundEvent &&
            (ev.roundKind == RoundEventKind::RoundWin || ev.roundKind == RoundEventKind::RoundStart ||
             ev.roundKind == RoundEventKind::MatchReset)) {
            forceSnap = true;
            break;
        }
    }
    // 换边时立即同步保留槽位，避免转场期间重连拿回旧阵营或旧余额。
    if (previousRound != sim_.GetRoundNumber()) {
        const bool halftime = sim_.GetRoundNumber() == sim_.GetHalfRounds() + 1;
        const bool decider = sim_.IsShortMatch() && sim_.GetRoundNumber() == TeamManager::kDeciderRound;
        if (halftime || decider) {
            for (auto& kv : reconnectSlots_) {
                auto& slot = kv.second;
                if (halftime) slot.team = TeamManager::Opponent(slot.team);
                slot.money = decider ? EconomyConfig::kDeciderMoney : sim_.GetStartMoney();
            }
            forceSnap = true;
            if (halftime) SendRosterToAll();
        }
    }
    UpdateTeamVisibilityGrace(dt, forceSnap);

    if (!simEvents.empty() || !newImpacts.empty()) {
        for (const auto& kv : peerToActor_) {
            SendEventBatchToClient(kv.second, simEvents, newImpacts);
        }
    }

    // 5. 每 2 Tick（30Hz）下发一次按客户端视野与阵营隔离裁剪后的 WorldSnapshot；回合切换帧立即推一次
    if ((forceSnap || (serverTick_ % 2u) == 0u) && !peerToActor_.empty()) {
        const auto baseSnap = BuildBaseSnapshot();
        for (const auto& kv : peerToActor_) {
            SendSnapshotToClient(kv.second, baseSnap);
        }
    }

    // 6. 每 ~1.0s 同步一次 RosterUpdate 刷新所有玩家实时 Ping (ms)
    if (!peerToActor_.empty() && (serverClockSec_ - lastRosterSyncSec_) >= 1.0) {
        SendRosterToAll();
        lastRosterSyncSec_ = serverClockSec_;
    }

    for (auto* t : transports_) {
        if (t && t->IsRunning()) {
            t->Flush();
        }
    }

    const auto tickEnd = std::chrono::steady_clock::now();
    const auto elapsedUs = static_cast<std::uint32_t>(std::max<std::int64_t>(
        0, std::chrono::duration_cast<std::chrono::microseconds>(tickEnd - tickStart).count()));
    lastTickUs_ = elapsedUs;
    smoothedTickUs_ = (smoothedTickUs_ <= 0.0f)
        ? static_cast<float>(elapsedUs)
        : (smoothedTickUs_ + (static_cast<float>(elapsedUs) - smoothedTickUs_) * 0.15f);
}

void ServerSession::HandleNetEvent(std::size_t transportIndex, const PixelNet::NetEvent& ev) {
    const PeerKey key{transportIndex, ev.peer};
    switch (ev.type) {
        case PixelNet::NetEventType::Connected:
            // 记录握手起始时间，超时 5s 未完成 ClientHello 则清理
            kickedPeers_.erase(key);
            pendingHandshakes_[key] = serverClockSec_;
            break;

        case PixelNet::NetEventType::Disconnected:
            pendingHandshakes_.erase(key);
            kickedPeers_.erase(key);
            HandleDisconnect(key);
            break;

        case PixelNet::NetEventType::Packet: {
            // 已被踢出但 ENet 尚未完成异步断链的 peer：立即丢弃一切后续包，封死重发 ClientHello 竞态窗口
            if (kickedPeers_.find(key) != kickedPeers_.end()) return;
            PixelNet::Protocol::MsgType msgType{};
            if (!PixelNet::Protocol::PeekMsgType(ev.payload, msgType)) return;

            if (msgType == PixelNet::Protocol::MsgType::ClientHello) {
                pendingHandshakes_.erase(key);
                PixelNet::Protocol::ClientHello hello;
                if (PixelNet::Protocol::DecodeClientHello(ev.payload, hello)) {
                    HandleClientHello(transportIndex, ev.peer, hello);
                }
                return;
            }
            if (msgType == PixelNet::Protocol::MsgType::SkinDefinition) {
                auto it=peerToActor_.find(key);
                if(it==peerToActor_.end()) return;
                auto& connection=it->second.appearance;
                if(ev.payload.size()==1){connection.enabled=true;return;}
                if(ev.payload.size()==4){connection.setUniforms(ev.payload);return;}
                if(!connection.enabled || ev.payload.size()<PixelNet::Looks::HeaderBytes || ev.payload[1]>1) return;
                if(ev.payload[2]==1 || (!ev.payload[5] && !ev.payload[6])){
                    if(connection.uploads>=96)return;
                    ++connection.uploads;
                }
                auto design=connection.incoming.accept(ev.payload);
                if(!design) return;
                auto id=it->second.actorId;
                auto& selected=sim_.outfits[id][ev.payload[1]][int(design->weapon)];
                if(selected) return;
                selected=design;
                if(auto* actor=sim_.FindActor(id); actor && (actor->team==Team::T)==bool(ev.payload[1])) {
                    for(int slot=1;slot<3;slot++) {
                        auto& rec=actor->equipment[slot];
                        if(!rec.skin && !rec.paid && actor->weapons[slot]==design->weapon)
                            rec.skin=design;
                    }
                }
                return;
            }
            if (msgType == PixelNet::Protocol::MsgType::PingPong) {
                PixelNet::Protocol::PingPong pp;
                if (PixelNet::Protocol::DecodePingPong(ev.payload, pp) && !pp.isPong) {
                    if (auto peerIt = peerToActor_.find(key); peerIt != peerToActor_.end()) {
                        float measuredRtt = 0.0f;
                        if (transportIndex < transports_.size() && transports_[transportIndex]) {
                            measuredRtt = transports_[transportIndex]->GetPeerStats(ev.peer).rttMs;
                        }
                        if (measuredRtt > 0.0f) {
                            peerIt->second.rttMs = std::min(measuredRtt, 1000.0f);
                        } else {
                            peerIt->second.rttMs = static_cast<float>(std::min<std::uint32_t>(pp.serverTick, 250u));
                        }
                    }
                    pp.isPong = true;
                    pp.serverTick = serverTick_;
                    pp.serverTickUs = static_cast<std::uint16_t>(
                        std::clamp<long>(std::lround(smoothedTickUs_), 0l, 65535l));
                    const auto reply = PixelNet::Protocol::EncodePingPong(pp);
                    if (transportIndex < transports_.size() && transports_[transportIndex]) {
                        transports_[transportIndex]->Send(ev.peer, PixelNet::Channel::Unreliable,
                                                          PixelNet::DeliveryMode::Unreliable, reply);
                    }
                }
                return;
            }
            if (msgType == PixelNet::Protocol::MsgType::InputBundle) {
                PixelNet::Protocol::InputBundle bundle;
                if (PixelNet::Protocol::DecodeInputBundle(ev.payload, bundle)) {
                    HandleInputBundle(key, bundle);
                }
                return;
            }
            if (msgType == PixelNet::Protocol::MsgType::ReliableAction) {
                PixelNet::Protocol::ReliableAction action;
                if (PixelNet::Protocol::DecodeReliableAction(ev.payload, action)) {
                    HandleReliableAction(key, action);
                }
                return;
            }
            break;
        }
    }
}

void ServerSession::HandleClientHello(std::size_t transportIndex, PixelNet::PeerId peerId,
                                      const PixelNet::Protocol::ClientHello& hello) {
    if (transportIndex >= transports_.size() || !transports_[transportIndex]) return;
    PixelNet::ITransport* t = transports_[transportIndex];

    auto rejectClient = [&](PixelNet::Protocol::RejectReason reason, const std::string& msg) {
        PixelNet::Protocol::ServerReject rej;
        rej.reason = reason;
        rej.serverProtocolVersion = PixelNet::Protocol::kProtocolVersion;
        rej.expectedMapCrc32 = mapCrc32_;
        rej.message = msg;
        t->Send(peerId, PixelNet::Channel::Reliable, PixelNet::DeliveryMode::Reliable,
                PixelNet::Protocol::EncodeServerReject(rej));
        t->Flush();
        const PixelNet::DisconnectReason dcReason =
            (reason == PixelNet::Protocol::RejectReason::ServerFull)
                ? PixelNet::DisconnectReason::ServerFull
                : PixelNet::DisconnectReason::ProtocolMismatch;
        t->Disconnect(peerId, dcReason);
        t->Flush();
    };

    if (hello.protocolVersion != PixelNet::Protocol::kProtocolVersion) {
        std::cerr << "[PixelServer] 拒绝接入(协议版本不匹配): client=" << hello.protocolVersion
                  << " server=" << PixelNet::Protocol::kProtocolVersion << std::endl;
        rejectClient(PixelNet::Protocol::RejectReason::ProtocolMismatch,
                     "协议版本不匹配，请更新客户端后再加入");
        return;
    }
    if (hello.mapCrc32 != mapCrc32_ || (!hello.mapId.empty() && hello.mapId != sim_.GetMapId())) {
        std::cerr << "[PixelServer] 拒绝接入(地图校验不一致): clientMap=" << hello.mapId
                  << " clientCrc=0x" << std::hex << hello.mapCrc32
                  << " serverMap=" << sim_.GetMapId()
                  << " serverCrc=0x" << mapCrc32_ << std::dec << std::endl;
        rejectClient(PixelNet::Protocol::RejectReason::MapCrcMismatch,
                     "地图版本与房主不同，请更新地图 " + sim_.GetMapId());
        return;
    }

    const PeerKey key{transportIndex, peerId};
    if (peerToActor_.find(key) != peerToActor_.end()) return;
    if (peerToActor_.size() >= config_.maxPlayers) {
        rejectClient(PixelNet::Protocol::RejectReason::ServerFull, "房间人数已满");
        return;
    }

    const std::string cleanName = hello.playerName.empty()
        ? ("Player#" + std::to_string(peerId))
        : hello.playerName;

    if (!hello.reconnectTicket.empty()) {
        for (const auto& kv : peerToActor_) {
            if (kv.second.reconnectTicket == hello.reconnectTicket) {
                rejectClient(PixelNet::Protocol::RejectReason::BadHandshake, "原连接尚未断开，请稍后重连");
                return;
            }
        }
    }
    const auto ticket = NewReconnectTicket();
    if (ticket.empty()) {
        rejectClient(PixelNet::Protocol::RejectReason::BadHandshake, "暂时无法创建会话");
        return;
    }
    // 优先检查 2 分钟断线重连槽位保留（恢复原 ActorId、经济与击杀/死亡战绩）
    ActorId assignedId = kInvalidActorId;
    if (auto rIt = reconnectSlots_.find(hello.reconnectTicket); rIt != reconnectSlots_.end()) {
        const ReconnectSlot slot = rIt->second;
        if (serverClockSec_ < slot.expiresAtSec) {
            if (auto* existing = sim_.FindActor(slot.actorId);
                existing && !existing->IsHuman()) {
                if (sim_.SetActorController(slot.actorId, ControllerKind::Human, 0, cleanName)) {
                    existing->team = slot.team;
                    if (slot.actorId == sim_.GetLocalActorId()) sim_.SetPlayerTeam(slot.team);
                    existing->spriteKey = (slot.team == Team::CT) ? 0 : 1;
                    existing->money = slot.money;
                    existing->kills = slot.kills;
                    existing->deaths = slot.deaths;
                    existing->report = slot.report;
                    existing->settledReport = slot.settled;
                    existing->tracking = slot.round == sim_.GetRoundNumber() ? slot.tracking : RoundTracking{};
                    if (!existing->alive && sim_.IsFrozen()) {
                        sim_.SpawnPlayer(*existing);
                    }
                    assignedId = slot.actorId;
                }
            }
        }
        reconnectSlots_.erase(rIt);
    }

    if (assignedId == kInvalidActorId) {
        if (peerToActor_.size() + reconnectSlots_.size() >= config_.maxPlayers) {
            rejectClient(PixelNet::Protocol::RejectReason::ServerFull, "空位已为断线玩家保留");
            return;
        }
        assignedId = AllocateActorSlotForHuman(hello.preferredTeam, cleanName);
    }
    if (assignedId == kInvalidActorId) {
        rejectClient(PixelNet::Protocol::RejectReason::ServerFull, "暂无空位");
        return;
    }

    ConnectedClient client;
    client.key = key;
    client.actorId = assignedId;
    client.name = cleanName;
    client.reconnectTicket = ticket;
    client.lastAckInputSeq = 0;
    if (hostActorId_ == kInvalidActorId) {
        hostActorId_ = assignedId;
        client.isHost = true;
    }
    peerToActor_[key] = client;

    // 大厅中玩家入房后立即按最新真人阵营重新平衡/适配 BOT，避免出现 CT 6 人 T 4 人
    if (inLobby_) {
        ApplyLobbyBotAllocation();
    }

    PixelNet::Protocol::ServerWelcome welcome;
    welcome.protocolVersion = PixelNet::Protocol::kProtocolVersion;
    welcome.assignedActorId = assignedId;
    welcome.reconnectTicket = ticket;
    welcome.matchMode = static_cast<std::uint8_t>(sim_.GetMatchMode());
    welcome.tickRate = PixelNet::Protocol::kTickRate;
    welcome.snapshotRate = PixelNet::Protocol::kSnapshotRate;
    welcome.scoreToWin = static_cast<std::uint8_t>(sim_.GetScoreToWin());
    welcome.serverTick = serverTick_;
    welcome.mapCrc32 = mapCrc32_;
    welcome.mapId = sim_.GetMapId();

    t->Send(peerId, PixelNet::Channel::Reliable, PixelNet::DeliveryMode::Reliable,
            PixelNet::Protocol::EncodeServerWelcome(welcome));
    SendRosterToAll();
    SendSnapshotToClient(client, BuildBaseSnapshot());
    t->Flush();
}

void ServerSession::HandleDisconnect(PeerKey key, bool wasKicked) {
    auto it = peerToActor_.find(key);
    if (it == peerToActor_.end()) return;
    const ConnectedClient departing = it->second;
    const ActorId released = departing.actorId;
    sim_.outfits.erase(departing.actorId);
    peerToActor_.erase(it);
    pendingInputs_.erase(released);
    pendingInputQueues_.erase(released);

    // 对局中非踢出断线：保留 2 分钟原槽位（经济/击杀/死亡），由 BOT 暂代或冻结等待重连
    if (!wasKicked && !inLobby_ && !sim_.IsMatchOver() && !departing.reconnectTicket.empty()) {
        if (const auto* actor = sim_.FindActor(released)) {
            ReconnectSlot rs;
            rs.actorId = released;
            rs.team = actor->team;
            rs.money = actor->money;
            rs.report = actor->report;
            rs.settled = actor->settledReport;
            rs.tracking = actor->tracking;
            rs.round = sim_.GetRoundNumber();
            rs.kills = actor->kills;
            rs.deaths = actor->deaths;
            rs.expiresAtSec = serverClockSec_ + kReconnectHoldSeconds;
            reconnectSlots_[departing.reconnectTicket] = rs;
        }
    }

    ReleaseActorSlot(released);

    if (hostActorId_ == released) {
        hostActorId_ = kInvalidActorId;
        for (auto& kv : peerToActor_) {
            hostActorId_ = kv.second.actorId;
            kv.second.isHost = true;
            break;
        }
    }
    SendRosterToAll();
}

void ServerSession::HandleInputBundle(PeerKey key, const PixelNet::Protocol::InputBundle& bundle) {
    if (inLobby_ || bundle.matchStartTick != matchStartTick_) return;
    auto it = peerToActor_.find(key);
    if (it == peerToActor_.end()) return;
    ConnectedClient& client = it->second;
    const auto* actor = sim_.FindActor(client.actorId);
    if (!actor) return;

    std::vector<PixelNet::Protocol::NetInputSample> fresh;
    fresh.reserve(bundle.samples.size());
    for (const auto& sample : bundle.samples) {
        if (sample.seq > client.lastAckInputSeq) {
            fresh.push_back(sample);
        }
    }
    if (fresh.empty()) return;

    std::sort(fresh.begin(), fresh.end(),
              [](const auto& a, const auto& b) { return a.seq < b.seq; });
    fresh.erase(std::unique(fresh.begin(), fresh.end(),
                            [](const auto& a, const auto& b) { return a.seq == b.seq; }),
                fresh.end());

    constexpr std::uint16_t kEdgeMask =
        static_cast<std::uint16_t>(InputButton::Drop) |
        static_cast<std::uint16_t>(InputButton::QuickSwitch) |
        static_cast<std::uint16_t>(InputButton::ToggleC4) |
        static_cast<std::uint16_t>(InputButton::ScopeToggle);
    constexpr std::uint16_t kActionRisingMask =
        kEdgeMask |
        static_cast<std::uint16_t>(InputButton::Fire) |
        static_cast<std::uint16_t>(InputButton::Reload) |
        static_cast<std::uint16_t>(InputButton::Interact);

    auto& queue = pendingInputQueues_[client.actorId];
    std::uint16_t prevButtons = 0;
    if (!queue.empty()) {
        prevButtons = queue.back().buttons;
    } else if (auto lastIt = pendingInputs_.find(client.actorId); lastIt != pendingInputs_.end()) {
        prevButtons = lastIt->second.buttons;
    }

    std::uint16_t carriedEdges = 0;
    for (std::size_t idx = 0; idx < fresh.size(); ++idx) {
        const auto& sample = fresh[idx];
        const bool isLast = (idx + 1 == fresh.size());
        const bool hasActionEdge =
            ((sample.buttons & ~prevButtons) & kActionRisingMask) != 0;
        const bool hasAnyEdge = (sample.buttons & kEdgeMask) != 0;

        if (!isLast && !hasActionEdge) {
            carriedEdges |= (sample.buttons & kEdgeMask);
            prevButtons = sample.buttons;
            continue;
        }

        InputCmd cmd = PixelNet::Protocol::UnpackInputSample(
            sample, client.actorId, actor->x, actor->y);
        cmd.buttons |= carriedEdges;
        carriedEdges = 0;
        if (isLast && hasAnyEdge) {
            // 确保尾帧边沿不丢
            cmd.buttons |= (sample.buttons & kEdgeMask);
        }
        while (queue.size() >= 4u) {
            queue.pop_front();
        }
        queue.push_back(cmd);
        prevButtons = sample.buttons;
    }

    client.lastAckInputSeq = fresh.back().seq;
}

void ServerSession::HandleReliableAction(PeerKey key, const PixelNet::Protocol::ReliableAction& action) {
    auto it = peerToActor_.find(key);
    if (it == peerToActor_.end()) return;
    const ActorId actorId = it->second.actorId;

    using Kind = PixelNet::Protocol::ActionKind;
    if (inLobby_ && action.kind != Kind::ChooseTeam && action.kind != Kind::ReadyToggle &&
        action.kind != Kind::LobbyConfig && action.kind != Kind::StartMatch &&
        action.kind != Kind::Chat && action.kind != Kind::KickPlayer) return;
    switch (action.kind) {
        case Kind::ReturnToLobby:
            if (!inLobby_ && sim_.IsMatchOver() && ReloadMapInLobby(sim_.GetMapId())) {
                inLobby_ = true;
                reconnectSlots_.clear();
                pendingInputs_.clear();
                pendingInputQueues_.clear();
                ApplyLobbyBotAllocation();
                SendRosterToAll();
            }
            break;
        case PixelNet::Protocol::ActionKind::Buy:
            (void)sim_.ExecutePurchaseFor(actorId, action.buyRequest);
            break;
        case PixelNet::Protocol::ActionKind::BuyAndDrop:
            (void)sim_.ExecutePurchaseFor(actorId, action.buyRequest, true);
            break;
        case PixelNet::Protocol::ActionKind::Refund:
            (void)sim_.ExecuteRefundFor(actorId, action.buyRequest);
            break;
        case PixelNet::Protocol::ActionKind::SwitchWeapon:
            sim_.SwitchWeaponSlotFor(actorId, action.switchSlot, action.grenadeIndex);
            break;
        case PixelNet::Protocol::ActionKind::CycleWeapon:
            sim_.CycleWeaponFor(actorId, action.switchSlot);
            break;
        case PixelNet::Protocol::ActionKind::SelectGrenade:
            sim_.SelectGrenadeFor(actorId, action.buyRequest.weapon);
            break;
        case PixelNet::Protocol::ActionKind::DropWeapon:
            sim_.DropCurrentWeaponFor(actorId);
            break;
        case PixelNet::Protocol::ActionKind::QuickSwitch:
            sim_.QuickSwitchWeaponFor(actorId);
            break;
        case PixelNet::Protocol::ActionKind::ToggleC4:
            sim_.ToggleHoldC4For(actorId);
            break;
        case PixelNet::Protocol::ActionKind::ChooseTeam:
            if (action.team == Team::T || action.team == Team::CT) {
                sim_.SetActorTeam(actorId, action.team);
                if (auto* a = sim_.FindActor(actorId)) {
                    a->spriteKey = (action.team == Team::CT) ? 0 : 1;
                }
                if (inLobby_) {
                    it->second.ready = false;
                    ApplyLobbyBotAllocation();
                }
                SendRosterToAll();
            }
            break;
        case PixelNet::Protocol::ActionKind::SetScopeLevel: {
            if (auto* actor = sim_.FindActor(actorId)) {
                const int target = std::clamp<int>(action.switchSlot, 0, Presentation::kScopeLevelCount - 1);
                if (target == 0) {
                    actor->scopeLevel = 0;
                    actor->scoped = false;
                    actor->scopeEngagement = 0.0f;
                } else if (actor->alive && !actor->reloading && actor->CurrentWeapon().scoped) {
                    actor->scopeLevel = target;
                    actor->scoped = true;
                    actor->scopeEngagement = 1.0f;
                }
            }
            break;
        }
        case PixelNet::Protocol::ActionKind::ReadyToggle: {
            if (inLobby_) {
                it->second.ready = action.ready;
                SendRosterToAll();
            }
            break;
        }
        case PixelNet::Protocol::ActionKind::LobbyConfig: {
            if (inLobby_ && it->second.isHost) {
                if (!action.text.empty()) {
                    config_.roomName = action.text.substr(0, 48);
                }
                config_.ctBotCount = (action.ctBotCount == 255)
                    ? static_cast<std::uint8_t>(255)
                    : static_cast<std::uint8_t>(std::clamp<int>(action.ctBotCount, 0, 5));
                config_.tBotCount = (action.tBotCount == 255)
                    ? static_cast<std::uint8_t>(255)
                    : static_cast<std::uint8_t>(std::clamp<int>(action.tBotCount, 0, 5));
                if (config_.ctBotCount != 255 || config_.tBotCount != 255) {
                    const int ctB = (config_.ctBotCount == 255) ? 0 : static_cast<int>(config_.ctBotCount);
                    const int tB  = (config_.tBotCount  == 255) ? 0 : static_cast<int>(config_.tBotCount);
                    config_.botCount = static_cast<std::uint8_t>(std::clamp(ctB + tB, 0, 10));
                    config_.botFill = (config_.botCount > 0);
                } else {
                    config_.botFill = action.botFill;
                    config_.botCount = static_cast<std::uint8_t>(std::clamp<int>(action.botCount, 0, 10));
                }
                config_.botDifficulty = static_cast<std::uint8_t>(std::clamp<int>(action.botDifficulty, 0, 3));
                config_.useLlmCoach = action.useLlmCoach;
                sim_.SetBotDifficulty(config_.botDifficulty);
                ConfigureCoachLlm();
                const int oldTarget = sim_.GetScoreToWin();
                const int target = config_.mode == MatchMode::BombDefusal &&
                    (action.scoreToWin == TeamManager::kShortScoreToWin ||
                     action.scoreToWin == TeamManager::kScoreToWin) ? action.scoreToWin : oldTarget;
                const auto map = action.mapId.empty() ? sim_.GetMapId() : action.mapId;
                if (map != sim_.GetMapId() || oldTarget != target) {
                    sim_.SetScoreToWin(target);
                    if (ReloadMapInLobby(map)) config_.scoreToWin = target;
                    else sim_.SetScoreToWin(oldTarget);
                }
                ApplyLobbyBotAllocation();
                SendRosterToAll();
            }
            break;
        }
        case PixelNet::Protocol::ActionKind::StartMatch: {
            if (inLobby_ && it->second.isHost) {
                StartMatchFromLobby();
            }
            break;
        }
        case PixelNet::Protocol::ActionKind::KickPlayer: {
            if (it->second.isHost && action.targetActorId != kInvalidActorId &&
                action.targetActorId != actorId) {
                PeerKey victimKey{};
                bool found = false;
                for (const auto& kv : peerToActor_) {
                    if (kv.second.actorId == action.targetActorId) {
                        victimKey = kv.first;
                        found = true;
                        break;
                    }
                }
                if (found) {
                    kickedPeers_.insert(victimKey);
                    pendingHandshakes_.erase(victimKey);
                    if (victimKey.transportIndex < transports_.size() &&
                        transports_[victimKey.transportIndex]) {
                        transports_[victimKey.transportIndex]->Disconnect(
                            victimKey.peerId, PixelNet::DisconnectReason::Kicked);
                        transports_[victimKey.transportIndex]->Flush();
                    }
                    HandleDisconnect(victimKey, true);
                }
            }
            break;
        }
        case PixelNet::Protocol::ActionKind::Chat: {
            std::string trimmed = action.text;
            while (!trimmed.empty() && (trimmed.front() == ' ' || trimmed.front() == '\t' || trimmed.front() == '\r' || trimmed.front() == '\n')) {
                trimmed.erase(trimmed.begin());
            }
            while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t' || trimmed.back() == '\r' || trimmed.back() == '\n')) {
                trimmed.pop_back();
            }
            if (trimmed.empty()) break;
            if (trimmed.size() > 160) trimmed.resize(160);

            auto& client = it->second;
            while (!client.recentChatTimes.empty() &&
                   (serverClockSec_ - client.recentChatTimes.front()) > 5.0) {
                client.recentChatTimes.pop_front();
            }
            if ((serverClockSec_ - client.lastChatSec) < kChatMinIntervalSec ||
                client.recentChatTimes.size() >= 4u) {
                break; // 频控防刷屏
            }
            client.lastChatSec = serverClockSec_;
            client.recentChatTimes.push_back(serverClockSec_);

            const auto* sender = sim_.FindActor(actorId);
            PixelNet::Protocol::ChatBroadcast msg;
            msg.senderId = actorId;
            msg.senderTeam = sender ? sender->team : Team::None;
            msg.teamOnly = action.teamOnly;
            msg.senderName = client.name;
            msg.text = std::move(trimmed);
            SendChatToClients(msg);
            break;
        }
        case PixelNet::Protocol::ActionKind::TacticalPing: {
            auto& client = it->second;
            if ((serverClockSec_ - client.lastPingActionSec) < kPingMinIntervalSec) {
                break; // 标点频控
            }
            const auto* sender = sim_.FindActor(actorId);
            if (!sender || (sender->team != Team::T && sender->team != Team::CT)) break;
            client.lastPingActionSec = serverClockSec_;

            PixelNet::Protocol::TacticalPingBroadcast msg;
            msg.senderId = actorId;
            msg.senderTeam = sender->team;
            msg.kind = static_cast<PixelNet::Protocol::TacticalPingKind>(
                std::min<std::uint8_t>(action.pingKind,
                                       static_cast<std::uint8_t>(PixelNet::Protocol::TacticalPingKind::DefendRetake)));
            msg.x = std::clamp(action.pingX, 0.0f, 16000.0f);
            msg.y = std::clamp(action.pingY, 0.0f, 16000.0f);
            msg.senderName = client.name;
            SendTacticalPingToTeam(msg);
            break;
        }
        default:
            break;
    }
}

void ServerSession::ApplyLobbyBotAllocation() {
    auto& actors = sim_.GetActors();
    auto isConnectedHuman = [&](ActorId id) {
        for (const auto& kv : peerToActor_) {
            if (kv.second.actorId == id) return true;
        }
        return false;
    };

    int humanT = 0, humanCT = 0;
    for (const auto& a : actors) {
        if (!isConnectedHuman(a.id)) continue;
        if (a.team == Team::T) ++humanT;
        else if (a.team == Team::CT) ++humanCT;
    }

    const int maxSlots = static_cast<int>(std::min<std::size_t>(actors.size(), config_.maxPlayers));
    const int humanCount = humanT + humanCT;
    const int freeSlots = std::max(0, maxSlots - humanCount);

    int targetCtBots = 0;
    int targetTBots = 0;
    const bool explicitPerTeam = (config_.ctBotCount != 255 || config_.tBotCount != 255);
    if (explicitPerTeam) {
        const int maxPerSide = 5;
        targetCtBots = std::clamp(
            config_.ctBotCount == 255 ? 0 : static_cast<int>(config_.ctBotCount),
            0, std::max(0, maxPerSide - humanCT));
        targetTBots = std::clamp(
            config_.tBotCount == 255 ? 0 : static_cast<int>(config_.tBotCount),
            0, std::max(0, maxPerSide - humanT));
        // 若总 BOT 数超出剩余槽位，按超出量裁剪
        while (targetCtBots + targetTBots > freeSlots) {
            if (targetCtBots >= targetTBots && targetCtBots > 0) --targetCtBots;
            else if (targetTBots > 0) --targetTBots;
            else break;
        }
    } else {
        const int targetBots = config_.botFill
            ? std::clamp(static_cast<int>(config_.botCount), 0, freeSlots)
            : 0;
        int curCT = humanCT;
        int curT = humanT;
        for (int i = 0; i < targetBots; ++i) {
            if (curCT <= curT) {
                ++targetCtBots;
                ++curCT;
            } else {
                ++targetTBots;
                ++curT;
            }
        }
    }

    int remCT = targetCtBots;
    int remT = targetTBots;
    for (auto& a : actors) {
        if (isConnectedHuman(a.id)) continue;
        if (remCT > 0 || remT > 0) {
            // 优先保留该槽位原阵营以减少不必要的跨边移动；若原阵营已满则分配另一边
            Team botTeam = Team::CT;
            if (a.team == Team::CT && remCT > 0) {
                botTeam = Team::CT;
            } else if (a.team == Team::T && remT > 0) {
                botTeam = Team::T;
            } else if (remCT > 0) {
                botTeam = Team::CT;
            } else {
                botTeam = Team::T;
            }
            if (botTeam == Team::CT) --remCT;
            else --remT;

            sim_.SetActorController(a.id, ControllerKind::Bot, 0,
                                    botTeam == Team::CT ? "哨兵" : "行者");
            a.team = botTeam;
            if (a.id == sim_.GetLocalActorId()) sim_.SetPlayerTeam(botTeam);
            a.spriteKey = (botTeam == Team::CT) ? 0 : 1;
            // 务必把角色放回新阵营对应的出生点，避免 T/CT 出生点交叉混乱
            sim_.SpawnPlayer(a);
        } else {
            sim_.SetActorController(a.id, ControllerKind::Empty, 0, "");
            a.alive = false;
            a.health = 0;
        }
    }
}

bool ServerSession::ReloadMapInLobby(const std::string& newMapId) {
    // 严格校验地图白名单，禁止路径穿越（../、绝对路径等）读取服务器任意文件
    const bool sameMap = newMapId == sim_.GetMapId();
    bool allowed = sameMap;
    for (int i = 0; i < kMapCatalogCount; ++i) {
        if (newMapId == kMapCatalog[i].id) {
            allowed = true;
            break;
        }
    }
    if (!allowed) {
        std::cerr << "[PixelServer] 拒绝切换未知/非法地图 ID: " << newMapId << std::endl;
        return false;
    }
    const std::string newPath = sameMap ? resolvedMapPath_ : ResolveMapPathFromArg(newMapId);
    std::uint32_t newCrc = mapCrc32_;
    if (!sameMap && !PixelNet::Protocol::ComputeFileCrc32(newPath, newCrc)) {
        return false;
    }
    struct SavedHuman {
        ActorId id = kInvalidActorId;
        Team team = Team::CT;
        std::string name;
    };
    std::vector<SavedHuman> humans;
    for (const auto& kv : peerToActor_) {
        const auto* a = sim_.FindActor(kv.second.actorId);
        humans.push_back({kv.second.actorId, a ? a->team : Team::CT, kv.second.name});
    }

    // 先校验并加载新地图，成功后再提交修改服务端配置，防止加载失败污染 mapCrc32_ 与路径状态
    if (sameMap) sim_.Reset();
    else if (!sim_.LoadMapHeadless(newPath, true)) {
        return false;
    }
    for (auto& kv : peerToActor_) kv.second.ready = false;
    lastSentBulletVisualId_ = 0;
    (void)sim_.DrainEvents();
    config_.mapArg = newMapId;
    resolvedMapPath_ = newPath;
    mapCrc32_ = newCrc;
    for (auto& a : sim_.GetActors()) {
        sim_.SetActorController(a.id, ControllerKind::Empty, 0, "");
        a.alive = false;
        a.health = 0;
    }
    for (const auto& h : humans) {
        if (auto* a = sim_.FindActor(h.id)) {
            sim_.SetActorController(a->id, ControllerKind::Human, 0, h.name);
            a->team = h.team;
            if (a->id == sim_.GetLocalActorId()) sim_.SetPlayerTeam(h.team);
            a->spriteKey = (h.team == Team::CT) ? 0 : 1;
            sim_.SpawnPlayer(*a);
        }
    }
    return true;
}

void ServerSession::StartMatchFromLobby() {
    if (!inLobby_) return;
    for (const auto& kv : peerToActor_) {
        if (!kv.second.isHost && !kv.second.ready) return;
    }
    ApplyLobbyBotAllocation();

    // 权威校验：CT 与 T 双方均至少存在 1 名玩家或 BOT 才允许开局
    int activeCT = 0;
    int activeT  = 0;
    for (const auto& a : sim_.GetActors()) {
        if (!a.IsActive()) continue;
        if (a.team == Team::CT) ++activeCT;
        else if (a.team == Team::T) ++activeT;
    }
    if (activeCT < 1 || activeT < 1) {
        SendRosterToAll();
        return;
    }

    sim_.SetBotDifficulty(std::clamp<int>(config_.botDifficulty, 0, 3));
    sim_.SetCoachLlmEnabled(config_.useLlmCoach);

    for (auto& a : sim_.GetActors()) {
        if (!a.IsActive()) continue;
        a.report = a.settledReport = {};
        a.tracking = {};
        a.kills = 0;
        a.deaths = 0;
        a.money = sim_.GetStartMoney();
        if (a.id == sim_.GetLocalActorId()) sim_.SetPlayerTeam(a.team);
        sim_.SpawnPlayer(a);
    }
    if (sim_.GetMatchMode() == MatchMode::BombDefusal) {
        sim_.AssignBombCarrier();
    }
    (void)sim_.DrainEvents();
    inLobby_ = false;
    // 保持 serverTick_ 单调递增（不归零），避免客户端 EntityInterpolator 将首帧判为旧帧丢弃
    ++serverTick_;
    matchStartTick_ = serverTick_;
    lagHistory_.Clear();
    lagHistory_.Record(serverTick_, sim_);
    teamVisibleGrace_[0].fill(0.0f);
    teamVisibleGrace_[1].fill(0.0f);
    UpdateTeamVisibilityGrace(0.0f, true);

    SendRosterToAll();
    const auto baseSnap = BuildBaseSnapshot();
    for (const auto& kv : peerToActor_) {
        SendSnapshotToClient(kv.second, baseSnap);
    }
    for (auto* t : transports_) {
        if (t && t->IsRunning()) t->Flush();
    }
}

void ServerSession::SendChatToClients(const PixelNet::Protocol::ChatBroadcast& msg) {
    const auto packet = PixelNet::Protocol::EncodeChatBroadcast(msg);
    for (const auto& kv : peerToActor_) {
        if (msg.teamOnly) {
            const auto* target = sim_.FindActor(kv.second.actorId);
            if (!target || target->team != msg.senderTeam) continue;
        }
        const auto ti = kv.first.transportIndex;
        if (ti < transports_.size() && transports_[ti] && transports_[ti]->IsRunning()) {
            transports_[ti]->Send(kv.first.peerId, PixelNet::Channel::Reliable,
                                  PixelNet::DeliveryMode::Reliable, packet);
        }
    }
}

void ServerSession::SendTacticalPingToTeam(const PixelNet::Protocol::TacticalPingBroadcast& msg) {
    const auto packet = PixelNet::Protocol::EncodeTacticalPingBroadcast(msg);
    for (const auto& kv : peerToActor_) {
        const auto* target = sim_.FindActor(kv.second.actorId);
        if (!target || target->team != msg.senderTeam) continue;
        const auto ti = kv.first.transportIndex;
        if (ti < transports_.size() && transports_[ti] && transports_[ti]->IsRunning()) {
            transports_[ti]->Send(kv.first.peerId, PixelNet::Channel::Reliable,
                                  PixelNet::DeliveryMode::Reliable, packet);
        }
    }
}

void ServerSession::SendCoachBroadcastToTeam(const PixelNet::Protocol::CoachBroadcast& msg) {
    if (msg.text.empty() || msg.team == Team::None) return;
    const auto packet = PixelNet::Protocol::EncodeCoachBroadcast(msg);
    for (const auto& kv : peerToActor_) {
        const auto* target = sim_.FindActor(kv.second.actorId);
        if (!target || target->team != msg.team) continue;
        const auto ti = kv.first.transportIndex;
        if (ti < transports_.size() && transports_[ti] && transports_[ti]->IsRunning()) {
            transports_[ti]->Send(kv.first.peerId, PixelNet::Channel::Reliable,
                                  PixelNet::DeliveryMode::Reliable, packet);
        }
    }
}

void ServerSession::ShutdownCoachLlm() {
    sim_.SetCoachLlmEnabled(false);
    sim_.SetCoachLlm({});
    if (llmCoach_) {
        llmCoach_->WaitIdle(5000);
        llmCoach_->Shutdown();
        llmCoach_.reset();
    }
}

void ServerSession::ConfigureCoachLlm() {
    if (!config_.useLlmCoach) {
        ShutdownCoachLlm();
        return;
    }
    if (llmCoach_) {
        sim_.SetCoachLlmEnabled(true);
        return;
    }

    LLMConfig llmCfg = LLMConfig::FromFile(PathUtils::ResolveAppPath("assets/config/llm.ini"));
    if (llmCfg.serverExePath.empty()) {
        llmCfg.serverExePath = "llm_bot/llama.cpp/llama-server.exe";
    }
    llmCfg.serverExePath = PathUtils::ResolveAppPath(llmCfg.serverExePath);

    // 优先自动发现 PIX-49 0.5B 量化模型（V2 多风格正式版 -> V1 稳健版 -> 通用 0.5B -> llm.ini）
    static const char* kPreferred05b[] = {
        "llm_bot/models/pixel-coach-0.5b-v2-q4_k_m.gguf",
        "llm_bot/models/pixel-coach-0.5b-v1-q4_k_m.gguf",
        "llm_bot/models/pixel-coach-0.5b-q4_k_m.gguf",
    };
    bool isCompact05b = false;
    std::string chosenModel;
    for (const char* rel : kPreferred05b) {
        const std::string p = PathUtils::ResolveAppPath(rel);
        std::error_code ec;
        if (std::filesystem::is_regular_file(p, ec) && !ec) {
            chosenModel = p;
            isCompact05b = true;
            break;
        }
    }
    if (chosenModel.empty() && !llmCfg.modelPath.empty()) {
        const std::string p = PathUtils::ResolveAppPath(llmCfg.modelPath);
        std::error_code ec;
        if (std::filesystem::is_regular_file(p, ec) && !ec) {
            chosenModel = p;
            std::string low = p;
            std::transform(low.begin(), low.end(), low.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            isCompact05b = (low.find("0.5b") != std::string::npos ||
                            low.find("pixel-coach") != std::string::npos);
        }
    }

    std::error_code exeEc;
    if (chosenModel.empty() || !std::filesystem::is_regular_file(llmCfg.serverExePath, exeEc) || exeEc) {
        std::cout << "[PixelServer] 未找到 0.5B LLM 模型或 llama-server，自动降级为 RuleCoach"
                  << std::endl;
        sim_.SetCoachLlmEnabled(false);
        return;
    }

    llmCfg.modelPath = chosenModel;
    llmCfg.autoLaunch = true;
    llmCfg.killOnExit = true;
    llmCfg.jsonSchema = true;
    llmCfg.parallelSlots = 2;
    if (isCompact05b) {
        // PIX-49：服务端纯 CPU 异步运行 0.5B（低内存 ≤600MB、限 2 线程不抢 60Hz 对局 Tick）
        llmCfg.ngl = 0;
        llmCfg.ctxTokens = 2048;
        llmCfg.threads = 2;
        llmCfg.temperature = 0.65f;
    }
    // 非阻塞启动：避免在 60Hz 服务端主线程中同步等待 15s 导致远端玩家 ENet 超时断线
    llmCfg.startupWaitSec = 0;

    auto ctrl = std::make_unique<LLMBotController>();
    if (!ctrl->Initialize(llmCfg)) {
        std::cout << "[PixelServer] LLM 教练启动失败，自动降级为 RuleCoach" << std::endl;
        sim_.SetCoachLlmEnabled(false);
        return;
    }

    llmCoach_ = std::move(ctrl);
    sim_.SetCoachCompactPrompt(isCompact05b);
    sim_.SetCoachLlmEnabled(true);
    sim_.SetCoachLlm([this](const std::string& sys, const std::string& usr, int maxTok,
                            const std::string& schema, std::function<void(const std::string&)> cb) {
        if (!llmCoach_) {
            if (cb) cb(std::string());
            return;
        }
        llmCoach_->AskRaw(sys, usr, maxTok, std::move(cb), "ServerCoach", schema);
    });
    std::cout << "[PixelServer] 服务端异步 LLM 教练已启用 ("
              << (isCompact05b ? "0.5B 纯CPU精简模式" : "标准模式")
              << "): " << chosenModel << std::endl;
    // 异步 1-token 预热请求：把首次 ~7s 的 CPU KV/内核冷启动提前消化在建房阶段，避免第 1 回合超时
    if (isCompact05b && llmCoach_) {
        llmCoach_->AskRaw("你是战术教练。", "预热", 1, [](const std::string&) {}, "Warmup");
    }
}

ActorId ServerSession::AllocateActorSlotForHuman(Team preferredTeam, const std::string& name) {
    auto& actors = sim_.GetActors();

    auto isReservedSlot = [&](ActorId id) {
        for (const auto& kv : reconnectSlots_) {
            if (kv.second.actorId == id && serverClockSec_ < kv.second.expiresAtSec) {
                return true;
            }
        }
        return false;
    };

    auto balanceTeam = [&]() -> Team {
        if (preferredTeam == Team::T || preferredTeam == Team::CT) return preferredTeam;
        int humansT = 0, humansCT = 0;
        for (const auto& a : actors) {
            if (!a.IsHuman()) continue;
            if (a.team == Team::T) ++humansT;
            else if (a.team == Team::CT) ++humansCT;
        }
        return (humansT <= humansCT) ? Team::T : Team::CT;
    };

    const Team assignTeam = balanceTeam();
    auto beginPlayer = [](CS2DSimulation::Player& a) {
        a.kills = a.deaths = 0;
        a.report = a.settledReport = {};
        a.tracking = {};
    };

    // 1. 优先分配空闲 (Empty) 槽位（跳过 2 分钟重连保留位）
    for (auto& a : actors) {
        if (a.controller != ControllerKind::Empty) continue;
        if (isReservedSlot(a.id)) continue;
        if (sim_.SetActorController(a.id, ControllerKind::Human, 0, name)) {
            beginPlayer(a);
            a.team = assignTeam;
            if (a.id == sim_.GetLocalActorId()) sim_.SetPlayerTeam(assignTeam);
            a.spriteKey = (assignTeam == Team::CT) ? 0 : 1;
            sim_.SpawnPlayer(a);
            return a.id;
        }
    }

    // 2. 优先顶替同阵营非保留 BOT（Drop-in 中途加入）
    for (bool requireSameTeam : {true, false}) {
        for (auto& a : actors) {
            if (!a.IsBot()) continue;
            if (isReservedSlot(a.id)) continue;
            if (requireSameTeam && a.team != assignTeam) continue;
            const Team oldTeam = a.team;
            const bool hadBomb = (sim_.GetBombCarrierId() == a.id);
            if (sim_.SetActorController(a.id, ControllerKind::Human, 0, name)) {
                beginPlayer(a);
                a.team = assignTeam;
                if (a.id == sim_.GetLocalActorId()) sim_.SetPlayerTeam(assignTeam);
                a.spriteKey = (assignTeam == Team::CT) ? 0 : 1;
                if (oldTeam != assignTeam || sim_.IsFrozen()) {
                    sim_.SpawnPlayer(a);
                    if (hadBomb && assignTeam != Team::T) {
                        sim_.AssignBombCarrier();
                    }
                }
                if (sim_.GetBombCarrierId() == a.id && assignTeam == Team::T && !sim_.IsBombPlanted()) {
                    a.weapons[4] = WeaponId::C4;
                }
                return a.id;
            }
        }
    }

    return kInvalidActorId;
}

void ServerSession::ReleaseActorSlot(ActorId actorId) {
    auto* a = sim_.FindActor(actorId);
    if (!a) return;
    sim_.ClearActorTransientOnDisconnect(actorId, !config_.botFill);
    if (config_.botFill) {
        const Team keepTeam = a->team;
        sim_.SetActorController(actorId, ControllerKind::Bot, 0,
                                keepTeam == Team::CT ? "哨兵" : "行者");
        a->team = keepTeam;
    } else {
        sim_.SetActorController(actorId, ControllerKind::Empty, 0, "");
        a->alive = false;
        a->health = 0;
    }
}

void ServerSession::SendRosterToAll() {
    PixelNet::Protocol::RosterUpdate roster;
    roster.inLobby = inLobby_;
    roster.matchStartTick = matchStartTick_;
    roster.scoreToWin = static_cast<std::uint8_t>(sim_.GetScoreToWin());
    roster.hostActorId = hostActorId_;
    roster.roomName = config_.roomName;
    roster.mapId = sim_.GetMapId();
    roster.botFill = config_.botFill;
    roster.botCount = config_.botCount;
    roster.botDifficulty = config_.botDifficulty;
    roster.useLlmCoach = config_.useLlmCoach;

    std::uint8_t actualCtBots = 0;
    std::uint8_t actualTBots = 0;
    for (const auto& a : sim_.GetActors()) {
        if (a.controller == ControllerKind::Bot) {
            if (a.team == Team::CT) ++actualCtBots;
            else if (a.team == Team::T) ++actualTBots;
        }
        PixelNet::Protocol::RosterEntry entry;
        entry.id = a.id;
        entry.controller = a.controller;
        entry.team = a.team;
        entry.name = a.name;
        for (const auto& kv : peerToActor_) {
            if (kv.second.actorId == a.id) {
                entry.ready = kv.second.ready;
                entry.isHost = kv.second.isHost;
                entry.pingMs = static_cast<std::uint16_t>(
                    std::clamp<long>(std::lround(kv.second.rttMs), 0l, 999l));
                break;
            }
        }
        roster.entries.push_back(std::move(entry));
    }
    roster.ctBotCount = actualCtBots;
    roster.tBotCount = actualTBots;
    const auto packet = PixelNet::Protocol::EncodeRosterUpdate(roster);
    for (auto* t : transports_) {
        if (t && t->IsRunning()) {
            t->Broadcast(PixelNet::Channel::Reliable, PixelNet::DeliveryMode::Reliable, packet);
        }
    }
}

PixelNet::Protocol::WorldSnapshot ServerSession::BuildBaseSnapshot() const {
    PixelNet::Protocol::WorldSnapshot snap;
    snap.serverTick = serverTick_;
    snap.roundPhase = static_cast<std::uint8_t>(sim_.GetRoundPhase());
    snap.roundNumber = static_cast<std::uint8_t>(std::clamp(sim_.GetRoundNumber(), 1, 255));
    snap.scoreT = static_cast<std::uint8_t>(std::clamp(sim_.GetScoreT(), 0, 255));
    snap.scoreCT = static_cast<std::uint8_t>(std::clamp(sim_.GetScoreCT(), 0, 255));
    snap.lastRoundWinner = sim_.GetLastRoundWinner();
    snap.matchOver = sim_.IsMatchOver();
    snap.roundRemaining = sim_.GetRoundRemaining();
    snap.roundElapsed = sim_.GetRoundElapsed();

    snap.bombPlanted = sim_.IsBombPlanted();
    snap.bombDropped = sim_.IsBombDropped();
    snap.bombIntel   = sim_.HasBombIntel();
    snap.bombCarrierId = sim_.GetBombCarrierId();
    snap.activeDefuserId = sim_.GetActiveDefuser();
    snap.bombTimer = sim_.GetBombTimer();
    snap.bombX = sim_.IsBombDropped() && !sim_.IsBombPlanted() ? sim_.BombDropX() : sim_.GetBombX();
    snap.bombY = sim_.IsBombDropped() && !sim_.IsBombPlanted() ? sim_.BombDropY() : sim_.GetBombY();
    snap.defuseProgress = sim_.GetDefuseProgress();
    snap.defuseRemaining = sim_.GetDefuseRemaining();
    snap.plantProgress = (snap.bombCarrierId != kInvalidActorId)
        ? sim_.GetPlantProgressFor(snap.bombCarrierId)
        : 0.0f;

    for (const auto& a : sim_.GetActors()) {
        PixelNet::Protocol::ActorNetState st;
        st.id = a.id;
        st.active = a.IsActive();
        st.alive = a.alive;
        st.isHuman = a.IsHuman();
        if (st.isHuman) for (const auto& entry:peerToActor_) {
            const auto& owner=entry.second;
            if(owner.actorId==a.id){st.uniform=owner.appearance.uniforms[a.team==Team::T];break;}
        }
        st.helmet = a.helmet;
        st.hasDefuseKit = a.hasDefuseKit;
        st.reloading = a.reloading;
        st.holdingC4 = a.holdingC4;
        st.scoped = a.scoped;
        st.team = a.team;
        st.animState = static_cast<std::uint8_t>(a.animState);
        st.weaponSlot = static_cast<std::uint8_t>(std::clamp(a.weaponSlot, 0, 4));
        st.scopeLevel = static_cast<std::uint8_t>(std::clamp(a.scopeLevel, 0, 2));
        st.x = a.x;
        st.y = a.y;
        st.vx = a.vx;
        st.vy = a.vy;
        st.aimAngle = a.EffectiveAim();
        st.health = static_cast<std::uint16_t>(std::clamp(a.health, 0, 65535));
        st.armor = static_cast<std::uint8_t>(std::clamp(a.armor, 0, 255));
        st.weapons = {a.weapons[0], a.weapons[1], a.weapons[2]};
        for(int i=0;i<3;i++) st.skins[i]=a.equipment[i].skin;
        st.activeGrenade = a.ActiveGrenade();
        st.grenadeCount = static_cast<std::uint8_t>(std::clamp(a.grenadeCount, 0, 4));
        st.grenadeSlot = static_cast<std::uint8_t>(std::clamp(a.grenadeSlot, 0, 3));
        for (int gi = 0; gi < 4; ++gi) {
            st.grenades[gi] = a.grenades[gi];
        }
        st.ammo = static_cast<std::uint16_t>(std::clamp(a.ammo, 0, 65535));
        st.reserve = static_cast<std::uint16_t>(std::clamp(a.reserve, 0, 65535));
        st.money = static_cast<std::uint16_t>(std::clamp(a.money, 0, 65535));
        st.kills = static_cast<std::uint8_t>(std::clamp(a.kills, 0, 255));
        st.deaths = static_cast<std::uint8_t>(std::clamp(a.deaths, 0, 255));
        st.flashU8 = static_cast<std::uint8_t>(
            std::clamp<long>(std::lround(a.flashTimer * 20.0f), 0l, 255l));
        st.reloadProgressU8 = static_cast<std::uint8_t>(
            std::clamp<long>(std::lround(sim_.GetReloadProgressFor(a.id) * 255.0f), 0l, 255l));
        snap.actors.push_back(st);
    }

    for (const auto& g : sim_.GetGrenades()) {
        if (!g.active) continue;
        snap.grenades.push_back({g.type, g.x, g.y, g.vx, g.vy, g.spin});
    }
    for (const auto& s : sim_.GetSmokes()) {
        snap.smokes.push_back({s.x, s.y, s.radius, s.age, s.life});
    }
    for (const auto& f : sim_.GetFires()) {
        snap.fires.push_back({f.x, f.y, f.radius, f.age, f.life});
    }
    for (const auto& d : sim_.GetDrops()) {
        if (!d.defuseKit && d.id == WeaponId::None) continue;
        snap.drops.push_back({d.defuseKit, d.isGrenade, d.id, d.x, d.y, d.rot,d.equipment.skin});
    }
    for (const auto& dc : sim_.GetDecoys()) {
        snap.decoys.push_back({dc.x, dc.y});
    }
    return snap;
}

void ServerSession::UpdateTeamVisibilityGrace(float dt, bool resetAll) {
    if (resetAll) {
        teamVisibleGrace_[0].fill(0.0f);
        teamVisibleGrace_[1].fill(0.0f);
    } else if (dt > 0.0f) {
        for (auto& sideArr : teamVisibleGrace_) {
            for (float& g : sideArr) {
                g = std::max(0.0f, g - dt);
            }
        }
    }

    const auto& actors = sim_.GetActors();
    for (int side = 0; side < 2; ++side) {
        const Team sideTeam = (side == 0) ? Team::T : Team::CT;
        for (const auto& target : actors) {
            if (!target.IsActive() || target.team == sideTeam ||
                target.id < 0 || target.id >= static_cast<int>(kMaxActors)) {
                continue;
            }
            for (const auto& obs : actors) {
                if (!obs.IsActive() || !obs.alive || obs.team != sideTeam) continue;
                const bool visibleNow = target.alive
                    ? sim_.CanSeeActor(obs, target)
                    : sim_.CanSeePoint(obs, target.x, target.y);
                if (visibleNow) {
                    teamVisibleGrace_[static_cast<std::size_t>(side)][static_cast<std::size_t>(target.id)] =
                        kFogGraceSeconds;
                    break;
                }
            }
        }
    }
}

bool ServerSession::IsActorVisibleToClient(const ConnectedClient& client,
                                           const CS2DSimulation::Player& target) const {
    if (target.id == client.actorId) return true;
    const auto* viewer = sim_.FindActor(client.actorId);
    if (!viewer) return false;
    if (sim_.IsMatchOver()) return true;

    if (sim_.GetMatchMode() == MatchMode::DeathMatch) {
        if (!viewer->alive) return false;
        return target.alive ? sim_.CanSeeActor(*viewer, target)
                            : sim_.CanSeePoint(*viewer, target.x, target.y);
    }

    if (viewer->team != Team::T && viewer->team != Team::CT) return false;
    if (target.team == viewer->team) return true;
    if (target.id < 0 || target.id >= static_cast<int>(kMaxActors)) return false;

    const std::size_t side = (viewer->team == Team::T) ? 0u : 1u;
    return teamVisibleGrace_[side][static_cast<std::size_t>(target.id)] > 0.0f;
}

void ServerSession::BuildSnapshotForClient(
    const ConnectedClient& client,
    const PixelNet::Protocol::WorldSnapshot& baseSnap,
    PixelNet::Protocol::WorldSnapshot& snap) const {
    snap = baseSnap;
    const auto* viewer = sim_.FindActor(client.actorId);
    const Team viewerTeam = viewer ? viewer->team : Team::None;

    if (viewer) snap.report = viewer->settledReport;
    snap.coachOrder = sim_.GetCoachHudText(viewerTeam);
    std::uint16_t visibleMask = 0;
    for (std::size_t i = 0; i < snap.actors.size(); ++i) {
        auto& a = snap.actors[i];
        const auto* target = sim_.FindActor(a.id);
        const bool vis = (target != nullptr) && IsActorVisibleToClient(client, *target);
        a.visible = vis;
        if (vis) {
            if (i < 16) visibleMask |= static_cast<std::uint16_t>(1u << i);
        } else {
            // 战争迷雾外敌方：彻底清除位置、速度、朝向、装备、血甲与 C4 携行等全部敏感数据
            a.skins = {};
            a.uniform=0;
            a.helmet = false;
            a.hasDefuseKit = false;
            a.reloading = false;
            a.holdingC4 = false;
            a.scoped = false;
            a.scopeLevel = 0;
            a.animState = 0;
            a.weaponSlot = 2;
            a.x = 0.0f;
            a.y = 0.0f;
            a.vx = 0.0f;
            a.vy = 0.0f;
            a.aimAngle = 0.0f;
            a.health = 0;
            a.armor = 0;
            a.weapons = {WeaponId::None, WeaponId::None, WeaponId::Knife};
            a.activeGrenade = WeaponId::None;
            a.grenades.fill(WeaponId::None);
            a.grenadeSlot = 0;
            a.grenadeCount = 0;
            a.ammo = 0;
            a.reserve = 0;
            a.money = 0;
            a.flashU8 = 0;
            a.reloadProgressU8 = 0;
        }
    }
    snap.visibleActorMask = visibleMask;

    // 阵营敏感任务信息隔离：防透视窥探 C4 位置与拆包进度/身份
    if (!sim_.IsMatchOver()) {
        if (viewerTeam != Team::T) {
            bool carrierVisible = false;
            if (snap.bombCarrierId != kInvalidActorId) {
                if (const auto* carrier = sim_.FindActor(snap.bombCarrierId)) {
                    carrierVisible = IsActorVisibleToClient(client, *carrier);
                }
            }
            if (!carrierVisible) {
                snap.bombCarrierId = kInvalidActorId;
                snap.plantProgress = 0.0f;
            }
            if (snap.bombDropped && !snap.bombIntel) {
                snap.bombX = 0.0f;
                snap.bombY = 0.0f;
            }
        }
        if (viewerTeam != Team::CT) {
            snap.activeDefuserId = kInvalidActorId;
            snap.defuseProgress = 0.0f;
            snap.defuseRemaining = 0.0f;
        }
    }

    snap.lastAckInputSeq = client.lastAckInputSeq;
}

void ServerSession::SendSnapshotToClient(const ConnectedClient& client,
                                         const PixelNet::Protocol::WorldSnapshot& baseSnap) {
    if (client.key.transportIndex >= transports_.size()) return;
    PixelNet::ITransport* t = transports_[client.key.transportIndex];
    if (!t || !t->IsRunning()) return;

    BuildSnapshotForClient(client, baseSnap, clientSnapScratch_);
    const auto base=PixelNet::Protocol::EncodeWorldSnapshot(clientSnapScratch_);
    const auto packet=client.appearance.wrap(clientSnapScratch_,base,[&](const Skin::Bytes& def){
        return t->Send(client.key.peerId,PixelNet::Channel::Reliable,PixelNet::DeliveryMode::Reliable,def);
    });
    if (!packet.empty()) {
        t->Send(client.key.peerId, PixelNet::Channel::Unreliable,
                PixelNet::DeliveryMode::Unreliable, packet);
    }
}

void ServerSession::SendEventBatchToClient(
    const ConnectedClient& client,
    const std::vector<SimEvent>& simEvents,
    const std::vector<PixelNet::Protocol::BulletImpactEvent>& newImpacts) const {
    if (client.key.transportIndex >= transports_.size()) return;
    PixelNet::ITransport* t = transports_[client.key.transportIndex];
    if (!t || !t->IsRunning()) return;

    const auto* viewer = sim_.FindActor(client.actorId);
    const Team viewerTeam = viewer ? viewer->team : Team::None;
    const auto& actors = sim_.GetActors();

    auto isSameTeam = [&](ActorId id) {
        if (id == client.actorId) return true;
        if (sim_.GetMatchMode() == MatchMode::DeathMatch) return false;
        const auto* p = sim_.FindActor(id);
        return p && viewerTeam != Team::None && p->team == viewerTeam;
    };
    auto isVisibleActor = [&](ActorId id) {
        const auto* p = sim_.FindActor(id);
        return p && IsActorVisibleToClient(client, *p);
    };
    auto withinTeamHearing = [&](float x, float y, float maxDist) {
        const float maxD2 = maxDist * maxDist;
        bool hasAliveTeammate = false;
        for (const auto& a : actors) {
            if (!a.IsActive() || !a.alive) continue;
            if (sim_.GetMatchMode() == MatchMode::DeathMatch) {
                if (a.id != client.actorId) continue;
            } else {
                if (viewerTeam == Team::None || a.team != viewerTeam) continue;
            }
            hasAliveTeammate = true;
            const float dx = a.x - x;
            const float dy = a.y - y;
            if (dx * dx + dy * dy <= maxD2) return true;
        }
        if (!hasAliveTeammate && viewer) {
            const float dx = viewer->x - x;
            const float dy = viewer->y - y;
            return dx * dx + dy * dy <= maxD2;
        }
        return false;
    };

    auto teamCanSeePoint = [&](float x, float y) {
        bool hasAliveTeammate = false;
        for (const auto& a : actors) {
            if (!a.IsActive() || !a.alive) continue;
            if (sim_.GetMatchMode() == MatchMode::DeathMatch) {
                if (a.id != client.actorId) continue;
            } else {
                if (viewerTeam == Team::None || a.team != viewerTeam) continue;
            }
            hasAliveTeammate = true;
            if (sim_.CanSeePoint(a, x, y)) return true;
        }
        if (!hasAliveTeammate && viewer) {
            return sim_.CanSeePoint(*viewer, x, y);
        }
        return false;
    };

    PixelNet::Protocol::NetSimEventBatch batch;
    batch.serverTick = serverTick_;
    batch.bulletImpacts.reserve(newImpacts.size());
    if (sim_.IsMatchOver()) {
        batch.bulletImpacts = newImpacts;
    } else {
        // 防透视裁剪：仅下发起点或终点在己方听距或视野内的弹道，屏蔽跨半图墙后枪线
        for (const auto& imp : newImpacts) {
            if (withinTeamHearing(imp.fromX, imp.fromY, kHearingEventMaxDist) ||
                withinTeamHearing(imp.toX, imp.toY, kHearingEventMaxDist) ||
                teamCanSeePoint(imp.fromX, imp.fromY) ||
                teamCanSeePoint(imp.toX, imp.toY)) {
                batch.bulletImpacts.push_back(imp);
            }
        }
    }
    batch.events.reserve(simEvents.size());

    for (const auto& ev : simEvents) {
        SimEvent outEv = ev;
        bool keep = true;
        switch (ev.type) {
            case SimEventType::BuyResult:
                keep = isSameTeam(ev.actorId);
                break;

            case SimEventType::ShotFired:
                if (!sim_.IsMatchOver() && !isSameTeam(ev.actorId) && !isVisibleActor(ev.actorId)) {
                    const float hearDist = std::max(
                        GunshotRadius(WeaponDB::Get(ev.weapon)), kFootstepHearingMaxDist);
                    keep = withinTeamHearing(ev.x, ev.y, hearDist);
                }
                break;

            case SimEventType::RecoilImpulse:
            case SimEventType::ScopeReset:
                keep = (ev.actorId == client.actorId);
                break;

            case SimEventType::FootstepEvent:
                if (!isSameTeam(ev.actorId)) {
                    keep = withinTeamHearing(ev.x, ev.y, kFootstepHearingMaxDist);
                }
                break;

            case SimEventType::BombEvent:
                if (!sim_.IsMatchOver()) {
                    if (ev.bombKind == BombEventKind::DefuseActive ||
                        ev.bombKind == BombEventKind::DefuseStopped) {
                        keep = (viewerTeam == Team::CT);
                    } else if (ev.bombKind == BombEventKind::PlantActive ||
                               ev.bombKind == BombEventKind::PlantStopped) {
                        keep = (viewerTeam == Team::T);
                    }
                }
                break;

            case SimEventType::WeaponSwitched:
            case SimEventType::ReloadStarted:
            case SimEventType::ItemPickedUp:
                if (!isSameTeam(ev.actorId) && !isVisibleActor(ev.actorId)) {
                    keep = withinTeamHearing(ev.x, ev.y, 600.0f);
                }
                break;

            case SimEventType::GrenadeEvent:
                if (ev.grenadeKind == GrenadeEventKind::PullPin &&
                    !isSameTeam(ev.actorId) && !isVisibleActor(ev.actorId)) {
                    keep = withinTeamHearing(ev.x, ev.y, 600.0f);
                }
                break;

            case SimEventType::KillFeed:
                if (!isSameTeam(ev.actorId) && !isVisibleActor(ev.actorId)) {
                    outEv.x = 0.0f;
                    outEv.y = 0.0f;
                }
                break;

            default:
                break;
        }
        if (keep) {
            batch.events.push_back(std::move(outEv));
        }
    }

    if (batch.events.empty() && batch.bulletImpacts.empty()) return;
    const auto packet = PixelNet::Protocol::EncodeNetSimEventBatch(batch);
    if (!packet.empty()) {
        t->Send(client.key.peerId, PixelNet::Channel::Reliable,
                PixelNet::DeliveryMode::Reliable, packet);
    }
}
