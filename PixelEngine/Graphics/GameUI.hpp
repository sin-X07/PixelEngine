#pragma once
#include "../CS2D/MapCatalog.hpp"
#include "../Core/MenuChickenLimits.hpp"
#include "../CS2D/AimLineStyle.hpp"
#include "../Core/Types.hpp"
#include "../Core/PresentationContract.hpp"
#include "../Core/MatchLoading.hpp"
#include "../Storage/MatchHistory.hpp"
#include "RadialWheel.hpp"
#include "RoundPayout.hpp"
#include <array>
#include "../Storage/SaveManager.hpp"
#include "../CS2D/Weapons/Skin.hpp"
#include "../Input/InputManager.hpp"
#include <optional>
#include <memory>
namespace Skin { class Studio; }
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

class ImGuiUI;
class CS2DGame;
class CS2DWorld;
class CS2DRenderer;
class WeaponIconCache;

// ============================================================================
// GameUI — ImGui 业务层（菜单 + 游戏内 HUD 文字）
//
// 解耦纪律：不持有 Engine*；动作通过 Actions 回调委托；只读数据通过 Ctx 传入。
// ============================================================================
class GameUI {
public:
    enum class SettingsSection { InputDisplay, VisionScope, Crosshair, AimLine, Radar, Audio, Bindings };
    void DrawDamageDirections(const std::array<Presentation::DamageDirection, 4>& hits);
    void DrawPractice(const CS2DGame& game, const CS2DRenderer& camera, int w, int h,
                      const KeyBindings& keys, bool showHelp);
    void DrawPracticeControls(CS2DGame& game, Vec2 aim);
    void DrawCombatHints(const KeyBindings& bindings);
    struct NetDiagCtx {
        bool          isHost           = false;
        float         rttMs            = 0.0f;
        float         packetLossPct    = 0.0f;
        float         uploadKBps       = 0.0f;
        float         downloadKBps     = 0.0f;
        float         serverTickMs     = 0.0f;
        float         interpDelayMs    = 80.0f;
        std::size_t   bufferedSnaps    = 0;
        std::uint32_t reconcileCount   = 0;
        float         lastCorrectionPx = 0.0f;
        std::uint32_t outOfOrderCount  = 0;
        std::uint32_t serverTick       = 0;
    };
    void DrawNetDiagHud(const NetDiagCtx& ctx);
    struct ChatLineView {
        std::string sender;
        std::string text;
        int         team     = 0; // 1=T, 2=CT
        bool        teamOnly = false;
        float       ageSec   = 0.0f;
        bool        radio    = false;
    };
    struct ChatHudCtx {
        bool inputOpen = false;
        bool teamOnly  = false;
        std::vector<ChatLineView> lines;
        std::function<void(const std::string&, bool)> onSend;
        std::function<void()> onCancel;
    };
    void DrawChatHud(const ChatHudCtx& ctx);

    struct TacticalPingView {
        std::string sender;
        int         kind         = 0; // 0=发现敌人, 1=集合, 2=进攻下包, 3=回防
        float       screenX      = 0.0f;
        float       screenY      = 0.0f;
        float       remainingSec = 0.0f;
        float       totalSec     = 6.0f;
    };
    void DrawTacticalPingsWorld(const std::vector<TacticalPingView>& pings);

