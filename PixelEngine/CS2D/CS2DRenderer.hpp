#pragma once
#include "CharacterFrames.hpp"
#include "../Graphics/SkinPaint.hpp"
#include "OperatorMotion.hpp"
#include "OperatorArt.hpp"
#include <functional>
#include "AimLineStyle.hpp"
#include "Tuning.hpp"
#include "CS2DWorld.hpp"
#include "Visibility/VisibilityQuery.hpp"
#include "Weapons/WeaponDef.hpp"
#include "../Core/Types.hpp"
#include "../Core/PresentationContract.hpp"
#include "../Core/MatchLoading.hpp"
#include <SDL2/SDL.h>
#include <SDL_image.h>
#include <vector>
#include <array>
#include <string>

// ============================================================================
// CS2DRenderer —— CS2D 独立渲染器
//   背景图 + tileset tile 层 + 精灵图角色 + 武器 + 视野遮罩
// ============================================================================

// 精灵绘制参数（由 CS2DGame 填充，避免循环 include）
struct SpriteDrawParams {
    Presentation::ShotFeedback shot;
    float meleeSwing = 0;
    float x       = 0.0f;
    float y       = 0.0f;
    float size    = Tuning::PlayerSize; // 角色视觉盒与射击命中轮廓共享尺寸。
    float aimAngle = 0.0f;
    int   spriteKey  = 0;   // 0=CT头盔, 1=T无头盔, 2=T备选
    int   weaponId   = 0;   // WeaponId（决定手持武器贴图）
    int   weaponSlot = 0;   // 0=主武器, 1=副武器, 2=近战, 3=投掷物（决定姿态帧）
    int   animState  = 0;   // 0=Idle, 1=Walk, 2=Shoot, 3=Dead
    float animTimer  = 0.0f;
    Uint8 alpha      = 255;
    // 契约 v1 第 5 节：阵营/标识只复用「已通过可见性剔除」的 sprite
    bool  hostile     = false;
    bool  localPlayer = false;   // 本地玩家自己
    int knifeModel = 0;
    Skin::Ref skin;
    Presentation::WeaponPose pose;
    Operators::Pose body;
};

// 序列帧精灵图元数据：3 行 × 2 列，其中 3 格对应长枪、近战与短枪姿态
struct SpriteSheetDef {
    SDL_Texture* tex  = nullptr;
    int frameW   = CharacterFrames::Width;
    int frameH   = CharacterFrames::Width;
    int cols     = CharacterFrames::Columns;
    int rows     = CharacterFrames::Rows;
};

class CS2DRenderer {
public:
    void DrawDroppedKit(float x, float y);
    enum class VisibilityLayer { World, Actors, Observer, Outline, Count };
    void SetVisibilityFilter(std::function<bool(float,float)> filter,
                             VisibilityLayer layer = VisibilityLayer::World, bool reuse = false);
    void MaskedCopy(SDL_Texture* texture, const SDL_Rect* source, const SDL_FRect& destination, float angle);

    CS2DRenderer() = default;
    ~CS2DRenderer() { Clean(); }

    bool Initialize(SDL_Renderer* ren, const std::string& mapDir, int viewW = 800, int viewH = 600);
    void Clean();

    void SetWorld(const CS2DWorld* world, bool radarOnly = false,
                  const MatchLoading::Progress& progress = {});

    // zoomMultiplier 控制主场景距离档。镜内倍率由 BeginScopeScene 独立应用。
    void ResetCamera() { cameraInitialized_ = false; appliedShake_ = {}; }
    void UpdateCamera(float playerCenterX, float playerCenterY,
                      int viewportW, int viewportH, float zoomMultiplier = 1.0f);
    void UpdatePlayerCamera(float playerX, float playerY, float actorRadius, float aimX, float aimY,
                            int viewportW, int viewportH, float zoomMultiplier, float lensRadius,
                            SDL_FPoint shake = {});
    bool BeginScopeScene(float aimX, float aimY, float centerX, float centerY, float magnification);
    void EndScopeScene();
    void DrawScopeScene(float centerX, float centerY, float radius, float alpha);

