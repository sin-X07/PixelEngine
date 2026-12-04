// ============================================================================
// dev_replay_runner —— 开发期确定性 / 回放 / 基准工具
//
// 不启动渲染器与音频，用固定步长跑仿真，提供：
//   * 逐 tick 状态哈希（确定性校验）
//   * 回合级指标（基准对比）
//   * 批量基准（多地图 × 多种子）
//
// 本工具是**外挂**：只用 CS2DGame 的 public API 与公开输入接口，不修改游戏逻辑。
// 删除方式见 tools/dev_replay/README.md。
// ============================================================================

#include "../../PixelEngine/CS2D/CS2DGame.hpp"
#include "../../PixelEngine/Core/PathUtils.hpp"
#include "../../PixelEngine/LLM/LLMBotController.hpp"

#include "conflicts.hpp"
#include "digest.hpp"
#include "metrics.hpp"
#include "replay.hpp"
#include "scripted_player.hpp"
#include "combat_tracker.hpp"

#include <atomic>
#include <chrono>
#include <cinttypes>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace {

// --coach=llm 时初始化一次，整个批量共用（避免每局重启模型连接）
std::unique_ptr<LLMBotController> g_llm;
bool g_llmCompact05b = false;

struct Options {
    int   ticks = 60 * 30;
    int   seed = 1;
    int botProfile = 4;
    std::string map = "dust_2";
    int   viewportW = 1728;
    int   viewportH = 1080;

    float aimTurnRate = 3.0f;
    float aimErrorDeg = 5.0f;
    int   reactionTicks = 15;

    std::string hashPath;   // 单局逐 tick 哈希
    std::string outDir;     // 非空 → 批量模式
    std::vector<std::string> maps;
    std::vector<int> seeds;
    std::string tag = "unknown";   // baseline 版本号（建议填 commit SHA）

    std::string journalPath;                // 非空 → 录制输入日志
    std::string replayPath;                 // 非空 → 回放模式
    std::string dumpPath;                   // 调试：逐 tick 状态 dump
    std::string conflictsPath;             // 非空 → 写 AI 冲突 CSV
    std::string tracePath;                 // 非空 → 写 BOT 决策 trace（开发期解释"为什么这么走"）
    std::string positionsPath;             // 单局：逐 tick 逐 BOT 位置 dump（P1-5 实际站位验收）
    std::vector<std::string> conflictIgnore;   // 按 kind 忽略
    bool enableNoisyConflicts = false;         // 开启 duplicate_hold 等高噪声规则

    // ---- LLM A/B 评估 ----
    std::string coach = "rule";       // rule | llm
    std::string coachUrl;             // 覆盖 llm.ini 的 server url
    bool coachNoLaunch = false;       // 不自动拉起 llama-server（要求外部已运行）
    std::string planPath;             // 单局：计划 trace 输出路径
    std::string decisionPath;         // 单局：决策对比日志（规则 vs LLM）
    std::string wiringPath;           // 单局：T01 结构化教练决策日志（coach_wiring.jsonl）
    std::string coachRoundsPath;      // 单局：T36 老师数据日志（coach_rounds.jsonl）
    int   jobs = 1;                   // 并行局数（LLM 评估用它吃满服务端并行槽）
    bool  llmRoundStartOnly = false;  // 只在回合开始请求 LLM（请求数减半）
    bool  noHash = false;             // 批量模式不写逐 tick hash（快跑，验收用）
    bool  buyKit = false;             // 脚本玩家（CT）每回合购买拆包钳（T20 验收场景用）
    std::string scriptedStrategy = "follow"; // P2-5：脚本玩家策略 follow|hold|rush|stealth
    std::string playerTeam;                  // P2-5：脚本玩家阵营 ""=默认CT | T | CT
    std::string combatPath;                  // P2-5：非空 → 写交火日志 CSV
    int   coachWaitMs = 30000;        // 单次等待 LLM 回包的上限
    std::string llmModel;             // 覆盖 llm.ini 的模型（评估加速可用 3B）
    int   llmParallel = 0;            // 覆盖并行槽数（0=用配置）
};

