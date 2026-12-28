#include "CS2DSimulation.hpp"
#include "MapCatalog.hpp"
#include "TMJParser.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <random>

namespace {
const char* const kBotNicknames[] = {
    "冷面", "余火", "老K", "铁壁", "风火",
    "白鹰", "雷鹰", "飞鹰", "铁血"
};
constexpr int kBotNicknameCount =
    static_cast<int>(sizeof(kBotNicknames) / sizeof(kBotNicknames[0]));
} // namespace

CS2DSimulation::CS2DSimulation()
    : rng_(static_cast<unsigned>(std::chrono::steady_clock::now().time_since_epoch().count())) {
    world_ = std::make_unique<CS2DWorld>();
    std::random_device rd;
    rng_.seed(rd());
    actors_.resize(1);
    actors_[0].id = 0;
    actors_[0].controller = ControllerKind::Human;
    actors_[0].team = desiredPlayerTeam_;
    localActorId_ = 0;
    EnsureBotAi();
}

CS2DSimulation::~CS2DSimulation() {
    CloseDecisionLog();
    CloseDecisionTrace();
    ClosePlanTrace();
    CloseWiringLog();
    CloseCoachRoundsLog();
    CloseCoachAuditLog();
}

CS2DSimulation::Player* CS2DSimulation::FindActor(ActorId id) {
    if (id < 0 || id >= static_cast<ActorId>(actors_.size())) return nullptr;
    return &actors_[static_cast<size_t>(id)];
}

const CS2DSimulation::Player* CS2DSimulation::FindActor(ActorId id) const {
    if (id < 0 || id >= static_cast<ActorId>(actors_.size())) return nullptr;
    return &actors_[static_cast<size_t>(id)];
}

ActorId CS2DSimulation::ActorIdOf(const Player& actor) const {
    if (actors_.empty()) return kInvalidActorId;
    const Player* base = actors_.data();
    const Player* ptr  = &actor;
    if (ptr < base || ptr >= base + actors_.size()) return kInvalidActorId;
    return static_cast<ActorId>(ptr - base);
}

std::pair<int,int> CS2DSimulation::TakeoverScore() const {
    if (takeoverHome_ == kInvalidActorId) return {takeoverKills_, takeoverDeaths_};
    return {takeoverKills_ + LocalActor().kills - takeoverStartKills_,
            takeoverDeaths_ + LocalActor().deaths - takeoverStartDeaths_};
}

void CS2DSimulation::FinishTakeover() {
    if (takeoverHome_ == kInvalidActorId) return;
    const auto score = TakeoverScore();
    takeoverKills_ = score.first;
    takeoverDeaths_ = score.second;
    LocalActor().controller = ControllerKind::Bot;
    localActorId_ = takeoverHome_;
    takeoverHome_ = kInvalidActorId;
}

bool CS2DSimulation::TakeOverBot(ActorId target) {
    Player* bot = FindActor(target);
    if (mode_ == MatchMode::DeathMatch || LocalActor().alive || round_.IsDecided() ||
        !bot || !bot->IsBot() || !bot->alive || bot->team != LocalActor().team) return false;
    FinishTakeover();
    takeoverHome_ = localActorId_;
    takeoverStartKills_ = bot->kills;
    takeoverStartDeaths_ = bot->deaths;
    bot->controller = ControllerKind::Human;
    bot->interactHeld = false;
    actorAi_[target].defusing = false;
    localActorId_ = target;
    return true;
}

void CS2DSimulation::SetLocalActorId(ActorId id) {
    if (id >= 0 && id < static_cast<ActorId>(actors_.size())) {
        localActorId_ = id;
    }
}

bool CS2DSimulation::SetActorController(ActorId id, ControllerKind kind,
                                        std::uint32_t peerId, const std::string& name) {
    Player* actor = FindActor(id);
    if (!actor) return false;
    if (kind != ControllerKind::Empty && !actor->IsActive() && actor->alive && world_ &&
        !CanPlaceActorAt(*actor, actor->x, actor->y)) {
        if (!TryPlaceAtSpawn(*actor, actor->team, false)) return false;
        actor->vx = actor->vy = 0.0f;
        ResetFootstepStride(*actor);
    }
    actor->controller = kind;
    actor->peerId = peerId;
    if (!name.empty()) actor->name = name;
    if (kind == ControllerKind::Human && id < static_cast<ActorId>(actorAi_.size())) {
        actorAi_[static_cast<size_t>(id)].defusing = false;
        actorAi_[static_cast<size_t>(id)].hasPlanHold = false;
    }
    return true;
}

void CS2DSimulation::SetActorScopeLevel(ActorId id, int level) {
    if (Player* actor = FindActor(id)) {
        actor->scopeLevel = std::clamp(level, 0, Presentation::kScopeLevelCount - 1);
        actor->scoped = (actor->scopeLevel > 0);
    }
}

void CS2DSimulation::SetActorScopeView(ActorId id, int level, float engagement) {
    if (Player* actor = FindActor(id)) {
        actor->scopeLevel = std::clamp(level, 0, Presentation::kScopeLevelCount - 1);
        actor->scopeEngagement = std::clamp(engagement, 0.0f, 1.0f);
        actor->scoped = (actor->scopeLevel > 0);
    }
}

void CS2DSimulation::SetActorAimTarget(ActorId id, float x, float y) {
    Player* actor = FindActor(id);
    if (!actor) return;
    actor->aimWorldX = x;
    actor->aimWorldY = y;
    if (actor->alive) {
        actor->aimAngle = std::atan2(y - actor->y, x - actor->x);
        actor->aimDistance = std::max(std::hypot(x - actor->x, y - actor->y), 0.001f);
    }
}

// ============================================================================
// 地图载入 / 重置
// ============================================================================

bool CS2DSimulation::LoadMapHeadless(const std::string& resolvedTMJPath, bool resetMatch,
                                     float visionRadius) {
    CS2DMapData mapData;
    if (!TMJParser::Parse(resolvedTMJPath, mapData)) return false;
    if (!world_->Build(mapData)) return false;

    visibility_.SetWorld(world_.get());
    visibility_.SetDistanceLimited(false);
    visibility_.SetVisionRadius(visionRadius);

    pathFinder_.Build(*world_, Tuning::PathAgentRadius);
    std::cout << "[PathFinder] 网格 " << pathFinder_.Width() << "x" << pathFinder_.Height()
              << " 已构建" << std::endl;

    mapId_.clear();
    playbookId_.clear();
    const std::string mapFile = std::filesystem::path(resolvedTMJPath).filename().string();
    for (int i = 0; i < kMapCatalogCount; ++i) {
        const std::string catalogFile =
            std::filesystem::path(kMapCatalog[i].tmj).filename().string();
        if (mapFile == catalogFile) {
            mapId_      = kMapCatalog[i].id;
            playbookId_ = MapPlaybookId(kMapCatalog[i]);
            break;
        }
    }
    if (mapId_.empty()) {
        mapId_      = std::filesystem::path(resolvedTMJPath).stem().string();
        playbookId_ = mapId_;
    }
    std::cout << "[Map] mapId=" << mapId_ << " playbook=" << playbookId_
              << " path=" << resolvedTMJPath << std::endl;

    {
        const std::filesystem::path mapPath(resolvedTMJPath);
        const std::filesystem::path tacticsPath =
            mapPath.parent_path().parent_path().parent_path() / "config" / "tactics" / (mapId_ + ".ini");
        tactics_.Load(tacticsPath.string(), mapId_);
    }
    if (tactics_.loaded) {
        std::cout << "[Tactics] 已加载战术表: " << mapId_
                  << " areas=" << tactics_.areas.size()
                  << " slotSets=" << tactics_.slots.size() << std::endl;
        int bad = 0;
        for (const auto& [alias, area] : tactics_.areas) {
            float ax = 0.0f, ay = 0.0f;
            if (!AreaCenterByName(area, ax, ay)) {
                ++bad;
                std::cerr << "[Tactics] 区域不存在: " << alias << " -> " << area
                          << "（检查 " << mapId_ << ".ini 的 [areas]）" << std::endl;
            }
        }
        if (bad == 0) std::cout << "[Tactics] 区域校验通过" << std::endl;
    }

    CoachWarmupPlaybook();

    if (resetMatch) {
        ResetToNewMatch();
    } else {
        training_ = {};
    actors_.assign(1, Player{});
        actors_[0].id = 0;
        actors_[0].controller = ControllerKind::Human;
        actors_[0].team = desiredPlayerTeam_;
        actors_[0].alive = false;
        localActorId_ = 0;
        EnsureBotAi();
        bullets_.clear();
        bulletVisuals_.clear();
        nextBulletVisualId_ = 1;
        SimEvent sr;
        sr.type = SimEventType::ScopeReset;
        sr.actorId = localActorId_;
        sr.scopeReason = Presentation::ScopeResetReason::MatchExit;
        EmitSimEvent(std::move(sr));
    }
    for (auto& intel : teamIntel_) intel.Build(world_.get(), clockSec_);
    for (auto& ac : areaControl_) ac.Build(world_.get());
    return true;
}