    // 背景 + tile 层
    void DrawWorld();
    void DrawAtmosphere(float clock, int quality);
    void DrawOverlay();

    // 角色精灵绘制（统一玩家/BOT）
    void DrawCharacter(const SpriteDrawParams& p);

    // 子弹 / 准星
    // 枪弹视觉段（契约 v1 第 6 节）：数据由 CS2DGame 产出，这里只绘制。
    // 注意：表现实现归 UI 方（PIX-17）；当前为可运行的最小占位实现。
    void DrawBulletVisuals(const std::vector<Presentation::BulletVisualSegment>& segments);
    // 开镜覆盖层（契约 v1.3）：表现实现归 UI 方（PIX-10）；
    // 当前为可运行的最小占位实现，接线与调用时序由功能方保证。
    // 参数里 centerX/Y、radiusPx、crossThickness、crossGap 都是逻辑画布坐标，
    // 由 CS2DGame 按准星世界点投影 + 设置项算好，UI 不做命中/相机计算。
    void DrawScopeOverlay(const Presentation::ScopeOverlayParams& p);
    // 飞行中的投掷物：按类型画对应的旋转图标（替代原来的 bullet 占位）
    void DrawThrownGrenade(int weaponId, float worldX, float worldY, float spinDeg);
    // Presentation-only world-space effects, clipped to the current visibility filter.
    void DrawEffectSegment(float ax, float ay, float bx, float by, float width,
                           SDL_Color tail, SDL_Color head);
    void DrawEffectGlow(float x, float y, float radius, SDL_Color color);
    void DrawEffectRing(float x, float y, float radius, float width, SDL_Color color);
    void DrawGrenadeRibbon(float x, float y, float vx, float vy);
    // 掉在地上的武器：使用主视图，与购买菜单和 HUD 共用图标
    // angleDeg：平铺朝向（不浮动）
    void DrawDroppedWeapon(int weaponId, float worldX, float worldY, float angleDeg, Skin::Ref skin={});
    // 世界坐标圆（用于手雷爆炸范围提示 / 爆炸特效）
    void DrawCircleOutline(float worldX, float worldY, float radius,
                           Uint8 r, Uint8 g, Uint8 b, Uint8 a, int segments = 48);
    void DrawCircleFilled(float worldX, float worldY, float radius,
                          Uint8 r, Uint8 g, Uint8 b, Uint8 a, int segments = 40);
    // 目标物标记：包点区域、已安装的 C4（timeSec 用于呼吸动画）
    void DrawObjectiveMarkers(float timeSec);
    void DrawCrosshair(float cx, float cy,
                       Uint8 r = 255, Uint8 g = 255, Uint8 b = 255, Uint8 a = 200,
                       float thickness = 1.5f, bool centerDot = true,
                       float length = 12.0f, float gap = 3.0f);

    // 雷达（左上角 HUD + 中心全屏覆盖 — Tab）
    // 雷达上的一个标记（世界坐标 + 颜色）
    struct RadarDot {
        enum class Shape { Circle, Carrier, DroppedBomb, TacticalPing, Enemy };
        float x = 0.0f, y = 0.0f;
        Uint8 r = 255, g = 255, b = 255, alpha = 255;
        Shape shape = Shape::Circle;
    };
    // C4 携带者后背的贴图（取代旧的黄色菱形标记）。angle 用于让背包随人物朝向转动。
    void DrawBackpackC4(float worldX, float worldY, float size, float aimAngle, float timeSec, Uint8 alpha = 255);

    void SetConeAngleDeg(float angle) { vis_.SetConeAngleDeg(angle); }
    void DrawAimLine(float playerX, float playerY, float angle,
                     const AimLineStyle& style = AimLineStyle{}, float uiScale = 1.0f, float blur = 0.0f);
    void DrawAimLinePreview(const AimLineStyle& style, float width, float height);
    void DrawRadarHUD(float playerX, float playerY, float playerAngle,
                      const std::vector<RadarDot>& dots,
                      float mapW, float mapH,
                      bool playerCentered, bool rotateWithPlayer,
                      bool blendBg, int bgAlpha,
                      int hudSize, float mapZoom,
                      bool showCenterRadar,
                      int viewW, int viewH, bool fullMap = false, SDL_Texture* previewMap = nullptr);

