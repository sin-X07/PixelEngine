#include "../CS2D/CharacterFrames.hpp"
#include "ClientSession.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace PixelNet {

bool ClientSession::Connect(ITransport* transport, const std::string& host, std::uint16_t port,
                            const std::string& mapId, const std::string& mapFilePath,
                            const std::string& playerName, Team preferredTeam,
                            bool needTransportConnect, std::string reconnectTicket) {
    Disconnect();
    if (!transport) {
        errorMessage_ = "无效网络传输实例";
        state_ = ClientConnState::Rejected;
        return false;
    }

    std::uint32_t crc = 0;
    if (!Protocol::ComputeFileCrc32(mapFilePath, crc)) {
        errorMessage_ = "客户端缺少或无法读取地图文件: " + mapFilePath;
        state_ = ClientConnState::Rejected;
        return false;
    }

    transport_ = transport;
    desiredMapId_ = mapId;
    desiredMapCrc32_ = crc;
    playerName_ = playerName.empty() ? "Player" : playerName;
    preferredTeam_ = preferredTeam;
    reconnectTicket_ = std::move(reconnectTicket);
    errorMessage_.clear();
    helloSent_ = false;

    if (needTransportConnect) {
        if (!transport_->Connect(host, port, kChannelCount)) {
            errorMessage_ = "连接服务器失败: " + host + ":" + std::to_string(port);
            state_ = ClientConnState::Rejected;
            transport_ = nullptr;
            return false;
        }
    }

    state_ = ClientConnState::Connecting;
    return true;
}

void ClientSession::Disconnect() {
    if (transport_ && transport_->IsRunning()) {
        transport_->Disconnect(serverPeerId_, DisconnectReason::Normal);
        transport_->Flush();
        transport_->Shutdown();
    }
    transport_ = nullptr;
    state_ = ClientConnState::Disconnected;
    serverPeerId_ = 1;
    errorMessage_.clear();
    assignedActorId_ = kInvalidActorId;
    welcome_ = {};
    mapLoadPending_ = false;
    helloSent_ = false;
    hasRoster_ = false;
    nextInputSeq_ = 1;
    clientTick_ = 0;
    lastAckedSeq_ = 0;
    reconnectTicket_.clear();
    ResetMatchBuffers();
    nextPingSeq_ = 1;
    lastPingSentSec_ = -10.0;
    smoothedRttMs_ = 0.0f;
    hasRttSample_ = false;
    serverTickMs_ = 0.0f;
    lastBwSampleSec_ = -1.0;
    lastBwBytesSent_ = 0;
    lastBwBytesRecv_ = 0;
    uploadKBps_ = 0.0f;
    downloadKBps_ = 0.0f;
    lastSnapshotServerTick_ = 0;
    snapshotLossWindow_.clear();
    snapshotWindowRecvSum_ = 0;
    snapshotWindowLostSum_ = 0;
    snapshotLossPct_ = 0.0f;
    outOfOrderCount_ = 0;
    reconcileCount_ = 0;
    lastCorrectionPx_ = 0.0f;
    roster_ = {};
    chatMessages_.clear();
}

void ClientSession::ResetMatchBuffers() {
    recentInputs_.clear();
    unackedInputs_.clear();
    lastReconciledServerTick_ = 0;
    hasPredictedLocalPos_ = false;
    predLocalX_ = 0.0f;
    predLocalY_ = 0.0f;
    predLocalVx_ = 0.0f;
    predLocalVy_ = 0.0f;
    visualErrorX_ = 0.0f;
    visualErrorY_ = 0.0f;
    lastSentScopeLevel_ = -1;
    interpolator_.Clear();
    pendingEvents_.clear();
    buyAndDropResult_.reset();
    coachOrder_.clear();
    pendingBulletImpacts_.clear();
    activePings_.clear();
    pendingPingSound_ = false;
}

float ClientSession::PacketLossPercent() const {
    const float transportPct = GetStats().packetLoss * 100.0f;
    return std::max(transportPct, snapshotLossPct_);
}

void ClientSession::Poll(double nowSec) {
    activePings_.erase(
        std::remove_if(activePings_.begin(), activePings_.end(),
                       [&](const TacticalPingItem& p) { return nowSec >= p.expiresSec; }),
        activePings_.end());
    if (!transport_ || !transport_->IsRunning()) return;

    std::vector<NetEvent> events;
    transport_->Poll(events, 0);
    for (const auto& ev : events) {
        switch (ev.type) {
            case NetEventType::Connected:
                serverPeerId_ = (ev.peer != kInvalidPeerId) ? ev.peer : 1;
                if (!helloSent_) {
                    SendClientHello();
                }
                break;

            case NetEventType::Disconnected: {
                const bool wasRejected = (state_ == ClientConnState::Rejected);
                std::string savedError = errorMessage_;
                if (!wasRejected) {
                    if (ev.reason == DisconnectReason::Kicked) {
                        savedError = "已被服务器移出房间";
                    } else if (ev.reason == DisconnectReason::Timeout) {
                        savedError = "与服务器连接超时";
                    } else if (savedError.empty()) {
                        savedError = "与服务器断开连接";
                    }
                }
                transport_->Shutdown();
                transport_ = nullptr;
                Disconnect();
                errorMessage_ = std::move(savedError);
                state_ = wasRejected ? ClientConnState::Rejected : ClientConnState::Disconnected;
                return;
            }

            case NetEventType::Packet:
                HandlePacket(ev, nowSec);
                break;
        }
    }

    if (state_ == ClientConnState::Connected && transport_ && transport_->IsRunning()) {
        if ((nowSec - lastPingSentSec_) >= 0.25) {
            Protocol::PingPong pp;
            pp.isPong = false;
            pp.seq = nextPingSeq_++;
            pp.clientTimestamp = static_cast<std::uint32_t>(std::max<double>(0.0, nowSec * 1000.0));
            pp.serverTick = hasRttSample_
                ? static_cast<std::uint32_t>(std::clamp<long>(std::lround(smoothedRttMs_), 0l, 1000l))
                : 0u;
            transport_->Send(serverPeerId_, Channel::Unreliable, DeliveryMode::Unreliable,
                             Protocol::EncodePingPong(pp));
            transport_->Flush();
            lastPingSentSec_ = nowSec;
        }

        const PeerStats st = GetStats();
        if (lastBwSampleSec_ < 0.0) {
            lastBwSampleSec_ = nowSec;
            lastBwBytesSent_ = st.bytesSent;
            lastBwBytesRecv_ = st.bytesReceived;
        } else if ((nowSec - lastBwSampleSec_) >= 0.5) {
            const double elapsed = nowSec - lastBwSampleSec_;
            const std::uint64_t deltaSent =
                (st.bytesSent >= lastBwBytesSent_) ? (st.bytesSent - lastBwBytesSent_) : st.bytesSent;
            const std::uint64_t deltaRecv =
                (st.bytesReceived >= lastBwBytesRecv_) ? (st.bytesReceived - lastBwBytesRecv_) : st.bytesReceived;
            const float curUp = static_cast<float>(static_cast<double>(deltaSent) / elapsed / 1024.0);
            const float curDown = static_cast<float>(static_cast<double>(deltaRecv) / elapsed / 1024.0);
            uploadKBps_ = (uploadKBps_ <= 0.0f) ? curUp : (uploadKBps_ + (curUp - uploadKBps_) * 0.4f);
            downloadKBps_ = (downloadKBps_ <= 0.0f) ? curDown : (downloadKBps_ + (curDown - downloadKBps_) * 0.4f);
            lastBwSampleSec_ = nowSec;
            lastBwBytesSent_ = st.bytesSent;
            lastBwBytesRecv_ = st.bytesReceived;
        }
    }
}

