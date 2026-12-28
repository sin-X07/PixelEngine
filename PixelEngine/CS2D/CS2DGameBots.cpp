#include "CS2DSimulation.hpp"
#include "Tuning.hpp"
#include <iostream>
#include <cmath>
#include <algorithm>
#include <random>

// ============================================================================
// BOT 单体执行：视野判定、路径跟随、每帧决策与开火
// 回答「这个 BOT 这一帧做什么」
// ============================================================================

// ---------------------------------------------------------------------------
// 目标唯一写入入口
//
// 背景：教练计划写 ai.planHold*，小队轮转会写 squad_[i].hold*，两边各写各的，
// 导致同一 BOT 同时存在两个相距很远的"驻守点"（dual_goal 冲突），
// 决策树只能在两套字段间隐式挑一个，行为随刷新时序抖动。
// 现在：所有写入都走这里，来源优先级 Coach > Squad，低优先级不覆盖高优先级，
// 并把 squad_ 镜像字段一起更新，保证只存在一个真源。
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// 决策 trace：只在「决策发生变化」时写一行，因此体积小、可读性强。
// 记录内容：目标 / 姿态 / 机动 / 驻守点（含来源）/ 拆包状态。
// 关闭时（decisionTrace_ == nullptr）整个函数只有一次判空。
// ---------------------------------------------------------------------------
void CS2DSimulation::EnableDecisionTrace(const std::string& path) {
    CloseDecisionTrace();
    decisionTrace_ = std::fopen(path.c_str(), "wb");
    if (!decisionTrace_) {
        std::cerr << "[Trace] 无法写入: " << path << std::endl;
        return;
    }
    std::fprintf(decisionTrace_,
                 "tick,round,bot,team,kind,key,area,x,y\n");
    std::cout << "[Trace] 决策 trace 已开启: " << path << std::endl;
}

void CS2DSimulation::CloseDecisionTrace() {
    if (!decisionTrace_) return;
    std::fclose(decisionTrace_);
    decisionTrace_ = nullptr;
}

void CS2DSimulation::TraceBotDecision(size_t i, const Player* target) {
    if (!decisionTrace_ || i >= actors_.size()) return;
    auto& ai = AiAt(i);
    const Player& b = actors_[i];

    const ActorId targetIdx = target ? ActorIdOf(*target) : kInvalidActorId;
    const int stance   = static_cast<int>(ai.stance);
    const int maneuver = static_cast<int>(ai.maneuver);
    const int goalSrc  = static_cast<int>(ai.goalSource);
    const int team     = static_cast<int>(b.team);

    auto emit = [&](const char* kind, const std::string& key) {
        std::fprintf(decisionTrace_, "%llu,%d,%zu,%d,%s,%s,%s,%.1f,%.1f\n",
                     static_cast<unsigned long long>(traceTick_), GetRoundNumber(),
                     i, team, kind, key.c_str(), ai.goalArea.c_str(),
                     ai.planHoldX, ai.planHoldY);
    };

    if (targetIdx != ai.traceTarget) {
        emit("target", targetIdx < 0 ? "none" : std::to_string(targetIdx));
        ai.traceTarget = targetIdx;
    }
    if (stance != ai.traceStance) {
        emit("stance", std::to_string(stance));
        ai.traceStance = stance;
    }
    if (maneuver != ai.traceManeuver) {
        emit("maneuver", std::to_string(maneuver));
        ai.traceManeuver = maneuver;
    }
    const bool goalChanged =
        goalSrc != ai.traceGoalSrc ||
        std::fabs(ai.planHoldX - ai.traceGoalX) > 1.0f ||
        std::fabs(ai.planHoldY - ai.traceGoalY) > 1.0f;
    if (goalChanged) {
        emit("goal", ai.hasPlanHold ? std::to_string(goalSrc) : "none");
        ai.traceGoalSrc = goalSrc;
        ai.traceGoalX   = ai.planHoldX;
        ai.traceGoalY   = ai.planHoldY;
    }
    if (ai.defusing != ai.traceDefusing) {
        emit("defusing", ai.defusing ? "1" : "0");
        ai.traceDefusing = ai.defusing;
    }
}
// ---------------------------------------------------------------------------
// 投掷前校验：2D 模拟里手雷会撞墙反弹，所以必须确认"到落点有视线 + 落点可站"。
// 失败就左右偏转几个角度重试；全都不可行时返回 false（宁可不扔，也别扔墙上弹回来）。
// ---------------------------------------------------------------------------
// P3-molotov: plan utilKind (0 none 1 smoke 2 flash 3 fire 4 HE) -> grenade type.
// Fire is team-locked: T throws Molotov, CT throws Incendiary.
static WeaponId UtilKindGrenade(int utilKind, Team team) {
    switch (utilKind) {
        case 1: return WeaponId::GrenadeSmoke;
        case 2: return WeaponId::GrenadeFlash;
        case 3: return team == Team::T ? WeaponId::GrenadeMolotov : WeaponId::GrenadeIncendiary;
        case 4: return WeaponId::GrenadeHE;
        default: return WeaponId::None;
    }
}

bool CS2DSimulation::PlanGrenadeThrow(const Player& bot, float tx, float ty, float& outAngle, WeaponId type) const {
    if (!world_) return false;
    const float kNominalDist = std::clamp(std::hypot(tx - bot.x, ty - bot.y), Tuning::NadeThrowSpeedMin / Tuning::NadeFriction, Tuning::NadeThrowSpeedMax / Tuning::NadeFriction);
    const float baseAng = std::atan2(ty - bot.y, tx - bot.x);
    const float half = bot.size * 0.5f;
    const float mapW = world_->GetMapPixelW();
    const float mapH = world_->GetMapPixelH();

    for (int i = 0; i < Tuning::ai::NadeValidTries; ++i) {
        float offDeg = 0.0f;
        if (i > 0) {
            const int step = (i + 1) / 2;
            const float sign = (i % 2) ? 1.0f : -1.0f;
            offDeg = sign * step * Tuning::ai::NadeValidAngleStep;
        }
        const float ang = baseAng + offDeg * 3.14159265f / 180.0f;
        const float lx = bot.x + std::cos(ang) * kNominalDist;
        const float ly = bot.y + std::sin(ang) * kNominalDist;

        if (lx < 1.0f || ly < 1.0f || lx > mapW - 1.0f || ly > mapH - 1.0f) continue;
        if (world_->CheckRectCollision(lx - half, ly - half, bot.size, bot.size)) continue;
        if (!visibility_.HasLineOfSight(bot.x, bot.y, lx, ly)) continue;
        if (type != WeaponId::None) {
            if (!IsGrenadeSafeForAllies(bot, type, lx, ly)) continue;
            if (IsGrenadeOverlapRedundant(type, lx, ly)) continue;
        }

        outAngle = ang;
        return true;
    }
    return false;
}
// A playbook specifies the area that must be affected. A clear throw at a
// distant angle can still miss that area by an entire corridor.
bool CS2DSimulation::PlanTacticalGrenade(const Player& bot, float tx, float ty,
                                        WeaponId type, float& angle, float& throwDistance) {
    if (!world_ || type == WeaponId::None) return false;
    constexpr float tick = 1.f / 60.f;
    constexpr float maxRange = Tuning::NadeThrowSpeedMax / Tuning::NadeFriction;
    const float distance = std::hypot(tx - bot.x, ty - bot.y);
    if (!(distance > 160.f && distance < maxRange)) return false;

    // StepGrenade moves first and damps afterwards. Compensate for the
    // finite fuse, then verify the actual path with the preview integrator.
    static const float travel = Tuning::NadeFriction * tick *
        (1.f - std::exp(-Tuning::NadeFriction * Tuning::NadeFuseSec)) /
        (1.f - std::exp(-Tuning::NadeFriction * tick));
    const float radius = type == WeaponId::GrenadeSmoke ? Tuning::SmokeRadius :
                         type == WeaponId::GrenadeFlash ? Tuning::FlashRadius * .25f :
                         type == WeaponId::GrenadeHE ? Tuning::NadeBlastRadius * .5f : Tuning::FireRadius;
    const float half = bot.size * .5f;
    auto tryPoint = [&](float x, float y) {
        const float dx = x - bot.x, dy = y - bot.y;
        const float d = std::hypot(dx, dy);
        if (d <= 160.f || d > maxRange || !visibility_.HasLineOfSight(bot.x, bot.y, x, y)) return false;
        const float aim = std::atan2(dy, dx);
        const float launch = std::min(d / travel, maxRange);
        const float speed = std::clamp(launch * Tuning::NadeFriction,
                                       Tuning::NadeThrowSpeedMin, Tuning::NadeThrowSpeedMax);
        Grenade g;
        g.type = type;
        g.x = bot.x;
        g.y = bot.y;
        g.vx = speed * std::cos(aim);
        g.vy = speed * std::sin(aim);
        g.fuse = Tuning::NadeFuseSec;
        while (g.fuse > 0.f) {
            StepGrenade(g, tick, true);
            if (g.wallBounces) return false;
        }
        if (std::hypot(g.x - tx, g.y - ty) > radius ||
            world_->CheckRectCollision(g.x - half, g.y - half, bot.size, bot.size) ||
            !visibility_.HasLineOfSight(g.x, g.y, tx, ty) ||
            !IsGrenadeSafeForAllies(bot, type, g.x, g.y) ||
            IsGrenadeOverlapRedundant(type, g.x, g.y)) return false;
        angle = aim;
        throwDistance = launch;
        return true;
    };
    if (tryPoint(tx, ty)) return true;

    // Keep short adjustments close to the requested doorway. Sample both
    // sides, including shorter throws that the fixed-distance fan missed.
    constexpr float diagonal = .70710678f;
    constexpr float offsets[][2] = {{0,-1},{0,1},{-1,0},{1,0},
        {-diagonal,-diagonal},{-diagonal,diagonal},{diagonal,-diagonal},{diagonal,diagonal}};
    const float ux = (tx - bot.x) / distance, uy = (ty - bot.y) / distance;
    for (float step : {radius * .35f, radius * .85f}) {
        for (const auto& offset : offsets) {
            const float x = tx + step * (ux * offset[0] - uy * offset[1]);
            const float y = ty + step * (uy * offset[0] + ux * offset[1]);
            if (x < half || y < half || x >= world_->GetMapPixelW() - half ||
                y >= world_->GetMapPixelH() - half) continue;
            if (tryPoint(x, y)) return true;
        }
    }
    if (tactics_.useMapDefaults) {
        const auto zone = world_->FindAreaAt(tx, ty);
        for (const char* prefix : {"CT.", "T."}) {
            const auto* anchor = tactics_.Anchor(prefix + zone);
            if (!anchor) continue;
            const auto [x, y] = *anchor;
            if ((x != tx || y != ty) && world_->FindAreaAt(x, y) == zone && tryPoint(x, y)) return true;
        }
    }
    return false;
}

// P1-5：同区域/同包点多 BOT 的驻守点不要落在同一个点上。
// used：本计划内已分配的点 + 其余存活队友的当前驻守点（跨计划残留也要避开，
// 否则上一轮计划的旧点会和本轮 dup=0 新点重合，duplicate_hold 在回合开始即刷屏）。
// 实测教训：只按序号试角度不够——dup=1 与 dup=2 会落在同一个首个可行走环点上
// （例如 A 点 45°/90° 不可行走，两者都停在 135°）；必须跳过已被占用的点。
// 候选点必须可行走、且与 used 里所有点都 >=40px（>40px 验收线）。
// 先试 r=HoldSpreadRadius 环（45° 一档），再试 2 倍半径环（错开 22.5°），
// 都找不到才保留原点（不比原来差）。确定性：不耗随机数。
void CS2DSimulation::SpreadHoldPoint(float cx, float cy, int index, float& ox, float& oy,
                               const std::vector<std::pair<float, float>>& used) const {
    ox = cx;
    oy = cy;
    auto clearOf = [&](float x, float y) {
        for (const auto& p : used) {
            const float dx = x - p.first, dy = y - p.second;
            if (dx * dx + dy * dy < 40.0f * 40.0f) return false;
        }
        return true;
    };
    const float r = Tuning::HoldSpreadRadius;
    for (int ring = 0; ring < 2; ++ring) {
        const float rr = r * (ring == 0 ? 1.0f : 2.0f);
        const float off = ring == 0 ? 0.0f : 0.39269908f;  // 第二环错开 22.5°
        for (int k = 0; k < 8; ++k) {
            const float ang = static_cast<float>(index + k) * 0.78539816f + off;  // 45° 一档
            const float nx = cx + std::cos(ang) * rr;
            const float ny = cy + std::sin(ang) * rr;
            if (clearOf(nx, ny) && pathFinder_.IsWalkableWorld(nx, ny)) {
                ox = nx;
                oy = ny;
                return;
            }
        }
    }
}

void CS2DSimulation::SetBotGoal(size_t i, float x, float y,
                          BotRuntime::GoalSource src, bool force) {
    if (i >= actors_.size()) return;
    auto& ai = AiAt(i);

    const bool tAttacking = (actors_[i].team == Team::T && !bombPlanted_);

    if (!force && ai.hasPlanHold && (!tAttacking || clockSec_ < ai.tacticalMoveUntil) &&
        static_cast<int>(src) < static_cast<int>(ai.goalSource)) {
        return;   // 教练已指定驻守点，低优先级来源不得覆盖
    }
    if (force && (!ai.hasPlanHold || std::hypot(x - ai.planHoldX, y - ai.planHoldY) > 24.0f)) {
        ai.path.clear();
        ai.pathIdx = 0;
        ai.repathTimer = 0.0f;
        ai.scanBaseValid = false;
    }
    ai.hasPlanHold = true;
    ai.goalSource  = src;
    ai.planHoldX   = x;
    ai.planHoldY   = y;

    // 守点朝向：战术表 [look.<area>] 优先，否则朝敌方出生点质心（避免面壁）
    ai.lookAngle = -99.0f;
    if (!ai.goalArea.empty()) {
        const auto* dirs=tactics_.Look((actors_[i].team==Team::T ? "T." : "CT.")+ai.goalArea);
        if (!dirs) dirs=tactics_.Look(ai.goalArea);
        if (dirs && !dirs->empty()) {
            ai.lookAngle = (*dirs)[0];
        }
    }
    if (ai.lookAngle < -90.0f) {
        float ex = 0.0f, ey = 0.0f;
        if (EnemySpawnCentroid(actors_[i].team, ex, ey)) {
            ai.lookAngle = std::atan2(ey - y, ex - x);
        }
    }

    if (i < actorSquad_.size()) {
        actorSquad_[i].hasHold = true;
        actorSquad_[i].holdX   = x;
        actorSquad_[i].holdY   = y;
    }
}

void CS2DSimulation::ClearBotGoal(size_t i) {
    if (i >= actors_.size()) return;
    auto& ai = AiAt(i);
    ai.hasPlanHold = false;
    ai.goalSource  = BotRuntime::GoalSource::None;
    ai.tacticalMoveUntil = 0.0f;
    ai.scanBaseValid = false;
    ai.goalArea.clear();
    if (i < actorSquad_.size()) actorSquad_[i].hasHold = false;
}
void CS2DSimulation::UpdateBotWatch(Player& bot, BotRuntime& ai, float dt) {
    float desired = ai.lookAngle > -90.0f ? ai.lookAngle : bot.aimAngle;
    if (ai.alertTimer > 0.0f) {
        desired = std::atan2(ai.alertY - bot.y, ai.alertX - bot.x);
    } else {
        if (!ai.scanBaseValid || clockSec_ >= ai.watchUntil) {
            std::vector<float> directions;
            auto clearance = [&](float angle) {
                return visibility_.FirstBulletWallFraction(
                    bot.x, bot.y, bot.x + std::cos(angle) * 180.0f, bot.y + std::sin(angle) * 180.0f);
            };
            auto addDirection = [&](float angle) {
                if (clearance(angle) < 0.28f) return;
                if (std::none_of(directions.begin(), directions.end(), [&](float old) {
                    return std::abs(std::remainder(angle - old, 2 * Tuning::Pi)) < 0.35f;
                })) directions.push_back(angle);
            };
            addDirection(desired);
            // PIX-61：优先把当前区域的高威胁/未排点邻区方向加入架枪方向集合，防盯着已清后方发呆
            if (bot.team == Team::T || bot.team == Team::CT) {
                const AreaControlMap& ac = AreaControl(bot.team);
                const int curIdx = ac.FindAreaIndexAt(bot.x, bot.y);
                if (const AreaBelief* cur = ac.Area(curIdx)) {
                    int bestNb = -1;
                    float bestThreat = 0.40f;
                    for (int nb : cur->neighbors) {
                        const AreaBelief* na = ac.Area(nb);
                        if (!na) continue;
                        if (na->threat > bestThreat) {
                            bestThreat = na->threat;
                            bestNb = nb;
                        }
                    }
                    if (bestNb >= 0) {
                        const AreaBelief* na = ac.Area(bestNb);
                        const float nbAng = std::atan2(na->cy - bot.y, na->cx - bot.x);
                        addDirection(nbAng);
                        if (na->threat >= 0.80f && clearance(nbAng) >= 0.28f) {
                            // 邻区刚出现明确敌情，立即把首选方向切过去提前预瞄
                            directions.insert(directions.begin(), nbAng);
                        }
                    }
                }
            }
            if (!ai.saveGun && !ai.goalArea.empty()) {
                const auto* configured = tactics_.Look((bot.team == Team::CT ? "CT." : "T.") + ai.goalArea);
                if (!configured) configured = tactics_.Look(ai.goalArea);
                if (configured) for (float angle : *configured) addDirection(angle);
            }
            if (directions.empty()) {
                float bestScore = -1.0f;
                float bestAngle = desired;
                for (int ray = 0; ray < 16; ++ray) {
                    const float offset = ray * Tuning::Pi / 8.0f;
                    const float angle = desired + offset;
                    const float score = clearance(angle) + 0.18f * std::cos(offset);
                    if (score > bestScore) { bestScore = score; bestAngle = angle; }
                }
                directions.push_back(bestAngle);
            }
            const bool multiple = directions.size() > 1;
            if (!ai.scanBaseValid || !multiple) {
                ai.scanBase = directions.front();
            } else {
                directions.erase(std::remove_if(directions.begin(), directions.end(), [&](float angle) {
                    return std::abs(std::remainder(angle - ai.scanBase, 2 * Tuning::Pi)) < 0.35f;
                }), directions.end());
                if (!directions.empty()) ai.scanBase = directions[rng_() % directions.size()];
            }
            ai.scanBaseValid = true;
            ai.watchUntil = clockSec_ + (multiple
                ? std::uniform_real_distribution<float>(2.5f, 6.0f)(rng_) : 4.0f);
        }
        desired = ai.scanBase;
    }
    const float delta = std::remainder(desired - bot.aimAngle, 2 * Tuning::Pi);
    const float maxTurn = Tuning::BotMaxTurnRate * dt;
    bot.aimAngle += std::clamp(delta, -maxTurn, maxTurn);
}

