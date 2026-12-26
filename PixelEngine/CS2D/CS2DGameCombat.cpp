#include "CS2DSimulation.hpp"
#include "Visibility/BodyGeometry.hpp"
#include "Tuning.hpp"
#include "Weapons/Ballistics.hpp"
#include "NadePhysics.hpp"
#include <iostream>
#include <cmath>
#include <algorithm>
#include <random>

namespace {
struct SavedActorPose {
    std::size_t index = 0;
    float x = 0.0f;
    float y = 0.0f;
    float size = 16.0f;
    float aimAngle = 0.0f;
    float collisionAngle = 0.0f;
    CS2DSimulation::AnimState animState = CS2DSimulation::AnimState::Idle;
    float animTimer = 0.0f;
    int weaponSlot = 2;
    float recoilAngle = 0.0f;
};
} // namespace

// ============================================================================
// 玩家移动 / 射击
// ============================================================================

float CS2DSimulation::ComputeFlashBlind(float dist) {
    if (dist >= Tuning::FlashRadius) return 0.0f;
    const float t01 = 1.0f - dist / Tuning::FlashRadius;
    const float k = t01 * t01;
    return Tuning::FlashMinBlind + (Tuning::FlashMaxBlind - Tuning::FlashMinBlind) * k;
}

float CS2DSimulation::ComputeFlashIntensity(float dist) {
    if (dist >= Tuning::FlashRadius) return 0.0f;
    const float t01 = 1.0f - dist / Tuning::FlashRadius;
    return 0.35f + 0.65f * (t01 * t01);
}

void CS2DSimulation::UpdatePlayerMovement(Player& actor, float dt, bool w, bool a, bool s, bool d, bool stealth) {
    constexpr float ACCEL    = Tuning::PlayerAcceleration;
    constexpr float FRICTION = 8.0f;
    // 持械移速惩罚：步枪最慢、手枪次之、近战最快（倍率来自武器表）
    const float weaponMul = actor.CurrentWeapon().moveSpeedMul;
    const float baseSpeed = stealth ? Tuning::PlayerStealthSpeed : Tuning::PlayerBaseSpeed;
    const float maxSpeed  = baseSpeed * weaponMul * ((actor.scopeLevel > 0) ? Tuning::ScopeMoveMul : 1.0f);

    const int dx = (d ? 1 : 0) - (a ? 1 : 0);
    const int dy = (s ? 1 : 0) - (w ? 1 : 0);

    const float len = std::sqrt(static_cast<float>(dx * dx + dy * dy));
    if (len > 0.001f) {
        actor.vx += (dx / len) * ACCEL * dt;
        actor.vy += (dy / len) * ACCEL * dt;
    } else {
        const float damp = std::exp(-FRICTION * std::max(0.0f, dt));
        actor.vx *= damp;
        actor.vy *= damp;
        if (std::abs(actor.vx) < Tuning::PlayerStopSpeed) actor.vx = 0.0f;
        if (std::abs(actor.vy) < Tuning::PlayerStopSpeed) actor.vy = 0.0f;
    }

    const float speed = std::sqrt(actor.vx * actor.vx + actor.vy * actor.vy);
    if (speed > maxSpeed) {
        actor.vx = actor.vx / speed * maxSpeed;
        actor.vy = actor.vy / speed * maxSpeed;
    }

    MoveWithCollision(actor, dt);
}

// 开火后坐力造成的准星扩散：把「本武器累积散布」映射到 0..1。
float CS2DSimulation::GetRecoilBloom() const {
    const auto& local = LocalActor();
    if (!local.alive) return 0.0f;
    const float raw = local.BallisticInaccuracy();
    if (raw <= 0.0f) return 0.0f;
    // BallisticInaccuracy is a spread slope (AK first shot = .0078), not degrees.
    // Soft saturation keeps the centre readable during sustained bursts.
    return raw / (raw + .020f);
}

bool CS2DSimulation::ActorFitsTerrain(float x, float y, float size, float angle) const {
    if (!world_) return false;
    const auto hull = ActorCollision::Actor(x, y, size, angle);
    const auto& b = hull.bounds;
    constexpr float edgeTolerance = .0001f;
    if (b.left < -edgeTolerance || b.top < -edgeTolerance ||
        b.right > world_->GetMapPixelW() + edgeTolerance ||
        b.bottom > world_->GetMapPixelH() + edgeTolerance) return false;
    bool blocked = false;
    world_->VisitPlayerObstacles(b, [&](float left, float top, float width, float height, unsigned mask) {
        if (!blocked) blocked = ActorCollision::Overlaps(hull, ActorCollision::RoundedWall(left, top, width, height, mask));
    });
    return !blocked;
}

bool CS2DSimulation::CanPlaceActorAt(const Player& actor, float x, float y) const {
    return CanPlaceActorAt(actor, x, y, actor.collisionAngle);
}

bool CS2DSimulation::CanPlaceActorAt(const Player& actor, float x, float y, float angle) const {
    if (!ActorFitsTerrain(x, y, actor.size, angle)) return false;
    const auto hull = ActorCollision::Actor(x, y, actor.size, angle);
    for (const auto& other : actors_) {
        if (&other == &actor || !other.IsActive() || !other.alive || !other.netVisible) continue;
        if (ActorCollision::Overlaps(hull, ActorCollision::Actor(other.x, other.y, other.size,
                                                                other.collisionAngle))) return false;
    }
    return true;
}

void CS2DSimulation::MoveWithCollision(Player& entity, float dt) {
    const float initialAngle = entity.collisionAngle;
    const float turn = std::remainder(entity.EffectiveAim() - initialAngle, 2 * Tuning::Pi);
    const int turnSteps = static_cast<int>(std::ceil(std::abs(turn) / .12f));
    for (int i = 1; i <= turnSteps; ++i) {
        const float angle = initialAngle + turn * static_cast<float>(i) / turnSteps;
        if (!CanPlaceActorAt(entity, entity.x, entity.y, angle)) break;
        entity.collisionAngle = angle;
    }

    Vec2 motion{entity.vx*dt,entity.vy*dt};
    for (int pass=0; pass<3 && std::hypot(motion.x,motion.y)>.0001f; ++pass) {
        const auto hull=ActorCollision::Actor(entity.x,entity.y,entity.size,entity.collisionAngle);
        motion.x=std::clamp(motion.x,-hull.bounds.left,std::max(-hull.bounds.left,world_->GetMapPixelW()-hull.bounds.right));
        motion.y=std::clamp(motion.y,-hull.bounds.top,std::max(-hull.bounds.top,world_->GetMapPixelH()-hull.bounds.bottom));
        float fraction=1.f;
        Vec2 normal{};
        auto collide = [&](const ActorCollision::Polygon& obstacle) {
            Vec2 contact{};
            const float hit=ActorCollision::Sweep(hull,obstacle,motion,&contact);
            if (hit<fraction) { fraction=hit; normal=contact; }
        };
        world_->VisitPlayerObstacles(hull.bounds.Swept(motion),[&](float x,float y,float w,float h,unsigned mask) {
            collide(ActorCollision::RoundedWall(x,y,w,h,mask));
        });
        for (const auto& other : actors_) {
            if (&other!=&entity && other.IsActive() && other.alive && other.netVisible)
                collide(ActorCollision::Actor(other.x,other.y,other.size,other.collisionAngle));
        }
        entity.x+=motion.x*fraction;
        entity.y+=motion.y*fraction;
        if (fraction>=1.f) break;
        const float inward=std::min(0.f,ActorCollision::Dot(motion,normal));
        motion={(motion.x-normal.x*inward)*(1.f-fraction),(motion.y-normal.y*inward)*(1.f-fraction)};
        const float velocity=std::min(0.f,entity.vx*normal.x+entity.vy*normal.y);
        entity.vx-=normal.x*velocity;
        entity.vy-=normal.y*velocity;
    }
}