void CS2DSimulation::ResetToNewMatch() {
    {
        SimEvent stopObj;
        stopObj.type = SimEventType::BombEvent;
        stopObj.bombKind = BombEventKind::StopAllObjectiveAudio;
        EmitSimEvent(std::move(stopObj));

        SimEvent resetEv;
        resetEv.type = SimEventType::RoundEvent;
        resetEv.roundKind = RoundEventKind::MatchReset;
        EmitSimEvent(std::move(resetEv));

        SimEvent sr;
        sr.type = SimEventType::ScopeReset;
        sr.actorId = localActorId_;
        sr.scopeReason = Presentation::ScopeResetReason::RoundRestart;
        EmitSimEvent(std::move(sr));
    }
    bullets_.clear();
    bulletVisuals_.clear();
    nextBulletVisualId_ = 1;
    drops_.clear();
    grenades_.clear();
    smokes_.clear();
    smokeBlasts_.clear();
    smokeBulletHoles_.clear();
    fires_.clear();
    decoys_.clear();
    lastDeathTimer_ = 0.0f;
    lastDeathTeam_ = Team::None;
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
    matchOverAnnounced_ = false;
    matchOverTimer_ = 0.0f;
    killFeed_.clear();
    contactsT_.clear();
    contactsCT_.clear();

    teams_.Reset();
    const int coachGenT = coachT_.gen;
    const int coachGenCT = coachCT_.gen;
    coachT_ = {};
    coachCT_ = {};
    coachT_.gen = coachGenT;
    coachCT_.gen = coachGenCT;
    if (mode_ == MatchMode::Practice) {
        RoundConfig prc{};
        prc.freezeTime = 0.0f;
        prc.buyTime    = 0.0f;
        prc.roundTime  = 1800.0f; // 30 分钟
        prc.endTime    = 2.0f;
        round_.Reset(prc);
        round_.Update(0.01f); // Freeze -> Buy
        round_.Update(0.01f); // Buy -> Live（立即开始 30:00 倒计时）
    } else {
        RoundConfig cfg;
        if (IsShortMatch()) {
            cfg.freezeTime = 1.0f;
            cfg.buyTime = 5.0f;
            cfg.roundTime = 65.0f;
            cfg.endTime = 3.0f;
        }
        round_.Reset(cfg);
    }
    economy_.Reset(IsShortMatch() ? EconomyConfig::ShortMatch() : EconomyConfig{});
    prevPhase_ = round_.Phase();

    training_ = {};
    actors_.assign(1, Player{});
    takeoverHome_ = kInvalidActorId;
    takeoverKills_ = takeoverDeaths_ = 0;
    localActorId_ = 0;
    Player& local = actors_[0];
    local.id = 0;
    local.controller = ControllerKind::Human;
    local.team = desiredPlayerTeam_;
    local.kills = 0;
    local.teamKills = 0;
    local.deaths = 0;
    local.money = (mode_ == MatchMode::Practice) ? 16000 : economy_.StartMoney();
    EnsureBotAi();
    ResetFootstepStride();
    SpawnPlayer(local);

    nextBotNameIndex_ = 0;
    if (mode_ != MatchMode::Practice) {
        const Team mySide    = LocalActor().team;
        const Team enemySide = TeamManager::Opponent(mySide);
        actors_.reserve(static_cast<size_t>(TOTAL_BOTS + 1));
        for (int i = 0; i < TOTAL_BOTS; ++i) {
            const Team t = (i < TEAM_SIZE) ? enemySide : mySide;
            Player bot;
            bot.id = static_cast<ActorId>(actors_.size());
            bot.controller = ControllerKind::Bot;
            bot.money = economy_.StartMoney();
            SpawnBOT(bot, t);
            actors_.push_back(std::move(bot));
        }
    }
    EnsureBotAi();
    for (size_t i = 0; i < actors_.size(); ++i) {
        if (actors_[i].IsBot()) {
            actorAi_[i].difficulty = tactics_.botProfile / 2;
            InitBotPersonality(i);
        }
    }

    int nT = 0, nCT = 0;
    for (const auto& a : actors_) {
        if (!a.IsActive()) continue;
        (a.team == Team::T ? nT : nCT)++;
    }
    std::cout << "[CS2DGame] 对局开始: " << TEAM_SIZE << "v" << TEAM_SIZE
              << " 玩家阵营=" << (LocalActor().team == Team::T ? "T" : "CT")
              << " 实际人数 T=" << nT << " CT=" << nCT << std::endl;

    SetupObjective();
    PrepareRound();
    for (size_t i = 0; i < actors_.size(); ++i) {
        if (!actors_[i].IsBot()) continue;
        std::cout << "  " << actors_[i].name << " (" << TeamName(actors_[i].team) << ") 角色: "
                  << (actorSquad_[i].role == BotRole::Entry ? "突破"
                      : actorSquad_[i].role == BotRole::Anchor ? "断后" : "支援")
                  << std::endl;
    }
}

void CS2DSimulation::RestartMatchWithTeam(Team t) {
    desiredPlayerTeam_ = t;
    ResetToNewMatch();
}

void CS2DSimulation::Reset() {
    for (auto& a : actors_) a.dmLoadout = DmLoadout{};
    ResetToNewMatch();
}

// ============================================================================
// 经济 / 购买
// ============================================================================

static bool InTeamBuyZone(const CS2DWorld& world, const CS2DSimulation::Player& actor) {
    const auto& zones = world.GetBuyZones();
    if (zones.empty()) return true;

    const char* myTeam = (actor.team == Team::CT) ? "ct" : "t";
    for (const auto& z : zones) {
        auto it = z.properties.find("team");
        if (it != z.properties.end()) {
            std::string tag = it->second;
            for (char& c : tag) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (tag != "both" && tag != myTeam) continue;
        }
        if (actor.x >= z.x && actor.x <= z.x + z.width &&
            actor.y >= z.y && actor.y <= z.y + z.height) {
            return true;
        }
    }
    return false;
}

bool CS2DSimulation::IsActorInBuyZone(ActorId actorId) const {
    const Player* actor = FindActor(actorId);
    if (!actor || !world_) return false;
    // Deathmatch spawns span the map. The wheel and authoritative purchases share this rule.
    return IsDeathMatch() || IsPractice() || InTeamBuyZone(*world_, *actor);
}

bool CS2DSimulation::IsBuyWindowOpen() const {
    if (mode_ == MatchMode::Practice) return !teams_.MatchOver();
    if (mode_ == MatchMode::DeathMatch) return true;
    if (teams_.MatchOver() || round_.IsHalftime() || round_.IsDecided()) return false;
    return round_.Elapsed() < Tuning::BuyWindowSeconds;
}

int CS2DSimulation::PurchasePriceOf(const Presentation::BuyRequest& request) const {
    if (request.kind == Presentation::BuyKind::DefuseKit) return 400;
    if (request.kind == Presentation::BuyKind::Armor) {
        if (request.armorTier == 1) return 650;
        if (request.armorTier == 2) return 1000;
        return 0;
    }
    const int idx = static_cast<int>(request.weapon);
    if (idx <= 0 || idx >= WeaponDB::kWeaponCount) return 0;
    return WeaponDB::Get(request.weapon).price;
}

int CS2DSimulation::PurchaseQuantityOf(const Player& actor, const Presentation::BuyRequest& request) const {
    if (request.kind == Presentation::BuyKind::DefuseKit) return actor.hasDefuseKit ? 1 : 0;
    if (request.kind == Presentation::BuyKind::Armor) {
        if (actor.armor >= 100 &&
            (request.armorTier == 1 || actor.helmet)) {
            return 1;
        }
        return 0;
    }
    const WeaponDef& def = WeaponDB::Get(request.weapon);
    switch (def.slot) {
        case WeaponSlotKind::Primary:   return (actor.weapons[0] == request.weapon) ? 1 : 0;
        case WeaponSlotKind::Secondary: return (actor.weapons[1] == request.weapon) ? 1 : 0;
        case WeaponSlotKind::Melee:     return (actor.weapons[2] == request.weapon) ? 1 : 0;
        case WeaponSlotKind::Grenade:   return actor.CountGrenade(request.weapon);
    }
    return 0;
}

Presentation::BuyCode CS2DSimulation::EvaluatePurchaseFor(
    ActorId actorId, const Presentation::BuyRequest& request, bool dropForTeam) const {
    using Presentation::BuyCode;
    const Player* actorPtr = FindActor(actorId);
    if (!actorPtr) return BuyCode::PlayerDead;
    const Player& actor = *actorPtr;

    if (request.kind != Presentation::BuyKind::Weapon &&
        request.kind != Presentation::BuyKind::Armor &&
        request.kind != Presentation::BuyKind::DefuseKit) return BuyCode::InvalidItem;
    if (dropForTeam && request.kind != Presentation::BuyKind::Weapon) return BuyCode::InvalidItem;
    if (request.kind == Presentation::BuyKind::Armor) {
        if (request.armorTier < 1 || request.armorTier > 2) return BuyCode::InvalidItem;
    } else if (request.kind == Presentation::BuyKind::Weapon) {
        const int idx = static_cast<int>(request.weapon);
        if (idx <= 0 || idx >= WeaponDB::kWeaponCount) return BuyCode::InvalidItem;
        const WeaponDef& def = WeaponDB::Get(request.weapon);
        if (def.price <= 0) return BuyCode::InvalidItem;
        if (def.slot == WeaponSlotKind::Melee) return BuyCode::InvalidItem;
        if (dropForTeam && def.slot != WeaponSlotKind::Primary && def.slot != WeaponSlotKind::Secondary)
            return BuyCode::InvalidItem;
    }

    if (request.kind == Presentation::BuyKind::DefuseKit && actor.team != Team::CT)
        return BuyCode::InvalidItem;

    if (!actor.alive) return BuyCode::PlayerDead;
    if (!IsBuyWindowOpen()) return BuyCode::WindowClosed;
    if (!IsActorInBuyZone(actorId)) return BuyCode::OutsideBuyZone;
    if (request.kind == Presentation::BuyKind::Weapon &&
        !WeaponDB::TeamAllowed(request.weapon, actor.team == Team::T)) {
        return BuyCode::TeamRestricted;
    }
    if (request.kind == Presentation::BuyKind::Weapon &&
        WeaponDB::RequiresLoadoutSelection(request.weapon) &&
        !WeaponDB::IsWeaponInLoadout(LoadoutForTeam(actor.team), request.weapon)) {
        return BuyCode::NotInLoadout;
    }

    {
        const bool isGrenade =
            request.kind == Presentation::BuyKind::Weapon &&
            WeaponDB::Get(request.weapon).slot == WeaponSlotKind::Grenade;
        if (!dropForTeam && !isGrenade && PurchaseQuantityOf(actor, request) > 0) {
            return BuyCode::AlreadyEquipped;
        }
    }

    if (request.kind == Presentation::BuyKind::Weapon) {
        const WeaponDef& def = WeaponDB::Get(request.weapon);
        if (def.slot == WeaponSlotKind::Grenade) {
            const int index = WeaponDB::GrenadeIndex(request.weapon);
            const int limit = WeaponDB::GrenadeLimit(request.weapon);
            const bool overPurchaseLimit = (mode_ != MatchMode::Practice) && (actor.grenadePurchases[index] >= limit);
            if (overPurchaseLimit || actor.CountGrenade(request.weapon) >= limit)
                return BuyCode::ItemLimitReached;
            if (actor.grenadeCount >= Player::MAX_GRENADES) return BuyCode::InventoryFull;
        }
    }

    const int price = PurchasePriceOf(request);
    if (price <= 0) return BuyCode::InvalidItem;
    if (actor.money < price) return BuyCode::InsufficientFunds;

    return BuyCode::Ok;
}