void ClientSession::SendClientHello() {
    if (!transport_) return;
    Protocol::ClientHello hello;
    hello.protocolVersion = Protocol::kProtocolVersion;
    hello.mapId = desiredMapId_;
    hello.mapCrc32 = desiredMapCrc32_;
    hello.playerName = playerName_;
    hello.preferredTeam = preferredTeam_;
    hello.reconnectTicket = reconnectTicket_;
    const auto packet = Protocol::EncodeClientHello(hello);
    if (transport_->Send(serverPeerId_, Channel::Reliable, DeliveryMode::Reliable, packet)) {
        transport_->Flush();
        helloSent_ = true;
        state_ = ClientConnState::Handshaking;
    }
}

void ClientSession::HandlePacket(const NetEvent& ev, double nowSec) {
    Protocol::MsgType msgType{};
    if (!Protocol::PeekMsgType(ev.payload, msgType)) return;

    switch (msgType) {
        case Protocol::MsgType::ServerWelcome: {
            Protocol::ServerWelcome w;
            if (Protocol::DecodeServerWelcome(ev.payload, w)) {
                if (w.protocolVersion != Protocol::kProtocolVersion) {
                    errorMessage_ = "联机版本不一致，请更新游戏";
                    state_ = ClientConnState::Rejected;
                    return;
                }
                welcome_ = w;
                appearance={};
                transport_->Send(serverPeerId_,Channel::Reliable,DeliveryMode::Reliable,{Looks::Definition});
                transport_->Send(serverPeerId_,Channel::Reliable,DeliveryMode::Reliable,
                    {Looks::Definition,3,uniforms[0],uniforms[1]});
                for(int side=0;side<2;side++) for(const auto& d:outfit[side])
                    if(d)Looks::sendDesign(side,*d,[&](const Skin::Bytes& packet){
                        return transport_->Send(serverPeerId_,Channel::Reliable,DeliveryMode::Reliable,packet);
                    });
                assignedActorId_ = w.assignedActorId;
                state_ = ClientConnState::Connected;
                mapLoadPending_ = true;
            }
            break;
        }
        case Protocol::MsgType::ServerReject: {
            Protocol::ServerReject r;
            if (Protocol::DecodeServerReject(ev.payload, r)) {
                errorMessage_ = r.message.empty() ? "服务器拒绝连接" : r.message;
                state_ = ClientConnState::Rejected;
            }
            break;
        }
        case Protocol::MsgType::RosterUpdate: {
            Protocol::RosterUpdate r;
            if (Protocol::DecodeRosterUpdate(ev.payload, r)) {
                if (hasRoster_ && (r.inLobby != roster_.inLobby || r.matchStartTick != roster_.matchStartTick)) {
                    ResetMatchBuffers();
                    lastSnapshotServerTick_ = 0;
                }
                welcome_.scoreToWin = r.scoreToWin;
                if (!r.mapId.empty()) welcome_.mapId = r.mapId;
                roster_ = std::move(r);
                hasRoster_ = true;
            }
            break;
        }
        case Protocol::MsgType::SkinDefinition: appearance.receive(ev.payload); break;
        case Protocol::MsgType::DressedSnapshot:
        case Protocol::MsgType::WorldSnapshot: {
            Protocol::WorldSnapshot snap;
            if (appearance.read(ev.payload, snap)) {
                if (InLobby() || snap.serverTick < roster_.matchStartTick) break;
                if (snap.lastAckInputSeq > lastAckedSeq_) {
                    lastAckedSeq_ = snap.lastAckInputSeq;
                }
                if (lastSnapshotServerTick_ > 0) {
                    if (snap.serverTick <= lastSnapshotServerTick_) {
                        ++outOfOrderCount_;
                    } else {
                        const std::uint32_t delta = snap.serverTick - lastSnapshotServerTick_;
                        const std::uint32_t lost = (delta > 2u) ? ((delta - 1u) / 2u) : 0u;
                        snapshotLossWindow_.emplace_back(1u, lost);
                        snapshotWindowRecvSum_ += 1u;
                        snapshotWindowLostSum_ += lost;
                        while (snapshotLossWindow_.size() > 60u) {
                            snapshotWindowRecvSum_ -= snapshotLossWindow_.front().first;
                            snapshotWindowLostSum_ -= snapshotLossWindow_.front().second;
                            snapshotLossWindow_.pop_front();
                        }
                        const std::uint32_t total = snapshotWindowRecvSum_ + snapshotWindowLostSum_;
                        snapshotLossPct_ = (total > 0u)
                            ? (100.0f * static_cast<float>(snapshotWindowLostSum_) /
                               static_cast<float>(total))
                            : 0.0f;
                    }
                }
                if (snap.serverTick > lastSnapshotServerTick_) {
                    lastSnapshotServerTick_ = snap.serverTick;
                }
                interpolator_.PushSnapshot(snap, nowSec);
            }
            break;
        }
        case Protocol::MsgType::NetSimEventBatch: {
            Protocol::NetSimEventBatch batch;
            if (Protocol::DecodeNetSimEventBatch(ev.payload, batch)) {
                if (InLobby() || batch.serverTick < roster_.matchStartTick) break;
                constexpr std::size_t kMaxPendingQueue = 512;
                pendingEvents_.insert(pendingEvents_.end(),
                                      std::make_move_iterator(batch.events.begin()),
                                      std::make_move_iterator(batch.events.end()));
                if (pendingEvents_.size() > kMaxPendingQueue) {
                    pendingEvents_.erase(pendingEvents_.begin(),
                                         pendingEvents_.begin() + (pendingEvents_.size() - kMaxPendingQueue));
                }
                pendingBulletImpacts_.insert(pendingBulletImpacts_.end(),
                                             std::make_move_iterator(batch.bulletImpacts.begin()),
                                             std::make_move_iterator(batch.bulletImpacts.end()));
                if (pendingBulletImpacts_.size() > kMaxPendingQueue) {
                    pendingBulletImpacts_.erase(pendingBulletImpacts_.begin(),
                                                pendingBulletImpacts_.begin() + (pendingBulletImpacts_.size() - kMaxPendingQueue));
                }
            }
            break;
        }
        case Protocol::MsgType::PingPong: {
            Protocol::PingPong pp;
            if (Protocol::DecodePingPong(ev.payload, pp) && pp.isPong) {
                serverTickMs_ = static_cast<float>(pp.serverTickUs) * 0.001f;
                const std::uint32_t nowMs = static_cast<std::uint32_t>(std::max<double>(0.0, nowSec * 1000.0));
                if (nowMs >= pp.clientTimestamp) {
                    const float sampleMs = static_cast<float>(std::min<std::uint32_t>(nowMs - pp.clientTimestamp, 1000u));
                    if (!hasRttSample_) {
                        smoothedRttMs_ = sampleMs;
                        hasRttSample_ = true;
                    } else {
                        smoothedRttMs_ += (sampleMs - smoothedRttMs_) * 0.25f;
                    }
                }
            }
            break;
        }
        case Protocol::MsgType::ChatBroadcast: {
            Protocol::ChatBroadcast cb;
            if (Protocol::DecodeChatBroadcast(ev.payload, cb)) {
                ChatFeedItem item;
                item.senderId = cb.senderId;
                item.senderTeam = cb.senderTeam;
                item.teamOnly = cb.teamOnly;
                item.senderName = std::move(cb.senderName);
                item.text = std::move(cb.text);
                item.receivedSec = nowSec;
                chatMessages_.push_back(std::move(item));
                while (chatMessages_.size() > 32u) {
                    chatMessages_.pop_front();
                }
            }
            break;
        }
        case Protocol::MsgType::TacticalPingBroadcast: {
            Protocol::TacticalPingBroadcast tp;
            if (Protocol::DecodeTacticalPingBroadcast(ev.payload, tp)) {
                TacticalPingItem item;
                item.senderId = tp.senderId;
                item.senderTeam = tp.senderTeam;
                item.kind = tp.kind;
                item.x = tp.x;
                item.y = tp.y;
                item.senderName = std::move(tp.senderName);
                item.receivedSec = nowSec;
                item.expiresSec = nowSec + 6.0;
                // 同一发送者发新标点覆盖旧标点，避免满屏堆叠
                activePings_.erase(
                    std::remove_if(activePings_.begin(), activePings_.end(),
                                   [&](const TacticalPingItem& p) { return p.senderId == item.senderId; }),
                    activePings_.end());
                activePings_.push_back(std::move(item));
                pendingPingSound_ = true;
            }
            break;
        }
        case Protocol::MsgType::CoachBroadcast: {
            Protocol::CoachBroadcast cb;
            if (Protocol::DecodeCoachBroadcast(ev.payload, cb) && !cb.text.empty()) {
                ChatFeedItem item;
                item.senderId = kInvalidActorId;
                item.senderTeam = cb.team;
                item.teamOnly = true;
                item.senderName = cb.isLlm
                    ? (cb.style.empty() ? "AI指挥官" : ("AI指挥官·" + cb.style))
                    : "战术教练";
                item.text = std::move(cb.text);
                item.receivedSec = nowSec;
                chatMessages_.push_back(std::move(item));
                while (chatMessages_.size() > 32u) {
                    chatMessages_.pop_front();
                }
            }
            break;
        }
        default:
            break;
    }
}