void CS2DSimulation::UpdatePlayerShooting(Player& actor, float dt, bool mouseDown, float worldMX, float worldMY) {
    if (!actor.alive) return;
    const ActorId actorId = ActorIdOf(actor);

    actor.aimAngle = std::atan2(worldMY - actor.y, worldMX - actor.x);
    actor.aimDistance = std::max(std::hypot(worldMX - actor.x, worldMY - actor.y), 0.001f);

    if (actor.shootCooldown > 0.0f) actor.shootCooldown -= dt;

    // 拆包过程中双手占用：只允许转向，不能开枪/投掷
    if (mode_ == MatchMode::BombDefusal && bombPlanted_ &&
        IsInDefuseRange(actor.x, actor.y) && actor.defuseProgress > 0.0f) {
        return;
    }

    const WeaponDef& def = actor.CurrentWeapon();

    if (actor.weaponSlot == 4 || actor.holdingC4 ||
        def.cls == WeaponClass::Bomb) {
        return;
    }

    if (def.cls == WeaponClass::Grenade) {
        if (!mouseDown || actor.shootCooldown > 0.0f || (IsPractice() && actor.prevMouseDown)) return;
        if (actor.grenadeCount <= 0) return;
        ThrowGrenade(actor, actor.aimAngle);
        actor.shootCooldown = def.cooldown;
        actor.shootAnimTimer = 0.12f;
        return;
    }

    if (actor.reloading) return;

    const bool mouseEdge = mouseDown && !actor.prevMouseDown;
    if (!def.automatic) {
        if (!mouseEdge || actor.shootCooldown > 0.0f) return;
    } else {
        if (!mouseDown || actor.shootCooldown > 0.0f) return;
    }

    // ---- 近战 ----
    if (def.cls == WeaponClass::Melee) {
        std::vector<ActorId> hitTargets;
        std::vector<SavedActorPose> savedPoses;
        std::vector<bool> targetAllowed(actors_.size(), true);
        if (actor.hasLagComp && lagSampler_) {
            std::vector<LagActorPose> lagPoses;
            const float evalTick = std::min(static_cast<float>(lagCompServerTick_), actor.lagCompTargetTick);
            if (lagSampler_(evalTick, lagPoses)) {
                for (std::size_t idx = 0; idx < actors_.size(); ++idx) {
                    auto& t = actors_[idx];
                    if (!t.IsActive() || !t.alive || t.id == actorId || !IsHostile(actor, t)) continue;
                    const LagActorPose* matched = nullptr;
                    for (const auto& lp : lagPoses) {
                        if (lp.id == t.id) { matched = &lp; break; }
                    }
                    if (!matched) {
                        targetAllowed[idx] = false;
                        continue;
                    }
                    SavedActorPose s;
                    s.index = idx;
                    s.x = t.x;
                    s.y = t.y;
                    s.size = t.size;
                    s.aimAngle = t.aimAngle;
                    s.collisionAngle = t.collisionAngle;
                    s.animState = t.animState;
                    s.animTimer = t.animTimer;
                    s.weaponSlot = t.weaponSlot;
                    s.recoilAngle = t.fireStates[t.weaponSlot].recoilAngle;
                    savedPoses.push_back(s);

                    t.x = matched->x;
                    t.y = matched->y;
                    t.size = matched->size;
                    t.aimAngle = matched->aimAngle;
                    t.collisionAngle = matched->collisionAngle;
                    t.animState = static_cast<AnimState>(matched->animState);
                    t.animTimer = matched->animTimer;
                    t.fireStates[t.weaponSlot].recoilAngle = 0.0f;
                }
            }
        }
        for (std::size_t idx = 0; idx < actors_.size(); ++idx) {
            if (!targetAllowed[idx]) continue;
            const auto& target = actors_[idx];
            if (!target.IsActive() || !target.alive || !IsHostile(actor, target)) continue;
            const float bdx = target.x - actor.x;
            const float bdy = target.y - actor.y;
            if (std::sqrt(bdx * bdx + bdy * bdy) < def.range &&
                std::cos(std::atan2(bdy, bdx) - actor.aimAngle) >=
                    std::cos(Tuning::MeleeConeHalfAngleDeg * 3.14159265f / 180.0f)) {
                hitTargets.push_back(target.id);
            }
        }
        for (const auto& s : savedPoses) {
            auto& t = actors_[s.index];
            t.x = s.x;
            t.y = s.y;
            t.size = s.size;
            t.aimAngle = s.aimAngle;
            t.collisionAngle = s.collisionAngle;
            t.animState = s.animState;
            t.animTimer = s.animTimer;
            t.fireStates[s.weaponSlot].recoilAngle = s.recoilAngle;
        }
        for (ActorId tid : hitTargets) {
            if (Player* target = FindActor(tid); target && target->IsActive() && target->alive) {
                const int prevHp = target->health;
                const bool armored = target->armor > 0;
                const bool killed = ApplyDamage(*target, static_cast<int>(def.damage), WeaponDB::ArmorPen(def.id));
                RecordDamage(*target, actorId, prevHp);
                if (target->IsHuman() && target->health < prevHp) {
                    SimEvent dmg{};
                    dmg.type = SimEventType::DamageTaken;
                    dmg.targetId = target->id;
                    dmg.actorId = actorId;
                    dmg.dirX = actor.x - target->x;
                    dmg.dirY = actor.y - target->y;
                    dmg.amount = static_cast<float>(prevHp - target->health);
                    dmg.flagA = armored;
                    dmg.flagB = true;
                    EmitSimEvent(std::move(dmg));
                }
                if (killed)
                    OnCombatantKilled(*target, &actor, def.id);
            }
        }
        actor.shootCooldown = def.cooldown;
        actor.shootAnimTimer = 0.12f;
        EmitSound(SoundEventType::KnifeSwing, actor.x, actor.y, actor.team, actorId);
        {
            SimEvent ev;
            ev.type = SimEventType::ShotFired;
            ev.actorId = actorId;
            ev.weapon = def.id;
            ev.x = actor.x;
            ev.y = actor.y;
            ev.flagA = true; // isMelee
            EmitSimEvent(std::move(ev));
        }
        return;
    }

    // ---- 枪械 ----
    if (actor.ammo <= 0) {
        if (actor.dryFireCooldown <= 0.0f) {
            actor.dryFireCooldown = 0.30f;
            SimEvent ev;
            ev.type = SimEventType::ShotFired;
            ev.actorId = actorId;
            ev.weapon = def.id;
            ev.x = actor.x;
            ev.y = actor.y;
            ev.flagB = true; // isDryFire
            ev.flagC = (actor.reserve <= 0);
            EmitSimEvent(std::move(ev));
        }
        StartReload(actor);
        return;
    }

    // 散布 + 多弹丸（霰弹）
    const float speedFraction = std::hypot(actor.vx, actor.vy) /
        std::max(1.0f, Tuning::PlayerBaseSpeed * def.moveSpeedMul);
    const float scopeEngage = actor.scopeEngagement;
    const bool scopedSniper = def.cls == WeaponClass::Sniper &&
        (actor.scopeLevel > 0 || scopeEngage > 0.001f);
    const float aimBeforeShot = actor.EffectiveAim();
    const float shotSpread = Ballistics::Spread(def.id, speedFraction, scopeEngage, actor.BallisticInaccuracy(), actor.fireStates[actor.weaponSlot].shot);
    std::uniform_real_distribution<float> spreadDist(-shotSpread, shotSpread);
    const auto recoilStep = Ballistics::Recoil(def.id, actor.fireStates[actor.weaponSlot].shot, scopeEngage);
    actor.ApplyWeaponRecoil(scopeEngage);
    // The scope shows the aim before this shot adds its own recoil.
    const float shotAim = scopedSniper ? aimBeforeShot : actor.EffectiveAim();
    {
        SimEvent rev;
        rev.type = SimEventType::RecoilImpulse;
        rev.actorId = actorId;
        rev.amount = std::hypot(recoilStep.x, recoilStep.y) / Tuning::DegreesToRadians * Tuning::RecoilShakePerDegree;
        EmitSimEvent(std::move(rev));
    }
    for (int p = 0; p < std::max(1, def.pellets); ++p) {
        const float angle = shotAim + spreadDist(rng_);
        FireBullet(actor.x, actor.y, angle, def, actorId, actor.team);
    }

    actor.ammo--;
    actor.shootCooldown = def.cooldown;
    actor.shootAnimTimer = 0.12f;

    if (actor.scopeLevel > 0 && !def.automatic) {
        SimEvent sr;
        sr.type = SimEventType::ScopeReset;
        sr.actorId = actorId;
        sr.scopeReason = Presentation::ScopeResetReason::ShotFired;
        sr.flagA = true;      // allowDelayed
        sr.flagB = mouseDown; // triggerHeld
        EmitSimEvent(std::move(sr));
    }

    EmitSound(SoundEventType::Gunshot, actor.x, actor.y, actor.team, actorId,
              GunshotRadius(def));
    {
        SimEvent ev;
        ev.type = SimEventType::ShotFired;
        ev.actorId = actorId;
        ev.weapon = def.id;
        ev.x = actor.x;
        ev.y = actor.y;
        ev.dirX = std::cos(shotAim);
        ev.dirY = std::sin(shotAim);
        EmitSimEvent(std::move(ev));
    }
}

// 由 WeaponDef 直接发射子弹
void CS2DSimulation::FireBullet(float x, float y, float angle, const WeaponDef& def,
                          ActorId ownerId, Team ownerTeam) {
    Bullet b;
    b.sourcePosition={x,y};
    if (const auto* owner=DamageOwner(ownerId)) {
        b.equipmentId=owner->equipment[owner->weaponSlot].id;
        if (owner->hasLagComp && lagSampler_) {
            b.hasLagComp = true;
            b.lagCompTick = owner->lagCompTargetTick;
            b.lagCompStepCount = 0;
        }
    }
    b.x = x;
    b.y = y;
    b.vx = std::cos(angle) * def.bulletSpeed;
    b.vy = std::sin(angle) * def.bulletSpeed;
    b.traveled = 0.0f;
    b.maxDist  = def.range;
    b.damage   = static_cast<int>(def.damage);
    b.ownerId  = ownerId;
    b.ownerTeam = ownerTeam;
    b.weapon   = def.id;      // 记录武器：击杀奖励按武器类型发放
    b.active   = true;
    if (IsPractice() && training_.range && ownerId == localActorId_) {
        if (training_.group.gun != def.id) ArchiveGroup();
        auto& group = training_.group;
        group.gun = def.id;
        group.armored = training_.armor;
        group.moving = training_.moving;
        ++group.shots;
    }
    bullets_.push_back(b);
}


// ============================================================================
// 子弹
// ============================================================================

// 视觉段：只记录真实模拟位移（世界坐标），由表现层绘制；不改碰撞/伤害判定。
void CS2DSimulation::AddBulletVisual(const Bullet& b, float fromX, float fromY,
                               float toX, float toY, bool impact) {
    Presentation::BulletVisualSegment seg;
    seg.id               = nextBulletVisualId_++;
    seg.weapon           = b.weapon;
    seg.fromX            = fromX;
    seg.fromY            = fromY;
    seg.toX              = toX;
    seg.toY              = toY;
    seg.durationSeconds  = Presentation::kBulletVisualSeconds;
    seg.remainingSeconds = Presentation::kBulletVisualSeconds;
    seg.impact           = impact;   // 仅实际碰撞终止为 true；射程到期不算命中
    if (!smokes_.empty()) {
        // Use actual segment endpoints, including traces stopped by a wall.
        const float flown = std::hypot(fromX - b.sourcePosition.x, fromY - b.sourcePosition.y);
        const auto bucket = static_cast<std::uint8_t>(
            std::lround(std::min(flown, Tuning::SmokeHoleFar) / Tuning::SmokeTravelUnit));
        if (RecordSmokeBulletHoles(fromX, fromY, toX, toY, b.weapon, bucket * Tuning::SmokeTravelUnit))
            seg.smokeTravel = bucket;
    }
    bulletVisuals_.push_back(seg);

    // 硬上限：超过 512 段丢最旧的
    if (bulletVisuals_.size() > Presentation::kBulletVisualMaxSegments) {
        const std::size_t drop =
            bulletVisuals_.size() - Presentation::kBulletVisualMaxSegments;
        bulletVisuals_.erase(bulletVisuals_.begin(), bulletVisuals_.begin() + drop);
    }
}