Presentation::BuyResult CS2DSimulation::ExecutePurchaseFor(
    ActorId actorId, const Presentation::BuyRequest& request, bool dropForTeam) {
    Presentation::BuyResult result;
    result.request = request;
    Player* actorPtr = FindActor(actorId);
    if (!actorPtr) {
        result.code = Presentation::BuyCode::PlayerDead;
        return result;
    }
    Player& actor = *actorPtr;
    result.code = EvaluatePurchaseFor(actorId, request, dropForTeam);
    if (mode_ == MatchMode::Practice) {
        actor.money = 16000;
    }
    result.moneyAfter = actor.money;
    result.quantityAfter = PurchaseQuantityOf(actor, request);

    if (result.code != Presentation::BuyCode::Ok) {
        if (dropForTeam) {
            SimEvent ev{};
            ev.type = SimEventType::BuyResult;
            ev.actorId = actorId;
            ev.buyRequest = request;
            ev.buyResult = result;
            ev.flagB = true;
            EmitSimEvent(std::move(ev));
        }
        return result;
    }

    Player::EquipmentRecord receipt;
    receipt.id = nextEquipmentId_++;
    receipt.epoch = purchaseEpoch_;
    receipt.buyer = actorId;
    receipt.skin = EquippedSkin(actorId,actor.team,request.weapon);
    receipt.paid = PurchasePriceOf(request);
    receipt.armorTier = request.kind == Presentation::BuyKind::Armor ? request.armorTier : 0;
    receipt.previousArmor = actor.armor;
    receipt.previousHelmet = actor.helmet;
    if (dropForTeam) {
        const auto& def = WeaponDB::Get(request.weapon);
        const float x = actor.x + std::cos(actor.aimAngle) * 40.0f;
        const float y = actor.y + std::sin(actor.aimAngle) * 40.0f;
        const bool clear = pathFinder_.IsWalkableWorld(x, y) &&
            visibility_.FirstBulletWallFraction(actor.x, actor.y, x, y) >= 1.0f;
        DroppedItem item{};
        item.id = request.weapon;
        item.x = clear ? x : actor.x;
        item.y = clear ? y : actor.y;
        item.magAmmo = def.magazine;
        item.reserveAmmo = Player::ReserveCapacity(def);
        item.hasAmmoState = true;
        item.equipment = receipt;
        item.autoPickupExcludedActor = actorId;
        item.pickupDelay = 0.8f;
        drops_.push_back(item);
        actor.money -= receipt.paid;
    } else if (request.kind == Presentation::BuyKind::DefuseKit) {
        actor.kitEquipment = receipt;
        actor.money -= 400;
        actor.hasDefuseKit = true;
    } else if (request.kind == Presentation::BuyKind::Armor) {
        actor.armorEquipment.push_back(receipt);
        const int tier  = request.armorTier;
        const int price = PurchasePriceOf(request);
        actor.money -= price;
        economy_.Clamp(actor.money);
        actor.armor = 100;
        if (tier == 2) actor.helmet = true;
        std::cout << "[Buy] " << (tier == 2 ? "护甲+头盔" : "护甲")
                  << " ($" << price << ") 余额 $" << actor.money << std::endl;
    } else {
        const int oldSlot = actor.weaponSlot;
        const WeaponId oldWeapon = actor.CurrentWeapon().id;
        const WeaponDef& def = WeaponDB::Get(request.weapon);
        switch (def.slot) {
            case WeaponSlotKind::Primary:
                DropWeaponToGround(actor, 0, actor.x, actor.y);
                actor.SetSlotWeapon(0, request.weapon);
                actor.equipment[0] = receipt;
                actor.fireStates[0] = {};
                actor.weaponSlot = 0;
                actor.LoadAmmoFromSlot();
                actor.reloading = false;
                actor.reloadTimer = 0.0f;
                actor.holdingC4 = false;
                break;
            case WeaponSlotKind::Secondary:
                DropWeaponToGround(actor, 1, actor.x, actor.y);
                actor.SetSlotWeapon(1, request.weapon);
                actor.equipment[1] = receipt;
                actor.fireStates[1] = {};
                actor.weaponSlot = 1;
                actor.LoadAmmoFromSlot();
                actor.reloading = false;
                actor.reloadTimer = 0.0f;
                actor.holdingC4 = false;
                break;
            case WeaponSlotKind::Melee:
                actor.weapons[2] = request.weapon;
                break;
            case WeaponSlotKind::Grenade:
                actor.grenadeEquipment[actor.grenadeCount] = receipt;
                actor.grenades[actor.grenadeCount++] = request.weapon;
                ++actor.grenadePurchases[WeaponDB::GrenadeIndex(request.weapon)];
                actor.SyncActiveGrenade();
                break;
        }
        if (def.slot == WeaponSlotKind::Primary || def.slot == WeaponSlotKind::Secondary) {
            actor.previousEquipSlot = oldSlot;
            actor.previousEquipWeapon = oldWeapon;
            actor.switchSoundWeapon = request.weapon;
            actor.switchSoundPending = true;
        }
        actor.money -= def.price;
        economy_.Clamp(actor.money);
        std::cout << "[Buy] " << def.name << " ($" << def.price
                  << ") 余额 $" << actor.money << std::endl;
        if (def.slot == WeaponSlotKind::Primary || def.slot == WeaponSlotKind::Secondary) {
            actor.scopeLevel = 0;
            actor.scopeEngagement = 0.0f;
            actor.scoped = false;
            SimEvent sr;
            sr.type = SimEventType::ScopeReset;
            sr.actorId = actorId;
            sr.scopeReason = Presentation::ScopeResetReason::WeaponChanged;
            EmitSimEvent(std::move(sr));
            if (mode_ == MatchMode::DeathMatch) {
                actor.dmLoadout.primary   = actor.weapons[0];
                actor.dmLoadout.secondary = actor.weapons[1];
                actor.dmLoadout.valid     = true;
            }
        }
    }

    if (mode_ == MatchMode::Practice) {
        actor.money = 16000;
    }
    result.moneyAfter = actor.money;
    result.quantityAfter = PurchaseQuantityOf(actor, request);

    SimEvent buyEv;
    buyEv.type = SimEventType::BuyResult;
    buyEv.actorId = actorId;
    buyEv.x = actor.x;
    buyEv.y = actor.y;
    buyEv.buyRequest = request;
    buyEv.buyResult = result;
    buyEv.flagB = dropForTeam;
    if (request.kind == Presentation::BuyKind::Weapon &&
        WeaponDB::Get(request.weapon).cls == WeaponClass::Grenade) {
        buyEv.flagD = true;
        buyEv.intParam = actor.grenadePurchases[WeaponDB::GrenadeIndex(request.weapon)];
        buyEv.amount = static_cast<float>(GetRoundNumber());
    }
    EmitSimEvent(std::move(buyEv));

    return result;
}

bool CS2DSimulation::TryBuyFor(ActorId actorId, WeaponId id) {
    Presentation::BuyRequest r;
    r.kind   = Presentation::BuyKind::Weapon;
    r.weapon = id;
    return ExecutePurchaseFor(actorId, r).code == Presentation::BuyCode::Ok;
}

bool CS2DSimulation::TryBuyArmorFor(ActorId actorId, int tier) {
    Presentation::BuyRequest r;
    r.kind      = Presentation::BuyKind::Armor;
    r.weapon    = WeaponId::None;
    r.armorTier = tier;
    return ExecutePurchaseFor(actorId, r).code == Presentation::BuyCode::Ok;
}

// ============================================================================
// 出生点
// ============================================================================

bool CS2DSimulation::TryPlaceAtSpawn(Player& actor, Team team, bool preferSafe) {
    if (!world_) return false;

    std::vector<Vec2> origins;
    const auto candidates = world_->SpawnsForTeam(team == Team::CT);
    if (mode_ == MatchMode::DeathMatch && !world_->GetDeathmatchSpawnPoints().empty()) {
        const auto& points = world_->GetDeathmatchSpawnPoints();
        origins.reserve(points.size());
        for (const auto& point : points) origins.push_back({point.x, point.y});
        // Independent of the player's nominal team. Each spawn uses a fresh
        // random ordering, preserving the existing terrain/actor safety checks.
        std::shuffle(origins.begin(), origins.end(), rng_);
    } else if (mode_ == MatchMode::DeathMatch && !world_->GetSpawnPoints().empty()) {
        // Compatibility for user-authored maps without a deathmatch layer.
        for (const auto& point : world_->GetSpawnPoints()) origins.push_back({point.x, point.y});
        std::shuffle(origins.begin(), origins.end(), rng_);
    } else if (!candidates.empty()) {
        const auto first = std::uniform_int_distribution<size_t>(0, candidates.size() - 1)(rng_);
        for (size_t i = 0; i < candidates.size(); ++i) {
            const auto& spawn = *candidates[(first + i) % candidates.size()];
            origins.push_back({spawn.x, spawn.y});
        }
    } else {
        origins.push_back({world_->GetMapPixelW() * .5f, world_->GetMapPixelH() * .5f});
    }

    std::optional<Vec2> contested;
    const auto place = [&](Vec2 p) {
        actor.x = p.x;
        actor.y = p.y;
    };
    const auto tryPoint = [&](Vec2 p) {
        if (!CanPlaceActorAt(actor, p.x, p.y)) return false;
        if (preferSafe && IsEnemyNearby(p.x, p.y, 120.0f, team, actor.id)) {
            if (!contested) contested = p;
            return false;
        }
        place(p);
        return true;
    };

    for (const auto origin : origins)
        if (tryPoint(origin)) return true;

    // When authored points are occupied, spread into the nearby walkable spawn area.
    for (int ring = 1; ring <= 6; ++ring) {
        const float distance = ring * (actor.size + 1.0f);
        constexpr int directions = 12;
        for (const auto origin : origins) {
            for (int i = 0; i < directions; ++i) {
                const float angle = (i + (ring % 2) * .5f) * (2 * Tuning::Pi / directions);
                if (tryPoint({origin.x + std::cos(angle) * distance,
                              origin.y + std::sin(angle) * distance})) return true;
            }
        }
    }
    if (contested) {
        place(*contested);
        return true;
    }

    // Maps with invalid or sparse spawn markers still need a free, fully walkable spot.
    const float tileSize = static_cast<float>(std::min(world_->GetTileWidth(), world_->GetTileHeight()));
    const float step = std::max(1.0f, std::min(Tuning::PathAgentRadius, tileSize));
    const auto bounds = ActorCollision::Actor(0, 0, actor.size, actor.collisionAngle).bounds;
    for (float y = -bounds.top; y + bounds.bottom <= world_->GetMapPixelH(); y += step) {
        for (float x = -bounds.left; x + bounds.right <= world_->GetMapPixelW(); x += step) {
            if (tryPoint({x, y})) return true;
        }
    }
    if (!contested) return false;
    place(*contested);
    return true;
}

