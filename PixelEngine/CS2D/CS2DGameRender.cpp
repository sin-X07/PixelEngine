#include "CS2DGame.hpp"
#include "CS2DRenderer.hpp"
#include "BattlefieldVfx.hpp"
#include <algorithm>
#include <cmath>

// ============================================================================
// 客户端渲染接线（不在 PixelSim 无头仿真库内编译）
// ============================================================================

bool CS2DGame::LoadMap(const std::string& resolvedTMJPath, CS2DRenderer* renderer,
                       bool resetMatch, const MatchLoading::Progress& progress) {
    renderer_ = renderer;
    const float visionRadius = renderer_ ? renderer_->GetVisionRadius() : Tuning::VisionRadius;
    if (!LoadMapHeadless(resolvedTMJPath, resetMatch, visionRadius)) {
        return false;
    }
    if (renderer_) {
        MatchLoading::Report(progress, MatchLoading::Step::Background);
        renderer_->SetWorld(world_.get(), false, progress);
        visibility_.SetVisionRadius(renderer_->GetVisionRadius());
    }
    return true;
}

void CS2DGame::RenderMapPreview(int viewW, int viewH,
                                float centerX, float centerY, float zoom,
                                bool clampToMap) {
    if (!renderer_ || !world_) return;
    renderer_->SetViewportSize(viewW, viewH);
    renderer_->SetPreviewCamera(centerX, centerY, zoom, clampToMap);
    renderer_->DrawWorld();
}

void CS2DGame::SnapCameraToLocal() {
    if (renderer_) renderer_->ResetCamera();
}

void CS2DGame::PrepareCamera(int viewW, int viewH, float interpolation) {
    if (!renderer_ || !world_) return;
    view_.renderInterpolation_ = std::clamp(interpolation, 0.0f, 1.0f);
    if (IsDeathFreeze()) {
        view_.cameraPrepared_ = true;
        return;
    }
    if (view_.ConsumePendingCameraReset() || !view_.viewHistoryValid_) {
        renderer_->ResetCamera();
    }
    const auto& local = LocalActor();
    const auto playerView = GetActorView(local);
    Presentation::ScopeView scope = GetRenderScopeView();
    const float blend = view_.viewHistoryValid_ ? view_.renderInterpolation_ : 1.0f;
    const float renderEdge = view_.previousEdgeZoom_ + (view_.edgeZoom_ - view_.previousEdgeZoom_) * blend;
    const float edgeFactor = renderEdge <= 1 ? 1.12f + (.70f-1.12f)*renderEdge : .70f + (.50f-.70f)*(renderEdge-1);
    const bool bombView = IsSpectating() && view_.specMode_ == SpectateMode::Bomb;
    const float cone = bombView ? 360.0f : Tuning::VisionConeDeg *
        (1.0f + (Tuning::EdgeZoomFovAngleMul - 1.0f) * std::min(renderEdge,1.0f));
    renderer_->SetConeAngleDeg(cone);
    visibility_.SetConeAngleDeg(cone);
    if (IsSpectating()) {
        const Player* target = GetSpectatedPlayer();
        const auto targetView = target ? GetActorView(*target) : playerView;
        const float x = bombView ? bombX_ : view_.specMode_ == SpectateMode::Free ? view_.specFreeX_ : targetView.x;
        const float y = bombView ? bombY_ : view_.specMode_ == SpectateMode::Free ? view_.specFreeY_ : targetView.y;
        // Follow the observed actor's own view direction, rather than the dead local player's input.
        if (target && view_.specMode_ == SpectateMode::Follow) {
            const float aimDistance = std::clamp(target->aimDistance, 0.0f, 240.0f);
            const float shift = aimDistance * Tuning::CameraLookShift;
            renderer_->UpdateCamera(x + std::cos(targetView.aimAngle) * shift,
                                    y + std::sin(targetView.aimAngle) * shift, viewW, viewH, edgeFactor);
        } else {
            renderer_->UpdateCamera(x,y,viewW,viewH,edgeFactor);
        }
    } else {
        const float lensRadius = Presentation::kScopeCircleRadiusFrac * std::min(viewW,viewH) * scope.transition;
        // A short kick along the firing axis leaves lateral counter-steering readable.
        const float kick = view_.GetShotFeedback(local).kick * (.66f + .45f * view_.recoilShake_) *
                           (reducedShake ? .15f : 1.f) * (1.f - .6f * scope.transition);
        renderer_->UpdatePlayerCamera(playerView.x,playerView.y,local.size,
            GetRenderAimX(),GetRenderAimY(),viewW,viewH,edgeFactor,std::max(8.0f,lensRadius),
            {-view_.shotDirection_.x * kick, -view_.shotDirection_.y * kick});
    }
    visibility_.SetVisionRadius(renderer_->GetVisionRadius());

    view_.cameraPrepared_ = true;
    view_.cameraScopeSettled_ = !scope.active && std::abs(scope.zoomMultiplier - 1.0f) < 0.001f &&
        renderer_->CameraSettled();
}