void CS2DSimulation::UpdateBullets(float dt) {
    // 先让旧段随时间淡出，再加入本帧新段（寿命只在模拟里推进，Render 不消费）
    for (auto &seg : bulletVisuals_)
        seg.remainingSeconds -= dt;
    bulletVisuals_.erase(
        std::remove_if(bulletVisuals_.begin(), bulletVisuals_.end(),
                       [](const Presentation::BulletVisualSegment &s) { return s.remainingSeconds <= 0.0f; }),
        bulletVisuals_.end());

    for (auto &bullet : bullets_) {
        if (!bullet.active)
            continue;

        // 本步起点：段的两端都取实际模拟位置，不从速度反推
        const float prevX = bullet.x;
        const float prevY = bullet.y;
        bool segImpact = false;

        const float speed = std::hypot(bullet.vx, bullet.vy);
        const float distance = std::min(speed * dt, std::max(0.0f, bullet.maxDist - bullet.traveled));
        const float scale = distance / std::max(.001f, speed);
        bullet.x += bullet.vx * scale;
        bullet.y += bullet.vy * scale;
        bullet.traveled += distance;
        const bool reachedRange = bullet.traveled >= bullet.maxDist;
        const auto* stats = WeaponDB::GetHeadshotStats(bullet.weapon);

        // PIX-53：若携带服务端延迟补偿历史目标，临时回滚所有存活敌方碰撞箱与爆头姿态，结束后立即恢复现帧位置
        std::vector<SavedActorPose> savedPoses;
        std::vector<bool> lagAllowed(actors_.size(), true);
        if (bullet.hasLagComp && lagSampler_) {
            std::vector<LagActorPose> lagPoses;
            const float evalTick = std::min(
                static_cast<float>(lagCompServerTick_),
                bullet.lagCompTick + static_cast<float>(bullet.lagCompStepCount));
            if (lagSampler_(evalTick, lagPoses)) {
                for (std::size_t idx = 0; idx < actors_.size(); ++idx) {
                    auto& target = actors_[idx];
                    if (!target.IsActive() || !target.alive ||
                        bullet.ownerId == target.id ||
                        !IsHostileTeam(bullet.ownerTeam, target.team)) {
                        continue;
                    }
                    const LagActorPose* matched = nullptr;
                    for (const auto& lp : lagPoses) {
                        if (lp.id == target.id) { matched = &lp; break; }
                    }
                    if (!matched) {
                        lagAllowed[idx] = false;
                        continue;
                    }
                    SavedActorPose s;
                    s.index = idx;
                    s.x = target.x;
                    s.y = target.y;
                    s.size = target.size;
                    s.aimAngle = target.aimAngle;
                    s.collisionAngle = target.collisionAngle;
                    s.animState = target.animState;
                    s.animTimer = target.animTimer;
                    s.weaponSlot = target.weaponSlot;
                    s.recoilAngle = target.fireStates[target.weaponSlot].recoilAngle;
                    savedPoses.push_back(s);

                    target.x = matched->x;
                    target.y = matched->y;
                    target.size = matched->size;
                    target.aimAngle = matched->aimAngle;
                    target.collisionAngle = matched->collisionAngle;
                    target.animState = static_cast<AnimState>(matched->animState);
                    target.animTimer = matched->animTimer;
                    target.fireStates[target.weaponSlot].recoilAngle = 0.0f;
                }
            }
        }
        auto restoreSavedPoses = [&]() {
            for (const auto& s : savedPoses) {
                auto& t = actors_[s.index];
                t.x = s.x;
                t.y = s.y;
                t.size = s.size;
                t.aimAngle = s.aimAngle;
                t.collisionAngle = s.collisionAngle;
                t.animState = s.animState;
                t.animTimer = s.animTimer;
                t.fireStates[s.weaponSlot].recoilAngle = s.recoilAngle;
            }
            savedPoses.clear();
        };

        const float wall = visibility_.FirstBulletWallFraction(prevX, prevY, bullet.x, bullet.y);
        if (IsPractice() && training_.range && HitPracticeTarget(bullet,prevX,prevY,wall)) continue;
        float nearest = wall;
        ActorId hitActor = kInvalidActorId;
        for (std::size_t idx = 0; idx < actors_.size(); ++idx) {
            if (!lagAllowed[idx]) continue;
            const auto& actor = actors_[idx];
            if (!actor.IsActive() || !actor.alive || bullet.ownerId == actor.id ||
                !IsHostileTeam(bullet.ownerTeam, actor.team))
                continue;
            const int slot = ActorPoseSlot(actor);
            if (stats) {
                const auto& pose = BodyGeometry::Get(actor.AppearanceKey(), slot);
                const auto center = BodyGeometry::Transform({0, 0}, actor.x, actor.y, actor.size,
                    actor.EffectiveAim(), static_cast<int>(actor.animState), actor.animTimer);
                const auto head = BodyGeometry::HeadIntersection(pose, {prevX, prevY}, {bullet.x, bullet.y},
                                                                 center, actor.size, actor.EffectiveAim());
                if (head && *head < nearest) {
                    nearest = *head;
                    hitActor = actor.id;
                }
            }
            const float dx = bullet.x - prevX, dy = bullet.y - prevY;
            const float lengthSq = dx * dx + dy * dy;
            const float length = std::sqrt(lengthSq);
            const float projection =
                lengthSq > 1e-6f ? ((actor.x - prevX) * dx + (actor.y - prevY) * dy) / lengthSq : 0.0f;
            const float radius = actor.size;
            const float clampedProj = std::clamp(projection, 0.0f, nearest);
            const float nearX = prevX + dx * clampedProj - actor.x;
            const float nearY = prevY + dy * clampedProj - actor.y;
            if (nearX * nearX + nearY * nearY > radius * radius * 1.35f) continue;

            const float invLen = 1.0f / std::max(.001f, length);
            const float from = std::max(0.0f, projection - radius * invLen);
            const float to = std::min(nearest, projection + radius * invLen);
            if (from > to) continue;
            const float step = std::max(1e-4f, actor.size / (2 * BodyGeometry::Resolution) * invLen);
            const auto bodySampler = BodyGeometry::FastSampler::Make(
                actor.AppearanceKey(), slot, actor.x, actor.y, actor.size,
                actor.EffectiveAim(), static_cast<int>(actor.animState), actor.animTimer);
            for (float fraction = from; fraction <= to; fraction += step) {
                const float x = prevX + dx * fraction, y = prevY + dy * fraction;
                if (!bodySampler.Contains(x, y))
                    continue;
                nearest = fraction;
                hitActor = actor.id;
                break;
            }
        }
        if (nearest < 1) {
            bullet.x = prevX + (bullet.x - prevX) * nearest;
            bullet.y = prevY + (bullet.y - prevY) * nearest;
        }
        const float traveledAtImpact = bullet.traveled - distance * (1 - nearest);
        bool resolvedHeadshot = false;
        if (hitActor != kInvalidActorId && stats && speed > .001f) {
            if (const auto* hitTarget = FindActor(hitActor)) {
                const auto& pose = BodyGeometry::Get(hitTarget->AppearanceKey(), ActorPoseSlot(*hitTarget));
                const auto center = BodyGeometry::Transform({0, 0}, hitTarget->x, hitTarget->y, hitTarget->size,
                    hitTarget->EffectiveAim(), static_cast<int>(hitTarget->animState), hitTarget->animTimer);
                const Vec2 impact{bullet.x, bullet.y};
                const float trace = std::min(hitTarget->size, std::max(0.0f, bullet.maxDist - traveledAtImpact));
                const float dx = bullet.vx * trace / speed, dy = bullet.vy * trace / speed;
                const float unobstructed = visibility_.FirstBulletWallFraction(
                    impact.x, impact.y, impact.x + dx, impact.y + dy);
                resolvedHeadshot = BodyGeometry::HeadIntersection(pose, impact,
                    {impact.x + dx * unobstructed, impact.y + dy * unobstructed}, center,
                    hitTarget->size, hitTarget->EffectiveAim()).has_value();
            }
        }
        // 判定结束后立即恢复所有目标当前帧权威位置与碰撞姿态（尸体/掉落物保持现帧坐标）
        restoreSavedPoses();

        if (hitActor == kInvalidActorId && wall < 1) {
            bullet.active = false;
            AddBulletVisual(bullet, prevX, prevY, bullet.x, bullet.y, true);
            continue;
        }

        // ---- 统一命中结算与近弹闪避 ----
        EnsureBotAi();
        for (size_t i = 0; i < actors_.size(); ++i) {
            auto& target = actors_[i];
            if (!target.IsActive() || !target.alive) continue;
            if (bullet.ownerId == target.id) continue;
            if (!IsHostileTeam(bullet.ownerTeam, target.team)) continue;

            if (target.IsBot()) {
                const float dx = bullet.x - prevX, dy = bullet.y - prevY;
                const float lengthSq = dx * dx + dy * dy;
                const float along = lengthSq > 0 ? std::clamp(
                    ((target.x - prevX) * dx + (target.y - prevY) * dy) / lengthSq, 0.0f, 1.0f) : 0.0f;
                const float offsetX = prevX + along * dx - target.x;
                const float offsetY = prevY + along * dy - target.y;
                if (offsetX * offsetX + offsetY * offsetY < Tuning::BulletNearRadius * Tuning::BulletNearRadius) {
                    auto& ai = AiAt(i);
                    const float spd = std::max(std::hypot(bullet.vx, bullet.vy), 1.0f);
                    ai.dodgeX = target.x - bullet.vy / spd * Tuning::BulletDodgeDistance;
                    ai.dodgeY = target.y + bullet.vx / spd * Tuning::BulletDodgeDistance;
                    ai.Perceive(kAlertDodgeSentinel, clockSec_,
                                tactics_.perception[std::clamp(ai.difficulty, 0, 3)].reaction *
                                    Tuning::BulletReactionMul);
                }
            }
            if (hitActor != target.id) continue;

            bullet.active = false;
            segImpact = true;
            Player* bulletOwner = FindActor(bullet.ownerId);

            if (target.IsBot()) {
                auto& hitAi = AiAt(i);
                hitAi.Perceive(bullet.ownerId, clockSec_,
                               tactics_.perception[std::clamp(hitAi.difficulty, 0, 3)].reaction);
                hitAi.lastHitTimer = 2.0f; // 拆包安全判定：最近受击
                if (bulletOwner) {
                    hitAi.threatX = bulletOwner->x;
                    hitAi.threatY = bulletOwner->y;
                    if (bullet.weapon != WeaponId::None) {
                        RecordObservedEnemyWeapon(target.team, bulletOwner->id, bullet.weapon);
                    }
                }
            }

            const float traveled = traveledAtImpact;
            const bool headshot = resolvedHeadshot;
            int damage = bullet.damage;
            float penetration = WeaponDB::ArmorPen(bullet.weapon);
            if (headshot) {
                damage = static_cast<int>(stats->baseDamage * stats->multiplier *
                    std::pow(stats->rangeModifier, traveled / 500.0f));
                penetration = stats->armorPenetration;
            }
            const bool helmet = target.helmet;
            const bool armored = target.armor > 0 && (!headshot || helmet);
            const int previousHealth = target.health;
            const bool killed = ApplyDamage(target, damage, penetration, headshot);
            RecordDamage(target, bullet.ownerId, previousHealth);

            if (target.IsHuman()) {
                SimEvent dmg{};
                dmg.type = SimEventType::DamageTaken;
                dmg.targetId = target.id;
                dmg.actorId = bullet.ownerId;
                dmg.dirX = -bullet.vx;
                dmg.dirY = -bullet.vy;
                dmg.amount = static_cast<float>(previousHealth - target.health);
                dmg.flagA = armored;
                dmg.flagB = true;
                EmitSimEvent(std::move(dmg));
            }

            if (killed) {
                OnCombatantKilled(target, bulletOwner, bullet.weapon, bullet.equipmentId, bullet.sourcePosition, headshot);
            }
            {
                SimEvent hit{};
                hit.type = SimEventType::HitConfirm;
                hit.actorId = bullet.ownerId;
                hit.targetId = target.id;
                hit.weapon = bullet.weapon;
                hit.x = target.x;
                hit.y = target.y;
                hit.flagA = armored;
                hit.flagB = killed;
                hit.flagD = headshot;
                hit.intParam = helmet;
                EmitSimEvent(std::move(hit));
            }

            if (target.IsBot()) {
                auto& hitAi = AiAt(i);
                if (hitAi.retreatTimer <= 0.0f && target.health > 0 && target.health <= Tuning::RetreatHealth) {
                    hitAi.retreatTimer = Tuning::RetreatDuration;
                    if (bulletOwner) {
                        hitAi.threatX = bulletOwner->x;
                        hitAi.threatY = bulletOwner->y;
                    }
                }
            }
            break;
        }

        // 本步的视觉段：命中角色 / 命中玩家都在这里补上，
        // 高速弹当帧失活也能留下可见的一段。
        AddBulletVisual(bullet, prevX, prevY, bullet.x, bullet.y, segImpact);
        if (bullet.hasLagComp) {
            ++bullet.lagCompStepCount;
        }
        if (reachedRange)
            bullet.active = false;
    }

    bullets_.erase(
        std::remove_if(bullets_.begin(), bullets_.end(), [](const Bullet &b) { return !b.active; }),
        bullets_.end());
}

// ============================================================================
// 手雷
// ============================================================================

void CS2DSimulation::ThrowGrenade(Player &thrower, float aimAngle, float targetDistance, float overrideSpeed) {
    if (thrower.grenadeCount <= 0)
        return;

    const WeaponId type = thrower.ActiveGrenade();
    const WeaponDef &def = WeaponDB::Get(type);
    if (def.cls != WeaponClass::Grenade)
        return;

    const ActorId throwerId = ActorIdOf(thrower);
    {
        SimEvent ev{};
        ev.type = SimEventType::GrenadeEvent;
        ev.grenadeKind = GrenadeEventKind::PullPin;
        ev.actorId = throwerId;
        ev.weapon = type;
        ev.x = thrower.x;
        ev.y = thrower.y;
        EmitSimEvent(std::move(ev));
    }
    Grenade g;
    g.uid = nextGrenadeUid_++;
    g.x = thrower.x;
    g.y = thrower.y;
    // Drag maps cursor distance to launch speed, with the configured range limits.
    const float distance =
        targetDistance >= 0.0f ? targetDistance : std::hypot(thrower.aimWorldX - thrower.x, thrower.aimWorldY - thrower.y);
    const float rawSpeed = overrideSpeed > 0.0f ? overrideSpeed : (Tuning::NadeFriction * distance);
    const float speed =
        std::clamp(rawSpeed, Tuning::NadeThrowSpeedMin, Tuning::NadeThrowSpeedMax);
    g.vx = std::cos(aimAngle) * speed;
    g.vy = std::sin(aimAngle) * speed;
    g.fuse = 1.4f;
    g.type = type;
    g.team = thrower.team;
    g.equipmentId = thrower.grenadeEquipment[thrower.grenadeSlot].id;
    g.ownerId = throwerId;
    g.imitate = thrower.lastGun;
    if (g.imitate == WeaponId::None)
        g.imitate = thrower.weapons[0] != WeaponId::None ? thrower.weapons[0] : thrower.weapons[1];
    if (g.imitate == WeaponId::None)
        g.imitate = thrower.team == Team::CT ? WeaponId::USP_S : WeaponId::Glock18;
    g.active = true;
    if (IsPractice() && throwerId == localActorId_) {
        g.launch = {g.x,g.y};
        training_.lastThrow = g;
        training_.hasThrow = true;
    }
    grenades_.push_back(g);

    // 每个投掷物一局只能用一次：用掉就从背包移除
    if (!IsPractice()) thrower.ConsumeActiveGrenade();

    // 最后一颗投掷物用完后，自动回到切投掷物之前的武器槽
    if (thrower.IsHuman() && thrower.weaponSlot == 3 && thrower.grenadeCount <= 0) {
        int back = thrower.prevWeaponSlot;
        if (back < 0 || back > 2 || thrower.weapons[back] == WeaponId::None) {
            back = -1;
            for (int s = 0; s <= 2; ++s) {
                if (thrower.weapons[s] != WeaponId::None) {
                    back = s;
                    break;
                }
            }
        }
        if (back >= 0)
            SwitchWeaponSlotFor(throwerId, back);
    }

    // 投掷动作本身会出声（附近敌人能听到，见 Tuning::HearThrowRadius）
    EmitSound(SoundEventType::GrenadeThrow, thrower.x, thrower.y, thrower.team, throwerId);

    // 出手音效：按投掷物类型选择，且与投掷动作在同一帧
    {
        SimEvent ev{};
        ev.type = SimEventType::GrenadeEvent;
        ev.grenadeKind = GrenadeEventKind::Throw;
        ev.actorId = throwerId;
        ev.weapon = type;
        ev.x = thrower.x;
        ev.y = thrower.y;
        EmitSimEvent(std::move(ev));
    }
}