void CS2DSimulation::SpawnPlayer(Player& actor) {
    const ActorId actorId = ActorIdOf(actor);
    const bool isLocal = (actorId == localActorId_);
    if (isLocal) actor.team = desiredPlayerTeam_;
    if (!TryPlaceAtSpawn(actor, actor.team, true)) {
        actor.alive = false;
        return;
    }
    if (mode_ == MatchMode::DeathMatch && isLocal)
        ++purchaseEpoch_;
    ResetFootstepStride(actor);

    actor.aimKick = 0.0f;
    actor.fireStates = {};
    actor.equipment = {};
    actor.grenadeEquipment = {};
    actor.armorEquipment.clear();
    actor.kitEquipment = {};
    actor.hasDefuseKit = false;
    actor.recoilRecoveryTimer = 0.0f;
    actor.holdingC4 = false;
    actor.plantProgress = 0.0f;
    actor.defuseProgress = 0.0f;
    actor.respawnTimer = 0.0f;
    actor.flashTimer = 0.0f;
    actor.flashPeak = 0.0f;
    actor.scopeLevel = 0;
    actor.scopeEngagement = 0.0f;
    actor.scoped = false;

    actor.alive = true;
    actor.health = 100;
    actor.maxHealth = 100;
    actor.vx = actor.vy = 0.0f;
    actor.shootCooldown = 0.0f;
    if (mode_ == MatchMode::DeathMatch)
        actor.money = 16000;
    actor.animState = AnimState::Idle;
    actor.animTimer = 0.0f;
    actor.deathTimer = 0.0f;
    actor.fireExposure = 0.0f;
    actor.shootAnimTimer = 0.0f;
    actor.spriteKey = (actor.team == Team::CT) ? 0 : 1;

    const WeaponId startingPistol = LoadoutForTeam(actor.team).starting;
    actor.weapons[0] = WeaponId::None;
    actor.weapons[1] = startingPistol;
    actor.weapons[2] = WeaponId::Knife;
    actor.weapons[3] = WeaponId::None;
    actor.weapons[4] = WeaponId::None;
    actor.grenadeCount = 0;
    actor.grenadePurchases = {};
    actor.grenadeSlot = 0;
    for (int gi = 0; gi < Player::MAX_GRENADES; ++gi)
        actor.grenades[gi] = WeaponId::None;
    actor.weaponSlot = 1;
    actor.previousEquipSlot = 2;
    actor.previousEquipWeapon = WeaponId::Knife;
    actor.armor = 0;
    actor.helmet = false;

    const WeaponDef& w = WeaponDB::Get(actor.weapons[1]);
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

    if (mode_ == MatchMode::DeathMatch && actor.dmLoadout.valid) {
        const auto& teamLoadout = LoadoutForTeam(actor.team);
        const bool isT = (actor.team == Team::T);
        auto validDmWeapon = [&](WeaponId wid) {
            if (wid == WeaponId::None) return false;
            if (!WeaponDB::TeamAllowed(wid, isT)) return false;
            return !WeaponDB::RequiresLoadoutSelection(wid) ||
                   WeaponDB::IsWeaponInLoadout(teamLoadout, wid);
        };
        if (validDmWeapon(actor.dmLoadout.primary)) {
            actor.SetSlotWeapon(0, actor.dmLoadout.primary);
        }
        if (validDmWeapon(actor.dmLoadout.secondary)) {
            actor.SetSlotWeapon(1, actor.dmLoadout.secondary);
        } else {
            actor.SetSlotWeapon(1, startingPistol);
        }
        actor.weaponSlot = (actor.weapons[0] != WeaponId::None) ? 0 : 1;
        actor.LoadAmmoFromSlot();
    }

    actor.lastGun = actor.CurrentWeapon().id;
    for (int slot = 0; slot < 5; ++slot)
        if (actor.weapons[slot] != WeaponId::None) {
            actor.equipment[slot].id = nextEquipmentId_++;
            actor.equipment[slot].epoch = purchaseEpoch_;
            actor.equipment[slot].skin = EquippedSkin(actor.id,actor.team,actor.weapons[slot]);
        }
    actor.reloading = false;
    actor.reloadTimer = 0.0f;
    actor.stealth = false;

    actor.aimDistance = Tuning::InitialAimDistance;
    actor.aimWorldX = actor.x + std::cos(actor.aimAngle) * actor.aimDistance;
    actor.aimWorldY = actor.y + std::sin(actor.aimAngle) * actor.aimDistance;

    SimEvent ev;
    ev.type = SimEventType::ActorSpawned;
    ev.actorId = actorId;
    ev.x = actor.x;
    ev.y = actor.y;
    ev.team = actor.team;
    EmitSimEvent(std::move(ev));
}

void CS2DSimulation::SpawnBOT(Player& bot, Team team) {
    bot.team = team;
    if (!TryPlaceAtSpawn(bot, team, true)) {
        bot.alive = false;
        return;
    }
    ResetFootstepStride(bot);
    bot.aimKick = 0.0f;
    bot.fireStates = {};
    bot.equipment = {};
    bot.grenadeEquipment = {};
    bot.armorEquipment.clear();
    bot.kitEquipment = {};
    bot.hasDefuseKit = false;
    bot.recoilRecoveryTimer = 0.0f;
    bot.alive = true;
    bot.respawnTimer = 0.0f;
    bot.health = 100;
    bot.maxHealth = 100;
    bot.vx = bot.vy = 0.0f;
    bot.shootCooldown = 0.0f;
    if (bot.name.empty()) {
        bot.name = kBotNicknames[nextBotNameIndex_ % kBotNicknameCount];
        ++nextBotNameIndex_;
    }
    bot.animState = AnimState::Idle;
    bot.animTimer = 0.0f;
    bot.deathTimer = 0.0f;
    bot.fireExposure = 0.0f;
    bot.shootAnimTimer = 0.0f;
    bot.ammo = 30;
    bot.maxAmmo = 30;
    bot.reloading = false;
    bot.reloadTimer = 0.0f;
    bot.stealth = false;
    bot.scopeLevel = 0;
    bot.scopeEngagement = 0.0f;
    bot.scoped = false;

    if (team == Team::CT) {
        bot.spriteKey = 0;
        bot.weapons[1] = WeaponId::USP_S;
    } else {
        bot.spriteKey = 1 + static_cast<int>(rng_() % 2);
        bot.weapons[1] = WeaponId::Glock18;
    }
    bot.weapons[0] = WeaponId::None;
    bot.weapons[2] = WeaponId::Knife;

    {
        const int r = static_cast<int>(rng_() % 100);
        if (team == Team::T) {
            bot.weapons[3] = (r < 50)   ? WeaponId::GrenadeHE
                             : (r < 80) ? WeaponId::GrenadeFlash
                                        : WeaponId::GrenadeSmoke;
        } else {
            bot.weapons[3] = (r < 40)   ? WeaponId::GrenadeHE
                             : (r < 80) ? WeaponId::GrenadeSmoke
                                        : WeaponId::GrenadeFlash;
        }
    }
    bot.grenadeCount = 0;
    bot.grenadePurchases = {};
    bot.grenadeSlot = 0;
    for (int gi = 0; gi < Player::MAX_GRENADES; ++gi)
        bot.grenades[gi] = WeaponId::None;
    bot.weapons[3] = WeaponId::None;
    bot.weaponSlot = 1;
    bot.armor = 0;
    bot.helmet = false;

    const WeaponDef& bw = WeaponDB::Get(bot.weapons[1]);
    bot.ammo = bw.magazine;
    bot.maxAmmo = bw.magazine;
    bot.reserve = Player::ReserveCapacity(bw);
    for (int sl = 0; sl < 5; ++sl) {
        if (bot.weapons[sl] == WeaponId::None)
            bot.ClearSlotWeapon(sl);
        else
            bot.SetSlotWeapon(sl, bot.weapons[sl]);
    }
    bot.SaveAmmoToSlot();
    bot.lastGun = bot.CurrentWeapon().id;
    for (int slot = 0; slot < 5; ++slot)
        if (bot.weapons[slot] != WeaponId::None) {
            bot.equipment[slot].id = nextEquipmentId_++;
            bot.equipment[slot].epoch = purchaseEpoch_;
        }
    bot.aimAngle = angleDist_(rng_);
}

void CS2DSimulation::RespawnBOT(Player& bot) {
    SpawnBOT(bot, bot.team);
    if (IsDeathMatch()) BotBuyLoadout(bot);
}

// ============================================================================
// 武器
// ============================================================================