void ClientSession::SendInput(const InputCmd& rawCmd, float localActorX, float localActorY) {
    if (state_ != ClientConnState::Connected || !transport_ || !transport_->IsRunning()) return;

    InputCmd cmd = rawCmd;
    cmd.actorId = assignedActorId_;
    cmd.seq = nextInputSeq_++;
    cmd.tick = ++clientTick_;

    const auto sample = Protocol::PackInputSample(cmd, localActorX, localActorY);
    recentInputs_.push_back(sample);
    while (recentInputs_.size() > Protocol::kInputRedundancyMax) {
        recentInputs_.pop_front();
    }
    unackedInputs_.push_back({cmd.seq, cmd, 1.0f / static_cast<float>(Protocol::kTickRate)});
    while (unackedInputs_.size() > 128) {
        unackedInputs_.pop_front();
    }

    Protocol::InputBundle bundle;
    bundle.matchStartTick = roster_.matchStartTick;
    bundle.samples.assign(recentInputs_.begin(), recentInputs_.end());
    transport_->Send(serverPeerId_, Channel::Unreliable, DeliveryMode::Unreliable,
                     Protocol::EncodeInputBundle(bundle));
    transport_->Flush();
}

void ClientSession::SendReliableAction(const Protocol::ReliableAction& action) {
    if (state_ != ClientConnState::Connected || !transport_ || !transport_->IsRunning()) return;
    transport_->Send(serverPeerId_, Channel::Reliable, DeliveryMode::Reliable,
                     Protocol::EncodeReliableAction(action));
    transport_->Flush();
}

