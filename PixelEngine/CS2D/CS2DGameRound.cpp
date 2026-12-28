#include "CS2DSimulation.hpp"
#include <iostream>
#include <cmath>
#include <algorithm>
#include <random>

// ============================================================================
// 回合流程
// ============================================================================

void CS2DSimulation::UpdateRoundFlow(float dt) {
    if (mode_ == MatchMode::DeathMatch) return;   // 死斗无回合

    if (teams_.MatchOver()) {
        matchOverTimer_ += dt;
        return;
    }

    const RoundPhase before = round_.Phase();
    round_.Update(dt);
    const RoundPhase after = round_.Phase();

    // 结算结束 → 开新回合；中场换边结束 → 发出下半场首回合开始事件
    if (before == RoundPhase::Live && after == RoundPhase::Freeze) {
        BeginNewRound();
    } else if (before == RoundPhase::Halftime && after == RoundPhase::Freeze) {
        SimEvent ev{};
        ev.type = SimEventType::RoundEvent;
        ev.roundKind = RoundEventKind::RoundStart;
        ev.intParam = round_.RoundNumber();
        EmitSimEvent(std::move(ev));
        std::cout << "[CS2D] 中场换边结束，第 " << round_.RoundNumber() << " 回合开始 ("
                  << teams_.ScoreT() << ":" << teams_.ScoreCT() << ")" << std::endl;
    }
    // 时间不足提醒（每回合只发一次）
    if (round_.IsLive() && !round_.IsDecided()) {
        const float left = round_.PhaseRemaining();
        if (left <= 30.0f) {
            for (Team t : {Team::T, Team::CT}) {
                if (!CoachFor(t).timeLowFired) {
                    CoachFor(t).timeLowFired = true;
                    CoachOnEvent(t, CoachEventType::TimeLow);
                }
            }
        }
        // 赛点
        if (teams_.ScoreT() == teams_.ScoreToWin() - 1 || teams_.ScoreCT() == teams_.ScoreToWin() - 1) {
            for (Team t : {Team::T, Team::CT}) {
                if (!CoachFor(t).matchPointFired) {
                    CoachFor(t).matchPointFired = true;
                    CoachOnEvent(t, CoachEventType::MatchPoint);
                }
            }
        }
    }

    prevPhase_ = after;
}

void CS2DSimulation::BeginNewRound() {
    {
        SimEvent stopObj;
        stopObj.type = SimEventType::BombEvent;
        stopObj.bombKind = BombEventKind::StopAllObjectiveAudio;
        EmitSimEvent(std::move(stopObj));
    }
    if (teams_.MatchOver()) return;
    FinishTakeover();
    const bool halftime = teams_.CompletedRounds() == teams_.HalfRounds();
    const bool decider = IsShortMatch() && round_.RoundNumber() == TeamManager::kDeciderRound;
    if (halftime || decider) {
        economy_.Reset();
        for (auto& actor : actors_) {
            if (actor.IsActive()) actor.money = decider ? EconomyConfig::kDeciderMoney : economy_.StartMoney();
        }
    }
    if (halftime) {
        teams_.SwapSides();
        if (desiredPlayerTeam_ == Team::T || desiredPlayerTeam_ == Team::CT) {
            desiredPlayerTeam_ = TeamManager::Opponent(desiredPlayerTeam_);
        }
        for (auto& actor : actors_) {
            if (!actor.IsActive() || actor.team == Team::None) continue;
            actor.team = TeamManager::Opponent(actor.team);
            actor.spriteKey = actor.team == Team::CT ? 0 : 1;
        }
        for (Team t : {Team::T, Team::CT}) {
            auto& coach = CoachFor(t);
            const int generation = coach.gen;
            coach = {};
            coach.gen = generation;
        }
    }
    RespawnAllForRound(!halftime && !decider);
    SetupObjective();
    PrepareRound();

    if (halftime && round_.Config().halftimeDuration > 0.0f) {
        round_.EnterHalftime();
        SimEvent ev{};
        ev.type = SimEventType::RoundEvent;
        ev.roundKind = RoundEventKind::HalftimeStart;
        ev.intParam = round_.RoundNumber();
        EmitSimEvent(std::move(ev));
        std::cout << "[CS2D] 进入中场换边 (" << teams_.ScoreCT() << ":" << teams_.ScoreT()
                  << " -> " << teams_.ScoreT() << ":" << teams_.ScoreCT() << ")" << std::endl;
        return;
    }

    SimEvent ev{};
    ev.type = SimEventType::RoundEvent;
    ev.roundKind = RoundEventKind::RoundStart;
    ev.intParam = round_.RoundNumber();
    EmitSimEvent(std::move(ev));
    std::cout << "[CS2D] 第 " << round_.RoundNumber() << " 回合开始 ("
              << teams_.ScoreT() << ":" << teams_.ScoreCT() << ")" << std::endl;
}

void CS2DSimulation::TriggerHalftimePreview(int beforeScoreT, int beforeScoreCT) {
    if (mode_ == MatchMode::DeathMatch) return;
    teams_.Reset();
    if (IsShortMatch() && beforeScoreT + beforeScoreCT != teams_.HalfRounds()) {
        beforeScoreT = 3;
        beforeScoreCT = 1;
    }
    for (int i = 0; i < beforeScoreT; ++i) teams_.FinishRound(Team::T);
    for (int i = 0; i < beforeScoreCT; ++i) teams_.FinishRound(Team::CT);
    round_.SetRoundNumber(teams_.HalfRounds() + 1);
    BeginNewRound();
}