void CS2DGame::Render(int viewW, int viewH, bool hudVisible) {
    if (!renderer_ || !world_)
        return;
    if (!view_.cameraPrepared_)
        PrepareCamera(viewW, viewH);
    view_.cameraPrepared_ = false;
    const Presentation::ScopeView scope = GetRenderScopeView();

    // 镜内沿用扇形视野，镜外叠加雾遮罩。
    const float scopeRadiusPx =
        Presentation::kScopeCircleRadiusFrac * static_cast<float>(std::min(viewW, viewH));

    DrawWorldPass(false, hudVisible);

    // 开镜覆盖层：世界雾之后、闪光覆盖之前（契约 v1.3）
    // 圆心用「准星世界点投影到屏幕」而不是虚拟光标，避免相机被地图边界钳制时镜筒错位。
    // 大十字线宽来自设置；中心缺口在「移动扩散」开启时随移动量张开。
    const auto& local = LocalActor();
    if (scope.transition > .001f && local.alive) {
        Presentation::ScopeOverlayParams op;
        op.scope = scope;
        op.motionBlur = view_.aimMotionBlur_;
        op.centerX = (GetRenderAimX() - renderer_->GetCameraX()) * renderer_->GetZoom();
        op.centerY = (GetRenderAimY() - renderer_->GetCameraY()) * renderer_->GetZoom();
        op.radiusPx = scopeRadiusPx;
        op.crossThickness = view_.scopeCrossThickness_;
        op.crossGap = Presentation::ComputeScopeCrossGap(GetCrosshairBloom(), view_.scopeCrossDynamic_);
        if (renderer_->BeginScopeScene(GetRenderAimX(),GetRenderAimY(),op.centerX,op.centerY,scope.zoomMultiplier)) {
            DrawWorldPass(true, hudVisible);
            renderer_->EndScopeScene();
            const float aperture = op.radiusPx * scope.transition;
            renderer_->DrawScopeScene(op.centerX,op.centerY,aperture,scope.transition);
        }
        renderer_->DrawScopeOverlay(op);
        const auto playerView = GetActorView(local);
        const float scopeWorldRadius = scopeRadiusPx / std::max(0.001f, renderer_->GetZoom());
        const float lensDistance = std::hypot(playerView.x - GetRenderAimX(),
                                              playerView.y - GetRenderAimY());
        if (lensDistance > scopeWorldRadius + local.size) {
            renderer_->SetVisibilityFilter([this,playerView](float x,float y) {
                return visibility_.HasLineOfSight(playerView.x, playerView.y, x, y);
            }, CS2DRenderer::VisibilityLayer::Observer);
            auto sp = MakeActorDrawParams(local);
            sp.alpha = static_cast<Uint8>(std::lround(255.0f * (1.0f - SmokeOpacityAt(sp.x, sp.y))));
            renderer_->DrawCharacter(sp);
            renderer_->SetVisibilityFilter({});
        }
    }

    // 闪光致盲（最上层）：致盲期间完全丧失视野，最后 0.4s 快速淡出
    const auto* observed = GetSpectatedPlayer();
    const auto& flashViewer = observed ? *observed : local;
    if (flashViewer.flashTimer > 0.0f && !IsDeathFreeze() && (!IsSpectating() || observed)) {
        const float fade = std::clamp(flashViewer.flashTimer / 0.4f, 0.0f, 1.0f);
        const float peak = std::clamp(flashViewer.flashPeak > 0.0f ? flashViewer.flashPeak : 1.0f, 0.0f, 1.0f);
        renderer_->DrawFlashOverlay(static_cast<Uint8>(255.0f * fade * peak), dimFlash);
    }
}

