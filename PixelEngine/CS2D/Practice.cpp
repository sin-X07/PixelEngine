#include "CS2DSimulation.hpp"
#include <algorithm>
#include <cmath>

bool CS2DSimulation::PracticeBotPositionValid(const Player& actor, Vec2 pos, float angle) const {
    if (!world_ || !std::isfinite(pos.x) || !std::isfinite(pos.y) ||
        !CanPlaceActorAt(actor, pos.x, pos.y, angle)) return false;
    // Reserve the anchor even while a target is down or temporarily in a range session.
    for (const auto& target : training_.bots) {
        if (target.id == actor.id) continue;
        if (std::hypot(pos.x - target.anchor.x, pos.y - target.anchor.y) < 42.f) return false;
    }
    return true;
}

bool CS2DSimulation::PlacePracticeBot(const Training::BotTarget& target) {
    auto* bot = FindActor(target.id);
    if (!bot || !PracticeBotPositionValid(*bot, target.anchor, target.angle)) return false;
    Player clean;
    clean.id = target.id;
    clean.controller = ControllerKind::Bot;
    clean.team = TeamManager::Opponent(LocalActor().team);
    clean.name = "训练 BOT " + std::to_string(target.id);
    clean.x = target.anchor.x;
    clean.y = target.anchor.y;
    clean.aimAngle = clean.collisionAngle = target.angle;
    clean.aimWorldX = clean.x + std::cos(target.angle)*120.f;
    clean.aimWorldY = clean.y + std::sin(target.angle)*120.f;
    clean.spriteKey = clean.team == Team::CT ? 0 : 1;
    clean.SetSlotWeapon(1, LoadoutForTeam(clean.team).starting);
    clean.SetSlotWeapon(2, WeaponId::Knife);
    clean.weaponSlot = 1;
    clean.LoadAmmoFromSlot();
    *bot = std::move(clean);
    ResetBotAi(static_cast<size_t>(target.id));
    ResetFootstepStride(*bot);
    return true;
}

bool CS2DSimulation::AddPracticeBotAt(Vec2 pos) {
    if (!IsPractice() || !world_ || training_.range || !LocalActor().alive ||
        training_.bots.size() >= MaxPracticeBots || IsMatchOver()) return false;
    const auto& p = LocalActor();
    const float angle = std::atan2(p.y-pos.y, p.x-pos.x);
    Player probe;
    if (!PracticeBotPositionValid(probe, pos, angle)) return false;
    ActorId id = 1;
    for (; id < static_cast<ActorId>(actors_.size()); ++id)
        if (!actors_[id].IsActive() && std::none_of(training_.bots.begin(), training_.bots.end(),
                [id](const auto& t) { return t.id == id; })) break;
    if (id >= kMaxActors) return false;
    if (id == static_cast<ActorId>(actors_.size())) actors_.emplace_back();
    // Never expose a temporary default-alive actor at (0,0).
    actors_[id].id = id;
    actors_[id].controller = ControllerKind::Empty;
    actors_[id].alive = false;
    actors_[id].netVisible = false;
    EnsureBotAi();
    Training::BotTarget t{id,pos,{-std::sin(angle),std::cos(angle)},angle};
    if (!PlacePracticeBot(t)) return false;
    training_.bots.push_back(t);
    return true;
}

bool CS2DSimulation::AddPracticeBotNearby() {
    if (!IsPractice() || !world_ || training_.range || !LocalActor().alive ||
        training_.bots.size() >= MaxPracticeBots || IsMatchOver()) return false;
    const float px = LocalActor().x, py = LocalActor().y;
    const float heading = LocalActor().aimAngle + static_cast<float>(training_.bots.size())*2.39996f;
    // Prefer a nearby visible, open spot rather than a position that blocks the start.
    for (float dist : {115.f, 155.f, 205.f, 255.f, 340.f}) {
        for (int i = 0; i < 24; ++i) {
            const float a = heading + i*(Tuning::Pi/12.f);
            const Vec2 pos{px+std::cos(a)*dist,py+std::sin(a)*dist};
            if (visibility_.HasLineOfSight(px,py,pos.x,pos.y) && AddPracticeBotAt(pos)) return true;
        }
    }
    // Maps with very tight starting areas still have the validated map-wide spawn layer.
    auto points = world_->GetDeathmatchSpawnPoints();
    std::stable_sort(points.begin(),points.end(),[&](const auto& a,const auto& b) {
        return std::hypot(a.x-px,a.y-py) < std::hypot(b.x-px,b.y-py);
    });
    for (const auto& pos : points)
        if (std::hypot(pos.x-px,pos.y-py) >= 75.f && AddPracticeBotAt({pos.x,pos.y})) return true;
    return false;
}