    // 计分板（屏幕顶端正中）
    void DrawScoreboard(int total, int kills, int deaths, int viewW = 800, int viewH = 600);

    // 右下角武器栏
    void DrawWeaponStatus(int weaponId, int ammo, int magazine,
                          int viewW = 800, int viewH = 600);

    // 视野遮罩（单观察者：玩家本人 / 跟随观战 / C4 观战）
    void DrawVisionFog(float playerX, float playerY, float aimAngle);
    // 视野遮罩（多观察者并集：观战自由视角 = 存活队友视锥并集）。
    // 与单观察者版本共用同一套像素循环，逐像素取并集最大值，软边/雾色完全一致。
    void DrawVisionFogUnion(const VisibilityQuery::Observer* observers, std::size_t count,
                            const std::vector<SmokeField::Volume>& smoke = {}, bool restrictToSharedVision = false);

    // Continuous procedural fire, clipped to the active simulation cells.
    void DrawFireCells(const std::vector<Vec2>& cells,float x,float y,float radius,float age,float life,float seed, WeaponId weapon = WeaponId::GrenadeMolotov);
    void DrawFlashOverlay(Uint8 alpha, bool dim = false);

    // 命中反馈（屏幕坐标，X 形准星）与受伤红色边缘
    void DrawHitMarker(float screenX, float screenY, float scale, Uint8 alpha, SDL_Color color = {255, 255, 255, 255});
    void DrawDamageVignette(Uint8 alpha);

    // 契约 v1.2：迷雾透明度（0..100%）。只改视觉 alpha，不改可见性判定，
    // 也不影响烟雾弹/火区等独立表现（它们各有自己的贴图与 alpha）。
    void SetFogOpacityPct(int pct);
    int  FogOpacityPct() const { return fogOpacityPct_; }
    int  EffectiveFogAlpha() const;   // 供 HUD/测试查询当前实际雾 alpha（0..255）

    // 视线检查（供 CS2DGame 使用）
    bool HasLineOfSight(float fromX, float fromY, float toX, float toY) const;

    // ---- 玩家视野可见度（唯一来源，遮罩与敌人剔除共用） ----
    // 返回 [0,1]：距离因子(VISION_RADIUS, VISION_SOFT_EDGE 软边)
    //          × 扇形因子(VISION_CONE_DEG 总角, VISION_ANGLE_SOFT 软边)
    //          × 视线遮挡，三者取最小。0 表示完全不可见。
    float ComputeVisibility(float playerX, float playerY, float aimAngle,
                            float targetX, float targetY) const;

    // 目标是否落在玩家视野内（ComputeVisibility > 0）
    bool IsVisibleToPlayer(float playerX, float playerY, float aimAngle,
                           float targetX, float targetY) const {
        return ComputeVisibility(playerX, playerY, aimAngle, targetX, targetY) > 0.0f;
    }

    // 目标是否落在任一观察者视野内（观战自由视角的队友视锥并集）
    bool IsVisibleToAnyObserver(const VisibilityQuery::Observer* observers, std::size_t count,
                                float targetX, float targetY) const {
        return vis_.IsVisibleToAnyObserver(observers, count, targetX, targetY);
    }

