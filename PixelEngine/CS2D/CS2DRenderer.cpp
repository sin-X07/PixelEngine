#include "CS2DRenderer.hpp"
#include "BattlefieldVfx.hpp"
#include "EnvironmentAudio.hpp"
#include "Visibility/BodyGeometry.hpp"
#include "../Graphics/TeamVisualStyle.hpp"
#include "../Graphics/UiScale.hpp"
#include "../Core/PathUtils.hpp"
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <iostream>
#include <array>
#include <filesystem>
#include <future>

namespace {
// ---- 程序化烟雾噪声（value noise + fBm），用于生成柔和的烟雾贴图 ----
float SmokeHash(int x, int y) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u +
                 static_cast<uint32_t>(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return static_cast<float>(h & 0x00FFFFFFu) / 16777215.0f;
}

float SmokeSmooth(float t) { return t * t * (3.0f - 2.0f * t); }

float SmokeNoise(float x, float y) {
    const int xi = static_cast<int>(std::floor(x));
    const int yi = static_cast<int>(std::floor(y));
    const float fx = x - static_cast<float>(xi);
    const float fy = y - static_cast<float>(yi);
    const float a = SmokeHash(xi, yi);
    const float b = SmokeHash(xi + 1, yi);
    const float c = SmokeHash(xi, yi + 1);
    const float d = SmokeHash(xi + 1, yi + 1);
    const float u = SmokeSmooth(fx);
    const float v = SmokeSmooth(fy);
    const float ab = a + (b - a) * u;
    const float cd = c + (d - c) * u;
    return ab + (cd - ab) * v;
}

float SmokeFbm(float x, float y) {
    float total = 0.0f, amp = 0.55f, freq = 1.0f;
    for (int i = 0; i < 4; ++i) {
        total += SmokeNoise(x * freq, y * freq) * amp;
        freq *= 2.07f;
        amp *= 0.5f;
    }
    return total;
}
} // namespace

// ============================================================================
// 初始化 / 清理
// ============================================================================

bool CS2DRenderer::Initialize(SDL_Renderer* ren, const std::string& mapDir, int viewW, int viewH) {
    renderer_ = ren;
    mapDir_   = mapDir;
    viewW_    = viewW;
    viewH_    = viewH;
    zoom_     = 3.0f;   // 初始镜头缩放，随后由视野与视口计算。
    const std::string absDir = PathUtils::ResolveAppPath(mapDir);
    if (std::filesystem::exists(absDir)) {
        mapDir_ = absDir;
    }
    std::cout << "[CS2DRenderer] 地图目录: " << mapDir_ << std::endl;

    CreateVisionTexture();
    return true;
}

void CS2DRenderer::CreateVisionTexture() {
    // 先销毁旧纹理，避免重复创建泄漏
    if (visionTex_) {
        SDL_DestroyTexture(visionTex_);
        visionTex_ = nullptr;
    }
    visionPixels_.clear();
    cachedFogObservers_.clear();

    if (!renderer_ || viewW_ <= 0 || viewH_ <= 0) return;

    maskW_ = std::max(1, viewW_ / VISION_MASK_SCALE);
    maskH_ = std::max(1, viewH_ / VISION_MASK_SCALE);
    visionTex_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32,
                                   SDL_TEXTUREACCESS_STREAMING, maskW_, maskH_);
    if (visionTex_) {
        SDL_SetTextureBlendMode(visionTex_, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(visionTex_, SDL_ScaleModeLinear);
        visionPixels_.resize(static_cast<size_t>(maskW_) * maskH_ * 4);
    } else {
        std::cerr << "[CS2DRenderer] 视野纹理创建失败: " << SDL_GetError() << std::endl;
    }
}

void CS2DRenderer::SetViewportSize(int w, int h) {
    if (w == viewW_ && h == viewH_) return;
    viewW_ = w;
    viewH_ = h;
    CreateVisionTexture();
    for (auto& rows : visibilityRows_) {
        if (!rows.pixels.empty() || visibilityFilter_) {
            rows.Reset(w, h);
        }
    }
}

void CS2DRenderer::DrawDroppedKit(float x, float y) {
    if (!kitTexture_ && !kitLoadAttempted_) {
        kitLoadAttempted_ = true;
        kitTexture_ = IMG_LoadTexture(renderer_, PathUtils::ResolveProjectFile("assets/cs2d/sprites/defuse_kit_d.png").c_str());
    }
    if (!kitTexture_) return;
    const float size=8*zoom_;
    SDL_FRect target{(x-cameraX_)*zoom_-size/2,(y-cameraY_)*zoom_-size/2,size,size};
    MaskedCopy(kitTexture_,nullptr,target,0);
}

void CS2DRenderer::Clean() {
    rig_.clear();
    skins_.clear();
    if (scopeSceneTex_) SDL_DestroyTexture(scopeSceneTex_);
    scopeSceneTex_ = nullptr;
    scopeReturnTarget_ = nullptr;
    if (kitTexture_) { SDL_DestroyTexture(kitTexture_); kitTexture_=nullptr; }
    kitLoadAttempted_ = false;
    for (auto& slot : firePool_) {
        if (slot.tex) { SDL_DestroyTexture(slot.tex); slot.tex = nullptr; }
        slot.valid = false;
    }
    if (radarMapTex_) { SDL_DestroyTexture(radarMapTex_); radarMapTex_ = nullptr; }
    for (auto*& texture : radarFrameTex_) {
        if (texture) SDL_DestroyTexture(texture);
        texture = nullptr;
    }
    radarFrameSize_.fill(0);
    if (shadeTex_) {
        SDL_DestroyTexture(shadeTex_);
        shadeTex_ = nullptr;
    }
    shadeAttempted_ = false;
    effectsQuality_ = 0;
    if (backgroundTex_) { SDL_DestroyTexture(backgroundTex_); backgroundTex_ = nullptr; }
    if (perimeterTex_) { SDL_DestroyTexture(perimeterTex_); perimeterTex_ = nullptr; }
    if (perimeterGroundTex_) { SDL_DestroyTexture(perimeterGroundTex_); perimeterGroundTex_ = nullptr; }
    perimeterWorldRect_ = {};
    perimeterTileW_ = perimeterTileH_ = 0.0f;
    perimeterColor_ = {72, 68, 58, 255};
    perimeterDust_ = false;
    for (auto& tt : tilesetTextures_) {
        if (tt.texture) { SDL_DestroyTexture(tt.texture); tt.texture = nullptr; }
    }
    tilesetTextures_.clear();

    if (playerSheet_.tex)  { SDL_DestroyTexture(playerSheet_.tex);  playerSheet_.tex = nullptr; }
    if (outlineSheet_.tex) { SDL_DestroyTexture(outlineSheet_.tex); outlineSheet_.tex = nullptr; }

    for (auto*& t : weaponSprites_) { if (t) { SDL_DestroyTexture(t); t = nullptr; } }
    for (auto*& t : weaponIcons_)   { if (t) { SDL_DestroyTexture(t); t = nullptr; } }
    weaponSprites_.clear();
    weaponIcons_.clear();
    for (auto*& tex : knifeSprites_) {
        if (tex) SDL_DestroyTexture(tex);
        tex = nullptr;
    }

    if (bulletTex_) { SDL_DestroyTexture(bulletTex_); bulletTex_ = nullptr; }
    if (smokeTex_)  { SDL_DestroyTexture(smokeTex_);  smokeTex_  = nullptr; }

    if (visionTex_) { SDL_DestroyTexture(visionTex_); visionTex_ = nullptr; }
    visionPixels_.clear();
    cachedFogObservers_.clear();
    SetVisibilityFilter({});

    world_ = nullptr;
}

// ============================================================================
// 资源加载
// ============================================================================

void CS2DRenderer::SetWorld(const CS2DWorld* world, bool radarOnly,
                            const MatchLoading::Progress& progress) {
    ResetCamera();
    Clean();
    world_ = world;
    vis_.SetWorld(world);
    vis_.SetDistanceLimited(false);
    failedLoads_ = 0;
    if (!world_ || !renderer_) return;

    // ---- 加载背景图片 ----
    if (world_->HasBackgroundImage()) {
        const std::string& imgRel = world_->GetBackgroundImagePath();
        std::string imgPath;
        if (imgRel.find(":/") != std::string::npos || (!imgRel.empty() && imgRel[0] == '/')) {
            imgPath = imgRel;
        } else {
            imgPath = mapDir_ + "/" + imgRel;
        }

        // 地图可能引用工程外的图片（例如 ../../prev_assets/x.jpg）：
        // 主路径不存在时直接走 tilesets 回退，避免误报缺失
        if (!std::filesystem::exists(PathUtils::ResolveAppPath(imgPath))) {
            const size_t slash = imgRel.find_last_of("/\\");
            const std::string base = (slash == std::string::npos) ? imgRel
                                                                 : imgRel.substr(slash + 1);
            const std::string alt = mapDir_ + "/../tilesets/" + base;
            if (std::filesystem::exists(PathUtils::ResolveAppPath(alt))) {
                imgPath = alt;
                std::cout << "[CS2DRenderer] 背景图回退到 tilesets/" << base << std::endl;
            }
        }

        // Decode the large map only once: share the CPU surface with the
        // perimeter colour sampler instead of decoding the PNG again.
        const std::string resolved = PathUtils::ResolveAppPath(imgPath);
        SDL_Surface* background = nullptr;
        if (progress) {
            // Decode pixels off-thread. All SDL renderer and ImGui calls stay on the main thread.
            auto pixels = std::async(std::launch::async, [resolved] { return IMG_Load(resolved.c_str()); });
            while (pixels.wait_for(std::chrono::milliseconds(16)) == std::future_status::timeout)
                progress(MatchLoading::Step::Background);
            background = pixels.get();
        } else {
            background = IMG_Load(resolved.c_str());
        }
        if (background) backgroundTex_ = SDL_CreateTextureFromSurface(renderer_, background);
        if (backgroundTex_) {
            SDL_SetTextureBlendMode(backgroundTex_, SDL_BLENDMODE_BLEND);
            std::cout << "[CS2DRenderer] 背景图加载成功: " << imgRel << std::endl;
            LoadPerimeter(imgPath, background);
        } else {
            ++failedLoads_;
            std::cerr << "[Asset] 地图背景加载失败: " << imgPath << std::endl;
        }
        if (background) SDL_FreeSurface(background);
    }

    if (radarOnly) {
        BuildRadarTexture();
        for (auto** texture : {&backgroundTex_, &perimeterTex_, &perimeterGroundTex_}) {
            if (*texture) SDL_DestroyTexture(*texture);
            *texture = nullptr;
        }
        return;
    }

    MatchLoading::Report(progress, MatchLoading::Step::Sprites);
    // ---- 加载 tileset 贴图 ----
    if (world_->GetMapData()) {
        const auto& data = *world_->GetMapData();
        for (const auto& ts : data.tilesets) {
            if (ts.imagePath.empty()) continue;
            std::string imgPath;
            if (ts.imagePath.find(":/") != std::string::npos ||
                (ts.imagePath.size() >= 2 && ts.imagePath[0] == '/')) {
                imgPath = ts.imagePath;
            } else {
                imgPath = mapDir_ + "/" + ts.imagePath;
            }
            SDL_Texture* tex = LoadTexture(imgPath);
            if (tex) {
                TilesetTexture tt;
                tt.texture  = tex;
                tt.tileW    = ts.tileWidth;
                tt.tileH    = ts.tileHeight;
                tt.columns  = ts.columns > 0 ? ts.columns : 1;
                tt.firstGid = ts.firstGid;
                tilesetTextures_.push_back(tt);
                std::cout << "[CS2DRenderer] 加载 tileset: " << ts.name
                          << " (" << ts.tileWidth << "x" << ts.tileHeight
                          << ", col=" << tt.columns << ")" << std::endl;
            }
        }
    }

    if(renderer_ && (!rig_.load(0) || !rig_.load(1)))++failedLoads_;
    playerSheet_.tex = LoadTexture(mapDir_ + "/../sprites/player_sheet.png");
    outlineSheet_.tex = LoadTexture(mapDir_ + "/../sprites/player_sheet_outline.png");

    // ---- 武器贴图 / 图标（来自 WeaponDB，索引 = WeaponId）----
    const int wcount = static_cast<int>(WeaponId::Count);
    weaponSprites_.assign(wcount, nullptr);
    weaponIcons_.assign(wcount, nullptr);
    for (int i = 1; i < wcount; ++i) {
        const WeaponDef& def = WeaponDB::Get(static_cast<WeaponId>(i));
        if (def.spritePath) {
            weaponSprites_[i] = LoadTexture(std::string("assets/") + def.spritePath);
        }
        if (def.iconPath) {
            weaponIcons_[i] = LoadTexture(std::string("assets/") + def.iconPath);
        }
    }

    for (int i = 1; i < Knives::count; ++i) {
        auto& tex = knifeSprites_[i];
        tex = LoadTexture("assets/" + Knives::Get(i).Held());
        if (tex) SDL_SetTextureScaleMode(tex, SDL_ScaleModeLinear);
    }
    bulletTex_ = LoadTexture("assets/cs2d/sprites/bullet.png");
    CreateSmokeTexture();

    MatchLoading::Report(progress, MatchLoading::Step::Radar);
    BuildRadarTexture();   // 用地图内容烘焙雷达底图

    // 武器素材加载汇总
    int wOk = 0, wFail = 0;
    for (int i = 1; i < wcount; ++i) {
        if (weaponSprites_[i]) ++wOk; else ++wFail;
    }
    std::cout << "[CS2DRenderer] 角色合表: " << (playerSheet_.tex ? "OK" : "FAIL")
              << " | 描边 " << (outlineSheet_.tex ? "OK" : "FAIL")
              << " | 武器贴图 " << wOk << "/" << (wOk + wFail)
              << " | Bullet=" << (bulletTex_ ? "OK" : "FAIL") << std::endl;

    if (failedLoads_ > 0) {
        std::cerr << "[Asset] 贴图缺失 " << failedLoads_
                  << " 项，请参照 tools/ASSET_SPEC.md 补齐" << std::endl;
    }

    // Clean() 已销毁视野纹理，此处重建（修复视野雾失效 bug）
    CreateVisionTexture();
}

SDL_Texture* CS2DRenderer::LoadTexture(const std::string& filename) {
    const std::string resolved = PathUtils::ResolveAppPath(filename);
    SDL_Texture* tex = IMG_LoadTexture(renderer_, resolved.c_str());
    if (!tex) {
        ++failedLoads_;
        std::cerr << "  [Sprite] 缺失: " << filename << std::endl;
    } else {
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    }
    return tex;
}

bool CS2DRenderer::FindTileSrc(int gid, SDL_Texture*& outTex, SDL_Rect& outSrc) const {
    if (gid <= 0 || tilesetTextures_.empty()) return false;
    const TilesetTexture* found = nullptr;
    for (size_t i = tilesetTextures_.size(); i > 0; --i) {
        if (tilesetTextures_[i - 1].firstGid <= gid) {
            found = &tilesetTextures_[i - 1];
            break;
        }
    }
    if (!found || !found->texture) return false;
    const int localId = gid - found->firstGid;
    const int col = localId % found->columns;
    const int row = localId / found->columns;
    outSrc.x = col * found->tileW;
    outSrc.y = row * found->tileH;
    outSrc.w = found->tileW;
    outSrc.h = found->tileH;
    outTex = found->texture;
    return true;
}

// ============================================================================
// 相机
// ============================================================================

void CS2DRenderer::UpdateCamera(float playerCenterX, float playerCenterY,
                                int viewportW, int viewportH, float zoomMultiplier) {
    if (!world_ || cameraFrozen_) return;

    // 视野是半径 VISION_RADIUS 的圆：先按「整圆刚好装进较窄的那一屏边」算 fit，
    // 再整体放大 15% —— 画面更近、角色更大；四角雾边被裁掉属预期。
    // 公式已抽到 VisibilityQuery，无头仿真用同一个函数算半径，保证判定一致。
    const float baseZoom = VisibilityQuery::BaseZoomForViewport(viewportW, viewportH);

    // 主场景距离档只乘一次，GetZoom() 返回最终世界到屏幕比例。
    zoomMultiplier = std::clamp(zoomMultiplier, 0.25f, 4.0f);
    zoom_ = baseZoom * zoomMultiplier;

    const float viewW = static_cast<float>(viewportW) / zoom_;
    const float viewH = static_cast<float>(viewportH) / zoom_;

    // 视野半径跟随主场景距离档，独立镜内放大沿用主场景可见性。
    visionRadius_ = VisibilityQuery::RadiusForViewport(viewportW, viewportH, baseZoom) / zoomMultiplier;
    vis_.SetVisionRadius(visionRadius_);

    float totalW = world_->GetMapPixelW();
    float totalH = world_->GetMapPixelH();
    if (world_->HasBackgroundImage()) {
        totalW = std::max(totalW, world_->GetImageW());
        totalH = std::max(totalH, world_->GetImageH());
    }

    // 允许镜头越界至多一个视野半径：这样即便贴着地图边缘，
    // 玩家仍在屏幕中心附近，整圆也不会被屏幕裁掉
    const float loX = -VISION_RADIUS;
    const float hiX = std::max(loX, totalW - viewW + VISION_RADIUS);
    const float loY = -VISION_RADIUS;
    const float hiY = std::max(loY, totalH - viewH + VISION_RADIUS);

    const float targetX = std::clamp(playerCenterX - viewW * 0.5f, loX, hiX);
    const float targetY = std::clamp(playerCenterY - viewH * 0.5f, loY, hiY);
    const float blend = cameraInitialized_ && frameDelta_ > 0.0f
        ? 1.0f - std::exp(-Tuning::CameraSmoothRate * frameDelta_) : 1.0f;
    cameraX_ -= appliedShake_.x;
    cameraY_ -= appliedShake_.y;
    appliedShake_ = {};
    cameraX_ += (targetX - cameraX_) * blend;
    cameraY_ += (targetY - cameraY_) * blend;
    cameraSettled_ = std::hypot(targetX - cameraX_, targetY - cameraY_) * zoom_ <= Tuning::CameraSettlePixels;
    cameraInitialized_ = true;
}