void ClientSession::SendBuy(const Presentation::BuyRequest& req, bool dropForTeam) {
    Protocol::ReliableAction act;
    act.kind = dropForTeam ? Protocol::ActionKind::BuyAndDrop : Protocol::ActionKind::Buy;
    act.buyRequest = req;
    SendReliableAction(act);
}

void ClientSession::SendRefund(const Presentation::BuyRequest& req) {
    Protocol::ReliableAction act;
    act.kind = Protocol::ActionKind::Refund;
    act.buyRequest = req;
    SendReliableAction(act);
}

void ClientSession::SendSwitchWeapon(int slot, int grenadeIndex) {
    Protocol::ReliableAction act;
    act.kind = Protocol::ActionKind::SwitchWeapon;
    act.switchSlot = static_cast<std::int8_t>(std::clamp(slot, -1, 4));
    act.grenadeIndex = static_cast<std::int8_t>(std::clamp(grenadeIndex, -1, 4));
    SendReliableAction(act);
}

void ClientSession::SendCycleWeapon(int steps) {
    Protocol::ReliableAction act;
    act.kind = Protocol::ActionKind::CycleWeapon;
    act.switchSlot = static_cast<std::int8_t>(std::clamp(steps, -32, 32));
    SendReliableAction(act);
}

void ClientSession::SendSelectGrenade(WeaponId id) {
    Protocol::ReliableAction act;
    act.kind = Protocol::ActionKind::SelectGrenade;
    act.buyRequest.weapon = id;
    SendReliableAction(act);
}

void ClientSession::SendDropWeapon() {
    Protocol::ReliableAction act;
    act.kind = Protocol::ActionKind::DropWeapon;
    SendReliableAction(act);
}

void ClientSession::SendQuickSwitch() {
    Protocol::ReliableAction act;
    act.kind = Protocol::ActionKind::QuickSwitch;
    SendReliableAction(act);
}

void ClientSession::SendToggleC4() {
    Protocol::ReliableAction act;
    act.kind = Protocol::ActionKind::ToggleC4;
    SendReliableAction(act);
}

void ClientSession::SendChooseTeam(Team team) {
    Protocol::ReliableAction act;
    act.kind = Protocol::ActionKind::ChooseTeam;
    act.team = team;
    SendReliableAction(act);
}

void ClientSession::SendSetScopeLevel(int level) {
    Protocol::ReliableAction act;
    act.kind = Protocol::ActionKind::SetScopeLevel;
    act.switchSlot = static_cast<std::int8_t>(std::clamp(level, 0, Presentation::kScopeLevelCount - 1));
    SendReliableAction(act);
    lastSentScopeLevel_ = act.switchSlot;
}

void ClientSession::SendReadyToggle(bool ready) {
    Protocol::ReliableAction act;
    act.kind = Protocol::ActionKind::ReadyToggle;
    act.ready = ready;
    SendReliableAction(act);
}

void ClientSession::SendLobbyConfig(const std::string& roomName, const std::string& mapId,
                                    bool botFill, std::uint8_t botCount, std::uint8_t botDifficulty,
                                    bool useLlmCoach,
                                    std::uint8_t ctBotCount, std::uint8_t tBotCount,
                                    std::uint8_t scoreToWin) {
    Protocol::ReliableAction act;
    act.kind = Protocol::ActionKind::LobbyConfig;
    act.scoreToWin = scoreToWin;
    act.text = roomName.substr(0, 48);
    act.mapId = mapId;
    act.botFill = botFill;
    act.botCount = static_cast<std::uint8_t>(std::clamp<int>(botCount, 0, 10));
    act.ctBotCount = ctBotCount;
    act.tBotCount = tBotCount;
    act.botDifficulty = static_cast<std::uint8_t>(std::clamp<int>(botDifficulty, 0, 3));
    act.useLlmCoach = useLlmCoach;
    SendReliableAction(act);
}

void ClientSession::SendReturnToLobby() {
    Protocol::ReliableAction act;
    act.kind = Protocol::ActionKind::ReturnToLobby;
    SendReliableAction(act);
}

void ClientSession::SendStartMatch() {
    Protocol::ReliableAction act;
    act.kind = Protocol::ActionKind::StartMatch;
    SendReliableAction(act);
}

void ClientSession::SendKickPlayer(ActorId targetActorId) {
    Protocol::ReliableAction act;
    act.kind = Protocol::ActionKind::KickPlayer;
    act.targetActorId = targetActorId;
    SendReliableAction(act);
}

void ClientSession::SendChatMessage(const std::string& text, bool teamOnly) {
    if (text.empty()) return;
    Protocol::ReliableAction act;
    act.kind = Protocol::ActionKind::Chat;
    act.teamOnly = teamOnly;
    act.text = text.substr(0, 160);
    SendReliableAction(act);
}

