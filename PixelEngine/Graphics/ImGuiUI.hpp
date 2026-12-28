#pragma once
#include <SDL2/SDL.h>
#include <string>
#include <vector>

#include "../ThirdParty/imgui/imgui.h"

struct ImGuiContext;
struct ImFont;

// Dear ImGui 封装：负责 context 生命周期、SDL2 + SDL_Renderer 后端接入、多字号中文字体与每帧边界。
// 菜单窗口的实际绘制由 Engine/GameUI 在 BeginFrame()/EndFrame() 之间调用 ImGui API 完成。
class ImGuiUI {
private:
    ImGuiStyle baseStyle_{};     // 基准样式（缩放前）
    float      uiScaleApplied_ = 0.0f;
    float      fbScaleX_ = 1.0f;
    float      fbScaleY_ = 1.0f;
    float      bakedUiScale_ = 0.0f;
    float      bakedDensity_ = 0.0f;
    bool       fontsDirty_ = false;
    Uint64     fontsDirtySinceMs_ = 0;
    std::string resolvedFontPath_;
    bool       styleReady_ = false;   // ImGui 上下文创建后才允许改样式
    SDL_Texture* controlGrain_ = nullptr;
    SDL_Texture* frostCapture_ = nullptr;
    SDL_Texture* frostTexture_ = nullptr;
    SDL_Texture* frostCpuTexture_ = nullptr;
    int frostWidth_ = 0, frostHeight_ = 0;
    bool frostPrepared_ = false;
    bool halftimeBackdrop_ = false;
    std::vector<Uint8> frostPixels_, frostScratch_, frostReadback_;

    bool RebuildFonts();
public:
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    ImGuiContext* context = nullptr;
    bool initialized = false;

    std::vector<int> fontSizes;   // 固定档位（升序）
    std::vector<ImFont*> fonts;   // 与 fontSizes 一一对应；加载失败对应项为 nullptr
    std::string fontPathOverride; // [global] font= 指定路径（启动加载优先）
    // 字形范围数组须在整个字体构建期间持久（ImGui 延迟到首次 NewFrame 才读取 GlyphRanges），
    // 存为成员避免局部 ImVector 悬空导致断言崩溃。ImWchar == unsigned short。
    std::vector<unsigned short> glyphRanges;

public:
    ImGuiUI() = default;
    ~ImGuiUI() { Shutdown(); }

    bool Initialize(SDL_Window* win, SDL_Renderer* ren);
    void Shutdown();

    // 设置字体文件路径（须在 Initialize 之前调用；运行时修改需重启生效）
    void SetFontPath(const std::string& path) { fontPathOverride = path; }

    SDL_Texture* ControlGrain() const { return controlGrain_; }
    void BeginFrame();   // ImGui_ImplSDL2_NewFrame + ImGui_ImplSDLRenderer2_NewFrame + ImGui::NewFrame
    void PrepareFrostedGlass(bool cacheHalftime = false);
    SDL_Texture* HalftimeBackdrop(int w, int h) const {
        return halftimeBackdrop_ && frostWidth_ == w/8 && frostHeight_ == h/8 ? frostTexture_ : nullptr;
    }
    void InvalidateHalftimeBackdrop() { halftimeBackdrop_ = false; }
    // 设置全局 UI 缩放（按逻辑尺寸烘焙字体 + 控件尺寸）
    void SetUiScale(float scale);
    // 设置逻辑画布到物理输出纹理的倍率（用于原生像素密度烘焙与 1:1 渲染）
    void SetFramebufferScale(float sx, float sy);
    void EndFrame();     // ImGui::Render + ImGui_ImplSDLRenderer2_RenderDrawData

    // 返回最接近 size 的字号档位字体；越界/无字体返回默认字体（nullptr 表示 ImGui 默认字体）
    ImFont* GetFont(int size) const;
    ImFont* mapTitleFont = nullptr;

    bool IsInitialized() const { return initialized; }
};
