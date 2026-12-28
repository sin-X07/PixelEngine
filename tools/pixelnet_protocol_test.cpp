// 纯无头单元测试：验证 PIX-46 核心网络协议全消息 Round-Trip 与 10 人快照 ≤ 900B 红线
// 零 SDL2 / OpenGL 依赖

#include "Net/Protocol.hpp"
#include "Net/SkinSync.hpp"
#include "Core/PathUtils.hpp"

#include <cmath>
#include <cstdio>
#include <string>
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

void TestSkinExtension(){
    using namespace PixelNet;
    Skin::Design design;
    design.marks.assign(112,{Skin::Brush,1,1,2,3,4,17,0,128,200});
    auto art=Skin::decode(design.encode());
    Protocol::WorldSnapshot world;
    world.actors.resize(1);
    auto& actor=world.actors[0];
    actor.id=0;actor.active=true;actor.skins[2]=art;
    auto bytes=Protocol::EncodeWorldSnapshot(world);
    Looks::Sender sender;
    Looks::Receiver receiver;
    int sent=0;
    auto deliver=[&](const Skin::Bytes& def){
        ++sent;receiver.receive(def);return def.size()<=Protocol::kMaxPacketBytes;
    };
    Check(sender.wrap(world,bytes,deliver)==bytes && !sent,"Legacy peer retains the original snapshot");
    sender.enabled=true;actor.visible=false;
    Check(sender.wrap(world,bytes,deliver)==bytes && !sent,"Hidden actor cannot cause appearance traffic");
    actor.visible=true;
    auto wire=sender.wrap(world,bytes,deliver);
    Protocol::WorldSnapshot out;
    Check(wire.size()<=Protocol::kMaxPacketBytes && sent==1 && receiver.read(wire,out) &&
          out.actors[0].skins[2] && out.actors[0].skins[2]->version==art->version,
          "Legacy skin round-trips in one definition");
    Check(sender.wrap(world,bytes,deliver)==wire && sent==1,"Repeated frames reuse one definition");
    Looks::Receiver pending;
    Check(pending.read(wire,out) && !out.actors[0].skins[2],"Missing definition uses default art");
    wire.pop_back();
    Check(!receiver.read(wire,out),"Truncated appearance table rejected");
    actor.uniform=202;
    auto legacy=sender.wrap(world,bytes,deliver);
    Check(receiver.read(legacy,out) && !out.actors[0].uniform,
          "Unnegotiated peers keep the skin-only format");
    Check(!sender.setUniforms({Looks::Definition,3,7,60}) &&
          sender.setUniforms({Looks::Definition,3,202,60}) &&
          !sender.setUniforms({Looks::Definition,3,0,0}),"Uniform negotiation is bounded and single-use");
    wire=sender.wrap(world,bytes,deliver);
    Check(receiver.read(wire,out) && out.actors[0].uniform==202 && out.actors[0].skins[2],
          "Visible actor carries both equipment and uniform");
    Check(receiver.read(legacy,out) && !out.actors[0].uniform,"Reused snapshot clears absent uniforms");
    wire.pop_back();
    Check(!receiver.read(wire,out),"Truncated uniform suffix rejected");
    actor.visible=false;
    Check(sender.wrap(world,bytes,deliver)==bytes,"No hidden uniform metadata");
    actor.visible=true;
    actor.uniform=0;
    design.marks.resize(Skin::MaxMarks,design.marks.back());
    design.marks[0]={Skin::Region,0,62,100,1,50,25,30,45,90};
    design.marks[1].tool=Skin::Crescent;
    actor.skins[2]=Skin::decode(design.encode());
    std::vector<Skin::Bytes> parts;
    auto collect=[&](const Skin::Bytes& def){
        parts.push_back(def);
        return def.size()<=Protocol::kMaxPacketBytes;
    };
    wire=sender.wrap(world,bytes,collect);
    Check(parts.size()>1 && wire.size()<=Protocol::kMaxPacketBytes && wire!=bytes,
          "Large designs use multiple bounded packets");
    if(parts.size()<2)return;
    Looks::Receiver assembling;
    assembling.receive(parts.back());
    auto bad=parts.front();bad[4]=255;
    assembling.receive(bad);
    Check(assembling.incoming.buffer.empty(),"Reject excessive and out-of-order skin fragments");
    for(auto& part:parts)assembling.receive(part);
    Check(assembling.read(wire,out) && out.actors[0].skins[2] &&
          out.actors[0].skins[2]->encode()==design.encode(),"Maximum design survives reliable reassembly");
    const auto count=parts.size();
    Check(sender.wrap(world,bytes,collect)==wire && parts.size()==count,"Large definition sent only once");
    design.marks[0].endY=128;
    Check(!Skin::decode(design.encode()),"Reject invalid flood coordinates");
    design.marks[0].endY=0;
    design.marks.push_back(design.marks.back());
    Check(!Skin::decode(design.encode()),"Reject design larger than the decoding budget");
}