// Solve framing before applying the camera transform. Zoom preserves the visible aim point.
void CS2DRenderer::UpdatePlayerCamera(float playerX, float playerY, float actorRadius,
                                      float aimX, float aimY, int viewportW, int viewportH,
                                      float zoomMultiplier, float lensRadius, SDL_FPoint shake) {
    if (!world_ || cameraFrozen_) return;
    const float baseZoom = VisibilityQuery::BaseZoomForViewport(viewportW, viewportH);
    constexpr float safe = 12.0f;
    const float availableX = std::max(1.0f, viewportW - safe * 2 - lensRadius);
    const float availableY = std::max(1.0f, viewportH - safe * 2 - lensRadius);
    const float fitZoom = std::min(availableX / (std::abs(aimX-playerX)+actorRadius),
                                   availableY / (std::abs(aimY-playerY)+actorRadius));
    const float targetZoom = std::max(.001f, std::min(baseZoom * zoomMultiplier, fitZoom));
    const float blend = cameraInitialized_ && frameDelta_ > 0
        ? 1.0f - std::exp(-Tuning::CameraSmoothRate * frameDelta_) : 1.0f;
    // Keep the previous frame's visual kick out of the camera smoothing history.
    const float screenAimX = (aimX - cameraX_ + appliedShake_.x) * zoom_;
    const float screenAimY = (aimY - cameraY_ + appliedShake_.y) * zoom_;
    const float nextZoom = std::min(fitZoom, zoom_ + (targetZoom-zoom_) * blend);
    const float viewWidth = viewportW / nextZoom, viewHeight = viewportH / nextZoom;
    bool positionSettled = true;
    auto axis = [&](float actor, float aim, float extent, float worldExtent, float previousScreen, float recoil, float& applied) {
        const float actorLo = actor + actorRadius - extent + safe / nextZoom;
        const float actorHi = actor - actorRadius - safe / nextZoom;
        const float aimLo = aim - extent + (lensRadius+safe) / nextZoom;
        const float aimHi = aim - (lensRadius+safe) / nextZoom;
        const float lo = std::max(actorLo, aimLo), hi = std::min(actorHi, aimHi);
        const float desiredCenter = actor + (aim-actor) * Tuning::CameraLookShift;
        const float mapLo = -Tuning::VisionRadius;
        const float mapHi = std::max(mapLo, worldExtent-extent+Tuning::VisionRadius);
        const float desired = std::clamp(desiredCenter-extent*.5f,mapLo,mapHi);
        const float target = std::clamp(desired,std::min(lo,hi),std::max(lo,hi));
        const float targetScreen = (aim-target)*nextZoom;
        const float screen = previousScreen + (targetScreen-previousScreen)*blend;
        const float base = std::clamp(aim - screen / nextZoom, std::min(lo,hi), std::max(lo,hi));
        const float finalPosition = std::clamp(base + recoil, std::min(lo,hi), std::max(lo,hi));
        applied = finalPosition - base;
        positionSettled = positionSettled && std::abs(finalPosition-target)*nextZoom <= Tuning::CameraSettlePixels;
        return finalPosition;
    };
    cameraX_ = axis(playerX,aimX,viewWidth,std::max(world_->GetMapPixelW(),world_->GetImageW()),screenAimX,shake.x,appliedShake_.x);
    cameraY_ = axis(playerY,aimY,viewHeight,std::max(world_->GetMapPixelH(),world_->GetImageH()),screenAimY,shake.y,appliedShake_.y);
    zoom_ = nextZoom;
    visionRadius_ = VisibilityQuery::RadiusForViewport(viewportW,viewportH,baseZoom) / zoomMultiplier;
    vis_.SetVisionRadius(visionRadius_);
    cameraSettled_ = positionSettled && std::abs(zoom_-targetZoom) < .001f;
    cameraInitialized_ = true;
}

bool CS2DRenderer::BeginScopeScene(float aimX, float aimY, float centerX, float centerY,
                                  float magnification) {
    if (!renderer_) return false;
    if (!scopeSceneTex_ || scopeSceneW_ != viewW_ || scopeSceneH_ != viewH_) {
        if (scopeSceneTex_) SDL_DestroyTexture(scopeSceneTex_);
        scopeSceneTex_ = SDL_CreateTexture(renderer_,SDL_PIXELFORMAT_RGBA8888,
                                            SDL_TEXTUREACCESS_TARGET,viewW_,viewH_);
        scopeSceneW_ = viewW_;
        scopeSceneH_ = viewH_;
        if (!scopeSceneTex_) return false;
        SDL_SetTextureBlendMode(scopeSceneTex_,SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(scopeSceneTex_,SDL_ScaleModeLinear);
    }
    scopeReturnTarget_ = SDL_GetRenderTarget(renderer_);
    SDL_RenderGetViewport(renderer_,&scopeReturnViewport_);
    SDL_RenderGetClipRect(renderer_,&scopeReturnClip_);
    scopeReturnClipped_ = SDL_RenderIsClipEnabled(renderer_);
    SDL_RenderGetScale(renderer_,&scopeReturnScale_.x,&scopeReturnScale_.y);
    if (SDL_SetRenderTarget(renderer_,scopeSceneTex_) != 0) return false;
    SDL_RenderSetScale(renderer_,1.0f,1.0f);
    SDL_RenderSetViewport(renderer_,nullptr);
    SDL_RenderSetClipRect(renderer_,nullptr);
    scopeMainCamera_ = {cameraX_,cameraY_,zoom_};
    scopeMainFogMs_ = lastFogMs_;
    zoom_ *= magnification;
    cameraX_ = aimX-centerX/zoom_;
    cameraY_ = aimY-centerY/zoom_;
    SDL_SetRenderDrawColor(renderer_,18,26,36,255);
    SDL_RenderClear(renderer_);
    return true;
}

void CS2DRenderer::EndScopeScene() {
    SDL_SetRenderTarget(renderer_,scopeReturnTarget_);
    SDL_RenderSetScale(renderer_,scopeReturnScale_.x,scopeReturnScale_.y);
    SDL_RenderSetViewport(renderer_,&scopeReturnViewport_);
    SDL_RenderSetClipRect(renderer_,scopeReturnClipped_ ? &scopeReturnClip_ : nullptr);
    cameraX_ = scopeMainCamera_[0];
    cameraY_ = scopeMainCamera_[1];
    zoom_ = scopeMainCamera_[2];
    lastFogMs_ += scopeMainFogMs_;
}

void CS2DRenderer::DrawScopeScene(float centerX, float centerY, float radius, float alpha) {
    if (!scopeSceneTex_ || radius <= 0) return;
    constexpr int segments = 128;
    std::array<SDL_Vertex,segments+2> vertices{};
    std::array<int,segments*3> indices{};
    const SDL_Color color{255,255,255,static_cast<Uint8>(255*std::clamp(alpha,0.0f,1.0f))};
    vertices[0] = {{centerX,centerY},color,{centerX/viewW_,centerY/viewH_}};
    for (int i=0;i<=segments;++i) {
        const float angle = i * Tuning::Pi * 2 / segments;
        const float x = centerX+std::cos(angle)*radius, y = centerY+std::sin(angle)*radius;
        vertices[i+1] = {{x,y},color,{x/viewW_,y/viewH_}};
        if (i<segments) {
            indices[i*3]=0;
            indices[i*3+1]=i+1;
            indices[i*3+2]=i+2;
        }
    }
    SDL_RenderGeometry(renderer_,scopeSceneTex_,vertices.data(),vertices.size(),indices.data(),indices.size());
}

// ============================================================================
// 背景图 & tile 层
// ============================================================================

void CS2DRenderer::SetPreviewCamera(float centerX, float centerY, float zoom,
                                    bool clampToMap) {
    if (!world_) return;
    appliedShake_ = {};
    zoom_ = std::clamp(zoom, 0.05f, 10.0f);
    const float viewW = static_cast<float>(viewW_) / zoom_;
    const float viewH = static_cast<float>(viewH_) / zoom_;

    float totalW = world_->GetMapPixelW();
    float totalH = world_->GetMapPixelH();
    if (world_->HasBackgroundImage()) {
        totalW = std::max(totalW, world_->GetImageW());
        totalH = std::max(totalH, world_->GetImageH());
    }

    cameraX_ = centerX - viewW * 0.5f;
    cameraY_ = centerY - viewH * 0.5f;
    if (clampToMap) {
        if (viewW < totalW) cameraX_ = std::clamp(cameraX_, 0.0f, totalW - viewW);
        else cameraX_ = (totalW - viewW) * 0.5f;
        if (viewH < totalH) cameraY_ = std::clamp(cameraY_, 0.0f, totalH - viewH);
        else cameraY_ = (totalH - viewH) * 0.5f;
    }
}

void CS2DRenderer::LoadPerimeter(const std::string& imagePath, SDL_Surface* background) {
    const auto resolved = std::filesystem::path(PathUtils::ResolveAppPath(imagePath));
    const auto directory = resolved.parent_path().parent_path() / "perimeters";
    const std::string stem = resolved.stem().string();
    const auto scenePath = directory / (stem + "_scene.png");
    const auto groundPath = directory / (stem + "_ground.png");

    // A material-matched fallback also covers legacy maps without authored scenery.
    if (background) {
        SDL_Surface* rgb = SDL_ConvertSurfaceFormat(background, SDL_PIXELFORMAT_RGBA32, 0);
        if (rgb) {
            uint64_t red = 0, green = 0, blue = 0, count = 0;
            for (int y = 0; y < rgb->h; y += std::max(1, rgb->h / 32)) {
                const auto* row = static_cast<const Uint8*>(rgb->pixels) + y * rgb->pitch;
                for (int x = 0; x < rgb->w; x += std::max(1, rgb->w / 32)) {
                    const auto* pixel = row + x * 4;
                    if (std::max({pixel[0], pixel[1], pixel[2]}) < 24) continue;
                    red += pixel[0]; green += pixel[1]; blue += pixel[2]; ++count;
                }
            }
            if (count) perimeterColor_ = {static_cast<Uint8>(red / count),
                static_cast<Uint8>(green / count), static_cast<Uint8>(blue / count), 255};
            SDL_FreeSurface(rgb);
        }
    }

    if (!std::filesystem::exists(scenePath) || !std::filesystem::exists(groundPath)) return;
    SDL_Texture* scene = IMG_LoadTexture(renderer_, scenePath.string().c_str());
    SDL_Texture* ground = IMG_LoadTexture(renderer_, groundPath.string().c_str());
    int mapW = 0, mapH = 0, sceneW = 0, sceneH = 0, tileW = 0, tileH = 0;
    // Perimeter art is authored at map resolution. The playable background can be supersampled.
    mapW = static_cast<int>(std::lround(world_->GetImageW()));
    mapH = static_cast<int>(std::lround(world_->GetImageH()));
    const bool valid = scene && ground && mapW > 0 && mapH > 0 &&
        SDL_QueryTexture(scene, nullptr, nullptr, &sceneW, &sceneH) == 0 &&
        SDL_QueryTexture(ground, nullptr, nullptr, &tileW, &tileH) == 0 &&
        tileW > 0 && tileH > 0 && sceneW > mapW && sceneH > mapH &&
        (sceneW-mapW) % 2 == 0 && (sceneH-mapH) % 2 == 0;
    if (!valid) {
        if (scene) SDL_DestroyTexture(scene);
        if (ground) SDL_DestroyTexture(ground);
        std::cerr << "[CS2DRenderer] Invalid perimeter bundle: " << stem << std::endl;
        return;
    }
    const float scaleX = world_->GetImageW() / mapW;
    const float scaleY = world_->GetImageH() / mapH;
    perimeterWorldRect_ = {-(sceneW-mapW)*.5f*scaleX, -(sceneH-mapH)*.5f*scaleY,
                            sceneW*scaleX, sceneH*scaleY};
    perimeterTileW_ = tileW*scaleX;
    perimeterTileH_ = tileH*scaleY;
    perimeterTex_ = scene;
    perimeterGroundTex_ = ground;
    perimeterDust_ = stem == "dust_2";
    SDL_SetTextureScaleMode(scene, SDL_ScaleModeLinear);
    SDL_SetTextureScaleMode(ground, SDL_ScaleModeLinear);
    std::cout << "[CS2DRenderer] Perimeter ready: " << stem << std::endl;
}

void CS2DRenderer::DrawPerimeterGround() {
    SDL_BlendMode previousBlend;
    SDL_GetRenderDrawBlendMode(renderer_, &previousBlend);
    SDL_SetRenderDrawColor(renderer_, perimeterColor_.r, perimeterColor_.g, perimeterColor_.b, 255);
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_NONE);
    SDL_RenderFillRect(renderer_, nullptr);
    SDL_SetRenderDrawBlendMode(renderer_, previousBlend);
    if (!perimeterGroundTex_) return;
    const int firstX = static_cast<int>(std::floor(cameraX_ / perimeterTileW_));
    const int firstY = static_cast<int>(std::floor(cameraY_ / perimeterTileH_));
    const int lastX = static_cast<int>(std::ceil((cameraX_ + viewW_/zoom_) / perimeterTileW_));
    const int lastY = static_cast<int>(std::ceil((cameraY_ + viewH_/zoom_) / perimeterTileH_));
    for (int y = firstY; y < lastY; ++y) {
        for (int x = firstX; x < lastX; ++x) {
            // Quantize shared endpoints together to avoid cracks at fractional zoom.
            const int left = static_cast<int>(std::lround((x*perimeterTileW_-cameraX_)*zoom_));
            const int top = static_cast<int>(std::lround((y*perimeterTileH_-cameraY_)*zoom_));
            const int right = static_cast<int>(std::lround(((x+1)*perimeterTileW_-cameraX_)*zoom_));
            const int bottom = static_cast<int>(std::lround(((y+1)*perimeterTileH_-cameraY_)*zoom_));
            const SDL_Rect dst{left, top, right-left, bottom-top};
            SDL_RenderCopy(renderer_, perimeterGroundTex_, nullptr, &dst);
        }
    }
}

void CS2DRenderer::DrawImageBackground() {
    if (!backgroundTex_ || !world_) return;
    if (perimeterTex_) {
        const SDL_FRect dst{(perimeterWorldRect_.x-cameraX_)*zoom_,
            (perimeterWorldRect_.y-cameraY_)*zoom_, perimeterWorldRect_.w*zoom_, perimeterWorldRect_.h*zoom_};
        SDL_RenderCopyF(renderer_, perimeterTex_, nullptr, &dst);
    }
    const float viewW = world_->GetImageW();
    const float viewH = world_->GetImageH();
    const SDL_FRect dst{-cameraX_ * zoom_, -cameraY_ * zoom_, viewW * zoom_, viewH * zoom_};
    SDL_RenderCopyF(renderer_, backgroundTex_, nullptr, &dst);
}

void CS2DRenderer::DrawPerimeterDust() {
    if (!perimeterDust_ || !smokeTex_) return;
    Uint8 red, green, blue, alpha;
    SDL_GetTextureColorMod(smokeTex_, &red, &green, &blue);
    SDL_GetTextureAlphaMod(smokeTex_, &alpha);
    SDL_SetTextureColorMod(smokeTex_, 225, 204, 151);
    const double seconds = SDL_GetTicks64()/1000.0;
    const float width = world_->GetImageW();
    const float height = world_->GetImageH();
    for (int side = 0; side < 4; ++side) {
        for (int puff = 0; puff < 3; ++puff) {
            const float phase = static_cast<float>(std::fmod(seconds*.012+puff/3.0+side*.19, 1.0));
            const float drift = std::sin(phase*6.2831853f)*6;
            // Whole sprites stay beyond the source rectangle, clear of gameplay.
            const bool vertical = side < 2;
            const float x = vertical ? (side == 0 ? -80 : width+80)+drift : -80+(width+160)*phase;
            const float y = vertical ? -40+(height+80)*phase : (side == 2 ? -64 : height+64)+drift;
            const SDL_FRect dst{(x-48-cameraX_)*zoom_, (y-18-cameraY_)*zoom_, 96*zoom_, 36*zoom_};
            SDL_SetTextureAlphaMod(smokeTex_, static_cast<Uint8>(12*std::sin(phase*3.14159265f)));
            SDL_RenderCopyF(renderer_, smokeTex_, nullptr, &dst);
        }
    }
    SDL_SetTextureColorMod(smokeTex_, red, green, blue);
    SDL_SetTextureAlphaMod(smokeTex_, alpha);
}

void CS2DRenderer::DrawTileLayer(const std::vector<int>& data,
                                 int layerWidth, int layerHeight) {
    if (!world_ || data.empty()) return;
    const int tileW = world_->GetTileWidth();
    const int tileH = world_->GetTileHeight();
    const int viewW = static_cast<int>(std::ceil(static_cast<float>(viewW_) / zoom_));
    const int viewH = static_cast<int>(std::ceil(static_cast<float>(viewH_) / zoom_));
    const int colMin = std::max(0, static_cast<int>(std::floor(cameraX_ / tileW)) - 1);
    const int colMax = std::min(layerWidth  - 1, static_cast<int>(std::ceil((cameraX_ + viewW) / tileW)) + 1);
    const int rowMin = std::max(0, static_cast<int>(std::floor(cameraY_ / tileH)) - 1);
    const int rowMax = std::min(layerHeight - 1, static_cast<int>(std::ceil((cameraY_ + viewH) / tileH)) + 1);

    for (int row = rowMin; row <= rowMax; ++row) {
        for (int col = colMin; col <= colMax; ++col) {
            const int idx = row * layerWidth + col;
            if (idx < 0 || idx >= static_cast<int>(data.size())) continue;
            const int gid = data[idx];
            if (gid <= 0) continue;

            const float screenX = (col * tileW - cameraX_) * zoom_;
            const float screenY = (row * tileH - cameraY_) * zoom_;
            const float drawSizeW = tileW * zoom_;
            const float drawSizeH = tileH * zoom_;

            SDL_Texture* tex = nullptr;
            SDL_Rect src;
            if (!FindTileSrc(gid, tex, src)) {
                SDL_Rect fallbackDst = {
                    static_cast<int>(std::lround(screenX)),
                    static_cast<int>(std::lround(screenY)),
                    static_cast<int>(std::lround(drawSizeW)),
                    static_cast<int>(std::lround(drawSizeH))
                };
                DrawTileFallback(gid, fallbackDst);
                continue;
            }
            SDL_Rect dst = {
                static_cast<int>(std::lround(screenX)),
                static_cast<int>(std::lround(screenY)),
                static_cast<int>(std::lround(drawSizeW)),
                static_cast<int>(std::lround(drawSizeH))
            };
            SDL_RenderCopy(renderer_, tex, &src, &dst);
        }
    }
}

