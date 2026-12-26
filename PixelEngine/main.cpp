#include <ctime>
#include <cstdlib>
#ifdef _WIN32
#include <windows.h>
#endif
#include <filesystem>
#include "Engine.hpp"
#include "Core/BuildInfo.hpp"
#include <iostream>
#include "Core/PathUtils.hpp"
#ifdef _WIN32
#include "LLM/LLMBotController.hpp"
#endif

int main(int argc, char* argv[]) {
    // 声明 Windows Per-Monitor DPI Aware v2，防止高分屏（如 150%/200% 缩放）下
    // 系统 DWM 对游戏窗口与全屏画面做位图模糊拉伸；同时设置控制台 UTF-8 编码。
#ifdef _WIN32
    if (HMODULE user32 = GetModuleHandleA("user32.dll")) {
        using SetDpiAwarenessContextFn = BOOL(WINAPI*)(HANDLE);
        auto setDpiCtx = reinterpret_cast<SetDpiAwarenessContextFn>(
            GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (setDpiCtx) {
            // -4 = DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
            // -3 = DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE
            if (!setDpiCtx(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-4))) &&
                !setDpiCtx(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-3)))) {
                SetProcessDPIAware();
            }
        } else {
            SetProcessDPIAware();
        }
    }
    SetConsoleCP(65001);
    SetConsoleOutputCP(65001);
#endif

    // 以可执行文件所在目录为基准定位资源与存档，
    // 使游戏无论从哪个目录或含中文的路径启动都能正确运行（免安装 / 打包友好）。
    PathUtils::InitBaseDirFromExecutable(argc > 0 ? argv[0] : nullptr);

    srand(static_cast<unsigned int>(time(nullptr)));
    Engine engine;

    // --autostart：跳过菜单直接进入对局（调试 / 回归验证用）
    // --fastround：使用短回合时长（配合 --autostart 验证回合状态机）
    // --mode=N  ：0=死斗 1=团队歼灭 2=爆破
    bool autostart = false;
    bool fastRound = false;
    bool shortMatch = false;
    int  startMode = 1;
    bool coachLlm = false;
    std::string startMap;   // --map=<id> 指定地图（kMapCatalog 的 id）
    bool openMapSelect = false;  // --mapselect 直接打开地图选择界面（调试）
    bool openHistory = false;    // --history 直接打开历史记录（调试）
    std::string sideArg;        // --side=t|ct 指定玩家阵营（调试）
    std::string loadoutArg;     // --loadout=<武器名/编号> 进入对局后直接装备（调试）
    bool openBuyMenu = false;   // --buymenu 进入对局后自动打开购买菜单（调试）
    bool openSettings = false;  // --settings 直接打开设置页（验收截图用）
    bool previewHalftime = false; // --halftime 进对局后直接预览中场换边动画
    std::string recordPath;     // --record=<path> 录制输入日志（dev 构建）
    bool killPlayer = false;    // --killplayer 进对局 2s 后杀死玩家（验收死亡镜头用）
    bool coachExplicit = false;
    int  hostPort = -1;         // --host=<port> 以内置 Listen Server 开房
    std::string connectEndpoint; // --connect=<ip:port> 加入局域网/专用服务器
    std::string playerNameArg;  // --name=<nick>
    for (int i = 1; i < argc; ++i) {
        if (!argv[i]) continue;
        const std::string a(argv[i]);
        if (a == "--autostart") autostart = true;
        if (a == "--short") shortMatch = true;
        if (a == "--fastround") fastRound = true;
        if (a.rfind("--mode=", 0) == 0) {
            try { startMode = std::stoi(a.substr(7)); } catch (...) {}
        }
        if (a.rfind("--coach=", 0) == 0) {
            coachLlm = (a.substr(8) != "rule");
            coachExplicit = true;
        }
        if (a.rfind("--map=", 0) == 0) startMap = a.substr(6);
        if (a == "--mapselect") openMapSelect = true;
        if (a == "--history") openHistory = true;
        if (a.rfind("--side=", 0) == 0) {
            sideArg = a.substr(7);
        }
        if (a.rfind("--loadout=", 0) == 0) {
            loadoutArg = a.substr(10);
        }
        if (a == "--buymenu") openBuyMenu = true;
        if (a == "--settings") openSettings = true;
        if (a == "--halftime") previewHalftime = true;
        if (BuildInfo::kDevTools && a == "--killplayer") killPlayer = true;
        if (a.rfind("--record=", 0) == 0) recordPath = a.substr(9);
        if (a.rfind("--host=", 0) == 0) {
            try { hostPort = std::stoi(a.substr(7)); } catch (...) {}
        }
        if (a.rfind("--connect=", 0) == 0) connectEndpoint = a.substr(10);
        if (a.rfind("--name=", 0) == 0) playerNameArg = a.substr(7);
    }

    std::cout << "[Build] " << BuildInfo::Display() << std::endl;
    if (coachExplicit) engine.SetCoachOverride(coachLlm);
    engine.SetDebugLoadout(loadoutArg);
    engine.SetDebugBuyMenu(openBuyMenu);
    engine.SetDebugKillPlayer(killPlayer);
    engine.SetDebugHalftime(previewHalftime);
    engine.SetShortMatch(shortMatch);
    if (shortMatch) startMode = static_cast<int>(MatchMode::BombDefusal);
#ifdef PIXEL_DEV_REPLAY
    if (!recordPath.empty()) engine.SetRecordPath(recordPath);
#endif

    if (engine.Initialize(("CS2D Pixel " + BuildInfo::Display()).c_str(), 800, 600, autostart && hostPort < 0 && connectEndpoint.empty(), fastRound, startMode, coachLlm, startMap, openMapSelect, openHistory, sideArg, openSettings)) {
        if (hostPort >= 0) {
            const Team t = (sideArg == "t" || sideArg == "T") ? Team::T : Team::CT;
            engine.StartListenServerByMapId(startMap.empty() ? "dust_2" : startMap,
                                            static_cast<std::uint16_t>(std::clamp(hostPort, 0, 65535)),
                                            t, playerNameArg.empty() ? "Host" : playerNameArg,
                                            false, "爆破房间", true, 9, 1, false, shortMatch);
        } else if (!connectEndpoint.empty()) {
            std::string host = connectEndpoint;
            std::uint16_t port = 27015;
            const auto colon = connectEndpoint.rfind(':');
            if (colon != std::string::npos) {
                host = connectEndpoint.substr(0, colon);
                try { port = static_cast<std::uint16_t>(std::clamp(std::stoi(connectEndpoint.substr(colon + 1)), 1, 65535)); } catch (...) {}
            }
            const Team t = (sideArg == "t" || sideArg == "T") ? Team::T : Team::CT;
            engine.JoinRemoteServer(host, port, startMap.empty() ? "dust_2" : startMap,
                                    t, playerNameArg.empty() ? "Client" : playerNameArg);
        }
        engine.Run();
    }

    engine.Clean();
    return 0;
}