bool CS2DSimulation::MovePracticeBot(ActorId id, Vec2 pos) {
    if (!IsPractice() || training_.range || IsMatchOver()) return false;
    for (auto& target : training_.bots) {
        if (target.id != id) continue;
        const auto* bot = FindActor(id);
        const auto& p = LocalActor();
        const float angle = std::atan2(p.y-pos.y,p.x-pos.x);
        if (!bot || !PracticeBotPositionValid(*bot,pos,angle)) return false;
        const Training::BotTarget next{id,pos,{-std::sin(angle),std::cos(angle)},angle};
        if (!PlacePracticeBot(next)) return false;
        target = next;
        return true;
    }
    return false;
}

bool CS2DSimulation::RemovePracticeBot(ActorId id) {
    if (!IsPractice()) return false;
    auto& targets = training_.bots;
    const auto it = std::find_if(targets.begin(),targets.end(),[id](const auto& t) { return t.id == id; });
    if (it == targets.end()) return false;
    if (auto* bot = FindActor(id)) {
        *bot = Player{};
        bot->id = id;
        bot->controller = ControllerKind::Empty;
        bot->alive = false;
        bot->netVisible = false;
        ResetBotAi(static_cast<size_t>(id));
    }
    targets.erase(it);
    return true;
}

void CS2DSimulation::ClearPracticeBots() {
    while (!training_.bots.empty()) RemovePracticeBot(training_.bots.back().id);
}

bool CS2DSimulation::SetPracticeBotsMoving(bool on) {
    if (!IsPractice()) return false;
    training_.botsMoving = on;
    return true;
}

bool CS2DSimulation::SetPracticeInfiniteAmmo(bool on) {
    if (!IsPractice() || !LocalActor().alive) return false;
    training_.infiniteAmmo = on;
    if (on) {
        auto& p = LocalActor();
        p.SaveAmmoToSlot();
        for (int slot = 0; slot < 5; ++slot) {
            if (p.weapons[slot] == WeaponId::None) continue;
            const auto& def = WeaponDB::Get(p.weapons[slot]);
            if (def.magazine <= 0) continue;
            p.ammoSlot[slot] = p.maxAmmoSlot[slot];
            p.reserveSlot[slot] = Player::ReserveCapacity(def);
        }
        p.LoadAmmoFromSlot();
        p.reloading = false;
        p.reloadTimer = 0;
    }
    return true;
}

bool CS2DSimulation::ResetPractice() {
    if (!IsPractice() || !LocalActor().alive || IsMatchOver()) return false;
    if (training_.range) PracticeCommand(Drill::Range);
    ClearPracticeBots();
    PracticeCommand(Drill::Clear);
    bullets_.clear();
    bulletVisuals_.clear();
    training_ = {};
    SetPracticeInfiniteAmmo(true);
    SetPracticeInfiniteAmmo(false);
    LocalActor().kills = 0;
    killFeed_.clear();
    return true;
}

void CS2DSimulation::UpdatePracticeBots(float dt) {
    if (training_.range || !world_) return;
    for (const auto& t : training_.bots) {
        auto* bot = FindActor(t.id);
        if (!bot) continue;
        if (!bot->alive || !bot->IsActive()) {
            bot->respawnTimer = std::max(0.f,bot->respawnTimer-dt);
            if (bot->respawnTimer <= 0.f) PlacePracticeBot(t);
            continue;
        }
        bot->vx = bot->vy = 0.f;
        if (!training_.botsMoving || dt <= 0.f) continue;
        const float phase = training_.elapsed*2.1f + t.id*1.4f;
        const float offset = std::sin(phase)*35.f;
        const Vec2 goal{t.anchor.x+t.lateral.x*offset,t.anchor.y+t.lateral.y*offset};
        const float dx = goal.x-bot->x, dy = goal.y-bot->y;
        const float distance = std::hypot(dx,dy);
        const float step = std::min(distance,105.f*dt);
        if (distance > .01f) {
            bot->vx = dx/distance*step/dt;
            bot->vy = dy/distance*step/dt;
            MoveWithCollision(*bot,dt);
        }
    }
}