bool CS2DSimulation::BotCanSeePlayer(const Player& bot) const {
    const auto& local = LocalActor();
    if (!local.alive || !IsHostile(local, bot)) return false;
    return CanSeeActor(bot, local);
}

bool CS2DSimulation::PlayerCanSeeBot(const Player& bot) const {
    return CanSeeActor(LocalActor(), bot);
}

// 拆包安全判定：CT BOT 只有在「没有可见敌人、最近没挨打」时才拆包；
// 炸弹最后 DefuseForceWindow 秒进入强制拆包窗口，必须顶着火力尝试。
bool CS2DSimulation::BotCanDefuse(size_t i, const Player& bot) const {
    if (mode_ != MatchMode::BombDefusal || !bombPlanted_) return false;
    if (!bot.IsBot() || !bot.alive || bot.team != Team::CT) return false;
    const BotRuntime& ai = AiAt(i);
    if (ai.saveGun) return false;   // P3-savegun: saver never defuses
    if (ai.fakeDefuseHoldTimer > 0.0f) return false; // 假拆期间故意松手架枪诱敌

    // 距离 + 视线：太远或隔着墙都不能拆包。
    if (!IsInDefuseRange(bot.x, bot.y)) return false;
    if (bombTimer_ <= 0.0f) return false;

    // 时间不够时没有"先反击"的余裕：必须拆。
    if (bombTimer_ <= Tuning::DefuseForceWindow) return true;

    if (ai.defuseCooldown > 0.0f) return false;  // 刚放弃拆包，先处理威胁
    if (ai.lastHitTimer > 0.0f) return false;    // 正在挨打：先反击/找掩体

    float enemyDist = 0.0f;
    if (FindVisibleEnemy(bot, enemyDist)) return false;   // 看得见敌人：先打

    return true;
}

// 下包后指定拆包手：优先选「当前没挨打、没在冷却、没看见敌人」的最近 CT；
// 最后 DefuseForceWindow 秒退化为最近的存活 CT（必须强拆）。
ActorId CS2DSimulation::PickDefuseBot() const {
    if (mode_ != MatchMode::BombDefusal || !bombPlanted_) return kInvalidActorId;

    const bool mustDefuse = (bombTimer_ <= Tuning::DefuseForceWindow);
    const bool kitRequiredByTimer = (bombTimer_ < 10.5f && bombTimer_ > 4.2f);
    ActorId best      = kInvalidActorId;
    ActorId fallback  = kInvalidActorId;
    float bestScore      = 1e36f;
    float fallbackScore  = 1e36f;

    for (size_t i = 0; i < actors_.size(); ++i) {
        const Player& b = actors_[i];
        if (!b.IsBot() || !b.alive || b.team != Team::CT) continue;
        if (AiAt(i).saveGun) continue;

        const float dx = b.x - bombX_;
        const float dy = b.y - bombY_;
        const float dist = std::hypot(dx, dy);
        // 拆包优先级：考虑赶路时间 + 拆包耗时（4s vs 10s），残局剩 <10.5s 极度偏好有拆包钳者
        const float needTime = dist / Tuning::BotMoveSpeed + (b.hasDefuseKit ? 4.0f : 10.0f);
        float score = dist + (b.hasDefuseKit ? 0.0f : 320.0f);
        if (kitRequiredByTimer && !b.hasDefuseKit) score += 2000.0f;
        if (bombTimer_ < needTime - 0.5f) score += 5000.0f;

        if (score < fallbackScore) { fallbackScore = score; fallback = b.id; }

        if (!mustDefuse) {
            const BotRuntime& ai = AiAt(i);
            if (ai.lastHitTimer > 0.0f || ai.defuseCooldown > 0.0f) continue;

            float enemyDist = 0.0f;
            if (FindVisibleEnemy(b, enemyDist)) continue;
        }

        if (score < bestScore) { bestScore = score; best = b.id; }
    }

    if (best != kInvalidActorId) return best;
    return mustDefuse ? fallback : kInvalidActorId;
}

// P0-3：下包后指定掩护手——离炸弹最近的存活 CT（拆包手除外）。
ActorId CS2DSimulation::PickCoverBot(ActorId defuser) const {
    if (mode_ != MatchMode::BombDefusal || !bombPlanted_) return kInvalidActorId;

    ActorId best = kInvalidActorId;
    float bestD2 = 1e36f;
    for (size_t i = 0; i < actors_.size(); ++i) {
        const Player& b = actors_[i];
        if (b.id == defuser) continue;
        if (!b.IsBot() || !b.alive || b.team != Team::CT) continue;
        if (AiAt(i).saveGun) continue;

        const float dx = b.x - bombX_;
        const float dy = b.y - bombY_;
        const float d2 = dx * dx + dy * dy;
        if (d2 < bestD2) { bestD2 = d2; best = b.id; }
    }
    return best;
}

// 找最近的存活敌人（玩家或其它 BOT）
// 已废弃：BOT 不再全图感知，改用 FindVisibleEnemy + 团队情报。

// ============================================================================
// 受击撤退：找掩体
// ============================================================================

