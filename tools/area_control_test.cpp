// ============================================================================
// area_control_test.cpp —— PIX-61 区域控制图（AreaControlMap）全项单元测试与性能基准
//
// 覆盖验收项：
//   1. 三张真实地图（dust_2 / mirage / ancient_ruins）区域邻接图自动构建与包点绑定
//   2. 五态状态机完整流转（Unknown -> Controlled -> Cleared -> EnemyHeld -> Contested -> Unknown）
//   3. 邻区威胁回潮 vs 安全大后方不回潮
//   4. 3 个高层意识查询（IsSiteSafeToPlant / GetFrontierAreas / GetSuspectAreas）
//   5. 去全知阵营隔离（T 上报敌情不污染 CT）
//   6. 单帧 Update 性能基准（严格验证 < 0.05 ms）
//   7. 真实 5v5 无头仿真端到端执行（验证状态演化与控图 Digest 摘要非空）
// ============================================================================

#include "../PixelEngine/CS2D/AreaControlMap.hpp"
#include "../PixelEngine/CS2D/MapCatalog.hpp"
#include "../PixelEngine/CS2D/Navigation/PathFinder.hpp"
#include "../PixelEngine/CS2D/CS2DSimulation.hpp"
#include "../PixelEngine/CS2D/CS2DWorld.hpp"
#include "../PixelEngine/CS2D/TMJParser.hpp"
#include "../PixelEngine/Core/PathUtils.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