#include "Atmosphere.inc"

void CS2DRenderer::DrawWorld() {
    if (!world_) return;
    DrawPerimeterGround();
    DrawImageBackground();
    DrawPerimeterDust();
    const auto& names = world_->GetVisibleLayerNames();
    const auto& datas = world_->GetVisibleLayerData();
    auto isOverlayName = [](const std::string& name) {
        if (name.size() != 7) return false;
        static constexpr char kRef[8] = "overlay";
        for (size_t k = 0; k < 7; ++k) {
            if (std::tolower(static_cast<unsigned char>(name[k])) != kRef[k]) return false;
        }
        return true;
    };
    for (size_t i = 0; i < names.size(); ++i) {
        if (isOverlayName(names[i])) continue;
        DrawTileLayer(datas[i], world_->GetMapWidth(), world_->GetMapHeight());
    }
}

void CS2DRenderer::DrawOverlay() {
    if (!world_) return;
    const auto& names = world_->GetVisibleLayerNames();
    const auto& datas = world_->GetVisibleLayerData();
    for (size_t i = 0; i < names.size(); ++i) {
        if (names[i].size() != 7) continue;
        static constexpr char kRef[8] = "overlay";
        bool match = true;
        for (size_t k = 0; k < 7; ++k) {
            if (std::tolower(static_cast<unsigned char>(names[i][k])) != kRef[k]) { match = false; break; }
        }
        if (!match) continue;
        DrawTileLayer(datas[i], world_->GetMapWidth(), world_->GetMapHeight());
        break;
    }
}

// ============================================================================
// 角色精灵绘制（固定切片：按武器槽选取固定帧，不循环播放）
//   主武器 → 第1行第1列；副武器 → 第2行第2列；近战 → 第2行第1列
// ============================================================================

void CS2DRenderer::VisibilityRows::Reset(int w, int h) {
    width = std::max(0, w);
    height = std::max(0, h);
    pixels.resize(static_cast<size_t>(width) * height);
    rowVersions.resize(height);
    if (++version == 0) {
        std::fill(rowVersions.begin(), rowVersions.end(), 0);
        ++version;
    }
}

std::int8_t* CS2DRenderer::VisibilityRows::Row(int y, int w) {
    auto* row = pixels.data() + static_cast<size_t>(y) * w;
    if (rowVersions[y] != version) {
        std::fill_n(row, w, static_cast<std::int8_t>(-1));
        rowVersions[y] = version;
    }
    return row;
}

void CS2DRenderer::SetVisibilityFilter(std::function<bool(float,float)> filter,
                                       VisibilityLayer layer, bool reuse) {
    visibilityFilter_ = std::move(filter);
    visibilityLayer_ = layer;
    if (visibilityFilter_) {
        auto& rows = visibilityRows_[static_cast<size_t>(layer)];
        if (!reuse || rows.width != viewW_ || rows.height != viewH_) {
            rows.Reset(viewW_, viewH_);
        }
    }
}

void CS2DRenderer::MaskedCopy(SDL_Texture *texture, const SDL_Rect *source, const SDL_FRect &dst,
                              float angle) {
    if (!renderer_ || !texture || dst.w <= 0 || dst.h <= 0)
        return;
    if (!visibilityFilter_) {
        SDL_RenderCopyExF(renderer_, texture, source, &dst, angle, nullptr, SDL_FLIP_NONE);
        return;
    }
    int tw = 0, th = 0;
    if (SDL_QueryTexture(texture, nullptr, nullptr, &tw, &th) != 0 || tw <= 0 || th <= 0)
        return;
    const SDL_Rect src = source ? *source : SDL_Rect{0, 0, tw, th};
    const float rad = angle * .01745329252f, c = std::cos(rad), s = std::sin(rad);
    const float cx = dst.x + dst.w * .5f, cy = dst.y + dst.h * .5f;
    const float ex = (std::abs(c) * dst.w + std::abs(s) * dst.h) * .5f;
    const float ey = (std::abs(s) * dst.w + std::abs(c) * dst.h) * .5f;
    Uint8 red = 255, green = 255, blue = 255, alpha = 255;
    SDL_GetTextureColorMod(texture, &red, &green, &blue);
    SDL_GetTextureAlphaMod(texture, &alpha);
    auto& vertices = maskedVertices_;
    auto& indices = maskedIndices_;
    vertices.clear();
    indices.clear();
    auto uv = [&](float x, float y) {
        const float u = ((x - cx) * c + (y - cy) * s) / dst.w + .5f;
        const float v = (-(x - cx) * s + (y - cy) * c) / dst.h + .5f;
        return SDL_FPoint{(src.x + u * src.w) / tw, (src.y + v * src.h) / th};
    };
    const int left = std::max(0, static_cast<int>(cx - ex));
    const int right = std::min(viewW_, static_cast<int>(std::ceil(cx + ex)));
    auto& rows = visibilityRows_[static_cast<size_t>(visibilityLayer_)];
    // Each contiguous visible row is one textured quad, with pixel-exact clipping.
    for (int y = std::max(0, static_cast<int>(cy - ey));
         y < std::min(viewH_, static_cast<int>(std::ceil(cy + ey))); ++y) {
        auto* row = rows.Row(y, viewW_);
        const float worldY = cameraY_ + (y + .5f) / zoom_;
        auto visible = [&](int x) {
            const auto point = uv(x + .5f, y + .5f);
            if (point.x < static_cast<float>(src.x) / tw || point.y < static_cast<float>(src.y) / th ||
                point.x >= static_cast<float>(src.x + src.w) / tw ||
                point.y >= static_cast<float>(src.y + src.h) / th)
                return false;
            auto& cached = row[x];
            if (cached < 0) cached = visibilityFilter_(cameraX_ + (x + .5f) / zoom_, worldY) ? 1 : 0;
            return cached != 0;
        };
        int x = left;
        while (x < right) {
            while (x < right && !visible(x))
                ++x;
            const int start = x;
            while (x < right && visible(x))
                ++x;
            if (start == x)
                continue;
            const int base = static_cast<int>(vertices.size());
            const SDL_FPoint corners[] = {{static_cast<float>(start), static_cast<float>(y)},
                                          {static_cast<float>(x), static_cast<float>(y)},
                                          {static_cast<float>(x), y + 1.f},
                                          {static_cast<float>(start), y + 1.f}};
            for (const auto point : corners) {
                auto coordinate = uv(point.x, point.y);
                coordinate.x = std::clamp(coordinate.x, static_cast<float>(src.x) / tw,
                                          static_cast<float>(src.x + src.w) / tw);
                coordinate.y = std::clamp(coordinate.y, static_cast<float>(src.y) / th,
                                          static_cast<float>(src.y + src.h) / th);
                vertices.push_back({point, {red, green, blue, alpha}, coordinate});
            }
            const int quad[] = {base, base + 1, base + 2, base, base + 2, base + 3};
            indices.insert(indices.end(), std::begin(quad), std::end(quad));
        }
    }
    if (!vertices.empty())
        SDL_RenderGeometry(renderer_, texture, vertices.data(), static_cast<int>(vertices.size()),
                           indices.data(), static_cast<int>(indices.size()));
}

void CS2DRenderer::DrawCharacter(const SpriteDrawParams &p) {
    if (p.alpha == 0) return;
    if (p.body.active) {
        const auto& pose=p.body;
        const int team=CharacterFrames::Row(p.spriteKey);
        const int column=CharacterFrames::LiveColumn(p.weaponSlot);
        const float extent=p.size*zoom_*(Operators::Canvas::extent/512.f)*pose.deathScale;
        const float cx=(p.x-cameraX_)*zoom_,cy=(p.y-cameraY_)*zoom_;
        if(pose.opacity<=0 || cx+extent<0 || cy+extent<0 || cx-extent>viewW_ || cy-extent>viewH_)return;
        const float angle=(p.aimAngle+pose.deathAngle)/Tuning::DegreesToRadians+90;
        const auto alpha=Uint8(p.alpha*pose.opacity);
        auto frame=rig_.frame(renderer_,pose,team,column,pose.actor,112,true);
        if(!frame.texture)return;
        const SDL_FRect dst{cx-extent*.5f,cy-extent*.5f,extent,extent};
        SDL_Rect main=frame.area(),rim=frame.area(1),fingers=frame.area(2);
        auto* tex=frame.texture;
        SDL_SetTextureAlphaMod(tex,alpha);
        if(visibilityFilter_)CastShadow(tex,&main,dst,angle,alpha);
        if(!pose.dead){
            const SDL_Color color=p.localPlayer?SDL_Color{240,244,250,255}:
                (p.hostile?SDL_Color{236,88,78,255}:SDL_Color{88,168,245,255});
            SDL_SetTextureColorMod(tex,color.r,color.g,color.b);
            SDL_SetTextureAlphaMod(tex,Uint8(alpha*.87f));
            MaskedCopy(tex,&rim,dst,angle);
            SDL_SetTextureColorMod(tex,255,255,255);
            SDL_SetTextureAlphaMod(tex,alpha);
        }
        MaskedCopy(tex,&main,dst,angle);
        if(!pose.dead && !pose.followThrough){
            const auto anchor=Operators::grip(column,team);
            DrawWeaponForCharacter(cx,cy,p.size,p.aimAngle,p.weaponSlot,p.weaponId,p.shot,p.pose,
                                   alpha,anchor.forward,anchor.right,p.knifeModel,p.skin);
            MaskedCopy(tex,&fingers,dst,angle);
        }
        SDL_SetTextureAlphaMod(tex,255);
        return;
    }
    const auto* sheet = &playerSheet_;
    if (!sheet->tex) return;
    const bool dead = p.animState == 3;
    const int column = dead ? CharacterFrames::Dead : CharacterFrames::LiveColumn(p.weaponSlot);
    const int row = CharacterFrames::Row(p.spriteKey);
    const SDL_Rect src{column * sheet->frameW, row * sheet->frameH, sheet->frameW, sheet->frameH};

    // 活人和射击命中轮廓共用尺寸，阵亡贴图按全身比例单独放大。
    const float cx = (p.x - cameraX_) * zoom_;
    const float cy = (p.y - cameraY_) * zoom_;
    const float sz = p.size * zoom_ * (dead ? CharacterFrames::CorpseScale : 1.0f);
    const Uint8 alpha = p.alpha;

    // 行走不再做上下 bobbing：角色与瞄准线共用同一个世界锚点，
    // 任何纵向偏移都会让准星与人物不同步（玩家反馈的「人跟着晃」）。
    const float yOff = 0.0f;

    const float xOff = 0.0f;

    SDL_FRect dst;
    dst.x = cx - sz * 0.5f + xOff;
    dst.y = cy - sz * 0.5f + yOff;
    dst.w = sz;
    dst.h = sz;

    SDL_SetTextureAlphaMod(sheet->tex, alpha);
    const float charAngle = p.aimAngle / Tuning::DegreesToRadians + 90.0f;

    if(visibilityFilter_) CastShadow(sheet->tex,&src,dst,charAngle,alpha);

    // ---- 敌我轮廓素材（紧贴角色剪影）----
    // 敌人红、队友蓝、本地玩家白。阵亡姿势跳过描边。
    // 先画轮廓再画角色，轮廓被本体盖住内侧，只剩贴边的一圈。
    {
        const auto* outline = &outlineSheet_;

        const SDL_Color outlineColor = p.localPlayer ? SDL_Color{240, 244, 250, 255} :
            (p.hostile ? SDL_Color{236, 88, 78, 255} : SDL_Color{88, 168, 245, 255});

        if (outline->tex && !dead) {
#if SDL_VERSION_ATLEAST(2, 0, 12)
            // 最近邻采样：1px 描边不会被双线性插值糊成 2px
            SDL_SetTextureScaleMode(outline->tex, SDL_ScaleModeNearest);
#endif
            SDL_SetTextureColorMod(outline->tex, outlineColor.r, outlineColor.g, outlineColor.b);
            // 略降不透明度：1px 描边在放大后不会显得"重"
            SDL_SetTextureAlphaMod(outline->tex, static_cast<Uint8>(alpha * 0.82f));
            // 轮廓素材本身就是外扩一圈，绘制框与本体相同即可贴合
            const auto characterVisibility = visibilityFilter_;
            const auto characterLayer = visibilityLayer_;
            if (characterVisibility) {
                const auto bodySampler = BodyGeometry::FastSampler::Make(
                    p.spriteKey, p.weaponSlot, p.x, p.y, p.size, p.aimAngle, p.animState, p.animTimer);
                const float step = 1.0f / std::max(.01f, zoom_);
                SetVisibilityFilter([bodySampler, step, characterVisibility](float x, float y) {
                    if (!characterVisibility(x, y))
                        return false;
                    // 中心点已通过 characterVisibility，若命中本体直接返回（免掉 8 次邻域采样与射线）
                    if (bodySampler.Contains(x, y))
                        return true;
                    for (int oy = -1; oy <= 1; ++oy) {
                        for (int ox = -1; ox <= 1; ++ox) {
                            if (ox == 0 && oy == 0) continue;
                            const float px = x + ox * step, py = y + oy * step;
                            if (bodySampler.Contains(px, py) && characterVisibility(px, py))
                                return true;
                        }
                    }
                    return false;
                }, VisibilityLayer::Outline);
            }
            MaskedCopy(outline->tex, &src, dst, charAngle);
            if (characterVisibility)
                SetVisibilityFilter(characterVisibility, characterLayer, true);
            SDL_SetTextureColorMod(outline->tex, 255, 255, 255);
            SDL_SetTextureAlphaMod(outline->tex, 255);
        }
    }

    MaskedCopy(sheet->tex, &src, dst, charAngle);
    SDL_SetTextureAlphaMod(sheet->tex, 255);

    if (!dead) {
        const bool melee = WeaponDB::Get(static_cast<WeaponId>(p.weaponId)).cls == WeaponClass::Melee;
        float forward = melee ? Tuning::MeleeGripForwardMul : .35f;
        float right = melee ? Tuning::MeleeGripRightMul : 0.0f;
        if (column == 1) {
            forward = .42f;
            right = row == 1 ? .10f : 0.0f;
        }
        DrawWeaponForCharacter(cx + xOff, cy + yOff, p.size, p.aimAngle, p.weaponSlot, p.weaponId,
                               p.shot, p.pose, alpha, forward, right, p.knifeModel,p.skin);
        if (melee && Knives::Validated(p.knifeModel)) {
            // Restore the gripping fingers over the handle, using the same hand pose.
            const int side = sheet->frameW / 10;
            SDL_Rect fingers{src.x + int((.5f+right)*src.w)-side/2,
                             src.y + int((.5f-forward)*src.h)-side/2,side,side};
            const float hand = sz * side / sheet->frameW;
            const float c = std::cos(p.aimAngle), s = std::sin(p.aimAngle);
            SDL_FRect grip{cx+xOff+sz*(c*forward-s*right)+zoom_*(c*p.pose.slide-s*p.pose.side)-hand*.5f,
                           cy+yOff+sz*(s*forward+c*right)+zoom_*(s*p.pose.slide+c*p.pose.side)-hand*.5f,hand,hand};
            SDL_SetTextureAlphaMod(sheet->tex, alpha);
            MaskedCopy(sheet->tex,&fingers,grip,charAngle);
            SDL_SetTextureAlphaMod(sheet->tex,255);
        }
    }
}
namespace {
// Cached Gaussian profile shared by the scope and world-space auxiliary line.
void DrawSoftSegment(SDL_Renderer* renderer, SDL_FPoint a, SDL_FPoint b,
                     float thickness, float blur, SDL_Color color) {
    const float length = std::hypot(b.x-a.x,b.y-a.y);
    if (length < .001f || thickness <= 0 || color.a == 0) return;
    const float nx = -(b.y-a.y)/length, ny = (b.x-a.x)/length;
    const float coverage = std::min(1.0f, thickness);
    const float half = std::max(1.0f, thickness)*.5f;
    const float feather = .85f + std::max(0.0f,blur);
    const float offsets[] = {-half-feather,-half,half,half+feather};
    const Uint8 coreAlpha = static_cast<Uint8>(std::lround(color.a*coverage /
        (1.0f+std::max(0.0f,blur)*.25f)));
    std::array<SDL_Vertex,8> vertices{};
    std::array<int,18> indices{};
    for (int i=0;i<4;++i) {
        SDL_Color sample = color;
        sample.a = i == 0 || i == 3 ? 0 : coreAlpha;
        vertices[i*2] = {{a.x+nx*offsets[i],a.y+ny*offsets[i]},sample,{0,0}};
        vertices[i*2+1] = {{b.x+nx*offsets[i],b.y+ny*offsets[i]},sample,{0,0}};
        if (i<3) {
            const int n=i*2;
            const int quad[]={n,n+1,n+3,n,n+3,n+2};
            std::copy(std::begin(quad),std::end(quad),indices.begin()+i*6);
        }
    }
    SDL_RenderGeometry(renderer,nullptr,vertices.data(),vertices.size(),indices.data(),indices.size());
}
}

