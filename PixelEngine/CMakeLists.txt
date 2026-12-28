# PixelEngine — 可移植构建配置
# 依赖（SDL2 / SDL2_mixer / SDL2_image）通过 FetchContent 自动下载并校验 SHA-256，
# 无需任何本机绝对路径。前置要求仅：CMake 3.16+ 与 MinGW-w64（x86_64 UCRT）。
#
# 离线或使用本地源码时，可用 CMake 变量指向已解压的源码目录：
#   -DFETCHCONTENT_SOURCE_DIR_SDL2=...
#   -DFETCHCONTENT_SOURCE_DIR_SDL2_mixer=...
#   -DFETCHCONTENT_SOURCE_DIR_SDL2_image=...
#   -DFETCHCONTENT_SOURCE_DIR_ENET=...
# 详见 README「构建与运行」。

cmake_minimum_required(VERSION 3.16)
project(PixelGameEngine LANGUAGES CXX C)

# ----------------------------------------------------------------------------
# 构建标识（版本 / 渠道 / commit SHA）
#   -DPE_VERSION=0.3.0            版本号
#   -DPE_CHANNEL=release|beta|dev 渠道（只影响标题、存档后缀、dev 参数）
# 详细用法见 docs/release-checklist.md
# ----------------------------------------------------------------------------
set(PE_VERSION "0.3.0" CACHE STRING "Game version (e.g. 0.3.0)")
set(PE_CHANNEL "release" CACHE STRING "Build channel: release | beta | dev")
set_property(CACHE PE_CHANNEL PROPERTY STRINGS release beta dev)

execute_process(
    COMMAND git rev-parse --short HEAD
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE PE_GIT_SHA
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
if(NOT PE_GIT_SHA)
    set(PE_GIT_SHA "unknown")
endif()

configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/Version.hpp.in
    ${CMAKE_CURRENT_BINARY_DIR}/gen/Version.hpp
    @ONLY)
include_directories(${CMAKE_CURRENT_BINARY_DIR}/gen)

message(STATUS "PixelEngine ${PE_VERSION}-${PE_CHANNEL} (${PE_GIT_SHA})")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 全部依赖静态构建：SDL2_mixer / SDL2_image 依据 BUILD_SHARED_LIBS 决定导出目标名
# （SDL2_mixer::SDL2_mixer-static / SDL2_image::SDL2_image-static），故必须为 OFF。
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build shared libraries" FORCE)

include(FetchContent)

# ---- SDL2：静态构建，保留 SDL2main 以便在 Windows 上接管 WinMain ----
set(SDL_SHARED OFF CACHE BOOL "Build SDL2 as shared library" FORCE)
set(SDL_STATIC ON CACHE BOOL "Build SDL2 as static library" FORCE)
set(SDL_TEST OFF CACHE BOOL "Build the SDL2_test library" FORCE)
set(SDL2_DISABLE_SDL2MAIN OFF CACHE BOOL "Keep SDL2main" FORCE)
set(SDL2_DISABLE_INSTALL ON CACHE BOOL "Disable SDL2 install target" FORCE)

FetchContent_Declare(
    SDL2
    URL https://www.libsdl.org/release/SDL2-2.30.3.tar.gz
    URL_HASH SHA256=820440072f8f5b50188c1dae104f2ad25984de268785be40c41a099a510f0aec
)

# ---- SDL2_mixer：静态构建，MP3 用 dr_mp3，OGG Vorbis 用 stb 后端 ----
set(SDL2MIXER_INSTALL OFF CACHE BOOL "" FORCE)
set(SDL2MIXER_SAMPLES OFF CACHE BOOL "" FORCE)
set(SDL2MIXER_CMD OFF CACHE BOOL "" FORCE)
set(SDL2MIXER_FLAC OFF CACHE BOOL "" FORCE)
set(SDL2MIXER_MOD OFF CACHE BOOL "" FORCE)
set(SDL2MIXER_MP3 ON CACHE BOOL "" FORCE)
set(SDL2MIXER_MP3_DRMP3 ON CACHE BOOL "" FORCE)
set(SDL2MIXER_MIDI OFF CACHE BOOL "" FORCE)
set(SDL2MIXER_OPUS OFF CACHE BOOL "" FORCE)
set(SDL2MIXER_VORBIS "STB" CACHE STRING "" FORCE)

FetchContent_Declare(
    SDL2_mixer
    URL https://codeload.github.com/libsdl-org/SDL_mixer/tar.gz/refs/tags/release-2.6.3
    URL_HASH SHA256=91dd065e9e63f499e5317350b110184b0ba96bc5f63c39b3a9939a136c40c035
)