void CS2DSimulation::AdvanceSmokeDispersal(float dt) {
    for (auto& blast : smokeBlasts_) blast.remaining -= dt;
    smokeBlasts_.erase(std::remove_if(smokeBlasts_.begin(), smokeBlasts_.end(),
        [](const SmokeField::Blast& blast) { return blast.remaining <= 0.0f; }), smokeBlasts_.end());
    for (auto& hole : smokeBulletHoles_) hole.age += dt;
    smokeBulletHoles_.erase(std::remove_if(smokeBulletHoles_.begin(), smokeBulletHoles_.end(),
        [](const SmokeField::BulletHole& hole) { return hole.age >= hole.lifetime; }),
        smokeBulletHoles_.end());
}

void CS2DSimulation::StepGrenade(Grenade& g, float dt, bool preview) {
    g.fuse -= dt;
    if (g.bounceHearCooldown > 0.0f)
        g.bounceHearCooldown -= dt;

    // 子步进：每步不超过半个 tile，避免高速穿过薄墙
    const float speed = std::sqrt(g.vx * g.vx + g.vy * g.vy);
    const float halfTile = static_cast<float>(world_->GetTileWidth()) * 0.5f;
    int steps = 1;
    if (speed * dt > halfTile) {
        steps = static_cast<int>(std::ceil(speed * dt / halfTile));
    }
    steps = std::min(steps, 16);
    const float sub = dt / static_cast<float>(steps);

    for (int st = 0; st < steps; ++st) {
        if (g.vx == 0.0f && g.vy == 0.0f)
            break;

        const float oldX = g.x, oldY = g.y;
        const float nx = oldX + g.vx * sub;
        const float ny = oldY + g.vy * sub;

        // 分轴判定：只把「被墙挡住」的分量反弹，切向速度保留（贴着墙滑行）。
        // 例：斜着撞到竖直墙面 → vx 反转并按恢复系数衰减，vy 不变。
        bool hitX = false, hitY = false;
        int row = 0, col = 0;
        if (g.vx != 0.0f) {
            world_->WorldToTile(nx, oldY, row, col);
            hitX = world_->IsBlockingBullet(row, col);
            if (!hitX)
                g.x = nx;
        }
        if (g.vy != 0.0f) {
            world_->WorldToTile(g.x, ny, row, col);
            hitY = world_->IsBlockingBullet(row, col);
            if (!hitY)
                g.y = ny;
        }
        // 斜向穿角：两个单轴都可行，但对角格是墙 → 回退并双轴反弹
        if (!hitX && !hitY && g.vx != 0.0f && g.vy != 0.0f) {
            world_->WorldToTile(nx, ny, row, col);
            if (world_->IsBlockingBullet(row, col)) {
                g.x = oldX;
                g.y = oldY;
                hitX = hitY = true;
            }
        }

        if (hitX || hitY) {
            const float before = std::sqrt(g.vx * g.vx + g.vy * g.vy);
            ApplyNadeBounce(g.vx, g.vy, hitX, hitY, Tuning::NadeBounceRestitution,
                            Tuning::NadeMinBounceSpeed);
            const float after = std::sqrt(g.vx * g.vx + g.vy * g.vy);
            ++g.wallBounces;

            // 撞墙同样会发出听觉信息（附近敌人能据此判断投掷物位置）
            if (!preview && g.bounceHearCooldown <= 0.0f) {
                g.bounceHearCooldown = Tuning::NadeBounceHearCooldown;
                EmitSound(SoundEventType::GrenadeBounce, g.x, g.y, g.team, g.ownerId, 0, g.type, g.fuse);
                std::cout << "[Nade] 撞墙反弹 (" << static_cast<int>(g.x) << "," << static_cast<int>(g.y)
                          << ") 速度 " << static_cast<int>(before) << " → " << static_cast<int>(after)
                          << std::endl;
            }
        }
    }

    // 地面摩擦（指数衰减；v0/friction ≈ 总投掷距离）
    // 飞行时缓慢自转（停下后保持角度）
    const float spinSpeed = std::sqrt(g.vx * g.vx + g.vy * g.vy);
    if (spinSpeed > 16.0f)
        g.spin = std::fmod(g.spin + spinSpeed * dt * 0.7f, 360.0f);

    const float nadeDamp = std::exp(-Tuning::NadeFriction * std::max(0.0f, dt));
    g.vx *= nadeDamp;
    g.vy *= nadeDamp;
    g.x = std::clamp(g.x, 0.0f, world_->GetMapPixelW() - 1.0f);
    g.y = std::clamp(g.y, 0.0f, world_->GetMapPixelH() - 1.0f);

    // 落点预警：速度降下来（即将停住）时广播一次位置，附近敌人会躲开落点。
    // 阈值取 200 而不是几十，是为了给反应留出约 1 秒的窗口。
    if (!preview && !g.landingWarned) {
        const float spd2 = g.vx * g.vx + g.vy * g.vy;
        if (spd2 < 400.0f * 400.0f) {
            g.landingWarned = true;
            EmitSound(SoundEventType::GrenadeBounce, g.x, g.y, g.team, g.ownerId, 0, g.type, g.fuse);
            std::cout << "[Nade] 落点 (" << static_cast<int>(g.x) << "," << static_cast<int>(g.y)
                      << ") → 落点信息已广播"
                      << "（反弹 " << g.wallBounces << " 次）" << std::endl;
        }
    }

    if (g.type == WeaponId::GrenadeDecoy && g.fuse <= 0 && std::hypot(g.vx, g.vy) > 16)
        g.fuse = .05f;
    // A slow grenade in this 2D simulation has reached the ground.
    if (g.type == WeaponId::GrenadeSmoke && spinSpeed <= Tuning::NadeMinBounceSpeed &&
        std::any_of(fires_.begin(), fires_.end(), [&](const FireZone& fire) {
            return FireContains(fire, g.x, g.y);
        }))
        g.fuse = 0.0f;
}

void CS2DSimulation::UpdateGrenades(float dt) {
    AdvanceSmokeDispersal(dt);
    // 投掷物飞行 + 撞墙反弹 + 引信
    for (auto &g : grenades_) {
        if (!g.active)
            continue;

        StepGrenade(g, dt, false);
        if (g.fuse <= 0.0f) {
            if (IsPractice() && !g.practiceReplay && g.ownerId == localActorId_) {
                auto& t = training_;
                const bool bounced = g.wallBounces > 0 && std::hypot(g.x-g.launch.x,g.y-g.launch.y) >= 100.f;
                if (t.bounced && bounced && t.landingType == g.type &&
                    std::hypot(g.x-t.landing.x,g.y-t.landing.y) <= 8.f)
                    t.qualified = true;
                t.bounced = bounced;
                t.landing = {g.x,g.y};
                t.landingType = g.type;
                t.hasLanding = true;
            }
            ExplodeGrenade(g);
            g.active = false;
        }
    }
    grenades_.erase(
        std::remove_if(grenades_.begin(), grenades_.end(), [](const Grenade &g) { return !g.active; }),
        grenades_.end());

    // 烟雾云寿命
    for (auto &s : smokes_) {
        s.life -= dt;
        s.age += dt;
    }
    smokes_.erase(
        std::remove_if(smokes_.begin(), smokes_.end(), [](const SmokeCloud &s) { return s.life <= 0.0f; }),
        smokes_.end());

    // 火区寿命 + 持续伤害（燃烧弹 / 燃烧瓶）
    for (auto &f : fires_) {
        f.life -= dt;
        f.age += dt;
        RebuildFireCells(f);
    }
    fires_.erase(
        std::remove_if(fires_.begin(), fires_.end(), [](const FireZone &f) { return f.life <= 0.0f; }),
        fires_.end());

    ExtinguishFiresInSmoke();

    const auto exposureTicks = [](float seconds) {
        return static_cast<int>((seconds + .00001f) / Tuning::FireTickInterval);
    };
    for (size_t idx = 0; idx < actors_.size(); ++idx) {
        auto& actor = actors_[idx];
        if (!actor.IsActive() || !actor.alive) continue;
        const auto source = std::find_if(fires_.begin(), fires_.end(), [&](const FireZone& fire) {
            return FireContains(fire, actor.x, actor.y);
        });
        if (source == fires_.end()) {
            actor.fireExposure = 0.0f;
            if (actor.IsBot() && idx < actorAi_.size()) AiAt(idx).molotovHurtAccum = 0.0f;
            continue;
        }
        if (actor.IsBot() && idx < actorAi_.size()) {
            AiAt(idx).molotovHurtAccum += dt;
        }
        const int before = exposureTicks(actor.fireExposure);
        actor.fireExposure += dt;
        const int after = exposureTicks(actor.fireExposure);
        for (int tick = before; tick < after; ++tick) {
            const int damage = std::min(Tuning::FireMaxTickDamage, Tuning::FireMinTickDamage + tick);
            const int prevHp = actor.health;
            counters_.fireDamage += std::min(actor.health, damage);
            ++counters_.fireTicks;
            const bool killed = ApplyDamage(actor, damage, 1.0f);
            RecordDamage(actor, source->ownerId, prevHp);
            if (actor.IsHuman() && actor.health < prevHp) {
                SimEvent dmg{};
                dmg.type = SimEventType::DamageTaken;
                dmg.targetId = actor.id;
                dmg.actorId = source->ownerId;
                dmg.dirX = source->x - actor.x;
                dmg.dirY = source->y - actor.y;
                dmg.amount = static_cast<float>(prevHp - actor.health);
                dmg.flagA = false;
                dmg.flagB = true;
                EmitSimEvent(std::move(dmg));
            }
            if (killed) {
                OnCombatantKilled(actor, DamageOwner(source->ownerId), source->weapon,
                                  source->equipmentId, Vec2{source->x, source->y});
                break;
            }
        }
    }

    for (auto &decoy : decoys_) {
        decoy.life -= dt;
        decoy.nextShot -= dt;
        if (decoy.life <= 0) {
            {
                SimEvent ev{};
                ev.type = SimEventType::GrenadeEvent;
                ev.grenadeKind = GrenadeEventKind::ExplodeDecoy;
                ev.actorId = decoy.ownerId;
                ev.x = decoy.x;
                ev.y = decoy.y;
                EmitSimEvent(std::move(ev));
            }
            EmitSound(SoundEventType::Explosion, decoy.x, decoy.y, decoy.team, decoy.ownerId);
        } else if (decoy.nextShot <= 0) {
            {
                SimEvent ev{};
                ev.type = SimEventType::ShotFired;
                ev.actorId = decoy.ownerId;
                ev.weapon = decoy.weapon;
                ev.x = decoy.x;
                ev.y = decoy.y;
                ev.flagD = true;
                EmitSimEvent(std::move(ev));
            }
            EmitSound(SoundEventType::Gunshot, decoy.x, decoy.y, decoy.team, decoy.ownerId,
                      GunshotRadius(WeaponDB::Get(decoy.weapon)));
            ++decoy.shot;
            decoy.nextShot =
                decoy.shot % 3 == 0 ? 1.1f : std::max(.09f, WeaponDB::Get(decoy.weapon).cooldown);
        }
    }
    decoys_.erase(
        std::remove_if(decoys_.begin(), decoys_.end(), [](const Decoy &decoy) { return decoy.life <= 0; }),
        decoys_.end());

    // 统一闪光致盲衰减（本地玩家在 UpdateHumanActor 已衰减过的不再重复？这里对全体统一衰减，其余处不再额外衰减）
    for (auto& actor : actors_) {
        if (actor.flashTimer > 0.0f) {
            actor.flashTimer -= dt;
            if (actor.flashTimer <= 0.0f) {
                actor.flashTimer = 0.0f;
                actor.flashPeak = 0.0f;
            }
        }
    }
}

