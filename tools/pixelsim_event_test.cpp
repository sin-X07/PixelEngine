// 纯无头单元测试：验证 PIX-44 InputCmd / CS2DSimulation / SimEventQueue / CS2DClientView 拆分架构
// 零 SDL / OpenGL / AudioManager 依赖

#include "CS2D/CS2DSimulation.hpp"
#include "Audio/RoomResponse.hpp"
#include "CS2D/MapCatalog.hpp"
#include "CS2D/CS2DClientView.hpp"
#include "Core/IAudioSink.hpp"
#include "Core/InputCmd.hpp"
#include "Core/PathUtils.hpp"
#include "Core/SimEvents.hpp"
#include "../tools/dev_replay/replay.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

int gPassed = 0;
int gFailed = 0;

void Check(bool cond, const char* name) {
    if (cond) {
        ++gPassed;
    } else {
        ++gFailed;
        std::printf("[FAIL] %s\n", name);
    }
}

std::string MapPath(const char* name = "dust_2.tmj") {
    return PathUtils::ResolveAppPath(std::string("assets/cs2d/maps/") + name);
}

class MockAudioSink : public IAudioSink {
public:
    struct SoundCall {
        SoundEffect effect = SoundEffect::CLICK;
        float volume = 1.0f;
        bool spatial = false;
        float x = 0.0f;
        float y = 0.0f;
    };

    std::vector<SoundCall> sounds;
    std::vector<WeaponId> fireSounds;
    std::vector<WeaponId> fireSoundsAt;
    std::vector<WeaponId> switchSounds;
    std::vector<WeaponId> switchSoundsAt;
    bool voiceActive = false;
    bool ObjectiveVoicePlaying() const override { return voiceActive; }
    int friendlyShots = 0;
    void PlayTeammateShotAt(WeaponId, float, float, float, float) override { ++friendlyShots; }
    std::array<bool, kReservedChannels+16> activeChannels{};
    std::array<bool, 32> pausedChannels{};
    std::vector<int> stoppedChannels;

    void PlaySound(SoundEffect sound, float volume = 1.0f) override {
        sounds.push_back({sound, volume, false, 0.0f, 0.0f});
    }
    void PlaySoundAt(SoundEffect sound, float wx, float wy, float /*lx*/, float /*ly*/) override {
        sounds.push_back({sound, 1.0f, true, wx, wy});
    }
    void PlayWeaponFire(WeaponId id) override { fireSounds.push_back(id); }
    void PlayWeaponFireAt(WeaponId id, float /*wx*/, float /*wy*/, float /*lx*/, float /*ly*/) override {
        fireSoundsAt.push_back(id);
    }
    void PlayWeaponSwitch(WeaponId id) override { switchSounds.push_back(id); }
    void PlayWeaponSwitchAt(WeaponId id, float /*wx*/, float /*wy*/, float /*lx*/, float /*ly*/) override {
        switchSoundsAt.push_back(id);
    }
    int PlaySoundTracked(SoundEffect sound, int preferredChannel = -1) override {
        const int ch = AllocateChannel(preferredChannel);
        sounds.push_back({sound, 1.0f, false, 0.0f, 0.0f});
        return ch;
    }
    int PlaySoundTrackedAt(SoundEffect sound, float wx, float wy, float /*lx*/, float /*ly*/,
                           int preferredChannel = -1) override {
        const int ch = AllocateChannel(preferredChannel);
        sounds.push_back({sound, 1.0f, true, wx, wy});
        return ch;
    }
    void UpdateTrackedSoundAt(int /*channel*/, SoundEffect /*sound*/, float /*wx*/, float /*wy*/,
                              float /*lx*/, float /*ly*/) override {}
    void SetChannelPaused(int channel, bool paused) override {
        if (channel >= 0 && channel < static_cast<int>(pausedChannels.size())) {
            pausedChannels[static_cast<size_t>(channel)] = paused;
        }
    }
    void StopChannel(int& channel) override {
        if (channel >= 0 && channel < static_cast<int>(activeChannels.size())) {
            activeChannels[static_cast<size_t>(channel)] = false;
            pausedChannels[static_cast<size_t>(channel)] = false;
            stoppedChannels.push_back(channel);
        }
        channel = -1;
    }

    bool HasSound(SoundEffect effect) const {
        return std::any_of(sounds.begin(), sounds.end(),
                           [&](const SoundCall& c) { return c.effect == effect; });
    }
    bool HasLocalSound(SoundEffect effect) const {
        return std::any_of(sounds.begin(), sounds.end(),
                           [&](const SoundCall& c) { return c.effect == effect && !c.spatial; });
    }
    bool HasSpatialSound(SoundEffect effect) const {
        return std::any_of(sounds.begin(), sounds.end(),
                           [&](const SoundCall& c) { return c.effect == effect && c.spatial; });
    }

private:
    int AllocateChannel(int preferred) {
        if (preferred >= 0 && preferred < static_cast<int>(activeChannels.size())) {
            activeChannels[static_cast<size_t>(preferred)] = true;
            return preferred;
        }
        for (int c = kReservedChannels; c < static_cast<int>(activeChannels.size()); ++c) {
            if (!activeChannels[static_cast<size_t>(c)]) {
                activeChannels[static_cast<size_t>(c)] = true;
                return c;
            }
        }
        return -1;
    }
};

class ObjectiveTerminationFixture : public CS2DSimulation {
public:
    bool Prepare(float remaining) {
        SetMatchMode(MatchMode::BombDefusal);
        SetCoachLlmEnabled(false);
        SetRngSeed(427);
        if (!LoadMapHeadless(MapPath(), true)) return false;
        if (actors_.size() < 2) return false;
        SetLocalActorId(0);
        SetActorController(1, ControllerKind::Human, 1001, "CT fixture");
        for (auto& actor : actors_) actor.alive = false;
        auto& t = actors_[0];
        auto& ct = actors_[1];
        t.team = Team::T;
        ct.team = Team::CT;
        t.alive = ct.alive = true;
        t.health = ct.health = 100;
        RoundConfig cfg;
        SetRoundConfig(cfg);
        round_.Update(cfg.freezeTime + .01f);
        round_.Update(cfg.buyTime + .01f);
        bombCarrier_ = t.id;
        PlantBomb(t.x, t.y);
        bombTimer_ = remaining;
        (void)DrainEvents();
        return true;
    }
    void EliminateCT() { actors_[1].alive = false; }
    void EliminateT() { actors_[0].alive = false; }
    void RequestDetonationForTest() { DetonateBomb(); }
    bool WasPlanted() const { return roundBombWasPlanted_; }
};

class HalftimeAudioFixture : public CS2DSimulation {
public:
    bool Enter(bool preview) {
        SetMatchMode(MatchMode::BombDefusal);
        SetCoachLlmEnabled(false);
        SetRngSeed(937);
        if (!LoadMapHeadless(MapPath(), true)) return false;
        SetRoundConfig(RoundConfig{});
        (void)DrainEvents();
        if (preview) {
            LocalActor().switchSoundPending = true;
            LocalActor().switchSoundWeapon = WeaponId::AK47;
            TriggerHalftimePreview(7, 5);
        } else {
            // Resolve the actual final round of a half through the same
            // authoritative round-flow path as the game/server.
            for (int i = 0; i < 11; ++i) teams_.FinishRound(i < 7 ? Team::T : Team::CT);
            round_.SetRoundNumber(12);
            round_.Update(round_.Config().freezeTime);
            round_.Update(round_.Config().buyTime);
            ApplyRoundResult(Team::CT);
            round_.EndRound(Team::CT);
            (void)DrainEvents();
            LocalActor().switchSoundPending = true;
            LocalActor().switchSoundWeapon = WeaponId::AK47;
            UpdateRoundFlow(round_.Config().endTime + .01f);
        }
        return IsHalftime();
    }
};