Options ParseArgs(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i] ? argv[i] : "";
        if (a.rfind("--ticks=", 0) == 0)         o.ticks = std::atoi(a.c_str() + 8);
        else if (a.rfind("--seed=", 0) == 0)     o.seed = std::atoi(a.c_str() + 7);
        else if (a.rfind("--map=", 0) == 0)      o.map = a.substr(6);
        else if (a.rfind("--bot-profile=", 0) == 0) o.botProfile = std::clamp(std::atoi(a.c_str() + 14), 0, 7);
        else if (a.rfind("--hash=", 0) == 0)     o.hashPath = a.substr(7);
        else if (a.rfind("--out=", 0) == 0)      o.outDir = a.substr(6);
        else if (a.rfind("--tag=", 0) == 0)      o.tag = a.substr(6);
        else if (a.rfind("--conflicts=", 0) == 0) o.conflictsPath = a.substr(12);
        else if (a.rfind("--trace=", 0) == 0) o.tracePath = a.substr(8);
        else if (a.rfind("--positions=", 0) == 0) o.positionsPath = a.substr(12);
        else if (a.rfind("--journal=", 0) == 0) o.journalPath = a.substr(10);
        else if (a.rfind("--replay=", 0) == 0) o.replayPath = a.substr(9);
        else if (a.rfind("--dump=", 0) == 0) o.dumpPath = a.substr(7);
        else if (a.rfind("--coach=", 0) == 0) o.coach = a.substr(8);
        else if (a.rfind("--coach-url=", 0) == 0) o.coachUrl = a.substr(12);
        else if (a == "--coach-no-launch") o.coachNoLaunch = true;
        else if (a == "--llm-roundstart-only") o.llmRoundStartOnly = true;
        else if (a == "--no-hash") o.noHash = true;
        else if (a == "--buy-kit") o.buyKit = true;
        else if (a.rfind("--scripted-strategy=", 0) == 0) o.scriptedStrategy = a.substr(20);
        else if (a.rfind("--player-team=", 0) == 0) o.playerTeam = a.substr(14);
        else if (a.rfind("--combat=", 0) == 0) o.combatPath = a.substr(9);
        else if (a.rfind("--jobs=", 0) == 0) o.jobs = std::max(1, std::atoi(a.c_str() + 7));
        else if (a.rfind("--coach-wait-ms=", 0) == 0) o.coachWaitMs = std::atoi(a.c_str() + 16);
        else if (a.rfind("--llm-model=", 0) == 0) o.llmModel = a.substr(12);
        else if (a.rfind("--llm-parallel=", 0) == 0) o.llmParallel = std::atoi(a.c_str() + 15);
        else if (a.rfind("--plans=", 0) == 0) o.planPath = a.substr(8);
        else if (a.rfind("--decisions=", 0) == 0) o.decisionPath = a.substr(12);
        else if (a.rfind("--wiring=", 0) == 0) o.wiringPath = a.substr(9);
        else if (a.rfind("--coach-rounds=", 0) == 0) o.coachRoundsPath = a.substr(15);
        else if (a == "--noisy-conflicts") o.enableNoisyConflicts = true;
        else if (a.rfind("--conflict-ignore=", 0) == 0) {
            const std::string rest = a.substr(18);
            size_t pos = 0;
            while (pos <= rest.size()) {
                const size_t comma = rest.find(',', pos);
                const std::string item = rest.substr(pos, comma == std::string::npos
                                                            ? std::string::npos : comma - pos);
                if (!item.empty()) o.conflictIgnore.push_back(item);
                if (comma == std::string::npos) break;
                pos = comma + 1;
            }
        }
        else if (a.rfind("--aim-turn=", 0) == 0) o.aimTurnRate = static_cast<float>(std::atof(a.c_str() + 11));
        else if (a.rfind("--aim-error=", 0) == 0) o.aimErrorDeg = static_cast<float>(std::atof(a.c_str() + 12));
        else if (a.rfind("--reaction=", 0) == 0) o.reactionTicks = std::atoi(a.c_str() + 11);
        else if (a.rfind("--maps=", 0) == 0) {
            const std::string rest = a.substr(7);
            size_t pos = 0;
            while (pos <= rest.size()) {
                const size_t comma = rest.find(',', pos);
                const std::string item = rest.substr(pos, comma == std::string::npos
                                                            ? std::string::npos : comma - pos);
                if (!item.empty()) o.maps.push_back(item);
                if (comma == std::string::npos) break;
                pos = comma + 1;
            }
        } else if (a.rfind("--seeds=", 0) == 0) {
            const std::string rest = a.substr(8);
            const size_t dash = rest.find('-');
            if (dash != std::string::npos) {
                const int from = std::atoi(rest.substr(0, dash).c_str());
                const int to   = std::atoi(rest.substr(dash + 1).c_str());
                for (int v = from; v <= to; ++v) o.seeds.push_back(v);
            } else {
                size_t pos = 0;
                while (pos <= rest.size()) {
                    const size_t comma = rest.find(',', pos);
                    const std::string item = rest.substr(pos, comma == std::string::npos
                                                                ? std::string::npos : comma - pos);
                    if (!item.empty()) o.seeds.push_back(std::atoi(item.c_str()));
                    if (comma == std::string::npos) break;
                    pos = comma + 1;
                }
            }
        } else if (a.rfind("--viewport=", 0) == 0) {
            const std::string v = a.substr(11);
            const size_t x = v.find('x');
            if (x != std::string::npos) {
                o.viewportW = std::atoi(v.substr(0, x).c_str());
                o.viewportH = std::atoi(v.substr(x + 1).c_str());
            }
        }
    }
    if (o.maps.empty())  o.maps.push_back(o.map);
    if (o.seeds.empty()) o.seeds.push_back(o.seed);
    return o;
}

struct Summary {
    bool ok = false;
    std::string map;
    int   seed = 0;
    int   scoreT = 0, scoreCT = 0;
    Team  winner = Team::None;
    int   rounds = 0;
    int   ticks = 0;
    double avgRoundTicks = 0.0;
    int   plants = 0, defuses = 0;
    int   playerKills = 0, playerDeaths = 0;
    uint64_t finalHash = 0;
    int   conflicts = 0;      // AI 决策冲突条数（0 表示没触发任何规则）
    // 决策质量（整局平均）
    double stillPct = 0.0, idlePct = 0.0, pathEff = 0.0;
    double damagePerRound = 0.0, fbWinPct = 0.0;
    double plantNear = 0.0, defuseNear = 0.0;
    double pathShort = 0.0, pathMid = 0.0, pathLong = 0.0;
    // 行为度量（来自 CS2DGame::Counters）：用来判断"抖动/变更"是否被抑制
    int intentChanges = 0, roleSwitches = 0, assistPushes = 0;
    int nadeThrows = 0, nadeSkips = 0, nadePlanFails = 0, searchVisits = 0, renewals = 0;
    int llmPlans = 0, llmAdvisory = 0, llmLate = 0;
    int molotovBuys = 0, molotovThrows = 0, utilKindThrows = 0, utilKindMismatch = 0;
    int fireDamage = 0, fireTicks = 0;
    int dirReversals = 0;
    int lastTick_ = 0;
};