float CS2DSimulation::ExpectedBlastDamage(float x, float y, const Player &target) const {
    const float distance = std::hypot(target.x - x, target.y - y);
    if (distance >= Tuning::NadeBlastRadius)
        return 0;
    const auto &pose = BodyGeometry::Get(target.AppearanceKey(), ActorPoseSlot(target));
    int exposed = 0, total = 0;
    for (size_t i = 0; i < pose.samples.size(); i += 8) {
        const auto point =
            BodyGeometry::Transform(pose.samples[i], target.x, target.y, target.size, target.EffectiveAim(),
                                    static_cast<int>(target.animState), target.animTimer);
        exposed += visibility_.HasLineOfSight(x, y, point.x, point.y) ? 1 : 0;
        ++total;
    }
    const float falloff = 1 - distance / Tuning::NadeBlastRadius;
    return total ? Tuning::NadeMaxDamage * falloff * falloff * exposed / total : 0;
}

void CS2DSimulation::RebuildFireCells(FireZone &fire) const {
    if (!world_ || fire.terrainRevision == world_->Revision())
        return;
    fire.terrainRevision = world_->Revision();
    constexpr float step = Tuning::FireCellSize;
    const int extent = static_cast<int>(std::ceil(fire.radius / step)), width = extent * 2 + 1;
    fire.cellExtent = extent;
    fire.cellCoverage.assign(width * width, 0);
    std::vector<bool> visited(width * width, false);
    std::vector<Vec2i> queue;
    fire.cells.clear();
    auto legal = [&](int x, int y) {
        const float px = fire.x + x * step, py = fire.y + y * step;
        return (x * x + y * y) * step * step <= fire.radius * fire.radius &&
               !world_->CheckRectCollision(px - step * .5f, py - step * .5f, step, step);
    };
    Vec2i seed{};
    if (!legal(0, 0)) {
        int nearest = 1000;
        for (int y = -2; y <= 2; ++y)
            for (int x = -2; x <= 2; ++x) {
                const int distance = x * x + y * y;
                if (distance < nearest && legal(x, y)) {
                    seed = {x, y};
                    nearest = distance;
                }
            }
        if (nearest == 1000)
            return;
    }
    queue.push_back(seed);
    visited[(seed.y + extent) * width + seed.x + extent] = true;
    for (size_t i = 0; i < queue.size(); ++i) {
        const auto p = queue[i];
        fire.cells.push_back({fire.x + p.x * step, fire.y + p.y * step});
        fire.cellCoverage[(p.y + extent) * width + p.x + extent] = 1;
        const Vec2i next[] = {{p.x - 1, p.y}, {p.x + 1, p.y}, {p.x, p.y - 1}, {p.x, p.y + 1}};
        for (auto n : next) {
            if (std::abs(n.x) > extent || std::abs(n.y) > extent)
                continue;
            const int index = (n.y + extent) * width + n.x + extent;
            if (visited[index])
                continue;
            visited[index] = true;
            if (legal(n.x, n.y))
                queue.push_back(n);
        }
    }
}

bool CS2DSimulation::FireContains(const FireZone &fire, float x, float y) const {
    if (fire.life <= 0.0f) return false;
    const float radius = Tuning::FireEffectiveRadius(fire.radius, fire.age, fire.life);
    if (std::abs(x - fire.x) > radius + Tuning::FireCellSize ||
        std::abs(y - fire.y) > radius + Tuning::FireCellSize) return false;
    if (!fire.cellCoverage.empty()) {
        const int gx = static_cast<int>(std::floor((x-fire.x)/4)), gy = static_cast<int>(std::floor((y-fire.y)/4));
        const int extent = fire.cellExtent, width = extent*2+1;
        for (int cy=gy; cy<=gy+1; ++cy) {
            for (int cx=gx; cx<=gx+1; ++cx) {
                if (std::abs(cx)>extent || std::abs(cy)>extent) continue;
                if (fire.cellCoverage[(cy+extent)*width+cx+extent] &&
                    std::hypot(cx*4.0f,cy*4.0f)<=radius &&
                    std::abs(fire.x+cx*4-x)<=2 && std::abs(fire.y+cy*4-y)<=2) return true;
            }
        }
        return false;
    }
    for (const auto cell : fire.cells)
        if (std::hypot(cell.x - fire.x, cell.y - fire.y) <= radius && std::abs(cell.x - x) <= 2 &&
            std::abs(cell.y - y) <= 2)
            return true;
    return false;
}

bool CS2DSimulation::SmokeExtinguishesFire(const SmokeCloud& smoke, const FireZone& fire) const {
    const float radius = Tuning::FireEffectiveRadius(fire.radius, fire.age, fire.life);
    const float reach = smoke.radius + radius + Tuning::FireCellSize;
    if (std::abs(smoke.x - fire.x) > reach || std::abs(smoke.y - fire.y) > reach) return false;
    const auto volume = smoke.Optics(&smokeBlasts_);
    if (FireContains(fire, smoke.x, smoke.y) && volume.DensityAt(smoke.x, smoke.y) >= Tuning::SmokeExtinguishDensity) {
        return true;
    }
    return std::any_of(fire.cells.begin(), fire.cells.end(), [&](Vec2 cell) {
        const float dx = cell.x - fire.x, dy = cell.y - fire.y;
        return dx * dx + dy * dy <= radius * radius &&
               volume.DensityAt(cell.x, cell.y) >= Tuning::SmokeExtinguishDensity;
    });
}

void CS2DSimulation::ExtinguishFiresInSmoke() {
    if (smokes_.empty()) return;
    fires_.erase(std::remove_if(fires_.begin(), fires_.end(), [&](const FireZone& fire) {
        return std::any_of(smokes_.begin(), smokes_.end(), [&](const SmokeCloud& smoke) {
            return SmokeExtinguishesFire(smoke, fire);
        });
    }), fires_.end());
}

void CS2DSimulation::ExplodeGrenade(const Grenade& g) {
    switch (g.type) {
        case WeaponId::GrenadeHE: {
            const bool dispersesSmoke = std::any_of(smokes_.begin(), smokes_.end(), [&](const SmokeCloud& smoke) {
                const float smokeRadius = Tuning::SmokeEffectiveRadius(smoke.radius, smoke.age, smoke.expandTime, smoke.life);
                const float reach = Tuning::SmokeBlastRadius + smokeRadius;
                const float dx = smoke.x - g.x, dy = smoke.y - g.y;
                return smoke.life > 0.0f && dx * dx + dy * dy < reach * reach;
            });
            if (dispersesSmoke) AddSmokeDispersal(g.x, g.y);
            const float RADIUS  = Tuning::NadeBlastRadius;

            for (auto& p : actors_) {
                if (!p.IsActive() || !p.alive) continue;   // 道具对所有人（含己方与投掷者）生效
                const float dx = p.x - g.x;
                const float dy = p.y - g.y;
                const float d = std::sqrt(dx * dx + dy * dy);
                if (d > RADIUS) continue;
                const int blastDmg = static_cast<int>(ExpectedBlastDamage(g.x, g.y, p));
                if (blastDmg <= 0) continue;
                const int prevHp = p.health;
                const bool armored = p.armor > 0;
                const bool killed = ApplyDamage(p, blastDmg, 0.5f);
                RecordDamage(p, g.ownerId, prevHp);   // 爆炸按 50% 穿透
                if (p.IsHuman() && p.health < prevHp) {
                    SimEvent dmg{};
                    dmg.type = SimEventType::DamageTaken;
                    dmg.targetId = p.id;
                    dmg.actorId = g.ownerId;
                    dmg.dirX = g.x - p.x;
                    dmg.dirY = g.y - p.y;
                    dmg.amount = static_cast<float>(prevHp - p.health);
                    dmg.flagA = armored;
                    dmg.flagB = true;
                    EmitSimEvent(std::move(dmg));
                }
                if (killed) {
                    OnCombatantKilled(p, DamageOwner(g.ownerId), g.type, g.equipmentId, Vec2{g.x, g.y});
                }
            }

            // 爆闪、碎片及烟尘由世界渲染阶段绘制。
            blasts_.push_back(BlastFx{ g.x, g.y, Tuning::NadeBlastFxTime,
                                       Tuning::NadeBlastFxTime });

            {
                SimEvent ev{};
                ev.type = SimEventType::GrenadeEvent;
                ev.grenadeKind = GrenadeEventKind::ExplodeHE;
                ev.flagA = dispersesSmoke;
                ev.actorId = g.ownerId;
                ev.weapon = g.type;
                ev.x = g.x;
                ev.y = g.y;
                EmitSimEvent(std::move(ev));
            }
            EmitSound(SoundEventType::Explosion, g.x, g.y, g.team);
            break;
        }
        case WeaponId::GrenadeFlash: {
            {
                SimEvent ev{};
                ev.type = SimEventType::GrenadeEvent;
                ev.grenadeKind = GrenadeEventKind::ExplodeFlash;
                ev.actorId = g.ownerId;
                ev.weapon = g.type;
                ev.x = g.x;
                ev.y = g.y;
                EmitSimEvent(std::move(ev));
            }
            EmitSound(SoundEventType::Flashbang, g.x, g.y, g.team);
            // 致盲：距离越近越久（平方衰减）+ 墙体遮挡
            for (auto& t : actors_) {
                if (!t.IsActive() || !t.alive) continue;
                const float dx = t.x - g.x;
                const float dy = t.y - g.y;
                const float d = std::sqrt(dx * dx + dy * dy);
                if (d >= Tuning::FlashRadius) continue;
                if (!visibility_.HasLineOfSight(g.x, g.y, t.x, t.y)) continue;
                const float smokeTrans = SmokeTransmission(g.x, g.y, t.x, t.y);
                if (smokeTrans <= 0.05f) continue;
                const float aim = t.EffectiveAim();
                constexpr float backFlashMultiplier = .25f;
                // 脚下零距离（d <= 1e-4f）直接吃满闪 1.0f；其余按视线点积平滑过渡
                float angleFactor = 1.0f;
                if (d > 1e-4f) {
                    const float dot = (dx * std::cos(aim) + dy * std::sin(aim)) / d;
                    const float u = std::clamp((dot + 0.3f) / 0.6f, 0.0f, 1.0f);
                    angleFactor = 1.0f - (1.0f - backFlashMultiplier) * u;
                }
                const float exposure = angleFactor * smokeTrans;
                const float blind = ComputeFlashBlind(d) * exposure;
                const float inten = ComputeFlashIntensity(d) * exposure;
                if (blind > 0.0f) {
                    t.flashTimer = std::max(t.flashTimer, blind);
                    t.flashPeak  = std::max(t.flashPeak, inten);
                }
            }
            break;
        }
        case WeaponId::GrenadeSmoke: {
            SmokeCloud s;
            s.x = g.x;
            s.y = g.y;
            s.radius = Tuning::SmokeRadius;
            s.maxLife = 12.0f;
            s.age = 0.0f;
            s.expandTime = 1.6f;
            s.seed = std::fmod(g.x * 0.013f + g.y * 0.017f, 1.0f);
            s.life = 12.0f;
            smokes_.push_back(s);
            ExtinguishFiresInSmoke();
            {
                SimEvent ev{};
                ev.type = SimEventType::GrenadeEvent;
                ev.grenadeKind = GrenadeEventKind::ExplodeSmoke;
                ev.actorId = g.ownerId;
                ev.weapon = g.type;
                ev.x = g.x;
                ev.y = g.y;
                EmitSimEvent(std::move(ev));
            }
            EmitSound(SoundEventType::SmokePop, g.x, g.y, g.team);
            break;
        }
        case WeaponId::GrenadeMolotov:
        case WeaponId::GrenadeIncendiary: {
            FireZone f;
            f.x = g.x;
            f.y = g.y;
            const bool incendiary = g.type == WeaponId::GrenadeIncendiary;
            f.radius = incendiary ? Tuning::IncendiaryRadius : Tuning::FireRadius;
            f.life = f.maxLife = incendiary ? Tuning::IncendiaryLife : Tuning::FireLife;
            f.age = 0.0f;
            f.seed = std::fmod(g.x * 0.011f + g.y * 0.019f, 1.0f);
            f.ownerId = g.ownerId;
            f.weapon = g.type;
            f.equipmentId = g.equipmentId;
            RebuildFireCells(f);
            if (f.cells.empty() || std::any_of(smokes_.begin(), smokes_.end(), [&](const SmokeCloud& smoke) {
                    return SmokeExtinguishesFire(smoke, f);
                })) break;
            fires_.push_back(std::move(f));
            {
                SimEvent ev{};
                ev.type = SimEventType::GrenadeEvent;
                ev.grenadeKind = GrenadeEventKind::IgniteFire;
                ev.actorId = g.ownerId;
                ev.weapon = g.type;
                ev.x = g.x;
                ev.y = g.y;
                EmitSimEvent(std::move(ev));
            }
            EmitSound(SoundEventType::Explosion, g.x, g.y, g.team);
            break;
        }
        case WeaponId::GrenadeDecoy: {
            Decoy decoy;
            decoy.x = g.x;
            decoy.y = g.y;
            decoy.ownerId = g.ownerId;
            decoy.team = g.team;
            decoy.weapon = g.imitate;
            decoys_.push_back(decoy);
            break;
        }
        default:
            break;
    }
}

