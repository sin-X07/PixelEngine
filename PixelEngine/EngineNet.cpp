#include "Engine.hpp"
#include "CS2D/MapCatalog.hpp"
#include "Core/PathUtils.hpp"

#include <SDL2/SDL.h>
#include <algorithm>
#include <iostream>

namespace {

const MapEntry* FindMapEntryById(const std::string& id) {
    for (int i = 0; i < kMapCatalogCount; ++i) {
        if (id == kMapCatalog[i].id) return &kMapCatalog[i];
    }
    return nullptr;
}

std::string ResolveMapRelPath(const std::string& mapId) {
    if (const MapEntry* e = FindMapEntryById(mapId)) {
        return e->tmj;
    }
    return "assets/cs2d/maps/dust_2.tmj";
}

} // namespace

void Engine::StopMultiplayerSession() {
    netActive_ = false;
    netIsHost_ = false;
    netPendingJoin_ = false;
    netDiagVisible_ = false;
    buyMenuOpen_ = false;
    sidePopupOpen_ = false;
    sidePopupClosing_ = false;
    sideChoicePending_ = false;
    showScoreboard_ = false;
    if (cs2dGame) {
        cs2dGame->SetObjectiveAudioPaused(true, audioManager.get());
        cs2dGame->ClearNetworkRoundFx();
    }
    if (netClient_) {
        netClient_->Disconnect();
        netClient_.reset();
    }
    if (netClientEnet_) {
        netClientEnet_->Shutdown();
        netClientEnet_.reset();
    }
    if (netServer_) {
        netServer_->Shutdown();
        netServer_.reset();
    }
    if (netServerEnet_) {
        netServerEnet_->Shutdown();
        netServerEnet_.reset();
    }
    if (netHostClientLoopback_) {
        netHostClientLoopback_->Shutdown();
        netHostClientLoopback_.reset();
    }
    if (netHostServerLoopback_) {
        netHostServerLoopback_->Shutdown();
        netHostServerLoopback_.reset();
    }
}

void Engine::EnterMultiplayerMatch(const std::string& mapId) {
    cs2dGame->SetCoachLlmEnabled(false);
    audioManager->StopMusic();

    const std::string mapRel = ResolveMapRelPath(mapId);
    const std::string mapPath = PathUtils::ResolveAppPath(mapRel);
    const MatchMode mode = netClient_
        ? static_cast<MatchMode>(std::clamp<int>(netClient_->MatchModeRaw(), 0, 2))
        : MatchMode::BombDefusal;

    currentMatchMode_ = mode;
    currentMapRel_ = mapRel;
    currentMapId_ = mapId.empty() ? "dust_2" : mapId;
    sideChoicePending_ = sidePopupOpen_ = sidePopupClosing_ = false;

    cs2dGame->SetMatchMode(mode);
    cs2dGame->SetAudioSink(audioManager.get());
    if (saveManager) {
        cs2dGame->SetMatchLoadouts(saveManager->GetSettings().loadouts);
    }
    if (!cs2dGame->LoadMap(mapPath, cs2dRenderer.get(), true)) {
        netStatusText_ = "客户端加载联机地图失败: " + mapPath;
        netStatusError_ = true;
        StopMultiplayerSession();
        return;
    }
    if (netClient_ && netClient_->AssignedActorId() != kInvalidActorId) {
        cs2dGame->SetLocalActorId(netClient_->AssignedActorId());
    }

    if (weaponIconCache_) {
        for (int id = 1; id < WeaponDB::kWeaponCount; ++id) {
            const auto& weapon = WeaponDB::Get(static_cast<WeaponId>(id));
            weaponIconCache_->GetHud(weapon.iconPath);
            weaponIconCache_->GetBuy(weapon.iconPath);
        }
    }

    matchStartMs_ = static_cast<long long>(SDL_GetTicks64());
    currentState = PLAYING;
    SDL_SetRelativeMouseMode(SDL_TRUE);
    SDL_ShowCursor(SDL_DISABLE);
    cs2dOverlay.InitializeCursor(cs2dGame->GetPlayer().aimAngle);
    cursorCaptured_ = false;
    cs2dOverlay.UpdateCursor(0, 0, 0.0f, cs2dRenderer->GetZoom(),
        cs2dRenderer->GetCameraX(), cs2dRenderer->GetCameraY(), logicalW_, logicalH_,
        cs2dGame->GetPlayer().x, cs2dGame->GetPlayer().y, cs2dWorldMouseX, cs2dWorldMouseY);
    cs2dOverlay.virtCursorX = logicalW_ * 0.5f;
    cs2dOverlay.virtCursorY = logicalH_ * 0.5f;

    netActive_ = true;
    netPendingJoin_ = false;
    netStatusText_.clear();
    netStatusError_ = false;
}

bool Engine::StartListenServer(int mapCatalogIdx, std::uint16_t port, Team team,
                               const std::string& playerName) {
    const int idx = (mapCatalogIdx >= 0 && mapCatalogIdx < kMapCatalogCount) ? mapCatalogIdx : 1;
    return StartListenServerByMapId(kMapCatalog[idx].id, port, team, playerName);
}