SpriteDrawParams CS2DGame::MakeActorDrawParams(const Player& actor) const {
    SpriteDrawParams sp;
    const auto view = GetActorView(actor);
    sp.x = view.x;
    sp.y = view.y;
    sp.size = actor.size;
    sp.aimAngle = !actor.alive ? actor.aimAngle :
        (actor.id == localActorId_ ? GetRenderAimAngle() : view.aimAngle);
    sp.spriteKey = actor.AppearanceKey();
    sp.weaponSlot = ActorPoseSlot(actor);
    sp.weaponId = static_cast<int>(sp.weaponSlot == 4 ? WeaponId::C4 : actor.CurrentWeapon().id);
    sp.meleeSwing = actor.shootAnimTimer / .12f;
    if (sp.weaponSlot != 4) sp.shot = view_.GetShotFeedback(actor);
    sp.animState = static_cast<int>(actor.alive ? actor.animState : AnimState::Dead);
    sp.animTimer = view.animTimer;
    sp.hostile = IsHostile(LocalActor(), actor);
    sp.localPlayer = actor.id == localActorId_;
    if (sp.localPlayer && sp.weaponSlot == 2)
        sp.knifeModel = LoadoutForTeam(actor.team).knife;
    if(sp.weaponSlot>=0 && sp.weaponSlot<3) {
        sp.skin=actor.equipment[sp.weaponSlot].skin;
        if(sp.skin && sp.skin->knife)sp.knifeModel=sp.skin->knife;
    }
    if (actor.alive && actor.id >= 0 && actor.id < kMaxActors && sp.weaponSlot >= 0 && sp.weaponSlot < 3) {
        const auto &motion = view_.motion_[actor.id];
        sp.meleeSwing = std::max(sp.meleeSwing, 1 - motion.swingAge / .16f);
        sp.pose = Presentation::SamplePose(motion, actor.CurrentWeapon(), sp.knifeModel, sp.aimAngle, actor.vx,
                                           actor.vy, GetReloadProgressFor(actor.id), sp.meleeSwing,
                                           sp.shot.kick, reducedShake);
    }
    if(actor.id>=0 && actor.id<kMaxActors){
        const auto& body=view_.bodyMotion_[actor.id];
        const auto& motion=view_.motion_[actor.id];
        int style=sp.localPlayer && actor.id==HomeActorId()?LoadoutForTeam(actor.team).uniform:view_.Uniform(actor.id);
        sp.body=Operators::sample(body,motion,actor.id,CharacterFrames::Row(sp.spriteKey),sp.weaponSlot,
            actor.CurrentWeapon(),sp.aimAngle,GetReloadProgressFor(actor.id),
            sp.meleeSwing,sp.shot.kick,actor.scopeEngagement,reducedShake,!actor.alive,actor.deathTimer,style,sp.pose);
    }
    return sp;
}

