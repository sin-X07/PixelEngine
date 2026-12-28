#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "Core/ActorTypes.hpp"
#include "Core/PresentationContract.hpp"
#include "CS2D/Tuning.hpp"
#include "CS2D/SoundEvents.hpp"
#include "CS2D/Weapons/WeaponDef.hpp"
#include "CS2D/Weapons/Ballistics.hpp"
#include "CS2D/Visibility/SmokeField.hpp"
#include "CS2D/Visibility/VisibilityQuery.hpp"
#include "CS2D/Navigation/PathFinder.hpp"
#include "CS2D/Coach/TacticsTable.hpp"
#include "CS2D/TacticalIntel.hpp"

#define private public
#define protected public
#include "CS2D/CS2DSimulation.hpp"
#include "CS2D/CS2DGame.hpp"
#undef protected
#undef private

namespace {

using Player = CS2DSimulation::Player;
using Grenade = CS2DSimulation::Grenade;

int g_passed = 0;
int g_failed = 0;

void Check(bool cond, const char* msg) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failed;
        std::printf("[FAIL] %s\n", msg);
    }
}

std::string FindMap(const char* name) {
    const std::string rel = std::string("assets/cs2d/maps/") + name;
    for (const std::string& cand : {
             rel,
             "../" + rel,
             "../../" + rel,
         }) {
        if (std::filesystem::exists(cand)) return cand;
    }
    return rel;
}

bool InitHeadlessDust2(CS2DGame& game, unsigned seed = 42) {
    game.SetRngSeed(seed);
    game.SetMatchMode(MatchMode::BombDefusal);
    if (!game.LoadMapHeadless(FindMap("dust_2.tmj"), true, false)) return false;
    game.round_.Update(10.0f);
    game.round_.Update(10.0f);
    return true;
}

void ClearBotsExcept(CS2DGame& game, size_t keepA, size_t keepB) {
    for (size_t i = 0; i < game.actors_.size(); ++i) {
        if (i != keepA && i != keepB) {
            game.actors_[i].alive = false;
        }
    }
}

// 在当前地图上自动寻找一条水平完全开放且双方视野/地形无障碍的测试走廊
bool FindOpenCorridor(const CS2DGame& game, float span, float& outX1, float& outY1, float& outX2, float& outY2) {
    if (!game.world_) return false;
    const float w = game.world_->GetMapPixelW();
    const float h = game.world_->GetMapPixelH();
    for (float y = 120.0f; y < h - 120.0f; y += 20.0f) {
        for (float x = 120.0f; x + span < w - 120.0f; x += 24.0f) {
            const float xEnd = x + span;
            const float xMid = 0.5f * (x + xEnd);
            if (!game.ActorFitsTerrain(x, y) || !game.ActorFitsTerrain(xEnd, y) || !game.ActorFitsTerrain(xMid, y)) {
                continue;
            }
            if (!game.ActorFitsTerrain(xMid, y - 36.0f) && !game.ActorFitsTerrain(xMid, y + 36.0f)) {
                continue;
            }
            if (!game.visibility_.HasLineOfSight(x, y, xEnd, y)) continue;
            if (!game.pathFinder_.HasLineOfSight(x, y, xEnd, y)) continue;
            outX1 = x; outY1 = y;
            outX2 = xEnd; outY2 = y;
            return true;
        }
    }
    return false;
}

