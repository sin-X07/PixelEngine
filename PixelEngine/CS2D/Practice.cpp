#include "CS2DSimulation.hpp"
#include <algorithm>
#include <cmath>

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
            } else {
                t.beforeRange = here;
                if (!OpenRange()) { t.hint = "本地图没有合适的靶道"; return false; }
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
            group.damage += ResolveArmorDamage(b.damage,WeaponDB::ArmorPen(b.weapon),t.armor?100:0).healthDamage;
        }
        return true;
    }
    return false;
}

