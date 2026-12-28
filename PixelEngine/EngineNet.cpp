#include "Engine.hpp"
#include "Storage/SkinLibrary.hpp"
#include "CS2D/MapCatalog.hpp"
#include "Core/PathUtils.hpp"
#include "ThirdParty/imgui/imgui_internal.h"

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
    netInLobby_ = false;
    netIsHost_ = false;
    netPendingJoin_ = false;
    netDiagVisible_ = false;
    if (chatInputOpen_) {
        SDL_StopTextInput();
    }
    chatInputOpen_ = false;
    chatTeamOnly_ = false;
    pingWheelOpen_ = false;
    pingWheelTriggerReleased_ = false;
    localPings_.clear();
    buyMenuOpen_ = false;
    sidePopupOpen_ = false;
    sidePopupClosing_ = false;
    sideChoicePending_ = false;
    showScoreboard_ = false;
    if (netLanAdvertiser_) {
        netLanAdvertiser_->Stop();
        netLanAdvertiser_.reset();
    }
    if (cs2dGame) {
        cs2dGame->SetObjectiveAudioPaused(true, audioManager.get());
        cs2dGame->ClearNetworkRoundFx();
    }
    if (audioManager) audioManager->StopEnvironmentAudio();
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

    cs2dGame->SetMatchMode(mode, netClient_ ? netClient_->ScoreToWin() : TeamManager::kScoreToWin);
    cs2dGame->SetAudioSink(audioManager.get());
    cs2dGame->SetObjectiveAudioPaused(false, audioManager.get());
    if (saveManager) {
        cs2dGame->SetMatchLoadouts(saveManager->GetSettings().loadouts);
    }
    MatchLoading::Progress progress;
    // Lobby joins run between frames. A direct launch from an active menu
    // callback must not start a second ImGui frame.
    if (renderer && ImGui::GetCurrentContext() && !ImGui::GetCurrentContext()->WithinFrameScope) {
        PrepareBriefing(mapRel);
        progress = [this](MatchLoading::Step step) { PresentMatchLoadProgress(step); };
        progress(MatchLoading::Step::World);
    }
    if (!cs2dGame->LoadMap(mapPath, cs2dRenderer.get(), true, progress)) {
        netStatusText_ = "客户端加载联机地图失败: " + mapPath;
        netStatusError_ = true;
        StopMultiplayerSession();
        return;
    }
    if (netClient_ && netClient_->AssignedActorId() != kInvalidActorId) {
        cs2dGame->SetLocalActorId(netClient_->AssignedActorId());
    }

    MatchLoading::Report(progress, MatchLoading::Step::Interface);
    if (weaponIconCache_) {
        for (int id = 1; id < WeaponDB::kWeaponCount; ++id) {
            const auto& weapon = WeaponDB::Get(static_cast<WeaponId>(id));
            weaponIconCache_->GetHud(weapon.iconPath);
            weaponIconCache_->GetBuy(weapon.iconPath);
        }
    }

    MatchLoading::Report(progress, MatchLoading::Step::Complete);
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
    return StartListenServerByMapId(kMapCatalog[idx].id, port, team, playerName, false,
                                    "爆破房间", true, 10, 1, false);
}

bool Engine::StartListenLobby(const std::string& roomName, int mapCatalogIdx, std::uint16_t port,
                              Team team, const std::string& playerName,
                              bool botFill, int botCount, int botDifficulty, bool useLlmCoach, bool shortMatch) {
    const int idx = (mapCatalogIdx >= 0 && mapCatalogIdx < kMapCatalogCount) ? mapCatalogIdx : 1;
    return StartListenServerByMapId(
        kMapCatalog[idx].id, port, team, playerName, true,
        roomName.empty() ? "爆破房间" : roomName,
        botFill, botCount, botDifficulty, useLlmCoach, shortMatch);
}