// #1 烟雾阈值分级 & #4 穿烟弹孔
void TestSmokeThresholdAndBulletHoles() {
    CS2DGame game;
    Check(InitHeadlessDust2(game, 10), "Dust2 headless loads for smoke tests");

    CS2DSimulation::SmokeCloud s;
    s.x = 500.0f;
    s.y = 500.0f;
    s.radius = Tuning::SmokeRadius;
    s.maxLife = 12.0f;
    s.age = 2.0f;
    s.expandTime = 1.6f;
    s.life = 10.0f;
    game.smokes_.push_back(s);

    const float baseTrans = game.SmokeTransmission(350.0f, 500.0f, 650.0f, 500.0f);
    Check(baseTrans < 0.05f, "#1 Dense smoke center has <0.05 transmission");
    Check(game.SegmentBlockedBySmoke(350.0f, 500.0f, 650.0f, 500.0f, Tuning::SmokeBlockDensityByDiff[0]),
          "#1 Smoke blocks Easy bot sight");

    const auto vol = s.Optics();
    float probeY = 500.0f;
    bool foundBorder = false;
    for (float dy = 0.0f; dy <= s.radius; dy += 2.0f) {
        const float d = vol.DensityAt(500.0f, 500.0f + dy);
        if (d > 0.17f && d < 0.26f) {
            probeY = 500.0f + dy;
            foundBorder = true;
            break;
        }
    }
    Check(foundBorder, "#1 Located graded smoke rim density [0.17, 0.26]");
    if (foundBorder) {
        Check(game.SegmentBlockedBySmoke(350.0f, probeY, 650.0f, probeY, Tuning::SmokeBlockDensityByDiff[0]),
              "#1 Easy diff blocked by smoke rim");
        Check(!game.SegmentBlockedBySmoke(350.0f, probeY, 650.0f, probeY, Tuning::SmokeBlockDensityByDiff[3]),
              "#1 Hard diff sees through light smoke rim");
    }

    SmokeField::BulletHole hole;
    hole.x1 = 420.0f; hole.y1 = 500.0f;
    hole.x2 = 580.0f; hole.y2 = 500.0f;
    hole.age = 0.15f;
    hole.radius = Tuning::SmokeBulletHoleRadius;
    game.smokeBulletHoles_.push_back(hole);

    const float holeTrans = game.SmokeTransmission(350.0f, 500.0f, 650.0f, 500.0f);
    Check(holeTrans > 0.75f, "#4 BulletHole opens temporary visual channel through smoke");

    game.AdvanceSmokeDispersal(Tuning::SmokeBulletHoleSeconds + 0.1f);
    Check(game.smokeBulletHoles_.empty(), "#4 Expired smoke bullet holes are cleaned up in under half a second");
    const float closedTrans = game.SmokeTransmission(350.0f, 500.0f, 650.0f, 500.0f);
    Check(closedTrans < 0.05f, "#4 Smoke closes back once bullet hole expires");

    // 回归校验：子弹在烟雾内部短步进（(-68,0)->(-62,0)）与穿多团烟雾均正确生成弹孔，且联机推送同步生成
    game.smokeBulletHoles_.clear();
    game.RecordSmokeBulletHoles(432.0f, 500.0f, 438.0f, 500.0f, WeaponId::AK47);
    Check(game.smokeBulletHoles_.size() == 1, "Regression: short interior bullet step inside smoke creates BulletHole");
    Presentation::BulletVisualSegment netSeg{};
    netSeg.weapon = WeaponId::M4A4;
    netSeg.fromX = 350.0f; netSeg.fromY = 500.0f;
    netSeg.toX = 650.0f; netSeg.toY = 500.0f;
    game.smokeBulletHoles_.clear();
    game.PushNetworkBulletVisual(netSeg);
    Check(game.smokeBulletHoles_.size() == 1, "Regression: PushNetworkBulletVisual syncs client smoke BulletHole");

    // Same geometric chord, different flight distances before its first point.
    auto trace = [&](float flown, WeaponId weapon) {
        game.smokeBulletHoles_.clear();
        CS2DSimulation::Bullet b;
        b.weapon = weapon;
        b.sourcePosition = {400.f - flown, 500.f};
        game.AddBulletVisual(b, 400, 500, 600, 500, false);
        game.AdvanceSmokeDispersal(.065f);
        return game.smokeBulletHoles_.at(0);
    };
    const auto close = trace(0, WeaponId::AK47);
    const auto medium = trace(320, WeaponId::AK47);
    const auto distant = trace(768, WeaponId::AK47);
    Check(close.radius <= 6.f && close.radius > medium.radius && medium.radius > distant.radius &&
          distant.radius <= 1.2f, "Near, medium and far shots produce progressively narrower wakes");
    Check(close.lifetime > medium.lifetime && medium.lifetime > distant.lifetime &&
          close.lifetime < .5f && distant.lifetime < .2f, "Distant wakes refill sooner");
    Check(close.OpacityLeft(500,500) < .15f && distant.OpacityLeft(500,500) > .85f &&
          close.OpacityLeft(500,506) == 1.f, "A near shot opens a thin core, a distant shot barely disturbs it");
    Check(close.OpacityLeft(450,503) < close.OpacityLeft(550,503),
          "A pressure channel tapers toward the exit");
    Check(game.SmokeTransmission(400,500,600,500) < .15f,
          "An already distant projectile stays obscured through a dense cloud");
    const auto remote = game.GetBulletVisuals().back();
    game.smokeBulletHoles_.clear();
    game.PushNetworkBulletVisual(remote);
    Check(remote.smokeTravel > 0 && game.smokeBulletHoles_.front().radius == distant.radius,
          "A late network segment retains its original distance class");
    game.TickNetworkPresentation(.21f);
    Check(game.smokeBulletHoles_.empty(), "Client ages out a distant wake independently of tracers");
    const auto pellet = trace(0, WeaponId::Nova);
    Check(pellet.radius < close.radius * .5f && pellet.strength < close.strength,
          "A shotgun pellet cannot remove a large band of smoke");
    game.smokeBulletHoles_.clear();
    game.RecordSmokeBulletHoles(400,500,481,500,WeaponId::AK47);
    game.AdvanceSmokeDispersal(.06f);
    Check(game.SmokeTransmission(400,500,600,500) < .05f,
          "A bullet stopped in the cloud leaves the smoke beyond impact intact");
    game.smokeBulletHoles_.clear();
    s.x = 980;
    game.smokes_.push_back(s);
    game.RecordSmokeBulletHoles(400,500,1090,500,WeaponId::AK47);
    Check(game.smokeBulletHoles_.size() == 2 &&
          game.smokeBulletHoles_[1].radius < game.smokeBulletHoles_[0].radius * .5f,
          "Each intersected cloud uses its own muzzle-to-entry distance");
}