float CS2DSimulation::SmokeOpacityAt(float x, float y) const {
    return 1.0f - SmokeTransmission(x, y, x, y);
}

float CS2DSimulation::SmokeTransmission(float x1, float y1, float x2, float y2) const {
    if (smokes_.empty()) return 1.0f;
    const SmokeField::Ray ray(x1, y1, x2, y2);
    float transmission = 1.0f;
    for (const auto& smoke : smokes_) {
        transmission *= ray.Transmission(smoke.Optics(&smokeBlasts_, &smokeBulletHoles_));
        if (transmission <= 0.0f) break;
    }
    return transmission;
}

bool CS2DSimulation::SegmentBlockedBySmoke(float x1, float y1, float x2, float y2, float blockDensity) const {
    return SmokeTransmission(x1, y1, x2, y2) <= (1.0f - blockDensity);
}

bool CS2DSimulation::RecordSmokeBulletHoles(float x1, float y1, float x2, float y2, WeaponId weapon,
                                             float previousTravel) {
    if (smokes_.empty() || weapon == WeaponId::None ||
        WeaponDB::Get(weapon).cls == WeaponClass::Melee) {
        return false;
    }
    const float dx = x2 - x1;
    const float dy = y2 - y1;
    const float lenSq = dx * dx + dy * dy;
    if (lenSq <= 0.01f) return false;

    bool intersects = false;
    const bool pellet = WeaponDB::Get(weapon).cls == WeaponClass::Shotgun;
    for (const auto& smoke : smokes_) {
        const float effR = Tuning::SmokeEffectiveRadius(smoke.radius, smoke.age, smoke.expandTime, smoke.life);
        if (effR <= 1.0f) continue;
        // 必须使用无限直线到圆心的垂足计算弦半长，避免线段全在烟内时被 clamped 距离错误截断
        const float proj = ((smoke.x - x1) * dx + (smoke.y - y1) * dy) / lenSq;
        const float footX = x1 + proj * dx;
        const float footY = y1 + proj * dy;
        const float linePerpSq = (footX - smoke.x) * (footX - smoke.x) + (footY - smoke.y) * (footY - smoke.y);
        if (linePerpSq >= effR * effR) continue;
        const float half = std::sqrt(std::max(0.0f, (effR * effR - linePerpSq) / lenSq));
        const float t0 = std::clamp(proj - half, 0.0f, 1.0f);
        const float t1 = std::clamp(proj + half, 0.0f, 1.0f);
        if (t1 <= t0) continue;
        const float hx1 = x1 + t0 * dx, hy1 = y1 + t0 * dy;
        const float hx2 = x1 + t1 * dx, hy2 = y1 + t1 * dy;
        intersects = true;
        const bool dupFresh = std::any_of(smokeBulletHoles_.begin(), smokeBulletHoles_.end(),
            [&](const SmokeField::BulletHole& ex) {
                return ex.age < 0.04f && std::hypot(ex.x1 - hx1, ex.y1 - hy1) < 10.0f;
            });
        if (dupFresh) continue;
        if (smokeBulletHoles_.size() >= 16) smokeBulletHoles_.erase(smokeBulletHoles_.begin());
        SmokeField::BulletHole hole;
        hole.x1 = hx1;
        hole.y1 = hy1;
        hole.x2 = hx2;
        hole.y2 = hy2;
        hole.age = 0.01f;
        hole.SetDistance(previousTravel + t0 * std::sqrt(lenSq), pellet);
        smokeBulletHoles_.push_back(hole);
    }
    return intersects;
}

// ============================================================================
// 死亡处理
// ============================================================================

void CS2DSimulation::OnCombatantKilled(Player &victim, Player *killer, WeaponId weapon, std::uint64_t equipmentId, std::optional<Vec2> sourcePosition, bool headshot) {
    const ActorId victimId = ActorIdOf(victim);
    const ActorId killerId = killer ? ActorIdOf(*killer) : kInvalidActorId;
    if (victimId != kInvalidActorId) {
        SimEvent stopDefuse{};
        stopDefuse.type = SimEventType::BombEvent;
        stopDefuse.bombKind = BombEventKind::DefuseStopped;
        stopDefuse.actorId = victimId;
        EmitSimEvent(std::move(stopDefuse));

        SimEvent stopPlant{};
        stopPlant.type = SimEventType::BombEvent;
        stopPlant.bombKind = BombEventKind::PlantStopped;
        stopPlant.actorId = victimId;
        EmitSimEvent(std::move(stopPlant));
    }
    victim.defuseProgress = 0;
    if (victimId != kInvalidActorId && activeDefuser_ == victimId) {
        activeDefuser_ = kInvalidActorId;
    }
    victim.plantProgress = 0.0f;
    if (!victim.alive)
        return;

    auto displayName = [&](const Player& p, ActorId id) -> std::string {
        if (id == localActorId_ && p.name.empty()) return "你";
        if (!p.name.empty()) return p.name;
        return (p.IsHuman() ? "P" : "BOT#") + std::to_string(id);
    };

    KillFeedEntry event;
    event.equipmentId = equipmentId;
    if (!event.equipmentId && killer) {
        for (int slot = 0; slot < 5; ++slot) if (killer->weapons[slot] == weapon) event.equipmentId = killer->equipment[slot].id;
    }
    event.sourcePosition = sourcePosition.value_or(killer ? Vec2{killer->x, killer->y} : Vec2{victim.x, victim.y});
    event.id = nextKillEventId_++;
    event.timestamp = clockSec_;
    event.killer = killer ? displayName(*killer, killerId) : "环境";
    event.victim = displayName(victim, victimId);
    event.killerTeam = killer ? killer->team : Team::None;
    event.victimTeam = victim.team;
    event.weapon = weapon;
    event.headshot = headshot;
    event.personal = (killerId == localActorId_ || victimId == localActorId_);
    event.text = event.killer + " 击杀 " + event.victim;
    killFeed_.insert(killFeed_.begin(), event);
    if (killFeed_.size() > 6)
        killFeed_.resize(6);

    victim.alive = false;
    victim.health = 0;
    victim.deathTimer = 0.0f;
    victim.animState = AnimState::Dead;
    victim.vx = victim.vy = 0.0f;
    victim.reloading = false;
    victim.interactHeld = false;
    victim.fireHeld = false;
    victim.scopeLevel = 0;
    victim.scopeEngagement = 0.0f;
    victim.scoped = false;
    ++victim.deaths;
    victim.tracking.damageBy = {};
    if (!IsPractice() && mode_ != MatchMode::DeathMatch && !round_.IsDecided() &&
        AliveCount(victim.team) == 1 && AliveCount(TeamManager::Opponent(victim.team)) >= 2) {
        for (auto& a : actors_) if (a.team == victim.team && a.alive && a.IsActive())
            a.tracking.outnumbered = true;
    }

    const bool isLocalVictim = (victimId == localActorId_);

    {
        SimEvent kf{};
        kf.type = SimEventType::KillFeed;
        kf.killEventId = event.id;
        kf.equipmentId = event.equipmentId;
        kf.actorId = killerId;
        kf.targetId = victimId;
        kf.weapon = event.weapon;
        kf.flagD = event.headshot;
        kf.team = event.killerTeam;
        kf.victimTeam = event.victimTeam;
        kf.x = event.sourcePosition.x;
        kf.y = event.sourcePosition.y;
        kf.amount = event.timestamp;
        kf.killerName = event.killer;
        kf.victimName = event.victim;
        kf.text = event.text;
        EmitSimEvent(std::move(kf));
    }

    // 倒地也会出声：附近单位听到后转向警戒
    EmitSound(SoundEventType::Death, victim.x, victim.y, victim.team, victimId);

    if (victim.team != Team::None) {
        auto& contacts = ContactsOf(TeamManager::Opponent(victim.team));
        contacts.erase(std::remove_if(contacts.begin(), contacts.end(),
            [&](const EnemyContact& contact) { return contact.id == victimId; }), contacts.end());
    }

    for (auto& ai : actorAi_) {
        ai.heard.erase(std::remove_if(ai.heard.begin(), ai.heard.end(), [&](const HeardSound& sound) {
            return sound.sourceId == victimId && (sound.type == SoundEventType::Footstep ||
                sound.type == SoundEventType::Gunshot || sound.type == SoundEventType::Reload);
        }), ai.heard.end());
        if (ai.alertSource == victimId) ai.alertTimer = 0.0f;
    }
    if (killer && killer != &victim) {
        if (IsHostile(victim, *killer)) {
            ++killer->kills;
            if (headshot) ++killer->report.headshots;
            for (auto& mate : actors_) {
                if (mate.id != killerId && mate.team == killer->team && mate.IsActive() &&
                    mate.id >= 0 && mate.id < kMaxActors && victim.tracking.damageBy[mate.id] >= 40)
                    ++mate.report.assists;
            }
        } else {
            // P0-2: friendly kill does not count as a kill; kept separately.
            ++killer->teamKills;
        }
        if (weapon != WeaponId::None && IsHostile(victim, *killer)) {
            Credit(*killer, economy_.GrantKill(WeaponDB::KillReward(weapon)), &Earnings::kills);
        }
    }

    // C4 携带者阵亡 → C4 掉在原地
    if (mode_ == MatchMode::BombDefusal && bombCarrier_ != kInvalidActorId && victimId == bombCarrier_) {
        DropC4(victim.x, victim.y);
    }

    // 阵亡掉落：主武器 → 副武器 → 随机投掷物
    DropEquipmentOnDeath(victim);

    // 教练：记录阵亡点 + 双方减员事件
    {
        const std::string area = world_ ? world_->FindAreaAt(victim.x, victim.y) : std::string();
        if (victim.team == Team::T || victim.team == Team::CT) {
            AreaControlFor(victim.team).OnAllyDiedAt(victim.x, victim.y, clockSec_);
        }
        for (Team t : {Team::T, Team::CT}) {
            RoundMemo::Death d;
            d.team = victim.team;
            d.area = area;
            d.x = victim.x;
            d.y = victim.y;
            d.atSec = clockSec_;
            CoachFor(t).deaths.push_back(d);
            CoachOnEvent(t, victim.team == t ? CoachEventType::AllyDown : CoachEventType::EnemyDown, area);
        }
        if (victim.IsHuman()) {
            CoachOnEvent(victim.team, CoachEventType::HumanDied, area);
        }
    }

    // 记录阵亡点：队友会尝试「补枪」（trade）
    lastDeathX_ = victim.x;
    lastDeathY_ = victim.y;
    lastDeathTeam_ = victim.team;
    lastDeathTimer_ = 3.5f;
    if (victim.team == Team::T || victim.team == Team::CT) {
        auto& tt = teamTrade_[victim.team == Team::CT ? 1 : 0];
        tt.valid = true;
        tt.timer = 4.0f;
        tt.victimId = victimId;
        // 若已知开枪位置（弹道起点，等同火光/枪声定位），优先冲往交火方位，否则去阵亡点
        if (sourcePosition && weapon != WeaponId::None &&
            WeaponDB::Get(weapon).cls != WeaponClass::Grenade &&
            WeaponDB::Get(weapon).cls != WeaponClass::Bomb) {
            tt.x = sourcePosition->x;
            tt.y = sourcePosition->y;
        } else {
            tt.x = victim.x;
            tt.y = victim.y;
        }
        if (killer && killer->IsActive() && weapon != WeaponId::None) {
            // 仅当有己方成员处于听声或视野距离时记录击杀武器，防止跨图 C4/无声全知
            for (const auto& mate : actors_) {
                if (!mate.IsActive() || !mate.alive || mate.team != victim.team) continue;
                const float d = std::hypot(mate.x - killer->x, mate.y - killer->y);
                if (d <= GunshotRadius(WeaponDB::Get(weapon)) || CanSeePoint(mate, killer->x, killer->y)) {
                    RecordObservedEnemyWeapon(victim.team, killer->id, weapon);
                    break;
                }
            }
        }
    }

    if (mode_ == MatchMode::DeathMatch) {
        victim.respawnTimer = BOT_RESPAWN_DELAY;
        if (isLocalVictim) botRespawnTimer_ = BOT_RESPAWN_DELAY;
    }
    if (isLocalVictim) {
        std::cout << "[CS2D] 玩家阵亡 (累计 " << victim.deaths << ")" << std::endl;
    } else {
        std::cout << "[CS2D] #" << victimId << " 阵亡 (" << TeamName(victim.team) << ")" << std::endl;
    }
}