void CS2DRenderer::DrawAimLinePreview(const AimLineStyle& style, float width, float height) {
    const float split=width*.55f, y=height*.5f;
    DrawSoftSegment(renderer_,{20,y},{split,y},style.solidThickness*g_uiScale,0,style.solid);
    const float dash=style.dashLength*g_uiScale, gap=style.gapLength*g_uiScale;
    for (float x=split;x<width-20;x+=dash+gap)
        DrawSoftSegment(renderer_,{x,y},{std::min(x+dash,width-20),y},style.hiddenThickness*g_uiScale,0,style.hidden);
}

void CS2DRenderer::DrawAimLine(float playerX, float playerY, float angle,
                                 const AimLineStyle& inputStyle, float uiScale, float blur) {
    if (!renderer_ || !world_) return;
    // A ray begins at the actor and extends beyond every visible viewport corner.
    const float muzzleX = playerX, muzzleY = playerY;
    const float viewWorldW = viewW_ / std::max(zoom_, 0.001f);
    const float viewWorldH = viewH_ / std::max(zoom_, 0.001f);
    const float farX = std::max(std::abs(cameraX_ - playerX), std::abs(cameraX_ + viewWorldW - playerX));
    const float farY = std::max(std::abs(cameraY_ - playerY), std::abs(cameraY_ + viewWorldH - playerY));
    const float rayLength = std::hypot(farX, farY) + viewWorldW + viewWorldH;
    const float targetX = playerX + std::cos(angle) * rayLength;
    const float targetY = playerY + std::sin(angle) * rayLength;
    const float fraction = vis_.FirstBulletWallFraction(muzzleX, muzzleY, targetX, targetY);
    const float startX = (muzzleX - cameraX_) * zoom_, startY = (muzzleY - cameraY_) * zoom_;
    const float endX = (targetX - cameraX_) * zoom_, endY = (targetY - cameraY_) * zoom_;
    const float dx = endX - startX, dy = endY - startY;
    const float length = std::hypot(dx, dy);
    if (length <= 0.0f) return;
    AimLineStyle style = inputStyle;
    style.Normalize();
    uiScale = std::isfinite(uiScale) ? std::max(uiScale, 0.1f) : 1.0f;
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    auto segment = [&](float from, float to, float thickness, SDL_Color color) {
        if (to <= from || color.a == 0) return;
        const SDL_FPoint a{startX+dx*from,startY+dy*from};
        const SDL_FPoint b{startX+dx*to,startY+dy*to};
        DrawSoftSegment(renderer_,a,b,thickness*uiScale,blur*uiScale,color);
    };
    segment(0.0f, fraction, style.solidThickness, style.solid);
    for (float distance = length * fraction; distance < length;
         distance += (style.dashLength + style.gapLength) * uiScale) {
        const float from = distance / length;
        const float to = std::min(distance + style.dashLength * uiScale, length) / length;
        segment(from, to, style.hiddenThickness, style.hidden);
    }
}

void CS2DRenderer::DrawMuzzleFlash(float mx, float my, float aimAngle, float flash, Uint8 alpha) {
    if (visibilityFilter_ && !visibilityFilter_(cameraX_ + mx / zoom_, cameraY_ + my / zoom_)) return;
    // Two tapered fans in barrel space, fading from a white core to transparent tips.
    const float scale = zoom_ * std::sqrt(flash);
    const float dx = std::cos(aimAngle) * scale, dy = std::sin(aimAngle) * scale;
    const Uint8 brightness = Uint8(alpha * std::min(1.f, 1.5f * flash));
    constexpr SDL_FPoint rim[] = {{-1,0}, {0,-2}, {3,-4}, {2,-1.6f}, {9,0},
                                  {2,1.6f}, {3,4}, {0,2}, {-1,0}};
    SDL_Vertex vertices[48];
    int n = 0;
    auto fan = [&](float radius, SDL_Color center, SDL_Color edge) {
        auto tip = [&](SDL_FPoint p) -> SDL_Vertex {
            return {{mx + radius * (p.x * dx - p.y * dy), my + radius * (p.x * dy + p.y * dx)}, edge, {}};
        };
        for (int i = 0; i < 8; ++i) {
            vertices[n++] = {{mx + radius * dx, my + radius * dy}, center, {}};
            vertices[n++] = tip(rim[i]);
            vertices[n++] = tip(rim[i + 1]);
        }
    };
    fan(1.f, {255, 161, 43, brightness}, {255, 97, 16, 0});
    fan(.63f, {255, 255, 239, brightness}, {255, 222, 100, Uint8(brightness / 3)});
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(renderer_, nullptr, vertices, n, nullptr, 0);
}

void CS2DRenderer::DrawWeaponForCharacter(float cx, float cy, float size, float aimAngle,
                                          int weaponSlot, int weaponId, Presentation::ShotFeedback shot, const Presentation::WeaponPose& pose, Uint8 alpha,
                                          float forwardGrip, float rightGrip, int knifeModel, const Skin::Ref& skin) {
    if (weaponId <= 0 || weaponId >= static_cast<int>(weaponSprites_.size())) return;
    SDL_Texture* tex = weaponSprites_[weaponId];
    const int knife = weaponId == static_cast<int>(WeaponId::Knife) ? Knives::Validated(knifeModel) : 0;
    const bool custom = knifeSprites_[knife] != nullptr;
    if (custom) tex = knifeSprites_[knife];
    if(skin && int(skin->weapon)==weaponId)
        if(auto* painted=skins_.get(renderer_,skin,true)) tex=painted;
    if (!tex) return;

    const WeaponDef& def = WeaponDB::Get(static_cast<WeaponId>(weaponId));
    const float degOffset = custom ? 0.f : def.degOffset;
    const float weaponSz  = custom ? Knives::Get(knife).length
                          : (weaponSlot == 1 || weaponSlot == 4) ? Tuning::PistolDrawSize
                          : (weaponSlot == 2) ? 9.0f
                          : (weaponSlot == 3) ? 4.4f   // 投掷物手持：缩小
                          : Tuning::PrimaryDrawSize;

    const bool melee = def.cls == WeaponClass::Melee;
    const float forwardOffset = (size * forwardGrip + pose.slide - 1.55f * shot.kick) * zoom_;
    const float rightOffset = (size * rightGrip + pose.side) * zoom_;
    const float weaponAngle = aimAngle + pose.turn;
    const float gripToCenter = custom ? .5f - Knives::Get(knife).grip : Tuning::MeleeGripToCenterMul;
    const float extension = melee ? weaponSz*gripToCenter*zoom_ : 0;
    const float wx = cx + std::cos(aimAngle)*forwardOffset - std::sin(aimAngle)*rightOffset + std::cos(weaponAngle)*extension;
    const float wy = cy + std::sin(aimAngle)*forwardOffset + std::cos(aimAngle)*rightOffset + std::sin(weaponAngle)*extension;
    const float drawSz = weaponSz * zoom_;

    int textureW = 0, textureH = 0;
    if (SDL_QueryTexture(tex, nullptr, nullptr, &textureW, &textureH) != 0 || textureW <= 0 || textureH <= 0) return;
    const float scale = drawSz / static_cast<float>(std::max(textureW, textureH));
    const float drawW = textureW * scale;
    // At gameplay zoom the thin spine can fall between pixel rows. Keep the
    // cutting edge visible while leaving the grip anchor and reach unchanged.
    const float drawH = custom ? std::max({textureH * scale * 1.10f, drawSz * .085f, 4.f})
                               : textureH * scale;
    SDL_FRect wdst{wx - drawW * 0.5f, wy - drawH * 0.5f, drawW, drawH};
    SDL_SetTextureAlphaMod(tex, alpha);
    if (effectsQuality_ == 2 && visibilityFilter_)
        CastShadow(tex, nullptr, wdst, weaponAngle / Tuning::DegreesToRadians + degOffset, alpha);
    if (shot.flash > 0 && visibilityFilter_ &&
        visibilityFilter_(cameraX_ + cx / zoom_, cameraY_ + cy / zoom_)) {
        const float reach = weaponSz * Tuning::MuzzleLengthMul;
        const float x = cameraX_ + wx / zoom_ + std::cos(weaponAngle) * reach;
        const float y = cameraY_ + wy / zoom_ + std::sin(weaponAngle) * reach;
        if (HasLineOfSight(cameraX_ + cx / zoom_, cameraY_ + cy / zoom_, x, y))
            MuzzleLight(x, y, weaponAngle, shot.flash * alpha / 255.f);
    }
    MaskedCopy(tex,nullptr,wdst,weaponAngle * 180.0f / 3.14159265f + degOffset);
    SDL_SetTextureAlphaMod(tex, 255);

    if (pose.magAlpha > .02f) {
        const float c = std::cos(weaponAngle), s = std::sin(weaponAngle);
        const float distance = .55f + pose.magTravel * 3.4f;
        const float x = cameraX_ + wx / zoom_ - s * distance - .6f * c;
        const float y = cameraY_ + wy / zoom_ + c * distance - .6f * s;
        const float length = pose.shell ? .64f : 1.12f;
        const float dx = (s + .25f * c) * length, dy = (-c + .25f * s) * length;
        const auto a = static_cast<Uint8>(alpha * pose.magAlpha);
        SDL_Color edge = pose.shell ? SDL_Color{245, 190, 93, a} : SDL_Color{133, 145, 154, a};
        SDL_Color body = pose.shell ? SDL_Color{135, 49, 31, a} : SDL_Color{27, 31, 38, a};
        DrawEffectSegment(x + dx, y + dy, x - dx, y - dy, 1.16f, edge, body);
        DrawEffectSegment(x - dx, y - dy, x + dx, y + dy, .85f, body, edge);
    }

    if (shot.flash > 0.f) {
        const float tip = drawSz * Tuning::MuzzleLengthMul;
        DrawMuzzleFlash(wx + std::cos(weaponAngle) * tip, wy + std::sin(weaponAngle) * tip,
                        weaponAngle, shot.flash, alpha);
    }
}

// ============================================================================
// 雷达底图：一次性把地图背景（无背景则用碰撞网格）烘焙成纹理
// ============================================================================

void CS2DRenderer::BuildRadarTexture() {
    if (!renderer_ || !world_) return;

    if (radarMapTex_) { SDL_DestroyTexture(radarMapTex_); radarMapTex_ = nullptr; }

    constexpr int tex = 1536;

    SDL_Texture* target = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA8888,
                                            SDL_TEXTUREACCESS_TARGET, tex, tex);
    if (!target) return;

    SDL_Texture* prevTarget = SDL_GetRenderTarget(renderer_);
    SDL_Rect prevViewport{}, prevClip{};
    SDL_RenderGetViewport(renderer_, &prevViewport);
    SDL_RenderGetClipRect(renderer_, &prevClip);
    const bool prevClipped = SDL_RenderIsClipEnabled(renderer_) == SDL_TRUE;
    float prevSx = 1.0f, prevSy = 1.0f;
    SDL_RenderGetScale(renderer_, &prevSx, &prevSy);
    SDL_BlendMode prevBlend = SDL_BLENDMODE_BLEND;
    SDL_GetRenderDrawBlendMode(renderer_, &prevBlend);
    Uint8 prevR = 0, prevG = 0, prevB = 0, prevA = 255;
    SDL_GetRenderDrawColor(renderer_, &prevR, &prevG, &prevB, &prevA);

    SDL_SetRenderTarget(renderer_, target);
    SDL_RenderSetScale(renderer_, 1.0f, 1.0f);
    SDL_RenderSetViewport(renderer_, nullptr);
    SDL_RenderSetClipRect(renderer_, nullptr);
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer_, 14, 18, 22, 255);
    SDL_RenderClear(renderer_);

    const float mapW = world_->GetMapPixelW();
    const float mapH = world_->GetMapPixelH();
    // At minimum zoom a rotated radar can see past the edge by sqrt(2) map widths.
    const float longestSide = std::max(mapW, mapH);
    const float extent = 4.0f * longestSide;
    radarWorldRect_ = {(mapW - extent) * .5f, (mapH - extent) * .5f, extent, extent};
    const float mapScale = tex / std::max(1.0f, extent);
    const auto worldRect = [&](float x, float y, float w, float h) {
        const int left = static_cast<int>(std::lround((x - radarWorldRect_.x) * mapScale));
        const int top = static_cast<int>(std::lround((y - radarWorldRect_.y) * mapScale));
        const int right = static_cast<int>(std::lround((x + w - radarWorldRect_.x) * mapScale));
        const int bottom = static_cast<int>(std::lround((y + h - radarWorldRect_.y) * mapScale));
        return SDL_Rect{left, top, right - left, bottom - top};
    };
    if (perimeterGroundTex_ && perimeterTileW_ > 0 && perimeterTileH_ > 0) {
        const int x0 = static_cast<int>(std::floor(radarWorldRect_.x / perimeterTileW_));
        const int y0 = static_cast<int>(std::floor(radarWorldRect_.y / perimeterTileH_));
        const int x1 = static_cast<int>(std::ceil((radarWorldRect_.x + extent) / perimeterTileW_));
        const int y1 = static_cast<int>(std::ceil((radarWorldRect_.y + extent) / perimeterTileH_));
        for (int y = y0; y < y1; ++y) {
            for (int x = x0; x < x1; ++x) {
                const auto dst = worldRect(x * perimeterTileW_, y * perimeterTileH_,
                                           perimeterTileW_, perimeterTileH_);
                SDL_RenderCopy(renderer_, perimeterGroundTex_, nullptr, &dst);
            }
        }
    }
    if (perimeterTex_) {
        const auto dst = worldRect(perimeterWorldRect_.x, perimeterWorldRect_.y,
                                   perimeterWorldRect_.w, perimeterWorldRect_.h);
        SDL_SetTextureAlphaMod(perimeterTex_, 165);
        SDL_RenderCopy(renderer_, perimeterTex_, nullptr, &dst);
        SDL_SetTextureAlphaMod(perimeterTex_, 255);
    }
    if (backgroundTex_) {
        const auto dst = worldRect(0, 0, mapW, mapH);
        SDL_RenderCopy(renderer_, backgroundTex_, nullptr, &dst);
    } else {
        // 无背景图：用碰撞网格烘一层地形（只做一次，不再每帧采样）
        const auto& grid = world_->GetCollisionGrid();
        const int gw = world_->GetMapWidth();
        const int gh = world_->GetMapHeight();
        if (!grid.empty() && gw > 0 && gh > 0) {
            const float cellW = mapW / static_cast<float>(gw);
            const float cellH = mapH / static_cast<float>(gh);
            for (int gy = 0; gy < gh; ++gy) {
                for (int gx = 0; gx < gw; ++gx) {
                    const auto cell = grid[gy * gw + gx];
                    Uint8 cr = 34, cg = 40, cb = 34;
                    if (cell == CS2DWorld::CellType::Solid)           { cr = 78; cg = 68; cb = 60; }
                    else if (cell == CS2DWorld::CellType::Penetrable) { cr = 56; cg = 62; cb = 56; }
                    else if (cell == CS2DWorld::CellType::Damage)     { cr = 96; cg = 38; cb = 26; }
                    SDL_SetRenderDrawColor(renderer_, cr, cg, cb, 255);
                    const auto r = worldRect(gx * cellW, gy * cellH, cellW, cellH);
                    SDL_RenderFillRect(renderer_, &r);
                }
            }
        }
    }

    // 统一压暗，保证上面的圆点清晰
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 90);
    SDL_Rect all = { 0, 0, tex, tex };
    SDL_RenderFillRect(renderer_, &all);

    SDL_SetRenderTarget(renderer_, prevTarget);
    SDL_RenderSetScale(renderer_, prevSx, prevSy);
    SDL_RenderSetViewport(renderer_, &prevViewport);
    SDL_RenderSetClipRect(renderer_, prevClipped ? &prevClip : nullptr);
    SDL_SetRenderDrawBlendMode(renderer_, prevBlend);
    SDL_SetRenderDrawColor(renderer_, prevR, prevG, prevB, prevA);
    radarMapTex_ = target;

    std::cout << "[CS2DRenderer] 雷达底图已烘焙 " << tex << "x" << tex
              << (backgroundTex_ ? "（来自地图背景）" : "（来自碰撞网格）") << std::endl;
}

// ============================================================================
// 世界坐标圆
// ============================================================================

void CS2DRenderer::DrawCircleOutline(float worldX, float worldY, float radius,
                                     Uint8 r, Uint8 g, Uint8 b, Uint8 a, int segments) {
    if (!renderer_ || segments < 3) return;
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer_, r, g, b, a);

    const float cx = (worldX - cameraX_) * zoom_;
    const float cy = (worldY - cameraY_) * zoom_;
    const float rr = radius * zoom_;

    float px = cx + rr, py = cy;
    for (int i = 1; i <= segments; ++i) {
        const float ang = 6.28318531f * static_cast<float>(i) / static_cast<float>(segments);
        const float nx = cx + std::cos(ang) * rr;
        const float ny = cy + std::sin(ang) * rr;
        if (!visibilityFilter_ || visibilityFilter_(cameraX_+(px+nx)*.5f/zoom_,cameraY_+(py+ny)*.5f/zoom_)) SDL_RenderDrawLineF(renderer_, px, py, nx, ny);
        px = nx; py = ny;
    }
}