void TestHandshakeAndCrc() {
    std::printf("\n===== Protocol 握手 & .tmj CRC32 =====\n");

    const std::string dustPath = PathUtils::ResolveAppPath("assets/cs2d/maps/dust_2.tmj");
    std::uint32_t crc1 = 0, crc2 = 0;
    Check(PixelNet::Protocol::ComputeFileCrc32(dustPath, crc1) && crc1 != 0,
          "ComputeFileCrc32 reads dust_2.tmj and returns non-zero CRC32");
    Check(PixelNet::Protocol::ComputeFileCrc32(dustPath, crc2) && crc1 == crc2,
          "ComputeFileCrc32 is deterministic across calls");

    std::uint32_t missingCrc = 123;
    Check(!PixelNet::Protocol::ComputeFileCrc32("assets/cs2d/maps/not_exist_12345.tmj", missingCrc) &&
              missingCrc == 0,
          "ComputeFileCrc32 rejects nonexistent file cleanly");

    PixelNet::Protocol::ClientHello hello;
    hello.protocolVersion = PixelNet::Protocol::kProtocolVersion;
    hello.mapId = "dust_2";
    hello.mapCrc32 = crc1;
    hello.playerName = "房主测试";
    hello.preferredTeam = Team::CT;
    hello.reconnectTicket.assign(32, 'a');
    const auto helloBytes = PixelNet::Protocol::EncodeClientHello(hello);
    PixelNet::Protocol::MsgType mt{};
    Check(PixelNet::Protocol::PeekMsgType(helloBytes, mt) && mt == PixelNet::Protocol::MsgType::ClientHello,
          "PeekMsgType identifies ClientHello");
    PixelNet::Protocol::ClientHello helloOut;
    Check(PixelNet::Protocol::DecodeClientHello(helloBytes, helloOut) &&
              helloOut.protocolVersion == hello.protocolVersion &&
              helloOut.mapCrc32 == hello.mapCrc32 &&
              helloOut.mapId == "dust_2" &&
              helloOut.playerName == "房主测试" &&
              helloOut.reconnectTicket == hello.reconnectTicket && helloOut.preferredTeam == Team::CT,
          "ClientHello round-trip preserves all fields");

    PixelNet::Protocol::ServerWelcome welcome;
    auto malformed = hello;
    malformed.reconnectTicket.pop_back();
    Check(!PixelNet::Protocol::DecodeClientHello(PixelNet::Protocol::EncodeClientHello(malformed), helloOut),
          "Reject a truncated reconnect ticket");
    welcome.reconnectTicket.assign(32, 'b');
    welcome.assignedActorId = 4;
    welcome.matchMode = 2;
    welcome.tickRate = 60;
    welcome.snapshotRate = 30;
    welcome.scoreToWin = 8;
    welcome.serverTick = 1234;
    welcome.mapCrc32 = crc1;
    welcome.mapId = "dust_2";
    const auto welcomeBytes = PixelNet::Protocol::EncodeServerWelcome(welcome);
    PixelNet::Protocol::ServerWelcome welcomeOut;
    Check(PixelNet::Protocol::DecodeServerWelcome(welcomeBytes, welcomeOut) &&
              welcomeOut.reconnectTicket == welcome.reconnectTicket && welcomeOut.assignedActorId == 4 &&
              welcomeOut.serverTick == 1234 &&
              welcomeOut.mapCrc32 == crc1 &&
              welcomeOut.mapId == "dust_2",
          "ServerWelcome round-trip preserves assignment and map checksum");

    PixelNet::Protocol::ServerReject reject;
    reject.reason = PixelNet::Protocol::RejectReason::MapCrcMismatch;
    reject.serverProtocolVersion = 1;
    reject.expectedMapCrc32 = crc1;
    reject.message = "地图文件不一致，请同步最新版 dust_2.tmj";
    const auto rejectBytes = PixelNet::Protocol::EncodeServerReject(reject);
    PixelNet::Protocol::ServerReject rejectOut;
    Check(PixelNet::Protocol::DecodeServerReject(rejectBytes, rejectOut) &&
              rejectOut.reason == PixelNet::Protocol::RejectReason::MapCrcMismatch &&
              rejectOut.expectedMapCrc32 == crc1 &&
              rejectOut.message == reject.message,
          "ServerReject round-trip preserves Chinese rejection reason");
}