void CS2DSimulation::QuickSwitchWeaponFor(ActorId actorId) {
    const Player* actorPtr = FindActor(actorId);
    if (!actorPtr || !actorPtr->alive) return;
    const Player& actor = *actorPtr;
    int slot = actor.previousEquipSlot;
    const WeaponId weapon = actor.previousEquipWeapon;
    if (slot == 3) {
        int grenade = -1;
        for (int i = 0; i < actor.grenadeCount; ++i) if (actor.grenades[i] == weapon) grenade = i;
        if (grenade < 0) slot = 2;
        else {
            SwitchWeaponSlotFor(actorId, 3, grenade);
            return;
        }
    } else if (slot == 4) {
        if (!ActorCarriesC4(actor)) slot = 2;
    } else if (slot < 0 || slot > 2 || actor.weapons[slot] != weapon) slot = 2;
    SwitchWeaponSlotFor(actorId, slot);
}

std::array<int, CS2DSimulation::Player::MAX_GRENADES>
CS2DSimulation::Player::GrenadeSelectionOrder() const {
    std::array<int, MAX_GRENADES> indices{0, 1, 2, 3};
    std::stable_sort(indices.begin(), indices.begin() + grenadeCount, [&](int a, int b) {
        return grenades[a] < grenades[b];
    });
    return indices;
}

void CS2DSimulation::SelectGrenadeFor(ActorId actorId, WeaponId id) {
    const Player* actor = FindActor(actorId);
    if (!actor || !actor->alive || id == WeaponId::None) return;
    if (actor->weaponSlot == 3 && actor->ActiveGrenade() == id) return;
    for (int i = 0; i < actor->grenadeCount; ++i) {
        if (actor->grenades[i] != id) continue;
        SwitchWeaponSlotFor(actorId, 3, i);
        return;
    }
}

void CS2DSimulation::CycleWeaponFor(ActorId actorId, int steps) {
    const Player* actor = FindActor(actorId);
    if (!actor || !actor->alive || steps == 0) return;
    struct Selection { int slot; int grenade; };
    std::array<Selection, 4 + Player::MAX_GRENADES> choices{};
    int count = 0;
    for (int slot = 0; slot < 3; ++slot) {
        if (actor->weapons[slot] != WeaponId::None) choices[count++] = {slot, -1};
    }
    const auto order = actor->GrenadeSelectionOrder();
    for (int i = 0; i < actor->grenadeCount; ++i) choices[count++] = {3, order[i]};
    if (ActorCarriesC4(*actor)) choices[count++] = {4, -1};
    if (count == 0) return;

    int current = steps > 0 ? -1 : 0;
    for (int i = 0; i < count; ++i) {
        if (choices[i].slot == actor->weaponSlot &&
            (choices[i].slot != 3 || choices[i].grenade == actor->grenadeSlot)) {
            current = i;
            break;
        }
    }
    const auto next = choices[(current + steps % count + 2 * count) % count];
    SwitchWeaponSlotFor(actorId, next.slot, next.grenade);
}

void CS2DSimulation::SwitchWeaponSlotFor(ActorId actorId, int slot, int grenadeIndex) {
    if (slot < 0 || slot > 4 || round_.IsHalftime()) return;
    Player* actorPtr = FindActor(actorId);
    if (!actorPtr || !actorPtr->alive) return;
    Player& actor = *actorPtr;

    if (slot == 4) {
        if (!ActorCarriesC4(actor)) return;
        actor.weapons[4] = WeaponId::C4;
        actor.equipment[4] = {};
        actor.equipment[4].id = c4EquipmentId_;
        actor.equipment[4].epoch = purchaseEpoch_;
    } else if (slot == 3) {
        if (actor.grenadeCount <= 0) return;
        if (grenadeIndex < 0) {
            const auto order = actor.GrenadeSelectionOrder();
            const auto end = order.begin() + actor.grenadeCount;
            const auto current = std::find(order.begin(), end, actor.grenadeSlot);
            grenadeIndex = slot == actor.weaponSlot && current != end
                ? order[(current - order.begin() + 1) % actor.grenadeCount] : order[0];
        }
        if (grenadeIndex >= actor.grenadeCount) return;
    } else if (actor.weapons[slot] == WeaponId::None) {
        return;
    }
    if (slot == actor.weaponSlot && (slot != 3 || grenadeIndex == actor.grenadeSlot)) return;

    if (slot == 3 && actor.weaponSlot != 3) {
        actor.prevWeaponSlot = actor.weaponSlot;
    }

    actor.SaveAmmoToSlot();

    actor.previousEquipSlot = actor.weaponSlot;
    actor.previousEquipWeapon = actor.CurrentWeapon().id;
    if (slot == 3) actor.grenadeSlot = grenadeIndex;
    actor.weaponSlot = slot;
    actor.reloading   = false;
    actor.reloadTimer = 0.0f;
    actor.holdingC4 = (slot == 4);
    actor.scopeLevel = 0;
    actor.scopeEngagement = 0.0f;
    actor.scoped = false;

    {
        SimEvent sr;
        sr.type = SimEventType::ScopeReset;
        sr.actorId = actorId;
        sr.scopeReason = Presentation::ScopeResetReason::WeaponChanged;
        EmitSimEvent(std::move(sr));
    }

    EmitSound(SoundEventType::WeaponSwitch, actor.x, actor.y, actor.team, actorId);

    if (slot == 4) {
        actor.ammo = 1;
        actor.maxAmmo = 1;
        actor.reserve = 0;
        actor.switchSoundWeapon = WeaponId::C4;
        actor.switchSoundPending = true;
        return;
    }
    if (slot == 3) {
        actor.SyncActiveGrenade();
        actor.ammo = 1;
        actor.maxAmmo = 1;
        actor.reserve = 0;
        actor.switchSoundWeapon = actor.ActiveGrenade();
        actor.switchSoundPending = true;
        return;
    }

    actor.LoadAmmoFromSlot();
    actor.switchSoundWeapon = actor.weapons[slot];
    actor.switchSoundPending = true;
}

std::string CS2DSimulation::GetWeaponName() const {
    return GetWeaponNameFor(LocalActor());
}

std::string CS2DSimulation::GetWeaponNameFor(const Player& p) const {
    return WeaponDB::Get(p.CurrentWeapon().id).name;
}

// ============================================================================
// 每帧更新（Step / StepActors）
// ============================================================================

void CS2DSimulation::Step(float dt, const std::vector<InputCmd>& cmds) {
    std::vector<std::pair<ActorId, ActorInput>> actorInputs;
    actorInputs.reserve(cmds.size());

    for (const auto& cmd : cmds) {
        Player* actor = FindActor(cmd.actorId);
        if (!actor || !actor->IsHuman()) continue;

        actor->hasLagComp = cmd.hasLagComp;
        actor->lagCompTargetTick = cmd.lagCompTargetTick;

        if (cmd.Has(InputButton::Drop))        DropCurrentWeaponFor(cmd.actorId);
        if (cmd.Has(InputButton::QuickSwitch)) QuickSwitchWeaponFor(cmd.actorId);
        if (cmd.Has(InputButton::ToggleC4))    ToggleHoldC4For(cmd.actorId);
        if (cmd.switchSlot >= 0)               SwitchWeaponSlotFor(cmd.actorId, cmd.switchSlot, cmd.grenadeIndex);

        if (cmd.buyWeapon > 0 && cmd.buyWeapon < WeaponDB::kWeaponCount) {
            Presentation::BuyRequest req;
            req.kind = Presentation::BuyKind::Weapon;
            req.weapon = static_cast<WeaponId>(cmd.buyWeapon);
            ExecutePurchaseFor(cmd.actorId, req);
        }
        if (cmd.buyArmorTier > 0) {
            Presentation::BuyRequest req;
            req.kind = Presentation::BuyKind::Armor;
            req.armorTier = static_cast<int>(cmd.buyArmorTier);
            ExecutePurchaseFor(cmd.actorId, req);
        }
        if (cmd.buyKit) {
            Presentation::BuyRequest req;
            req.kind = Presentation::BuyKind::DefuseKit;
            ExecutePurchaseFor(cmd.actorId, req);
        }

        if (cmd.Has(InputButton::ScopeToggle) && actor->alive && !actor->reloading) {
            const WeaponDef& def = actor->CurrentWeapon();
            if (def.scoped && (def.automatic || actor->shootCooldown <= 0.0f)) {
                actor->scopeLevel = (actor->scopeLevel + 1) % Presentation::kScopeLevelCount;
                actor->scoped = (actor->scopeLevel > 0);
                actor->scopeEngagement = actor->scoped ? 1.0f : 0.0f;
            }
        }

        actorInputs.emplace_back(cmd.actorId, cmd.ToActorInput());
    }

    StepActors(dt, actorInputs);
}

void CS2DSimulation::UpdateHumanActor(Player& actor, float dt, const ActorInput& input) {
    const ActorId actorId = ActorIdOf(actor);
    const bool isLocal = (actorId == localActorId_);
    const bool frozen  = (mode_ != MatchMode::DeathMatch) && round_.IsFrozen();
    const bool canAct  = !frozen;
    const bool canMove = !frozen;

    float targetWorldX = actor.aimWorldX;
    float targetWorldY = actor.aimWorldY;
    if (input.hasAimWorld) {
        if (input.aimIsRelative) {
            targetWorldX = actor.x + input.aimWorldX;
            targetWorldY = actor.y + input.aimWorldY;
        } else {
            targetWorldX = input.aimWorldX;
            targetWorldY = input.aimWorldY;
        }
        SetActorAimTarget(actorId, targetWorldX, targetWorldY);
    }

    actor.aimWorldX = targetWorldX;
    actor.aimWorldY = targetWorldY;
    actor.interactHeld = input.interact && canAct;
    actor.fireHeld     = input.fire && canAct;
    actor.stealth = input.stealth && canAct;

    if (canAct && input.reload && !actor.reloading) {
        if ((actor.weaponSlot == 0 || actor.weaponSlot == 1) &&
            actor.ammo < actor.maxAmmo && actor.reserve > 0) {
            StartReload(actor);
        }
    }

    if (actor.alive && canMove) {
        UpdatePlayerMovement(actor, dt, input.moveUp, input.moveLeft, input.moveDown, input.moveRight, actor.stealth);
        if (input.hasAimWorld && input.aimIsRelative) {
            targetWorldX = actor.x + input.aimWorldX;
            targetWorldY = actor.y + input.aimWorldY;
            actor.aimWorldX = targetWorldX;
            actor.aimWorldY = targetWorldY;
        }
        UpdatePlayerShooting(actor, dt, input.fire, targetWorldX, targetWorldY);
    } else {
        actor.vx = actor.vy = 0.0f;
        if (actor.alive && frozen && input.hasAimWorld) {
            actor.aimAngle = std::atan2(targetWorldY - actor.y, targetWorldX - actor.x);
            actor.stealth = false;
        }
        if (mode_ == MatchMode::DeathMatch && !actor.alive) {
            actor.respawnTimer = std::max(0.0f, actor.respawnTimer - dt);
            if (isLocal) botRespawnTimer_ = actor.respawnTimer;
            if (actor.respawnTimer <= 0.0f) SpawnPlayer(actor);
        }
    }

    if (canAct && input.interact && !actor.prevInteract && actor.alive) {
        const bool busyDefusing = (mode_ == MatchMode::BombDefusal && bombPlanted_ &&
                                   actor.defuseProgress > 0.0f);
        if (!busyDefusing) TryPickupDropsFor(actorId, true);
    }
    actor.prevInteract = input.interact;
}

