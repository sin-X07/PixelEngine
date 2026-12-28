#pragma once
#include "CS2D/MapCatalog.hpp"
#include "Core/Types.hpp"
#include "Audio/AudioManager.hpp"
#include "Input/InputManager.hpp"
#include "Input/FireInputGate.hpp"
#include "Graphics/ImGuiUI.hpp"
#include "Graphics/GameUI.hpp"
#include "Graphics/WeaponIconCache.hpp"
#include "Graphics/Menu3D.hpp"
#include "Storage/SaveManager.hpp"
#include "CS2D/CS2DRenderer.hpp"
#include "CS2D/CS2DGame.hpp"
#include "CS2D/CS2DOverlay.hpp"
#include "LLM/LLMBotController.hpp"
#include "Net/ClientSession.hpp"
#include "Net/EnetTransport.hpp"
#include "Net/LanDiscovery.hpp"
#include "Net/LoopbackTransport.hpp"
#include "Server/ServerSession.hpp"
#include <SDL2/SDL.h>
#include <array>
#include <memory>
#include "Storage/MatchHistory.hpp"

// ============================================================================
// Engine — 应用外壳
//
// 职责：窗口/渲染器生命周期、固定步长主循环、输入采集、状态机、菜单与设置。
// 对局逻辑全部在 CS2DGame 内，本类只做接线。
// ============================================================================
class Engine {
    friend struct EngineTestAccess;
private:
    bool isRunning = false;
    bool cleaned = false;
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    bool isFullscreen = false;
    int  logicalW_ = 800;
    int  logicalH_ = 600;
    int viewportWindowW_ = 0, viewportWindowH_ = 0;

    // 子系统
    std::unique_ptr<AudioManager> audioManager;
    std::unique_ptr<InputManager> inputManager;
    std::unique_ptr<ImGuiUI>      imGuiUI;
    std::unique_ptr<GameUI>       gameUI;
    std::unique_ptr<Menu3D>       menu3D;
    std::unique_ptr<SaveManager>  saveManager;

    // CS2D 对局
    std::unique_ptr<CS2DRenderer> cs2dRenderer;
    std::unique_ptr<CS2DGame>     cs2dGame;
    CS2DOverlay                   cs2dOverlay;
    // LLM 客户端：只服务于教练层（战术计划），不驱动 BOT 行动
    std::unique_ptr<LLMBotController> llmController_;
    int coachOverride_ = -1;
    bool coachLlmEnabled_ = true;   // --coach=rule 时关闭（用于对比规则教练）

    // 输入状态（HandleInput 采集 → Update 消费）
    bool  cs2dMouseDown = false;
    FireInputGate fireInputGate_;
    float cs2dWorldMouseX = 0.0f;
    float cs2dWorldMouseY = 0.0f;
    bool  cs2dKeyW = false, cs2dKeyA = false, cs2dKeyS = false, cs2dKeyD = false;
    bool  cs2dKeyShift = false, cs2dKeyR = false;
    bool consumeTakeoverInteract_ = false;
    Uint64 buyNoticeUntil_ = 0;
    bool wasInBuyZone_ = false;
    bool  buyMenuOpen_ = false;   // 买枪菜单开关
    bool  buyMenuOpenedThisFrame_ = false; // 开盘当帧抑制同键导航
    bool  showScoreboard_ = false; // Tab 按住显示记分板
    bool hudHidden_ = false; // Presentation only; gameplay input remains unchanged.
    // 契约 v1 第 4 节：右键 down 边沿在 HandleInput 采集，Engine::Update 只消费一次
    bool  scopeRightClickPending_ = false;
    // 武器图标缓存：GameUI 借用，Engine 负责生命周期（必须早于 SDL_DestroyRenderer）
    std::unique_ptr<WeaponIconCache> weaponIconCache_;
    bool shortMatch_ = false;
    MatchMode currentMatchMode_ = MatchMode::TeamElimination;   // 暂停页"重新开始"用