void CS2DSimulation::PrepareRound() {
    for (auto& a : actors_) a.tracking = {};
    contactsT_.clear();
    contactsCT_.clear();
    for (auto& intel : teamIntel_) intel.Reset();
    for (auto& ac : areaControl_) ac.Reset();
    areaVisScanTimer_ = 0.0f;
    rotateCheckTimer_ = 0.0f;
    CoachResetRound();
    AssignSquadRoles();
    RefreshSearchAreas();
    SnapshotRoundEconomy();
    if (mode_ == MatchMode::BombDefusal) CoachBeginRound();
    botBuyPending_ = mode_ != MatchMode::DeathMatch;
    if (IsDeathMatch()) {
        // The actors are now in the roster, so normal purchase checks can find them.
        for (auto& actor : actors_)
            if (actor.IsBot() && actor.alive) BotBuyLoadout(actor);
    }
    botBuyDoneT_   = false;
    botBuyDoneCT_  = false;
    botBuyTimer_   = (coachLlmEnabled_ && coachLlm_) ? 7.5f : 0.0f;
    if (coachLlmEnabled_ && coachLlm_ && mode_ == MatchMode::BombDefusal) {
        CoachOnEvent(Team::T, CoachEventType::RoundStart);
        CoachOnEvent(Team::CT, CoachEventType::RoundStart);
    }
    bombBeepTimer_ = 0.0f;
}

void CS2DSimulation::RespawnAllForRound(bool carryWeapons) {
    ++purchaseEpoch_;
    grenades_.clear();
    smokes_.clear();
    smokeBlasts_.clear();
    smokeBulletHoles_.clear();
    fires_.clear();
    decoys_.clear();
    teamTrade_[0] = {};
    teamTrade_[1] = {};
    observedEnemyWeapons_[0].clear();
    observedEnemyWeapons_[1].clear();
    molotovEscapeCooldown_[0] = 0.0f;
    molotovEscapeCooldown_[1] = 0.0f;
    earlySmokeCount_[0] = 0;
    earlySmokeCount_[1] = 0;
    defuseSmokeUsed_ = false;
    plantSmokeUsed_ = false;
    lineupCooldowns_.assign(tactics_.lineups.size(), 0.0f);
    for (auto& actor : actors_) {
        actor.fireStates = {};
        // A queued old-round equip must not play during the staged respawn.
        actor.switchSoundPending = false;
        actor.switchSoundWeapon = WeaponId::None;
        actor.scopeLevel = 0;
        actor.scopeEngagement = 0.0f;
        actor.scoped = false;
    }
    for (const auto& actor : actors_) {
        if (!actor.IsHuman()) continue;
        SimEvent sr;
        sr.type = SimEventType::ScopeReset;
        sr.actorId = actor.id;
        sr.scopeReason = Presentation::ScopeResetReason::RoundRestart;
        EmitSimEvent(std::move(sr));
    }
    bulletVisuals_.clear();
    nextBulletVisualId_ = 1;

    EnsureBotAi();
    std::vector<bool> survivedRound;
    survivedRound.reserve(actors_.size());
    for (auto& actor : actors_) {
        survivedRound.push_back(carryWeapons && actor.alive);
        if (actor.IsActive()) actor.alive = false;
    }
    for (size_t i = 0; i < actors_.size(); ++i) {
        auto& actor = actors_[i];
        if (!actor.IsActive()) continue;
        const bool survived = survivedRound[i];

        const WeaponId w0 = actor.weapons[0];
        const WeaponId w1 = actor.weapons[1];
        const WeaponId w3 = actor.weapons[3];
        const int nade = actor.grenadeCount;
        const int armor = actor.armor;
        const bool helmet = actor.helmet;

        const auto equipment = actor.equipment;
        const auto grenadeEquipment = actor.grenadeEquipment;
        const auto kitEquipment = actor.kitEquipment;
        const auto armorEquipment = actor.armorEquipment;
        const bool hadKit = actor.hasDefuseKit;
        const int activeGrenade = actor.grenadeSlot;
        std::array<WeaponId, Player::MAX_GRENADES> grenades;
        std::copy(std::begin(actor.grenades), std::end(actor.grenades), grenades.begin());

        if (actor.IsHuman()) {
            if (!TryPlaceAtSpawn(actor, actor.team, false)) continue;
            ResetFootstepStride(actor);
            actor.health = actor.maxHealth;
            actor.alive = true;
            actor.reloading = false;
            actor.reloadTimer = 0.0f;
            actor.deathTimer = 0.0f;
            actor.fireExposure = 0.0f;
            actor.grenadePurchases = {};
            actor.vx = actor.vy = 0.0f;
            actor.holdingC4 = false;
            actor.plantProgress = 0.0f;
            actor.flashTimer = 0.0f;
            actor.flashPeak = 0.0f;
            actor.defuseProgress = 0.0f;

            if (survived) {
                actor.weapons[0] = w0;
                actor.weapons[1] = w1;
                actor.weapons[2] = WeaponId::Knife;
                actor.weapons[3] = w3;
                actor.grenadeCount = nade;
                actor.armor = armor;
                actor.helmet = helmet;
                actor.weaponSlot = (w0 != WeaponId::None) ? 0 : 1;
            } else {
                actor.equipment = {};
                actor.grenadeEquipment = {};
                actor.armorEquipment.clear();
                actor.kitEquipment = {};
                actor.hasDefuseKit = false;
                actor.weapons[0] = WeaponId::None;
                actor.weapons[1] = LoadoutForTeam(actor.team).starting;
                actor.weapons[2] = WeaponId::Knife;
                actor.weapons[3] = WeaponId::None;
                for (int gi = 0; gi < Player::MAX_GRENADES; ++gi) actor.grenades[gi] = WeaponId::None;
                actor.grenadeCount = 0;
                actor.grenadeSlot = 0;
                actor.armor = 0;
                actor.helmet = false;
                actor.weaponSlot = 1;
            }

            for (int sl = 0; sl < 5; ++sl) {
                const WeaponId wid = actor.weapons[sl];
                if (wid == WeaponId::None) actor.ClearSlotWeapon(sl);
                else actor.SetSlotWeapon(sl, wid);
            }
            if (actor.weapons[actor.weaponSlot] == WeaponId::None) {
                actor.weaponSlot = (actor.weapons[0] != WeaponId::None) ? 0
                                 : (actor.weapons[1] != WeaponId::None) ? 1 : 2;
            }
            for (int slot = 0; slot < 5; ++slot)
                if (actor.weapons[slot] != WeaponId::None && !actor.equipment[slot].id) {
                    actor.equipment[slot].id = nextEquipmentId_++;
                    actor.equipment[slot].epoch = purchaseEpoch_;
                    actor.equipment[slot].skin = EquippedSkin(actor.id,actor.team,actor.weapons[slot]);
                }
            actor.LoadAmmoFromSlot();
            actor.reloading = false;
            actor.reloadTimer = 0.0f;
        } else {
            SpawnBOT(actor, actor.team); // 先重置为手枪基准
            ResetBotAi(i);               // AI 运行时状态一并清空

            if (survived) {
                actor.equipment = equipment;
                actor.grenadeEquipment = grenadeEquipment;
                actor.kitEquipment = kitEquipment;
                actor.hasDefuseKit = hadKit;
                actor.armorEquipment = armorEquipment;
                std::copy(grenades.begin(), grenades.end(), std::begin(actor.grenades));
                actor.grenadeSlot = activeGrenade;
                actor.weapons[0] = w0;
                actor.weapons[1] = w1;
                actor.weapons[3] = w3;
                actor.grenadeCount = nade;
                actor.armor = armor;
                actor.helmet = helmet;
                actor.weaponSlot = (w0 != WeaponId::None) ? 0 : 1;
                const WeaponDef &w = WeaponDB::Get(actor.weapons[actor.weaponSlot]);
                actor.ammo = w.magazine;
                actor.maxAmmo = w.magazine;
                actor.reserve = Player::ReserveCapacity(w);
                for (int sl = 0; sl < 5; ++sl) {
                    if (actor.weapons[sl] == WeaponId::None)
                        actor.ClearSlotWeapon(sl);
                    else
                        actor.SetSlotWeapon(sl, actor.weapons[sl]);
                }
                actor.SaveAmmoToSlot();
            }
        }
    }
    bullets_.clear();
    drops_.clear(); // 掉落物只保留到本回合结束
    lastDeathTimer_ = 0.0f;
}