void TestHalftimeEquipAudio() {
    for (bool preview : {false, true}) {
        HalftimeAudioFixture sim;
        const bool ready = sim.Enter(preview);
        Check(ready, "Actual and preview halftime enter the presentation phase");
        if (!ready) continue;
        auto events = sim.DrainEvents();
        const auto halftimeCount = std::count_if(events.begin(), events.end(), [](const SimEvent& ev) {
            return ev.type == SimEventType::RoundEvent && ev.roundKind == RoundEventKind::HalftimeStart;
        });
        Check(halftimeCount == 1 && sim.GetScoreT() == 5 && sim.GetScoreCT() == 7 &&
              sim.GetRoundNumber() == 13 && !sim.IsBuyPhase(), "Halftime stages swapped score and blocks purchases");
        CS2DClientView view;
        MockAudioSink audio;
        view.ConsumeEvents(events, sim, &audio);
        const auto slot = sim.LocalActor().weaponSlot;
        sim.SwitchWeaponSlotFor(sim.LocalActor().id, 2);
        Check(sim.LocalActor().weaponSlot == slot, "Weapon switch commands are blocked during halftime");
        sim.Step(.01f, {});
        events = sim.DrainEvents();
        Check(std::none_of(events.begin(), events.end(), [](const SimEvent& ev) {
            return ev.type == SimEventType::WeaponSwitched;
        }), "Old-round pending equip cannot leak after halftime starts");
        SimEvent early{};
        early.type = SimEventType::WeaponSwitched;
        early.actorId = sim.LocalActor().id;
        early.weapon = sim.LocalActor().CurrentWeapon().id;
        view.ConsumeEvents({early}, sim, &audio);
        Check(audio.switchSounds.empty() && audio.switchSoundsAt.empty(),
              "A network switch event is silent while the animation is displayed");
        sim.Step(sim.GetHalftimeDuration(), {});
        events = sim.DrainEvents();
        Check(!sim.IsHalftime() && sim.GetRoundPhase() == RoundPhase::Freeze &&
              std::count_if(events.begin(), events.end(), [](const SimEvent& ev) {
                  return ev.type == SimEventType::RoundEvent && ev.roundKind == RoundEventKind::RoundStart;
              }) == 1, "Halftime completes and issues the next round start once");
        Check(sim.GetScoreT() == 5 && sim.GetScoreCT() == 7 && sim.LocalActor().weapons[0] == WeaponId::None &&
              sim.LocalActor().weaponSlot == 1 && sim.LocalActor().CurrentWeapon().id != WeaponId::None,
              "Second half preserves score and staged pistol loadout");
        sim.SwitchWeaponSlotFor(sim.LocalActor().id, 2);
        sim.Step(.01f, {});
        view.ConsumeEvents(sim.DrainEvents(), sim, &audio);
        Check(audio.switchSounds.size() == 1 && audio.switchSounds.back() == WeaponId::Knife,
              "Regular switch audio resumes after halftime");
    }
}

void TestPlantedObjectiveElimination() {
    const auto exploded = [](const SimEvent& ev) {
        return ev.type == SimEventType::BombEvent && ev.bombKind == BombEventKind::Exploded;
    };
    const auto beep = [](const SimEvent& ev) {
        return ev.type == SimEventType::BombEvent && ev.bombKind == BombEventKind::Beep;
    };
    const auto won = [](const SimEvent& ev) {
        return ev.type == SimEventType::RoundEvent && ev.roundKind == RoundEventKind::RoundWin &&
               ev.team == Team::T;
    };
    const auto stopped = [](const SimEvent& ev) {
        return ev.type == SimEventType::BombEvent &&
               ev.bombKind == BombEventKind::StopAllObjectiveAudio;
    };
    for (float remaining : {.5f, .005f}) {
        ObjectiveTerminationFixture sim;
        const bool ready = sim.Prepare(remaining);
        Check(ready, "Planted elimination regression loads");
        if (!ready) continue;
        const int score = sim.GetScoreT();
        const auto bombX = sim.GetBombX(), bombY = sim.GetBombY();
        sim.EliminateCT();
        sim.Step(1.f / 60.f, {});
        auto events = sim.DrainEvents();
        Check(sim.IsRoundDecided() && sim.GetLastRoundWinner() == Team::T &&
              sim.GetScoreT() == score + 1, "Last CT death settles one T victory immediately");
        Check(!sim.IsBombPlanted() && sim.GetBombTimer() == 0.f && !sim.IsBombWaveActive() &&
              sim.WasPlanted() && sim.GetBombX() == bombX && sim.GetBombY() == bombY,
              "Elimination disarms objective while preserving plant history/location");
        Check(std::count_if(events.begin(), events.end(), won) == 1 &&
              std::any_of(events.begin(), events.end(), stopped) &&
              std::none_of(events.begin(), events.end(), exploded) &&
              std::none_of(events.begin(), events.end(), beep),
              "Elimination even on fuse expiry emits a win and stops objective audio, not a blast");
        const auto health = sim.GetActors()[0].health;
        sim.RequestDetonationForTest();
        for (int i = 0; i < 90; ++i) sim.Step(1.f / 60.f, {});
        events = sim.DrainEvents();
        Check(std::none_of(events.begin(), events.end(), exploded) &&
              std::none_of(events.begin(), events.end(), beep) &&
              std::none_of(events.begin(), events.end(), won) &&
              sim.GetActors()[0].health == health && sim.GetScoreT() == score + 1,
              "Post-round interval stays safe and cannot double-award victory");
    }
    ObjectiveTerminationFixture normal;
    if (normal.Prepare(.025f)) {
        normal.EliminateT();
        normal.Step(.01f, {});
        Check(normal.IsBombPlanted() && !normal.IsRoundDecided(),
              "Eliminating T after a plant does not prematurely end the objective");
        normal.Step(.02f, {});
        auto events = normal.DrainEvents();
        Check(std::count_if(events.begin(), events.end(), exploded) == 1 && normal.IsBombWaveActive(),
              "A still-live round may naturally detonate on countdown expiry");
        normal.Step(.5f, {});
        events = normal.DrainEvents();
        Check(normal.IsRoundDecided() && normal.GetLastRoundWinner() == Team::T &&
              std::count_if(events.begin(), events.end(), won) == 1 &&
              std::none_of(events.begin(), events.end(), exploded),
              "Normal detonation settles exactly once");
    } else {
        Check(false, "Normal objective expiry fixture loads");
    }
}

class DeathmatchSpawnFixture : public CS2DSimulation {
public:
    bool ValidEveryAngle(const CS2DWorld::SpawnPoint& p) const {
        for (int i=0; i<16; ++i)
            if (!ActorFitsTerrain(p.x,p.y,Tuning::PlayerSize,i*2*Tuning::Pi/16.f)) return false;
        return true;
    }
    bool Place(Player& actor, Team t) { return TryPlaceAtSpawn(actor,t,true); }
    void SpawnHuman(Player& actor) { SpawnPlayer(actor); }
    void RespawnTestBot(Player& actor) { RespawnBOT(actor); }
    void EliminateAll() { for (auto& actor:actors_) actor.alive=false; }
};