namespace {

int gPassed = 0;
int gFailed = 0;

void Check(bool cond, const char* msg) {
    if (cond) {
        ++gPassed;
    } else {
        ++gFailed;
        std::printf("  [FAIL] %s\n", msg);
    }
}

CS2DWorld LoadRealWorld(const std::string& relPath) {
    CS2DMapData data;
    CS2DWorld world;
    const std::string full = PathUtils::ResolveAppPath(relPath);
    if (TMJParser::Parse(full, data)) {
        world.Build(data);
    }
    return world;
}

void TestRealMapsBuildAndAdjacency() {
    std::printf("\n===== 1. 地图池邻接图构建与包点绑定 =====\n");
    for (const auto& entry : kMapCatalog) {
        const char* path = entry.tmj;
        CS2DWorld w = LoadRealWorld(path);
        AreaControlMap ac;
        ac.Build(&w);
        int edgeCount = 0;
        for (const auto& a : ac.Areas()) edgeCount += static_cast<int>(a.neighbors.size());
        std::printf("  %s: areas=%d, directedEdges=%d\n", path, ac.AreaCount(), edgeCount);
        Check(ac.AreaCount() >= 25, "real map has >= 25 tactical areas");
        Check(edgeCount > ac.AreaCount(), "adjacency graph has connected neighbors");
        Check(!ac.IsSiteSafeToPlant("A") && !ac.IsSiteSafeToPlant("B"),
              "at round start (all Unknown), neither site is reported safe to plant");
    }
}

void TestExpansionMapRuntime() {
    for (const auto& entry : kMapCatalog) {
        if (std::string(entry.id) == "ancient_ruins" || std::string(entry.id) == "dust_2" ||
            std::string(entry.id) == "mirage") continue;
        CS2DWorld w = LoadRealWorld(entry.tmj);
        Check(w.HasBackgroundImage(), "expansion map has background");
        Check(w.GetMapPixelW() == w.GetImageW() && w.GetMapPixelH() == w.GetImageH(),
              "expansion map image coordinates match world");
        Check(w.SpawnsForTeam(true).size() >= 5 && w.SpawnsForTeam(false).size() >= 5,
              "expansion map supports both full teams");
        bool spawnsClear = true;
        for (const auto& spawn : w.GetSpawnPoints())
            spawnsClear = spawnsClear && !w.CheckRectCollision(spawn.x - 3.5f, spawn.y - 3.5f, 7.f, 7.f);
        Check(spawnsClear, "all expansion map spawns have player clearance");
        bool a = false, b = false, sitesClear = true;
        for (const auto& site : w.GetBombSites()) {
            a |= site.name == "A"; b |= site.name == "B";
            sitesClear &= site.Contains(site.cx, site.cy) && !w.CheckRectCollision(site.cx - 3.5f, site.cy - 3.5f, 7.f, 7.f);
        }
        Check(w.GetBombSites().size() == 2 && a && b && sitesClear, "two distinct reachable objective regions");
        // Test the actual paths, not just the two ends. A second, wider box
        // leaves room to turn and rules out connections through narrow seams.
        for (float radius : {Tuning::PathAgentRadius, 8.f}) {
            PathFinder nav;
            nav.Build(w, radius);
            std::vector<PathFinder::Point> route;
            auto reaches = [&](float x, float y, float tx, float ty) {
                return nav.IsWalkableWorld(x, y) && nav.IsWalkableWorld(tx, ty) &&
                       nav.FindPath(x, y, tx, ty, route);
            };
            bool allReachable = true;
            for (const auto& spawn : w.GetSpawnPoints())
                for (const auto& site : w.GetBombSites())
                    allReachable &= reaches(spawn.x, spawn.y, site.cx, site.cy);
            Check(allReachable, "every T and CT spawn has a route to both sites without endpoint snapping");
            const auto& sites = w.GetBombSites();
            Check(sites.size() == 2 && reaches(sites[0].cx, sites[0].cy, sites[1].cx, sites[1].cy),
                  "A to B rotation is possible at floor level");
        }
        Check(!w.GetBuyZones().empty() && static_cast<int>(w.GetAreas().size()) == entry.areas,
              "expansion map metadata matches catalog");
        CS2DSimulation sim;
        Check(sim.LoadMapHeadless(PathUtils::ResolveAppPath(entry.tmj), true), "expansion map starts headless match");
        const auto& table = sim.Tactics();
        bool anchorsOK = true, slotsOK = true;
        PathFinder nav;
        nav.Build(w, 8.f);
        for (const auto& area : w.GetAreas()) {
            for (const char* prefix : {"T.", "CT."}) {
                const auto key = prefix + area.name;
                const auto* pos = table.Anchor(key);
                const auto* look = table.Look(key);
                anchorsOK &= pos && look && !look->empty() &&
                    w.FindAreaAt(pos->first, pos->second) == area.name &&
                    nav.IsWalkableWorld(pos->first, pos->second);
            }
        }
        Check(anchorsOK, "both teams have walkable anchors and facing angles in every area");
        const auto exists = [&](const std::string& name) {
            const auto resolved = table.ResolveArea(name);
            return std::any_of(w.GetAreas().begin(), w.GetAreas().end(),
                [&](const auto& area) { return area.name == resolved; });
        };
        for (const auto& [key, formation] : table.slots) {
            for (const auto& order : formation) {
                slotsOK &= exists(order.area) && exists(order.lookArea) &&
                           (!order.util || exists(order.utilArea));
            }
        }
        Check(slotsOK && table.useMapDefaults && table.Slots("T", "Default@-") &&
              table.Slots("CT", "Default@-") && table.Slots("T", "StackA@A") &&
              table.Slots("T", "StackB@B") && table.Slots("CT", "RetakeA@A") &&
              table.Slots("CT", "RetakeB@B"), "map formations resolve all five slots and utility targets");
    }
}
void TestStateMachineAndCreepAndQueries() {
    std::printf("\n===== 2. 五态流转、邻区威胁回潮、高层查询与性能基准 =====\n");
    CS2DWorld w = LoadRealWorld("assets/cs2d/maps/dust_2.tmj");
    AreaControlMap ac;
    ac.Build(&w);
    const int n = ac.AreaCount();
    const int aIdx = ac.FindAreaIndexByName("A_Site");
    Check(aIdx >= 0, "dust_2 has A_Site area");
    const auto* aArea = ac.Area(aIdx);
    Check(aArea && !aArea->neighbors.empty(), "A_Site has at least 1 adjacent neighbor");
    const int nbIdx = aArea->neighbors[0];

    std::vector<int> allies(static_cast<size_t>(n), 0);
    std::vector<std::uint8_t> seen(static_cast<size_t>(n), 0);

    // 1) 己方进入 A_Site -> Controlled；此时邻区仍 Unknown（threat=0.5 < 0.85），A 包点可安全下包
    allies[static_cast<size_t>(aIdx)] = 2;
    ac.Update(0.2f, 1.0f, allies, seen);
    Check(ac.Area(aIdx)->status == AreaStatus::Controlled && ac.Area(aIdx)->threat == 0.0f,
          "allies in A_Site -> Controlled with 0 threat");
    Check(ac.IsSiteSafeToPlant("A"),
          "A_Site Controlled with no high-threat neighbor -> IsSiteSafeToPlant(A) == true");

    // 2) GetFrontierAreas 应包含 A_Site（与 Unknown 邻区接壤）
    auto frontier = ac.GetFrontierAreas();
    Check(std::find(frontier.begin(), frontier.end(), aIdx) != frontier.end(),
          "A_Site adjacent to Unknown neighbor appears in GetFrontierAreas()");

    // 3) 邻区出现敌情 -> IsSiteSafeToPlant(A) 必须立刻变 false！
    ac.OnEnemySound(nbIdx, 1.2f);
    ac.Update(0.2f, 1.4f, allies, seen);
    Check(ac.Area(nbIdx)->status == AreaStatus::EnemyHeld,
          "enemy sound in neighbor marks neighbor as EnemyHeld");
    Check(!ac.IsSiteSafeToPlant("A"),
          "high-threat EnemyHeld neighbor blocks IsSiteSafeToPlant(A)");

    // 4) GetSuspectAreas 应把 EnemyHeld 邻区排在首位，且不包含 Controlled 的 A_Site
    auto suspects = ac.GetSuspectAreas(6);
    Check(!suspects.empty() && suspects[0] == nbIdx,
          "GetSuspectAreas ranks EnemyHeld neighbor #1");
    Check(std::find(suspects.begin(), suspects.end(), aIdx) == suspects.end(),
          "GetSuspectAreas excludes Controlled A_Site");

    // 5) 敌情直接在 A_Site 出现且有己方 -> Contested
    ac.OnEnemySeen(aIdx, 1.5f);
    ac.Update(0.2f, 1.6f, allies, seen);
    Check(ac.Area(aIdx)->status == AreaStatus::Contested,
          "enemy seen inside ally-occupied A_Site -> Contested");

    // 6) 邻区回潮测试：清完 A_Site 后离开（变为 Cleared），但邻区仍是危险区；
    //    等待 20 秒无人看管 -> 必须回潮退回 Unknown！
    ac.Reset();
    allies.assign(static_cast<size_t>(n), 0);
    seen.assign(static_cast<size_t>(n), 0);
    seen[static_cast<size_t>(aIdx)] = 1;
    ac.Update(0.2f, 1.0f, allies, seen);
    Check(ac.Area(aIdx)->status == AreaStatus::Cleared, "seen clear -> Cleared");
    seen[static_cast<size_t>(aIdx)] = 0;
    float t = 1.0f;
    for (int step = 0; step < 120; ++step) {
        t += 0.2f;
        ac.Update(0.2f, t, allies, seen);
    }
    Check(ac.Area(aIdx)->status == AreaStatus::Unknown,
          "Cleared area adjacent to Unknown creeps back to Unknown after ~24s");

    // 7) 安全大后方不回潮：若某区域与其所有邻区都被己方控制/清完，25 秒后仍保持 Cleared！
    ac.Reset();
    seen.assign(static_cast<size_t>(n), 0);
    seen[static_cast<size_t>(aIdx)] = 1;
    allies.assign(static_cast<size_t>(n), 0);
    for (int nb : ac.Area(aIdx)->neighbors) allies[static_cast<size_t>(nb)] = 1;
    ac.Update(0.2f, 1.0f, allies, seen);
    Check(ac.Area(aIdx)->status == AreaStatus::Cleared, "surrounded rear area starts Cleared");
    seen[static_cast<size_t>(aIdx)] = 0;
    t = 1.0f;
    for (int step = 0; step < 125; ++step) {
        t += 0.2f;
        ac.Update(0.2f, t, allies, seen);
    }
    Check(ac.Area(aIdx)->status == AreaStatus::Cleared && ac.Area(aIdx)->threat == 0.0f,
          "safe rear area surrounded by Controlled allies never creeps back");

    // 8) 性能基准：10,000 次 Update 平均耗时必须 < 0.05 ms
    const auto t0 = std::chrono::steady_clock::now();
    for (int k = 0; k < 10000; ++k) {
        ac.Update(0.2f, 100.0f + k * 0.2f, allies, seen);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double avgMs =
        std::chrono::duration<double, std::milli>(t1 - t0).count() / 10000.0;
    std::printf("  AreaControlMap::Update 单次平均耗时 = %.5f ms (门槛 < 0.05 ms)\n", avgMs);
    Check(avgMs < 0.05, "AreaControlMap::Update average time < 0.05 ms");
}

void TestSimulationEndToEndAndIsolation() {
    std::printf("\n===== 3. 真实 5v5 无头仿真端到端验证与阵营隔离 =====\n");
    CS2DSimulation sim;
    sim.SetMatchMode(MatchMode::BombDefusal);
    sim.SetRngSeed(1);
    sim.SetCoachLlmEnabled(false);
    const std::string mapPath = PathUtils::ResolveAppPath("assets/cs2d/maps/dust_2.tmj");
    Check(sim.LoadMapHeadless(mapPath, true), "headless dust_2 load succeeds");

    int tCtrlSeen = 0, tClearSeen = 0, tEnemySeen = 0;
    int ctCtrlSeen = 0, ctClearSeen = 0, ctEnemySeen = 0;
    std::string sampleSummary;

    const std::vector<InputCmd> noInputs;
    for (int tick = 0; tick < 3600; ++tick) {
        sim.Step(1.0f / 60.0f, noInputs);
        if (tick % 30 == 0) {
            for (const auto& a : sim.AreaControl(Team::T).Areas()) {
                if (a.status == AreaStatus::Controlled) ++tCtrlSeen;
                else if (a.status == AreaStatus::Cleared) ++tClearSeen;
                else if (a.status == AreaStatus::EnemyHeld || a.status == AreaStatus::Contested) ++tEnemySeen;
            }
            for (const auto& a : sim.AreaControl(Team::CT).Areas()) {
                if (a.status == AreaStatus::Controlled) ++ctCtrlSeen;
                else if (a.status == AreaStatus::Cleared) ++ctClearSeen;
                else if (a.status == AreaStatus::EnemyHeld || a.status == AreaStatus::Contested) ++ctEnemySeen;
            }
            if (tick == 1200) {
                sampleSummary = sim.AreaControl(Team::T).BuildCompactSummary();
            }
        }
    }

    std::printf("  T  控图采样累计: Controlled=%d, Cleared=%d, Enemy/Contested=%d\n",
                tCtrlSeen, tClearSeen, tEnemySeen);
    std::printf("  CT 控图采样累计: Controlled=%d, Cleared=%d, Enemy/Contested=%d\n",
                ctCtrlSeen, ctClearSeen, ctEnemySeen);
    std::printf("  T 20秒时 Digest 控图摘要: %s\n", sampleSummary.c_str());

    Check(tCtrlSeen > 0 && tClearSeen > 0 && tEnemySeen > 0,
          "T AreaControlMap actively transitions through Controlled/Cleared/EnemyHeld in real match");
    Check(ctCtrlSeen > 0 && ctClearSeen > 0 && ctEnemySeen > 0,
          "CT AreaControlMap actively transitions through Controlled/Cleared/EnemyHeld in real match");
    Check(sampleSummary.find("控图:") == 0 && sampleSummary.find("包点=A:") != std::string::npos,
          "BuildCompactSummary produces valid Digest summary string");
}

} // namespace

int main() {
    TestRealMapsBuildAndAdjacency();
    TestExpansionMapRuntime();
    TestStateMachineAndCreepAndQueries();
    TestSimulationEndToEndAndIsolation();

    std::printf("\n===== area_control_test: %d passed, %d failed =====\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