// #2/#3/#6 感知收敛、闪光余弦过渡与真转头背闪、AimMode、性格、射速解放
void TestCombatPerceptionFlashAndAim() {
    CS2DGame game;
    Check(InitHeadlessDust2(game, 22), "Dust2 loads for combat tests");

    Check(game.tactics_.perception[0].reaction > game.tactics_.perception[3].reaction,
          "#2 INI perception reaction strictly decreases from Easy to Hard");
    Check(std::abs(game.tactics_.perception[2].settle - Tuning::AimSettleSecs[2]) < 1e-4f,
          "#2 INI AimSettleSecs matches Tuning.hpp");

    float cx1 = 0, cy1 = 0, cx2 = 0, cy2 = 0;
    Check(FindOpenCorridor(game, 160.0f, cx1, cy1, cx2, cy2), "Found obstacle-free corridor on Dust2");

    size_t ctIdx = 1, tIdx = 6;
    for (size_t i = 1; i < game.actors_.size(); ++i) {
        if (game.actors_[i].team == Team::CT && ctIdx == 1) ctIdx = i;
        if (game.actors_[i].team == Team::T && tIdx == 6) tIdx = i;
    }
    ClearBotsExcept(game, ctIdx, tIdx);
    Player& ct = game.actors_[ctIdx];
    Player& tr = game.actors_[tIdx];
    ct.x = cx1; ct.y = cy1; ct.aimAngle = 0.0f; ct.vx = ct.vy = 0.0f;
    tr.x = cx2; tr.y = cy2; tr.aimAngle = Tuning::Pi; tr.vx = tr.vy = 0.0f;
    ct.SetSlotWeapon(0, WeaponId::M4A4); ct.weaponSlot = 0; ct.LoadAmmoFromSlot();
    tr.SetSlotWeapon(0, WeaponId::AK47); tr.weaponSlot = 0; tr.LoadAmmoFromSlot();

    bool hasPersonalityDiff = false;
    for (size_t k = 1; k + 1 < game.actorAi_.size(); ++k) {
        if (std::abs(game.actorAi_[k].personality.reactionMul - game.actorAi_[k + 1].personality.reactionMul) > 1e-4f ||
            std::abs(game.actorAi_[k].personality.aggression - game.actorAi_[k + 1].personality.aggression) > 1e-4f) {
            hasPersonalityDiff = true;
            break;
        }
    }
    Check(hasPersonalityDiff, "#6 Bot personalities vary deterministically per match seed");

    // #3 测试闪光连续平滑余弦：90 度侧看应落在 (0.25, 1.0) 中值区间
    const float flashX = 0.5f * (cx1 + cx2);
    const float flashY = cy1;
    Grenade fg;
    fg.active = true;
    fg.type = WeaponId::GrenadeFlash;
    fg.x = flashX; fg.y = flashY;
    fg.team = Team::T;
    fg.ownerId = tr.id;
    fg.fuse = 0.0f;

    ct.flashTimer = 0.0f; ct.flashPeak = 0.0f;
    ct.aimAngle = Tuning::Pi * 0.5f;
    game.ExplodeGrenade(fg);
    const float sideBlind = ct.flashTimer;

    ct.flashTimer = 0.0f; ct.flashPeak = 0.0f;
    ct.aimAngle = 0.0f;
    game.ExplodeGrenade(fg);
    const float frontBlind = ct.flashTimer;

    ct.flashTimer = 0.0f; ct.flashPeak = 0.0f;
    ct.aimAngle = Tuning::Pi;
    game.ExplodeGrenade(fg);
    const float backBlind = ct.flashTimer;
    Check(frontBlind > sideBlind && sideBlind > backBlind && backBlind > 0.0f,
          "#3 Smooth cosine flash attenuation: front > side > back > 0");
    Check(std::abs(backBlind / std::max(0.01f, frontBlind) - 0.25f) < 0.01f,
          "#3 Direct back flash keeps 0.25x baseline multiplier");

    // 回归校验：脚下零距离（d == 0）炸闪应吃满闪（1.0x），不降为 0.625x
    ct.flashTimer = 0.0f; ct.flashPeak = 0.0f;
    Grenade feetFg = fg;
    feetFg.x = ct.x; feetFg.y = ct.y;
    game.ExplodeGrenade(feetFg);
    Check(ct.flashTimer >= frontBlind, "Regression: zero-distance flash at feet deals full blind");

    // 回归校验：ResetBotAi 必须保留已初始化的 personality，不在新回合清空
    const float savedReactMul = game.AiAt(ctIdx).personality.reactionMul;
    const float savedAggr = game.AiAt(ctIdx).personality.aggression;
    game.ResetBotAi(ctIdx);
    Check(std::abs(game.AiAt(ctIdx).personality.reactionMul - savedReactMul) < 1e-6f &&
          std::abs(game.AiAt(ctIdx).personality.aggression - savedAggr) < 1e-6f,
          "Regression: ResetBotAi preserves BotPersonality across rounds");

    // #3 真转头背闪
    ct.flashTimer = 0.0f;
    ct.aimAngle = 0.0f;
    game.AiAt(ctIdx).difficulty = 3;
    Grenade liveFg;
    liveFg.active = true;
    liveFg.type = WeaponId::GrenadeFlash;
    liveFg.x = flashX; liveFg.y = flashY;
    liveFg.fuse = 0.35f;
    liveFg.team = Team::T;
    liveFg.ownerId = tr.id;
    bool dodged = false;
    for (int attempt = 0; attempt < 10; ++attempt) {
        game.AiAt(ctIdx).rolledFlashCount = 0;
        game.AiAt(ctIdx).flashDodgeTimer = 0.0f;
        liveFg.equipmentId = 9999u + attempt;
        game.grenades_.clear();
        game.grenades_.push_back(liveFg);
        game.clockSec_ += 1.0f / 60.0f;
        game.UpdateBOTs(1.0f / 60.0f, nullptr);
        if (game.AiAt(ctIdx).flashDodgeTimer > 0.0f) { dodged = true; break; }
    }
    Check(dodged, "#3 Hard BOT rolls real flash-dodge turn-away on impending visible flash");
    if (dodged) {
        Check(std::abs(ct.aimAngle) > 0.02f, "#3 BOT physically rotates aim away from flashbang");
    }

    // #6 移除 1.8x 射速限制验证
    game.grenades_.clear();
    ct.flashTimer = 0.0f; tr.flashTimer = 0.0f;
    ct.grenadeCount = 0; tr.grenadeCount = 0;
    game.ResetBotAi(ctIdx);
    game.ResetBotAi(tIdx);
    ct.x = cx1; ct.y = cy1; ct.aimAngle = 0.0f; ct.vx = ct.vy = 0.0f;
    tr.x = cx2; tr.y = cy2; tr.aimAngle = Tuning::Pi; tr.vx = tr.vy = 0.0f;
    game.AiAt(tIdx).difficulty = 3;
    game.AiAt(tIdx).settleTimer = 1.0f;
    game.AiAt(tIdx).Perceive(ct.id, game.clockSec_ - 1.0f, 0.0f);
    tr.shootCooldown = 0.0f;
    tr.reloading = false;
    int shotBefore = tr.ammo;
    for (int f = 0; f < 40; ++f) {
        game.clockSec_ += 1.0f / 60.0f;
        game.UpdateBOTs(1.0f / 60.0f, nullptr);
        if (tr.ammo < shotBefore) break;
    }
    Check(tr.ammo < shotBefore, "#6 BOT fires AK47 cleanly when settled and aligned");
    Check(tr.shootCooldown <= WeaponDB::Get(WeaponId::AK47).cooldown * 1.45f,
          "#6 Weapon shootCooldown no longer nerfed by 1.8x");
}