// BOT 经济：按 BuyPlan 分档采购（与玩家同一套价格，照抄 CS2）
// 开局只有起始手枪、无护甲；顺序：先枪、再甲、再雷
// 阵营隔离：只买本阵营可用的武器（WeaponDB::TeamAllowed）
//
// BuyPlan 语义：
//   Eco     — 不花（Save intent 也强制 Eco）
//   Half    — 半起：主武封顶 Galil/FAMAS/UMP/Nova；甲仅在主武后仍有 >=650；至多 1 雷；禁 AWP/M4/AK
//   Force   — 强起：掏空；优先甲 + SMG 或廉价步枪；禁 AWP；剩钱 1~2 雷
//   Full    — 满起：高到低步枪偏好（允许 AWP）
//   AntiEco — 反 eco overlay：优先 SMG（MAC10/MP9/MP7/UMP）+ 甲 + 轻雷；禁 AWP；已有步枪则保留
void CS2DSimulation::BotBuyLoadout(Player& bot) {
    if (IsDeathMatch()) {
        // No team economy or freeze phase. Buy once per life from the current
        // side's loadout, favouring rifles while varying the weapon on respawn.
        if (!bot.alive || bot.weapons[0] != WeaponId::None) return;
        bot.money = 16000;
        const auto& loadout = LoadoutForTeam(bot.team);
        const auto buyFrom = [&](const auto& pool) {
            const size_t first = rng_() % pool.size();
            for (size_t i = 0; i < pool.size(); ++i) {
                const auto gun = pool[(first + i) % pool.size()];
                if (gun != WeaponId::None && WeaponDB::Get(gun).slot == WeaponSlotKind::Primary &&
                    TryBuyFor(bot.id, gun)) {
                    bot.lastGun = gun;
                    return true;
                }
            }
            return false;
        };
        if (rng_() % 4 == 0) {
            if (!buyFrom(loadout.midtier)) buyFrom(loadout.rifles);
        } else if (!buyFrom(loadout.rifles)) buyFrom(loadout.midtier);
        return;
    }
    // 拆包钳单价：与玩家购买价一致（CS2DSimulation::PurchasePriceOf: DefuseKit -> 400）。
    constexpr int kDefuseKitPrice = 400;
    BuyPlan plan = GetBuyPlan(bot.team);
    if (GetCoachPlan(bot.team).intent == PlanIntent::Save) plan = BuyPlan::Eco;
    if (plan == BuyPlan::Eco) return;  // 不花钱

    const bool isT = (bot.team == Team::T);
    WeaponId primary = bot.weapons[0];
    int primaryPaid=0;

    struct Cand { WeaponId id; int price; };

    auto buyFirstAffordable = [&](const Cand* order, size_t n) {
        if (primary != WeaponId::None) return;
        for (size_t i = 0; i < n; ++i) {
            const Cand& c = order[i];
            if (!WeaponDB::TeamAllowed(c.id, isT)) continue;
            const auto id = ActorIdOf(bot);
            const bool sniperSlot = id < actorSquad_.size() && actorSquad_[id].role == BotRole::Awper;
            if (c.id == WeaponId::AWP && (!sniperSlot || bot.money < c.price + 650 ||
                std::any_of(actors_.begin(), actors_.end(), [&](const Player& ally) {
                    return ally.IsActive() && ally.alive && ally.team == bot.team && ally.weapons[0] == WeaponId::AWP;
                }))) continue;
            if (bot.money >= c.price) {
                primary = c.id;
                bot.money -= c.price;
                primaryPaid=c.price;
                return;
            }
        }
    };

    auto buyArmor = [&](bool requireMoneyAfterPrimary) {
        // Half：买甲前要求主武后余额仍够 650；其它档有钱就买
        if (requireMoneyAfterPrimary && bot.money < 650) return;
        if (bot.armor >= 95 && bot.helmet) return;
        // 已有完整防弹衣仅缺头盔时只需花费 $350 补头盔，避免重复花 $1000
        if (bot.armor >= 95 && !bot.helmet) {
            if (bot.money >= 350) {
                bot.helmet = true;
                bot.money -= 350;
            }
            return;
        }
        if (bot.helmet) {
            if (bot.money >= 650) {
                bot.armor = 100;
                bot.money -= 650;
            }
            return;
        }
        if (bot.money >= 1000) {
            bot.armor = 100; bot.helmet = true; bot.money -= 1000;
        } else if (bot.money >= 650) {
            bot.armor = 100; bot.helmet = false; bot.money -= 650;
        }
    };

    auto buyNades = [&](int maxTotal) {
        const WeaponId fireGrenade = isT ? WeaponId::GrenadeMolotov : WeaponId::GrenadeIncendiary;
        const size_t botIdx = static_cast<size_t>(ActorIdOf(bot));
        const int coachUtilKind = (botIdx < actorAi_.size()) ? actorAi_[botIdx].utilKind : 0;
        WeaponId priorityNade = WeaponId::None;
        if (coachUtilKind == 1) priorityNade = WeaponId::GrenadeSmoke;
        else if (coachUtilKind == 2) priorityNade = WeaponId::GrenadeFlash;
        else if (coachUtilKind == 3) priorityNade = fireGrenade;
        else if (coachUtilKind == 4) priorityNade = WeaponId::GrenadeHE;

        // 按角色区分道具优先级，先每种买 1 颗保证烟/闪/火/HE 组合齐全，有余格再补第二颗闪
        const auto role = (botIdx < actorSquad_.size()) ? actorSquad_[botIdx].role : BotRole::Support;
        const bool preferHE = (role == BotRole::Entry || role == BotRole::Awper || role == BotRole::Lurk);
        WeaponId order[5] = {
            priorityNade,
            WeaponId::GrenadeSmoke,
            WeaponId::GrenadeFlash,
            preferHE ? WeaponId::GrenadeHE : fireGrenade,
            preferHE ? fireGrenade : WeaponId::GrenadeHE
        };
        auto buyOneOf = [&](WeaponId gid, int capPerType) {
            if (gid == WeaponId::None || !WeaponDB::TeamAllowed(gid, isT)) return;
            const WeaponDef& gd = WeaponDB::Get(gid);
            const int limit = std::min(capPerType, WeaponDB::GrenadeLimit(gid));
            auto& purchases = bot.grenadePurchases[WeaponDB::GrenadeIndex(gid)];
            while (bot.grenadeCount < Player::MAX_GRENADES &&
                   bot.grenadeCount < maxTotal &&
                   bot.CountGrenade(gid) < limit && purchases < WeaponDB::GrenadeLimit(gid) &&
                   gd.price > 0 && bot.money >= gd.price) {
                const int slotIdx = bot.grenadeCount++;
                bot.grenades[slotIdx] = gid;
                Player::EquipmentRecord rec{};
                rec.id = nextEquipmentId_++;
                rec.epoch = purchaseEpoch_;
                rec.buyer = ActorIdOf(bot);
                rec.paid = gd.price;
                bot.grenadeEquipment[slotIdx] = rec;
                ++purchases;
                bot.money -= gd.price;
                if (gid == fireGrenade) {
                    ++counters_.molotovBuys;
                    std::cout << "[Buy] " << (isT ? "T" : "CT") << " BOT #"
                              << ActorIdOf(bot)
                              << (isT ? " Molotov ($400)" : " Incendiary ($600)")
                              << " balance $" << bot.money << std::endl;
                }
            }
        };
        for (WeaponId gid : order) buyOneOf(gid, 1);
        for (WeaponId gid : order) buyOneOf(gid, Player::MAX_GRENADES);
        bot.SyncActiveGrenade();
    };

    // 半场首局：按角色分配手枪局预算（甲 / 道具 / 拆包钳 / 副武器）
    if (IsPistolRound()) {
        const auto actorId = ActorIdOf(bot);
        const auto role = (actorId >= 0 && actorId < static_cast<int>(actorSquad_.size()))
            ? actorSquad_[actorId].role : BotRole::Support;
        if (role == BotRole::Entry || role == BotRole::Lurk || role == BotRole::Awper) {
            if (bot.armor < 50 && bot.money >= 650) {
                bot.armor = 100;
                bot.helmet = false;
                bot.money -= 650;
            }
        } else {
            // Support / Anchor：买道具与 CT 拆包钳（队内至少 1 把）
            int teamKits = 0;
            if (!isT) {
                for (const auto& ally : actors_) {
                    if (ally.IsActive() && ally.alive && ally.team == bot.team && ally.hasDefuseKit) ++teamKits;
                }
            }
            if (!isT && !bot.hasDefuseKit && teamKits == 0 && bot.money >= kDefuseKitPrice) {
                Player::EquipmentRecord receipt;
                receipt.id = nextEquipmentId_++;
                receipt.epoch = purchaseEpoch_;
                receipt.buyer = actorId;
                receipt.paid = kDefuseKitPrice;
                bot.kitEquipment = receipt;
                bot.money -= kDefuseKitPrice;
                bot.hasDefuseKit = true;
                buyNades(/*maxTotal=*/2); // 买完 $400 拆包钳后余 $400 继续补烟/闪
            } else {
                const WeaponId sidearm = isT ? WeaponId::Tec9 : WeaponId::P250;
                const int sp = WeaponDB::Get(sidearm).price;
                if (role == BotRole::Anchor && bot.money >= sp + 300) {
                    bot.SetSlotWeapon(1, sidearm);
                    bot.fireStates[1] = {};
                    bot.equipment[1] = {nextEquipmentId_++, purchaseEpoch_, actorId, sp, false};
                    bot.money -= sp;
                }
                buyNades(/*maxTotal=*/2);
            }
        }
        bot.weaponSlot = 1;
        bot.LoadAmmoFromSlot();
        economy_.Clamp(bot.money);
        return;
    }

    // ---- 按档选主武 ----
    switch (plan) {
        case BuyPlan::Half: {
            // 封顶廉价步枪 / UMP / Nova；禁 AWP/M4/AK 等满起枪
            const Cand order[] = {
                { WeaponId::FAMAS,  2050 },
                { WeaponId::GalilAR,1800 },
                { WeaponId::MP7,    1500 },
                { WeaponId::UMP45,  1200 },
                { WeaponId::MP9,    1250 },
                { WeaponId::MAC10,  1050 },
                { WeaponId::Nova,   1050 },
            };
            buyFirstAffordable(order, sizeof(order) / sizeof(order[0]));
            buyArmor(/*requireMoneyAfterPrimary=*/true);
            buyNades(/*maxTotal=*/1);
            break;
        }
        case BuyPlan::Force: {
            // 强起：优先 SMG / 廉价步枪；禁 AWP；甲优先于贵枪
            // 先留甲预算再选枪，避免买了 Galil 却裸奔
            const bool canVest = (bot.money >= 650);
            const int armorReserve = canVest ? ((bot.money >= 1000) ? 1000 : 650) : 0;
            const int budget = bot.money - armorReserve;
            if (primary == WeaponId::None) {
                const Cand order[] = {
                    { WeaponId::FAMAS,  2050 },
                    { WeaponId::GalilAR,1800 },
                    { WeaponId::MP7,    1500 },
                    { WeaponId::MP9,    1250 },
                    { WeaponId::UMP45,  1200 },
                    { WeaponId::MAC10,  1050 },
                    { WeaponId::Nova,   1050 },
                };
                for (const auto& c : order) {
                    if (!WeaponDB::TeamAllowed(c.id, isT)) continue;
                    if (budget >= c.price && bot.money >= c.price) {
                        primary = c.id;
                        bot.money -= c.price;
                primaryPaid=c.price;
                        break;
                    }
                }
            }
            buyArmor(false);
            buyNades(/*maxTotal=*/2);
            break;
        }
        case BuyPlan::AntiEco: {
            // 反 eco：SMG 优先（刷击杀奖）；已有步枪则保留；禁 AWP
            if (primary == WeaponId::None) {
                const Cand order[] = {
                    { WeaponId::MP7,    1500 },
                    { WeaponId::MP9,    1250 },
                    { WeaponId::UMP45,  1200 },
                    { WeaponId::MAC10,  1050 },
                    { WeaponId::FAMAS,  2050 },
                    { WeaponId::GalilAR,1800 },
                    { WeaponId::M4A1S,  2900 },
                    { WeaponId::AK47,   2700 },
                    { WeaponId::M4A4,   3100 },
                };
                buyFirstAffordable(order, sizeof(order) / sizeof(order[0]));
            }
            buyArmor(false);
            buyNades(/*maxTotal=*/2);
            break;
        }
        case BuyPlan::Full:
        default: {
            const auto actorId=ActorIdOf(bot);
            const auto role=actorId>=0 && actorId<static_cast<int>(actorSquad_.size())
                ? actorSquad_[actorId].role : BotRole::Support;
            const WeaponId rifle=isT ? WeaponId::AK47 : (role==BotRole::Anchor ? WeaponId::M4A1S : WeaponId::M4A4);
            // Full 档允许把幸存下来的便宜 SMG/霰弹枪升级成主力步枪，或允许 Awper 经济充足时升级为 AWP（旧枪自动丢地上）
            const bool awperCanUpgrade = (role == BotRole::Awper && primary != WeaponId::AWP &&
                                          bot.money >= 4750 + 650);
            if ((primary != WeaponId::None && WeaponDB::Get(primary).price < 2500 &&
                 bot.money >= WeaponDB::Get(rifle).price + 1000) || awperCanUpgrade) {
                primary = WeaponId::None;
            }
            const Cand preferred[]={{WeaponId::AWP,4750},{rifle,WeaponDB::Get(rifle).price}};
            buyFirstAffordable(preferred,std::size(preferred));
            // Fallback when the planned primary is unaffordable.
            const Cand order[] = {
                { WeaponId::AWP,    4750 },
                { WeaponId::AUG,    3300 },
                { WeaponId::M4A4,   3100 },
                { WeaponId::SG553,  3000 },
                { WeaponId::M4A1S,  2900 },
                { WeaponId::AK47,   2700 },
                { WeaponId::FAMAS,  2050 },
                { WeaponId::GalilAR,1800 },
                { WeaponId::MP7,    1500 },
                { WeaponId::UMP45,  1200 },
                { WeaponId::Nova,   1050 },
            };
            buyFirstAffordable(order, sizeof(order) / sizeof(order[0]));
            // 若未能买上新枪但原先有旧 SMG，保留原枪
            if (primary == WeaponId::None && bot.weapons[0] != WeaponId::None) {
                primary = bot.weapons[0];
            }
            buyArmor(false);
            // CT 拆包钳：全队最多保持 2~3 个即可，不盲目全员都买挤占烟雾/闪光
            int teamKits = 0;
            if (!isT) {
                for (const auto& ally : actors_) {
                    if (ally.IsActive() && ally.alive && ally.team == bot.team && ally.hasDefuseKit) ++teamKits;
                }
            }
            if (!isT && !bot.hasDefuseKit && teamKits < 3 && bot.money >= kDefuseKitPrice) {
                Player::EquipmentRecord receipt;
                receipt.id = nextEquipmentId_++;
                receipt.epoch = purchaseEpoch_;
                receipt.buyer = ActorIdOf(bot);
                receipt.paid = kDefuseKitPrice;
                bot.kitEquipment = receipt;
                bot.money -= kDefuseKitPrice;
                bot.hasDefuseKit = true;
                std::cout << "[Buy] CT BOT #" << receipt.buyer << " 拆包钳 ($400) 余额 $"
                          << bot.money << std::endl;
            }
            buyNades(/*maxTotal=*/Player::MAX_GRENADES);
            // 狙击手富余经济时配强力副武器（P250 / FiveSeven / Tec9）
            if (primary != WeaponId::None && WeaponDB::Get(primary).cls == WeaponClass::Sniper &&
                (bot.weapons[1] == WeaponId::Glock18 || bot.weapons[1] == WeaponId::USP_S || bot.weapons[1] == WeaponId::P2000)) {
                const WeaponId sidearm = isT ? WeaponId::Tec9 : WeaponId::FiveSeven;
                const int sp = WeaponDB::Get(sidearm).price;
                if (bot.money >= sp + 1200) {
                    bot.SetSlotWeapon(1, sidearm);
                    bot.fireStates[1] = {};
                    bot.equipment[1] = {nextEquipmentId_++, purchaseEpoch_, actorId, sp, false};
                    bot.money -= sp;
                } else if (bot.money >= 300 + 1000) {
                    bot.SetSlotWeapon(1, WeaponId::P250);
                    bot.fireStates[1] = {};
                    bot.equipment[1] = {nextEquipmentId_++, purchaseEpoch_, actorId, 300, false};
                    bot.money -= 300;
                }
            }
            break;
        }
    }

    if (primary!=bot.weapons[0]) {
        DropWeaponToGround(bot,0,bot.x,bot.y);
        Player::EquipmentRecord receipt;
        receipt.id=nextEquipmentId_++;receipt.epoch=purchaseEpoch_;
        receipt.buyer=ActorIdOf(bot);receipt.paid=primaryPaid;
        bot.equipment[0]=receipt;bot.fireStates[0]={};
    }
    bot.weapons[0] = primary;
    if (primary != WeaponId::None) {
        bot.SetSlotWeapon(0, primary);
        bot.weaponSlot = 0;
        bot.LoadAmmoFromSlot();
    } else {
        bot.SetSlotWeapon(1, bot.weapons[1]);
        bot.weaponSlot = 1;
        bot.LoadAmmoFromSlot();
    }

    economy_.Clamp(bot.money);
}