void TestDeathmatchSpawnPools() {
    for (const auto& entry:kMapCatalog) {
        DeathmatchSpawnFixture sim;
        sim.SetMatchMode(MatchMode::DeathMatch);
        sim.SetCoachLlmEnabled(false);
        sim.SetRngSeed(20261227);
        const bool ready=sim.LoadMapHeadless(PathUtils::ResolveAppPath(entry.tmj),true);
        Check(ready,"Deathmatch map loads");
        if(!ready) continue;
        const auto& dm=sim.GetWorld().GetDeathmatchSpawnPoints();
        const auto& regular=sim.GetWorld().GetSpawnPoints();
        const auto tSpawns=sim.GetWorld().SpawnsForTeam(false);
        const auto ctSpawns=sim.GetWorld().SpawnsForTeam(true);
        Check(dm.size()==48 && regular.size()>=15 && regular.size()<=16 && !tSpawns.empty() && !ctSpawns.empty(),
              "48 dedicated deathmatch points and original team points coexist");
        if(dm.empty() || sim.GetActors().size()<2) continue;
        bool clear=true;
        for(const auto& p:dm) clear &= sim.ValidEveryAngle(p);
        Check(clear,"Every authored deathmatch spawn fits the actual player hull at all tested orientations");
        const auto dmIndex=[&](const auto& actor)->int {
            for(size_t i=0;i<dm.size();++i)
                if(std::hypot(actor.x-dm[i].x,actor.y-dm[i].y)<.05f) return static_cast<int>(i);
            return -1;
        };
        bool initial=true;
        for(const auto& a:sim.GetActors())
            if(a.IsActive() && a.alive) initial &= dmIndex(a)>=0;
        Check(initial,"Players and bots use the independent pool at match start");
        auto& player=sim.GetActors()[0];
        auto& bot=sim.GetActors()[1];
        using Presentation::BuyCode;
        const auto rifle = [](Team team) {
            return Presentation::BuyRequest{Presentation::BuyKind::Weapon,
                team == Team::T ? WeaponId::AK47 : WeaponId::M4A4};
        };
        Check(sim.IsBuyPhaseFor(player.id) && sim.IsActorInBuyZone(player.id) &&
              sim.ExecutePurchaseFor(player.id, rifle(player.team)).code == BuyCode::Ok,
              "Deathmatch can buy immediately at a random spawn");
        sim.EliminateAll();
        Check(!sim.IsBuyPhaseFor(player.id) &&
              sim.EvaluatePurchaseFor(player.id, rifle(player.team)) == BuyCode::PlayerDead,
              "Deathmatch cannot shop while dead");
        sim.SpawnHuman(player);
        sim.RespawnTestBot(bot);
        Check(player.alive && bot.alive && dmIndex(player)>=0 && dmIndex(bot)>=0 &&
              std::hypot(player.x-bot.x,player.y-bot.y)>=119.9f,
              "Player and bot respawns use independent points without spawning near a live opponent");
        const auto nextGun = Presentation::BuyRequest{Presentation::BuyKind::Weapon, WeaponId::AWP};
        bool allPoints = true;
        for (const auto& point : dm) {
            player.x = point.x;
            player.y = point.y;
            allPoints &= sim.IsActorInBuyZone(player.id) && sim.IsBuyPhaseFor(player.id) &&
                         sim.EvaluatePurchaseFor(player.id, nextGun) == BuyCode::Ok;
        }
        Check(allPoints, "Every deathmatch point permits shopping after respawn");
        const auto paid = sim.ExecutePurchaseFor(player.id, nextGun);
        Check(paid.code == BuyCode::Ok && player.money == 16000 - WeaponDB::Get(nextGun.weapon).price &&
              player.dmLoadout.primary == nextGun.weapon, "Mobile shopping charges once and updates respawn kit");
        player.money = 0;
        Check(sim.EvaluatePurchaseFor(player.id, rifle(player.team)) == BuyCode::InsufficientFunds,
              "Deathmatch still checks funds");
        sim.EliminateAll();
        bool random=true;
        for(Team team:{Team::T,Team::CT}) {
            std::vector<bool> seen(dm.size(),false);
            for(int i=0;i<256;++i) {
                if(!sim.Place(player,team)){random=false;break;}
                const int index=dmIndex(player);
                if(index<0){random=false;break;}
                seen[index]=true;
            }
            random &= std::count(seen.begin(),seen.end(),true)>=42;
        }
        Check(random,"Both nominal teams sample broadly across the same full-map deathmatch pool");
        // With one occupied point, the normal 120-unit safety preference
        // should reject that point on every random selection.
        bot.alive=true; bot.x=dm[0].x;bot.y=dm[0].y;
        bool safe=true;
        for(int i=0;i<24;++i) safe &= sim.Place(player,Team::CT) &&
            std::hypot(player.x-bot.x,player.y-bot.y)>=119.9f;
        Check(safe,"Deathmatch avoids nearby actors of either nominal team when a safe point exists");
        sim.EliminateAll();
        sim.SetMatchMode(MatchMode::BombDefusal);
        player.alive = true;
        player.money = 16000;
        bool restricted = false;
        for (const auto& point : dm) {
            player.x = point.x;
            player.y = point.y;
            if (!sim.IsActorInBuyZone(player.id)) {
                restricted = sim.EvaluatePurchaseFor(player.id, rifle(player.team)) == BuyCode::OutsideBuyZone;
                break;
            }
        }
        Check(restricted, "Bomb mode still rejects purchases away from base");
        sim.EliminateAll();
        bool teamOnly=true;
        for(Team team:{Team::T,Team::CT}) {
            const auto& pool=team==Team::T?tSpawns:ctSpawns;
            for(int i=0;i<24;++i) {
                if(!sim.Place(player,team)){teamOnly=false;break;}
                const bool nearTeam=std::any_of(pool.begin(),pool.end(),[&](const auto* p) {
                    return std::hypot(player.x-p->x,player.y-p->y)<=90.f;
                });
                teamOnly &= nearTeam;
            }
        }
        Check(teamOnly,"Bomb mode still draws from its original team spawn pool");
        std::printf("DM-SPAWNS %s: %zu dedicated, %zu T, %zu CT\n",entry.id,dm.size(),tSpawns.size(),ctSpawns.size());
    }
}

void TestShortMatchRules() {
    CS2DSimulation sim;
    sim.SetMatchMode(MatchMode::BombDefusal, TeamManager::kShortScoreToWin);
    Check(sim.LoadMapHeadless(MapPath(), true), "Short match loads");
    Check(sim.IsShortMatch() && sim.GetHalfRounds() == 4 && sim.GetScoreToWin() == 5 &&
          sim.GetRoundRemaining() == 1.0f, "Short rules survive a new map");
    for (const auto& actor : sim.GetActors())
        Check(actor.money == 1000, "Short pistol budget applies to humans and bots");
    Check(sim.DepartureRemaining() == 6 && sim.BuyRemaining() == 35, "Short match starts with two clocks");
    auto mirror = [&](RoundPhase phase, float left, float elapsed) {
        sim.ApplyNetworkMatchState(0, 0, phase, 1, Team::None, left, elapsed,
                                   false, false, false, kInvalidActorId, kInvalidActorId, 0, 0, 0, 0, 0, 0);
    };
    mirror(RoundPhase::Buy, 3, 3);
    Check(sim.DepartureRemaining() == 3 && sim.BuyRemaining() == 32, "Departure and shopping clocks are independent");
    mirror(RoundPhase::Live, 65, 6);
    Check(sim.DepartureRemaining() == 0 && sim.BuyRemaining() == 29 && sim.IsBuyPhase(), "May shop after departure");
    mirror(RoundPhase::Live, 36, 35);
    Check(sim.BuyRemaining() == 0 && !sim.IsBuyPhase(), "No shopping at zero seconds");
    mirror(RoundPhase::Halftime, 1, 0);
    Check(sim.BuyRemaining() == 0 && !sim.IsBuyPhase(), "No purchases during the side swap");
    EconomySystem economy;
    economy.Reset(EconomyConfig::ShortMatch());
    Check(economy.GrantKill(300) == 450 && economy.GrantKill(600) == 900 &&
          economy.GrantKill(0) == 0 && economy.GrantPlant() == 500 && economy.GrantDefuse() == 500,
          "Short match keeps weapon incentives and boosts objective payouts");
    for (int amount : {2900, 3300, 3700, 3700})
        Check(economy.GrantRoundResult(Team::CT, Team::T) == amount, "Short loss compensation capped");
    Check(economy.GrantRoundResult(Team::T, Team::T) == 4000 &&
          economy.GrantRoundResult(Team::CT, Team::T) == 2900, "Win resets the loss bonus");
    sim.Reset();
    Check(sim.IsShortMatch() && sim.GetPlayerMoney() == 1000, "Restart preserves short format");
    sim.SetMatchMode(MatchMode::BombDefusal);
    sim.Reset();
    Check(!sim.IsShortMatch() && sim.GetHalfRounds() == 12 && sim.GetScoreToWin() == 13 &&
          sim.GetPlayerMoney() == 800 && sim.GetRoundRemaining() == 2.0f && sim.DepartureRemaining() == 8,
          "Returning to standard restores MR12 rules and economy");
}

void TestInputCmdRoundTrip() {
    InputCmd cmd;
    cmd.actorId = 3;
    cmd.tick = 42;
    cmd.Set(InputButton::MoveUp, true);
    cmd.Set(InputButton::MoveRight, true);
    cmd.Set(InputButton::Fire, true);
    cmd.Set(InputButton::RelativeAim, true);
    cmd.hasAimWorld = true;
    cmd.aimX = 120.5f;
    cmd.aimY = -45.25f;
    cmd.switchSlot = 1;
    cmd.buyWeapon = static_cast<std::uint8_t>(WeaponId::AK47);
    cmd.buyArmorTier = 2;
    cmd.buyKit = true;

    const ActorInput ai = cmd.ToActorInput();
    Check(ai.moveUp && !ai.moveLeft && !ai.moveDown && ai.moveRight,
          "InputCmd -> ActorInput preserves movement flags");
    Check(ai.fire && !ai.reload && !ai.stealth && !ai.interact,
          "InputCmd -> ActorInput preserves action flags");
    Check(ai.hasAimWorld && ai.aimIsRelative &&
          std::abs(ai.aimWorldX - 120.5f) < 1e-4f && std::abs(ai.aimWorldY + 45.25f) < 1e-4f,
          "InputCmd -> ActorInput preserves relative aim target");

    const InputCmd rt = InputCmd::FromActorInput(3, ai, 42);
    Check(rt.Has(InputButton::MoveUp) && rt.Has(InputButton::MoveRight) &&
          rt.Has(InputButton::Fire) && rt.Has(InputButton::RelativeAim),
          "ActorInput -> InputCmd restores button bitmask");

    const dev_replay::InputFrame frame = dev_replay::FromInputCmd(cmd);
    const InputCmd cmd2 = dev_replay::ToInputCmd(frame, 3);
    Check(frame.w && frame.d && frame.mouseDown &&
          cmd2.tick == 42 &&
          cmd2.Has(InputButton::MoveUp) && cmd2.Has(InputButton::Fire) &&
          cmd2.switchSlot == 1 &&
          cmd2.buyWeapon == static_cast<std::uint8_t>(WeaponId::AK47) &&
          cmd2.buyArmorTier == 2 && cmd2.buyKit,
          "InputCmd <-> dev_replay::InputFrame round-trip preserves actions and buy commands");
}

