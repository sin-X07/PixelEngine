#include "ServerSession.hpp"
#include "../CS2D/MapCatalog.hpp"
#include "../Core/PathUtils.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>

namespace {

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

    sim_.SetMatchMode(config_.mode);
    sim_.SetRngSeed(config_.rngSeed);
    sim_.SetScoreToWin(config_.scoreToWin);
    sim_.SetCoachLlmEnabled(config_.useLlmCoach);

    if (!sim_.LoadMapHeadless(resolvedMapPath_, true)) {
        std::cerr << "[PixelServer] 地图加载失败: " << resolvedMapPath_ << std::endl;
        return false;
    }

    // 服务端没有预设本地人类客户端；初始全部槽位按 botFill 设为 BOT 或 Empty 等待接入。
    auto& actors = sim_.GetActors();
    for (auto& actor : actors) {
        if (config_.botFill) {
            if (actor.IsHuman()) {
                const Team keepTeam = actor.team;
                sim_.SetActorController(actor.id, ControllerKind::Bot, 0,
                                        actor.team == Team::CT ? "哨兵" : "行者");
                actor.team = keepTeam;
            }
        } else {
            sim_.SetActorController(actor.id, ControllerKind::Empty, 0, "");
            actor.alive = false;
            actor.health = 0;
        }
    }

    (void)sim_.DrainEvents();
    lastSentBulletVisualId_ = 0;
    for (const auto& bv : sim_.GetBulletVisuals()) {
        lastSentBulletVisualId_ = std::max(lastSentBulletVisualId_, bv.id);
    }

    serverTick_ = 0;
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
                out.push_back(p);
            }
            return true;
        },
        serverTick_);
    initialized_ = true;
    return true;
}