// #5/#7/#8/#9/#10 急停/持枪移速、拉栓撤回、换弹冷却与切回主武器、动态火躲避与双条件拉黑
void TestMovementSniperReloadAndNav() {
    CS2DGame game;
    Check(InitHeadlessDust2(game, 33), "Dust2 loads for nav/movement tests");

    float cx1 = 0, cy1 = 0, cx2 = 0, cy2 = 0;
    Check(FindOpenCorridor(game, 260.0f, cx1, cy1, cx2, cy2), "Found 260px open corridor on Dust2");

    size_t ctIdx = 1, tIdx = 6;
    for (size_t i = 1; i < game.actors_.size(); ++i) {
        if (game.actors_[i].team == Team::CT && ctIdx == 1) ctIdx = i;
        if (game.actors_[i].team == Team::T && tIdx == 6) tIdx = i;
    }
    ClearBotsExcept(game, ctIdx, tIdx);
    Player& ct = game.actors_[ctIdx];
    Player& tr = game.actors_[tIdx];
    ct.SetSlotWeapon(0, WeaponId::AWP); ct.weaponSlot = 0; ct.LoadAmmoFromSlot();
    tr.SetSlotWeapon(0, WeaponId::AK47); tr.weaponSlot = 0; tr.LoadAmmoFromSlot();

    // #10 动态火区绕行 PathFinder
    const float midX = 0.5f * (cx1 + cx2);
    const float midY = cy1;
    std::vector<PathFinder::DynamicHazard> hazards = {{midX, midY, 36.0f, 12.0f}};
    std::vector<PathFinder::Point> safePath;
    const bool foundAroundFire = game.pathFinder_.FindPath(cx1, cy1, cx2, cy2, safePath, &hazards);
    Check(foundAroundFire && !safePath.empty(), "#10 PathFinder finds valid detour around active fire hazard");
    if (foundAroundFire) {
        bool staysClear = true;
        for (const auto& pt : safePath) {
            if (std::hypot(pt.first - midX, pt.second - midY) < 20.0f) { staysClear = false; break; }
        }
        Check(staysClear, "#10 Smoothed detour stays clear of active fire center");
    }

    // #8 打空主武器后切手枪，无威胁时自动切回主武器换弹
    ct.x = cx1; ct.y = cy1;
    tr.alive = false;
    ct.SetSlotWeaponWithAmmo(0, WeaponId::M4A4, 0, 60);
    ct.SetSlotWeaponWithAmmo(1, WeaponId::USP_S, 12, 24);
    ct.weaponSlot = 1;
    ct.LoadAmmoFromSlot();
    ct.reloading = false;
    game.AiAt(ctIdx).lastCombatAt = -100.0f;
    game.AiAt(ctIdx).alertTimer = 0.0f;
    game.AiAt(ctIdx).reloadInterruptCooldown = 0.0f;
    game.clockSec_ = 20.0f;
    game.UpdateBOTs(1.0f / 60.0f, nullptr);
    Check(ct.weaponSlot == 0 && ct.reloading, "#8 BOT safely switches back from sidearm to reload empty primary");

    // 回归校验：长途切刀奔跑遇到可见敌人时，立刻切回有弹主枪而非拿刀硬撞
    ct.SetSlotWeapon(0, WeaponId::M4A4);
    ct.weaponSlot = 2;
    ct.LoadAmmoFromSlot();
    ct.x = cx1; ct.y = cy1; ct.aimAngle = 0.0f;
    tr.alive = true; tr.x = cx2; tr.y = cy2;
    game.clockSec_ += 1.0f / 60.0f;
    game.UpdateBOTs(1.0f / 60.0f, nullptr);
    Check(ct.weaponSlot == 0, "Regression: knife-sprinting BOT switches back to rifle upon seeing enemy");

    // #7 狙击手 AWP 开枪后自动进入 sniperPeekBackTimer 拉栓退避
    tr.alive = true;
    ct.grenadeCount = 0; tr.grenadeCount = 0;
    game.ResetBotAi(ctIdx);
    game.ResetBotAi(tIdx);
    ct.x = cx1; ct.y = cy1; ct.aimAngle = 0.0f; ct.vx = ct.vy = 0.0f; ct.health = 100;
    tr.x = cx2; tr.y = cy2; tr.aimAngle = Tuning::Pi; tr.vx = tr.vy = 0.0f; tr.health = 100;
    ct.SetSlotWeapon(0, WeaponId::AWP); ct.weaponSlot = 0; ct.LoadAmmoFromSlot();
    tr.SetSlotWeapon(0, WeaponId::None); tr.SetSlotWeapon(1, WeaponId::None); tr.weaponSlot = 2; tr.LoadAmmoFromSlot();
    ct.reloading = false; ct.shootCooldown = 0.0f;
    game.AiAt(ctIdx).difficulty = 3;
    game.AiAt(ctIdx).settleTimer = 1.0f;
    game.AiAt(ctIdx).sniperScopeTimer = 0.0f;
    game.AiAt(ctIdx).Perceive(tr.id, game.clockSec_ - 1.0f, 0.0f);
    for (int f = 0; f < 40 && game.AiAt(ctIdx).sniperPeekBackTimer <= 0.0f; ++f) {
        game.clockSec_ += 1.0f / 60.0f;
        game.UpdateBOTs(1.0f / 60.0f, nullptr);
    }
    Check(game.AiAt(ctIdx).sniperPeekBackTimer > 0.0f, "#7 AWP triggers post-shot bolt peek-back timer");
}