void TestHeadlessSimulationAndEvents() {
    CS2DSimulation sim;
    sim.SetMatchMode(MatchMode::BombDefusal);
    sim.SetRngSeed(12345);
    const bool loaded = sim.LoadMapHeadless(MapPath(), true);
    Check(loaded, "CS2DSimulation loads map purely headless without SDL/Renderer");
    if (!loaded) return;

    // 清除初始 Reset 发出的事件，准备测试多真人 Step(InputCmd)
    (void)sim.DrainEvents();

    // 开启两位真人（Actor 0 = CT, Actor 1 = T），移到开阔地点
    sim.SetLocalActorId(0);
    auto& actors = sim.GetActors();
    Check(actors.size() >= 2, "Simulation has at least two active actor slots");
    if (actors.size() < 2) return;

    sim.SetActorController(1, ControllerKind::Human, 1001, "RemoteT");
    // 禁用其他 BOT 并关闭 freeze/buy phase 等待，聚焦多真人权威交互
    RoundConfig rc;
    rc.freezeTime = 0.0f;
    rc.buyTime = 0.0f;
    sim.SetRoundConfig(rc);
    for (size_t i = 2; i < actors.size(); ++i) {
        actors[i].alive = false;
    }

    auto& p0 = actors[0];
    auto& p1 = actors[1];
    p0.team = Team::CT;
    p1.team = Team::T;
    p0.alive = true;
    p1.alive = true;
    p0.money = 8000;
    p1.money = 8000;
    p0.x = 500.0f; p0.y = 500.0f;
    p1.x = 532.0f; p1.y = 500.0f; // 近距离无遮挡对射
    // 构造无墙体、空购买区的开阔世界（buyZones为空时任意位置允许购买）
    CS2DMapData openMap;
    openMap.mapWidth = 40;
    openMap.mapHeight = 40;
    openMap.tileWidth = 32;
    openMap.tileHeight = 32;
    sim.GetWorld().Build(openMap);
    sim.Visibility().SetWorld(&sim.GetWorld());

    // Step 1: 两个真人同时通过 InputCmd 买枪 & 朝空旷方向移动 45 步（避免两人互撞挡住位移）
    p0.x = 300.0f; p0.y = 500.0f;
    p1.x = 700.0f; p1.y = 500.0f;
    InputCmd c0;
    c0.actorId = 0;
    c0.Set(InputButton::MoveDown, true);
    c0.buyWeapon = static_cast<std::uint8_t>(WeaponId::M4A4);
    c0.hasAimWorld = true;
    c0.aimX = p1.x;
    c0.aimY = p1.y;

    InputCmd c1;
    c1.actorId = 1;
    c1.Set(InputButton::MoveRight, true);
    c1.buyWeapon = static_cast<std::uint8_t>(WeaponId::AK47);
    c1.hasAimWorld = true;
    c1.aimX = p0.x;
    c1.aimY = p0.y;

    for (int t = 0; t < 45; ++t) {
        if (t > 0) {
            c0.buyWeapon = 0;
            c1.buyWeapon = 0;
        }
        sim.Step(1.0f / 60.0f, {c0, c1});
    }

    const auto buyAndMoveEvents = sim.DrainEvents();
    int buyCount = 0;
    bool hasFootstep = false;
    for (const auto& ev : buyAndMoveEvents) {
        if (ev.type == SimEventType::BuyResult && ev.buyResult.code == Presentation::BuyCode::Ok) {
            ++buyCount;
        }
        if (ev.type == SimEventType::FootstepEvent) {
            hasFootstep = true;
        }
    }
    Check(buyCount == 2, "CS2DSimulation::Step emits BuyResult events for multiple human InputCmds");
    Check(hasFootstep, "CS2DSimulation::Step emits FootstepEvent during movement");

    // Step 2: 贴脸开火命中并击杀（P0 打 P1，再额外触发回合结算）
    p1.health = 25;
    p1.armor = 0;
    p1.x = p0.x + 28.0f;
    p1.y = p0.y;
    p0.vx = p0.vy = 0.0f;
    p0.shootCooldown = 0.0f;

    InputCmd fire0;
    fire0.actorId = 0;
    fire0.Set(InputButton::Fire, true);
    fire0.hasAimWorld = true;
    fire0.aimX = p1.x;
    fire0.aimY = p1.y;

    InputCmd idle1;
    idle1.actorId = 1;

    bool sawShot = false;
    bool sawHit = false;
    bool sawHeadshot = false;
    bool sawKill = false;
    bool sawHeadshotKill = false;
    bool sawRoundWin = false;
    CS2DClientView view;
    MockAudioSink audio;

    SimEvent radio{};
    radio.type=SimEventType::GrenadeEvent;
    radio.grenadeKind=GrenadeEventKind::Throw;
    radio.actorId=p1.id; radio.weapon=WeaponId::GrenadeSmoke;
    view.ConsumeEvents({radio},sim,&audio);
    Check(view.RadioMessages().empty() && !audio.HasLocalSound(SoundEffect::RADIO_SMOKE),"Enemy throw has no team radio");
    radio.actorId=p0.id;
    view.ConsumeEvents({radio},sim,&audio);
    Check(!view.RadioMessages().empty() && audio.HasLocalSound(SoundEffect::RADIO_SMOKE),"Friendly throw routes a radio cue and caption");
    radio.weapon=WeaponId::GrenadeFlash;
    view.ConsumeEvents({radio},sim,&audio);
    Check(!audio.HasLocalSound(SoundEffect::RADIO_FLASH),"Radio suppresses simultaneous calls");
    Check(view.RadioMessages().size() == 2 && view.RadioMessages().back().text == "闪光弹，背闪！",
          "Simultaneous throws keep separate radio lines even during voice cooldown");
    CS2DClientView feed;
    for (WeaponId id : {WeaponId::GrenadeHE, WeaponId::GrenadeSmoke, WeaponId::GrenadeFlash,
                        WeaponId::GrenadeIncendiary, WeaponId::GrenadeMolotov, WeaponId::GrenadeDecoy}) {
        radio.weapon = id;
        feed.ConsumeEvents({radio}, sim, nullptr);
    }
    Check(feed.RadioMessages().size() == 4 && feed.RadioMessages().front().text == "闪光弹，背闪！",
          "Radio feed keeps the four latest throws without audio");
    feed.BeginTick(CS2DClientView::RadioMessageLifetime, sim, nullptr);
    Check(feed.RadioMessages().empty(), "Old throw notifications expire");
    audio.sounds.clear();
    for (int step = 0; step < 30 && p1.alive; ++step) {
        const ActorInput fireAi = fire0.ToActorInput();
        view.BeginTick(1.0f / 60.0f, sim, &fireAi);
        sim.Step(1.0f / 60.0f, {fire0, idle1});
        const auto evs = sim.DrainEvents();
        for (const auto& ev : evs) {
            if (ev.type == SimEventType::ShotFired && ev.actorId == 0) sawShot = true;
            if (ev.type == SimEventType::HitConfirm && ev.actorId == 0 && ev.targetId == 1) {
                sawHit = true;
                sawHeadshot = ev.flagD;
            }
            if (ev.type == SimEventType::KillFeed && ev.targetId == 1 && ev.actorId == 0) {
                sawKill = true;
                sawHeadshotKill = ev.flagD;
            }
            if (ev.type == SimEventType::RoundEvent && ev.roundKind == RoundEventKind::RoundWin) {
                sawRoundWin = true;
            }
        }
        view.ConsumeEvents(evs, sim, &audio);
        view.EndTick(1.0f / 60.0f, sim, true);
    }

    Check(sawShot, "CS2DSimulation emits ShotFired when InputCmd::Fire triggers");
    Check(sawHit, "CS2DSimulation emits HitConfirm on bullet impact");
    Check(sawKill && !p1.alive, "CS2DSimulation emits KillFeed when enemy dies");
    Check(sawHeadshotKill && !sim.GetKillFeed().empty() && sim.GetKillFeed().front().headshot,
          "A lethal headshot marks the authoritative event and displayed kill entry");
    Check(sawRoundWin, "CS2DSimulation emits RoundWin when last T dies");
    Check(view.RadioMessages().empty(), "Round win clears throw messages");
    Check(view.GetHitMarkerKind() == HitMarkerKind::Kill && view.GetHitMarkerTimer() > 0.0f,
          "CS2DClientView sets red Kill hit marker from SimEvent::HitConfirm");
    Check(sawHeadshot && !audio.fireSounds.empty() && audio.HasLocalSound(SoundEffect::HEADSHOT),
          "A center head hit emits the headshot event and plays its local sound");
    SimEvent helmetHit;
    helmetHit.type = SimEventType::HitConfirm;
    helmetHit.actorId = 0;
    helmetHit.targetId = 1;
    helmetHit.flagB = true;
    helmetHit.flagD = true;
    helmetHit.intParam = 1;
    audio.sounds.clear();
    view.ConsumeEvents({helmetHit}, sim, &audio);
    Check(audio.HasLocalSound(SoundEffect::HEADSHOT_HELMET) && !audio.HasLocalSound(SoundEffect::HEADSHOT),
          "A headshot kill uses the distinct helmet impact sound");
    Check(view.GetAnnouncement() == "Counter-Terrorists Win",
          "CS2DClientView shows the victory announcement for CT viewer");
    SimEvent result;
    result.type = SimEventType::RoundEvent;
    result.roundKind = RoundEventKind::RoundWin;
    audio.sounds.clear();
    result.team = Team::CT;
    view.ConsumeEvents({result}, sim, &audio);
    Check(view.GetAnnouncement() == "Counter-Terrorists Win" && audio.HasLocalSound(SoundEffect::ROUND_CT_WIN),
          "CT victory plays the CT winner cue");
    audio.sounds.clear();
    result.team = Team::T;
    view.ConsumeEvents({result}, sim, &audio);
    Check(view.GetAnnouncement() == "Terrorists Win" && audio.HasLocalSound(SoundEffect::ROUND_T_WIN),
          "T victory plays the T winner cue even for the CT viewer");
    sim.SetLocalActorId(p1.id);
    audio.sounds.clear();
    view.ConsumeEvents({result}, sim, &audio);
    Check(view.GetAnnouncement() == "Terrorists Win" && audio.HasLocalSound(SoundEffect::ROUND_T_WIN),
          "Both sides hear the same T winner cue");
    audio.sounds.clear();
    result.team = Team::CT;
    view.ConsumeEvents({result}, sim, &audio);
    Check(view.GetAnnouncement() == "Counter-Terrorists Win" && audio.HasLocalSound(SoundEffect::ROUND_CT_WIN) &&
          !audio.HasLocalSound(SoundEffect::ROUND_T_WIN), "T viewer hears CT winner cue after losing");
    sim.SetLocalActorId(p0.id);
    audio.sounds.clear();
    SimEvent defused{};
    defused.type = SimEventType::BombEvent;
    defused.bombKind = BombEventKind::Defused;
    result.team = Team::CT;
    view.ConsumeEvents({defused, result}, sim, &audio);
    Check(audio.HasLocalSound(SoundEffect::BOMB_DEFUSE) && !audio.HasLocalSound(SoundEffect::ROUND_CT_WIN),
          "Defuse announcement has priority");
    audio.voiceActive = true;
    view.BeginTick(1.9f, sim, nullptr);
    Check(!audio.HasLocalSound(SoundEffect::ROUND_CT_WIN), "Wait for actual mixer completion on a slow device");
    audio.voiceActive = false;
    view.BeginTick(0.1f, sim, nullptr);
    Check(audio.HasLocalSound(SoundEffect::ROUND_CT_WIN), "Win cue follows defuse");
    audio.sounds.clear();
    view.BeginTick(0.1f, sim, nullptr);
    Check(audio.sounds.empty(), "Win cue only emitted once");
}