void CS2DSimulation::StepActors(float dt, const std::vector<std::pair<ActorId, ActorInput>>& inputs) {
    ++traceTick_;
    for (auto& a : actors_) {
        a.dryFireCooldown = std::max(0.0f, a.dryFireCooldown - dt);
    }

    if (!world_) return;

    EnsureBotAi();
    clockSec_ += dt;

    auto findInput = [&](ActorId id) -> const ActorInput* {
        for (const auto& entry : inputs) {
            if (entry.first == id) return &entry.second;
        }
        return nullptr;
    };

    if (const ActorInput* localIn = findInput(localActorId_)) {
        if (localIn->hasAimWorld) {
            const auto& local = LocalActor();
            const float ax = localIn->aimIsRelative ? (local.x + localIn->aimWorldX) : localIn->aimWorldX;
            const float ay = localIn->aimIsRelative ? (local.y + localIn->aimWorldY) : localIn->aimWorldY;
            SetActorAimTarget(localActorId_, ax, ay);
        }
    }

    for (auto& actor : actors_) {
        if (!actor.IsHuman()) continue;
        actor.RecoverBallistics(dt);
        actor.recoilRecoveryTimer = std::max(0.0f, actor.recoilRecoveryTimer - dt);
        if (actor.recoilRecoveryTimer <= 0.0f)
            actor.aimKick *= std::exp(-actor.CurrentWeapon().recoilRecoverPerSec * dt);
    }

    for (auto& actor : actors_) {
        if (!actor.switchSoundPending) continue;
        actor.switchSoundPending = false;
        if (actor.switchSoundWeapon != WeaponId::None) {
            SimEvent ev;
            ev.type = SimEventType::WeaponSwitched;
            ev.actorId = ActorIdOf(actor);
            ev.weapon = actor.switchSoundWeapon;
            ev.x = actor.x;
            ev.y = actor.y;
            EmitSimEvent(std::move(ev));
        }
        actor.switchSoundWeapon = WeaponId::None;
    }

    UpdateRoundFlow(dt);
    UpdateTeamContacts(dt);
    for (auto& intel : teamIntel_) intel.Update(dt);
    UpdateAreaControl(dt);

    const bool frozen  = (mode_ != MatchMode::DeathMatch) && round_.IsFrozen();
    const bool canMove = !frozen;

    for (auto& actor : actors_) {
        if (!actor.IsHuman()) continue;
        const ActorInput* in = findInput(actor.id);
        ActorInput idleInput;
        idleInput.hasAimWorld = false;
        UpdateHumanActor(actor, dt, in ? *in : idleInput);
    }

    UpdateBombItem(dt);

    if (canMove && IsPractice()) {
        UpdatePracticeBots(dt);
    } else if (canMove) {
        UpdateBOTs(dt);
    } else {
        for (auto& actor : actors_) {
            if (actor.IsBot()) { actor.vx = actor.vy = 0.0f; }
        }
    }

    for (auto& actor : actors_) {
        if (!actor.IsActive()) continue;
        if (!actor.alive) {
            actor.footstepStride = 0.0f;
            actor.footstepLastValid = false;
            continue;
        }
        const bool positional = !(actor.IsHuman() && ActorIdOf(actor) == localActorId_);
        AccumulateFootstep(actor, positional);
    }

    if (!IsPractice()) {
        CoachUpdate(dt);
        UpdateBotBuy(dt);
    }

    if (IsPractice()) UpdatePractice(dt);
    UpdateBullets(dt);
    UpdateGrenades(dt);
    UpdateObjective(dt);
    CheckWinConditions();

    auto updateAnim = [](Player& p) {
        if (!p.alive) {
            p.animState = AnimState::Dead;
        } else if (p.shootAnimTimer > 0.0f) {
            p.animState = AnimState::Shoot;
        } else if (std::abs(p.vx) > 10.0f || std::abs(p.vy) > 10.0f) {
            p.animState = AnimState::Walk;
        } else {
            p.animState = AnimState::Idle;
        }
    };

    for (auto& actor : actors_) {
        if (!actor.IsActive()) continue;
        if (actor.alive) {
            if (actor.shootAnimTimer > 0.0f) actor.shootAnimTimer -= dt;
        } else {
            actor.deathTimer += dt;
        }
        actor.animTimer += dt;
        updateAnim(actor);
        UpdateReload(actor, dt);
        if (mode_ == MatchMode::DeathMatch) {
            actor.money = 16000;
        }
        if (actor.IsHuman()) {
            const ActorInput* in = findInput(actor.id);
            actor.prevMouseDown = in ? in->fire : false;
        }
    }

    for (auto& d : drops_) {
        d.fireState.Recover(dt);
        if (d.pickupDelay > 0.0f) d.pickupDelay -= dt;
        if (IsDeathMatch()) d.life -= dt;
    }
    drops_.erase(std::remove_if(drops_.begin(), drops_.end(), [this](const DroppedItem& d) {
        return (d.id == WeaponId::None && !d.defuseKit) || (IsDeathMatch() && d.life <= 0.f);
    }), drops_.end());
    if (!drops_.empty()) {
        // 每帧统一执行一次自动拾取（先存活真人、再存活 BOT），避免无存活真人时全图 BOT 丧失拾取
        TryPickupDropsFor(kInvalidActorId, false);
    }

    for (auto& fx : blasts_) fx.life -= dt;
    blasts_.erase(std::remove_if(blasts_.begin(), blasts_.end(),
                                 [](const BlastFx& b) { return b.life <= 0.0f; }),
                  blasts_.end());

    for (auto& e : killFeed_) e.life -= dt;
    killFeed_.erase(std::remove_if(killFeed_.begin(), killFeed_.end(),
                                   [](const KillFeedEntry& e) { return e.life <= 0.0f; }),
                    killFeed_.end());
}

// ============================================================================
// 脚步
// ============================================================================

void CS2DSimulation::ResetFootstepStride() {
    for (auto& actor : actors_) ResetFootstepStride(actor);
}

void CS2DSimulation::ResetFootstepStride(Player& actor) {
    actor.lastFootstepTime = -1.f;
    actor.footstepStride = 0.0f;
    actor.footstepLastValid = false;
}

int CS2DSimulation::AccumulateFootstep(Player& actor, bool positional) {
    if (!actor.alive || actor.stealth) {
        actor.footstepStride = 0.0f;
        actor.footstepLastValid = false;
        return 0;
    }
    if (!actor.footstepLastValid) {
        actor.footstepLastX = actor.x;
        actor.footstepLastY = actor.y;
        actor.footstepLastValid = true;
        return 0;
    }
    const float dx = actor.x - actor.footstepLastX, dy = actor.y - actor.footstepLastY;
    actor.footstepLastX = actor.x;
    actor.footstepLastY = actor.y;
    const float moved = std::sqrt(dx * dx + dy * dy);
    if (moved > Tuning::PlayerSize * 40.0f) {
        actor.footstepStride = 0.0f;
        return 0;
    }
    if (moved <= .001f) return 0;
    if (clockSec_ - actor.lastFootstepTime > .75f || actor.lastFootstepTime > clockSec_)
        actor.footstepStride = std::max(actor.footstepStride, Tuning::FootstepStride - 3.0f);
    actor.footstepStride += moved;
    if (actor.footstepStride < Tuning::FootstepStride) return 0;

    // Discard extra whole strides after a frame hitch to avoid clustered sounds.
    actor.footstepStride = std::fmod(actor.footstepStride, Tuning::FootstepStride);
    actor.lastFootstepTime = clockSec_;
    ++actor.footstepCount;
    SimEvent ev;
    ev.type = SimEventType::FootstepEvent;
    ev.actorId = ActorIdOf(actor);
    ev.x = actor.x;
    ev.y = actor.y;
    ev.intParam = 1;
    ev.flagA = positional;
    EmitSimEvent(std::move(ev));
    OnFootstepSound(actor, actor.x, actor.y);
    return 1;
}

void CS2DSimulation::GetTeamSpawnCenter(Team team, float& outX, float& outY) const {
    outX = world_ ? world_->GetMapPixelW() * 0.5f : 0.0f;
    outY = world_ ? world_->GetMapPixelH() * 0.5f : 0.0f;
    if (!world_) return;
    const auto spawns = world_->SpawnsForTeam(team == Team::CT);
    if (spawns.empty()) return;
    float sx = 0.0f, sy = 0.0f;
    for (const auto* s : spawns) { sx += s->x; sy += s->y; }
    outX = sx / static_cast<float>(spawns.size());
    outY = sy / static_cast<float>(spawns.size());
}