    // 买枪菜单开关与渲染
    void OpenBuyMenu();
    void CloseBuyMenu();
    void RenderBuyMenu();

    // 状态机与时钟
    const float MS_PER_UPDATE = 16.6666f;
    std::array<SDL_Texture*,3> settingsPreviewTex_{};
    CS2DWorld settingsRadarWorld_;
    std::unique_ptr<CS2DRenderer> settingsRadarRenderer_;
    int settingsRadarMapIndex_ = 0;
    int loadedSettingsRadarMap_ = -1;
    void RenderSettingsPreviews();
    GameState currentState = MAIN_MENU;
    GameState settingsReturnState = MAIN_MENU;
    GameState exitReturnState_ = MAIN_MENU;
    Uint64 sidePauseStartMs_ = 0;
    bool exitToDesktop = false;
    int  targetFPS_ = 60;
    bool vsync_ = false;
    std::string displayError_;
    void SetVSync(bool enabled);
    void ResetSettingsSection(GameUI::SettingsSection section);
    bool cursorCaptured_ = false;
    unsigned cursorSpawnVersion_ = 0;

    // 分辨率
    int currentResW_ = 800, currentResH_ = 600, currentResIdx_ = 0;
    int outputW_ = 0, outputH_ = 0;

    // ---- 页面转场 ----
    // 每帧先渲染到离屏纹理，再把上一帧与新页面合成到窗口；
    // 这样切页时可以直接拿到旧页面快照，不需要每帧读像素。
    enum class TransitionKind { None, Fade, Slide, MapZoom, GoldWipe, PauseFreeze };
    SDL_Texture* sceneTex_[2] = { nullptr, nullptr };
    int          sceneWrite_ = 0;
    int          sceneW_ = 0, sceneH_ = 0;
    bool         sceneValid_ = false;
    SDL_Texture* gameplayTex_ = nullptr;
    int          gameplayW_ = 0, gameplayH_ = 0;
    GameState    lastRenderedState_ = MAIN_MENU;
    TransitionKind transitionKind_ = TransitionKind::None;
    float        transitionElapsed_ = 0.0f;
    float        transitionDuration_ = 0.0f;
    int          transitionSlideDir_ = 1;
    Uint64       lastRenderTicks_ = 0;

    void QueryOutputSize(int& outW, int& outH) const;
    bool EnsureSceneTextures(int w, int h);
    bool EnsureGameplayTexture(int w, int h);
    void BeginTransition(GameState from, GameState to);
    void DrawTransition(SDL_Texture* oldTex, SDL_Texture* newTex);
    bool IsTransitionActive() const {
        return (transitionKind_ != TransitionKind::None &&
                transitionElapsed_ < transitionDuration_) ||
               matchLoadPhase_ != MatchLoadPhase::None;
    }