void TestInputBundleAndActions() {
    std::printf("\n===== Protocol 60Hz 输入冗余 & 可靠指令 =====\n");

    PixelNet::Protocol::InputBundle bundle;
    for (std::uint32_t i = 0; i < 3; ++i) {
        InputCmd cmd;
        cmd.actorId = 2;
        cmd.seq = 100 + i;
        cmd.tick = 500 + i;
        cmd.Set(InputButton::MoveRight, true);
        cmd.Set(InputButton::Fire, i == 2);
        cmd.hasAimWorld = true;
        cmd.aimX = 420.0f + static_cast<float>(i) * 10.0f;
        cmd.aimY = 360.0f;
        bundle.samples.push_back(PixelNet::Protocol::PackInputSample(cmd, 300.0f, 300.0f));
    }

    const auto bytes = PixelNet::Protocol::EncodeInputBundle(bundle);
    PixelNet::Protocol::InputBundle out;
    Check(PixelNet::Protocol::DecodeInputBundle(bytes, out) && out.samples.size() == 3,
          "InputBundle round-trip preserves 3 redundant frames");
    const InputCmd unpacked = PixelNet::Protocol::UnpackInputSample(out.samples[2], 2, 300.0f, 300.0f);
    Check(unpacked.seq == 102 && unpacked.tick == 502 &&
              unpacked.Has(InputButton::MoveRight) && unpacked.Has(InputButton::Fire) &&
              std::abs(unpacked.aimX - 440.0f) < 0.2f &&
              std::abs(unpacked.aimY - 360.0f) < 0.2f,
          "UnpackInputSample restores quantized aim coordinates within <0.2px");

    PixelNet::Protocol::ReliableAction act;
    act.kind = PixelNet::Protocol::ActionKind::Buy;
    act.buyRequest.kind = Presentation::BuyKind::Weapon;
    act.buyRequest.weapon = WeaponId::AK47;
    act.team = Team::T;
    act.text = "A_Site";
    const auto actBytes = PixelNet::Protocol::EncodeReliableAction(act);
    PixelNet::Protocol::ReliableAction actOut;
    Check(PixelNet::Protocol::DecodeReliableAction(actBytes, actOut) &&
              actOut.kind == PixelNet::Protocol::ActionKind::Buy &&
              actOut.buyRequest.weapon == WeaponId::AK47 &&
              actOut.team == Team::T && actOut.text == "A_Site",
          "ReliableAction round-trip preserves BuyRequest and metadata");

    PixelNet::Protocol::ReliableAction scopeAct;
    scopeAct.kind = PixelNet::Protocol::ActionKind::SetScopeLevel;
    scopeAct.switchSlot = 2;
    PixelNet::Protocol::ReliableAction scopeActOut;
    Check(PixelNet::Protocol::DecodeReliableAction(
              PixelNet::Protocol::EncodeReliableAction(scopeAct), scopeActOut) &&
              scopeActOut.kind == PixelNet::Protocol::ActionKind::SetScopeLevel &&
              scopeActOut.switchSlot == 2,
          "ReliableAction round-trip preserves SetScopeLevel");

    PixelNet::Protocol::ReliableAction wheel{};
    wheel.kind = PixelNet::Protocol::ActionKind::CycleWeapon;
    wheel.switchSlot = -3;
    Check(PixelNet::Protocol::DecodeReliableAction(
              PixelNet::Protocol::EncodeReliableAction(wheel), actOut) &&
              actOut.kind == wheel.kind && actOut.switchSlot == -3,
          "ReliableAction preserves signed multi-step weapon cycling");
    wheel.kind = PixelNet::Protocol::ActionKind::SelectGrenade;
    wheel.buyRequest.weapon = WeaponId::GrenadeFlash;
    Check(PixelNet::Protocol::DecodeReliableAction(
              PixelNet::Protocol::EncodeReliableAction(wheel), actOut) &&
              actOut.kind == wheel.kind && actOut.buyRequest.weapon == WeaponId::GrenadeFlash,
          "ReliableAction preserves the requested grenade type");
    wheel.kind = PixelNet::Protocol::ActionKind::BuyAndDrop;
    wheel.buyRequest.weapon = WeaponId::AK47;
    Check(PixelNet::Protocol::DecodeReliableAction(
              PixelNet::Protocol::EncodeReliableAction(wheel), actOut) &&
              actOut.kind == wheel.kind && actOut.buyRequest.weapon == WeaponId::AK47,
          "ReliableAction distinguishes buying for a teammate");

    PixelNet::Protocol::PingPong ping;
    ping.isPong = true;
    ping.seq = 77;
    ping.clientTimestamp = 123456;
    ping.serverTick = 999;
    const auto pingBytes = PixelNet::Protocol::EncodePingPong(ping);
    PixelNet::Protocol::PingPong pingOut;
    Check(PixelNet::Protocol::DecodePingPong(pingBytes, pingOut) &&
              pingOut.isPong && pingOut.seq == 77 && pingOut.serverTick == 999,
          "PingPong round-trip preserves timing counters");
}