// ============================================================================
// 统一伤害入口
// ============================================================================

// ============================================================================
// 伤害结算（契约 v1.2）
// CS2 机制：护甲按武器的穿透率放行一部分伤害，剩余被护甲吸收，
// 并按吸收量的一半消耗护甲点数；护甲不够时没吸掉的部分转成伤害。
// ============================================================================
CS2DSimulation::ArmorDamageResult CS2DSimulation::ResolveArmorDamage(int amount, float armorPen,
                                                         int armorPoints) {
    ArmorDamageResult r;
    if (amount <= 0) return r;

    r.healthDamage = amount;
    if (armorPoints <= 0) return r;                 // 没甲：全额进血

    const float pen = std::clamp(armorPen, 0.0f, 1.0f);
    int through = static_cast<int>(std::lround(static_cast<float>(amount) * pen));
    through = std::clamp(through, 0, amount);
    const int absorbed = amount - through;
    int armorLoss = (absorbed + 1) / 2;             // CS2：护甲值按被吸收量的一半掉

    // 护甲不够：没吸收掉的部分按剩余护甲比例转成伤害
    if (armorLoss > armorPoints) {
        const float keep = static_cast<float>(armorPoints) / static_cast<float>(armorLoss);
        armorLoss = armorPoints;
        through = amount - static_cast<int>(std::lround(static_cast<float>(absorbed) * keep));
        through = std::clamp(through, 0, amount);
    }

    r.healthDamage = through;
    r.armorLoss    = armorLoss;
    return r;
}

void CS2DSimulation::RecordDamage(Player& victim, ActorId attacker, int before) {
    auto* source = FindActor(attacker);
    if (!source || !IsHostile(victim, *source) || source == &victim || IsPractice()) return;
    const int dealt = std::max(0, before - victim.health);
    source->report.damage += dealt;
    if (attacker >= 0 && attacker < kMaxActors) victim.tracking.damageBy[attacker] += dealt;
}

bool CS2DSimulation::ApplyDamage(Player& victim, int amount, float armorPen, bool requiresHelmet) {
    if (!victim.alive || amount <= 0 || IsPractice()) return false;

    const int protection = requiresHelmet && !victim.helmet ? 0 : victim.armor;
    const ArmorDamageResult r = ResolveArmorDamage(amount, armorPen, protection);
    if (r.armorLoss>0) for (auto& record:victim.armorEquipment) record.used=true;
    victim.armor = std::max(0, victim.armor - r.armorLoss);
    if (victim.armor <= 0) victim.helmet = false;   // 护甲耗尽，头盔失效

    victim.health -= r.healthDamage;
    if (victim.health <= 0) {
        victim.health = 0;
        return true;
    }
    return false;
}

// ============================================================================
// 换弹 / 视野 / 安全距离
// ============================================================================

void CS2DSimulation::StartReload(Player& p) {
    if (p.reloading) return;

    const WeaponDef& def = p.CurrentWeapon();
    if (def.magazine <= 0) return;          // 刀/投掷物不换弹
    if (p.ammo >= p.maxAmmo) return;        // 弹匣已满
    if (p.reserve <= 0) return;             // 没有备弹，无法换弹

    p.reloading   = true;
    p.reloadTimer = def.reloadTime;         // 每把枪不同，取自素材时长
    p.scopeLevel = 0;
    p.scopeEngagement = 0.0f;
    p.scoped = false;
    const ActorId pId = ActorIdOf(p);

    // 换弹声会暴露位置：附近敌人能听见（约 220px），可趁机前压
    EmitSound(SoundEventType::Reload, p.x, p.y, p.team, pId);
    {
        SimEvent ev{};
        ev.type = SimEventType::ReloadStarted;
        ev.actorId = pId;
        ev.weapon = def.id;
        ev.x = p.x;
        ev.y = p.y;
        EmitSimEvent(std::move(ev));
    }
}

void CS2DSimulation::UpdateReload(Player& p, float dt) {
    if (!p.reloading) return;
    p.reloadTimer -= dt;
    if (p.reloadTimer <= 0.0f) {
        p.reloading = false;
        p.reloadTimer = 0.0f;
        // 从备弹里取出子弹补满弹匣（备弹不够就装多少算多少）
        const int need = std::max(0, p.maxAmmo - p.ammo);
        const int take = std::min(need, p.reserve);
        p.ammo    += take;
        p.reserve -= take;
        p.SaveAmmoToSlot();
    }
}

bool CS2DSimulation::IsEnemyNearby(float x, float y, float safeRadius, Team myTeam, ActorId excludeId) const {
    const float r2 = safeRadius * safeRadius;
    for (const auto& u : actors_) {
        if (!u.IsActive() || !u.alive || u.id == excludeId) continue;
        if (mode_ != MatchMode::DeathMatch && u.team == myTeam) continue;
        const float dx = u.x - x;
        const float dy = u.y - y;
        if (dx * dx + dy * dy < r2) return true;
    }
    return false;
}



// ============================================================================
// 掉落武器 / 拾取
// ============================================================================

void CS2DSimulation::DropEquipmentOnDeath(Player& victim) {
    if (victim.hasDefuseKit) {
        DroppedItem kit;
        kit.defuseKit = true;
        kit.equipment = victim.kitEquipment;
        victim.kitEquipment = {};
        kit.x = victim.x;
        kit.y = victim.y;
        kit.pickupDelay = .8f;
        drops_.push_back(kit);
        victim.hasDefuseKit = false;
    }
    WeaponId dropId = WeaponId::None;
    bool isGrenade = false;
    bool fromPrimary = false;
    int grenadeIndex = -1;
    int  dropMag = 0, dropReserve = 0;

    // 优先级 1：主武器
    if (victim.weapons[0] != WeaponId::None) {
        dropId = victim.weapons[0];
        fromPrimary = true;
    } else {
        // 优先级 2：副武器（包括起始手枪）
        if (victim.weapons[1] != WeaponId::None) {
            dropId = victim.weapons[1];
        } else if (victim.grenadeCount > 0) {
            // 优先级 3：随机掉一个投掷物
            const int idx = static_cast<int>(rng_() % static_cast<unsigned>(victim.grenadeCount));
            dropId = victim.grenades[idx];
            grenadeIndex = idx;
            isGrenade = true;
        }
    }

    if (dropId == WeaponId::None) return;

    // 记录丢弃瞬间该武器的弹药：主武器可能正被手持（实时值），否则读它自己的槽位
    if (!isGrenade) {
        const int slot = fromPrimary ? 0 : 1;
        if (victim.weaponSlot == slot) {
            dropMag     = victim.ammo;
            dropReserve = victim.reserve;
        } else {
            dropMag     = victim.ammoSlot[slot];
            dropReserve = victim.reserveSlot[slot];
        }
    }

    DroppedItem it;
    const int sourceSlot=fromPrimary ? 0 : 1;
    it.equipment=isGrenade ? victim.grenadeEquipment[grenadeIndex] : victim.equipment[sourceSlot];
    it.fireState=victim.fireStates[sourceSlot];
    it.id = dropId;
    it.isGrenade = isGrenade;
    it.life = 30.0f;
    it.hasAmmoState = !isGrenade;
    it.magAmmo      = dropMag;
    it.reserveAmmo  = dropReserve;
    // 随机平铺朝向 + 少量抖动，避免多件物品完全重叠
    std::uniform_real_distribution<float> ang(0.0f, 360.0f);
    std::uniform_real_distribution<float> jitter(-10.0f, 10.0f);
    it.x   = victim.x + jitter(rng_);
    it.y   = victim.y + jitter(rng_);
    it.rot = ang(rng_);
    it.pickupDelay = 0.8f;   // 丢下后 0.8 秒内不能捡回
    drops_.push_back(it);

    std::cout << "[Drop] " << TeamName(victim.team) << " 掉落 "
              << WeaponDB::Get(dropId).name
              << (isGrenade ? "" : (" 弹匣 " + std::to_string(dropMag)
                                    + " 备弹 " + std::to_string(dropReserve)))
              << " @(" << static_cast<int>(victim.x) << ","
              << static_cast<int>(victim.y) << ")" << std::endl;
}