    struct PingWheelCtx {
        bool        windowFocused    = true;
        bool        triggerReleased  = false; // 触发键本帧松开
        float       heldSeconds      = 0.0f;  // 触发键已按住时长
        std::string triggerKeyLabel  = "鼠标中键";
        std::function<void(int)> onSelect;    // 0=发现敌人, 1=集合, 2=进攻下包, 3=回防
        std::function<void()>    onCancel;
    };
    void DrawPingWheel(const PingWheelCtx& ctx);
    struct Actions {
        std::function<void()>              playClick;         // 点击音效
        std::function<void(GameState)>     goState;           // 状态切换
        std::function<void(GameState)>     openSettings;      // 进设置（记录返回态）
        std::function<void()>              startMatch;        // 重新开始（沿用上一模式）
        std::function<void(int, bool)>     startMatchMode;    // MatchMode、短时赛
        std::function<void(int)>           startMatchOnMap;    // 指定地图开局（kMapCatalog 索引）
        std::function<void(int)>           chooseSide;         // 0=T, 1=CT（爆破模式）
        std::function<void()>              close3DFocus;      // 退出主菜单 3D 聚焦
        std::function<void(int,int)>       focus3DSelect;     // (category, option)
        std::function<void(int)>           selectMenuScene;
        std::function<void(int)>           setMenuChickenCount;
        std::function<void(int)>           selectMapChoice;    // 俯视地图浮层选择
        std::function<void(int)>           startMatchOnChoice; // 俯视地图浮层确认
        std::function<void()>              closeMapOverlay;    // 返回主菜单
        std::function<void(int)>           selectMap;          // 地图选择光标移动
        std::function<void(float,float,float,float)> setMapPreviewRect; // 当前选中地图预览图矩形
        std::function<void()>              resumeGame;        // 暂停页继续
        std::function<void(bool)>          confirmExit;       // 退出游戏(false) / 退出桌面(true)
        std::function<void()>              quitApp;           // 确认框"退出"
        std::function<void()>              quitToDesktop;     // 主菜单退出程序
        std::function<void()>              toggleMute;
        std::function<void(int)>           setMasterVolume;
        std::function<void(int)>           setMusicVolume;
        std::function<void(int)>           setEffectsVolume;
        std::function<void(int)>           setMusicTrack;
        std::function<void()>              toggleMusic;
        std::function<void()>              toggleRepeat;
        std::function<void(float)>         seekMusic;
        std::function<void(int)>           setClickSound;
        std::function<void(float)>         setMouseSensitivity;
        std::function<void(int)>           setTargetFPS;
        std::function<void(bool)>          setVSync;
        std::function<void(SettingsSection)> resetSettingsSection;
        // 准星
        std::function<void(Uint8,Uint8,Uint8,Uint8)> setCrosshairColor;
        std::function<void(float)>  setCrosshairThickness;
        std::function<void(bool)>   setCrosshairCenterDot;
        std::function<void(float)>  setCrosshairLength;
        std::function<void(float)>  setCrosshairGap;
        std::function<void(bool)>   setAimLine;
        std::function<void(const AimLineStyle&)> setAimLineStyle;
        std::function<void(bool)>   setCrosshairDynamic;
        // 雷达
        std::function<void(bool)>   setRadarPlayerCentered;
        std::function<void(bool)>   setRadarRotateWithPlayer;
        std::function<void(bool)>   setRadarBlendBg;
        std::function<void(int)>    setRadarBgAlpha;
        std::function<void(int)>    setRadarHudSize;
        std::function<void(float)>  setRadarMapZoom;
        std::function<void(int)>    setSettingsRadarMap;
        // 显示
        std::function<void(int,int,int)> setResolution;
        std::function<void(int)>           setRenderScale;    // 内部渲染缩放(%)
        std::function<void(bool)>        setFullscreen;
        // 视野 / 开镜（契约 v1.2）
        std::function<void(int)>   setFogOpacity;              // 迷雾透明度 0..100
        std::function<void(bool)>  setSniperDelayedScopeClose; // 开镜开枪后按住扳机延迟关镜
        // 开镜准星（契约 v1.3）
        std::function<void(float)> setScopeCrossThickness;     // 大十字线宽
        std::function<void(bool)>  setScopeCrossDynamic;       // 移动时是否张开
        std::function<void(float)> setScopeSensitivity;        // 开镜灵敏度倍率
        // 赛前武器配装保存 & 离线 BOT 难度快捷保存
        std::function<void(const WeaponDB::MatchLoadouts&)> saveLoadouts;
        std::function<void(int, bool)> previewKnife;
        std::function<void(int)> setBotDifficulty;
        // 联机测试与阶段 3 联机大厅入口
        std::function<void(int, int, int, const std::string&)> startListenMatch;
        std::function<void(const std::string&, int, int, int, const std::string&, bool, int, int, bool, bool)> createLobbyRoom;
        std::function<void(const std::string&, int, int, int, const std::string&)> joinNetworkMatch;
        std::function<void()> disconnectNetworkMatch;
        std::function<void()> refreshLanRooms;
        std::function<void(const std::string&, const std::string&, int, int, int, bool, bool)> updateLobbyConfig;
        std::function<void()> returnToLobby;
        std::function<void(bool)> toggleLobbyReady;
        std::function<void(int)> chooseLobbyTeam;
        std::function<void()> startLobbyMatch;
        std::function<void(int)> kickLobbyPlayer;
    };