void TestClientViewEventRoutingAndIsolation() {
    CS2DSimulation sim;
    sim.LoadMapHeadless(MapPath(), true);
    (void)sim.DrainEvents();

    sim.SetLocalActorId(0);
    auto& actors = sim.GetActors();
    actors[0].alive = true;
    actors[0].x = 200.0f; actors[0].y = 200.0f;
    actors[0].SetSlotWeapon(0, WeaponId::AWP);
    actors[0].weaponSlot = 0;

    CS2DClientView view;
    MockAudioSink audio;

    // 1. 开镜后发射 ShotFired(flagA=true) -> 重置开镜
    view.UpdateScopeInput(sim, true, true);
    view.TickScope(0.25f, sim);
    Check(view.GetScopeView(sim).level == 1, "CS2DClientView enters AWP scope level 1");

    {
        SimEvent shot;
        shot.type = SimEventType::ShotFired;
        shot.actorId = 0;
        shot.weapon = WeaponId::AWP;
        shot.x = 200.0f; shot.y = 200.0f;

        SimEvent scopeReset;
        scopeReset.type = SimEventType::ScopeReset;
        scopeReset.actorId = 0;
        scopeReset.scopeReason = Presentation::ScopeResetReason::ShotFired;
        scopeReset.flagA = true;
        scopeReset.flagB = false;

        SimEvent dry;
        dry.type = SimEventType::ShotFired;
        dry.actorId = 0;
        dry.flagB = true; // dry fire
        dry.flagC = true; // show HUD hint

        SimEvent hitArmor;
        hitArmor.type = SimEventType::HitConfirm;
        hitArmor.actorId = 0;
        hitArmor.targetId = 1;
        hitArmor.flagA = true;
        hitArmor.x = 260.0f; hitArmor.y = 200.0f;

        SimEvent dmg;
        dmg.type = SimEventType::DamageTaken;
        dmg.actorId = 1;
        dmg.targetId = 0;
        dmg.dirX = -1.0f;
        dmg.dirY = 0.0f;
        dmg.flagB = true;

        SimEvent remoteShot;
        remoteShot.type = SimEventType::ShotFired;
        remoteShot.actorId = 1;
        remoteShot.weapon = WeaponId::AK47;
        remoteShot.x = 340.0f; remoteShot.y = 220.0f;

        view.ConsumeEvents({shot, scopeReset, dry, hitArmor, dmg, remoteShot}, sim, &audio);
    }

    Check(view.GetScopeView(sim).level == 0,
          "CS2DClientView closes non-automatic scope on ShotFired event");
    Check(view.GetDryFireHintTimer() == 1.0f && audio.HasLocalSound(SoundEffect::DRYFIRE),
          "CS2DClientView triggers dry-fire HUD hint and local DRYFIRE audio");
    Check(view.GetHitMarkerKind() == HitMarkerKind::Armor && view.GetHitMarkerTimer() > 0.0f,
          "CS2DClientView displays Armor hit marker from HitConfirm");
    Check(view.GetDamageFlashTimer() > 0.0f,
          "CS2DClientView triggers damage vignette flash from DamageTaken");
    Check(audio.fireSounds.size() == 1 && audio.fireSounds[0] == WeaponId::AWP,
          "CS2DClientView routes local gunfire to PlayWeaponFire");
    Check(audio.fireSoundsAt.size() == 1 && audio.fireSoundsAt[0] == WeaponId::AK47,
          "CS2DClientView routes remote gunfire to spatial PlayWeaponFireAt");

    SimEvent friendly{};
    friendly.type = SimEventType::ShotFired;
    friendly.actorId = 1;
    friendly.weapon = WeaponId::AK47;
    actors[1].team = actors[0].team;
    view.ConsumeEvents({friendly}, sim, &audio);
    friendly.flagD = true;
    view.ConsumeEvents({friendly}, sim, &audio);
    Check(audio.friendlyShots == 1 && audio.fireSoundsAt.size() == 2,
          "Only real teammate shots use the quieter mix, decoys retain their normal level");

    // 2. 拆包保留通道：本地与队友同时拆包，本地死亡只停止本端通道
    {
        SimEvent p0Def;
        p0Def.type = SimEventType::BombEvent;
        p0Def.bombKind = BombEventKind::DefuseActive;
        p0Def.actorId = 0;
        p0Def.x = 200.0f; p0Def.y = 200.0f;

        SimEvent p1Def;
        p1Def.type = SimEventType::BombEvent;
        p1Def.bombKind = BombEventKind::DefuseActive;
        p1Def.actorId = 1;
        p1Def.flagA = true;
        p1Def.x = 300.0f; p1Def.y = 200.0f;

        view.ConsumeEvents({p0Def, p1Def}, sim, &audio);
        Check(audio.activeChannels[2] && audio.activeChannels[3],
              "CS2DClientView allocates distinct reserved channels 2 and 3 for concurrent defusers");

        SimEvent stop0;
        stop0.type = SimEventType::BombEvent;
        stop0.bombKind = BombEventKind::DefuseStopped;
        stop0.actorId = 0;

        SimEvent kill0;
        kill0.type = SimEventType::KillFeed;
        kill0.actorId = 2;
        kill0.targetId = 0;
        kill0.weapon = WeaponId::AK47;
        kill0.killerName = "Enemy";
        kill0.victimName = "你";

        actors[0].alive = false;
        view.ConsumeEvents({stop0, kill0}, sim, &audio);
        Check(!audio.activeChannels[2] && audio.activeChannels[3],
              "DefuseStopped on local death stops channel 2 while keeping teammate channel 3 alive");
        Check(view.IsDeathFreeze(sim) && view.GetDeathPresentation().event.weapon == WeaponId::AK47,
              "CS2DClientView enters death freeze with killer attribution on KillFeed");
    }
}