void CS2DGame::DrawWorldPass(bool lens, bool hudVisible) {
    using VisibilityLayer = CS2DRenderer::VisibilityLayer;
    renderer_->DrawWorld();
    renderer_->DrawAtmosphere(clockSec_,effectsQuality);

    const auto& local = LocalActor();
    const bool freeView = IsSpectating() && view_.specMode_ == SpectateMode::Free;
    const Player* followed = GetSpectatedPlayer();
    const auto observerView = GetActorView(followed ? *followed : local);
    const bool bombView = view_.specMode_ == SpectateMode::Bomb && IsSpectating();
    const float observerX = bombView ? bombX_ : freeView ? view_.specFreeX_ : observerView.x;
    const float observerY = bombView ? bombY_ : freeView ? view_.specFreeY_ : observerView.y;
    const float observerAngle = followed ? observerView.aimAngle : GetRenderAimAngle();

    // All live-match free spectators share only living teammates' view cones.
    // When no teammate survives, there are no observers (not even the corpse).
    VisibilityQuery::Observer freeObservers[VisibilityQuery::kMaxObservers];
    std::size_t freeObserverCount = 0;
    if (freeView) {
        freeObserverCount = CollectFreeSpectateObservers(freeObservers,
                                                        VisibilityQuery::kMaxObservers);
    }
    const VisibilityQuery::Observer singleObserver{observerX, observerY, observerAngle};
    const auto* observers = freeView ? freeObservers : &singleObserver;
    const std::size_t observerCount = freeView ? freeObserverCount : 1;
    static thread_local std::vector<SmokeField::Volume> smokeVolumes;
    smokeVolumes.clear();
    smokeVolumes.reserve(smokes_.size());
    for (const auto& smoke : smokes_) {
        const auto volume = smoke.Optics(&smokeBlasts_, &smokeBulletHoles_);
        if (volume.opacity > 0.0f) smokeVolumes.push_back(volume);
    }
    const auto sightAt = [&](float x, float y) {
        return visibility_.ComputeSmokeSight(observers, observerCount, smokeVolumes, x, y);
    };
    const auto worldVisible = [&](float x, float y) {
        if (bombView)
            return visibility_.HasLineOfSight(observerX, observerY, x, y) &&
                   !SegmentBlockedBySmoke(observerX, observerY, x, y);
        return sightAt(x, y).throughSmoke > 0.0f;
    };
    const auto actorVisible = [&](float x, float y) {
        return bombView ? visibility_.HasLineOfSight(observerX, observerY, x, y)
                        : visibility_.ComputeVisibilityUnion(observers, observerCount, x, y) > 0.0f;
    };
    const auto ownBodyVisible = [&](float x, float y) {
        return visibility_.HasLineOfSight(observerX, observerY, x, y);
    };
    renderer_->SetVisibilityFilter(worldVisible);

    if (effectsQuality > 0)
        for (const auto &mark : view_.scorches_) {
            if (mark.life <= 0 || !worldVisible(mark.x, mark.y))
                continue;
            const float fade = std::min(1.f, mark.life * .65f);
            const float age = 6.f - mark.life, radius = mark.bomb ? 24.f : 12.f;
            renderer_->DrawEffectGlow(mark.x, mark.y, radius, {31, 24, 20, Uint8(156 * fade)});
            if (effectsQuality < 2)
                continue;
            for (int i = 0; i < 9; ++i) {
                float c = std::cos(i * 2.4f), s = std::sin(i * 2.4f);
                float r = radius * (.27f + .06f * (i % 5));
                float x = mark.x + c * r, y = mark.y + s * r;
                if (!visibility_.HasLineOfSight(mark.x, mark.y, x, y))
                    continue;
                renderer_->DrawEffectSegment(x, y, mark.x, mark.y, 2.8f, {38, 27, 21, 0},
                                             {39, 24, 19, Uint8(77 * fade)});
                if (age > 1.8f)
                    continue;
                const float u = age / 1.8f;
                x += u * 4;
                y -= u * (4 + i);
                if (visibility_.HasLineOfSight(mark.x, mark.y, x, y))
                    renderer_->DrawEffectGlow(x, y, 1 + 3 * u, {182, 156, 118, Uint8(72 * (1 - u))});
            }
        }

    // 燃烧弹留下的火区（在地面层、角色之下）
    for (const auto &f : fires_) {
        renderer_->DrawFireCells(f.cells, f.x, f.y, f.radius, f.age, f.life, f.seed, f.weapon);
    }

    const bool showLocalDeath = IsDeathFreeze();
    const bool scopedBody = local.alive && GetRenderScopeView().transition > .001f;
    const auto isTeammate = [&](const Player& actor) {
        return &actor != &local && mode_ != MatchMode::DeathMatch &&
               local.team != Team::None && actor.team == local.team;
    };
    bool reuseActorVisibility = false;
    for (const auto& actor : actors_) {
        if (!actor.IsActive() || !actor.netVisible || &actor == followed || isTeammate(actor)) continue;
        if (!actor.alive && actor.deathTimer > CharacterFrames::CorpseSeconds) continue;

        if (&actor == &local) {
            if (showLocalDeath || IsSpectating()) continue;
            if (!lens && scopedBody) continue;
            const SpriteDrawParams sp = MakeActorDrawParams(actor);
            renderer_->SetVisibilityFilter(ownBodyVisible, VisibilityLayer::Observer);
            renderer_->DrawCharacter(sp);
            if (ActorHasC4(actor))
                renderer_->DrawBackpackC4(sp.x, sp.y, sp.size, sp.aimAngle, clockSec_, sp.alpha);
            renderer_->SetVisibilityFilter(worldVisible, VisibilityLayer::World, true);
            continue;
        }

        const SpriteDrawParams sp = MakeActorDrawParams(actor);
        renderer_->SetVisibilityFilter(actorVisible, VisibilityLayer::Actors, reuseActorVisibility);
        reuseActorVisibility = true;
        renderer_->DrawCharacter(sp);
        if (ActorHasC4(actor))
            renderer_->DrawBackpackC4(sp.x, sp.y, sp.size, sp.aimAngle, clockSec_, sp.alpha);
        renderer_->SetVisibilityFilter(worldVisible, VisibilityLayer::World, true);
    }

    // 枪弹视觉段：玩法层已生成的唯一数据源，UI 只绘制（契约 v1 第 6 节）
    renderer_->DrawBulletVisuals(GetBulletVisuals());

    // Local feedback uses a bounded ring and an analytic trajectory, independent of simulation RNG.
    if (effectsQuality > 0 && local.alive && !IsSpectating())
        for (const auto &e : view_.ejections_) {
            if (e.weapon == WeaponId::None)
                continue;
            const float c = std::cos(e.angle), s = std::sin(e.angle);
            const auto &gun = WeaponDB::Get(e.weapon);
            if (effectsQuality == 2 && e.age < .38f) {
                const float u = e.age / .38f;
                const float reach = (gun.cls == WeaponClass::Pistol ? 6.f : 7.5f) + u * 4;
                const float x = e.x + c * reach + u * (e.seed - .5f) * 4, y = e.y + s * reach - 3 * u;
                if (visibility_.HasLineOfSight(e.x, e.y, x, y))
                    renderer_->DrawEffectGlow(
                        x, y, 1.1f + u * 3.2f,
                        {217, 215, 205,
                         Uint8(65 * Presentation::ShotFeedback::Sample(gun, 0).flash * (1 - u))});
            }
            const float age = e.age - (WeaponDB::IsBoltAction(e.weapon) ? .24f : 0.f);
            if (age < 0 || e.weapon == WeaponId::R8Revolver)
                continue;
            const float t = std::min(1.f, age / .48f);
            const float side = 1.3f + (1 - (1 - t) * (1 - t)) * (5.4f + e.seed * 4);
            const float back = 2.7f - t * (1.5f + e.seed * 3);
            const float x = e.x + c * back - s * side, y = e.y + s * back + c * side;
            if (!worldVisible(x, y) || !visibility_.HasLineOfSight(e.x, e.y, x, y))
                continue;
            const float height = t < .68f ? 2.8f * std::sin(t * 4.62f) : .68f * std::sin((t - .68f) * 9.817f);
            const float spin = e.angle + t * (9 + 6 * e.seed);
            const float dx = .68f * std::cos(spin), dy = .68f * std::sin(spin);
            const float fade = std::min(1.f, (1.55f - e.age) * 2.2f);
            renderer_->DrawEffectSegment(x - dx, y - dy, x + dx, y + dy, 1, {15, 13, 10, 0},
                                         {15, 13, 10, Uint8(154 * fade)});
            renderer_->DrawEffectSegment(x - dx, y - height - dy, x + dx, y - height + dy, .76f,
                                         {150, 96, 43, Uint8(214 * fade)}, {255, 226, 146, Uint8(243 * fade)});
        }

    // 投掷物
    for (const auto &g : grenades_) {
        if (!g.active)
            continue;
        renderer_->DrawGrenadeRibbon(g.x,g.y,g.vx,g.vy);
        renderer_->DrawThrownGrenade(static_cast<int>(g.type), g.x, g.y, g.spin);
    }

    for (const auto &decoy : decoys_)
        renderer_->DrawThrownGrenade(static_cast<int>(WeaponId::GrenadeDecoy), decoy.x, decoy.y, 0);

    // 目标物标记（包点范围）：画在角色之下、遮罩之上，保证始终可辨
    // 地面掉落物（用 _d 图标）
    for (const auto &d : drops_) {
        if (d.defuseKit) {
            renderer_->DrawDroppedKit(d.x, d.y);
            continue;
        }
        if (d.id == WeaponId::None)
            continue;
        renderer_->DrawDroppedWeapon(static_cast<int>(d.id), d.x, d.y, d.rot,d.equipment.skin);
    }

    // C4 使用实体素材绘制。
    // 掉在地上的 C4：T 方始终可见；CT 只在「有人看到过」的情报期内可见
    if (bombDropped_) {
        bool visible = (local.team == Team::T) || bombIntel_ || IsSpectating();
        if (!visible && local.alive && renderer_) {
            visible = visibility_.IsVisibleToPlayer(local.x, local.y, local.EffectiveAim(), bombDropX_,
                                                    bombDropY_) &&
                      !SegmentBlockedBySmoke(local.x, local.y, bombDropX_, bombDropY_);
        }
        if (visible) {
            renderer_->DrawDroppedWeapon(static_cast<int>(WeaponId::C4), bombDropX_, bombDropY_, 0);
        }
    }

    if (bombPlanted_) {
        renderer_->DrawDroppedWeapon(static_cast<int>(WeaponId::C4), bombX_, bombY_, 0);
    }

    int decorativeBlasts=0;
    for (const auto &fx : blasts_) {
        const float t = 1 - fx.life / std::max(.001f, fx.total);
        const float scale = fx.bomb ? 2.7f : 1.0f;
        const float expansion = 1.0f - (1.0f-t)*(1.0f-t);
        const float age=fx.total-fx.life;
        // Secondary soft shock-front and glints use existing event age only.
        // The original gameplay-relevant C4 wave below stays unchanged.
        const bool secondary = decorativeBlasts < BattlefieldVfx::kMaxDecorativeBlasts && worldVisible(fx.x,fx.y);
        if (secondary) {
            ++decorativeBlasts;
            const auto pulse=BattlefieldVfx::Shockwave(age,fx.total,scale);
            // Separate darker dust edge keeps the warm rim readable on bright
            // sand and masonry without increasing screen-wide luminance.
            renderer_->DrawEffectGlow(fx.x,fx.y,pulse.haloRadius,{255,155,66,static_cast<Uint8>(215*pulse.haloOpacity)});
            renderer_->DrawEffectRing(fx.x,fx.y,pulse.radius,pulse.width*1.55f,{55,44,38,static_cast<Uint8>(131*pulse.opacity)});
            renderer_->DrawEffectRing(fx.x,fx.y,pulse.radius,pulse.width,{255,218,166,static_cast<Uint8>(208*pulse.opacity)});
            renderer_->DrawEffectRing(fx.x,fx.y,pulse.radius*.72f,pulse.width*.60f,{255,168,91,static_cast<Uint8>(112*pulse.opacity)});
        }
        if (fx.bomb && age<=.4f && std::hypot(fx.x-bombX_,fx.y-bombY_)<1.f) {
            const float front=Tuning::BombBlastRadius*age/.4f;
            constexpr int spacing=16;
            const int reach=static_cast<int>(std::ceil(front/spacing));
            for (int row=-reach;row<=reach;++row) for (int col=-reach;col<=reach;++col) {
                const float dx=col*spacing, dy=row*spacing;
                if (dx*dx+dy*dy>front*front) continue;
                const float x=fx.x+dx, y=fx.y+dy;
                const float path=BombPathDistance(x,y);
                const float behind=front-path;
                if (path>=Tuning::BombBlastRadius || behind<0 || behind>20 || !worldVisible(x,y)) continue;
                renderer_->DrawCircleFilled(x,y,9,208,181,146,static_cast<Uint8>(90*(1-behind/20)));
            }
        }
        if (t < .20f && worldVisible(fx.x, fx.y)) {
            renderer_->DrawCircleFilled(fx.x, fx.y, scale*(6+26*expansion), 255,235,172,
                static_cast<Uint8>(245*(1-t/.20f)));
        }
        for (int i = 0; i < 36; ++i) {
            const float angle = i * 2.399963f + std::sin(fx.x + fx.y);
            const bool debris = i >= 24;
            const float reach = debris ? 70.f : 43.f;
            const float d = scale * expansion * reach * (.42f + (i % 7)*.09f);
            const float x = fx.x + std::cos(angle)*d;
            const float y = fx.y + std::sin(angle)*d - scale*t*(debris ? 0.f : 9.f);
            if (!worldVisible(x,y) || !visibility_.HasLineOfSight(fx.x,fx.y,x,y)) continue;
            const float heat = std::max(0.f, 1.f - t*3.f);
            const float radius = scale * (debris ? 1.3f : (4.f+i%5)*(1.f+expansion));
            renderer_->DrawCircleFilled(x,y,radius, static_cast<Uint8>(99+156*heat),
                static_cast<Uint8>(88+93*heat), static_cast<Uint8>(78-24*heat),
                static_cast<Uint8>((1.f-t)*(debris ? 220.f : 125.f)));
        }
        if (secondary) {
            const auto id=(static_cast<std::uint64_t>(std::max(0.f,fx.x)*32.f)<<32) ^
                          static_cast<std::uint64_t>(std::max(0.f,fx.y)*32.f);
            for (int i=0;i<BattlefieldVfx::kBlastEmberCount;++i) {
                const auto p=BattlefieldVfx::BlastEmber(id,i,age,fx.total,scale);
                const float dx=std::cos(p.angle),dy=std::sin(p.angle);
                const float endX=fx.x+dx*p.reach,endY=fx.y+dy*p.reach;
                if (!worldVisible(endX,endY) || !visibility_.HasLineOfSight(fx.x,fx.y,endX,endY)) continue;
                const float start=std::max(0.f,p.reach-p.streak);
                renderer_->DrawEffectSegment(fx.x+dx*start,fx.y+dy*start,endX,endY,1.3f*scale,
                    {208,83,34,0},{255,219,143,static_cast<Uint8>(245*p.opacity)});
            }
        }
    }
    if (hudVisible) renderer_->DrawObjectiveMarkers(clockSec_);
    renderer_->DrawOverlay();
    renderer_->SetVisibilityFilter({});
    renderer_->DrawVisionFogUnion(observers, observerCount, smokeVolumes, freeView);

    // 后绘制队友。跟随目标的本体只受脚下烟雾影响，视锥继续遮挡周围场景。
    constexpr float kAllyFogStrength = .85f;
    const float fogStrength = kAllyFogStrength * renderer_->EffectiveFogAlpha() / 255.0f;
    for (const auto& actor : actors_) {
        if (!actor.IsActive() || !actor.netVisible || (&actor != followed && !isTeammate(actor))) continue;
        if (!actor.alive && actor.deathTimer > CharacterFrames::CorpseSeconds) continue;
        SpriteDrawParams sp = MakeActorDrawParams(actor);
        float opacity;
        if (&actor == followed) {
            opacity = 1.0f - SmokeOpacityAt(sp.x, sp.y);
        } else {
            const auto sight = sightAt(sp.x, sp.y);
            const float fog = (1.0f - sight.geometry) * fogStrength;
            opacity = sight.Transmission() * (1.0f - fog);
        }
        sp.alpha = static_cast<Uint8>(std::lround(255.0f * opacity));
        renderer_->DrawCharacter(sp);
        if (ActorHasC4(actor))
            renderer_->DrawBackpackC4(sp.x, sp.y, sp.size, sp.aimAngle, clockSec_, sp.alpha);
    }

    // Keep the local corpse legible even through smoke or overlapping teammates.
    if (showLocalDeath)
        renderer_->DrawCharacter(MakeActorDrawParams(local));
}