void CS2DSimulation::TryPickupDropsFor(ActorId actorId, bool manual) {
    // CT participants can recover a dropped kit independently of weapon pickup.
    for (auto &drop : drops_) {
        if (!drop.defuseKit || drop.pickupDelay > 0)
            continue;
        for (auto &actor : actors_) {
            if (!drop.defuseKit || !actor.IsActive() || !actor.alive || actor.team != Team::CT || actor.hasDefuseKit)
                continue;
            if (std::hypot(actor.x - drop.x, actor.y - drop.y) > Tuning::DropPickupRadius)
                continue;
            actor.hasDefuseKit = true;
            actor.kitEquipment = drop.equipment;
            drop.defuseKit = false;
            {
                SimEvent ev{};
                ev.type = SimEventType::ItemPickedUp;
                ev.actorId = actor.id;
                ev.x = actor.x;
                ev.y = actor.y;
                ev.flagA = true;
                EmitSimEvent(std::move(ev));
            }
        }
    }

    auto tryPickupOne = [&](Player& actor, bool isManual) {
        if (!actor.IsActive() || !actor.alive) return;
        const ActorId id = actor.id;
        if (isManual) {
            int best = -1;
            float bestD2 = Tuning::ManualPickupRadius * Tuning::ManualPickupRadius;
            for (size_t i = 0; i < drops_.size(); ++i) {
                if (drops_[i].id == WeaponId::None || drops_[i].pickupDelay > 0.0f) continue;
                const float dx = drops_[i].x - actor.x;
                const float dy = drops_[i].y - actor.y;
                const float d2 = dx * dx + dy * dy;
                if (d2 < bestD2) { bestD2 = d2; best = static_cast<int>(i); }
            }
            if (best < 0) return;

            const DroppedItem d = drops_[static_cast<size_t>(best)];
            const WeaponDef &def = WeaponDB::Get(d.id);
            const int oldSlot = actor.weaponSlot;
            const WeaponId oldWeapon = actor.CurrentWeapon().id;
            bool taken = false;

            if (d.isGrenade) {
                const int limit = WeaponDB::GrenadeLimit(d.id);
                if (actor.grenadeCount < Player::MAX_GRENADES && actor.CountGrenade(d.id) < limit) {
                    actor.grenadeEquipment[actor.grenadeCount] = d.equipment;
                    actor.grenades[actor.grenadeCount++] = d.id;
                    actor.SyncActiveGrenade();
                    taken = true;
                }
            } else if (def.slot == WeaponSlotKind::Primary || def.slot == WeaponSlotKind::Secondary) {
                const int slot = (def.slot == WeaponSlotKind::Primary) ? 0 : 1;
                if (actor.weapons[slot] != WeaponId::None) {
                    DropWeaponToGround(actor, slot, actor.x, actor.y);
                }
                if (d.hasAmmoState) actor.SetSlotWeaponWithAmmo(slot, d.id, d.magAmmo, d.reserveAmmo);
                else actor.SetSlotWeapon(slot, d.id);
                actor.equipment[slot] = d.equipment;
                actor.fireStates[slot] = d.fireState;
                if (actor.weaponSlot == slot) {
                    actor.LoadAmmoFromSlot();
                    actor.reloading = false;
                    actor.reloadTimer = 0.0f;
                }
                taken = true;
            }
            if (taken) {
                if (oldWeapon != actor.CurrentWeapon().id) {
                    actor.previousEquipSlot = oldSlot;
                    actor.previousEquipWeapon = oldWeapon;
                    actor.scopeLevel = 0;
                    actor.scopeEngagement = 0.0f;
                    actor.scoped = false;
                    SimEvent sr{};
                    sr.type = SimEventType::ScopeReset;
                    sr.actorId = id;
                    sr.scopeReason = Presentation::ScopeResetReason::WeaponChanged;
                    EmitSimEvent(std::move(sr));
                }
                drops_[static_cast<size_t>(best)].id = WeaponId::None;
                {
                    SimEvent ev{};
                    ev.type = SimEventType::ItemPickedUp;
                    ev.actorId = id;
                    ev.weapon = d.id;
                    ev.x = actor.x;
                    ev.y = actor.y;
                    EmitSimEvent(std::move(ev));
                }
            }
            return;
        }

        // 自动拾取（空槽才拾取）
        for (auto &drop : drops_) {
            if (drop.id == WeaponId::None || drop.pickupDelay > 0.0f ||
                drop.autoPickupExcludedActor == actor.id) continue;
            if (std::hypot(actor.x - drop.x, actor.y - drop.y) > Tuning::DropPickupRadius) continue;

            // BOT 自动拾取时若身旁也有可捡该武器的存活真人，先让真人拾取
            if (actor.IsBot()) {
                const auto &def = WeaponDB::Get(drop.id);
                const int targetSlot = (def.slot == WeaponSlotKind::Primary) ? 0 : 1;
                bool humanClaims = false;
                for (const auto& h : actors_) {
                    if (!h.IsHuman() || !h.alive) continue;
                    const bool hCanTake = drop.isGrenade
                        ? (h.grenadeCount < Player::MAX_GRENADES &&
                           h.CountGrenade(drop.id) < WeaponDB::GrenadeLimit(drop.id))
                        : (h.weapons[targetSlot] == WeaponId::None);
                    if (hCanTake && drop.autoPickupExcludedActor != h.id &&
                        std::hypot(h.x - drop.x, h.y - drop.y) <= Tuning::DropPickupRadius) {
                        humanClaims = true;
                        break;
                    }
                }
                if (humanClaims) continue;
            }

            if (drop.isGrenade) {
                const int limit = WeaponDB::GrenadeLimit(drop.id);
                if (actor.grenadeCount >= Player::MAX_GRENADES || actor.CountGrenade(drop.id) >= limit) continue;
                actor.grenadeEquipment[actor.grenadeCount] = drop.equipment;
                actor.grenades[actor.grenadeCount++] = drop.id;
                actor.SyncActiveGrenade();
            } else {
                const auto &def = WeaponDB::Get(drop.id);
                if (def.slot != WeaponSlotKind::Primary && def.slot != WeaponSlotKind::Secondary) continue;
                const int slot = (def.slot == WeaponSlotKind::Primary) ? 0 : 1;
                if (actor.weapons[slot] != WeaponId::None) continue;
                if (drop.hasAmmoState) actor.SetSlotWeaponWithAmmo(slot, drop.id, drop.magAmmo, drop.reserveAmmo);
                else actor.SetSlotWeapon(slot, drop.id);
                actor.equipment[slot] = drop.equipment;
                actor.fireStates[slot] = drop.fireState;
                if (actor.weaponSlot == slot) {
                    actor.LoadAmmoFromSlot();
                    actor.reloading = false;
                    actor.reloadTimer = 0.0f;
                }
            }
            const WeaponId pickedWeapon = drop.id;
            drop.id = WeaponId::None;
            if (actor.IsHuman()) {
                SimEvent ev{};
                ev.type = SimEventType::ItemPickedUp;
                ev.actorId = id;
                ev.weapon = pickedWeapon;
                ev.x = actor.x;
                ev.y = actor.y;
                EmitSimEvent(std::move(ev));
            }
        }
    };

    if (manual) {
        if (Player* target = FindActor(actorId)) tryPickupOne(*target, true);
    } else {
        // 先让全部存活真人自动拾取，再让全部 BOT 自动拾取（与旧行为严格对齐且兼容多真人）
        for (auto& actor : actors_) {
            if (actor.IsHuman()) tryPickupOne(actor, false);
        }
        for (auto& actor : actors_) {
            if (actor.IsBot()) tryPickupOne(actor, false);
        }
    }
}

// G：丢弃当前武器（近战不可丢弃）
void CS2DSimulation::DropWeaponToGround(Player &actor, int slot, float x, float y) {
    if (slot < 0 || slot > 4)
        return;
    const WeaponId id = actor.weapons[slot];
    if (id == WeaponId::None)
        return;

    // 丢弃瞬间的弹药：正被手持的槽用实时值，否则用它自己的缓存
    int magAmmo = 0, reserveAmmo = 0;
    if (actor.weaponSlot == slot) {
        magAmmo = actor.ammo;
        reserveAmmo = actor.reserve;
    } else {
        magAmmo = actor.ammoSlot[slot];
        reserveAmmo = actor.reserveSlot[slot];
    }

    DroppedItem it;
    it.equipment = actor.equipment[slot];
    it.fireState = actor.fireStates[slot];
    it.id = id;
    it.isGrenade = false;
    it.hasAmmoState = true;
    it.magAmmo = magAmmo;
    it.reserveAmmo = reserveAmmo;
    std::uniform_real_distribution<float> ang(0.0f, 360.0f);
    std::uniform_real_distribution<float> jitter(-12.0f, 12.0f);
    it.x = x + jitter(rng_);
    it.y = y + jitter(rng_);
    it.rot = ang(rng_);
    it.pickupDelay = 0.8f;
    drops_.push_back(it);

    std::cout << "[Drop] 换下 " << WeaponDB::Get(id).name << " 弹匣 " << magAmmo << " 备弹 " << reserveAmmo
              << std::endl;
}

void CS2DSimulation::DropCurrentWeaponFor(ActorId actorId) {
    Player* actorPtr = FindActor(actorId);
    if (!actorPtr || !actorPtr->alive) return;
    Player& actor = *actorPtr;

    // 槽位 4 = C4：G 键丢的就是 C4 本身
    if (actor.weaponSlot == 4) {
        if (mode_ == MatchMode::BombDefusal && bombCarrier_ == actorId && !bombPlanted_) {
            DropC4(actor.x, actor.y);
        } else {
            // 已经下包 / C4 已丢失：只清空槽位，避免卡在空槽
            actor.weapons[4] = WeaponId::None;
            actor.holdingC4 = false;
            EquipFallbackWeaponFor(actor);
        }
        return;
    }
    if (actor.holdingC4 && ActorHasC4(actor)) {
        DropC4(actor.x, actor.y);
        return;
    }

    const int slot = actor.weaponSlot;
    const auto droppedReceipt = (slot == 3) ? actor.grenadeEquipment[actor.grenadeSlot] : actor.equipment[slot];
    const auto droppedFireState = actor.fireStates[slot];
    if (slot == 2) return;                     // 近战不能丢

    WeaponId dropId = WeaponId::None;
    bool isGrenade = false;
    int  dropMag = 0, dropReserve = 0;

    if (slot == 3) {
        dropId = actor.ActiveGrenade();
        if (dropId == WeaponId::None) return;
        isGrenade = true;
        actor.ConsumeActiveGrenade();
        // 没有投掷物了：回到有枪的槽位
        if (actor.grenadeCount <= 0) {
            const int target = actor.weapons[0] != WeaponId::None ? 0 :
                               actor.weapons[1] != WeaponId::None ? 1 : 2;
            SwitchWeaponSlotFor(actorId, target);
        }
    } else {
        dropId = actor.weapons[slot];
        if (dropId == WeaponId::None) return;
        // 丢弃瞬间的弹药（必须在 ClearSlotWeapon 之前取）
        if (actor.weaponSlot == slot) {
            dropMag     = actor.ammo;
            dropReserve = actor.reserve;
        } else {
            dropMag     = actor.ammoSlot[slot];
            dropReserve = actor.reserveSlot[slot];
        }
        actor.ClearSlotWeapon(slot);

        // 主武器丢了 → 自动换成副武器，再不行换近战
        if (slot == 0) {
            SwitchWeaponSlotFor(actorId, actor.weapons[1] != WeaponId::None ? 1 : 2);
        } else if (slot == 1) {
            SwitchWeaponSlotFor(actorId, 2);
        }
    }

    actor.previousEquipSlot = slot;
    actor.previousEquipWeapon = dropId;
    DroppedItem it;
    it.equipment = droppedReceipt;
    it.fireState = droppedFireState;
    it.id = dropId;
    it.isGrenade = isGrenade;
    it.hasAmmoState = !isGrenade;
    it.magAmmo      = dropMag;
    it.reserveAmmo  = dropReserve;
    std::uniform_real_distribution<float> ang(0.0f, 360.0f);
    std::uniform_real_distribution<float> jitter(-10.0f, 10.0f);
    it.x   = actor.x + jitter(rng_);
    it.y   = actor.y + jitter(rng_);
    it.rot = ang(rng_);
    it.pickupDelay = 0.8f;   // 丢下后 0.8 秒内不能捡回
    drops_.push_back(it);

    std::cout << "[Drop] #" << actorId << " 丢弃 " << WeaponDB::Get(dropId).name;
    if (!isGrenade) {
        std::cout << " 弹匣 " << dropMag << " 备弹 " << dropReserve;
    }
    std::cout << std::endl;
    actor.scopeLevel = 0;
    actor.scopeEngagement = 0.0f;
    actor.scoped = false;
    {
        SimEvent sr{};
        sr.type = SimEventType::ScopeReset;
        sr.actorId = actorId;
        sr.scopeReason = Presentation::ScopeResetReason::WeaponChanged;
        EmitSimEvent(std::move(sr));
    }
}