// 调试用：把每 tick 的关键状态写成一行，便于对比两个运行的首个差异字段
void DumpTick(std::FILE* f, const CS2DGame& game, uint64_t tick) {
    if (!f) return;
    const auto& p = game.GetPlayer();
    const auto& actors = game.GetActors();
    const auto& planT = game.GetCoachPlan(Team::T);
    const auto& planCT = game.GetCoachPlan(Team::CT);
    const auto& ai0 = game.AiAt(actors.size() > 1 ? 1 : 0);
    int bullets = 0;
    for (const auto& b : game.GetBullets()) if (b.active) ++bullets;
    std::fprintf(f, "%llu r%d ph%d px%.2f py%.2f ammo%d money%d alive%d "
                    "b0%.2f,%.2f,b0hp%d\n",
                 static_cast<unsigned long long>(tick),
                 game.GetRoundNumber(), static_cast<int>(game.GetRoundPhase()),
                 p.x, p.y, p.ammo, p.money, p.alive ? 1 : 0,
                 actors.size() <= 1 ? 0.0f : actors[1].x,
                 actors.size() <= 1 ? 0.0f : actors[1].y,
                 actors.size() <= 1 ? 0 : actors[1].health);
    std::fprintf(f, " planT=%d,%d,%s,%d planCT=%d,%d,%s,%d ai0=%d,%d %.1f,%.1f hold%d " 
                 "bul%d gre%zu smoke%zu fire%zu aim%.9g\n",
                 static_cast<int>(planT.intent), planT.gen, planT.target.c_str(),
                 static_cast<int>(planT.tempo),
                 static_cast<int>(planCT.intent), planCT.gen, planCT.target.c_str(),
                 static_cast<int>(planCT.tempo),
                 static_cast<int>(ai0.stance), static_cast<int>(ai0.maneuver),
                 ai0.planHoldX, ai0.planHoldY, ai0.hasPlanHold ? 1 : 0,
                 bullets, game.GetGrenades().size(), game.GetSmokes().size(),
                 game.GetFires().size(), p.aimAngle);
}
// 执行"购买动作"：录制与回放共用，保证两边时序完全一致
void ApplyBuy(CS2DGame& game, int weapon, int armorTier, bool buyKit) {
    if (weapon > 0) {
        Presentation::BuyRequest r;
        r.kind = Presentation::BuyKind::Weapon;
        r.weapon = static_cast<WeaponId>(weapon);
        game.ExecutePurchase(r, nullptr);
    } else if (armorTier > 0) {
        Presentation::BuyRequest r;
        r.kind = Presentation::BuyKind::Armor;
        r.armorTier = armorTier;
        game.ExecutePurchase(r, nullptr);
    }
    if (buyKit) {
        Presentation::BuyRequest r;
        r.kind = Presentation::BuyKind::DefuseKit;
        game.ExecutePurchase(r, nullptr);
    }
}