void CS2DSimulation::ArchiveGroup() {
    auto& t = training_;
    if (t.group.shots) t.previous = std::move(t.group);
    t.group = {};
    for (auto& target : t.targets) target.hits = 0;
    bullets_.clear();
}

// Find a real, unobstructed lane in the selected map, including lateral target travel.
bool CS2DSimulation::OpenRange() {
    auto& p = LocalActor();
    auto& t = training_;
    const float w = world_->GetMapPixelW(), h = world_->GetMapPixelH();
    for (float scale : {1.f,.8f,.6f}) {
        for (Vec2 axis : {Vec2{1,0},Vec2{-1,0},Vec2{0,1},Vec2{0,-1}}) {
            for (float y = 24; y < h-24; y += 32) for (float x = 24; x < w-24; x += 32) {
                if (!CanPlaceActorAt(p,x,y)) continue;
                bool clear = true;
                for (int i=2; i>=0 && clear; --i) {
                    const float along = (120.f + i*125.f)*scale;
                    const float side = (i-1)*64.f;
                    Vec2 pos{x+axis.x*along-axis.y*side,y+axis.y*along+axis.x*side};
                    t.targets[i] = {pos,pos};
                    for (float offset=-36; offset<=36; offset+=9) {
                        float tx = pos.x-axis.y*offset, ty = pos.y+axis.x*offset;
                        if (tx<10 || ty<10 || tx>w-10 || ty>h-10 ||
                            visibility_.FirstBulletWallFraction(x,y,tx,ty)<1.f) {
                            clear = false;
                            break;
                        }
                    }
                }
                if (!clear) continue;
                t.forward = axis;
                p.x = x; p.y = y;
                p.vx = p.vy = 0;
                SetActorAimTarget(p.id,t.targets[1].pos.x,t.targets[1].pos.y);
                t.range = true;
                ArchiveGroup();
                return true;
            }
        }
    }
    return false;
}

bool CS2DSimulation::PracticeCommand(Drill cmd) {
    if (!IsPractice() || !world_ || !LocalActor().alive) return false;
    auto& p = LocalActor();
    auto& t = training_;
    const Training::Spot here{{p.x,p.y},{p.aimWorldX,p.aimWorldY},true};
    auto restore = [&](const Training::Spot& spot) {
        p.x = spot.position.x; p.y = spot.position.y;
        p.vx = p.vy = 0;
        SetActorAimTarget(p.id,spot.aim.x,spot.aim.y);
        p.aimAngle = std::atan2(spot.aim.y-p.y,spot.aim.x-p.x);
    };
    t.hintLeft = 2.f;
    t.hint.clear();
    switch (cmd) {
        case Drill::Save:
            t.saved = here;
            t.hint = "已保存站位和瞄点";
            break;
        case Drill::Restore:
            if (!t.saved.valid) { t.hint = "请先保存站位"; return false; }
            if (!CanPlaceActorAt(p,t.saved.position.x,t.saved.position.y,
                    std::atan2(t.saved.aim.y-t.saved.position.y,t.saved.aim.x-t.saved.position.x))) {
                t.hint = "保存位置已被占用";
                return false;
            }
            restore(t.saved);
            t.hint = "已回到保存的瞄点";
            break;
        case Drill::Repeat: {
            if (!t.hasThrow) { t.hint = "请先投出一颗道具"; return false; }
            auto g = t.lastThrow;
            g.uid = nextGrenadeUid_++;
            g.practiceReplay = true;
            grenades_.push_back(g);
            SimEvent ev{};
            ev.type = SimEventType::GrenadeEvent;
            ev.grenadeKind = GrenadeEventKind::Throw;
            ev.actorId = p.id; ev.weapon = g.type; ev.x = g.x; ev.y = g.y;
            EmitSimEvent(std::move(ev));
            t.hint = "已按原位置和速度重投";
            break;
        }
        case Drill::Clear:
            smokes_.clear(); fires_.clear(); grenades_.clear(); decoys_.clear();
            smokeBlasts_.clear(); smokeBulletHoles_.clear();
            p.flashTimer = p.flashPeak = p.fireExposure = 0;
            p.health = p.maxHealth;
            if (t.range) ArchiveGroup();
            t.hint = t.range ? "已保留上一组成绩" : "已清场";
            break;
        case Drill::Range:
            if (t.range) {
                ArchiveGroup();
                t.range = false;
                restore(t.beforeRange);
                for (const auto& target : t.bots) PlacePracticeBot(target);
            } else {
                t.beforeRange = here;
                if (!OpenRange()) { t.hint = "本地图没有合适的靶道"; return false; }
                // Paper-target sessions stay isolated from run-map actors and their hitboxes.
                for (const auto& target : t.bots) if (auto* bot = FindActor(target.id)) {
                    bot->controller = ControllerKind::Empty;
                    bot->alive = false;
                    bot->netVisible = false;
                    bot->vx = bot->vy = 0.f;
                    bot->respawnTimer = 0.f;
                }
            }
            break;
        case Drill::Armor:
        case Drill::Move:
        case Drill::Marks:
            if (!t.range) return false;
            if (cmd == Drill::Marks) t.marks = !t.marks;
            else {
                ArchiveGroup();
                if (cmd == Drill::Armor) t.armor = !t.armor;
                else t.moving = !t.moving;
            }
            break;
    }
    return true;
}