# ---- SDL2_image：静态构建，PNG/JPG 使用内置 stb 后端 ----
set(SDL2IMAGE_INSTALL OFF CACHE BOOL "" FORCE)
set(SDL2IMAGE_SAMPLES OFF CACHE BOOL "" FORCE)
set(SDL2IMAGE_TESTS OFF CACHE BOOL "" FORCE)
set(SDL2IMAGE_VENDORED OFF CACHE BOOL "" FORCE)
set(SDL2IMAGE_DEPS_SHARED OFF CACHE BOOL "" FORCE)
set(SDL2IMAGE_BACKEND_STB ON CACHE BOOL "" FORCE)
set(SDL2IMAGE_BMP OFF CACHE BOOL "" FORCE)
set(SDL2IMAGE_GIF OFF CACHE BOOL "" FORCE)
set(SDL2IMAGE_JPG ON CACHE BOOL "" FORCE)
set(SDL2IMAGE_PNG ON CACHE BOOL "" FORCE)
set(SDL2IMAGE_SVG OFF CACHE BOOL "" FORCE)
set(SDL2IMAGE_TIF OFF CACHE BOOL "" FORCE)
set(SDL2IMAGE_WEBP OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    SDL2_image
    URL https://codeload.github.com/libsdl-org/SDL_image/tar.gz/refs/tags/release-2.8.2
    URL_HASH SHA256=8fd59b2c17772d7ac1192b11c645be8d7874f595c1714f4b200ee70b7cc38f3e
)

FetchContent_MakeAvailable(SDL2)
FetchContent_MakeAvailable(SDL2_mixer SDL2_image)

# ---- ENet v1.3.18：纯 C UDP 可靠/不可靠混合传输库（零外部依赖，兼容 MinGW -static）----
FetchContent_Declare(
    enet
    URL https://codeload.github.com/lsalzman/enet/tar.gz/refs/tags/v1.3.18
    URL_HASH SHA256=28603c895f9ed24a846478180ee72c7376b39b4bb1287b73877e5eae7d96b0dd
)
FetchContent_MakeAvailable(enet)
target_include_directories(enet PUBLIC "${enet_SOURCE_DIR}/include")

# ---- 纯 C++17 无头仿真核心库（零 SDL2 / SDL2_image / SDL2_mixer / OpenGL 依赖）----
set(PIXEL_SIM_SOURCES
    Core/IniFile.cpp
    CS2D/TMJParser.cpp
    CS2D/CS2DWorld.cpp
    CS2D/Visibility/VisibilityQuery.cpp
    CS2D/Visibility/BodyGeometry.cpp
    CS2D/TacticalIntel.cpp
    CS2D/AreaControlMap.cpp
    CS2D/Navigation/PathFinder.cpp
    CS2D/Rounds/RoundManager.cpp
    CS2D/CS2DSimulation.cpp
    CS2D/CS2DClientView.cpp
    CS2D/CS2DGame.cpp
    CS2D/CS2DGameRound.cpp
    CS2D/CS2DGameCombat.cpp
    CS2D/Practice.cpp
    CS2D/CS2DGameBots.cpp
    CS2D/CS2DGameSound.cpp
    CS2D/CS2DGameBomb.cpp
    CS2D/CS2DGameSquad.cpp
    CS2D/CS2DGameObjective.cpp
    CS2D/CS2DGameCoach.cpp
    CS2D/CS2DGameCoachAI.cpp
)