void TestInterruptedReload() {
    CS2DSimulation sim;
    CS2DClientView view;
    MockAudioSink audio;
    SimEvent first{};
    first.type = SimEventType::ReloadStarted;
    first.actorId = 0;
    first.weapon = WeaponId::AK47;
    SimEvent second = first;
    second.actorId = 1;
    view.ConsumeEvents({first, second}, sim, &audio);
    Check(audio.activeChannels[kActionChannelBase] && audio.activeChannels[kActionChannelBase + 1],
          "Simultaneous reloads own separate channels");
    SimEvent death{};
    death.type = SimEventType::KillFeed;
    death.targetId = 1;
    view.ConsumeEvents({death}, sim, &audio);
    Check(audio.activeChannels[kActionChannelBase] && !audio.activeChannels[kActionChannelBase + 1],
          "Death cuts the victim's reload without interrupting another actor");
    sim.LocalActor().reloading = false;
    view.EndTick(.01f,sim,true);
    Check(!audio.activeChannels[kActionChannelBase], "Cancelling reload stops the remaining action sound");
}

void TestScopedSniperShotDirection() {
    CS2DSimulation sim;
    sim.SetMatchMode(MatchMode::DeathMatch);
    sim.SetRngSeed(31);
    if (!sim.LoadMapHeadless(MapPath(), true)) {
        Check(false, "Scoped sniper fixture loads");
        return;
    }
    sim.GetActors().resize(1);
    sim.EnsureBotAi();

    CS2DMapData openMap;
    openMap.mapWidth = openMap.mapHeight = 40;
    openMap.tileWidth = openMap.tileHeight = 32;
    sim.GetWorld().Build(openMap);

    CS2DClientView view;
    auto& player = sim.LocalActor();
    player.x = player.y = 450.0f;
    player.vx = player.vy = 0.0f;
    for (WeaponId weapon : {WeaponId::AWP, WeaponId::SSG08, WeaponId::SCAR20, WeaponId::G3SG1}) {
        player.SetSlotWeapon(0, weapon);
        player.weaponSlot = 0;
        for (int level : {1, 2}) {
            player.LoadAmmoFromSlot();
            player.fireStates[0] = {};
            player.shootCooldown = 0.0f;
            player.prevMouseDown = false;
            sim.SetActorScopeView(player.id, level, 1.0f);
            view.SetAimTarget(sim, 950.0f, 450.0f, true);
            if (level == 2) player.ApplyWeaponRecoil(1.0f);

            const float aim = view.GetRenderAimAngle(sim);
            const float spread = Ballistics::Spread(weapon, 0.0f, 1.0f,
                player.BallisticInaccuracy(), player.fireStates[0].shot);
            const size_t bulletCount = sim.GetBullets().size();
            sim.DrainEvents();
            InputCmd fire;
            fire.actorId = player.id;
            fire.aimX = 950.0f;
            fire.aimY = 450.0f;
            fire.Set(InputButton::Fire, true);
            sim.Step(0.0f, {fire});

            const auto label = std::string(WeaponDB::Get(weapon).name) + " scope level " + std::to_string(level);
            const auto angleError = [&](float angle) {
                return std::abs(std::remainder(angle - aim, 2.0f * Tuning::Pi));
            };
            const auto& bullets = sim.GetBullets();
            Check(bullets.size() == bulletCount + 1 &&
                  angleError(std::atan2(bullets.back().vy, bullets.back().vx)) <= spread + 1e-5f,
                  (label + " fires within the spread around the pre-shot reticle").c_str());
            const auto events = sim.DrainEvents();
            const auto shot = std::find_if(events.begin(), events.end(), [&](const SimEvent& event) {
                return event.type == SimEventType::ShotFired && event.actorId == player.id;
            });
            Check(shot != events.end() && angleError(std::atan2(shot->dirY, shot->dirX)) < 1e-5f,
                  (label + " reports the same shot center to presentation").c_str());
            Check(angleError(view.GetRenderAimAngle(sim)) > 0.01f,
                  (label + " still moves the reticle after firing").c_str());
        }
    }
}

void TestBoltActionSound() {
    CS2DSimulation sim;
    if (!sim.LoadMapHeadless(MapPath(), true)) {
        Check(false, "Bolt-action fixture loads");
        return;
    }
    auto& actor = sim.LocalActor();
    actor.weapons[0] = WeaponId::AWP;
    actor.weaponSlot = 0;
    CS2DClientView view;
    MockAudioSink audio;
    SimEvent shot;
    shot.type = SimEventType::ShotFired;
    shot.actorId = sim.GetLocalActorId();
    shot.weapon = WeaponId::AWP;
    view.ConsumeEvents({shot}, sim, &audio);
    view.EndTick(.15f, sim, true);
    Check(!audio.HasSound(SoundEffect::SNIPER_BOLT), "AWP cycling starts after the gunshot");
    view.EndTick(.10f, sim, true);
    Check(audio.HasLocalSound(SoundEffect::SNIPER_BOLT), "AWP cycles after a short delay");

    audio.sounds.clear();
    actor.weapons[0] = WeaponId::SSG08;
    shot.weapon = WeaponId::SSG08;
    view.ConsumeEvents({shot}, sim, &audio);
    actor.weaponSlot = 1;
    view.EndTick(.25f, sim, true);
    Check(!audio.HasSound(SoundEffect::SNIPER_BOLT), "Switching away cancels the pending bolt");
    actor.weaponSlot = 0;
    actor.weapons[0] = WeaponId::SCAR20;
    shot.weapon = WeaponId::SCAR20;
    view.ConsumeEvents({shot}, sim, &audio);
    view.EndTick(.25f, sim, true);
    Check(!audio.HasSound(SoundEffect::SNIPER_BOLT), "Semi-automatic sniper skips bolt audio");
}