// #11/#12/#13/#14 道具严匹配、友军安全/重烟排重、事件烟与 Lineup 加载抛掷
void TestTacticalLandingAndRetry() {
    CS2DGame game;
    Check(InitHeadlessDust2(game, 91), "Dust2 loads for tactical landing tests");
    float x, y, tx, ty;
    const bool found = FindOpenCorridor(game, 340.f, x, y, tx, ty);
    Check(found, "Open tactical throw corridor exists");
    if (!found) return;
    ClearBotsExcept(game, 1, 2);
    auto& bot = game.actors_[1];
    auto& ally = game.actors_[2];
    bot.x = x; bot.y = y;
    ally.team = bot.team;
    ally.x = x; ally.y = y; ally.aimAngle = 0.f;
    float angle = 0.f, distance = 0.f;
    Check(!game.PlanTacticalGrenade(bot, tx, ty, WeaponId::GrenadeFlash, angle, distance),
          "Alternate flash angles cannot bypass a teammate facing the throw");
    ally.alive = false;
    Check(game.PlanTacticalGrenade(bot, tx, ty, WeaponId::GrenadeFlash, angle, distance),
          "Flash is available after the teammate leaves");
    Check(!game.PlanTacticalGrenade(bot, x + 500.f, y, WeaponId::GrenadeSmoke, angle, distance),
          "No alternate landing for an out-of-range order");

    game.tactics_.lineups.clear();
    CS2DGame::SmokeCloud smoke;
    smoke.x = tx; smoke.y = ty; smoke.radius = Tuning::SmokeRadius;
    smoke.age = 2.f; smoke.life = 10.f; smoke.maxLife = 12.f; smoke.expandTime = 1.6f;
    game.smokes_.push_back(smoke);
    auto& ai = game.AiAt(1);
    bot.grenadeCount = 1;
    bot.grenades[0] = WeaponId::GrenadeSmoke;
    bot.SyncActiveGrenade();
    ai.utilKind = 1; ai.utilDone = false; ai.utilThrowFailed = false;
    ai.utilX = tx; ai.utilY = ty;
    const int before = game.counters_.nadePlanFails;
    game.UpdateBOTs(1.f/60.f, nullptr);
    Check(game.counters_.nadePlanFails == before + 1 && ai.utilThrowFailed &&
          ai.utilRetryAt > game.clockSec_ && ai.nadeThrowLockTimer == 0.f &&
          bot.grenadeCount == 1 && game.grenades_.empty(),
          "Blocked smoke schedules a retry without spending inventory or locking fire");
    game.smokes_.clear();
    game.UpdateBOTs(1.f/60.f, nullptr);
    Check(game.grenades_.empty(), "No tactical retry before the deadline");
    game.clockSec_ = ai.utilRetryAt + .01f;
    bot.x = x; bot.y = y;
    game.UpdateBOTs(1.f/60.f, nullptr);
    Check(game.counters_.nadePlanFails == before + 1 && ai.utilDone &&
          ai.nadeThrowLockTimer > 0.f && game.grenades_.size() == 1,
          "Successful retry counts once and applies the actual throw lock");
    if (!game.grenades_.empty()) {
        auto shot = game.grenades_.front();
        while (shot.fuse > 0.f) game.StepGrenade(shot, 1.f/60.f, true);
        Check(shot.wallBounces == 0 && std::hypot(shot.x - tx, shot.y - ty) < 2.f,
              "Simulated detonation matches requested point in a clear corridor");
    }
}