// 回合初延迟购买：先让教练（尤其 LLM）给出 save/eco，再决定是否采购。
// 旧实现是在 RespawnAllForRound 立刻买，LLM 的 save 回包到达时钱已经花完。
void CS2DSimulation::UpdateBotBuy(float dt) {
    if (!botBuyPending_ || round_.IsHalftime()) return;

    // 已经进入交战期还没买：强制补齐，避免 BOT 空枪出门。
    const bool force = (round_.Phase() == RoundPhase::Live);
    if (!force) {
        botBuyTimer_ -= dt;
        if (botBuyTimer_ < 0.0f) botBuyTimer_ = 0.0f;
    }

    bool anyWaiting = false;
    for (Team t : {Team::T, Team::CT}) {
        bool& done = (t == Team::T) ? botBuyDoneT_ : botBuyDoneCT_;
        if (done) continue;

        CoachState& st = CoachFor(t);

        // 教练已确定保枪：本回合不采购，余额留到下一回合。
        if (st.plan.intent == PlanIntent::Save) {
            done = true;
            std::cout << "[Buy] " << TeamName(t) << " BOT 保枪：本回合不采购" << std::endl;
            continue;
        }

        // 回合初 LLM 请求在途：等回包或最长 6 秒；超时后按规则计划采购。
        const bool waitingLlm = coachLlmEnabled_ && coachLlm_ &&
                                !st.llmAnswered && botBuyTimer_ > 0.0f && !force;
        if (waitingLlm) {
            anyWaiting = true;
            continue;
        }

        int bought = 0;
        for (auto& actor : actors_) {
            if (!actor.IsBot() || actor.team != t || !actor.alive) continue;
            BotBuyLoadout(actor);
            ++bought;
        }
        // #20 队友经济发枪（仅在非 Eco/Save 且非手枪局、开关开启时）：富余 BOT 为无主武器的队友代买步枪
        if (botDebug_.enableTeamDrop && !IsPistolRound() &&
            GetBuyPlan(t) != BuyPlan::Eco && st.plan.intent != PlanIntent::Save) {
            const bool isT = (t == Team::T);
            const WeaponId shareGun = isT ? WeaponId::AK47 : WeaponId::M4A1S;
            const int gunPrice = WeaponDB::Get(shareGun).price;
            for (auto& rich : actors_) {
                if (!rich.IsBot() || rich.team != t || !rich.alive) continue;
                if (rich.weapons[0] == WeaponId::None) continue;
                if (rich.money < gunPrice + 2500) continue;
                for (auto& poor : actors_) {
                    // 仅给 BOT 队友自动发枪，绝不在冻结期第 1 帧往人类玩家 0 号槽强塞武器干扰买枪
                    if (&poor == &rich || !poor.IsBot() || !poor.alive || poor.team != t) continue;
                    if (poor.weapons[0] != WeaponId::None) continue;
                    rich.money -= gunPrice;
                    economy_.Clamp(rich.money);
                    poor.SetSlotWeapon(0, shareGun);
                    poor.fireStates[0] = {};
                    poor.equipment[0] = {nextEquipmentId_++, purchaseEpoch_, ActorIdOf(rich), gunPrice, false};
                    poor.weaponSlot = 0;
                    poor.LoadAmmoFromSlot();
                    std::cout << "[Buy] " << TeamName(t) << " BOT #" << ActorIdOf(rich)
                              << " 为队友 #" << ActorIdOf(poor) << " 买枪 (" << WeaponDB::Get(shareGun).name
                              << ", 余额 $" << rich.money << ")" << std::endl;
                    break;
                }
            }
        }
        done = true;
        std::cout << "[Buy] " << TeamName(t) << " BOT 采购完成 (" << bought << " 人)"
                  << (force ? " [force]" : "") << std::endl;
    }

    if (force || (botBuyDoneT_ && botBuyDoneCT_) ||
        (!anyWaiting && botBuyTimer_ <= 0.0f)) {
        botBuyPending_ = false;
    }
}

