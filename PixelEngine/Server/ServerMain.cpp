#include "ServerSession.hpp"
#include "../Core/PathUtils.hpp"
#include "../Net/EnetTransport.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

namespace {

std::atomic<bool> gRunning{true};

void OnSignal(int) {
    gRunning.store(false);
}

bool StartsWith(const std::string& s, const char* prefix) {
    const std::size_t n = std::char_traits<char>::length(prefix);
    return s.size() >= n && s.compare(0, n, prefix) == 0;
}

} // namespace

int main(int argc, char* argv[]) {
#ifdef _WIN32
    SetConsoleCP(65001);
    SetConsoleOutputCP(65001);
#endif
    PathUtils::InitBaseDirFromExecutable(argc > 0 ? argv[0] : nullptr);
    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);

    ServerConfig cfg;
    bool shortMatch = false;
    std::uint16_t port = 27015;
    std::uint64_t maxTicks = 0; // 0 = 持续运行

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i] ? argv[i] : "";
        if (arg == "--short") {
            shortMatch = true;
        } else if (StartsWith(arg, "--map=")) {
            cfg.mapArg = arg.substr(6);
        } else if (StartsWith(arg, "--port=")) {
            port = static_cast<std::uint16_t>(std::clamp(std::atoi(arg.c_str() + 7), 0, 65535));
        } else if (StartsWith(arg, "--max-players=")) {
            cfg.maxPlayers = static_cast<std::size_t>(std::clamp(std::atoi(arg.c_str() + 14), 1, 16));
        } else if (StartsWith(arg, "--bot-fill=")) {
            cfg.botFill = (std::atoi(arg.c_str() + 11) != 0);
        } else if (StartsWith(arg, "--coach=")) {
            const std::string mode = arg.substr(8);
            cfg.useLlmCoach = (mode == "llm");
        } else if (StartsWith(arg, "--preset=")) {
            const std::string preset = arg.substr(9);
            if (preset == "coop-vs-ai") {
                cfg.roomName = "好友组队 vs AI 战术战队";
                cfg.mode = MatchMode::BombDefusal;
                cfg.ctBotCount = 0;
                cfg.tBotCount = 5;
                cfg.botCount = 5;
                cfg.botFill = true;
                cfg.useLlmCoach = true;
            }
        } else if (StartsWith(arg, "--mode=")) {
            const std::string m = arg.substr(7);
            if (m == "dm") cfg.mode = MatchMode::DeathMatch;
            else if (m == "elim") cfg.mode = MatchMode::TeamElimination;
            else cfg.mode = MatchMode::BombDefusal;
        } else if (StartsWith(arg, "--seed=")) {
            cfg.rngSeed = static_cast<std::uint32_t>(std::strtoul(arg.c_str() + 7, nullptr, 10));
        } else if (StartsWith(arg, "--ticks=")) {
            maxTicks = std::strtoull(arg.c_str() + 8, nullptr, 10);
        }
    }

    if (shortMatch && cfg.mode == MatchMode::BombDefusal)
        cfg.scoreToWin = TeamManager::kShortScoreToWin;

    ServerSession session;
    if (!session.Init(cfg)) {
        std::cerr << "[PixelServer] 初始化失败" << std::endl;
        return 1;
    }

    PixelNet::EnetTransport net;
    if (!net.StartServer(port, cfg.maxPlayers, PixelNet::kChannelCount)) {
        std::cerr << "[PixelServer] 启动 ENet UDP 服务失败 (port=" << port << ")" << std::endl;
        return 1;
    }
    session.AttachTransport(&net);

    std::cout << "[PixelServer] 启动成功 map=" << session.MapId()
              << " crc32=0x" << std::hex << session.MapCrc32() << std::dec
              << " udp_port=" << net.BoundPort()
              << " max_players=" << cfg.maxPlayers
              << " bot_fill=" << (cfg.botFill ? 1 : 0) << std::endl;

    constexpr auto kStep = std::chrono::microseconds(16667); // ~60Hz
    constexpr float kFixedDt = 1.0f / 60.0f;
    auto nextTick = std::chrono::steady_clock::now();

    std::uint64_t ticksRun = 0;
    while (gRunning.load()) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= nextTick) {
            session.Tick(kFixedDt);
            ++ticksRun;
            nextTick += kStep;
            if (now - nextTick > std::chrono::milliseconds(200)) {
                nextTick = now + kStep;
            }
            if (maxTicks > 0 && ticksRun >= maxTicks) {
                break;
            }
        } else {
            const auto remain = nextTick - now;
            if (remain > std::chrono::milliseconds(2)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            } else {
                std::this_thread::sleep_for(std::chrono::microseconds(250));
            }
        }
    }

    session.Shutdown();
    std::cout << "[PixelServer] 已优雅退出 (ticks=" << ticksRun << ")" << std::endl;
    return 0;
}