// 跑一局：固定 1/60 步长、renderer=nullptr、audio=nullptr
Summary RunOne(const Options& opt, const std::string& map, int seed,
               const std::string& hashPath, const std::string& roundsCsv,
               const std::string& planPath = std::string(),
               const std::string& decisionPath = std::string(),
               const std::string& wiringPath = std::string(),
               const std::string& coachRoundsPath = std::string(),
               const std::string& positionsPath = std::string(),
               const std::string& combatPath = std::string()) {
    Summary s;
    s.map = map;
    s.seed = seed;

    CS2DGame game;
    game.SetMatchMode(MatchMode::BombDefusal);
    game.SetRngSeed(static_cast<uint32_t>(seed));
    // P2-5：脚本玩家换边（--player-team=T），默认 CT。
    if (opt.playerTeam == "T" || opt.playerTeam == "t") game.SetPlayerTeam(Team::T);
    else if (opt.playerTeam == "CT" || opt.playerTeam == "ct") game.SetPlayerTeam(Team::CT);
    else if (!opt.playerTeam.empty())
        std::fprintf(stderr, "[dev_replay] 未知的 --player-team: %s（用默认 CT）\n", opt.playerTeam.c_str());

    const std::string mapPath =
        PathUtils::ResolveAppPath("assets/cs2d/maps/" + map + ".tmj");
    if (!game.LoadMapHeadless(mapPath, true)) {
        std::fprintf(stderr, "[dev_replay] 地图加载失败: %s\n", mapPath.c_str());
        return s;
    }
    for (size_t i = 0; i < game.GetActors().size(); ++i) {
        if (game.GetActors()[i].IsBot()) game.SetBotProfile(i, opt.botProfile);
    }
    game.Visibility().SetVisionRadius(
        VisibilityQuery::RadiusForViewport(opt.viewportW, opt.viewportH));

    dev_replay::ScriptedPlayer::Params sp;
    sp.turnRate = opt.aimTurnRate;
    sp.reactionTicks = opt.reactionTicks;
    sp.aimErrorDeg = opt.aimErrorDeg;
    dev_replay::ScriptedPlayer script(sp);
    script.SetBuyKit(opt.buyKit);
    // P2-5：脚本玩家策略（--scripted-strategy=），默认 Follow（= 基线行为）。
    if (opt.scriptedStrategy == "hold") script.SetStrategy(dev_replay::ScriptedPlayer::Strategy::Hold);
    else if (opt.scriptedStrategy == "rush") script.SetStrategy(dev_replay::ScriptedPlayer::Strategy::Rush);
    else if (opt.scriptedStrategy == "stealth") script.SetStrategy(dev_replay::ScriptedPlayer::Strategy::Stealth);
    else if (opt.scriptedStrategy == "follow") script.SetStrategy(dev_replay::ScriptedPlayer::Strategy::Follow);
    else std::fprintf(stderr, "[dev_replay] 未知的 --scripted-strategy: %s（用 follow）\n", opt.scriptedStrategy.c_str());

    if (!opt.tracePath.empty()) game.EnableDecisionTrace(opt.tracePath);

    // ---- LLM 教练（评估用）：与真实游戏同一条链路，只是没有渲染 ----
    if (g_llm) {
        game.SetCoachLlm([](const std::string& sys, const std::string& usr,
                            int maxTok, const std::string& schema,
                            std::function<void(const std::string&)> cb) {
            g_llm->AskRaw(sys, usr, maxTok, std::move(cb), "COACH", schema);
        });
        game.SetCoachLlmEnabled(true);
        game.SetCoachCompactPrompt(g_llmCompact05b);
        game.SetCoachLlmRoundStartOnly(opt.llmRoundStartOnly);
    }
    if (!planPath.empty()) game.EnablePlanTrace(planPath);
    if (!decisionPath.empty()) game.EnableDecisionLog(decisionPath);
    if (!wiringPath.empty()) game.EnableWiringLog(wiringPath);
    if (!coachRoundsPath.empty()) game.EnableCoachRoundsLog(coachRoundsPath);
    dev_replay::RoundTracker tracker;
    tracker.Begin(game, 0);

    std::FILE* hashFile = nullptr;
    if (!hashPath.empty()) {
        hashFile = std::fopen(hashPath.c_str(), "wb");
        if (!hashFile) {
            std::fprintf(stderr, "[dev_replay] 无法写入哈希日志: %s\n", hashPath.c_str());
            return s;
        }
        std::fprintf(hashFile,
                     "# magic=PXHASH1 map=%s seed=%d viewport=%dx%d "
                     "aimTurn=%.2f aimErr=%.1f reaction=%d tag=%s\n",
                     map.c_str(), seed, opt.viewportW, opt.viewportH,
                     opt.aimTurnRate, opt.aimErrorDeg, opt.reactionTicks, opt.tag.c_str());
    }

    // ---- AI 决策冲突检查（只读；每 tick 跑一次）----
    dev_replay::ConflictChecker conflicts(opt.conflictIgnore, opt.enableNoisyConflicts);
    std::FILE* conflictFile = nullptr;
    if (!opt.conflictsPath.empty()) {
        conflictFile = std::fopen(opt.conflictsPath.c_str(), "wb");
        if (conflictFile) dev_replay::ConflictChecker::WriteHeader(conflictFile);
    }

    // P1-5：逐 tick 位置 dump（只读日志，不影响仿真确定性）。
    std::FILE* positionsFile = nullptr;
    if (!positionsPath.empty()) {
        positionsFile = std::fopen(positionsPath.c_str(), "wb");
        if (positionsFile) std::fprintf(positionsFile, "tick,round,planted,bot,team,alive,x,y,vx,vy,hadTarget,hasPath,pathIdx,goalX,goalY,hasHold,holdX,holdY,stance,maneuver,moveLatch,strafeSide\n");
    }
    // P2-5：交火日志（只读观测，不写游戏状态、不影响仿真确定性）。
    dev_replay::CombatTracker combatTracker;
    std::FILE* combatFile = nullptr;
    if (!combatPath.empty()) {
        combatFile = std::fopen(combatPath.c_str(), "wb");
        if (combatFile) {
            dev_replay::CombatTracker::WriteHeader(combatFile);
            combatTracker.Begin(game, 0);
        } else {
            std::fprintf(stderr, "[dev_replay] 无法写入交火日志: %s\n", combatPath.c_str());
        }
    }

    std::FILE* dumpFile = opt.dumpPath.empty() ? nullptr : std::fopen(opt.dumpPath.c_str(), "wb");
    const float dt = 1.0f / 60.0f;
    uint64_t finalHash = 0;
    int lastTick_ = 0;
    std::vector<dev_replay::InputFrame> journalFrames;
    const bool recordJournal = !opt.journalPath.empty();
    for (int t = 0; t < opt.ticks; ++t) {
        const auto in = script.Think(game, dt);
        if (recordJournal) {
            dev_replay::InputFrame fr;
            fr.tick = static_cast<uint32_t>(t);
            fr.mouseDown = in.mouseDown;
            fr.aimX = in.aimX;
            fr.aimY = in.aimY;
            fr.w = in.w; fr.a = in.a; fr.s = in.s; fr.d = in.d;
            fr.shift = in.shift; fr.reload = in.reload;
            fr.scopeToggle = false;
            fr.switchSlot = 0;
            fr.buyWeapon = in.buyWeapon;
            fr.buyArmorTier = in.buyArmorTier;
            fr.buyKit = in.buyKit;
            journalFrames.push_back(fr);
        }
        ApplyBuy(game, in.buyWeapon, in.buyArmorTier, in.buyKit);
        game.Update(dt, in.mouseDown, in.aimX, in.aimY,
                    in.w, in.a, in.s, in.d,
                    in.shift, in.reload, false,
                    nullptr);
        tracker.Sample(game, static_cast<uint64_t>(t));
        conflicts.Check(game, static_cast<uint64_t>(t), conflictFile);
        combatTracker.Sample(game, static_cast<uint64_t>(t), combatFile);
        if (positionsFile) {
            const auto& actors = game.GetActors();
            const int planted = game.IsBombPlanted() ? 1 : 0;
            for (size_t bi = 0; bi < actors.size(); ++bi) {
                const auto& b = actors[bi];
                if (!b.IsBot()) continue;
                const auto& ai = game.AiAt(bi);
                std::fprintf(positionsFile, "%d,%d,%d,%zu,%d,%d,%.1f,%.1f,%.1f,%.1f,%d,%d,%d,%.1f,%.1f,%d,%.1f,%.1f,%d,%d,%d,%.1f\n",
                             t, game.GetRoundNumber(), planted, bi,
                             static_cast<int>(b.team), b.alive ? 1 : 0, b.x, b.y, b.vx, b.vy,
                             ai.hadTarget ? 1 : 0, ai.path.empty() ? 0 : 1, ai.pathIdx, ai.goalX, ai.goalY,
                             ai.hasPlanHold ? 1 : 0, ai.planHoldX, ai.planHoldY,
                             static_cast<int>(ai.stance), static_cast<int>(ai.maneuver),
                             ai.moveLatch, ai.strafeSide);
            }
        }
        DumpTick(dumpFile, game, static_cast<uint64_t>(t));

        // LLM 评估：有未回包的计划请求时等它（真实游戏里这段是玩家看到的决策延迟）。
        // 注意：等待时只收 LLM 回包、不推进仿真 —— 否则 pending 永远不会被清掉。
        if (g_llm) {
            int waitedMs = 0;
            while (game.IsCoachLlmPending() && waitedMs < opt.coachWaitMs) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                game.PumpCoach();
                waitedMs += 2;
            }
            if (waitedMs >= opt.coachWaitMs) {
                std::fprintf(stderr, "[dev_replay] LLM 等待超时(>30s)，继续推进\n");
            }
        }
        finalHash = dev_replay::SnapshotTick(game, static_cast<uint64_t>(t));
        if (hashFile) std::fprintf(hashFile, "%d %016" PRIx64 "\n", t, finalHash);
        // 比赛已决出：停止仿真（否则赛后空闲会被算进最后一回合时长）
        if (game.IsMatchOver()) { lastTick_ = t; break; }
        lastTick_ = t;
    }
    // 关键：销毁 CS2DGame 前必须等所有在途 LLM 请求结束。
    // 否则 worker 线程的回调会去锁已释放的 coachLlmMutex_ → 访问违例（曾导致 runner 随机崩溃）。
    if (g_llm) {
        game.SetCoachLlmEnabled(false);
        if (!g_llm->WaitIdle(20000)) {
            std::fprintf(stderr, "[dev_replay] 警告：LLM 未在 20s 内清空，仍可能有回调\n");
        }
    }

    if (hashFile) std::fclose(hashFile);
    if (conflictFile) std::fclose(conflictFile);
    if (positionsFile) std::fclose(positionsFile);
    if (dumpFile) std::fclose(dumpFile);
    combatTracker.Finish(game, static_cast<uint64_t>(lastTick_ + 1), combatFile);
    if (combatFile) std::fclose(combatFile);
    game.CloseDecisionTrace();
    game.ClosePlanTrace();
    game.CloseDecisionLog();
    game.CloseWiringLog();
    game.CloseCoachRoundsLog();
    s.conflicts = conflicts.Total();
    tracker.Finish(game, static_cast<uint64_t>(lastTick_ + 1));

    // 输入日志：与 final_hash 一起写入，供回放自校验
    if (recordJournal) {
        dev_replay::JournalHeader jh;
        jh.map = map;
        jh.seed = seed;
        jh.viewportW = opt.viewportW;
        jh.viewportH = opt.viewportH;
        jh.aimTurnRate = opt.aimTurnRate;
        jh.aimErrorDeg = opt.aimErrorDeg;
        jh.reactionTicks = opt.reactionTicks;
        jh.tag = opt.tag;
        jh.finalHash = finalHash;
        jh.hasFinalHash = true;
        if (!dev_replay::WriteJournal(opt.journalPath, jh, journalFrames)) {
            std::fprintf(stderr, "[dev_replay] 无法写入输入日志: %s\n",
                         opt.journalPath.c_str());
        }
    }

    const auto& rows = tracker.Rows();
    double sumTicks = 0.0;
    for (const auto& r : rows) {
        sumTicks += static_cast<double>(r.ticks);
        if (r.plant)  ++s.plants;
        if (r.defuse) ++s.defuses;
    }
    s.rounds = static_cast<int>(rows.size());
    if (!rows.empty()) {
        double still = 0, idle = 0, eff = 0, dmg = 0, fbw = 0, pn = 0, dn = 0;
        double effS = 0, effM = 0, effL = 0; int nS = 0, nM = 0, nL = 0;
        int reversals = 0;
        int fbRounds = 0;
        for (const auto& r : rows) {
            still += (r.stillRatioT + r.stillRatioCT) * 0.5;
            idle  += (r.idleRatioT + r.idleRatioCT) * 0.5;
            eff   += (r.pathEffT + r.pathEffCT) * 0.5;
            dmg   += static_cast<double>(r.damageT + r.damageCT);
            if (r.firstBloodTeam != Team::None) { fbw += r.fbWinnerMatched ? 1.0 : 0.0; ++fbRounds; }
            pn += r.plantNearT;
            dn += r.defuseNearCT;
            if (r.pathNShort > 0) { effS += r.pathEffShort; ++nS; }
            if (r.pathNMid   > 0) { effM += r.pathEffMid;   ++nM; }
            if (r.pathNLong  > 0) { effL += r.pathEffLong;  ++nL; }
            reversals += r.dirReversals;
        }
        const double n = static_cast<double>(rows.size());
        s.stillPct = still / n;
        s.idlePct = idle / n;
        s.pathEff = eff / n;
        s.damagePerRound = dmg / n;
        s.fbWinPct = fbRounds > 0 ? fbw / static_cast<double>(fbRounds) : 0.0;
        s.plantNear = pn / n;
        s.defuseNear = dn / n;
        s.pathShort = nS > 0 ? effS / nS : 0.0;
        s.pathMid   = nM > 0 ? effM / nM : 0.0;
        s.pathLong  = nL > 0 ? effL / nL : 0.0;
        s.dirReversals = reversals;
    }
    s.avgRoundTicks = rows.empty() ? 0.0 : sumTicks / static_cast<double>(rows.size());
    s.scoreT = game.GetScoreT();
    s.scoreCT = game.GetScoreCT();
    s.winner = game.GetMatchWinner();
    s.ticks = lastTick_ + 1;
    s.playerKills = game.GetPlayerKills();
    s.playerDeaths = game.GetPlayerDeaths();
    s.finalHash = finalHash;
    {
        const auto& c = game.Counters();
        s.intentChanges = c.intentChanges;
        s.roleSwitches  = c.roleSwitches;
        s.assistPushes  = c.assistPushes;
        s.nadeThrows    = c.nadeThrows;
        s.nadeSkips     = c.nadeSkips;
        s.nadePlanFails = c.nadePlanFails;
        s.searchVisits  = c.searchVisits;
        s.renewals      = c.renewals;
        s.llmPlans      = c.llmPlans;
        s.llmAdvisory   = c.llmAdvisory;
        s.llmLate       = c.llmLate;
        s.molotovBuys   = c.molotovBuys;
        s.molotovThrows = c.molotovThrows;
        s.utilKindThrows = c.utilKindThrows;
        s.utilKindMismatch = c.utilKindMismatch;
        s.fireDamage    = c.fireDamage;
        s.fireTicks     = c.fireTicks;
    }
    s.ok = true;

    if (!hashPath.empty() && conflicts.Total() > 0) conflicts.PrintSummary();
    if (!roundsCsv.empty()) dev_replay::WriteRoundsCsv(roundsCsv, rows);
    return s;
}