void CS2DSimulation::UpdatePractice(float dt) {
    auto& t = training_;
    t.hintLeft -= dt;
    t.elapsed += dt;
    if (t.range) for (int i=0; i<3; ++i) {
        auto& target = t.targets[i];
        const float delta = t.moving ? std::sin(t.elapsed*2.6f+i)*18.f : 0.f;
        target.pos = {target.base.x-t.forward.y*delta,target.base.y+t.forward.x*delta};
    }
    const auto& p = LocalActor();
    t.path.clear();
    if (p.weaponSlot != 3 || !p.grenadeCount) return;
    Grenade g;
    g.type = p.ActiveGrenade();
    g.x = p.x; g.y = p.y; g.fuse = 1.4f;
    const float speed = std::clamp(Tuning::NadeFriction*std::hypot(p.aimWorldX-p.x,p.aimWorldY-p.y),
                                   Tuning::NadeThrowSpeedMin,Tuning::NadeThrowSpeedMax);
    g.vx = std::cos(p.aimAngle)*speed;
    g.vy = std::sin(p.aimAngle)*speed;
    t.path.push_back({g.x,g.y});
    for (int i=0; i<240 && g.fuse>0; ++i) {
        const int before = g.wallBounces;
        StepGrenade(g,1.f/60.f,true);
        if (g.wallBounces!=before) t.path.push_back({g.x,g.y});
    }
    t.path.push_back({g.x,g.y});
}

// A paper target is a line perpendicular to the firing lane. Sample the real
// projectile segment at the paper, stopping if a wall was reached first.
bool CS2DSimulation::HitPracticeTarget(Bullet& b,float x,float y,float wall) {
    auto& t = training_;
    auto& group = t.group;
    const Vec2 f = t.forward;
    const float dx = b.x-x, dy = b.y-y, step = dx*f.x+dy*f.y;
    if (step<=0 || group.gun!=b.weapon) return false;
    for (int i=0; i<3; ++i) {
        auto& target = t.targets[i];
        const auto at = target.pos;
        const float u = ((at.x-x)*f.x+(at.y-y)*f.y)/step;
        if (u<0 || u>wall) continue;
        const float offset = (y+dy*u-at.y)*f.x-(x+dx*u-at.x)*f.y;
        if (std::abs(offset)>23.f) continue;
        const float traveledAtImpact = b.traveled - std::hypot(dx, dy) * (1.0f-u);
        b.x=x+dx*u; b.y=y+dy*u;
        b.active=false;
        AddBulletVisual(b,x,y,b.x,b.y,true);
        if (group.marks.size()>=100) group.marks.erase(group.marks.begin());
        group.marks.push_back({i,offset});
        group.worst = std::max(group.worst,std::abs(offset));
        if (std::abs(offset)<=Tuning::PlayerSize) {
            ++target.hits;
            ++group.hits;
            SimEvent hit{};
            hit.type = SimEventType::HitConfirm;
            hit.actorId = b.ownerId;
            hit.weapon = b.weapon;
            hit.x = b.x;
            hit.y = b.y;
            hit.flagA = t.armor;
            EmitSimEvent(std::move(hit));
            const auto damage = WeaponDB::ResolveProjectileDamage(b.weapon, b.damage, traveledAtImpact, false);
            group.damage += ResolveArmorDamage(damage.amount, damage.armorPenetration, t.armor?100:0).healthDamage;
        }
        return true;
    }
    return false;
}