void CS2DSimulation::CheckWinConditions() {
    if (bombWaveAge_ >= 0.f) return;
    if (mode_ == MatchMode::DeathMatch) return;
    if (!round_.IsLive()) return;
    if (round_.IsDecided()) return;
    if (teams_.MatchOver()) return;

    const int aliveT  = AliveCount(Team::T);
    const int aliveCT = AliveCount(Team::CT);

    Team winner = Team::None;
    bool decided = false;

    switch (mode_) {
        case MatchMode::BombDefusal:
            // 拆包/爆炸已在 UpdateObjective 中结算
            if (aliveCT == 0 && (aliveT > 0 || bombPlanted_)) {
                decided = true; winner = Team::T;             // CT 全灭（含已下包后同归于尽）
            } else if (aliveT == 0 && !bombPlanted_) {
                decided = true; winner = Team::CT;            // T 全灭且未下包
            } else if (round_.IsTimeUp() && !bombPlanted_) {
                decided = true; winner = Team::CT;            // 守方胜
            }
            break;

        case MatchMode::Practice:
            if (round_.IsTimeUp()) {
                decided = true;
                winner = LocalActor().team;
            }
            break;

        case MatchMode::TeamElimination:
        default:
            if (aliveT == 0 || aliveCT == 0) {
                decided = true;
                if (aliveT == 0 && aliveCT == 0)  winner = Team::None;   // 同归于尽
                else if (aliveT == 0)             winner = Team::CT;
                else                              winner = Team::T;
            } else if (round_.IsTimeUp()) {
                decided = true; winner = Team::CT;            // 时间到守方胜
            }
            break;
    }

    if (!decided) return;

    ApplyRoundResult(winner, winner == Team::None ? Verdict::Draw :
        (aliveT && aliveCT ? Verdict::Timeout : Verdict::Elimination));
    round_.EndRound(winner);
}