void ServerSession::Shutdown() {
    for (auto* t : transports_) {
        if (t && t->IsRunning()) {
            t->Shutdown();
        }
    }
    transports_.clear();
    peerToActor_.clear();
    pendingInputs_.clear();
    pendingInputQueues_.clear();
    lagHistory_.Clear();
    teamVisibleGrace_[0].fill(0.0f);
    teamVisibleGrace_[1].fill(0.0f);
    sim_.SetLagCompensation({}, 0);
    initialized_ = false;
    serverTick_ = 0;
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

    // 3. 推进权威仿真步进（启用延迟补偿采样源）& 记录 16-tick 碰撞箱历史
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
                out.push_back(p);
            }
            return true;
        },
        serverTick_);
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
            (ev.roundKind == RoundEventKind::RoundStart ||
             ev.roundKind == RoundEventKind::MatchReset)) {
            forceSnap = true;
            break;
        }
    }
    if (forceSnap && sim_.GetRoundNumber() == TeamManager::kHalfRounds + 1) SendRosterToAll();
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
            // 等待 ClientHello 握手完成后才分配 ActorId
            break;

        case PixelNet::NetEventType::Disconnected:
            HandleDisconnect(key);
            break;

        case PixelNet::NetEventType::Packet: {
            PixelNet::Protocol::MsgType msgType{};
            if (!PixelNet::Protocol::PeekMsgType(ev.payload, msgType)) return;

            if (msgType == PixelNet::Protocol::MsgType::ClientHello) {
                PixelNet::Protocol::ClientHello hello;
                if (PixelNet::Protocol::DecodeClientHello(ev.payload, hello)) {
                    HandleClientHello(transportIndex, ev.peer, hello);
                }
                return;
            }
            if (msgType == PixelNet::Protocol::MsgType::PingPong) {
                PixelNet::Protocol::PingPong pp;
                if (PixelNet::Protocol::DecodePingPong(ev.payload, pp) && !pp.isPong) {
                    if (auto peerIt = peerToActor_.find(key); peerIt != peerToActor_.end()) {
                        peerIt->second.rttMs = static_cast<float>(std::min<std::uint32_t>(pp.serverTick, 1000u));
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
        t->Disconnect(peerId, PixelNet::DisconnectReason::ProtocolMismatch);
        t->Flush();
    };

    if (hello.protocolVersion != PixelNet::Protocol::kProtocolVersion) {
        rejectClient(PixelNet::Protocol::RejectReason::ProtocolMismatch,
                     "协议版本不匹配，请更新客户端后再加入");
        return;
    }
    if (hello.mapCrc32 != mapCrc32_ || (!hello.mapId.empty() && hello.mapId != sim_.GetMapId())) {
        rejectClient(PixelNet::Protocol::RejectReason::MapCrcMismatch,
                     "地图校验不一致（CRC32 不匹配），请同步服务端地图：" + sim_.GetMapId());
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
    const ActorId assignedId = AllocateActorSlotForHuman(hello.preferredTeam, cleanName);
    if (assignedId == kInvalidActorId) {
        rejectClient(PixelNet::Protocol::RejectReason::ServerFull, "暂无可用角色槽位");
        return;
    }

    ConnectedClient client;
    client.key = key;
    client.actorId = assignedId;
    client.name = cleanName;
    client.lastAckInputSeq = 0;
    peerToActor_[key] = client;

    PixelNet::Protocol::ServerWelcome welcome;
    welcome.protocolVersion = PixelNet::Protocol::kProtocolVersion;
    welcome.assignedActorId = assignedId;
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

void ServerSession::HandleDisconnect(PeerKey key) {
    auto it = peerToActor_.find(key);
    if (it == peerToActor_.end()) return;
    const ActorId released = it->second.actorId;
    peerToActor_.erase(it);
    pendingInputs_.erase(released);
    pendingInputQueues_.erase(released);
    ReleaseActorSlot(released);
    SendRosterToAll();
}

void ServerSession::HandleInputBundle(PeerKey key, const PixelNet::Protocol::InputBundle& bundle) {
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

    switch (action.kind) {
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
        case PixelNet::Protocol::ActionKind::ReadyToggle:
        case PixelNet::Protocol::ActionKind::Chat:
        case PixelNet::Protocol::ActionKind::TacticalPing:
        default:
            break;
    }
}

ActorId ServerSession::AllocateActorSlotForHuman(Team preferredTeam, const std::string& name) {
    auto& actors = sim_.GetActors();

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

    // 1. 优先分配空闲 (Empty) 槽位（botFill=false 时）
    for (auto& a : actors) {
        if (a.controller == ControllerKind::Empty) {
            if (sim_.SetActorController(a.id, ControllerKind::Human, 0, name)) {
                a.team = assignTeam;
                if (a.id == sim_.GetLocalActorId()) sim_.SetPlayerTeam(assignTeam);
                a.spriteKey = (assignTeam == Team::CT) ? 0 : 1;
                sim_.SpawnPlayer(a);
                return a.id;
            }
        }
    }

    // 2. 优先顶替同阵营 BOT
    for (bool requireSameTeam : {true, false}) {
        for (auto& a : actors) {
            if (!a.IsBot()) continue;
            if (requireSameTeam && a.team != assignTeam) continue;
            const Team oldTeam = a.team;
            const bool hadBomb = (sim_.GetBombCarrierId() == a.id);
            if (sim_.SetActorController(a.id, ControllerKind::Human, 0, name)) {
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
    for (const auto& a : sim_.GetActors()) {
        roster.entries.push_back({a.id, a.controller, a.team, a.name});
    }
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
        snap.drops.push_back({d.defuseKit, d.isGrenade, d.id, d.x, d.y, d.rot});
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

PixelNet::Protocol::WorldSnapshot ServerSession::BuildSnapshotForClient(
    const ConnectedClient& client, PixelNet::Protocol::WorldSnapshot snap) const {
    const auto* viewer = sim_.FindActor(client.actorId);
    const Team viewerTeam = viewer ? viewer->team : Team::None;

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
    return snap;
}

void ServerSession::SendSnapshotToClient(const ConnectedClient& client,
                                         const PixelNet::Protocol::WorldSnapshot& baseSnap) {
    if (client.key.transportIndex >= transports_.size()) return;
    PixelNet::ITransport* t = transports_[client.key.transportIndex];
    if (!t || !t->IsRunning()) return;

    const auto clientSnap = BuildSnapshotForClient(client, baseSnap);
    const auto packet = PixelNet::Protocol::EncodeWorldSnapshot(clientSnap);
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

    PixelNet::Protocol::NetSimEventBatch batch;
    batch.serverTick = serverTick_;
    batch.bulletImpacts = newImpacts;
    batch.events.reserve(simEvents.size());

    for (const auto& ev : simEvents) {
        SimEvent outEv = ev;
        bool keep = true;
        switch (ev.type) {
            case SimEventType::BuyResult:
                keep = isSameTeam(ev.actorId);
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