void TestUtilityImprovementsAndLineups() {
    CS2DGame game;
    Check(InitHeadlessDust2(game, 55), "Dust2 loads for utility/lineup tests");
    Check(game.tactics_.lineups.size() >= 2, "#14 Dust2 tactics.ini loads [lineups] entries");

    size_t ctIdx = 1, ct2Idx = 2;
    for (size_t i = 1; i < game.actors_.size(); ++i) {
        if (game.actors_[i].team == Team::CT) {
            if (ctIdx == 1) ctIdx = i;
            else { ct2Idx = i; break; }
        }
    }
    Player& bot = game.actors_[ctIdx];
    Player& ally = game.actors_[ct2Idx];
    bot.x = 340.0f; bot.y = 1170.0f;
    ally.x = 500.0f; ally.y = 1170.0f; ally.alive = true;

    Check(!game.IsGrenadeSafeForAllies(bot, WeaponId::GrenadeHE, 500.0f, 1170.0f),
          "#12 HE rejected when ally stands in lethal radius");
    CS2DGame::SmokeCloud s;
    s.x = 560.0f; s.y = 1170.0f; s.radius = Tuning::SmokeRadius;
    s.maxLife = 12.0f; s.age = 2.0f; s.expandTime = 1.6f; s.life = 10.0f;
    game.smokes_.push_back(s);
    Check(game.IsGrenadeOverlapRedundant(WeaponId::GrenadeSmoke, 570.0f, 1170.0f),
          "#12 Overlapping smoke rejected");
    Check(game.IsGrenadeOverlapRedundant(WeaponId::GrenadeIncendiary, 560.0f, 1170.0f),
          "#12 Molotov/Incendiary rejected inside existing smoke");

    game.smokes_.clear();
    game.grenades_.clear();
    ClearBotsExcept(game, ctIdx, ctIdx);
    bot.grenadeCount = 0;
    bot.grenades[bot.grenadeCount++] = WeaponId::GrenadeFlash;
    bot.SyncActiveGrenade();
    auto& ai = game.AiAt(ctIdx);
    ai.utilKind = 1;
    ai.utilX = 620.0f; ai.utilY = 1170.0f;
    ai.utilDone = false;
    game.clockSec_ += 0.5f;
    game.UpdateBOTs(1.0f / 60.0f, nullptr);
    Check(ai.utilDone && game.grenades_.empty(),
          "#11 utilKind mismatch drops throw instead of throwing wrong grenade type");

    size_t tIdx = 6;
    for (size_t i = 1; i < game.actors_.size(); ++i) {
        if (game.actors_[i].team == Team::T) { tIdx = i; break; }
    }
    ClearBotsExcept(game, tIdx, tIdx);
    Player& tBot = game.actors_[tIdx];
    const auto& lu = game.tactics_.lineups[0];
    tBot.alive = true;
    tBot.x = lu.startX; tBot.y = lu.startY;
    tBot.grenadeCount = 0;
    tBot.grenades[tBot.grenadeCount++] = WeaponId::GrenadeSmoke;
    tBot.SyncActiveGrenade();
    game.AiAt(tIdx).grenadeCooldown = 0.0f;
    game.AiAt(tIdx).nadeThrowLockTimer = 0.0f;
    game.AiAt(tIdx).goalArea = lu.intentTag;
    game.round_.elapsed_ = 5.0f;
    game.earlySmokeCount_[0] = 0;
    game.grenades_.clear();
    game.UpdateBOTs(1.0f / 60.0f, nullptr);
    Check(!game.grenades_.empty() && game.grenades_.back().type == WeaponId::GrenadeSmoke,
          "#14 T BOT executes configured [lineups] smoke throw with exact preset speed");
}