bool Engine::StartListenServerByMapId(const std::string& mapId, std::uint16_t port, Team team,
                                      const std::string& playerName,
                                      bool startInLobby,
                                      const std::string& roomName,
                                      bool botFill, int botCount,
                                      int botDifficulty, bool useLlmCoach, bool shortMatch) {
    StopMultiplayerSession();
    netStatusError_ = false;
    netStatusText_ = "正在创建房间…";

    ServerConfig cfg;
    cfg.mapArg = mapId.empty() ? "dust_2" : mapId;
    cfg.roomName = roomName.empty() ? "爆破房间" : roomName;
    cfg.mode = MatchMode::BombDefusal;
    if (shortMatch) cfg.scoreToWin = TeamManager::kShortScoreToWin;
    cfg.maxPlayers = 10;
    cfg.botFill = botFill;
    cfg.botCount = static_cast<std::uint8_t>(std::clamp(botCount, 0, 10));
    cfg.botDifficulty = static_cast<std::uint8_t>(std::clamp(botDifficulty, 0, 3));
    cfg.useLlmCoach = useLlmCoach;
    cfg.startInLobby = startInLobby;

    netServer_ = std::make_unique<ServerSession>();
    if (!netServer_->Init(cfg)) {
        netStatusText_ = "创建房间失败：无法初始化地图 " + cfg.mapArg;
        netStatusError_ = true;
        StopMultiplayerSession();
        return false;
    }

    PixelNet::LoopbackTransport::CreatePair(netHostServerLoopback_, netHostClientLoopback_, 100);
    if (!netHostServerLoopback_->StartServer(0, 1)) {
        netStatusText_ = "无法连接本地房间";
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

    netLanAdvertiser_ = std::make_unique<PixelNet::LanBeaconAdvertiser>();
    (void)netLanAdvertiser_->Start(PixelNet::kDefaultDiscoveryPort);

    netClient_ = std::make_unique<PixelNet::ClientSession>();
    if(saveManager){
        const auto& kits=saveManager->GetSettings().loadouts;
        netClient_->outfit=Skin::load(kits);
        netClient_->uniforms={Operators::Style::unpack(kits.ct.uniform).code(),Operators::Style::unpack(kits.t.uniform).code()};
    }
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
            ? "加入本地房间超时，请重试"
            : netClient_->ErrorMessage();
        netStatusError_ = true;
        StopMultiplayerSession();
        return false;
    }

    netIsHost_ = true;
    (void)netClient_->ConsumePendingMapLoad();
    if (startInLobby) {
        netInLobby_ = true;
        netActive_ = false;
        netStatusText_.clear();
        netStatusError_ = false;
        std::cout << "[ListenServer] 准备大厅已就绪: room=" << cfg.roomName
                  << " map=" << netServer_->MapId()
                  << " udp_port=" << netServerEnet_->BoundPort() << std::endl;
    } else {
        EnterMultiplayerMatch(netServer_->MapId());
        if (!netClient_) return false;
        netClient_->ApplyToGame(*cs2dGame, audioManager.get(), nowSec, 0.0f);
        std::cout << "[ListenServer] 房间已启动: map=" << netServer_->MapId()
                  << " udp_port=" << netServerEnet_->BoundPort()
                  << " host_actor=" << netClient_->AssignedActorId() << std::endl;
    }
    return true;
}