    struct MenuCtx {
        std::array<void*,3> settingsPreviews{};
        int settingsRadarMapIndex = 0;
        GameSettings* settings = nullptr;
        InputManager* input = nullptr;
        GameState exitReturnState = MAIN_MENU;
        GameState state = MAIN_MENU;
        GameState settingsReturnState = MAIN_MENU;
        bool      exitToDesktop = false;

        int       masterVolume = 0;
        int       musicVolume = 0;
        int       effectsVolume = 0;
        bool      muted = false;
        // 背景音乐 / 按钮音效（设置页下拉选择）
        int       musicTrack = 0;
        int       musicTrackCount = 0;
        bool      musicPaused = false, repeatMusic = false;
        float     musicPosition = 0, musicDuration = 0;
        const char* musicTrackLabels[8] = {};
        int       clickSound = 0;
        int       clickSoundCount = 0;
        const char* clickSoundLabels[8] = {};
        float     mouseSensitivity = 1.0f;
        int       targetFPS = 60;
        bool      vsync = false;
        std::string displayError;

        // 准星
        Uint8 crosshairR = 255, crosshairG = 255, crosshairB = 255, crosshairA = 200;
        float crosshairThickness = 1.5f;
        bool  crosshairCenterDot = true;
        float crosshairLength    = 12.0f;
        float crosshairGap       = 3.0f;
        bool  aimLine = true;
        AimLineStyle aimLineStyle;
        bool  crosshairDynamic   = true;

        // 雷达
        bool  radarPlayerCentered   = true;
        bool  radarRotateWithPlayer = false;
        bool  radarBlendBg          = false;
        int   radarBgAlpha          = 160;
        int   radarHudSize          = Tuning::DefaultRadarHudSize;
        float radarMapZoom          = 1.0f;

        // 显示
        int   resW = 800, resH = 600;
        int   resIdx = 0;
        int   renderScalePct = 100;
        bool  isFullscreen = false;

        // 视野 / 开镜（契约 v1.2）
        int   fogOpacityPct = 100;            // 迷雾透明度 0..100
        bool  sniperDelayedScopeClose = false; // 开枪后按住扳机延迟关镜
        float scopeSensitivity    = 1.0f;      // 开镜灵敏度倍率
        float scopeCrossThickness = 2.0f;      // 开镜大十字线宽
        bool  scopeCrossDynamic   = false;     // 开镜大十字随移动张开

        // 主菜单背景
        void* backdropTex = nullptr;   // 主菜单背景图（SDL_Texture*）
        int   backdropW = 0, backdropH = 0;
        bool  backdrop3D = false;      // 实时 3D 背景：使用更轻的压暗
        int   menuScene = 1;
        int   menuChickenCount = MenuChickenLimits::DefaultCount;
        void* menuScenePreviews[kMenuSceneCount] = {};
        void* inGameMapPreviews[kMapCatalogCount] = {};