void CS2DRenderer::DrawCircleFilled(float worldX, float worldY, float radius, Uint8 r, Uint8 g, Uint8 b,
                                    Uint8 a, int segments) {
    if (!renderer_ || segments < 3)
        return;
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer_, r, g, b, a);

    const float cx = (worldX - cameraX_) * zoom_;
    const float cy = (worldY - cameraY_) * zoom_;
    const float rr = radius * zoom_;
    if (rr <= 0.1f) return;

    // 视口裁剪：完全在屏幕外直接跳过
    if (cx + rr < 0.0f || cx - rr > static_cast<float>(viewW_) ||
        cy + rr < 0.0f || cy - rr > static_cast<float>(viewH_)) {
        return;
    }

    const SDL_Color color{r, g, b, a};
    auto& vertices = maskedVertices_;
    auto& indices  = maskedIndices_;
    vertices.clear();
    indices.clear();

    if (visibilityFilter_) {
        // 小圆直接判圆心可见性；大圆用极坐标射线扇形裁剪（~360 次检测 vs 原逐像素 28 万次检测）
        const int segs = std::clamp(segments, 24, 48);
        const bool centerVis = visibilityFilter_(worldX, worldY);
        if (rr <= 6.0f) {
            if (!centerVis) return;
            vertices.reserve(static_cast<size_t>(segs) + 2);
            indices.reserve(static_cast<size_t>(segs) * 3);
            vertices.push_back({{cx, cy}, color, {0, 0}});
            for (int i = 0; i <= segs; ++i) {
                const float ang = 6.28318531f * static_cast<float>(i) / static_cast<float>(segs);
                vertices.push_back({{cx + std::cos(ang) * rr, cy + std::sin(ang) * rr}, color, {0, 0}});
            }
            for (int i = 0; i < segs; ++i) {
                indices.push_back(0);
                indices.push_back(i + 1);
                indices.push_back(i + 2);
            }
            SDL_RenderGeometry(renderer_, nullptr, vertices.data(), static_cast<int>(vertices.size()),
                               indices.data(), static_cast<int>(indices.size()));
            return;
        }

        auto rayRange = [&](float ang, float& outR0, float& outR1) -> bool {
            const float ca = std::cos(ang), sa = std::sin(ang);
            if (centerVis) {
                outR0 = 0.0f;
                if (visibilityFilter_(worldX + ca * radius, worldY + sa * radius)) {
                    outR1 = radius;
                    return true;
                }
                constexpr int kCoarse = 5;
                float lo = 0.0f, hi = radius;
                for (int s = 1; s <= kCoarse; ++s) {
                    const float probe = radius * static_cast<float>(s) / static_cast<float>(kCoarse);
                    if (visibilityFilter_(worldX + ca * probe, worldY + sa * probe)) {
                        lo = probe;
                    } else {
                        hi = probe;
                        break;
                    }
                }
                for (int b = 0; b < 3; ++b) {
                    const float mid = 0.5f * (lo + hi);
                    if (visibilityFilter_(worldX + ca * mid, worldY + sa * mid)) lo = mid;
                    else hi = mid;
                }
                outR1 = lo;
                return outR1 > 0.01f;
            } else {
                // 圆心不可见时沿射线粗扫查找外缘可见段
                constexpr int kSteps = 6;
                bool found = false;
                float firstVis = radius, lastVis = 0.0f;
                for (int s = 1; s <= kSteps; ++s) {
                    const float probe = radius * static_cast<float>(s) / static_cast<float>(kSteps);
                    if (visibilityFilter_(worldX + ca * probe, worldY + sa * probe)) {
                        if (!found) firstVis = probe;
                        lastVis = probe;
                        found = true;
                    }
                }
                if (!found) return false;
                outR0 = std::max(0.0f, firstVis - radius / static_cast<float>(kSteps) * 0.5f);
                outR1 = lastVis;
                return outR1 > outR0 + 0.01f;
            }
        };

        std::array<float, 49> r0{}, r1{};
        std::array<bool, 49> vis{};
        for (int i = 0; i < segs; ++i) {
            const float ang = 6.28318531f * static_cast<float>(i) / static_cast<float>(segs);
            vis[i] = rayRange(ang, r0[i], r1[i]);
        }
        r0[segs] = r0[0];
        r1[segs] = r1[0];
        vis[segs] = vis[0];

        for (int i = 0; i < segs; ++i) {
            if (!vis[i] && !vis[i + 1]) continue;
            const float a0 = 6.28318531f * static_cast<float>(i) / static_cast<float>(segs);
            const float a1 = 6.28318531f * static_cast<float>(i + 1) / static_cast<float>(segs);
            const float inner0 = (vis[i] ? r0[i] : r0[i + 1]) * zoom_;
            const float outer0 = (vis[i] ? r1[i] : 0.0f) * zoom_;
            const float inner1 = (vis[i + 1] ? r0[i + 1] : r0[i]) * zoom_;
            const float outer1 = (vis[i + 1] ? r1[i + 1] : 0.0f) * zoom_;
            if (outer0 <= 0.01f && outer1 <= 0.01f) continue;

            const int base = static_cast<int>(vertices.size());
            const float c0 = std::cos(a0), s0 = std::sin(a0);
            const float c1 = std::cos(a1), s1 = std::sin(a1);
            if (centerVis) {
                vertices.push_back({{cx, cy}, color, {0, 0}});
                vertices.push_back({{cx + c0 * outer0, cy + s0 * outer0}, color, {0, 0}});
                vertices.push_back({{cx + c1 * outer1, cy + s1 * outer1}, color, {0, 0}});
                indices.push_back(base);
                indices.push_back(base + 1);
                indices.push_back(base + 2);
            } else {
                vertices.push_back({{cx + c0 * inner0, cy + s0 * inner0}, color, {0, 0}});
                vertices.push_back({{cx + c0 * outer0, cy + s0 * outer0}, color, {0, 0}});
                vertices.push_back({{cx + c1 * outer1, cy + s1 * outer1}, color, {0, 0}});
                vertices.push_back({{cx + c1 * inner1, cy + s1 * inner1}, color, {0, 0}});
                indices.push_back(base);     indices.push_back(base + 1); indices.push_back(base + 2);
                indices.push_back(base);     indices.push_back(base + 2); indices.push_back(base + 3);
            }
        }
        if (!vertices.empty()) {
            SDL_RenderGeometry(renderer_, nullptr, vertices.data(), static_cast<int>(vertices.size()),
                               indices.data(), static_cast<int>(indices.size()));
        }
        return;
    }

    // 单次批量三角形扇提交（1 次 draw call 替代循环 segments 次）
    vertices.reserve(static_cast<size_t>(segments) + 2);
    indices.reserve(static_cast<size_t>(segments) * 3);
    vertices.push_back({{cx, cy}, color, {0, 0}});
    for (int i = 0; i <= segments; ++i) {
        const float ang = 6.28318531f * static_cast<float>(i) / static_cast<float>(segments);
        vertices.push_back({{cx + std::cos(ang) * rr, cy + std::sin(ang) * rr}, color, {0, 0}});
    }
    for (int i = 0; i < segments; ++i) {
        indices.push_back(0);
        indices.push_back(i + 1);
        indices.push_back(i + 2);
    }
    SDL_RenderGeometry(renderer_, nullptr, vertices.data(), static_cast<int>(vertices.size()),
                       indices.data(), static_cast<int>(indices.size()));
}

// ============================================================================
// 掉落武器（用 _d 图标，与 HUD 状态栏同一套素材）
// ============================================================================

void CS2DRenderer::DrawDroppedWeapon(int weaponId, float worldX, float worldY,
                                     float angleDeg, Skin::Ref skin) {
    if (!renderer_ || weaponId <= 0) return;

    // 地面掉落使用主视图，与购买菜单和 HUD 共用图标。
    SDL_Texture* tex = nullptr;
    if (weaponId < static_cast<int>(weaponIcons_.size())) tex = weaponIcons_[weaponId];
    if (!tex && weaponId < static_cast<int>(weaponSprites_.size())) tex = weaponSprites_[weaponId];
    if(skin && int(skin->weapon)==weaponId)
        if(auto* painted=skins_.get(renderer_,skin,false)) tex=painted;
    if (!tex) return;

    int tw = 0, th = 0;
    SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th);
    if (tw <= 0 || th <= 0) return;

    // 统一放进约 9 个世界单位的方框，保持宽高比
    const float box = 11.0f * zoom_;
    float dw = box, dh = box;
    if (tw >= th) dh = box * static_cast<float>(th) / static_cast<float>(tw);
    else          dw = box * static_cast<float>(tw) / static_cast<float>(th);

    // 平铺在地面：不做上下浮动
    SDL_FRect dst;
    dst.x = (worldX - cameraX_) * zoom_ - dw * 0.5f;
    dst.y = (worldY - cameraY_) * zoom_ - dh * 0.5f;
    dst.w = dw;
    dst.h = dh;

    // 地面投影，避免看着像浮在空中
    const SDL_FPoint rotCenter = { dst.w * 0.5f, dst.h * 0.5f };
    MaskedCopy(tex,nullptr,dst,angleDeg);

}
// ============================================================================
// 目标物标记（包点 / C4）
// ============================================================================

void CS2DRenderer::DrawObjectiveMarkers(float timeSec) {
    if (!world_ || !renderer_) return;

    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);

    // 包点保留淡色地面填充。
    (void)timeSec;
    for (const auto& site : world_->GetBombSites()) {
        for (const auto& area : site.rects) {
            SDL_FRect rect{(area.x - cameraX_) * zoom_, (area.y - cameraY_) * zoom_,
                           area.width * zoom_, area.height * zoom_};
            SDL_SetRenderDrawColor(renderer_, 240, 190, 60, 34);
            SDL_RenderFillRectF(renderer_, &rect);
        }
    }
}



void CS2DRenderer::DrawBulletVisuals(
    const std::vector<Presentation::BulletVisualSegment>& segments) {
    if (!renderer_ || segments.empty()) return;

    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    int impactBursts = 0;

    for (const auto& s : segments) {
        const float life = (s.durationSeconds > 0.0f)
                               ? std::clamp(s.remainingSeconds / s.durationSeconds, 0.0f, 1.0f)
                               : 0.0f;
        if (life <= 0.0f) continue;

        // ---- 按阻挡瓦片裁剪（步长 2px，命中即截断到上一格）----
        float toX = s.toX, toY = s.toY;
        bool clippedByWall = false;
        if (world_) {
            const float dx = s.toX - s.fromX;
            const float dy = s.toY - s.fromY;
            const float dist = std::sqrt(dx * dx + dy * dy);
            const int steps = std::max(1, static_cast<int>(dist / 2.0f));
            for (int i = 1; i <= steps; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(steps);
                const float px = s.fromX + dx * t;
                const float py = s.fromY + dy * t;
                int row = 0, col = 0;
                world_->WorldToTile(px, py, row, col);
                if (world_->IsBlockingBullet(row, col)) {
                    const float tb = static_cast<float>(i - 1) / static_cast<float>(steps);
                    toX = s.fromX + dx * tb;
                    toY = s.fromY + dy * tb;
                    clippedByWall = true;
                    break;
                }
            }
        }

        // ---- 屏幕坐标 ----
        float x0 = (s.fromX - cameraX_) * zoom_;
        float y0 = (s.fromY - cameraY_) * zoom_;
        float x1 = (toX - cameraX_) * zoom_;
        float y1 = (toY - cameraY_) * zoom_;

        // 长度上限 24 逻辑像素：只保留靠近弹头的一段（拖尾）
        constexpr float kMaxLen = 24.0f;
        float len = std::sqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0));
        if (len > kMaxLen) {
            const float k = kMaxLen / len;
            x0 = x1 - (x1 - x0) * k;
            y0 = y1 - (y1 - y0) * k;
            len = kMaxLen;
        }
        if (len < 0.5f) {
            // 极短段（高速弹在当帧只剩一点点位移）：至少画一个亮点，避免"看不见"
            len = 0.5f;
        }

        const float dirX = (x1 - x0) / std::max(0.001f, len);
        const float dirY = (y1 - y0) / std::max(0.001f, len);
        const float nx = -dirY;
        const float ny = dirX;

        // 宽度：1.5~3 逻辑像素（不乘 zoom，避免高倍率下变成粗线）
        const float widthPx = 1.5f + 1.5f * life;
        const int   lines = std::max(1, static_cast<int>(std::lround(widthPx)));

        // 颜色：暖白弹头，命中段偏金黄；射程到期段偏暗
        const Uint8 r = 255;
        const Uint8 g = s.impact ? 226 : 214;
        const Uint8 b = s.impact ? 168 : 150;

        // 拖尾：3 段递增 alpha（尾淡 → 头亮）
        const int kTail = 3;
        for (int seg = 0; seg < kTail; ++seg) {
            const float t0 = static_cast<float>(seg) / static_cast<float>(kTail);
            const float t1 = static_cast<float>(seg + 1) / static_cast<float>(kTail);
            const float a0 = life * 0.20f + life * 0.80f * t0;
            const float a1 = life * 0.20f + life * 0.80f * t1;
            const float ax = x1 - dirX * len * (1.0f - t0);
            const float ay = y1 - dirY * len * (1.0f - t0);
            const float bx = x1 - dirX * len * (1.0f - t1);
            const float by = y1 - dirY * len * (1.0f - t1);
            const Uint8 alpha = static_cast<Uint8>(235.0f * (a0 + a1) * 0.5f);
            SDL_SetRenderDrawColor(renderer_, r, g, b, alpha);
            const int segLines = std::max(1, static_cast<int>(std::lround(widthPx * (0.6f + 0.4f * t1))));
            for (int i = 0; i < segLines; ++i) {
                const float off = static_cast<float>(i) - (static_cast<float>(segLines) - 1.0f) * 0.5f;
                SDL_RenderDrawLineF(renderer_, ax + nx * off, ay + ny * off,
                                    bx + nx * off, by + ny * off);
            }
        }

        // 弹头亮点（最后 60% 寿命内更明显）
        if (life > 0.25f) {
            const float dotR = std::clamp(widthPx * 0.9f, 1.0f, 2.6f);
            const Uint8 dotA = static_cast<Uint8>(255.0f * std::min(1.0f, life * 1.6f));
            SDL_SetRenderDrawColor(renderer_, 255, 246, 214, dotA);
            for (int i = 0; i <= static_cast<int>(lines); ++i) {
                const float off = static_cast<float>(i) - static_cast<float>(lines) * 0.5f;
                SDL_RenderDrawLineF(renderer_, x1 + nx * off - dirX * dotR,
                                    y1 + ny * off - dirY * dotR,
                                    x1 + nx * off + dirX * dotR,
                                    y1 + ny * off + dirY * dotR);
            }
        }

        // A brief asymmetric burst, sampled from the same presentation segment
        // lifetime/ID. No added collision, damage, or separately timed simulation.
        if (s.impact && impactBursts < BattlefieldVfx::kMaxImpactBursts &&
            (!visibilityFilter_ || visibilityFilter_(toX,toY))) {
            ++impactBursts;
            const float progress=1.f-life, fade=BattlefieldVfx::Fade(progress);
            const float backAngle=std::atan2(s.fromY-toY,s.fromX-toX);
            DrawEffectGlow(toX,toY,5.f+3.f*progress,{46,36,31,static_cast<Uint8>(105*fade)});
            DrawEffectGlow(toX,toY,3.5f+3.f*progress,{255,192,92,static_cast<Uint8>(218*fade)});
            if (clippedByWall)
                DrawEffectGlow(toX,toY,4.f+5.f*progress,{195,183,162,static_cast<Uint8>(58*fade)});
            for(int i=0;i<BattlefieldVfx::kImpactShardCount;++i) {
                const auto p=BattlefieldVfx::ImpactShard(s.id,i,progress,backAngle,clippedByWall);
                const float dx=std::cos(p.angle),dy=std::sin(p.angle);
                const float start=std::max(0.f,p.reach-p.streak);
                DrawEffectSegment(toX+dx*start,toY+dy*start,toX+dx*p.reach,toY+dy*p.reach,2.5f,
                                  {58,40,26,0},{58,40,26,static_cast<Uint8>(155*p.opacity)});
                DrawEffectSegment(toX+dx*start,toY+dy*start,toX+dx*p.reach,toY+dy*p.reach,1.65f,
                                  {241,136,56,0},{255,232,174,static_cast<Uint8>(245*p.opacity)});
            }
        }
    }
}

void CS2DRenderer::SetFogOpacityPct(int pct) {
    fogOpacityPct_ = std::clamp(pct, 0, 100);
}

int CS2DRenderer::EffectiveFogAlpha() const {
    const int baseAlpha = VISION_FOG_ALPHA;
    return std::clamp(static_cast<int>(std::lround(
                          static_cast<float>(baseAlpha) *
                          (static_cast<float>(fogOpacityPct_) / 100.0f))),
                      0, 255);
}

