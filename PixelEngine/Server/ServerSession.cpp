#include "ServerSession.hpp"
#include "../CS2D/MapCatalog.hpp"
#include "../Core/PathUtils.hpp"

#include <algorithm>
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
    lagHistory_.Clear();
    initialized_ = false;
    serverTick_ = 0;
}

void ServerSession::AttachTransport(PixelNet::ITransport* transport) {
    if (!transport) return;
    if (std::find(transports_.begin(), transports_.end(), transport) == transports_.end()) {
        transports_.push_back(transport);
    }
}

void ServerSession::Tick(float dt) {
    if (!initialized_) return;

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

    // 2. 收集本帧已连接的真人输入，未收到新包的真人继续沿用安全空动作
    std::vector<InputCmd> stepCmds;
    stepCmds.reserve(peerToActor_.size());
    for (const auto& kv : peerToActor_) {
        const ActorId id = kv.second.actorId;
        auto it = pendingInputs_.find(id);
        if (it != pendingInputs_.end()) {
            stepCmds.push_back(it->second);
            // 单帧一次性动作（切枪/丢枪/买枪）在消费一次后清掉，避免重复触发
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

    // 3. 推进权威仿真步进 & 记录 16-tick 碰撞箱历史
    sim_.Step(dt, stepCmds);
    ++serverTick_;
    lagHistory_.Record(serverTick_, sim_);

    // 4. 打包并下发本帧可靠事件批次（含开火事件 + 权威子弹视觉/命中段）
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

    if (!simEvents.empty() || !newImpacts.empty()) {
        PixelNet::Protocol::NetSimEventBatch batch;
        batch.serverTick = serverTick_;
        batch.events = std::move(simEvents);
        batch.bulletImpacts = std::move(newImpacts);
        const auto packet = PixelNet::Protocol::EncodeNetSimEventBatch(batch);
        if (!packet.empty()) {
            for (auto* t : transports_) {
                if (t && t->IsRunning()) {
                    t->Broadcast(PixelNet::Channel::Reliable, PixelNet::DeliveryMode::Reliable, packet);
                }
            }
        }
    }

    // 5. 每 2 Tick（30Hz）下发一次含个人 lastAckInputSeq 的 WorldSnapshot；回合切换帧立即推一次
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
                    pp.isPong = true;
                    pp.serverTick = serverTick_;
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
    ReleaseActorSlot(released);
    SendRosterToAll();
}

void ServerSession::HandleInputBundle(PeerKey key, const PixelNet::Protocol::InputBundle& bundle) {
    auto it = peerToActor_.find(key);
    if (it == peerToActor_.end()) return;
    ConnectedClient& client = it->second;
    const auto* actor = sim_.FindActor(client.actorId);
    if (!actor) return;

    const PixelNet::Protocol::NetInputSample* newest = nullptr;
    std::uint16_t edgeButtons = 0;
    constexpr std::uint16_t kEdgeMask =
        static_cast<std::uint16_t>(InputButton::Drop) |
        static_cast<std::uint16_t>(InputButton::QuickSwitch) |
        static_cast<std::uint16_t>(InputButton::ToggleC4) |
        static_cast<std::uint16_t>(InputButton::ScopeToggle);
    for (const auto& sample : bundle.samples) {
        if (sample.seq > client.lastAckInputSeq) {
            edgeButtons |= (sample.buttons & kEdgeMask);
            if (!newest || sample.seq > newest->seq) {
                newest = &sample;
            }
        }
    }
    if (!newest) return;

    client.lastAckInputSeq = newest->seq;
    InputCmd cmd = PixelNet::Protocol::UnpackInputSample(*newest, client.actorId, actor->x, actor->y);
    cmd.buttons |= edgeButtons;
    pendingInputs_[client.actorId] = cmd;
}

void ServerSession::HandleReliableAction(PeerKey key, const PixelNet::Protocol::ReliableAction& action) {
    auto it = peerToActor_.find(key);
    if (it == peerToActor_.end()) return;
    const ActorId actorId = it->second.actorId;

    switch (action.kind) {
        case PixelNet::Protocol::ActionKind::Buy:
            (void)sim_.ExecutePurchaseFor(actorId, action.buyRequest);
            break;
        case PixelNet::Protocol::ActionKind::Refund:
            (void)sim_.ExecuteRefundFor(actorId, action.buyRequest);
            break;
        case PixelNet::Protocol::ActionKind::SwitchWeapon:
            sim_.SwitchWeaponSlotFor(actorId, action.switchSlot, action.grenadeIndex);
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

void ServerSession::SendSnapshotToClient(const ConnectedClient& client,
                                         PixelNet::Protocol::WorldSnapshot baseSnap) {
    if (client.key.transportIndex >= transports_.size()) return;
    PixelNet::ITransport* t = transports_[client.key.transportIndex];
    if (!t || !t->IsRunning()) return;

    baseSnap.lastAckInputSeq = client.lastAckInputSeq;
    const auto packet = PixelNet::Protocol::EncodeWorldSnapshot(baseSnap);
    if (!packet.empty()) {
        t->Send(client.key.peerId, PixelNet::Channel::Unreliable,
                PixelNet::DeliveryMode::Unreliable, packet);
    }
}