        // 3D 聚焦 + 右侧轮盘
        bool        focus3D = false;
        int         focusObject = 0;
        bool        focusChicken = false;
        std::string focusName;
        float       focusProgress = 1.0f;  // 聚焦放大 / 轮盘开屏进度
        // 轮盘内容（按对象动态生成：T/CT 4 类，小鸡 3 类）
        int         focusCategoryCount = 0;
        const char* focusCategoryNames[4] = { nullptr, nullptr, nullptr, nullptr };
        int         focusOptionCounts[4] = { 0, 0, 0, 0 };
        const char* focusOptions[4][8] = {};
        int         focusSelected[4] = { 0, 0, 0, 0 };
        bool        cameraTransition = false; // 主菜单到模式页的相机弧线转场
        bool        mapOverlayOpen = false;
        bool        mapOverlayClosing = false;
        bool        mapOverlayLaunching = false;
        float       mapOverlayLaunchProgress = 0.0f;
        float       mapOverlayFade = 0.0f;
        float       mapOverlayLightProgress = 1.0f;
        float       mapOverlayBeamFade = 1.0f;
        float       cameraBeamFade = 0.0f;
        std::string mapOverlayTitle;
        std::string mapOverlaySubtitle;
        int         mapOverlaySelected = 0;
        int         mapOverlayCount = 0;
        std::array<std::string, kMapCatalogCount> mapOverlayNames;
        std::array<std::string, kMapCatalogCount> mapOverlayTaglines;
        std::array<void*, kMapCatalogCount> mapOverlayPreviews{};

        // 赛前武器配装 & 窗口焦点 & 联机大厅状态
        WeaponDB::MatchLoadouts loadouts = WeaponDB::DefaultMatchLoadouts();
        bool        windowFocused = true;
        std::string netStatusText;
        bool        netError = false;
        bool        netConnecting = false;

        struct LobbyMemberView {
            int         id      = -1;
            std::string name;
            int         team    = 0; // 1=T, 2=CT
            bool        isHuman = false;
            bool        isHost  = false;
            bool        ready   = false;
            int         pingMs  = 0;
        };
        struct RoomEntryView {
            std::string roomName;
            std::string mapId;
            std::string hostIp;
            int         port          = 27015;
            int         humanCount    = 0;
            int         maxPlayers    = 10;
            bool        botFill       = true;
            int         botCount      = 9;
            int         botDifficulty = 1;
            bool        useLlmCoach   = false;
            bool        inLobby       = true;
            int         pingMs        = 0;
            std::string tag           = "LAN";
        };
        bool        netInLobby         = false;
        bool        netIsHost          = false;
        int         netLocalActorId    = -1;
        bool lobbyShortMatch = false;
        std::string lobbyRoomName;
        std::string lobbyMapId         = "dust_2";
        bool        lobbyBotFill       = true;
        int         lobbyBotCount      = 9;
        int         lobbyCtBotCount    = 4;
        int         lobbyTBotCount     = 5;
        int         lobbyBotDifficulty = 1;
        bool        lobbyUseLlmCoach   = false;
        std::vector<LobbyMemberView> lobbyMembers;
        std::vector<RoomEntryView>   discoveredRooms;
    };

    struct InGameCtx {
        struct DeathView {
            bool active = false;
            float remaining = 0.0f;
            std::string killer, weapon, icon;
            Team killerTeam = Team::None;
        } death;
        bool bombSpectating = false;
        const KeyBindings* bindings = nullptr;
        GameState   state = PLAYING;
        std::string weaponName;
        int         ammo = 0;
        int         magazineSize = 0;
        int         reserveAmmo = 0;      // 备弹（弹匣之外的存量）
        bool        hasNoWeaponHint = false;
        std::string hintText;
        float reloadProgress = 0;
        bool reloading = false;
        bool dryFireHint = false;
        int         totalPlayers = 0;
        int         kills = 0;
        int         dmStreak = 0, dmPersonalBest = 0;
        float       dmStreakFeedback = 0.0f;
        int         deaths = 0;

        // 战局
        int   scoreT = 0;
        int   scoreCT = 0;
        int   roundNumber = 0;
        bool  shortMatch = false;
        int   departureSec = 0;
        std::string buyHint;
        bool buyAvailable = false;
        int   roundRemainingSec = 0;
        int   roundPhase = 3;         // 0=热身 1=冻结 2=购买 3=交战（含已决展示）
        int   aliveT = 0;
        int   aliveCT = 0;
        int   money = 0;
        Presentation::RoundPayout::Frame payout;
        std::string payoutNote;
        int   armor = 0;
        int   grenadeCount = 0;
        int   health = 100;
        int   blastHealth = 100;
        int   maxHealth = 100;
        bool  helmet = false;
        bool hasDefuseKit = false;
        bool  matchOver = false;
        Team  matchWinner = Team::None;
        std::string coachReason;          // 教练本回合计划（HUD 展示）
        bool  coachFlash = false;         // 计划刚变更 → 高亮