CS2DSimulation::RefundQuote CS2DSimulation::EvaluateRefundFor(ActorId actorId, const Presentation::BuyRequest& request) const {
    RefundQuote quote;
    const Player* actorPtr = FindActor(actorId);
    if (!actorPtr || !actorPtr->alive) {
        quote.reason = "阵亡后无法退款";
        return quote;
    }
    const Player& actor = *actorPtr;
    if (!IsBuyWindowOpen()) {
        quote.reason = "购买时限已结束";
        return quote;
    }
    // Full-map shopping in deathmatch does not extend the refund area.
    bool inZone = world_ && (IsPractice() || InTeamBuyZone(*world_, actor));
    if (world_ && world_->GetBuyZones().empty()) {
        inZone = false;
        for (const auto* spawn : world_->SpawnsForTeam(actor.team == Team::CT))
            inZone = inZone || std::hypot(actor.x - spawn->x, actor.y - spawn->y) <= 80;
    }
    if (!inZone) {
        quote.reason = "返回本方出生点退款";
        return quote;
    }
    auto consider = [&](const Player::EquipmentRecord& record) {
        if (record.id && record.epoch == purchaseEpoch_ && record.buyer == actorId && !record.used) {
            ++quote.quantity;
            quote.amount = record.paid;
        }
    };
    if (request.kind == Presentation::BuyKind::DefuseKit && actor.hasDefuseKit)
        consider(actor.kitEquipment);
    if (request.kind == Presentation::BuyKind::Armor && !actor.armorEquipment.empty()) {
        const auto& record = actor.armorEquipment.back();
        if (record.armorTier == request.armorTier)
            consider(record);
    }
    if (request.kind == Presentation::BuyKind::Weapon) {
        for (int slot = 0; slot < 3; ++slot)
            if (actor.weapons[slot] == request.weapon)
                consider(actor.equipment[slot]);
        for (int i = 0; i < actor.grenadeCount; ++i)
            if (actor.grenades[i] == request.weapon)
                consider(actor.grenadeEquipment[i]);
    }
    if (!quote.amount)
        quote.reason = "只能退还本回合自购且未使用的装备";
    else if (actor.money + quote.amount > 16000) {
        quote.amount = quote.quantity = 0;
        quote.reason = "退款后会超出金钱上限";
    }
    return quote;
}

bool CS2DSimulation::ExecuteRefundFor(ActorId actorId, const Presentation::BuyRequest& request) {
    const auto quote = EvaluateRefundFor(actorId, request);
    if (quote.amount <= 0)
        return false;
    Player* actorPtr = FindActor(actorId);
    if (!actorPtr) return false;
    Player& actor = *actorPtr;
    if (request.kind == Presentation::BuyKind::DefuseKit) {
        actor.hasDefuseKit = false;
        actor.kitEquipment = {};
    } else if (request.kind == Presentation::BuyKind::Armor) {
        const auto receipt = actor.armorEquipment.back();
        actor.armor = receipt.previousArmor;
        actor.helmet = receipt.previousHelmet;
        actor.armorEquipment.pop_back();
    } else {
        if (WeaponDB::Get(request.weapon).cls == WeaponClass::Grenade) {
            int selected = -1;
            std::uint64_t newest = 0;
            for (int i = 0; i < actor.grenadeCount; ++i) {
                const auto& record = actor.grenadeEquipment[i];
                if (actor.grenades[i] == request.weapon && record.buyer == actorId &&
                    record.epoch == purchaseEpoch_ && !record.used && record.id > newest) {
                    selected = i;
                    newest = record.id;
                }
            }
            if (selected < 0) return false;
            auto& purchases = actor.grenadePurchases[WeaponDB::GrenadeIndex(request.weapon)];
            if (purchases > 0) --purchases;
            const int previousIndex = actor.grenadeSlot;
            actor.grenadeSlot = selected;
            actor.ConsumeActiveGrenade();
            actor.grenadeSlot = std::min(previousIndex, std::max(0, actor.grenadeCount - 1));
            actor.SyncActiveGrenade();
        } else {
            for (int slot = 0; slot < 3; ++slot) {
                if (actor.weapons[slot] == request.weapon) {
                    actor.ClearSlotWeapon(slot);
                    actor.equipment[slot] = {};
                    actor.fireStates[slot] = {};
                }
            }
        }
        if (actor.weapons[actor.weaponSlot] == WeaponId::None)
            EquipFallbackWeaponFor(actor);
        actor.previousEquipSlot = 2;
        actor.previousEquipWeapon = WeaponId::Knife;
        actor.reloading = false;
        actor.reloadTimer = 0.0f;
        actor.scopeLevel = 0;
        actor.scopeEngagement = 0.0f;
        actor.scoped = false;
        SimEvent sr;
        sr.type = SimEventType::ScopeReset;
        sr.actorId = actorId;
        sr.scopeReason = Presentation::ScopeResetReason::WeaponChanged;
        EmitSimEvent(std::move(sr));
    }
    actor.money += quote.amount;
    if (request.kind == Presentation::BuyKind::Weapon &&
        WeaponDB::Get(request.weapon).cls == WeaponClass::Grenade) {
        SimEvent refund;
        refund.type = SimEventType::BuyResult;
        refund.actorId = actorId;
        refund.buyRequest = request;
        refund.buyResult.request = request;
        refund.buyResult.code = Presentation::BuyCode::Ok;
        refund.buyResult.moneyAfter = actor.money;
        refund.buyResult.quantityAfter = actor.CountGrenade(request.weapon);
        refund.flagC = true;
        refund.flagD = true;
        refund.intParam = actor.grenadePurchases[WeaponDB::GrenadeIndex(request.weapon)];
        refund.amount = static_cast<float>(GetRoundNumber());
        EmitSimEvent(std::move(refund));
    }
    return true;
}

// ============================================================================
// 网络镜像同步辅助（供 ServerSession / ClientSession 使用）
// ============================================================================

void CS2DSimulation::SetActorTeam(ActorId id, Team team) {
    if (Player* p = FindActor(id)) {
        if (p->team != team && mode_ == MatchMode::BombDefusal && !bombPlanted_ &&
            bombCarrier_ == id && team != Team::T) {
            DropC4(p->x, p->y);
        }
        p->team = team;
        if (id == localActorId_) {
            desiredPlayerTeam_ = team;
        }
    }
}

void CS2DSimulation::ClearActorTransientOnDisconnect(ActorId id, bool dropBomb) {
    Player* p = FindActor(id);
    if (!p) return;

    if (dropBomb && mode_ == MatchMode::BombDefusal && !bombPlanted_ && bombCarrier_ == id) {
        DropC4(p->x, p->y);
    }

    p->fireHeld = false;
    p->interactHeld = false;
    p->prevMouseDown = false;
    p->stealth = false;
    p->scoped = false;
    p->scopeLevel = 0;
    p->scopeEngagement = 0.0f;
    p->hasLagComp = false;
    p->lagCompTargetTick = 0.0f;
    p->plantProgress = 0.0f;
    p->defuseProgress = 0.0f;
    p->aimKick = 0.0f;

    if (activeDefuser_ == id) {
        activeDefuser_ = kInvalidActorId;
        defuseProgress_ = 0.0f;
        defuseRemaining_ = 0.0f;
    }
}

void CS2DSimulation::ApplyNetworkMatchState(
    int scoreT, int scoreCT, RoundPhase phase, int roundNumber,
    Team lastWinner, float phaseRemaining, float elapsed,
    bool bombPlanted, bool bombDropped, bool bombIntel,
    ActorId bombCarrier, ActorId activeDefuser,
    float bombTimer, float bombX, float bombY,
    float defuseProgress, float defuseRemaining, float plantProgress, bool matchOver) {
    teams_.SetScores(scoreT, scoreCT);
    teams_.SetNetworkFinished(matchOver);
    round_.ApplyNetworkState(phase, roundNumber, lastWinner, phaseRemaining, elapsed);
    prevPhase_ = round_.Phase();

    bombPlanted_ = bombPlanted;
    bombDropped_ = bombDropped;
    bombIntel_   = bombIntel;
    bombCarrier_ = bombCarrier;
    activeDefuser_ = activeDefuser;
    bombTimer_   = bombTimer;
    bombX_       = bombX;
    bombY_       = bombY;
    if (bombDropped && !bombPlanted) {
        bombDropX_ = bombX;
        bombDropY_ = bombY;
    }
    defuseProgress_ = defuseProgress;
    defuseRemaining_ = std::max(0.0f, defuseRemaining);

    const bool carrierActive = (!bombPlanted && !bombDropped && bombCarrier != kInvalidActorId);
    for (auto& actor : actors_) {
        if (carrierActive && actor.id == bombCarrier) {
            actor.weapons[4] = WeaponId::C4;
            actor.plantProgress = plantProgress;
        } else {
            actor.weapons[4] = WeaponId::None;
            actor.plantProgress = 0.0f;
        }
        if (actor.id == activeDefuser) {
            actor.defuseProgress = defuseProgress;
        } else {
            actor.defuseProgress = 0.0f;
        }
    }
}

void CS2DSimulation::ReplaceNetworkDynamicObjects(std::vector<Grenade> grenades,
                                                  std::vector<SmokeCloud> smokes,
                                                  std::vector<FireZone> fires,
                                                  std::vector<DroppedItem> drops,
                                                  std::vector<Decoy> decoys) {
    grenades_ = std::move(grenades);
    smokes_ = std::move(smokes);
    for (auto& f : fires) {
        RebuildFireCells(f);
    }
    fires_ = std::move(fires);
    drops_ = std::move(drops);
    decoys_ = std::move(decoys);
}

void CS2DSimulation::PushNetworkBulletVisual(const Presentation::BulletVisualSegment& seg) {
    RecordSmokeBulletHoles(seg.fromX, seg.fromY, seg.toX, seg.toY, seg.weapon, seg.smokeTravel * Tuning::SmokeTravelUnit);
    bulletVisuals_.push_back(seg);
    if (bulletVisuals_.size() > Presentation::kBulletVisualMaxSegments) {
        const std::size_t drop = bulletVisuals_.size() - Presentation::kBulletVisualMaxSegments;
        bulletVisuals_.erase(bulletVisuals_.begin(), bulletVisuals_.begin() + drop);
    }
}

void CS2DSimulation::TickNetworkBulletVisuals(float dt) {
    for (auto& seg : bulletVisuals_) {
        seg.remainingSeconds -= dt;
    }
    bulletVisuals_.erase(
        std::remove_if(bulletVisuals_.begin(), bulletVisuals_.end(),
                       [](const Presentation::BulletVisualSegment& s) {
                           return s.remainingSeconds <= 0.0f;
                       }),
        bulletVisuals_.end());
}