    int GetViewW() const { return viewW_; }
    int GetViewH() const { return viewH_; }
    bool CameraSettled() const { return cameraSettled_; }
    void FreezeCamera(bool frozen) { cameraFrozen_ = frozen; }
    float LastFogMilliseconds() const { return lastFogMs_; }
    void SetFrameDelta(float dt) { frameDelta_ = std::clamp(dt, 0.0f, 0.1f); }
    float GetCameraX() const { return cameraX_; }
    float GetCameraY() const { return cameraY_; }
    float GetZoom()   const { return zoom_; }
    float GetVisionRadius() const { return visionRadius_; }
    void  SetZoom(float z) { zoom_ = z; }
    // 选阵营/地图总览：直接指定世界中心与缩放，不经过玩家视野拟合。
    void  SetPreviewCamera(float centerX, float centerY, float zoom,
                           bool clampToMap = true);
    void  SetViewportSize(int w, int h);   // 全屏 FOV 自适应后重建视野纹理

private:
    struct VisibilityRows {
        std::vector<std::int8_t> pixels;
        std::vector<std::uint32_t> rowVersions;
        std::uint32_t version = 0;
        int width = 0;
        int height = 0;
        void Reset(int w, int h);
        std::int8_t* Row(int y, int w);
    };
    std::function<bool(float,float)> visibilityFilter_;
    VisibilityLayer visibilityLayer_ = VisibilityLayer::World;
    std::array<VisibilityRows, static_cast<size_t>(VisibilityLayer::Count)> visibilityRows_;
    std::vector<SDL_Vertex> maskedVertices_;
    std::vector<int> maskedIndices_;
    std::vector<Uint8> fireCovered_;
    bool kitLoadAttempted_ = false;
    bool cameraSettled_ = true;
    float frameDelta_ = 0.0f;
    float lastFogMs_ = 0.0f;
    bool cameraFrozen_ = false;
    bool cameraInitialized_ = false;
    friend struct MapPerimeterReview;
    friend struct SpriteAssetReview;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* scopeSceneTex_ = nullptr;
    SDL_Texture* scopeReturnTarget_ = nullptr;
    SDL_Rect scopeReturnViewport_{}, scopeReturnClip_{};
    SDL_FPoint scopeReturnScale_{1.0f,1.0f};
    bool scopeReturnClipped_ = false;
    int scopeSceneW_ = 0, scopeSceneH_ = 0;
    std::array<float, 3> scopeMainCamera_{};
    float scopeMainFogMs_ = 0;
    const CS2DWorld* world_ = nullptr;
    std::string mapDir_;

    SDL_FPoint appliedShake_{};
    float cameraX_ = 0.0f;
    float cameraY_ = 0.0f;
    float zoom_    = 6.0f;   // 镜头缩放（6px 命中盒 → 屏上约 36px）
    // 玩家视野半径：随视口/缩放动态更新，覆盖屏幕边缘但不超过上限。
    float visionRadius_ = Tuning::VisionRadius;
    static constexpr float MAX_PLAYER_VISION_RADIUS = 640.0f;
    // 视线/视野几何的唯一实现（不再依赖 SDL）：渲染器只同步参数，判定在 VisibilityQuery
    VisibilityQuery vis_;

    int viewW_ = 800;        // 逻辑视口尺寸（供 tile 剔除与视野纹理重建）
    int viewH_ = 600;

    // ========= 背景 & tileset =========
    int effectsQuality_ = 0;
    SDL_Texture *shadeTex_ = nullptr;
    bool shadeAttempted_ = false;
    void BakeShade();
    void CastShadow(SDL_Texture *, const SDL_Rect *, SDL_FRect, float, Uint8);
    void MuzzleLight(float x, float y, float angle, float strength);
    SDL_Texture* backgroundTex_ = nullptr;
    SDL_Texture* perimeterTex_ = nullptr;
    SDL_Texture* perimeterGroundTex_ = nullptr;
    SDL_FRect perimeterWorldRect_{};
    float perimeterTileW_ = 0.0f;
    float perimeterTileH_ = 0.0f;
    SDL_Color perimeterColor_{72, 68, 58, 255};
    bool perimeterDust_ = false;

    struct TilesetTexture {
        SDL_Texture* texture  = nullptr;
        int          tileW     = 32;
        int          tileH     = 32;
        int          columns   = 0;
        int          firstGid  = 0;
    };
    std::vector<TilesetTexture> tilesetTextures_;

    bool FindTileSrc(int gid, SDL_Texture*& outTex, SDL_Rect& outSrc) const;
    SDL_Texture* LoadTexture(const std::string& filename);
    int  failedLoads_ = 0;   // 本次 SetWorld 期间加载失败的贴图数（启动期素材审计用）
    void DrawTileLayer(const std::vector<int>& data, int layerWidth, int layerHeight);
    void DrawImageBackground();
    void LoadPerimeter(const std::string& imagePath, SDL_Surface* background);
    void DrawPerimeterGround();
    void DrawPerimeterDust();
    void DrawTileFallback(int gid, const SDL_Rect& dst) const;