    // ---- 地图选择 → 加载 → 进入对局 ----
    // 放大地图卡时复用上一张场景快照；加载阶段在真实资源里程碑间呈现进度。
    enum class MatchLoadPhase { None, Zoom, Loading, FadeIn };
    MatchLoadPhase matchLoadPhase_ = MatchLoadPhase::None;
    float        matchLoadElapsed_ = 0.0f;
    float        matchLoadZoomDuration_ = 1.35f;
    float        matchLoadFadeDuration_ = 0.55f;
    Uint64       briefingStartMs_ = 0;
    int          briefingTip_ = 0;
    bool         matchLoadMapStarted_ = false;
    MatchLoading::Step matchLoadStep_ = MatchLoading::Step::Prepare;
    SDL_Texture* matchZoomTex_ = nullptr;
    float        matchZoomRect_[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    bool         matchZoomRectValid_ = false;
    float        mapPreviewRect_[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    bool         mapPreviewRectValid_ = false;
    std::string  pendingMatchMapRel_;
    bool         sideChoicePending_ = false;
    bool         sidePopupOpen_ = false;
    bool         sidePopupClosing_ = false;
    float        sidePopupAlpha_ = 0.0f;
    float        sidePopupCloseElapsed_ = 0.0f;

    // 选阵营后的地图镜头：全图背景 → 放大到出生点 → 黑屏生成 BOT → 渐亮。
    enum class SidePhase { None, FullMap, ZoomToSpawn, DarkHold, Reveal };
    SidePhase    sidePhase_ = SidePhase::None;
    uint64_t     sidePhaseStartMs_ = 0;
    float        sideFullZoom_ = 1.0f;
    float        sideFullCenterX_ = 0.0f;
    float        sideFullCenterY_ = 0.0f;
    float        sideZoomStart_ = 1.0f;
    float        sideZoomTarget_ = 3.0f;
    float        sideCamStartX_ = 0.0f;
    float        sideCamStartY_ = 0.0f;
    float        sideCamTargetX_ = 0.0f;
    float        sideCamTargetY_ = 0.0f;
    bool         sideMatchInitialized_ = false;
    void BeginSideMapPreview();
    void StartSideSpawnZoom();
    void UpdateSideSpawnTransition();
    float SideFadeAlpha() const;
    void DrawMatchShowcase();
    std::array<SDL_Texture*,2> showcaseTextures_{};
    Uint64 showcaseStarted_ = 0;
    int showcaseW_=0,showcaseH_=0;
    void DrawSideMapPreview();
    void DrawHalftimeMapBackdrop(float elapsed);
    Presentation::RoundPayout roundPayout_;
    float halftimeVisualTime_ = -1.f;
    bool halftimeFxActive_ = false;
    bool halftimeSwapSfxPlayed_ = false;
    bool debugHalftime_ = false;
    bool debugHalftimePending_ = false;
    int          hovered3D_ = -1;
    int          focused3D_ = -1;
    uint64_t     focusAnimStartMs_ = 0;
    uint64_t     focusExitStartMs_ = 0;
    float        focusCloseStartProgress_ = 0.0f;
    float        focus3DProgress_ = 0.0f;
    bool         focus3DClosing_ = false;
    bool         menuCameraTransition_ = false;
    uint64_t     menuCameraStartMs_ = 0;
    std::function<void()> pendingMenuAction_;
    void BeginMenuCameraTransition(std::function<void()> action);

    bool         mapOverlayOpen_ = false;
    bool         mapOverlayClosing_ = false;
    bool         mapOverlayLaunching_ = false;
    uint64_t     mapOverlayStartMs_ = 0;
    uint64_t     mapOverlayCloseStartMs_ = 0;
    uint64_t     mapOverlayLaunchStartMs_ = 0;
    float        mapOverlayLaunchProgress_ = 0.0f;
    float        mapOverlayLaunchDelayMs_ = 260.0f;
    float        mapOverlayLaunchFadeMs_ = 180.0f;
    std::string  pendingOverlayMapPath_;
    MatchMode    pendingOverlayMode_ = MatchMode::BombDefusal;
    float        mapOverlayFade_ = 0.0f;
    float        mapOverlayBeamFade_ = 1.0f;
    float        cameraBeamFade_ = 0.0f;
    float        mapOverlayLightProgress_ = 0.0f;
    MatchMode    mapOverlayMode_ = MatchMode::BombDefusal;
    int          mapOverlaySelected_ = 0;
    int          mapOverlayCount_ = 0;
    std::array<std::string, kMapCatalogCount> mapOverlayNames_;
    std::array<std::string, kMapCatalogCount> mapOverlayTaglines_;
    std::array<std::string, kMapCatalogCount> mapOverlayPaths_;
    std::array<void*, kMapCatalogCount> mapOverlayPreviews_{};
    std::array<int, kMapCatalogCount> mapOverlayCatalogIndex_{};
    SDL_Texture* pendingZoomPreviewTex_ = nullptr;
    void OpenMapOverlay(MatchMode mode);
    void FinalizeSideChoice();
    void UpdateSidePopupFade(float dt);
    void BeginMatchLoad(MatchMode mode, const std::string& mapRel, Team team);
    void DrawMatchZoomOverlay();
    void PresentMatchLoadProgress(MatchLoading::Step step);
    void PrepareBriefing(const std::string& mapRel);
    void DrawBriefing(float opacity = 1.f);

    // 内部方法
    void HandleInput();
    GameUI::Actions BuildActions();
    const GameUI::Actions& GetActions();
    GameUI::Actions cachedActions_;
    bool cachedActionsReady_ = false;
    void StartMatch(MatchMode mode);   // 按模式加载对应地图并开局
    void RestartCurrentMatch();        // 暂停菜单“重新开始”：沿用地图，重置回合
    bool StartMatchWithMap(MatchMode mode, const std::string& mapRel,
                           Team playerTeam = Team::CT);  // 指定地图开局
    // 对局历史
    std::vector<MatchRecord> history_;
    std::string historyPath_, bestPath_;
    MatchHistory::PersonalBest best_;
    std::string currentMapId_;
    long long   matchStartMs_ = 0;
    void RecordMatchHistory(bool abandoned);
    int  mapSelectIndex_ = 0;                                            // 地图选择光标
    std::string pendingStartMap_;        // --map=<id> 指定的地图
    std::string currentMapRel_;          // 当前对局地图（重新开始时沿用）
    Team        pendingPlayerTeam_ = Team::CT;
    bool openMapSelectOnStart_ = false;  // --mapselect
    bool openSettingsOnStart_  = false;  // --settings（验收截图用）
    void* menuBgTex_ = nullptr;   // 主菜单背景图
    int   menuBgW_ = 0, menuBgH_ = 0;
    void EnsureMapPreviews();
    bool mapPreviewsAttempted_ = false;
    void* mapPreviewTex_[kMapCatalogCount]{};  // 地图预览图
    void LoadAudioConfig();
    void SaveAudioConfig();
    bool audioConfigLoaded_ = false;
    std::uint64_t settingsPreviewFingerprint_ = 0;
    bool settingsPreviewValid_ = false;
    void InitLLM();
    void EnsureLlmInitialized();
    bool llmInitialized_ = false;
    void ApplySavedSettings();   // 把保存的设置应用到运行时对象
    void PrepareGameplayCamera(float dt, float interpolation);
    void SyncAimCursor(float dt = 0.0f, bool commitAllowed = false);
    void Update(float dt);
    void Render();
    void ResizeLogicalViewport(int w, int h);
    // 调试钩子（仅 --loadout=<武器名/编号> 时生效，用于验收截图与联调）
    void ApplyDebugLoadout();
    std::string debugLoadout_;
    bool        debugLoadoutPending_ = false;
    bool        debugBuyMenu_ = false;
    bool        debugKillPlayer_ = false;   // --killplayer（验收死亡镜头用）
    float       debugKillDelay_ = -1.0f;    // >=0 时倒计时，归零杀一次
    bool        debugBuyMenuPending_ = false;

    // 联机会话：内置 Listen Server（房主走 Loopback，远端走 ENet）、准备大厅与 LAN 房间发现
    bool SyncReturnedLobby();
    std::string reconnectEndpoint_, reconnectTicket_, pendingEndpoint_;
    bool netActive_ = false;
    bool netInLobby_ = false;
    bool netIsHost_ = false;
    bool netPendingJoin_ = false;
    std::string netPendingMapId_ = "dust_2";
    Team netPendingTeam_ = Team::CT;
    std::string netStatusText_;
    bool netStatusError_ = false;
    bool netDiagVisible_ = false;
    bool chatInputOpen_ = false;
    bool chatTeamOnly_ = false;
    bool   pingWheelOpen_            = false;
    bool   pingWheelTriggerReleased_ = false;
    Uint64 pingWheelOpenedMs_        = 0;
    float  pingWheelWorldX_          = 0.0f;
    float  pingWheelWorldY_          = 0.0f;
    struct LocalTacticalPing {
        int    kind       = 0;
        float  x          = 0.0f;
        float  y          = 0.0f;
        double expiresSec = 0.0;
    };
    std::vector<LocalTacticalPing> localPings_;
    std::unique_ptr<ServerSession> netServer_;
    std::unique_ptr<PixelNet::LoopbackTransport> netHostServerLoopback_;
    std::unique_ptr<PixelNet::LoopbackTransport> netHostClientLoopback_;
    std::unique_ptr<PixelNet::EnetTransport> netServerEnet_;
    std::unique_ptr<PixelNet::EnetTransport> netClientEnet_;
    std::unique_ptr<PixelNet::ClientSession> netClient_;
    std::unique_ptr<PixelNet::LanBeaconAdvertiser> netLanAdvertiser_;
    std::unique_ptr<PixelNet::LanRoomBrowser> netLanBrowser_;

    void PollMultiplayerPending(double nowSec);
    void PollMultiplayerLobby(double nowSec, float dt);
    void PollLanAdvertiser(double nowSec);
    void RefreshLanRoomBrowser(double nowSec);
    void EnterMultiplayerMatch(const std::string& mapId);

public:
    Engine();
    ~Engine();

    bool StartListenServer(int mapCatalogIdx, std::uint16_t port, Team team,
                           const std::string& playerName);
    bool StartListenLobby(const std::string& roomName, int mapCatalogIdx, std::uint16_t port,
                          Team team, const std::string& playerName,
                          bool botFill, int botCount, int botDifficulty, bool useLlmCoach, bool shortMatch);
    bool StartListenServerByMapId(const std::string& mapId, std::uint16_t port, Team team,
                                  const std::string& playerName,
                                  bool startInLobby = false,
                                  const std::string& roomName = "爆破房间",
                                  bool botFill = true, int botCount = 9,
                                  int botDifficulty = 1, bool useLlmCoach = false, bool shortMatch = false);
    bool JoinRemoteServer(const std::string& host, std::uint16_t port,
                          const std::string& mapId, Team team,
                          const std::string& playerName);
    void StopMultiplayerSession();

    // --loadout=<武器显示名或 WeaponId 编号>：进入对局后直接装备并给满金钱
    void SetCoachOverride(bool enabled) { coachOverride_ = enabled ? 1 : 0; }
    void SetDebugLoadout(const std::string& spec) { debugLoadout_ = spec; }
    // --buymenu：进入对局后自动打开一次购买菜单（验收截图用）
    void SetDebugBuyMenu(bool on) { debugBuyMenu_ = on; }
    void SetDebugKillPlayer(bool on) { debugKillPlayer_ = on; }
    void SetShortMatch(bool on) { shortMatch_ = on; }
    void SetDebugHalftime(bool on) { debugHalftime_ = on; }

    bool Initialize(const char* title, int width, int height, bool autostart = false,
                    bool fastRound = false, int startMode = 1, bool coachLlm = false,
                    const std::string& startMap = std::string(),
                    bool openMapSelect = false, bool openHistory = false,
                    const std::string& side = "", bool openSettings = false);
    void Run();
    void Clean();
    void ToggleFullscreen();

#ifdef PIXEL_DEV_REPLAY
    // 开发期输入录制（--record=path）：格式与 tools/dev_replay/replay.hpp 的 PXINPUT2 一致。
    // 生产构建不定义 PIXEL_DEV_REPLAY，以下代码完全不参与编译。
    void SetRecordPath(const std::string& path) { recordPath_ = path; }
#endif

private:
#ifdef PIXEL_DEV_REPLAY
    void OpenRecordFileIfNeeded();
    void CloseRecordFile();
    std::string recordPath_;
    std::FILE*  recordFile_ = nullptr;
    uint32_t    recordTick_ = 0;
    int         recBuyWeapon_ = 0;
    int         recBuyArmorTier_ = 0;
    int         recSwitchSlot_ = 0;
    bool        recScopeToggle_ = false;
#endif
};