void TestWorldSnapshot10PlayersBudget() {
    std::printf("\n===== Protocol 10人满局 WorldSnapshot 体积红线 <= 900B =====\n");

    PixelNet::Protocol::WorldSnapshot snap;
    snap.serverTick = 4321;
    snap.lastAckInputSeq = 889;
    snap.roundPhase = static_cast<std::uint8_t>(RoundPhase::Live);
    snap.roundNumber = 7;
    snap.scoreT = 5;
    snap.scoreCT = 4;
    snap.lastRoundWinner = Team::T;
    snap.roundRemaining = 64.25f;
    snap.roundElapsed = 25.75f;
    snap.matchOver = true;
    snap.coachOrder = "A 区发现 3 人 · 1 人补防";
    snap.bombPlanted = true;
    snap.bombCarrierId = kInvalidActorId;
    snap.activeDefuserId = 3;
    snap.bombTimer = 31.4f;
    snap.bombX = 912.5f;
    snap.bombY = 448.25f;
    snap.defuseProgress = 0.65f;
    snap.defuseRemaining = 2.75f;
    snap.plantProgress = 0.0f;

    for (ActorId id = 0; id < 10; ++id) {
        PixelNet::Protocol::ActorNetState a;
        a.id = id;
        a.active = true;
        a.alive = (id != 7);
        a.isHuman = (id < 2);
        a.helmet = true;
        a.hasDefuseKit = (id < 5);
        a.reloading = (id == 3);
        a.scoped = (id == 1 || id == 2);
        a.team = (id < 5) ? Team::CT : Team::T;
        a.animState = 1;
        a.weaponSlot = (id == 5) ? 4 : 0;
        a.scopeLevel = (id == 1) ? 1 : ((id == 2) ? 2 : 0);
        a.x = 300.0f + static_cast<float>(id) * 95.25f;
        a.y = 250.0f + static_cast<float>(id) * 42.5f;
        a.vx = (id % 2 == 0) ? 110.5f : -95.0f;
        a.vy = 24.0f;
        a.aimAngle = -1.75f + static_cast<float>(id) * 0.35f;
        a.health = (id == 7) ? 0 : 88;
        a.armor = 95;
        a.weapons = {WeaponId::AK47, WeaponId::Deagle, WeaponId::Knife};
        a.grenades = {WeaponId::GrenadeSmoke, WeaponId::GrenadeFlash, WeaponId::None, WeaponId::None};
        a.grenadeSlot = 1;
        a.activeGrenade = WeaponId::GrenadeFlash;
        a.grenadeCount = 2;
        a.ammo = 26;
        a.reserve = 90;
        a.money = 4750;
        a.kills = static_cast<std::uint8_t>(id);
        a.deaths = 2;
        a.flashU8 = (id == 6) ? 180 : 0;
        a.reloadProgressU8 = (id == 3) ? 128 : 0;
        snap.actors.push_back(a);
    }

    for (int i = 0; i < 6; ++i) {
        snap.grenades.push_back({WeaponId::GrenadeHE, 500.0f + i * 30.0f, 400.0f, 180.0f, -60.0f, 45.0f * i});
    }
    for (int i = 0; i < 4; ++i) {
        snap.smokes.push_back({620.0f + i * 40.0f, 510.0f, 120.0f, 2.1f, 9.9f});
    }
    for (int i = 0; i < 3; ++i) {
        snap.fires.push_back({740.0f + i * 25.0f, 380.0f, 72.0f, 1.4f, 5.6f});
    }
    for (int i = 0; i < 8; ++i) {
        snap.drops.push_back({i == 0, false, WeaponId::M4A4, 410.0f + i * 18.0f, 600.0f, 90.0f});
    }
    snap.decoys.push_back({820.0f, 460.0f});
    snap.report.damage=423;
    snap.report.last.kills=275;
    snap.report.last.reset=Earnings::Half;
    for(int i=1;i<=25;++i) snap.report.timeline.push_back({i,Verdict::Defused,true,true});

    const auto bytes = PixelNet::Protocol::EncodeWorldSnapshot(snap);
    std::printf("  10人满局+6雷+4烟+3火+8掉落 WorldSnapshot 编码体积 = %zu 字节\n", bytes.size());
    Check(!bytes.empty() && bytes.size() <= PixelNet::Protocol::kMaxWorldSnapshotBytes,
          "10-player heavy WorldSnapshot fits under 900 bytes budget");

    PixelNet::Protocol::WorldSnapshot decoded;
    Check(PixelNet::Protocol::DecodeWorldSnapshot(bytes, decoded),
          "WorldSnapshot decodes cleanly");
    Check(decoded.report.damage==423 && decoded.report.last.kills==275 && decoded.report.last.reset==Earnings::Half &&
          decoded.report.timeline.size()==25 && decoded.report.timeline.back().reason==Verdict::Defused &&
          decoded.report.timeline.back().won, "Private round reports survive the snapshot codec");
    Check(decoded.serverTick == snap.serverTick &&
              decoded.lastAckInputSeq == snap.lastAckInputSeq &&
              decoded.scoreT == 5 && decoded.scoreCT == 4 && decoded.matchOver &&
              decoded.coachOrder == snap.coachOrder &&
              decoded.bombPlanted && decoded.activeDefuserId == 3 &&
              std::abs(decoded.defuseRemaining - 2.75f) < 0.02f &&
              std::abs(decoded.bombX - snap.bombX) <= 0.25f &&
              decoded.actors.size() == 10 &&
              decoded.grenades.size() == 6 &&
              decoded.smokes.size() == 4 &&
              decoded.fires.size() == 3 &&
              decoded.drops.size() == 8 &&
              decoded.decoys.size() == 1,
          "WorldSnapshot round-trip preserves header, 10 actors and all dynamic objects");
    Check(decoded.actors[1].scoped && decoded.actors[1].scopeLevel == 1 &&
              decoded.actors[1].weaponSlot == 0 &&
              decoded.actors[2].scoped && decoded.actors[2].scopeLevel == 2 &&
              decoded.actors[2].weaponSlot == 0 &&
              !decoded.actors[5].scoped && decoded.actors[5].scopeLevel == 0 &&
              decoded.actors[5].weaponSlot == 4 &&
              decoded.actors[1].weapons[0] == WeaponId::AK47 &&
              decoded.actors[1].grenadeSlot == 1 &&
              decoded.actors[1].grenades[1] == WeaponId::GrenadeFlash &&
              decoded.actors[3].reloadProgressU8 == 128 &&
              decoded.actors[6].flashU8 == 180 &&
              std::abs(decoded.actors[3].x - snap.actors[3].x) <= 0.25f,
          "WorldSnapshot preserves actor equipment, scope, flash and quantized positions without bitfield collision");

    // 验证不可见敌方的编码器零化保护与 visibleActorMask 正确往返
    snap.actors[7].visible = false;
    snap.actors[7].x = 999.0f;
    snap.actors[7].y = 888.0f;
    snap.actors[7].weapons[0] = WeaponId::AWP;
    snap.actors[7].health = 100;
    snap.actors[7].holdingC4 = true;
    const auto culledBytes = PixelNet::Protocol::EncodeWorldSnapshot(snap);
    PixelNet::Protocol::WorldSnapshot culledDecoded;
    Check(PixelNet::Protocol::DecodeWorldSnapshot(culledBytes, culledDecoded) &&
              culledDecoded.actors.size() == 10 &&
              !culledDecoded.actors[7].visible &&
              culledDecoded.actors[7].x == 0.0f &&
              culledDecoded.actors[7].y == 0.0f &&
              culledDecoded.actors[7].health == 0 &&
              !culledDecoded.actors[7].holdingC4 &&
              culledDecoded.actors[7].weapons[0] == WeaponId::None &&
              culledDecoded.actors[1].visible,
          "WorldSnapshot enforces zeroing of hidden enemy state and preserves visibleActorMask");
}

