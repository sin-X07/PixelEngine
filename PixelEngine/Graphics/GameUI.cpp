#include "GameUI.hpp"
#include "SkinStudio.hpp"
#include "../CS2D/WeaponMotion.hpp"
#include <algorithm>
#include <iostream>
#include "UiScale.hpp"
#include "Palette.hpp"
#include "ControlMaterial.hpp"
#include "MainMenu.hpp"
#include "TeamVisualStyle.hpp"
#include "WeaponIconCache.hpp"
#include "KineticTypography.hpp"
#include "../Core/Resolutions.hpp"
#include "../CS2D/MapCatalog.hpp"
#include "../CS2D/CS2DRenderer.hpp"
#include "../ThirdParty/imgui/imgui.h"
#include "ImGuiUI.hpp"
#include "../CS2D/CS2DGame.hpp"   // MatchMode
#include <cstdio>
#include <cmath>

// ============================================================================
// 私有 helper
// ============================================================================

namespace {

struct HudScale {
    float uiScale = g_uiScale;
    float fontScale = ImGui::GetIO().FontGlobalScale;
    HudScale() {
        const float hudScale = ImGui::GetIO().DisplaySize.y / 1080.0f;
        g_uiScale = hudScale;
        // 字体已按 uiScale 原生烘焙（FontGlobalScale 通常为 1.0），这里仅补偿 HUD 与常规 UI 缩放比差值，
        // 避免在低渲染缩放（renderScale < 100%）下被二次缩小。
        ImGui::GetIO().FontGlobalScale = (uiScale > 0.001f) ? (fontScale * hudScale / uiScale) : fontScale;
    }
    ~HudScale() {
        g_uiScale = uiScale;
        ImGui::GetIO().FontGlobalScale = fontScale;
    }
};

std::string FitHudText(ImGuiUI *ui, const std::string &text, float width, int size) {
    ImFont *font = ui ? ui->GetFont(size) : nullptr;
    if (font)
        ImGui::PushFont(font);
    std::string result = text;
    if (ImGui::CalcTextSize(result.c_str()).x > width) {
        do {
            size_t end = result.size() - 1;
            while (end > 0 && (static_cast<unsigned char>(result[end]) & 0xc0) == 0x80)
                --end;
            result.resize(end);
        } while (!result.empty() && ImGui::CalcTextSize((result + "…").c_str()).x > width);
        result += "…";
    }
    if (font)
        ImGui::PopFont();
    return result;
}

void DrawImGuiText(ImGuiUI* ui, const char* text, float x, float y,
                   Uint8 r, Uint8 g, Uint8 b, Uint8 a, int size) {
    if (!ui) return;
    ImFont* font = ui->GetFont(size);
    if (font) ImGui::PushFont(font);
    ImGui::GetWindowDrawList()->AddText(ImVec2(x, y), IM_COL32(r, g, b, a), text);
    if (font) ImGui::PopFont();
}

void DrawImGuiTextCentered(ImGuiUI* ui, const char* text, float centerY,
                           Uint8 r, Uint8 g, Uint8 b, Uint8 a, int size) {
    if (!ui) return;
    ImFont* font = ui->GetFont(size);
    if (font) ImGui::PushFont(font);
    const ImVec2 sz = ImGui::CalcTextSize(text);
    const float x = (ImGui::GetIO().DisplaySize.x - sz.x) / 2.0f;
    ImGui::GetWindowDrawList()->AddText(ImVec2(x, centerY), IM_COL32(r, g, b, a), text);
    if (font) ImGui::PopFont();
}

void DrawKineticCentered(ImGuiUI* ui, const char* text, float y, float width,
                         int size, ImU32 color, ImU32 accent, float elapsed,
                         float duration, float opacity = 1.f, bool framed = false) {
    if (!ui) return;
    if (ImFont* font = ui->GetFont(size)) {
        ImGui::PushFont(font);
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        KineticTypography::Draw(ImGui::GetWindowDrawList(), ImGui::GetFont(),
            ImGui::GetFontSize(), text, vp->Pos.x + vp->Size.x*.5f, y, width,
            UI(1.f), color, accent, KineticTypography::Sample(elapsed,duration),
            opacity, framed);
        ImGui::PopFont();
    } else {
        // Fonts may not yet have loaded during early startup. Keep the same
        // announcement semantics and animate the current fallback font.
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        KineticTypography::Draw(ImGui::GetWindowDrawList(), ImGui::GetFont(),
            ImGui::GetFontSize(), text, vp->Pos.x + vp->Size.x*.5f, y, width,
            UI(1.f), color, accent, KineticTypography::Sample(elapsed,duration),
            opacity, framed);
    }
}

} // anonymous namespace

// ============================================================================
// 菜单
// ============================================================================

namespace {

// 菜单背景：上深下浅渐变 + 顶部金线 + 底部暗角，让页面有"产品感"而非纯黑
void DrawMenuBackdrop(ImDrawList* dl, const ImVec2& pos, const ImVec2& size) {
    const ImVec2 e(pos.x + size.x, pos.y + size.y);
    dl->AddRectFilledMultiColor(pos, e,
        Palette::U32(ImVec4(0.035f, 0.048f, 0.065f, 1.0f)),
        Palette::U32(ImVec4(0.035f, 0.048f, 0.065f, 1.0f)),
        Palette::U32(ImVec4(0.078f, 0.100f, 0.128f, 1.0f)),
        Palette::U32(ImVec4(0.078f, 0.100f, 0.128f, 1.0f)));

    dl->AddRectFilled(pos, ImVec2(e.x, pos.y + std::max(1.0f, UI(2.0f))),
                      Palette::U32(Palette::Accent()));
    dl->AddRectFilled(ImVec2(pos.x, pos.y + std::max(2.0f, UI(3.0f))),
                      ImVec2(e.x, pos.y + std::max(4.0f, UI(6.0f))),
                      Palette::U32(ImVec4(0.92f, 0.74f, 0.33f, 0.16f)));

    dl->AddRectFilledMultiColor(
        ImVec2(pos.x, pos.y + size.y * 0.68f), e,
        Palette::U32(ImVec4(0.0f, 0.0f, 0.0f, 0.0f)),
        Palette::U32(ImVec4(0.0f, 0.0f, 0.0f, 0.0f)),
        Palette::U32(ImVec4(0.0f, 0.0f, 0.0f, 0.45f)),
        Palette::U32(ImVec4(0.0f, 0.0f, 0.0f, 0.45f)));
}

// 标题下方的短金线
void DrawTitleAccent(ImDrawList* dl, float centerX, float y, float halfW) {
    dl->AddRectFilled(ImVec2(centerX - halfW, y),
                      ImVec2(centerX + halfW, y + std::max(2.0f, UI(3.0f))),
                      Palette::U32(Palette::Accent()));
}

// 右对齐文本（用同一字体测量宽度）
void DrawImGuiTextRight(ImGuiUI* ui, const char* text, float rightX, float y,
                        Uint8 r, Uint8 g, Uint8 b, Uint8 a, int size) {
    if (!ui) return;
    ImFont* font = ui->GetFont(size);
    if (font) ImGui::PushFont(font);
    const ImVec2 sz = ImGui::CalcTextSize(text);
    ImGui::GetWindowDrawList()->AddText(ImVec2(rightX - sz.x, y), IM_COL32(r, g, b, a), text);
    if (font) ImGui::PopFont();
}
// ---- 设置 / 历史页通用视觉 ----
// Neutral page background shared by settings and history.
void DrawPageBackdrop(ImDrawList* dl, const ImVec2& pos, const ImVec2& size) {
    dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(13, 16, 20, 255));
}

void DrawPageHeader(ImGuiUI* ui, ImDrawList* dl, const ImVec2& pos, const ImVec2& size,
                    const char* kicker, const char* title, const char* subtitle,
                    const char* hint) {
    const float x = pos.x + UI(72.0f);
    const bool hasKicker = kicker && kicker[0];
    const float titleY = pos.y + UI(hasKicker ? 50.0f : 34.0f);
    if (hasKicker) {
        DrawImGuiText(ui, kicker, x, pos.y + UI(32.0f), 126, 150, 176, 255, 12);
    }
    DrawImGuiText(ui, title, x, titleY, 242, 246, 252, 255, 32);
    const float lineY = titleY + UI(42.0f);
    dl->AddRectFilled(ImVec2(x, lineY),
                      ImVec2(x + UI(46.0f), lineY + UI(3.0f)),
                      IM_COL32(130, 158, 180, 255));
    if (subtitle && subtitle[0]) {
        DrawImGuiText(ui, subtitle, x, lineY + UI(10.0f), 126, 146, 168, 255, 14);
    }
    if (hint && hint[0]) {
        DrawImGuiTextRight(ui, hint, pos.x + size.x - UI(72.0f), titleY + UI(6.0f),
                           136, 156, 178, 235, 13);
    }
}

// 统计小卡片（历史页顶部）
void DrawStatChip(ImGuiUI* ui, ImDrawList* dl, float x, float y, float w, float h,
                  const char* value, const char* label, ImU32 accent) {
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), IM_COL32(23, 27, 33, 255), UI(10.0f));
    dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), IM_COL32(58, 65, 74, 180),
                UI(10.0f), 0, UI(1.0f));
    dl->AddRectFilled(ImVec2(x + UI(18.0f), y + UI(16.0f)),
                      ImVec2(x + UI(21.0f), y + UI(34.0f)), accent, UI(2.0f));
    DrawImGuiText(ui, value, x + UI(30.0f), y + UI(10.0f), 238, 243, 250, 255, 24);
    DrawImGuiText(ui, label, x + UI(30.0f), y + UI(44.0f), 126, 146, 168, 255, 13);
}

// 选图浮层的探照光：与主页面的体积光保持一致，
// 只保留一束冷白锥形光，不绘制光源光晕和末尾小圆圈。
void DrawMapBeam(ImDrawList* dl, float lightProgress,
                 const ImVec2& wp, const ImVec2& ws,
                 float fade, bool overInteractive) {
    if (fade <= 0.02f) return;
    const float lp = std::clamp(lightProgress, 0.0f, 1.0f);
    const ImVec2 origin(wp.x + ws.x * 0.5f,
                        wp.y + (ws.y - UI(8.0f)) * lp + UI(4.0f));
    ImVec2 target = ImGui::GetIO().MousePos;
    target.x = std::clamp(target.x, wp.x + UI(12.0f), wp.x + ws.x - UI(12.0f));
    target.y = std::clamp(target.y, wp.y + UI(12.0f), wp.y + ws.y - UI(24.0f));

    ImVec2 dir(target.x - origin.x, target.y - origin.y);
    const float len = std::sqrt(dir.x * dir.x + dir.y * dir.y);
    if (len <= 1.0f) return;

    dir.x /= len;
    dir.y /= len;
    const ImVec2 perp(-dir.y, dir.x);
    const float maxDim = std::max(ws.x, ws.y);
    const float distance01 = std::clamp(len / maxDim, 0.0f, 1.0f);
    const float nearHalf = UI(1.2f);
    const float farHalf = UI(26.0f + 34.0f * distance01) *
                          (overInteractive ? 1.18f : 1.0f);
    const ImU32 col = IM_COL32(184, 219, 255, static_cast<int>(84 * fade));

    // 把当前俯视图当成地面：光斑随光源到鼠标的距离缩放，
    // 并沿光束方向压扁成椭圆，形成透视景深。
    const float angle = std::atan2(dir.y, dir.x);
    const float longR = UI(52.0f) * (0.55f + 1.25f * distance01) *
                        (overInteractive ? 1.22f : 1.0f);
    const float shortR = longR * 0.42f;
    dl->AddEllipseFilled(target, ImVec2(longR * 1.35f, shortR * 1.35f),
                         IM_COL32(86, 145, 220, static_cast<int>(11 * fade)),
                         angle, 36);
    dl->AddEllipseFilled(target, ImVec2(longR, shortR),
                         IM_COL32(132, 194, 255, static_cast<int>(19 * fade)),
                         angle, 36);
    dl->AddEllipseFilled(target, ImVec2(longR * 0.64f, shortR * 0.64f),
                         IM_COL32(196, 231, 255, static_cast<int>(28 * fade)),
                         angle, 32);

    dl->AddQuadFilled(
        ImVec2(origin.x + perp.x * nearHalf, origin.y + perp.y * nearHalf),
        ImVec2(origin.x - perp.x * nearHalf, origin.y - perp.y * nearHalf),
        ImVec2(target.x - perp.x * farHalf, target.y - perp.y * farHalf),
        ImVec2(target.x + perp.x * farHalf, target.y + perp.y * farHalf),
        col);
}

} // namespace

void GameUI::DrawMenu(const MenuCtx& ctx, const Actions& actions) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::Begin("RootWindow", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                 ImGuiWindowFlags_NoBringToFrontOnFocus);

    if (ctx.cameraTransition) {
        if (ctx.backdropTex && ctx.backdropW > 0 && ctx.backdropH > 0) {
            const ImVec2 wp = viewport->WorkPos;
            const ImVec2 ws = viewport->WorkSize;
            const float texAspect = static_cast<float>(ctx.backdropW) / static_cast<float>(ctx.backdropH);
            const float scrAspect = ws.x / ws.y;
            ImVec2 uv0(0.0f, 0.0f), uv1(1.0f, 1.0f);
            if (texAspect > scrAspect) {
                const float frac = scrAspect / texAspect;
                uv0.x = (1.0f - frac) * 0.5f;
                uv1.x = uv0.x + frac;
            } else {
                const float frac = texAspect / scrAspect;
                uv0.y = (1.0f - frac) * 0.5f;
                uv1.y = uv0.y + frac;
            }
            ImGui::GetWindowDrawList()->AddImage(
                reinterpret_cast<ImTextureID>(ctx.backdropTex),
                wp, ImVec2(wp.x + ws.x, wp.y + ws.y), uv0, uv1);
            ImGui::GetWindowDrawList()->AddRectFilledMultiColor(
                wp, ImVec2(wp.x + ws.x, wp.y + ws.y),
                Palette::U32(ImVec4(0.02f, 0.03f, 0.045f, 0.50f)),
                Palette::U32(ImVec4(0.02f, 0.03f, 0.045f, 0.50f)),
                Palette::U32(ImVec4(0.03f, 0.045f, 0.06f, 0.66f)),
                Palette::U32(ImVec4(0.03f, 0.045f, 0.06f, 0.66f)));
            DrawMapBeam(ImGui::GetWindowDrawList(), ctx.mapOverlayLightProgress,
                        wp, ws, ctx.cameraBeamFade, false);
        }
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
        return;
    }

    if (ctx.mapOverlayOpen) {
        DrawMapOverlay(ctx, actions);
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
        return;
    }

    const float mainMenuOpen = std::clamp(ctx.focusProgress, 0.0f, 1.0f);
    const float mainMenuAlpha = ctx.focus3D
        ? 1.0f - mainMenuOpen * mainMenuOpen * (3.0f - 2.0f * mainMenuOpen)
        : 1.0f;

    const float vpW = viewport->WorkSize.x;
    const float centerX = vpW * 0.5f;
    const float buttonW = UI(300.0f);
    const float buttonH = UI(46.0f);

    auto bigButton = [&](const char* label, Controls::Finish finish = Controls::Finish::Smoke) {
        ImGui::SetCursorPosX(centerX - buttonW * 0.5f);
        return Controls::Button(imGuiUI_,label,ImVec2(buttonW,buttonH),finish);
    };
    auto doClick = [&](const std::function<void()>& action) {
        if (actions.playClick) actions.playClick();
        if (action) action();
    };
    // 二次确认页：返回 0=未选择 / 1=取消 / 2=确认
    auto confirmPage = [&](const char* title, const char* sub,
                           const char* cancelLabel, const char* confirmLabel) {
        const float vpH = viewport->WorkSize.y;
        const float titleH = UI(38.0f);
        const float subH   = UI(28.0f);
        const float gap1   = UI(18.0f);
        const float gap2   = UI(30.0f);
        const float blockH = titleH + subH + gap1 + gap2 + buttonH;
        const float yLocal = std::max(UI(16.0f), (vpH - blockH) * 0.5f);

        DrawMenuBackdrop(ImGui::GetWindowDrawList(), viewport->WorkPos, viewport->WorkSize);
        DrawImGuiTextCentered(imGuiUI_, title,
                              viewport->WorkPos.y + yLocal, 255, 255, 255, 255, 26);
        DrawTitleAccent(ImGui::GetWindowDrawList(), centerX,
                        viewport->WorkPos.y + yLocal + UI(34.0f), UI(36.0f));
        DrawImGuiTextCentered(imGuiUI_, sub,
                              viewport->WorkPos.y + yLocal + titleH, 200, 200, 200, 255, 18);

        int choice = 0;
        const float btnY = yLocal + titleH + subH + gap1 + gap2;
        ImGui::SetCursorPosY(btnY);
        ImGui::SetCursorPosX(centerX - buttonW - UI(15.0f));
        if (Controls::Button(imGuiUI_, cancelLabel, ImVec2(buttonW, buttonH))) choice = 1;
        ImGui::SetCursorPosY(btnY);
        ImGui::SetCursorPosX(centerX + UI(15.0f));
        if (Controls::Button(imGuiUI_, confirmLabel, ImVec2(buttonW, buttonH),
                             ctx.state == EXIT_CONFIRM ? Controls::Finish::Danger : Controls::Finish::Champagne)) choice = 2;
        return choice;
    };

    // ---------------- 离线训练 / 人机对战 & 联机爆破 独立全屏页面 ----------------
    if (ctx.state == OFFLINE_HUB) {
        DrawOfflineHubPage(ctx, actions);
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
        return;
    }
    if (ctx.state == ONLINE_HUB) {
        DrawOnlineHubPage(ctx, actions);
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
        return;
    }

    // ---------------- 主菜单 ----------------
    if (ctx.state == MAIN_MENU) {
        if (ctx.focus3D) {
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, mainMenuAlpha);
            ImGui::BeginDisabled(true);
        }
        const ImVec2 wp = viewport->WorkPos;
        const ImVec2 ws = viewport->WorkSize;
        ImDrawList* mdl = ImGui::GetWindowDrawList();
        if (ctx.backdropTex && ctx.backdropW > 0 && ctx.backdropH > 0) {
            // 与引擎的 3D 拾取坐标保持相同的等比裁切。
            const float sw = viewport->WorkSize.x;
            const float sh = viewport->WorkSize.y;
            const float texAspect = static_cast<float>(ctx.backdropW) / static_cast<float>(ctx.backdropH);
            const float scrAspect = sw / sh;
            ImVec2 uv0(0.0f, 0.0f), uv1(1.0f, 1.0f);
            if (texAspect > scrAspect) {
                const float frac = scrAspect / texAspect;
                uv0.x = (1.0f - frac) * 0.5f;
                uv1.x = uv0.x + frac;
            } else {
                const float frac = texAspect / scrAspect;
                uv0.y = (1.0f - frac) * 0.5f;
                uv1.y = uv0.y + frac;
            }
            mdl->AddImage(reinterpret_cast<ImTextureID>(ctx.backdropTex),
                          viewport->WorkPos,
                          ImVec2(viewport->WorkPos.x + sw, viewport->WorkPos.y + sh),
                          uv0, uv1);
            const float dimTop = ctx.backdrop3D ? .14f : .48f;
            const float dimBot = ctx.backdrop3D ? .26f : .64f;
            mdl->AddRectFilledMultiColor(
                viewport->WorkPos, ImVec2(viewport->WorkPos.x + sw, viewport->WorkPos.y + sh),
                Palette::U32(ImVec4(0.02f, 0.03f, 0.045f, dimTop)),
                Palette::U32(ImVec4(0.02f, 0.03f, 0.045f, dimTop)),
                Palette::U32(ImVec4(0.03f, 0.045f, 0.06f, dimBot)),
                Palette::U32(ImVec4(0.03f, 0.045f, 0.06f, dimBot)));
        } else {
            DrawMenuBackdrop(mdl, wp, ws);
        }

        // 只在导航所在的边缘加深背景，保留中央场景和小鸡的亮度。
        const ImVec2 end(wp.x + ws.x, wp.y + ws.y);
        const ImU32 clear = MainMenu::Ink(7,14,22,0);
        const ImU32 leftShade = MainMenu::Ink(7,14,22,164);
        const ImU32 rightShade = MainMenu::Ink(7,14,22,116);
        const ImU32 footShade = MainMenu::Ink(7,14,22,208);
        mdl->AddRectFilledMultiColor(wp, {wp.x + ws.x*.38f, end.y}, leftShade, clear, clear, leftShade);
        mdl->AddRectFilledMultiColor({end.x - ws.x*.28f, wp.y}, end, clear, rightShade, rightShade, clear);
        mdl->AddRectFilledMultiColor({wp.x, end.y - UI(212)}, end, clear, clear, footShade, footShade);

        const float margin = std::min(ws.x * .05f, UI(124));
        const float left = wp.x + margin, right = end.x - margin;
        const float modesY = wp.y + ws.y * .43f - UI(128);
        const float toolsY = wp.y + ws.y * .46f - UI(78);
        const float footerY = end.y - UI(96);
        MainMenu::DrawBrand(mdl, {left, wp.y + UI(74)});

        if (MainMenu::Mode(imGuiUI_, {left, modesY}, {UI(438), UI(134)},
                           "联机爆破", "5v5 攻防  ·  房间列表与直连", true)) {
            doClick([&] {
                if (actions.refreshLanRooms) actions.refreshLanRooms();
                if (actions.goState) actions.goState(ONLINE_HUB);
            });
        }
        if (MainMenu::Mode(imGuiUI_, {left, modesY + UI(150)}, {UI(380), UI(106)},
                           "离线模式", "人机对战  ·  自由训练", false))
            doClick([&] { if (actions.goState) actions.goState(OFFLINE_HUB); });

        using MainMenu::Icon;
        if (MainMenu::Shortcut(imGuiUI_, {right - UI(246), toolsY}, {UI(246), UI(72)}, Icon::Loadout, "战前配装"))
            doClick([&] { if (actions.goState) actions.goState(LOADOUT); });
        if (MainMenu::Shortcut(imGuiUI_, {right - UI(246), toolsY + UI(84)}, {UI(246), UI(72)}, Icon::History, "比赛记录"))
            doClick([&] { if (actions.goState) actions.goState(HISTORY); });

        const ImU32 rule = MainMenu::Ink(230,236,242,68);
        mdl->AddLine({left, footerY - UI(14)}, {right, footerY - UI(14)}, rule);
        mdl->AddLine({left + UI(102), footerY + UI(15)}, {left + UI(102), footerY + UI(37)}, rule);
        if (MainMenu::Shortcut(imGuiUI_, {left - UI(12), footerY}, {UI(106), UI(52)}, Icon::Settings, "设置"))
            doClick([&] { if (actions.openSettings) actions.openSettings(MAIN_MENU); });
        if (MainMenu::Shortcut(imGuiUI_, {left + UI(112), footerY}, {UI(146), UI(52)}, Icon::Exit, "退出游戏"))
            doClick(actions.quitToDesktop);
        if (ctx.backdrop3D && !ctx.focus3D) {
            const auto& scene = kMenuScenes[std::clamp(ctx.menuScene,0,kMenuSceneCount-1)];
            if (MainMenu::Shortcut(imGuiUI_, {right - UI(238), footerY}, {UI(248), UI(52)}, Icon::Scene, scene.name))
                ImGui::OpenPopup("Menu scene picker");
            ImGui::SetNextWindowPos({right, footerY - UI(14)}, ImGuiCond_Always, ImVec2(1, 1));
            if (ImGui::BeginPopup("Menu scene picker")) {
                ImGui::TextUnformatted("大厅场景");
                ImGui::Separator();
                const float width = UI(268);
                for (int i = 0; i < kMenuSceneCount; ++i) {
                    ImGui::PushID(i);
                    const ImVec2 row = ImGui::GetCursorScreenPos();
                    const bool selected = i == ctx.menuScene;
                    if (ImGui::Selectable("##scene", selected, ImGuiSelectableFlags_NoAutoClosePopups,
                                          ImVec2(width, UI(56))) && actions.selectMenuScene && !selected)
                        actions.selectMenuScene(i);
                    ImDrawList* draw = ImGui::GetWindowDrawList();
                    const ImVec2 end(row.x + width, row.y + UI(56));
                    Controls::Surface(imGuiUI_, draw, row, end, Controls::Finish::Smoke, Controls::ItemState(selected));
                    if (ctx.menuScenePreviews[i])
                        draw->AddImageRounded(reinterpret_cast<ImTextureID>(ctx.menuScenePreviews[i]),
                            ImVec2(row.x + UI(5), row.y + UI(5)), ImVec2(row.x + UI(87), end.y - UI(5)),
                            ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, UI(3));
                    draw->AddText(ImVec2(row.x + UI(101), row.y + (UI(56) - ImGui::GetTextLineHeight()) * .5f),
                                  ImGui::GetColorU32(ImGuiCol_Text), kMenuScenes[i].name);
                    if (selected)
                        ImGui::RenderCheckMark(draw, ImVec2(end.x - UI(25), row.y + UI(21)),
                                               IM_COL32(244, 204, 143, 255), UI(13));
                    ImGui::RenderNavCursor(ImRect(row, end), ImGui::GetItemID());
                    ImGui::PopID();
                }
                ImGui::Spacing();
                ImGui::SeparatorText("小鸡数量");
                const char* sliderId = "##menuChickenCount";
                if (ImGui::GetActiveID() != ImGui::GetID(sliderId))
                    menuChickenCountDraft_ = ctx.menuChickenCount;
                ImGui::SetNextItemWidth(width);
                Controls::Field(imGuiUI_, ImGui::SliderInt(sliderId, &menuChickenCountDraft_, 0,
                    MenuChickenLimits::MaxCount, "%d", ImGuiSliderFlags_NoInput));
                if (ImGui::IsItemDeactivatedAfterEdit() && actions.setMenuChickenCount &&
                    menuChickenCountDraft_ != ctx.menuChickenCount)
                    actions.setMenuChickenCount(menuChickenCountDraft_);
                ImGui::EndPopup();
            }
        }
        if (ctx.focus3D) {
            ImGui::EndDisabled();
            ImGui::PopStyleVar();
        }
    }
    // ---------------- 暂停 ----------------
    else if (ctx.state == PAUSED) {
        // 标题 + 5 个按钮整块垂直居中
        const float vpH = viewport->WorkSize.y;
        const float sp  = ImGui::GetStyle().ItemSpacing.y;
        const int   nBtn = 5;
        const float titleH = UI(40.0f);
        const float gap1   = UI(28.0f);
        const float blockH = titleH + gap1 + nBtn * buttonH + (nBtn - 1) * sp;
        const float yLocal = std::max(UI(16.0f), (vpH - blockH) * 0.5f);

        DrawMenuBackdrop(ImGui::GetWindowDrawList(), viewport->WorkPos, viewport->WorkSize);
        DrawImGuiTextCentered(imGuiUI_, "已暂停", viewport->WorkPos.y + yLocal,
                              255, 255, 255, 255, 30);
        DrawTitleAccent(ImGui::GetWindowDrawList(), centerX,
                        viewport->WorkPos.y + yLocal + UI(38.0f), UI(40.0f));

        ImGui::SetCursorPosY(yLocal + titleH + gap1);
        if (bigButton("继续游戏", Controls::Finish::Champagne)) doClick([&] { actions.resumeGame(); });
        // 重新开始确认走独立页面（RESTART_CONFIRM），与「退出游戏」一致使用全局黑场转场；
        // 不再用页内 alpha 淡出，避免与设置等页面切换动画不一致。
        if (bigButton("重新开始")) doClick([&] { actions.goState(RESTART_CONFIRM); });
        if (bigButton("设置"))     doClick([&] { actions.openSettings(PAUSED); });
        if (bigButton("返回主菜单")) doClick([&] { actions.confirmExit(false); });
        if (bigButton("退出游戏")) doClick([&] { actions.confirmExit(true); });
    }
    // ---------------- 重新开始确认 ----------------
    else if (ctx.state == RESTART_CONFIRM) {
        const int choice = confirmPage("重新开始对局？", "当前进度不会保存",
                                       "返回", "重新开始");
        if (choice == 1) doClick([&] { actions.goState(PAUSED); });
        if (choice == 2) doClick([&] { actions.startMatch(); });
    }
    // ---------------- 退出确认 ----------------
    else if (ctx.state == EXIT_CONFIRM) {
        const int choice = confirmPage(ctx.exitToDesktop ? "退出游戏？" : "返回主菜单？",
                                       ctx.exitReturnState == MAIN_MENU ? "" : "当前进度不会保存",
                                       "取消", ctx.exitToDesktop ? "退出游戏" : "返回主菜单");
        if (choice == 1) doClick([&] { actions.goState(ctx.exitReturnState); });
        if (choice == 2) doClick([&] { actions.quitApp(); });
    }
    // ---------------- 设置 ----------------
    else if (ctx.state == SETTINGS) {
        const ImVec2 wp = viewport->WorkPos;
        const ImVec2 ws = viewport->WorkSize;
        const float vpH = ws.y;
        ImDrawList* dl = ImGui::GetWindowDrawList();

        DrawPageBackdrop(dl, wp, ws);
        DrawPageHeader(imGuiUI_, dl, wp, ws, nullptr, "设置", nullptr, nullptr);

        // Shared muted controls and visible focus states.
        ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4(0,0,0,.65f));
        ImGui::PushStyleColor(ImGuiCol_FrameBg,          ImVec4(0.075f, 0.105f, 0.140f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered,   ImVec4(0.105f, 0.145f, 0.190f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive,    ImVec4(0.125f, 0.170f, 0.220f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_SliderGrab,       ImVec4(0.48f, 0.64f, 0.76f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImVec4(0.66f, 0.80f, 0.90f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_CheckMark,        ImVec4(0.66f, 0.80f, 0.90f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_PopupBg,          ImVec4(0.055f, 0.075f, 0.100f, 0.98f));
        ImGui::PushStyleColor(ImGuiCol_Header,           ImVec4(.16f, .22f, .28f, 1));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered,    ImVec4(.22f, .30f, .37f, 1));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive,     ImVec4(.28f, .38f, .46f, 1));
        ImGui::PushStyleColor(ImGuiCol_Text,             ImVec4(0.86f, 0.90f, 0.94f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.12f,.15f,.19f,1));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(.20f,.28f,.35f,1));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(.26f,.36f,.44f,1));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, UI(4.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding,  UI(4.0f));

        int master  = ctx.masterVolume;
        int music   = ctx.musicVolume;
        int effects = ctx.effectsVolume;

        static int settingsSection = 0;
        const char* sections[] = { "操作与显示", "准星与瞄准线", "雷达", "音频", "键位" };
        const float navigationW = std::min(UI(1200.0f), ws.x - UI(120.0f));
        ImGui::SetCursorPos(ImVec2((ws.x - navigationW) * 0.5f, UI(104.0f)));
        ImGui::BeginChild("##settingsNavigation", ImVec2(navigationW, UI(36.0f)), false,
                          ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        if (ImGui::BeginTabBar("##settingsSections")) {
            for (int i = 0; i < 5; ++i) {
                if (Controls::Field(imGuiUI_, ImGui::BeginTabItem(sections[i]), Controls::FieldShape::Tab)) {
                    settingsSection = i;
                    if (i != 4 && ctx.input) {
                        ctx.input->CancelCapture();
                    }
                    ImGui::EndTabItem();
                }
            }
            ImGui::EndTabBar();
        }
        ImGui::EndChild();
        const float topLocal = ImGui::GetCursorPosY() + UI(12.0f);
        const float footerH = UI(86.0f);
        ImGui::SetCursorPos(ImVec2(0.0f, topLocal));
        const char* bodies[] = { "##settingsInput", "##settingsAim", "##settingsRadar", "##settingsAudio", "##settingsKeys" };
        ImGui::BeginChild(bodies[settingsSection],
                          ImVec2(ws.x, std::max(UI(200.0f), vpH - topLocal - footerH)),
                          false, ImGuiWindowFlags_NoBackground);

        const bool twoColumns = settingsSection <= 2 && ws.x >= UI(1050.0f) && ws.x / ws.y >= 1.5f;
        const float panelW = std::min(UI(twoColumns ? 1200.0f : 700.0f), ws.x - UI(120.0f));
        const float panelX = ImGui::GetWindowPos().x + (ws.x - panelW) * 0.5f;
        const float colGap = UI(20.0f);
        const float colW = twoColumns ? (panelW - colGap) * 0.5f : panelW;
        const float labelX = UI(28.0f);
        const float fieldX = UI(170.0f);
        const float fieldW = colW - fieldX - UI(26.0f);
        const float rowH   = UI(44.0f);
        const float header = UI(56.0f);

        auto rowPos = [&](float x, float y, int i) {
            return ImVec2(x + fieldX, y + header + static_cast<float>(i) * rowH);
        };
        auto rowLabel = [&](float x, float y, int i, const char* text) {
            DrawImGuiText(imGuiUI_, text, x + labelX,
                          y + header + static_cast<float>(i) * rowH + UI(8.0f),
                          186, 200, 216, 255, 15);
        };
        auto drawCard = [&](float x, float y, const char* title, const char* tag,
                            int rows, float extraH, ImU32 accent, SettingsSection section,
                            const std::function<void(float, float)>& body) -> float {
            const float h = header + static_cast<float>(rows) * rowH + extraH;
            ImDrawList* cdl = ImGui::GetWindowDrawList();
            cdl->AddRectFilled(ImVec2(x, y), ImVec2(x + colW, y + h),
                               IM_COL32(23, 27, 33, 255), UI(10.0f));
            cdl->AddRect(ImVec2(x, y), ImVec2(x + colW, y + h),
                         IM_COL32(58, 65, 74, 180), UI(10.0f), 0, UI(1.0f));
            cdl->AddRectFilled(ImVec2(x + UI(22.0f), y + UI(18.0f)),
                               ImVec2(x + UI(26.0f), y + UI(38.0f)), accent, UI(2.0f));
            DrawImGuiText(imGuiUI_, title, x + UI(34.0f), y + UI(16.0f), 236, 242, 250, 255, 19);
            if (tag && tag[0]) {
                DrawImGuiText(imGuiUI_, tag, x + UI(34.0f), y + UI(38.0f), 116, 136, 156, 220, 12);
            }
            ImGui::PushID(static_cast<int>(section));
            ImGui::SetCursorScreenPos(ImVec2(x + colW - UI(114), y + UI(15)));
            if (Controls::Button(imGuiUI_, "恢复默认", ImVec2(UI(94), UI(28))) && actions.resetSettingsSection)
                actions.resetSettingsSection(section);
            ImGui::PopID();
            body(x, y);
            return h;
        };

        const float leftX  = panelX;
        const float rightX = twoColumns ? panelX + colW + colGap : panelX;
        const float topY = ImGui::GetCursorScreenPos().y;
        float leftY = topY;
        float rightY = topY;

        if (settingsSection == 0) {
            const float displayErrExtra = ctx.displayError.empty() ? UI(10.0f) : UI(36.0f);
            leftY += drawCard(leftX, leftY, "操作与显示", nullptr, 9, displayErrExtra,
                              IM_COL32(130, 158, 180, 255), SettingsSection::InputDisplay, [&](float x, float y) {
                rowLabel(x, y, 5, "人机难度");
                ImGui::SetCursorScreenPos(rowPos(x, y, 5));
                ImGui::SetNextItemWidth(fieldW);
                const char* difficultyNames[] = { "简单", "普通", "困难", "专家" };
                if (ctx.settings) {
                    Controls::Field(imGuiUI_, ImGui::Combo("##botDifficulty", &ctx.settings->botDifficulty, difficultyNames, 4));
                }
                rowLabel(x, y, 0, "鼠标灵敏度");
                ImGui::SetCursorScreenPos(rowPos(x, y, 0));
                ImGui::SetNextItemWidth(fieldW);
                float sens = ctx.mouseSensitivity;
                if (Controls::Field(imGuiUI_, ImGui::SliderFloat("##sens", &sens, 0.1f, 3.0f, "%.1f"))) {
                    actions.setMouseSensitivity(sens);
                }

                rowLabel(x, y, 1, "帧率上限");
                ImGui::SetCursorScreenPos(rowPos(x, y, 1));
                ImGui::SetNextItemWidth(fieldW);
                int fps = ctx.targetFPS;
                if (Controls::Field(imGuiUI_, ImGui::InputInt("##fps", &fps, 1, 10))) actions.setTargetFPS(std::max(0, fps));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("设为 0 取消上限");

                rowLabel(x, y, 2, "窗口分辨率");
                ImGui::BeginDisabled(ctx.isFullscreen);
                ImGui::SetCursorScreenPos(rowPos(x, y, 2));
                ImGui::SetNextItemWidth(fieldW);
                const char* resLabels[kResolutionCount];
                for (int i = 0; i < kResolutionCount; ++i) resLabels[i] = kResolutions[i].label;
                int resIdx = std::clamp(ctx.resIdx, 0, kResolutionCount - 1);
                if (Controls::Field(imGuiUI_, ImGui::Combo("##res", &resIdx, resLabels, kResolutionCount))) {
                    actions.setResolution(kResolutions[resIdx].w, kResolutions[resIdx].h, resIdx);
                }
                ImGui::EndDisabled();

                rowLabel(x, y, 3, "渲染缩放");
                ImGui::SetCursorScreenPos(rowPos(x, y, 3));
                ImGui::SetNextItemWidth(fieldW);
                const char* scaleLabels[] = { "100%（原生）", "75%", "50%" };
                int scaleIdx = (ctx.renderScalePct >= 100) ? 0 : (ctx.renderScalePct >= 75) ? 1 : 2;
                if (Controls::Field(imGuiUI_, ImGui::Combo("##rscale", &scaleIdx, scaleLabels, 3))) {
                    actions.setRenderScale(scaleIdx == 0 ? 100 : scaleIdx == 1 ? 75 : 50);
                }

                ImGui::SetCursorScreenPos(rowPos(x, y, 4));
                bool fs = ctx.isFullscreen;
                if (Controls::Field(imGuiUI_, ImGui::Checkbox("全屏（F11）", &fs), Controls::FieldShape::Square)) actions.setFullscreen(fs);
                ImGui::SetCursorScreenPos(rowPos(x, y, 6));
                bool vsync = ctx.vsync;
                if (Controls::Field(imGuiUI_, ImGui::Checkbox("垂直同步", &vsync), Controls::FieldShape::Square) && actions.setVSync) actions.setVSync(vsync);
                ImGui::SetCursorScreenPos(rowPos(x, y, 7));
                if (ctx.settings) {
                    Controls::Field(imGuiUI_, ImGui::Checkbox("离线战术教练", &ctx.settings->singlePlayerLlm), Controls::FieldShape::Square);
                }
                if (ctx.settings) {
                    rowLabel(x, y, 8, "光影与粒子");
                    ImGui::SetCursorScreenPos(rowPos(x, y, 8));
                    ImGui::SetNextItemWidth(fieldW);
                    const char *levels[] = {"低", "中", "高"};
                    Controls::Field(
                        imGuiUI_, ImGui::Combo("##effects_quality", &ctx.settings->effectsQuality, levels, 3));
                }
                if (!ctx.displayError.empty()) {
                    DrawImGuiText(imGuiUI_, ctx.displayError.c_str(), x + UI(28), y + header + rowH * 9,
                                  242, 132, 124, 255, 14);
                }
            }) + UI(16.0f);

            if (!twoColumns) rightY = leftY;
            rightY += drawCard(rightX, rightY, "视野与瞄准", nullptr, 7, UI(10.0f),
                               IM_COL32(150, 170, 220, 255), SettingsSection::VisionScope, [&](float x, float y) {
                rowLabel(x, y, 0, "迷雾透明度");
                ImGui::SetCursorScreenPos(rowPos(x, y, 0));
                ImGui::SetNextItemWidth(fieldW);
                int fog = ctx.fogOpacityPct;
                if (Controls::Field(imGuiUI_, ImGui::SliderInt("##fogOpacity", &fog, 0, 100, "%d%%"))) {
                    actions.setFogOpacity(fog);
                }

                ImGui::SetCursorScreenPos(rowPos(x, y, 1));
                bool delayed = ctx.sniperDelayedScopeClose;
                if (Controls::Field(imGuiUI_, ImGui::Checkbox("狙击枪延迟关镜", &delayed), Controls::FieldShape::Square)) {
                    actions.setSniperDelayedScopeClose(delayed);
                }

                rowLabel(x, y, 2, "开镜灵敏度");
                ImGui::SetCursorScreenPos(rowPos(x, y, 2));
                ImGui::SetNextItemWidth(fieldW);
                float scopeSens = ctx.scopeSensitivity;
                if (Controls::Field(imGuiUI_, ImGui::SliderFloat("##scopeSens", &scopeSens, 0.5f, 2.0f, "%.2f"))) {
                    actions.setScopeSensitivity(scopeSens);
                }

                rowLabel(x, y, 3, "开镜准星粗细");
                ImGui::SetCursorScreenPos(rowPos(x, y, 3));
                ImGui::SetNextItemWidth(fieldW);
                float scopeCrossThick = ctx.scopeCrossThickness;
                if (Controls::Field(imGuiUI_, ImGui::SliderFloat("##scopeCrossThick", &scopeCrossThick, 1.0f, 6.0f, "%.1f"))) {
                    actions.setScopeCrossThickness(scopeCrossThick);
                }

                ImGui::SetCursorScreenPos(rowPos(x, y, 4));
                bool crossDyn = ctx.scopeCrossDynamic;
                if (Controls::Field(imGuiUI_, ImGui::Checkbox("移动时扩大开镜准星", &crossDyn), Controls::FieldShape::Square)) {
                    actions.setScopeCrossDynamic(crossDyn);
                }
                if (ctx.settings) {
                    ImGui::SetCursorScreenPos(rowPos(x, y, 5));
                    Controls::Field(imGuiUI_, ImGui::Checkbox("减少动作晃动", &ctx.settings->reducedShake), Controls::FieldShape::Square);
                    ImGui::SetCursorScreenPos(rowPos(x, y, 6));
                    Controls::Field(imGuiUI_, ImGui::Checkbox("暗色闪光遮罩", &ctx.settings->dimFlash), Controls::FieldShape::Square);
                }

            }) + UI(16.0f);

        } else if (settingsSection == 1) {
            leftY += drawCard(leftX, leftY, "准星", nullptr, 6, UI(10.0f),
                               IM_COL32(130, 158, 180, 255), SettingsSection::Crosshair, [&](float x, float y) {
                rowLabel(x, y, 0, "颜色");
                ImGui::SetCursorScreenPos(rowPos(x, y, 0));
                float col[4] = { ctx.crosshairR / 255.0f, ctx.crosshairG / 255.0f,
                                 ctx.crosshairB / 255.0f, ctx.crosshairA / 255.0f };
                if (ImGui::ColorEdit4("##crossColor", col,
                        ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar)) {
                    actions.setCrosshairColor(static_cast<Uint8>(col[0] * 255),
                                              static_cast<Uint8>(col[1] * 255),
                                              static_cast<Uint8>(col[2] * 255),
                                              static_cast<Uint8>(col[3] * 255));
                }

                rowLabel(x, y, 1, "粗细");
                ImGui::SetCursorScreenPos(rowPos(x, y, 1));
                ImGui::SetNextItemWidth(fieldW);
                float thick = ctx.crosshairThickness;
                if (Controls::Field(imGuiUI_, ImGui::SliderFloat("##crossThick", &thick, 0.5f, 4.0f, "%.1f"))) {
                    actions.setCrosshairThickness(thick);
                }

                rowLabel(x, y, 2, "长度");
                ImGui::SetCursorScreenPos(rowPos(x, y, 2));
                ImGui::SetNextItemWidth(fieldW);
                float len = ctx.crosshairLength;
                if (Controls::Field(imGuiUI_, ImGui::SliderFloat("##crossLen", &len, 4.0f, 30.0f, "%.0f"))) {
                    actions.setCrosshairLength(len);
                }

                rowLabel(x, y, 3, "中心间隔");
                ImGui::SetCursorScreenPos(rowPos(x, y, 3));
                ImGui::SetNextItemWidth(fieldW);
                float gap = ctx.crosshairGap;
                if (Controls::Field(imGuiUI_, ImGui::SliderFloat("##crossGap", &gap, 0.0f, 12.0f, "%.1f"))) {
                    actions.setCrosshairGap(gap);
                }

                ImGui::SetCursorScreenPos(rowPos(x, y, 4));
                bool dot = ctx.crosshairCenterDot;
                if (Controls::Field(imGuiUI_, ImGui::Checkbox("显示中心点", &dot), Controls::FieldShape::Square)) actions.setCrosshairCenterDot(dot);

                ImGui::SetCursorScreenPos(rowPos(x, y, 5));
                bool dyn = ctx.crosshairDynamic;
                if (Controls::Field(imGuiUI_, ImGui::Checkbox("移动时扩大准星", &dyn), Controls::FieldShape::Square)) actions.setCrosshairDynamic(dyn);

            }) + UI(16.0f);

            if (!twoColumns) rightY = leftY;
            rightY += drawCard(rightX, rightY, "瞄准线", nullptr, 9, UI(10.0f),
                               IM_COL32(130, 158, 180, 255), SettingsSection::AimLine, [&](float x, float y) {
                ImGui::SetCursorScreenPos(rowPos(x, y, 0));
                bool enabled = ctx.aimLine;
                if (Controls::Field(imGuiUI_, ImGui::Checkbox("显示瞄准线", &enabled), Controls::FieldShape::Square)) actions.setAimLine(enabled);

                AimLineStyle line = ctx.aimLineStyle;
                bool changed = false;
                ImGui::BeginDisabled(!enabled);
                auto colorRow = [&](int row, const char* label, const char* id, SDL_Color& color) {
                    rowLabel(x, y, row, label);
                    ImGui::SetCursorScreenPos(rowPos(x, y, row));
                    float rgb[] = {color.r / 255.0f, color.g / 255.0f, color.b / 255.0f};
                    if (ImGui::ColorEdit3(id, rgb, ImGuiColorEditFlags_NoInputs)) {
                        color.r = static_cast<Uint8>(rgb[0] * 255.0f);
                        color.g = static_cast<Uint8>(rgb[1] * 255.0f);
                        color.b = static_cast<Uint8>(rgb[2] * 255.0f);
                        changed = true;
                    }
                };
                auto widthRow = [&](int row, const char* label, const char* id, float& value, float minimum, float maximum) {
                    rowLabel(x, y, row, label);
                    ImGui::SetCursorScreenPos(rowPos(x, y, row));
                    ImGui::SetNextItemWidth(fieldW);
                    changed |= Controls::Field(imGuiUI_, ImGui::SliderFloat(id, &value, minimum, maximum, "%.1f"));
                };
                auto opacityRow = [&](int row, const char* label, const char* id, Uint8& alpha) {
                    rowLabel(x, y, row, label);
                    ImGui::SetCursorScreenPos(rowPos(x, y, row));
                    ImGui::SetNextItemWidth(fieldW);
                    int opacity = static_cast<int>(std::lround(alpha * 100.0f / 255.0f));
                    if (Controls::Field(imGuiUI_, ImGui::SliderInt(id, &opacity, 0, 100, "%d%%"))) {
                        alpha = static_cast<Uint8>(std::lround(opacity * 255.0f / 100.0f));
                        changed = true;
                    }
                };
                colorRow(1, "实线颜色", "##lineSolidColor", line.solid);
                widthRow(2, "实线粗细", "##lineSolidWidth", line.solidThickness, 0.5f, 6.0f);
                opacityRow(3, "实线不透明度", "##lineSolidAlpha", line.solid.a);
                colorRow(4, "墙后虚线颜色", "##lineHiddenColor", line.hidden);
                widthRow(5, "虚线粗细", "##lineHiddenWidth", line.hiddenThickness, 0.5f, 6.0f);
                opacityRow(6, "虚线不透明度", "##lineHiddenAlpha", line.hidden.a);
                widthRow(7, "虚线段长", "##lineDash", line.dashLength, 1.0f, 32.0f);
                widthRow(8, "虚线间隔", "##lineGap", line.gapLength, 1.0f, 32.0f);
                ImGui::EndDisabled();
                if (changed) actions.setAimLineStyle(line);
            }) + UI(16.0f);

        } else if (settingsSection == 2) {
            leftY += drawCard(leftX, leftY, "雷达", nullptr, 7, UI(10.0f),
                               IM_COL32(130, 158, 180, 255), SettingsSection::Radar, [&](float x, float y) {
                ImGui::SetCursorScreenPos(rowPos(x, y, 0));
                bool pc = ctx.radarPlayerCentered;
                if (Controls::Field(imGuiUI_, ImGui::Checkbox("玩家居中", &pc), Controls::FieldShape::Square)) actions.setRadarPlayerCentered(pc);

                ImGui::SetCursorScreenPos(rowPos(x, y, 1));
                bool rwp = ctx.radarRotateWithPlayer;
                if (Controls::Field(imGuiUI_, ImGui::Checkbox("随玩家旋转", &rwp), Controls::FieldShape::Square)) actions.setRadarRotateWithPlayer(rwp);

                ImGui::SetCursorScreenPos(rowPos(x, y, 2));
                bool blend = ctx.radarBlendBg;
                if (Controls::Field(imGuiUI_, ImGui::Checkbox("半透明雷达", &blend), Controls::FieldShape::Square)) actions.setRadarBlendBg(blend);

                rowLabel(x, y, 3, "雷达不透明度");
                ImGui::SetCursorScreenPos(rowPos(x, y, 3));
                ImGui::SetNextItemWidth(fieldW);
                int opacity = static_cast<int>(std::lround(ctx.radarBgAlpha * 100.0f / 255.0f));
                ImGui::BeginDisabled(!ctx.radarBlendBg);
                if (Controls::Field(imGuiUI_, ImGui::SliderInt("##radarAlpha", &opacity, 0, 100, "%d%%")))
                    actions.setRadarBgAlpha(static_cast<int>(std::lround(opacity * 255.0f / 100.0f)));
                ImGui::EndDisabled();

                rowLabel(x, y, 4, "雷达大小");
                ImGui::SetCursorScreenPos(rowPos(x, y, 4));
                ImGui::SetNextItemWidth(fieldW);
                int size = ctx.radarHudSize;
                if (Controls::Field(imGuiUI_, ImGui::SliderInt("##radarSize", &size, Tuning::MinRadarHudSize, Tuning::MaxRadarHudSize))) actions.setRadarHudSize(size);

                rowLabel(x, y, 5, "地图缩放");
                ImGui::SetCursorScreenPos(rowPos(x, y, 5));
                ImGui::SetNextItemWidth(fieldW);
                float zoom = ctx.radarMapZoom;
                if (Controls::Field(imGuiUI_, ImGui::SliderFloat("##radarZoom", &zoom, 1.0f, 8.0f, "%.2f"))) {
                    actions.setRadarMapZoom(zoom);
                }

                rowLabel(x, y, 6, "预览地图");
                ImGui::SetCursorScreenPos(rowPos(x, y, 6));
                ImGui::SetNextItemWidth(fieldW);
                const int safeRadarMapIdx = std::clamp(ctx.settingsRadarMapIndex, 0, kMapCatalogCount - 1);
                if (ImGui::BeginCombo("##radarPreviewMap", kMapCatalog[safeRadarMapIdx].name)) {
                    for (int index = 0; index < kMapCatalogCount; ++index) {
                        const bool selected = index == safeRadarMapIdx;
                        if (ImGui::Selectable(kMapCatalog[index].name, selected) && actions.setSettingsRadarMap)
                            actions.setSettingsRadarMap(index);
                        if (selected) ImGui::SetItemDefaultFocus();
                    }
                    ImGui::EndCombo();
                }
            }) + UI(16.0f);

        } else if (settingsSection == 4 && ctx.settings && ctx.input) {
            auto& bindings = ctx.settings->bindings;
            auto& input = *ctx.input;
            if (input.captureAction >= 0 && input.capturedInput.device != InputBinding::Device::None) {
                const InputBinding candidate = input.capturedInput;
                input.capturedInput = {};
                input.captureKey = false;
                if (candidate == InputBinding(SDL_SCANCODE_ESCAPE)) input.CancelCapture();
                else {
                    input.pendingInput = candidate;
                    input.conflictAction = bindings.Conflict(candidate, input.captureAction);
                    if (input.conflictAction >= 0) ImGui::OpenPopup("绑定冲突");
                    else {
                        bindings.keys[input.captureAction] = candidate;
                        input.CancelCapture();
                    }
                }
            }
            leftY += drawCard(leftX, leftY, "键位", nullptr, GameActionCount + (input.captureAction >= 0 ? 1 : 0), UI(10.0f),
                IM_COL32(130, 158, 180, 255), SettingsSection::Bindings, [&](float x, float y) {
                for (int i = 0; i < GameActionCount; ++i) {
                    ImGui::PushID(i);
                    rowLabel(x, y, i, ActionNames[i]);
                    ImGui::SetCursorScreenPos(rowPos(x, y, i));
                    const std::string label = input.captureAction == i ? "按键或鼠标按钮…" : bindings.keys[i].Label();
                    ImGui::BeginDisabled(input.conflictAction >= 0);
                    if (Controls::Button(imGuiUI_, label.c_str(), ImVec2(fieldW, UI(30)), Controls::Finish::Smoke, input.captureAction == i) && input.captureAction < 0) {
                        input.BeginCapture(i);
                    }
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                if (input.captureAction >= 0) {
                    rowLabel(x, y, GameActionCount, "按 Esc 取消");
                }
            });
            ImGui::SetNextWindowPos(ImVec2(wp.x + ws.x/2, wp.y + ws.y/2), ImGuiCond_Always, ImVec2(.5f,.5f));
            ImGui::SetNextWindowSize(ImVec2(UI(520), 0), ImGuiCond_Always);
            if (ImGui::BeginPopupModal("绑定冲突", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
                if (input.conflictAction >= 0 && input.captureAction >= 0) {
                    ImGui::TextWrapped("%s 已绑定到“%s”。是否与“%s”交换？", input.pendingInput.Label().c_str(),
                        ActionNames[input.conflictAction], ActionNames[input.captureAction]);
                    ImGui::Spacing();
                    if (Controls::Button(imGuiUI_, "交换绑定", ImVec2(UI(200), UI(38)), Controls::Finish::Champagne)) {
                        std::swap(bindings.keys[input.conflictAction], bindings.keys[input.captureAction]);
                        bindings.keys[input.captureAction] = input.pendingInput;
                        input.CancelCapture();
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::SameLine();
                    if (Controls::Button(imGuiUI_, "取消", ImVec2(UI(200), UI(38)))) {
                        input.CancelCapture();
                        ImGui::CloseCurrentPopup();
                    }
                } else ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
        } else {
            leftY += drawCard(leftX, leftY, "音频", nullptr, 7, UI(10.0f),
                              IM_COL32(130,158,180,255), SettingsSection::Audio, [&](float x, float y) {
                rowLabel(x, y, 0, "主音量");
                ImGui::SetCursorScreenPos(rowPos(x, y, 0));
                ImGui::SetNextItemWidth(fieldW);
                if (Controls::Field(imGuiUI_, ImGui::SliderInt("##master", &master, 0, 100))) actions.setMasterVolume(master);

                rowLabel(x, y, 1, "音乐");
                ImGui::SetCursorScreenPos(rowPos(x, y, 1));
                ImGui::SetNextItemWidth(fieldW);
                if (Controls::Field(imGuiUI_, ImGui::SliderInt("##music", &music, 0, 100))) actions.setMusicVolume(music);

                rowLabel(x, y, 2, "音效");
                ImGui::SetCursorScreenPos(rowPos(x, y, 2));
                ImGui::SetNextItemWidth(fieldW);
                if (Controls::Field(imGuiUI_, ImGui::SliderInt("##effects", &effects, 0, 100))) actions.setEffectsVolume(effects);

                const int musN = std::clamp(ctx.musicTrackCount, 0, 8);
                rowLabel(x, y, 3, "背景音乐");
                if (musN > 0) {
                    ImGui::SetCursorScreenPos(rowPos(x, y, 3));
                    ImGui::SetNextItemWidth(fieldW);
                    int idx = std::clamp(ctx.musicTrack, 0, musN - 1);
                    if (Controls::Field(imGuiUI_, ImGui::Combo("##music_track", &idx, ctx.musicTrackLabels, musN))) {
                        if (actions.setMusicTrack) actions.setMusicTrack(idx);
                    }
                }

                const int clkN = std::clamp(ctx.clickSoundCount, 0, 8);
                rowLabel(x, y, 4, "按钮音效");
                if (clkN > 0) {
                    ImGui::SetCursorScreenPos(rowPos(x, y, 4));
                    ImGui::SetNextItemWidth(fieldW);
                    int idx = std::clamp(ctx.clickSound, 0, clkN - 1);
                    if (Controls::Field(imGuiUI_, ImGui::Combo("##click_sound", &idx, ctx.clickSoundLabels, clkN))) {
                        if (actions.setClickSound) actions.setClickSound(idx);
                    }
                }

                ImGui::SetCursorScreenPos(rowPos(x, y, 5));
                if (ctx.settings) {
                    Controls::Field(imGuiUI_,
                                    ImGui::Checkbox("室内回声与隔墙音效", &ctx.settings->spatialEffects),
                                    Controls::FieldShape::Square);
                }
                ImGui::SetCursorScreenPos(rowPos(x, y, 6));
                if (Controls::Button(imGuiUI_, ctx.muted ? "恢复声音" : "静音",
                                  ImVec2(UI(180.0f), UI(32.0f)), Controls::Finish::Smoke, ctx.muted)) {
                    actions.toggleMute();
                }
            }) + UI(16.0f);

        }

        // 撑出内容高度，保证短分辨率下可滚动
        auto preview = [&](int index, float x, float& y) {
            if (!ctx.settingsPreviews[index]) return;
            const float height=colW*240.0f/640.0f;
            const ImVec2 a(x,y), b(x+colW,y+height);
            ImGui::GetWindowDrawList()->AddImage(reinterpret_cast<ImTextureID>(ctx.settingsPreviews[index]),a,b);
            y+=height+UI(16);
        };
        if (settingsSection==1) {
            preview(0,leftX,leftY);
            if (!twoColumns) rightY=std::max(leftY,rightY);
            preview(1,rightX,rightY);
        }
        if (settingsSection==2) {
            if (twoColumns) preview(2,rightX,rightY);
            else preview(2,leftX,leftY);
        }
        ImGui::SetCursorScreenPos(ImVec2(panelX, std::max(leftY, rightY)));
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
        ImGui::EndChild();

        // ---- 页脚 ----
        ImGui::SetCursorScreenPos(ImVec2(wp.x + UI(72.0f), wp.y + vpH - UI(64.0f)));
        if (Controls::Button(imGuiUI_, "返回", ImVec2(UI(150.0f), UI(42.0f)))) {
            doClick([&] { actions.goState(ctx.settingsReturnState); });
        }

        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(15);
    }

    if (ctx.state != LOADOUT) {
        loadoutPageOpen_ = false;
        loadoutConfirmExit_ = false;
    }

    if (ctx.state == MAIN_MENU && ctx.focus3D) {
        DrawFocusWheel(ctx, actions);
    } else {
        wasChickenFocus_ = false;
        lastChickenFocusObj_ = -1;
    }

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

// ============================================================================
// 俯视地图浮层
// ============================================================================

namespace {
struct MapCardGrid {
    ImVec2 origin;
    float width, height, side;
    int columns, rows;
    float gap = UI(16.f);
    float pad = UI(10.f);

    MapCardGrid(ImVec2 pos, ImVec2 size, int count)
        : columns(std::min(3, count)), rows((count + columns - 1) / columns) {
        width = std::min(UI(420.f), (size.x - UI(64.f) - (columns - 1) * gap) / columns);
        height = std::min(UI(202.f), (size.y - UI(230.f) - (rows - 1) * gap) / rows);
        side = std::min(height - pad * 2, width * .43f);
        origin = ImVec2(pos.x + (size.x - columns * width - (columns - 1) * gap) * .5f,
                        pos.y + UI(140.f));
    }
    ImVec2 position(int i) const {
        return ImVec2(origin.x + (i % columns) * (width + gap),
                      origin.y + (i / columns) * (height + gap));
    }
    ImVec2 preview(ImVec2 p) const {
        return ImVec2(p.x + pad, p.y + (height - side) * .5f);
    }
    float buttonsY() const { return origin.y + rows * height + (rows - 1) * gap + UI(24.f); }
};

void DrawMapCaption(ImGuiUI* ui, const MapCardGrid& grid, ImVec2 pos,
                    const char* title, const char* tagline, int alpha, int areas = 0) {
    const float x = pos.x + grid.side + grid.pad * 2.5f;
    const float available = pos.x + grid.width - x - grid.pad;
    const float y = pos.y + grid.height * .5f - UI(areas ? 42.f : 34.f);
    DrawImGuiText(ui, title, x, y, 236, 242, 250, alpha, 23);
    const auto line = FitHudText(ui, tagline, available, 14);
    DrawImGuiText(ui, line.c_str(), x, y + UI(33.f), 165, 192, 212, alpha, 14);
    if (areas) {
        char meta[64];
        snprintf(meta, sizeof(meta), "战术区域 %d", areas);
        DrawImGuiText(ui, meta, x, y + UI(55.f), 140, 165, 192, alpha, 14);
    }
}
} // namespace

void GameUI::DrawMapOverlay(const MenuCtx& ctx, const Actions& actions) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 wp = vp->WorkPos;
    const ImVec2 ws = vp->WorkSize;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float fade = std::clamp(ctx.mapOverlayFade, 0.0f, 1.0f);
    const bool interactive = (fade > 0.5f && !ctx.mapOverlayClosing &&
                              !ctx.mapOverlayLaunching);
    bool beamOverInteractive = false;

    if (ctx.backdropTex && ctx.backdropW > 0 && ctx.backdropH > 0) {
        const float texAspect = static_cast<float>(ctx.backdropW) / static_cast<float>(ctx.backdropH);
        const float scrAspect = ws.x / ws.y;
        ImVec2 uv0(0.0f, 0.0f), uv1(1.0f, 1.0f);
        if (texAspect > scrAspect) {
            const float frac = scrAspect / texAspect;
            uv0.x = (1.0f - frac) * 0.5f;
            uv1.x = uv0.x + frac;
        } else {
            const float frac = texAspect / scrAspect;
            uv0.y = (1.0f - frac) * 0.5f;
            uv1.y = uv0.y + frac;
        }
        dl->AddImage(reinterpret_cast<ImTextureID>(ctx.backdropTex),
                     wp, ImVec2(wp.x + ws.x, wp.y + ws.y), uv0, uv1);
    }
    dl->AddRectFilledMultiColor(
        wp, ImVec2(wp.x + ws.x, wp.y + ws.y),
        IM_COL32(5, 8, 12, 128), IM_COL32(5, 8, 12, 128),
        IM_COL32(8, 11, 15, 168), IM_COL32(8, 11, 15, 168));

    const int count = std::clamp(ctx.mapOverlayCount, 1, kMapCatalogCount);
    const MapCardGrid grid(wp, ws, count);
    const float cardW = grid.width, cardH = grid.height;
    const int a255 = static_cast<int>(fade * 255.0f);

    DrawImGuiTextCentered(imGuiUI_, ctx.mapOverlayTitle.c_str(), wp.y + UI(42.0f),
                          240, 246, 255, a255, 32);
    DrawImGuiTextCentered(imGuiUI_, ctx.mapOverlaySubtitle.c_str(), wp.y + UI(86.0f),
                          170, 196, 212, a255, 18);

    for (int i = 0; i < count; ++i) {
        const ImVec2 cp = grid.position(i);
        const ImVec2 cp2(cp.x + cardW, cp.y + cardH);
        const bool selected = (ctx.mapOverlaySelected == i);

        ImGui::SetCursorScreenPos(cp);
        ImGui::PushID(i);
        bool hovered = false;
        if (interactive) {
            // 松开时才算点击：按下后移出卡片再松开可以取消
            const bool released = ImGui::InvisibleButton("card", ImVec2(cardW, cardH));
            hovered = ImGui::IsItemHovered();
            if (released) {
                if (actions.playClick) actions.playClick();
                if (actions.selectMapChoice) actions.selectMapChoice(i);
            }
        }
        ImGui::PopID();

        const Controls::State cardState{hovered, interactive && hovered && ImGui::IsItemActive(), selected};
        Controls::Surface(imGuiUI_, dl, cp, cp2, Controls::Finish::Smoke, cardState, fade, UI(10));
        beamOverInteractive |= hovered;
        dl->AddRect(cp, cp2,
                    hovered ? IM_COL32(130, 205, 255, a255)
                    : (selected ? IM_COL32(235, 190, 85, a255)
                                : IM_COL32(255, 255, 255, static_cast<int>(30 * fade))),
                    UI(10.0f), 0,
                    hovered ? UI(3.0f) : (selected ? UI(2.5f) : UI(1.0f)));

        const float pad = grid.pad;
        const ImVec2 img0 = grid.preview(cp);
        const ImVec2 img1(img0.x + grid.side, img0.y + grid.side);
        if (ctx.mapOverlayPreviews[i]) {
            // 预览图同样跟随浮层淡入淡出；否则返回主菜单时卡片已淡出、
            // 地图缩略图仍不透明，直到浮层关闭才整块消失。
            dl->AddImage(reinterpret_cast<ImTextureID>(ctx.mapOverlayPreviews[i]),
                         img0, img1, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
                         IM_COL32(255, 255, 255, a255));
        } else {
            dl->AddRectFilled(img0, img1, IM_COL32(34, 44, 56, static_cast<int>(230 * fade)), UI(6.0f));
        }
        dl->AddRect(img0, img1, IM_COL32(255, 255, 255, static_cast<int>(30 * fade)), UI(6.0f), 0, UI(1.0f));
        if (selected && actions.setMapPreviewRect) {
            actions.setMapPreviewRect(img0.x, img0.y, img1.x, img1.y);
        }

        DrawMapCaption(imGuiUI_, grid, cp, ctx.mapOverlayNames[i].c_str(),
                       ctx.mapOverlayTaglines[i].c_str(), a255);
        if (selected) {
            dl->AddRectFilled(ImVec2(cp.x + pad, cp2.y - UI(34.0f)),
                              ImVec2(cp.x + pad + UI(58.0f), cp2.y - UI(14.0f)),
                              IM_COL32(235, 190, 85, static_cast<int>(235 * fade)), UI(4.0f));
            DrawImGuiText(imGuiUI_, "已选", cp.x + pad + UI(12.0f), cp2.y - UI(32.0f),
                          20, 24, 30, a255, 14);
        }
    }

    const float btnW = UI(180.0f), btnH = UI(42.0f);
    const float btnY = grid.buttonsY();
    if (interactive) {
        ImGui::SetCursorScreenPos(ImVec2(wp.x + ws.x * 0.5f - btnW - UI(12.0f), btnY));
        if (Controls::Button(imGuiUI_, "开始对局", ImVec2(btnW, btnH), Controls::Finish::Champagne)) {
            if (actions.playClick) actions.playClick();
            if (actions.startMatchOnChoice) actions.startMatchOnChoice(ctx.mapOverlaySelected);
        }
        beamOverInteractive |= ImGui::IsItemHovered();

        ImGui::SetCursorScreenPos(ImVec2(wp.x + ws.x * 0.5f + UI(12.0f), btnY));
        if (Controls::Button(imGuiUI_, "返回主菜单", ImVec2(btnW, btnH))) {
            if (actions.playClick) actions.playClick();
            if (actions.closeMapOverlay) actions.closeMapOverlay();
        }
        beamOverInteractive |= ImGui::IsItemHovered();
    }

    // 俯视选图页的探照灯：灯源从顶部逐帧移到屏幕正下方，光束始终跟随鼠标
    DrawMapBeam(dl, ctx.mapOverlayLightProgress, wp, ws,
                ctx.mapOverlayBeamFade, beamOverInteractive);

    if (ctx.mapOverlayLaunching) {
        const float launch = std::clamp(ctx.mapOverlayLaunchProgress, 0.0f, 1.0f);
        // 地图外的界面先快速压暗淡出，只留下当前选中的地图预览。
        dl->AddRectFilled(wp, ImVec2(wp.x + ws.x, wp.y + ws.y),
                          IM_COL32(0, 0, 0, static_cast<int>(launch * 255.0f)));
        const int idx = std::clamp(ctx.mapOverlaySelected, 0, count - 1);
        const ImVec2 cp = grid.position(idx);
        const ImVec2 img0 = grid.preview(cp);
        const ImVec2 img1(img0.x + grid.side, img0.y + grid.side);
        if (ctx.mapOverlayPreviews[idx]) {
            dl->AddImage(reinterpret_cast<ImTextureID>(ctx.mapOverlayPreviews[idx]), img0, img1);
        } else {
            dl->AddRectFilled(img0, img1, IM_COL32(28, 38, 50, 255), UI(6.0f));
        }
        if (actions.setMapPreviewRect) {
            actions.setMapPreviewRect(img0.x, img0.y, img1.x, img1.y);
        }
        return;
    }

    if (interactive) {
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) && ctx.mapOverlaySelected > 0) {
            if (actions.selectMapChoice) actions.selectMapChoice(ctx.mapOverlaySelected - 1);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) && ctx.mapOverlaySelected + 1 < count) {
            if (actions.selectMapChoice) actions.selectMapChoice(ctx.mapOverlaySelected + 1);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow) && ctx.mapOverlaySelected - grid.columns >= 0) {
            if (actions.selectMapChoice) actions.selectMapChoice(ctx.mapOverlaySelected - grid.columns);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow) && ctx.mapOverlaySelected + grid.columns < count) {
            if (actions.selectMapChoice) actions.selectMapChoice(ctx.mapOverlaySelected + grid.columns);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
            if (actions.startMatchOnChoice) actions.startMatchOnChoice(ctx.mapOverlaySelected);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            if (actions.closeMapOverlay) actions.closeMapOverlay();
        }
    }
}

// ============================================================================
// 主菜单 3D 聚焦 + 双层扇形定制轮盘（小鸡）
// ============================================================================

void GameUI::ResetChickenWheel() {
    wasChickenFocus_ = false;
    lastChickenFocusObj_ = -1;
    chickenWheel_.ResetOnOpen(false);
}

void GameUI::DrawFocusWheel(const MenuCtx& ctx, const Actions& actions) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 wp = vp->WorkPos;
    const ImVec2 ws = vp->WorkSize;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float p = std::clamp(ctx.focusProgress, 0.0f, 1.0f);
    const float open = p * p * (3.0f - 2.0f * p);
    const float contentAlpha = std::clamp((open - 0.35f) / 0.65f, 0.0f, 1.0f);

    if (!wasChickenFocus_ || lastChickenFocusObj_ != ctx.focusObject) {
        chickenWheel_.ResetOnOpen(ImGui::IsMouseDown(ImGuiMouseButton_Left));
        wasChickenFocus_ = true;
        lastChickenFocusObj_ = ctx.focusObject;
    }

    // 左半屏留给 3D 聚焦模型，只压暗右侧轮盘区域
    if (ctx.backdropTex && ctx.backdropW > 0 && ctx.backdropH > 0) {
        const float texAspect = static_cast<float>(ctx.backdropW) / static_cast<float>(ctx.backdropH);
        const float scrAspect = ws.x / ws.y;
        ImVec2 uv0(0.0f, 0.0f), uv1(1.0f, 1.0f);
        if (texAspect > scrAspect) {
            const float frac = scrAspect / texAspect;
            uv0.x = (1.0f - frac) * 0.5f;
            uv1.x = uv0.x + frac;
        } else {
            const float frac = texAspect / scrAspect;
            uv0.y = (1.0f - frac) * 0.5f;
            uv1.y = uv0.y + frac;
        }
        dl->AddImage(reinterpret_cast<ImTextureID>(ctx.backdropTex),
                     wp, ImVec2(wp.x + ws.x, wp.y + ws.y), uv0, uv1,
                     IM_COL32(255, 255, 255,
                              static_cast<int>(std::clamp(open, 0.0f, 1.0f) * 255.0f)));
    }
    dl->AddRectFilled(ImVec2(wp.x + ws.x * 0.48f, wp.y),
                      ImVec2(wp.x + ws.x, wp.y + ws.y),
                      IM_COL32(4, 7, 10, static_cast<int>(156.0f * open)));

    // 左侧标题（简洁单行胶囊）
    const char* kind = ctx.focusChicken ? "小鸡定制" : (ctx.focusObject == 0 ? "T 角色定制" : "CT 角色定制");
    dl->AddRectFilled(ImVec2(wp.x + UI(40.0f), wp.y + UI(32.0f)),
                      ImVec2(wp.x + UI(210.0f), wp.y + UI(76.0f)),
                      IM_COL32(8, 12, 18, static_cast<int>(165.0f * open)), UI(8.0f));
    DrawImGuiText(imGuiUI_, kind, wp.x + UI(56.0f), wp.y + UI(42.0f), 246, 222, 162, 255, 24);

    // 轮盘圆心置于右半屏中央，半径随可用短边自适应
    const float maxAvailW = ws.x * 0.46f;
    const float maxAvailH = ws.y * 0.80f;
    const float targetOuter = std::clamp(std::min(maxAvailW, maxAvailH) * 0.46f, UI(145.0f), UI(270.0f));
    const float outerR = targetOuter * (0.32f + 0.68f * open);
    const float innerR = outerR * RadialWheel::kDefaultInnerRatio;
    const ImVec2 center(wp.x + ws.x * 0.69f, wp.y + ws.y * 0.50f);

    // 小鸡一级固定顺序：0=配饰(Menu3D cat=2), 1=姿势(Menu3D cat=1), 2=颜色(Menu3D cat=0)
    static constexpr int kChickenOrderToRealCat[3] = { 2, 1, 0 };
    static constexpr const char* kChickenLvl1Names[3] = { "配饰", "姿势", "颜色" };
    static const ImU32 kChickenSwatchColors[7] = {
        IM_COL32(240, 158, 31, 255),  // 原色
        IM_COL32(237, 237, 230, 255), // 白羽
        IM_COL32(158, 107, 61, 255),  // 棕羽
        IM_COL32(56, 56, 64, 255),    // 黑羽
        IM_COL32(87, 138, 230, 255),  // 蓝羽
        IM_COL32(102, 194, 97, 255),  // 绿羽
        IM_COL32(224, 64, 56, 255),   // 红羽
    };

    std::vector<RadialWheel::SectorItem> items;
    if (chickenWheel_.level == 0) {
        for (int s = 0; s < 3; ++s) {
            const int realCat = kChickenOrderToRealCat[s];
            const int sel = std::clamp(ctx.focusSelected[realCat], 0,
                                       std::max(0, ctx.focusOptionCounts[realCat] - 1));
            const char* curOpt = (realCat < ctx.focusCategoryCount &&
                                  sel < ctx.focusOptionCounts[realCat] &&
                                  ctx.focusOptions[realCat][sel])
                               ? ctx.focusOptions[realCat][sel] : "";
            RadialWheel::SectorItem it;
            it.id = std::string("chicken_cat_") + std::to_string(s);
            it.label = kChickenLvl1Names[s];
            it.subLabel = curOpt;
            it.enabled = true;
            if (realCat == 0 && sel >= 0 && sel < 7) {
                it.hasSwatch = true;
                it.swatchColor = kChickenSwatchColors[sel];
            }
            items.push_back(std::move(it));
        }
    } else {
        const int orderIdx = std::clamp(chickenWheel_.activeCategory, 0, 2);
        const int realCat = kChickenOrderToRealCat[orderIdx];
        const int optCount = std::clamp(ctx.focusOptionCounts[realCat], 0, 8);
        const int curSel = ctx.focusSelected[realCat];
        for (int opt = 0; opt < optCount; ++opt) {
            const char* optName = ctx.focusOptions[realCat][opt] ? ctx.focusOptions[realCat][opt] : "";
            RadialWheel::SectorItem it;
            it.id = std::string("chicken_opt_") + std::to_string(realCat) + "_" + std::to_string(opt);
            it.label = optName;
            it.selected = (curSel == opt);
            it.subLabel = it.selected ? "已应用" : "";
            it.enabled = true;
            if (realCat == 0 && opt >= 0 && opt < 7) {
                it.hasSwatch = true;
                it.swatchColor = kChickenSwatchColors[opt];
            }
            items.push_back(std::move(it));
        }
    }

    RadialWheel::Layout layout;
    layout.centerX = center.x;
    layout.centerY = center.y;
    layout.innerRadius = innerR;
    layout.outerRadius = outerR;
    layout.sectorCount = static_cast<int>(items.size());
    layout.gapHalfAngle = (layout.sectorCount >= 7) ? 0.016f : 0.024f;

    std::vector<bool> enabledVec(items.size(), true);
    RadialWheel::Action act;
    if (contentAlpha > 0.25f) {
        const RadialWheel::InputSnapshot snap =
            RadialWheel::CollectImGuiInput(ctx.windowFocused, false);
        act = chickenWheel_.Step(layout, snap, enabledVec);
        if (act.type == RadialWheel::Action::Type::EnterCategory) {
            if (actions.playClick) actions.playClick();
            chickenWheel_.EnterSecondLevel(act.sector);
        } else if (act.type == RadialWheel::Action::Type::SelectItem) {
            const int orderIdx = std::clamp(chickenWheel_.activeCategory, 0, 2);
            const int realCat = kChickenOrderToRealCat[orderIdx];
            if (actions.playClick) actions.playClick();
            if (actions.focus3DSelect) actions.focus3DSelect(realCat, act.sector);
            // 小鸡二级确认后停在当前类别，便于连续对比
        } else if (act.type == RadialWheel::Action::Type::Back) {
            if (actions.playClick) actions.playClick();
            chickenWheel_.BackToFirstLevel();
        } else if (act.type == RadialWheel::Action::Type::Close) {
            if (actions.playClick) actions.playClick();
            if (actions.close3DFocus) actions.close3DFocus();
        }
    }

    // 悬停预览文字（中心圆盘显示）
    RadialWheel::DrawStyle style;
    style.ui = imGuiUI_;
    style.opacity = contentAlpha;
    style.hoveredSector = act.hoveredSector;
    style.hoveredCenter = act.hoveredCenter;
    style.pressedSector = (chickenWheel_.pressedButton == 1 && chickenWheel_.pressedLevel == chickenWheel_.level)
                        ? chickenWheel_.pressedSector : -1;
    style.pressedCenter = (chickenWheel_.pressedButton == 1 && chickenWheel_.pressedLevel == chickenWheel_.level &&
                           chickenWheel_.pressedRegion == RadialWheel::HitRegion::Center);
    style.kbIndex = chickenWheel_.kbIndex;
    style.centerIsBack = (chickenWheel_.level == 1);

    const int highlightIdx = (act.hoveredSector >= 0) ? act.hoveredSector : chickenWheel_.kbIndex;
    if (act.hoveredCenter) {
        style.centerTitle = (chickenWheel_.level == 1) ? "返回上一级" : "退出聚焦";
        style.centerSubtitle = "点击或按 Esc";
    } else if (highlightIdx >= 0 && highlightIdx < static_cast<int>(items.size())) {
        style.centerTitle = items[highlightIdx].label;
        style.centerSubtitle = items[highlightIdx].selected ? "当前已应用" : items[highlightIdx].subLabel;
    } else if (chickenWheel_.level == 1) {
        const int orderIdx = std::clamp(chickenWheel_.activeCategory, 0, 2);
        style.centerTitle = kChickenLvl1Names[orderIdx];
        style.centerSubtitle = "点中心返回";
    } else {
        style.centerTitle = "小鸡外观";
        style.centerSubtitle = "点击中心关闭";
    }

    RadialWheel::DrawWheel(dl, layout, items, style);

    // 底部返回按钮（辅助可见控件）
    if (open > 0.80f) {
        const float closeW = UI(130.0f), closeH = UI(38.0f);
        ImGui::SetCursorScreenPos(ImVec2(wp.x + ws.x - closeW - UI(28.0f),
                                         wp.y + ws.y - closeH - UI(28.0f)));
        if (Controls::Button(imGuiUI_, chickenWheel_.level == 1 ? "返回类别" : "返回大厅",
                             ImVec2(closeW, closeH))) {
            if (actions.playClick) actions.playClick();
            if (chickenWheel_.level == 1) chickenWheel_.BackToFirstLevel();
            else if (actions.close3DFocus) actions.close3DFocus();
        }
    }
}

// ============================================================================
// 大厅“武器配装”页
// ============================================================================

#include "OperatorPanel.inc"

void GameUI::DrawLoadoutBody(const Actions& actions, ImVec2 origin, ImVec2 size) {
    if (loadoutTab_ == 2) {DrawOperatorBody(actions,origin,size);return;}
    auto& activeLoadout = loadoutEditT_ ? loadoutDraft_.t : loadoutDraft_.ct;
    const float colGap  = UI(18.0f);
    const float candW   = std::clamp(size.x * 0.34f, UI(270.0f), UI(420.0f));
    const float slotAreaW = std::max(UI(360.0f), size.x - candW - colGap);

    auto drawWeaponIcon = [&](ImDrawList* idl, const char* iconPath, const ImVec2& box0,
                              const ImVec2& box1, bool dimmed, bool held = false) {
        SDL_Texture* tex = (weaponIconCache_ && iconPath && iconPath[0])
                         ? weaponIconCache_->GetBuy(iconPath) : nullptr;
        if(weaponIconCache_ && imGuiUI_ && iconPath) {
            const auto key=std::string(loadoutEditT_?"t/":"ct/")+iconPath;
            auto entry=loadoutArt_.find(key);
            if(entry!=loadoutArt_.end())
                if(auto* skin=weaponIconCache_->skins.get(imGuiUI_->renderer,entry->second,held))tex=skin;
        }
        const float bw = box1.x - box0.x;
        const float bh = box1.y - box0.y;
        if (tex) {
            int tw = 0, th = 0;
            if (SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th) == 0 && tw > 0 && th > 0) {
                // The original dagger points up. New paired sprites both point right.
                const bool rotate = held && th > tw;
                if (rotate) std::swap(tw, th);
                const float fit = std::min(bw / static_cast<float>(tw), bh / static_cast<float>(th));
                const ImVec2 sz(tw * fit, th * fit);
                const ImVec2 p0(box0.x + (bw - sz.x) * 0.5f, box0.y + (bh - sz.y) * 0.5f);
                if (rotate) {
                    idl->AddImageQuad(reinterpret_cast<ImTextureID>(tex),p0,{p0.x+sz.x,p0.y},
                        {p0.x+sz.x,p0.y+sz.y},{p0.x,p0.y+sz.y},{0,1},{0,0},{1,0},{1,1});
                    return;
                }
                idl->AddImage(reinterpret_cast<ImTextureID>(tex), p0,
                              ImVec2(p0.x + sz.x, p0.y + sz.y), ImVec2(0, 0), ImVec2(1, 1),
                              IM_COL32(255, 255, 255, dimmed ? 140 : 240));
                return;
            }
        }
        const ImU32 oc = dimmed ? IM_COL32(115, 125, 138, 120) : IM_COL32(170, 185, 200, 175);
        idl->AddRect(box0, box1, oc, UI(3.0f), 0, UI(1.0f));
        idl->AddLine(ImVec2(box0.x + bw * 0.16f, box0.y + bh * 0.72f),
                     ImVec2(box0.x + bw * 0.84f, box0.y + bh * 0.28f), oc, UI(1.5f));
    };

    if (loadoutTab_ == 1) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float gap = UI(10);
        const float previewW = std::min(UI(780), size.x * .41f);
        const float gridX = origin.x + previewW + colGap;
        constexpr int columns = 3;
        constexpr int rows = (Knives::count + columns - 1) / columns;
        const float cardW = (size.x - previewW - colGap - (columns - 1) * gap) / columns;
        const float cardH = (size.y - (rows - 1) * gap) / rows;
        const ImU32 gold = IM_COL32(236,194,121,255);
        const ImU32 white = IM_COL32(232,236,242,255);
        const ImU32 muted = IM_COL32(164,180,195,255);
        auto label = [&](const char* text, float x, float y, int fontSize, ImU32 ink) {
            ImGui::PushFont(imGuiUI_ ? imGuiUI_->GetFont(fontSize) : nullptr);
            const ImVec2 sz = ImGui::CalcTextSize(text);
            dl->AddText({x - sz.x*.5f, y - sz.y*.5f}, ink, text);
            ImGui::PopFont();
        };
        for (int i = 0; i < Knives::count; ++i) {
            const auto& model = Knives::Get(i);
            const ImVec2 p(gridX + (i % columns) * (cardW + gap), origin.y + (i / columns) * (cardH + gap));
            const ImVec2 q(p.x + cardW, p.y + cardH);
            ImGui::SetCursorScreenPos(p);
            ImGui::PushID(i);
            if (ImGui::InvisibleButton("##knife", {cardW,cardH}, ImGuiButtonFlags_EnableNav)) {
                activeLoadout.knife = i;
                loadoutNotice_.clear();
                if (actions.previewKnife) actions.previewKnife(i,false);
            }
            const bool selected = i == activeLoadout.knife;
            const bool hover = ImGui::IsItemHovered();
            dl->AddRectFilled(p,q,selected ? IM_COL32(56,48,37,251) : hover ?
                IM_COL32(41,54,65,250) : IM_COL32(24,31,40,244), UI(5));
            dl->AddRect(p,q,selected ? gold : hover ? muted : IM_COL32(78,94,110,110), UI(5));
            if (selected) ImGui::RenderCheckMark(dl, {q.x-UI(26),p.y+UI(10)}, gold, UI(14));
            drawWeaponIcon(dl,model.Icon().c_str(),{p.x+UI(30),p.y+UI(10)},
                           {q.x-UI(30),q.y-UI(33)},false);
            label(model.name, p.x+cardW*.5f, q.y-UI(18), 19, selected ? gold : white);
            ImGui::RenderNavCursor(ImRect(p,q), ImGui::GetItemID());
            ImGui::PopID();
        }

        const auto& model = Knives::Get(activeLoadout.knife);
        const float cx = origin.x + previewW*.5f;
        const float y = origin.y;
        const ImVec2 end(origin.x+previewW, y+size.y);
        dl->AddRectFilledMultiColor(origin,end,IM_COL32(35,44,53,251),IM_COL32(27,34,41,251),
                                    IM_COL32(15,20,27,251),IM_COL32(19,24,31,251));
        label(model.name, cx, y+size.y*.085f, 34, white);
        label(model.profile, cx, y+size.y*.147f, 19, gold);
        drawWeaponIcon(dl,model.Icon().c_str(),{origin.x+UI(32),y+size.y*.205f},
                       {end.x-UI(32),y+size.y*.45f},false);
        label("HUD 侧视",cx,y+size.y*.49f,17,muted);
        dl->AddLine({origin.x+UI(38),y+size.y*.55f},{end.x-UI(38),y+size.y*.55f},IM_COL32(155,175,190,45));
        drawWeaponIcon(dl,model.Held().c_str(),{origin.x+UI(44),y+size.y*.59f},
                       {end.x-UI(44),y+size.y*.715f},false,true);
        label("手持俯视",cx,y+size.y*.76f,17,muted);
        for (int action = 0; action < 2; ++action) {
            const float width = std::min(UI(175),previewW*.4f);
            ImGui::SetCursorScreenPos({cx + (action ? UI(6) : -width - UI(6)),y + size.y*.823f});
            if (Controls::Button(imGuiUI_,action ? "试听挥刀" : "试听切刀",{width,UI(42)},Controls::Finish::Steel)
                && actions.previewKnife) actions.previewKnife(activeLoadout.knife,action != 0);
        }
        label("刀型不影响伤害",cx,y+size.y*.952f,17,muted);
        return;
    }

    struct DragPayload {
        bool                   fromCandidate;
        bool                   isTerrorist;
        WeaponDB::LoadoutGroup group;
        int                    slotIdx;
        WeaponId               weapon;
    };

    // 左区：15 个槽位
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.055f, 0.070f, 0.090f, 0.78f));
    ImGui::BeginChild("##loadoutSlots", ImVec2(slotAreaW, size.y), true);
    {
        ImDrawList* sdl = ImGui::GetWindowDrawList();
        const float innerW = ImGui::GetContentRegionAvail().x;
        const float cardGap = UI(8.0f);

        auto renderGroup = [&](const char* title, const char* sub,
                               WeaponDB::LoadoutGroup group, int count, int cols) {
            ImGui::PushID(static_cast<int>(group));
            const ImVec2 hdrPos = ImGui::GetCursorScreenPos();
            DrawImGuiText(imGuiUI_, title, hdrPos.x, hdrPos.y, 232, 238, 246, 255, 17);
            if (sub && sub[0]) {
                DrawImGuiText(imGuiUI_, sub, hdrPos.x + UI(128.0f), hdrPos.y + UI(2.0f),
                              152, 178, 202, 235, 13);
            }
            ImGui::Dummy(ImVec2(innerW, UI(26.0f)));

            const float cardW = (innerW - cardGap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
            const float cardH = UI(86.0f);

            for (int i = 0; i < count; ++i) {
                ImGui::PushID(i);
                WeaponId wid = WeaponId::None;
                if (group == WeaponDB::LoadoutGroup::StartingPistol) wid = activeLoadout.starting;
                else if (group == WeaponDB::LoadoutGroup::Pistol)    wid = activeLoadout.pistols[i];
                else if (group == WeaponDB::LoadoutGroup::Midtier)   wid = activeLoadout.midtier[i];
                else                                                 wid = activeLoadout.rifles[i];

                const WeaponDef& def = WeaponDB::Get(wid);
                const bool selected = (loadoutSelGroup_ == group && loadoutSelSlot_ == i);

                const bool clicked = ImGui::InvisibleButton("##slot", ImVec2(cardW, cardH));
                const bool hovered = ImGui::IsItemHovered();
                const ImVec2 p0 = ImGui::GetItemRectMin();
                const ImVec2 p1 = ImGui::GetItemRectMax();

                const Controls::State st{ hovered, hovered && ImGui::IsItemActive(), selected, false };
                Controls::Surface(imGuiUI_, sdl, p0, p1, Controls::Finish::Smoke, st, 0.90f, UI(6.0f));
                if (selected) {
                    sdl->AddRect(p0, p1, Palette::U32(Palette::Accent()), UI(6.0f), 0, UI(2.0f));
                }

                // 拖放源（槽位本身可拖到同组另一槽互换）
                if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
                    const DragPayload payload{ false, loadoutEditT_, group, i, wid };
                    ImGui::SetDragDropPayload("PE_LOADOUT_ITEM", &payload, sizeof(payload));
                    ImGui::Text("%s ($%d)", def.name, def.price);
                    ImGui::EndDragDropSource();
                }

                // 拖放目标
                if (ImGui::BeginDragDropTarget()) {
                    if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("PE_LOADOUT_ITEM",
                            ImGuiDragDropFlags_AcceptBeforeDelivery)) {
                        if (pl->DataSize == sizeof(DragPayload)) {
                            const auto* dp = static_cast<const DragPayload*>(pl->Data);
                            bool willSwap = false;
                            std::string err;
                            if (dp->isTerrorist != loadoutEditT_) {
                                err = "请放入同阵营的槽位";
                            } else {
                                err = WeaponDB::ValidateLoadoutAssignment(
                                    activeLoadout, loadoutEditT_, group, i, dp->weapon, willSwap);
                            }
                            if (!err.empty()) {
                                ImGui::SetTooltip("%s", err.c_str());
                                if (pl->IsDelivery()) {
                                    loadoutNotice_ = err;
                                    loadoutNoticeErr_ = true;
                                }
                            } else if (pl->IsDelivery()) {
                                if (!dp->fromCandidate && dp->group == group) {
                                    WeaponDB::SwapLoadoutSlots(activeLoadout, group, dp->slotIdx, i);
                                } else {
                                    WeaponDB::ApplyLoadoutSlotChoice(activeLoadout, loadoutEditT_, group, i, dp->weapon);
                                }
                                loadoutSelGroup_ = group;
                                loadoutSelSlot_  = i;
                                loadoutNotice_.clear();
                                loadoutNoticeErr_ = false;
                                if (actions.playClick) actions.playClick();
                            }
                        }
                    }
                    ImGui::EndDragDropTarget();
                }

                if (clicked) {
                    if (actions.playClick) actions.playClick();
                    loadoutSelGroup_ = group;
                    loadoutSelSlot_  = i;
                    loadoutNotice_.clear();
                }

                // 图标 + 名称 + 价格 + 槽位序号
                char tag[16];
                std::snprintf(tag, sizeof(tag), "#%d", i + 1);
                drawWeaponIcon(sdl, def.iconPath,
                               ImVec2(p0.x + UI(10.0f), p0.y + UI(8.0f)),
                               ImVec2(p1.x - UI(10.0f), p1.y - UI(30.0f)), false);
                DrawImGuiText(imGuiUI_, tag, p0.x + UI(8.0f), p0.y + UI(6.0f), 140, 162, 184, 220, 12);

                ImFont* f14 = imGuiUI_ ? imGuiUI_->GetFont(14) : ImGui::GetFont();
                if (!f14) f14 = ImGui::GetFont();
                const std::string priceStr = "$" + std::to_string(def.price);
                const float pw = f14->CalcTextSizeA(UI(13), FLT_MAX, 0.0f, priceStr.c_str()).x;
                const std::string fitName = FitHudText(imGuiUI_, def.name, cardW - pw - UI(22.0f), 14);
                DrawImGuiText(imGuiUI_, fitName.c_str(), p0.x + UI(8.0f), p1.y - UI(24.0f), 228, 236, 244, 255, 14);
                DrawImGuiText(imGuiUI_, priceStr.c_str(), p1.x - UI(8.0f) - pw, p1.y - UI(23.0f), 224, 188, 108, 255, 13);

                ImGui::PopID();
                if (i + 1 < count) ImGui::SameLine(0.0f, cardGap);
            }
            ImGui::Dummy(ImVec2(0.0f, UI(8.0f)));
            ImGui::PopID();
        };

        const int cols5 = (slotAreaW < UI(620.0f)) ? 3 : 5;
        renderGroup("起始手枪", nullptr, WeaponDB::LoadoutGroup::StartingPistol, 1, cols5);
        renderGroup("手枪", nullptr, WeaponDB::LoadoutGroup::Pistol, 4, std::min(4, cols5));
        renderGroup("中型武器", nullptr, WeaponDB::LoadoutGroup::Midtier, 5, cols5);
        renderGroup("步枪", nullptr, WeaponDB::LoadoutGroup::Rifle, 5, cols5);
    }
    ImGui::EndChild();

    // 右区：当前选中槽位候选武器（独立滚动）
    ImGui::SetCursorScreenPos(ImVec2(origin.x + slotAreaW + colGap, origin.y));
    ImGui::BeginChild("##loadoutCandidates", ImVec2(candW, size.y), true);
    {
        ImDrawList* cdl = ImGui::GetWindowDrawList();
        const float availW = ImGui::GetContentRegionAvail().x;
        const char* grpName = (loadoutSelGroup_ == WeaponDB::LoadoutGroup::StartingPistol) ? "起始手枪"
                            : (loadoutSelGroup_ == WeaponDB::LoadoutGroup::Pistol)         ? "手枪"
                            : (loadoutSelGroup_ == WeaponDB::LoadoutGroup::Midtier)        ? "中型武器"
                                                                                           : "步枪/狙击枪";
        char titleBuf[64];
        std::snprintf(titleBuf, sizeof(titleBuf), "%s  ·  第 %d 格", grpName, loadoutSelSlot_ + 1);
        const ImVec2 tPos = ImGui::GetCursorScreenPos();
        DrawImGuiText(imGuiUI_, titleBuf, tPos.x, tPos.y, 240, 214, 150, 255, 17);
        // 顶部紧凑图例（用色块替代大段文字）
        const float lgY = tPos.y + UI(26.0f);
        cdl->AddRectFilled(ImVec2(tPos.x, lgY + UI(3.0f)), ImVec2(tPos.x + UI(10.0f), lgY + UI(13.0f)),
                           IM_COL32(236, 184, 78, 255), UI(2.0f));
        DrawImGuiText(imGuiUI_, "当前", tPos.x + UI(15.0f), lgY, 224, 198, 134, 240, 12);
        cdl->AddRectFilled(ImVec2(tPos.x + UI(56.0f), lgY + UI(3.0f)), ImVec2(tPos.x + UI(66.0f), lgY + UI(13.0f)),
                           IM_COL32(84, 212, 132, 255), UI(2.0f));
        DrawImGuiText(imGuiUI_, "已装配", tPos.x + UI(71.0f), lgY, 146, 226, 174, 240, 12);
        cdl->AddRect(ImVec2(tPos.x + UI(124.0f), lgY + UI(3.0f)), ImVec2(tPos.x + UI(134.0f), lgY + UI(13.0f)),
                     IM_COL32(100, 114, 130, 200), UI(2.0f), 0, UI(1.0f));
        DrawImGuiText(imGuiUI_, "未装配", tPos.x + UI(139.0f), lgY, 136, 152, 170, 220, 12);

        ImGui::Dummy(ImVec2(availW, UI(48.0f)));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, UI(6.0f)));

        const std::vector<WeaponId> cands = WeaponDB::LoadoutCandidatesForGroup(loadoutEditT_, loadoutSelGroup_);
        for (size_t idx = 0; idx < cands.size(); ++idx) {
            const WeaponId wid = cands[idx];
            const WeaponDef& def = WeaponDB::Get(wid);
            ImGui::PushID(static_cast<int>(wid));

            WeaponDB::LoadoutGroup eqGroup{};
            int eqSlot = -1;
            const bool equipped = WeaponDB::FindWeaponInLoadout(activeLoadout, wid, eqGroup, eqSlot);
            const bool inThisSlot = equipped && eqGroup == loadoutSelGroup_ && eqSlot == loadoutSelSlot_;

            const float rowH = UI(66.0f);
            const bool clicked = ImGui::InvisibleButton("##cand", ImVec2(availW, rowH));
            const bool hovered = ImGui::IsItemHovered();
            const ImVec2 p0 = ImGui::GetItemRectMin();
            const ImVec2 p1 = ImGui::GetItemRectMax();

            // 强视觉区分：当前槽位（暖金高亮）/ 已装配其它槽（翠绿高亮）/ 未装配（暗灰降暗）
            const float rad = UI(7.0f);
            if (inThisSlot) {
                cdl->AddRectFilled(p0, p1, hovered ? IM_COL32(62, 52, 28, 242) : IM_COL32(50, 42, 22, 236), rad);
                cdl->AddRect(p0, p1, IM_COL32(238, 186, 82, 255), rad, 0, UI(2.0f));
                cdl->AddRectFilled(ImVec2(p0.x + UI(2.0f), p0.y + UI(8.0f)),
                                   ImVec2(p0.x + UI(6.0f), p1.y - UI(8.0f)),
                                   IM_COL32(242, 194, 88, 255), UI(2.0f));
            } else if (equipped) {
                cdl->AddRectFilled(p0, p1, hovered ? IM_COL32(28, 56, 44, 240) : IM_COL32(21, 44, 34, 228), rad);
                cdl->AddRect(p0, p1, hovered ? IM_COL32(110, 232, 156, 245) : IM_COL32(78, 198, 124, 210), rad, 0, UI(1.5f));
                cdl->AddRectFilled(ImVec2(p0.x + UI(2.0f), p0.y + UI(8.0f)),
                                   ImVec2(p0.x + UI(6.0f), p1.y - UI(8.0f)),
                                   IM_COL32(84, 214, 134, 255), UI(2.0f));
            } else {
                cdl->AddRectFilled(p0, p1, hovered ? IM_COL32(30, 36, 46, 225) : IM_COL32(17, 21, 27, 195), rad);
                cdl->AddRect(p0, p1, hovered ? IM_COL32(138, 164, 192, 210) : IM_COL32(52, 62, 74, 135), rad, 0, UI(1.0f));
            }

            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
                const DragPayload payload{ true, loadoutEditT_, loadoutSelGroup_, -1, wid };
                ImGui::SetDragDropPayload("PE_LOADOUT_ITEM", &payload, sizeof(payload));
                ImGui::Text("%s ($%d)", def.name, def.price);
                ImGui::EndDragDropSource();
            }

            // 未装配时图标降暗，已装配或悬停时全亮
            drawWeaponIcon(cdl, def.iconPath,
                           ImVec2(p0.x + UI(12.0f), p0.y + UI(9.0f)),
                           ImVec2(p0.x + UI(94.0f), p1.y - UI(9.0f)), !equipped && !hovered);

            const Uint8 nr = inThisSlot ? 250 : (equipped ? 236 : (hovered ? 228 : 156));
            const Uint8 ng = inThisSlot ? 220 : (equipped ? 246 : (hovered ? 236 : 168));
            const Uint8 nb = inThisSlot ? 142 : (equipped ? 240 : (hovered ? 244 : 182));
            DrawImGuiText(imGuiUI_, def.name, p0.x + UI(106.0f), p0.y + UI(13.0f), nr, ng, nb, 255, 16);

            char priceBuf[24];
            std::snprintf(priceBuf, sizeof(priceBuf), "$%d", def.price);
            DrawImGuiText(imGuiUI_, priceBuf, p0.x + UI(106.0f), p0.y + UI(37.0f),
                          equipped || hovered ? 224 : 146,
                          equipped || hovered ? 188 : 134,
                          equipped || hovered ? 108 : 96, 235, 13);

            // 右侧直观可视化状态图标：对勾圆章（当前/已装配）vs 极简加号圆框（未装配）
            const ImVec2 badgeCenter(p1.x - UI(26.0f), (p0.y + p1.y) * 0.5f);
            if (inThisSlot) {
                const float r = UI(12.0f);
                cdl->AddCircleFilled(badgeCenter, r, IM_COL32(236, 184, 78, 255), 20);
                cdl->AddLine(ImVec2(badgeCenter.x - UI(5.0f), badgeCenter.y),
                             ImVec2(badgeCenter.x - UI(1.0f), badgeCenter.y + UI(4.0f)),
                             IM_COL32(24, 20, 12, 255), UI(2.2f));
                cdl->AddLine(ImVec2(badgeCenter.x - UI(1.0f), badgeCenter.y + UI(4.0f)),
                             ImVec2(badgeCenter.x + UI(5.5f), badgeCenter.y - UI(4.0f)),
                             IM_COL32(24, 20, 12, 255), UI(2.2f));
            } else if (equipped) {
                char slotBadge[16];
                std::snprintf(slotBadge, sizeof(slotBadge), "#%d", eqSlot + 1);
                const ImVec2 pill0(p1.x - UI(56.0f), badgeCenter.y - UI(12.0f));
                const ImVec2 pill1(p1.x - UI(12.0f), badgeCenter.y + UI(12.0f));
                cdl->AddRectFilled(pill0, pill1, IM_COL32(34, 96, 62, 240), UI(12.0f));
                cdl->AddRect(pill0, pill1, IM_COL32(94, 224, 144, 230), UI(12.0f), 0, UI(1.2f));
                // 左侧小对勾 + 右侧槽位号
                const ImVec2 ck(pill0.x + UI(11.0f), badgeCenter.y);
                cdl->AddLine(ImVec2(ck.x - UI(3.5f), ck.y),
                             ImVec2(ck.x - UI(0.8f), ck.y + UI(3.0f)),
                             IM_COL32(150, 248, 184, 255), UI(1.8f));
                cdl->AddLine(ImVec2(ck.x - UI(0.8f), ck.y + UI(3.0f)),
                             ImVec2(ck.x + UI(4.2f), ck.y - UI(3.2f)),
                             IM_COL32(150, 248, 184, 255), UI(1.8f));
                DrawImGuiText(imGuiUI_, slotBadge, pill0.x + UI(21.0f), badgeCenter.y - UI(7.0f),
                              224, 250, 234, 255, 12);
            } else {
                const float r = UI(11.0f);
                const ImU32 c = hovered ? IM_COL32(182, 208, 236, 230) : IM_COL32(84, 98, 114, 145);
                cdl->AddCircle(badgeCenter, r, c, 20, UI(1.2f));
                cdl->AddLine(ImVec2(badgeCenter.x - UI(4.5f), badgeCenter.y),
                             ImVec2(badgeCenter.x + UI(4.5f), badgeCenter.y), c, UI(1.5f));
                cdl->AddLine(ImVec2(badgeCenter.x, badgeCenter.y - UI(4.5f)),
                             ImVec2(badgeCenter.x, badgeCenter.y + UI(4.5f)), c, UI(1.5f));
            }

            if (clicked) {
                if (actions.playClick) actions.playClick();
                if (!inThisSlot) {
                    if (WeaponDB::ApplyLoadoutSlotChoice(activeLoadout, loadoutEditT_,
                                                         loadoutSelGroup_, loadoutSelSlot_, wid)) {
                        loadoutNotice_.clear();
                        loadoutNoticeErr_ = false;
                    }
                }
            }

            ImGui::PopID();
            ImGui::Dummy(ImVec2(0.0f, UI(4.0f)));
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    // ---- 键盘槽位导航 ----
    if (!loadoutConfirmExit_) {
        auto groupSlotsCount = [](WeaponDB::LoadoutGroup g) -> int {
            if (g == WeaponDB::LoadoutGroup::StartingPistol) return 1;
            if (g == WeaponDB::LoadoutGroup::Pistol) return 4;
            return 5;
        };
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false)) {
            if (loadoutSelSlot_ > 0) --loadoutSelSlot_;
        } else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, false)) {
            if (loadoutSelSlot_ + 1 < groupSlotsCount(loadoutSelGroup_)) ++loadoutSelSlot_;
        } else if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, false)) {
            int g = static_cast<int>(loadoutSelGroup_);
            if (g > 0) {
                loadoutSelGroup_ = static_cast<WeaponDB::LoadoutGroup>(g - 1);
                loadoutSelSlot_ = std::min(loadoutSelSlot_, groupSlotsCount(loadoutSelGroup_) - 1);
            }
        } else if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, false)) {
            int g = static_cast<int>(loadoutSelGroup_);
            if (g < 3) {
                loadoutSelGroup_ = static_cast<WeaponDB::LoadoutGroup>(g + 1);
                loadoutSelSlot_ = std::min(loadoutSelSlot_, groupSlotsCount(loadoutSelGroup_) - 1);
            }
        }
    }
}

void GameUI::DrawLoadout(const MenuCtx& ctx, const Actions& actions) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 wp = vp->WorkPos;
    const ImVec2 ws = vp->WorkSize;
    ImGui::SetNextWindowPos(wp);
    ImGui::SetNextWindowSize(ws);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::Begin("LoadoutRoot", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                 ImGuiWindowFlags_NoBringToFrontOnFocus);

    if (!loadoutPageOpen_) {
        loadoutDraft_       = WeaponDB::SanitizeMatchLoadouts(ctx.loadouts);
        loadoutBaseline_    = loadoutDraft_;
        loadoutEditT_       = false;
        loadoutTab_         = 0;
        operatorAction_ = 0;
        operatorStart_ = ImGui::GetTime();
        loadoutSelGroup_    = WeaponDB::LoadoutGroup::StartingPistol;
        loadoutSelSlot_     = 0;
        loadoutNotice_.clear();
        loadoutNoticeErr_   = false;
        loadoutConfirmExit_ = false;
        loadoutPageOpen_    = true;
        if(weaponIconCache_)weaponIconCache_->skins.clear();
        loadoutArt_.clear();
    }
    if(studioOpen && imGuiUI_){
        if(!studio)studio=std::make_shared<Skin::Studio>((loadoutEditT_?loadoutDraft_.t:loadoutDraft_.ct).knife,loadoutEditT_);
        bool equip=false;
        int model=0;
        studioOpen=!studio->draw(*imGuiUI_,loadoutEditT_,model,equip);
        if(!studioOpen){
            loadoutArt_.clear();
            if(weaponIconCache_)weaponIconCache_->skins.clear();
        }
        if(equip && model) {
            (loadoutEditT_?loadoutDraft_.t:loadoutDraft_.ct).knife=model;
            (loadoutEditT_?loadoutBaseline_.t:loadoutBaseline_.ct).knife=model;
            if(actions.saveLoadouts)actions.saveLoadouts(loadoutBaseline_);
            loadoutTab_=1;
        }
        ImGui::End();ImGui::PopStyleColor();ImGui::PopStyleVar(2);
        return;
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (ctx.backdropTex && ctx.backdropW > 0 && ctx.backdropH > 0) {
        const float texAspect = static_cast<float>(ctx.backdropW) / static_cast<float>(ctx.backdropH);
        const float scrAspect = ws.x / std::max(1.0f, ws.y);
        ImVec2 uv0(0.0f, 0.0f), uv1(1.0f, 1.0f);
        if (texAspect > scrAspect) {
            const float frac = scrAspect / texAspect;
            uv0.x = (1.0f - frac) * 0.5f;
            uv1.x = uv0.x + frac;
        } else {
            const float frac = texAspect / scrAspect;
            uv0.y = (1.0f - frac) * 0.5f;
            uv1.y = uv0.y + frac;
        }
        dl->AddImage(reinterpret_cast<ImTextureID>(ctx.backdropTex),
                     wp, ImVec2(wp.x + ws.x, wp.y + ws.y), uv0, uv1);
        dl->AddRectFilledMultiColor(
            wp, ImVec2(wp.x + ws.x, wp.y + ws.y),
            IM_COL32(6, 10, 14, 212), IM_COL32(6, 10, 14, 212),
            IM_COL32(10, 14, 20, 234), IM_COL32(10, 14, 20, 234));
    } else {
        DrawMenuBackdrop(dl, wp, ws);
    }

    DrawPageHeader(imGuiUI_, dl, wp, ws, nullptr, "战前配装", nullptr, nullptr);

    if(loadoutArt_.empty()){
        for(bool side:{false,true}){
            std::string prefix=side?"t/":"ct/";
            for(int i=1;i<Knives::count+int(WeaponId::Negev)-1;i++){
                int k=i<Knives::count?i:0;
                auto w=k?WeaponId::Knife:WeaponId(i-Knives::count+2);
                auto skin=Skin::read(Skin::location(Skin::slotPath(side,w,k))).art;
                if(skin && skin->weapon==w && skin->knife==k){
                    loadoutArt_[prefix+skin->path(false)]=skin;
                    if(k)loadoutArt_[prefix+skin->path(true)]=skin;
                }
            }
        }
        loadoutArt_["loaded"]={};
    }
    const bool hasUnsaved = (loadoutDraft_ != loadoutBaseline_);
    WeaponDB::TeamLoadout& activeLoadout = loadoutEditT_ ? loadoutDraft_.t : loadoutDraft_.ct;

    // ---- 顶部阵营切换 ----
    const float marginX = std::max(UI(44.0f), ws.x * 0.045f);
    const float contentW = ws.x - marginX * 2.0f;
    const float topBarY = wp.y + UI(106.0f);
    {
        const float tabW = UI(210.0f);
        const float tabH = UI(40.0f);
        ImGui::SetCursorScreenPos(ImVec2(wp.x + marginX, topBarY));
        if (Controls::Button(imGuiUI_, "CT  反恐精英", ImVec2(tabW, tabH),
                             !loadoutEditT_ ? Controls::Finish::Champagne : Controls::Finish::Smoke,
                             !loadoutEditT_)) {
            if (actions.playClick) actions.playClick();
            loadoutEditT_ = false;
            loadoutNotice_.clear();
        }
        ImGui::SetCursorScreenPos(ImVec2(wp.x + marginX + tabW + UI(12.0f), topBarY));
        if (Controls::Button(imGuiUI_, "T  恐怖分子", ImVec2(tabW, tabH),
                             loadoutEditT_ ? Controls::Finish::Champagne : Controls::Finish::Smoke,
                             loadoutEditT_)) {
            if (actions.playClick) actions.playClick();
            loadoutEditT_ = true;
            loadoutNotice_.clear();
        }

        const char* category[] = {"枪械", "近战武器", "角色"};
        for (int tab = 0; tab < 3; ++tab) {
            const bool active = loadoutTab_ == tab;
            ImGui::SetCursorScreenPos({wp.x + marginX + UI(477 + 144*tab), topBarY});
            if (Controls::Button(imGuiUI_, category[tab], {UI(132),tabH},
                                 active ? Controls::Finish::Steel : Controls::Finish::Smoke, active)) {
                loadoutTab_ = tab;
                operatorStart_=ImGui::GetTime();
                if (actions.playClick) actions.playClick();
            }
        }
        ImGui::SetCursorScreenPos({wp.x+marginX+UI(909),topBarY});
        if(Controls::Button(imGuiUI_,"皮肤工坊",{UI(132),tabH},Controls::Finish::Champagne))
        {
            if(studio && loadoutTab_==1)studio->focusKnife(activeLoadout.knife,loadoutEditT_);
            studioOpen=true;
        }
        if (hasUnsaved && contentW >= UI(1160)) {
            DrawImGuiTextRight(imGuiUI_, "未保存",
                               wp.x + marginX + contentW, topBarY + UI(10.0f),
                               244, 204, 118, 255, 15);
        }
    }

    // ---- 主体两区：左/中 15 槽位，右 候选区（底部操作栏恒定可见）----
    const float bodyTop = topBarY + UI(54.0f);
    const float footerH = UI(84.0f);
    const float bodyH   = std::max(UI(260.0f), (wp.y + ws.y - footerH) - bodyTop);
    DrawLoadoutBody(actions, {wp.x + marginX, bodyTop}, {contentW,bodyH});

    // ---- 底部始终可见的操作区 ----
    const float footerY = wp.y + ws.y - UI(64.0f);
    ImGui::SetCursorScreenPos(ImVec2(wp.x + marginX, footerY));
    if (Controls::Button(imGuiUI_, "重置当前阵营", ImVec2(UI(180.0f), UI(42.0f)))) {
        if (actions.playClick) actions.playClick();
        activeLoadout = WeaponDB::DefaultTeamLoadout(loadoutEditT_);
        loadoutNotice_ = loadoutEditT_ ? "已恢复 T 默认配装（未保存）" : "已恢复 CT 默认配装（未保存）";
        loadoutNoticeErr_ = false;
    }

    if (!loadoutNotice_.empty()) {
        DrawImGuiText(imGuiUI_, loadoutNotice_.c_str(),
                      wp.x + marginX + UI(198.0f), footerY + UI(12.0f),
                      loadoutNoticeErr_ ? 240 : 155,
                      loadoutNoticeErr_ ? 120 : 215,
                      loadoutNoticeErr_ ? 112 : 168, 255, 14);
    }

    const float saveW = UI(150.0f);
    const float backW = UI(130.0f);
    ImGui::SetCursorScreenPos(ImVec2(wp.x + marginX + contentW - saveW - backW - UI(12.0f), footerY));
    if (Controls::Button(imGuiUI_, "保存", ImVec2(saveW, UI(42.0f)), Controls::Finish::Champagne)) {
        if (actions.playClick) actions.playClick();
        loadoutDraft_ = WeaponDB::SanitizeMatchLoadouts(loadoutDraft_);
        if (actions.saveLoadouts) actions.saveLoadouts(loadoutDraft_);
        loadoutBaseline_ = loadoutDraft_;
        loadoutPageOpen_ = false;
        if (actions.goState) actions.goState(MAIN_MENU);
    }

    auto tryReturn = [&]() {
        if (loadoutDraft_ != loadoutBaseline_) {
            loadoutConfirmExit_ = true;
            ImGui::OpenPopup("配装未保存");
        } else {
            loadoutPageOpen_ = false;
            if (actions.goState) actions.goState(MAIN_MENU);
        }
    };

    ImGui::SetCursorScreenPos(ImVec2(wp.x + marginX + contentW - backW, footerY));
    if (Controls::Button(imGuiUI_, "返回", ImVec2(backW, UI(42.0f)))) {
        if (actions.playClick) actions.playClick();
        tryReturn();
    }

    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !loadoutConfirmExit_) {
        tryReturn();
    }

    ImGui::SetNextWindowPos(ImVec2(wp.x + ws.x * 0.5f, wp.y + ws.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(UI(480.0f), 0.0f), ImGuiCond_Always);
    if (ImGui::BeginPopupModal("配装未保存", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
        ImGui::TextWrapped("返回前保存配装改动吗？");
        ImGui::Spacing();
        if (Controls::Button(imGuiUI_, "保存并返回", ImVec2(UI(148.0f), UI(38.0f)), Controls::Finish::Champagne)) {
            if (actions.playClick) actions.playClick();
            loadoutDraft_ = WeaponDB::SanitizeMatchLoadouts(loadoutDraft_);
            if (actions.saveLoadouts) actions.saveLoadouts(loadoutDraft_);
            loadoutBaseline_ = loadoutDraft_;
            loadoutConfirmExit_ = false;
            loadoutPageOpen_ = false;
            ImGui::CloseCurrentPopup();
            if (actions.goState) actions.goState(MAIN_MENU);
        }
        ImGui::SameLine();
        if (Controls::Button(imGuiUI_, "放弃更改", ImVec2(UI(132.0f), UI(38.0f)), Controls::Finish::Danger)) {
            if (actions.playClick) actions.playClick();
            loadoutConfirmExit_ = false;
            loadoutPageOpen_ = false;
            ImGui::CloseCurrentPopup();
            if (actions.goState) actions.goState(MAIN_MENU);
        }
        ImGui::SameLine();
        if (Controls::Button(imGuiUI_, "继续编辑", ImVec2(UI(132.0f), UI(38.0f)))) {
            if (actions.playClick) actions.playClick();
            loadoutConfirmExit_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    } else {
        loadoutConfirmExit_ = false;
    }

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

// ============================================================================
// 买枪菜单
// ============================================================================

void GameUI::DrawMapSelect(const MapSelectCtx& ctx, const Actions& actions) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::Begin("MapSelectRoot", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                 ImGuiWindowFlags_NoBringToFrontOnFocus);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = viewport->WorkPos;
    const ImVec2 ws = viewport->WorkSize;
    const float vpW = ws.x;
    const float centerX = wp.x + vpW * 0.5f;

    // ---------- 背景：上下渐变 + 底部微光 ----------
    dl->AddRectFilledMultiColor(
        wp, ImVec2(wp.x + ws.x, wp.y + ws.y),
        IM_COL32(10, 14, 20, 255), IM_COL32(10, 14, 20, 255),
        IM_COL32(26, 37, 50, 255), IM_COL32(26, 37, 50, 255));
    // 顶部装饰光带
    dl->AddRectFilledMultiColor(
        ImVec2(wp.x, wp.y), ImVec2(wp.x + ws.x, wp.y + 4.0f),
        IM_COL32(230, 185, 80, 200), IM_COL32(230, 185, 80, 200),
        IM_COL32(230, 185, 80, 0), IM_COL32(230, 185, 80, 0));

    // ---------- 标题 ----------
    DrawImGuiTextCentered(imGuiUI_, "选择地图", wp.y + UI(42.0f), 240, 246, 255, 255, 32);
    DrawImGuiTextCentered(imGuiUI_, ctx.shortMatch ? "短时赛 · 抢 5" : "标准爆破 · 抢 13", wp.y + UI(88.0f),
                          150, 178, 200, 255, 18);
    dl->AddRectFilled(ImVec2(centerX - UI(70.0f), wp.y + UI(120.0f)),
                      ImVec2(centerX + UI(70.0f), wp.y + UI(123.0f)),
                      IM_COL32(230, 185, 80, 220), 1.5f);

    // ---------- 地图卡片 ----------
    const MapCardGrid grid(wp, ws, kMapCatalogCount);
    const float cardW = grid.width, cardH = grid.height;

    for (int i = 0; i < kMapCatalogCount; ++i) {
        const MapEntry& m = kMapCatalog[i];
        const ImVec2 cp = grid.position(i);
        const ImVec2 cp2(cp.x + cardW, cp.y + cardH);
        const bool selected = (ctx.selected == i);

        // 交互层：整张卡片一个隐形按钮，避免图像/文字抢焦点
        ImGui::SetCursorScreenPos(cp);
        ImGui::PushID(i);
        const bool released = ImGui::InvisibleButton("card", ImVec2(cardW, cardH));
        const bool hovered = ImGui::IsItemHovered();
        if (released) {
            if (actions.playClick) actions.playClick();
            if (actions.selectMap) actions.selectMap(i);
        }
        ImGui::PopID();

        Controls::Surface(imGuiUI_, dl, cp, cp2, Controls::Finish::Smoke, Controls::ItemState(selected), 1.f, UI(10));
        // 预览图
        const float pad = grid.pad;
        const ImVec2 img0 = grid.preview(cp);
        const ImVec2 img1(img0.x + grid.side, img0.y + grid.side);
        if (ctx.previewTex[i]) {
            dl->AddImage(reinterpret_cast<ImTextureID>(ctx.previewTex[i]), img0, img1);
        } else {
            dl->AddRectFilled(img0, img1, IM_COL32(34, 44, 56, 255), 6.0f);
        }
        if (selected && actions.setMapPreviewRect) {
            actions.setMapPreviewRect(img0.x, img0.y, img1.x, img1.y);
        }
        // 预览图暗角 + 描边
        dl->AddRect(img0, img1, IM_COL32(255, 255, 255, 28), 6.0f, 0, 1.0f);

        DrawMapCaption(imGuiUI_, grid, cp, m.name, m.tagline, 255, m.areas);

        // 选中标识
        if (selected) {
            dl->AddRect(cp, cp2, IM_COL32(235, 190, 85, 255), 10.0f, 0, 3.0f);
            dl->AddRectFilled(ImVec2(cp.x + pad, cp2.y - UI(34.0f)),
                              ImVec2(cp.x + pad + UI(58.0f), cp2.y - UI(14.0f)),
                              IM_COL32(235, 190, 85, 235), 4.0f);
            DrawImGuiText(imGuiUI_, "已选", cp.x + pad + UI(12.0f), cp2.y - UI(32.0f),
                          20, 24, 30, 255, 14);
        } else if (hovered) {
            dl->AddRect(cp, cp2, IM_COL32(190, 210, 230, 160), 10.0f, 0, 1.5f);
        } else {
            dl->AddRect(cp, cp2, IM_COL32(255, 255, 255, 26), 10.0f, 0, 1.0f);
        }
    }

    // ---------- 底部操作区 ----------
    const float btnY = grid.buttonsY();
    const float btnW = UI(190.0f);
    const float btnH = UI(44.0f);

    ImGui::SetCursorScreenPos(ImVec2(centerX - btnW - UI(14.0f), btnY));
    if (Controls::Button(imGuiUI_, "开始对局", ImVec2(btnW, btnH), Controls::Finish::Champagne)) {
        if (actions.playClick) actions.playClick();
        if (actions.startMatchOnMap) actions.startMatchOnMap(ctx.selected);
    }

    ImGui::SetCursorScreenPos(ImVec2(centerX + UI(14.0f), btnY));
    if (Controls::Button(imGuiUI_, "返回上一级", ImVec2(btnW, btnH))) {
        if (actions.playClick) actions.playClick();
        if (actions.goState) actions.goState(OFFLINE_HUB);
    }

    // ---------- 键盘操作 ----------
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) && ctx.selected > 0) {
        if (actions.selectMap) actions.selectMap(ctx.selected - 1);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) && ctx.selected < kMapCatalogCount - 1) {
        if (actions.selectMap) actions.selectMap(ctx.selected + 1);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow) && ctx.selected - grid.columns >= 0) {
        if (actions.selectMap) actions.selectMap(ctx.selected - grid.columns);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow) && ctx.selected + grid.columns < kMapCatalogCount) {
        if (actions.selectMap) actions.selectMap(ctx.selected + grid.columns);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
        if (actions.startMatchOnMap) actions.startMatchOnMap(ctx.selected);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        if (actions.goState) actions.goState(OFFLINE_HUB);
    }

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

void GameUI::DrawHistory(const HistoryCtx& ctx, const Actions& actions) {
    const int count = ctx.records ? static_cast<int>(ctx.records->size()) : 0;
    if (historyDetailIndex_ >= count) historyDetailIndex_ = -1;
    if (ctx.backRequested || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        if (historyDetailIndex_ >= 0) historyDetailIndex_ = -1;
        else if (actions.goState) actions.goState(MAIN_MENU);
    }

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::Begin("HistoryRoot", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                 ImGuiWindowFlags_NoBringToFrontOnFocus);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = viewport->WorkPos;
    const ImVec2 ws = viewport->WorkSize;
    const float vpH = ws.y;

    DrawPageBackdrop(dl, wp, ws);

    if (historyDetailIndex_ >= 0) {
        DrawHistoryDetail((*ctx.records)[historyDetailIndex_], actions);
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
        return;
    }

    int wins = 0, kills = 0, deaths = 0;
    if (ctx.records) {
        for (const MatchRecord& r : *ctx.records) {
            if (r.result == "win") ++wins;
            kills  += r.kills;
            deaths += r.deaths;
        }
    }
    const float winRate = (count > 0) ? (100.0f * static_cast<float>(wins) / static_cast<float>(count)) : 0.0f;
    const float kd = (deaths > 0) ? (static_cast<float>(kills) / static_cast<float>(deaths))
                                  : static_cast<float>(kills);

    DrawPageHeader(imGuiUI_, dl, wp, ws, nullptr, "比赛记录", nullptr, nullptr);

    const float panelW = std::min(UI(1000.0f), ws.x - UI(120.0f));
    const float panelX = wp.x + (ws.x - panelW) * 0.5f;
    float y = wp.y + UI(114.0f);

    // ---- 统计卡 ----
    {
        const float gap = UI(16.0f);
        const float chipW = (panelW - gap * 3.0f) / 4.0f;
        char v0[32], v1[32], v2[32], v3[32];
        snprintf(v0, sizeof(v0), "%d", count);
        snprintf(v1, sizeof(v1), "%d", wins);
        snprintf(v2, sizeof(v2), "%.0f%%", winRate);
        snprintf(v3, sizeof(v3), "%.2f", kd);
        DrawStatChip(imGuiUI_, dl, panelX, y, chipW, UI(72.0f), v0, "总场次", Palette::U32(Palette::Accent()));
        DrawStatChip(imGuiUI_, dl, panelX + chipW + gap, y, chipW, UI(72.0f), v1, "胜场", Palette::U32(Palette::Ally()));
        DrawStatChip(imGuiUI_, dl, panelX + (chipW + gap) * 2.0f, y, chipW, UI(72.0f), v2, "胜率", Palette::U32(Palette::Accent()));
        DrawStatChip(imGuiUI_, dl, panelX + (chipW + gap) * 3.0f, y, chipW, UI(72.0f), v3, "平均 K / D", IM_COL32(120, 170, 220, 255));
        y += UI(72.0f) + UI(18.0f);
    }

    {
        const auto& b = ctx.best;
        char best[120];
        snprintf(best,sizeof(best),"单场最高    短时赛 %d 杀    标准赛 %d 杀    伤害 %d",b.shortKills,b.longKills,b.bestDamage);
        DrawImGuiText(imGuiUI_,best,panelX,y+UI(4),192,211,229,255,15);
        const auto dmBest = "死斗最高连杀  " + std::to_string(b.deathmatchStreak);
        y += UI(26);
        DrawImGuiText(imGuiUI_,dmBest.c_str(),panelX,y+UI(4),255,204,104,255,15);
        const float span = UI(108);
        const bool stacked = panelW < UI(800);
        if (stacked) y += UI(30);
        float bx = stacked ? panelX : panelX+panelW-span*3;
        for (auto badge : {std::pair<const char*,bool>{"首次拆包",b.defuse},
                           {"孤身逆转",b.clutch},{"精准反弹",b.lineup}}) {
            const bool earned = badge.second;
            dl->AddRectFilled({bx,y},{bx+span-UI(6),y+UI(26)},
                earned?IM_COL32(78,63,35,244):IM_COL32(34,46,58,235),UI(5));
            dl->AddCircleFilled({bx+UI(13),y+UI(13)},UI(4),
                earned?IM_COL32(255,203,95,255):IM_COL32(96,119,141,255));
            DrawImGuiText(imGuiUI_,badge.first,bx+UI(24),y+UI(4),earned?255:141,earned?219:162,earned?139:184,255,15);
            bx += span;
        }
        y += UI(38);
    }
    // ---- 列表 ----
    const float listH = std::max(UI(200.0f), (wp.y + vpH - UI(86.0f)) - y);
    ImGui::SetCursorScreenPos(ImVec2(panelX, y));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.047f, 0.063f, 0.082f, 0.94f));
    ImGui::BeginChild("##historyList", ImVec2(panelW, listH), false, ImGuiWindowFlags_AlwaysVerticalScrollbar);
    dl = ImGui::GetWindowDrawList();

    const float listW = ImGui::GetContentRegionAvail().x;
    const float rowH = UI(56.0f);
    const float colX[8] = {
        UI(18), listW * .22f, listW * .35f, listW * .47f,
        listW * .57f, listW * .67f, listW * .75f, listW * .84f
    };

    if (count == 0) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        DrawImGuiText(imGuiUI_, "还没有对局记录", p.x + panelW * 0.5f - UI(76.0f),
                      p.y + UI(120.0f), 150, 170, 190, 255, 20);
        ImGui::Dummy(ImVec2(listW, UI(220.0f)));
    } else {
        // 表头
        {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            dl->AddRectFilled(ImVec2(p.x, p.y), ImVec2(p.x + listW, p.y + UI(36.0f)),
                              IM_COL32(9, 14, 20, 220));
            dl->AddLine(ImVec2(p.x, p.y + UI(36.0f)), ImVec2(p.x + listW, p.y + UI(36.0f)),
                        IM_COL32(58, 76, 94, 140));
            const char* heads[8] = { "时间", "模式", "地图", "比分", "K / D", "回合", "时长", "结果" };
            for (int c = 0; c < 8; ++c) {
                DrawImGuiText(imGuiUI_, heads[c], p.x + colX[c], p.y + UI(10.0f),
                              118, 138, 158, 255, 12);
            }
            ImGui::Dummy(ImVec2(listW, UI(36.0f)));
        }

        // 最新在上
        for (int i = count - 1; i >= 0; --i) {
            const MatchRecord& r = (*ctx.records)[static_cast<size_t>(i)];
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const bool win  = (r.result == "win");
            const bool lose = (r.result == "lose");
            const ImU32 accent = win ? Palette::U32(Palette::Ally())
                              : lose ? Palette::U32(Palette::Danger())
                                     : IM_COL32(120, 138, 156, 255);

            ImGui::PushID(i);
            if (ImGui::InvisibleButton("##record", ImVec2(listW, rowH))) {
                if (actions.playClick) actions.playClick();
                historyDetailIndex_ = i;
            }
            const bool hovered = ImGui::IsItemHovered();
            ImGui::PopID();
            if (hovered || (i % 2) == 0)
                dl->AddRectFilled(p, ImVec2(p.x + listW, p.y + rowH),
                                  hovered ? IM_COL32(104, 145, 184, 36) : IM_COL32(255, 255, 255, 6));
            dl->AddRectFilled(ImVec2(p.x, p.y + UI(12.0f)),
                              ImVec2(p.x + UI(3.0f), p.y + rowH - UI(12.0f)), accent);
            dl->AddLine(ImVec2(p.x, p.y + rowH), ImVec2(p.x + listW, p.y + rowH),
                        IM_COL32(60, 78, 96, 90));

            DrawImGuiText(imGuiUI_, r.time.c_str(), p.x + colX[0], p.y + UI(18.0f),
                          150, 168, 186, 255, 14);
            DrawImGuiText(imGuiUI_, MatchHistory::ModeLabel(r.modeId), p.x + colX[1], p.y + UI(16.0f),
                          214, 224, 236, 255, 15);
            DrawImGuiText(imGuiUI_, MatchHistory::MapLabel(r.mapId), p.x + colX[2], p.y + UI(16.0f),
                          168, 186, 204, 255, 15);

            char score[32];
            snprintf(score, sizeof(score), "%d : %d", r.scoreT, r.scoreCT);
            DrawImGuiText(imGuiUI_, score, p.x + colX[3], p.y + UI(16.0f),
                          win ? 150 : (lose ? 210 : 180),
                          win ? 210 : (lose ? 110 : 180),
                          win ? 160 : (lose ? 110 : 180), 255, 16);

            char kdText[32];
            snprintf(kdText, sizeof(kdText), "%d / %d", r.kills, r.deaths);
            DrawImGuiText(imGuiUI_, kdText, p.x + colX[4], p.y + UI(16.0f),
                          200, 210, 222, 255, 15);

            char rounds[16];
            snprintf(rounds, sizeof(rounds), "%d", r.rounds);
            DrawImGuiText(imGuiUI_, rounds, p.x + colX[5], p.y + UI(16.0f),
                          168, 186, 204, 255, 15);

            char dur[16];
            snprintf(dur, sizeof(dur), "%02d:%02d", r.durationSec / 60, r.durationSec % 60);
            DrawImGuiText(imGuiUI_, dur, p.x + colX[6], p.y + UI(16.0f),
                          150, 168, 186, 255, 15);

            // 结果胶囊
            {
                const char* label = r.abandoned ? "离开" : MatchHistory::ResultLabel(r.result);
                const float pillW = UI(56.0f), pillH = UI(26.0f);
                const ImVec2 a(p.x + colX[7], p.y + UI(15.0f));
                dl->AddRectFilled(a, ImVec2(a.x + pillW, a.y + pillH),
                                  IM_COL32(win ? 46 : lose ? 60 : 40,
                                           win ? 74 : lose ? 30 : 44,
                                           win ? 52 : lose ? 30 : 52, 160), UI(13.0f));
                dl->AddRect(a, ImVec2(a.x + pillW, a.y + pillH), accent, UI(13.0f), 0, UI(1.0f));
                DrawImGuiText(imGuiUI_, label, a.x + UI(14.0f), a.y + UI(5.0f),
                              win ? 170 : lose ? 240 : 190,
                              win ? 230 : lose ? 140 : 190,
                              win ? 180 : lose ? 140 : 190, 255, 13);
            }

            const float arrowX = p.x + listW - UI(18);
            const float arrowY = p.y + rowH * .5f;
            dl->AddPolyline(std::array<ImVec2, 3>{ImVec2(arrowX - UI(4), arrowY - UI(5)),
                ImVec2(arrowX + UI(1), arrowY), ImVec2(arrowX - UI(4), arrowY + UI(5))}.data(),
                3, hovered ? IM_COL32(230, 240, 250, 255) : IM_COL32(112, 134, 155, 220), 0, UI(1.6f));
        }
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();

    // ---- 页脚 ----
    ImGui::SetCursorScreenPos(ImVec2(wp.x + UI(72.0f), wp.y + vpH - UI(64.0f)));
    if (Controls::Button(imGuiUI_, "返回主菜单", ImVec2(UI(160.0f), UI(42.0f)))) {
        if (actions.playClick) actions.playClick();
        if (actions.goState) actions.goState(MAIN_MENU);
    }

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

void GameUI::DrawHistoryDetail(const MatchRecord& record, const Actions& actions) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 wp = viewport->WorkPos;
    const ImVec2 ws = viewport->WorkSize;
    auto* dl = ImGui::GetWindowDrawList();
    const bool deathMatch = record.modeId == "dm";
    const auto team = static_cast<Team>(record.playerTeam);
    const auto winner = static_cast<Team>(record.winner);
    const char* result = record.abandoned ? "提前离开" : MatchHistory::ResultLabel(record.result);
    const ImU32 resultColor = record.result == "win" ? Palette::U32(Palette::Ally()) :
        record.result == "lose" ? Palette::U32(Palette::Danger()) : IM_COL32(141, 158, 177, 255);
    const std::string subtitle = std::string(MatchHistory::MapLabel(record.mapId)) + "  ·  " +
        MatchHistory::ModeLabel(record.modeId) + "  ·  " + record.time;
    const float width = std::min(UI(1160), ws.x - UI(144));
    const float x = wp.x + (ws.x - width) * .5f;
    DrawPageHeader(imGuiUI_, dl, ImVec2(x - UI(72), wp.y), ImVec2(width + UI(144), ws.y),
                   nullptr, "对局详情", subtitle.c_str(), nullptr);
    const float gap = UI(12);
    const float chipW = (width - gap * 3) / 4;
    float y = wp.y + UI(124);
    char score[40], personal[32], rounds[24], duration[24];
    snprintf(score, sizeof(score), "%d  :  %d", record.scoreT, record.scoreCT);
    snprintf(personal, sizeof(personal), "%d / %d", record.kills, record.deaths);
    snprintf(rounds, sizeof(rounds), "%d", record.rounds);
    snprintf(duration, sizeof(duration), "%02d:%02d", record.durationSec / 60, record.durationSec % 60);
    const ImU32 neutral = IM_COL32(110, 155, 195, 255);
    DrawStatChip(imGuiUI_, dl, x, y, chipW, UI(72), deathMatch ? result : score,
                 deathMatch ? "对局结果" : "T  /  CT", resultColor);
    DrawStatChip(imGuiUI_, dl, x + chipW + gap, y, chipW, UI(72), personal, "个人击杀 / 死亡", neutral);
    DrawStatChip(imGuiUI_, dl, x + (chipW + gap) * 2, y, chipW, UI(72), rounds, "回合", neutral);
    DrawStatChip(imGuiUI_, dl, x + (chipW + gap) * 3, y, chipW, UI(72), duration, "对局时长", neutral);
    y += UI(86);

    std::string status;
    if (!deathMatch) {
        status = result;
        if (!record.abandoned && (winner == Team::T || winner == Team::CT))
            status += std::string("  ·  ") + TeamName(winner) + " 获胜";
        if (team == Team::T || team == Team::CT)
            status += std::string("  ·  你的阵营 ") + TeamName(team);
    }
    if (!status.empty()) {
        DrawImGuiText(imGuiUI_, status.c_str(), x, y, 193, 210, 227, 255, 17);
        y += UI(34);
    }

    const float footerY = wp.y + ws.y - UI(64);
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::PushID(historyDetailIndex_);
    ImGui::BeginChild("##historyDetail", ImVec2(width, std::max(UI(85), footerY - y - UI(14))),
                     false, ImGuiWindowFlags_NoBackground);
    dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float contentW = ImGui::GetContentRegionAvail().x;
    if (record.players.empty()) {
        DrawImGuiText(imGuiUI_, "这场比赛只保留了汇总数据", origin.x + UI(18), origin.y + UI(24),
                      169, 190, 211, 255, 17);
        ImGui::Dummy(ImVec2(contentW, UI(60)));
    } else {
        std::vector<const MatchHistoryRow*> tPlayers, ctPlayers, otherPlayers;
        int topKills = 0;
        for (const auto& player : record.players) {
            topKills = std::max(topKills, player.kills);
            const Team playerTeam = static_cast<Team>(player.team);
            auto& roster = !deathMatch && playerTeam == Team::T ? tPlayers :
                !deathMatch && playerTeam == Team::CT ? ctPlayers : otherPlayers;
            roster.push_back(&player);
        }
        auto drawRoster = [&](const char* label, ImU32 accent, const std::vector<const MatchHistoryRow*>& roster,
                              float left, float top, float tableW) {
            if (roster.empty()) return 0.0f;
            dl->AddRectFilled(ImVec2(left, top), ImVec2(left + tableW, top + UI(40)), IM_COL32(26, 33, 42, 255), UI(5));
            dl->AddRectFilled(ImVec2(left + UI(8), top + UI(10)), ImVec2(left + UI(11), top + UI(30)), accent);
            DrawImGuiText(imGuiUI_, label, left + UI(18), top + UI(9), 228, 237, 248, 255, 19);
            const float col[] = {UI(14), tableW * .51f, tableW * .67f, tableW * .84f};
            const char* columns[] = {"玩家", "K / D", "资金", "状态"};
            float rowY = top + UI(48);
            for (int i = 0; i < 4; ++i)
                DrawImGuiText(imGuiUI_, columns[i], left + col[i], rowY, 150, 172, 194, 255, 15);
            rowY += UI(27);
            for (const auto* player : roster) {
                const float bottom = rowY + UI(40);
                if (player->local) {
                    dl->AddRectFilled(ImVec2(left, rowY), ImVec2(left + tableW, bottom), IM_COL32(70, 113, 155, 54));
                    dl->AddRectFilled(ImVec2(left, rowY), ImVec2(left + UI(2), bottom), IM_COL32(123, 190, 245, 230));
                }
                dl->AddLine(ImVec2(left, bottom), ImVec2(left + tableW, bottom), IM_COL32(48, 62, 77, 150));
                std::string name = player->local ? "你 · " + player->name : player->name;
                const std::string badge = topKills > 0 && player->kills == topKills ? "MVP" : "";
                const float badgeW = badge.empty() ? 0 : UI(42);
                name = FitHudText(imGuiUI_, name, col[1] - col[0] - UI(10) - badgeW, 17);
                DrawImGuiText(imGuiUI_, name.c_str(), left + col[0], rowY + UI(9), 224, 234, 246, 255, 17);
                if (!badge.empty())
                    DrawImGuiText(imGuiUI_, badge.c_str(), left + col[1] - badgeW, rowY + UI(11), 240, 195, 110, 255, 13);
                char kd[32], money[24];
                snprintf(kd, sizeof(kd), "%d / %d", player->kills, player->deaths);
                snprintf(money, sizeof(money), "$%d", player->money);
                DrawImGuiText(imGuiUI_, kd, left + col[1], rowY + UI(9), 215, 226, 240, 255, 17);
                DrawImGuiText(imGuiUI_, money, left + col[2], rowY + UI(9), 177, 196, 215, 255, 16);
                DrawImGuiText(imGuiUI_, player->alive ? "存活" : "阵亡", left + col[3], rowY + UI(9),
                              player->alive ? 136 : 163, player->alive ? 210 : 173, player->alive ? 160 : 185, 255, 16);
                rowY = bottom;
            }
            return rowY - top + UI(12);
        };

        const float left = origin.x + UI(10);
        const float tableW = contentW - UI(20);
        float top = origin.y + UI(10);
        const auto& s = record.report;
        if (!s.timeline.empty()) {
            char detail[195];
            snprintf(detail,sizeof(detail),"助攻  %d     回合均伤  %.1f     爆头率  %.0f%%     下包  %d     拆包  %d     孤身逆转  %d",
                s.assists,double(s.damage)/s.timeline.size(),record.kills?100.*s.headshots/record.kills:0.,s.plants,s.defuses,s.clutches);
            DrawImGuiText(imGuiUI_,detail,left,top,210,226,240,255,16);
            top += UI(34);
            const int cols = std::max(1,int(tableW/UI(188)));
            const float tile = tableW/cols;
            int i = 0;
            for (const auto& e : s.timeline) {
                const float px = left+(i%cols)*tile;
                const float py = top+(i/cols)*UI(36);
                const bool draw = e.reason==Verdict::Draw;
                const auto tint = draw ? IM_COL32(141,157,172,255) :
                    e.won ? IM_COL32(95,217,174,255) : IM_COL32(244,129,109,255);
                dl->AddRectFilled({px,py},{px+tile-UI(6),py+UI(30)},IM_COL32(28,39,51,245),UI(3));
                dl->AddRectFilled({px,py},{px+UI(3),py+UI(30)},tint);
                snprintf(detail,sizeof(detail),"%02d  %s  %s  %s",e.number,e.ct?"CT":"T",draw?"平":e.won?"胜":"负",VerdictName(e.reason));
                DrawImGuiText(imGuiUI_,detail,px+UI(10),py+UI(6),217,229,239,255,14);
                ++i;
            }
            top += UI(36*((i+cols-1)/cols)+12);
        }
        const auto orange = IM_COL32(222, 165, 99, 255);
        const auto blue = IM_COL32(108, 174, 235, 255);
        if (tableW >= UI(820) && !tPlayers.empty() && !ctPlayers.empty()) {
            const float halfW = (tableW - gap) * .5f;
            const float tHeight = drawRoster("T  恐怖分子", orange, tPlayers, left, top, halfW);
            const float ctHeight = drawRoster("CT  反恐精英", blue, ctPlayers, left + halfW + gap, top, halfW);
            top += std::max(tHeight, ctHeight);
        } else {
            top += drawRoster("T  恐怖分子", orange, tPlayers, left, top, tableW);
            top += drawRoster("CT  反恐精英", blue, ctPlayers, left, top, tableW);
        }
        top += drawRoster(deathMatch ? "玩家战绩" : "其他玩家", neutral, otherPlayers, left, top, tableW);
        char takeover[104];
        snprintf(takeover, sizeof(takeover), "接管 BOT  ·  %d 击杀  /  %d 死亡",
                 record.takeoverKills, record.takeoverDeaths);
        DrawImGuiText(imGuiUI_, takeover, left + UI(14), top, 150, 172, 194, 255, 15);
        ImGui::Dummy(ImVec2(contentW, top - origin.y + UI(32)));
    }
    ImGui::EndChild();
    ImGui::PopID();

    ImGui::SetCursorScreenPos(ImVec2(x, footerY));
    if (Controls::Button(imGuiUI_, "返回比赛记录", ImVec2(UI(170), UI(42)))) {
        if (actions.playClick) actions.playClick();
        historyDetailIndex_ = -1;
    }
}

// 购买失败码 → 中文文案（契约 v1 第 3 节：执行期失败也必须显示对应原因）
static const char* BuyCodeText(Presentation::BuyCode code) {
    switch (code) {
        case Presentation::BuyCode::Ok:                return "";
        case Presentation::BuyCode::InvalidItem:       return "该物品不可购买";
        case Presentation::BuyCode::PlayerDead:        return "阵亡后无法购买";
        case Presentation::BuyCode::WindowClosed:      return "购买时间已结束";
        case Presentation::BuyCode::OutsideBuyZone:    return "不在购买区内";
        case Presentation::BuyCode::TeamRestricted:    return "当前阵营不可用";
        case Presentation::BuyCode::NotInLoadout:      return "未配装";
        case Presentation::BuyCode::InsufficientFunds: return "余额不足";
        case Presentation::BuyCode::InventoryFull:     return "投掷物已满 4 个";
        case Presentation::BuyCode::ItemLimitReached:  return "本回合已买满或背包已满";
        case Presentation::BuyCode::AlreadyEquipped:   return "已装备";
    }
    return "无法购买";
}

void GameUI::ResetBuyWheel() {
    wasBuyMenuOpen_ = false;
    buyDropOnClick_ = false;
    buyWheel_.ResetOnOpen(false);
    buyFlashText_.clear();
    buyFlashUntil_ = -1.0f;
}

ImVec2 GameUI::ComputeBuyWheelCenter(const ImVec2& workPos, const ImVec2& workSize) {
    return ImVec2(workPos.x + workSize.x * 0.5f, workPos.y + workSize.y * 0.5f);
}

float GameUI::ComputeBuyWheelOuterRadius(const ImVec2& workSize) {
    return std::clamp(std::min(workSize.x, workSize.y) * 0.36f, UI(160.0f), UI(355.0f));
}

void GameUI::DrawBuyMenu(const BuyMenuCtx& ctx,
    const std::function<Presentation::BuyResult(const Presentation::BuyRequest&)>& onBuy) {
    if (imGuiUI_) imGuiUI_->PrepareFrostedGlass();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 wp = viewport->WorkPos;
    const ImVec2 ws = viewport->WorkSize;

    if (!wasBuyMenuOpen_) {
        buyWheel_.ResetOnOpen(ImGui::IsMouseDown(ImGuiMouseButton_Left));
        wasBuyMenuOpen_ = true;
    }

    ImGui::SetNextWindowPos(wp, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ws, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.02f, 0.03f, 0.045f, 0.42f));
    ImGui::Begin("##BuyMenu", nullptr,
                 ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar |
                 ImGuiWindowFlags_NoScrollWithMouse);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(wp, ImVec2(wp.x + ws.x, wp.y + ws.y), IM_COL32(8, 12, 18, 128));

    const bool isTerrorist = (ctx.playerTeam == Team::T);
    const ImVec2 center = ComputeBuyWheelCenter(wp, ws);
    const float outerR  = ComputeBuyWheelOuterRadius(ws);
    const float innerR  = outerR * RadialWheel::kDefaultInnerRatio;

    auto findWeaponItem = [&](WeaponId wid) -> const BuyItem* {
        for (const auto& it : ctx.items) {
            if (it.request.kind == Presentation::BuyKind::Weapon && it.request.weapon == wid) {
                return &it;
            }
        }
        return nullptr;
    };
    auto findSpecialItem = [&](Presentation::BuyKind k, int tier) -> const BuyItem* {
        for (const auto& it : ctx.items) {
            if (it.request.kind == k && (k != Presentation::BuyKind::Armor || it.request.armorTier == tier)) {
                return &it;
            }
        }
        return nullptr;
    };

    auto collectCategoryItems = [&](int catIdx) -> std::vector<const BuyItem*> {
        std::vector<const BuyItem*> out;
        if (catIdx >= 0 && catIdx <= 3) {
            const auto sc = static_cast<WeaponDB::ShopCategory>(catIdx);
            for (WeaponId wid : WeaponDB::ShopWeaponsForCategory(ctx.loadout, isTerrorist, sc)) {
                if (const BuyItem* p = findWeaponItem(wid)) out.push_back(p);
            }
        } else if (catIdx == 4) {
            if (const BuyItem* a1 = findSpecialItem(Presentation::BuyKind::Armor, 1)) out.push_back(a1);
            if (const BuyItem* a2 = findSpecialItem(Presentation::BuyKind::Armor, 2)) out.push_back(a2);
            if (const BuyItem* z  = findWeaponItem(WeaponId::Zeus)) out.push_back(z);
            if (const BuyItem* dk = findSpecialItem(Presentation::BuyKind::DefuseKit, 0)) out.push_back(dk);
        } else if (catIdx == 5) {
            for (WeaponId wid : WeaponDB::ShopWeaponsForCategory(ctx.loadout, isTerrorist, WeaponDB::ShopCategory::Grenades)) {
                if (const BuyItem* p = findWeaponItem(wid)) out.push_back(p);
            }
        }
        return out;
    };

    static constexpr const char* kCatTitles[6] = {
        "手枪", "中型武器", "步枪", "狙击枪", "装备", "投掷物"
    };

    std::vector<const BuyItem*> activeItems;
    std::vector<RadialWheel::SectorItem> wheelItems;
    std::vector<bool> sectorEnabled;

    if (buyWheel_.level == 0) {
        for (int c = 0; c < 6; ++c) {
            const auto list = collectCategoryItems(c);
            RadialWheel::SectorItem si;
            si.id = std::string("buy_cat_") + std::to_string(c);
            si.label = kCatTitles[c];
            if (list.empty()) {
                si.subLabel = "未配装";
                si.enabled = false;
                si.disabledReason = "请先在配装中添加这类武器";
            } else {
                if (c == 1) si.subLabel = "冲锋枪·霰弹·机枪";
                else        si.subLabel = std::to_string(list.size()) + " 件";
                si.enabled = true;
            }
            sectorEnabled.push_back(si.enabled);
            wheelItems.push_back(std::move(si));
        }
    } else {
        const int cat = std::clamp(buyWheel_.activeCategory, 0, 5);
        activeItems = collectCategoryItems(cat);
        for (size_t i = 0; i < activeItems.size(); ++i) {
            const BuyItem* it = activeItems[i];
            const bool canBuyNow = ctx.canBuy && (it->availability == Presentation::BuyCode::Ok);
            const bool equipped  = (it->availability == Presentation::BuyCode::AlreadyEquipped);
            RadialWheel::SectorItem si;
            si.id = std::string("buy_item_") + std::to_string(cat) + "_" + std::to_string(i);
            si.label = it->name;
            si.selected = equipped;
            si.enabled = canBuyNow;
            si.refundable = (it->refundAmount > 0);
            si.refundAmount = it->refundAmount;
            si.disabledReason = canBuyNow ? "" : BuyCodeText(it->availability);
            if (si.disabledReason.empty() && !ctx.canBuy) si.disabledReason = ctx.hint;
            si.subLabel = equipped ? "已装备" : ("$" + std::to_string(it->price));
            if (weaponIconCache_ && !it->iconPath.empty()) {
                si.icon = weaponIconCache_->GetBuy(it->iconPath);
            }
            sectorEnabled.push_back(canBuyNow);
            wheelItems.push_back(std::move(si));
        }
    }

    RadialWheel::Layout layout;
    layout.centerX = center.x;
    layout.centerY = center.y;
    layout.innerRadius = innerR;
    layout.outerRadius = outerR;
    layout.sectorCount = static_cast<int>(wheelItems.size());
    layout.gapHalfAngle = (layout.sectorCount >= 6) ? 0.018f : 0.024f;

    const RadialWheel::InputSnapshot snap =
        RadialWheel::CollectImGuiInput(ctx.windowFocused, ctx.suppressNav);
    const RadialWheel::Action act = buyWheel_.Step(layout, snap, sectorEnabled);

    if (snap.leftPressed) buyDropOnClick_ = ctx.dropModifier;
    auto showDropResult = [&](const Presentation::BuyResult& result) {
        buyFlashStarted_ = static_cast<float>(ImGui::GetTime());
        buyFlashUntil_ = buyFlashStarted_ + 2.2f;
        buyFlashOk_ = result.code == Presentation::BuyCode::Ok;
        if (buyFlashOk_) {
            buyFlashText_ = "已发放 " + std::string(WeaponDB::Get(result.request.weapon).name);
        } else if (result.request.kind == Presentation::BuyKind::Armor) {
            buyFlashText_ = "护甲不能发放";
        } else if (result.code == Presentation::BuyCode::InvalidItem) {
            buyFlashText_ = "只能给队友购买主武器或副武器";
        } else {
            buyFlashText_ = BuyCodeText(result.code);
        }
    };
    if (ctx.dropResult) showDropResult(*ctx.dropResult);

    int displayMoney = ctx.money;
    if (act.type == RadialWheel::Action::Type::EnterCategory) {
        buyWheel_.EnterSecondLevel(act.sector);
    } else if (act.type == RadialWheel::Action::Type::Back) {
        buyWheel_.BackToFirstLevel();
    } else if (act.type == RadialWheel::Action::Type::Close) {
        if (ctx.onClose) ctx.onClose();
    } else if (act.type == RadialWheel::Action::Type::SelectItem) {
        if (act.sector >= 0 && act.sector < static_cast<int>(activeItems.size()) && onBuy) {
            const BuyItem* it = activeItems[act.sector];
            if (act.mouseSelection && buyDropOnClick_ && ctx.buyAndDrop) {
                if (auto result = ctx.buyAndDrop(it->request)) {
                    showDropResult(*result);
                    if (buyFlashOk_) displayMoney = result->moneyAfter;
                } else {
                    buyFlashOk_ = false;
                    buyFlashStarted_ = static_cast<float>(ImGui::GetTime());
                    buyFlashText_ = "正在发放 " + it->name;
                    buyFlashUntil_ = static_cast<float>(ImGui::GetTime()) + 2.2f;
                }
            } else {
                const Presentation::BuyResult res = onBuy(it->request);
                buyFlashStarted_ = static_cast<float>(ImGui::GetTime());
                buyFlashUntil_ = buyFlashStarted_ + 2.2f;
                buyFlashOk_ = res.code == Presentation::BuyCode::Ok;
                if (buyFlashOk_) {
                    displayMoney = res.moneyAfter;
                    buyFlashText_ = "已购买 " + it->name + " · 余额 $" + std::to_string(displayMoney);
                    if (buyWheel_.activeCategory < static_cast<int>(WeaponDB::ShopCategory::Equipment))
                        buyWheel_.BackToFirstLevel();
                } else {
                    buyFlashText_ = it->name + " · " + BuyCodeText(res.code);
                }
            }
        }
    } else if (act.type == RadialWheel::Action::Type::RefundItem) {
        if (act.sector >= 0 && act.sector < static_cast<int>(activeItems.size()) && ctx.refund) {
            const BuyItem* it = activeItems[act.sector];
            buyFlashStarted_ = static_cast<float>(ImGui::GetTime());
            buyFlashOk_ = ctx.refund(it->request);
            if (buyFlashOk_) {
                displayMoney += it->refundAmount;
                buyFlashText_ = it->name + " 已退款 $" + std::to_string(it->refundAmount);
            } else {
                buyFlashText_ = it->refundReason.empty() ? "无法退款" : it->refundReason;
            }
            buyFlashUntil_ = static_cast<float>(ImGui::GetTime()) + 2.2f;
        }
    }

    // ---- 中心圆盘信息 ----
    RadialWheel::DrawStyle style;
    style.ui = imGuiUI_;
    style.opacity = 1.0f;
    style.hoveredSector = act.hoveredSector;
    style.hoveredCenter = act.hoveredCenter;
    style.pressedSector = (buyWheel_.pressedButton == 1 && buyWheel_.pressedLevel == buyWheel_.level)
                        ? buyWheel_.pressedSector : -1;
    style.pressedCenter = (buyWheel_.pressedButton == 1 && buyWheel_.pressedLevel == buyWheel_.level &&
                           buyWheel_.pressedRegion == RadialWheel::HitRegion::Center);
    style.kbIndex = buyWheel_.kbIndex;
    style.centerIsBack = (buyWheel_.level == 1);

    const int hiIdx = (act.hoveredSector >= 0) ? act.hoveredSector : buyWheel_.kbIndex;
    const BuyItem* hoveredBuyItem = (buyWheel_.level == 1 && hiIdx >= 0 && hiIdx < static_cast<int>(activeItems.size()))
                                  ? activeItems[hiIdx] : nullptr;

    if (act.hoveredCenter) {
        style.centerTitle = (buyWheel_.level == 1) ? "返回类别" : "关闭商店";
        style.centerSubtitle = "点击或按 Esc";
    } else if (buyWheel_.level == 0 && hiIdx >= 0 && hiIdx < static_cast<int>(wheelItems.size())) {
        style.centerTitle = wheelItems[hiIdx].label;
        style.centerSubtitle = wheelItems[hiIdx].enabled
                             ? ("可用 " + std::to_string(collectCategoryItems(hiIdx).size()) + " 项")
                             : "未配装";
    } else if (hoveredBuyItem) {
        style.centerTitle = hoveredBuyItem->name;
        if (hoveredBuyItem->availability == Presentation::BuyCode::Ok) {
            style.centerSubtitle = "$" + std::to_string(hoveredBuyItem->price) + " · 左键购买";
        } else {
            style.centerSubtitle = BuyCodeText(hoveredBuyItem->availability);
            if (hoveredBuyItem->availability == Presentation::BuyCode::InsufficientFunds)
                style.centerSubtitle += " · 差 $" + std::to_string(std::max(0, hoveredBuyItem->price - ctx.money));
        }
    } else if (buyWheel_.level == 1) {
        const int cat = std::clamp(buyWheel_.activeCategory, 0, 5);
        style.centerTitle = kCatTitles[cat];
        style.centerSubtitle = "左键购买 · 右键退款";
    } else {
        style.centerTitle = "购买装备";
        style.centerSubtitle = "$" + std::to_string(displayMoney);
    }

    RadialWheel::DrawWheel(dl, layout, wheelItems, style);

    // ---- 盘外固定 HUD（余额、剩余时间、提示、成交/失败反馈）----
    auto drawShadowText = [&](const char* text, float x, float y, Uint8 r, Uint8 g, Uint8 b, Uint8 a, int size) {
        ImFont* font = imGuiUI_ ? imGuiUI_->GetFont(size) : ImGui::GetFont();
        if (!font) font = ImGui::GetFont();
        dl->AddText(font, UI(size), ImVec2(x + UI(1), y + UI(1)), IM_COL32(0, 0, 0, a * 3 / 4), text);
        dl->AddText(font, UI(size), ImVec2(x, y), IM_COL32(r, g, b, a), text);
    };

    const float padX = UI(34.0f);
    const float padY = UI(24.0f);
    const bool hoveredPoor = hoveredBuyItem && hoveredBuyItem->price > displayMoney;

    // 左上：余额 + 购买剩余时间
    {
        const ImVec2 balP0(wp.x + padX, wp.y + padY);
        const ImVec2 balP1(balP0.x + UI(210.0f), balP0.y + UI(74.0f));
        dl->AddRectFilled(balP0, balP1,
                          hoveredPoor ? IM_COL32(78, 32, 30, 215) : IM_COL32(22, 28, 35, 220), UI(8.0f));
        dl->AddRect(balP0, balP1,
                    hoveredPoor ? IM_COL32(226, 108, 95, 165) : IM_COL32(228, 188, 102, 140), UI(8.0f));

        const std::string balStr = "$" + std::to_string(displayMoney);
        drawShadowText(balStr.c_str(), balP0.x + UI(16.0f), balP0.y + UI(10.0f),
                       245, hoveredPoor ? 121 : 207, hoveredPoor ? 105 : 121, 255, 28);

        if (ctx.buyRemaining >= 0.0f) {
            const int sec = static_cast<int>(std::ceil(ctx.buyRemaining));
            const std::string remStr = (ctx.departureSec > 0
                ? "出发 " + std::to_string(ctx.departureSec) + " 秒 · " : "基地内") +
                "可买 " + std::to_string(sec) + " 秒";
            drawShadowText(remStr.c_str(), balP0.x + UI(16.0f), balP0.y + UI(46.0f),
                           sec <= 10 ? 239 : 156, sec <= 10 ? 119 : 176, sec <= 10 ? 102 : 194, 255, 14);
        } else {
            drawShadowText("全图可购  ·  不限时", balP0.x + UI(16.0f), balP0.y + UI(46.0f),
                           156, 176, 194, 255, 14);
        }
    }

    if (ctx.report && !ctx.report->timeline.empty()) {
        const auto& cash = ctx.report->last;
        const auto& entry = ctx.report->timeline.back();
        const ImVec2 box(wp.x + padX, wp.y + padY + UI(82));
        dl->AddRectFilled(box, ImVec2(box.x + UI(210), box.y + UI(116)), IM_COL32(16,24,32,226), UI(8));
        char line[112];
        snprintf(line,sizeof(line),"上局%s  ·  %s", entry.reason == Verdict::Draw ? "平" : entry.won ? "胜" : "负", VerdictName(entry.reason));
        drawShadowText(line, box.x+UI(14),box.y+UI(10),225,202,145,255,16);
        int row = 0;
        for (auto item : {std::pair<const char*,int>{"胜负",cash.result}, {"击杀",cash.kills},
                          {"目标",cash.objective}, {"超出上限",cash.capped}}) {
            float y = box.y + UI(35 + 19*row++);
            drawShadowText(item.first,box.x+UI(14),y,177,195,210,255,14);
            snprintf(line,sizeof(line),"%s$%d",row==4 ? "未入账 " : "+",item.second);
            drawShadowText(line,box.x+UI(109),y,224,233,241,255,14);
        }
    }

    // 右上：按键关闭提示
    {
        std::string closeHint = "[" + ctx.closeBinding + "] 开关  ·  [Esc] 返回  ·  [1-6] 快选";
        if (!ctx.dropBinding.empty() && buyWheel_.level == 1 && buyWheel_.activeCategory < 4)
            closeHint += "  ·  [" + ctx.dropBinding + "] + 左键发枪";
        ImFont* f = imGuiUI_ ? imGuiUI_->GetFont(14) : ImGui::GetFont();
        if (!f) f = ImGui::GetFont();
        const float tw = f->CalcTextSizeA(UI(14), FLT_MAX, 0.0f, closeHint.c_str()).x;
        drawShadowText(closeHint.c_str(), wp.x + ws.x - padX - tw, wp.y + padY + UI(8.0f),
                       180, 198, 214, 240, 14);
    }

    // 较宽屏幕右侧展示详情旁区；较窄屏幕在盘外下方显示详情与状态提示
    const bool wideScreen = (ws.x - (center.x + outerR)) >= UI(265.0f);
    if (wideScreen && hoveredBuyItem) {
        const float cardX = center.x + outerR + UI(28.0f);
        const float cardW = std::min(UI(290.0f), wp.x + ws.x - padX - cardX);
        const float cardH = UI(210.0f);
        const float cardY = center.y - cardH * 0.5f;
        const ImVec2 c0(cardX, cardY), c1(cardX + cardW, cardY + cardH);
        Controls::Surface(imGuiUI_, dl, c0, c1, Controls::Finish::Smoke, {}, 0.92f, UI(8.0f));
        dl->AddRect(c0, c1, IM_COL32(226, 185, 92, 130), UI(8.0f), 0, UI(1.2f));

        drawShadowText(hoveredBuyItem->name.c_str(), c0.x + UI(16.0f), c0.y + UI(14.0f), 240, 244, 250, 255, 20);
        drawShadowText(hoveredBuyItem->categoryLabel.c_str(), c0.x + UI(16.0f), c0.y + UI(42.0f), 156, 178, 198, 235, 13);

        const std::string pStr = "$" + std::to_string(hoveredBuyItem->price);
        drawShadowText(pStr.c_str(), c0.x + UI(16.0f), c0.y + UI(68.0f),
                       hoveredPoor ? 235 : 239, hoveredPoor ? 120 : 199, hoveredPoor ? 110 : 120, 255, 18);

        if (hoveredBuyItem->magazine > 0) {
            char spec[64];
            std::snprintf(spec, sizeof(spec), "弹匣 %d  ·  %s%s",
                          hoveredBuyItem->magazine,
                          hoveredBuyItem->automatic ? "全自动" : "半自动",
                          hoveredBuyItem->scopeSupported ? "  ·  可开镜" : "");
            drawShadowText(spec, c0.x + UI(16.0f), c0.y + UI(102.0f), 192, 208, 222, 240, 13);
        }

        const bool okSt = (hoveredBuyItem->availability == Presentation::BuyCode::Ok);
        if (!okSt)
            drawShadowText(BuyCodeText(hoveredBuyItem->availability), c0.x + UI(16.0f), c0.y + UI(136.0f),
                           239, 138, 124, 255, 14);

        if (hoveredBuyItem->refundAmount > 0) {
            char refBuf[64];
            std::snprintf(refBuf, sizeof(refBuf), "右键退款  +$%d  ·  可退 %d 件",
                          hoveredBuyItem->refundAmount, hoveredBuyItem->refundQuantity);
            drawShadowText(refBuf, c0.x + UI(16.0f), c0.y + UI(okSt ? 136.0f : 166.0f), 146, 206, 250, 255, 13);
        }
    }

    // 底部成交 / 退款 / 失败 / 窄屏详情提示条
    const bool flashing = !buyFlashText_.empty() && ImGui::GetTime() < buyFlashUntil_;
    std::string bottomMsg;
    bool bottomOk = false;
    if (flashing) {
        bottomMsg = buyFlashText_;
        bottomOk = buyFlashOk_;
    } else if (!ctx.canBuy && !ctx.hint.empty()) {
        bottomMsg = ctx.hint;
    } else if (wideScreen && hoveredBuyItem && hoveredBuyItem->availability == Presentation::BuyCode::Ok &&
               hoveredBuyItem->request.kind == Presentation::BuyKind::Weapon &&
               (WeaponDB::Get(hoveredBuyItem->request.weapon).slot == WeaponSlotKind::Primary ||
                WeaponDB::Get(hoveredBuyItem->request.weapon).slot == WeaponSlotKind::Secondary) &&
               !ctx.dropBinding.empty()) {
        bottomMsg = ctx.dropBinding + " + 左键发枪";
        bottomOk = true;
    } else if (!wideScreen && hoveredBuyItem) {
        bottomMsg = hoveredBuyItem->name + " $" + std::to_string(hoveredBuyItem->price);
        if (hoveredBuyItem->availability != Presentation::BuyCode::Ok) {
            bottomMsg += " · " + std::string(BuyCodeText(hoveredBuyItem->availability));
        } else if (hoveredBuyItem->request.kind == Presentation::BuyKind::Weapon &&
                   !ctx.dropBinding.empty() &&
                   (WeaponDB::Get(hoveredBuyItem->request.weapon).slot == WeaponSlotKind::Primary ||
                    WeaponDB::Get(hoveredBuyItem->request.weapon).slot == WeaponSlotKind::Secondary)) {
            bottomMsg += " · " + ctx.dropBinding + " + 左键发枪";
        }
        if (hoveredBuyItem->refundAmount > 0) {
            bottomMsg += " · 右键退 $" + std::to_string(hoveredBuyItem->refundAmount);
        }
        bottomOk = (hoveredBuyItem->availability == Presentation::BuyCode::Ok);
    }

    if (!bottomMsg.empty()) {
        ImFont* f15 = imGuiUI_ ? imGuiUI_->GetFont(15) : ImGui::GetFont();
        if (!f15) f15 = ImGui::GetFont();
        const ImVec2 mSz = f15->CalcTextSizeA(UI(15), FLT_MAX, 0.0f, bottomMsg.c_str());
        const float boxW = std::min(ws.x - UI(48.0f), mSz.x + UI(44.0f));
        const float boxH = UI(34.0f);
        const float boxX = center.x - boxW * 0.5f;
        const float boxY = std::min(wp.y + ws.y - boxH - UI(18.0f), center.y + outerR + UI(20.0f));
        dl->AddRectFilled(ImVec2(boxX, boxY), ImVec2(boxX + boxW, boxY + boxH),
                          bottomOk ? IM_COL32(32, 74, 54, 225) : IM_COL32(96, 36, 34, 225), UI(6.0f));
        dl->AddRect(ImVec2(boxX, boxY), ImVec2(boxX + boxW, boxY + boxH),
                    bottomOk ? IM_COL32(124, 212, 162, 190) : IM_COL32(226, 118, 108, 190), UI(6.0f));
        drawShadowText(bottomMsg.c_str(), center.x - mSz.x * 0.5f, boxY + UI(8.0f),
                       bottomOk ? 168 : 246, bottomOk ? 236 : 168, bottomOk ? 190 : 158, 255, 15);
    }

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

// ============================================================================
// 游戏内 HUD
// ============================================================================

void GameUI::DrawSideSelect(const SideSelectCtx& ctx, const Actions& actions) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::Begin("##sideSelectRoot", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                 ImGuiWindowFlags_NoBringToFrontOnFocus);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    DrawMenuBackdrop(dl, vp->WorkPos, vp->WorkSize);

    const float cx = vp->WorkPos.x + vp->WorkSize.x * 0.5f;
    DrawImGuiTextCentered(imGuiUI_, "选择阵营", vp->WorkPos.y + UI(48.0f), 240, 246, 255, 255, 32);
    DrawTitleAccent(dl, cx, vp->WorkPos.y + UI(94.0f), UI(50.0f));

    if (!ctx.mapName.empty()) {
        DrawImGuiTextCentered(imGuiUI_, ctx.mapName.c_str(),
                              vp->WorkPos.y + UI(106.0f), 150, 178, 200, 255, 16);
    }

    const float cardW = UI(300.0f);
    const float cardH = UI(300.0f);
    const float gap   = UI(40.0f);
    const float yTop  = vp->WorkPos.y + (vp->WorkSize.y - cardH) * 0.42f;
    const float xLeft = cx - cardW - gap * 0.5f;

    // 阵营视觉唯一来源：Graphics/TeamVisualStyle.hpp（PIX-16）
    const TeamVisualStyle tStyle  = GetTeamVisualStyle(Team::T);
    const TeamVisualStyle ctStyle = GetTeamVisualStyle(Team::CT);
    auto toU32 = [](const SDL_Color& c) {
        return ImGui::ColorConvertFloat4ToU32(
            ImVec4(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f));
    };
    // 职责文案按模式区分：非爆破模式不再展示下包/拆包（PIX-7 / PIX-16 要求）
    const char* tDesc = ctx.bombMode
        ? "带 C4 进入任一包点，安装后守住炸弹。"
        : "与队友一起消灭全部对手。";
    const char* ctDesc = ctx.bombMode
        ? "守住两个包点。C4 安装后，及时拆除。"
        : "与队友一起消灭全部对手。";

    struct Card { const char* title; const char* sub; const char* desc; ImU32 accent;
                  TeamVisualStyle::BadgeShape badge; int side; };
    const Card cards[2] = {
        { "T  恐怖分子",   "进攻方", tDesc,  toU32(tStyle.accent),  tStyle.badge,  0 },
        { "CT  反恐精英",  "防守方", ctDesc, toU32(ctStyle.accent), ctStyle.badge, 1 },
    };

    for (int i = 0; i < 2; ++i) {
        const Card& c = cards[i];
        ImGui::SetCursorScreenPos(ImVec2(xLeft + i * (cardW + gap), yTop));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.055f, 0.075f, 0.100f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(c.accent));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, UI(2.0f));
        ImGui::BeginChild(i == 0 ? "##sideT" : "##sideCT", ImVec2(cardW, cardH), true);

        ImGui::Dummy(ImVec2(0.0f, UI(24.0f)));
        // 徽标：形状（圆/菱形）+ 颜色双重编码，不只靠颜色识别
        {
            const float badgeR = UI(7.0f);
            const ImVec2 bc = ImGui::GetCursorScreenPos();
            const ImVec2 center(bc.x + badgeR + UI(2.0f), bc.y + UI(13.0f));
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddCircleFilled(center, badgeR + UI(2.5f), IM_COL32(20, 26, 34, 220));
            if (c.badge == TeamVisualStyle::BadgeShape::Diamond) {
                const ImVec2 p[4] = {
                    ImVec2(center.x, center.y - badgeR), ImVec2(center.x + badgeR, center.y),
                    ImVec2(center.x, center.y + badgeR), ImVec2(center.x - badgeR, center.y) };
                dl->AddConvexPolyFilled(p, 4, c.accent);
            } else {
                dl->AddCircleFilled(center, badgeR, c.accent);
            }
            ImGui::Dummy(ImVec2(badgeR * 2.0f + UI(10.0f), UI(26.0f)));
            ImGui::SameLine();
        }
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(c.accent));
        if (ImFont* f = imGuiUI_ ? imGuiUI_->GetFont(static_cast<int>(UI(26.0f))) : nullptr)
            ImGui::PushFont(f);
        ImGui::TextUnformatted(c.title);
        if (imGuiUI_ && imGuiUI_->GetFont(static_cast<int>(UI(26.0f)))) ImGui::PopFont();
        ImGui::PopStyleColor();

        if (ImFont* f2 = imGuiUI_ ? imGuiUI_->GetFont(static_cast<int>(UI(16.0f))) : nullptr)
            ImGui::PushFont(f2);
        ImGui::PushStyleColor(ImGuiCol_Text, Palette::TextDim());
        ImGui::TextUnformatted(c.sub);
        ImGui::PopStyleColor();

        ImGui::Dummy(ImVec2(0.0f, UI(12.0f)));
        ImGui::PushStyleColor(ImGuiCol_Text, Palette::Text());
        ImGui::TextWrapped("%s", c.desc);
        ImGui::PopStyleColor();
        if (imGuiUI_ && imGuiUI_->GetFont(static_cast<int>(UI(16.0f)))) ImGui::PopFont();

        ImGui::SetCursorPosY(cardH - UI(72.0f));
        if (Controls::Button(imGuiUI_, i == 0 ? "以 T 开始" : "以 CT 开始",
                          ImVec2(cardW - UI(28.0f), UI(48.0f)), Controls::Finish::Steel)) {
            if (actions.playClick) actions.playClick();
            if (actions.chooseSide) actions.chooseSide(c.side);
        }

        ImGui::EndChild();
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar();
    }

    // 返回
    ImGui::SetCursorScreenPos(ImVec2(cx - UI(110.0f), vp->WorkPos.y + vp->WorkSize.y - UI(80.0f)));
    if (Controls::Button(imGuiUI_, "返回地图选择", ImVec2(UI(220.0f), UI(46.0f)))) {
        if (actions.playClick) actions.playClick();
        if (actions.goState) actions.goState(MAP_SELECT);
    }

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

void GameUI::DrawSidePopup(const SideSelectCtx& ctx, const Actions& actions,
                           float alpha) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    alpha = std::clamp(alpha, 0.0f, 1.0f);

    // 游戏画面仍然可见，只压暗；弹窗在窗口层，HUD 在弹窗期间隐藏。
    ImGui::GetBackgroundDrawList()->AddRectFilled(
        vp->WorkPos, ImVec2(vp->WorkPos.x + vp->WorkSize.x,
                            vp->WorkPos.y + vp->WorkSize.y),
        IM_COL32(4, 7, 10, static_cast<int>(178.0f * alpha)));

    const float w = UI(680.0f);
    const float h = UI(352.0f);
    ImGui::SetNextWindowPos(
        ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f,
               vp->WorkPos.y + vp->WorkSize.y * 0.5f),
        ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.043f, 0.059f, 0.078f, 0.97f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.90f, 0.72f, 0.30f, 0.85f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, UI(10.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, UI(1.5f));
    ImGui::Begin("##sidePopup", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings);

    const char* title = "选择阵营";
    ImFont* titleFont = imGuiUI_ ? imGuiUI_->GetFont(28) : nullptr;
    if (titleFont) ImGui::PushFont(titleFont);
    const float titleW = ImGui::CalcTextSize(title).x;
    ImGui::SetCursorPos(ImVec2((w - titleW) * 0.5f, UI(20.0f)));
    ImGui::TextColored(ImVec4(0.96f, 0.93f, 0.82f, 1.0f), "%s", title);
    if (titleFont) ImGui::PopFont();

    if (!ctx.mapName.empty()) {
        const float subW = ImGui::CalcTextSize(ctx.mapName.c_str()).x;
        ImGui::SetCursorPos(ImVec2((w - subW) * 0.5f, UI(62.0f)));
        ImGui::TextDisabled("%s", ctx.mapName.c_str());
    }

    const float btnW = (w - UI(72.0f)) * 0.5f;
    const float btnY = UI(118.0f);

    auto sideCard = [&](int side, const char* name, const char* role,
                        ImVec4 accent, float x) {
        ImGui::SetCursorPos(ImVec2(x, btnY));
        ImGui::BeginGroup();
        ImGui::TextColored(accent, "%s", name);
        ImGui::TextDisabled("%s", role);
        ImGui::Dummy(ImVec2(0.0f, UI(18.0f)));
        char label[64];
        snprintf(label, sizeof(label), "以 %s 开始", side == 0 ? "T" : "CT");
        if (Controls::Button(imGuiUI_, label, ImVec2(btnW, UI(46.0f)), Controls::Finish::Steel)) {
            if (actions.playClick) actions.playClick();
            if (actions.chooseSide) actions.chooseSide(side);
        }
        ImGui::EndGroup();
    };

    const auto accentFor = [](Team team) {
        const SDL_Color color = GetTeamVisualStyle(team).accent;
        return ImVec4(color.r / 255.0f, color.g / 255.0f,
                      color.b / 255.0f, color.a / 255.0f);
    };
    sideCard(0, "T  恐怖分子", ctx.bombMode ? "进攻方 · 安装 C4" : "进攻方",
             accentFor(Team::T), UI(24.0f));
    sideCard(1, "CT  反恐精英", ctx.bombMode ? "防守方 · 拆除 C4" : "防守方",
             accentFor(Team::CT), UI(24.0f) + btnW + UI(24.0f));

    const float rndW = UI(190.0f);
    const float rndH = UI(40.0f);
    ImGui::SetCursorPos(ImVec2((w - rndW) * 0.5f, UI(278.0f)));
    if (Controls::Button(imGuiUI_, "随机分配", ImVec2(rndW, rndH))) {
        if (actions.playClick) actions.playClick();
        if (actions.chooseSide) actions.chooseSide(-1);
    }

    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

// ============================================================================
// 对局结算页（参照 CS 的赛后记分板）
// - 背景：对局画面压暗（不切黑），与阵营弹窗同一套"半透明遮罩"语言
// - 页面切换动画：由 Engine 的全局 0.9s 黑场软切负责（和其它页面完全一致）
// ============================================================================
#include "MatchPanels.inc"

void GameUI::DrawLoadingOverlay(const char* mapName, MatchLoading::Step step) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0,0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::Begin("##loadingOverlay", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
        ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);
    const float cx = vp->WorkPos.x + vp->WorkSize.x * 0.5f;
    const float cy = vp->WorkPos.y + vp->WorkSize.y * 0.5f;

    const bool ready = step == MatchLoading::Step::Complete;
    DrawImGuiTextCentered(imGuiUI_, ready ? "加载完成" : "正在准备战场",
                          cy - UI(55.0f), 145, 170, 190, 240, 15);
    DrawImGuiTextCentered(imGuiUI_, mapName, cy - UI(29.0f),
                          232, 238, 234, 255, 28);
    DrawImGuiTextCentered(imGuiUI_, MatchLoading::Label(step), cy + UI(14.0f),
                          175, 198, 210, 255, 16);

    // Segments represent completed resource milestones, never an estimated
    // time percentage. The outline highlights the actual work in progress.
    const int completed = MatchLoading::Completed(step);
    const float barW = UI(320.0f);
    const float barX = cx - barW * 0.5f;
    const float barY = cy + UI(45.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float gap = UI(4.0f);
    const float segW = (barW - gap * (MatchLoading::Total - 1)) / MatchLoading::Total;
    for (int i = 0; i < MatchLoading::Total; ++i) {
        const float x = barX + (segW + gap) * i;
        const ImVec2 a(x, barY), b(x + segW, barY + UI(6.0f));
        dl->AddRectFilled(a, b, i < completed ? IM_COL32(230, 185, 80, 255)
                                             : IM_COL32(255, 255, 255, 26), UI(2.0f));
        if (i == completed) dl->AddRect(a, b, IM_COL32(230, 185, 80, 180), UI(2.0f));
    }
    char stages[32];
    std::snprintf(stages, sizeof(stages), "%d / %d", completed, MatchLoading::Total);
    DrawImGuiTextCentered(imGuiUI_, stages, barY + UI(17.0f), 175, 198, 210, 255, 14);
    ImGui::End();
    ImGui::PopStyleVar(2);
}

void GameUI::DrawInGame(const InGameCtx &ctx, ImGuiUI *imGuiUI) {
    const KeyBindings defaults;
    const KeyBindings &controls = ctx.bindings ? *ctx.bindings : defaults;
    auto keyName = [&](GameAction action) { return "[" + controls[action].Label() + "]"; };

    if (ctx.state != PLAYING)
        return;

    if (imGuiUI) imGuiUI->PrepareFrostedGlass();

    const HudScale hudScale;
    const auto *viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::Begin("##gameHUD", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);

    const float vpW = ImGui::GetIO().DisplaySize.x;
    const float vpH = ImGui::GetIO().DisplaySize.y;
    ImDrawList *fg = ImGui::GetWindowDrawList();

    // Weapon images retain their native aspect ratio in every HUD surface.
    auto weaponImage = [&](const std::string &path, float x, float y, float w, float h, int alpha,
                           bool originalColors = false, Skin::Ref skin={}) {
        SDL_Texture *texture = nullptr;
        if (weaponIconCache_) {
            if(skin)texture=weaponIconCache_->skins.get(imGuiUI->renderer,skin,false);
            if(!texture)texture = originalColors ? weaponIconCache_->GetBuy(path) : weaponIconCache_->GetHud(path);
        }
        int tw = 0, th = 0;
        if (!texture || SDL_QueryTexture(texture, nullptr, nullptr, &tw, &th) || tw <= 0 || th <= 0)
            return false;
        const float scale = std::min(w / tw, h / th);
        const float iw = tw * scale, ih = th * scale;
        fg->AddImage((ImTextureID)texture, ImVec2(x + (w - iw) * .5f, y + (h - ih) * .5f),
                     ImVec2(x + (w + iw) * .5f, y + (h + ih) * .5f), ImVec2(0, 0), ImVec2(1, 1),
                     IM_COL32(255, 255, 255, alpha));
        return true;
    };

    {
        if (ctx.inspection > 0 && weaponIconCache_)
            for (const auto &item : ctx.equipment) {
                if (!item.selected || item.slot > 2)
                    continue;
                SDL_Texture *tex =
                    item.skin ? weaponIconCache_->skins.get(imGuiUI->renderer, item.skin, false) : nullptr;
                if (!tex)
                    tex = weaponIconCache_->GetBuy(item.icon);
                int tw = 0, th = 0;
                if (!tex || SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th) || tw <= 0 || th <= 0)
                    break;
                const float t = 1 - ctx.inspection / Presentation::WeaponMotion::inspectionDuration;
                const float lift =
                    Presentation::EaseMotion(t / .155f) * (1 - Presentation::EaseMotion((t - .81f) / .19f));

                float angle = -.12f;
                if (!ctx.reduceMotion) {
                    angle += .115f * std::sin(7 * t) - .22f * (1 - lift);
                    if (ctx.inspectKnife == 1)
                        angle += 6.283185f * (Presentation::EaseMotion(t / .27f) +
                                              Presentation::EaseMotion((t - .64f) / .32f));
                    if (ctx.inspectKnife == 4 || ctx.inspectKnife == 18)
                        angle -= 6.283185f * Presentation::EaseMotion(t / .38f);
                }
                const float cx = vpW * .5f, cy = vpH * (.738f + (ctx.reduceMotion ? 0 : .044f * (1 - lift)));
                const float c = std::cos(angle), s = std::sin(angle);
                // Include the rotated bounds even on ultrawide monitors.
                const float scale = std::min({vpW * .253f / tw, vpH * .15f / th,
                                              vpH * .185f / (std::abs(s) * tw + std::abs(c) * th)}) *
                                    (.82f + .18f * lift);
                const float w = tw * scale, h = th * scale;
                const ImU32 clear = IM_COL32(6, 10, 15, 0);
                const ImU32 shade = IM_COL32(6, 10, 15, int(112 * lift));
                const float x0 = cx - vpW * .19f, x1 = cx + vpW * .19f;
                const float y0 = vpH * .60f, y1 = vpH * .79f, y2 = vpH * .94f;
                fg->AddRectFilledMultiColor({x0, y0}, {cx, y1}, clear, clear, shade, clear);
                fg->AddRectFilledMultiColor({cx, y0}, {x1, y1}, clear, clear, clear, shade);
                fg->AddRectFilledMultiColor({x0, y1}, {cx, y2}, clear, shade, clear, clear);
                fg->AddRectFilledMultiColor({cx, y1}, {x1, y2}, shade, clear, clear, clear);
                auto point = [&](float x, float y, float offset) {
                    return ImVec2(cx + x * w * c - y * h * s, cy + x * w * s + y * h * c + offset);
                };
                auto image = [&](float offset, ImU32 tint) {
                    fg->AddImageQuad((ImTextureID)tex, point(-.5f, -.5f, offset), point(.5f, -.5f, offset),
                                     point(.5f, .5f, offset), point(-.5f, .5f, offset), {0, 0}, {1, 0}, {1, 1},
                                     {0, 1}, tint);
                };
                image(UI(5), IM_COL32(0, 0, 0, int(lift * 118)));
                image(0, IM_COL32(255, 255, 255, int(lift * 255)));
                const float labelY = vpH * .852f;
                const float half =
                    std::max(UI(51), ImGui::CalcTextSize(ctx.weaponName.c_str()).x * .5f + UI(17));
                fg->AddRectFilled({cx - half, labelY - UI(5)}, {cx + half, labelY + UI(26)},
                                  IM_COL32(14, 20, 27, int(183 * lift)), UI(5));
                fg->AddLine({cx - half + UI(6), labelY - UI(5)}, {cx + half - UI(6), labelY - UI(5)},
                            IM_COL32(230, 203, 148, int(184 * lift)), UI(1));
                DrawImGuiTextCentered(imGuiUI, ctx.weaponName.c_str(), labelY, 248, 244, 235, Uint8(255 * lift),
                                      20);
                break;
            }
        const float w = std::min(UI(560), vpW * .56f), x = (vpW - w) * .5f, y = UI(12), h = UI(76);
        fg->AddRectFilled(ImVec2(x - UI(3), y + UI(3)), ImVec2(x + w + UI(3), y + h + UI(5)),
                          IM_COL32(0, 0, 0, 50), UI(10));
        Palette::DrawGlassPanel(fg, ImVec2(x, y), ImVec2(x + w, y + h), Palette::GlassTint(IM_COL32(15, 19, 25, 225)), UI(8));
        fg->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), IM_COL32(255, 255, 255, 27), UI(8));
        const bool deathmatch = ctx.playerTeam == Team::None;
        if (deathmatch) {
            const bool streakFlash = ctx.dmStreak >= 2 && ctx.dmStreakFeedback > 0.0f;
            const std::string title = streakFlash
                ? std::to_string(ctx.dmStreak) + " 连杀   ·   " + std::to_string(ctx.kills) + " 击杀"
                : "死斗   " + std::to_string(ctx.kills) + " 击杀";
            if (streakFlash) {
                const float life = CS2DClientView::DeathmatchStreakSeconds;
                DrawKineticCentered(imGuiUI, title.c_str(), y+UI(15), w-UI(18),
                    27, IM_COL32(255,217,122,255), IM_COL32(231,168,66,255),
                    life-ctx.dmStreakFeedback, life);
                const float normalAlpha = KineticTypography::Smooth(
                    (KineticTypography::ExitSeconds-ctx.dmStreakFeedback) /
                    KineticTypography::ExitSeconds);
                if (normalAlpha > .01f) {
                    const std::string normal = "死斗   " + std::to_string(ctx.kills) + " 击杀";
                    DrawImGuiTextCentered(imGuiUI, normal.c_str(), y+UI(15),
                        231,237,242,static_cast<Uint8>(255.f*normalAlpha),27);
                }
            } else {
                DrawImGuiTextCentered(imGuiUI, title.c_str(), y + UI(15),
                                      231,237,242,255,27);
            }
        } else {
            auto team = [&](Team id, int score, int alive, bool right) {
                const auto accent = GetTeamVisualStyle(id).accent;
                const float left = right ? x + w * .72f : x + UI(18);
                const float scoreX = right ? x + w * .62f : x + w * .30f;
                DrawImGuiText(imGuiUI, id == Team::T ? "T  阵营" : "CT  阵营", left, y + UI(12), accent.r,
                              accent.g, accent.b, 235, 12);
                const std::string value = std::to_string(score);
                DrawImGuiText(imGuiUI, value.c_str(), scoreX, y + UI(9), accent.r, accent.g, accent.b, 255,
                              30);
                const int markers = std::max(5, alive);
                for (int i = 0; i < markers && i < 10; ++i) {
                    const float mx = left + i * UI(12);
                    fg->AddRectFilled(ImVec2(mx, y + UI(35)), ImVec2(mx + UI(7), y + UI(41)),
                                      i < alive ? IM_COL32(accent.r, accent.g, accent.b, 220)
                                                : IM_COL32(255, 255, 255, 30),
                                      UI(2));
                }
                const std::string count = std::to_string(alive) + " 存活";
                DrawImGuiText(imGuiUI, count.c_str(), left, y + UI(48), 143, 158, 173, 255, 12);
            };
            team(Team::T, ctx.scoreT, ctx.aliveT, false);
            team(Team::CT, ctx.scoreCT, ctx.aliveCT, true);
            char timer[24];
            const int remaining =
                ctx.bombPlanted ? static_cast<int>(std::ceil(ctx.bombTimer)) :
                ctx.departureSec > 0 ? ctx.departureSec : ctx.roundRemainingSec;
            snprintf(timer, sizeof(timer), "%02d:%02d", std::max(0, remaining) / 60,
                     std::max(0, remaining) % 60);
            const bool urgent = ctx.bombPlanted || (ctx.departureSec == 0 && remaining <= 10 && remaining > 0);
            DrawImGuiTextCentered(imGuiUI, timer, y + UI(8), urgent ? 242 : 232, urgent ? 123 : 239,
                                  urgent ? 105 : 245, 255, 28);
        }
        const char *phases[] = {"热身", "距出发", "距出发", "交战"};
        std::string subtitle = deathmatch ? "当前连杀 " + std::to_string(ctx.dmStreak) +
                "   ·   个人最佳 " + std::to_string(ctx.dmPersonalBest)
            : "第 " + std::to_string(ctx.roundNumber) + " 回合 · " + phases[std::clamp(ctx.roundPhase, 0, 3)];
        if (ctx.shortMatch) {
            subtitle = ctx.roundNumber == TeamManager::kDeciderRound
                ? std::string("决胜局 · ") + phases[std::clamp(ctx.roundPhase, 0, 3)]
                : "抢5 · " + subtitle;
        }
        DrawImGuiTextCentered(imGuiUI, subtitle.c_str(), y + UI(49), 145, 164, 179, 255, 13);
        if (!ctx.buyHint.empty()) {
            const float cy = y + h + UI(7), cx = vpW * .5f;
            const float half = std::max(UI(106), ImGui::CalcTextSize(ctx.buyHint.c_str()).x * .5f + UI(16));
            fg->AddRectFilled(ImVec2(cx-half, cy), ImVec2(cx+half, cy+UI(26)),
                              IM_COL32(15, 19, 25, 213), UI(6));
            DrawImGuiTextCentered(imGuiUI, ctx.buyHint.c_str(), cy + UI(5),
                                  245, ctx.buyAvailable ? 210 : 132, 111, 255, 14);
        }
    }

    // ---- 左上角雷达下方：教练计划 ----
    if (!ctx.death.active && !ctx.bombSpectating && !ctx.coachReason.empty()) {
        char buf[256];
        snprintf(buf, sizeof(buf), "战术  %s", ctx.coachReason.c_str());
        if (ctx.coachFlash) {
            DrawImGuiText(imGuiUI, buf, UI(12.0f), ImGui::GetIO().DisplaySize.y - UI(134.0f), 255, 245, 170,
                          255, 17); // 刚变更：更亮更大
        } else {
            DrawImGuiText(imGuiUI, buf, UI(12.0f), ImGui::GetIO().DisplaySize.y - UI(134.0f), 255, 225, 140,
                          235, 15);
        }
    }

    // 血量与护甲共用数值列、进度条列及图标尺寸。
    if (!ctx.death.active && !ctx.bombSpectating) {
        const bool armored = ctx.armor > 0;
        const float x = UI(24), width = UI(286);
        const float height = UI(armored ? 82 : 46);
        const float y = vpH - UI(24) - height;
        Palette::DrawGlassPanel(fg, ImVec2(x, y), ImVec2(x + width, y + height), Palette::GlassTint(IM_COL32(15,19,25,215)), UI(7));
        fg->AddRect(ImVec2(x, y), ImVec2(x + width, y + height), IM_COL32(255,255,255,25), UI(7));
        const float healthFraction = ctx.maxHealth > 0 ?
            std::clamp(static_cast<float>(ctx.health) / ctx.maxHealth, 0.0f, 1.0f) : 0;
        const ImU32 healthColor = healthFraction > .6f ? IM_COL32(105,204,132,255) :
            healthFraction > .3f ? IM_COL32(233,192,94,255) : IM_COL32(238,110,99,255);
        auto vitalRow = [&](float top, int value, float fraction, ImU32 color) {
            const std::string number = std::to_string(std::max(0, value));
            DrawImGuiText(imGuiUI, number.c_str(), x + UI(47), top + UI(1), 231,238,243,255,22);
            const float left = x + UI(103), right = x + UI(229), barY = top + UI(10);
            fg->AddRectFilled(ImVec2(left, barY), ImVec2(right, barY + UI(5)), IM_COL32(255,255,255,28), UI(2));
            fg->AddRectFilled(ImVec2(left, barY), ImVec2(left + (right-left)*fraction, barY + UI(5)), color, UI(2));
        };
        const float healthY = y + UI(11);
        vitalRow(healthY, ctx.health, healthFraction, healthColor);
        if (ctx.blastHealth < ctx.health && ctx.maxHealth > 0) {
            const float fraction = std::clamp(float(ctx.blastHealth)/ctx.maxHealth,0.f,healthFraction);
            const float left = x+UI(103), width = UI(126), top = healthY+UI(10);
            const int pulse = int(145+85*std::sin(ImGui::GetTime()*7));
            fg->AddRectFilled({left+width*fraction,top},{left+width*healthFraction,top+UI(5)},
                IM_COL32(245,62,41,pulse));
        }
        // 医疗十字。
        const float iconX = x + UI(16), iconY = healthY + UI(4);
        fg->AddRectFilled(ImVec2(iconX + UI(6), iconY), ImVec2(iconX + UI(12), iconY + UI(18)), healthColor, UI(1));
        fg->AddRectFilled(ImVec2(iconX, iconY + UI(6)), ImVec2(iconX + UI(18), iconY + UI(12)), healthColor, UI(1));
        if (armored) {
            const float armorY = y + UI(47);
            const ImU32 armorColor = IM_COL32(139,193,230,255);
            vitalRow(armorY, ctx.armor, std::clamp(ctx.armor / 100.0f, 0.0f, 1.0f), armorColor);
            const std::string armorIcon = ctx.helmet ? "cs2d/sprites/armor_helmet_d.png" : "cs2d/sprites/armor_d.png";
            if (!weaponImage(armorIcon, x + UI(11), armorY - UI(2), UI(28), UI(29), 245)) {
            // 护甲背心轮廓，肩带、领口及下摆均保持可辨。
            const float ax = x + UI(15), ay = armorY + UI(3);
            const ImVec2 vest[] = {
                {ax,ay},{ax+UI(5),ay},{ax+UI(7),ay+UI(4)},
                {ax+UI(13),ay+UI(4)},{ax+UI(15),ay},{ax+UI(20),ay},
                {ax+UI(18),ay+UI(8)},{ax+UI(18),ay+UI(20)},
                {ax+UI(2),ay+UI(20)},{ax+UI(2),ay+UI(8)}
            };
            fg->AddPolyline(vest, IM_ARRAYSIZE(vest), armorColor, ImDrawFlags_Closed, UI(1.8f));
            fg->AddLine(ImVec2(ax+UI(6),ay+UI(13)), ImVec2(ax+UI(14),ay+UI(13)), armorColor, UI(1.5f));
            if (ctx.helmet) {
                const float hx = x + UI(258), hy = armorY + UI(13);
                fg->PathArcTo(ImVec2(hx,hy), UI(9), 3.14159265f, 6.2831853f, 16);
                fg->PathLineTo(ImVec2(hx+UI(12),hy+UI(3)));
                fg->PathLineTo(ImVec2(hx-UI(10),hy+UI(3)));
                fg->PathFillConvex(armorColor);
                fg->AddLine(ImVec2(hx-UI(6),hy+UI(4)), ImVec2(hx-UI(4),hy+UI(9)), armorColor, UI(2));
            }
            }
        }
    }

    // 回合提示：横向光阑、分片错位 → 完整字形阅读停顿 → 收束。
    if (!ctx.announcement.empty() && ctx.announcementAlpha > 0.0f) {
        const bool tWon = ctx.announcement == "Terrorists Win";
        const bool ctWon = ctx.announcement == "Counter-Terrorists Win";
        const SDL_Color teamAccent = GetTeamVisualStyle(tWon ? Team::T :
                                                        ctWon ? Team::CT : Team::None).accent;
        const ImU32 accent = tWon || ctWon ?
            IM_COL32(teamAccent.r,teamAccent.g,teamAccent.b,255) : IM_COL32(232,192,110,255);
        const float life = KineticTypography::AnnouncementLifetime(ctx.announcement);
        const float elapsed = ctx.announcementRemaining >= 0.f
            ? life - ctx.announcementRemaining : KineticTypography::EntrySeconds;
        DrawKineticCentered(imGuiUI,ctx.announcement.c_str(),vpH*.36f,
            std::min(vpW*.82f,UI(860)),tWon || ctWon ? 44 : 38,IM_COL32(245,242,226,255),accent,
            elapsed,life,ctx.announcementAlpha,true);
    }

    // 比赛结束提示
    if (ctx.matchOver) {
        DrawImGuiTextCentered(imGuiUI, ctx.matchWinner == Team::None ? "比赛结束  平局" :
            (ctx.matchWinner == Team::CT ? "比赛结束  CT 获胜" : "比赛结束  T 获胜"),
                              ImGui::GetIO().DisplaySize.y * 0.42f, 255, 220, 90, 255, 30);

    }

    // ---- 目标物状态 ----
    // 目标状态背板（没下包时不显示，避免空条）
    if ((ctx.objective == 1 && ctx.bombPlanted) || ctx.objective == 2) {
        const float pw = UI(260.0f);
        const float ph = UI(48.0f);
        const float px = (vpW - pw) * 0.5f;
        const float py = UI(98.0f);
        Palette::DrawGlassPanel(fg, ImVec2(px, py), ImVec2(px + pw, py + ph), Palette::GlassTint(IM_COL32(15, 19, 25, 220)), UI(8.0f));
        fg->AddRect(ImVec2(px, py), ImVec2(px + pw, py + ph), IM_COL32(220, 80, 70, 140), UI(8.0f), 0,
                    std::max(1.0f, UI(1.5f)));
    }

    if (ctx.objective == 1) { // 爆破
        if (ctx.bombPlanted) {
            char buf[64];
            snprintf(buf, sizeof(buf), "C4 已安装");
            // 横幅位置只按「对观看者可见的拆包状态」切换：对手侧位置恒定，
            // 不随拆包开始/结束跳动（否则布局本身就是一条拆包进度侧信道）。
            const bool defusingVisible = ctx.defuseProgress > 0.0f && ctx.defuseVisibleToViewer;
            DrawImGuiTextCentered(imGuiUI, buf, UI(defusingVisible ? 105.0f : 112.0f), 239, 117, 101,
                                  255, 18);
            if (defusingVisible) {
                // 队友侧只给剩余秒数：不显示拆包者名字，也不显示百分比。
                char db[96];
                snprintf(db, sizeof(db), "拆包中 · 剩余 %.1f 秒", ctx.defuseRemaining);
                DrawImGuiTextCentered(imGuiUI, db, UI(127.0f), 147, 204, 229, 255, 14);
            }
        }
    }

    {
        float nextKillY = UI(100);
        const float right = vpW - UI(24);
        const float padding = UI(9), gap = UI(6), height = UI(30);
        const float fontSize = UI(15);
        auto* font = imGuiUI ? imGuiUI->GetFont(15) : nullptr;
        if (!font) font = ImGui::GetFont();
        const auto textWidth = [&](const std::string& text) {
            return std::ceil(font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text.c_str()).x);
        };
        SDL_Texture* headshotIcon = weaponIconCache_
            ? weaponIconCache_->Get("cs2d/sprites/kill_headshot.png") : nullptr;
        if (ctx.killFeed.empty()) {
            killFeedAnimY_.clear();
        } else {
            // 清理已过期条目的 Y 动画缓存，杜绝无界增长
            for (auto it = killFeedAnimY_.begin(); it != killFeedAnimY_.end(); ) {
                const bool alive = std::any_of(ctx.killFeed.begin(), ctx.killFeed.end(),
                    [id = it->first](const auto& e) { return e.id == id; });
                it = alive ? std::next(it) : killFeedAnimY_.erase(it);
            }
        }
        for (const auto& entry : ctx.killFeed) {
            const float yTarget = nextKillY;
            auto [it, inserted] = killFeedAnimY_.emplace(entry.id, yTarget - UI(8));
            const float oldY = it->second;
            const float y = oldY + (yTarget - oldY) * (1 - std::exp(-ImGui::GetIO().DeltaTime * 20));
            it->second = y;
            nextKillY = yTarget + height + UI(5);
            const int alpha = static_cast<int>(255 * std::min(
                std::clamp(entry.life / .65f, 0.0f, 1.0f),
                std::clamp((4.0f - entry.life) / .12f, 0.0f, 1.0f)));

            auto* icon = weaponIconCache_ ? weaponIconCache_->GetHud(entry.icon) : nullptr;
            int sourceW = 0, sourceH = 0;
            if (icon && SDL_QueryTexture(icon, nullptr, nullptr, &sourceW, &sourceH) != 0) icon = nullptr;
            const float iconW = icon && sourceH > 0 ? std::min(UI(52), UI(17) * sourceW / sourceH) : 0.0f;
            const float iconH = iconW > 0 ? iconW * sourceH / sourceW : 0.0f;
            const float badge = entry.headshot
                ? (headshotIcon ? UI(16) : textWidth("爆头")) : 0.0f;
            const float fixed = 2 * padding + gap +
                                (iconW > 0 ? iconW + gap : 0.0f) +
                                (entry.causeWithoutIcon.empty() ? 0.0f : textWidth(entry.causeWithoutIcon) + gap) +
                                (badge > 0 ? badge + gap : 0.0f);
            std::string killer = entry.killer, victim = entry.victim;
            const float nameSpace = std::max(0.0f, vpW - UI(48) - fixed);
            if (textWidth(killer) + textWidth(victim) > nameSpace) {
                const float killerSpace = std::max(nameSpace * .5f, nameSpace - textWidth(victim));
                killer = FitHudText(imGuiUI, killer, killerSpace, 15);
                victim = FitHudText(imGuiUI, victim, std::max(0.0f, nameSpace - textWidth(killer)), 15);
            }
            const float width = fixed + textWidth(killer) + textWidth(victim);
            const float x = right - width;
            fg->AddRectFilled(ImVec2(x, y), ImVec2(right, y + height),
                              IM_COL32(14, 19, 24, alpha * 3 / 4), UI(5));
            if (entry.personal)
                fg->AddRect(ImVec2(x, y), ImVec2(right, y + height),
                            IM_COL32(177, 199, 213, alpha * 2 / 3), UI(5));

            float cursor = x + padding;
            const float textY = y + (height - fontSize) * .5f;
            const auto drawText = [&](const std::string& text, SDL_Color color) {
                fg->AddText(font, fontSize, ImVec2(cursor, textY),
                            IM_COL32(color.r, color.g, color.b, alpha), text.c_str());
                cursor += textWidth(text) + gap;
            };
            drawText(killer, GetTeamVisualStyle(entry.killerTeam).accent);
            if (iconW > 0) {
                const float iconY = y + (height - iconH) * .5f;
                fg->AddImage((ImTextureID)icon, ImVec2(cursor, iconY),
                             ImVec2(cursor + iconW, iconY + iconH), ImVec2(0, 0), ImVec2(1, 1),
                             IM_COL32(255, 255, 255, alpha));
                cursor += iconW + gap;
            }
            if (!entry.causeWithoutIcon.empty())
                drawText(entry.causeWithoutIcon, SDL_Color{218, 226, 232, 255});
            if (badge > 0 && headshotIcon) {
                const float badgeY = y + (height - badge) * .5f;
                fg->AddImage((ImTextureID)headshotIcon, ImVec2(cursor, badgeY),
                             ImVec2(cursor + badge, badgeY + badge), ImVec2(0, 0), ImVec2(1, 1),
                             IM_COL32(255, 255, 255, alpha));
                cursor += badge + gap;
            } else if (badge > 0) {
                drawText("爆头", SDL_Color{255, 255, 255, 255});
            }
            drawText(victim, GetTeamVisualStyle(entry.victimTeam).accent);
        }
    }

    if (ctx.showScoreboard) {
        const std::string title = "地图 · " + ctx.mapName;
        // 标题放在雷达底部，保持左上角整图与居中记分板各自完整。
        const float w = ScoreboardMapSize(vpW, vpH);
        const float x = UI(8), y = w + UI(16);
        Palette::DrawGlassPanel(fg, ImVec2(x, y), ImVec2(x + w, y + UI(34)), Palette::GlassTint(IM_COL32(15, 19, 25, 225)), UI(6));
        fg->AddRect(ImVec2(x, y), ImVec2(x + w, y + UI(34)), IM_COL32(133, 162, 185, 65), UI(6));
        DrawImGuiText(imGuiUI, FitHudText(imGuiUI, title, w - UI(24), 16).c_str(),
                      x + UI(12), y + UI(8), 210, 224, 235, 255, 16);
    }

    // ---- 记分板（Tab 按住）----
    if (ctx.showScoreboard) DrawScoreboardPanel(imGuiUI, ctx, vpW, vpH, controls);

    const bool showEquipment = !ctx.death.active && !ctx.bombSpectating;
    if (showEquipment) {
        const float w = UI(260), x = vpW - w - UI(24);
        const float rowH = UI(42), selectedH = UI(68);
        const auto selected = std::find_if(ctx.equipment.begin(), ctx.equipment.end(),
            [](const InGameCtx::EquipmentView& item) { return item.selected; });
        const std::string selectedIcon = selected != ctx.equipment.end() ? selected->icon : "";
        reloadCompleteFlash_ = std::max(0.0f, reloadCompleteFlash_ - ImGui::GetIO().DeltaTime);
        if (previousReloading_ && !ctx.reloading && ctx.health > 0 && ctx.ammo > previousAmmo_ &&
            selectedIcon == previousWeaponIcon_) reloadCompleteFlash_ = .22f;
        if (ctx.health <= 0 || selectedIcon != previousWeaponIcon_) reloadCompleteFlash_ = 0;
        previousReloading_ = ctx.reloading;
        previousAmmo_ = ctx.ammo;
        previousWeaponIcon_ = selectedIcon;
        std::vector<const InGameCtx::EquipmentView*> grenades;
        std::vector<InGameCtx::EquipmentView> rows;
        for (const auto& item : ctx.equipment) {
            if (item.slot != 3) {
                rows.push_back(item);
                continue;
            }
            if (grenades.empty()) {
                const auto slot4Binding = controls[GameAction::Slot4];
                const std::string slot4Label =
                    slot4Binding.device == InputBinding::Device::None ? "" : slot4Binding.Label();
                rows.push_back({"", "grenade-row", slot4Label, 1, false, 3});
            }
            grenades.push_back(&item);
        }
        auto rowHeight = [&](const InGameCtx::EquipmentView& item) {
            if (item.slot == 3) return UI(56);
            return item.selected ? selectedH : rowH;
        };
        float height = UI(44) + (ctx.hasDefuseKit ? UI(40) : 0);
        for (const auto& item : rows) height += rowHeight(item);
        const float blend = 1 - std::exp(-ImGui::GetIO().DeltaTime * 18);
        if (equipmentPanelHeight_ <= 0)
            equipmentPanelHeight_ = height;
        equipmentPanelHeight_ += (height - equipmentPanelHeight_) * blend;
        for (auto &row : equipmentAnimations_)
            row.present = false;
        float targetY = vpH - UI(24) - height;
        for (const auto &item : rows) {
            auto found =
                std::find_if(equipmentAnimations_.begin(), equipmentAnimations_.end(),
                             [&](const EquipmentAnimation &row) { return row.item.icon == item.icon; });
            if (found == equipmentAnimations_.end()) {
                equipmentAnimations_.push_back({item, targetY + UI(8), 0, true});
                found = equipmentAnimations_.end() - 1;
            }
            found->item = item;
            found->present = true;
            found->y += (targetY - found->y) * blend;
            targetY += rowHeight(item);
        }
        for (auto &row : equipmentAnimations_) {
            if (!row.present) row.item.selected=false;
            row.alpha += ((row.present ? 1.f : 0.f) - row.alpha) * blend;
        }
        equipmentAnimations_.erase(
            std::remove_if(equipmentAnimations_.begin(), equipmentAnimations_.end(),
                           [](const EquipmentAnimation &row) { return !row.present && row.alpha < .01f; }),
            equipmentAnimations_.end());
        float y = vpH - UI(24) - equipmentPanelHeight_;
        fg->AddRectFilled(ImVec2(x - UI(1), y - UI(1)), ImVec2(x + w + UI(1), vpH - UI(23)),
                          IM_COL32(0, 0, 0, 55), UI(8));
        Palette::DrawGlassPanel(fg, ImVec2(x, y), ImVec2(x + w, vpH - UI(24)), Palette::GlassTint(IM_COL32(15, 19, 25, 205)), UI(8));
        fg->AddRect(ImVec2(x, y), ImVec2(x + w, vpH - UI(24)), IM_COL32(255, 255, 255, 22), UI(8));
        for (const auto &row : equipmentAnimations_) {
            const auto &item = row.item;
            const float y = row.y;
            const int alpha = static_cast<int>(255 * row.alpha);
            const float h = rowHeight(item);
            if (item.slot == 3) {
                const bool hasSlotKey = !item.binding.empty();
                if (hasSlotKey) {
                    DrawImGuiText(imGuiUI, FitHudText(imGuiUI, item.binding, UI(21), 12).c_str(),
                                  x + UI(10), y + UI(20), 119, 139, 154, alpha, 12);
                }
                const float startX = hasSlotKey ? (x + UI(32)) : (x + UI(10));
                const float rowSpan = hasSlotKey ? (w - UI(44)) : (w - UI(20));
                const float cellW = rowSpan / std::max(4, static_cast<int>(grenades.size()));
                for (size_t i = 0; i < grenades.size(); ++i) {
                    const auto& grenade = *grenades[i];
                    const float left = startX + cellW * i;
                    if (grenade.selected) {
                        fg->AddRectFilled(ImVec2(left, y + UI(5)), ImVec2(left + cellW - UI(3), y + h - UI(5)),
                                          IM_COL32(102,134,153,55), UI(4));
                        fg->AddLine(ImVec2(left + UI(6), y + h - UI(5)),
                                    ImVec2(left + cellW - UI(9), y + h - UI(5)), IM_COL32(166,210,232,alpha), UI(2));
                    }
                    weaponImage(grenade.icon, left + UI(5), y + UI(10), cellW - UI(13), UI(36),
                                static_cast<int>((grenade.selected ? 255 : 190) * row.alpha), true);
                }
                continue;
            }
            if (item.selected) {
                fg->AddRectFilled(ImVec2(x + UI(4), y + UI(3)), ImVec2(x + w - UI(4), y + h - UI(3)),
                                  IM_COL32(102, 134, 153, static_cast<int>(42 * row.alpha)), UI(5));
                fg->AddRectFilled(ImVec2(x, y + UI(8)), ImVec2(x + UI(2), y + h - UI(8)),
                                  IM_COL32(166, 210, 232, static_cast<int>(235 * row.alpha)), UI(1));
            }
            weaponImage(item.icon, x + UI(31), y + UI(5), UI(88), UI(31),
                        static_cast<int>((item.selected ? 255 : 185) * row.alpha), true,item.skin);
            fg->PushClipRect(ImVec2(x + UI(123), y), ImVec2(x + w - UI(12), y + rowH), true);
            DrawImGuiText(imGuiUI, FitHudText(imGuiUI, item.name, UI(122), 14).c_str(), x + UI(125),
                          y + UI(9), item.selected ? 238 : 165, item.selected ? 243 : 176,
                          item.selected ? 248 : 187, alpha, 14);
            fg->PopClipRect();
            if (!item.binding.empty()) {
                DrawImGuiText(imGuiUI, FitHudText(imGuiUI, item.binding, UI(21), 12).c_str(), x + UI(10),
                              y + UI(11), 119, 139, 154, alpha * 235 / 255, 12);
            }
            if (item.count > 1) {
                const std::string count = "x" + std::to_string(item.count);
                DrawImGuiText(imGuiUI, count.c_str(), x + w - UI(35), y + UI(25), 174, 194, 208, alpha, 12);
            }
            if (item.selected && ctx.magazineSize > 0) {
                const std::string ammo = std::to_string(ctx.ammo) + " / " + std::to_string(ctx.reserveAmmo);
                DrawImGuiText(imGuiUI, ammo.c_str(), x + UI(125), y + UI(32), ctx.ammo ? 231 : 239,
                              ctx.ammo ? 237 : 116, ctx.ammo ? 243 : 100, alpha, 22);
                if (ctx.reloading || reloadCompleteFlash_ > 0) {
                    const float left = x + UI(125), right = x + w - UI(12), top = y + UI(59);
                    const float progress = ctx.reloading ? ctx.reloadProgress : 1.0f;
                    fg->AddRectFilled(ImVec2(left, top), ImVec2(right, top + UI(3)), IM_COL32(255,255,255,35), UI(2));
                    fg->AddRectFilled(ImVec2(left, top), ImVec2(left + (right-left)*progress, top + UI(3)),
                        IM_COL32(242, 201, 111, ctx.reloading ? alpha : static_cast<int>(255*reloadCompleteFlash_/.22f)), UI(2));
                }
            }
        }
        y = vpH - UI(24) - UI(44) - UI(40);
        if (ctx.hasDefuseKit) {
            fg->AddLine(ImVec2(x + UI(12), y), ImVec2(x + w - UI(12), y), IM_COL32(255, 255, 255, 22));
            weaponImage("cs2d/sprites/defuse_kit_d.png", x + UI(35), y + UI(7), UI(70), UI(26), 220, true);
            DrawImGuiText(imGuiUI, "拆包钳", x + UI(125), y + UI(12), 160, 194, 214, 255, 14);
        }
    }

    const auto& payout = ctx.payout;
    if (showEquipment || payout.active) {
        const float w = UI(260), x = vpW - w - UI(24), y = vpH - UI(68);
        if (!showEquipment)
            Palette::DrawGlassPanel(fg, ImVec2(x, y), ImVec2(x + w, y + UI(44)),
                                    Palette::GlassTint(IM_COL32(15, 19, 25, 205)), UI(8));
        const bool buying = ctx.buyAvailable;
        const float pulse = buying ? .75f + .25f * std::sin(static_cast<float>(ImGui::GetTime()) * 3) : .55f;
        fg->AddLine(ImVec2(x + UI(12), y), ImVec2(x + w - UI(12), y),
                    IM_COL32(235, 192, 106, int(70 * pulse + 160 * payout.glow)));
        if (payout.active)
            fg->AddRectFilled(ImVec2(x + UI(4), y + UI(3)), ImVec2(x + w - UI(4), y + UI(41)),
                              IM_COL32(8, 13, 20, int(90 * payout.spread)), UI(5));
        if (payout.glow > 0)
            fg->AddRectFilled(ImVec2(x + UI(4), y + UI(3)), ImVec2(x + w - UI(4), y + UI(41)),
                              IM_COL32(255, 209, 105, int(40 * payout.glow)), UI(5));

        // 左右两项始终相加为实际余额，奖励消失后余额回到原位。
        fg->PushClipRect(ImVec2(x, y), ImVec2(x + w, y + UI(44)), true);
        const std::string money = "$" + std::to_string(ctx.money - payout.remaining);
        const float balanceX = 125 - (93 - 7 * payout.transfer) * payout.spread;
        DrawImGuiText(imGuiUI, money.c_str(), x + UI(balanceX), y + UI(10),
                      Uint8(244 + 11 * payout.glow), Uint8((buying ? 210 : 191) + 43 * payout.glow),
                      Uint8((buying ? 126 : 103) + 85 * payout.glow), payout.active ? 255 : Uint8(190 + 65 * pulse), 24);
        if (payout.remaining > 0) {
            const std::string reward = "+ $" + std::to_string(payout.remaining);
            const float rewardX = 235 - (110 + 10 * payout.transfer) * payout.spread;
            DrawImGuiText(imGuiUI, reward.c_str(), x + UI(rewardX), y + UI(10),
                          118, 240, 169, Uint8(255 * payout.opacity), 24);
        } else if (!ctx.payoutNote.empty()) {
            DrawImGuiText(imGuiUI, ctx.payoutNote.c_str(), x + UI(20), y + UI(14),
                          177, 197, 211, Uint8(255 * (1 - payout.spread)), 16);
        }
        fg->PopClipRect();
    }

    // 提示（换弹等）
    if (ctx.hasNoWeaponHint && !ctx.hintText.empty()) {
        DrawImGuiTextCentered(imGuiUI, ctx.hintText.c_str(), vpH * .70f,
                              ctx.dryFireHint ? 244 : 245, ctx.dryFireHint ? 112 : 200,
                              ctx.dryFireHint ? 99 : 90, 255, 22);
    }

    // 死斗：阵亡后是「原地死亡镜头」，不是观战——给一个明确的等待重生提示
    if (!ctx.death.active && !ctx.spectating && ctx.playerTeam == Team::None && ctx.health <= 0) {
        const float yWait = ImGui::GetIO().DisplaySize.y - UI(96.0f) - UI(26.0f);
        DrawImGuiTextCentered(imGuiUI, "阵亡 · 等待重生", yWait, 240, 128, 118, 240, 22);
    }

    // 开镜档位提示（PIX-8：只读 InGameCtx.scope，不维护第二套状态；镜框由 DrawScopeOverlay 独占）
    if (ctx.scope.active) {
        char scopeBuf[48];
        const float z = (ctx.scope.targetZoomMultiplier > 0.0f) ? ctx.scope.targetZoomMultiplier
                                                                : ctx.scope.zoomMultiplier;
        snprintf(scopeBuf, sizeof(scopeBuf), "%s  %.1f×", ctx.scope.level >= 2 ? "开镜 II" : "开镜 I", z);
        const float y = ImGui::GetIO().DisplaySize.y - UI(96.0f) - UI(24.0f);
        DrawImGuiTextCentered(imGuiUI, scopeBuf, y, 205, 225, 240, 235, 16);
    }

    // 观察者 / C4 底部提示
    {
        const float yBase = ImGui::GetIO().DisplaySize.y - UI(96.0f);
        if (!ctx.c4CarrierName.empty()) {
            const std::string carrierText = "C4 携带者：" + ctx.c4CarrierName;
            DrawImGuiTextCentered(imGuiUI, carrierText.c_str(), yBase - UI(30.0f), 255, 210, 100, 255, 20);
        }
        if (ctx.death.active) {
            // The death card occupies this area until the spectator handoff.
        } else if (ctx.bombSpectating) {
            DrawImGuiTextCentered(imGuiUI, "观战 C4", yBase, 232, 196, 126, 255, 20);
        } else if (ctx.spectating) {
            if (ctx.spectateMode == 1) {
                // 自由视角：视野来自存活队友视锥的并集，没有单一被观战者。
                DrawImGuiTextCentered(imGuiUI, "自由视角  ·  共享队友视野", yBase - UI(4.0f),
                                      255, 225, 140, 255, 20);
                if (ctx.showSpectatorHints)
                    DrawImGuiTextCentered(imGuiUI,
                                          (keyName(GameAction::Spectate) + " 回到跟随 · " +
                                       keyName(GameAction::Forward) + keyName(GameAction::Left) +
                                       keyName(GameAction::Back) + keyName(GameAction::Right) + " 移动镜头 · " +
                                       keyName(GameAction::Fire) + "/" + keyName(GameAction::Scope) + " 切换队友")
                                          .c_str(),
                                      yBase + UI(22.0f), 200, 214, 230, 235, 16);
            } else {
                char nameBuf[96];
                snprintf(nameBuf, sizeof(nameBuf), "观战：%s",
                         ctx.spectateTarget.empty() ? "-" : ctx.spectateTarget.c_str());
                DrawImGuiTextCentered(imGuiUI, nameBuf, yBase - UI(4.0f), 255, 225, 140, 255, 20);
                if (ctx.showSpectatorHints)
                    DrawImGuiTextCentered(imGuiUI,
                                          (keyName(GameAction::Spectate) + " 自由视角 · " +
                                       keyName(GameAction::Fire) + "/" + keyName(GameAction::Scope) +
                                       " 切换队友" +
                                       (ctx.canTakeOver ? " · " + keyName(GameAction::Interact) + " 接管" : ""))
                                          .c_str(),
                                      yBase + UI(22.0f), 195, 210, 220, 220, 14);
            }
        } else if (ctx.holdingC4) {
            DrawImGuiTextCentered(
                imGuiUI,
                ("手持 C4 · " + keyName(GameAction::C4) + " 收起 · " + keyName(GameAction::Drop) + " 丢下")
                    .c_str(),
                yBase, 255, 210, 120, 255, 16);
        } else if (ctx.bombDropped) {
            DrawImGuiTextCentered(
                imGuiUI, ctx.bombIntel ? "C4 上次位置已标在雷达上" : "靠近拾取 C4",
                yBase, 255, 150, 110, 255, 16);
        } else if (ctx.hasC4) {
            if (ctx.plantProgress > 0.0f) {
                char buf[64];
                snprintf(buf, sizeof(buf), "安装 C4  %d%%",
                         static_cast<int>(ctx.plantProgress * 100.0f));
                DrawImGuiTextCentered(imGuiUI, buf, yBase, 255, 190, 90, 255, 18);
            } else {
                DrawImGuiTextCentered(
                    imGuiUI, ("携带 C4  ·  到包点按住 " + keyName(GameAction::Interact) + " 安装").c_str(),
                    yBase, 255, 190, 90, 255, 16);
            }
        }
    }
    if (ctx.death.active) {
        const float elapsed = CS2DGame::DeathFreezeSeconds - ctx.death.remaining;
        const float alpha = std::min(std::clamp(elapsed / .12f, 0.0f, 1.0f),
                                     std::clamp(ctx.death.remaining / .18f, 0.0f, 1.0f));
        const int opacity = static_cast<int>(255 * alpha);
        const float width = std::min(UI(480), vpW - UI(48));
        const float x = (vpW - width) * .5f, y = vpH - UI(128);
        const auto accent = GetTeamVisualStyle(ctx.death.killerTeam).accent;
        Palette::DrawGlassPanel(fg, ImVec2(x,y), ImVec2(x+width,y+UI(96)),
                               IM_COL32(15,19,25,static_cast<int>(220*alpha)), UI(8), alpha);
        fg->AddRect(ImVec2(x,y),ImVec2(x+width,y+UI(96)),IM_COL32(255,255,255,opacity/8),UI(8));
        fg->AddRectFilled(ImVec2(x,y+UI(16)),ImVec2(x+UI(3),y+UI(80)),
                          IM_COL32(accent.r,accent.g,accent.b,opacity),UI(1));
        DrawImGuiText(imGuiUI,"你已阵亡",x+UI(22),y+UI(12),166,180,192,opacity,14);
        DrawImGuiText(imGuiUI,FitHudText(imGuiUI,ctx.death.killer,width-UI(150),23).c_str(),
                      x+UI(22),y+UI(35),accent.r,accent.g,accent.b,opacity,23);
        DrawImGuiText(imGuiUI,ctx.death.weapon.c_str(),x+UI(22),y+UI(69),205,218,229,opacity,14);
        weaponImage(ctx.death.icon,x+width-UI(125),y+UI(29),UI(102),UI(42),opacity);
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

void GameUI::DrawDamageDirections(const std::array<Presentation::DamageDirection, 4>& hits) {
    struct PreparedHit {
        float target;
        float weight;
    };
    std::array<PreparedHit, 4> active{};
    int activeCount = 0;

    const float w = ImGui::GetIO().DisplaySize.x, h = ImGui::GetIO().DisplaySize.y;
    if (w <= 1.0f || h <= 1.0f) return;
    for (const auto& hit : hits) {
        if (hit.remaining <= 0.0f) continue;
        const float dx = std::cos(hit.angle), dy = std::sin(hit.angle);
        const float reach = std::min(w * .5f / std::max(std::abs(dx), .0001f),
                                     h * .5f / std::max(std::abs(dy), .0001f));
        const float x = w * .5f + dx * reach, y = h * .5f + dy * reach;
        float target = 0.0f;
        if (y < .1f) target = x;
        else if (x > w - .1f) target = w + y;
        else if (y > h - .1f) target = w + h + (w - x);
        else target = 2 * w + h + (h - y);
        const float fade = std::clamp(hit.remaining / .2f, 0.0f, 1.0f);
        active[activeCount++] = {target, 140.0f * fade * fade};
    }
    if (activeCount == 0) return;

    auto* draw = ImGui::GetForegroundDrawList();
    const float perimeter = 2 * (w + h);
    const float spread = std::min(w, h) * .15f;
    const float depth = std::min(w, h) * .08f;
    auto edgePosition = [&](float distance) {
        if (distance < w) return ImVec2(distance, 0);
        distance -= w;
        if (distance < h) return ImVec2(w, distance);
        distance -= h;
        if (distance < w) return ImVec2(w - distance, h);
        return ImVec2(0, h - (distance - w));
    };
    auto strength = [&](float distance) {
        float total = 0.0f;
        for (int i = 0; i < activeCount; ++i) {
            const float delta = std::remainder(distance - active[i].target, perimeter) / spread;
            total += active[i].weight * std::exp(-4.5f * delta * delta);
        }
        return std::min(total, 160.0f);
    };
    const float lengths[]={w,h,w,h};
    auto inset = [&](ImVec2 point, float amount) {
        return ImVec2(w*.5f+(point.x-w*.5f)*(1-2*depth*amount/w),
                      h*.5f+(point.y-h*.5f)*(1-2*depth*amount/h));
    };
    float edgeStart=0;
    for (int edge=0;edge<4;++edge) {
        for (int segment=0;segment<64;++segment) {
            const float a=edgeStart+lengths[edge]*segment/64;
            const float b=edgeStart+lengths[edge]*(segment+1)/64;
            const ImVec2 pa=edgePosition(a), pb=edgePosition(b);
            const float alphaA=strength(a), alphaB=strength(b);
            if (alphaA < .5f && alphaB < .5f) continue;
            for (int band=0;band<4;++band) {
                const float u=band/4.0f, v=(band+1)/4.0f;
                const ImVec2 p0 = inset(pa,u), p1 = inset(pb,u);
                const ImVec2 p2 = inset(pb,v), p3 = inset(pa,v);
                const ImU32 colors[]={
                    IM_COL32(220,25,20,static_cast<int>(alphaA*(1-u)*(1-u))),
                    IM_COL32(220,25,20,static_cast<int>(alphaB*(1-u)*(1-u))),
                    IM_COL32(220,25,20,static_cast<int>(alphaB*(1-v)*(1-v))),
                    IM_COL32(220,25,20,static_cast<int>(alphaA*(1-v)*(1-v)))};
                const ImVec2 points[]={p0,p1,p2,p3};
                const ImDrawIdx base=static_cast<ImDrawIdx>(draw->_VtxCurrentIdx);
                draw->PrimReserve(6,4);
                draw->PrimWriteIdx(base); draw->PrimWriteIdx(base+1); draw->PrimWriteIdx(base+2);
                draw->PrimWriteIdx(base); draw->PrimWriteIdx(base+2); draw->PrimWriteIdx(base+3);
                for (int vertex=0;vertex<4;++vertex)
                    draw->PrimWriteVtx(points[vertex],ImGui::GetFontTexUvWhitePixel(),colors[vertex]);
            }
        }
        edgeStart+=lengths[edge];
    }
}

void GameUI::DrawHalftimeOverlay(const HalftimeCtx& ctx) {
    const HudScale hudScale;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 wp = vp->WorkPos;
    const ImVec2 ws = vp->WorkSize;
    if (ws.x <= 1.0f || ws.y <= 1.0f) return;


    ImGui::SetNextWindowPos(wp);
    ImGui::SetNextWindowSize(ws);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::Begin("##halftimeOverlay", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                 ImGuiWindowFlags_NoInputs);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float dur = std::max(0.1f, ctx.duration);
    const float t = std::clamp(ctx.elapsed, 0.0f, dur);
    const float cx = wp.x + ws.x * 0.5f;
    const float cy = wp.y + ws.y * 0.5f;

    auto smooth = [](float v) {
        v = std::clamp(v, 0.0f, 1.0f);
        return v * v * (3.0f - 2.0f * v);
    };
    auto easeOutCubic = [](float v) {
        v = std::clamp(v, 0.0f, 1.0f);
        const float inv = 1.0f - v;
        return 1.0f - inv * inv * inv;
    };
    auto easeInCubic = [](float v) {
        v = std::clamp(v, 0.0f, 1.0f);
        return v * v * v;
    };

    // 1. 全屏动态毛玻璃 + 压暗层 + CS2 风格冷暖氛围边光
    const float bgIn  = smooth(t / 0.45f);
    const float bgOut = 1.0f - smooth((t - 3.55f) / 0.80f);
    const float bgAlpha = std::clamp(bgIn * bgOut, 0.0f, 1.0f);

    if (bgAlpha > 0.005f) {
        if (ctx.cachedMap) {
            const float drift = smooth((t - .45f) / 3.f);
            const float inset = .5f * (1.f - .95f / (.95f + .11f * drift));
            dl->AddImage(reinterpret_cast<ImTextureID>(ctx.cachedMap), wp, ImVec2(wp.x + ws.x, wp.y + ws.y),
                         ImVec2(inset, inset), ImVec2(1.f-inset, 1.f-inset));
            dl->AddRectFilled(wp, ImVec2(wp.x + ws.x, wp.y + ws.y), IM_COL32(8,12,18,158));
        } else if (imGuiUI_ && SDL_GetRenderTarget(imGuiUI_->renderer)) {
            imGuiUI_->PrepareFrostedGlass(t >= .45f && t < 3.45f);
            Palette::DrawGlassPanel(dl, wp, ImVec2(wp.x + ws.x, wp.y + ws.y),
                                    IM_COL32(8, 12, 18, static_cast<int>(158.0f * bgAlpha)), 0.0f, bgAlpha);
        } else {
            dl->AddRectFilled(wp, ImVec2(wp.x + ws.x, wp.y + ws.y),
                              IM_COL32(8, 12, 18, static_cast<int>(188.0f * bgAlpha)));
        }

        const SDL_Color tCol  = GetTeamVisualStyle(Team::T).accent;
        const SDL_Color ctCol = GetTeamVisualStyle(Team::CT).accent;
        const int sideGlowA = static_cast<int>(38.0f * bgAlpha);
        // 左侧暖橙微光（T 阵营侧）
        dl->AddRectFilledMultiColor(
            wp, ImVec2(cx, wp.y + ws.y),
            IM_COL32(tCol.r, tCol.g, tCol.b, sideGlowA),
            IM_COL32(tCol.r, tCol.g, tCol.b, 0),
            IM_COL32(tCol.r, tCol.g, tCol.b, 0),
            IM_COL32(tCol.r, tCol.g, tCol.b, sideGlowA));
        // 右侧冷蓝微光（CT 阵营侧）
        dl->AddRectFilledMultiColor(
            ImVec2(cx, wp.y), ImVec2(wp.x + ws.x, wp.y + ws.y),
            IM_COL32(ctCol.r, ctCol.g, ctCol.b, 0),
            IM_COL32(ctCol.r, ctCol.g, ctCol.b, sideGlowA),
            IM_COL32(ctCol.r, ctCol.g, ctCol.b, sideGlowA),
            IM_COL32(ctCol.r, ctCol.g, ctCol.b, 0));

        // 上下电影暗角，突出中央横幅视觉焦点
        const int vigA = static_cast<int>(115.0f * bgAlpha);
        dl->AddRectFilledMultiColor(
            wp, ImVec2(wp.x + ws.x, wp.y + ws.y * 0.24f),
            IM_COL32(3, 5, 8, vigA), IM_COL32(3, 5, 8, vigA),
            IM_COL32(3, 5, 8, 0),    IM_COL32(3, 5, 8, 0));
        dl->AddRectFilledMultiColor(
            ImVec2(wp.x, wp.y + ws.y * 0.76f), ImVec2(wp.x + ws.x, wp.y + ws.y),
            IM_COL32(3, 5, 8, 0),    IM_COL32(3, 5, 8, 0),
            IM_COL32(3, 5, 8, vigA), IM_COL32(3, 5, 8, vigA));
    }

    // 2. 极简居中标题（「中场休息」 → 「交换阵营」）+ 展开细线
    const float uiOut = 1.0f - easeInCubic((t - 3.95f) / 0.55f);
    const float title1Alpha = smooth((t - 0.05f) / 0.40f) * (1.0f - smooth((t - 1.38f) / 0.22f));
    const float title2Alpha = smooth((t - 1.52f) / 0.28f) * uiOut;
    const float swapRaw = std::clamp((t - 1.45f) / .90f, 0.f, 1.f);
    const float liftCards = smooth(std::min(swapRaw, 1.f-swapRaw) / .38f);
    const float titleBaseY = cy - UI(136.f + 62.f * liftCards);

    if (title1Alpha > 0.01f) {
        const float lift = (1.0f - easeOutCubic((t - 0.05f) / 0.42f)) * UI(14.0f);
        DrawKineticCentered(imGuiUI_,"中场休息",titleBaseY+lift,
            std::min(ws.x*.72f,UI(620)),34,IM_COL32(236,241,248,255),
            IM_COL32(181,202,221,255),t-.05f,1.55f,title1Alpha);
    }
    if (title2Alpha > 0.01f) {
        const float lift = (1.0f - easeOutCubic((t - 1.52f) / 0.30f)) * UI(10.0f);
        DrawKineticCentered(imGuiUI_,"交换阵营",titleBaseY+lift,
            std::min(ws.x*.72f,UI(620)),34,IM_COL32(248,224,162,255),
            IM_COL32(232,192,110,255),t-1.52f,std::max(.1f,dur-1.52f),title2Alpha);
    }

    const float lineExpand = easeOutCubic((t - 0.14f) / 0.45f) * uiOut;
    if (lineExpand > 0.01f) {
        const float halfW = UI(118.0f) * lineExpand;
        const float ly = titleBaseY + UI(48.0f);
        dl->AddRectFilled(ImVec2(cx - halfW, ly), ImVec2(cx + halfW, ly + std::max(1.5f, UI(2.0f))),
                          IM_COL32(232, 192, 110, static_cast<int>(210.0f * lineExpand)));
    }

    // 3. 14° 斜切双色阵营横幅（左右两支队伍实体随分数交叉换位并翻转阵营）
    const float cardW = UI(344.0f);
    const float cardH = UI(106.0f);
    const float skew  = UI(26.0f); // ~13.8° CS2 经典斜切角
    const float baseOffset = UI(218.0f);

    const float slideIn  = easeOutCubic((t - 0.46f) / 0.58f);
    const float slideOut = easeInCubic((t - 3.92f) / 0.62f);
    const float swapEase = smooth(swapRaw);
    const float lockRaw  = std::clamp((t - 2.25f) / 0.62f, 0.0f, 1.0f); // 落锁香槟金扫光
    const float cardAlpha = std::clamp(smooth((t - 0.42f) / 0.25f) * (1.0f - slideOut), 0.0f, 1.0f);

    struct SquadCard {
        Team  beforeTeam;
        Team  afterTeam;
        int   score;
        bool  isPlayer;
        float startSide; // -1 左, +1 右
        float endSide;   // +1 右, -1 左
    };
    // 队伍 A：上半场 T → 下半场 CT（分数保持 beforeScoreT == afterScoreCT）
    // 队伍 B：上半场 CT → 下半场 T（分数保持 beforeScoreCT == afterScoreT）
    const SquadCard squads[2] = {
        { Team::T,  Team::CT, ctx.beforeScoreT,  ctx.beforePlayerTeam == Team::T,  -1.0f, +1.0f },
        { Team::CT, Team::T,  ctx.beforeScoreCT, ctx.beforePlayerTeam == Team::CT, +1.0f, -1.0f },
    };

    auto drawSkewCard = [&](const SquadCard& sq) {
        if (cardAlpha <= 0.01f) return;

        // 水平轨迹：进场 → 定格 → 交叉换位 → 退场
        const float startX = cx + sq.startSide * (baseOffset + (1.0f - slideIn) * UI(440.0f));
        const float endX   = cx + sq.endSide   * (baseOffset + slideOut * UI(480.0f));
        const float cardCx = startX + (endX - startX) * swapEase;

        // 交叉时错层弧线：玩家队走前景上弧，对手走后景下弧，清晰错开不遮挡
        const float arcSin = std::sin(swapRaw * 3.14159265f);
        const float arcY   = liftCards * UI(65.0f) * (sq.isPlayer ? -1.0f : 1.0f);
        const float scale  = 1.0f + arcSin * (sq.isPlayer ? 0.045f : -0.055f);
        const float dim    = sq.isPlayer ? 1.0f : (1.0f - 0.18f * arcSin);

        const float w  = cardW * scale;
        const float h  = cardH * scale;
        const float sk = skew * scale;
        const float x0 = cardCx - w * 0.5f;
        const float y0 = cy + arcY - h * 0.5f;
        const float x1 = x0 + w;
        const float y1 = y0 + h;

        // 过交叉中点（swapRaw >= 0.5）翻转为新阵营色与徽标
        const bool swapped = (swapRaw >= 0.5f);
        const Team activeTeam = swapped ? sq.afterTeam : sq.beforeTeam;
        const bool onRightSide = (swapped ? (sq.endSide > 0.0f) : (sq.startSide > 0.0f));
        TeamVisualStyle st = GetTeamVisualStyle(activeTeam);
        const auto before = GetTeamVisualStyle(sq.beforeTeam).accent;
        const auto after = GetTeamVisualStyle(sq.afterTeam).accent;
        const float flip = smooth((swapRaw - .38f) / .24f);
        const auto blend = [flip](Uint8 a, Uint8 b) { return static_cast<Uint8>(a + (b-a)*flip); };
        st.accent = {blend(before.r,after.r), blend(before.g,after.g), blend(before.b,after.b), 255};

        // 翻面瞬间（0.42..0.58）的一抹柔和白金闪光
        const float flipFlash = std::max(0.0f, 1.0f - std::abs(swapRaw - 0.5f) / 0.10f);
        const float a = cardAlpha * dim;
        const float labelAlpha = a * smooth((std::abs(swapRaw-.5f)-.035f)/.11f);

        // 14° 斜切平行四边形四顶点（上边向右偏 sk/2，下边向左偏 sk/2）
        const ImVec2 poly[4] = {
            ImVec2(x0 + sk * 0.5f, y0),
            ImVec2(x1 + sk * 0.5f, y0),
            ImVec2(x1 - sk * 0.5f, y1),
            ImVec2(x0 - sk * 0.5f, y1)
        };

        // 底部投影
        const ImVec2 shadow[4] = {
            ImVec2(poly[0].x + UI(4.0f), poly[0].y + UI(7.0f)),
            ImVec2(poly[1].x + UI(4.0f), poly[1].y + UI(7.0f)),
            ImVec2(poly[2].x + UI(4.0f), poly[2].y + UI(7.0f)),
            ImVec2(poly[3].x + UI(4.0f), poly[3].y + UI(7.0f))
        };
        dl->AddConvexPolyFilled(shadow, 4, IM_COL32(0, 0, 0, static_cast<int>(110.0f * a)));

        // 深暗底板 + 阵营色侧向柔和着色
        const int bgR = static_cast<int>(18 + st.accent.r * 0.09f + 40.0f * flipFlash);
        const int bgG = static_cast<int>(23 + st.accent.g * 0.09f + 36.0f * flipFlash);
        const int bgB = static_cast<int>(30 + st.accent.b * 0.09f + 24.0f * flipFlash);
        dl->AddConvexPolyFilled(poly, 4, IM_COL32(std::min(255, bgR), std::min(255, bgG), std::min(255, bgB),
                                                  static_cast<int>(236.0f * a)));

        // 外侧 6px 阵营主色斜边条
        const float barW = UI(6.0f) * scale;
        ImVec2 bar[4];
        if (!onRightSide) {
            bar[0] = poly[0];
            bar[1] = ImVec2(poly[0].x + barW, poly[0].y);
            bar[2] = ImVec2(poly[3].x + barW, poly[3].y);
            bar[3] = poly[3];
        } else {
            bar[0] = ImVec2(poly[1].x - barW, poly[1].y);
            bar[1] = poly[1];
            bar[2] = poly[2];
            bar[3] = ImVec2(poly[2].x - barW, poly[2].y);
        }
        dl->AddConvexPolyFilled(bar, 4, IM_COL32(st.accent.r, st.accent.g, st.accent.b,
                                                 static_cast<int>(248.0f * labelAlpha)));

        // 落锁 14° 香槟金斜向扫光（2.25s ~ 2.87s）
        if (lockRaw > 0.0f && lockRaw < 1.0f) {
            const float sweepX = (x0 - UI(60.0f)) + (w + UI(120.0f)) * easeOutCubic(lockRaw);
            const float bandW = UI(46.0f) * scale;
            const float lx0 = std::clamp(sweepX - bandW * 0.5f, x0, x1);
            const float lx1 = std::clamp(sweepX + bandW * 0.5f, x0, x1);
            if (lx1 > lx0 + 1.0f) {
                const float sheenA = std::sin(lockRaw * 3.14159265f) * (sq.isPlayer ? 82.0f : 42.0f) * a;
                const ImVec2 sheen[4] = {
                    ImVec2(lx0 + sk * 0.5f, y0),
                    ImVec2(lx1 + sk * 0.5f, y0),
                    ImVec2(lx1 - sk * 0.5f, y1),
                    ImVec2(lx0 - sk * 0.5f, y1)
                };
                dl->AddConvexPolyFilled(sheen, 4, IM_COL32(252, 224, 152, static_cast<int>(sheenA)));
            }
        }

        // 边框：玩家新阵营落锁后香槟金高亮脉冲，其余精致淡金属描边
        const float playerPulse = (sq.isPlayer && swapped && lockRaw > 0.0f)
            ? std::sin(std::min(1.0f, lockRaw) * 3.14159265f) : 0.0f;
        const bool highlightPlayer = sq.isPlayer && swapped;
        const ImU32 borderCol = highlightPlayer
            ? IM_COL32(240, 200, 114, static_cast<int>((200.0f + 55.0f * playerPulse) * a))
            : IM_COL32(st.accent.r, st.accent.g, st.accent.b, static_cast<int>(115.0f * a));
        dl->AddPolyline(poly, 4, borderCol, ImDrawFlags_Closed,
                        highlightPlayer ? UI(2.2f) : UI(1.2f));

        // 顶部细高光条（玩家侧亮金，对手侧微白）
        dl->AddLine(ImVec2(poly[0].x + UI(8.0f), poly[0].y + UI(1.0f)),
                    ImVec2(poly[1].x - UI(8.0f), poly[1].y + UI(1.0f)),
                    sq.isPlayer
                        ? IM_COL32(246, 208, 124, static_cast<int>((swapped ? 240.0f : 135.0f) * a))
                        : IM_COL32(230, 238, 246, static_cast<int>(45.0f * a)),
                    sq.isPlayer && swapped ? UI(2.5f) : UI(1.2f));

        // 阵营几何徽标（T=暖橙菱形，CT=冷蓝圆环+实心）
        const float badgeR = UI(14.0f) * scale;
        const float badgeX = !onRightSide ? (x0 + UI(42.0f) * scale) : (x1 - UI(42.0f) * scale);
        const float badgeY = y0 + h * 0.5f;
        const ImU32 badgeFill = IM_COL32(st.accent.r, st.accent.g, st.accent.b, static_cast<int>(240.0f * labelAlpha));
        const ImU32 badgeRing = IM_COL32(st.accent.r, st.accent.g, st.accent.b, static_cast<int>(90.0f * labelAlpha));
        if (st.badge == TeamVisualStyle::BadgeShape::Diamond) {
            const ImVec2 outerD[4] = {
                ImVec2(badgeX, badgeY - badgeR * 1.25f), ImVec2(badgeX + badgeR * 1.25f, badgeY),
                ImVec2(badgeX, badgeY + badgeR * 1.25f), ImVec2(badgeX - badgeR * 1.25f, badgeY)
            };
            const ImVec2 innerD[4] = {
                ImVec2(badgeX, badgeY - badgeR * 0.78f), ImVec2(badgeX + badgeR * 0.78f, badgeY),
                ImVec2(badgeX, badgeY + badgeR * 0.78f), ImVec2(badgeX - badgeR * 0.78f, badgeY)
            };
            dl->AddPolyline(outerD, 4, badgeRing, ImDrawFlags_Closed, UI(1.5f));
            dl->AddConvexPolyFilled(innerD, 4, badgeFill);
        } else {
            dl->AddCircle(ImVec2(badgeX, badgeY), badgeR * 1.15f, badgeRing, 24, UI(1.5f));
            dl->AddCircleFilled(ImVec2(badgeX, badgeY), badgeR * 0.72f, badgeFill, 24);
        }

        // 阵营名称 + 极简「你的阵营」微标（仅落锁后的玩家新阵营显示）
        const char* teamLabel = (activeTeam == Team::T) ? "恐怖分子" : "反恐精英";
        ImFont* nameFont = imGuiUI_ ? imGuiUI_->GetFont(23) : ImGui::GetFont();
        if (!nameFont) nameFont = ImGui::GetFont();
        const float nameSz = UI(23.0f) * scale;
        const ImVec2 nSize = nameFont->CalcTextSizeA(nameSz, FLT_MAX, 0.0f, teamLabel);

        const bool showNewTag = sq.isPlayer && swapped;
        const float nameY = showNewTag ? (badgeY - nSize.y * 0.85f) : (badgeY - nSize.y * 0.5f);
        const float nameX = !onRightSide
            ? (badgeX + badgeR + UI(16.0f) * scale)
            : (badgeX - badgeR - UI(16.0f) * scale - nSize.x);
        dl->AddText(nameFont, nameSz, ImVec2(nameX, nameY),
                    IM_COL32(238, 243, 250, static_cast<int>(255.0f * labelAlpha)), teamLabel);

        if (showNewTag) {
            const float tagAlpha = smooth((t - 2.15f) / 0.25f) * a;
            if (tagAlpha > 0.01f) {
                ImFont* tagFont = imGuiUI_ ? imGuiUI_->GetFont(17) : ImGui::GetFont();
                if (!tagFont) tagFont = ImGui::GetFont();
                const float tagSz = UI(16.0f) * scale;
                const char* tagText = "你的阵营";
                const ImVec2 tSize = tagFont->CalcTextSizeA(tagSz, FLT_MAX, 0.0f, tagText);
                const float tagX = !onRightSide ? nameX : (nameX + nSize.x - tSize.x);
                dl->AddText(tagFont, tagSz, ImVec2(tagX, nameY + nSize.y + UI(4.0f) * scale),
                            IM_COL32(244, 206, 122, static_cast<int>(248.0f * tagAlpha)), tagText);
            }
        }

        // 大号比分（靠中心轴一侧，与顶部比分条排布一致）
        char scoreBuf[16];
        std::snprintf(scoreBuf, sizeof(scoreBuf), "%d", sq.score);
        ImFont* scoreFont = imGuiUI_ ? imGuiUI_->GetFont(34) : ImGui::GetFont();
        if (!scoreFont) scoreFont = ImGui::GetFont();
        const float scoreSz = UI(40.0f) * scale;
        const ImVec2 sSize = scoreFont->CalcTextSizeA(scoreSz, FLT_MAX, 0.0f, scoreBuf);
        // Keep each score on a continuous path as the badge changes sides.
        const float scoreSide = sq.startSide * (2.f * smooth((swapRaw - .15f) / .70f) - 1.f);
        const float scoreX = cardCx - .5f * sSize.x + scoreSide * (.5f * (w - sSize.x) - UI(34.f)*scale);
        const float scoreY = badgeY - sSize.y * 0.5f;
        const auto scoreColor = [&](Uint8 channel) {
            return static_cast<int>(channel + (250.f - channel) * flipFlash);
        };
        dl->AddText(scoreFont, scoreSz, ImVec2(scoreX, scoreY),
                    IM_COL32(scoreColor(st.accent.r), scoreColor(st.accent.g), scoreColor(st.accent.b),
                             static_cast<int>(255.f * a)), scoreBuf);
    };

    // 后景对手先画，前景玩家队后画，交叉时自然叠压
    const int backIdx  = squads[0].isPlayer ? 1 : 0;
    const int frontIdx = 1 - backIdx;
    drawSkewCard(squads[backIdx]);
    drawSkewCard(squads[frontIdx]);

    // 4. 中心矢量旋转双向交换图标（卡片掠过正中时自动柔和避让，落锁后再度凸显）
    const float crossDip = 1.f - liftCards;
    const float iconAlpha = cardAlpha * crossDip;
    if (iconAlpha > 0.01f) {
        const float angle = swapEase * 3.14159265f;
        const float cs = std::cos(angle);
        const float sn = std::sin(angle);
        auto rotPt = [&](float lx, float ly) {
            return ImVec2(cx + lx * cs - ly * sn, cy + lx * sn + ly * cs);
        };

        const float ringR = UI(24.0f);
        const float flash = (lockRaw > 0.0f && lockRaw < 1.0f) ? std::sin(lockRaw * 3.14159265f) : 0.0f;
        dl->AddCircleFilled(ImVec2(cx, cy), ringR, IM_COL32(14, 19, 26, static_cast<int>(225.0f * iconAlpha)), 32);
        dl->AddCircle(ImVec2(cx, cy), ringR,
                      IM_COL32(236, 196, 112, static_cast<int>((130.0f + 125.0f * flash) * iconAlpha)),
                      32, UI(1.6f));

        const ImU32 arrowCol = IM_COL32(244, 214, 146, static_cast<int>(245.0f * iconAlpha));
        const float thick = std::max(1.6f, UI(2.0f));
        const float aLen = UI(10.5f);
        const float aOff = UI(4.6f);
        const float head = UI(4.2f);
        // 上箭头（向右）
        dl->AddLine(rotPt(-aLen, -aOff), rotPt(aLen, -aOff), arrowCol, thick);
        dl->AddLine(rotPt(aLen - head, -aOff - head * 0.85f), rotPt(aLen, -aOff), arrowCol, thick);
        dl->AddLine(rotPt(aLen - head, -aOff + head * 0.85f), rotPt(aLen, -aOff), arrowCol, thick);
        // 下箭头（向左）
        dl->AddLine(rotPt(aLen, aOff), rotPt(-aLen, aOff), arrowCol, thick);
        dl->AddLine(rotPt(-aLen + head, aOff - head * 0.85f), rotPt(-aLen, aOff), arrowCol, thick);
        dl->AddLine(rotPt(-aLen + head, aOff + head * 0.85f), rotPt(-aLen, aOff), arrowCol, thick);
    }

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

void GameUI::DrawPractice(const CS2DGame& game, const CS2DRenderer& camera, int w, int h,
                          const KeyBindings& keys, bool showHelp) {
    const HudScale hudScale;
    const auto& t = game.PracticeData();
    const auto* vp = ImGui::GetMainViewport();
    auto* dl = ImGui::GetForegroundDrawList();
    const float sx=vp->Size.x/w, sy=vp->Size.y/h;
    auto pixel = [&](Vec2 v) {
        return ImVec2(vp->Pos.x+(v.x-camera.GetCameraX())*camera.GetZoom()*sx,
                      vp->Pos.y+(v.y-camera.GetCameraY())*camera.GetZoom()*sy);
    };
    const auto cyan = IM_COL32(111,235,225,255), gold = IM_COL32(255,204,104,255);
    const auto dark = IM_COL32(10,20,29,222);
    auto line = [&](ImVec2 a,ImVec2 b,ImU32 color,float thickness) {
        dl->AddLine(a,b,dark,thickness+UI(2));
        dl->AddLine(a,b,color,thickness);
    };
    auto labelText = [&](const char* text, float x, float y, int size, ImU32 color) {
        dl->AddText(imGuiUI_->GetFont(size),UI(size),{x,y},color,text);
    };
    if (game.GetPlayer().flashTimer > 0) return;
    if (t.range) {
        for (int i=0;i<3;++i) {
            const auto& target = t.targets[i];
            auto at = [&](float amount) {
                return pixel({target.pos.x-t.forward.y*amount,target.pos.y+t.forward.x*amount});
            };
            line(at(-23),at(23),IM_COL32(112,131,149,250),UI(11));
            line(at(-Tuning::PlayerSize),at(Tuning::PlayerSize),cyan,UI(9));
            for (int notch=-20; notch<=20; notch+=5) {
                auto mark=at(notch);
                dl->AddLine({mark.x-UI(4)*t.forward.x,mark.y-UI(4)*t.forward.y},mark,dark,UI(1.4f));
            }
            dl->AddCircleFilled(at(0),UI(4),gold);
            if (t.marks) for (auto m:t.group.marks) if (m.target==i) {
                dl->AddCircleFilled(at(m.offset),UI(3),dark);
                dl->AddCircleFilled(at(m.offset),UI(2),IM_COL32(255,98,73,255));
            }
            auto p=at(0);
            const float y=std::min(at(23).y,at(-23).y)-UI(27);
            dl->AddRectFilled({p.x-UI(29),y},{p.x+UI(29),y+UI(20)},dark,UI(4));
            const std::string label = std::string(i==0?"近":i==1?"中":"远")+"  "+std::to_string(target.hits);
            labelText(label.c_str(),p.x-UI(20),y+UI(2),14,IM_COL32(224,245,246,255));
        }
    }
    for (size_t i=1;i<t.path.size();++i) {
        const auto a=pixel(t.path[i-1]), b=pixel(t.path[i]);
        line(a,b,cyan,UI(2));
        const bool end=i+1==t.path.size();
        dl->AddCircleFilled(b,UI(4),end?gold:cyan);
        dl->AddCircle(b,UI(end?12:6),end?gold:cyan,28,UI(2));
    }
    if (t.hasLanding && !t.range) dl->AddCircle(pixel(t.landing),UI(8),gold,24,UI(2));
    const auto k = keys.PracticeKeys();
    std::vector<std::string> rows;
    if (showHelp) {
        rows.push_back(k[4].Label()+(t.range?"  返回跑图":"  进入靶场")+"    "+keys[GameAction::Buy].Label()+"  购买");
        if (t.range) {
            rows.push_back(k[5].Label()+(t.armor?"  有甲":"  无甲")+"    "+k[6].Label()+(t.moving?"  移动靶":"  固定靶"));
            rows.push_back(k[7].Label()+"  弹着点    "+k[3].Label()+"  下一组");
        } else {
            rows.push_back(k[0].Label()+"  保存瞄点    "+k[1].Label()+"  返回");
            rows.push_back(k[2].Label()+"  原位重投    "+k[3].Label()+"  清场");
            rows.push_back(t.qualified ? "已获得「精准反弹」" : "连续两次反弹到同一落点");
            rows.push_back(keys[GameAction::Pause].Label()+"  训练控制 · BOT "+std::to_string(t.bots.size()));
        }
    }
    std::vector<std::pair<size_t,const CS2DSimulation::Training::Group*>> plots;
    if (t.range) {
        auto group = [&](const auto& g, const char* name) {
            if (!g.shots) return;
            char buf[192];
            snprintf(buf,sizeof(buf),"%s  %s  ·  %s  %s",name,WeaponDB::Get(g.gun).name,
                     g.armored?"有甲":"无甲",g.moving?"移动":"固定");
            rows.emplace_back(buf);
            snprintf(buf,sizeof(buf),"命中 %d/%d   伤害 %d   偏移 %.1f",g.hits,g.shots,g.damage,g.worst);
            rows.emplace_back(buf);
            if (t.marks) {
                plots.emplace_back(rows.size(),&g);
                rows.emplace_back();
            }
        };
        group(t.group,"本组");
        group(t.previous,"上组");
    }
    if (t.hintLeft>0 && !t.hint.empty()) rows.push_back(t.hint);
    if (rows.empty()) return;
    const ImVec2 start(vp->Pos.x+vp->Size.x-UI(307),vp->Pos.y+UI(108));
    dl->AddRectFilled(start,{start.x+UI(286),start.y+UI(47+22*rows.size())},dark,UI(7));
    labelText(t.range?"弹道对比":"投掷训练",start.x+UI(14),start.y+UI(10),17,gold);
    for (auto [index,g] : plots) {
        const float y=start.y+UI(44+index*22),center=start.x+UI(143);
        dl->AddRectFilled({center-UI(125),y-UI(7)},{center+UI(125),y+UI(7)},IM_COL32(50,67,80,255),UI(3));
        dl->AddLine({center,y-UI(8)},{center,y+UI(8)},gold,UI(1));
        for (auto m:g->marks) {
            const float mx=center+UI(120)*m.offset/23.f;
            dl->AddCircleFilled({mx,y+UI((m.target-1)*3)},UI(2.4f),
                std::abs(m.offset)<=Tuning::PlayerSize ? cyan : IM_COL32(247,113,92,255));
        }
    }
    for (size_t i=0;i<rows.size();++i)
        labelText(rows[i].c_str(),start.x+UI(14),start.y+UI(36+i*22),15,IM_COL32(210,230,235,255));
}

void GameUI::DrawPracticeControls(CS2DGame& game, Vec2 aim) {
    if (!game.IsPractice()) return;
    const auto* viewport = ImGui::GetMainViewport();
    const float width = std::min(UI(400.f),viewport->WorkSize.x*.34f);
    const float height = std::min(UI(570.f),viewport->WorkSize.y-UI(28.f));
    ImGui::SetNextWindowPos({viewport->WorkPos.x+viewport->WorkSize.x-width-UI(14),
                            viewport->WorkPos.y+(viewport->WorkSize.y-height)*.5f});
    ImGui::SetNextWindowSize({width,height});
    ImGui::PushStyleColor(ImGuiCol_WindowBg,ImVec4(.055f,.085f,.115f,.99f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,UI(8.f));
    const auto flags = ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse;
    if (ImGui::Begin("训练控制##practice_controls",nullptr,flags)) {
        const auto& t = game.PracticeData();
        auto feedback = [&](bool ok,const char* yes,const char* no) {
            practiceControlHint_ = ok ? yes : no;
        };
        auto button = [&](const char* label, float w = 0.f) {
            return Controls::Button(imGuiUI_,label,{w > 0.f ? w : ImGui::GetContentRegionAvail().x,UI(34.f)});
        };
        ImGui::TextDisabled("跑图 / 站桩练习");
        ImGui::Text("BOT 数量：%d / %d",static_cast<int>(t.bots.size()),CS2DSimulation::MaxPracticeBots);
        if (t.range) ImGui::TextWrapped("纸靶训练期间暂停人机。");
        else ImGui::TextWrapped("暂停前瞄准空地，随后可在瞄点放置人机。");
        ImGui::BeginDisabled(t.range);
        const float half = (ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x)*.5f;
        ImGui::BeginDisabled(t.bots.size() >= CS2DSimulation::MaxPracticeBots);
        if (button("+ 附近添加",half)) feedback(game.AddPracticeBotNearby(),"已添加附近 BOT","附近没有安全位置");
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(t.bots.empty());
        if (button("- 删除一个",half)) {
            feedback(game.RemovePracticeBot(t.bots.back().id),"已删除 BOT","删除失败");
        }
        ImGui::EndDisabled();
        ImGui::BeginDisabled(t.bots.size() >= CS2DSimulation::MaxPracticeBots);
        if (button("在瞄点添加 BOT")) feedback(game.AddPracticeBotAt(aim),"已在瞄点添加","瞄点被遮挡、越界或空间不足");
        ImGui::EndDisabled();
        if (std::none_of(t.bots.begin(),t.bots.end(),[&](const auto& b) { return b.id == practiceSelectedBot_; }))
            practiceSelectedBot_ = t.bots.empty() ? kInvalidActorId : t.bots.front().id;
        const std::string selected = practiceSelectedBot_ == kInvalidActorId ? "无 BOT" :
            "训练 BOT " + std::to_string(practiceSelectedBot_);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##practiceTarget",selected.c_str())) {
            for (const auto& bot : t.bots) {
                const std::string name = "训练 BOT " + std::to_string(bot.id);
                if (ImGui::Selectable(name.c_str(),practiceSelectedBot_==bot.id)) practiceSelectedBot_=bot.id;
            }
            ImGui::EndCombo();
        }
        ImGui::BeginDisabled(practiceSelectedBot_ == kInvalidActorId);
        if (button("移至瞄点",half)) feedback(game.MovePracticeBot(practiceSelectedBot_,aim),"BOT 已移动","瞄点空间不足");
        ImGui::SameLine();
        if (button("删除所选",half)) feedback(game.RemovePracticeBot(practiceSelectedBot_),"已删除 BOT","删除失败");
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        bool moving = t.botsMoving;
        if (ImGui::Checkbox("BOT 往复移动",&moving)) game.SetPracticeBotsMoving(moving);
        bool infinite = t.infiniteAmmo;
        if (ImGui::Checkbox("无限弹药，免换弹",&infinite)) game.SetPracticeInfiniteAmmo(infinite);
        ImGui::Spacing();
        ImGui::SeparatorText("场地管理");
        ImGui::BeginDisabled(t.bots.empty());
        if (button("清除全部 BOT")) {
            while (!t.bots.empty()) game.RemovePracticeBot(t.bots.back().id);
            practiceControlHint_="已移除全部人机";
        }
        ImGui::EndDisabled();
        if (button("清除投掷物及效果")) feedback(game.PracticeCommand(CS2DSimulation::Drill::Clear),"已清场","清场失败");
        if (button("重置训练")) {
            const bool ok = game.ResetPractice();
            if (ok) for (int i=0;i<3;++i) if (!game.AddPracticeBotNearby()) break;
            feedback(ok,"已恢复默认人机","无法重置训练");
        }
        if (!practiceControlHint_.empty()) ImGui::TextWrapped("%s",practiceControlHint_.c_str());
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void GameUI::DrawCombatHints(const KeyBindings &bindings) {
    const HudScale hudScale;
    const auto *viewport = ImGui::GetMainViewport();
    const GameAction actions[] = {GameAction::Fire,     GameAction::Scope,      GameAction::Reload,
                                  GameAction::Interact, GameAction::Stealth,    GameAction::Buy,
                                  GameAction::Drop,     GameAction::QuickSwitch, GameAction::TacticalPing,
                                  GameAction::Inspect, GameAction::ToggleHud};
    auto keyLabel = [&](GameAction action) {
        const InputBinding input = bindings[action];
        if (input.device == InputBinding::Device::Mouse) {
            const char *names[] = {"", "左键", "中键", "右键", "侧键 1", "侧键 2"};
            if (input.code >= 1 && input.code <= 5)
                return std::string(names[input.code]);
        }
        return input.Label();
    };
    std::vector<std::string> labels;
    for (GameAction action : actions) {
        const char *name = action == GameAction::QuickSwitch ? "回切" : ActionNames[static_cast<int>(action)];
        labels.push_back(keyLabel(action) + "  " + name);
    }
    std::string slots;
    for (GameAction action :
         {GameAction::Slot1, GameAction::Slot2, GameAction::Slot3, GameAction::Slot4, GameAction::C4}) {
        if (!slots.empty())
            slots += " / ";
        slots += keyLabel(action);
    }
    labels.push_back(slots + "  装备");
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x / 2,
                                   viewport->WorkPos.y + viewport->WorkSize.y - UI(8)),
                            ImGuiCond_Always, ImVec2(.5f, 1));
    ImGui::SetNextWindowBgAlpha(.28f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, UI(6));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(UI(12), UI(7)));
    ImGui::Begin("##combatHints", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoFocusOnAppearing);
    Palette::DrawGlassPanel(ImGui::GetBackgroundDrawList(), ImGui::GetWindowPos(),
        ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowSize().x,
               ImGui::GetWindowPos().y + ImGui::GetWindowSize().y),
        Palette::GlassTint(IM_COL32(15,19,25,170)), UI(6));
    const float maxWidth = std::max(UI(260), viewport->WorkSize.x - UI(640));
    float rowWidth = 0;
    for (const std::string &label : labels) {
        const float width = ImGui::CalcTextSize(label.c_str()).x + UI(16);
        if (rowWidth > 0 && rowWidth + width <= maxWidth)
            ImGui::SameLine(0, UI(16));
        else
            rowWidth = 0;
        ImGui::TextColored(ImVec4(.78f, .83f, .88f, 1), "%s", label.c_str());
        rowWidth += width;
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

void GameUI::DrawNetDiagHud(const NetDiagCtx &ctx) {
    const HudScale hudScale;
    const auto *viewport = ImGui::GetMainViewport();
    if (!viewport) return;

    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - UI(14),
               viewport->WorkPos.y + UI(136)),
        ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(UI(268), 0), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, UI(6));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(UI(11), UI(8)));
    ImGui::Begin("##netDiagHud", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);

    const ImVec2 winPos = ImGui::GetWindowPos();
    const ImVec2 winSize = ImGui::GetWindowSize();
    Palette::DrawGlassPanel(ImGui::GetBackgroundDrawList(), winPos,
        ImVec2(winPos.x + winSize.x, winPos.y + winSize.y),
        Palette::GlassTint(IM_COL32(12, 16, 22, 205)), UI(6));

    auto colorByThreshold = [](float value, float warnAt, float badAt) -> ImVec4 {
        if (value >= badAt) return ImVec4(0.96f, 0.36f, 0.36f, 1.0f);
        if (value >= warnAt) return ImVec4(0.98f, 0.78f, 0.30f, 1.0f);
        return ImVec4(0.45f, 0.90f, 0.56f, 1.0f);
    };

    const ImVec4 labelCol(0.68f, 0.75f, 0.84f, 1.0f);
    const ImVec4 infoCol(0.86f, 0.90f, 0.96f, 1.0f);

    ImGui::TextColored(ImVec4(0.42f, 0.84f, 0.98f, 1.0f),
                       "网络诊断 [F3] · %s", ctx.isHost ? "房主" : "客户端");
    ImGui::SameLine(ImGui::GetWindowWidth() - UI(76));
    ImGui::TextColored(ImVec4(0.55f, 0.62f, 0.72f, 1.0f), "#%u", ctx.serverTick);
    ImGui::Separator();

    auto row = [&](const char *label, const ImVec4 &valCol, const char *fmt, auto... args) {
        ImGui::TextColored(labelCol, "%s", label);
        ImGui::SameLine(UI(116));
        ImGui::TextColored(valCol, fmt, args...);
    };

    row("RTT (Ping)", colorByThreshold(ctx.rttMs, 60.0f, 120.0f),
        "%.1f ms", ctx.rttMs);
    row("丢包率", colorByThreshold(ctx.packetLossPct, 0.5f, 3.0f),
        "%.1f%% (乱序 %u)", ctx.packetLossPct, ctx.outOfOrderCount);
    row("上 / 下行", infoCol,
        "%.1f / %.1f KB/s", ctx.uploadKBps, ctx.downloadKBps);
    row("服务端 Tick", colorByThreshold(ctx.serverTickMs, 8.0f, 14.0f),
        "%.2f / 16.67 ms", ctx.serverTickMs);
    row("插值缓冲", infoCol,
        "%.0f ms (%zu 帧)", ctx.interpDelayMs, ctx.bufferedSnaps);
    row("回滚纠偏", ctx.reconcileCount > 0 ? ImVec4(0.98f, 0.78f, 0.30f, 1.0f) : infoCol,
        "%u 次 (%.1f px)", ctx.reconcileCount, ctx.lastCorrectionPx);

    ImGui::End();
    ImGui::PopStyleVar(3);
}

void GameUI::DrawChatHud(const ChatHudCtx &ctx) {
    const HudScale hudScale;
    const auto *viewport = ImGui::GetMainViewport();
    if (!viewport) return;

    // 筛选可见消息：打开输入框时最多展示最近 8 条，关闭时仅展示 10 秒内的消息
    std::vector<const ChatLineView *> visible;
    for (auto it = ctx.lines.rbegin(); it != ctx.lines.rend() && visible.size() < 8u; ++it) {
        if (ctx.inputOpen || it->ageSec < 10.0f) {
            visible.push_back(&(*it));
        }
    }
    if (!ctx.inputOpen && visible.empty()) return;
    std::reverse(visible.begin(), visible.end());

    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x + UI(16), viewport->WorkPos.y + viewport->WorkSize.y - UI(172)),
        ImGuiCond_Always, ImVec2(0.0f, 1.0f));
    ImGui::SetNextWindowSize(ImVec2(UI(390), 0), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, UI(6));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(UI(10), UI(8)));
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings;
    if (!ctx.inputOpen) {
        flags |= ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing;
    }
    ImGui::Begin("##chatHud", nullptr, flags);

    const ImVec2 wp = ImGui::GetWindowPos();
    const ImVec2 ws = ImGui::GetWindowSize();
    Palette::DrawGlassPanel(ImGui::GetBackgroundDrawList(), wp,
        ImVec2(wp.x + ws.x, wp.y + ws.y),
        Palette::GlassTint(IM_COL32(12, 16, 22, ctx.inputOpen ? 210 : 145)), UI(6));

    for (const auto *line : visible) {
        if (line->radio) {
            const float alpha = std::clamp(CS2DClientView::RadioMessageLifetime - line->ageSec, 0.f, 1.f);
            const auto sender = FitHudText(imGuiUI_, line->sender, UI(124), 20);
            ImGui::TextColored(ImVec4(.50f, .88f, .98f, alpha), "[无线电] %s", sender.c_str());
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(.94f, .97f, 1.f, alpha), "%s", line->text.c_str());
            continue;
        }
        const float fade = ctx.inputOpen ? 1.0f : std::clamp((10.0f - line->ageSec) / 2.0f, 0.0f, 1.0f);
        const ImVec4 tagCol = line->teamOnly
            ? (line->team == 2 ? ImVec4(0.45f, 0.82f, 1.0f, fade) : ImVec4(0.98f, 0.78f, 0.35f, fade))
            : ImVec4(0.82f, 0.86f, 0.92f, fade);
        ImGui::TextColored(tagCol, "[%s] %s:",
                           line->teamOnly ? "队伍" : "全局", line->sender.c_str());
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.94f, 0.96f, 0.98f, fade));
        ImGui::TextWrapped("%s", line->text.c_str());
        ImGui::PopStyleColor();
    }

    static char chatBuf[164] = "";
    static bool prevOpen = false;
    if (ctx.inputOpen) {
        if (!prevOpen) {
            chatBuf[0] = '\0';
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::Separator();
        ImGui::TextColored(ctx.teamOnly ? Palette::Ally() : ImVec4(0.98f, 0.78f, 0.30f, 1.0f),
                           "%s", ctx.teamOnly ? "[队伍]" : "[全局]");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(UI(300));
        const bool submitted = ImGui::InputText(
            "##chatInput", chatBuf, sizeof(chatBuf),
            ImGuiInputTextFlags_EnterReturnsTrue);
        // 将输入框屏幕矩形经 SDL 逻辑坐标→窗口坐标转换后同步给系统 IME，确保高 DPI / 缩放下候选框精准贴合
        {
            const ImVec2 rMin = ImGui::GetItemRectMin();
            const ImVec2 rMax = ImGui::GetItemRectMax();
            SDL_Rect imeRect;
            if (imGuiUI_ && imGuiUI_->renderer) {
                int wx0 = 0, wy0 = 0, wx1 = 0, wy1 = 0;
                SDL_Texture* curTarget = SDL_GetRenderTarget(imGuiUI_->renderer);
                if (curTarget) SDL_SetRenderTarget(imGuiUI_->renderer, nullptr);
                SDL_RenderLogicalToWindow(imGuiUI_->renderer, rMin.x, rMin.y, &wx0, &wy0);
                SDL_RenderLogicalToWindow(imGuiUI_->renderer, rMax.x, rMax.y, &wx1, &wy1);
                if (curTarget) SDL_SetRenderTarget(imGuiUI_->renderer, curTarget);
                imeRect.x = wx0;
                imeRect.y = wy0;
                imeRect.w = std::max(1, wx1 - wx0);
                imeRect.h = std::max(1, wy1 - wy0);
            } else {
                imeRect.x = static_cast<int>(std::lround(rMin.x));
                imeRect.y = static_cast<int>(std::lround(rMin.y));
                imeRect.w = std::max(1, static_cast<int>(std::lround(rMax.x - rMin.x)));
                imeRect.h = std::max(1, static_cast<int>(std::lround(rMax.y - rMin.y)));
            }
            SDL_SetTextInputRect(&imeRect);
        }
        if (submitted) {
            std::string msg(chatBuf);
            chatBuf[0] = '\0';
            if (!msg.empty() && ctx.onSend) {
                ctx.onSend(msg, ctx.teamOnly);
            } else if (ctx.onCancel) {
                ctx.onCancel();
            }
        } else if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            chatBuf[0] = '\0';
            if (ctx.onCancel) ctx.onCancel();
        }
    }
    prevOpen = ctx.inputOpen;

    ImGui::End();
    ImGui::PopStyleVar(3);
}

void GameUI::DrawTacticalPingsWorld(const std::vector<TacticalPingView> &pings) {
    if (pings.empty()) return;
    const HudScale hudScale;
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    if (!dl) return;

    const char *labels[4] = {"发现敌人", "集合", "进攻下包", "回防"};
    const ImU32 colors[4] = {
        IM_COL32(246, 78, 78, 255),
        IM_COL32(72, 198, 248, 255),
        IM_COL32(250, 188, 56, 255),
        IM_COL32(94, 224, 134, 255),
    };

    const float tNow = static_cast<float>(ImGui::GetTime());
    for (const auto &p : pings) {
        const int k = std::clamp(p.kind, 0, 3);
        const float lifeFrac = (p.totalSec > 0.0f) ? std::clamp(p.remainingSec / p.totalSec, 0.0f, 1.0f) : 1.0f;
        const float alphaF = std::clamp(p.remainingSec / 1.0f, 0.0f, 1.0f);
        const ImU32 base = colors[k];
        const ImU32 col = (base & 0x00FFFFFFu) | (static_cast<ImU32>(alphaF * 255.0f) << 24);
        const ImU32 ringCol = (base & 0x00FFFFFFu) | (static_cast<ImU32>(alphaF * 170.0f) << 24);

        const ImVec2 c(p.screenX, p.screenY);
        const float pulse = std::fmod(tNow * 1.8f, 1.0f);
        const float outerR = UI(10.0f + pulse * 18.0f);
        dl->AddCircle(c, outerR, ringCol, 28, UI(2.0f));
        dl->AddCircleFilled(c, UI(4.5f), col, 16);

        const float d = UI(9.0f);
        dl->AddLine(ImVec2(c.x - d, c.y), ImVec2(c.x + d, c.y), col, UI(1.6f));
        dl->AddLine(ImVec2(c.x, c.y - d), ImVec2(c.x, c.y + d), col, UI(1.6f));

        std::string caption = std::string(labels[k]) + " · " + p.sender;
        const ImVec2 tSize = ImGui::CalcTextSize(caption.c_str());
        const ImVec2 boxMin(c.x - tSize.x * 0.5f - UI(6), c.y - UI(34));
        const ImVec2 boxMax(c.x + tSize.x * 0.5f + UI(6), c.y - UI(14));
        dl->AddRectFilled(boxMin, boxMax, IM_COL32(12, 16, 22, static_cast<int>(195 * alphaF)), UI(4));
        dl->AddRect(boxMin, boxMax, col, UI(4), 0, UI(1.0f));
        dl->AddText(ImVec2(boxMin.x + UI(6), boxMin.y + UI(2)), col, caption.c_str());
        // 剩余时间细条
        dl->AddRectFilled(
            ImVec2(boxMin.x + UI(2), boxMax.y - UI(2.5f)),
            ImVec2(boxMin.x + UI(2) + (boxMax.x - boxMin.x - UI(4)) * lifeFrac, boxMax.y - UI(0.5f)),
            col, UI(1));
    }
}

void GameUI::DrawPingWheel(const PingWheelCtx& ctx) {
    if (imGuiUI_) imGuiUI_->PrepareFrostedGlass();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    if (!viewport) return;
    const ImVec2 wp = viewport->WorkPos;
    const ImVec2 ws = viewport->WorkSize;

    ImGui::SetNextWindowPos(wp);
    ImGui::SetNextWindowSize(ws);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::Begin("PingWheelRoot", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                 ImGuiWindowFlags_NoBringToFrontOnFocus);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    // 轻压暗遮罩（保留战场可视性）
    dl->AddRectFilled(wp, ImVec2(wp.x + ws.x, wp.y + ws.y), IM_COL32(6, 10, 14, 96));

    const float outerR = std::clamp(std::min(ws.x, ws.y) * 0.25f, UI(150.0f), UI(220.0f));
    RadialWheel::Layout layout;
    layout.centerX     = wp.x + ws.x * 0.5f;
    layout.centerY     = wp.y + ws.y * 0.5f;
    layout.outerRadius = outerR;
    layout.innerRadius = outerR * 0.34f;
    layout.sectorCount = 4;

    std::vector<RadialWheel::SectorItem> items(4);
    items[0].id = "enemy";   items[0].label = "发现敌人"; items[0].subLabel = "高危警报";
    items[0].hasSwatch = true; items[0].swatchColor = IM_COL32(246, 78, 78, 255);
    items[1].id = "regroup"; items[1].label = "集合";     items[1].subLabel = "靠拢集结";
    items[1].hasSwatch = true; items[1].swatchColor = IM_COL32(72, 198, 248, 255);
    items[2].id = "attack";  items[2].label = "进攻下包"; items[2].subLabel = "推进目标";
    items[2].hasSwatch = true; items[2].swatchColor = IM_COL32(250, 188, 56, 255);
    items[3].id = "defend";  items[3].label = "回防";     items[3].subLabel = "收缩协防";
    items[3].hasSwatch = true; items[3].swatchColor = IM_COL32(94, 224, 134, 255);

    const ImGuiIO& io = ImGui::GetIO();
    const RadialWheel::HitResult hit = layout.HitTest(io.MousePos.x, io.MousePos.y);
    int hoveredSector = (hit.region == RadialWheel::HitRegion::Sector) ? hit.sector : -1;
    // 若鼠标划出外圈，仍按方向锁定对应扇区，方便快速甩鼠标松手标点
    if (hit.region == RadialWheel::HitRegion::Outside) {
        const float dx = io.MousePos.x - layout.centerX;
        const float dy = io.MousePos.y - layout.centerY;
        const float step = RadialWheel::kTwoPi / 4.0f;
        const float start0 = -RadialWheel::kPi * 0.5f - step * 0.5f;
        float rel = std::fmod(std::atan2(dy, dx) - start0, RadialWheel::kTwoPi);
        if (rel < 0.0f) rel += RadialWheel::kTwoPi;
        hoveredSector = std::clamp(static_cast<int>(std::floor(rel / step)), 0, 3);
    }
    const bool hoveredCenter = (hit.region == RadialWheel::HitRegion::Center);

    // 交互判定：支持“按住划选松手秒发”、“点击扇区”、“数字键 1-4”以及“右键/Esc/中心取消”
    int selectedKind = -1;
    bool cancelled = false;
    if (ctx.windowFocused) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            cancelled = true;
        } else if (ImGui::IsKeyPressed(ImGuiKey_1, false)) {
            selectedKind = 0;
        } else if (ImGui::IsKeyPressed(ImGuiKey_2, false)) {
            selectedKind = 1;
        } else if (ImGui::IsKeyPressed(ImGuiKey_3, false)) {
            selectedKind = 2;
        } else if (ImGui::IsKeyPressed(ImGuiKey_4, false)) {
            selectedKind = 3;
        } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (hoveredCenter) cancelled = true;
            else if (hoveredSector >= 0) selectedKind = hoveredSector;
        } else if (ctx.triggerReleased) {
            if (hoveredSector >= 0) {
                selectedKind = hoveredSector;
            } else if (ctx.heldSeconds >= 0.22f) {
                cancelled = true; // 长按但停留在中心区松手 -> 取消
            }
            // 短按（<0.22s）且停在中心区 -> 保持轮盘打开，允许玩家接着点击选择
        }
    }

    RadialWheel::DrawStyle style;
    style.ui = imGuiUI_;
    style.opacity = 1.0f;
    style.hoveredSector = hoveredSector;
    style.hoveredCenter = hoveredCenter;
    style.pressedSector = (ImGui::IsMouseDown(ImGuiMouseButton_Left) && hoveredSector >= 0) ? hoveredSector : -1;
    style.pressedCenter = (ImGui::IsMouseDown(ImGuiMouseButton_Left) && hoveredCenter);
    style.kbIndex = -1;
    style.centerIsBack = false;

    if (hoveredCenter) {
        style.centerTitle = "取消标点";
        style.centerSubtitle = "点击或按 Esc";
    } else if (hoveredSector >= 0 && hoveredSector < 4) {
        style.centerTitle = items[hoveredSector].label;
        style.centerSubtitle = "松开或左键发送";
    } else {
        style.centerTitle = "战术标点";
        style.centerSubtitle = ctx.triggerKeyLabel + " / 1-4";
    }

    RadialWheel::DrawWheel(dl, layout, items, style);

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);

    if (cancelled) {
        if (ctx.onCancel) ctx.onCancel();
    } else if (selectedKind >= 0 && selectedKind < 4) {
        if (ctx.onSelect) ctx.onSelect(selectedKind);
    }
}

namespace {

// 通用全屏子页面背景：复用实时 3D / 地图背景图 + 深海军蓝渐变暗罩 + 顶部沙漠金强调线
void DrawSubPageBackdrop(ImDrawList* dl, const ImVec2& wp, const ImVec2& ws, const GameUI::MenuCtx& ctx) {
    if (ctx.backdropTex && ctx.backdropW > 0 && ctx.backdropH > 0) {
        const float texAspect = static_cast<float>(ctx.backdropW) / static_cast<float>(ctx.backdropH);
        const float scrAspect = ws.x / std::max(1.0f, ws.y);
        ImVec2 uv0(0.0f, 0.0f), uv1(1.0f, 1.0f);
        if (texAspect > scrAspect) {
            const float frac = scrAspect / texAspect;
            uv0.x = (1.0f - frac) * 0.5f;
            uv1.x = uv0.x + frac;
        } else {
            const float frac = texAspect / scrAspect;
            uv0.y = (1.0f - frac) * 0.5f;
            uv1.y = uv0.y + frac;
        }
        dl->AddImage(reinterpret_cast<ImTextureID>(ctx.backdropTex),
                     wp, ImVec2(wp.x + ws.x, wp.y + ws.y), uv0, uv1);
        dl->AddRectFilledMultiColor(
            wp, ImVec2(wp.x + ws.x, wp.y + ws.y),
            IM_COL32(7, 11, 16, 224), IM_COL32(7, 11, 16, 224),
            IM_COL32(11, 16, 23, 242), IM_COL32(11, 16, 23, 242));
    } else {
        DrawPageBackdrop(dl, wp, ws);
    }
    dl->AddRectFilled(wp, ImVec2(wp.x + ws.x, wp.y + std::max(2.0f, UI(2.0f))),
                      Palette::U32(Palette::Accent()));
    dl->AddRectFilled(ImVec2(wp.x, wp.y + std::max(2.0f, UI(2.0f))),
                      ImVec2(wp.x + ws.x, wp.y + std::max(4.0f, UI(5.0f))),
                      Palette::U32(ImVec4(0.92f, 0.74f, 0.33f, 0.14f)));
}

void PushTacticalControlTheme() {
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4(0, 0, 0, .65f));
    ImGui::PushStyleColor(ImGuiCol_FrameBg,          ImVec4(0.075f, 0.105f, 0.140f, 0.95f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered,   ImVec4(0.105f, 0.145f, 0.190f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive,    ImVec4(0.125f, 0.170f, 0.220f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_SliderGrab,       ImVec4(0.48f, 0.64f, 0.76f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImVec4(0.66f, 0.80f, 0.90f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_CheckMark,        ImVec4(0.93f, 0.72f, 0.34f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_PopupBg,          ImVec4(0.055f, 0.075f, 0.100f, 0.98f));
    ImGui::PushStyleColor(ImGuiCol_Header,           ImVec4(.16f, .22f, .28f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered,    ImVec4(.22f, .30f, .37f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive,     ImVec4(.28f, .38f, .46f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Text,             ImVec4(0.88f, 0.92f, 0.96f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_Button,           ImVec4(.12f, .15f, .19f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,    ImVec4(.20f, .28f, .35f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,     ImVec4(.26f, .36f, .44f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, UI(4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding,  UI(4.0f));
}

void PopTacticalControlTheme() {
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(15);
}

void DrawTacticalCard(ImGuiUI* ui, ImDrawList* dl, const ImVec2& p0, const ImVec2& p1,
                      ImU32 accent, const char* title, const char* tag, bool hovered = false) {
    const float r = UI(10.0f);
    dl->AddRectFilled(p0, p1, IM_COL32(21, 26, 33, 236), r);
    dl->AddRect(p0, p1, hovered ? IM_COL32(138, 162, 186, 215) : IM_COL32(58, 66, 78, 185),
                r, 0, UI(1.0f));
    dl->AddLine(ImVec2(p0.x + r, p0.y + UI(1.0f)), ImVec2(p1.x - r, p0.y + UI(1.0f)),
                IM_COL32(210, 224, 240, hovered ? 65 : 32), UI(1.0f));
    if (title && title[0]) {
        const bool hasTag = tag && tag[0];
        const float barY = p0.y + UI(hasTag ? 18.0f : 20.0f);
        const float titleY = p0.y + UI(hasTag ? 13.0f : 18.0f);
        dl->AddRectFilled(ImVec2(p0.x + UI(22.0f), barY),
                          ImVec2(p0.x + UI(26.0f), barY + UI(22.0f)), accent, UI(2.0f));
        DrawImGuiText(ui, title, p0.x + UI(34.0f), titleY, 238, 244, 250, 255, 19);
        if (hasTag) {
            DrawImGuiText(ui, tag, p0.x + UI(34.0f), p0.y + UI(37.0f), 116, 138, 160, 225, 12);
        }
    }
}

float DrawPillBadge(ImGuiUI* ui, ImDrawList* dl, float x, float y, const char* text,
                    ImU32 bgCol, ImU32 borderCol, Uint8 tr, Uint8 tg, Uint8 tb, int fontSize = 12) {
    ImFont* font = ui ? ui->GetFont(fontSize) : nullptr;
    if (font) ImGui::PushFont(font);
    const ImVec2 sz = ImGui::CalcTextSize(text);
    const float padX = UI(8.0f);
    const float h = UI(22.0f);
    const float w = sz.x + padX * 2.0f;
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), bgCol, UI(4.0f));
    dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), borderCol, UI(4.0f), 0, UI(1.0f));
    dl->AddText(ImVec2(x + padX, y + (h - sz.y) * 0.5f), IM_COL32(tr, tg, tb, 255), text);
    if (font) ImGui::PopFont();
    return w;
}

void DrawMapPreviewBox(ImDrawList* dl, void* tex, const ImVec2& p0, const ImVec2& p1,
                       ImGuiUI* ui, const char* mapName, const char* badgeText, ImU32 badgeAccent,
                       bool contain = false) {
    const float r = UI(8.0f);
    dl->AddRectFilled(p0, p1, IM_COL32(14, 18, 24, 255), r);
    if (tex) {
        ImVec2 draw0 = p0, draw1 = p1;
        ImVec2 uv0(0.0f, 0.0f), uv1(1.0f, 1.0f);
        int tw = 0, th = 0;
        if (SDL_QueryTexture(static_cast<SDL_Texture*>(tex), nullptr, nullptr, &tw, &th) == 0 &&
            tw > 0 && th > 0) {
            const float bw = std::max(1.0f, p1.x - p0.x);
            const float bh = std::max(1.0f, p1.y - p0.y);
            const float texAspect = static_cast<float>(tw) / static_cast<float>(th);
            const float boxAspect = bw / bh;
            if (contain) {
                if (texAspect > boxAspect) {
                    const float h = bw / texAspect;
                    const float cy = (p0.y + p1.y) * 0.5f;
                    draw0.y = cy - h * 0.5f;
                    draw1.y = cy + h * 0.5f;
                } else {
                    const float w = bh * texAspect;
                    const float cx = (p0.x + p1.x) * 0.5f;
                    draw0.x = cx - w * 0.5f;
                    draw1.x = cx + w * 0.5f;
                }
            } else {
                if (texAspect > boxAspect) {
                    const float frac = boxAspect / texAspect;
                    uv0.x = (1.0f - frac) * 0.5f;
                    uv1.x = uv0.x + frac;
                } else {
                    const float frac = texAspect / boxAspect;
                    uv0.y = (1.0f - frac) * 0.5f;
                    uv1.y = uv0.y + frac;
                }
            }
        }
        dl->AddImageRounded(reinterpret_cast<ImTextureID>(tex), draw0, draw1,
                            uv0, uv1, IM_COL32(255, 255, 255, 240), r);
    }
    // 底部暗角渐变，保证叠加文字清晰可读
    dl->AddRectFilledMultiColor(
        ImVec2(p0.x, p0.y + (p1.y - p0.y) * 0.42f), p1,
        IM_COL32(10, 14, 20, 0), IM_COL32(10, 14, 20, 0),
        IM_COL32(10, 14, 20, 225), IM_COL32(10, 14, 20, 225));
    dl->AddRect(p0, p1, IM_COL32(82, 96, 114, 165), r, 0, UI(1.0f));

    if (badgeText && badgeText[0]) {
        DrawPillBadge(ui, dl, p0.x + UI(12.0f), p0.y + UI(12.0f), badgeText,
                      IM_COL32(15, 20, 28, 215), badgeAccent, 236, 242, 250, 12);
    }
    if (mapName && mapName[0]) {
        DrawImGuiText(ui, mapName, p0.x + UI(14.0f), p1.y - UI(28.0f), 240, 245, 252, 255, 16);
    }
}

} // namespace

// ============================================================================
// 离线训练 / 人机对战 全屏子页面
// ============================================================================
void GameUI::DrawOfflineHubPage(const MenuCtx& ctx, const Actions& actions) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 wp = viewport->WorkPos;
    const ImVec2 ws = viewport->WorkSize;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    auto doClick = [&](const std::function<void()>& fn) {
        if (actions.playClick) actions.playClick();
        if (fn) fn();
    };

    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        doClick([&] { if (actions.goState) actions.goState(MAIN_MENU); });
        return;
    }

    DrawSubPageBackdrop(dl, wp, ws, ctx);
    DrawPageHeader(imGuiUI_, dl, wp, ws, nullptr, "离线模式", nullptr, nullptr);

    PushTacticalControlTheme();

    const float marginX = std::max(UI(44.0f), (ws.x - UI(1240.0f)) * 0.5f);
    const float contentW = ws.x - marginX * 2.0f;
    const float bodyTop = wp.y + UI(120.0f);
    const float footerH = UI(88.0f);
    const float availH = std::max(UI(320.0f), ws.y - UI(120.0f) - footerH);

    const float gap = UI(16.0f);
    const float cardW = (contentW - gap * 3.0f) / 4.0f;
    const float cardH = std::min(UI(360.0f), availH - UI(16.0f));
    const float cardY = bodyTop + std::max(0.0f, (availH - cardH) * 0.38f);

    struct OfflineModeCard {
        const char* title;
        const char* desc;
        const char* btnLabel;
        ImU32 accent;
        Controls::Finish finish;
        int previewIdx;
        std::function<void()> onLaunch;
    };

    const OfflineModeCard cards[4] = {
        {
            "爆破模式",
            "5v5  ·  双包点攻防\n短时赛抢 5，4 局换边\n标准赛抢 13，12 局换边",
            "标准赛",
            IM_COL32(236, 174, 76, 255),
            Controls::Finish::Steel,
            1,
            [&] {
                if (actions.startMatchMode) actions.startMatchMode(static_cast<int>(MatchMode::BombDefusal), false);
            }
        },
        {
            "团队歼灭",
            "5v5  ·  无需拆弹\n消灭对方全队即可赢下回合",
            "开始歼灭",
            IM_COL32(108, 188, 245, 255),
            Controls::Finish::Steel,
            2,
            [&] {
                if (actions.startMatchMode) actions.startMatchMode(static_cast<int>(MatchMode::TeamElimination), false);
            }
        },
        {
            "死斗模式",
            "个人混战  ·  无限重生\n按击杀数排名",
            "开始死斗",
            IM_COL32(90, 218, 130, 255),
            Controls::Finish::Steel,
            0,
            [&] {
                if (actions.startMatchMode) actions.startMatchMode(static_cast<int>(MatchMode::DeathMatch), false);
            }
        },
        {
            "跑图与靶场",
            "30 分钟  ·  全图购买\n练习投掷、瞄准和移动",
            "开始训练",
            IM_COL32(190, 146, 245, 255),
            Controls::Finish::Steel,
            kTrainingMenuScene,
            [&] {
                if (actions.startMatchMode) actions.startMatchMode(static_cast<int>(MatchMode::Practice), false);
            }
        }
    };

    // 低渲染比例下字体有最小烘焙尺寸，四张卡片按最长一行统一缩放。
    const float pad = UI(14);
    const float textInset = pad + UI(13);
    ImGui::PushFont(imGuiUI_ ? imGuiUI_->GetFont(17) : nullptr);
    ImFont* detailFont = ImGui::GetFont();
    float detailSize = ImGui::GetFontSize();
    float maxLine = 1.f;
    for (const auto& card : cards)
        maxLine = std::max(maxLine, ImGui::CalcTextSize(card.desc).x);
    detailSize *= std::min(1.f, (cardW - textInset - pad) / maxLine);
    ImGui::PopFont();

    const ImVec2 mousePos = ImGui::GetIO().MousePos;
    for (int i = 0; i < 4; ++i) {
        const auto& c = cards[i];
        const float x = wp.x + marginX + static_cast<float>(i) * (cardW + gap);
        const ImVec2 p0(x, cardY);
        const ImVec2 p1(x + cardW, cardY + cardH);
        const bool cardHover = (mousePos.x >= p0.x && mousePos.x <= p1.x &&
                                mousePos.y >= p0.y && mousePos.y <= p1.y);

        DrawTacticalCard(imGuiUI_, dl, p0, p1, c.accent, nullptr, nullptr, cardHover);

        // 顶部实景预览图
        const float imgH = std::min(UI(168.0f), cardH * 0.46f);
        void* tex = (c.previewIdx >= 0 && c.previewIdx < kMenuSceneCount && ctx.menuScenePreviews[c.previewIdx])
                  ? ctx.menuScenePreviews[c.previewIdx]
                  : nullptr;
        const char* mapLabel = (c.previewIdx >= 0 && c.previewIdx < kMenuSceneCount)
                             ? kMenuScenes[c.previewIdx].name : "";
        DrawMapPreviewBox(dl, tex,
                          ImVec2(p0.x + pad, p0.y + pad),
                          ImVec2(p1.x - pad, p0.y + pad + imgH),
                          imGuiUI_, mapLabel, nullptr, c.accent, false);

        // 标题与精简说明
        const float titleY = p0.y + pad + imgH + UI(18.0f);
        dl->AddRectFilled(ImVec2(p0.x + pad, titleY + UI(3.0f)),
                          ImVec2(p0.x + pad + UI(4.0f), titleY + UI(24.0f)), c.accent, UI(2.0f));
        DrawImGuiText(imGuiUI_, c.title, p0.x + textInset, titleY - UI(2.0f), 240, 246, 252, 255, 20);
        dl->AddText(detailFont, detailSize, {p0.x + textInset, titleY + UI(30)}, IM_COL32(176,191,207,255), c.desc);

        // 底部全宽启动按钮
        const float btnH = UI(42.0f);
        ImGui::PushID(i + 100);
        ImGui::SetCursorScreenPos(ImVec2(p0.x + pad, p1.y - pad - btnH));
        float buttonWidth = cardW - pad * 2.0f;
        if (i == 0) {
            buttonWidth = (buttonWidth - UI(6.0f)) * 0.5f;
            if (Controls::Button(imGuiUI_, "短时赛", ImVec2(buttonWidth, btnH), Controls::Finish::Steel)) {
                doClick([&] {
                    if (actions.startMatchMode) actions.startMatchMode(static_cast<int>(MatchMode::BombDefusal), true);
                });
            }
            ImGui::SetCursorScreenPos(ImVec2(p1.x - pad - buttonWidth, p1.y - pad - btnH));
        }
        if (Controls::Button(imGuiUI_, c.btnLabel, ImVec2(buttonWidth, btnH), c.finish)) {
            doClick(c.onLaunch);
        }
        ImGui::PopID();
    }

    // 底部操作栏：左返回主菜单，右直接切换人机难度
    const float footerY = wp.y + ws.y - UI(66.0f);
    dl->AddLine(ImVec2(wp.x + marginX, footerY - UI(14.0f)),
                ImVec2(wp.x + marginX + contentW, footerY - UI(14.0f)),
                IM_COL32(62, 72, 86, 150), UI(1.0f));

    ImGui::SetCursorScreenPos(ImVec2(wp.x + marginX, footerY));
    if (Controls::Button(imGuiUI_, "返回主菜单", ImVec2(UI(168.0f), UI(40.0f)), Controls::Finish::Smoke)) {
        doClick([&] { if (actions.goState) actions.goState(MAIN_MENU); });
    }

    const char* diffNames[4] = { "简单", "普通", "困难", "专家" };
    const int curDiff = ctx.settings ? std::clamp(ctx.settings->botDifficulty, 0, 3) : 1;
    const float diffBtnW = UI(74.0f);
    const float diffBtnH = UI(34.0f);
    const float diffGap = UI(6.0f);
    const float groupW = diffBtnW * 4.0f + diffGap * 3.0f;
    const float groupX = wp.x + marginX + contentW - groupW;
    DrawImGuiTextRight(imGuiUI_, "人机难度", groupX - UI(14.0f), footerY + UI(11.0f),
                       172, 190, 210, 245, 15);
    for (int d = 0; d < 4; ++d) {
        ImGui::PushID(200 + d);
        ImGui::SetCursorScreenPos(ImVec2(groupX + static_cast<float>(d) * (diffBtnW + diffGap), footerY + UI(3.0f)));
        const bool sel = (curDiff == d);
        if (Controls::Button(imGuiUI_, diffNames[d], ImVec2(diffBtnW, diffBtnH),
                             sel ? Controls::Finish::Champagne : Controls::Finish::Smoke, sel)) {
            doClick([&] {
                if (actions.setBotDifficulty) actions.setBotDifficulty(d);
            });
        }
        ImGui::PopID();
    }

    PopTacticalControlTheme();
}

// ============================================================================
// 联机爆破（房间列表 / 创建房间 / 快速直连 / 准备大厅）全屏子页面
// ============================================================================
void GameUI::DrawOnlineHubPage(const MenuCtx& ctx, const Actions& actions) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 wp = viewport->WorkPos;
    const ImVec2 ws = viewport->WorkSize;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    auto doClick = [&](const std::function<void()>& fn) {
        if (actions.playClick) actions.playClick();
        if (fn) fn();
    };

    auto mapDisplayName = [](const std::string& mapId) -> const char* {
        for (int i = 0; i < kMapCatalogCount; ++i) {
            if (mapId == kMapCatalog[i].id) return kMapCatalog[i].name;
        }
        return mapId.empty() ? "未知地图" : mapId.c_str();
    };
    auto mapIndexById = [](const std::string& mapId) -> int {
        for (int i = 0; i < kMapCatalogCount; ++i) {
            if (mapId == kMapCatalog[i].id) return i;
        }
        return 1;
    };

    const char* diffLabels[4] = { "简单", "普通", "困难", "专家" };

    // 持久化表单状态
    static int  netTab = 0; // 0=房间列表, 1=创建房间, 2=快速直连
    static int  netMapIdx = 1; // 默认 dust_2
    static int  netPort = 27015;
    static int  netTeam = 1; // 0=T, 1=CT
    static char netIp[64] = "127.0.0.1";
    static char netNick[48] = "Player";
    static char roomNameBuf[64] = "爆破对战";
    static bool cfgUseLlm = false;
    static bool cfgShortMatch = false;
    static char filterName[48] = "";
    static int  filterMapIdx = 0; // 0=全部
    static int  filterPingIdx = 0; // 0=全部, 1=<50, 2=<100, 3=<200

    // ESC 键逐级返回：准备大厅 -> 联机爆破首页 -> 主菜单
    if (!ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        doClick([&] {
            if (ctx.netInLobby) {
                if (actions.disconnectNetworkMatch) actions.disconnectNetworkMatch();
                if (actions.refreshLanRooms) actions.refreshLanRooms();
            } else {
                if (ctx.netConnecting && actions.disconnectNetworkMatch) actions.disconnectNetworkMatch();
                if (actions.goState) actions.goState(MAIN_MENU);
            }
        });
        return;
    }

    DrawSubPageBackdrop(dl, wp, ws, ctx);
    PushTacticalControlTheme();

    const float marginX = std::max(UI(52.0f), (ws.x - UI(1180.0f)) * 0.5f);
    const float contentW = ws.x - marginX * 2.0f;
    const float footerH = UI(84.0f);
    const float footerY = wp.y + ws.y - UI(64.0f);

    if (ctx.netInLobby) {
        // ====================================================================
        // 状态 B：准备大厅（已创建或已加入房间）
        // ====================================================================
        const std::string roomTitle = (ctx.lobbyRoomName.empty() ? "爆破对战" : ctx.lobbyRoomName)
            + (ctx.lobbyShortMatch ? " · 短时赛抢 5" : " · 标准抢 13");
        DrawPageHeader(imGuiUI_, dl, wp, ws, nullptr, roomTitle.c_str(), nullptr, nullptr);

        // 统计大厅人数与准备数
        int ctCount = 0, tCount = 0, ctHumans = 0, tHumans = 0, humanCount = 0, readyCount = 0;
        bool myReady = false;
        int myTeam = 2;
        for (const auto& m : ctx.lobbyMembers) {
            if (m.team == 2) {
                ++ctCount;
                if (m.isHuman) ++ctHumans;
            } else if (m.team == 1) {
                ++tCount;
                if (m.isHuman) ++tHumans;
            }
            if (m.isHuman) {
                ++humanCount;
                if (m.ready || m.isHost) ++readyCount;
            }
            if (m.id == ctx.netLocalActorId) {
                myReady = m.ready;
                myTeam = m.team;
            }
        }
        const int curCtBots = std::clamp(ctx.lobbyCtBotCount, 0, 5);
        const int curTBots  = std::clamp(ctx.lobbyTBotCount, 0, 5);
        const int curDiff   = std::clamp(ctx.lobbyBotDifficulty, 0, 3);

        // 顶部房间规则卡片
        const float cfgTop = wp.y + UI(108.0f);
        const float cfgH = UI(92.0f);
        DrawTacticalCard(imGuiUI_, dl,
                         ImVec2(wp.x + marginX, cfgTop),
                         ImVec2(wp.x + marginX + contentW, cfgTop + cfgH),
                         IM_COL32(236, 174, 76, 255), nullptr, nullptr, false);

        const int curMapIdx = mapIndexById(ctx.lobbyMapId);
        void* mapTex = (curMapIdx >= 0 && curMapIdx < kMapCatalogCount && ctx.inGameMapPreviews[curMapIdx])
                     ? ctx.inGameMapPreviews[curMapIdx]
                     : ((curMapIdx >= 0 && curMapIdx < 3) ? ctx.menuScenePreviews[curMapIdx] : nullptr);
        const ImVec2 thumb0(wp.x + marginX + UI(14.0f), cfgTop + UI(12.0f));
        const ImVec2 thumb1(thumb0.x + UI(108.0f), cfgTop + cfgH - UI(12.0f));
        DrawMapPreviewBox(dl, mapTex, thumb0, thumb1, imGuiUI_, nullptr, nullptr, 0, true);

        const float ctrlX = thumb1.x + UI(18.0f);
        DrawImGuiText(imGuiUI_, "房间规则配置", ctrlX, cfgTop + UI(12.0f), 238, 244, 250, 255, 16);
        char statSummary[128];
        std::snprintf(statSummary, sizeof(statSummary), "%dv%d  ·  %d 名玩家  ·  %d/%d 已准备",
                      ctCount, tCount, humanCount, readyCount, std::max(1, humanCount));
        DrawImGuiTextRight(imGuiUI_, statSummary, wp.x + marginX + contentW - UI(18.0f),
                           cfgTop + UI(14.0f), 112, 214, 152, 245, 14);

        if (ctx.netIsHost) {
            bool shortGame = ctx.lobbyShortMatch;
            ImGui::SetCursorScreenPos(ImVec2(ctrlX + UI(124.0f), cfgTop + UI(9.0f)));
            const bool formatChanged = Controls::Field(imGuiUI_,
                ImGui::Checkbox("短时赛抢 5##lobbyShort", &shortGame), Controls::FieldShape::Square);
            int editMapIdx = curMapIdx;
            int botDiff = curDiff;
            bool useLlm = ctx.lobbyUseLlmCoach;
            bool changed = formatChanged;

            ImGui::SetCursorScreenPos(ImVec2(ctrlX, cfgTop + UI(44.0f)));
            ImGui::SetNextItemWidth(UI(160.0f));
            if (Controls::Field(imGuiUI_, ImGui::BeginCombo("##lobbyMap", kMapCatalog[editMapIdx].name))) {
                for (int i = 0; i < kMapCatalogCount; ++i) {
                    if (ImGui::Selectable(kMapCatalog[i].name, editMapIdx == i)) {
                        editMapIdx = i;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine(0.0f, UI(16.0f));
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(Palette::TextDim(), "人机难度");
            ImGui::SameLine(0.0f, UI(8.0f));
            ImGui::SetNextItemWidth(UI(104.0f));
            if (Controls::Field(imGuiUI_, ImGui::Combo("##lbd", &botDiff, diffLabels, 4))) changed = true;
            ImGui::SameLine(0.0f, UI(16.0f));
            if (Controls::Field(imGuiUI_, ImGui::Checkbox("战术教练##llm", &useLlm), Controls::FieldShape::Square)) changed = true;

            ImGui::SameLine(0.0f, UI(14.0f));
            if (Controls::Button(imGuiUI_, "组队挑战人机##coopAi",
                                 ImVec2(UI(146.0f), UI(28.0f)))) {
                if (actions.updateLobbyConfig) {
                    actions.updateLobbyConfig(
                        "组队挑战人机", kMapCatalog[editMapIdx].id,
                        0, 5, std::max(botDiff, 1), true, shortGame);
                }
                changed = false;
            }

            if (changed && actions.updateLobbyConfig) {
                actions.updateLobbyConfig(
                    ctx.lobbyRoomName, kMapCatalog[editMapIdx].id,
                    curCtBots, curTBots, botDiff, useLlm, shortGame);
            }
        } else {
            float bx = ctrlX;
            const float by = cfgTop + UI(46.0f);
            bx += DrawPillBadge(imGuiUI_, dl, bx, by, mapDisplayName(ctx.lobbyMapId),
                                IM_COL32(34, 46, 62, 230), IM_COL32(108, 188, 245, 190), 228, 240, 252, 13) + UI(10.0f);
            std::string botBadge = "人机难度：" + std::string(diffLabels[curDiff]) +
                                   " · CT " + std::to_string(curCtBots) + " / T " + std::to_string(curTBots);
            bx += DrawPillBadge(imGuiUI_, dl, bx, by, botBadge.c_str(),
                                IM_COL32(36, 42, 52, 230), IM_COL32(96, 114, 134, 180), 208, 220, 234, 13) + UI(10.0f);
            DrawPillBadge(imGuiUI_, dl, bx, by, ctx.lobbyUseLlmCoach ? "战术教练开启" : "默认战术",
                          IM_COL32(36, 42, 52, 230), IM_COL32(236, 174, 76, 170), 238, 214, 152, 13);
        }

        // 主体左右两栏阵营卡片（CT / T，内置房主独立 BOT 增减，支持不平衡阵容）
        const float teamsTop = cfgTop + cfgH + UI(18.0f);
        const float teamsH = std::max(UI(220.0f), (footerY - UI(22.0f)) - teamsTop);
        const float colGap = UI(20.0f);
        const float colW = (contentW - colGap) * 0.5f;

        auto drawTeamPanel = [&](float x, const char* childId, const char* title, const char* tag,
                                 int teamVal, int memberCount, int teamHumans, int teamBots, ImU32 accent) {
            const ImVec2 p0(x, teamsTop);
            const ImVec2 p1(x + colW, teamsTop + teamsH);
            DrawTacticalCard(imGuiUI_, dl, p0, p1, accent, title, tag, false);

            // 标题栏右侧：阵营人数 + 房主 BOT 加减微调（支持不平衡）
            const int maxBotsThisSide = std::max(0, 5 - teamHumans);
            if (ctx.netIsHost && actions.updateLobbyConfig) {
                float rx = p1.x - UI(18.0f);
                const float btnSz = UI(28.0f);
                const float ctrlY = p0.y + UI(17.0f);
                ImGui::PushID(teamVal * 31 + 7);

                rx -= btnSz;
                ImGui::SetCursorScreenPos(ImVec2(rx, ctrlY));
                ImGui::BeginDisabled(teamBots >= maxBotsThisSide);
                if (Controls::Button(imGuiUI_, "+", ImVec2(btnSz, btnSz), Controls::Finish::Steel)) {
                    doClick([&] {
                        const int nextCt = (teamVal == 2) ? (teamBots + 1) : curCtBots;
                        const int nextT  = (teamVal == 1) ? (teamBots + 1) : curTBots;
                        actions.updateLobbyConfig(ctx.lobbyRoomName, ctx.lobbyMapId, nextCt, nextT, curDiff, ctx.lobbyUseLlmCoach, ctx.lobbyShortMatch);
                    });
                }
                ImGui::EndDisabled();

                rx -= (btnSz + UI(6.0f));
                ImGui::SetCursorScreenPos(ImVec2(rx, ctrlY));
                ImGui::BeginDisabled(teamBots <= 0);
                if (Controls::Button(imGuiUI_, "-", ImVec2(btnSz, btnSz), Controls::Finish::Smoke)) {
                    doClick([&] {
                        const int nextCt = (teamVal == 2) ? (teamBots - 1) : curCtBots;
                        const int nextT  = (teamVal == 1) ? (teamBots - 1) : curTBots;
                        actions.updateLobbyConfig(ctx.lobbyRoomName, ctx.lobbyMapId, nextCt, nextT, curDiff, ctx.lobbyUseLlmCoach, ctx.lobbyShortMatch);
                    });
                }
                ImGui::EndDisabled();

                char botCntStr[48];
                std::snprintf(botCntStr, sizeof(botCntStr), "%d/5 · BOT %d", memberCount, teamBots);
                DrawImGuiTextRight(imGuiUI_, botCntStr, rx - UI(10.0f), p0.y + UI(22.0f),
                                   188, 206, 224, 245, 14);
                ImGui::PopID();
            } else {
                char cntStr[48];
                std::snprintf(cntStr, sizeof(cntStr), "%d / 5 · BOT %d", memberCount, teamBots);
                DrawImGuiTextRight(imGuiUI_, cntStr, p1.x - UI(20.0f), p0.y + UI(20.0f),
                                   188, 206, 224, 245, 15);
            }

            dl->AddLine(ImVec2(p0.x + UI(18.0f), p0.y + UI(62.0f)),
                        ImVec2(p1.x - UI(18.0f), p0.y + UI(62.0f)),
                        IM_COL32(62, 74, 88, 145), UI(1.0f));

            ImGui::SetCursorScreenPos(ImVec2(p0.x + UI(14.0f), p0.y + UI(70.0f)));
            ImGui::BeginChild(childId, ImVec2(colW - UI(28.0f), teamsH - UI(84.0f)),
                              false, ImGuiWindowFlags_NoBackground);
            ImDrawList* cdl = ImGui::GetWindowDrawList();
            const float rowW = ImGui::GetContentRegionAvail().x;
            const float rowH = UI(44.0f);

            int rowIdx = 0;
            for (const auto& m : ctx.lobbyMembers) {
                if (m.team != teamVal) continue;
                ImGui::PushID(m.id * 16 + rowIdx++);
                const ImVec2 rp = ImGui::GetCursorScreenPos();
                const ImVec2 rp1(rp.x + rowW, rp.y + rowH);
                const bool isSelf = (m.id == ctx.netLocalActorId);

                const ImU32 rowBg = isSelf ? IM_COL32(34, 52, 68, 235)
                                  : m.isHuman ? IM_COL32(28, 34, 44, 220)
                                              : IM_COL32(22, 26, 32, 165);
                const ImU32 rowBorder = isSelf ? IM_COL32(104, 186, 244, 210)
                                      : m.isHuman ? IM_COL32(64, 78, 94, 175)
                                                  : IM_COL32(48, 56, 66, 110);
                cdl->AddRectFilled(rp, rp1, rowBg, UI(6.0f));
                cdl->AddRect(rp, rp1, rowBorder, UI(6.0f), 0, UI(1.0f));
                cdl->AddRectFilled(ImVec2(rp.x + UI(2.0f), rp.y + UI(8.0f)),
                                   ImVec2(rp.x + UI(5.0f), rp1.y - UI(8.0f)),
                                   m.isHuman ? accent : IM_COL32(84, 96, 112, 160), UI(2.0f));

                float nx = rp.x + UI(16.0f);
                const float textY = rp.y + UI(12.0f);
                if (m.isHuman) {
                    DrawImGuiText(imGuiUI_, m.name.c_str(), nx, textY,
                                  isSelf ? 120 : 236, isSelf ? 236 : 242, isSelf ? 166 : 250, 255, 16);
                    ImFont* f16 = imGuiUI_ ? imGuiUI_->GetFont(16) : nullptr;
                    if (f16) ImGui::PushFont(f16);
                    nx += ImGui::CalcTextSize(m.name.c_str()).x + UI(10.0f);
                    if (f16) ImGui::PopFont();

                    if (m.isHost) {
                        nx += DrawPillBadge(imGuiUI_, cdl, nx, rp.y + UI(11.0f), "房主",
                                            IM_COL32(64, 48, 22, 235), IM_COL32(236, 174, 76, 220),
                                            248, 212, 134, 12) + UI(6.0f);
                    }
                    if (isSelf) {
                        DrawPillBadge(imGuiUI_, cdl, nx, rp.y + UI(11.0f), "你",
                                      IM_COL32(26, 62, 46, 235), IM_COL32(90, 218, 130, 210),
                                      154, 242, 182, 12);
                    }

                    // 右侧：准备状态 + Ping + 踢出按钮
                    float rightEdge = rp1.x - UI(12.0f);
                    if (ctx.netIsHost && !m.isHost && actions.kickLobbyPlayer) {
                        const float kickW = UI(58.0f);
                        ImGui::SetCursorScreenPos(ImVec2(rightEdge - kickW, rp.y + UI(8.0f)));
                        if (Controls::Button(imGuiUI_, "踢出", ImVec2(kickW, UI(28.0f)), Controls::Finish::Danger)) {
                            doClick([&] { actions.kickLobbyPlayer(m.id); });
                        }
                        rightEdge -= (kickW + UI(10.0f));
                    }

                    char pingStr[24];
                    std::snprintf(pingStr, sizeof(pingStr), "%d ms", m.pingMs);
                    const Uint8 pr = m.pingMs < 60 ? 110 : (m.pingMs < 120 ? 246 : 242);
                    const Uint8 pg = m.pingMs < 60 ? 226 : (m.pingMs < 120 ? 198 : 104);
                    const Uint8 pb = m.pingMs < 60 ? 148 : (m.pingMs < 120 ? 84  : 102);
                    DrawImGuiTextRight(imGuiUI_, pingStr, rightEdge, rp.y + UI(14.0f), pr, pg, pb, 245, 13);
                    rightEdge -= UI(60.0f);

                    const bool ready = m.isHost || m.ready;
                    const char* rdyText = ready ? "已准备" : "未准备";
                    DrawPillBadge(imGuiUI_, cdl, rightEdge - UI(58.0f), rp.y + UI(11.0f), rdyText,
                                  ready ? IM_COL32(24, 58, 40, 235) : IM_COL32(34, 40, 48, 220),
                                  ready ? IM_COL32(90, 218, 130, 200) : IM_COL32(80, 92, 108, 160),
                                  ready ? 148 : 156, ready ? 238 : 172, ready ? 176 : 190, 12);
                } else {
                    DrawImGuiText(imGuiUI_, m.name.c_str(), nx, textY, 136, 152, 170, 220, 15);
                    DrawPillBadge(imGuiUI_, cdl, rp1.x - UI(64.0f), rp.y + UI(11.0f), "BOT",
                                  IM_COL32(30, 36, 44, 210), IM_COL32(74, 86, 100, 155),
                                  146, 164, 184, 12);
                }

                ImGui::SetCursorScreenPos(ImVec2(rp.x, rp1.y + UI(8.0f)));
                ImGui::Dummy(ImVec2(rowW, 0.0f));
                ImGui::PopID();
            }
            if (rowIdx == 0) {
                DrawImGuiText(imGuiUI_, "暂无成员",
                              ImGui::GetCursorScreenPos().x + UI(8.0f),
                              ImGui::GetCursorScreenPos().y + UI(18.0f),
                              118, 138, 160, 210, 14);
            }
            ImGui::EndChild();
        };

        drawTeamPanel(wp.x + marginX, "##lobbyCT", "CT 反恐精英", nullptr,
                      2, ctCount, ctHumans, curCtBots, IM_COL32(108, 188, 245, 255));
        drawTeamPanel(wp.x + marginX + colW + colGap, "##lobbyT", "T 恐怖分子", nullptr,
                      1, tCount, tHumans, curTBots, IM_COL32(236, 174, 76, 255));

        // 底部操作栏
        dl->AddLine(ImVec2(wp.x + marginX, footerY - UI(14.0f)),
                    ImVec2(wp.x + marginX + contentW, footerY - UI(14.0f)),
                    IM_COL32(62, 72, 86, 150), UI(1.0f));

        ImGui::SetCursorScreenPos(ImVec2(wp.x + marginX, footerY));
        if (Controls::Button(imGuiUI_, "离开大厅", ImVec2(UI(148.0f), UI(42.0f)), Controls::Finish::Danger)) {
            doClick([&] {
                if (actions.disconnectNetworkMatch) actions.disconnectNetworkMatch();
                if (actions.refreshLanRooms) actions.refreshLanRooms();
                // 保持 mainSubPage_ = OnlineHub，返回上一级联机爆破界面
            });
        }

        float rx = wp.x + marginX + contentW;
        const bool canStartMatch = (ctCount >= 1 && tCount >= 1 && readyCount == humanCount);
        if (ctx.netIsHost) {
            char startLabel[48];
            std::snprintf(startLabel, sizeof(startLabel), "开始 %dv%d 对局", ctCount, tCount);
            const float startW = UI(186.0f);
            rx -= startW;
            ImGui::SetCursorScreenPos(ImVec2(rx, footerY));
            ImGui::BeginDisabled(!canStartMatch);
            if (Controls::Button(imGuiUI_, startLabel, ImVec2(startW, UI(42.0f)), Controls::Finish::Champagne)) {
                doClick([&] { if (actions.startLobbyMatch) actions.startLobbyMatch(); });
            }
            ImGui::EndDisabled();
            if (!canStartMatch) {
                DrawImGuiText(imGuiUI_, (ctCount < 1 || tCount < 1) ? "双方都需要玩家或人机" : "等待队员准备",
                              wp.x + marginX + UI(166.0f), footerY + UI(12.0f),
                              244, 178, 96, 245, 14);
            }
            rx -= UI(12.0f);
        }

        if (!ctx.netIsHost) {
            const float readyW = UI(150.0f);
            rx -= readyW;
            ImGui::SetCursorScreenPos(ImVec2(rx, footerY));
            if (Controls::Button(imGuiUI_, myReady ? "取消准备" : "准备就绪", ImVec2(readyW, UI(42.0f)),
                                 myReady ? Controls::Finish::Smoke : Controls::Finish::Champagne,
                                 myReady)) {
                doClick([&] { if (actions.toggleLobbyReady) actions.toggleLobbyReady(!myReady); });
            }
            rx -= UI(12.0f);
        }
        const float swapW = UI(166.0f);
        rx -= swapW;
        ImGui::SetCursorScreenPos(ImVec2(rx, footerY));
        if (Controls::Button(imGuiUI_, myTeam == 2 ? "切换至 T 阵营" : "切换至 CT 阵营",
                             ImVec2(swapW, UI(42.0f)), Controls::Finish::Steel)) {
            doClick([&] { if (actions.chooseLobbyTeam) actions.chooseLobbyTeam(myTeam == 2 ? 0 : 1); });
        }
    } else {
        // ====================================================================
        // 状态 A：未入房（房间列表 / 创建房间 / 快速直连）
        // ====================================================================
        DrawPageHeader(imGuiUI_, dl, wp, ws, nullptr, "联机爆破", nullptr, nullptr);

        // 顶部大页签导航栏（对齐 LOADOUT 风格）
        const float navY = wp.y + UI(108.0f);
        const float tabW = UI(188.0f);
        const float tabH = UI(40.0f);
        const float tabGap = UI(12.0f);
        const char* tabNames[3] = { "房间列表", "创建房间", "快速直连" };
        for (int t = 0; t < 3; ++t) {
            ImGui::SetCursorScreenPos(ImVec2(wp.x + marginX + static_cast<float>(t) * (tabW + tabGap), navY));
            const bool active = (netTab == t);
            if (Controls::Button(imGuiUI_, tabNames[t], ImVec2(tabW, tabH),
                                 active ? Controls::Finish::Champagne : Controls::Finish::Smoke, active)) {
                doClick([&] {
                    netTab = t;
                    if (t == 0 && actions.refreshLanRooms) actions.refreshLanRooms();
                });
            }
        }

        // 右侧状态摘要
        char lanStat[96];
        std::snprintf(lanStat, sizeof(lanStat), "局域网房间  %zu", ctx.discoveredRooms.size());
        if (netTab==0 && !ctx.discoveredRooms.empty())
            DrawImGuiTextRight(imGuiUI_, lanStat, wp.x + marginX + contentW, navY + UI(11.0f),
                               142, 168, 194, 240, 14);

        const float bodyTop = navY + tabH + UI(18.0f);
        const float statusReserve = ctx.netStatusText.empty() ? 0.0f : UI(34.0f);
        const float bodyH = std::max(UI(260.0f), (footerY - UI(18.0f) - statusReserve) - bodyTop);

        if (netTab == 0) {
            // ---------------- 页签 0：房间列表 ----------------
            const float barH = UI(104.0f);
            DrawTacticalCard(imGuiUI_, dl,
                             ImVec2(wp.x + marginX, bodyTop),
                             ImVec2(wp.x + marginX + contentW, bodyTop + barH),
                             IM_COL32(108, 188, 245, 255), nullptr, nullptr, false);

            // 第一行：筛选条件 + 刷新按钮
            const float r1Y = bodyTop + UI(16.0f);
            ImGui::SetCursorScreenPos(ImVec2(wp.x + marginX + UI(18.0f), r1Y));
            ImGui::SetNextItemWidth(UI(220.0f));
            Controls::Field(imGuiUI_, ImGui::InputTextWithHint("##fltName", "搜索房间", filterName, sizeof(filterName)));

            ImGui::SameLine(0.0f, UI(12.0f));
            ImGui::SetNextItemWidth(UI(155.0f));
            const char* curFltMap = (filterMapIdx == 0) ? "全部地图" : kMapCatalog[filterMapIdx - 1].name;
            if (Controls::Field(imGuiUI_, ImGui::BeginCombo("##fltMap", curFltMap))) {
                if (ImGui::Selectable("全部地图", filterMapIdx == 0)) filterMapIdx = 0;
                for (int i = 0; i < kMapCatalogCount; ++i) {
                    if (ImGui::Selectable(kMapCatalog[i].name, filterMapIdx == i + 1)) filterMapIdx = i + 1;
                }
                ImGui::EndCombo();
            }

            ImGui::SameLine(0.0f, UI(12.0f));
            ImGui::SetNextItemWidth(UI(132.0f));
            const char* pingOpts[4] = { "全部延迟", "< 50 ms", "< 100 ms", "< 200 ms" };
            Controls::Field(imGuiUI_, ImGui::Combo("##fltPing", &filterPingIdx, pingOpts, 4));

            ImGui::SetCursorScreenPos(ImVec2(wp.x + marginX + contentW - UI(144.0f), r1Y - UI(2.0f)));
            if (Controls::Button(imGuiUI_, "刷新列表", ImVec2(UI(126.0f), UI(32.0f)), Controls::Finish::Steel)) {
                doClick([&] { if (actions.refreshLanRooms) actions.refreshLanRooms(); });
            }

            // 第二行：玩家昵称 + 优先阵营
            const float r2Y = bodyTop + UI(58.0f);
            DrawImGuiText(imGuiUI_, "我的昵称", wp.x + marginX + UI(18.0f), r2Y + UI(5.0f), 168, 186, 204, 245, 14);
            ImGui::SetCursorScreenPos(ImVec2(wp.x + marginX + UI(92.0f), r2Y));
            ImGui::SetNextItemWidth(UI(190.0f));
            Controls::Field(imGuiUI_, ImGui::InputText("##brNick", netNick, sizeof(netNick)));

            const float teamX = wp.x + marginX + UI(312.0f);
            DrawImGuiText(imGuiUI_, "优先阵营", teamX, r2Y + UI(5.0f), 168, 186, 204, 245, 14);
            ImGui::SetCursorScreenPos(ImVec2(teamX + UI(74.0f), r2Y - UI(1.0f)));
            if (Controls::Button(imGuiUI_, "CT 防守", ImVec2(UI(96.0f), UI(30.0f)),
                                 netTeam == 1 ? Controls::Finish::Steel : Controls::Finish::Smoke, netTeam == 1)) {
                doClick([&] { netTeam = 1; });
            }
            ImGui::SameLine(0.0f, UI(8.0f));
            if (Controls::Button(imGuiUI_, "T 进攻", ImVec2(UI(96.0f), UI(30.0f)),
                                 netTeam == 0 ? Controls::Finish::Steel : Controls::Finish::Smoke, netTeam == 0)) {
                doClick([&] { netTeam = 0; });
            }

            // 房间列表主体卡片
            const float listTop = bodyTop + barH + UI(16.0f);
            const float listH = std::max(UI(160.0f), bodyTop + bodyH - listTop);
            DrawTacticalCard(imGuiUI_, dl,
                             ImVec2(wp.x + marginX, listTop),
                             ImVec2(wp.x + marginX + contentW, listTop + listH),
                             IM_COL32(236, 174, 76, 255), nullptr, nullptr, false);

            // 表头
            const float hdrY = listTop + UI(14.0f);
            const float cName = wp.x + marginX + UI(26.0f);
            const float cMap  = wp.x + marginX + contentW * 0.28f;
            const float cPlr  = wp.x + marginX + contentW * 0.44f;
            const float cTags = wp.x + marginX + contentW * 0.54f;
            const float cPing = wp.x + marginX + contentW * 0.80f;
            DrawImGuiText(imGuiUI_, "房间名称", cName, hdrY, 126, 148, 170, 235, 13);
            DrawImGuiText(imGuiUI_, "战场地图", cMap,  hdrY, 126, 148, 170, 235, 13);
            DrawImGuiText(imGuiUI_, "人数",     cPlr,  hdrY, 126, 148, 170, 235, 13);
            DrawImGuiText(imGuiUI_, "房间属性", cTags, hdrY, 126, 148, 170, 235, 13);
            DrawImGuiText(imGuiUI_, "延迟",     cPing, hdrY, 126, 148, 170, 235, 13);
            dl->AddLine(ImVec2(wp.x + marginX + UI(16.0f), listTop + UI(40.0f)),
                        ImVec2(wp.x + marginX + contentW - UI(16.0f), listTop + UI(40.0f)),
                        IM_COL32(62, 74, 88, 150), UI(1.0f));

            ImGui::SetCursorScreenPos(ImVec2(wp.x + marginX + UI(14.0f), listTop + UI(48.0f)));
            ImGui::BeginChild("##roomListV2", ImVec2(contentW - UI(28.0f), listH - UI(60.0f)),
                              false, ImGuiWindowFlags_NoBackground);
            ImDrawList* rdl = ImGui::GetWindowDrawList();
            const float rowW = ImGui::GetContentRegionAvail().x;
            const float rowH = UI(50.0f);
            const int maxPingLimit = (filterPingIdx == 1) ? 50 : (filterPingIdx == 2 ? 100 : (filterPingIdx == 3 ? 200 : 99999));
            const std::string fltStr(filterName);
            const ImVec2 mp = ImGui::GetIO().MousePos;

            int shownCount = 0;
            for (std::size_t ri = 0; ri < ctx.discoveredRooms.size(); ++ri) {
                const auto& rm = ctx.discoveredRooms[ri];
                if (!fltStr.empty() && rm.roomName.find(fltStr) == std::string::npos) continue;
                if (filterMapIdx > 0 && rm.mapId != kMapCatalog[filterMapIdx - 1].id) continue;
                if (rm.pingMs > maxPingLimit) continue;
                ++shownCount;

                ImGui::PushID(static_cast<int>(ri));
                const ImVec2 rp = ImGui::GetCursorScreenPos();
                const ImVec2 rp1(rp.x + rowW, rp.y + rowH);
                const bool hov = (mp.x >= rp.x && mp.x <= rp1.x && mp.y >= rp.y && mp.y <= rp1.y);

                rdl->AddRectFilled(rp, rp1, hov ? IM_COL32(34, 42, 54, 235) : IM_COL32(26, 32, 40, 215), UI(7.0f));
                rdl->AddRect(rp, rp1, hov ? IM_COL32(126, 154, 182, 200) : IM_COL32(58, 68, 82, 160), UI(7.0f), 0, UI(1.0f));
                rdl->AddRectFilled(ImVec2(rp.x + UI(2.0f), rp.y + UI(9.0f)),
                                   ImVec2(rp.x + UI(5.0f), rp1.y - UI(9.0f)),
                                   rm.inLobby ? IM_COL32(90, 218, 130, 255) : IM_COL32(242, 184, 72, 255), UI(2.0f));

                const float ty = rp.y + UI(15.0f);
                DrawImGuiText(imGuiUI_, rm.roomName.c_str(), cName, ty, 240, 246, 252, 255, 16);
                DrawImGuiText(imGuiUI_, mapDisplayName(rm.mapId), cMap, ty + UI(1.0f), 178, 196, 214, 245, 15);

                char plrStr[24];
                std::snprintf(plrStr, sizeof(plrStr), "%d / %d", rm.humanCount, rm.maxPlayers);
                DrawImGuiText(imGuiUI_, plrStr, cPlr, ty + UI(1.0f), 110, 224, 150, 255, 15);

                float tx = cTags;
                const float by = rp.y + UI(14.0f);
                tx += DrawPillBadge(imGuiUI_, rdl, tx, by, rm.tag.c_str(),
                                    IM_COL32(28, 44, 62, 230), IM_COL32(104, 178, 238, 185), 174, 220, 252, 12) + UI(6.0f);
                tx += DrawPillBadge(imGuiUI_, rdl, tx, by, rm.botFill ? "BOT 补位" : "纯真人",
                                    IM_COL32(34, 40, 48, 225), IM_COL32(84, 98, 114, 165), 192, 206, 220, 12) + UI(6.0f);
                DrawPillBadge(imGuiUI_, rdl, tx, by, rm.inLobby ? "准备大厅" : "对局中",
                              rm.inLobby ? IM_COL32(24, 56, 40, 230) : IM_COL32(62, 46, 22, 230),
                              rm.inLobby ? IM_COL32(90, 218, 130, 195) : IM_COL32(242, 184, 72, 195),
                              rm.inLobby ? 148 : 248, rm.inLobby ? 238 : 212, rm.inLobby ? 176 : 132, 12);

                char pStr[24];
                std::snprintf(pStr, sizeof(pStr), "%d ms", rm.pingMs);
                const Uint8 pr = rm.pingMs < 60 ? 110 : (rm.pingMs < 120 ? 246 : 242);
                const Uint8 pg = rm.pingMs < 60 ? 226 : (rm.pingMs < 120 ? 198 : 104);
                const Uint8 pb = rm.pingMs < 60 ? 148 : (rm.pingMs < 120 ? 84  : 102);
                DrawImGuiText(imGuiUI_, pStr, cPing, ty + UI(1.0f), pr, pg, pb, 255, 15);

                const float joinW = UI(92.0f);
                ImGui::SetCursorScreenPos(ImVec2(rp1.x - joinW - UI(12.0f), rp.y + UI(9.0f)));
                if (Controls::Button(imGuiUI_, "加入", ImVec2(joinW, UI(32.0f)), Controls::Finish::Champagne) &&
                    actions.joinNetworkMatch && !ctx.netConnecting) {
                    doClick([&] {
                        actions.joinNetworkMatch(rm.hostIp, rm.port, mapIndexById(rm.mapId), netTeam, netNick);
                    });
                }

                ImGui::SetCursorScreenPos(ImVec2(rp.x, rp1.y + UI(8.0f)));
                ImGui::Dummy(ImVec2(rowW, 0.0f));
                ImGui::PopID();
            }

            if (shownCount == 0) {
                const float cy = ImGui::GetCursorScreenPos().y + std::max(UI(28.0f), (listH - UI(120.0f)) * 0.38f);
                const float cx = wp.x + marginX + contentW * 0.5f;
                const bool filtered = !ctx.discoveredRooms.empty();
                const char* emptyTitle = filtered ? "没有符合筛选条件的房间" : "未发现局域网房间";
                ImFont* f18 = imGuiUI_ ? imGuiUI_->GetFont(19) : nullptr;
                if (f18) ImGui::PushFont(f18);
                const float tw = ImGui::CalcTextSize(emptyTitle).x;
                rdl->AddText(ImVec2(cx - tw * 0.5f, cy), IM_COL32(204, 216, 230, 235), emptyTitle);
                if (f18) ImGui::PopFont();

                ImGui::SetCursorScreenPos(ImVec2(cx - UI(92.0f), cy + UI(42.0f)));
                if (Controls::Button(imGuiUI_, filtered ? "清除筛选" : "创建房间##openCreate", ImVec2(UI(184.0f), UI(38.0f)), Controls::Finish::Steel)) {
                    doClick([&] {
                        if(filtered){
                            filterName[0]='\0';
                            filterMapIdx=filterPingIdx=0;
                        }else netTab = 1;
                    });
                }
            }
            ImGui::EndChild();
        } else if (netTab == 1) {
            // ---------------- 页签 1：创建房间（左：房间配置 / 右：16:9 战场实景预览） ----------------
            const float colGap = UI(20.0f);
            const float colW = (contentW - colGap) * 0.5f;
            const float cardH = std::min(UI(455.0f), bodyH);

            const ImVec2 lp0(wp.x + marginX, bodyTop);
            const ImVec2 lp1(lp0.x + colW, bodyTop + cardH);
            DrawTacticalCard(imGuiUI_, dl, lp0, lp1, IM_COL32(236, 174, 76, 255),
                             "基础房间设置", nullptr, false);

            const float lblX = lp0.x + UI(26.0f);
            const float fldX = lp0.x + UI(132.0f);
            const float fldW = colW - UI(158.0f);
            float ry = lp0.y + UI(76.0f);
            const float stepY = UI(44.0f);

            DrawImGuiText(imGuiUI_, "房间名称", lblX, ry + UI(6.0f), 184, 200, 216, 255, 15);
            ImGui::SetCursorScreenPos(ImVec2(fldX, ry));
            ImGui::SetNextItemWidth(fldW);
            Controls::Field(imGuiUI_, ImGui::InputText("##crName", roomNameBuf, sizeof(roomNameBuf)));
            ry += stepY;

            if (netMapIdx < 0 || netMapIdx >= kMapCatalogCount) netMapIdx = 0;
            DrawImGuiText(imGuiUI_, "战场地图", lblX, ry + UI(6.0f), 184, 200, 216, 255, 15);
            ImGui::SetCursorScreenPos(ImVec2(fldX, ry));
            ImGui::SetNextItemWidth(fldW);
            if (Controls::Field(imGuiUI_, ImGui::BeginCombo("##crMap", kMapCatalog[netMapIdx].name))) {
                for (int i = 0; i < kMapCatalogCount; ++i) {
                    if (ImGui::Selectable(kMapCatalog[i].name, i == netMapIdx)) netMapIdx = i;
                }
                ImGui::EndCombo();
            }
            ry += stepY;

            DrawImGuiText(imGuiUI_, "UDP 端口", lblX, ry + UI(6.0f), 184, 200, 216, 255, 15);
            ImGui::SetCursorScreenPos(ImVec2(fldX, ry));
            ImGui::SetNextItemWidth(UI(140.0f));
            Controls::Field(imGuiUI_, ImGui::InputInt("##crPort", &netPort));
            netPort = std::clamp(netPort, 1, 65535);
            ry += stepY;

            DrawImGuiText(imGuiUI_, "房主昵称", lblX, ry + UI(6.0f), 184, 200, 216, 255, 15);
            ImGui::SetCursorScreenPos(ImVec2(fldX, ry));
            ImGui::SetNextItemWidth(fldW);
            Controls::Field(imGuiUI_, ImGui::InputText("##crNick", netNick, sizeof(netNick)));
            ry += stepY;

            DrawImGuiText(imGuiUI_, "初始阵营", lblX, ry + UI(6.0f), 184, 200, 216, 255, 15);
            const float halfTeamW = (fldW - UI(10.0f)) * 0.5f;
            ImGui::SetCursorScreenPos(ImVec2(fldX, ry));
            if (Controls::Button(imGuiUI_, "CT 反恐精英", ImVec2(halfTeamW, UI(32.0f)),
                                 netTeam == 1 ? Controls::Finish::Steel : Controls::Finish::Smoke, netTeam == 1)) {
                doClick([&] { netTeam = 1; });
            }
            ImGui::SetCursorScreenPos(ImVec2(fldX + halfTeamW + UI(10.0f), ry));
            if (Controls::Button(imGuiUI_, "T 恐怖分子", ImVec2(halfTeamW, UI(32.0f)),
                                 netTeam == 0 ? Controls::Finish::Steel : Controls::Finish::Smoke, netTeam == 0)) {
                doClick([&] { netTeam = 0; });
            }
            ry += stepY;

            DrawImGuiText(imGuiUI_, "战术教练", lblX, ry + UI(4.0f), 184, 200, 216, 255, 15);
            ImGui::SetCursorScreenPos(ImVec2(fldX, ry));
            Controls::Field(imGuiUI_, ImGui::Checkbox("启用##crLlm", &cfgUseLlm), Controls::FieldShape::Square);

            // 左卡底部：全宽主按钮（移除跳过大厅直开渠道，统一经准备大厅开局）
            const float btnH = UI(44.0f);
            const float btnAreaW = colW - UI(44.0f);
            const float btnY = lp1.y - UI(20.0f) - btnH;

            ImGui::SetCursorScreenPos(ImVec2(lp0.x + UI(22.0f), btnY));
            if (Controls::Button(imGuiUI_, "创建房间##submitRoom", ImVec2(btnAreaW, btnH), Controls::Finish::Champagne)) {
                doClick([&] {
                    if (actions.createLobbyRoom) {
                        actions.createLobbyRoom(roomNameBuf, netMapIdx, netPort, netTeam, netNick,
                                                true, 9, 1, cfgUseLlm, cfgShortMatch);
                    }
                });
            }

            // 右卡：游戏内俯视战术地图预览
            const ImVec2 rp0(wp.x + marginX + colW + colGap, bodyTop);
            const ImVec2 rp1(rp0.x + colW, bodyTop + cardH);
            DrawTacticalCard(imGuiUI_, dl, rp0, rp1, IM_COL32(108, 188, 245, 255),
                             "战场地图预览", nullptr, false);

            const float pad = UI(22.0f);
            const float previewW = colW - pad * 2.0f;
            const float previewH = std::max(UI(185.0f), cardH - UI(132.0f));
            const float previewX = rp0.x + pad;
            const float previewY = rp0.y + UI(66.0f);

            void* pTex = (netMapIdx >= 0 && netMapIdx < kMapCatalogCount && ctx.inGameMapPreviews[netMapIdx])
                       ? ctx.inGameMapPreviews[netMapIdx]
                       : ((netMapIdx >= 0 && netMapIdx < 3) ? ctx.menuScenePreviews[netMapIdx] : nullptr);
            DrawMapPreviewBox(dl, pTex,
                              ImVec2(previewX, previewY),
                              ImVec2(previewX + previewW, previewY + previewH),
                              imGuiUI_, kMapCatalog[netMapIdx].name, nullptr, IM_COL32(236, 174, 76, 220), true);

            const float infoY = previewY + previewH + UI(16.0f);
            ImGui::SetCursorScreenPos(ImVec2(rp0.x + pad, infoY));
            Controls::Field(imGuiUI_, ImGui::Checkbox("短时赛 · 抢 5（4 局换边，4 平决胜）##crShort",
                &cfgShortMatch), Controls::FieldShape::Square);
        } else {
            // ---------------- 页签 2：快速直连（双栏布局） ----------------
            const float colGap = UI(20.0f);
            const float colW = (contentW - colGap) * 0.5f;
            const float cardH = std::min(UI(450.0f), bodyH);

            const ImVec2 lp0(wp.x + marginX, bodyTop);
            const ImVec2 lp1(lp0.x + colW, bodyTop + cardH);
            DrawTacticalCard(imGuiUI_, dl, lp0, lp1, IM_COL32(236, 174, 76, 255),
                             "直连目标房间", nullptr, false);

            const float lblX = lp0.x + UI(26.0f);
            const float fldX = lp0.x + UI(132.0f);
            const float fldW = colW - UI(158.0f);
            float ry = lp0.y + UI(76.0f);
            const float stepY = UI(44.0f);

            DrawImGuiText(imGuiUI_, "服务器 IP", lblX, ry + UI(6.0f), 184, 200, 216, 255, 15);
            ImGui::SetCursorScreenPos(ImVec2(fldX, ry));
            ImGui::SetNextItemWidth(fldW);
            Controls::Field(imGuiUI_, ImGui::InputTextWithHint("##dirIp", "局域网 / Tailscale / 公网 IP", netIp, sizeof(netIp)));
            ry += stepY;

            DrawImGuiText(imGuiUI_, "UDP 端口", lblX, ry + UI(6.0f), 184, 200, 216, 255, 15);
            ImGui::SetCursorScreenPos(ImVec2(fldX, ry));
            ImGui::SetNextItemWidth(UI(140.0f));
            Controls::Field(imGuiUI_, ImGui::InputInt("##dirPort", &netPort));
            netPort = std::clamp(netPort, 1, 65535);
            ry += stepY;

            if (netMapIdx < 0 || netMapIdx >= kMapCatalogCount) netMapIdx = 0;
            DrawImGuiText(imGuiUI_, "战场地图", lblX, ry + UI(6.0f), 184, 200, 216, 255, 15);
            ImGui::SetCursorScreenPos(ImVec2(fldX, ry));
            ImGui::SetNextItemWidth(fldW);
            if (Controls::Field(imGuiUI_, ImGui::BeginCombo("##dirMap", kMapCatalog[netMapIdx].name))) {
                for (int i = 0; i < kMapCatalogCount; ++i) {
                    if (ImGui::Selectable(kMapCatalog[i].name, i == netMapIdx)) netMapIdx = i;
                }
                ImGui::EndCombo();
            }
            ry += stepY;

            DrawImGuiText(imGuiUI_, "玩家昵称", lblX, ry + UI(6.0f), 184, 200, 216, 255, 15);
            ImGui::SetCursorScreenPos(ImVec2(fldX, ry));
            ImGui::SetNextItemWidth(fldW);
            Controls::Field(imGuiUI_, ImGui::InputText("##dirNick", netNick, sizeof(netNick)));
            ry += stepY;

            DrawImGuiText(imGuiUI_, "优先阵营", lblX, ry + UI(6.0f), 184, 200, 216, 255, 15);
            const float halfTeamW = (fldW - UI(10.0f)) * 0.5f;
            ImGui::SetCursorScreenPos(ImVec2(fldX, ry));
            if (Controls::Button(imGuiUI_, "CT 反恐精英", ImVec2(halfTeamW, UI(32.0f)),
                                 netTeam == 1 ? Controls::Finish::Steel : Controls::Finish::Smoke, netTeam == 1)) {
                doClick([&] { netTeam = 1; });
            }
            ImGui::SetCursorScreenPos(ImVec2(fldX + halfTeamW + UI(10.0f), ry));
            if (Controls::Button(imGuiUI_, "T 恐怖分子", ImVec2(halfTeamW, UI(32.0f)),
                                 netTeam == 0 ? Controls::Finish::Steel : Controls::Finish::Smoke, netTeam == 0)) {
                doClick([&] { netTeam = 0; });
            }

            const float btnH = UI(44.0f);
            ImGui::SetCursorScreenPos(ImVec2(lp0.x + UI(22.0f), lp1.y - UI(20.0f) - btnH));
            ImGui::BeginDisabled(ctx.netConnecting);
            if (Controls::Button(imGuiUI_, ctx.netConnecting ? "连接中…" : "加入房间",
                                 ImVec2(colW - UI(44.0f), btnH), Controls::Finish::Champagne)) {
                doClick([&] {
                    if (actions.joinNetworkMatch && !ctx.netConnecting) {
                        actions.joinNetworkMatch(netIp, netPort, netMapIdx, netTeam, netNick);
                    }
                });
            }

            ImGui::EndDisabled();
            // 右卡：精简联机说明
            const ImVec2 rp0(wp.x + marginX + colW + colGap, bodyTop);
            const ImVec2 rp1(rp0.x + colW, bodyTop + cardH);
            DrawTacticalCard(imGuiUI_, dl, rp0, rp1, IM_COL32(90, 218, 130, 255),
                             "联机说明", nullptr, false);

            float gy = rp0.y + UI(76.0f);
            const float gx = rp0.x + UI(26.0f);
            auto drawGuideItem = [&](const char* heading, const char* body, ImU32 dotCol) {
                dl->AddCircleFilled(ImVec2(gx + UI(5.0f), gy + UI(9.0f)), UI(4.0f), dotCol, 12);
                DrawImGuiText(imGuiUI_, heading, gx + UI(18.0f), gy, 232, 240, 248, 255, 17);
                DrawImGuiText(imGuiUI_, body, gx + UI(18.0f), gy + UI(26.0f), 156, 174, 194, 240, 14);
                gy += UI(74.0f);
            };

            drawGuideItem("局域网",
                          "在房间列表中加入，或输入房主的内网 IP。",
                          IM_COL32(108, 188, 245, 255));
            drawGuideItem("跨网络连接",
                          "输入房主提供的 IP 和端口，默认 UDP 27015。",
                          IM_COL32(236, 174, 76, 255));
            drawGuideItem("重连与补位",
                          "断线后 2 分钟内用原昵称重连。新玩家可替补人机。",
                          IM_COL32(90, 218, 130, 255));
        }

        // 网络状态提示条
        if (!ctx.netStatusText.empty()) {
            const float stY = footerY - UI(44.0f);
            DrawImGuiText(imGuiUI_, ctx.netStatusText.c_str(), wp.x + marginX, stY,
                          ctx.netError ? 246 : 120, ctx.netError ? 112 : 226, ctx.netError ? 110 : 156, 255, 14);
        }

        // 底部返回栏
        dl->AddLine(ImVec2(wp.x + marginX, footerY - UI(14.0f)),
                    ImVec2(wp.x + marginX + contentW, footerY - UI(14.0f)),
                    IM_COL32(62, 72, 86, 150), UI(1.0f));
        ImGui::SetCursorScreenPos(ImVec2(wp.x + marginX, footerY));
        if (Controls::Button(imGuiUI_, "返回主菜单", ImVec2(UI(168.0f), UI(40.0f)), Controls::Finish::Smoke)) {
            doClick([&] {
                if (ctx.netConnecting && actions.disconnectNetworkMatch) actions.disconnectNetworkMatch();
                if (actions.goState) actions.goState(MAIN_MENU);
            });
        }
    }

    PopTacticalControlTheme();
}