bool CS2DSimulation::FollowPathTo(Player& bot, BotRuntime& ai, float destX, float destY,
                            float dt) {
    if (!pathFinder_.IsBuilt()) return false;

    // 到达死区：距目标很近时直接停下，别再为几个像素反复微调
    // （驻守点位时队友的分离力会把人推开，下一帧又走回来 → 视觉上一直抖）
    {
        const float adx = destX - bot.x;
        const float ady = destY - bot.y;
        constexpr float kArriveR = 28.0f;
        if (adx * adx + ady * ady < kArriveR * kArriveR) {
            ai.goalX = destX;
            ai.goalY = destY;
            ai.path.clear();
            ai.pathIdx = 0;
            bot.vx = 0.0f;
            bot.vy = 0.0f;
            // false = arrived / not pathing; callers must not continue forever
            return false;
        }
    }

    // 目标明显移动 / 定时 / 路径走完 → 重算
    const float gdx = destX - ai.goalX;
    const float gdy = destY - ai.goalY;
    const bool goalMoved = (gdx * gdx + gdy * gdy) >
                           Tuning::RepathGoalMoved * Tuning::RepathGoalMoved;
    // 构建火焰动态危险区（#10）：目的地恰好就在某火区内部时跳过该火，以免彻底寻不到路
    std::vector<PathFinder::DynamicHazard> hazards;
    if (!fires_.empty()) {
        hazards.reserve(fires_.size());
        for (const auto& f : fires_) {
            if (FireContains(f, destX, destY)) continue;
            const float fr = Tuning::FireEffectiveRadius(f.radius, f.age, f.life);
            hazards.push_back(PathFinder::DynamicHazard{f.x, f.y, fr + 14.0f, 8.0f});
        }
    }
    const auto* hazardPtr = hazards.empty() ? nullptr : &hazards;

    // P2-3：短距离目标（<200px）且直线可达且无火阻隔 → 直接走直线
    const float ddx = destX - bot.x;
    const float ddy = destY - bot.y;
    const float distToDest = std::sqrt(ddx * ddx + ddy * ddy);
    const bool fireBetween = !hazards.empty() && std::any_of(hazards.begin(), hazards.end(),
        [&](const PathFinder::DynamicHazard& h) {
            const float lenSq = ddx * ddx + ddy * ddy;
            if (lenSq <= 0.01f) return false;
            const float t = std::clamp(((h.x - bot.x) * ddx + (h.y - bot.y) * ddy) / lenSq, 0.0f, 1.0f);
            const float px = bot.x + t * ddx, py = bot.y + t * ddy;
            return (px - h.x) * (px - h.x) + (py - h.y) * (py - h.y) <= h.radius * h.radius;
        });
    const bool shortDirect = !fireBetween && distToDest < Tuning::ShortGoalDist &&
                             pathFinder_.IsWalkableWorld(destX, destY) &&
                             pathFinder_.HasLineOfSight(bot.x, bot.y, destX, destY);
    if (shortDirect) {
        ai.goalX = destX;
        ai.goalY = destY;
        ai.repathTimer = Tuning::RepathIntervalShort;
        ai.path.clear();
        ai.path.emplace_back(destX, destY);
        ai.pathIdx = 0;
    }

    ai.repathTimer -= dt;
    const bool exhausted = (ai.pathIdx >= static_cast<int>(ai.path.size()));
    if (!shortDirect &&
        (goalMoved || ai.repathTimer <= 0.0f || (exhausted && !ai.path.empty()))) {
        // 仅运行一次 A*：若计算出的新路径第一步会瞬间掉头超过 120°，先继续沿旧路径走 0.3s；否则直接采用这份已算好的新路径（消除双次 FindPath 开销）
        std::vector<std::pair<float, float>> fresh;
        const bool found = pathFinder_.FindPath(bot.x, bot.y, destX, destY, fresh, hazardPtr);
        bool keepOldPath = false;
        if (found && !goalMoved && !exhausted && !ai.path.empty() &&
            ai.pathIdx < static_cast<int>(ai.path.size())) {
            const float cvx = bot.vx, cvy = bot.vy;
            const float curSpeed = std::sqrt(cvx * cvx + cvy * cvy);
            if (curSpeed > 10.0f) {
                for (const auto& wp : fresh) {
                    const float wx = wp.first - bot.x;
                    const float wy = wp.second - bot.y;
                    const float wd = std::sqrt(wx * wx + wy * wy);
                    if (wd <= Tuning::WaypointReach) continue;
                    if (wx * cvx + wy * cvy < -0.5f * wd * curSpeed) keepOldPath = true;
                    break;
                }
            }
        }
        if (keepOldPath) {
            ai.repathTimer = Tuning::RepathLatchRetry;
        } else {
            ai.goalX = destX;
            ai.goalY = destY;
            ai.repathTimer = (distToDest < Tuning::ShortGoalDist)
                                 ? Tuning::RepathIntervalShort
                                 : Tuning::RepathInterval;
            ai.pathIdx = 0;
            if (!found) {
                ai.path.clear();
                return false;   // 无路可走 → 由调用方直线兜底
            }
            ai.path = std::move(fresh);
        }
    }

    if (ai.path.empty()) return false;

    // 跳过已到达的路点
    while (ai.pathIdx < static_cast<int>(ai.path.size())) {
        const auto& p = ai.path[ai.pathIdx];
        const float dx = p.first - bot.x;
        const float dy = p.second - bot.y;
        if (dx * dx + dy * dy <= Tuning::WaypointReach * Tuning::WaypointReach) { ++ai.pathIdx; continue; }
        break;
    }
    if (ai.pathIdx >= static_cast<int>(ai.path.size())) {
        ai.path.clear();
        ai.pathIdx = 0;
        return false;
    }

    const auto& p = ai.path[ai.pathIdx];
    const float dx = p.first - bot.x;
    const float dy = p.second - bot.y;
    const float d  = std::sqrt(dx * dx + dy * dy);
    if (d < 0.001f) return false;

    const float weaponSpeedMul = bot.CurrentWeapon().moveSpeedMul * (ai.scoped ? 0.52f : 1.0f);
    const float moveSpeed = Tuning::BotSpeed(bot.stealth) * weaponSpeedMul;
    // 绕行状态：卡住后沿侧向方向走一小段时间（不再瞬移）
    if (ai.detourTimer > 0.0f) {
        ai.detourTimer -= dt;
        bot.vx = ai.detourX * moveSpeed;
        bot.vy = ai.detourY * moveSpeed;
        MoveWithCollision(bot, dt);
        return true;
    }

    // ---- 角点转向：直行被墙挡住时，依次尝试左右偏转 ----
    // 原来只会朝路点直线走，撞墙就把速度清零（然后 0.7s 后瞬移），
    // 在拐角处表现为「卡住 → 向后瞬移 → 再卡住」的死循环。
    float dirX = dx / d, dirY = dy / d;
    {
        const float probe = std::max(16.0f, moveSpeed * dt * 2.0f);
        static const float kOffsets[7] = {
            0.0f,
             0.5235988f, -0.5235988f,   // ±30°
             1.0471976f, -1.0471976f,   // ±60°
             1.5707963f, -1.5707963f    // ±90°
        };
        for (float off : kOffsets) {
            const float ang = std::atan2(dirY, dirX) + off;
            const float px = bot.x + std::cos(ang) * probe;
            const float py = bot.y + std::sin(ang) * probe;
            if (ActorFitsTerrain(px, py, bot.size, bot.collisionAngle)) {
                dirX = std::cos(ang);
                dirY = std::sin(ang);
                break;
            }
        }
    }

    bot.vx = dirX * moveSpeed;
    bot.vy = dirY * moveSpeed;

    // 局部避障：防止多人挤在同一路线上互相卡住
    {
        float sepX = 0.0f, sepY = 0.0f;
        AccumulateSeparation(bot, sepX, sepY);
        ApplyAvoidance(bot.vx, bot.vy, sepX, sepY);
        // 前进分量被分离力淹没时，保底给一点朝向目标的推力
        const float dot = bot.vx * (dx / d) + bot.vy * (dy / d);
        if (dot < 24.0f) {
            bot.vx += dx / d * 40.0f;
            bot.vy += dy / d * 40.0f;
        }
        const float speed = std::hypot(bot.vx, bot.vy);
        if (speed > .001f) {
            bot.vx *= moveSpeed / speed;
            bot.vy *= moveSpeed / speed;
        }
    }

    MoveWithCollision(bot, dt);

    // 朝向：只在真正移动时朝「速度方向」，并限制分难度转向速率（若正在主动转头背闪，保持背闪逻辑主导）
    const float speed2 = bot.vx * bot.vx + bot.vy * bot.vy;
    if (ai.flashDodgeTimer <= 0.0f && speed2 > 100.0f &&
        !(Tuning::BotTurnOnHit > 0.0f && ai.lastHitTimer > 0.0f)) {
        const float moveAng = std::atan2(bot.vy, bot.vx);
        float desired = moveAng
                      + std::sin(ai.scanPhase * 2.2f) * Tuning::BotScanAmplitudeRad;
        // 听到敌对声音、且声源大致在前进方向上：边推进边把枪口偏向声源
        if (ai.alertTimer > 0.0f) {
            const float want = std::atan2(ai.alertY - bot.y, ai.alertX - bot.x);
            float dd = want - moveAng;
            while (dd >  3.14159265f) dd -= 6.28318531f;
            while (dd < -3.14159265f) dd += 6.28318531f;
            if (std::abs(dd) < 1.9f) {   // 前方 ±109° 内才偏头，避免倒着走
                desired = want + std::sin(ai.scanPhase * 2.2f)
                                * Tuning::BotScanAmplitudeRad * 0.35f;
            }
        }
        float delta = desired - bot.aimAngle;
        while (delta >  3.14159265f) delta -= 6.28318531f;
        while (delta < -3.14159265f) delta += 6.28318531f;
        const int diff = std::clamp(ai.difficulty, 0, 3);
        const float maxTurn = Tuning::BotTurnRateByDiff[diff] * dt;
        bot.aimAngle += std::clamp(delta, -maxTurn, maxTurn);
    }

    // 双条件卡墙检测 (#9)：
    // 条件A：极小移动 0.55s（刚性卡角）触发侧向脱困；
    // 条件B：连续 2.5s 窗口虽有高意向速度却总位移 < 24px（墙角反复磨蹭）→ 升级脱困并在连续 3 次失败后拉黑当前目标
    {
        const float dxm = bot.x - ai.lastX;
        const float dym = bot.y - ai.lastY;
        if (dxm * dxm + dym * dym > 4.0f) {
            ai.lastX = bot.x;
            ai.lastY = bot.y;
            ai.stuckTimer = 0.0f;
        } else {
            ai.stuckTimer += dt;
            if (ai.stuckTimer > 0.55f) {
                ai.stuckTimer = 0.0f;
                if (NudgeOutOfStuck(bot, ai)) {
                    ai.path.clear();
                    ai.pathIdx = 0;
                    ai.repathTimer = 0.0f;
                }
            }
        }
        if (ai.stuckWindowStart <= 0.0f) {
            ai.stuckWindowStart = clockSec_;
            ai.stuckWindowX = bot.x;
            ai.stuckWindowY = bot.y;
            ai.stuckMaxSpeed = 0.0f;
        } else {
            ai.stuckMaxSpeed = std::max(ai.stuckMaxSpeed, std::hypot(bot.vx, bot.vy));
            if (clockSec_ - ai.stuckWindowStart >= 2.5f) {
                const float disp = std::hypot(bot.x - ai.stuckWindowX, bot.y - ai.stuckWindowY);
                if (disp >= 24.0f) {
                    ai.stuckFailCount = 0;
                } else if (ai.stuckMaxSpeed > 15.0f) {
                    ++ai.stuckFailCount;
                    NudgeOutOfStuck(bot, ai);
                    ai.path.clear();
                    ai.pathIdx = 0;
                    ai.repathTimer = 0.0f;
                    if (ai.stuckFailCount >= 3) {
                        ai.blacklistGoalX = destX;
                        ai.blacklistGoalY = destY;
                        ai.blacklistTimer = 4.0f;
                        ai.hasPlanHold = false;
                        ai.searchArea.clear();
                        ai.stuckFailCount = 0;
                    }
                }
                ai.stuckWindowStart = clockSec_;
                ai.stuckWindowX = bot.x;
                ai.stuckWindowY = bot.y;
                ai.stuckMaxSpeed = 0.0f;
            }
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// P0-1：爆炸半径外的安全站位采样
//   在以炸弹为圆心、半径 radius 的圆上找一个可站的点：先试基准角，
//   再左右偏转 ±30°/±60°/±90°，最后试反方向。找不到时返回 false，
//   调用方保留原来的标称点（寻路兜底），行为与改动前一致。
// ---------------------------------------------------------------------------
static bool BombSafePoint(const PathFinder& pf, float bombX, float bombY,
                          float baseAng, float radius, float& outX, float& outY) {
    static const float kOff[] = { 0.0f, 0.5235988f, -0.5235988f, 1.0471976f, -1.0471976f,
                                  1.5707963f, -1.5707963f, 3.14159265f };
    for (float off : kOff) {
        const float a = baseAng + off;
        const float x = bombX + std::cos(a) * radius;
        const float y = bombY + std::sin(a) * radius;
        if (pf.IsWalkableWorld(x, y)) { outX = x; outY = y; return true; }
    }
    return false;
}

void CS2DSimulation::UpdateBOTs(float dt) {
    EnsureBotAi();
    // 团队级与全局 AI 计时器每帧推进一次（切忌放进 per-bot 循环中多倍扣减）
    if (lastDeathTimer_ > 0.0f) lastDeathTimer_ = std::max(0.0f, lastDeathTimer_ - dt);
    for (int t = 0; t < 2; ++t) {
        if (teamTrade_[t].valid) {
            teamTrade_[t].timer -= dt;
            if (teamTrade_[t].timer <= 0.0f) teamTrade_[t] = {};
        }
        if (molotovEscapeCooldown_[t] > 0.0f) {
            molotovEscapeCooldown_[t] = std::max(0.0f, molotovEscapeCooldown_[t] - dt);
        }
    }
    for (float& lc : lineupCooldowns_) lc = std::max(0.0f, lc - dt);

    // 小队协同：刷新集火目标（内部 0.5s 节流）
    UpdateSquadFocus(dt);

    // 角色动态重算：只有存活人数变化才重算（内部带 8s 换人冷却，避免来回改速度）
    roleRefreshTimer_ -= dt;
    if (roleRefreshTimer_ <= 0.0f) {
        roleRefreshTimer_ = Tuning::ai::RoleRefreshInterval;
        int alive = 0;
        for (const auto& b : actors_) if (b.IsBot() && b.alive) ++alive;
        if (alive != roleAliveSnapshot_) {
            roleAliveSnapshot_ = alive;
            if (AliveCount(Team::T) >= 2)  RefreshRolesForTeam(Team::T);
            if (AliveCount(Team::CT) >= 2) RefreshRolesForTeam(Team::CT);
        }
    }

    // ---- C4 掉落：预先算出「离掉落点最近的 N 个 T BOT」作为回收者 ----
    std::vector<ActorId> recoverers;
    if (mode_ == MatchMode::BombDefusal && !bombPlanted_ && bombDropped_) {
        std::vector<std::pair<float, ActorId>> cands;
        cands.reserve(actors_.size());
        for (const auto& b : actors_) {
            if (!b.IsBot() || !b.alive || b.team != Team::T) continue;
            const float dx = b.x - bombDropX_;
            const float dy = b.y - bombDropY_;
            cands.emplace_back(dx * dx + dy * dy, b.id);
        }
        std::sort(cands.begin(), cands.end());
        const int n = std::min(static_cast<int>(cands.size()),
                               Tuning::BombRecoverCount);
        recoverers.reserve(n);
        for (int r = 0; r < n; ++r) recoverers.push_back(cands[r].second);
    }

    // 下包后每帧仅计算一次拆包手与掩护手，避免在每个 BOT 循环中重复全队遍历与视野查询
    const ActorId frameDefuserId = (mode_ == MatchMode::BombDefusal && bombPlanted_) ? PickDefuseBot() : kInvalidActorId;
    const ActorId frameCoverId   = (frameDefuserId != kInvalidActorId) ? PickCoverBot(frameDefuserId) : kInvalidActorId;

    for (size_t i = 0; i < actors_.size(); ++i) {
        auto& bot = actors_[i];
        if (!bot.IsBot() || !bot.alive) continue;
        // 进入本帧前先把上一帧的实时弹药落到槽位缓存：
        bot.SaveAmmoToSlot();
        auto& ai = AiAt(i);
        const bool prevScoped = ai.scoped;
        ai.scoped = false;
        ai.wantPlant = false;
        const auto& perception = tactics_.perception[std::clamp(ai.difficulty, 0, 3)];
        bot.RecoverBallistics(dt);
        if (bot.shootCooldown > 0.0f) bot.shootCooldown = std::max(0.0f, bot.shootCooldown - dt);
        bot.recoilRecoveryTimer = std::max(0.0f, bot.recoilRecoveryTimer - dt);
        if (bot.recoilRecoveryTimer <= 0.0f)
            bot.aimKick *= std::exp(-bot.CurrentWeapon().recoilRecoverPerSec * Tuning::BotRecoilRecoverMul[std::clamp(ai.difficulty, 0, 3)] * dt);
        ai.settleTimer += dt;
        for (auto& alert : ai.alerts)
            if (alert.enemyId != kInvalidActorId && clockSec_ > alert.lastPerceivedAt + Tuning::AlertMemory) alert = {};
        if (ai.Ready(kAlertDodgeSentinel, clockSec_)) {
            FollowPathTo(bot, ai, ai.dodgeX, ai.dodgeY, dt);
            for (auto& alert : ai.alerts) if (alert.enemyId == kAlertDodgeSentinel) alert = {};
            continue;
        }
        const bool moving = std::hypot(bot.vx, bot.vy) > 2.0f;
        if (ai.wasMoving && !moving) ai.settleTimer = 0.0f;
        ai.wasMoving = moving;
        AgeHeardSounds(ai, dt);
        if (ai.lastHitTimer > 0.0f) ai.lastHitTimer = std::max(0.0f, ai.lastHitTimer - dt);
        if (ai.defuseCooldown > 0.0f) ai.defuseCooldown = std::max(0.0f, ai.defuseCooldown - dt);
        if (ai.heardLogCooldown > 0.0f) ai.heardLogCooldown -= dt;
        if (ai.reloadInterruptCooldown > 0.0f) ai.reloadInterruptCooldown = std::max(0.0f, ai.reloadInterruptCooldown - dt);
        if (ai.nadeThrowLockTimer > 0.0f) ai.nadeThrowLockTimer = std::max(0.0f, ai.nadeThrowLockTimer - dt);
        if (ai.nadeProbFailCooldown > 0.0f) ai.nadeProbFailCooldown = std::max(0.0f, ai.nadeProbFailCooldown - dt);
        if (ai.flashDodgeTimer > 0.0f) ai.flashDodgeTimer = std::max(0.0f, ai.flashDodgeTimer - dt);
        if (ai.sniperScopeTimer > 0.0f) ai.sniperScopeTimer = std::max(0.0f, ai.sniperScopeTimer - dt);
        if (ai.sniperPeekBackTimer > 0.0f) ai.sniperPeekBackTimer = std::max(0.0f, ai.sniperPeekBackTimer - dt);
        if (ai.fakeDefuseHoldTimer > 0.0f) ai.fakeDefuseHoldTimer = std::max(0.0f, ai.fakeDefuseHoldTimer - dt);
        if (ai.fakeDefuseSearchTimer > 0.0f) ai.fakeDefuseSearchTimer = std::max(0.0f, ai.fakeDefuseSearchTimer - dt);
        if (ai.fakeDefuseCooldown > 0.0f) ai.fakeDefuseCooldown = std::max(0.0f, ai.fakeDefuseCooldown - dt);
        if (ai.blacklistTimer > 0.0f) ai.blacklistTimer = std::max(0.0f, ai.blacklistTimer - dt);
        if (ai.tradeActive) {
            ai.tradeTimer -= dt;
            if (ai.tradeTimer <= 0.0f) ai.tradeActive = false;
        }
        if (ai.assistTimer > 0.0f) {
            ai.assistTimer = std::max(0.0f, ai.assistTimer - dt);
            if (ai.assistTimer <= 0.0f) ai.assistMateId = kInvalidActorId;
        }
        ai.scanPhase += dt;
        if (ai.wanderTimer > 0.0f) ai.wanderTimer -= dt;

        // #3 真转头背闪：仅在有视野或听声察觉到近处即将爆开的闪光弹时，按难度概率转向背对闪光
        if (bot.flashTimer <= 0.0f && !ai.defusing) {
            const int diff = std::clamp(ai.difficulty, 0, 3);
            static constexpr float kFlashDodgeChance[4] = {0.10f, 0.35f, 0.65f, 0.90f};
            for (const auto& fg : grenades_) {
                if (!fg.active || fg.type != WeaponId::GrenadeFlash || fg.fuse > 0.65f) continue;
                const float fd = std::hypot(fg.x - bot.x, fg.y - bot.y);
                if (fd > Tuning::FlashRadius * 1.15f) continue;
                const bool seen = CanSeePoint(bot, fg.x, fg.y);
                const bool heardFlash = std::any_of(ai.heard.begin(), ai.heard.end(), [&](const HeardSound& h) {
                    return h.type == SoundEventType::GrenadeBounce &&
                           h.hazardWeapon == WeaponId::GrenadeFlash &&
                           std::hypot(h.x - fg.x, h.y - fg.y) < 110.0f;
                });
                if (!seen && !heardFlash) continue;
                // 使用投掷时分配的稳定唯一 uid，保证每颗闪光弹对每只 BOT 严格只滚骰一次
                const std::uint32_t flashKey = (fg.uid != 0)
                    ? fg.uid
                    : static_cast<std::uint32_t>((fg.equipmentId & 0xFFFFFFFFu) ^ 0xA5A5A5A5u);
                bool alreadyRolled = false;
                for (int r = 0; r < ai.rolledFlashCount && r < 4; ++r) {
                    if (ai.rolledFlashIds[r] == flashKey) { alreadyRolled = true; break; }
                }
                if (alreadyRolled) continue;
                if (ai.rolledFlashCount < 4) ai.rolledFlashIds[ai.rolledFlashCount++] = flashKey;
                else ai.rolledFlashIds[0] = flashKey;
                const float roll = static_cast<float>(humanizerRng_() % 1000u) / 1000.0f;
                if (roll < kFlashDodgeChance[diff]) {
                    ai.flashDodgeTimer = std::clamp(fg.fuse + 0.15f, 0.22f, 0.70f);
                    ai.flashDodgeAngle = std::atan2(bot.y - fg.y, bot.x - fg.x);
                }
                break;
            }
        }
        if (ai.flashDodgeTimer > 0.0f) {
            const int diff = std::clamp(ai.difficulty, 0, 3);
            const float delta = std::remainder(ai.flashDodgeAngle - bot.aimAngle, 6.28318531f);
            const float maxTurn = Tuning::BotTurnRateByDiff[diff] * ai.personality.turnRateMul * 1.25f * dt;
            bot.aimAngle += std::clamp(delta, -maxTurn, maxTurn);
        }

        // ---- 道具决策：事件烟雾 / 预设 Lineup / 教练计划卡（严格匹配 utilKind，投出后 1s 互斥锁）----
        const int teamIdx = (bot.team == Team::CT) ? 1 : 0;
        bool utilityActedThisFrame = false;
        bool lineupMoving = false;
        if (botDebug_.enableNades && ai.nadeThrowLockTimer <= 0.0f && bot.grenadeCount > 0 && !ai.defusing) {
            // 1) #13 踩火封烟自救
            if (ai.molotovHurtAccum >= Tuning::ai::MolotovEscapeDelaySec &&
                molotovEscapeCooldown_[teamIdx] <= 0.0f &&
                bot.CountGrenade(WeaponId::GrenadeSmoke) > 0) {
                for (const auto& f : fires_) {
                    if (!FireContains(f, bot.x, bot.y)) continue;
                    float ang = std::atan2(f.y - bot.y, f.x - bot.x);
                    if (PlanGrenadeThrow(bot, f.x, f.y, ang, WeaponId::GrenadeSmoke) &&
                        bot.SelectGrenade(WeaponId::GrenadeSmoke)) {
                        ThrowGrenade(bot, ang, std::hypot(f.x - bot.x, f.y - bot.y));
                        molotovEscapeCooldown_[teamIdx] = Tuning::ai::MolotovEscapeCooldownSec;
                        ai.nadeThrowLockTimer = Tuning::ai::NadeThrowLockSec;
                        ai.grenadeCooldown = Tuning::NadeCooldown;
                        ++counters_.nadeThrows;
                        utilityActedThisFrame = true;
                    }
                    break;
                }
            }
            // 2) #13 CT 拆包烟掩护
            if (!utilityActedThisFrame && mode_ == MatchMode::BombDefusal && bombPlanted_ &&
                !defuseSmokeUsed_ && bot.team == Team::CT && bot.CountGrenade(WeaponId::GrenadeSmoke) > 0) {
                if (bot.id == frameDefuserId || bot.id == frameCoverId) {
                    const float bd = std::hypot(bombX_ - bot.x, bombY_ - bot.y);
                    if (bd >= 150.0f && bd <= 520.0f && SmokeOpacityAt(bombX_, bombY_) < 0.20f) {
                        float ang = 0.0f;
                        if (PlanGrenadeThrow(bot, bombX_, bombY_, ang, WeaponId::GrenadeSmoke) &&
                            bot.SelectGrenade(WeaponId::GrenadeSmoke)) {
                            ThrowGrenade(bot, ang, bd);
                            defuseSmokeUsed_ = true;
                            ai.nadeThrowLockTimer = Tuning::ai::NadeThrowLockSec;
                            ai.grenadeCooldown = Tuning::NadeCooldown;
                            ++counters_.nadeThrows;
                            utilityActedThisFrame = true;
                        }
                    }
                }
            }
            // 3) #13 T 携包进点下包掩护烟
            if (!utilityActedThisFrame && mode_ == MatchMode::BombDefusal && !bombPlanted_ &&
                !plantSmokeUsed_ && bombCarrier_ == bot.id && ai.hasPlanHold &&
                bot.CountGrenade(WeaponId::GrenadeSmoke) > 0 && !world_->FindBombSiteAt(bot.x, bot.y)) {
                const float pd = std::hypot(ai.planHoldX - bot.x, ai.planHoldY - bot.y);
                if (pd >= 180.0f && pd <= 440.0f) {
                    float ang = 0.0f;
                    if (PlanGrenadeThrow(bot, ai.planHoldX, ai.planHoldY, ang, WeaponId::GrenadeSmoke) &&
                        bot.SelectGrenade(WeaponId::GrenadeSmoke)) {
                        ThrowGrenade(bot, ang, pd);
                        plantSmokeUsed_ = true;
                        ai.nadeThrowLockTimer = Tuning::ai::NadeThrowLockSec;
                        ai.grenadeCooldown = Tuning::NadeCooldown;
                        ++counters_.nadeThrows;
                        utilityActedThisFrame = true;
                    }
                }
            }
            // 4) #14 预设 2D 道具 Lineups 执行（仅无可见敌人且未挨打时走位投掷，按 intentTag 与 earlyMaxSec 匹配）
            if (!utilityActedThisFrame && !tactics_.lineups.empty() && ai.grenadeCooldown <= 0.0f &&
                ai.lastHitTimer <= 0.0f) {
                float visCheckDist = 0.0f;
                const bool enemyVisibleNow = (FindVisibleEnemy(bot, visCheckDist) != nullptr);
                if (!enemyVisibleNow) {
                    const std::string& planTarget = GetCoachPlan(bot.team).target;
                    for (size_t li = 0; li < tactics_.lineups.size(); ++li) {
                        if (li < lineupCooldowns_.size() && lineupCooldowns_[li] > 0.0f) continue;
                        const auto& lu = tactics_.lineups[li];
                        if (lu.team != Team::None && lu.team != bot.team) continue;
                        if (lu.earlyMaxSec > 0.0f && GetRoundElapsed() > lu.earlyMaxSec) continue;
                        if (!lu.intentTag.empty() && !ai.goalArea.empty() &&
                            ai.goalArea != lu.intentTag &&
                            (planTarget.empty() || lu.intentTag.find(planTarget) == std::string::npos)) {
                            continue;
                        }
                        const WeaponId luType = UtilKindGrenade(lu.utilKind, bot.team);
                        if (luType == WeaponId::None || bot.CountGrenade(luType) <= 0) continue;
                        const float distToStand = std::hypot(lu.startX - bot.x, lu.startY - bot.y);
                        if (distToStand > 140.0f) continue;
                        if (IsGrenadeOverlapRedundant(luType, lu.landX, lu.landY)) continue;
                        if (!IsGrenadeSafeForAllies(bot, luType, lu.landX, lu.landY)) continue;
                        const float triggerR = std::max(28.0f, lu.radius);
                        if (distToStand > triggerR) {
                            FollowPathTo(bot, ai, lu.startX, lu.startY, dt);
                            utilityActedThisFrame = true;
                            lineupMoving = true;
                            break;
                        }
                        if (bot.SelectGrenade(luType)) {
                            const float rad = lu.angleDeg * (Tuning::Pi / 180.0f);
                            ThrowGrenade(bot, rad, -1.0f, lu.speed);
                            if (li < lineupCooldowns_.size()) lineupCooldowns_[li] = 20.0f;
                            if (luType == WeaponId::GrenadeSmoke && GetRoundElapsed() <= Tuning::ai::EarlySmokeWindowSec) {
                                ++earlySmokeCount_[teamIdx];
                            }
                            ai.nadeThrowLockTimer = Tuning::ai::NadeThrowLockSec;
                            ai.grenadeCooldown = Tuning::NadeCooldown;
                            ai.utilDone = true;
                            ++counters_.nadeThrows;
                            utilityActedThisFrame = true;
                        }
                        break;
                    }
                }
            }
        }
        if (lineupMoving) continue;

        // ---- 计划卡里的投掷意图：严格按 utilKind 匹配，不持有对应道具则直接放弃，不乱扔替代 ----
        if (!utilityActedThisFrame && ai.utilKind > 0 && !ai.utilDone) {
            const WeaponId want = UtilKindGrenade(ai.utilKind, bot.team);
            if (!botDebug_.enableNades || bot.grenadeCount <= 0 || want == WeaponId::None || bot.CountGrenade(want) <= 0) {
                ai.utilDone = true;
            } else if (want == WeaponId::GrenadeSmoke &&
                       GetRoundElapsed() <= Tuning::ai::EarlySmokeWindowSec &&
                       earlySmokeCount_[teamIdx] >= Tuning::ai::EarlySmokeMaxPerTeam) {
                ai.utilDone = true;
            } else if (ai.nadeThrowLockTimer <= 0.0f && clockSec_ >= ai.utilRetryAt) {
                const float dx = ai.utilX - bot.x;
                const float dy = ai.utilY - bot.y;
                const float d2 = dx * dx + dy * dy;
                if (d2 < 460.0f * 460.0f && d2 > 160.0f * 160.0f) {
                    float ang = 0.0f;
                    float throwDistance = 0.f;
                    const bool planned = PlanTacticalGrenade(bot, ai.utilX, ai.utilY, want, ang, throwDistance);
                    if (planned && bot.SelectGrenade(want)) {
                        ThrowGrenade(bot, ang, throwDistance);
                        if (want == WeaponId::GrenadeSmoke && GetRoundElapsed() <= Tuning::ai::EarlySmokeWindowSec) {
                            ++earlySmokeCount_[teamIdx];
                        }
                        ai.utilDone = true;
                        ai.nadeThrowLockTimer = Tuning::ai::NadeThrowLockSec;
                        ai.grenadeCooldown = Tuning::NadeCooldown;
                        ++counters_.nadeThrows;
                        ++counters_.utilKindThrows;
                        if (want == WeaponId::GrenadeMolotov || want == WeaponId::GrenadeIncendiary) {
                            ++counters_.molotovThrows;
                            std::cout << "[UtilThrow] #" << i << " utilKind=3 -> "
                                      << (bot.team == Team::T ? "Molotov" : "Incendiary")
                                      << " (" << static_cast<int>(ai.utilX) << ","
                                      << static_cast<int>(ai.utilY) << ")" << std::endl;
                        }
                    }
                    else {
                        // Check once soon after reaching a corner. Repeated failures
                        // back off, especially when the bot is holding still.
                        const bool moving = bot.vx * bot.vx + bot.vy * bot.vy > 20.f * 20.f;
                        ai.utilRetryAt = clockSec_ + (!ai.utilThrowFailed ? .35f : (moving ? .75f : 1.5f));
                        if (!ai.utilThrowFailed) {
                            ai.utilThrowFailed = true;
                            ++counters_.nadePlanFails;
                        }
                    }
                }
            }
        }

        // 分工指令
        SquadOrder order;
        if (i < actorSquad_.size()) order = actorSquad_[i];

        // ---- 正在拆包：默认原地不动；一旦看见敌人/挨打就放弃拆包转入反击；残局时间充裕时允许策略性假拆诱敌 ----
        if (ai.defusing) {
            if (!BotCanDefuse(i, bot)) {
                std::cout << "[Defuse] #" << i << " abort (fight/cover)" << std::endl;
                ai.defusing = false;
                ai.defuseCooldown = 2.0f;
            } else {
                const float minSafeTimer = bot.hasDefuseKit ? 6.8f : 12.8f;
                const bool hasAliveT = AliveCount(Team::T) > 0;
                if (botDebug_.enableFakeDefuse && hasAliveT && bombTimer_ > minSafeTimer && bot.defuseProgress >= 0.05f &&
                    ai.fakeDefuseCooldown <= 0.0f && ai.fakeDefuseCount < 2) {
                    const float roll = static_cast<float>(humanizerRng_() % 1000u) / 1000.0f;
                    if (roll < 0.55f) {
                        ai.fakeDefuseHoldTimer = 2.1f;
                        ai.fakeDefuseCooldown = 6.0f;
                        ++ai.fakeDefuseCount;
                        ai.defusing = false;
                        // 松手后面向最可能的敌方来向架枪等鱼上钩
                        if (const EnemyContact* c = FindNearestContact(Team::CT, bombX_, bombY_)) {
                            ai.lookAngle = std::atan2(c->y - bot.y, c->x - bot.x);
                            ai.scanBaseValid = false;
                        }
                        std::cout << "[Defuse] #" << i << " fake defuse hold (baiting T)" << std::endl;
                        bot.vx = bot.vy = 0.0f;
                        continue;
                    }
                    ai.fakeDefuseCooldown = 4.0f;
                }
                bot.vx = bot.vy = 0.0f;
                continue;
            }
        }
        // 假拆后的蹲点诱敌窗口：原地架枪观察，不急着乱走；但若挨打或踩火则立刻中止假拆
        if (ai.fakeDefuseHoldTimer > 0.0f) {
            bool inFireHazard = false;
            for (const auto& f : fires_) {
                if (FireContains(f, bot.x, bot.y)) { inFireHazard = true; break; }
            }
            float d = 0.0f;
            if (!inFireHazard && ai.lastHitTimer <= 0.0f && !FindVisibleEnemy(bot, d)) {
                UpdateBotWatch(bot, ai, dt);
                bot.vx = bot.vy = 0.0f;
                continue;
            }
            // 一旦假拆钓出了敌人、受击或踩火，立刻结束等候窗口投入交火/避险！
            ai.fakeDefuseHoldTimer = 0.0f;
        }

        // 最近挨打：先把朝向转回威胁来源（仅在看不到目标时由下方逻辑接管，避免对枪时锁死瞄准 2s）
        if (ai.lastHitTimer <= 0.0f && ai.alertTimer <= 0.0f) {
            for (auto& alert : ai.alerts) if (alert.enemyId == kAlertSoundSentinel) alert = {};
        }
        if (Tuning::BotTurnOnHit > 0.0f && !ai.defusing && ai.lastHitTimer > 0.0f &&
            ai.flashDodgeTimer <= 0.0f && !ai.hadTarget) {
            const float tdx = ai.threatX - bot.x;
            const float tdy = ai.threatY - bot.y;
            if (tdx * tdx + tdy * tdy > 1.0f) {
                const int diff = std::clamp(ai.difficulty, 0, 3);
                const float delta = std::remainder(std::atan2(tdy, tdx) - bot.aimAngle, 6.28318531f);
                const float maxTurn = Tuning::BotTurnRateByDiff[diff] * dt;
                bot.aimAngle += std::clamp(delta, -maxTurn, maxTurn);
            }
        }

        if (ai.flashDodgeTimer <= 0.0f && ai.lastHitTimer <= 0.0f && !ai.hadTarget && !moving)
            UpdateBotWatch(bot, ai, dt);
        else if (moving)
            ai.scanBaseValid = false;

        // ---- 补枪（trade）：队友刚在附近阵亡 → 持续冲向交火方位换人（支持同回合多次补枪，保持 Lurk/Anchor 不参与）----
        if (order.role != BotRole::Anchor && order.role != BotRole::Lurk && order.canTrade) {
            const auto& tt = teamTrade_[teamIdx];
            const bool srcValid = tt.valid || (lastDeathTimer_ > 0.0f && lastDeathTeam_ == bot.team);
            if (!srcValid && !ai.tradeActive) ai.tradePushed = false;
            const float tx = tt.valid ? tt.x : lastDeathX_;
            const float ty = tt.valid ? tt.y : lastDeathY_;
            if (!ai.tradeActive && srcValid && !ai.tradePushed) {
                const float dx = tx - bot.x;
                const float dy = ty - bot.y;
                const float d2 = dx * dx + dy * dy;
                if (d2 > Tuning::TradeMinDist * Tuning::TradeMinDist &&
                    d2 < Tuning::TradeMaxDist * Tuning::TradeMaxDist) {
                    ai.tradePushed = true;
                    ai.tradeActive = true;
                    ai.tradeX = tx;
                    ai.tradeY = ty;
                    ai.tradeTimer = 3.5f;
                }
            }
            if (ai.tradeActive) {
                float visD = 0.0f;
                if (FindVisibleEnemy(bot, visD) || std::hypot(ai.tradeX - bot.x, ai.tradeY - bot.y) < 34.0f) {
                    ai.tradeActive = false;
                } else if (FollowPathTo(bot, ai, ai.tradeX, ai.tradeY, dt)) {
                    continue;
                }
            }
        }

        if (ai.sniperPeekBackTimer > 0.0f && !ai.defusing) {
            float covX = 0.0f, covY = 0.0f;
            if (FindCoverPoint(bot, ai.threatX, ai.threatY, covX, covY)) {
                if (FollowPathTo(bot, ai, covX, covY, dt)) continue;
            }
        }

        // ---- 受击撤退：低血时优先找掩体，交火次之 ----
        if (ai.retreatTimer > 0.0f) ai.retreatTimer -= dt;
        if (ai.retreatTimer > 0.0f && bot.health <= Tuning::RetreatKeepHealth) {
            float covX = 0.0f, covY = 0.0f;
            if (FindCoverPoint(bot, ai.threatX, ai.threatY, covX, covY)) {
                if (FollowPathTo(bot, ai, covX, covY, dt)) continue;
            }
        }

        // ---- 目标选择：只用「看得见」的敌人 + 团队情报 ----
        float targetDist = 0.0f;
        const Player* visibleTarget = FindVisibleEnemy(bot, targetDist);
        const bool wantScopeNow = visibleTarget && bot.CurrentWeapon().scoped && !bot.reloading &&
                                  targetDist > 220.0f;
        if (wantScopeNow && !prevScoped) ai.sniperScopeTimer = 0.15f;
        ai.scoped = wantScopeNow;
        bot.scoped = ai.scoped;
        bot.scopeLevel = ai.scoped ? 1 : 0;
        bot.scopeEngagement = ai.scoped ? 1.0f : 0.0f;
        bot.aimDistance = std::max(targetDist, 0.001f);
        const Player* target = visibleTarget;
        if (visibleTarget) {
            const ActorId id = ActorIdOf(*visibleTarget);
            if (ai.perceivedTarget != id) ai.settleTimer = 0.0f;
            ai.perceivedTarget = id;
            const float reactionTime = perception.reaction * ai.personality.reactionMul;
            ai.Perceive(id, clockSec_, reactionTime);

            if (!ai.hadTarget) ai.settleTimer = 0.0f;
        }

        if (!visibleTarget) ai.perceivedTarget = kInvalidActorId;

        // ---- 听声扑人：下包 / 拆包的声音优先级最高 ----
        bool heardSound = false;
        SoundMaker sm;
        if (GetActiveSoundMaker(sm)) {
            const bool hearThis = (sm.isPlant && bot.team == Team::CT)
                               || (!sm.isPlant && bot.team == Team::T);
            if (hearThis && sm.who && sm.who->alive) {
                const float sdx = sm.x - bot.x;
                const float sdy = sm.y - bot.y;
                const float sdist = std::sqrt(sdx * sdx + sdy * sdy);
                const float hearR = sm.isPlant ? Tuning::PlantHearRadius
                                               : Tuning::DefuseHearRadius;
                if (sdist <= hearR) {
                    const ActorId id = ActorIdOf(*sm.who);
                    ai.Perceive(id, clockSec_, perception.reaction);

                    // 已有眼前可见敌人时保留当前交火目标，防止被隔墙下包/拆包声覆盖导致原地失明停火
                    if (!visibleTarget || visibleTarget == sm.who) {
                        heardSound = true;
                        target      = sm.who;
                        targetDist  = sdist;
                    }
                    if (ai.heardLogCooldown <= 0.0f) {
                        ai.heardLogCooldown = 2.0f;
                        std::cout << "[Bot] #" << i
                                  << (sm.isPlant ? " 听到下包声" : " 听到拆包声")
                                  << " 距离 " << static_cast<int>(sdist)
                                  << " → 优先扑向执行者" << std::endl;
                    }
                }
            }
        }

        // ---- 听觉：把最近听到的声音整理成本帧要用的信息 ----
        // 只取敌对声音；同类型只保留最新一条，超过记忆时长自动失效。
        auto heardCopy = [&](SoundEventType type, float maxAge, HeardSound& out) -> bool {
            const HeardSound* h = NewestHeard(i, type, maxAge);
            if (!h || (!h->hostile && !(type==SoundEventType::GrenadeBounce && h->hazardWeapon!=WeaponId::None))) return false;
            out = *h;
            return true;
        };
        HeardSound hearStep, hearShot, hearReload, hearNade;
        const bool bStep   = heardCopy(SoundEventType::Footstep, Tuning::FootstepMemory, hearStep);
        const bool bShot   = heardCopy(SoundEventType::Gunshot, Tuning::SoundAlertMemory, hearShot);
        const bool bReload = heardCopy(SoundEventType::Reload, Tuning::SoundAlertMemory, hearReload);
        const bool bNade   = heardCopy(SoundEventType::GrenadeBounce,
                                       Tuning::SoundAlertMemory, hearNade);

        // 近处枪声/换弹 → 主动摸过去（断后位不追；下包后守包优先）
        const auto dist2Of = [&](const HeardSound& h) {
            const float dx = h.x - bot.x;
            const float dy = h.y - bot.y;
            return dx * dx + dy * dy;
        };
        const bool pushShot = bShot && dist2Of(hearShot) <=
                              Tuning::GunshotPushRadius * Tuning::GunshotPushRadius;
        const bool pushReload = bReload && dist2Of(hearReload) <=
                                Tuning::ReloadPushRadius * Tuning::ReloadPushRadius;
        const bool heardPush = !target && !heardSound && !bombPlanted_ &&
                               clockSec_ >= ai.tacticalMoveUntil &&
                               order.role != BotRole::Anchor &&
                               (pushShot || pushReload);

        const bool immediateThreat = visibleTarget || heardSound || ai.lastHitTimer > 0.0f;
        if (immediateThreat) ai.lastCombatAt = clockSec_;
        const bool exposedToEnemies = IsBotExposedToEnemies(bot, visibleTarget);
        if (bot.weaponSlot < 2) {
            const int alternate = 1 - bot.weaponSlot;
            const bool hasAlternate = bot.weapons[alternate] != WeaponId::None;
            const bool backupReady = hasAlternate && bot.ammoSlot[alternate] > 0;
            // 打光切手枪后的安全切回主武器换弹（#8），防止整局捏着手枪不切回步枪
            if (bot.weaponSlot == 1 && !immediateThreat && !exposedToEnemies && !bot.reloading &&
                ai.reloadInterruptCooldown <= 0.0f &&
                bot.weapons[0] != WeaponId::None && bot.ammoSlot[0] == 0 && bot.reserveSlot[0] > 0) {
                SwitchWeaponSlotFor(bot.id, 0);
                StartReload(bot);
            } else if (bot.ammo == 0 && backupReady && (immediateThreat || bot.reserve == 0)) {
                SwitchWeaponSlotFor(bot.id, alternate);
                ai.reloadInterruptCooldown = Tuning::ai::ReloadInterruptCooldown;
            } else if (bot.ammo == 0 && bot.reserve == 0) {
                SwitchWeaponSlotFor(bot.id, hasAlternate && bot.reserveSlot[alternate] > 0 ? alternate : 2);
            } else if (immediateThreat && bot.reloading && bot.ammo > 0 &&
                       bot.reloadTimer > Tuning::ai::ReloadInterruptMinRemaining &&
                       ai.reloadInterruptCooldown <= 0.0f) {
                bot.reloading = false;
                bot.reloadTimer = 0.0f;
                ai.reloadInterruptCooldown = Tuning::ai::ReloadInterruptCooldown;
                ai.scoped = visibleTarget && bot.CurrentWeapon().scoped;
            } else if (!immediateThreat && !bot.reloading && bot.reserve > 0 &&
                       clockSec_ - ai.lastCombatAt >= Tuning::ai::BotReloadQuietSec &&
                       ai.alertTimer <= 0.0f && !heardPush &&
                       (bot.ammo == 0 || bot.ammo <= bot.maxAmmo * Tuning::ai::BotReloadFraction)) {
                StartReload(bot);
            }
        } else if (bot.weaponSlot == 2) {
            // 持刀状态一旦遭遇可见敌人/立即威胁或近处异动，必须立刻切回有弹枪械，杜绝拿刀撞敌
            const bool dangerNear = immediateThreat || exposedToEnemies || bStep || bShot;
            if (dangerNear) {
                for (int slot = 0; slot < 2; ++slot) {
                    if (bot.weapons[slot] != WeaponId::None && (bot.ammoSlot[slot] > 0 || bot.reserveSlot[slot] > 0)) {
                        SwitchWeaponSlotFor(bot.id, slot);
                        break;
                    }
                }
            }
        }

        // A known live hazard is evaluated through the same exposure rules as damage.
        if (bNade) {
            const Grenade *hazard = nullptr;
            for (const auto &grenade : grenades_) {
                if (!grenade.active || std::hypot(grenade.x - hearNade.x, grenade.y - hearNade.y) > 40)
                    continue;
                if (grenade.type == WeaponId::GrenadeHE || grenade.type == WeaponId::GrenadeMolotov ||
                    grenade.type == WeaponId::GrenadeIncendiary)
                    hazard = &grenade;
            }
            if (hazard) {
                const float remaining = (1 - bot.defuseProgress) * (bot.hasDefuseKit ? 4 : 10);
                const bool finishFirst = ai.defusing && remaining < hazard->fuse;
                const float fireRadius = hazard->type == WeaponId::GrenadeIncendiary
                    ? Tuning::IncendiaryRadius : Tuning::FireRadius;
                const float currentRisk =
                    hazard->type == WeaponId::GrenadeHE
                        ? ExpectedBlastDamage(hazard->x, hazard->y, bot)
                        : (visibility_.HasLineOfSight(hazard->x, hazard->y, bot.x, bot.y) &&
                                   std::hypot(bot.x - hazard->x, bot.y - hazard->y) < fireRadius
                               ? 80.f
                               : 0.f);
                if (!finishFirst && currentRisk > 3) {
                    float best = currentRisk, escapeX = bot.x, escapeY = bot.y;
                    static thread_local std::vector<PathFinder::Point> route;
                    int astarBudget = 3; // 优先测试直线直达方向，非直视最多跑 3 次 A*，防止躲雷尖峰卡顿
                    for (int direction = 0; direction < 16; ++direction) {
                        const float angle = direction * 6.2831853f / 16;
                        Player probe = bot;
                        probe.x += std::cos(angle) * Tuning::GrenadeDodgeDist;
                        probe.y += std::sin(angle) * Tuning::GrenadeDodgeDist;
                        if (!pathFinder_.IsWalkableWorld(probe.x, probe.y))
                            continue;
                        float risk =
                            hazard->type == WeaponId::GrenadeHE
                                ? ExpectedBlastDamage(hazard->x, hazard->y, probe)
                                : (visibility_.HasLineOfSight(hazard->x, hazard->y, probe.x, probe.y) &&
                                           std::hypot(probe.x - hazard->x, probe.y - hazard->y) <
                                               fireRadius
                                       ? 80.f
                                       : 0.f);
                        // 终点风险已经不优于当前最优解：直接剪枝跳过寻路
                        if (risk >= best) continue;
                        route.clear();
                        if (pathFinder_.HasLineOfSight(bot.x, bot.y, probe.x, probe.y)) {
                            route.push_back({probe.x, probe.y});
                        } else {
                            if (astarBudget <= 0) continue;
                            --astarBudget;
                            if (!pathFinder_.FindPath(bot.x, bot.y, probe.x, probe.y, route))
                                continue;
                        }
                        Player atExplosion = bot;
                        float remainingTravel = std::max(0.0f, hazard->fuse) * Tuning::BotMoveSpeed;
                        float routeLength = 0, pathX = bot.x, pathY = bot.y;
                        for (const auto waypoint : route) {
                            const float dx = waypoint.first - pathX, dy = waypoint.second - pathY;
                            const float length = std::hypot(dx, dy);
                            routeLength += length;
                            if (remainingTravel > 0) {
                                const float advance =
                                    std::min(1.0f, remainingTravel / std::max(.001f, length));
                                atExplosion.x = pathX + dx * advance;
                                atExplosion.y = pathY + dy * advance;
                                remainingTravel -= length;
                            }
                            pathX = waypoint.first;
                            pathY = waypoint.second;
                        }
                        const float pathRisk = ExpectedBlastDamage(hazard->x, hazard->y, atExplosion);
                        risk = std::max(risk, pathRisk) + routeLength * .005f;
                        if (risk < best) {
                            best = risk;
                            escapeX = probe.x;
                            escapeY = probe.y;
                        }
                    }
                    if (best < currentRisk && FollowPathTo(bot, ai, escapeX, escapeY, dt))
                        continue;
                }
            }
        }
        bool escapingFire = false;
        for (const auto &fire : fires_) {
            if (!FireContains(fire, bot.x, bot.y))
                continue;
            float bestDistance = 1e9f, escapeX = bot.x, escapeY = bot.y;
            for (int direction = 0; direction < 16; ++direction) {
                const float angle = direction * 6.2831853f / 16;
                for (float distance = 8; distance <= fire.radius * 2; distance += 8) {
                    const float x = bot.x + std::cos(angle) * distance,
                                y = bot.y + std::sin(angle) * distance;
                    if (!pathFinder_.IsWalkableWorld(x, y))
                        break;
                    if (!FireContains(fire, x, y) && distance < bestDistance) {
                        bestDistance = distance;
                        escapeX = x;
                        escapeY = y;
                        break;
                    }
                }
            }
            if (bestDistance < 1e9f)
                escapingFire = FollowPathTo(bot, ai, escapeX, escapeY, dt);
        }
        if (escapingFire)
            continue;

        // ---- 支援前压：持续跟随目标直到位或过期（#15）----
        if (ai.assistCooldown > 0.0f) ai.assistCooldown -= dt;
        if (ai.assistTimer > 0.0f && !target && !ai.defusing) {
            if (std::hypot(ai.assistX - bot.x, ai.assistY - bot.y) < 36.0f) {
                ai.assistTimer = 0.0f;
                ai.assistMateId = kInvalidActorId;
            } else if (FollowPathTo(bot, ai, ai.assistX, ai.assistY, dt)) {
                continue;
            }
        }
        if (!target && !ai.defusing && ai.assistTimer <= 0.0f && order.role != BotRole::Anchor &&
            ai.holdStyle == 0 && order.role != BotRole::Lurk &&
            order.canTrade && ai.assistCooldown <= 0.0f) {
            int   bestMate = -1;
            float bestD2 = Tuning::ai::AssistPushRadius * Tuning::ai::AssistPushRadius;
            for (size_t j = 0; j < actors_.size(); ++j) {
                if (j == i) continue;
                const Player& mate = actors_[j];
                if (!mate.IsActive() || !mate.alive || mate.team != bot.team) continue;
                if (mate.IsBot()) {
                    if (!AiAt(j).hadTarget) continue;
                } else {
                    if (!mate.fireHeld) continue;
                }
                const float hpFrac = (mate.maxHealth > 0)
                    ? 100.0f * static_cast<float>(mate.health) /
                      static_cast<float>(mate.maxHealth)
                    : 100.0f;
                const bool losing = hpFrac <= Tuning::ai::AssistPushMaxHealth ||
                                    (mate.ammo <= 0 && !mate.reloading);
                if (!losing) continue;
                const float dx = mate.x - bot.x, dy = mate.y - bot.y;
                const float d2 = dx * dx + dy * dy;
                if (d2 < bestD2) { bestD2 = d2; bestMate = static_cast<int>(j); }
            }
            if (bestMate >= 0) {
                const Player& mate = actors_[static_cast<size_t>(bestMate)];
                const float ang = std::atan2(mate.y - bot.y, mate.x - bot.x) + 0.6f;
                float ax = mate.x + std::cos(ang) * 80.0f;
                float ay = mate.y + std::sin(ang) * 80.0f;
                if (world_) {
                    ax = std::clamp(ax, 1.0f, world_->GetMapPixelW() - 1.0f);
                    ay = std::clamp(ay, 1.0f, world_->GetMapPixelH() - 1.0f);
                }
                ai.assistMateId = mate.id;
                ai.assistX = ax;
                ai.assistY = ay;
                ai.assistTimer = 2.5f;
                ai.assistCooldown = Tuning::ai::AssistPushCooldown;
                ++counters_.assistPushes;
                if (ai.reactionLogCooldown <= 0.0f) {
                    ai.reactionLogCooldown = 2.0f;
                    std::cout << "[Bot] #" << i << " 支援前压 #" << bestMate
                              << "（队友交火劣势）" << std::endl;
                }
                if (FollowPathTo(bot, ai, ax, ay, dt)) {
                    continue;
                }
            }
        }

        // 静步时机（结合 PIX-61 区域控制意识：
        //   - 后方已确认安全（本区与直连邻区均 Controlled/Cleared）时放心全速赶路；
        //   - 踏入高威胁邻区前线且非速推/非紧急残局时主动切静步防暴露脚步）
        {
            const auto& plan = GetCoachPlan(bot.team);
            const bool saving = plan.intent == PlanIntent::Save;
            const bool fastPush = plan.tempo == Tempo::Fast;
            const bool urgentObjective = bombPlanted_ || (round_.IsLive() && GetRoundRemaining() < 22.0f);

            bool safeRear = false;
            bool frontierHot = false;
            if (bot.team == Team::T || bot.team == Team::CT) {
                const AreaControlMap& ac = AreaControl(bot.team);
                const int curIdx = ac.FindAreaIndexAt(bot.x, bot.y);
                if (const AreaBelief* cur = ac.Area(curIdx)) {
                    const bool curSafe = (cur->status == AreaStatus::Controlled ||
                                          cur->status == AreaStatus::Cleared);
                    bool anyDangerNb = false;
                    for (int nb : cur->neighbors) {
                        const AreaBelief* na = ac.Area(nb);
                        if (!na) continue;
                        if (na->status == AreaStatus::EnemyHeld || na->status == AreaStatus::Contested) {
                            frontierHot = true;
                            anyDangerNb = true;
                        } else if (na->status == AreaStatus::Unknown) {
                            anyDangerNb = true;
                        }
                    }
                    safeRear = curSafe && !anyDangerNb;
                }
            }

            if (target || urgentObjective || (safeRear && !saving)) {
                bot.stealth = false;
            } else {
                bot.stealth = saving || order.canRotate || bStep || (frontierHot && !fastPush);
            }
        }

        // 首次接火：每队每回合只报一次
        if (target && CoachFor(bot.team).firstContactArea.empty()) {
            const std::string ca = world_ ? world_->FindAreaAt(bot.x, bot.y) : std::string();
            CoachFor(bot.team).firstContactArea = ca;
            CoachOnEvent(bot.team, CoachEventType::EnemySpotted, ca);
        }

        // lurk 换点：允许游走的角色在驻守点附近周期性换位
        if (ai.hasPlanHold && order.canRotate) {
            ai.rotateTimer -= dt;
            if (ai.rotateTimer <= 0.0f) {
                ai.rotateTimer = 6.0f;
                std::uniform_real_distribution<float> ang(0.0f, 6.2831853f);
                std::uniform_real_distribution<float> rad(60.0f, 160.0f);
                for (int tries = 0; tries < 6; ++tries) {
                    const float a = ang(rng_);
                    const float r = rad(rng_);
                    const float nx = ai.planHoldX + std::cos(a) * r;
                    const float ny = ai.planHoldY + std::sin(a) * r;
                    if (ActorFitsTerrain(nx, ny, bot.size, bot.collisionAngle)) {
                        bool nearMate = false;
                        for (size_t j = 0; j < actors_.size(); ++j) {
                            if (j == i || !actors_[j].IsBot() || actors_[j].team != bot.team || !actors_[j].alive) continue;
                            const auto& aj = AiAt(j);
                            if (!aj.hasPlanHold) continue;
                            const float dx = nx - aj.planHoldX, dy = ny - aj.planHoldY;
                            if (dx * dx + dy * dy < 40.0f * 40.0f) { nearMate = true; break; }
                        }
                        if (nearMate) continue;
                        SetBotGoal(i, nx, ny, ai.goalSource, /*force=*/true);
                        break;
                    }
                }
            }
        }

        // PIX-61 安全下包意识：C4 携带者站进包点且没有可见敌人时，先确认包点是否安全；
        // 若包点/直连入口仍有贴脸高威胁且时间充裕且有队友协同，则先面向威胁入口架枪清点，不顶脸强下白给。
        if (bombCarrier_ == bot.id && !bombPlanted_ && !bombDropped_ &&
            !target && world_) {
            if (const auto* site = world_->FindBombSiteAt(bot.x, bot.y)) {
                const bool safePlant = AreaControl(Team::T).IsSiteSafeToPlant(site->name);
                const bool mustForcePlant = (round_.IsLive() && GetRoundRemaining() < 16.0f) ||
                                            (AliveCount(Team::T) <= 1);
                if (safePlant || mustForcePlant) {
                    ai.wantPlant = true;
                    bot.vx = bot.vy = 0.0f;
                    continue;
                }
                // 包点未完全清干净：把朝向转往最高威胁邻区协同架枪，暂不贸然下包
                const AreaControlMap& ac = AreaControl(Team::T);
                const int siteIdx = ac.FindAreaIndexAt(bot.x, bot.y);
                if (const AreaBelief* sa = ac.Area(siteIdx)) {
                    for (int nb : sa->neighbors) {
                        const AreaBelief* na = ac.Area(nb);
                        if (na && na->threat >= 0.80f) {
                            ai.alertX = na->cx;
                            ai.alertY = na->cy;
                            ai.alertTimer = std::max(ai.alertTimer, 0.4f);
                            break;
                        }
                    }
                }
            }
        }

        // PIX-61 下包掩护意识：当己方 C4 携带者正在包点内准备/执行下包时，
        // 附近无可见敌人的 T 队友自动分摊架住包点的高威胁/未知邻区入口，防止背身被偷。
        if (bot.team == Team::T && bot.id != bombCarrier_ && !bombPlanted_ && !bombDropped_ &&
            !target && world_) {
            if (const Player* carrier = FindActor(bombCarrier_)) {
                if (carrier->alive &&
                    (carrier->plantProgress > 0.0f || world_->FindBombSiteAt(carrier->x, carrier->y))) {
                    const float cdx = carrier->x - bot.x;
                    const float cdy = carrier->y - bot.y;
                    if (cdx * cdx + cdy * cdy <= 380.0f * 380.0f) {
                        const AreaControlMap& ac = AreaControl(Team::T);
                        const int siteIdx = ac.FindAreaIndexAt(carrier->x, carrier->y);
                        if (const AreaBelief* sa = ac.Area(siteIdx)) {
                            std::vector<int> watchNbs;
                            for (int nb : sa->neighbors) {
                                const AreaBelief* na = ac.Area(nb);
                                if (na && (na->status == AreaStatus::EnemyHeld ||
                                           na->status == AreaStatus::Contested ||
                                           na->status == AreaStatus::Unknown)) {
                                    watchNbs.push_back(nb);
                                }
                            }
                            if (!watchNbs.empty()) {
                                const int pick = watchNbs[static_cast<size_t>(bot.id) % watchNbs.size()];
                                if (const AreaBelief* na = ac.Area(pick)) {
                                    ai.alertX = na->cx;
                                    ai.alertY = na->cy;
                                    ai.alertTimer = std::max(ai.alertTimer, 0.35f);
                                }
                            }
                        }
                    }
                }
            }
        }

        // 听到敌人脚步：只有听见的这只 BOT 去查，不写入团队情报。
        // 优先级高于驻守点，但低于已下包 / C4 掉落等目标。
        if (!target && bStep && !bombPlanted_ && !bombDropped_ &&
            order.role != BotRole::Anchor && clockSec_ >= ai.tacticalMoveUntil) {
            const float hdx = hearStep.x - bot.x;
            const float hdy = hearStep.y - bot.y;
            constexpr float kHearArrive = 28.0f;
            if (hdx * hdx + hdy * hdy <= kHearArrive * kHearArrive) {
                ai.heard.erase(std::remove_if(ai.heard.begin(), ai.heard.end(),
                    [](const HeardSound& sound) { return sound.type == SoundEventType::Footstep; }), ai.heard.end());
            } else if (FollowPathTo(bot, ai, hearStep.x, hearStep.y, dt)) {
                continue;
            }
        }

        // 教练计划：没有可见敌人时优先去计划的驻守点（有敌人时反应交给决策树）
        // After plant, defer to bomb ring / defuse dest below (do not pin CT on site center).
        // 近处出现枪声/换弹时暂时让位给听觉反应（记忆过期后自然回到计划点）。
        if (!target && ai.hasPlanHold && !bombPlanted_ && !heardPush) {
            const float pdx = ai.planHoldX - bot.x;
            const float pdy = ai.planHoldY - bot.y;
            constexpr float kPlanArrive = 32.0f;
            if (pdx * pdx + pdy * pdy < kPlanArrive * kPlanArrive) {
                if (bot.team == Team::CT || order.role == BotRole::Anchor ||
                    GetCoachPlan(bot.team).intent == PlanIntent::Save) {
                    bot.vx = bot.vy = 0.0f;
                    continue;
                }
                ai.hasPlanHold = false;
            } else {
                if (FollowPathTo(bot, ai, ai.planHoldX, ai.planHoldY, dt)) {
                    continue;
                }
            }
        }
        const EnemyContact* intel = target ? nullptr
                                          : FindNearestContact(bot.team, bot.x, bot.y);

        // 集火：仅当集火目标也在自身真实视野内时才切过去打，避免隔墙切换丢目标
        if (target) {
            if (const Player* focus = ResolveFocus(order)) {
                if (focus != target && CanSeeActor(bot, *focus)) {
                    const float fdx = focus->x - bot.x;
                    const float fdy = focus->y - bot.y;
                    const float fdist = std::sqrt(fdx * fdx + fdy * fdy);
                    if (fdist <= 680.0f) {
                        target = focus;
                        targetDist = fdist;
                    }
                }
            }
        }

        // 可开火条件 = 目标真的在视野里。听声锁定的目标若恰好可见（或就是刚才
        // 看见的那个人）也允许开火；若隔着墙没视线则只追不打。
        const bool canSee = (visibleTarget != nullptr) &&
                            (!heardSound || visibleTarget == target);
        // hadTarget 保持原语义：是否「看得见」敌人（决定原地扫视与姿态推导）
        ai.hadTarget = canSee;

        // 交战目标位置（可见用真实位置；仅情报时用情报点）
        float aimX = 0.0f, aimY = 0.0f;
        float engageDist = 0.0f;
        if (target) {
            const auto exposed = QueryBodyVisibility(bot,*target);
            aimX = canSee ? exposed.aim.x : target->x;
            aimY = canSee ? exposed.aim.y : target->y;
            engageDist = targetDist;
        } else if (intel) {
            aimX = intel->x;
            aimY = intel->y;
            const float idx = aimX - bot.x;
            const float idy = aimY - bot.y;
            engageDist = std::sqrt(idx * idx + idy * idy);
        } else {
            engageDist = 1e9f;
        }

        // ---- 智能情报投雷（#12）：智能选雷 + 友军安全/防重叠 + 反向门控 + 概率冷却 ----
        if (ai.grenadeCooldown > 0.0f) ai.grenadeCooldown -= dt;
        if (!target && botDebug_.enableNades && intel && bot.grenadeCount > 0 && ai.grenadeCooldown <= 0.0f &&
            ai.nadeThrowLockTimer <= 0.0f && ai.nadeProbFailCooldown <= 0.0f) {
            if (engageDist > Tuning::NadeThrowMin && engageDist < Tuning::NadeThrowMax) {
                const float fdx = aimX - ai.nadeFailX;
                const float fdy = aimY - ai.nadeFailY;
                const bool sameFailedPoint =
                    (fdx * fdx + fdy * fdy < Tuning::ai::NadeFailPointRadius * Tuning::ai::NadeFailPointRadius) &&
                    (clockSec_ - ai.nadeFailAt < Tuning::ai::NadeFailMemorySec);
                if (sameFailedPoint) {
                    ai.grenadeCooldown = 1.5f;
                } else {
                    const WeaponId picked = SelectIntelGrenade(bot, aimX, aimY, true);
                    // 反向信息门控：闪光需要极新鲜情报；早期烟受每队上限约束；性格倾向概率过关才出手
                    bool allowByGate = (picked != WeaponId::None);
                    if (allowByGate && picked == WeaponId::GrenadeFlash && intel->age > 2.5f) {
                        allowByGate = false;
                    }
                    if (allowByGate && picked == WeaponId::GrenadeSmoke &&
                        GetRoundElapsed() <= Tuning::ai::EarlySmokeWindowSec &&
                        earlySmokeCount_[teamIdx] >= Tuning::ai::EarlySmokeMaxPerTeam) {
                        allowByGate = false;
                    }
                    if (allowByGate) {
                        const float utilWeight = std::clamp(0.45f + 0.35f * ai.personality.aggression, 0.30f, 0.90f);
                        const float utilRoll = static_cast<float>(humanizerRng_() % 1000u) / 1000.0f;
                        if (utilRoll > utilWeight) {
                            ai.nadeProbFailCooldown = Tuning::ai::NadeProbFailCooldown;
                            allowByGate = false;
                        }
                    }
                    float throwAng = 0.0f;
                    if (allowByGate && PlanGrenadeThrow(bot, aimX, aimY, throwAng, picked) &&
                        bot.SelectGrenade(picked)) {
                        ThrowGrenade(bot, throwAng, std::hypot(aimX - bot.x, aimY - bot.y));
                        if (picked == WeaponId::GrenadeSmoke && GetRoundElapsed() <= Tuning::ai::EarlySmokeWindowSec) {
                            ++earlySmokeCount_[teamIdx];
                        }
                        ai.grenadeCooldown = Tuning::NadeCooldown;
                        ai.nadeThrowLockTimer = Tuning::ai::NadeThrowLockSec;
                        ai.nadeFailAt = -1e9f;
                        ++counters_.nadeThrows;
                    } else if (allowByGate) {
                        ai.nadeFailX = aimX;
                        ai.nadeFailY = aimY;
                        ai.nadeFailAt = clockSec_;
                        bool fallbackThrown = false;
                        {
                            const float dx = bot.x - aimX;
                            const float dy = bot.y - aimY;
                            const float d = std::hypot(dx, dy);
                            if (d > 0.0f) {
                                const float ux = dx / d;
                                const float uy = dy / d;
                                for (int s = 1; s <= Tuning::ai::NadeFallbackSteps && !fallbackThrown; ++s) {
                                    const float fx = aimX + ux * (Tuning::ai::NadeFallbackPull * s);
                                    const float fy = aimY + uy * (Tuning::ai::NadeFallbackPull * s);
                                    const float fd = std::hypot(fx - bot.x, fy - bot.y);
                                    if (fd < Tuning::ai::NadeFallbackMinDist) break;
                                    float fbAng = 0.0f;
                                    if (PlanGrenadeThrow(bot, fx, fy, fbAng, picked) &&
                                        bot.SelectGrenade(picked)) {
                                        ThrowGrenade(bot, fbAng, fd);
                                        if (picked == WeaponId::GrenadeSmoke &&
                                            GetRoundElapsed() <= Tuning::ai::EarlySmokeWindowSec) {
                                            ++earlySmokeCount_[teamIdx];
                                        }
                                        ai.grenadeCooldown = Tuning::NadeCooldown;
                                        ai.nadeThrowLockTimer = Tuning::ai::NadeThrowLockSec;
                                        ++counters_.nadeThrows;
                                        fallbackThrown = true;
                                    }
                                }
                            }
                        }
                        if (!fallbackThrown) {
                            ai.grenadeCooldown = 1.5f;
                            ++counters_.nadeSkips;
                        }
                    }
                }
            }
        }

        // ---- 目标引导：A* 寻路推进 ----
        // 角色行进速度：突破手全速、支援略慢、断后明显靠后
        const float aggr = TempoAggression(GetCoachPlan(bot.team).tempo);
        // 本帧是否已由寻路接管移动（否则交给下方交火机动处理）
        bool pathTookMove = false;
        {
            bool hasDest = false;
            bool destIsObjective = false;
            bool softHold = false;   // 只是「去驻守点」：听觉情报可以临时把它顶掉
            float destX = 0.0f, destY = 0.0f;

            if (!visibleTarget) ai.perceivedTarget = kInvalidActorId;

            // P3-savegun: post-plant, CT with no winning chance saves the gun.
            // Trigger: CT alive <= 2 and T alive >= 3. Latched for the round;
            // a bot already defusing (progress > 0) finishes instead of flipping.
            if (mode_ == MatchMode::BombDefusal && bombPlanted_ && bot.team == Team::CT &&
                bot.alive && !ai.saveGun && bot.defuseProgress <= 0.0f) {
                const int aliveCT = AliveCount(Team::CT);
                const int aliveT = AliveCount(Team::T);
                const bool outnumbered = aliveCT <= Tuning::SaveGunMaxAliveCT && aliveT >= Tuning::SaveGunMinAliveT;
                bool tooLate = false;
                if (!outnumbered && WeaponDB::Get(bot.weapons[0]).price >= 1200) {
                    const float defuseNeed = bot.hasDefuseKit ? 4.f : 10.f;
                    const float straightDist = std::hypot(bot.x - bombX_, bot.y - bombY_);
                    const float minTravel = straightDist / Tuning::BotMoveSpeed;
                    // 仅当存在来不及回防的风险窗口（直距下界不足，或残余时间 < 直距2.5倍+拆包时间）时才运行全图 A*
                    if (bombTimer_ < minTravel + defuseNeed) {
                        tooLate = true;
                    } else if (bombTimer_ < minTravel * 2.5f + defuseNeed + 2.0f) {
                        const float pathDist = PathLengthBetween(bot.x, bot.y, bombX_, bombY_);
                        const float travel = (pathDist < 1e8f ? pathDist : straightDist) / Tuning::BotMoveSpeed;
                        tooLate = bombTimer_ < travel + defuseNeed;
                    }
                }
                if (outnumbered || tooLate) {
                    ai.saveGun = true;
                    float x = 0, y = 0;
                    Vec2 anchor;
                    std::string entrance;
                    if (FindSaveAnchor(i,anchor,entrance)) {
                        ai.saveGunPoint=anchor;
                        if (AreaCenterByName(entrance,x,y))
                            ai.lookAngle=std::atan2(y-anchor.y,x-anchor.x);
                        ai.scanBaseValid=false;
                    } else if (SaveGunRetreatPoint(i,x,y)) ai.saveGunPoint=Vec2{x,y};
                    std::cout << "[SaveGun] #" << i << " round " << round_.RoundNumber()
                              << " CT=" << aliveCT << " T=" << aliveT
                              << " bombLeft=" << bombTimer_ << "s, retreating to save gun"
                              << std::endl;
                }
            }

        // ---- 听声扑人：优先级最高，直接压过常规驻守/进攻目标 ----
            // 听到下包（CT 方）或拆包（T 方）的声音时，立刻转向发声者，
            // 不再按教练计划守点/推进，避免"听见了却站着不动"。
            if (heardSound && sm.who && !ai.saveGun) {
                destX = sm.x;
                destY = sm.y;
                hasDest = true;
                destIsObjective = true;
            }

            // ---- C4 掉落：回收 / 蹲守（优先级仅次于听声扑人）----
            if (!hasDest && mode_ == MatchMode::BombDefusal && !bombPlanted_ && bombDropped_) {
                if (bot.team == Team::T) {
                    // T：离掉落点最近的 N 个 BOT 去取回 C4（其余继续进攻）
                    const auto it = std::find(recoverers.begin(), recoverers.end(), bot.id);
                    if (it != recoverers.end()) {
                        destX = bombDropX_;
                        destY = bombDropY_;
                        hasDest = true;
                        destIsObjective = true;
                    }
                } else if (bombIntel_) {
                    // CT：看到掉落 C4 → 环形安全站位蹲守（#16 使用 BombSafePoint 防止点落墙体内部）
                    static const float kGuardRing[8] = { 0.0f, 0.79f, 1.57f, 2.36f,
                                                         3.14f, 3.93f, 4.71f, 5.50f };
                    const float ang = kGuardRing[i % 8];
                    destX = bombIntelX_ + std::cos(ang) * Tuning::BombGuardRing;
                    destY = bombIntelY_ + std::sin(ang) * Tuning::BombGuardRing;
                    BombSafePoint(pathFinder_, bombIntelX_, bombIntelY_, ang, Tuning::BombGuardRing, destX, destY);
                    hasDest = true;
                    destIsObjective = true;   // 蹲守是任务，断后位也去
                }
            }

            if (!hasDest && mode_ == MatchMode::BombDefusal) {
                if (bot.team == Team::T) {
                    if (!bombPlanted_) {
                        // 按分队指令进攻指定包点（保证 A/B 都有人去）
                        // 目标唯一真源：ai.hasPlanHold（教练计划与小队轮转都经 SetBotGoal 写入）
                        if (ai.hasPlanHold) {
                            destX = ai.planHoldX;
                            destY = ai.planHoldY;
                            hasDest = true;
                            destIsObjective = true;
                            softHold = true;
                        } else {
                            const auto& sites = world_->GetBombSites();
                            float bestD2 = 1e18f;
                            for (const auto& s : sites) {
                                const float dx = s.cx - bot.x, dy = s.cy - bot.y;
                                const float d2 = dx * dx + dy * dy;
                                if (d2 < bestD2) { bestD2 = d2; destX = s.cx; destY = s.cy; hasDest = true; }
                            }
                            destIsObjective = hasDest;
                        }
                    } else {
                        // 已下包：围绕包点环形站位守包，优先筛选能直接看住炸弹的防偷拆点（#16）
                        static const float kRing[8] = { 0.0f, 0.79f, 1.57f, 2.36f,
                                                        3.14f, 3.93f, 4.71f, 5.50f };
                        const float ang = kRing[i % 8];
                        destX = bombX_ + std::cos(ang) * Tuning::BombHoldRing;
                        destY = bombY_ + std::sin(ang) * Tuning::BombHoldRing;
                        BombSafePoint(pathFinder_, bombX_, bombY_, ang, Tuning::BombHoldRing, destX, destY);
                        if (!visibility_.HasLineOfSight(destX, destY, bombX_, bombY_)) {
                            for (int tryOff = 0; tryOff < 8; ++tryOff) {
                                const float candAng = kRing[(i + tryOff) % 8];
                                float cx = bombX_ + std::cos(candAng) * Tuning::BombHoldRing;
                                float cy = bombY_ + std::sin(candAng) * Tuning::BombHoldRing;
                                if (BombSafePoint(pathFinder_, bombX_, bombY_, candAng, Tuning::BombHoldRing, cx, cy) &&
                                    visibility_.HasLineOfSight(cx, cy, bombX_, bombY_)) {
                                    destX = cx; destY = cy;
                                    break;
                                }
                            }
                        }
                        // 外圈被遮挡时先收近找可见角度，进入撤离时段仍走原有外圈。
                        const bool closerHold = IsShortMatch() ? tactics_.closerHoldShort : tactics_.closerHoldStandard;
                        if (closerHold && bombTimer_ > Tuning::BombEvacSeconds &&
                            !visibility_.HasLineOfSight(destX, destY, bombX_, bombY_)) {
                            for (int j = 0; j < 16; ++j) {
                                const float a = kRing[(i + j) % 8];
                                const float radius = Tuning::BombHoldRing * (j < 8 ? .67f : .45f);
                                const float x = bombX_ + std::cos(a) * radius;
                                const float y = bombY_ + std::sin(a) * radius;
                                if (pathFinder_.IsWalkableWorld(x, y) &&
                                    visibility_.HasLineOfSight(x, y, bombX_, bombY_)) {
                                    destX = x;
                                    destY = y;
                                    break;
                                }
                            }
                        }
                        if (!visibleTarget && ai.lookAngle < -90.0f) {
                            ai.lookAngle = std::atan2(bombY_ - destY, bombX_ - destX);
                        }
                        hasDest = true;
                        destIsObjective = true;
                    }
                } else if (bombPlanted_) {
                    if (ai.saveGun) {
                        // P3-savegun: retreat to the CT spawn and hold an angle
                        // on the bomb instead of feeding the retake.
                        const auto point = ai.saveGunPoint.value_or(Vec2{bot.x, bot.y});
                        destX = point.x;
                        destY = point.y;
                        hasDest = true;
                        destIsObjective = true;
                        if (!visibleTarget && ai.lookAngle < -90.f)
                            ai.lookAngle = std::atan2(bombY_ - point.y, bombX_ - point.x);
                    } else {
                    // 下包后：拆包手去炸弹；掩护手去拆包手附近架枪；其他人去清
                    // 包点附近的情报，没有情报就在炸弹外围架枪，不再全员堆在炸弹上。
                    // P0-3：拆包手 + 架枪手双人组——掩护手站在炸弹与最近敌情方向
                    // 之间（DefuseCoverDist 处），既架住入口，又能在拆包手被打断
                    // 时一步上前接替（220px 拆包近点统计内）。
                    const ActorId defuser = frameDefuserId;
                    const ActorId cover = frameCoverId;
                    if (defuser == bot.id) {
                        destX = bombX_;
                        destY = bombY_;
                    } else if (cover == bot.id) {
                        const EnemyContact* c = FindNearestContact(Team::CT, bombX_, bombY_);
                        float coverAng = 0.0f;
                        if (c) {
                            coverAng = std::atan2(c->y - bombY_, c->x - bombX_);
                        } else {
                            // 无敌情：按序号散开，避免多局同点。
                            static const float kCoverAng[8] = {
                                0.0f, 0.79f, 1.57f, 2.36f, 3.14f, 3.93f, 4.71f, 5.50f
                            };
                            coverAng = kCoverAng[i % 8];
                        }
                        destX = bombX_ + std::cos(coverAng) * Tuning::DefuseCoverDist;
                        destY = bombY_ + std::sin(coverAng) * Tuning::DefuseCoverDist;
                        BombSafePoint(pathFinder_, bombX_, bombY_, coverAng, Tuning::DefuseCoverDist, destX, destY);
                        // 架枪朝向：无可见目标时原地扫视以威胁方向为中心。
                        if (!visibleTarget) ai.lookAngle = coverAng;
                    } else {
                        const EnemyContact* c = FindNearestContact(Team::CT, bombX_, bombY_);
                        const float cdx = c ? (c->x - bombX_) : 0.0f;
                        const float cdy = c ? (c->y - bombY_) : 0.0f;
                        if (c && cdx * cdx + cdy * cdy < 520.0f * 520.0f) {
                            static const float kApproach[8] = {
                                0.0f, 0.79f, 1.57f, 2.36f, 3.14f, 3.93f, 4.71f, 5.50f
                            };
                            const float ang = kApproach[i % 8];
                            destX = c->x + std::cos(ang) * 68.0f;
                            destY = c->y + std::sin(ang) * 68.0f;
                        } else {
                            static const float kCover[8] = {
                                0.0f, 0.79f, 1.57f, 2.36f, 3.14f, 3.93f, 4.71f, 5.50f
                            };
                            const float ang = kCover[i % 8];
                            destX = bombX_ + std::cos(ang) * Tuning::DefuseCoverRing;
                            destY = bombY_ + std::sin(ang) * Tuning::DefuseCoverRing;
                        }
                    }
                    hasDest = true;
                    destIsObjective = true;
                    }
                } else if (ai.hasPlanHold) {
                    // 未下包：各守 A / B / 中路（目标唯一真源）
                    destX = ai.planHoldX;
                    destY = ai.planHoldY;
                    hasDest = true;
                    destIsObjective = true;
                    softHold = true;
                }
            }

            // ---- 听觉反应：近处枪声 / 敌人换弹 → 摸过去 ----
            // 只顶掉「去驻守点」这类软目标；C4 回收、守包、拆包等硬目标不动。
            // 断后位不追（守自己的角度），下包后也不再离开包点。
            if (heardPush && (!hasDest || softHold)) {
                if (pushShot) {
                    destX = hearShot.x;
                    destY = hearShot.y;
                } else {
                    destX = hearReload.x;
                    destY = hearReload.y;
                }
                hasDest = true;
                destIsObjective = true;   // 已主动接战，断后位不再撤销
                if (ai.reactionLogCooldown <= 0.0f) {
                    ai.reactionLogCooldown = 2.0f;
                    std::cout << "[Bot] #" << i
                              << (pushShot ? " 听到枪声" : " 听到换弹")
                              << " → 前压声源" << std::endl;
                }
            }

            // 无任务目标时：优先去核实团队情报点，其次才追可见敌人
            if (!hasDest && intel) {
                destX = intel->x;
                destY = intel->y;
                hasDest = true;
            }
            if (!hasDest && target) {
                destX = target->x;
                destY = target->y;
                hasDest = true;
            }

            // ---- 搜点：无目标、非断后、回合前 40s → 去最近的未搜区域 ----
            // 搜点主要给进攻方（推点途中清角落）；CT 守点乱跑会把包点让出来
            const bool canSearch = bot.team == Team::T && ai.holdStyle == 0 &&
                !target && order.role != BotRole::Anchor &&
                GetRoundElapsed() > 12.0f &&
                GetRoundElapsed() < Tuning::ai::SearchWindowSec &&
                (!hasDest || (softHold && order.canRotate));
            if (canSearch) {
                float bx = 0.0f, by = 0.0f;
                bool haveSearchDest = false;

                // 已经在搜某个区域：继续朝它走（不要每帧换目标，否则永远到不了）
                if (!ai.searchArea.empty() && AreaCenterByName(ai.searchArea, bx, by)) {
                    const float dx = bx - bot.x, dy = by - bot.y;
                    if (dx * dx + dy * dy >
                        Tuning::ai::SearchAreaRadius * Tuning::ai::SearchAreaRadius) {
                        haveSearchDest = true;
                    }
                } else {
                    ai.searchArea.clear();
                }

                if (!haveSearchDest) {
                    const int ti = (bot.team == Team::T) ? 0 : 1;
                    auto& book = areaSearchedAt_[ti];
                    const AreaControlMap& ac = AreaControl(bot.team);
                    float bestScore = Tuning::ai::SearchMaxDetour * Tuning::ai::SearchMaxDetour;
                    std::string bestArea;
                    // PIX-61：优先从 AreaControlMap::GetSuspectAreas() 中挑最近的高危/未知排点目标
                    for (int aIdx : ac.GetSuspectAreas(16)) {
                        const AreaBelief* ab = ac.Area(aIdx);
                        if (!ab) continue;
                        auto it = book.find(ab->name);
                        if (it != book.end() && GetRoundElapsed() - it->second < 5.0f) continue;
                        const float dx = ab->cx - bot.x, dy = ab->cy - bot.y;
                        float score = dx * dx + dy * dy;
                        if (ab->status == AreaStatus::EnemyHeld || ab->status == AreaStatus::Contested) {
                            score *= 0.25f;
                        }
                        if (score < bestScore) {
                            bestScore = score;
                            bestArea = ab->name;
                            bx = ab->cx;
                            by = ab->cy;
                        }
                    }
                    if (!bestArea.empty()) {
                        if (ai.searchArea != bestArea && ai.reactionLogCooldown <= 0.0f) {
                            ai.reactionLogCooldown = 2.0f;
                            std::cout << "[Bot] #" << i << " 搜点 -> " << bestArea << std::endl;
                        }
                        ai.searchArea = bestArea;
                        ai.searchTimer = 0.0f;
                        haveSearchDest = true;
                    }
                }

                if (haveSearchDest) {
                    destX = bx;
                    destY = by;
                    hasDest = true;
                    softHold = true;             // 听到交战/下包声可随时中断搜点
                }
            }

            // #8 安全窗口顺路拾取地面高价值主武器（如无主枪或持廉价 SMG 时捡步枪/狙）或 CT 缺失的拆包钳
            if (!target && !immediateThreat && !exposedToEnemies && (!hasDest || softHold) && !drops_.empty()) {
                const int curPrice = (bot.weapons[0] != WeaponId::None) ? WeaponDB::Get(bot.weapons[0]).price : 0;
                const bool needKit = (bot.team == Team::CT && !bot.hasDefuseKit);
                float bestDropDist = 300.0f;
                int bestDropIdx = -1;
                for (size_t di = 0; di < drops_.size(); ++di) {
                    const auto& d = drops_[di];
                    if (d.pickupDelay > 0.0f) continue;
                    const bool isUsefulKit = (needKit && d.defuseKit);
                    bool isBetterGun = false;
                    if (d.id != WeaponId::None && !d.isGrenade) {
                        const WeaponDef& dd = WeaponDB::Get(d.id);
                        if (dd.slot == WeaponSlotKind::Primary) {
                            if (bot.weapons[0] == WeaponId::None) isBetterGun = true;
                            else if (curPrice < 2500 && dd.price >= 2700) isBetterGun = true;
                        }
                    }
                    if (!isUsefulKit && !isBetterGun) continue;
                    const float distD = std::hypot(d.x - bot.x, d.y - bot.y);
                    if (distD < bestDropDist && visibility_.HasLineOfSight(bot.x, bot.y, d.x, d.y)) {
                        bestDropDist = distD;
                        bestDropIdx = static_cast<int>(di);
                    }
                }
                if (bestDropIdx >= 0) {
                    const auto& d = drops_[static_cast<size_t>(bestDropIdx)];
                    destX = d.x;
                    destY = d.y;
                    hasDest = true;
                    softHold = true;
                    if (bestDropDist <= Tuning::ManualPickupRadius &&
                        !(d.defuseKit && bot.hasDefuseKit)) {
                        TryPickupDropsFor(bot.id, /*manual=*/true);
                    }
                }
            }

            // 黑名单过滤（#9）：连续 3 次脱困失败的目标暂时跳过，避免重蹈卡墙死循环
            if (hasDest && ai.blacklistTimer > 0.0f &&
                std::hypot(destX - ai.blacklistGoalX, destY - ai.blacklistGoalY) < 48.0f) {
                hasDest = false;
            }

            // 巡逻兜底：无任务、无情报、无可见敌人时游走，避免原地发呆
            // 突破/支援位朝「敌方出生点质心」推进（与地图朝向无关），断后位就近游走
            if (!hasDest) {
                // 爆破图有固定防守/进攻位：在其附近小范围活动，避免跑离岗位
                const bool holdPost = (mode_ == MatchMode::BombDefusal && ai.hasPlanHold);
                const bool pushToEnemy = (order.role != BotRole::Anchor);
                float ecx = 0.0f, ecy = 0.0f;
                const bool hasEnemyCentroid =
                    !holdPost && pushToEnemy && EnemySpawnCentroid(bot.team, ecx, ecy);

                // 巡逻/驻守目标要「缓存一段时间」再重选。
                // 之前每帧都用 rng 重掷一个 ±90px 的目标，BOT 会一直在原地小幅抖动。
                if (ai.wanderTimer > 0.0f) {
                    destX = ai.wanderX;
                    destY = ai.wanderY;
                    hasDest = true;
                } else {
                    for (int t = 0; t < 12; ++t) {
                        float rx = 0.0f, ry = 0.0f;
                        if (holdPost) {
                            const int span = static_cast<int>(Tuning::PatrolHoldSpread) * 2 + 1;
                            rx = ai.planHoldX + static_cast<float>(rng_() % span) - Tuning::PatrolHoldSpread;
                            ry = ai.planHoldY + static_cast<float>(rng_() % span) - Tuning::PatrolHoldSpread;
                        } else if (hasEnemyCentroid) {
                            rx = ecx + static_cast<float>(rng_() % 521) * 2.0f - 520.0f;
                            ry = ecy + static_cast<float>(rng_() % 521) * 2.0f - 520.0f;
                        } else {
                            rx = bot.x + static_cast<float>(rng_() % 601) * 2.0f - 600.0f;
                            ry = bot.y + static_cast<float>(rng_() % 601) * 2.0f - 600.0f;
                        }
                        if (pathFinder_.IsWalkableWorld(rx, ry)) {
                            ai.wanderX = rx;
                            ai.wanderY = ry;
                            ai.wanderTimer = 3.0f;   // 3 秒后换个位置
                            destX = rx;
                            destY = ry;
                            hasDest = true;
                            break;
                        }
                    }
                }
            }

            // 断后位不主动远距离追击：没有任务目标时守在原地
            if (!destIsObjective && order.role == BotRole::Anchor &&
                engageDist > Tuning::AnchorHoldRange * aggr) {
                hasDest = false;
            }

            // P0-1 引信撤离：引信将尽时，仍在爆炸半径内的 T 必须撤出。
            // 优先级高于一切移动目标（包括听拆包声扑人、追可见敌人）：
            // 炸弹爆炸即判 T 赢回合，人活着才有意义；已在环上（半径外）的
            // 架枪位不受影响，继续架枪；撤离只改移动目标，不改瞄准/开火。
            if (mode_ == MatchMode::BombDefusal && bombPlanted_ && bot.team == Team::T &&
                bombTimer_ <= Tuning::BombEvacSeconds) {
                const float edx = bot.x - bombX_;
                const float edy = bot.y - bombY_;
                if (edx * edx + edy * edy < Tuning::BombHoldRing * Tuning::BombHoldRing) {
                    const float away = std::atan2(edy, edx);
                    float ex = bombX_ + std::cos(away) * Tuning::BombHoldRing;
                    float ey = bombY_ + std::sin(away) * Tuning::BombHoldRing;
                    BombSafePoint(pathFinder_, bombX_, bombY_, away, Tuning::BombHoldRing, ex, ey);
                    destX = ex;
                    destY = ey;
                    hasDest = true;
                    destIsObjective = true;
                    softHold = false;
                }
            }

            if (hasDest) {
                // 只要手持步枪/狙击且已进入中远距离可见直视对枪状态，除紧急逃炸/强拆外一律停步急停精准对枪
                const auto& wDef = bot.CurrentWeapon();
                const bool mustKeepRunning =
                    (mode_ == MatchMode::BombDefusal && bombPlanted_ &&
                     ((bot.team == Team::CT && bombTimer_ <= Tuning::DefuseForceWindow) ||
                      (bot.team == Team::T && bombTimer_ <= Tuning::BombEvacSeconds)));
                const bool fightInPlace = canSee && target && !mustKeepRunning &&
                                          engageDist > 150.0f &&
                                          (wDef.cls == WeaponClass::Rifle || wDef.cls == WeaponClass::Sniper) &&
                                          ai.sniperPeekBackTimer <= 0.0f;
                if (!fightInPlace) {
                    // #5 长途奔波且确定安全未暴露、未潜行时切刀提速（接近终点 <560px 或遇敌/异动立即切回主武器）
                    const float remainGoal = std::hypot(destX - bot.x, destY - bot.y);
                    const bool dangerNear = (target != nullptr) || exposedToEnemies || bStep || bShot;
                    if (!bot.reloading && !ai.defusing) {
                        if (!dangerNear && !bot.stealth && remainGoal > 750.0f && bot.weaponSlot != 2) {
                            SwitchWeaponSlotFor(bot.id, 2);
                        } else if (bot.weaponSlot == 2 && (dangerNear || remainGoal < 560.0f)) {
                            for (int slot = 0; slot < 2; ++slot) {
                                if (bot.weapons[slot] != WeaponId::None &&
                                    (bot.ammoSlot[slot] > 0 || bot.reserveSlot[slot] > 0)) {
                                    SwitchWeaponSlotFor(bot.id, slot);
                                    break;
                                }
                            }
                        }
                    }
                    // 有明确目的地时一律走 A* 寻路（含拐角转向/卡墙脱困）。
                    if (FollowPathTo(bot, ai, destX, destY, dt)) {
                        pathTookMove = true;   // 本帧移动已由寻路接管
                    }
                }
            }

            // 搜点确认：到达未搜区域并停留 SearchConfirmSec 才算"查过"。
            // 注意：无目标的分支下面会 continue，所以确认逻辑必须放在这之前。
            if (!ai.searchArea.empty() && !target) {
                float ax = 0.0f, ay = 0.0f;
                if (AreaCenterByName(ai.searchArea, ax, ay)) {
                    const float dx = ax - bot.x, dy = ay - bot.y;
                    if (dx * dx + dy * dy <
                        Tuning::ai::SearchAreaRadius * Tuning::ai::SearchAreaRadius) {
                        ai.searchTimer += dt;
                        if (ai.searchTimer >= Tuning::ai::SearchConfirmSec) {
                            const int ti = (bot.team == Team::T) ? 0 : 1;
                            areaSearchedAt_[ti][ai.searchArea] = GetRoundElapsed();
                            ++counters_.searchVisits;
                            ai.searchArea.clear();
                            ai.searchTimer = 0.0f;
                        }
                    } else {
                        ai.searchTimer = 0.0f;
                    }
                } else {
                    ai.searchArea.clear();
                    ai.searchTimer = 0.0f;
                }
            }

            // 没有目标 → 本帧不开火，移动已处理完
            if (!target) {
                if (!pathTookMove) bot.vx = bot.vy = 0.0f;
                continue;
            }
        }

        // ---- 决策树姿态推导 ----
        const WeaponDef& def = bot.CurrentWeapon();
        const SquadOrder& ord = actorSquad_[i];

        const float hpFrac = (bot.maxHealth > 0)
            ? static_cast<float>(bot.health) / static_cast<float>(bot.maxHealth)
            : 1.0f;

        const bool mustRetreat = bot.flashTimer > 0.0f ||
                                 hpFrac * 100.0f < Tuning::RetreatHealth ||
                                 (bot.weaponSlot < 2 && bot.ammo <= 0);

        BotStance stance = BotStance::Defensive;
        if (mustRetreat) {
            stance = BotStance::Retreat;
        } else if (ord.role == BotRole::Anchor ||
                   GetCoachPlan(bot.team).tempo == Tempo::Slow) {
            stance = BotStance::Defensive;
        } else if (ord.role == BotRole::Entry ||
                   engageDist < Tuning::CloseCombatRange * 0.6f * aggr) {
            stance = BotStance::Aggressive;
        } else if (ai.hasPlanHold && engageDist > def.range) {
            stance = BotStance::MoveToCover;
        }
        ai.stance = stance;

        // 机动偏好：决定交火时是侧拉、后撤还是保持
        BotManeuver maneuver = BotManeuver::None;
        if (stance == BotStance::Retreat) {
            maneuver = BotManeuver::BackOff;
        } else if (stance == BotStance::Aggressive || stance == BotStance::Defensive) {
            maneuver = BotManeuver::Strafe;
        }
        ai.maneuver = maneuver;

        // ---- 交火机动：只在「没有寻路接管本帧」时生效 ----
        // 之前这里由执行器用写死的几何关系（理想距离 80 / 斜向退 30）算位移，
        // 完全不看墙和地图。现在改为「沿可行方向小步机动 + 碰撞检测」，
        // 有明确目的地时优先让 A* 寻路接管。
        const int botDiff = std::clamp(ai.difficulty, 0, 3);
        const ActorId targetId = target ? ActorIdOf(*target) : kInvalidActorId;
        const float exposureDelay = target ? perception.reaction * ai.personality.reactionMul *
                                                 .5f * (1 - QueryBodyVisibility(bot, *target).fraction)
                                           : 0;
        const bool reactionReady = target && ai.Ready(targetId, clockSec_ - exposureDelay);
        const bool holdForCounterStrafe = (def.cls == WeaponClass::Rifle || def.cls == WeaponClass::Sniper) &&
                                          canSee && target && reactionReady && !mustRetreat &&
                                          stance != BotStance::Retreat && engageDist > 150.0f &&
                                          !bot.reloading && bot.ammo > 0 && bot.shootCooldown <= 0.16f;

        if (!pathTookMove && !holdForCounterStrafe) {
            const int   slot = bot.weaponSlot;
            const bool  meleeSlot = (slot == 2);
            const float meleeReach = Tuning::ai::MeleeReachBase +
                                     bot.size * Tuning::ai::MeleeReachPerSize;
            // 近战要贴脸，远程要拉开；退枪角色则主动后撤
            const float idealDist = meleeSlot ? meleeReach * 0.6f
                                              : (def.range * 0.55f);
            float mvx = 0.0f, mvy = 0.0f;

            const float pdx = aimX - bot.x;
            const float pdy = aimY - bot.y;
            const float pd  = std::max(1.0f, std::sqrt(pdx * pdx + pdy * pdy));
            const float nx  = pdx / pd;
            const float ny  = pdy / pd;

            ai.moveLatchTimer  = std::max(0.0f, ai.moveLatchTimer - dt);
            ai.strafeSideTimer = std::max(0.0f, ai.strafeSideTimer - dt);

            if (maneuver == BotManeuver::BackOff) {
                // 撤退：沿远离方向走，速度略高于常规
                if (pd < idealDist * 1.6f) { mvx = -nx; mvy = -ny; }
                ai.moveLatch = -1;
                ai.moveLatchTimer = Tuning::ai::StrafeDirLatch;
            } else if (maneuver == BotManeuver::Strafe) {
                // 距离调节带滞回：进入"前进/后退"后至少保持 StrafeDirLatch 秒，
                // 避免距离在阈值附近抖动导致前后前后来回走。
                int wanted = 0;
                if (pd > idealDist + Tuning::ai::StrafeForwardGap)      wanted = +1;
                else if (pd < idealDist - Tuning::ai::StrafeBackGap)    wanted = -1;

                if (wanted != 0) {
                    if (ai.moveLatch == 0 || ai.moveLatchTimer <= 0.0f) {
                        ai.moveLatch      = wanted;
                        ai.moveLatchTimer = Tuning::ai::StrafeDirLatch;
                    }
                    mvx = nx * static_cast<float>(ai.moveLatch);
                    mvy = ny * static_cast<float>(ai.moveLatch);
                } else {
                    // 距离合适：侧向拉枪，方向锁定一段时间再考虑换边
                    ai.moveLatch = 0;
                    if (ai.strafeSideTimer <= 0.0f) {
                        ai.strafeSide      = -ai.strafeSide;
                        ai.strafeSideTimer = Tuning::ai::StrafeDirHold;
                    }
                    mvx = -ny * ai.strafeSide;
                    mvy =  nx * ai.strafeSide;
                }
            }

            if (mvx != 0.0f || mvy != 0.0f) {
                const float speedLimit = Tuning::BotSpeed(bot.stealth) * def.moveSpeedMul * (ai.scoped ? 0.52f : 1.0f);
                float vx = mvx * speedLimit;
                float vy = mvy * speedLimit;

                const float probe = std::max(24.0f, speedLimit * dt * 4.0f);
                auto blockedAt = [&](float dx, float dy) {
                    return !ActorFitsTerrain(bot.x + dx * probe, bot.y + dy * probe, bot.size, bot.collisionAngle);
                };

                if (blockedAt(mvx, mvy)) {
                    // 1) 反侧；2) 沿墙滑动（±45°/±90°）；3) 短程寻路绕行；4) 才停下
                    bool solved = false;
                    if (maneuver == BotManeuver::Strafe) {
                        const float altX = ny * ai.strafeSide;
                        const float altY = -nx * ai.strafeSide;
                        if (!blockedAt(altX, altY)) {
                            vx = altX * speedLimit; vy = altY * speedLimit;
                            ai.strafeSide = -ai.strafeSide;
                            ai.strafeSideTimer = Tuning::ai::StrafeDirHold;
                            solved = true;
                        }
                    }
                    if (!solved) {
                        const float baseAng = std::atan2(mvy, mvx);
                        static const float kOffsets[4] = {0.7854f, -0.7854f, 1.5708f, -1.5708f};
                        for (int k = 0; k < Tuning::ai::StrafeSlideAngles && !solved; ++k) {
                            const float ang = baseAng + kOffsets[k];
                            const float cx = std::cos(ang), cy = std::sin(ang);
                            if (!blockedAt(cx, cy)) {
                                vx = cx * speedLimit; vy = cy * speedLimit;
                                solved = true;
                            }
                        }
                    }
                    if (!solved) {
                        // 贴墙时用一次短程寻路绕开（交火中也允许，代价是一次 A*）
                        const float flankAng = std::atan2(mvy, mvx) + 1.5708f;
                        const float fx = bot.x + std::cos(flankAng) * 140.0f;
                        const float fy = bot.y + std::sin(flankAng) * 140.0f;
                        if (ActorFitsTerrain(fx, fy, bot.size, bot.collisionAngle) && FollowPathTo(bot, ai, fx, fy, dt)) {
                            solved = true;
                            pathTookMove = true;   // 位移已由寻路完成
                            vx = 0.0f; vy = 0.0f;
                        }
                    }
                    if (!solved) { vx = 0.0f; vy = 0.0f; }
                }

                // 局部避障（避免与队友叠在一起）
                if (vx != 0.0f || vy != 0.0f) {
                    float sepX = 0.0f, sepY = 0.0f;
                    AccumulateSeparation(bot, sepX, sepY);
                    ApplyAvoidance(vx, vy, sepX, sepY);
                    const float speed = std::hypot(vx, vy);
                    if (speed > .001f) {
                        vx *= speedLimit / speed;
                        vy *= speedLimit / speed;
                    }
                }
                bot.vx = vx;
                bot.vy = vy;
            } else {
                bot.vx = 0.0f;
                bot.vy = 0.0f;
            }

            ai.prevLatch = ai.moveLatch;
        }

        // 提前决策理想瞄准点（Head vs Body + AimSettle 收敛）与交战朝向
        // 实时可见敌人始终由追踪瞄准主导，不再被 lastHitTimer 锁死到 2s 前的中弹点
        float aimRatioTolRad = Tuning::BotAimToleranceByDiffDeg[botDiff] * (Tuning::Pi / 180.0f);
        if (canSee && target && ai.flashDodgeTimer <= 0.0f) {
            const auto exposed = QueryBodyVisibility(bot, *target);
            Vec2 finalAim{aimX, aimY};
            const bool canHeadshotWeapon = (WeaponDB::GetHeadshotStats(def.id) != nullptr) &&
                                            def.cls != WeaponClass::Shotgun &&
                                            def.cls != WeaponClass::Sniper;
            bool preferHead = false;
            if (botDebug_.aimMode == BotAimMode::Head) {
                preferHead = true;
            } else if (botDebug_.aimMode == BotAimMode::Body) {
                preferHead = false;
            } else if (canHeadshotWeapon && target->health >= 45 &&
                       bot.fireStates[bot.weaponSlot].shot < 2) {
                // 仅前 2 发点射按难度与性格倾向瞄头，连发扫射自然压向躯干，避免全员锁头（爆头率贴近真实 CS2）
                const float hsChance = std::clamp(
                    Tuning::BotHeadAimChance[botDiff] * 0.65f + ai.personality.headBias,
                    0.05f, 0.72f);
                const std::uint32_t hHash = static_cast<std::uint32_t>(targetId * 2654435761u) ^
                                            static_cast<std::uint32_t>(bot.id * 40503u);
                preferHead = (static_cast<float>(hHash % 1000u) / 1000.0f) < hsChance;
            }
            if (preferHead && exposed.headAim) {
                finalAim = *exposed.headAim;
            } else if (!preferHead && exposed.bodyAim) {
                finalAim = *exposed.bodyAim;
            }
            aimX = finalAim.x;
            aimY = finalAim.y;

            const float compensation[] = {.28f, .50f, .75f, .92f};
            const float kick = bot.RecoilAngle();
            const float amount = compensation[botDiff];
            // AimSettle 未完成时准心存在收束过程；开镜状态大幅降低晃动幅度
            const float settleReq = std::max(0.05f, perception.settle);
            const float settleLeft = std::clamp(1.0f - ai.settleTimer / settleReq, 0.0f, 1.0f);
            const float wobble = (ai.scoped ? 0.15f : ((1.0f - amount) + settleLeft * 0.8f)) *
                                 Tuning::BotScanAmplitudeRad;
            const float desired = std::atan2(aimY - bot.y, aimX - bot.x) - kick * amount +
                                  std::sin(ai.scanPhase * 2.2f) * wobble;
            float delta = desired - bot.aimAngle;
            while (delta > 3.14159265f)
                delta -= 6.28318531f;
            while (delta < -3.14159265f)
                delta += 6.28318531f;
            const float maxTurn = Tuning::BotTurnRateByDiff[botDiff] * ai.personality.turnRateMul * dt;
            bot.aimAngle += std::clamp(delta, -maxTurn, maxTurn);
        }

        // ---- 物理急停（Counter-Strafe）：中远距离步枪/狙击手先刹车降速，再扣动扳机 ----
        float shootCooldownMul = 1.0f;
        bool shouldShoot = reactionReady && canSee && !bot.reloading && bot.ammo > 0 &&
                           ai.nadeThrowLockTimer <= 0.0f && ai.flashDodgeTimer <= 0.0f;

        if (shouldShoot && target && !pathTookMove && engageDist > 150.0f &&
            (def.cls == WeaponClass::Rifle || def.cls == WeaponClass::Sniper)) {
            const float maxSpd = std::max(1.0f, Tuning::PlayerBaseSpeed * def.moveSpeedMul);
            const float curSpd = std::hypot(bot.vx, bot.vy);
            if (curSpd / maxSpd > 0.34f) {
                const float decel = std::max(0.0f, 1.0f - 18.0f * dt);
                bot.vx *= decel;
                bot.vy *= decel;
                if (std::hypot(bot.vx, bot.vy) / maxSpd > 0.36f) {
                    shouldShoot = false;
                }
            } else {
                // 已停在低速急停窗内且距离足够：不再为了侧向微动破坏首发精度
                bot.vx *= 0.85f;
                bot.vy *= 0.85f;
            }
        }
        // 开镜延迟：刚开镜那一瞬间略停顿防瞬狙瞎打
        if (shouldShoot && def.cls == WeaponClass::Sniper && ai.scoped && ai.sniperScopeTimer > 0.0f) {
            shouldShoot = false;
        }

        // 位移：FollowPathTo 内部已经调用过 MoveWithCollision（含碰撞与卡墙脱困），
        // 这里只在「本帧未走寻路」时补一次，否则会一帧位移两次 → 速度翻倍。
        if (!pathTookMove) {
            MoveWithCollision(bot, dt);
        }

        // ---- 射击纪律（移除 1.8x 人为射速削弱，按距离/性格控制点射与连发 + 枪口角度门控）----
        if (bot.reloading || bot.ammo <= 0) {
            shouldShoot = false;
        } else if (engageDist > def.range * 0.8f) {
            shootCooldownMul = 2.0f;
        } else if (engageDist < 180.0f) {
            shootCooldownMul = 1.0f;
        } else {
            const float tapBias = std::clamp(1.25f - ai.personality.aggression, 0.0f, 1.0f);
            shootCooldownMul = (engageDist < 420.0f) ? (1.0f + 0.35f * tapBias)
                                                     : (1.35f + 0.35f * tapBias);
        }

        // 枪口未大致对准目标前不盲目开火（使用含后坐力偏移的 EffectiveAim，避免压枪越准越误触发停火）
        if (shouldShoot && target && def.cls != WeaponClass::Melee) {
            const float targetAng = std::atan2(aimY - bot.y, aimX - bot.x);
            const float aimErr = std::abs(std::remainder(targetAng - bot.EffectiveAim(), 6.28318531f));
            const float tol = (def.cls == WeaponClass::Sniper) ? std::max(aimRatioTolRad, 0.08f) : aimRatioTolRad;
            if (aimErr > tol) shouldShoot = false;
        }

        // 撤退/借掩体途中，除非目标贴脸（<100px）否则不开火
        if ((stance == BotStance::Retreat || stance == BotStance::MoveToCover) &&
            engageDist > 100.0f) {
            shouldShoot = false;
        }
        // 近战只在触及范围内出手（按体型算，不再用固定 25px 留出死区）
        const float meleeReachNow = Tuning::ai::MeleeReachBase +
                                    bot.size * Tuning::ai::MeleeReachPerSize;
        if (bot.weaponSlot >= 2 && engageDist > meleeReachNow) shouldShoot = false;

        // 站姿=被动：只打贴脸，不主动拉远枪线
        if (ai.holdStyle == 3 && engageDist > 500.0f) shouldShoot = false;

        // 枪械 / 霰弹（必须真实可见才开火，换弹中不开火；shootCooldown 已在循环顶部每帧自然推进）
        if (target && shouldShoot && canSee && !bot.reloading &&
            def.cls != WeaponClass::Melee && def.cls != WeaponClass::Grenade) {
            if (bot.shootCooldown <= 0.0f) {
                if (engageDist < def.range + 400.0f) {
                    const float speedFraction = std::hypot(bot.vx, bot.vy) /
                                                std::max(1.0f, Tuning::PlayerBaseSpeed * def.moveSpeedMul);
                    const float scope = ai.scoped ? 1.0f : 0.0f;
                    const float spread =
                        Ballistics::Spread(def.id, speedFraction, scope, bot.BallisticInaccuracy(),
                                           bot.fireStates[bot.weaponSlot].shot);
                    std::uniform_real_distribution<float> spreadDist(-spread, spread);
                    bot.ApplyWeaponRecoil(scope);
                    const float aimBase = bot.EffectiveAim();
                    const int pellets = std::max(1, def.pellets);
                    for (int p = 0; p < pellets; ++p) {
                        FireBullet(bot.x, bot.y, aimBase + spreadDist(rng_), def,
                                   bot.id, bot.team);
                    }
                    bot.ammo--;
                    // 去除原本 1.8x 的全武器射速砍半惩罚，采用真实射速乘区
                    bot.shootCooldown = def.cooldown * shootCooldownMul;
                    bot.shootAnimTimer = 0.12f;
                    // 拉栓狙击枪开火后触发退避拉栓掩护窗口
                    if (def.cls == WeaponClass::Sniper && def.cooldown >= 0.9f) {
                        ai.sniperPeekBackTimer = std::min(def.cooldown * 0.65f, 0.75f);
                        ai.threatX = aimX;
                        ai.threatY = aimY;
                    }

                    // 枪声传播：附近敌人按武器类别/消音器得到不同半径
                    EmitSound(SoundEventType::Gunshot, bot.x, bot.y, bot.team,
                              bot.id, GunshotRadius(def));
                    {
                        SimEvent ev{};
                        ev.type = SimEventType::ShotFired;
                        ev.actorId = bot.id;
                        ev.weapon = def.id;
                        ev.x = bot.x;
                        ev.y = bot.y;
                        ev.dirX = std::cos(aimBase);
                        ev.dirY = std::sin(aimBase);
                        EmitSimEvent(std::move(ev));
                    }
                }
            }
        }
        // 近战
        else if (target && def.cls == WeaponClass::Melee && target->alive &&
                 reactionReady && engageDist < meleeReachNow &&
                 std::cos(std::atan2(target->y - bot.y, target->x - bot.x) - bot.aimAngle) >=
                     std::cos(Tuning::MeleeConeHalfAngleDeg * 3.14159265f / 180.0f) &&
                 visibility_.HasLineOfSight(bot.x, bot.y, target->x, target->y)) {
            if (bot.shootCooldown <= 0.0f) {
                Player* struck = DamageOwner(targetId);
                if (struck) {
                    const int prevHp = struck->health;
                    const bool armored = struck->armor > 0;
                    const bool killed = ApplyDamage(*struck, static_cast<int>(def.damage), WeaponDB::ArmorPen(def.id));
                    RecordDamage(*struck, bot.id, prevHp);
                    if (struck->IsHuman() && struck->health < prevHp) {
                        SimEvent dmg{};
                        dmg.type = SimEventType::DamageTaken;
                        dmg.targetId = struck->id;
                        dmg.actorId = bot.id;
                        dmg.dirX = bot.x - struck->x;
                        dmg.dirY = bot.y - struck->y;
                        dmg.amount = static_cast<float>(prevHp - struck->health);
                        dmg.flagA = armored;
                        dmg.flagB = false;
                        EmitSimEvent(std::move(dmg));
                    }
                    if (killed)
                        OnCombatantKilled(*struck, &bot, def.id);
                }
                bot.shootCooldown = def.cooldown * 1.5f * shootCooldownMul;
                bot.shootAnimTimer = 0.12f;
                EmitSound(SoundEventType::KnifeSwing, bot.x, bot.y, bot.team,
                          bot.id);
            }
        }

        // 决策 trace（dev-only）：只在决策变化时写一行，关闭时零开销
        TraceBotDecision(i, target);
    }

    // 死斗模式：BOT 阵亡后按独立重生计时器自动重生；团队模式由回合开始统一重生
    if (mode_ == MatchMode::DeathMatch) {
        for (size_t i = 0; i < actors_.size(); ++i) {
            auto& bot = actors_[i];
            if (bot.IsBot() && !bot.alive) {
                bot.respawnTimer = std::max(0.0f, bot.respawnTimer - dt);
                if (bot.respawnTimer <= 0.0f) {
                    ResetBotAi(i);
                    RespawnBOT(bot);
                }
            }
        }
    }
}