void TestSkinTransfer(){
    struct Fixture:CS2DSimulation {
        using CS2DSimulation::DropEquipmentOnDeath;
        using CS2DSimulation::drops_;
    } sim;
    Skin::Design design;
    design.weapon=WeaponId::M4A4;design.knife=0;
    design.marks.push_back({Skin::Fill,0,0,0,0,0,8,20,44,255});
    auto first=Skin::decode(design.encode());
    design.marks[0].b=80;
    auto second=Skin::decode(design.encode());
    Check(first && second && first->version!=second->version,"Different artwork has different version IDs");
    for(int offset:{0,1,2,3,10,11,16}){
        auto bytes=design.encode();bytes[offset]=255;
        Check(!Skin::decode(bytes),"Invalid skin data rejected");
    }
    Check(!Skin::decode(Skin::Bytes(2000)) && !Skin::decode({1}),"Oversize or truncated art rejected");
    sim.SetPlayerTeam(Team::CT);
    if(!sim.LoadMapHeadless(MapPath(),true) || sim.GetActors().size()<2){Check(false,"skin test setup");return;}
    auto& user=sim.GetPlayer();
    auto& peer=sim.GetActors()[1];
    auto& preference=sim.outfits[user.id][0][int(design.weapon)];
    preference=first;user.money=15000;
    if(!sim.TryBuyFor(user.id,design.weapon)){Check(false,"skin purchase");return;}
    auto id=user.equipment[0].id;
    preference=second;
    Check(user.equipment[0].skin==first,"Changing current choice cannot repaint an existing item");
    user.weaponSlot=0;user.LoadAmmoFromSlot();
    sim.DropCurrentWeaponFor(user.id);
    if(sim.drops_.empty()){Check(false,"manual drop");return;}
    auto& drop=sim.drops_.back();drop.pickupDelay=0;
    peer.x=drop.x;peer.y=drop.y;peer.ClearSlotWeapon(0);
    sim.TryPickupDropsFor(peer.id,true);
    Check(peer.equipment[0].skin==first && peer.equipment[0].id==id,"Pickup transfers instance with immutable finish");
    sim.DropEquipmentOnDeath(peer);
    Check(!sim.drops_.empty() && sim.drops_.back().equipment.skin==first &&
          sim.drops_.back().equipment.id==id,"Death drop retains instance and skin");
    Check(sim.TryBuyFor(user.id,design.weapon) && user.equipment[0].skin==second &&
          user.equipment[0].id!=id,"Fresh purchase uses current selection");
    Check(!sim.EquippedSkin(user.id,Team::T,design.weapon),"Opposite side has independent preferences");
}

void TestKnifePresentation() {
    struct KnifeSink : MockAudioSink {
        int drawn = -1, swung = -1, drawChannel = -1;
        void PlayKnife(int model, bool swing, int channel) override {
            if (swing) swung = model;
            else { drawn = model; drawChannel = channel; }
        }
    } audio;
    CS2DSimulation sim;
    CS2DClientView view;
    if (!sim.LoadMapHeadless(MapPath(), true)) {
        Check(false, "Knife presentation test map loads");
        return;
    }
    auto kits = WeaponDB::DefaultMatchLoadouts();
    Check(!kits.t.knife && !kits.ct.knife && !Knives::FromKey("unknown"),
          "Missing or unknown knife keys use the original dagger");
    kits.ct.knife = -1;
    kits.t.knife = Knives::count;
    Check(WeaponDB::SanitizeMatchLoadouts(kits) == WeaponDB::DefaultMatchLoadouts(),
          "Malformed cosmetic indices cannot escape the catalog");
    for (int i = 1; i < Knives::count; ++i) {
        const auto& model = Knives::Get(i);
        Check(i == Knives::FromKey(model.key) && model.Held() != model.Icon() &&
              model.Sound(false) != model.Sound(true), "Each knife has a stable key and separate art and sound paths");
    }
    kits.ct.knife = Knives::FromKey("butterfly");
    kits.t.knife = Knives::FromKey("m9");
    sim.SetMatchLoadouts(kits);
    SimEvent draw{};
    draw.type = SimEventType::WeaponSwitched;
    draw.actorId = sim.GetLocalActorId();
    draw.weapon = WeaponId::Knife;
    SimEvent swing = draw;
    swing.type = SimEventType::ShotFired;
    swing.flagA = true;
    for (Team side : {Team::CT, Team::T}) {
        sim.LocalActor().team = side;
        view.ConsumeEvents({draw, swing}, sim, &audio);
        const int expected = side == Team::CT ? kits.ct.knife : kits.t.knife;
        Check(expected && audio.drawn == expected && audio.swung == expected &&
              audio.drawChannel == kActionChannelBase + draw.actorId,
              "Draw and swing use current side's model and preserve equip channel");
    }
    draw.actorId = swing.actorId = (draw.actorId + 1) % kMaxActors;
    audio.drawn = audio.swung = -1;
    view.ConsumeEvents({draw, swing}, sim, &audio);
    Check(audio.drawn == -1 && audio.swung == -1 && !audio.switchSoundsAt.empty() &&
          audio.HasSpatialSound(SoundEffect::KATANA_SWING), "Remote knives keep spatial audio");
}

void TestOperatorMotion() {
    using namespace Operators;
    int count=0;
    for (int i=0;i<256;i++) {
        const auto code=Style::unpack(i).code();
        count+=Style::valid(i);
        Check(code==(Style::valid(i)?i:0),"Appearance byte sanitized and reversible");
    }
    Check(count==192 && !Style::unpack(-1).code() && !Style::unpack(256).code(),"Bounded team styles");
    Motion b;
    Presentation::WeaponMotion m;
    auto pose=[&](float reload=0,bool dead=false,float age=0,bool reduced=false,int slot=0) {
        const auto& def=WeaponDB::Get(slot==2?WeaponId::Knife:WeaponId::AK47);
        auto gun=Presentation::SamplePose(m,def,1,0,0,0,reload,0,0,reduced);
        return sample(b,m,0,0,slot,def,0,reload,0,0,0,reduced,dead,age,202,gun);
    };
    b.advance(.1f,0,0,0,100,true,0);
    const auto idle=pose();
    Check(idle.breath>0 && pose(0,false,0,true).breath<idle.breath && idle.head.length()==0,
          "Breathing leaves head anchor fixed and honors reduced motion");
    Check((pose(.37f).arm[0].hand-idle.arm[0].hand).length()>60,"Support hand travels with magazine");
    for(int dir=0;dir<8;dir++) {
        const float a=dir*pi/4;
        for(int frame=0;frame<20;frame++)
            b.advance(.016f,120*std::cos(a),120*std::sin(a),0,100,true,0);
        b.phase=pi/2;
        auto first=pose();
        b.phase+=pi;
        auto second=pose();
        auto l=first.foot[0]-second.foot[0],r=first.foot[1]-second.foot[1];
        Check(l.dot(r)<-4000 && l.length()<=137 && r.length()<=137 &&
              first.head.length()==0 && first.weight>.8f,
              "Feet alternate with a short projected stride in eight directions");
        const auto reduced=pose(0,false,0,true);
        Check((reduced.foot[0]-idle.foot[0]).length() < (second.foot[0]-idle.foot[0]).length()*.6f,
              "Reduced motion shortens foot travel");
        for(int frame=0;frame<24;frame++) {
            b.phase=frame*pi/12;
            const auto p=pose();
            Check(p.foot[0].x < 224 && p.foot[1].x > 288 &&
                  p.foot[0].y <= 480 && p.foot[1].y <= 480,
                  "Boots stay on their own side and close to the body");
        }
    }
    Motion run;
    for (int i=0;i<3;++i) run.advance(.1f,120,0,0,100,true,0);
    Check(std::abs(run.phase-pi)<.001f,"One audible stride advances the gait by half a cycle");
    b.advance(.016f,0,0,1,100,true,0);
    Check(b.settling>.5f && b.hipLag>b.turnLag && pose().bag.length()>0,"Stop and turn move shoulder and pack");
    b.released=.06f;
    Check(pose().followThrough && pose().arm[1].hand.x>385,"Throw arm extends before fallback draw");
    b.released=2;
    b.hit(0,1);
    b.impact=.055f;
    const auto left=pose(0,true,.6f);
    b.hit(0,-1);
    const auto right=pose(0,true,.6f);
    Check(left.deathAngle*right.deathAngle<0 && left.fall==1 && left.opacity==1 &&
          pose(0,true,CharacterFrames::CorpseSeconds).opacity<.001f,"Directional fall, settle and fade");
    b.advance(.016f,0,0,1,0,false,0);
    b.advance(.016f,0,0,0,100,true,2);
    Check(!pose().followThrough && pose().impact==0 && pose().weight==0 &&
          b.turnLag==0 && b.hipLag==0,"Respawn clears prior impulses even without an explicit spawn event");
    const auto resting=pose(0,false,0,false,2);
    m.inspect=1.3f;
    Check(pose(0,false,0,false,2).arm[1].hand.y<resting.arm[1].hand.y-15,
          "Inspection lifts the knife hand");
}