        // 目标物
        int   objective = 0;          // 0=无 1=爆破
        bool  bombPlanted = false;
        float bombTimer = 0.0f;
        float defuseRemaining = 0;
        std::string defuserName;      // 仅调试/测试用，HUD 不再绘制（信息隔离）
        float defuseProgress = 0.0f;
        // 拆包进度是否对观看者可见：拆包者与观看者同阵营才为 true。
        // 对手侧整行隐藏，且横幅位置也不随拆包跳动（不留布局侧信道）。
        bool  defuseVisibleToViewer = false;

        // 击杀播报 / 记分板
        struct KillView {
            std::uint64_t id=0;
            std::string killer, victim, icon;
            Team killerTeam = Team::None, victimTeam = Team::None;
            float life = 4;
            bool personal = false;
            std::string causeWithoutIcon;
            bool headshot = false;
        };
        std::vector<KillView> killFeed;
        struct EquipmentView {
            std::string name, icon, binding;
            int count = 1;
            bool selected = false;
            int slot = -1;
            Skin::Ref skin;
        };
        std::vector<EquipmentView> equipment;
        float inspection=0;
        int inspectKnife=0;
        bool reduceMotion=false;
        struct ScoreRowView {
            std::string name;
            int  team = 0;
            int  kills = 0;
            int  deaths = 0;
            int  money = 0;
            bool alive = true;
            bool isPlayer = false;
            bool isBot = false;
            int  pingMs = -1;
        };
        std::vector<ScoreRowView> scoreRows;
        bool showScoreboard = false;
        std::string mapName;

        // 屏幕中央提示（回合开始 / 胜负）
        std::string announcement;
        float announcementAlpha = 0.0f;
        // Match presentation clock; -1 keeps synthetic/legacy UI fixtures in
        // the fully readable pose when they only provide an opacity.
        float announcementRemaining = -1.0f;
    
        // 观察者 / C4 提示
        bool   spectating     = false;
        bool   canTakeOver = false;
        bool   showSpectatorHints = true;
        int    spectateMode   = 0;      // 0 跟随, 1 自由
        std::string spectateTarget;     // 被观战 BOT 的昵称
        std::string c4CarrierName;     // T 方队内已知携带者，其他情况为空
        bool   hasC4          = false;
        bool   holdingC4      = false;   // C4 拿在手上（按 5）
        bool   bombDropped    = false;   // C4 掉在地上
        bool   bombIntel      = false;   // CT 已知掉落 C4 的位置
        float  plantProgress  = 0.0f;   // 0~1

        // 契约 v1 第 4、5 节：阵营与开镜状态（UI 只读，不维护第二套玩法状态）
        Team playerTeam = Team::None;
        Presentation::ScopeView scope{};
};

    void DrawMenu(const MenuCtx& ctx, const Actions& actions);
    void DrawLoadout(const MenuCtx& ctx, const Actions& actions);
    std::shared_ptr<Skin::Studio> studio;
    bool studioOpen=false;
    std::unordered_map<std::string,Skin::Ref> loadoutArt_;
    void DrawFocusWheel(const MenuCtx& ctx, const Actions& actions);
    void DrawMapOverlay(const MenuCtx& ctx, const Actions& actions);

    // 地图选择界面（爆破模式）
    struct MapSelectCtx {
        bool shortMatch = false;
        int  selected = 0;                    // 当前选中索引
        void* previewTex[kMapCatalogCount] = {nullptr};      // 预览图（SDL_Texture*）
    };
    void DrawMapSelect(const MapSelectCtx& ctx, const Actions& actions);

    // 历史记录界面
    struct HistoryCtx {
        MatchHistory::PersonalBest best;
        const std::vector<MatchRecord>* records = nullptr;
        bool backRequested = false;
    };
    void DrawHistory(const HistoryCtx& ctx, const Actions& actions);