void ClientSession::SendTacticalPing(Protocol::TacticalPingKind kind, float worldX, float worldY) {
    Protocol::ReliableAction act;
    act.kind = Protocol::ActionKind::TacticalPing;
    act.pingKind = static_cast<std::uint8_t>(kind);
    act.pingX = worldX;
    act.pingY = worldY;
    SendReliableAction(act);
}

void ClientSession::ApplyToGame(CS2DGame& game, IAudioSink* audio, double nowSec, float dt,
                                const ActorInput* localInput) {
    if (state_ != ClientConnState::Connected) return;

    CS2DSimulation& sim = game.Simulation();
    CS2DClientView& view = game.ClientView();
    if (audio) view.SetAudioSink(audio);

    if (assignedActorId_ != kInvalidActorId && sim.GetLocalActorId() != assignedActorId_) {
        sim.SetLocalActorId(assignedActorId_);
    }
    if (welcome_.scoreToWin > 0) {
        sim.SetScoreToWin(welcome_.scoreToWin);
    }

    // 0. 开始帧视图，保留上一帧 actor 渲染历史用于子帧插值
    const bool prevLocalAlive = sim.LocalActor().alive;
    const int prevRoundNumber = sim.GetRoundNumber();
    bool localJustSpawnedOrRespawned = false;

    view.BeginTick(dt, sim, localInput);

    // 1. 先应用人员名单（姓名/控制器标识）
    auto& actors = sim.GetActors();
    for (const auto& entry : roster_.entries) {
        if (entry.id < 0) continue;
        while (actors.size() <= static_cast<std::size_t>(entry.id)) {
            CS2DSimulation::Player blank;
            blank.id = static_cast<ActorId>(actors.size());
            actors.push_back(blank);
        }
        auto& dst = actors[static_cast<std::size_t>(entry.id)];
        dst.id = entry.id;
        dst.controller = entry.controller;
        dst.team = entry.team;
        if (!entry.name.empty()) {
            dst.name = entry.name;
        }
    }

    // 2. 采样 80ms 延迟插值世界状态（远端插值，本地采用 60Hz 客户端预测 + 权威平滑和解）
    InterpolatedWorld sampled;
    if (interpolator_.Sample(nowSec, sim.GetLocalActorId(), sampled)) {
        const auto& latest = sampled.latest;
        coachOrder_ = latest.coachOrder;
        const bool newRound = (latest.roundNumber != prevRoundNumber);
        const bool hasNewSnapshot = (latest.serverTick != lastReconciledServerTick_);
        if (newRound) {
            for (auto& actor : actors) actor.grenadePurchases = {};
            sim.ClearNetworkRoundFx();
        }

        sim.ApplyNetworkMatchState(
            latest.scoreT, latest.scoreCT,
            static_cast<RoundPhase>(latest.roundPhase),
            latest.roundNumber, latest.lastRoundWinner,
            latest.roundRemaining, latest.roundElapsed,
            latest.bombPlanted, latest.bombDropped, latest.bombIntel,
            latest.bombCarrierId, latest.activeDefuserId,
            latest.bombTimer, latest.bombX, latest.bombY,
            latest.defuseProgress, latest.defuseRemaining, latest.plantProgress, latest.matchOver);

        const Protocol::ActorNetState* localNetActor = nullptr;
        for (const auto& netActor : sampled.actors) {
            if (netActor.id < 0) continue;
            while (actors.size() <= static_cast<std::size_t>(netActor.id)) {
                CS2DSimulation::Player blank;
                blank.id = static_cast<ActorId>(actors.size());
                actors.push_back(blank);
            }
            auto& dst = actors[static_cast<std::size_t>(netActor.id)];
            const bool isLocal = (netActor.id == sim.GetLocalActorId());
            const int prevArmor = dst.armor;
            dst.id = netActor.id;
            dst.netVisible = isLocal || netActor.visible;
            view.SetUniform(netActor.id, netActor.active && dst.netVisible?netActor.uniform:0);
            if (!netActor.active) {
                dst.controller = ControllerKind::Empty;
            } else if (netActor.isHuman) {
                dst.controller = ControllerKind::Human;
            } else if (dst.controller == ControllerKind::Empty) {
                dst.controller = ControllerKind::Bot;
            }

            if (!dst.alive && netActor.alive && sim.GetMatchMode() == MatchMode::DeathMatch) {
                dst.grenadePurchases = {};
            }
            if (isLocal && (newRound || (!prevLocalAlive && netActor.alive))) {
                localJustSpawnedOrRespawned = true;
            }

            dst.alive = netActor.alive;
            dst.team = netActor.team;
            dst.spriteKey = (dst.team == Team::CT) ? 0 : 1;
            dst.helmet = netActor.helmet;
            dst.hasDefuseKit = netActor.hasDefuseKit;
            if (!dst.hasDefuseKit) dst.kitEquipment = {};
            dst.reloading = netActor.reloading;
            dst.holdingC4 = netActor.holdingC4;
            if (!isLocal) {
                dst.scoped = netActor.scoped;
                dst.scopeLevel = netActor.scopeLevel;
            }
            dst.animState = static_cast<CS2DSimulation::AnimState>(
                std::clamp<int>(netActor.animState, 0, 3));
            if (!isLocal || !(localInput && localInput->hasAimWorld)) {
                dst.aimAngle = netActor.aimAngle;
            }
            dst.health = netActor.health;
            dst.armor = netActor.armor;
            if (netActor.armor < prevArmor) {
                for (auto& ar : dst.armorEquipment) ar.used = true;
            }
            if (dst.armor <= 0) dst.armorEquipment.clear();
            dst.weaponSlot = netActor.weaponSlot;
            for (int sl = 0; sl < 3; ++sl) {
                if (netActor.weapons[sl] == WeaponId::None) {
                    dst.equipment[sl] = {};
                }
                dst.weapons[sl] = netActor.weapons[sl];
                dst.equipment[sl].skin=netActor.skins[sl];
            }

            const int prevGrenadeCount = dst.grenadeCount;
            const int gCount = std::clamp<int>(netActor.grenadeCount, 0, CS2DSimulation::Player::MAX_GRENADES);
            dst.grenadeCount = gCount;
            dst.grenadeSlot = (gCount > 0) ? std::clamp<int>(netActor.grenadeSlot, 0, gCount - 1) : 0;
            for (int gi = 0; gi < CS2DSimulation::Player::MAX_GRENADES; ++gi) {
                WeaponId gw = WeaponId::None;
                if (gi < gCount) {
                    gw = netActor.grenades[gi];
                    if (gw == WeaponId::None && gi == 0) gw = netActor.activeGrenade;
                } else {
                    dst.grenadeEquipment[gi] = {};
                }
                dst.grenades[gi] = gw;
            }
            if (gCount < prevGrenadeCount) {
                for (int gi = gCount; gi < CS2DSimulation::Player::MAX_GRENADES; ++gi) {
                    dst.grenadeEquipment[gi] = {};
                }
            }
            dst.SyncActiveGrenade();

            if (dst.weaponSlot == 3 || dst.weaponSlot == 4 ||
                dst.CurrentWeapon().cls == WeaponClass::Melee) {
                dst.maxAmmo = 1;
            } else {
                const int mag = dst.CurrentWeapon().magazine;
                dst.maxAmmo = (mag > 0) ? mag : 1;
            }
            dst.ammo = netActor.ammo;
            dst.reserve = netActor.reserve;
            if (dst.ammo < dst.maxAmmo && dst.weaponSlot >= 0 && dst.weaponSlot < 3) {
                dst.equipment[dst.weaponSlot].used = true;
            }
            if (dst.reloading && dst.CurrentWeapon().reloadTime > 0.0f) {
                const float frac = static_cast<float>(netActor.reloadProgressU8) / 255.0f;
                dst.reloadTimer = std::max(0.0f, (1.0f - frac) * dst.CurrentWeapon().reloadTime);
            } else {
                dst.reloadTimer = 0.0f;
            }

            dst.money = netActor.money;
            dst.kills = netActor.kills;
            dst.deaths = netActor.deaths;
            dst.flashTimer = static_cast<float>(netActor.flashU8) * 0.05f;
            dst.flashPeak = (dst.flashTimer > 0.0f) ? 1.0f : 0.0f;
            if (dst.alive) {
                dst.deathTimer = 0.0f;
            }

            if (!isLocal) {
                dst.x = netActor.x;
                dst.y = netActor.y;
                dst.vx = netActor.vx;
                dst.vy = netActor.vy;
            } else {
                localNetActor = &netActor;
            }
        }

        // 先让所有队友/可见敌人落位，再进行本地 60Hz 移动预测、权威重演和平滑视觉误差收敛（PIX-51）
        if (localNetActor && localNetActor->id >= 0 &&
            static_cast<std::size_t>(localNetActor->id) < actors.size()) {
            auto& dst = actors[static_cast<std::size_t>(localNetActor->id)];
            dst.report = latest.report;
            const float authX = localNetActor->x;
            const float authY = localNetActor->y;
            const float authVx = localNetActor->vx;
            const float authVy = localNetActor->vy;
            const bool freezeReset = !localNetActor->alive || !hasPredictedLocalPos_ ||
                                     localJustSpawnedOrRespawned ||
                                     (sim.GetMatchMode() != MatchMode::DeathMatch &&
                                      static_cast<RoundPhase>(latest.roundPhase) != RoundPhase::Live);
            if (freezeReset) {
                predLocalX_ = authX;
                predLocalY_ = authY;
                predLocalVx_ = authVx;
                predLocalVy_ = authVy;
                visualErrorX_ = 0.0f;
                visualErrorY_ = 0.0f;
                hasPredictedLocalPos_ = true;
                unackedInputs_.clear();
                if (hasNewSnapshot) {
                    lastReconciledServerTick_ = latest.serverTick;
                }
            } else if (hasNewSnapshot) {
                float expectedVisX = predLocalX_ + visualErrorX_;
                float expectedVisY = predLocalY_ + visualErrorY_;
                if (localInput && dt > 0.0f) {
                    dst.x = predLocalX_;
                    dst.y = predLocalY_;
                    dst.vx = predLocalVx_;
                    dst.vy = predLocalVy_;
                    sim.PredictLocalMovement(dt, localInput->moveUp, localInput->moveLeft,
                                             localInput->moveDown, localInput->moveRight,
                                             localInput->stealth);
                    expectedVisX = dst.x + visualErrorX_;
                    expectedVisY = dst.y + visualErrorY_;
                }

                while (!unackedInputs_.empty() &&
                       unackedInputs_.front().seq <= latest.lastAckInputSeq) {
                    unackedInputs_.pop_front();
                }

                // 从权威快照位置按序重演尚未确认的所有本地输入
                dst.x = authX;
                dst.y = authY;
                dst.vx = authVx;
                dst.vy = authVy;
                constexpr std::uint16_t kMaskW = static_cast<std::uint16_t>(InputButton::MoveUp);
                constexpr std::uint16_t kMaskA = static_cast<std::uint16_t>(InputButton::MoveLeft);
                constexpr std::uint16_t kMaskS = static_cast<std::uint16_t>(InputButton::MoveDown);
                constexpr std::uint16_t kMaskD = static_cast<std::uint16_t>(InputButton::MoveRight);
                constexpr std::uint16_t kMaskShift = static_cast<std::uint16_t>(InputButton::Stealth);
                for (const auto& item : unackedInputs_) {
                    sim.PredictLocalMovement(
                        item.dt,
                        (item.cmd.buttons & kMaskW) != 0,
                        (item.cmd.buttons & kMaskA) != 0,
                        (item.cmd.buttons & kMaskS) != 0,
                        (item.cmd.buttons & kMaskD) != 0,
                        (item.cmd.buttons & kMaskShift) != 0);
                }
                predLocalX_ = dst.x;
                predLocalY_ = dst.y;
                predLocalVx_ = dst.vx;
                predLocalVy_ = dst.vy;

                const float diffX = expectedVisX - predLocalX_;
                const float diffY = expectedVisY - predLocalY_;
                const float err = std::hypot(diffX, diffY);
                if (err > 0.5f && localInput && dt > 0.0f) {
                    ++reconcileCount_;
                    lastCorrectionPx_ = err;
                }
                if (!(localInput && dt > 0.0f) || err > 80.0f) {
                    if (err > 80.0f) {
                        ++reconcileCount_;
                        lastCorrectionPx_ = err;
                    }
                    visualErrorX_ = 0.0f;
                    visualErrorY_ = 0.0f;
                } else if (err > 0.25f) {
                    visualErrorX_ = diffX;
                    visualErrorY_ = diffY;
                } else {
                    visualErrorX_ = 0.0f;
                    visualErrorY_ = 0.0f;
                }
                lastReconciledServerTick_ = latest.serverTick;
            } else {
                dst.x = predLocalX_;
                dst.y = predLocalY_;
                dst.vx = predLocalVx_;
                dst.vy = predLocalVy_;
                if (localInput && dt > 0.0f) {
                    sim.PredictLocalMovement(dt, localInput->moveUp, localInput->moveLeft,
                                             localInput->moveDown, localInput->moveRight,
                                             localInput->stealth);
                    predLocalX_ = dst.x;
                    predLocalY_ = dst.y;
                    predLocalVx_ = dst.vx;
                    predLocalVy_ = dst.vy;
                }
            }

            if (dt > 0.0f) {
                const float decay = std::exp(-18.0f * dt);
                visualErrorX_ *= decay;
                visualErrorY_ *= decay;
                if (std::abs(visualErrorX_) < 0.05f) visualErrorX_ = 0.0f;
                if (std::abs(visualErrorY_) < 0.05f) visualErrorY_ = 0.0f;
            }
            dst.x = predLocalX_ + visualErrorX_;
            dst.y = predLocalY_ + visualErrorY_;
            dst.vx = predLocalVx_;
            dst.vy = predLocalVy_;
        }

        // 仅依据服务端通过防透视校验下发的可见敌人更新客户端雷达接触点
        if (sim.GetMatchMode() != MatchMode::DeathMatch) {
            const Team localTeam = sim.LocalActor().team;
            std::vector<std::pair<ActorId, Vec2>> visibleEnemies;
            if (localTeam == Team::T || localTeam == Team::CT) {
                for (const auto& netActor : sampled.actors) {
                    if (netActor.id == sim.GetLocalActorId() || !netActor.visible ||
                        !netActor.active || !netActor.alive) {
                        continue;
                    }
                    if (netActor.team != localTeam) {
                        visibleEnemies.emplace_back(netActor.id, Vec2{netActor.x, netActor.y});
                    }
                }
            }
            sim.UpdateNetworkRadarContacts(dt, localTeam, visibleEnemies);
        }

        // 动态投掷物（插值）、烟雾、火区、掉落物、诱饵弹
        std::vector<CS2DSimulation::Grenade> grenades;
        grenades.reserve(sampled.grenades.size());
        for (const auto& g : sampled.grenades) {
            CS2DSimulation::Grenade dg;
            dg.type = g.type;
            dg.x = g.x;
            dg.y = g.y;
            dg.vx = g.vx;
            dg.vy = g.vy;
            dg.spin = g.spin;
            dg.active = true;
            grenades.push_back(dg);
        }

        std::vector<CS2DSimulation::SmokeCloud> smokes;
        smokes.reserve(latest.smokes.size());
        for (const auto& s : latest.smokes) {
            CS2DSimulation::SmokeCloud ds;
            ds.x = s.x;
            ds.y = s.y;
            ds.radius = s.radius;
            ds.age = s.age;
            ds.life = s.life;
            ds.maxLife = 12.0f;
            ds.expandTime = 1.6f;
            ds.seed = std::fmod(s.x * 0.013f + s.y * 0.017f, 1.0f);
            smokes.push_back(ds);
        }

        std::vector<CS2DSimulation::FireZone> fires;
        fires.reserve(latest.fires.size());
        for (const auto& f : latest.fires) {
            CS2DSimulation::FireZone df;
            df.x = f.x;
            df.y = f.y;
            df.radius = f.radius;
            df.age = f.age;
            df.life = f.life;
            // The wire radius retains both team-specific footprints exactly.
            const bool incendiary = f.radius == Tuning::IncendiaryRadius;
            df.weapon = incendiary ? WeaponId::GrenadeIncendiary : WeaponId::GrenadeMolotov;
            df.maxLife = incendiary ? Tuning::IncendiaryLife : Tuning::FireLife;
            df.seed = std::fmod(f.x * 0.011f + f.y * 0.019f, 1.0f);
            fires.push_back(std::move(df));
        }

        std::vector<CS2DSimulation::DroppedItem> drops;
        drops.reserve(latest.drops.size());
        for (const auto& d : latest.drops) {
            CS2DSimulation::DroppedItem dd;
            dd.defuseKit = d.defuseKit;
            dd.isGrenade = d.isGrenade;
            dd.id = d.weapon;
            dd.equipment.skin=d.skin;
            dd.x = d.x;
            dd.y = d.y;
            dd.rot = d.rot;
            drops.push_back(dd);
        }

        std::vector<CS2DSimulation::Decoy> decoys;
        decoys.reserve(latest.decoys.size());
        for (const auto& dc : latest.decoys) {
            CS2DSimulation::Decoy dd;
            dd.x = dc.x;
            dd.y = dc.y;
            dd.life = 1.0f;
            decoys.push_back(dd);
        }

        sim.ReplaceNetworkDynamicObjects(std::move(grenades), std::move(smokes),
                                         std::move(fires), std::move(drops),
                                         std::move(decoys));
        sim.SetClockSeconds(static_cast<float>(latest.serverTick) /
                            static_cast<float>(Protocol::kTickRate));
    }

    if (localJustSpawnedOrRespawned) {
        auto& local = sim.LocalActor();
        const float safeAngle = std::isfinite(local.aimAngle) ? local.aimAngle : 0.0f;
        local.aimAngle = safeAngle;
        local.aimDistance = Tuning::InitialAimDistance;
        local.aimWorldX = local.x + std::cos(safeAngle) * Tuning::InitialAimDistance;
        local.aimWorldY = local.y + std::sin(safeAngle) * Tuning::InitialAimDistance;
        view.OnLocalActorSpawned(sim);
    }

    // 3. 写入权威子弹视觉段与各类 SimEvent 表现
    for (const auto& imp : pendingBulletImpacts_) {
        Presentation::BulletVisualSegment seg;
        seg.id = imp.segmentId != 0 ? imp.segmentId : clientVisualSeq_++;
        seg.weapon = imp.weapon;
        seg.fromX = imp.fromX;
        seg.fromY = imp.fromY;
        seg.toX = imp.toX;
        seg.toY = imp.toY;
        seg.durationSeconds = Presentation::kBulletVisualSeconds;
        seg.remainingSeconds = Presentation::kBulletVisualSeconds;
        seg.impact = imp.impact;
        seg.smokeTravel = imp.smokeTravel;
        sim.PushNetworkBulletVisual(seg);
    }
    pendingBulletImpacts_.clear();

    // 若收到 KillFeed / 爆炸 / 射击 / 购买 / 回合事件，更新表现镜像与音效
    for (const auto& ev : pendingEvents_) {
        if (ev.type == SimEventType::BombEvent && ev.bombKind == BombEventKind::Exploded)
            sim.PushBombBlastFx(ev.x,ev.y);
        if (ev.type == SimEventType::GrenadeEvent &&
            ev.grenadeKind == GrenadeEventKind::ExplodeHE) {
            sim.PushNetworkBlastFx(ev.x, ev.y, ev.flagA);
        }
        if (ev.type == SimEventType::ShotFired && !ev.flagB && !ev.flagD) {
            sim.TriggerNetworkShootAnim(ev.actorId, ev.flagA);
        }
        if (ev.type == SimEventType::RoundEvent &&
            (ev.roundKind == RoundEventKind::RoundStart ||
             ev.roundKind == RoundEventKind::MatchReset)) {
            sim.ClearNetworkRoundFx();
        }
        if (ev.type == SimEventType::BuyResult && ev.flagB && ev.actorId == sim.GetLocalActorId()) {
            buyAndDropResult_ = ev.buyResult;
        }
        if (ev.type == SimEventType::BuyResult && !ev.flagB &&
            ev.buyResult.code == Presentation::BuyCode::Ok) {
            if (ev.flagD && ev.amount == static_cast<float>(sim.GetRoundNumber())) {
                const auto weapon = ev.buyRequest.weapon;
                const int index = WeaponDB::GrenadeIndex(weapon);
                if (auto* buyer = sim.FindActor(ev.actorId);
                    buyer && index >= 0 && index < WeaponDB::GrenadeTypes) {
                    buyer->grenadePurchases[index] = static_cast<uint8_t>(
                        std::clamp(ev.intParam, 0, WeaponDB::GrenadeLimit(weapon)));
                }
            }
            if (ev.actorId == sim.GetLocalActorId()) {
                sim.RecordNetworkPurchaseForRefund(ev.actorId, ev.buyRequest, ev.flagC && ev.flagD);
            }
        }
        if (ev.type == SimEventType::KillFeed) {
            CS2DSimulation::KillFeedEntry entry;
            entry.id = ev.killEventId;
            entry.equipmentId = ev.equipmentId;
            entry.sourcePosition = Vec2{ev.x, ev.y};
            entry.timestamp = ev.amount;
            entry.life = 4.0f;
            entry.text = ev.text;
            entry.killer = ev.killerName;
            entry.victim = ev.victimName;
            if (entry.killer.empty() && ev.actorId == sim.GetLocalActorId()) entry.killer = "你";
            if (entry.victim.empty() && ev.targetId == sim.GetLocalActorId()) entry.victim = "你";
            entry.killerTeam = ev.team;
            entry.victimTeam = ev.victimTeam;
            entry.weapon = ev.weapon;
            entry.headshot = ev.flagD;
            entry.personal = (ev.actorId == sim.GetLocalActorId() ||
                              ev.targetId == sim.GetLocalActorId());
            sim.PushNetworkKillFeed(std::move(entry));
        }
    }

    // 推进所有客户端纯表现计时器（含 KillFeed life 从 4.0 衰减使其淡入、人物行进与尸体计时、爆炸碎片、赛末结算延迟）
    sim.TickNetworkPresentation(dt);

    // 4. 交给 CS2DClientView 消费事件（音频空间化/命中叉号/受击泛红与方向弧/死亡冻结/开镜重置）
    if (!pendingEvents_.empty()) {
        view.ConsumeEvents(pendingEvents_, sim, audio);
        pendingEvents_.clear();
    }

    // 5. 推进移动扩散 & 死亡后自动/手动观战状态 & 本地开镜可靠同步
    const bool canMove = (sim.GetMatchMode() == MatchMode::DeathMatch) || !sim.IsFrozen();
    if (sim.LocalActor().alive && canMove) {
        view.UpdateMotionFeedback(dt, sim);
    }
    view.EndTick(dt, sim, canMove);

    const auto scopeView = view.GetScopeView(sim);
    sim.SetActorScopeView(sim.GetLocalActorId(), scopeView.level, scopeView.transition);
    if (scopeView.level != lastSentScopeLevel_) {
        SendSetScopeLevel(scopeView.level);
    }
}

} // namespace PixelNet