void CS2DRenderer::DrawScopeOverlay(const Presentation::ScopeOverlayParams& p) {
    if (!renderer_) return;
    const float t = std::clamp(p.scope.transition, 0.0f, 1.0f);
    const float radiusPx = p.radiusPx;
    if (t <= 0.001f || radiusPx <= 1.0f) return;

    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    const float cx = p.centerX;
    const float cy = p.centerY;
    const float r  = radiusPx * t;   // 开镜瞬间由小放大到镜筒尺寸

    // Cover every pixel outside the lens with a single annulus geometry call (replaces ~2160 SDL_RenderDrawLine calls).
    {
        constexpr int kOuterSegs = 96;
        const float outerR = std::hypot(std::max(cx, static_cast<float>(viewW_) - cx),
                                        std::max(cy, static_cast<float>(viewH_) - cy)) + 8.0f;
        const SDL_Color maskCol{6, 8, 10, static_cast<Uint8>(VISION_FOG_ALPHA * t)};
        std::array<SDL_Vertex, (kOuterSegs + 1) * 2> verts{};
        std::array<int, kOuterSegs * 6> idx{};
        for (int i = 0; i <= kOuterSegs; ++i) {
            const float ang = 6.28318531f * static_cast<float>(i) / static_cast<float>(kOuterSegs);
            const float ca = std::cos(ang), sa = std::sin(ang);
            verts[static_cast<size_t>(i * 2)]     = {{cx + ca * r,      cy + sa * r},      maskCol, {0, 0}};
            verts[static_cast<size_t>(i * 2 + 1)] = {{cx + ca * outerR, cy + sa * outerR}, maskCol, {0, 0}};
            if (i < kOuterSegs) {
                const int b = i * 2;
                idx[static_cast<size_t>(i * 6 + 0)] = b;
                idx[static_cast<size_t>(i * 6 + 1)] = b + 1;
                idx[static_cast<size_t>(i * 6 + 2)] = b + 3;
                idx[static_cast<size_t>(i * 6 + 3)] = b;
                idx[static_cast<size_t>(i * 6 + 4)] = b + 3;
                idx[static_cast<size_t>(i * 6 + 5)] = b + 2;
            }
        }
        SDL_RenderGeometry(renderer_, nullptr, verts.data(), static_cast<int>(verts.size()),
                           idx.data(), static_cast<int>(idx.size()));
    }

    // 屏幕空间圆：SDL 没有线宽，用多段折线近似
    auto ring = [&](float rr, int segments, Uint8 cr, Uint8 cg, Uint8 cb, Uint8 a) {
        if (rr <= 0.5f) return;
        SDL_SetRenderDrawColor(renderer_, cr, cg, cb, a);
        for (int i = 0; i < segments; ++i) {
            const float a0 = 6.2831853f * static_cast<float>(i) / static_cast<float>(segments);
            const float a1 = 6.2831853f * static_cast<float>(i + 1) / static_cast<float>(segments);
            SDL_RenderDrawLineF(renderer_, cx + std::cos(a0) * rr, cy + std::sin(a0) * rr,
                                cx + std::cos(a1) * rr, cy + std::sin(a1) * rr);
        }
    };

    // 1) 向内收的暗角：让圆边缘看起来有"镜筒厚度"（不在圆外重复遮挡）
    for (int i = 0; i < 10; ++i) {
        const float k = static_cast<float>(i) / 9.0f;            // 0=最外
        const float rr = r * (1.0f - 0.055f * k);
        const Uint8 a = static_cast<Uint8>((150.0f * (1.0f - k) + 25.0f) * t);
        ring(rr, 76, 10, 12, 15, a);
    }
    // 2) 外圈暗环（3 圈）形成硬边
    for (int i = 0; i < 3; ++i) {
        ring(r + 1.0f + static_cast<float>(i) * 1.4f, 76, 6, 8, 10,
             static_cast<Uint8>(215.0f * t));
    }
    // 3) 内缘细亮线
    ring(r - 0.6f, 76, 214, 228, 238, static_cast<Uint8>(150.0f * t));

    // 4) 刻度：8 个方向，四个正向更长（借用望远镜分划的视觉语言）
    {
        const Uint8 tickA = static_cast<Uint8>(190.0f * t);
        SDL_SetRenderDrawColor(renderer_, 226, 236, 244, tickA);
        for (int i = 0; i < 8; ++i) {
            const float ang = 6.2831853f * static_cast<float>(i) / 8.0f;
            const float len = (i % 2 == 0) ? 14.0f : 7.0f;
            const float inner = r - 6.0f;
            const float outer = inner - len;
            SDL_RenderDrawLineF(renderer_,
                                cx + std::cos(ang) * inner, cy + std::sin(ang) * inner,
                                cx + std::cos(ang) * outer, cy + std::sin(ang) * outer);
        }
    }

    const float gap = std::clamp(p.crossGap,0.0f,r);
    const float thickness = std::clamp(p.crossThickness,1.0f,8.0f) * g_uiScale;
    const float blur = p.motionBlur * g_uiScale;
    auto cross = [&](float width, SDL_Color color) {
        DrawSoftSegment(renderer_,{cx,cy-r},{cx,cy-gap},width,blur,color);
        DrawSoftSegment(renderer_,{cx,cy+gap},{cx,cy+r},width,blur,color);
        DrawSoftSegment(renderer_,{cx-r,cy},{cx-gap,cy},width,blur,color);
        DrawSoftSegment(renderer_,{cx+gap,cy},{cx+r,cy},width,blur,color);
    };
    cross(thickness+2,{8,10,12,static_cast<Uint8>(120*t)});
    cross(thickness,{240,246,250,static_cast<Uint8>(225*t)});

    // 6) 档位提示：2x 时在右下内侧多一小段刻度，不用文字（渲染层没有字体）
    if (p.scope.level >= 2) {
        const float bx = cx + r * 0.72f;
        const float by = cy + r * 0.72f;
        SDL_SetRenderDrawColor(renderer_, 240, 205, 130, static_cast<Uint8>(200.0f * t));
        for (int i = 0; i < 2; ++i) {
            const float off = static_cast<float>(i) * 4.0f;
            SDL_RenderDrawLineF(renderer_, bx + off, by, bx + off, by + 7.0f);
        }
    }
}


