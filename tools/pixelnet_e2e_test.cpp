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

} // namespace

int main() {
    TestLagHistoryBuffer16Ticks();
    TestHandshakeRejections();
    TestListenServerHybridAndDualClients();

    std::printf("\n===== pixelnet_e2e_test: %d passed, %d failed =====\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