// #15/#16/#17/#18/#19/#20 经济去重/末局禁保/头盔修补/发枪/C4持有/假拆/补枪/教练去全知
void TestEconomyCoachTradeAndBombDefuse() {
    CS2DGame game;
    Check(InitHeadlessDust2(game, 77), "Dust2 loads for economy/objective tests");

    // #16 在篡改队伍前，先校验原生分配到的 T BOT 携带 C4 且持有槽位 4
    Check(game.bombCarrier_ != kInvalidActorId, "#16 Bomb carrier assigned on BombDefusal");
    if (Player* carrier = game.FindActor(game.bombCarrier_)) {
        Check(carrier->team == Team::T && carrier->weapons[4] == WeaponId::C4,
              "#16 Bot C4 carrier possesses WeaponId::C4 in slot 4");
    }

    // #18 GrantRoundMoney 只推进一次连败
    game.economy_.Reset();
    const int moneyBeforeT = game.actors_[6].money;
    game.GrantRoundMoney(Team::CT);
    const int streakAfter = game.economy_.LossStreak(Team::T);
    Check(streakAfter == 1, "#18 GrantRoundMoney increments team loss streak once, not N times");
    Check(game.actors_[6].money > moneyBeforeT, "#18 T actors receive single round loss reward");

    // #19 已有 100 护甲只补头盔扣 $350
    Player& buyer = game.actors_[1];
    buyer.team = Team::CT;
    buyer.armor = 100; buyer.helmet = false;
    buyer.money = 350;
    buyer.SetSlotWeapon(0, WeaponId::M4A4);
    game.coachCT_.buyPlan = BuyPlan::Full;
    game.coachCT_.plan.intent = PlanIntent::Default;
    game.round_.roundNumber_ = 4;
    game.BotBuyLoadout(buyer);
    Check(buyer.helmet && buyer.money == 0, "#19 Bot repairs missing helmet on full vest for $350");

    // #19 半场末局 (Round 12) ShouldSaveNow 必须为 false
    game.round_.roundNumber_ = TeamManager::kHalfRounds;
    for (auto& a : game.actors_) a.money = 1200;
    game.roundStartAvgMoneyT_ = 1200;
    game.roundStartAvgMoneyCT_ = 1200;
    game.roundEconomySnapshotValid_ = true;
    Check(!game.ShouldSaveNow(Team::T), "#19 ShouldSaveNow disabled on final round of half (Round 12)");

    // #20 富余 BOT 为无主武 BOT 队友发枪，且绝不自动塞枪给人类玩家
    game.round_.roundNumber_ = 4;
    for (size_t i = 0; i < game.actors_.size(); ++i) {
        game.actors_[i].alive = (i == 0 || i == 6 || i == 7);
        game.actors_[i].team = (i == 0 || i == 6 || i == 7) ? Team::CT : Team::T;
    }
    Player& human = game.actors_[0];
    human.ClearSlotWeapon(0);
    human.money = 0;
    Player& rich = game.actors_[6];
    Player& poor = game.actors_[7];
    rich.SetSlotWeapon(0, WeaponId::M4A4);
    poor.ClearSlotWeapon(0);
    rich.money = 9000;
    poor.money = 0;
    game.coachCT_.buyPlan = BuyPlan::Full;
    game.coachCT_.plan.intent = PlanIntent::Default;
    game.botDebug_.enableTeamDrop = true;
    game.botBuyPending_ = true;
    game.botBuyDoneT_ = true;
    game.botBuyDoneCT_ = false;
    game.UpdateBotBuy(0.05f);
    Check(human.weapons[0] == WeaponId::None,
          "Regression: rich BOT never forces dropped rifle into human player slot 0");
    Check(poor.weapons[0] == WeaponId::M4A1S && rich.money < 9000,
          "#20 Rich BOT drops rifle to broke teammate when enableTeamDrop is active");

    // #17 带钳优先拆包
    size_t ctNoKitIdx = 6, ctKitIdx = 7, tIdx = 1;
    ClearBotsExcept(game, ctNoKitIdx, tIdx);
    game.actors_[ctKitIdx].alive = true;
    game.actors_[ctKitIdx].team = Team::CT;
    game.actors_[ctNoKitIdx].team = Team::CT;
    game.actors_[ctKitIdx].hasDefuseKit = true;
    game.actors_[ctNoKitIdx].hasDefuseKit = false;
    game.bombPlanted_ = true;
    game.bombX_ = 360.0f; game.bombY_ = 1170.0f;
    game.bombTimer_ = 8.0f;
    game.actors_[ctNoKitIdx].x = 370.0f; game.actors_[ctNoKitIdx].y = 1170.0f;
    game.actors_[ctKitIdx].x = 460.0f; game.actors_[ctKitIdx].y = 1170.0f;
    Check(game.PickDefuseBot() == game.actors_[ctKitIdx].id,
          "#17 PickDefuseBot prioritizes CT with DefuseKit when bombTimer < 10.5s");

    // #15 教练去全知
    game.observedEnemyWeapons_[0].clear();
    game.observedEnemyWeapons_[1].clear();
    game.actors_[tIdx].alive = true;
    game.actors_[tIdx].SetSlotWeapon(0, WeaponId::AWP);
    game.actors_[tIdx].x = 1200.0f; game.actors_[tIdx].y = 300.0f;
    const auto planWithoutIntel = game.RuleCoachCore(Team::CT, CoachEvent{CoachEventType::RoundStart});
    Check(game.observedEnemyWeapons_[1].empty() && planWithoutIntel.tempo != Tempo::Slow,
          "#15 Coach does not omnisciently know unseen enemy AWPs");
    game.ReportContact(Team::CT, game.actors_[tIdx].id, 1200.0f, 300.0f);
    Check(game.observedEnemyWeapons_[1][game.actors_[tIdx].id] == WeaponId::AWP,
          "#15 Real visual contact records enemy weapon for CT coach");
}

} // namespace

int main() {
    TestSmokeThresholdAndBulletHoles();
    TestCombatPerceptionFlashAndAim();
    TestMovementSniperReloadAndNav();
    TestTacticalLandingAndRetry();
    TestUtilityImprovementsAndLineups();
    TestEconomyCoachTradeAndBombDefuse();

    std::printf("[bot_improver_test] passed=%d failed=%d\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