void CS2DSimulation::TickNetworkPresentation(float dt) {
    TickNetworkBulletVisuals(dt);
    AdvanceSmokeDispersal(dt);

    for (auto& e : killFeed_) {
        e.life -= dt;
    }
    killFeed_.erase(
        std::remove_if(killFeed_.begin(), killFeed_.end(),
                       [](const KillFeedEntry& e) { return e.life <= 0.0f; }),
        killFeed_.end());

    for (auto& fx : blasts_) {
        fx.life -= dt;
    }
    blasts_.erase(
        std::remove_if(blasts_.begin(), blasts_.end(),
                       [](const BlastFx& b) { return b.life <= 0.0f; }),
        blasts_.end());

    for (auto& actor : actors_) {
        if (!actor.IsActive()) continue;
        actor.animTimer += dt;
        if (actor.alive) {
            actor.deathTimer = 0.0f;
            if (actor.shootAnimTimer > 0.0f) {
                actor.shootAnimTimer = std::max(0.0f, actor.shootAnimTimer - dt);
            }
            actor.RecoverBallistics(dt);
            actor.recoilRecoveryTimer = std::max(0.0f, actor.recoilRecoveryTimer - dt);
            if (actor.recoilRecoveryTimer <= 0.0f) {
                actor.aimKick *= std::exp(-actor.CurrentWeapon().recoilRecoverPerSec * dt);
            }
        } else {
            actor.deathTimer += dt;
        }
    }

    if (teams_.MatchOver()) {
        matchOverTimer_ += dt;
    } else {
        matchOverTimer_ = 0.0f;
    }
}

void CS2DSimulation::PushNetworkBlastFx(float x, float y, bool dispersesSmoke) {
    blasts_.push_back(BlastFx{x, y, Tuning::NadeBlastFxTime, Tuning::NadeBlastFxTime});
    if (dispersesSmoke) {
        AddSmokeDispersal(x, y);
    }
}

void CS2DSimulation::TriggerNetworkShootAnim(ActorId actorId, bool isMelee) {
    Player* actor = FindActor(actorId);
    if (!actor) return;
    actor->shootAnimTimer = 0.12f;
    if (!isMelee && actor->weaponSlot >= 0 && actor->weaponSlot < 5) {
        actor->equipment[actor->weaponSlot].used = true;
        if (actorId == localActorId_) {
            actor->ApplyWeaponRecoil(actor->scopeEngagement);
        }
    }
}

void CS2DSimulation::ClearNetworkRoundFx() {
    ++purchaseEpoch_;
    blasts_.clear();
    smokeBlasts_.clear();
    smokeBulletHoles_.clear();
    bulletVisuals_.clear();
    decoys_.clear();
    nextBulletVisualId_ = 1;
    for (auto& actor : actors_) {
        actor.fireStates = {};
        actor.aimKick = 0.0f;
        actor.recoilRecoveryTimer = 0.0f;
        actor.deathTimer = 0.0f;
        actor.shootAnimTimer = 0.0f;
        actor.equipment = {};
        actor.grenadeEquipment = {};
        actor.armorEquipment.clear();
        actor.kitEquipment = {};
        actor.grenadePurchases = {};
    }
}

void CS2DSimulation::RecordNetworkPurchaseForRefund(ActorId actorId, const Presentation::BuyRequest& req, bool isRefund) {
    Player* actor = FindActor(actorId);
    if (!actor) return;

    if (isRefund) {
        if (req.kind == Presentation::BuyKind::DefuseKit) {
            actor->kitEquipment = {};
        } else if (req.kind == Presentation::BuyKind::Armor) {
            if (!actor->armorEquipment.empty()) actor->armorEquipment.pop_back();
        } else if (req.kind == Presentation::BuyKind::Weapon) {
            const WeaponDef& def = WeaponDB::Get(req.weapon);
            if (def.slot == WeaponSlotKind::Primary) actor->equipment[0] = {};
            else if (def.slot == WeaponSlotKind::Secondary) actor->equipment[1] = {};
            else if (def.slot == WeaponSlotKind::Grenade) {
                auto& p = actor->grenadePurchases[WeaponDB::GrenadeIndex(req.weapon)];
                if (p > 0) --p;
                for (int i = Player::MAX_GRENADES - 1; i >= 0; --i) {
                    if (actor->grenades[i] == req.weapon) {
                        actor->grenadeEquipment[i] = {};
                        break;
                    }
                }
            }
        }
        return;
    }

    Player::EquipmentRecord rec;
    rec.id = nextEquipmentId_++;
    rec.epoch = purchaseEpoch_;
    rec.buyer = actorId;
    // The cosmetic came from the authoritative snapshot, even when the
    // matching refund receipt arrives later on the reliable channel.
    for(int slot=0;slot<2;slot++)
        if(actor->weapons[slot]==req.weapon)rec.skin=actor->equipment[slot].skin;
    rec.paid = PurchasePriceOf(req);
    rec.armorTier = (req.kind == Presentation::BuyKind::Armor) ? req.armorTier : 0;
    rec.previousArmor = actor->armor;
    rec.previousHelmet = actor->helmet;
    rec.used = false;

    if (req.kind == Presentation::BuyKind::DefuseKit) {
        actor->kitEquipment = rec;
    } else if (req.kind == Presentation::BuyKind::Armor) {
        actor->armorEquipment.push_back(rec);
    } else if (req.kind == Presentation::BuyKind::Weapon) {
        const WeaponDef& def = WeaponDB::Get(req.weapon);
        if (def.slot == WeaponSlotKind::Primary) {
            actor->equipment[0] = rec;
        } else if (def.slot == WeaponSlotKind::Secondary) {
            actor->equipment[1] = rec;
        } else if (def.slot == WeaponSlotKind::Grenade) {
            ++actor->grenadePurchases[WeaponDB::GrenadeIndex(req.weapon)];
            for (int i = 0; i < Player::MAX_GRENADES; ++i) {
                if (actor->grenadeEquipment[i].id == 0) {
                    actor->grenadeEquipment[i] = rec;
                    break;
                }
            }
        }
    }
}

void CS2DSimulation::PredictLocalMovement(float dt, bool moveUp, bool moveLeft,
                                          bool moveDown, bool moveRight, bool stealth) {
    if (!world_ || dt <= 0.0f) return;
    Player& local = LocalActor();
    if (!local.IsActive() || !local.alive) return;
    if (mode_ != MatchMode::DeathMatch && round_.IsFrozen()) return;

    local.stealth = stealth;
    UpdatePlayerMovement(local, dt, moveUp, moveLeft, moveDown, moveRight, stealth);
    if (local.shootAnimTimer <= 0.0f) {
        local.animState = (std::abs(local.vx) > 10.0f || std::abs(local.vy) > 10.0f)
            ? AnimState::Walk
            : AnimState::Idle;
    }
}

void CS2DSimulation::PushNetworkKillFeed(KillFeedEntry entry) {
    for (const auto& existing : killFeed_) {
        if (existing.id != 0 && existing.id == entry.id) return;
    }
    killFeed_.insert(killFeed_.begin(), std::move(entry));
    if (killFeed_.size() > 6) {
        killFeed_.resize(6);
    }
}

void CS2DSimulation::UpdateNetworkRadarContacts(
    float dt, Team viewerTeam,
    const std::vector<std::pair<ActorId, Vec2>>& visibleEnemies) {
    for (int side = 0; side < 2; ++side) {
        auto& list = (side == 0) ? contactsT_ : contactsCT_;
        for (auto& c : list) c.age += dt;
        list.erase(std::remove_if(list.begin(), list.end(),
                                  [](const EnemyContact& c) { return c.age > CONTACT_MEMORY; }),
                   list.end());
    }
    if (viewerTeam != Team::T && viewerTeam != Team::CT) return;
    for (const auto& ve : visibleEnemies) {
        ReportContact(viewerTeam, ve.first, ve.second.x, ve.second.y);
    }
}

void CS2DSimulation::UpdateAreaControl(float dt) {
    if (!world_) return;
    // 5Hz（每 0.20s）执行一次区域状态与视野排点更新，避免 60Hz 高频射线扫描拖慢无头仿真
    areaVisScanTimer_ += dt;
    if (areaVisScanTimer_ < 0.20f) return;
    const float stepDt = areaVisScanTimer_;
    areaVisScanTimer_ = 0.0f;

    for (Team team : {Team::T, Team::CT}) {
        AreaControlMap& ac = AreaControlFor(team);
        const int n = ac.AreaCount();
        if (n <= 0) continue;

        std::vector<int> allyCounts(static_cast<size_t>(n), 0);
        std::vector<std::uint8_t> observedClear(static_cast<size_t>(n), 0);

        for (const auto& actor : actors_) {
            if (!actor.IsActive() || !actor.alive || actor.team != team) continue;
            const int ownIdx = ac.FindAreaIndexAt(actor.x, actor.y);
            if (ownIdx >= 0) {
                ++allyCounts[static_cast<size_t>(ownIdx)];
            }
            const auto& areas = ac.Areas();
            for (int i = 0; i < n; ++i) {
                if (observedClear[static_cast<size_t>(i)] != 0) continue;
                const float dx = areas[static_cast<size_t>(i)].cx - actor.x;
                const float dy = areas[static_cast<size_t>(i)].cy - actor.y;
                if (dx * dx + dy * dy > 420.0f * 420.0f) continue;
                if (visibility_.IsVisibleToPlayer(actor.x, actor.y, actor.aimAngle,
                                                  areas[static_cast<size_t>(i)].cx,
                                                  areas[static_cast<size_t>(i)].cy) &&
                    !SegmentBlockedBySmoke(actor.x, actor.y,
                                           areas[static_cast<size_t>(i)].cx,
                                           areas[static_cast<size_t>(i)].cy)) {
                    observedClear[static_cast<size_t>(i)] = 1;
                }
            }
        }

        ac.Update(stepDt, clockSec_, allyCounts, observedClear);
    }
}