    // 阵营选择弹窗（爆破模式，进入游戏后弹出）
    struct SideSelectCtx {
        std::string mapName;
        bool bombMode = false;   // 由 Engine 按实际 MatchMode 填充（契约 v1 第 5 节）
    };
    // 旧版独立选阵营页；当前流程不再进入，仅保留兼容实现。
    void DrawSideSelect(const SideSelectCtx& ctx, const Actions& actions);
    // 进入游戏后的阵营选择弹窗（半透明遮罩 + 居中面板）
    void DrawSidePopup(const SideSelectCtx& ctx, const Actions& actions,
                       float alpha = 1.0f);
    void DrawInGame(const InGameCtx& ctx, ImGuiUI* imGuiUI);

    struct HalftimeCtx {
        SDL_Texture* cachedMap = nullptr;
        float elapsed          = 0.0f;
        float duration         = 4.8f;
        int   beforeScoreT     = 0;
        int   beforeScoreCT    = 0;
        int   afterScoreT      = 0;
        int   afterScoreCT     = 0;
        Team  beforePlayerTeam = Team::None;
        Team  afterPlayerTeam  = Team::None;
    };
    void DrawHalftimeOverlay(const HalftimeCtx& ctx);

    // 对局结算页（比赛结束后展示战绩表，参照 CS 的结算面板）
    struct MatchEndCtx {
        bool online = false, hosting = false;
        bool deathmatch = false, practice = false, bombMode = true;
        std::string mapName;
        int  scoreT = 0;
        int  scoreCT = 0;
        int  winner = 0;                 // 1=T, 2=CT, 0=平局
        int  roundCount = 0;
        std::vector<InGameCtx::ScoreRowView> rows;
        int takeoverKills = 0, takeoverDeaths = 0;
        bool playerTeamKnown = false;    // 玩家所属阵营（1=T, 2=CT），0=死斗
        int  playerTeam = 0;
    };
    void DrawMatchEnd(const MatchEndCtx& ctx, const Actions& actions);
    // 进入对局前的地图简报与资源加载进度
    struct LoadingCtx {
        const MapEntry* map = nullptr;
        const CS2DWorld* world = nullptr;
        void* preview = nullptr;
        MatchLoading::Step step = MatchLoading::Step::Prepare;
        const char* mode = "";
        int tip = 0;
        float seconds = 0, opacity = 1;
        bool reduceMotion = false;
    };
    void DrawLoadingOverlay(const LoadingCtx& ctx);

    // ---- 买枪菜单 ----
    struct BuyItem {
        int refundAmount = 0;
        int refundQuantity = 0;
        std::string refundReason;
        int         weaponId = 0;   // kind==0 时有效（护甲的负数编码只作兼容）
        int         kind = 0;       // 0=武器 1=护甲
        int         armorTier = 0;  // kind==1 时有效: 1=护甲 2=护甲+头盔
        std::string name;
        int         price = 0;
        bool        affordable = false;
        bool        owned = false;
        int         group = 0;      // 0=主武器 1=副武器 2=近战 3=投掷物 4=护甲

        // ---- 契约 v1 第 3 节新增字段（新回调只读 request）----
        Presentation::BuyRequest request{};
        Presentation::BuyCode    availability = Presentation::BuyCode::InvalidItem;
        std::string iconPath;       // WeaponDB.iconPath 的复制；护甲为空
        std::string categoryLabel;
        int         magazine = 0;
        bool        automatic = false;
        bool        scopeSupported = false;
    };
    struct BuyMenuCtx {
        const MatchReport* report = nullptr;
        bool dropModifier = false;
        std::string dropBinding;
        std::optional<Presentation::BuyResult> dropResult;
        std::function<std::optional<Presentation::BuyResult>(const Presentation::BuyRequest&)> buyAndDrop;
        std::function<bool(const Presentation::BuyRequest&)> refund;