    // ========= 精灵系统 =========
    Operators::Art rig_;
    SpriteSheetDef playerSheet_{};
    SpriteSheetDef outlineSheet_{};

    // 武器贴图 / 图标（索引 = WeaponId）
    std::vector<SDL_Texture*> weaponSprites_;
    std::vector<SDL_Texture*> weaponIcons_;
    std::array<SDL_Texture*, Knives::count> knifeSprites_{};

    SDL_Texture* bulletTex_ = nullptr;
    SDL_Texture* smokeTex_  = nullptr;   // 程序生成的柔和烟雾贴图（fBm 噪声）
    void CreateSmokeTexture();

    // 雷达底图：把地图背景（或碰撞网格）一次性烘焙成纹理，避免每帧逐像素采样
    SDL_Texture* kitTexture_ = nullptr;
    // 4 槽位火区纹理池：多燃烧弹并存时各自保帧并按 30Hz 节流重烘，避免频繁 LockTexture 打断合批
    struct FireTexSlot {
        SDL_Texture* tex = nullptr;
        float seed = -1.0f;
        float x = 0.0f;
        float y = 0.0f;
        float lastAge = -10.0f;
        std::uint64_t maskHash = 0;
        std::uint64_t lastUsedFrame = 0;
        bool valid = false;
    };
    std::array<FireTexSlot, 4> firePool_{};
    std::uint64_t fireFrameCounter_ = 0;
    SDL_Texture* radarMapTex_ = nullptr;
    std::array<SDL_Texture*, 2> radarFrameTex_{};
    std::array<int, 2> radarFrameSize_{};
    SDL_FRect radarWorldRect_{};
    void BuildRadarTexture();

    void DrawWeaponForCharacter(float cx, float cy, float size, float aimAngle,
                                int weaponSlot, int weaponId, Presentation::ShotFeedback shot, const Presentation::WeaponPose& pose, Uint8 alpha, float forwardGrip, float rightGrip, int knifeModel, const Skin::Ref& skin);
    Skin::Cache skins_;
    void DrawMuzzleFlash(float mx, float my, float aimAngle, float flash, Uint8 alpha);

    // ========= 视野遮罩 =========
    static constexpr int VISION_MASK_SCALE = 4;
    // 几何参数统一在 Tuning.hpp（玩家与 BOT 共用），此处只留别名以便阅读
    static constexpr float VISION_RADIUS     = Tuning::VisionRadius;
    static constexpr float VISION_SOFT_EDGE  = Tuning::VisionSoftEdge;
    static constexpr float VISION_CONE_DEG   = Tuning::VisionConeDeg;
    static constexpr float VISION_ANGLE_SOFT = Tuning::VisionAngleSoftDeg;
    static constexpr Uint8 VISION_FOG_ALPHA  = 160;     // 不可见区半透明上限
    static constexpr Uint8 VISION_FOG_R      = 200;     // 浅灰遮罩颜色
    static constexpr Uint8 VISION_FOG_G      = 200;
    static constexpr Uint8 VISION_FOG_B      = 200;

    SDL_Texture*      visionTex_ = nullptr;
    std::vector<Uint8> visionPixels_;
    std::vector<VisibilityQuery::Observer> cachedFogObservers_;
    std::array<float, 6> cachedFogView_{};
    std::uint64_t cachedFogSmokeSig_ = 0;
    bool cachedFogHadSmoke_ = false;
    int maskW_ = 0;
    int maskH_ = 0;

    // 开镜圆形可见区（契约 v1.1）：active 时 ComputeVisibility 改用圆形规则

    // 迷雾透明度设置（契约 v1.2）：只缩放雾的 alpha，不改可见性
    int   fogOpacityPct_ = 100;

    void CreateVisionTexture();   // 创建/重建视野 streaming 纹理

};
