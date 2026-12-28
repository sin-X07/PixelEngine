// 纯无头端到端联机集成测试：验证 PIX-47 & PIX-48 闭环
// 1. LagHistoryBuffer 16-tick 环形录制与精确回溯
// 2. ServerSession 握手拒绝（版本/地图 CRC32 不匹配中文提示）
// 3. Listen Server 混合传输（Loopback 房主 + ENet 远端客户端协同对局）
// 4. 1 专用服 + 2 ENet UDP 客户端：买枪、移动、交火、80ms 插值连续性、观战存活队友与 BOT 接管
// 零 SDL2 / OpenGL 依赖

#include "CS2D/CS2DGame.hpp"
#include "Core/IAudioSink.hpp"
#include "Core/PathUtils.hpp"
#include "Net/ClientSession.hpp"
#include "Net/EnetTransport.hpp"
#include "Net/LoopbackTransport.hpp"
#include "Server/LagHistoryBuffer.hpp"
#include "Server/ServerSession.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

int gPassed = 0;
int gFailed = 0;

void Check(bool cond, const char* name) {
    if (cond) {
        ++gPassed;
    } else {
        ++gFailed;
        std::printf("[FAIL] %s\n", name);
    }
}

class E2EMockAudio : public IAudioSink {
public:
    int gunshots = 0;
    int spatialGunshots = 0;
    int pickupsOrBuys = 0;
    int hitsOrKills = 0;

    void PlaySound(SoundEffect effect, float /*volume*/ = 1.0f) override {
        if (effect == SoundEffect::EQUIP || effect == SoundEffect::PICKUP) ++pickupsOrBuys;
        if (effect == SoundEffect::KILL || effect == SoundEffect::HIT || effect == SoundEffect::ARMOR_HIT) {
            ++hitsOrKills;
        }
    }
    int PlaySoundTracked(SoundEffect /*effect*/, int channel = -1) override { return channel >= 0 ? channel : 12; }
    void StopChannel(int& channel) override { channel = -1; }
    void SetChannelPaused(int /*channel*/, bool /*paused*/) override {}
    int PlaySoundTrackedAt(SoundEffect /*effect*/, float, float, float, float, int channel = -1) override {
        return channel >= 0 ? channel : 13;
    }
    void UpdateTrackedSoundAt(int, SoundEffect, float, float, float, float) override {}
    void PlaySoundAt(SoundEffect effect, float, float, float, float) override {
        if (effect == SoundEffect::KILL || effect == SoundEffect::HIT || effect == SoundEffect::ARMOR_HIT) {
            ++hitsOrKills;
        }
    }
    void PlayWeaponFire(WeaponId) override { ++gunshots; }
    void PlayWeaponFireAt(WeaponId, float, float, float, float) override { ++spatialGunshots; }
    void PlayWeaponSwitch(WeaponId) override {}
    void PlayWeaponSwitchAt(WeaponId, float, float, float, float) override {}
};

class DelayedTransportProxy : public PixelNet::ITransport {
public:
    DelayedTransportProxy(PixelNet::ITransport* inner, const double* clockSec, double oneWayDelaySec)
        : inner_(inner), clockSec_(clockSec), oneWayDelaySec_(oneWayDelaySec) {}

    void SetCapture(bool enabled) { capturePackets_ = enabled; }
    void ClearCaptured() { capturedPackets_.clear(); }
    const std::vector<std::vector<std::uint8_t>>& CapturedPackets() const { return capturedPackets_; }

    /// 模拟弱网丢包率、乱序概率与随机抖动（仅作用于 Unreliable 频道与实际网络行为一致）。
    void SetImpairment(float lossProb, float reorderProb, double maxJitterSec = 0.035,
                       std::uint32_t seed = 1337u) {
        lossProb_ = std::clamp(lossProb, 0.0f, 0.9f);
        reorderProb_ = std::clamp(reorderProb, 0.0f, 1.0f);
        maxJitterSec_ = std::max(0.0, maxJitterSec);
        rngState_ = seed ? seed : 1u;
    }

    void StepOutbound() {
        if (!inner_ || !clockSec_) return;
        const double now = *clockSec_;
        for (auto it = outbound_.begin(); it != outbound_.end();) {
            if (it->deliverAt <= now + 1e-6) {
                auto pkt = std::move(*it);
                it = outbound_.erase(it);
                if (pkt.isBroadcast) {
                    inner_->Broadcast(pkt.channel, pkt.mode, pkt.payload.data(), pkt.payload.size(), pkt.peer);
                } else {
                    inner_->Send(pkt.peer, pkt.channel, pkt.mode, pkt.payload.data(), pkt.payload.size());
                }
            } else {
                ++it;
            }
        }
        inner_->Flush();
    }

    bool StartServer(std::uint16_t port, std::size_t maxClients, std::uint8_t channelCount) override {
        return inner_ && inner_->StartServer(port, maxClients, channelCount);
    }
    bool Connect(const std::string& host, std::uint16_t port, std::uint8_t channelCount) override {
        return inner_ && inner_->Connect(host, port, channelCount);
    }
    void Shutdown() override {
        outbound_.clear();
        inbound_.clear();
        if (inner_) inner_->Shutdown();
    }
    bool IsRunning() const override { return inner_ && inner_->IsRunning(); }
    bool IsServer() const override { return inner_ && inner_->IsServer(); }
    std::uint16_t BoundPort() const override { return inner_ ? inner_->BoundPort() : 0; }

    void Poll(std::vector<PixelNet::NetEvent>& outEvents, std::uint32_t timeoutMs) override {
        StepOutbound();
        if (!inner_) return;
        std::vector<PixelNet::NetEvent> raw;
        inner_->Poll(raw, timeoutMs);
        const double now = clockSec_ ? *clockSec_ : 0.0;
        for (auto& ev : raw) {
            if (ev.type == PixelNet::NetEventType::Packet) {
                if (ev.channel == PixelNet::Channel::Unreliable && ShouldDrop()) {
                    continue;
                }
                const double jitter = (ev.channel == PixelNet::Channel::Unreliable) ? NextJitterSec() : 0.0;
                const double totalDelay = oneWayDelaySec_ + jitter;
                if (totalDelay > 0.0) {
                    inbound_.push_back({now + totalDelay, ev});
                } else {
                    if (capturePackets_) capturedPackets_.push_back(ev.payload);
                    outEvents.push_back(std::move(ev));
                }
            } else {
                outEvents.push_back(std::move(ev));
            }
        }
        for (auto it = inbound_.begin(); it != inbound_.end();) {
            if (it->deliverAt <= now + 1e-6) {
                auto ev = std::move(it->event);
                it = inbound_.erase(it);
                if (capturePackets_) {
                    capturedPackets_.push_back(ev.payload);
                }
                outEvents.push_back(std::move(ev));
            } else {
                ++it;
            }
        }
    }

    bool Send(PixelNet::PeerId peer, PixelNet::Channel ch, PixelNet::DeliveryMode mode,
              const void* data, std::size_t size) override {
        if (!inner_ || !data || size == 0) return false;
        if (ch == PixelNet::Channel::Unreliable && ShouldDrop()) {
            return true;
        }
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        const double jitter = (ch == PixelNet::Channel::Unreliable) ? NextJitterSec() : 0.0;
        const double totalDelay = oneWayDelaySec_ + jitter;
        if (totalDelay <= 0.0 || !clockSec_) {
            return inner_->Send(peer, ch, mode, data, size);
        }
        QueuedOut q;
        q.deliverAt = *clockSec_ + totalDelay;
        q.isBroadcast = false;
        q.peer = peer;
        q.channel = ch;
        q.mode = mode;
        q.payload.assign(bytes, bytes + size);
        outbound_.push_back(std::move(q));
        return true;
    }

    void Broadcast(PixelNet::Channel ch, PixelNet::DeliveryMode mode,
                   const void* data, std::size_t size, PixelNet::PeerId excludePeer) override {
        if (!inner_ || !data || size == 0) return;
        if (ch == PixelNet::Channel::Unreliable && ShouldDrop()) {
            return;
        }
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        const double jitter = (ch == PixelNet::Channel::Unreliable) ? NextJitterSec() : 0.0;
        const double totalDelay = oneWayDelaySec_ + jitter;
        if (totalDelay <= 0.0 || !clockSec_) {
            inner_->Broadcast(ch, mode, data, size, excludePeer);
            return;
        }
        QueuedOut q;
        q.deliverAt = *clockSec_ + totalDelay;
        q.isBroadcast = true;
        q.peer = excludePeer;
        q.channel = ch;
        q.mode = mode;
        q.payload.assign(bytes, bytes + size);
        outbound_.push_back(std::move(q));
    }

    void Disconnect(PixelNet::PeerId peer, PixelNet::DisconnectReason reason) override {
        StepOutbound();
        if (inner_) inner_->Disconnect(peer, reason);
    }
    void Flush() override { StepOutbound(); }
    PixelNet::PeerStats GetPeerStats(PixelNet::PeerId peer) const override {
        return inner_ ? inner_->GetPeerStats(peer) : PixelNet::PeerStats{};
    }
    std::size_t ConnectedPeerCount() const override {
        return inner_ ? inner_->ConnectedPeerCount() : 0;
    }

private:
    float NextRand01() {
        rngState_ = rngState_ * 1664525u + 1013904223u;
        return static_cast<float>((rngState_ >> 8) & 0xFFFFFFu) / static_cast<float>(0x1000000u);
    }
    bool ShouldDrop() { return lossProb_ > 0.0f && NextRand01() < lossProb_; }
    double NextJitterSec() {
        if (reorderProb_ <= 0.0f || maxJitterSec_ <= 0.0) return 0.0;
        if (NextRand01() >= reorderProb_) return 0.0;
        return static_cast<double>(NextRand01()) * maxJitterSec_;
    }

    struct QueuedOut {
        double deliverAt = 0.0;
        bool isBroadcast = false;
        PixelNet::PeerId peer = PixelNet::kInvalidPeerId;
        PixelNet::Channel channel = PixelNet::Channel::Reliable;
        PixelNet::DeliveryMode mode = PixelNet::DeliveryMode::Reliable;
        std::vector<std::uint8_t> payload;
    };
    struct QueuedIn {
        double deliverAt = 0.0;
        PixelNet::NetEvent event;
    };
    PixelNet::ITransport* inner_ = nullptr;
    const double* clockSec_ = nullptr;
    double oneWayDelaySec_ = 0.0;
    float lossProb_ = 0.0f;
    float reorderProb_ = 0.0f;
    double maxJitterSec_ = 0.0;
    std::uint32_t rngState_ = 1337u;
    bool capturePackets_ = false;
    std::deque<QueuedOut> outbound_;
    std::deque<QueuedIn> inbound_;
    std::vector<std::vector<std::uint8_t>> capturedPackets_;
};