bool Engine::SyncReturnedLobby() {
    if (!netActive_ || !netClient_ || !netClient_->IsConnected() || !netClient_->InLobby()) return false;
    // A faster peer can request the lobby while our victory animation is still playing.
    if (currentState != MATCH_END && cs2dGame->IsMatchOver()) RecordMatchHistory(false);
    netActive_ = false;
    netInLobby_ = true;
    buyMenuOpen_ = showScoreboard_ = pingWheelOpen_ = false;
    if (chatInputOpen_) SDL_StopTextInput();
    chatInputOpen_ = false;
    cs2dGame->SetObjectiveAudioPaused(true, audioManager.get());
    cs2dGame->ClearNetworkRoundFx();
    audioManager->StopEffects();
    audioManager->PlayMusic(AudioManager::MusicTrackPath(audioManager->GetMusicTrack()));
    SDL_SetRelativeMouseMode(SDL_FALSE);
    SDL_ShowCursor(SDL_ENABLE);
    currentState = ONLINE_HUB;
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
    if(saveManager){
        const auto& kits=saveManager->GetSettings().loadouts;
        netClient_->outfit=Skin::load(kits);
        netClient_->uniforms={Operators::Style::unpack(kits.ct.uniform).code(),Operators::Style::unpack(kits.t.uniform).code()};
    }
    pendingEndpoint_ = host + ":" + std::to_string(port);
    if (!netClient_->Connect(netClientEnet_.get(), host, port, netPendingMapId_, mapPath,
                             playerName.empty() ? "Client" : playerName, netPendingTeam_, true,
                             pendingEndpoint_ == reconnectEndpoint_ ? reconnectTicket_ : std::string{})) {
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

void Engine::PollLanAdvertiser(double nowSec) {
    if (!netIsHost_ || !netServer_ || !netServerEnet_ || !netLanAdvertiser_) return;
    PixelNet::LanRoomInfo info;
    info.roomName = netServer_->RoomName();
    info.mapId = netServer_->MapId();
    info.gamePort = netServerEnet_->BoundPort();
    info.humanCount = static_cast<std::uint8_t>(std::min<std::size_t>(netServer_->HumanCount(), 16));
    info.maxPlayers = static_cast<std::uint8_t>(std::min<std::size_t>(netServer_->Config().maxPlayers, 16));
    info.botFill = netServer_->Config().botFill;
    info.botCount = netServer_->Config().botCount;
    info.botDifficulty = netServer_->Config().botDifficulty;
    info.useLlmCoach = netServer_->Config().useLlmCoach;
    info.inLobby = netServer_->InLobby();
    netLanAdvertiser_->PollAndBroadcast(nowSec, info);
}

void Engine::RefreshLanRoomBrowser(double nowSec) {
    if (!netLanBrowser_) {
        netLanBrowser_ = std::make_unique<PixelNet::LanRoomBrowser>();
        (void)netLanBrowser_->Start(PixelNet::kDefaultDiscoveryPort);
    }
    if (netLanBrowser_ && netLanBrowser_->IsRunning()) {
        netLanBrowser_->SendProbe(nowSec);
    }
}

void Engine::PollMultiplayerPending(double nowSec) {
    if (!netPendingJoin_ || !netClient_) return;
    netClient_->Poll(nowSec);

    if (netClient_->IsConnected() && netClient_->HasRoster()) {
        reconnectEndpoint_ = pendingEndpoint_;
        reconnectTicket_ = netClient_->ReconnectTicket();
        (void)netClient_->ConsumePendingMapLoad();
        netPendingJoin_ = false;
        if (netClient_->InLobby()) {
            netInLobby_ = true;
            netStatusText_.clear();
            netStatusError_ = false;
            std::cout << "[NetClient] 已进入准备大厅: map=" << netClient_->MapId()
                      << " actor=" << netClient_->AssignedActorId() << std::endl;
            return;
        }
        const std::string mapId = netClient_->MapId().empty() ? netPendingMapId_ : netClient_->MapId();
        EnterMultiplayerMatch(mapId);
        if (!netClient_) return;
        netClient_->ApplyToGame(*cs2dGame, audioManager.get(), nowSec, 0.0f);
        std::cout << "[NetClient] 已中途加入对局: map=" << mapId
                  << " actor=" << netClient_->AssignedActorId() << std::endl;
        return;
    }

    if (netClient_->State() == PixelNet::ClientConnState::Rejected ||
        netClient_->State() == PixelNet::ClientConnState::Disconnected) {
        netStatusText_ = netClient_->ErrorMessage().empty()
            ? "无法连接服务器，请检查网络后重试"
            : netClient_->ErrorMessage();
        netStatusError_ = true;
        StopMultiplayerSession();
    }
}

void Engine::PollMultiplayerLobby(double nowSec, float dt) {
    if ((currentState == MAIN_MENU || currentState == ONLINE_HUB) && !netActive_ && !netInLobby_) {
        if (!netLanBrowser_) {
            netLanBrowser_ = std::make_unique<PixelNet::LanRoomBrowser>();
            (void)netLanBrowser_->Start(PixelNet::kDefaultDiscoveryPort);
        }
        if (netLanBrowser_ && netLanBrowser_->IsRunning()) {
            netLanBrowser_->Poll(nowSec);
        }
    }

    if (!netInLobby_ || !netClient_) return;
    if (netIsHost_ && netServer_) {
        netServer_->Tick(dt);
        PollLanAdvertiser(nowSec);
    }
    netClient_->Poll(nowSec);

    if (netClient_->State() == PixelNet::ClientConnState::Disconnected ||
        netClient_->State() == PixelNet::ClientConnState::Rejected) {
        netStatusText_ = netClient_->ErrorMessage().empty()
            ? "已离开准备大厅"
            : netClient_->ErrorMessage();
        netStatusError_ = true;
        StopMultiplayerSession();
        return;
    }

    // 房主点击「开始对局」后，服务端将 inLobby 切换为 false，全员同步载图进场
    if (!netClient_->InLobby()) {
        netInLobby_ = false;
        const std::string mapId = !netClient_->Roster().mapId.empty()
            ? netClient_->Roster().mapId
            : (netClient_->MapId().empty() ? netPendingMapId_ : netClient_->MapId());
        EnterMultiplayerMatch(mapId);
        if (!netClient_) return;
        netClient_->ApplyToGame(*cs2dGame, audioManager.get(), nowSec, 0.0f);
    }
}