void TestCombatPresentation() {
    using namespace Presentation;
    WeaponMotion motion;
    for (int i = 0; i < 36; ++i)
        motion.update(WeaponId::AK47, 120, 0, 1.f / 60, false);
    const auto &gun = WeaponDB::Get(WeaponId::AK47);
    const auto pose = [&](float progress, bool reduce = false) {
        return SamplePose(motion, gun, 0, 0, 0, 0, progress, 0, 0, reduce);
    };
    Check(pose(0).slide > .3f && pose(0, true).slide < .22f, "Stop inertia respects reduced motion");
    for (int i = 0; i < 60; ++i)
        motion.update(gun.id, 0, 0, 1.f / 60, false);
    Check(std::abs(pose(0).slide) < .001f && std::abs(pose(0).side) < .001f, "Standing pose settles");
    Check(pose(.36f).magTravel > .9f && pose(.36f).magAlpha > .8f && pose(1).magAlpha == 0,
          "Magazine leaves grip and returns by end of reload");
    const auto &knife = WeaponDB::Get(WeaponId::Knife);
    motion.update(knife.id, 0, 0, .01f, false);
    const auto turn = [&](int model, bool reduce = false) {
        return SamplePose(motion, knife, model, 0, 0, 0, 0, 0, 0, reduce).turn;
    };
    Check(turn(1) > 3 && turn(4) < -2 && std::abs(turn(1, true)) < 1,
          "Distinct knife draws and reduced rotation");
    motion.equipped = 1;
    motion.inspect = WeaponMotion::inspectionDuration * .55f;
    Check(turn(1) > 6 && turn(4) < 0 && std::abs(turn(1, true)) < .25f,
          "Inspection poses distinguish knife types");
    motion.update(knife.id, 0, 0, .01f, true);
    Check(motion.inspect == 0, "An action interrupts inspection");
    const auto left = RoomResponse::Position(-65, 0, 24, 160);
    const auto right = RoomResponse::Position(65, 0, 24, 160);
    const auto centre = RoomResponse::Position(0, 0, 24, 160);
    Check(left.left == right.right && left.right == right.left && left.left > left.right &&
              centre.left == centre.right,
          "Screen-space stereo pan mirrors at equal distances");
    Check(centre.attenuation > left.attenuation && left.attenuation > 0 &&
              RoomResponse::Position(160, 0, 24, 160).attenuation == 0,
          "Audio fades to zero at original limit");
    const int16_t pulse[] = {28000, 0};
    const auto room = RoomResponse::Render(pulse, 1, 44100, true, false);
    const auto wall = RoomResponse::Render(pulse, 1, 44100, false, true);
    Check(room.size() > 9000 && std::any_of(room.begin() + 1000, room.end(), [](int v) { return v > 100; }),
          "Room impulse has delayed reflections");
    Check(wall.size() == 2 && wall[0] > 0 && wall[0] < room[0] && wall[1] == 0, "Wall damps direct transients");
    Check(RoomResponse::Render(nullptr, 1, 44100, true, true).empty() &&
              RoomResponse::Render(pulse, 1, 0, true, false).empty(),
          "Invalid sound data falls back");
    const auto nearLeft=RoomResponse::FootstepPosition(-16,0,289,1);
    const auto nearRight=RoomResponse::FootstepPosition(16,0,289,1);
    Check(nearLeft.right*4 < nearLeft.left && nearLeft.right == nearRight.left &&
          nearLeft.left == nearRight.right, "Nearby footsteps retain a strong mirrored pan");
    auto impulse=[](float x,float y,float transmission) {
        std::array<int16_t,128> samples{12000,12000};
        RoomResponse::FootstepFilter filter(x,y,transmission,44100);
        filter.process(samples.data(),10);
        filter.process(samples.data()+20,54);
        return samples;
    };
    const auto west=impulse(-80,0,1),east=impulse(80,0,1);
    Check(west[0]==12000 && west[1]==0 && west[49]==12000 &&
          east[1]==12000 && east[0]==0 && east[48]==12000,
          "Far ear delay mirrors across mixer buffer boundaries");
    const auto north=impulse(0,-80,1),south=impulse(0,80,1);
    Check(north[0]>12000 && south[0]<12000 && north[0]==north[1] && south[0]==south[1],
          "Vertical direction changes timbre without introducing sideways pan");
    Check(impulse(-80,0,.3f)[0]<impulse(-80,0,.6f)[0] && impulse(-80,0,.6f)[0]<west[0],
          "Increasing obstruction rolls off high frequencies progressively");
}

void TestShotPresentation() {
    CS2DSimulation sim;
    if (!sim.LoadMapHeadless(MapPath(), true)) {
        Check(false, "Shot presentation test map loads");
        return;
    }
    (void)sim.DrainEvents();
    auto& actor = sim.LocalActor();
    actor.alive = true;
    actor.SetSlotWeapon(0, WeaponId::AK47);
    actor.weaponSlot = 0;
    CS2DClientView view;
    MockAudioSink audio;
    SimEvent shot{};
    shot.type = SimEventType::ShotFired;
    shot.actorId = sim.GetLocalActorId();
    shot.weapon = actor.CurrentWeapon().id;
    view.Inspect(actor);
    Check(view.Inspection(actor) > 0, "Local inspection starts");
    view.Inspect(actor);
    Check(view.Inspection(actor) == 0, "Second press ends inspection");
    actor.reloading = true;
    view.Inspect(actor);
    Check(view.Inspection(actor) == 0, "Cannot inspect during reload");
    actor.reloading = false;
    actor.SetSlotWeapon(0, WeaponId::AWP);
    view.Inspect(actor);
    view.UpdateScopeInput(sim, true, true);
    view.UpdateScopeInput(sim, false, false);
    Check(view.Inspection(actor) == 0, "Scope input cancels inspection even between ticks");
    actor.SetSlotWeapon(0, WeaponId::AK47);
    view.Inspect(actor);
    Check(view.GetShotFeedback(actor).flash == 0.f, "Idle actor has no presentation flash");
    SimEvent dry = shot; dry.flagB = true;
    SimEvent decoy = shot; decoy.flagD = true;
    view.ConsumeEvents({dry, decoy}, sim, &audio);
    Check(view.GetShotFeedback(actor).flash == 0.f, "Dry fire and decoy events have no actor flash");
    view.ConsumeEvents({shot}, sim, &audio);
    Check(view.Inspection(actor)==0, "Shot clears inspection");
    const auto first = view.GetShotFeedback(actor);
    Check(first.flash > 0.f && first.kick > 0.f, "Shot immediately produces a visual pulse");
    view.BeginTick(.06f, sim, nullptr);
    Check(view.GetShotFeedback(actor).flash == 0.f, "Visual flash fades before the next pulse");
    view.ConsumeEvents({shot}, sim, &audio);
    Check(view.GetShotFeedback(actor).flash == first.flash, "New shot starts a fresh presentation pulse");
    SimEvent spawn{}; spawn.type = SimEventType::ActorSpawned; spawn.actorId = shot.actorId;
    view.ConsumeEvents({spawn}, sim, &audio);
    Check(view.GetShotFeedback(actor).flash == 0.f, "Respawn clears stale presentation pulse");
    view.ConsumeEvents({shot}, sim, &audio);
    view.BeginTick(.13f, sim, nullptr);
    Check(view.GetShotFeedback(actor).kick == 0.f && view.GetShotFeedback(actor).flash == 0.f,
          "Presentation pulse expires completely");
    SimEvent hit{}; hit.type = SimEventType::HitConfirm; hit.actorId = shot.actorId;
    hit.targetId = 1; hit.flagA = true;
    audio.sounds.clear();
    view.ConsumeEvents({hit, hit, hit}, sim, &audio);
    const auto impacts = std::count_if(audio.sounds.begin(), audio.sounds.end(), [](const auto& s) {
        return s.effect == SoundEffect::ARMOR_HIT && !s.spatial;
    });
    Check(impacts == 1, "Multiple impact events in one tick produce one local feedback sound");
    Check(view.GetHitMarkerKind() == HitMarkerKind::Armor && view.GetHitMarkerTimer() > 0.f,
          "Local armored impact displays its HUD cue");
}

} // namespace

int main() {
    TestDeathmatchSpawnPools();
    TestHalftimeEquipAudio();
    TestPlantedObjectiveElimination();
    TestShortMatchRules();
    TestInputCmdRoundTrip();
    TestHeadlessSimulationAndEvents();
    TestClientViewEventRoutingAndIsolation();
    TestInterruptedReload();
    TestScopedSniperShotDirection();
    TestBoltActionSound();
    TestKnifePresentation();
    TestSkinTransfer();
    TestOperatorMotion();
    TestCombatPresentation();
    TestShotPresentation();

    std::printf("\n===== pixelsim_event_test: %d passed, %d failed =====\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