bool Engine::StartListenServerByMapId(const std::string& mapId, std::uint16_t port, Team team,
                                      const std::string& playerName) {
    StopMultiplayerSession();
    netStatusError_ = false;
    netStatusText_ = "正在创建 Listen Server 房间...";

    ServerConfig cfg;
    cfg.mapArg = mapId.empty() ? "dust_2" : mapId;
    cfg.mode = MatchMode::BombDefusal;
    cfg.maxPlayers = 10;
    cfg.botFill = true;
    cfg.useLlmCoach = false;

    netServer_ = std::make_unique<ServerSession>();
    if (!netServer_->Init(cfg)) {
        netStatusText_ = "创建房间失败：无法初始化地图 " + cfg.mapArg;
        netStatusError_ = true;
        StopMultiplayerSession();
        return false;
    }

    PixelNet::LoopbackTransport::CreatePair(netHostServerLoopback_, netHostClientLoopback_, 100);
    if (!netHostServerLoopback_->StartServer(0, 1)) {
        netStatusText_ = "创建本地回环传输失败";
        netStatusError_ = true;
        StopMultiplayerSession();
        return false;
    }
    netServer_->AttachTransport(netHostServerLoopback_.get());

    netServerEnet_ = std::make_unique<PixelNet::EnetTransport>();
    if (!netServerEnet_->StartServer(port, cfg.maxPlayers, PixelNet::kChannelCount)) {
        netStatusText_ = "创建房间失败：UDP 端口 " + std::to_string(port) + " 不可用";
        netStatusError_ = true;
        StopMultiplayerSession();
        return false;
    }
    netServer_->AttachTransport(netServerEnet_.get());

    netClient_ = std::make_unique<PixelNet::ClientSession>();
    const Team assignTeam = (team == Team::T || team == Team::CT) ? team : Team::CT;
    if (!netClient_->Connect(netHostClientLoopback_.get(), "127.0.0.1", 0,
                             netServer_->MapId(), netServer_->ResolvedMapPath(),
                             playerName.empty() ? "Host" : playerName, assignTeam, true)) {
        netStatusText_ = netClient_->ErrorMessage();
        netStatusError_ = true;
        StopMultiplayerSession();
        return false;
    }

    const double nowSec = static_cast<double>(SDL_GetTicks64()) * 0.001;
    for (int i = 0; i < 8 && !netClient_->IsConnected(); ++i) {
        netServer_->Tick(0.0f);
        netClient_->Poll(nowSec);
    }
    if (!netClient_->IsConnected()) {
        netStatusText_ = netClient_->ErrorMessage().empty()
            ? "房主本地握手超时"
            : netClient_->ErrorMessage();
        netStatusError_ = true;
        StopMultiplayerSession();
        return false;
    }

    netIsHost_ = true;
    (void)netClient_->ConsumePendingMapLoad();
    EnterMultiplayerMatch(netServer_->MapId());
    netClient_->ApplyToGame(*cs2dGame, audioManager.get(), nowSec, 0.0f);
    std::cout << "[ListenServer] 房间已启动: map=" << netServer_->MapId()
              << " udp_port=" << netServerEnet_->BoundPort()
              << " host_actor=" << netClient_->AssignedActorId() << std::endl;
    return true;
}

bool Engine::JoinRemoteServer(const std::string& host, std::uint16_t port,
                              const std::string& mapId, Team team,
                              const std::string& playerName) {
    StopMultiplayerSession();
    netStatusError_ = false;
    netPendingMapId_ = mapId.empty() ? "dust_2" : mapId;
    netPendingTeam_ = (team == Team::T || team == Team::CT) ? team : Team::CT;

    const std::string mapRel = ResolveMapRelPath(netPendingMapId_);
    const std::string mapPath = PathUtils::ResolveAppPath(mapRel);

    netClientEnet_ = std::make_unique<PixelNet::EnetTransport>();
    netClient_ = std::make_unique<PixelNet::ClientSession>();
    if (!netClient_->Connect(netClientEnet_.get(), host, port, netPendingMapId_, mapPath,
                             playerName.empty() ? "Client" : playerName, netPendingTeam_, true)) {
        netStatusText_ = netClient_->ErrorMessage();
        netStatusError_ = true;
        StopMultiplayerSession();
        return false;
    }

    netIsHost_ = false;
    netPendingJoin_ = true;
    netStatusText_ = "正在连接 " + host + ":" + std::to_string(port) + " ...";
    return true;
}

void Engine::PollMultiplayerPending(double nowSec) {
    if (!netPendingJoin_ || !netClient_) return;
    netClient_->Poll(nowSec);

    if (netClient_->IsConnected()) {
        (void)netClient_->ConsumePendingMapLoad();
        const std::string mapId = netClient_->MapId().empty() ? netPendingMapId_ : netClient_->MapId();
        EnterMultiplayerMatch(mapId);
        netClient_->ApplyToGame(*cs2dGame, audioManager.get(), nowSec, 0.0f);
        std::cout << "[NetClient] 已加入房间: map=" << mapId
                  << " actor=" << netClient_->AssignedActorId() << std::endl;
        return;
    }

    if (netClient_->State() == PixelNet::ClientConnState::Rejected ||
        netClient_->State() == PixelNet::ClientConnState::Disconnected) {
        netStatusText_ = netClient_->ErrorMessage().empty()
            ? "连接服务器失败或已断开"
            : netClient_->ErrorMessage();
        netStatusError_ = true;
        StopMultiplayerSession();
    }
}