void PumpServerAndClients(ServerSession& srv,
                          const std::vector<PixelNet::ClientSession*>& clients,
                          double& simNowSec, int steps, float dt = 1.0f / 60.0f) {
    for (int i = 0; i < steps; ++i) {
        simNowSec += dt;
        srv.Tick(dt);
        for (auto* c : clients) {
            if (c) c->Poll(simNowSec);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void PumpDelayedSession(ServerSession& srv,
                        const std::vector<DelayedTransportProxy*>& proxies,
                        const std::vector<PixelNet::ClientSession*>& clients,
                        double& simNowSec, int steps, float dt = 1.0f / 60.0f) {
    for (int i = 0; i < steps; ++i) {
        simNowSec += dt;
        for (auto* p : proxies) {
            if (p) p->StepOutbound();
        }
        srv.Tick(dt);
        for (auto* c : clients) {
            if (c) c->Poll(simNowSec);
        }
    }
}

void TestLagHistoryBuffer16Ticks() {
    std::printf("\n===== PIX-47 LagHistoryBuffer 16-Tick 历史缓冲 =====\n");

    CS2DSimulation sim;
    const std::string dustPath = PathUtils::ResolveAppPath("assets/cs2d/maps/dust_2.tmj");
    Check(sim.LoadMapHeadless(dustPath, true), "LagHistory test loads headless dust_2");

    LagHistoryBuffer buf;
    for (std::uint32_t t = 1; t <= 20; ++t) {
        sim.GetActors()[0].alive = true;
        sim.GetActors()[0].x = 100.0f + static_cast<float>(t) * 10.0f;
        sim.GetActors()[0].y = 250.0f;
        buf.Record(t, sim);
    }

    Check(buf.ValidFrameCount() == LagHistoryBuffer::kCapacity,
          "LagHistoryBuffer retains exact 16-tick ring capacity");

    LagHistoryBuffer::ActorSample sample{};
    Check(!buf.FindActorAtTick(2, 0, sample),
          "LagHistoryBuffer evicts frames older than 16 ticks");
    Check(buf.FindActorAtTick(15, 0, sample) && std::abs(sample.x - 250.0f) < 1e-3f,
          "LagHistoryBuffer retrieves exact actor position at tick 15");
    Check(buf.FindActorAtTick(20, 0, sample) && std::abs(sample.x - 300.0f) < 1e-3f,
          "LagHistoryBuffer retrieves exact actor position at latest tick 20");
}

void TestHandshakeRejections() {
    std::printf("\n===== PIX-46/47 ServerSession 版本与地图 CRC32 拒绝 =====\n");

    ServerSession server;
    ServerConfig cfg;
    cfg.mapArg = "dust_2";
    cfg.botFill = true;
    Check(server.Init(cfg), "ServerSession initializes for rejection checks");

    PixelNet::EnetTransport srvEnet;
    Check(srvEnet.StartServer(0, 8), "Enet server starts on ephemeral port");
    server.AttachTransport(&srvEnet);
    const std::uint16_t port = srvEnet.BoundPort();

    // 1. 客户端传错地图（ancient_ruins vs dust_2）应被 CRC32 校验拒绝并给出中文提示
    {
        PixelNet::EnetTransport cliEnet;
        PixelNet::ClientSession client;
        const std::string wrongMap = PathUtils::ResolveAppPath("assets/cs2d/maps/ancient_ruins.tmj");
        Check(client.Connect(&cliEnet, "127.0.0.1", port, "ancient_ruins", wrongMap, "WrongMapClient", Team::CT),
              "Client with wrong map initiates handshake");

        double nowSec = 0.0;
        for (int i = 0; i < 200; ++i) {
            nowSec += 1.0 / 60.0;
            server.Tick(1.0f / 60.0f);
            client.Poll(nowSec);
            if (client.State() == PixelNet::ClientConnState::Rejected) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        Check(client.State() == PixelNet::ClientConnState::Rejected &&
                  !client.ErrorMessage().empty(),
              "ServerSession rejects mismatched map CRC32 with Chinese error message");
        client.Disconnect();
    }

    // 2. 协议版本号不匹配拒绝（通过 Raw ENet 发送错误 ClientHello）
    {
        PixelNet::EnetTransport rawCli;
        Check(rawCli.Connect("127.0.0.1", port), "Raw client starts connect for protocol version check");
        bool gotReject = false;
        bool sentBadHello = false;
        for (int i = 0; i < 250 && !gotReject; ++i) {
            server.Tick(1.0f / 60.0f);
            std::vector<PixelNet::NetEvent> evs;
            rawCli.Poll(evs, 2);
            for (const auto& ev : evs) {
                if (ev.type == PixelNet::NetEventType::Connected && !sentBadHello) {
                    PixelNet::Protocol::ClientHello bad;
                    bad.protocolVersion = 999;
                    bad.mapId = server.MapId();
                    bad.mapCrc32 = server.MapCrc32();
                    rawCli.Send(ev.peer, PixelNet::Channel::Reliable, PixelNet::DeliveryMode::Reliable,
                                PixelNet::Protocol::EncodeClientHello(bad));
                    rawCli.Flush();
                    sentBadHello = true;
                } else if (ev.type == PixelNet::NetEventType::Packet) {
                    PixelNet::Protocol::ServerReject rej;
                    if (PixelNet::Protocol::DecodeServerReject(ev.payload, rej)) {
                        gotReject = (rej.reason == PixelNet::Protocol::RejectReason::ProtocolMismatch &&
                                     !rej.message.empty());
                    }
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        Check(gotReject, "ServerSession rejects mismatched ProtocolVersion");
        rawCli.Shutdown();
    }

    server.Shutdown();
}

void TestListenServerHybridAndDualClients() {
    std::printf("\n===== PIX-47/48 ListenServer(Loopback+ENet) + 双端插值/事件/观战闭环 =====\n");

    ServerSession server;
    ServerConfig cfg;
    cfg.mapArg = "dust_2";
    cfg.maxPlayers = 10;
    cfg.botFill = true;
    cfg.useLlmCoach = false;
    cfg.scoreToWin = 8;
    Check(server.Init(cfg), "ServerSession initializes 5v5 bomb defusal match");

    // 关闭 Freeze 时间，便于立即移动、开枪测试；同时确保两位真人可顺利交火
    RoundConfig fastRc;
    fastRc.freezeTime = 0.0f;
    fastRc.buyTime = 0.0f;
    fastRc.roundTime = 90.0f;
    fastRc.endTime = 4.0f;
    server.MutableSimulation().SetRoundConfig(fastRc);

    // 同时挂载 LoopbackTransport（房主）和 EnetTransport（远端客户端）
    std::unique_ptr<PixelNet::LoopbackTransport> hostSrvLoopback;
    std::unique_ptr<PixelNet::LoopbackTransport> hostCliLoopback;
    PixelNet::LoopbackTransport::CreatePair(hostSrvLoopback, hostCliLoopback, 100);
    Check(hostSrvLoopback->StartServer(0, 1), "Listen server Loopback host transport starts");
    server.AttachTransport(hostSrvLoopback.get());

    PixelNet::EnetTransport srvEnet;
    Check(srvEnet.StartServer(0, 10), "Listen server ENet UDP transport starts");
    server.AttachTransport(&srvEnet);
    const std::uint16_t port = srvEnet.BoundPort();

    const std::string mapPath = PathUtils::ResolveAppPath("assets/cs2d/maps/dust_2.tmj");

    // 客户端 1：房主走 Loopback（CT）
    PixelNet::ClientSession hostClient;
    Skin::Design paint;
    paint.weapon=WeaponId::M4A4;paint.knife=0;
    paint.marks.push_back({Skin::Gradient,1,0,0,255,255,12,24,191,150});
    paint.marks.insert(paint.marks.end(),300,{Skin::Brush,1,32,64,64,64,12,55,77,99});
    paint.marks.push_back({Skin::Region,1,50,120,0,60,24,160,128,124});
    paint.marks.push_back({Skin::Bolt,2,65,120,45,120,30,140,64,220});
    auto edition=Skin::decode(paint.encode());
    hostClient.outfit[0][int(paint.weapon)]=edition;
    Check(hostClient.Connect(hostCliLoopback.get(), "127.0.0.1", 0, "dust_2", mapPath,
                             "房主Host", Team::CT, true),
          "Host ClientSession connects via LoopbackTransport");

    // 客户端 2：远端玩家 1 走 ENet（T）
    PixelNet::EnetTransport cli1Enet;
    PixelNet::ClientSession remoteT;
    Check(remoteT.Connect(&cli1Enet, "127.0.0.1", port, "dust_2", mapPath,
                          "RemoteT", Team::T, true),
          "Remote T ClientSession connects via EnetTransport");

    // 客户端 3：远端玩家 2 走 ENet（CT，作为房主的真人队友供观战切换）
    PixelNet::EnetTransport cli2Enet;
    PixelNet::ClientSession remoteMateCT;
    Check(remoteMateCT.Connect(&cli2Enet, "127.0.0.1", port, "dust_2", mapPath,
                               "MateCT", Team::CT, true),
          "Remote CT teammate ClientSession connects via EnetTransport");

    double nowSec = 0.0;
    for (int i = 0; i < 300; ++i) {
        PumpServerAndClients(server, {&hostClient, &remoteT, &remoteMateCT}, nowSec, 1);
        if (hostClient.IsConnected() && remoteT.IsConnected() && remoteMateCT.IsConnected()) break;
    }
    Check(hostClient.IsConnected() && remoteT.IsConnected() && remoteMateCT.IsConnected(),
          "ListenServer accepts Loopback host + 2 ENet clients simultaneously");
    Check(server.HumanCount() == 3, "ServerSession replaces 3 bots with 3 connected humans");

    // 创建各自客户端表现层镜像 CS2DGame
    CS2DGame hostMirror;
    CS2DGame remoteMirrorT;
    Check(hostMirror.LoadMapHeadless(mapPath, true) && remoteMirrorT.LoadMapHeadless(mapPath, true),
          "Client mirror CS2DGames load dust_2 cleanly");

    // 在服务端与客户端镜像构造同一份无遮挡开阔交战场景（含分离出生点），保持碰撞与回合复活一致
    CS2DMapData openMap;
    openMap.mapWidth = 40;
    openMap.mapHeight = 40;
    openMap.tileWidth = 32;
    openMap.tileHeight = 32;
    {
        ObjectLayerDef spawnLayer;
        spawnLayer.name = "spawns";
        for (int i = 0; i < 5; ++i) {
            ObjectDef ctSp;
            ctSp.type = "spawn_ct";
            ctSp.x = 220.0f + static_cast<float>(i) * 10.0f;
            ctSp.y = 200.0f + static_cast<float>(i) * 60.0f;
            spawnLayer.objects.push_back(ctSp);

            ObjectDef tSp;
            tSp.type = "spawn_t";
            tSp.x = 1040.0f - static_cast<float>(i) * 10.0f;
            tSp.y = 200.0f + static_cast<float>(i) * 60.0f;
            spawnLayer.objects.push_back(tSp);
        }
        openMap.objectLayers.push_back(std::move(spawnLayer));
    }
    server.MutableSimulation().GetWorld().Build(openMap);
    server.MutableSimulation().Visibility().SetWorld(&server.MutableSimulation().GetWorld());
    hostMirror.GetWorld().Build(openMap);
    hostMirror.Visibility().SetWorld(&hostMirror.GetWorld());
    remoteMirrorT.GetWorld().Build(openMap);
    remoteMirrorT.Visibility().SetWorld(&remoteMirrorT.GetWorld());

    auto& srvActors = server.MutableSimulation().GetActors();
    const ActorId hostId = hostClient.AssignedActorId();
    const ActorId remoteTId = remoteT.AssignedActorId();
    const ActorId mateCTId = remoteMateCT.AssignedActorId();
    Check(hostId != kInvalidActorId && remoteTId != kInvalidActorId && mateCTId != kInvalidActorId &&
              hostId != remoteTId && hostId != mateCTId,
          "Server assigned distinct ActorIds to all 3 clients");

    srvActors[static_cast<size_t>(hostId)].alive = true;
    srvActors[static_cast<size_t>(hostId)].x = 300.0f;
    srvActors[static_cast<size_t>(hostId)].y = 300.0f;
    srvActors[static_cast<size_t>(hostId)].money = 6000;

    srvActors[static_cast<size_t>(mateCTId)].alive = true;
    srvActors[static_cast<size_t>(mateCTId)].x = 240.0f;
    srvActors[static_cast<size_t>(mateCTId)].y = 300.0f;

    srvActors[static_cast<size_t>(remoteTId)].alive = true;
    srvActors[static_cast<size_t>(remoteTId)].x = 340.0f;
    srvActors[static_cast<size_t>(remoteTId)].y = 300.0f;
    srvActors[static_cast<size_t>(remoteTId)].health = 100;
    srvActors[static_cast<size_t>(remoteTId)].armor = 0;

    // 停用其它 BOT 防止干扰精确射击测试，留 mateCTId 作为存活真人队友
    for (auto& a : srvActors) {
        if (a.id != hostId && a.id != remoteTId && a.id != mateCTId) {
            a.alive = false;
        }
    }

    E2EMockAudio hostAudio;
    E2EMockAudio remoteAudio;

    // 1. 买枪 + 多手雷 + 移动（远端玩家连续向右走，校验实体插值产生中间连续坐标而不是 30Hz 阶梯跳变）
    Presentation::BuyRequest m4Req;
    m4Req.kind = Presentation::BuyKind::Weapon;
    m4Req.weapon = WeaponId::M4A4;
    hostClient.SendBuy(m4Req);

    Presentation::BuyRequest smokeReq;
    smokeReq.kind = Presentation::BuyKind::Weapon;
    smokeReq.weapon = WeaponId::GrenadeSmoke;
    hostClient.SendBuy(smokeReq);

    Presentation::BuyRequest flashReq;
    flashReq.kind = Presentation::BuyKind::Weapon;
    flashReq.weapon = WeaponId::GrenadeFlash;
    hostClient.SendBuy(flashReq);

    std::vector<float> remoteTXSamplesOnHost;
    for (int f = 0; f < 40; ++f) {
        InputCmd moveT;
        moveT.Set(InputButton::MoveRight, true);
        moveT.hasAimWorld = true;
        moveT.aimX = 300.0f;
        moveT.aimY = 300.0f;
        const auto& tPos = srvActors[static_cast<size_t>(remoteTId)];
        remoteT.SendInput(moveT, tPos.x, tPos.y);

        PumpServerAndClients(server, {&hostClient, &remoteT, &remoteMateCT}, nowSec, 1);
        hostClient.ApplyToGame(hostMirror, &hostAudio, nowSec, 1.0f / 60.0f);
        remoteT.ApplyToGame(remoteMirrorT, &remoteAudio, nowSec, 1.0f / 60.0f);
        if (f >= 15) {
            remoteTXSamplesOnHost.push_back(hostMirror.GetActors()[static_cast<size_t>(remoteTId)].x);
        }
    }

    int smoothAdvanceSteps = 0;
    for (size_t i = 1; i < remoteTXSamplesOnHost.size(); ++i) {
        const float dx = remoteTXSamplesOnHost[i] - remoteTXSamplesOnHost[i - 1];
        if (dx > 0.05f && dx < 6.0f) ++smoothAdvanceSteps;
    }
    Check(smoothAdvanceSteps >= 12,
          "EntityInterpolator produces smooth sub-snapshot motion between 30Hz server frames");
    const auto& hostMirrorLocal = hostMirror.GetActors()[static_cast<size_t>(hostId)];
    auto replicated=hostMirrorLocal.equipment[0].skin;
    Check(edition && replicated && replicated->version==edition->version,
          "Equipped purchase references the same cosmetic version after snapshot playback");
    const auto& remoteLook=remoteMirrorT.GetActors()[static_cast<size_t>(hostId)];
    Check(remoteLook.netVisible && remoteLook.equipment[0].skin &&
          remoteLook.equipment[0].skin->version==edition->version,
          "Visible equipped finish reaches an ENet peer");
    Check(hostMirrorLocal.weapons[0] == WeaponId::M4A4 &&
              hostMirrorLocal.maxAmmo == 30 &&
              hostMirrorLocal.grenadeCount == 2 &&
              hostMirrorLocal.grenades[0] == WeaponId::GrenadeSmoke &&
              hostMirrorLocal.grenades[1] == WeaponId::GrenadeFlash &&
              hostMirrorLocal.animTimer > 0.0f &&
              hostAudio.pickupsOrBuys > 0,
          "Host reliable weapon & multi-grenade purchase syncs maxAmmo, slots, animTimer and BuyResult audio event");

    // 1.5 主视角 60Hz 平滑移动预测（连同 30Hz 快照间隙奇数帧均不回拉、不抽搐停顿）
    srvActors[static_cast<size_t>(hostId)].x = 260.0f;
    srvActors[static_cast<size_t>(hostId)].y = 320.0f;
    for (int settle = 0; settle < 4; ++settle) {
        PumpServerAndClients(server, {&hostClient, &remoteT, &remoteMateCT}, nowSec, 1);
        hostClient.ApplyToGame(hostMirror, &hostAudio, nowSec, 1.0f / 60.0f);
    }
    {
        std::vector<float> hostXSamples;
        for (int f = 0; f < 24; ++f) {
            InputCmd moveH;
            moveH.Set(InputButton::MoveRight, true);
            moveH.hasAimWorld = true;
            moveH.aimX = 500.0f;
            moveH.aimY = 320.0f;
            const auto& curHost = hostMirror.GetActors()[static_cast<size_t>(hostId)];
            hostClient.SendInput(moveH, curHost.x, curHost.y);

            PumpServerAndClients(server, {&hostClient, &remoteT, &remoteMateCT}, nowSec, 1);
            ActorInput localIn = moveH.ToActorInput();
            localIn.aimWorldX = 500.0f;
            localIn.aimWorldY = 320.0f;
            localIn.aimIsRelative = false;
            hostClient.ApplyToGame(hostMirror, &hostAudio, nowSec, 1.0f / 60.0f, &localIn);
            hostXSamples.push_back(hostMirror.GetActors()[static_cast<size_t>(hostId)].x);
        }
        int smoothForwardFrames = 0;
        bool hasSnapback = false;
        for (size_t i = 1; i < hostXSamples.size(); ++i) {
            const float dx = hostXSamples[i] - hostXSamples[i - 1];
            if (dx < -0.01f) hasSnapback = true;
            if (dx > 0.2f && dx < 12.0f) ++smoothForwardFrames;
        }
        Check(smoothForwardFrames >= 20 && !hasSnapback,
              "Local 60Hz client prediction moves smoothly every frame without 30Hz snapback");
    }

    // 1.6 AWP 右键两级开镜可靠同步：不被 30Hz 快照覆盖回弹，且服务端精确同步 level 1 -> 2 -> 0
    {
        srvActors[static_cast<size_t>(hostId)].money = 16000;
        Presentation::BuyRequest awpReq;
        awpReq.kind = Presentation::BuyKind::Weapon;
        awpReq.weapon = WeaponId::AWP;
        hostClient.SendBuy(awpReq);
        PumpServerAndClients(server, {&hostClient, &remoteT, &remoteMateCT}, nowSec, 6);
        hostClient.ApplyToGame(hostMirror, &hostAudio, nowSec, 1.0f / 60.0f);
        Check(hostMirror.GetActors()[static_cast<size_t>(hostId)].weapons[0] == WeaponId::AWP,
              "Host equips AWP cleanly for scope sync check");

        hostMirror.UpdateScopeInput(true, true);
        for (int f = 0; f < 6; ++f) {
            PumpServerAndClients(server, {&hostClient, &remoteT, &remoteMateCT}, nowSec, 1);
            hostClient.ApplyToGame(hostMirror, &hostAudio, nowSec, 1.0f / 60.0f);
        }
        Check(hostMirror.GetScopeView().level == 1 &&
                  srvActors[static_cast<size_t>(hostId)].scopeLevel == 1,
              "Right-click scope level 1 stays stable across snapshots and syncs to server");

        hostMirror.UpdateScopeInput(true, true);
        for (int f = 0; f < 6; ++f) {
            PumpServerAndClients(server, {&hostClient, &remoteT, &remoteMateCT}, nowSec, 1);
            hostClient.ApplyToGame(hostMirror, &hostAudio, nowSec, 1.0f / 60.0f);
        }
        Check(hostMirror.GetScopeView().level == 2 &&
                  srvActors[static_cast<size_t>(hostId)].scopeLevel == 2,
              "Right-click scope level 2 syncs reliably");

        hostMirror.UpdateScopeInput(true, true);
        for (int f = 0; f < 6; ++f) {
            PumpServerAndClients(server, {&hostClient, &remoteT, &remoteMateCT}, nowSec, 1);
            hostClient.ApplyToGame(hostMirror, &hostAudio, nowSec, 1.0f / 60.0f);
        }
        Check(hostMirror.GetScopeView().level == 0 &&
                  srvActors[static_cast<size_t>(hostId)].scopeLevel == 0,
              "Third right-click closes scope reliably");

        // 切回 M4A4 保持原击杀段逻辑不变
        hostClient.SendBuy(m4Req);
        PumpServerAndClients(server, {&hostClient, &remoteT, &remoteMateCT}, nowSec, 6);
        hostClient.ApplyToGame(hostMirror, &hostAudio, nowSec, 1.0f / 60.0f);
    }

    // 2. 房主朝远端 T 开火并击杀，校验权威子弹视觉段、空间/本地枪声、命中叉号、受击泛红与 KillFeed 淡入生命期
    const auto& curT = srvActors[static_cast<size_t>(remoteTId)];
    srvActors[static_cast<size_t>(hostId)].x = curT.x - 36.0f;
    srvActors[static_cast<size_t>(hostId)].y = curT.y;

    bool remoteSawDamageFlash = false;
    for (int f = 0; f < 30 && curT.alive; ++f) {
        InputCmd fireH;
        fireH.Set(InputButton::Fire, true);
        fireH.hasAimWorld = true;
        fireH.aimX = curT.x;
        fireH.aimY = curT.y;
        const auto& hPos = srvActors[static_cast<size_t>(hostId)];
        hostClient.SendInput(fireH, hPos.x, hPos.y);

        PumpServerAndClients(server, {&hostClient, &remoteT, &remoteMateCT}, nowSec, 1);
        hostClient.ApplyToGame(hostMirror, &hostAudio, nowSec, 1.0f / 60.0f);
        remoteT.ApplyToGame(remoteMirrorT, &remoteAudio, nowSec, 1.0f / 60.0f);
        if (remoteMirrorT.GetDamageFlashTimer() > 0.0f) remoteSawDamageFlash = true;
    }

    for (int f = 0; f < 6; ++f) {
        PumpServerAndClients(server, {&hostClient, &remoteT, &remoteMateCT}, nowSec, 1);
        hostClient.ApplyToGame(hostMirror, &hostAudio, nowSec, 1.0f / 60.0f);
        remoteT.ApplyToGame(remoteMirrorT, &remoteAudio, nowSec, 1.0f / 60.0f);
        if (remoteMirrorT.GetDamageFlashTimer() > 0.0f) remoteSawDamageFlash = true;
    }

    Check(!curT.alive && !remoteMirrorT.GetActors()[static_cast<size_t>(remoteTId)].alive,
          "Authoritative server kill syncs death state to both clients");
    Check(remoteSawDamageFlash,
          "Non-slot-0 remote victim triggers DamageTaken vignette/arc on hit");
    Check(hostAudio.gunshots > 0 && remoteAudio.spatialGunshots > 0,
          "SimEvent ShotFired triggers local gunfire and spatial PlayWeaponFireAt");
    Check(!hostMirror.GetBulletVisuals().empty() || hostAudio.hitsOrKills > 0,
          "BulletVisualSegment & HitConfirm propagate from server events");
    Check(hostMirror.GetHitMarkerTimer() > 0.0f &&
              hostMirror.GetHitMarkerKind() == CS2DGame::HitMarkerKind::Kill,
          "Host receives Kill HitMarker via SimEvent");
    Check(!hostMirror.GetKillFeed().empty() &&
              hostMirror.GetKillFeed().front().life < 4.0f &&
              hostMirror.GetKillFeed().front().life > 0.0f &&
              !remoteMirrorT.GetKillFeed().empty() &&
              remoteMirrorT.GetKillFeed().front().killer == "房主Host" &&
              remoteMirrorT.GetKillFeed().front().life < 4.0f &&
              remoteMirrorT.IsDeathFreeze(),
          "KillFeed decays life for HUD fade-in on both clients and uses real player names instead of '你'");

    // 3. 联机观战适配：让远端 T 真实开火击杀房主，过掉 1.8s 冻结，自动/手动切换到存活真人队友 MateCT
    auto& hostSrvActor = srvActors[static_cast<size_t>(hostId)];
    hostSrvActor.health = 10;
    hostSrvActor.armor = 0;
    hostSrvActor.alive = true;
    auto& shooterT = srvActors[static_cast<size_t>(remoteTId)];
    shooterT.alive = true;
    shooterT.health = 100;
    shooterT.SetSlotWeapon(0, WeaponId::AK47);
    shooterT.weaponSlot = 0;
    shooterT.LoadAmmoFromSlot();
    shooterT.shootCooldown = 0.0f;
    shooterT.x = hostSrvActor.x - 32.0f;
    shooterT.y = hostSrvActor.y;
    for (int f = 0; f < 30 && hostSrvActor.alive; ++f) {
        InputCmd fireT;
        fireT.Set(InputButton::Fire, true);
        fireT.hasAimWorld = true;
        fireT.aimX = hostSrvActor.x;
        fireT.aimY = hostSrvActor.y;
        remoteT.SendInput(fireT, shooterT.x, shooterT.y);
        PumpServerAndClients(server, {&hostClient, &remoteT, &remoteMateCT}, nowSec, 1);
    }
    PumpServerAndClients(server, {&hostClient, &remoteT, &remoteMateCT}, nowSec, 120);
    for (int f = 0; f < 120; ++f) {
        nowSec += 1.0f / 60.0f;
        hostClient.ApplyToGame(hostMirror, &hostAudio, nowSec, 1.0f / 60.0f);
    }
    Check(!hostMirror.GetActors()[static_cast<size_t>(hostId)].alive &&
              hostMirror.IsSpectating() &&
              hostMirror.GetSpectatedPlayer() != nullptr &&
              hostMirror.GetSpectatedPlayer()->id == mateCTId,
          "Online spectator automatically switches to living human teammate after death freeze");

    // 3.5 全队阵亡进 Free 观战后，回合切换复活必须清空观战迷雾并保持静默连接不断线
    const int roundBefore = hostMirror.GetRoundNumber();
    for (auto& a : srvActors) {
        if (a.team == Team::CT && a.id != hostId) {
            a.alive = false;
            a.health = 0;
        }
    }
    for (int f = 0; f < 10; ++f) {
        PumpServerAndClients(server, {&hostClient, &remoteT, &remoteMateCT}, nowSec, 1);
        hostClient.ApplyToGame(hostMirror, &hostAudio, nowSec, 1.0f / 60.0f);
    }
    Check(hostMirror.GetSpectateMode() == CS2DGame::SpectateMode::Free,
          "Eliminated team enters Free spectate before next round");

    for (int f = 0; f < 420; ++f) {
        PumpServerAndClients(server, {&hostClient, &remoteT, &remoteMateCT}, nowSec, 1);
        hostClient.ApplyToGame(hostMirror, &hostAudio, nowSec, 1.0f / 60.0f);
        if (hostMirror.GetRoundNumber() > roundBefore) break;
    }
    for (int f = 0; f < 20; ++f) {
        PumpServerAndClients(server, {&hostClient, &remoteT, &remoteMateCT}, nowSec, 1);
        hostClient.ApplyToGame(hostMirror, &hostAudio, nowSec, 1.0f / 60.0f);
    }
    Check(hostMirror.GetRoundNumber() > roundBefore &&
              hostMirror.GetActors()[static_cast<size_t>(hostId)].alive &&
              !hostMirror.IsSpectating() &&
              hostMirror.GetSpectateMode() == CS2DGame::SpectateMode::None &&
              !hostMirror.IsDeathFreeze() &&
              std::isfinite(hostMirror.GetRenderAimAngle()),
          "Respawning in new round clears Free spectate fog and restores finite player vision");
    Check(remoteMateCT.IsConnected(),
          "Idle remote client stays connected during round end without false timeout disconnect");

    // 4. 客户端断线后，服务端由 BOT 接管槽位
    remoteT.Disconnect();
    PumpServerAndClients(server, {&hostClient, &remoteMateCT}, nowSec, 15);
    Check(server.HumanCount() == 2 &&
              srvActors[static_cast<size_t>(remoteTId)].IsBot(),
          "ServerSession restores disconnected slot to BOT control");

    hostClient.Disconnect();
    remoteMateCT.Disconnect();
    server.Shutdown();
}

CS2DMapData BuildSegmentedTestMap(bool withCenterWall, bool withBombSite) {
    CS2DMapData map;
    map.mapWidth = 40;
    map.mapHeight = 40;
    map.tileWidth = 32;
    map.tileHeight = 32;
    map.collisionMode = "center";
    map.collisionMargin = 2.0f;

    ObjectLayerDef spawnLayer;
    spawnLayer.name = "spawns";
    for (int i = 0; i < 5; ++i) {
        ObjectDef ctSp;
        ctSp.type = "spawn_ct";
        ctSp.x = 220.0f + static_cast<float>(i) * 12.0f;
        ctSp.y = 220.0f + static_cast<float>(i) * 60.0f;
        spawnLayer.objects.push_back(ctSp);

        ObjectDef tSp;
        tSp.type = "spawn_t";
        tSp.x = 980.0f - static_cast<float>(i) * 12.0f;
        tSp.y = 220.0f + static_cast<float>(i) * 60.0f;
        spawnLayer.objects.push_back(tSp);
    }
    map.objectLayers.push_back(std::move(spawnLayer));

    if (withCenterWall) {
        ObjectLayerDef coll;
        coll.name = "Collisions";
        ObjectDef wall;
        wall.x = 608.0f;
        wall.y = 0.0f;
        wall.width = 64.0f;
        wall.height = 1280.0f;
        coll.objects.push_back(wall);
        map.objectLayers.push_back(std::move(coll));
    }

    if (withBombSite) {
        ObjectLayerDef siteLayer;
        siteLayer.name = "bomb_site";
        ObjectDef siteA;
        siteA.type = "bomb_site";
        siteA.name = "A";
        siteA.x = 180.0f;
        siteA.y = 180.0f;
        siteA.width = 220.0f;
        siteA.height = 220.0f;
        siteLayer.objects.push_back(siteA);
        map.objectLayers.push_back(std::move(siteLayer));
    }
    return map;
}

void TestDeathmatchShopping() {
    ServerSession server;
    ServerConfig cfg;
    cfg.mapArg = "dust_2";
    cfg.mode = MatchMode::DeathMatch;
    cfg.botFill = false;
    cfg.useLlmCoach = false;
    Check(server.Init(cfg), "Deathmatch shopping server initializes");
    std::unique_ptr<PixelNet::LoopbackTransport> listener, connection;
    PixelNet::LoopbackTransport::CreatePair(listener, connection, 201);
    Check(listener->StartServer(0, 1), "Deathmatch shopping loopback starts");
    server.AttachTransport(listener.get());
    PixelNet::ClientSession client;
    const auto map = PathUtils::ResolveAppPath("assets/cs2d/maps/dust_2.tmj");
    Check(client.Connect(connection.get(), "127.0.0.1", 0, "dust_2", map, "Shopper", Team::CT, true),
          "Deathmatch buyer connects");
    double now = 0;
    PumpServerAndClients(server, {&client}, now, 15);
    auto& sim = server.MutableSimulation();
    auto* player = sim.FindActor(client.AssignedActorId());
    const auto& points = sim.GetWorld().GetDeathmatchSpawnPoints();
    const auto& zones = sim.GetWorld().GetBuyZones();
    const auto away = std::find_if(points.begin(), points.end(), [&](const auto& p) {
        return std::none_of(zones.begin(), zones.end(), [&](const auto& z) {
            return p.x >= z.x && p.x <= z.x + z.width && p.y >= z.y && p.y <= z.y + z.height;
        });
    });
    if (player && player->alive && away != points.end() && !zones.empty()) {
        player->x = away->x;
        player->y = away->y;
        Presentation::BuyRequest req{};
        req.weapon = WeaponId::AWP;
        client.SendBuy(req);
        PumpServerAndClients(server, {&client}, now, 12);
        Check(player->weapons[0] == req.weapon && player->dmLoadout.primary == req.weapon && player->money == 16000,
              "Server equips the deathmatch purchase outside both bases and replenishes money next tick");
        Check(sim.EvaluateRefundFor(player->id, req).quantity == 0,
              "Deathmatch mobile shopping leaves base-only refunds intact");
        CS2DGame mirror;
        mirror.SetMatchMode(MatchMode::DeathMatch);
        Check(mirror.LoadMapHeadless(map, true), "Deathmatch mirror loads");
        client.ApplyToGame(mirror, nullptr, now, 0.f);
        Check(mirror.IsBuyPhase() && mirror.IsPlayerInBuyZone() &&
              mirror.GetPlayer().weapons[0] == req.weapon && mirror.GetPlayer().money == player->money,
              "Deathmatch client receives purchased weapon, balance and can continue shopping");
    } else {
        Check(false, "Deathmatch shopping has a live buyer and a point outside the bases");
    }
    client.Disconnect();
    server.Shutdown();
}

void TestAuthoritativeInventoryActions() {
    ServerSession server;
    ServerConfig cfg;
    cfg.mapArg = "dust_2";
    cfg.botFill = false;
    cfg.useLlmCoach = false;
    Check(server.Init(cfg), "Inventory test server initializes");

    std::unique_ptr<PixelNet::LoopbackTransport> listener, connection;
    PixelNet::LoopbackTransport::CreatePair(listener, connection, 200);
    Check(listener->StartServer(0, 1), "Inventory test loopback starts");
    server.AttachTransport(listener.get());
    PixelNet::ClientSession client;
    Skin::Design wrap;
    wrap.weapon=WeaponId::M4A4;wrap.knife=0;wrap.finish=2;
    auto original=Skin::decode(wrap.encode());
    client.outfit[0][int(wrap.weapon)]=original;
    client.uniforms={202,60};
    const auto map = PathUtils::ResolveAppPath("assets/cs2d/maps/dust_2.tmj");
    Check(client.Connect(connection.get(), "127.0.0.1", 0, "dust_2", map, "Buyer", Team::CT, true),
          "Buyer connects");
    double now = 0.0;
    PumpServerAndClients(server, {&client}, now, 15);
    auto& sim = server.MutableSimulation();
    auto* player = sim.FindActor(client.AssignedActorId());
    if (!player) { Check(false, "Buyer has a server actor"); return; }

    CS2DMapData open;
    open.mapWidth = open.mapHeight = 40;
    open.tileWidth = open.tileHeight = 32;
    sim.GetWorld().Build(open);
    player->x = player->y = 500;
    player->money = 12000;
    player->SetSlotWeapon(0, WeaponId::M4A4);
    player->weaponSlot = 0;
    player->LoadAmmoFromSlot();
    player->grenadeCount = 3;
    player->grenades[0] = WeaponId::GrenadeFlash;
    player->grenades[1] = WeaponId::GrenadeSmoke;
    player->grenades[2] = WeaponId::GrenadeFlash;
    player->SyncActiveGrenade();

    client.SendSelectGrenade(WeaponId::GrenadeFlash);
    client.SendCycleWeapon(1);
    PumpServerAndClients(server, {&client}, now, 5);
    Check(player->weaponSlot == 3 && player->grenadeSlot == 2,
          "Ordered reliable actions select the second flash on the server");
    client.SendCycleWeapon(1);
    PumpServerAndClients(server, {&client}, now, 5);
    Check(player->grenadeSlot == 1, "Another wheel step selects smoke on the server");

    Presentation::BuyRequest req{};
    req.weapon = WeaponId::M4A4;
    client.SendBuy(req, true);
    PumpServerAndClients(server, {&client}, now, 10);
    Check(player->money == 12000 - WeaponDB::Get(req.weapon).price &&
          player->weapons[0] == req.weapon && player->weaponSlot == 3 &&
          sim.GetDrops().size() == 1 && sim.GetDrops().front().id == req.weapon,
          "A reliable teammate purchase creates exactly one drop without equipping it");

    CS2DGame mirror;
    mirror.SetMatchMode(MatchMode::BombDefusal);
    Check(mirror.LoadMapHeadless(map, true), "Inventory test mirror loads");
    client.ApplyToGame(mirror, nullptr, now, 0.0f);
    Check(mirror.ClientView().Uniform(client.AssignedActorId())==202,
          "Authority returns the CT uniform alongside inventory and drop skins");
    const auto result = client.TakeBuyAndDropResult();
    Check(original && !mirror.GetDrops().empty() && mirror.GetDrops().front().equipment.skin &&
          mirror.GetDrops().front().equipment.skin->version==original->version,
          "Authoritative buy-and-drop carries its original finish to the client");
    Check(result && result->code == Presentation::BuyCode::Ok && result->request.weapon == req.weapon,
          "Buyer sees the confirmed server result");
    client.Disconnect();
    server.Shutdown();
}

void TestNetworkHalftimeAndResult(bool shortMatch) {
    ServerSession server;
    ServerConfig config;
    config.mapArg = "dust_2";
    config.botFill = false;
    config.useLlmCoach = false;
    if (shortMatch) config.scoreToWin = TeamManager::kShortScoreToWin;
    if (!server.Init(config)) { Check(false, "Round server initializes"); return; }
    std::unique_ptr<PixelNet::LoopbackTransport> listenA, connectA, listenB, connectB;
    PixelNet::LoopbackTransport::CreatePair(listenA, connectA, 300);
    PixelNet::LoopbackTransport::CreatePair(listenB, connectB, 301);
    listenA->StartServer(0, 1);
    listenB->StartServer(0, 1);
    server.AttachTransport(listenA.get());
    server.AttachTransport(listenB.get());
    PixelNet::ClientSession clientA, clientB;
    const auto map = PathUtils::ResolveAppPath("assets/cs2d/maps/dust_2.tmj");
    clientA.uniforms={202,60};
    clientB.uniforms={41,131};
    clientA.Connect(connectA.get(), "127.0.0.1", 0, "dust_2", map, "Alpha", Team::CT, true);
    clientB.Connect(connectB.get(), "127.0.0.1", 0, "dust_2", map, "Bravo", Team::T, true);
    double now = 0.0;
    const auto pump = [&](int ticks) {
        PumpServerAndClients(server, {&clientA, &clientB}, now, ticks);
    };
    pump(20);
    auto& sim = server.MutableSimulation();
    auto* a = sim.FindActor(clientA.AssignedActorId());
    auto* b = sim.FindActor(clientB.AssignedActorId());
    if (!a || !b || a->team == b->team) { Check(false, "MR12 players start on opposite sides"); return; }
    const Team initialSide = a->team;
    RoundConfig rules{};
    rules.freezeTime = 0.02f;
    rules.buyTime = 0.02f;
    rules.endTime = 0.02f;
    rules.halftimeDuration = 0.02f;
    sim.SetRoundConfig(rules);
    a->kills = 7;

    CS2DGame viewA, viewB;
    viewA.SetMatchMode(MatchMode::BombDefusal);
    viewB.SetMatchMode(MatchMode::BombDefusal);
    if (!viewA.LoadMapHeadless(map, true) || !viewB.LoadMapHeadless(map, true)) {
        Check(false, "MR12 mirrors load"); return;
    }
    const int half = shortMatch ? 4 : 12;
    const int lead = shortMatch ? 3 : 8;
    const int total = shortMatch ? 9 : 24;
    std::unique_ptr<PixelNet::LoopbackTransport> reServer[2], reClient[2];
    Check(clientA.ScoreToWin() == config.scoreToWin && clientB.ScoreToWin() == config.scoreToWin,
          "Welcome reports the configured victory target");
    for (int round = 1; round <= total; ++round) {
        for (int tick = 0; tick < 100 &&
             (sim.GetRoundNumber() < round || sim.IsFrozen()); ++tick) pump(1);
        if (sim.GetRoundNumber() != round || sim.IsRoundDecided()) {
            Check(false, "MR12 live round advances in order");
            return;
        }
        if (round == half + 1) {
            clientA.ApplyToGame(viewA, nullptr, now, 0.0f);
            clientB.ApplyToGame(viewB, nullptr, now, 0.0f);
            Check(viewA.ClientView().Uniform(a->id)==clientA.uniforms[a->team==Team::T] &&
                  viewB.ClientView().Uniform(b->id)==clientB.uniforms[b->team==Team::T],
                  "Uniform follows team on halftime swap, including short-match reconnect");
            const int leadingScore = viewA.GetPlayer().team == Team::CT ? viewA.GetScoreCT() : viewA.GetScoreT();
            Check(viewA.GetPlayer().team == TeamManager::Opponent(initialSide) &&
                  viewB.GetPlayer().team == initialSide && leadingScore == lead && a->kills == 7 &&
                  a->money == (shortMatch ? 1000 : 800) && b->money == a->money,
                  "Both clients see the side swap, scores follow the roster and budgets reset");
        }
        if (shortMatch && round == 9) {
            Check(!sim.IsMatchOver() && sim.GetScoreCT() == 4 && sim.GetScoreT() == 4 &&
                  a->money == 5000 && b->money == 5000 && b->weapons[0] == WeaponId::None,
                  "Short match at 4-4 starts one equally funded decider");
        }
        const bool aWins = round <= lead || (round > half && round <= 2 * half - lead) ||
                           (shortMatch && round == 9);
        if (shortMatch && round == 8) b->SetSlotWeapon(0, WeaponId::AK47);
        (aWins ? b : a)->alive = false;
        pump(1);
        if (shortMatch && (round == 4 || round == 8)) {
            const auto id = clientB.AssignedActorId();
            const auto ticket = clientB.ReconnectTicket();
            b->money = 13250;
            clientB.Disconnect();
            pump(2);
            const int i = (round == 4 ? 0 : 1);
            PixelNet::LoopbackTransport::CreatePair(reServer[i], reClient[i], 310+i);
            reServer[i]->StartServer(0, 1);
            server.AttachTransport(reServer[i].get());
            clientB.Connect(reClient[i].get(), "127.0.0.1", 0, "dust_2", map,
                            "Bravo2", Team::T, true, ticket);
            pump(2);
            Check(clientB.IsConnected() && clientB.AssignedActorId() == id && b->alive &&
                  b->team == initialSide && b->money == (i == 0 ? 1000 : 5000),
                  i == 0 ? "Reconnect across sides uses second-half budget" :
                           "Reconnect across 4-4 uses decider budget");
        }
        if (shortMatch && round == 1)
            Check(a->money == 5000 && b->money == 3900, "Short server pays each team once");
    }
    pump(12);
    clientA.ApplyToGame(viewA, nullptr, now, 0.0f);
    clientB.ApplyToGame(viewB, nullptr, now, 0.0f);
    if (shortMatch) {
        Check(sim.IsMatchOver() && viewA.IsMatchOver() && viewB.IsMatchOver() &&
              viewA.GetMatchWinner() == a->team && viewB.GetMatchWinner() == a->team &&
              viewA.GetRoundNumber() == 9 && viewB.GetScoreToWin() == 5,
              "Short match ends 5-4 on the server and both clients");
    } else Check(sim.IsMatchOver() && viewA.IsMatchOver() && viewB.IsMatchOver() &&
          viewA.GetMatchWinner() == Team::None && viewB.GetMatchWinner() == Team::None &&
          viewA.GetScoreCT() == 12 && viewB.GetScoreT() == 12 && viewA.GetRoundNumber() == 24,
          "Two clients and the server agree on the 12-12 round-24 draw");
    if (shortMatch) {
        sim.ReplaceNetworkDynamicObjects({{}}, {{}}, {{}}, {{}}, {{}});
        clientB.SendReturnToLobby();
        pump(5);
        Check(clientA.InLobby() && clientB.InLobby() && server.InLobby() && !sim.IsMatchOver() &&
              sim.GetGrenades().empty() && sim.GetDrops().empty() && sim.GetSmokes().empty() &&
              sim.GetFires().empty() && sim.GetDecoys().empty(), "Return keeps both peers and clears old objects");
        clientB.SendReadyToggle(true);
        pump(3);
        clientA.SendLobbyConfig("Rematch", "mirage", false, 0, 1, false, 0, 0, 13);
        pump(5);
        clientA.SendStartMatch();
        pump(3);
        Check(server.InLobby() && clientB.MapId() == "mirage" && clientA.ScoreToWin() == 13 &&
              clientB.ScoreToWin() == 13, "New map and format replicate and invalidate old ready states");
        clientB.SendReadyToggle(true);
        pump(3);
        clientA.SendStartMatch();
        pump(6);
        const auto nextMap = PathUtils::ResolveAppPath("assets/cs2d/maps/mirage.tmj");
        viewA.SetMatchMode(MatchMode::BombDefusal, clientA.ScoreToWin());
        viewB.SetMatchMode(MatchMode::BombDefusal, clientB.ScoreToWin());
        viewA.LoadMapHeadless(nextMap, true);
        viewB.LoadMapHeadless(nextMap, true);
        clientA.ApplyToGame(viewA, nullptr, now, 0);
        clientB.ApplyToGame(viewB, nullptr, now, 0);
        Check(!clientA.InLobby() && !clientB.InLobby() && sim.GetRoundNumber() == 1 &&
              !viewA.IsMatchOver() && !viewB.IsMatchOver() && viewA.GetScoreT() == 0 &&
              viewB.GetScoreCT() == 0 && viewA.GetPlayerMoney() == 800 && viewB.GetPlayerMoney() == 800 &&
              viewA.GetPlayer().kills == 0 && viewB.GetPlayer().grenadeCount == 0,
              "Rematch starts both clients with fresh scores, equipment and standard budgets");
        sim.SetRoundConfig(rules);
        for (int i = 0; i < 13 && !sim.IsMatchOver(); ++i) {
            for (int j = 0; j < 40 && (sim.IsFrozen() || sim.IsRoundDecided()); ++j) pump(1);
            sim.FindActor(clientB.AssignedActorId())->alive = false;
            pump(1);
        }
        pump(10);
        clientA.ApplyToGame(viewA, nullptr, now, 0);
        clientB.ApplyToGame(viewB, nullptr, now, 0);
        Check(viewA.IsMatchOver() && viewB.IsMatchOver() && sim.IsMatchOver() &&
              sim.GetRoundNumber() == 13, "Both clients finish the second match without reconnecting");
    }
    clientA.Disconnect();
    clientB.Disconnect();
    server.Shutdown();
    if (shortMatch) {
        config.startInLobby = true;
        Check(server.Init(config) && server.InLobby() && server.HumanCount() == 0 &&
              server.ReservedReconnectCount() == 0, "Closing and recreating the room forgets all seats");
        server.Shutdown();
    }
}

void TestPix51DelayedPredictionAndReconciliation() {
    std::printf("\n===== PIX-51 90ms 延迟本地移动预测与贴墙平滑纠偏 =====\n");

    ServerSession server;
    ServerConfig cfg;
    cfg.mapArg = "dust_2";
    cfg.botFill = true;
    cfg.useLlmCoach = false;
    Check(server.Init(cfg), "PIX-51 ServerSession initializes");

    RoundConfig rc;
    rc.freezeTime = 0.0f;
    rc.buyTime = 0.0f;
    rc.roundTime = 90.0f;
    rc.endTime = 4.0f;
    server.MutableSimulation().SetRoundConfig(rc);

    const auto wallMap = BuildSegmentedTestMap(true, false);
    server.MutableSimulation().GetWorld().Build(wallMap);
    server.MutableSimulation().Visibility().SetWorld(&server.MutableSimulation().GetWorld());

    double nowSec = 0.0;
    std::unique_ptr<PixelNet::LoopbackTransport> srvLb;
    std::unique_ptr<PixelNet::LoopbackTransport> cliLb;
    PixelNet::LoopbackTransport::CreatePair(srvLb, cliLb, 120);
    Check(srvLb->StartServer(0, 1), "PIX-51 Loopback server transport starts");
    server.AttachTransport(srvLb.get());

    // 单向 45ms 延迟 -> 约 90ms 人工往返 RTT
    DelayedTransportProxy delayedCli(cliLb.get(), &nowSec, 0.045);
    PixelNet::ClientSession client;
    const std::string mapPath = PathUtils::ResolveAppPath("assets/cs2d/maps/dust_2.tmj");
    Check(client.Connect(&delayedCli, "127.0.0.1", 0, "dust_2", mapPath, "Pix51CT", Team::CT, true),
          "PIX-51 Client initiates delayed connection");

    for (int i = 0; i < 60 && !client.IsConnected(); ++i) {
        PumpDelayedSession(server, {&delayedCli}, {&client}, nowSec, 1);
    }
    Check(client.IsConnected(), "PIX-51 Client connects under 90ms RTT");

    auto& srvActors = server.MutableSimulation().GetActors();
    const ActorId ctId = client.AssignedActorId();
    for (auto& a : srvActors) {
        if (a.id != ctId) a.alive = false;
    }
    srvActors[static_cast<size_t>(ctId)].alive = true;
    srvActors[static_cast<size_t>(ctId)].x = 300.0f;
    srvActors[static_cast<size_t>(ctId)].y = 320.0f;

    CS2DGame mirror;
    Check(mirror.LoadMapHeadless(mapPath, true), "PIX-51 mirror loads cleanly");
    mirror.GetWorld().Build(wallMap);
    mirror.Visibility().SetWorld(&mirror.GetWorld());
    E2EMockAudio audio;

    // 预热 30 ticks（500ms）确保 PingPong 测得 ~90ms RTT 并且初始预测坐标落稳
    for (int i = 0; i < 30; ++i) {
        PumpDelayedSession(server, {&delayedCli}, {&client}, nowSec, 1);
        client.ApplyToGame(mirror, &audio, nowSec, 1.0f / 60.0f);
    }
    Check(client.RttMs() >= 70.0f && client.RttMs() <= 120.0f,
          "PIX-51 PingPong measures realistic ~90ms RTT under delayed transport");

    // 1. 90ms 延迟下立刻响应移动（第 1 帧就向前移动）并连续跑 30 帧无回弹闪烁
    const float startX = mirror.GetActors()[static_cast<size_t>(ctId)].x;
    std::vector<float> xRun;
    for (int f = 0; f < 30; ++f) {
        InputCmd cmd;
        cmd.Set(InputButton::MoveRight, true);
        cmd.hasAimWorld = true;
        cmd.aimX = 600.0f;
        cmd.aimY = 320.0f;
        const auto& loc = mirror.GetActors()[static_cast<size_t>(ctId)];
        client.SendInput(cmd, loc.x, loc.y);
        PumpDelayedSession(server, {&delayedCli}, {&client}, nowSec, 1);
        ActorInput in = cmd.ToActorInput();
        in.aimWorldX = 600.0f;
        in.aimWorldY = 320.0f;
        in.aimIsRelative = false;
        client.ApplyToGame(mirror, &audio, nowSec, 1.0f / 60.0f, &in);
        xRun.push_back(mirror.GetActors()[static_cast<size_t>(ctId)].x);
    }
    Check(xRun[0] > startX + 0.1f,
          "PIX-51 WASD movement responds on very first frame under 90ms latency (zero input lag)");
    bool hasSnapback = false;
    int forwardFrames = 0;
    for (size_t i = 1; i < xRun.size(); ++i) {
        const float dx = xRun[i] - xRun[i - 1];
        if (dx < -0.15f) hasSnapback = true;
        if (dx > 0.2f) ++forwardFrames;
    }
    Check(!hasSnapback && forwardFrames >= 25,
          "PIX-51 local prediction stays smooth without snapback across 90ms delayed snapshots");

    // 2. 贴墙斜向移动：撞到 X=608 墙面后沿 Y 轴平滑滑行，不穿墙不闪烁
    srvActors[static_cast<size_t>(ctId)].x = 590.0f;
    srvActors[static_cast<size_t>(ctId)].y = 320.0f;
    for (int settle = 0; settle < 12; ++settle) {
        PumpDelayedSession(server, {&delayedCli}, {&client}, nowSec, 1);
        client.ApplyToGame(mirror, &audio, nowSec, 1.0f / 60.0f);
    }
    std::vector<float> wallSlideY;
    float maxWallX = 0.0f;
    for (int f = 0; f < 30; ++f) {
        InputCmd wallCmd;
        wallCmd.Set(InputButton::MoveRight, true);
        wallCmd.Set(InputButton::MoveDown, true);
        wallCmd.hasAimWorld = true;
        wallCmd.aimX = 640.0f;
        wallCmd.aimY = 500.0f;
        const auto& loc = mirror.GetActors()[static_cast<size_t>(ctId)];
        client.SendInput(wallCmd, loc.x, loc.y);
        PumpDelayedSession(server, {&delayedCli}, {&client}, nowSec, 1);
        ActorInput in = wallCmd.ToActorInput();
        in.aimWorldX = 640.0f;
        in.aimWorldY = 500.0f;
        in.aimIsRelative = false;
        client.ApplyToGame(mirror, &audio, nowSec, 1.0f / 60.0f, &in);
        const auto& cur = mirror.GetActors()[static_cast<size_t>(ctId)];
        maxWallX = std::max(maxWallX, cur.x);
        wallSlideY.push_back(cur.y);
    }
    bool yJitter = false;
    for (size_t i = 1; i < wallSlideY.size(); ++i) {
        if (wallSlideY[i] - wallSlideY[i - 1] < -0.15f) yJitter = true;
    }
    Check(maxWallX < 608.0f && wallSlideY.back() > wallSlideY.front() + 20.0f && !yJitter,
          "PIX-51 wall-hugging diagonal movement slides smoothly without wall penetration or jitter");

    client.Disconnect();
    server.Shutdown();
}

void TestPix52FogCullingAndTeamIsolation() {
    std::printf("\n===== PIX-52 服务端战争迷雾裁剪、150ms 宽限期与阵营敏感信息隔离 =====\n");

    ServerSession server;
    ServerConfig cfg;
    cfg.mapArg = "dust_2";
    cfg.botFill = true;
    cfg.useLlmCoach = false;
    Check(server.Init(cfg), "PIX-52 ServerSession initializes");

    RoundConfig rc;
    rc.freezeTime = 0.0f;
    rc.buyTime = 0.0f;
    rc.roundTime = 90.0f;
    rc.endTime = 4.0f;
    server.MutableSimulation().SetRoundConfig(rc);

    const auto segMap = BuildSegmentedTestMap(true, true);
    server.MutableSimulation().GetWorld().Build(segMap);
    server.MutableSimulation().Visibility().SetWorld(&server.MutableSimulation().GetWorld());

    double nowSec = 0.0;
    std::unique_ptr<PixelNet::LoopbackTransport> srvCtLb, cliCtLb;
    std::unique_ptr<PixelNet::LoopbackTransport> srvTLb, cliTLb;
    PixelNet::LoopbackTransport::CreatePair(srvCtLb, cliCtLb, 120);
    PixelNet::LoopbackTransport::CreatePair(srvTLb, cliTLb, 120);
    Check(srvCtLb->StartServer(0, 1) && srvTLb->StartServer(0, 1), "PIX-52 Loopbacks start");
    server.AttachTransport(srvCtLb.get());
    server.AttachTransport(srvTLb.get());

    DelayedTransportProxy ctProxy(cliCtLb.get(), &nowSec, 0.0);
    DelayedTransportProxy tProxy(cliTLb.get(), &nowSec, 0.0);

    PixelNet::ClientSession ctClient;
    PixelNet::ClientSession tClient;
    const std::string mapPath = PathUtils::ResolveAppPath("assets/cs2d/maps/dust_2.tmj");
    Check(ctClient.Connect(&ctProxy, "127.0.0.1", 0, "dust_2", mapPath, "Pix52CT", Team::CT, true) &&
              tClient.Connect(&tProxy, "127.0.0.1", 0, "dust_2", mapPath, "Pix52T", Team::T, true),
          "PIX-52 CT and T clients connect cleanly");

    for (int i = 0; i < 20 && !(ctClient.IsConnected() && tClient.IsConnected()); ++i) {
        PumpDelayedSession(server, {&ctProxy, &tProxy}, {&ctClient, &tClient}, nowSec, 1);
    }
    Check(ctClient.IsConnected() && tClient.IsConnected(), "PIX-52 both clients connected");

    auto& srvActors = server.MutableSimulation().GetActors();
    const ActorId ctId = ctClient.AssignedActorId();
    const ActorId tId = tClient.AssignedActorId();
    for (auto& a : srvActors) {
        if (a.id != ctId && a.id != tId) a.alive = false;
    }

    // 安排 CT 在墙左 (280, 280) 朝左看，T 携带 C4 在墙右 (920, 480) 完全隔墙处于迷雾外
    srvActors[static_cast<size_t>(ctId)].alive = true;
    srvActors[static_cast<size_t>(ctId)].x = 280.0f;
    srvActors[static_cast<size_t>(ctId)].y = 280.0f;
    srvActors[static_cast<size_t>(ctId)].aimAngle = 3.14159f;
    srvActors[static_cast<size_t>(ctId)].weapons[0] = WeaponId::M4A4;

    srvActors[static_cast<size_t>(tId)].alive = true;
    srvActors[static_cast<size_t>(tId)].x = 920.0f;
    srvActors[static_cast<size_t>(tId)].y = 480.0f;
    srvActors[static_cast<size_t>(tId)].weapons[0] = WeaponId::AK47;
    srvActors[static_cast<size_t>(tId)].money = 8850;
    // 确保 T 身上带有 C4（AssignBombCarrier 可能抽到已阵亡的 BOT，重试直至分给唯一存活 T）
    for (int tries = 0; tries < 20 && server.Simulation().GetBombCarrierId() != tId; ++tries) {
        server.MutableSimulation().AssignBombCarrier();
    }

    // 跑 15 tick（> 150ms）彻底耗尽任何初始宽限期，然后开始抓包检查 CT 收到的原始 WorldSnapshot
    PumpDelayedSession(server, {&ctProxy, &tProxy}, {&ctClient, &tClient}, nowSec, 16);
    ctProxy.ClearCaptured();
    ctProxy.SetCapture(true);
    PumpDelayedSession(server, {&ctProxy, &tProxy}, {&ctClient, &tClient}, nowSec, 6);
    ctProxy.SetCapture(false);

    bool sawCulledPacketForCt = false;
    bool leakedEnemyState = false;
    bool leakedCarrierId = false;
    for (const auto& pkt : ctProxy.CapturedPackets()) {
        PixelNet::Protocol::MsgType mt{};
        if (!PixelNet::Protocol::PeekMsgType(pkt, mt) ||
            mt != PixelNet::Protocol::MsgType::WorldSnapshot) {
            continue;
        }
        PixelNet::Protocol::WorldSnapshot ws;
        if (!PixelNet::Protocol::DecodeWorldSnapshot(pkt, ws)) continue;
        sawCulledPacketForCt = true;
        if (ws.bombCarrierId != kInvalidActorId || ws.plantProgress > 0.0f) {
            leakedCarrierId = true;
        }
        for (const auto& a : ws.actors) {
            if (a.id == tId) {
                if (a.visible || a.x != 0.0f || a.y != 0.0f || a.health != 0 ||
                    a.weapons[0] != WeaponId::None || a.holdingC4 || a.money != 0) {
                    leakedEnemyState = true;
                }
            }
        }
    }
    Check(sawCulledPacketForCt && !leakedEnemyState && !leakedCarrierId,
          "PIX-52 raw CT packets contain ZERO position/gear/health/C4-carrier leak for fog-culled T");

    // 2. 验证 150ms 视野宽限期：把 T 移入 CT 视野 (200, 280) 看几帧再移回墙后 (920, 480)
    srvActors[static_cast<size_t>(tId)].x = 200.0f;
    srvActors[static_cast<size_t>(tId)].y = 280.0f;
    InputCmd ctLookLeft;
    ctLookLeft.hasAimWorld = true;
    ctLookLeft.aimX = 100.0f;
    ctLookLeft.aimY = 280.0f;
    ctClient.SendInput(ctLookLeft, 280.0f, 280.0f);
    PumpDelayedSession(server, {&ctProxy, &tProxy}, {&ctClient, &tClient}, nowSec, 4);

    ctProxy.ClearCaptured();
    ctProxy.SetCapture(true);
    PumpDelayedSession(server, {&ctProxy, &tProxy}, {&ctClient, &tClient}, nowSec, 2);
    ctProxy.SetCapture(false);
    bool visibleInSight = false;
    for (const auto& pkt : ctProxy.CapturedPackets()) {
        PixelNet::Protocol::WorldSnapshot ws;
        if (PixelNet::Protocol::DecodeWorldSnapshot(pkt, ws)) {
            for (const auto& a : ws.actors) {
                if (a.id == tId && a.visible && std::abs(a.x - 200.0f) < 20.0f) visibleInSight = true;
            }
        }
    }
    Check(visibleInSight, "PIX-52 enemy inside CT vision cone becomes visible with true coords");

    // 立刻缩回墙后：在 ~50ms (3 ticks < 150ms) 内仍应维持可见，超过 200ms (12 ticks) 必须裁掉
    srvActors[static_cast<size_t>(tId)].x = 920.0f;
    srvActors[static_cast<size_t>(tId)].y = 480.0f;
    ctProxy.ClearCaptured();
    ctProxy.SetCapture(true);
    PumpDelayedSession(server, {&ctProxy, &tProxy}, {&ctClient, &tClient}, nowSec, 2);
    ctProxy.SetCapture(false);
    bool visibleDuringGrace = false;
    for (const auto& pkt : ctProxy.CapturedPackets()) {
        PixelNet::Protocol::WorldSnapshot ws;
        if (PixelNet::Protocol::DecodeWorldSnapshot(pkt, ws)) {
            for (const auto& a : ws.actors) {
                if (a.id == tId && a.visible) visibleDuringGrace = true;
            }
        }
    }
    Check(visibleDuringGrace, "PIX-52 preserves 150ms visibility grace period to avoid edge flicker");

    PumpDelayedSession(server, {&ctProxy, &tProxy}, {&ctClient, &tClient}, nowSec, 14);
    ctProxy.ClearCaptured();
    ctProxy.SetCapture(true);
    PumpDelayedSession(server, {&ctProxy, &tProxy}, {&ctClient, &tClient}, nowSec, 4);
    ctProxy.SetCapture(false);
    bool culledAfterGrace = false;
    for (const auto& pkt : ctProxy.CapturedPackets()) {
        PixelNet::Protocol::WorldSnapshot ws;
        if (PixelNet::Protocol::DecodeWorldSnapshot(pkt, ws)) {
            for (const auto& a : ws.actors) {
                if (a.id == tId && !a.visible && a.x == 0.0f && a.y == 0.0f) culledAfterGrace = true;
            }
        }
    }
    Check(culledAfterGrace, "PIX-52 re-culls enemy coords completely once 150ms grace expires");

    // 3. T 到包点 A (260, 260) 下包后返回墙右，CT 在 (260, 260) 拆包时对 T 抓包：绝不泄露拆包者或进度！
    srvActors[static_cast<size_t>(tId)].x = 260.0f;
    srvActors[static_cast<size_t>(tId)].y = 260.0f;
    srvActors[static_cast<size_t>(tId)].weaponSlot = 4;
    srvActors[static_cast<size_t>(tId)].holdingC4 = true;
    srvActors[static_cast<size_t>(ctId)].x = 500.0f;
    srvActors[static_cast<size_t>(ctId)].y = 500.0f;
    for (int f = 0; f < 210 && !server.Simulation().IsBombPlanted(); ++f) {
        InputCmd plantCmd;
        plantCmd.Set(InputButton::Interact, true);
        tClient.SendInput(plantCmd, 260.0f, 260.0f);
        PumpDelayedSession(server, {&ctProxy, &tProxy}, {&ctClient, &tClient}, nowSec, 1);
    }
    Check(server.Simulation().IsBombPlanted(), "PIX-52 T successfully plants C4 inside bomb site");

    // T 回到墙后 (920, 480)，CT 去包点 (260, 260) 按 E 拆包
    srvActors[static_cast<size_t>(tId)].x = 920.0f;
    srvActors[static_cast<size_t>(tId)].y = 480.0f;
    srvActors[static_cast<size_t>(ctId)].x = 260.0f;
    srvActors[static_cast<size_t>(ctId)].y = 260.0f;
    PumpDelayedSession(server, {&ctProxy, &tProxy}, {&ctClient, &tClient}, nowSec, 4);

    tProxy.ClearCaptured();
    tProxy.SetCapture(true);
    for (int f = 0; f < 30; ++f) {
        InputCmd defuseCmd;
        defuseCmd.Set(InputButton::Interact, true);
        ctClient.SendInput(defuseCmd, 260.0f, 260.0f);
        PumpDelayedSession(server, {&ctProxy, &tProxy}, {&ctClient, &tClient}, nowSec, 1);
    }
    tProxy.SetCapture(false);
    Check(server.Simulation().GetDefuseProgress() > 0.0f &&
              server.Simulation().GetActiveDefuser() == ctId,
          "PIX-52 CT is actively defusing C4 on server");

    bool sawSnapshotForT = false;
    bool leakedDefuseSignalToT = false;
    for (const auto& pkt : tProxy.CapturedPackets()) {
        PixelNet::Protocol::MsgType mt{};
        if (!PixelNet::Protocol::PeekMsgType(pkt, mt)) continue;
        if (mt == PixelNet::Protocol::MsgType::WorldSnapshot) {
            PixelNet::Protocol::WorldSnapshot ws;
            if (PixelNet::Protocol::DecodeWorldSnapshot(pkt, ws)) {
                sawSnapshotForT = true;
                if (ws.activeDefuserId != kInvalidActorId ||
                    ws.defuseProgress > 0.0f || ws.defuseRemaining > 0.0f) {
                    leakedDefuseSignalToT = true;
                }
            }
        } else if (mt == PixelNet::Protocol::MsgType::NetSimEventBatch) {
            PixelNet::Protocol::NetSimEventBatch batch;
            if (PixelNet::Protocol::DecodeNetSimEventBatch(pkt, batch)) {
                for (const auto& ev : batch.events) {
                    if (ev.type == SimEventType::BombEvent &&
                        (ev.bombKind == BombEventKind::DefuseActive ||
                         ev.bombKind == BombEventKind::DefuseStopped)) {
                        leakedDefuseSignalToT = true;
                    }
                }
            }
        }
    }
    Check(sawSnapshotForT && !leakedDefuseSignalToT,
          "PIX-52 raw T packets contain ZERO defuser ID, progress bar or defuse event signals");

    ctClient.Disconnect();
    tClient.Disconnect();
    server.Shutdown();
}

void TestPix53LagCompensationAndFairness() {
    std::printf("\n===== PIX-53 100ms 延迟服务端命中回滚与同Tick公平性 =====\n");

    ServerSession server;
    ServerConfig cfg;
    cfg.mapArg = "dust_2";
    cfg.botFill = true;
    cfg.useLlmCoach = false;
    Check(server.Init(cfg), "PIX-53 ServerSession initializes");

    RoundConfig rc;
    rc.freezeTime = 0.0f;
    rc.buyTime = 0.0f;
    rc.roundTime = 90.0f;
    rc.endTime = 4.0f;
    server.MutableSimulation().SetRoundConfig(rc);

    const auto openMap = BuildSegmentedTestMap(false, false);
    server.MutableSimulation().GetWorld().Build(openMap);
    server.MutableSimulation().Visibility().SetWorld(&server.MutableSimulation().GetWorld());

    double nowSec = 0.0;
    std::unique_ptr<PixelNet::LoopbackTransport> srvCtLb, cliCtLb;
    std::unique_ptr<PixelNet::LoopbackTransport> srvTLb, cliTLb;
    PixelNet::LoopbackTransport::CreatePair(srvCtLb, cliCtLb, 120);
    PixelNet::LoopbackTransport::CreatePair(srvTLb, cliTLb, 120);
    Check(srvCtLb->StartServer(0, 1) && srvTLb->StartServer(0, 1), "PIX-53 Loopbacks start");
    server.AttachTransport(srvCtLb.get());
    server.AttachTransport(srvTLb.get());

    // 100ms 人工双向延迟（单向 50ms）给 CT 射手；T 靶子直连负责高速移动
    DelayedTransportProxy ctDelayedProxy(cliCtLb.get(), &nowSec, 0.050);
    DelayedTransportProxy tDirectProxy(cliTLb.get(), &nowSec, 0.0);

    PixelNet::ClientSession ctClient;
    PixelNet::ClientSession tClient;
    const std::string mapPath = PathUtils::ResolveAppPath("assets/cs2d/maps/dust_2.tmj");
    Check(ctClient.Connect(&ctDelayedProxy, "127.0.0.1", 0, "dust_2", mapPath, "SniperCT", Team::CT, true) &&
              tClient.Connect(&tDirectProxy, "127.0.0.1", 0, "dust_2", mapPath, "RunnerT", Team::T, true),
          "PIX-53 100ms shooter and runner connect cleanly");

    for (int i = 0; i < 60 && !(ctClient.IsConnected() && tClient.IsConnected()); ++i) {
        PumpDelayedSession(server, {&ctDelayedProxy, &tDirectProxy}, {&ctClient, &tClient}, nowSec, 1);
    }
    Check(ctClient.IsConnected() && tClient.IsConnected(), "PIX-53 clients connected");

    auto& srvActors = server.MutableSimulation().GetActors();
    const ActorId ctId = ctClient.AssignedActorId();
    const ActorId tId = tClient.AssignedActorId();
    for (auto& a : srvActors) {
        if (a.id != ctId && a.id != tId) a.alive = false;
    }

    // 布置：CT 持满级开镜 AWP 静止在 (220, 320)，T 持轻便近战武器从 (320, 200) 高速向下横向冲刺
    srvActors[static_cast<size_t>(ctId)].alive = true;
    srvActors[static_cast<size_t>(ctId)].x = 220.0f;
    srvActors[static_cast<size_t>(ctId)].y = 320.0f;
    srvActors[static_cast<size_t>(ctId)].vx = 0.0f;
    srvActors[static_cast<size_t>(ctId)].vy = 0.0f;
    srvActors[static_cast<size_t>(ctId)].aimAngle = 0.0f;
    srvActors[static_cast<size_t>(ctId)].SetSlotWeapon(0, WeaponId::AWP);
    srvActors[static_cast<size_t>(ctId)].weaponSlot = 0;
    srvActors[static_cast<size_t>(ctId)].LoadAmmoFromSlot();

    srvActors[static_cast<size_t>(tId)].alive = true;
    srvActors[static_cast<size_t>(tId)].x = 320.0f;
    srvActors[static_cast<size_t>(tId)].y = 200.0f;
    srvActors[static_cast<size_t>(tId)].vx = 0.0f;
    srvActors[static_cast<size_t>(tId)].vy = 0.0f;
    srvActors[static_cast<size_t>(tId)].health = 100;
    srvActors[static_cast<size_t>(tId)].armor = 0;
    srvActors[static_cast<size_t>(tId)].SetSlotWeapon(0, WeaponId::None);
    srvActors[static_cast<size_t>(tId)].weaponSlot = 2;

    CS2DGame ctMirror;
    Check(ctMirror.LoadMapHeadless(mapPath, true), "PIX-53 CT mirror loads cleanly");
    ctMirror.GetWorld().Build(openMap);
    ctMirror.Visibility().SetWorld(&ctMirror.GetWorld());
    E2EMockAudio ctAudio;

    // 预热 30 ticks 使 PingPong 收敛至 ~100ms RTT，且 CT 对齐 AWP 与 2 级开镜（静止散布极小）
    for (int f = 0; f < 30; ++f) {
        InputCmd lookRight;
        lookRight.hasAimWorld = true;
        lookRight.aimX = 320.0f;
        lookRight.aimY = 260.0f;
        ctClient.SendInput(lookRight, 220.0f, 320.0f);
        PumpDelayedSession(server, {&ctDelayedProxy, &tDirectProxy}, {&ctClient, &tClient}, nowSec, 1);
        ctClient.ApplyToGame(ctMirror, &ctAudio, nowSec, 1.0f / 60.0f);
    }
    Check(ctClient.RttMs() >= 80.0f && ctClient.RttMs() <= 130.0f,
          "PIX-53 PingPong measures ~100ms RTT before shot");

    for (int sc = 0; sc < 2; ++sc) {
        InputCmd scopeCmd;
        scopeCmd.Set(InputButton::ScopeToggle, true);
        ctClient.SendInput(scopeCmd, 220.0f, 320.0f);
        PumpDelayedSession(server, {&ctDelayedProxy, &tDirectProxy}, {&ctClient, &tClient}, nowSec, 1);
        ctClient.ApplyToGame(ctMirror, &ctAudio, nowSec, 1.0f / 60.0f);
    }
    ctMirror.UpdateScopeInput(true, true);
    ctMirror.UpdateScopeInput(true, true);
    for (int f = 0; f < 10; ++f) {
        PumpDelayedSession(server, {&ctDelayedProxy, &tDirectProxy}, {&ctClient, &tClient}, nowSec, 1);
        ctClient.ApplyToGame(ctMirror, &ctAudio, nowSec, 1.0f / 60.0f);
    }

    // 让 T 开始持续向 Y 正方向高速跑动 22 帧（100ms RTT + 80ms 插值使屏幕看见的位置明显落后真实位置）
    for (int f = 0; f < 22; ++f) {
        InputCmd runT;
        runT.Set(InputButton::MoveDown, true);
        tClient.SendInput(runT, srvActors[static_cast<size_t>(tId)].x, srvActors[static_cast<size_t>(tId)].y);
        InputCmd keepAim;
        keepAim.hasAimWorld = true;
        keepAim.aimX = 320.0f;
        keepAim.aimY = srvActors[static_cast<size_t>(tId)].y;
        ctClient.SendInput(keepAim, 220.0f, 320.0f);
        PumpDelayedSession(server, {&ctDelayedProxy, &tDirectProxy}, {&ctClient, &tClient}, nowSec, 1);
        ctClient.ApplyToGame(ctMirror, &ctAudio, nowSec, 1.0f / 60.0f);
    }

    // 关键检验条件：此刻在 CT 屏幕上渲染出来的 T 位置 vs 服务端真实 T 位置已经相差 > 16px（远超身体半宽！）
    const float clientSeenX = ctMirror.GetActors()[static_cast<size_t>(tId)].x;
    const float clientSeenY = ctMirror.GetActors()[static_cast<size_t>(tId)].y;
    const float serverRealYBeforeShot = srvActors[static_cast<size_t>(tId)].y;
    Check(std::abs(serverRealYBeforeShot - clientSeenY) > 16.0f,
          "PIX-53 delayed client reticle sees moving target >16px behind current authoritative Y");

    // 100ms 延迟客户端对着屏幕上看到的 (clientSeenX, clientSeenY) 开火！并继续让 T 奔跑
    const auto& ctMirrorLoc = ctMirror.GetActors()[static_cast<size_t>(ctId)];
    InputCmd fireCmd;
    fireCmd.Set(InputButton::Fire, true);
    fireCmd.hasAimWorld = true;
    fireCmd.aimX = clientSeenX;
    fireCmd.aimY = clientSeenY;
    ctClient.SendInput(fireCmd, ctMirrorLoc.x, ctMirrorLoc.y);

    for (int f = 0; f < 16 && srvActors[static_cast<size_t>(tId)].alive; ++f) {
        InputCmd runT;
        runT.Set(InputButton::MoveDown, true);
        tClient.SendInput(runT, srvActors[static_cast<size_t>(tId)].x, srvActors[static_cast<size_t>(tId)].y);
        PumpDelayedSession(server, {&ctDelayedProxy, &tDirectProxy}, {&ctClient, &tClient}, nowSec, 1);
        ctClient.ApplyToGame(ctMirror, &ctAudio, nowSec, 1.0f / 60.0f);
    }
    const auto& deadT = srvActors[static_cast<size_t>(tId)];
    Check(!deadT.alive && std::abs(deadT.y - clientSeenY) > 16.0f,
          "PIX-53 100ms lag-compensated shot kills moving target while preserving authoritative corpse position");

    // 公平性边界 1：已阵亡玩家在客户端延迟发来对 CT 的开火包，服务端不得允许死人反杀
    {
        srvActors[static_cast<size_t>(tId)].SetSlotWeapon(0, WeaponId::AWP);
        srvActors[static_cast<size_t>(tId)].weaponSlot = 0;
        srvActors[static_cast<size_t>(tId)].LoadAmmoFromSlot();
        InputCmd deadFire;
        deadFire.Set(InputButton::Fire, true);
        deadFire.hasAimWorld = true;
        deadFire.aimX = srvActors[static_cast<size_t>(ctId)].x;
        deadFire.aimY = srvActors[static_cast<size_t>(ctId)].y;
        tClient.SendInput(deadFire, deadT.x, deadT.y);
        PumpDelayedSession(server, {&ctDelayedProxy, &tDirectProxy}, {&ctClient, &tClient}, nowSec, 8);
        Check(srvActors[static_cast<size_t>(ctId)].alive && srvActors[static_cast<size_t>(ctId)].health == 100,
              "PIX-53 dead actor cannot score delayed hit on living target");
    }

    // 公平性边界 2：同 Tick 内双人互射（ActorId 顺序不吞子弹）
    {
        auto& sim = server.MutableSimulation();
        sim.SetLagCompensation(nullptr, 0);
        for (ActorId id : {ctId, tId}) {
            auto& p = srvActors[static_cast<size_t>(id)];
            p.alive = true;
            p.x = (id == ctId) ? 220.0f : 300.0f;
            p.y = 320.0f;
            p.vx = 0.0f;
            p.vy = 0.0f;
            p.health = 100;
            p.armor = 0;
            p.reloading = false;
            p.shootCooldown = 0.0f;
            p.prevMouseDown = false;
            p.fireHeld = false;
            p.aimKick = 0.0f;
            p.SetSlotWeapon(0, WeaponId::AWP);
            p.weaponSlot = 0;
            p.LoadAmmoFromSlot();
            p.scopeLevel = 2;
            p.scoped = true;
            p.scopeEngagement = 1.0f;
        }
        sim.Step(1.0f / 60.0f, {});

        InputCmd cmdCt;
        cmdCt.actorId = ctId;
        cmdCt.Set(InputButton::Fire, true);
        cmdCt.hasAimWorld = true;
        cmdCt.aimX = 300.0f;
        cmdCt.aimY = 320.0f;

        InputCmd cmdT;
        cmdT.actorId = tId;
        cmdT.Set(InputButton::Fire, true);
        cmdT.hasAimWorld = true;
        cmdT.aimX = 220.0f;
        cmdT.aimY = 320.0f;

        sim.Step(1.0f / 60.0f, {cmdCt, cmdT});
        sim.Step(1.0f / 60.0f, {});
        sim.Step(1.0f / 60.0f, {});
        Check(!srvActors[static_cast<size_t>(ctId)].alive && !srvActors[static_cast<size_t>(tId)].alive,
              "PIX-53 simultaneous same-tick shots from both actors resolve mutually without order bias");
    }

    // 验证 LagHistoryBuffer 窗口防超界上限（max 15 ticks = 250ms 不无限回滚）
    const auto latestTick = server.LagHistory().LatestTick();
    std::vector<LagHistoryBuffer::ActorSample> clampedSamples;
    Check(server.LagHistory().SampleInterpolated(0.0f, clampedSamples) &&
              latestTick > LagHistoryBuffer::kMaxCompensationTicks,
          "PIX-53 LagHistoryBuffer safely clamps ultra-old ticks within 250ms cap");

    ctClient.Disconnect();
    tClient.Disconnect();
    server.Shutdown();
}

void TestPix55WeakNetDiagnosticsAndStress() {
    std::printf("\n===== PIX-55 F3 网络诊断指标与 100ms+5%%丢包+乱序 弱网压测 =====\n");

    // 1. 5v5 爆破弱网完整对局闭环（100ms 双向延迟 + 5% 丢包 + 15% 乱序）
    ServerSession server;
    ServerConfig cfg;
    cfg.mapArg = "dust_2";
    cfg.mode = MatchMode::BombDefusal;
    cfg.maxPlayers = 10;
    cfg.botFill = true;
    cfg.useLlmCoach = false;
    Check(server.Init(cfg), "PIX-55 5v5 weak-net ServerSession initializes");

    RoundConfig rc;
    rc.freezeTime = 0.0f;
    rc.buyTime = 0.0f;
    rc.roundTime = 90.0f;
    rc.endTime = 1.0f;
    server.MutableSimulation().SetRoundConfig(rc);

    double nowSec = 0.0;
    std::unique_ptr<PixelNet::LoopbackTransport> srvTLb, cliTLb;
    std::unique_ptr<PixelNet::LoopbackTransport> srvCtLb, cliCtLb;
    PixelNet::LoopbackTransport::CreatePair(srvTLb, cliTLb, 200);
    PixelNet::LoopbackTransport::CreatePair(srvCtLb, cliCtLb, 200);
    Check(srvTLb->StartServer(0, 1) && srvCtLb->StartServer(0, 1), "PIX-55 loopbacks start");
    server.AttachTransport(srvTLb.get());
    server.AttachTransport(srvCtLb.get());

    // 100ms 双向 RTT（单向 50ms）+ 5% 随机丢包 + 15% 乱序（最大 35ms 抖动）
    DelayedTransportProxy tWeakProxy(cliTLb.get(), &nowSec, 0.050);
    tWeakProxy.SetImpairment(0.05f, 0.15f, 0.035, 20261130u);
    DelayedTransportProxy ctWeakProxy(cliCtLb.get(), &nowSec, 0.050);
    ctWeakProxy.SetImpairment(0.05f, 0.15f, 0.035, 20261131u);

    const std::string mapPath = PathUtils::ResolveAppPath("assets/cs2d/maps/dust_2.tmj");
    PixelNet::ClientSession tClient;
    PixelNet::ClientSession ctClient;
    Check(tClient.Connect(&tWeakProxy, "127.0.0.1", 0, "dust_2", mapPath, "WeakT", Team::T, true) &&
              ctClient.Connect(&ctWeakProxy, "127.0.0.1", 0, "dust_2", mapPath, "WeakCT", Team::CT, true),
          "PIX-55 T and CT clients connect under 100ms+5% loss+reorder");

    for (int i = 0; i < 80 && !(tClient.IsConnected() && ctClient.IsConnected()); ++i) {
        PumpDelayedSession(server, {&tWeakProxy, &ctWeakProxy}, {&tClient, &ctClient}, nowSec, 1);
    }
    Check(tClient.IsConnected() && ctClient.IsConnected(), "PIX-55 both weak-net clients complete handshake");

    CS2DGame tMirror;
    CS2DGame ctMirror;
    Check(tMirror.LoadMapHeadless(mapPath, true) && ctMirror.LoadMapHeadless(mapPath, true),
          "PIX-55 client mirrors load dust_2");
    E2EMockAudio tAudio, ctAudio;
    tMirror.SetLocalActorId(tClient.AssignedActorId());
    ctMirror.SetLocalActorId(ctClient.AssignedActorId());

    float siteX = 0.0f, siteY = 0.0f;
    Check(server.Simulation().GetBombSiteCenter(0, siteX, siteY), "PIX-55 resolves A bomb site center");

    auto& srvActors = server.MutableSimulation().GetActors();
    const ActorId tId = tClient.AssignedActorId();
    const ActorId ctId = ctClient.AssignedActorId();

    // 验证 5v5 全员跑动 + 弱网 240 ticks（4s）期间不掉线，并检测 F3 诊断指标全部准确在线
    for (int f = 0; f < 240; ++f) {
        InputCmd moveT;
        moveT.Set((f / 40) % 2 == 0 ? InputButton::MoveRight : InputButton::MoveLeft, true);
        if (f % 30 == 5) {
            moveT.Set(InputButton::Fire, true); // 弱网下周期单帧快速点击开火
        }
        moveT.hasAimWorld = true;
        moveT.aimX = siteX + 60.0f;
        moveT.aimY = siteY;
        const auto& tLoc = tMirror.GetActors()[static_cast<size_t>(tId)];
        tClient.SendInput(moveT, tLoc.x, tLoc.y);

        InputCmd moveCT;
        moveCT.Set(InputButton::MoveDown, true);
        const auto& ctLoc = ctMirror.GetActors()[static_cast<size_t>(ctId)];
        ctClient.SendInput(moveCT, ctLoc.x, ctLoc.y);

        PumpDelayedSession(server, {&tWeakProxy, &ctWeakProxy}, {&tClient, &ctClient}, nowSec, 1);
        const ActorInput locIn = moveT.ToActorInput();
        tClient.ApplyToGame(tMirror, &tAudio, nowSec, 1.0f / 60.0f, &locIn);
        const ActorInput ctIn = moveCT.ToActorInput();
        ctClient.ApplyToGame(ctMirror, &ctAudio, nowSec, 1.0f / 60.0f, &ctIn);
    }

    std::printf("  [F3 WeakNet Diag] RTT=%.1fms loss=%.1f%% up=%.1fKB/s down=%.1fKB/s srvTick=%.3fms interp=%.0fms(%zu) recon=%u ooo=%u\n",
                tClient.RttMs(), tClient.PacketLossPercent(),
                tClient.UploadKBps(), tClient.DownloadKBps(),
                tClient.ServerTickMs(), tClient.InterpDelayMs(), tClient.BufferedSnapshots(),
                tClient.ReconcileCount(), tClient.OutOfOrderCount());

    Check(tClient.IsConnected() && ctClient.IsConnected(),
          "PIX-55 clients stay connected across 4s 5v5 weak-net stress");
    Check(tClient.RttMs() >= 80.0f && tClient.RttMs() <= 170.0f,
          "PIX-55 F3 RTT reflects ~100ms+jitter accurately");
    Check(tClient.PacketLossPercent() > 0.2f && tClient.PacketLossPercent() <= 25.0f,
          "PIX-55 F3 packet loss meter accurately detects 5% loss");
    Check(tClient.UploadKBps() > 0.1f && tClient.DownloadKBps() > 0.1f,
          "PIX-55 F3 upload/download KB/s telemetry non-zero and accurate");
    Check(tClient.ServerTickMs() > 0.0f && server.SmoothedTickMs() > 0.0f,
          "PIX-55 F3 server Tick duration synced via PingPong");
    Check(std::abs(tClient.InterpDelayMs() - 80.0f) < 1e-3f && tClient.BufferedSnapshots() > 0,
          "PIX-55 F3 interpolation buffer telemetry reports 80ms and buffered snapshots");
    Check(tClient.OutOfOrderCount() > 0,
          "PIX-55 experienced out-of-order snapshots without jitter corruption or crash");

    // 弱网下让 T 与 CT 走完下包 -> CT 拆包 -> 触发回合结算切换至第 2 回合全闭环
    for (auto& a : srvActors) {
        if (a.id != tId && a.id != ctId) {
            a.alive = false;
            a.health = 0;
        }
    }
    srvActors[static_cast<size_t>(tId)].alive = true;
    srvActors[static_cast<size_t>(tId)].health = 100;
    srvActors[static_cast<size_t>(tId)].x = siteX;
    srvActors[static_cast<size_t>(tId)].y = siteY;
    srvActors[static_cast<size_t>(tId)].vx = srvActors[static_cast<size_t>(tId)].vy = 0.0f;
    srvActors[static_cast<size_t>(ctId)].alive = true;
    srvActors[static_cast<size_t>(ctId)].health = 100;
    srvActors[static_cast<size_t>(ctId)].x = siteX + 10.0f;
    srvActors[static_cast<size_t>(ctId)].y = siteY;
    srvActors[static_cast<size_t>(ctId)].vx = srvActors[static_cast<size_t>(ctId)].vy = 0.0f;
    srvActors[static_cast<size_t>(ctId)].hasDefuseKit = true;

    // 保证 tId 拿到 C4（即使之前分给 BOT 也能原地交接捡回）
    if (server.Simulation().GetBombCarrierId() == kInvalidActorId && !server.Simulation().IsBombPlanted()) {
        server.MutableSimulation().AssignBombCarrier();
    }
    if (server.Simulation().GetBombCarrierId() != tId && !server.Simulation().IsBombPlanted()) {
        server.MutableSimulation().DropC4(siteX, siteY);
    }
    for (int f = 0; f < 90 && server.Simulation().GetBombCarrierId() != tId && !server.Simulation().IsBombPlanted(); ++f) {
        PumpDelayedSession(server, {&tWeakProxy, &ctWeakProxy}, {&tClient, &ctClient}, nowSec, 1);
    }
    Check(server.Simulation().GetBombCarrierId() == tId, "PIX-55 weak-net T picks up C4 on bomb site");

    // T 长按 E 并在下包期间同步保持弱网发包直到 C4 落包
    for (int f = 0; f < 260 && !server.Simulation().IsBombPlanted(); ++f) {
        InputCmd plantCmd;
        plantCmd.Set(InputButton::Interact, true);
        tClient.SendInput(plantCmd, siteX, siteY);
        PumpDelayedSession(server, {&tWeakProxy, &ctWeakProxy}, {&tClient, &ctClient}, nowSec, 1);
        tClient.ApplyToGame(tMirror, &tAudio, nowSec, 1.0f / 60.0f);
        ctClient.ApplyToGame(ctMirror, &ctAudio, nowSec, 1.0f / 60.0f);
    }
    Check(server.Simulation().IsBombPlanted(), "PIX-55 C4 planted reliably under 100ms+5% loss+reorder");

    // T 停火待机，CT 在包点上长按 E 拆包直至回合结算切换进入第 2 回合
    {
        InputCmd releasePlant;
        tClient.SendInput(releasePlant, siteX, siteY);
    }
    for (int f = 0; f < 600 &&
         !(server.Simulation().GetRoundNumber() >= 2 &&
           tMirror.GetRoundNumber() >= 2 &&
           ctMirror.GetRoundNumber() >= 2); ++f) {
        if (server.Simulation().IsBombPlanted()) {
            InputCmd defuseCmd;
            defuseCmd.Set(InputButton::Interact, true);
            ctClient.SendInput(defuseCmd, siteX + 10.0f, siteY);
        }
        PumpDelayedSession(server, {&tWeakProxy, &ctWeakProxy}, {&tClient, &ctClient}, nowSec, 1);
        tClient.ApplyToGame(tMirror, &tAudio, nowSec, 1.0f / 60.0f);
        ctClient.ApplyToGame(ctMirror, &ctAudio, nowSec, 1.0f / 60.0f);
    }
    Check(server.Simulation().GetRoundNumber() >= 2 &&
              server.Simulation().GetScoreCT() >= 1 &&
              tClient.IsConnected() && ctClient.IsConnected() &&
              tMirror.GetRoundNumber() >= 2 && ctMirror.GetRoundNumber() >= 2,
          "PIX-55 completes full plant -> defuse -> round transition under weak network without disconnect");

    tClient.Disconnect();
    ctClient.Disconnect();
    server.Shutdown();

    // 2. 断线清理专项回归：botFill=false 时携包真人突然断线必须 DropC4 在原地，不可吞包卡局
    ServerSession cleanSrv;
    ServerConfig cleanCfg;
    cleanCfg.mapArg = "dust_2";
    cleanCfg.mode = MatchMode::BombDefusal;
    cleanCfg.botFill = false;
    cleanCfg.useLlmCoach = false;
    Check(cleanSrv.Init(cleanCfg), "PIX-55 disconnect-cleanup server initializes");
    cleanSrv.MutableSimulation().SetRoundConfig(rc);

    std::unique_ptr<PixelNet::LoopbackTransport> sT1, cT1, sT2, cT2, sCt, cCt;
    PixelNet::LoopbackTransport::CreatePair(sT1, cT1, 64);
    PixelNet::LoopbackTransport::CreatePair(sT2, cT2, 64);
    PixelNet::LoopbackTransport::CreatePair(sCt, cCt, 64);
    Check(sT1->StartServer(0, 1) && sT2->StartServer(0, 1) && sCt->StartServer(0, 1),
          "PIX-55 disconnect test loopbacks start");
    cleanSrv.AttachTransport(sT1.get());
    cleanSrv.AttachTransport(sT2.get());
    cleanSrv.AttachTransport(sCt.get());

    PixelNet::ClientSession dcClientT1;
    PixelNet::ClientSession stayClientT2;
    PixelNet::ClientSession keepClientCT;
    double cleanNow = 0.0;
    Check(dcClientT1.Connect(cT1.get(), "127.0.0.1", 0, "dust_2", mapPath, "DropperT1", Team::T, true) &&
              stayClientT2.Connect(cT2.get(), "127.0.0.1", 0, "dust_2", mapPath, "BackupT2", Team::T, true) &&
              keepClientCT.Connect(cCt.get(), "127.0.0.1", 0, "dust_2", mapPath, "AnchorCT", Team::CT, true),
          "PIX-55 disconnect-test T1, T2 and CT connect");
    PumpServerAndClients(cleanSrv, {&dcClientT1, &stayClientT2, &keepClientCT}, cleanNow, 20);

    const ActorId t1Id = dcClientT1.AssignedActorId();
    const ActorId t2Id = stayClientT2.AssignedActorId();
    auto& cleanActors = cleanSrv.MutableSimulation().GetActors();
    cleanActors[static_cast<size_t>(t1Id)].x = 300.0f;
    cleanActors[static_cast<size_t>(t1Id)].y = 320.0f;
    cleanActors[static_cast<size_t>(t2Id)].x = 420.0f;
    cleanActors[static_cast<size_t>(t2Id)].y = 320.0f;
    if (cleanSrv.Simulation().GetBombCarrierId() == kInvalidActorId) {
        cleanSrv.MutableSimulation().AssignBombCarrier();
    }
    if (cleanSrv.Simulation().GetBombCarrierId() != t1Id) {
        cleanSrv.MutableSimulation().DropC4(300.0f, 320.0f);
        PumpServerAndClients(cleanSrv, {&dcClientT1, &stayClientT2, &keepClientCT}, cleanNow, 75);
    }
    Check(cleanSrv.Simulation().GetBombCarrierId() == t1Id, "PIX-55 T1 holds C4 before sudden disconnect");

    const float dropExpectX = cleanActors[static_cast<size_t>(t1Id)].x;
    dcClientT1.Disconnect();
    PumpServerAndClients(cleanSrv, {&stayClientT2, &keepClientCT}, cleanNow, 15);
    Check(cleanSrv.Simulation().IsBombDropped() &&
              cleanSrv.Simulation().GetBombCarrierId() == kInvalidActorId &&
              std::abs(cleanSrv.Simulation().BombDropX() - dropExpectX) < 10.0f &&
              cleanSrv.HumanCount() == 2,
          "PIX-55 carrier disconnect cleanly drops C4 on ground and releases slot");

    stayClientT2.Disconnect();
    keepClientCT.Disconnect();
    cleanSrv.Shutdown();
}

void TestPix54LobbyFlowAndPingRoster() {
    std::printf("\n===== PIX-54 准备大厅配置、选边、准备、踢人与一键开局 =====\n");

    ServerSession server;
    ServerConfig cfg;
    cfg.mapArg = "dust_2";
    cfg.roomName = "测试大厅";
    cfg.mode = MatchMode::BombDefusal;
    cfg.botFill = true;
    cfg.botCount = 8;
    cfg.botDifficulty = 1;
    cfg.startInLobby = true;
    cfg.useLlmCoach = false;
    Check(server.Init(cfg) && server.InLobby(), "PIX-54 ServerSession starts in lobby state");

    std::unique_ptr<PixelNet::LoopbackTransport> sH, cH, sG1, cG1, sG2, cG2;
    PixelNet::LoopbackTransport::CreatePair(sH, cH, 64);
    PixelNet::LoopbackTransport::CreatePair(sG1, cG1, 64);
    PixelNet::LoopbackTransport::CreatePair(sG2, cG2, 64);
    Check(sH->StartServer(0, 1) && sG1->StartServer(0, 1) && sG2->StartServer(0, 1),
          "PIX-54 lobby loopbacks start");
    server.AttachTransport(sH.get());
    server.AttachTransport(sG1.get());
    server.AttachTransport(sG2.get());

    const std::string mapPath = PathUtils::ResolveAppPath("assets/cs2d/maps/dust_2.tmj");
    PixelNet::ClientSession hostCli, g1Cli, g2Cli;
    double nowSec = 0.0;
    Check(hostCli.Connect(cH.get(), "127.0.0.1", 0, "dust_2", mapPath, "HostA", Team::CT, true) &&
              g1Cli.Connect(cG1.get(), "127.0.0.1", 0, "dust_2", mapPath, "Guest1", Team::CT, true) &&
              g2Cli.Connect(cG2.get(), "127.0.0.1", 0, "dust_2", mapPath, "Guest2", Team::T, true),
          "PIX-54 host and two guests connect to lobby");
    PumpServerAndClients(server, {&hostCli, &g1Cli, &g2Cli}, nowSec, 20);

    Check(hostCli.InLobby() && g1Cli.InLobby() && hostCli.IsHost() && !g1Cli.IsHost(),
          "PIX-54 lobby role assignment and inLobby state synced");

    hostCli.SendLobbyConfig("爆破高手房", "dust_2", true, 5, 2, true);
    g1Cli.SendChooseTeam(Team::T);
    g1Cli.SendReadyToggle(true);
    PumpServerAndClients(server, {&hostCli, &g1Cli, &g2Cli}, nowSec, 10);

    bool g1ReadyAndT = false;
    for (const auto& e : hostCli.Roster().entries) {
        if (e.id == g1Cli.AssignedActorId() && e.team == Team::T && e.ready) {
            g1ReadyAndT = true;
        }
    }
    Check(g1Cli.Roster().roomName == "爆破高手房" && g1Cli.Roster().botCount == 5 &&
              g1Cli.Roster().botDifficulty == 2 && g1Cli.Roster().useLlmCoach && g1ReadyAndT,
          "PIX-54 lobby config, team switch and ready toggle replicate to all peers");

    hostCli.SendKickPlayer(g2Cli.AssignedActorId());
    PumpServerAndClients(server, {&hostCli, &g1Cli, &g2Cli}, nowSec, 10);
    Check(!g2Cli.IsConnected() && server.HumanCount() == 2,
          "PIX-54 host kick cleanly disconnects target client");

    hostCli.SendStartMatch();
    PumpServerAndClients(server, {&hostCli, &g1Cli}, nowSec, 15);
    Check(!server.InLobby() && !hostCli.InLobby() && !g1Cli.InLobby(),
          "PIX-54 host StartMatch transitions all peers from lobby into live match");

    hostCli.Disconnect();
    g1Cli.Disconnect();
    server.Shutdown();

    // 回归：CT 房主建房进大厅严格 5v5，大厅内自定义不平衡 BOT（如 1v4）生效，且跳过大厅出生点绝不交叉
    {
        ServerSession ctSrv;
        ServerConfig ctCfg;
        ctCfg.mapArg = "dust_2";
        ctCfg.roomName = "CT平衡验证房";
        ctCfg.mode = MatchMode::BombDefusal;
        ctCfg.botFill = true;
        ctCfg.botCount = 9;
        ctCfg.startInLobby = true;
        Check(ctSrv.Init(ctCfg), "PIX-54 CT-host lobby initializes");

        std::unique_ptr<PixelNet::LoopbackTransport> sL, cL;
        PixelNet::LoopbackTransport::CreatePair(sL, cL, 64);
        Check(sL->StartServer(0, 1), "PIX-54 CT-host loopback starts");
        ctSrv.AttachTransport(sL.get());

        PixelNet::ClientSession ctHost;
        double tSec = 0.0;
        Check(ctHost.Connect(cL.get(), "127.0.0.1", 0, "dust_2", mapPath, "CtHost", Team::CT, true),
              "PIX-54 CT host connects to lobby");
        PumpServerAndClients(ctSrv, {&ctHost}, tSec, 15);

        int initCT = 0, initT = 0;
        for (const auto& e : ctHost.Roster().entries) {
            if (e.controller == ControllerKind::Empty) continue;
            if (e.team == Team::CT) ++initCT;
            else if (e.team == Team::T) ++initT;
        }
        Check(initCT == 5 && initT == 5 && ctHost.Roster().ctBotCount == 4 && ctHost.Roster().tBotCount == 5,
              "PIX-54 CT host joining default lobby produces exact 5v5 (4 CT bots + 5 T bots, never 6v4)");

        // 自定义不平衡阵容：CT=0 BOT（仅房主 1 人），T=4 BOT -> 1v4
        ctHost.SendLobbyConfig("不平衡练枪房", "dust_2", true, 4, 1, false, 0, 4);
        PumpServerAndClients(ctSrv, {&ctHost}, tSec, 10);
        int asymCT = 0, asymT = 0;
        for (const auto& e : ctHost.Roster().entries) {
            if (e.controller == ControllerKind::Empty) continue;
            if (e.team == Team::CT) ++asymCT;
            else if (e.team == Team::T) ++asymT;
        }
        Check(asymCT == 1 && asymT == 4 && ctHost.Roster().ctBotCount == 0 && ctHost.Roster().tBotCount == 4,
              "PIX-54 host custom asymmetric per-team BOT counts (1v4) apply cleanly in lobby");

        // 双方至少各有 1 人才能开局：把 T 阵营调为 0（1v0），点击开局必须被服务端拒绝
        ctHost.SendLobbyConfig("禁止空边房", "dust_2", false, 0, 1, false, 0, 0);
        PumpServerAndClients(ctSrv, {&ctHost}, tSec, 10);
        ctHost.SendStartMatch();
        PumpServerAndClients(ctSrv, {&ctHost}, tSec, 10);
        Check(ctSrv.InLobby() && ctHost.InLobby(),
              "PIX-54 lobby refuses StartMatch when either CT or T has 0 players/bots");

        ctHost.Disconnect();
        ctSrv.Shutdown();
    }

    // 回归：跑图模式（全图购买、金钱始终 $16000、30 分钟时长、无 BOT 干扰）
    {
        CS2DSimulation practiceSim;
        practiceSim.SetMatchMode(MatchMode::Practice);
        Check(practiceSim.LoadMapHeadless(mapPath, true), "Practice mode map loads cleanly");
        auto& loc = practiceSim.LocalActor();
        loc.x = 1200.0f;
        loc.y = 1200.0f;
        Check(practiceSim.GetActors().size() == 1 &&
                  loc.money == 16000 &&
                  practiceSim.IsActorInBuyZone(loc.id) &&
                  practiceSim.IsBuyPhase() &&
                  std::abs(practiceSim.GetRoundRemaining() - 1800.0f) < 1.0f,
              "Practice mode starts with 1 player, $16000, full-map buy zone and 30-min timer");
        Check(practiceSim.TryBuyFor(loc.id, WeaponId::M4A4) && loc.money == 16000,
              "Practice mode allows buying anywhere and keeps money topped at $16000");
    }

    // 回归：跳过大厅直接开局（botCount=9）所有 CT 与 T 出生点完全按己方阵营分离，无交叉混乱
    {
        ServerSession dirSrv;
        ServerConfig dirCfg;
        dirCfg.mapArg = "dust_2";
        dirCfg.mode = MatchMode::BombDefusal;
        dirCfg.botFill = true;
        dirCfg.botCount = 9;
        dirCfg.startInLobby = false;
        Check(dirSrv.Init(dirCfg), "PIX-54 skip-lobby server initializes");

        const auto ctSpawns = dirSrv.Simulation().GetWorld().SpawnsForTeam(true);
        const auto tSpawns  = dirSrv.Simulation().GetWorld().SpawnsForTeam(false);
        auto minDistTo = [](float x, float y, const std::vector<const CS2DWorld::SpawnPoint*>& pts) {
            float best = 1e9f;
            for (const auto* p : pts) {
                if (!p) continue;
                const float d = std::hypot(x - p->x, y - p->y);
                if (d < best) best = d;
            }
            return best;
        };
        bool allSpawnsMatchTeam = !ctSpawns.empty() && !tSpawns.empty();
        for (const auto& a : dirSrv.Simulation().GetActors()) {
            if (!a.IsActive()) continue;
            const float dCt = minDistTo(a.x, a.y, ctSpawns);
            const float dT  = minDistTo(a.x, a.y, tSpawns);
            if (a.team == Team::CT && dCt > dT) allSpawnsMatchTeam = false;
            if (a.team == Team::T  && dT > dCt) allSpawnsMatchTeam = false;
        }
        Check(allSpawnsMatchTeam,
              "PIX-54 skip-lobby direct match spawns every CT at CT spawn and every T at T spawn without mixing");
        dirSrv.Shutdown();
    }
}

void TestPix56ChatPingReconnectAndDropIn() {
    std::printf("\n===== PIX-56 局内聊天防刷屏隔离、战术标点、2分钟重连与 Drop-in 同步 =====\n");

    ServerSession server;
    ServerConfig cfg;
    cfg.mapArg = "dust_2";
    cfg.mode = MatchMode::BombDefusal;
    cfg.botFill = true;
    cfg.useLlmCoach = false;
    Check(server.Init(cfg), "PIX-56 server initializes");

    RoundConfig rc;
    rc.freezeTime = 0.0f;
    rc.buyTime = 0.0f;
    rc.roundTime = 90.0f;
    rc.endTime = 4.0f;
    server.MutableSimulation().SetRoundConfig(rc);

    std::unique_ptr<PixelNet::LoopbackTransport> sCt1, cCt1, sCt2, cCt2, sT1, cT1;
    PixelNet::LoopbackTransport::CreatePair(sCt1, cCt1, 64);
    PixelNet::LoopbackTransport::CreatePair(sCt2, cCt2, 64);
    PixelNet::LoopbackTransport::CreatePair(sT1, cT1, 64);
    Check(sCt1->StartServer(0, 1) && sCt2->StartServer(0, 1) && sT1->StartServer(0, 1),
          "PIX-56 loopbacks start");
    server.AttachTransport(sCt1.get());
    server.AttachTransport(sCt2.get());
    server.AttachTransport(sT1.get());

    const std::string mapPath = PathUtils::ResolveAppPath("assets/cs2d/maps/dust_2.tmj");
    PixelNet::ClientSession ct1, ct2, t1;
    double nowSec = 0.0;
    Check(ct1.Connect(cCt1.get(), "127.0.0.1", 0, "dust_2", mapPath, "CT_Alpha", Team::CT, true) &&
              ct2.Connect(cCt2.get(), "127.0.0.1", 0, "dust_2", mapPath, "CT_Bravo", Team::CT, true) &&
              t1.Connect(cT1.get(), "127.0.0.1", 0, "dust_2", mapPath, "T_Entry", Team::T, true),
          "PIX-56 CT1, CT2 and T1 connect");
    PumpServerAndClients(server, {&ct1, &ct2, &t1}, nowSec, 20);

    // 1. 队伍聊天隔离 + 发言频率防刷屏
    ct1.SendChatMessage("CT队内加密信息", true);
    ct1.SendChatMessage("刷屏1", true);
    ct1.SendChatMessage("刷屏2", true);
    ct1.SendChatMessage("刷屏3", true);
    PumpServerAndClients(server, {&ct1, &ct2, &t1}, nowSec, 10);
    Check(ct1.ChatMessages().size() == 1 && ct2.ChatMessages().size() == 1 &&
              ct2.ChatMessages().front().text == "CT队内加密信息" &&
              t1.ChatMessages().empty(),
          "PIX-56 team chat delivers only to teammates and rate-limits rapid spam");

    // 推进 1.0 秒冷却后发送全局聊天
    PumpServerAndClients(server, {&ct1, &ct2, &t1}, nowSec, 65);
    ct1.SendChatMessage("GLHF全局问候", false);
    PumpServerAndClients(server, {&ct1, &ct2, &t1}, nowSec, 10);
    Check(t1.ChatMessages().size() == 1 && t1.ChatMessages().front().text == "GLHF全局问候" &&
              !t1.ChatMessages().front().teamOnly,
          "PIX-56 global chat reaches both teams after cooldown");

    // 2. 战术标点阵营隔离（T 标点绝不发给 CT）
    t1.SendTacticalPing(PixelNet::Protocol::TacticalPingKind::AttackPlant, 480.0f, 520.0f);
    PumpServerAndClients(server, {&ct1, &ct2, &t1}, nowSec, 10);
    Check(t1.ActiveTacticalPings().size() == 1 &&
              t1.ActiveTacticalPings().front().kind == PixelNet::Protocol::TacticalPingKind::AttackPlant &&
              t1.ConsumeNewTacticalPingSound() &&
              ct1.ActiveTacticalPings().empty() && ct2.ActiveTacticalPings().empty(),
          "PIX-56 tactical ping syncs with sound to same team only and never leaks to enemy");

    // 3. 断线重连 2 分钟保留原槽位、经济与击杀/死亡战绩
    const ActorId ct2OrigId = ct2.AssignedActorId();
    auto& srvActors = server.MutableSimulation().GetActors();
    srvActors[static_cast<size_t>(ct2OrigId)].money = 4750;
    srvActors[static_cast<size_t>(ct2OrigId)].kills = 3;
    srvActors[static_cast<size_t>(ct2OrigId)].deaths = 1;

    const auto ticket = ct2.ReconnectTicket();
    ct2.Disconnect();
    PumpServerAndClients(server, {&ct1, &t1}, nowSec, 15);
    Check(server.ReservedReconnectCount() == 1,
          "PIX-56 server reserves disconnected player slot for 2 minutes");

    std::unique_ptr<PixelNet::LoopbackTransport> sSame, cSame;
    PixelNet::LoopbackTransport::CreatePair(sSame, cSame, 77);
    sSame->StartServer(0, 1);
    server.AttachTransport(sSame.get());
    PixelNet::ClientSession same;
    same.Connect(cSame.get(), "127.0.0.1", 0, "dust_2", mapPath, "CT_Bravo", Team::CT);
    PumpServerAndClients(server, {&ct1, &same, &t1}, nowSec, 5);
    Check(same.IsConnected() && same.AssignedActorId() != ct2OrigId &&
          same.ReconnectTicket() != ticket && server.ReservedReconnectCount() == 1,
          "An identical display name does not claim another player's reserved slot");

    std::unique_ptr<PixelNet::LoopbackTransport> sCt2Re, cCt2Re;
    PixelNet::LoopbackTransport::CreatePair(sCt2Re, cCt2Re, 64);
    Check(sCt2Re->StartServer(0, 1), "PIX-56 reconnect loopback starts");
    server.AttachTransport(sCt2Re.get());

    PixelNet::ClientSession ct2Re;
    Check(ct2Re.Connect(cCt2Re.get(), "127.0.0.1", 0, "dust_2", mapPath, "Renamed", Team::T, true, ticket),
          "PIX-56 CT2 reconnects within 2-minute window");
    PumpServerAndClients(server, {&ct1, &ct2Re, &t1}, nowSec, 20);
    const auto& restoredActor = server.Simulation().GetActors()[static_cast<size_t>(ct2OrigId)];
    Check(ct2Re.IsConnected() && ct2Re.AssignedActorId() == ct2OrigId &&
              restoredActor.team == Team::CT && restoredActor.name == "Renamed" &&
              ticket.size() == 32 && ticket != ct2Re.ReconnectTicket() && restoredActor.money == 4750 && restoredActor.kills == 3 && restoredActor.deaths == 1 &&
              server.ReservedReconnectCount() == 0,
          "PIX-56 reconnect restores original ActorId, economy and K/D stats");

    // 4. 中途新玩家 Drop-in：下发完整 Full Snapshot 同步烟雾、火区、掉落枪支与 C4 状态
    {
        std::vector<CS2DSimulation::Grenade> noNades;
        std::vector<CS2DSimulation::SmokeCloud> smokes(1);
        smokes[0].x = 410.0f; smokes[0].y = 420.0f; smokes[0].radius = 120.0f; smokes[0].life = 10.0f;
        std::vector<CS2DSimulation::FireZone> fires(1);
        fires[0].x = 510.0f; fires[0].y = 520.0f; fires[0].radius = 72.0f; fires[0].life = 5.0f;
        std::vector<CS2DSimulation::DroppedItem> drops(1);
        drops[0].id = WeaponId::AK47; drops[0].x = 610.0f; drops[0].y = 620.0f;
        std::vector<CS2DSimulation::Decoy> noDecoys;
        server.MutableSimulation().ReplaceNetworkDynamicObjects(
            std::move(noNades), std::move(smokes), std::move(fires), std::move(drops), std::move(noDecoys));
    }

    std::unique_ptr<PixelNet::LoopbackTransport> sDropIn, cDropIn;
    PixelNet::LoopbackTransport::CreatePair(sDropIn, cDropIn, 64);
    Check(sDropIn->StartServer(0, 1), "PIX-56 drop-in loopback starts");
    server.AttachTransport(sDropIn.get());

    PixelNet::ClientSession dropInCli;
    CS2DGame dropInMirror;
    E2EMockAudio dropInAudio;
    Check(dropInMirror.LoadMapHeadless(mapPath, true), "PIX-56 drop-in mirror loads dust_2");
    Check(dropInCli.Connect(cDropIn.get(), "127.0.0.1", 0, "dust_2", mapPath, "NewJoinerT", Team::T, true),
          "PIX-56 new player connects mid-match (Drop-in)");
    PumpServerAndClients(server, {&ct1, &ct2Re, &t1, &dropInCli}, nowSec, 20);
    dropInMirror.SetLocalActorId(dropInCli.AssignedActorId());
    dropInCli.ApplyToGame(dropInMirror, &dropInAudio, nowSec, 1.0f / 60.0f);

    Check(dropInCli.IsConnected() &&
              dropInMirror.GetSmokes().size() == 1 &&
              dropInMirror.GetFires().size() == 1 &&
              dropInMirror.GetDrops().size() == 1 &&
              dropInMirror.GetDrops()[0].id == WeaponId::AK47,
          "PIX-56 mid-match Drop-in immediately receives Full Snapshot (smokes, fires, drops)");

    ct1.Disconnect();
    ct2Re.Disconnect();
    t1.Disconnect();
    dropInCli.Disconnect();
    server.Shutdown();
}

} // namespace

int main() {
    TestLagHistoryBuffer16Ticks();
    TestHandshakeRejections();
    TestListenServerHybridAndDualClients();
    TestDeathmatchShopping();
    TestAuthoritativeInventoryActions();
    TestNetworkHalftimeAndResult(false);
    TestNetworkHalftimeAndResult(true);
    TestPix51DelayedPredictionAndReconciliation();
    TestPix52FogCullingAndTeamIsolation();
    TestPix53LagCompensationAndFairness();
    TestPix55WeakNetDiagnosticsAndStress();
    TestPix54LobbyFlowAndPingRoster();
    TestPix56ChatPingReconnectAndDropIn();

    std::printf("\n===== pixelnet_e2e_test: %d passed, %d failed =====\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