void CS2DRenderer::DrawEffectSegment(float ax, float ay, float bx, float by, float width,
                                     SDL_Color tail, SDL_Color head) {
    if (!renderer_ || (!tail.a && !head.a) || width<=0.f) return;
    if (visibilityFilter_ && ((!visibilityFilter_(ax,ay)) || (!visibilityFilter_(bx,by)) ||
                              (!visibilityFilter_((ax+bx)*.5f,(ay+by)*.5f)))) return;
    if (world_ && !HasLineOfSight(ax,ay,bx,by)) return;
    const float x0=(ax-cameraX_)*zoom_, y0=(ay-cameraY_)*zoom_;
    const float x1=(bx-cameraX_)*zoom_, y1=(by-cameraY_)*zoom_;
    const float len=std::hypot(x1-x0,y1-y0);
    if (len<.25f) return;
    const float half=std::clamp(width*zoom_*.5f,.45f,3.f);
    const float nx=-(y1-y0)/len*half, ny=(x1-x0)/len*half;
    // Narrow triangle taper toward the tail, luminance/alpha gradient toward the head.
    const SDL_Vertex v[] = {{{x0,y0},tail,{}},{{x1+nx,y1+ny},head,{}},{{x1-nx,y1-ny},head,{}}};
    SDL_SetRenderDrawBlendMode(renderer_,SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(renderer_,nullptr,v,3,nullptr,0);
}

void CS2DRenderer::DrawEffectGlow(float x,float y,float radius,SDL_Color color) {
    if (!renderer_ || !color.a || radius<=.01f || (visibilityFilter_ && !visibilityFilter_(x,y))) return;
    const float sx=(x-cameraX_)*zoom_, sy=(y-cameraY_)*zoom_, r=radius*zoom_;
    if (sx+r<0 || sy+r<0 || sx-r>viewW_ || sy-r>viewH_) return;
    SDL_Color clear=color; clear.a=0;
    constexpr int count=20;
    SDL_Vertex v[count*3]; int n=0;
    for(int i=0;i<count;++i) {
        const float a=6.2831853f*i/count,b=6.2831853f*(i+1)/count;
        const float ax=radius*std::cos(a),ay=radius*std::sin(a),bx=radius*std::cos(b),by=radius*std::sin(b);
        if ((visibilityFilter_ && (!visibilityFilter_(x+ax,y+ay) || !visibilityFilter_(x+bx,y+by))) ||
            (world_ && (!HasLineOfSight(x,y,x+ax,y+ay) || !HasLineOfSight(x,y,x+bx,y+by)))) continue;
        v[n++]={{sx,sy},color,{}};
        v[n++]={{sx+ax*zoom_,sy+ay*zoom_},clear,{}};
        v[n++]={{sx+bx*zoom_,sy+by*zoom_},clear,{}};
    }
    if(n) { SDL_SetRenderDrawBlendMode(renderer_,SDL_BLENDMODE_BLEND); SDL_RenderGeometry(renderer_,nullptr,v,n,nullptr,0); }
}

void CS2DRenderer::DrawEffectRing(float x,float y,float radius,float width,SDL_Color color) {
    if (!renderer_ || !color.a || radius<=.01f || width<=.01f || (visibilityFilter_ && !visibilityFilter_(x,y))) return;
    const float sx=(x-cameraX_)*zoom_,sy=(y-cameraY_)*zoom_,rr=(radius+width)*zoom_;
    if(sx+rr<0 || sy+rr<0 || sx-rr>viewW_ || sy-rr>viewH_) return;
    SDL_Color clear=color; clear.a=0;
    constexpr int count=32;
    SDL_Vertex v[count*12]; int n=0;
    const float inner=std::max(0.f,radius-width), outer=radius+width;
    for(int i=0;i<count;++i) {
        const float a=6.2831853f*i/count,b=6.2831853f*(i+1)/count;
        const float ca=std::cos(a),sa=std::sin(a),cb=std::cos(b),sb=std::sin(b);
        if ((visibilityFilter_ && (!visibilityFilter_(x+outer*ca,y+outer*sa) || !visibilityFilter_(x+outer*cb,y+outer*sb) ||
                                   !visibilityFilter_(x+radius*(ca+cb)*.5f,y+radius*(sa+sb)*.5f))) ||
            (world_ && (!HasLineOfSight(x,y,x+outer*ca,y+outer*sa) || !HasLineOfSight(x,y,x+outer*cb,y+outer*sb)))) continue;
        auto p=[&](float r,float dx,float dy,SDL_Color c)->SDL_Vertex {return {{sx+r*dx*zoom_,sy+r*dy*zoom_},c,{}};};
        const auto ai=p(inner,ca,sa,clear), bi=p(inner,cb,sb,clear), am=p(radius,ca,sa,color), bm=p(radius,cb,sb,color), ao=p(outer,ca,sa,clear), bo=p(outer,cb,sb,clear);
        v[n++]=ai; v[n++]=bi; v[n++]=bm; v[n++]=ai; v[n++]=bm; v[n++]=am;
        v[n++]=am; v[n++]=bm; v[n++]=bo; v[n++]=am; v[n++]=bo; v[n++]=ao;
    }
    if(n) { SDL_SetRenderDrawBlendMode(renderer_,SDL_BLENDMODE_BLEND); SDL_RenderGeometry(renderer_,nullptr,v,n,nullptr,0); }
}

void CS2DRenderer::DrawGrenadeRibbon(float x,float y,float vx,float vy) {
    const float speed=std::hypot(vx,vy);
    const auto trail=BattlefieldVfx::FlightRibbon(speed);
    if(trail.length<.25f || (visibilityFilter_ && !visibilityFilter_(x,y))) return;
    const float dx=vx/speed,dy=vy/speed;
    DrawEffectSegment(x-dx*trail.length,y-dy*trail.length,x,y,3.7f,
                      {21,27,29,0},{21,27,29,static_cast<Uint8>(175*trail.opacity)});
    DrawEffectSegment(x-dx*trail.length,y-dy*trail.length,x,y,2.6f,
                      {153,161,158,0},{218,222,207,static_cast<Uint8>(150*trail.opacity)});
    DrawEffectSegment(x-dx*trail.length*.54f,y-dy*trail.length*.54f,x,y,1.f,
                      {210,214,203,0},{238,239,221,static_cast<Uint8>(215*trail.opacity)});
}

void CS2DRenderer::DrawThrownGrenade(int weaponId, float worldX, float worldY,
                                     float spinDeg) {
    if (!renderer_) return;
    SDL_Texture* tex = nullptr;
    if (weaponId > 0 && weaponId < static_cast<int>(weaponSprites_.size())) {
        tex = weaponSprites_[weaponId];
    }
    if (!tex) tex = bulletTex_;
    if (!tex) return;

    // Subtle contact shadow; retain the sprite's original scale.
    DrawEffectGlow(worldX+.7f, worldY+1.3f, 4.3f, {12,15,17,105});
    const float cx = (worldX - cameraX_) * zoom_;
    const float cy = (worldY - cameraY_) * zoom_;
    const float box = 6.0f * zoom_;   // 投出状态：缩小到原来的 3/7
    int width = 0, height = 0;
    if (SDL_QueryTexture(tex, nullptr, nullptr, &width, &height) != 0 || width <= 0 || height <= 0) return;
    const float fit = box / static_cast<float>(std::max(width, height));
    const float drawW = width * fit, drawH = height * fit;
    SDL_FRect dst{cx - drawW * 0.5f, cy - drawH * 0.5f, drawW, drawH};
    const SDL_FPoint center{drawW * 0.5f, drawH * 0.5f};
    MaskedCopy(tex,nullptr,dst,spinDeg);
}

void CS2DRenderer::DrawCrosshair(float cx, float cy,
                                  Uint8 r, Uint8 g, Uint8 b, Uint8 a,
                                  float thickness, bool centerDot,
                                  float length, float gap) {
    SDL_SetRenderDrawBlendMode(renderer_,SDL_BLENDMODE_BLEND);
    const SDL_Color color{r,g,b,a};
    DrawSoftSegment(renderer_,{cx-gap-length,cy},{cx-gap,cy},thickness,0,color);
    DrawSoftSegment(renderer_,{cx+gap,cy},{cx+gap+length,cy},thickness,0,color);
    DrawSoftSegment(renderer_,{cx,cy-gap-length},{cx,cy-gap},thickness,0,color);
    DrawSoftSegment(renderer_,{cx,cy+gap},{cx,cy+gap+length},thickness,0,color);
    if (centerDot) {
        constexpr int segments = 32;
        const float radius = 1.5f * g_uiScale;
        const float outerR = radius + 0.75f;
        const SDL_Color clear{r, g, b, 0};
        std::array<SDL_Vertex, 1 + (segments + 1) * 2> vertices{};
        std::array<int, segments * 9> indices{};
        vertices[0] = {{cx, cy}, color, {0, 0}};
        for (int i = 0; i <= segments; ++i) {
            const float a0 = 6.283185307f * static_cast<float>(i) / static_cast<float>(segments);
            const float ca = std::cos(a0), sa = std::sin(a0);
            vertices[static_cast<size_t>(1 + i * 2)]     = {{cx + ca * radius, cy + sa * radius}, color, {0, 0}};
            vertices[static_cast<size_t>(1 + i * 2 + 1)] = {{cx + ca * outerR, cy + sa * outerR}, clear, {0, 0}};
            if (i < segments) {
                const int in0 = 1 + i * 2;
                const int out0 = in0 + 1;
                const int in1 = in0 + 2;
                const int out1 = in0 + 3;
                const size_t base = static_cast<size_t>(i * 9);
                indices[base + 0] = 0;    indices[base + 1] = in0;  indices[base + 2] = in1;
                indices[base + 3] = in0;  indices[base + 4] = out0; indices[base + 5] = out1;
                indices[base + 6] = in0;  indices[base + 7] = out1; indices[base + 8] = in1;
            }
        }
        SDL_RenderGeometry(renderer_, nullptr, vertices.data(), static_cast<int>(vertices.size()),
                           indices.data(), static_cast<int>(indices.size()));
    }
}

void CS2DRenderer::DrawWeaponStatus(int weaponId, int ammo, int magazine,
                                    int viewW, int viewH) {
    // 右下角武器栏视觉 — 相对视口右下角定位（尺寸随 UI 缩放）
    const float us = g_uiScale;
    const int panelW = static_cast<int>(std::lround(160.0f * us));
    const int panelH = static_cast<int>(std::lround(56.0f * us));
    const int margin = static_cast<int>(std::lround(10.0f * us));
    const int panelX = viewW - panelW - margin;
    const int panelY = viewH - panelH - margin;
    SDL_Rect panel = {panelX, panelY, panelW, panelH};
    SDL_SetRenderDrawColor(renderer_, 18, 28, 38, 240);
    SDL_RenderFillRect(renderer_, &panel);
    SDL_SetRenderDrawColor(renderer_, 200, 155, 60, 200);
    SDL_RenderDrawRect(renderer_, &panel);
    // 底沿金色高亮线
    SDL_SetRenderDrawColor(renderer_, 230, 185, 80, 140);
    SDL_RenderDrawLine(renderer_, panel.x + 2, panel.y + panel.h - 1,
                       panel.x + panel.w - 2, panel.y + panel.h - 1);

    // 图标：按 WeaponId 查表；缺失时回退到武器世界贴图
    SDL_Texture* icon = nullptr;
    if (weaponId > 0 && weaponId < static_cast<int>(weaponIcons_.size())) {
        icon = weaponIcons_[weaponId];
        if (!icon && weaponId < static_cast<int>(weaponSprites_.size())) {
            icon = weaponSprites_[weaponId];
        }
    }
    if (!icon) return;

    int tw = 0, th = 0;
    SDL_QueryTexture(icon, nullptr, nullptr, &tw, &th);
    const int box = static_cast<int>(std::lround(44.0f * us));
    int dw = box;
    int dh = box;
    if (tw > 0 && th > 0) {
        if (tw >= th) {
            dh = std::max(1, static_cast<int>(std::lround(static_cast<float>(box) * th / tw)));
        } else {
            dw = std::max(1, static_cast<int>(std::lround(static_cast<float>(box) * tw / th)));
        }
    }
    const int iconX = panel.x + static_cast<int>(std::lround(10.0f * us)) + box / 2;
    const int iconY = panel.y + panel.h / 2;
    SDL_Rect iconRect = {iconX - dw / 2, iconY - dh / 2, dw, dh};
    SDL_RenderCopy(renderer_, icon, nullptr, &iconRect);

    (void)ammo;
    (void)magazine;
}

// ============================================================================
// 视野遮罩
// ============================================================================

// 几何判定已抽到 VisibilityQuery（不依赖 SDL），渲染器只做转发。
// 见 CS2D/Visibility/VisibilityQuery.hpp：无头仿真与渲染共用同一份实现。
bool CS2DRenderer::HasLineOfSight(float fromX, float fromY, float toX, float toY) const {
    return vis_.HasLineOfSight(fromX, fromY, toX, toY);
}

float CS2DRenderer::ComputeVisibility(float playerX, float playerY, float aimAngle,
                                     float targetX, float targetY) const {
    return vis_.ComputeVisibility(playerX, playerY, aimAngle, targetX, targetY);
}
void CS2DRenderer::CreateSmokeTexture() {
    if (smokeTex_) { SDL_DestroyTexture(smokeTex_); smokeTex_ = nullptr; }
    if (!renderer_) return;

    constexpr int S = 128;
    std::vector<Uint8> px(static_cast<size_t>(S) * S * 4);
    for (int y = 0; y < S; ++y) {
        for (int x = 0; x < S; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / S * 2.0f - 1.0f;
            const float v = (static_cast<float>(y) + 0.5f) / S * 2.0f - 1.0f;
            const float d = std::sqrt(u * u + v * v);
            const float edge = std::clamp(1.0f - d, 0.0f, 1.0f);
            const float n = SmokeFbm(u * 2.4f + 13.0f, v * 2.4f + 7.0f);
            const float a = std::pow(edge, 1.35f) * (0.45f + 0.9f * n);
            const Uint8 alpha = static_cast<Uint8>(std::clamp(a * 255.0f, 0.0f, 255.0f));
            const Uint8 c = static_cast<Uint8>(std::clamp(182.0f + 30.0f * n, 0.0f, 255.0f));
            const size_t idx = (static_cast<size_t>(y) * S + x) * 4;
            px[idx]     = c;
            px[idx + 1] = c;
            px[idx + 2] = static_cast<Uint8>(std::min(255.0f, c + 4.0f));
            px[idx + 3] = alpha;
        }
    }

    smokeTex_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32,
                                  SDL_TEXTUREACCESS_STATIC, S, S);
    if (!smokeTex_) return;
    SDL_UpdateTexture(smokeTex_, nullptr, px.data(), S * 4);
    SDL_SetTextureBlendMode(smokeTex_, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(smokeTex_, SDL_ScaleModeLinear);
}

void CS2DRenderer::DrawFireCells(const std::vector<Vec2>& cells, float x, float y, float radius,
                                float age, float life, float seed, WeaponId weapon) {
    const float active = Tuning::FireEffectiveRadius(radius, age, life);
    const float opacity = std::clamp(age / .12f, 0.0f, 1.0f) * std::clamp(life / .65f, 0.0f, 1.0f);
    if (!renderer_ || cells.empty() || active <= .5f || opacity <= .01f) return;

    constexpr float gridStep = Tuning::FireCellSize;
    constexpr int textureSide = 144;
    const float bound = std::ceil(active / gridStep) * gridStep + gridStep;
    const SDL_FRect dst{(x - bound - cameraX_) * zoom_, (y - bound - cameraY_) * zoom_,
                        2 * bound * zoom_, 2 * bound * zoom_};
    if (dst.x + dst.w < 0 || dst.y + dst.h < 0 || dst.x > viewW_ || dst.y > viewH_) return;

    const int extent = static_cast<int>(bound / gridStep);
    const int side = extent * 2 + 1;
    fireCovered_.assign(static_cast<size_t>(side) * side, 0);
    auto& covered = fireCovered_;
    bool visible = false;
    std::uint64_t maskHash = 14695981039346656037ull;
    for (const Vec2 cell : cells) {
        const float dx = cell.x - x, dy = cell.y - y;
        if (dx * dx + dy * dy > active * active ||
            (visibilityFilter_ && !visibilityFilter_(cell.x, cell.y))) continue;
        const int col = static_cast<int>(std::round(dx / gridStep)) + extent;
        const int row = static_cast<int>(std::round(dy / gridStep)) + extent;
        if (col < 0 || col >= side || row < 0 || row >= side) continue;
        const int cellIdx = row * side + col;
        if (!covered[cellIdx]) {
            covered[cellIdx] = 1;
            maskHash ^= static_cast<std::uint64_t>(cellIdx + 1) * 1099511628211ull;
        }
        visible = true;
    }
    if (!visible) return;
    maskHash ^= static_cast<std::uint64_t>(side) << 32;
    maskHash ^= static_cast<std::uint64_t>(weapon) << 48;

    ++fireFrameCounter_;
    FireTexSlot* chosen = nullptr;
    for (auto& slot : firePool_) {
        if (slot.valid && std::abs(slot.seed - seed) < 1e-4f &&
            std::abs(slot.x - x) < 1.0f && std::abs(slot.y - y) < 1.0f) {
            chosen = &slot;
            break;
        }
    }
    if (!chosen) {
        // 选择空槽或最久未使用的槽位
        chosen = &firePool_[0];
        for (auto& slot : firePool_) {
            if (!slot.valid) { chosen = &slot; break; }
            if (slot.lastUsedFrame < chosen->lastUsedFrame) chosen = &slot;
        }
        chosen->valid = true;
        chosen->seed = seed;
        chosen->x = x;
        chosen->y = y;
        chosen->lastAge = -10.0f;
        chosen->maskHash = 0;
    }
    chosen->lastUsedFrame = fireFrameCounter_;

    if (!chosen->tex) {
        chosen->tex = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32,
                                        SDL_TEXTUREACCESS_STREAMING, textureSide, textureSide);
        if (!chosen->tex) return;
        SDL_SetTextureBlendMode(chosen->tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(chosen->tex, SDL_ScaleModeLinear);
        chosen->lastAge = -10.0f;
    }

    // 30Hz 动画节流 + 可见掩码变化即刻重烘，避免 60~240Hz 下每帧重复 LockTexture 与 41k 次噪声采样
    const bool needRebuild = (chosen->maskHash != maskHash) ||
                             (std::abs(age - chosen->lastAge) >= (1.0f / 30.0f)) ||
                             (life < 0.7f && std::abs(age - chosen->lastAge) >= (1.0f / 45.0f));
    if (!needRebuild) {
        SDL_RenderCopyF(renderer_, chosen->tex, nullptr, &dst);
        return;
    }

    void* locked = nullptr;
    int pitch = 0;
    if (SDL_LockTexture(chosen->tex, nullptr, &locked, &pitch) != 0) return;
    const auto maskAt = [&](int col, int row) -> float {
        if (col < 0 || row < 0 || col >= side || row >= side) return 0;
        return covered[row * side + col];
    };
    const auto smooth = [](float lo, float hi, float value) {
        const float t = std::clamp((value - lo) / (hi - lo), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    const bool incendiary = weapon == WeaponId::GrenadeIncendiary;
    const float heat = std::clamp(life / (incendiary ? Tuning::IncendiaryLife : Tuning::FireLife), 0.0f, 1.0f);
    const float sampleStep = 2 * bound / textureSide;
    for (int v = 0; v < textureSide; ++v) {
        auto* output = static_cast<Uint8*>(locked) + v * pitch;
        const float worldY = y - bound + (v + .5f) * sampleStep;
        const float gy = (worldY - y) / gridStep + extent;
        const int row = static_cast<int>(std::floor(gy));
        const float fy = gy - row;
        for (int u = 0; u < textureSide; ++u, output += 4) {
            const float worldX = x - bound + (u + .5f) * sampleStep;
            const float gx = (worldX - x) / gridStep + extent;
            const int col = static_cast<int>(std::floor(gx));
            const float fx = gx - col;
            output[0] = output[1] = output[2] = output[3] = 0;
            if (!maskAt(col + (fx >= .5f), row + (fy >= .5f))) continue;

            const float upper = maskAt(col, row) * (1 - fx) + maskAt(col + 1, row) * fx;
            const float lower = maskAt(col, row + 1) * (1 - fx) + maskAt(col + 1, row + 1) * fx;
            // Clip to active ground and soften only the outer edge. Neighboring burning cells
            // have full coverage on both sides of their shared boundary.
            const float edge = smooth(.48f, .98f, upper * (1 - fy) + lower * fy);
            const float flow = SmokeNoise(worldX * .084f + seed * 9.0f - age * .52f,
                                          worldY * .091f + age * .86f);
            const float wisps = SmokeNoise(worldX * .22f + flow * 1.4f + age * .36f,
                                           worldY * .19f - age * 1.23f);
            const float glow = smooth(.20f, .82f, .70f * flow + .30f * wisps);
            const float core = smooth(.44f, .82f, .56f * flow + .44f * wisps) * edge;
            output[0] = static_cast<Uint8>(165 + 90 * glow);
            output[1] = static_cast<Uint8>((incendiary ? 27 : 38) + 140 * glow + 60 * core);
            output[2] = static_cast<Uint8>(9 + 47 * glow + 95 * core);
            output[3] = static_cast<Uint8>(255 * edge * opacity * (.40f + .30f * glow + .25f * core) *
                                           (.73f + .27f * heat));
        }
    }
    SDL_UnlockTexture(chosen->tex);
    chosen->lastAge = age;
    chosen->maskHash = maskHash;
    SDL_RenderCopyF(renderer_, chosen->tex, nullptr, &dst);
}

void CS2DRenderer::DrawFlashOverlay(Uint8 alpha, bool dim) {
    if (!renderer_ || alpha == 0) return;
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    const Uint8 level = dim ? 96 : 255;
    SDL_SetRenderDrawColor(renderer_, level, level, level, alpha);
    SDL_Rect full = { 0, 0, viewW_, viewH_ };
    SDL_RenderFillRect(renderer_, &full);
}

void CS2DRenderer::DrawBackpackC4(float worldX, float worldY, float size, float aimAngle,
                                  float timeSec, Uint8 alpha) {
    if (!renderer_ || (visibilityFilter_ && !visibilityFilter_(worldX, worldY))) return;
    const int c4Id = static_cast<int>(WeaponId::C4);
    SDL_Texture* tex = nullptr;
    if (c4Id < static_cast<int>(weaponIcons_.size())) tex = weaponIcons_[c4Id];
    if (!tex && c4Id < static_cast<int>(weaponSprites_.size())) tex = weaponSprites_[c4Id];
    if (!tex) return;
    int tw = 0, th = 0;
    if (SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th) != 0 || tw <= 0 || th <= 0) return;

    // 背在身后：沿朝向的反方向偏移到人物背部。
    // 尺寸刻意小于人物盒（0.62），否则背包会把整个角色盖住，看不出是谁在带包。
    const float cx = (worldX - cameraX_) * zoom_;
    const float cy = (worldY - cameraY_) * zoom_;
    const float back = size * zoom_ * 0.34f;
    const float px = cx - std::cos(aimAngle) * back;
    const float py = cy - std::sin(aimAngle) * back;
    const float box = size * zoom_ * 0.62f;
    float dw = box, dh = box;
    if (tw >= th) dh = box * static_cast<float>(th) / static_cast<float>(tw);
    else          dw = box * static_cast<float>(tw) / static_cast<float>(th);
    // 轻微呼吸感，提示这是「活的携带者」而不是地面贴图
    const float breathe = 1.0f + 0.04f * std::sin(timeSec * 3.0f);
    dw *= breathe;
    dh *= breathe;
    const SDL_FRect dst{px - dw * 0.5f, py - dh * 0.5f, dw, dh};
    // 背包随人物朝向转动（素材原生朝上，与角色同一套 90° 偏移）。
    // 刻意不用 MaskedCopy：那条路径按人物 alpha 几何逐像素剔除，
    // 会把背包切出一堆方块缺口（背包比角色剪影宽）。整块贴图随可见性即可。
    const float deg = aimAngle * 180.0f / 3.14159265f + 90.0f;
    const SDL_FPoint pivot{dw * 0.5f, dh * 0.5f};
    SDL_SetTextureAlphaMod(tex, alpha);
    SDL_RenderCopyExF(renderer_, tex, nullptr, &dst, deg, &pivot, SDL_FLIP_NONE);
    SDL_SetTextureAlphaMod(tex, 255);
}

// 命中反馈：准星处画一个 X（四条短斜线）
void CS2DRenderer::DrawHitMarker(float screenX, float screenY, float scale, Uint8 alpha, SDL_Color color) {
    if (!renderer_ || alpha == 0) return;

    const float inner = 4.f * scale, outer = 9.f * scale;
    const float stroke = std::max(1.f, 1.55f * scale);
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    color.a = alpha;
    for (int x : {-1, 1}) for (int y : {-1, 1}) {
        const SDL_FPoint a{screenX + x * inner, screenY + y * inner};
        const SDL_FPoint b{screenX + x * outer, screenY + y * outer};
        DrawSoftSegment(renderer_, a, b, stroke + 1.8f, 0, {10, 13, 19, Uint8(alpha * .72f)});
        DrawSoftSegment(renderer_, a, b, stroke, 0, color);
    }
}

// 受伤反馈：屏幕四周红色渐隐边框
void CS2DRenderer::DrawDamageVignette(Uint8 alpha) {
    if (!renderer_ || alpha == 0) return;

    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    const int bands = 6;
    const int maxThick = 56;
    for (int i = 0; i < bands; ++i) {
        const int thick = maxThick * (bands - i) / bands;
        const Uint8 a = static_cast<Uint8>(alpha * (i + 1) / bands);
        SDL_SetRenderDrawColor(renderer_, 200, 30, 30, a);

        const int w = viewW_, h = viewH_;
        const SDL_Rect top    = { 0, 0, w, thick };
        const SDL_Rect bottom = { 0, h - thick, w, thick };
        const SDL_Rect left   = { 0, 0, thick, h };
        const SDL_Rect right  = { w - thick, 0, thick, h };
        SDL_RenderFillRect(renderer_, &top);
        SDL_RenderFillRect(renderer_, &bottom);
        SDL_RenderFillRect(renderer_, &left);
        SDL_RenderFillRect(renderer_, &right);
    }
}

void CS2DRenderer::DrawVisionFog(float playerX, float playerY, float aimAngle) {
    const VisibilityQuery::Observer observer{playerX, playerY, aimAngle};
    DrawVisionFogUnion(&observer, 1);
}

void CS2DRenderer::DrawVisionFogUnion(const VisibilityQuery::Observer* observers, std::size_t count,
                                      const std::vector<SmokeField::Volume>& smoke, bool restrictToSharedVision) {
    const Uint64 fogStart = SDL_GetPerformanceCounter();
    lastFogMs_ = 0.0f;
    if (!visionTex_ || visionPixels_.empty() || !world_ || !observers) return;

    const float fogOpacity = EffectiveFogAlpha() / 255.0f;
    const bool clearAir = smoke.empty();
    if (clearAir && fogOpacity <= 0.0f) return;
    const std::array<float, 6> fogView = {
        cameraX_, cameraY_, zoom_, vis_.VisionRadius(), vis_.ConeAngleDeg(), fogOpacity + (restrictToSharedVision ? 2.0f : 0.0f)
    };
    // 将烟雾状态（位置/半径/不透明度/爆破缺口/弹孔，弹孔按 60Hz 量化）纳入缓存签名，
    // 使高刷屏与静态帧在有烟雾时也能复用视野雾纹理，避免每帧重复 129,600 次 CPU 射线投射。
    std::uint64_t smokeSig = 0;
    if (!clearAir) {
        auto mix = [](std::uint64_t& h, std::uint64_t v) {
            h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        };
        smokeSig = static_cast<std::uint64_t>(smoke.size()) + 1ull;
        for (const auto& c : smoke) {
            mix(smokeSig, static_cast<std::uint64_t>(std::lround(c.x * 2.0f)));
            mix(smokeSig, static_cast<std::uint64_t>(std::lround(c.y * 2.0f)));
            mix(smokeSig, static_cast<std::uint64_t>(std::lround(c.inverseRadiusSq * 1e6f)));
            mix(smokeSig, static_cast<std::uint64_t>(std::lround(c.opacity * 64.0f)));
            if (c.blasts) {
                mix(smokeSig, static_cast<std::uint64_t>(c.blasts->size()) | 0xB1A50000ull);
                for (const auto& b : *c.blasts) {
                    mix(smokeSig, static_cast<std::uint64_t>(std::lround(b.x)) ^
                                  (static_cast<std::uint64_t>(std::lround(b.y)) << 16) ^
                                  (static_cast<std::uint64_t>(std::lround(b.remaining * 30.0f)) << 32));
                }
            }
            if (c.bulletHoles) {
                mix(smokeSig, static_cast<std::uint64_t>(c.bulletHoles->size()) | 0x401E0000ull);
                for (const auto& h : *c.bulletHoles) {
                    mix(smokeSig, static_cast<std::uint64_t>(std::lround(h.x1)) ^
                                  (static_cast<std::uint64_t>(std::lround(h.y1)) << 16) ^
                                  (static_cast<std::uint64_t>(std::lround(h.age * 60.0f)) << 32));
                    mix(smokeSig, static_cast<std::uint64_t>(std::lround(h.x2)) ^
                                  (static_cast<std::uint64_t>(std::lround(h.y2)) << 16) ^
                                  (static_cast<std::uint64_t>(std::lround(h.radius * 64.0f)) << 32));
                }
            }
        }
    }
    const SDL_Rect viewport = {0, 0, viewW_, viewH_};
    const bool sameSmoke = (cachedFogHadSmoke_ == !clearAir) && (clearAir || cachedFogSmokeSig_ == smokeSig);
    if (sameSmoke && cachedFogView_ == fogView && cachedFogObservers_.size() == count &&
        std::equal(cachedFogObservers_.begin(), cachedFogObservers_.end(), observers,
            [](const auto& a, const auto& b) { return a.x == b.x && a.y == b.y && a.angle == b.angle; })) {
        SDL_RenderCopy(renderer_, visionTex_, nullptr, &viewport);
        lastFogMs_ = static_cast<float>((SDL_GetPerformanceCounter() - fogStart) * 1000.0 / SDL_GetPerformanceFrequency());
        return;
    }
    cachedFogObservers_.clear();
    for (int y = 0; y < maskH_; ++y) {
        const float worldY = cameraY_ + (y + 0.5f) * VISION_MASK_SCALE / zoom_;
        for (int x = 0; x < maskW_; ++x) {
            const float worldX = cameraX_ + (x + 0.5f) * VISION_MASK_SCALE / zoom_;
            const size_t idx = (static_cast<size_t>(y) * maskW_ + x) * 4;
            if (clearAir) {
                const float visible = vis_.ComputeVisibilityUnion(observers, count, worldX, worldY);
                visionPixels_[idx]     = VISION_FOG_R;
                visionPixels_[idx + 1] = VISION_FOG_G;
                visionPixels_[idx + 2] = VISION_FOG_B;
                visionPixels_[idx + 3] = static_cast<Uint8>(std::lround(255.0f * (1.0f - visible) * fogOpacity));
                continue;
            }
            float cloudClear = 1.0f, wake = 0.f;
            for (const auto& cloud : smoke)
                cloudClear *= 1.0f - cloud.DensityAt(worldX, worldY, &wake);

            const auto sight = vis_.ComputeSmokeSight(observers, count, smoke, worldX, worldY);
            // Free camera panning must not expose an unobserved smoke cloud
            // (or its live blast/bullet holes) as extra tactical information.
            if (restrictToSharedVision && sight.geometry <= 0.0f) {
                visionPixels_[idx] = VISION_FOG_R;
                visionPixels_[idx + 1] = VISION_FOG_G;
                visionPixels_[idx + 2] = VISION_FOG_B;
                visionPixels_[idx + 3] = static_cast<Uint8>(std::lround(255.0f * fogOpacity));
                continue;
            }

            // The ray already includes the density at its destination. Allocate
            // that part to cloud color and use the remaining occlusion as shadow.
            const float transmission = std::min(sight.Transmission(), cloudClear);
            const float fogWeight = (1.0f - sight.geometry) * fogOpacity * transmission;
            const float obscuredWeight = cloudClear - transmission;
            const float cloudWeight = 1.0f - cloudClear;
            const float opacity = fogWeight + obscuredWeight + cloudWeight;
            const float cloudGray = cloudWeight > 0.0f
                ? 184.0f + 20.0f * SmokeNoise(worldX * .065f, worldY * .065f) + 38.f * wake : 0.0f;
            const auto channel = [&](float fog, float cloud) -> Uint8 {
                if (opacity <= 0.0f) return 0;
                return static_cast<Uint8>(std::lround((fog * (fogWeight + obscuredWeight) +
                                                       cloud * cloudWeight) / opacity));
            };
            visionPixels_[idx]     = channel(VISION_FOG_R, cloudGray);
            visionPixels_[idx + 1] = channel(VISION_FOG_G, cloudGray);
            visionPixels_[idx + 2] = channel(VISION_FOG_B, cloudGray + 5.0f);
            visionPixels_[idx + 3] = static_cast<Uint8>(std::lround(255.0f * opacity));
        }
    }

    if (SDL_UpdateTexture(visionTex_, nullptr, visionPixels_.data(), maskW_ * 4) == 0) {
        cachedFogView_ = fogView;
        cachedFogObservers_.assign(observers, observers + count);
        cachedFogHadSmoke_ = !clearAir;
        cachedFogSmokeSig_ = smokeSig;
    }
    SDL_RenderCopy(renderer_, visionTex_, nullptr, &viewport);
    lastFogMs_ = static_cast<float>((SDL_GetPerformanceCounter() - fogStart) * 1000.0 / SDL_GetPerformanceFrequency());
}

// ============================================================================
// 计分板 / 雷达
// ============================================================================

void CS2DRenderer::DrawScoreboard(int total, int kills, int deaths, int viewW, int viewH) {
    char buf[128];
    snprintf(buf, sizeof(buf), "人数: %d    击杀: %d    阵亡: %d", total, kills, deaths);
    // 屏幕顶端正中黑底半透明条
    const int barW = 500, barH = 28;
    const int bx = (viewW - barW) / 2, by = 8;
    SDL_Rect rect = {bx, by, barW, barH};
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 140);
    SDL_RenderFillRect(renderer_, &rect);
    SDL_SetRenderDrawColor(renderer_, 200, 200, 200, 120);
    SDL_RenderDrawRect(renderer_, &rect);

    // 用内置字体（简单方式：直接渲染文字省略；这里仅画背景条，文字由 ImGui 层覆盖更好）
    // 但为简单，这里用 SDL 无字体渲染；实际文字在 CS2DGame::Render 中由 ImGui DrawList 追加
    // 此处仅留作位
}

void CS2DRenderer::DrawRadarHUD(float playerX, float playerY, float playerAngle,
    const std::vector<RadarDot>& dots, float mapW, float mapH,
    bool playerCentered, bool rotateWithPlayer, bool blendBg, int bgAlpha,
    int hudSize, float mapZoom, bool showCenterRadar, int viewW, int viewH, bool fullMap, SDL_Texture* previewMap) {
    if (!renderer_ || mapW <= 0 || mapH <= 0) return;
    const int size = std::clamp(hudSize, 24, std::max(24, std::min(viewW, viewH) - 16));
    const float hudScale = fullMap ? viewH / kDesignH : g_uiScale;
    const int margin = std::max(4, static_cast<int>(std::lround(8 * hudScale)));
    const float x = showCenterRadar ? (viewW-size)*.5f : static_cast<float>(margin);
    const float y = showCenterRadar ? (viewH-size)*.5f : static_cast<float>(margin);
    const float half = size*.5f;
    const int frameIndex = showCenterRadar || fullMap ? 1 : 0;
    auto*& frameTexture = radarFrameTex_[frameIndex];
    if (!frameTexture || radarFrameSize_[frameIndex] != size) {
        if (frameTexture) SDL_DestroyTexture(frameTexture);
        frameTexture = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, size, size);
        radarFrameSize_[frameIndex] = size;
        if (!frameTexture) return;
        SDL_SetTextureBlendMode(frameTexture, SDL_BLENDMODE_BLEND);
    }
    SDL_Texture* oldTarget = SDL_GetRenderTarget(renderer_);
    SDL_Rect oldViewport, oldClip;
    SDL_RenderGetViewport(renderer_, &oldViewport);
    SDL_RenderGetClipRect(renderer_, &oldClip);
    const bool clipped = SDL_RenderIsClipEnabled(renderer_) == SDL_TRUE;
    SDL_BlendMode oldBlend;
    SDL_GetRenderDrawBlendMode(renderer_, &oldBlend);
    Uint8 oldR, oldG, oldB, oldA;
    SDL_GetRenderDrawColor(renderer_, &oldR, &oldG, &oldB, &oldA);
    float oldScaleX, oldScaleY;
    SDL_RenderGetScale(renderer_, &oldScaleX, &oldScaleY);
    SDL_SetRenderTarget(renderer_, frameTexture);
    SDL_RenderSetViewport(renderer_, nullptr);
    SDL_RenderSetClipRect(renderer_, nullptr);
    SDL_RenderSetScale(renderer_, 1, 1);
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(renderer_, fullMap ? 15 : 0, fullMap ? 19 : 0, fullMap ? 25 : 0, fullMap ? 225 : 0);
    SDL_RenderClear(renderer_);
    const float zoom = mapZoom >= .5f && mapZoom <= 8 ? mapZoom : 1;
    const float scale = size * zoom / std::max(mapW, mapH);
    const float centerX = playerCentered ? playerX : mapW*.5f;
    const float centerY = playerCentered ? playerY : mapH*.5f;
    const float angle = rotateWithPlayer ? -playerAngle - 1.570796327f : 0;
    const float cs = std::cos(angle), sn = std::sin(angle);
    auto point = [&](float wx, float wy) {
        const float dx = (wx-centerX)*scale, dy = (wy-centerY)*scale;
        return SDL_FPoint{half + dx*cs-dy*sn, half + dx*sn+dy*cs};
    };
    SDL_Texture* mapTexture = previewMap ? previewMap : radarMapTex_;
    if (mapTexture) {
        const SDL_Color color{255,255,255,255};
        const SDL_FRect bounds = previewMap ? SDL_FRect{0, 0, mapW, mapH} : radarWorldRect_;
        const float right = bounds.x + bounds.w, bottom = bounds.y + bounds.h;
        const SDL_Vertex vertices[] = {{point(bounds.x,bounds.y),color,{0,0}},
            {point(right,bounds.y),color,{1,0}}, {point(right,bottom),color,{1,1}},
            {point(bounds.x,bottom),color,{0,1}}};
        const int indices[] = {0,1,2,0,2,3};
        SDL_BlendMode textureBlend;
        Uint8 tr,tg,tb,ta;
        SDL_GetTextureBlendMode(mapTexture, &textureBlend);
        SDL_GetTextureColorMod(mapTexture, &tr,&tg,&tb);
        SDL_GetTextureAlphaMod(mapTexture, &ta);
        SDL_SetTextureBlendMode(mapTexture, SDL_BLENDMODE_NONE);
        SDL_SetTextureColorMod(mapTexture,255,255,255);
        SDL_SetTextureAlphaMod(mapTexture,255);
        SDL_RenderGeometry(renderer_,mapTexture,vertices,4,indices,6);
        SDL_SetTextureBlendMode(mapTexture, textureBlend);
        SDL_SetTextureColorMod(mapTexture,tr,tg,tb);
        SDL_SetTextureAlphaMod(mapTexture,ta);
    }
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    auto dot = [&](SDL_FPoint p, float radius, SDL_Color color) {
        SDL_SetRenderDrawColor(renderer_,color.r,color.g,color.b,color.a);
        for (int row = -static_cast<int>(std::ceil(radius)); row <= static_cast<int>(std::ceil(radius)); ++row) {
            const float extent = std::sqrt(std::max(0.0f,radius*radius-row*row));
            SDL_RenderDrawLineF(renderer_,p.x-extent,p.y+row,p.x+extent,p.y+row);
        }
    };
    const float dotRadius = std::clamp(1.5f+.5f*(zoom-1),1.5f,4.5f) * std::max(.7f,hudScale);
    const auto self = point(playerX,playerY);
    dot(self,dotRadius+2,{255,255,255,255});
    dot(self,dotRadius+1,{8,12,16,255});
    dot(self,dotRadius,{255,255,255,255});
    for (const auto& d : dots) {
        const auto p = point(d.x,d.y);
        if (d.shape == RadarDot::Shape::Circle) {
            dot(p,dotRadius+1,{8,12,16,d.alpha});
            dot(p,dotRadius,{d.r,d.g,d.b,d.alpha});
            continue;
        }
        if (d.shape == RadarDot::Shape::Enemy) {
            const int radius = std::max(3, int(dotRadius) + 1);
            for (int edge : {1, 0}) {
                SDL_SetRenderDrawColor(renderer_, edge ? 12 : d.r, edge ? 16 : d.g, edge ? 22 : d.b, d.alpha);
                for (int y = -radius-edge; y <= radius+edge; ++y) {
                    const float span = (y + radius + edge) * .55f + edge;
                    SDL_RenderDrawLineF(renderer_, p.x-span, p.y+y, p.x+span, p.y+y);
                }
            }
            continue;
        }
        if (d.shape == RadarDot::Shape::TacticalPing) {
            const float cross = std::max(3.5f, 4.5f * hudScale);
            SDL_SetRenderDrawColor(renderer_, d.r, d.g, d.b, d.alpha);
            SDL_RenderDrawLineF(renderer_, p.x - cross, p.y, p.x + cross, p.y);
            SDL_RenderDrawLineF(renderer_, p.x, p.y - cross, p.x, p.y + cross);
            const float pulse = 2.0f + 4.0f * (0.5f + 0.5f * std::sin(SDL_GetTicks() * 0.010f));
            const float ring = cross + pulse;
            SDL_SetRenderDrawColor(renderer_, d.r, d.g, d.b, static_cast<Uint8>(d.alpha * 0.85f));
            for (int i = 0; i < 28; ++i) {
                const float a = i * 6.2831853f / 28, b = (i + 1) * 6.2831853f / 28;
                SDL_RenderDrawLineF(renderer_, p.x + std::cos(a) * ring, p.y + std::sin(a) * ring,
                                    p.x + std::cos(b) * ring, p.y + std::sin(b) * ring);
            }
            continue;
        }
        const float radius = std::max(3.5f, 5.0f*hudScale);
        // 携带者与掉落的 C4 都用真实 C4 素材的小图标表示（取代旧的菱形/方块标记）。
        // 方框标记 C4，掉落时叠加脉冲环。
        if (d.shape == RadarDot::Shape::Carrier || d.shape == RadarDot::Shape::DroppedBomb) {
            const int c4Id = static_cast<int>(WeaponId::C4);
            SDL_Texture* icon = nullptr;
            if (c4Id < static_cast<int>(weaponIcons_.size())) icon = weaponIcons_[c4Id];
            if (!icon && c4Id < static_cast<int>(weaponSprites_.size())) icon = weaponSprites_[c4Id];
            const bool dropped = d.shape == RadarDot::Shape::DroppedBomb;
            const float half = std::max(5.f,(dropped?7.f:6.f)*hudScale);
            const SDL_FRect frame{p.x-half,p.y-half,2*half,2*half};
            SDL_SetRenderDrawColor(renderer_,13,18,23,d.alpha);
            SDL_RenderFillRectF(renderer_,&frame);
            SDL_SetRenderDrawColor(renderer_,255,191,74,d.alpha);
            SDL_RenderDrawRectF(renderer_,&frame);
            if (icon) {
                int tw = 0, th = 0;
                if (SDL_QueryTexture(icon, nullptr, nullptr, &tw, &th) == 0 && tw > 0 && th > 0) {
                    // 「非常小」：携带者约 7px，掉落物约 10px（随 HUD 缩放）
                    const float box = (dropped ? 10.0f : 7.0f) * std::max(.75f, hudScale);
                    float dw = box, dh = box;
                    if (tw >= th) dh = box * static_cast<float>(th) / static_cast<float>(tw);
                    else          dw = box * static_cast<float>(tw) / static_cast<float>(th);
                    SDL_SetTextureBlendMode(icon, SDL_BLENDMODE_BLEND);
                    SDL_SetTextureAlphaMod(icon, d.alpha);
                    const SDL_FRect dst{p.x - dw * 0.5f, p.y - dh * 0.5f, dw, dh};
                    SDL_RenderCopyF(renderer_, icon, nullptr, &dst);
                    SDL_SetTextureAlphaMod(icon, 255);
                }
            } else {
                // 素材缺失兜底：保留一个橙色小方块，绝不回退成旧菱形
                const SDL_FRect rect{p.x-radius*.6f,p.y-radius*.6f,radius*1.2f,radius*1.2f};
                SDL_SetRenderDrawColor(renderer_,d.r,d.g,d.b,d.alpha);
                SDL_RenderFillRectF(renderer_,&rect);
            }
            if (!dropped) continue;
        }
        const float pulse = d.shape == RadarDot::Shape::DroppedBomb ?
            1.5f + 2.0f*(.5f+.5f*std::sin(SDL_GetTicks()*0.005f)) : 2.0f;
        const float ring = radius+pulse;
        SDL_SetRenderDrawColor(renderer_,d.r,d.g,d.b,static_cast<Uint8>(d.alpha*.7f));
        for (int i=0;i<40;++i) {
            const float a=i*6.2831853f/40, b=(i+1)*6.2831853f/40;
            SDL_RenderDrawLineF(renderer_,p.x+std::cos(a)*ring,p.y+std::sin(a)*ring,
                p.x+std::cos(b)*ring,p.y+std::sin(b)*ring);
        }
    }
    SDL_SetRenderTarget(renderer_,oldTarget);
    SDL_RenderSetScale(renderer_,oldScaleX,oldScaleY);
    SDL_RenderSetViewport(renderer_,&oldViewport);
    SDL_RenderSetClipRect(renderer_,clipped ? &oldClip : nullptr);
    SDL_SetRenderDrawBlendMode(renderer_,SDL_BLENDMODE_BLEND);
    // Circular texture mesh with an antialiased outer ring clips every radar layer.
    constexpr int segments = 128;
    std::array<SDL_Vertex,1+segments*2> mesh{};
    std::array<int,segments*9> indices{};
    const float radius = half-1;
    const auto opacity = static_cast<Uint8>(blendBg ? std::clamp(bgAlpha, 0, 255) : 255);
    mesh[0] = {{x+half,y+half},{255,255,255,opacity},{.5f,.5f}};
    for (int i=0; i<segments; ++i) {
        const float a = 6.283185307f*i/segments;
        for (int ring=0;ring<2;++ring) {
            const float rr = radius+ring;
            mesh[1+i*2+ring] = {{x+half+std::cos(a)*rr,y+half+std::sin(a)*rr},
                {255,255,255,static_cast<Uint8>(ring ? 0 : opacity)},
                {.5f+std::cos(a)*rr/size,.5f+std::sin(a)*rr/size}};
        }
        const int inner=1+i*2, outer=inner+1, next=1+((i+1)%segments)*2;
        const int tris[] = {0,inner,next,inner,outer,next+1,inner,next+1,next};
        std::copy(std::begin(tris),std::end(tris),indices.begin()+i*9);
    }
    SDL_RenderGeometry(renderer_,frameTexture,mesh.data(),static_cast<int>(mesh.size()),indices.data(),static_cast<int>(indices.size()));
    SDL_SetRenderDrawColor(renderer_,130,150,168,220);
    for (int i=0;i<segments;++i) {
        const float a=6.283185307f*i/segments, b=6.283185307f*(i+1)/segments;
        SDL_RenderDrawLineF(renderer_,x+half+std::cos(a)*radius,y+half+std::sin(a)*radius,
            x+half+std::cos(b)*radius,y+half+std::sin(b)*radius);
    }
    SDL_SetRenderDrawColor(renderer_,oldR,oldG,oldB,oldA);
    SDL_SetRenderDrawBlendMode(renderer_,oldBlend);
}

// ============================================================================
// 回退方块
// ============================================================================

void CS2DRenderer::DrawTileFallback(int gid, const SDL_Rect& dst) const {
    const int hash = (gid * 2654435761u) & 0xFFFFFF;
    const Uint8 r = static_cast<Uint8>((hash >> 16) & 0xFF);
    const Uint8 g = static_cast<Uint8>((hash >> 8)  & 0xFF);
    const Uint8 b = static_cast<Uint8>(hash         & 0xFF);
    SDL_SetRenderDrawColor(renderer_, r, g, b, 255);
    SDL_RenderFillRect(renderer_, &dst);
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 60);
    SDL_RenderDrawRect(renderer_, &dst);
}