void TestRosterAndSimEventBatch() {
    std::printf("\n===== Protocol 名单与 SimEventBatch / 子弹命中事件 =====\n");

    PixelNet::Protocol::RosterUpdate roster;
    roster.entries.push_back({0, ControllerKind::Human, Team::CT, "房主"});
    roster.entries.push_back({1, ControllerKind::Bot, Team::T, "冷面"});
    const auto rBytes = PixelNet::Protocol::EncodeRosterUpdate(roster);
    PixelNet::Protocol::RosterUpdate rOut;
    Check(PixelNet::Protocol::DecodeRosterUpdate(rBytes, rOut) &&
              rOut.entries.size() == 2 && rOut.entries[0].name == "房主" &&
              rOut.entries[1].controller == ControllerKind::Bot,
          "RosterUpdate round-trip preserves names and controller kinds");

    PixelNet::Protocol::NetSimEventBatch batch;
    batch.serverTick = 900;

    SimEvent shot;
    shot.type = SimEventType::ShotFired;
    shot.actorId = 0;
    shot.weapon = WeaponId::AK47;
    shot.x = 310.0f; shot.y = 420.0f;
    shot.dirX = 0.8f; shot.dirY = -0.6f;

    SimEvent kf;
    kf.type = SimEventType::KillFeed;
    kf.actorId = 0;
    kf.targetId = 5;
    kf.weapon = WeaponId::AK47;
    kf.team = Team::CT;
    kf.victimTeam = Team::T;
    kf.killEventId = 17;
    kf.killerName = "你";
    kf.victimName = "风火";
    kf.text = "你 击杀 风火";

    batch.events.push_back(shot);
    batch.events.push_back(kf);
    batch.bulletImpacts.push_back({42ull, WeaponId::AK47, 310.0f, 420.0f, 490.0f, 285.0f, 5, true, 18});

    const auto bBytes = PixelNet::Protocol::EncodeNetSimEventBatch(batch);
    PixelNet::Protocol::NetSimEventBatch bOut;
    Check(PixelNet::Protocol::DecodeNetSimEventBatch(bBytes, bOut) &&
              bOut.serverTick == 900 &&
              bOut.events.size() == 2 &&
              bOut.bulletImpacts.size() == 1 &&
              bOut.events[0].type == SimEventType::ShotFired &&
              std::abs(bOut.events[0].dirX - 0.8f) < 1e-4f &&
              bOut.events[1].killerName == "你" &&
              bOut.events[1].killEventId == 17 &&
              bOut.bulletImpacts[0].smokeTravel == 18 && bOut.bulletImpacts[0].impact && bOut.bulletImpacts[0].hitActor == 5,
          "NetSimEventBatch preserves SimEvents and authoritative BulletImpactEvent");

    // PingPong 含 serverTickUs 编解码校验
    PixelNet::Protocol::PingPong ppIn;
    ppIn.isPong = true;
    ppIn.seq = 42;
    ppIn.clientTimestamp = 123456;
    ppIn.serverTick = 980;
    ppIn.serverTickUs = 1425;
    const auto ppBytes = PixelNet::Protocol::EncodePingPong(ppIn);
    PixelNet::Protocol::PingPong ppOut;
    Check(PixelNet::Protocol::DecodePingPong(ppBytes, ppOut) &&
              ppOut.isPong && ppOut.seq == 42 && ppOut.clientTimestamp == 123456 &&
              ppOut.serverTick == 980 && ppOut.serverTickUs == 1425,
          "PingPong round-trip preserves serverTickUs diagnostic field");

    // PIX-54 / PIX-56: RosterUpdate 大厅元数据、LobbyConfig、ChatBroadcast 与 TacticalPingBroadcast
    PixelNet::Protocol::RosterUpdate lobRoster;
    lobRoster.inLobby = true;
    lobRoster.scoreToWin = 5;
    lobRoster.matchStartTick = 42300;
    lobRoster.hostActorId = 0;
    lobRoster.roomName = "竞技5v5";
    lobRoster.mapId = "dust_2";
    lobRoster.botFill = true;
    lobRoster.botCount = 6;
    lobRoster.botDifficulty = 2;
    lobRoster.useLlmCoach = true;
    lobRoster.entries.push_back({0, ControllerKind::Human, Team::CT, "房主", true, true, 12});
    const auto lobBytes = PixelNet::Protocol::EncodeRosterUpdate(lobRoster);
    PixelNet::Protocol::RosterUpdate lobOut;
    Check(PixelNet::Protocol::DecodeRosterUpdate(lobBytes, lobOut) &&
              lobOut.scoreToWin == 5 && lobOut.matchStartTick == 42300 && lobOut.inLobby && lobOut.hostActorId == 0 && lobOut.roomName == "竞技5v5" &&
              lobOut.botCount == 6 && lobOut.botDifficulty == 2 && lobOut.useLlmCoach &&
              lobOut.entries.size() == 1 && lobOut.entries[0].ready &&
              lobOut.entries[0].isHost && lobOut.entries[0].pingMs == 12,
          "PIX-54 RosterUpdate preserves lobby config, ready/host flags and player pingMs");

    PixelNet::Protocol::ChatBroadcast chatIn{1, Team::CT, true, "队友A", "A大发现两名敌人"};
    PixelNet::Protocol::ChatBroadcast chatOut;
    Check(PixelNet::Protocol::DecodeChatBroadcast(PixelNet::Protocol::EncodeChatBroadcast(chatIn), chatOut) &&
              chatOut.senderId == 1 && chatOut.senderTeam == Team::CT && chatOut.teamOnly &&
              chatOut.senderName == "队友A" && chatOut.text == "A大发现两名敌人",
          "PIX-56 ChatBroadcast round-trip preserves teamOnly and UTF-8 text");

    PixelNet::Protocol::TacticalPingBroadcast pingIn{
        2, Team::T, PixelNet::Protocol::TacticalPingKind::AttackPlant, 512.0f, 640.0f, "突破手"};
    PixelNet::Protocol::TacticalPingBroadcast pingOut;
    Check(PixelNet::Protocol::DecodeTacticalPingBroadcast(
              PixelNet::Protocol::EncodeTacticalPingBroadcast(pingIn), pingOut) &&
              pingOut.senderId == 2 && pingOut.senderTeam == Team::T &&
              pingOut.kind == PixelNet::Protocol::TacticalPingKind::AttackPlant &&
              std::abs(pingOut.x - 512.0f) < 1.0f && std::abs(pingOut.y - 640.0f) < 1.0f &&
              pingOut.senderName == "突破手",
          "PIX-56 TacticalPingBroadcast round-trip preserves kind, coords and sender");

    PixelNet::Protocol::CoachBroadcast coachIn{Team::T, true, "诡诈", "假打A骗回防，主力转B"};
    PixelNet::Protocol::CoachBroadcast coachOut;
    Check(PixelNet::Protocol::DecodeCoachBroadcast(
              PixelNet::Protocol::EncodeCoachBroadcast(coachIn), coachOut) &&
              coachOut.team == Team::T && coachOut.isLlm &&
              coachOut.style == "诡诈" && coachOut.text == "假打A骗回防，主力转B",
          "PIX-49 CoachBroadcast round-trip preserves team, isLlm, style and UTF-8 text");

    // 错误包拒绝校验
    PixelNet::Protocol::WorldSnapshot badSnap;
    Check(!PixelNet::Protocol::DecodeWorldSnapshot({0x01, 0x02}, badSnap),
          "DecodeWorldSnapshot rejects malformed header/truncated packet");
}

} // namespace

int main() {
    TestSkinExtension();
    TestHandshakeAndCrc();
    TestInputBundleAndActions();
    TestWorldSnapshot10PlayersBudget();
    TestRosterAndSimEventBatch();

    std::printf("\n===== pixelnet_protocol_test: %d passed, %d failed =====\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