// 回放：按输入日志重建同一局，逐 tick 重算哈希，最后与日志里的 final_hash 比对
int RunReplay(const Options& opt) {
    dev_replay::JournalHeader jh;
    std::vector<dev_replay::InputFrame> frames;
    if (!dev_replay::ReadJournal(opt.replayPath, jh, frames)) {
        std::fprintf(stderr, "[replay] 读取输入日志失败: %s\n", opt.replayPath.c_str());
        return 2;
    }

    CS2DGame game;
    game.SetMatchMode(MatchMode::BombDefusal);
    game.SetRngSeed(static_cast<uint32_t>(jh.seed));

    const std::string mapPath =
        PathUtils::ResolveAppPath("assets/cs2d/maps/" + jh.map + ".tmj");
    if (!game.LoadMapHeadless(mapPath, true)) {
        std::fprintf(stderr, "[replay] 地图加载失败: %s\n", mapPath.c_str());
        return 2;
    }
    game.Visibility().SetVisionRadius(
        VisibilityQuery::RadiusForViewport(jh.viewportW, jh.viewportH));

    std::FILE* hashFile = nullptr;
    if (!opt.hashPath.empty()) {
        hashFile = std::fopen(opt.hashPath.c_str(), "wb");
        if (hashFile) {
            std::fprintf(hashFile,
                         "# magic=PXHASH1 map=%s seed=%d viewport=%dx%d "
                         "aimTurn=%.2f aimErr=%.1f reaction=%d tag=%s\n",
                         jh.map.c_str(), jh.seed, jh.viewportW, jh.viewportH,
                         jh.aimTurnRate, jh.aimErrorDeg, jh.reactionTicks, jh.tag.c_str());
        }
    }

    std::FILE* dumpFile = opt.dumpPath.empty() ? nullptr : std::fopen(opt.dumpPath.c_str(), "wb");
    const float dt = 1.0f / 60.0f;
    uint64_t finalHash = 0;
    for (const auto& fr : frames) {
        if (fr.switchSlot > 0) game.SwitchWeaponSlot(fr.switchSlot);
        ApplyBuy(game, fr.buyWeapon, fr.buyArmorTier, fr.buyKit);
        if (fr.scopeToggle) game.UpdateScopeInput(true, true);
        game.SetEdgeZoomRequested(fr.edgeZoom);
        game.SetAimTarget(fr.aimX, fr.aimY, fr.relativeAim);
        game.Update(dt, fr.mouseDown, fr.aimX, fr.aimY,
                    fr.w, fr.a, fr.s, fr.d,
                    fr.shift, fr.reload, fr.interact,
                    nullptr);
        DumpTick(dumpFile, game, static_cast<uint64_t>(fr.tick));
        finalHash = dev_replay::SnapshotTick(game, static_cast<uint64_t>(fr.tick));
        if (hashFile) std::fprintf(hashFile, "%u %016" PRIx64 "\n", fr.tick, finalHash);
    }
    if (hashFile) std::fclose(hashFile);
    if (dumpFile) std::fclose(dumpFile);
    std::printf("[replay] map=%s seed=%d frames=%zu\n", jh.map.c_str(), jh.seed, frames.size());
    std::printf("[replay] final_hash=%016" PRIx64 "  expected=%016" PRIx64 "\n",
                finalHash, jh.finalHash);
    if (!jh.hasFinalHash) {
        std::printf("[replay] NO_EXPECTED_HASH：日志没有 final_hash（真人录制），"
                    "仅回放，未做一致性校验\n");
        return 0;
    }
    if (finalHash != jh.finalHash) {
        std::printf("[replay] MISMATCH：输入 + 种子没能复现该局（先用 diff_hash_logs 定位）\n");
        return 1;
    }
    std::printf("[replay] MATCH：输入 + 种子完整复现该局\n");
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const Options opt = ParseArgs(argc, argv);
    if (!opt.replayPath.empty()) return RunReplay(opt);
    const bool batch = !opt.outDir.empty();

    // ---- LLM 教练（--coach=llm）：整批复用一个控制器，避免每局重连 ----
    if (opt.coach == "llm") {
        LLMConfig cfg = LLMConfig::FromFile(
            PathUtils::ResolveAppPath("assets/config/llm.ini"));
        if (!cfg.serverExePath.empty())
            cfg.serverExePath = PathUtils::ResolveAppPath(cfg.serverExePath);
        if (!cfg.modelPath.empty())
            cfg.modelPath = PathUtils::ResolveAppPath(cfg.modelPath);
        if (!opt.coachUrl.empty()) cfg.serverUrl = opt.coachUrl;
        if (opt.coachNoLaunch) cfg.autoLaunch = false;
        if (!opt.llmModel.empty()) {
            cfg.modelPath = PathUtils::ResolveAppPath(opt.llmModel);
        }
        {
            std::string low = cfg.modelPath;
            std::transform(low.begin(), low.end(), low.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            g_llmCompact05b = (low.find("0.5b") != std::string::npos ||
                               low.find("pixel-coach") != std::string::npos);
        }
        if (g_llmCompact05b) {
            cfg.ngl = 0;
            cfg.threads = 2;
            cfg.temperature = 0.65f;
            cfg.ctxTokens = (opt.llmParallel > 0 ? opt.llmParallel : cfg.parallelSlots) * 1024;
            if (opt.llmParallel > 0) cfg.parallelSlots = opt.llmParallel;
        } else if (opt.llmParallel > 0) {
            cfg.parallelSlots = opt.llmParallel;
            cfg.ctxTokens = opt.llmParallel * 8192;   // 每槽 8k
        }

        g_llm = std::make_unique<LLMBotController>();
        if (!g_llm->Initialize(cfg)) {
            std::fprintf(stderr,
                         "[dev_replay] LLM 初始化失败（检查 llama-server / llm.ini）\n");
            return 1;
        }
        std::printf("[dev_replay] coach=llm url=%s autoLaunch=%d\n",
                    cfg.serverUrl.c_str(), cfg.autoLaunch ? 1 : 0);
    } else {
        std::printf("[dev_replay] coach=rule\n");
    }

    if (!batch) {
        const std::string roundsCsv = opt.hashPath.empty() ? std::string()
                                                          : opt.hashPath + ".rounds.csv";
        const Summary s = RunOne(opt, opt.map, opt.seed, opt.hashPath, roundsCsv,
                                 opt.planPath, opt.decisionPath, opt.wiringPath, opt.coachRoundsPath,
                                 opt.positionsPath, opt.combatPath);
        if (!s.ok) return 1;
        std::printf("[dev_replay] map=%s seed=%d ticks=%d aimTurn=%.2f aimErr=%.1f reaction=%d\n",
                    s.map.c_str(), s.seed, s.ticks, opt.aimTurnRate, opt.aimErrorDeg,
                    opt.reactionTicks);
        std::printf("[dev_replay] final_hash=%016" PRIx64 "\n", s.finalHash);
        std::printf("[dev_replay] player kills=%d deaths=%d  ai_conflicts=%d\n",
                    s.playerKills, s.playerDeaths, s.conflicts);
        std::printf("[dev_replay] behavior intentChg=%d roleSw=%d assist=%d nade=%d/%d search=%d renew=%d dirRev=%d llm=%d adv=%d late=%d molotov buy=%d throw=%d utilKind=%d mismatch=%d fireDmg=%d ticks=%d\n",
                    s.intentChanges, s.roleSwitches, s.assistPushes, s.nadeThrows, s.nadeSkips,
                    s.searchVisits, s.renewals, s.dirReversals,
                    s.llmPlans, s.llmAdvisory, s.llmLate,
                    s.molotovBuys, s.molotovThrows, s.utilKindThrows, s.utilKindMismatch,
                    s.fireDamage, s.fireTicks);
        std::printf("[dev_replay] quality still=%.1f%% idle=%.1f%% pathEff=%.2f dmg/round=%.0f fbWin=%.0f%% "
                    "plantNear=%.1f defuseNear=%.1f\n",
                    s.stillPct * 100, s.idlePct * 100, s.pathEff, s.damagePerRound,
                    s.fbWinPct * 100, s.plantNear, s.defuseNear);
        std::printf("[dev_replay] score T=%d CT=%d winner=%s rounds=%d avgRoundTicks=%.0f "
                    "plants=%d defuses=%d\n",
                    s.scoreT, s.scoreCT, dev_replay::TeamTag(s.winner),
                    s.rounds, s.avgRoundTicks, s.plants, s.defuses);
        return 0;
    }

    // ---- 批量基准：maps × seeds ----
    std::error_code ec;
    std::filesystem::create_directories(opt.outDir, ec);
    const std::string summaryPath = opt.outDir + "/summary.csv";
    std::FILE* summary = std::fopen(summaryPath.c_str(), "wb");
    if (!summary) {
        std::fprintf(stderr, "[dev_replay] 无法写入 %s\n", summaryPath.c_str());
        return 1;
    }
    std::fprintf(summary,
                 "# PXBENCH1 tag=%s ticks=%d viewport=%dx%d aimTurn=%.2f aimErr=%.1f reaction=%d\n",
                 opt.tag.c_str(), opt.ticks, opt.viewportW, opt.viewportH,
                 opt.aimTurnRate, opt.aimErrorDeg, opt.reactionTicks);
    std::fprintf(summary,
                 "map,seed,winner,score_t,score_ct,rounds,ticks,avg_round_ticks,"
                 "plants,defuses,player_kills,player_deaths,ai_conflicts,still_pct,idle_pct,"
                 "path_eff,path_eff_short,path_eff_mid,path_eff_long,"
                 "dmg_per_round,fb_win_pct,plant_near,defuse_near,"
                 "intent_changes,role_switches,assist_pushes,nade_throws,nade_skips,nade_plan_fails,"
                 "search_visits,renewals,dir_reversals,llm_plans,llm_advisory,llm_late,final_hash,"
                 "molotov_buys,molotov_throws,util_kind_throws,util_kind_mismatch,fire_damage,fire_ticks\n");

    int games = 0, tWins = 0, ctWins = 0, failed = 0;
    double sumAvgRoundTicks = 0.0;
    int sumRounds = 0, sumPlants = 0, sumDefuses = 0;

    struct Job {
        std::string map;
        int seed = 0;
        std::string base;
        Summary s;
    };
    std::vector<Job> jobs;
    for (const auto& map : opt.maps) {
        for (int seed : opt.seeds) {
            Job j;
            j.map  = map;
            j.seed = seed;
            j.base = opt.outDir + "/" + map + "-s" + std::to_string(seed);
            jobs.push_back(std::move(j));
        }
    }

    // 并行跑局：LLM 的瓶颈是"等回包"，多局并行才能吃满服务端槽位。
    // 每局有自己的 CS2DGame / 文件；共享的只有 LLM 控制器（内部有队列+锁）。
    std::atomic<size_t> nextJob{0};
    std::mutex printMutex;
    auto workerFn = [&]() {
        for (;;) {
            const size_t i = nextJob.fetch_add(1);
            if (i >= jobs.size()) break;
            Job& j = jobs[i];
            const std::string hashP = opt.noHash ? std::string() : j.base + ".hash.txt";
            // P3-reversals: --positions in batch mode enables a per-match
            // positions dump (<base>.positions.csv); single-match mode keeps the
            // literal --positions path.
            const std::string posP = opt.positionsPath.empty()
                ? std::string() : j.base + ".positions.csv";
            j.s = RunOne(opt, j.map, j.seed, hashP,
                         j.base + ".rounds.csv", j.base + ".plans.csv",
                         j.base + ".decisions.csv", j.base + ".wiring.jsonl",
                         j.base + ".coach_rounds.jsonl", posP);
            std::lock_guard<std::mutex> lk(printMutex);
            std::printf("[dev_replay] done %s seed=%d ok=%d winner=%s rounds=%d\n",
                        j.map.c_str(), j.seed, j.s.ok ? 1 : 0,
                        dev_replay::TeamTag(j.s.winner), j.s.rounds);
            std::fflush(stdout);
        }
    };
    {
        const int n = std::max(1, std::min<int>(opt.jobs, static_cast<int>(jobs.size())));
        std::vector<std::thread> pool;
        for (int k = 0; k < n; ++k) pool.emplace_back(workerFn);
        for (auto& th : pool) th.join();
    }

    for (const auto& j : jobs) {
        {
            const Summary& s = j.s;
            if (!s.ok) { ++failed; continue; }
            ++games;
            if (s.winner == Team::CT) ++ctWins;
            if (s.winner == Team::T)  ++tWins;
            sumAvgRoundTicks += s.avgRoundTicks;
            sumRounds += s.rounds;
            sumPlants += s.plants;
            sumDefuses += s.defuses;
            std::fprintf(summary,
                         "%s,%d,%s,%d,%d,%d,%d,%.0f,%d,%d,%d,%d,%d,%.1f,%.1f,%.2f,%.2f,%.2f,%.2f,%.0f,%.1f,%.2f,%.2f,"
                         "%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%016" PRIx64 ",%d,%d,%d,%d,%d,%d\n",
                         s.map.c_str(), s.seed, dev_replay::TeamTag(s.winner),
                         s.scoreT, s.scoreCT, s.rounds, s.ticks, s.avgRoundTicks,
                         s.plants, s.defuses, s.playerKills, s.playerDeaths, s.conflicts,
                         s.stillPct * 100, s.idlePct * 100, s.pathEff,
                         s.pathShort, s.pathMid, s.pathLong, s.damagePerRound,
                         s.fbWinPct * 100, s.plantNear, s.defuseNear,
                         s.intentChanges, s.roleSwitches, s.assistPushes, s.nadeThrows,
                          s.nadeSkips, s.nadePlanFails, s.searchVisits, s.renewals, s.dirReversals,
                         s.llmPlans, s.llmAdvisory, s.llmLate,
                         s.finalHash, s.molotovBuys, s.molotovThrows, s.utilKindThrows,
                         s.utilKindMismatch, s.fireDamage, s.fireTicks);
        }
    }
    std::fclose(summary);

    if (games == 0) {
        std::fprintf(stderr, "[dev_replay] 没有成功跑完任何一局\n");
        return 1;
    }
    std::printf("[dev_replay] batch games=%d failed=%d T=%d CT=%d draw=%d\n",
                games, failed, tWins, ctWins, games - tWins - ctWins);
    std::printf("[dev_replay] avg rounds=%.1f  avg round ticks=%.0f  plants/game=%.1f  "
                "defuses/game=%.1f\n",
                static_cast<double>(sumRounds) / games,
                sumAvgRoundTicks / games,
                static_cast<double>(sumPlants) / games,
                static_cast<double>(sumDefuses) / games);
    std::printf("[dev_replay] summary → %s\n", summaryPath.c_str());
    return failed == 0 ? 0 : 1;
}