        std::string closeBinding = "B";
        std::vector<BuyItem> items;
        int         money = 0;
        int         roundNumber = 1;
        int         departureSec = 0;
        float       buyRemaining = 0;
        bool        canBuy = false;   // 是否在购买期 + 购买区内（兼容字段）
        std::string hint;
        Team        playerTeam = Team::None;   // 契约 v1 第 5 节
        WeaponDB::TeamLoadout loadout = WeaponDB::DefaultTeamLoadout(false);
        bool        windowFocused = true;
        bool        suppressNav = false;       // 打开当帧抑制同键导航
        std::function<void()> onClose;         // 轮盘收盘回调
    };
    void DrawBuyMenu(const BuyMenuCtx& ctx,
        const std::function<Presentation::BuyResult(const Presentation::BuyRequest&)>& onBuy);
    void ResetBuyWheel();
    void ResetChickenWheel();
    static ImVec2 ComputeBuyWheelCenter(const ImVec2& workPos, const ImVec2& workSize);
    static float  ComputeBuyWheelOuterRadius(const ImVec2& workSize);

    // 武器图标缓存（非 owning 借用；由 Engine 管理生命周期）
    void SetWeaponIconCache(WeaponIconCache* cache) { weaponIconCache_ = cache; }

    void SetImGuiUI(ImGuiUI* ui) { imGuiUI_ = ui; }

private:
    friend struct EngineTestAccess;
    ActorId practiceSelectedBot_ = kInvalidActorId;
    std::string practiceControlHint_;
    void DrawHistoryDetail(const MatchRecord& record, const Actions& actions);
    void DrawOperatorBody(const Actions&,ImVec2,ImVec2);
    void DrawLoadoutBody(const Actions& actions, ImVec2 origin, ImVec2 size);
    void DrawOfflineHubPage(const MenuCtx& ctx, const Actions& actions);
    void DrawOnlineHubPage(const MenuCtx& ctx, const Actions& actions);
    int historyDetailIndex_ = -1;

    enum class MainSubPage { None, OfflineHub, OnlineHub };
    MainSubPage mainSubPage_ = MainSubPage::None;

    struct EquipmentAnimation {
        InGameCtx::EquipmentView item;
        float y=0;
        float alpha=0;
        bool present=false;
    };
    std::vector<EquipmentAnimation> equipmentAnimations_;
    float equipmentPanelHeight_=0;
    bool previousReloading_ = false;
    int previousAmmo_ = 0;
    std::string previousWeaponIcon_;
    float reloadCompleteFlash_ = 0;
    int menuChickenCountDraft_ = MenuChickenLimits::DefaultCount;
    ImGuiUI* imGuiUI_ = nullptr;
    WeaponIconCache* weaponIconCache_ = nullptr;

    // 共享双层轮盘状态（小鸡与商店各自独立）
    RadialWheel::WheelState chickenWheel_;
    int  lastChickenFocusObj_ = -1;
    bool wasChickenFocus_     = false;

    RadialWheel::WheelState buyWheel_;
    bool        wasBuyMenuOpen_ = false;
    bool        buyDropOnClick_ = false;
    std::string buyFlashText_;
    float       buyFlashUntil_   = -1.0f;
    float       buyFlashStarted_ = -1.0f;
    bool        buyFlashOk_      = false;

    // 武器配装编辑草稿状态
    bool                    loadoutPageOpen_   = false;
    WeaponDB::MatchLoadouts loadoutDraft_      = WeaponDB::DefaultMatchLoadouts();
    WeaponDB::MatchLoadouts loadoutBaseline_   = WeaponDB::DefaultMatchLoadouts();
    bool                    loadoutEditT_      = false; // false=CT, true=T
    int                     loadoutTab_        = 0;
    int                     operatorAction_    = 0;
    double                  operatorStart_     = 0;
    WeaponDB::LoadoutGroup  loadoutSelGroup_   = WeaponDB::LoadoutGroup::StartingPistol;
    int                     loadoutSelSlot_    = 0;
    std::string             loadoutNotice_;
    bool                    loadoutNoticeErr_  = false;
    bool                    loadoutConfirmExit_= false;
    std::unordered_map<std::uint64_t, float> killFeedAnimY_;
};