void CS2DSimulation::Credit(Player& actor, int amount, int Earnings::*category) {
    const int before = actor.money;
    actor.money += amount;
    economy_.Clamp(actor.money);
    const int received = actor.money - before;
    actor.tracking.cash.*category += received;
    actor.tracking.cash.capped += amount - received;
}

void CS2DSimulation::ApplyRoundResult(Team winner, Verdict reason) {
    for (size_t i = 0; i < actors_.size(); ++i) {
        actors_[i].defuseProgress = 0.0f;
        actors_[i].plantProgress = 0.0f;
        if (i < actorAi_.size()) actorAi_[i].defusing = false;
    }
    activeDefuser_ = kInvalidActorId;
    defuseProgress_ = 0.0f;
    defuseRemaining_ = 0.0f;
    // Keep the historical plant and its position for round reports/spectators,
    // but cancel a still-armed objective as soon as the outcome is settled.
    roundBombWasPlanted_ = roundBombWasPlanted_ || bombPlanted_;
    bombPlanted_ = false;
    bombTimer_ = 0.0f;
    bombBeepTimer_ = 0.0f;
    bombWaveAge_ = -1.0f;
    SimEvent stopObj{};
    stopObj.type = SimEventType::BombEvent;
    stopObj.bombKind = BombEventKind::StopAllObjectiveAudio;
    EmitSimEvent(std::move(stopObj));

    if (round_.IsDecided()) return;   // 防重复结算（目标物与歼灭可能同帧触发）

    teams_.FinishRound(winner);
    if (winner != Team::None) {
    CoachRecordRound(Team::T,  winner == Team::T);
    CoachRecordRound(Team::CT, winner == Team::CT);
    }

    if (winner != Team::None) {
        SimEvent ev{};
        ev.type = SimEventType::RoundEvent;
        ev.roundKind = RoundEventKind::RoundWin;
        ev.team = winner;
        EmitSimEvent(std::move(ev));
    }

    GrantRoundMoney(winner);
    if (!IsPractice()) for (auto& a : actors_) {
        if (!a.IsActive() || a.team == Team::None) continue;
        auto& report = a.report;
        report.timeline.push_back({round_.RoundNumber(), reason, a.team == winner, a.team == Team::CT});
        if (a.team == winner && a.tracking.outnumbered) ++report.clutches;
        auto& cash = report.last = a.tracking.cash;
        cash.next = a.money;
        if (teams_.MatchOver()) cash.reset = Earnings::Finished;
        else if (teams_.CompletedRounds() == teams_.HalfRounds()) {
            cash.next = economy_.StartMoney();
            cash.reset = Earnings::Half;
        } else if (IsShortMatch() && round_.RoundNumber()+1 == TeamManager::kDeciderRound) {
            cash.next = EconomyConfig::kDeciderMoney;
            cash.reset = Earnings::Decider;
        }
        a.settledReport = report;
    }

    if (teams_.MatchOver() && !matchOverAnnounced_) {
        matchOverAnnounced_ = true;
        SimEvent ev{};
        ev.type = SimEventType::RoundEvent;
        ev.roundKind = RoundEventKind::MatchOver;
        ev.team = teams_.MatchWinner();
        EmitSimEvent(std::move(ev));
        std::cout << "[CS2D] 比赛结束: " << (teams_.MatchWinner() == Team::None ? "平局" : TeamName(teams_.MatchWinner()))
                  << " (" << teams_.ScoreT() << ":" << teams_.ScoreCT() << ")" << std::endl;
    }
}

// 回合结算：发放金钱，并重置为下一回合的初始装备
void CS2DSimulation::GrantRoundMoney(Team winner) {
    // 每队每回合只推进一次经济引擎，避免 5 个队员循环调用 GrantRoundResult 导致连败数跳变 5 次
    const int gainT  = economy_.GrantRoundResult(winner, Team::T);
    const int gainCT = economy_.GrantRoundResult(winner, Team::CT);
    for (auto& actor : actors_) {
        if (!actor.IsActive() || actor.team == Team::None) continue;
        Credit(actor, actor.team == Team::T ? gainT : gainCT, &Earnings::result);
    }

    std::cout << "[Economy] 回合结算 → 玩家 $" << LocalActor().money << std::endl;
}

int CS2DSimulation::AliveCount(Team t) const {
    if (t == Team::None) return 0;
    int n = 0;
    for (const auto& a : actors_) {
        if (a.IsActive() && a.alive && a.team == t) ++n;
    }
    return n;
}