add_library(PixelSim STATIC ${PIXEL_SIM_SOURCES})
target_include_directories(PixelSim PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# ---- 网络传输抽象层 PixelNet（零 SDL2 / OpenGL / PixelSim 依赖）----
set(PIXEL_NET_SOURCES
    Net/ByteStream.hpp
    Net/ByteStream.cpp
    Net/ITransport.hpp
    Net/LoopbackTransport.hpp
    Net/LoopbackTransport.cpp
    Net/EnetTransport.hpp
    Net/EnetTransport.cpp
    Net/LanDiscovery.hpp
    Net/LanDiscovery.cpp
    Net/Protocol.hpp
    Net/Protocol.cpp
)
add_library(PixelNet STATIC ${PIXEL_NET_SOURCES})
target_include_directories(PixelNet PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(PixelNet PUBLIC enet)
if(WIN32)
    target_link_libraries(PixelNet PUBLIC ws2_32 winmm)
endif()

if(WIN32)
    set(LLM_SOURCES LLM/LLMBotController.cpp)
else()
    # macOS / Linux: WinHTTP 不可用，使用桩实现（LLM 教练自动回退规则引擎）
    set(LLM_SOURCES LLM/LLMBotController_stub.cpp)
endif()

# ---- 联机权威服务端与客户端会话核心库（零 SDL2 / OpenGL 依赖）----
set(PIXEL_SERVER_CORE_SOURCES
    Server/LagHistoryBuffer.hpp
    Server/ServerSession.hpp
    Server/ServerSession.cpp
    Net/EntityInterpolator.hpp
    Net/EntityInterpolator.cpp
    Net/ClientSession.hpp
    Net/ClientSession.cpp
    ${LLM_SOURCES}
)
add_library(PixelServerCore STATIC ${PIXEL_SERVER_CORE_SOURCES})
target_include_directories(PixelServerCore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(PixelServerCore PUBLIC PixelSim PixelNet)
if(WIN32)
    target_link_libraries(PixelServerCore PUBLIC winhttp bcrypt)
endif()

# ---- 独立无头专用服务器 PixelServer ----
add_executable(PixelServer Server/ServerMain.cpp)
target_link_libraries(PixelServer PRIVATE PixelServerCore)
if(MINGW)
    target_link_options(PixelServer PRIVATE -mconsole -static -static-libgcc -static-libstdc++)
endif()
add_dependencies(PixelServer SyncEngineAssets)

# ---- 客户端源码（渲染 / 音频 / 输入 / UI / 外壳）----
set(CLIENT_SOURCES
    main.cpp
    Engine.cpp
    EngineNet.cpp
    Engine.hpp
    Core/Types.hpp
    Core/Vec2.hpp
    Core/IAudioSink.hpp
    Core/PresentationContract.hpp
    Core/PathUtils.hpp
    Core/UiTextChars.hpp
    Core/IniFile.hpp
    Audio/AudioManager.cpp
    Input/InputManager.cpp
    Graphics/ImGuiUI.cpp
    Graphics/GameUI.cpp
    Graphics/WeaponIconCache.cpp
    Graphics/WeaponIconCache.hpp
    Graphics/Menu3D.cpp
    Graphics/Menu3DModel.cpp
    Storage/SaveManager.cpp
    Storage/MatchHistory.hpp
    Storage/MatchHistory.cpp
    CS2D/CS2DTypes.hpp
    CS2D/MiniJSON.hpp
    CS2D/CS2DWorld.hpp
    CS2D/CS2DRenderer.cpp
    CS2D/CS2DGame.hpp
    CS2D/CS2DGameRender.cpp
    CS2D/Visibility/VisibilityQuery.hpp
    CS2D/TacticalIntel.hpp
    CS2D/AreaControlMap.hpp
    CS2D/SoundEvents.hpp
    CS2D/NadePhysics.hpp
    CS2D/Coach/CoachTypes.hpp
    CS2D/Navigation/PathFinder.hpp
    CS2D/CS2DOverlay.cpp
    CS2D/Teams/TeamManager.hpp
    CS2D/Rounds/RoundManager.hpp
    ThirdParty/imgui/imgui.cpp
    ThirdParty/imgui/imgui_draw.cpp
    ThirdParty/imgui/imgui_tables.cpp
    ThirdParty/imgui/imgui_widgets.cpp
    ThirdParty/imgui/backends/imgui_impl_sdl2.cpp
    ThirdParty/imgui/backends/imgui_impl_sdlrenderer2.cpp
)

add_executable(EngineApp ${CLIENT_SOURCES})

target_include_directories(EngineApp PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/imgui
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/imgui/backends
)

target_link_libraries(EngineApp PRIVATE
    PixelServerCore
    SDL2::SDL2main
    SDL2::SDL2
    SDL2_mixer::SDL2_mixer-static
    SDL2_image::SDL2_image-static
)
if(WIN32)
    target_link_libraries(EngineApp PRIVATE ws2_32 winhttp opengl32)
elseif(APPLE)
    # Menu3D 使用固定管线 OpenGL（已废弃但可用）
    find_library(OPENGL_FRAMEWORK OpenGL REQUIRED)
    target_link_libraries(EngineApp PRIVATE ${OPENGL_FRAMEWORK})
endif()

# 静态链接 C/C++ 运行库：消除对 libgcc_s_seh-1.dll / libstdc++-6.dll /
# libwinpthread-1.dll 的运行时依赖，产出可独立运行的单文件 exe。
if(MINGW)
    target_link_options(EngineApp PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# 将仓库根目录的 assets 同步到构建输出目录，使每次编译无论源码是否变化都能获取最新资源。
add_custom_target(SyncEngineAssets ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/../assets"
        "${CMAKE_CURRENT_BINARY_DIR}/assets"
    COMMENT "Syncing assets next to EngineApp executable"
)
add_dependencies(EngineApp SyncEngineAssets)

# ---- 玩法回归测试（无窗口 / 无渲染器）----
# 复用应用代码，通过隐藏窗口验证玩法、设置动作及死亡画面缓存。
option(BUILD_GAMEPLAY_TESTS "Build headless gameplay regression tests" OFF)
if(BUILD_GAMEPLAY_TESTS)
    add_executable(map_perimeter_review ../tools/map_perimeter_review.cpp
        CS2D/CS2DRenderer.cpp)
    target_compile_definitions(map_perimeter_review PRIVATE SDL_MAIN_HANDLED)
    target_link_libraries(map_perimeter_review PRIVATE
        PixelSim
        SDL2::SDL2
        SDL2_image::SDL2_image-static
    )
    if(MINGW)
        target_link_options(map_perimeter_review PRIVATE -mconsole -static -static-libgcc -static-libstdc++)
    endif()
    add_executable(menu_art_review ../tools/menu_art_review.cpp
        Graphics/Menu3D.cpp Graphics/Menu3DModel.cpp)
    target_include_directories(menu_art_review PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(menu_art_review PRIVATE SDL_MAIN_HANDLED)
    target_link_libraries(menu_art_review PRIVATE SDL2::SDL2 SDL2_image::SDL2_image-static)
    if(WIN32)
        target_link_libraries(menu_art_review PRIVATE opengl32)
    elseif(APPLE)
        find_library(MENU_REVIEW_OPENGL OpenGL REQUIRED)
        target_link_libraries(menu_art_review PRIVATE ${MENU_REVIEW_OPENGL})
    endif()
    if(MINGW)
        target_link_options(menu_art_review PRIVATE -mconsole -static -static-libgcc -static-libstdc++)
    endif()
    add_executable(pixelsim_actor_test
        "${CMAKE_CURRENT_SOURCE_DIR}/../tools/pixelsim_actor_test.cpp"
    )
    target_link_libraries(pixelsim_actor_test PRIVATE PixelSim)
    if(MINGW)
        target_link_options(pixelsim_actor_test PRIVATE -mconsole -static -static-libgcc -static-libstdc++)
    endif()
    add_dependencies(pixelsim_actor_test SyncEngineAssets)

    add_executable(pixelsim_event_test
        "${CMAKE_CURRENT_SOURCE_DIR}/../tools/pixelsim_event_test.cpp"
    )
    target_link_libraries(pixelsim_event_test PRIVATE PixelSim)
    if(MINGW)
        target_link_options(pixelsim_event_test PRIVATE -mconsole -static -static-libgcc -static-libstdc++)
    endif()
    add_dependencies(pixelsim_event_test SyncEngineAssets)

    add_executable(area_control_test
        "${CMAKE_CURRENT_SOURCE_DIR}/../tools/area_control_test.cpp"
    )
    target_link_libraries(area_control_test PRIVATE PixelSim)
    if(MINGW)
        target_link_options(area_control_test PRIVATE -mconsole -static -static-libgcc -static-libstdc++)
    endif()
    add_dependencies(area_control_test SyncEngineAssets)

    add_executable(bot_improver_test
        "${CMAKE_CURRENT_SOURCE_DIR}/../tools/bot_improver_test.cpp"
    )
    target_link_libraries(bot_improver_test PRIVATE PixelSim)
    if(MINGW)
        target_link_options(bot_improver_test PRIVATE -mconsole -static -static-libgcc -static-libstdc++)
    endif()
    add_dependencies(bot_improver_test SyncEngineAssets)

    add_executable(pixelnet_test
        "${CMAKE_CURRENT_SOURCE_DIR}/../tools/pixelnet_test.cpp"
    )
    target_link_libraries(pixelnet_test PRIVATE PixelNet)
    if(MINGW)
        target_link_options(pixelnet_test PRIVATE -mconsole -static -static-libgcc -static-libstdc++)
    endif()

    add_executable(pixelnet_protocol_test
        "${CMAKE_CURRENT_SOURCE_DIR}/../tools/pixelnet_protocol_test.cpp"
    )
    target_link_libraries(pixelnet_protocol_test PRIVATE PixelNet)
    if(MINGW)
        target_link_options(pixelnet_protocol_test PRIVATE -mconsole -static -static-libgcc -static-libstdc++)
    endif()
    add_dependencies(pixelnet_protocol_test SyncEngineAssets)

    add_executable(pixelnet_e2e_test
        "${CMAKE_CURRENT_SOURCE_DIR}/../tools/pixelnet_e2e_test.cpp"
    )
    target_link_libraries(pixelnet_e2e_test PRIVATE PixelServerCore)
    if(MINGW)
        target_link_options(pixelnet_e2e_test PRIVATE -mconsole -static -static-libgcc -static-libstdc++)
    endif()
    add_dependencies(pixelnet_e2e_test SyncEngineAssets)

    set(TEST_SOURCES ${CLIENT_SOURCES})
    list(REMOVE_ITEM TEST_SOURCES main.cpp)
    add_executable(gameplay_tests
        "${CMAKE_CURRENT_SOURCE_DIR}/../tools/buy_scope_test.cpp"
        ${TEST_SOURCES}
    )
    target_include_directories(gameplay_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/imgui
        ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/imgui/backends
    )
    # 不链接 SDL2main，也不让 SDL_main.h 把 main 重命名成 SDL_main
    target_compile_definitions(gameplay_tests PRIVATE SDL_MAIN_HANDLED)
    target_link_libraries(gameplay_tests PRIVATE
        PixelServerCore
        SDL2::SDL2
        SDL2_mixer::SDL2_mixer-static
        SDL2_image::SDL2_image-static
    )
    if(WIN32)
        target_link_libraries(gameplay_tests PRIVATE ws2_32 winhttp opengl32)
    elseif(APPLE)
        find_library(OPENGL_FRAMEWORK_TEST OpenGL REQUIRED)
        target_link_libraries(gameplay_tests PRIVATE ${OPENGL_FRAMEWORK_TEST})
    endif()
    if(MINGW)
        # 测试是控制台程序，且不链接 SDL2main（避免 main→SDL_main 重命名），
        # 显式选择控制台启动对象
        target_link_options(gameplay_tests PRIVATE -mconsole -static -static-libgcc -static-libstdc++)
    endif()
endif()

# Focused UI input regressions; no visible window is required.
option(BUILD_UI_INPUT_TESTS "Build UI ID and SDL coordinate regressions" OFF)
if(BUILD_UI_INPUT_TESTS)
    add_executable(ui_buy_id_test ../tools/ui_buy_id_test.cpp
        ThirdParty/imgui/imgui.cpp ThirdParty/imgui/imgui_draw.cpp
        ThirdParty/imgui/imgui_widgets.cpp ThirdParty/imgui/imgui_tables.cpp)
    target_include_directories(ui_buy_id_test PRIVATE ThirdParty/imgui)
    add_executable(ui_mouse_coordinates_test ../tools/ui_mouse_coordinates_test.cpp)
    target_compile_definitions(ui_mouse_coordinates_test PRIVATE SDL_MAIN_HANDLED)
    target_link_libraries(ui_mouse_coordinates_test PRIVATE SDL2::SDL2)
    add_executable(ui_skin_paint_test ../tools/ui_skin_paint_test.cpp)
    target_compile_definitions(ui_skin_paint_test PRIVATE SDL_MAIN_HANDLED)
    target_include_directories(ui_skin_paint_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(ui_skin_paint_test PRIVATE SDL2::SDL2 SDL2_image::SDL2_image-static)
endif()

# ----------------------------------------------------------------------------
# 开发期确定性/回放工具（默认 OFF；整个 tools/dev_replay/ 与这一段都可整体删除）
# ----------------------------------------------------------------------------
option(BUILD_DEV_REPLAY_TOOLS "Build dev-only determinism/replay runner" OFF)
if(BUILD_DEV_REPLAY_TOOLS)
    # 让 EngineApp 编译 --record 输入录制代码（生产构建不定义，代码完全不存在）
    target_compile_definitions(EngineApp PRIVATE PIXEL_DEV_REPLAY)
    add_executable(side_balance "../tools/dev_replay/side_balance.cpp")
    target_link_libraries(side_balance PRIVATE PixelSim)
    add_dependencies(side_balance SyncEngineAssets)
    add_executable(dev_replay_runner
        ${LLM_SOURCES}
        "${CMAKE_CURRENT_SOURCE_DIR}/../tools/dev_replay/dev_replay_runner.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tools/dev_replay/digest.cpp"
    )
    target_link_libraries(dev_replay_runner PRIVATE PixelSim)
    if(WIN32)
        target_link_libraries(dev_replay_runner PRIVATE ws2_32 winhttp)
    endif()
    if(MINGW)
        target_link_options(dev_replay_runner PRIVATE -mconsole -static -static-libgcc -static-libstdc++)
    endif()
    add_dependencies(dev_replay_runner SyncEngineAssets)
endif()
