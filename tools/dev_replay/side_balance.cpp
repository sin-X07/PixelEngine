#include "CS2D/CS2DSimulation.hpp"
#include <string>
#include <fstream>
#include <iostream>
#include <memory>

// One headless match per process to isolate RNG and map caches.
int main(int argc, char** argv) {
    if (argc != 6) return 2;
    std::cout.setstate(std::ios::failbit);
    const std::string map = argv[1];
    const int seed = std::stoi(argv[2]), target = std::stoi(argv[4]);
    const Team side = std::string(argv[3]) == "T" ? Team::T : Team::CT;
    if ((target != 5 && target != 13) || (map != "dust_2" && map != "mirage" && map != "ancient_ruins") ||
        (std::string(argv[3]) != "CT" && std::string(argv[3]) != "T")) return 2;
    auto sim = std::make_unique<CS2DSimulation>();
    sim->SetMatchMode(MatchMode::BombDefusal, target);
    sim->SetRngSeed(seed);
    sim->SetPlayerTeam(side);
    sim->SetCoachLlmEnabled(false);
    if (!sim->LoadMapHeadless("assets/cs2d/maps/" + map + ".tmj", true)) return 3;
    if (sim->GetActorCount() != 10 || sim->GetPlayer().team != side) return 4;
    sim->SetActorController(0, ControllerKind::Bot, 0, "BOT");
    sim->SetBotDifficulty(1);
    (void)sim->DrainEvents();
    std::ofstream out(argv[5]);
    out << "map,target,seed,start,round,winner,first,plant,timeout,live_seconds,first_seconds,first_x,first_y\n";
    int rounds = 0, live = 0, firstTick = 0;
    float x = 0, y = 0;
    Team first = Team::None;
    bool plant = false, done = false;
    for (int tick = 0; tick < 60*300*target*2 && !sim->IsMatchOver(); ++tick) {
        if (sim->GetRoundPhase() != RoundPhase::Live) done = false;
        else if (!done) ++live;
        sim->Step(1.f/60, {});
        for (const auto& ev : sim->DrainEvents()) {
            if (done) continue;
            if (ev.type == SimEventType::KillFeed && first == Team::None &&
                ev.team != Team::None && ev.team != ev.victimTeam) {
                first = ev.team;
                firstTick = live;
                x = ev.x;
                y = ev.y;
            }
            if (ev.type == SimEventType::BombEvent && ev.bombKind == BombEventKind::Planted) plant = true;
            if (ev.type != SimEventType::RoundEvent || ev.roundKind != RoundEventKind::RoundWin) continue;
            bool aliveT = false;
            for (auto& a : sim->GetActors()) if (a.team == Team::T && a.alive) aliveT = true;
            out << map << ',' << target << ',' << seed << ',' << argv[3] << ',' << ++rounds << ','
                << (ev.team == Team::T ? "T" : "CT") << ','
                << (first == Team::None ? "-" : first == Team::T ? "T" : "CT") << ','
                << plant << ',' << (!plant && ev.team == Team::CT && aliveT) << ','
                << live/60.0 << ',' << firstTick/60.0 << ',' << x << ',' << y << std::endl;
            first = Team::None;
            live = firstTick = 0;
            x = y = 0;
            plant = false;
            done = true;
        }
    }
    return out && sim->IsMatchOver() && rounds >= target ? 0 : 5;
}
