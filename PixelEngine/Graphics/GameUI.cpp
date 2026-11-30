#include "GameUI.hpp"
#include <algorithm>
#include <iostream>
#include "UiScale.hpp"
#include "Palette.hpp"
#include "ControlMaterial.hpp"
#include "TeamVisualStyle.hpp"
#include "WeaponIconCache.hpp"
#include "../Core/Resolutions.hpp"
#include "../CS2D/MapCatalog.hpp"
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
        g_uiScale = ImGui::GetIO().DisplaySize.y / 1080.0f;
        ImGui::GetIO().FontGlobalScale = g_uiScale;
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
    DrawImGuiText(ui, kicker, x, pos.y + UI(32.0f), 126, 150, 176, 255, 12);
    DrawImGuiText(ui, title, x, pos.y + UI(50.0f), 242, 246, 252, 255, 32);
    dl->AddRectFilled(ImVec2(x, pos.y + UI(92.0f)),
                      ImVec2(x + UI(46.0f), pos.y + UI(95.0f)),
                      IM_COL32(130,158,180,255));
    DrawImGuiText(ui, subtitle, x, pos.y + UI(102.0f), 126, 146, 168, 255, 14);
    if (hint) {
        DrawImGuiTextRight(ui, hint, pos.x + size.x - UI(72.0f), pos.y + UI(56.0f),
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
    const bool daylightMenu = ctx.state == MAIN_MENU && ctx.backdrop3D;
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

    // ---------------- 主菜单 ----------------
    if (ctx.state == MAIN_MENU) {
        if (ctx.focus3D) {
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, mainMenuAlpha);
            ImGui::BeginDisabled(true);
        }
        // 整块内容（标题 + 副标题 + 按钮组）垂直居中
        const float vpH = viewport->WorkSize.y;
        const float itemSpacing = ImGui::GetStyle().ItemSpacing.y;
        const int   nBtn = 8;

        const float titleH = UI(46.0f);
        const float subH   = UI(30.0f);
        const float gap1   = UI(26.0f);
        const float blockH = titleH + subH + gap1 + nBtn * buttonH +
                             (nBtn - 1) * itemSpacing;

        const float yLocal  = std::max(UI(16.0f), (vpH - blockH) * 0.5f);
        const float yScreen = viewport->WorkPos.y + yLocal;

        ImDrawList* mdl = ImGui::GetWindowDrawList();
        if (ctx.backdropTex && ctx.backdropW > 0 && ctx.backdropH > 0) {
            // 用一张地图实景做背景：等比裁切铺满，再压暗，保证标题可读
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
            // 压暗 + 上下渐变，让文字浮出来；实时 3D 背景保留更多细节
            const float dimTop = daylightMenu ? .26f : ctx.backdrop3D ? .50f : .88f;
            const float dimBot = daylightMenu ? .45f : ctx.backdrop3D ? .66f : .94f;
            mdl->AddRectFilledMultiColor(
                viewport->WorkPos, ImVec2(viewport->WorkPos.x + sw, viewport->WorkPos.y + sh),
                Palette::U32(ImVec4(0.02f, 0.03f, 0.045f, dimTop)),
                Palette::U32(ImVec4(0.02f, 0.03f, 0.045f, dimTop)),
                Palette::U32(ImVec4(0.03f, 0.045f, 0.06f, dimBot)),
                Palette::U32(ImVec4(0.03f, 0.045f, 0.06f, dimBot)));
        }
        if (!ctx.backdrop3D) {
            DrawMenuBackdrop(mdl, viewport->WorkPos, viewport->WorkSize);
        }
        const Uint8 titleAlpha = static_cast<Uint8>(255.0f * mainMenuAlpha);
        const Uint8 subAlpha = static_cast<Uint8>(255.0f * mainMenuAlpha);
        DrawImGuiTextCentered(imGuiUI_, "CS2D", yScreen, 255, 255, 255, titleAlpha, 34);
        if (mainMenuAlpha > 0.02f) {
            DrawTitleAccent(ImGui::GetWindowDrawList(), centerX, yScreen + UI(44.0f), UI(46.0f));
        }
        DrawImGuiTextCentered(imGuiUI_, "Counter-Strike 2D 单机版", yScreen + titleH,
                              160, 190, 210, subAlpha, 20);

        const float btnAreaTop = viewport->WorkPos.y + yLocal + titleH + subH + gap1;
        const float btnAreaBottom = btnAreaTop + nBtn * buttonH + (nBtn - 1) * itemSpacing;
        if (actions.setMainMenuButtonRect) {
            const float padX = UI(14.0f);
            const float padY = UI(10.0f);
            actions.setMainMenuButtonRect(
                centerX - buttonW * 0.5f - padX, btnAreaTop - padY,
                centerX + buttonW * 0.5f + padX, btnAreaBottom + padY);
        }

        ImGui::SetCursorPosY(yLocal + titleH + subH + gap1);
        if (bigButton("团队歼灭", Controls::Finish::Steel)) doClick([&] { actions.startMatchMode(static_cast<int>(MatchMode::TeamElimination)); });
        if (bigButton("爆破模式", Controls::Finish::Steel)) doClick([&] { actions.goState(MAP_SELECT); });
        if (bigButton("死斗模式", Controls::Finish::Steel)) doClick([&] { actions.startMatchMode(static_cast<int>(MatchMode::DeathMatch)); });
        if (bigButton("联机测试", Controls::Finish::Steel)) doClick([&] { ImGui::OpenPopup("联机测试（阶段1）"); });
        if (bigButton("武器配装")) doClick([&] { actions.goState(LOADOUT); });
        if (bigButton("历史记录")) doClick([&] { actions.goState(HISTORY); });
        if (bigButton("设置"))     doClick([&] { actions.openSettings(MAIN_MENU); });
        if (bigButton("退出游戏")) doClick([&] { actions.quitToDesktop(); });

        ImGui::SetNextWindowSize(ImVec2(UI(460), 0), ImGuiCond_Appearing);
        if (ImGui::BeginPopupModal("联机测试（阶段1）", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            static int netTab = 0;
            static int netMapIdx = 1; // 默认 dust_2
            static int netPort = 27015;
            static int netTeam = 1;   // 0=T, 1=CT
            static char netIp[64] = "127.0.0.1";
            static char netNick[48] = "Player";

            if (ImGui::RadioButton("创建房间 (Listen Server)", netTab == 0)) netTab = 0;
            ImGui::SameLine();
            if (ImGui::RadioButton("加入房间 (ENet)", netTab == 1)) netTab = 1;
            ImGui::Separator();

            if (netMapIdx < 0 || netMapIdx >= kMapCatalogCount) netMapIdx = 0;
            if (ImGui::BeginCombo("战场地图", kMapCatalog[netMapIdx].name)) {
                for (int i = 0; i < kMapCatalogCount; ++i) {
                    if (ImGui::Selectable(kMapCatalog[i].name, i == netMapIdx)) netMapIdx = i;
                }
                ImGui::EndCombo();
            }
            if (netTab == 1) {
                ImGui::InputText("服务器 IP", netIp, sizeof(netIp));
            }
            ImGui::InputInt("UDP 端口", &netPort);
            netPort = std::clamp(netPort, 1, 65535);
            ImGui::InputText("玩家昵称", netNick, sizeof(netNick));
            ImGui::TextUnformatted("选择阵营:");
            ImGui::SameLine();
            if (ImGui::RadioButton("CT (反恐)", netTeam == 1)) netTeam = 1;
            ImGui::SameLine();
            if (ImGui::RadioButton("T (恐怖)", netTeam == 0)) netTeam = 0;

            if (!ctx.netStatusText.empty()) {
                ImGui::Spacing();
                ImGui::TextColored(ctx.netError ? ImVec4(1.0f, 0.4f, 0.4f, 1.0f)
                                                : ImVec4(0.55f, 0.9f, 0.65f, 1.0f),
                                   "%s", ctx.netStatusText.c_str());
            }

            ImGui::Spacing();
            if (netTab == 0) {
                if (ImGui::Button("创建并开始对局", ImVec2(UI(180), UI(36)))) {
                    if (actions.startListenMatch) {
                        actions.startListenMatch(netMapIdx, netPort, netTeam, netNick);
                    }
                }
            } else {
                if (ImGui::Button(ctx.netConnecting ? "正在连接..." : "连接房间", ImVec2(UI(180), UI(36)))) {
                    if (actions.joinNetworkMatch && !ctx.netConnecting) {
                        actions.joinNetworkMatch(netIp, netPort, netMapIdx, netTeam, netNick);
                    }
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("取消", ImVec2(UI(110), UI(36)))) {
                if (actions.disconnectNetworkMatch) actions.disconnectNetworkMatch();
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        if (ctx.backdrop3D && !ctx.focus3D && !ctx.cameraTransition && !ctx.mapOverlayOpen) {
            ImGui::SetCursorScreenPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - UI(240),
                                            viewport->WorkPos.y + viewport->WorkSize.y - UI(62)));
            const std::string sceneLabel = std::string("场景 · ") + kMapCatalog[ctx.menuScene].name;
            if (Controls::Button(imGuiUI_, sceneLabel.c_str(), ImVec2(UI(218), UI(42))))
                ImGui::OpenPopup("Menu scene picker");
            if (ImGui::BeginPopup("Menu scene picker")) {
                ImGui::TextUnformatted("主页面场景");
                ImGui::Separator();
                for (int i = 0; i < kMapCatalogCount; ++i) {
                    ImGui::PushID(i);
                    const ImVec2 row = ImGui::GetCursorScreenPos();
                    if (ImGui::Selectable("##scene", i == ctx.menuScene,
                                          0, ImVec2(UI(285), UI(98)))) {
                        if (actions.selectMenuScene) actions.selectMenuScene(i);
                    }
                    ImDrawList* sceneDraw = ImGui::GetWindowDrawList();
                    Controls::Surface(imGuiUI_,sceneDraw,row,ImVec2(row.x+UI(285),row.y+UI(98)),
                                      Controls::Finish::Smoke,Controls::ItemState(i == ctx.menuScene));
                    ImGui::RenderNavCursor(ImRect(ImGui::GetItemRectMin(),ImGui::GetItemRectMax()),ImGui::GetItemID());
                    if (ctx.menuScenePreviews[i]) {
                        sceneDraw->AddImage(reinterpret_cast<ImTextureID>(ctx.menuScenePreviews[i]),
                            ImVec2(row.x + UI(4), row.y + UI(4)),
                            ImVec2(row.x + UI(164), row.y + UI(94)));
                    }
                    sceneDraw->AddText(ImVec2(row.x + UI(176), row.y + UI(12)),
                                       ImGui::GetColorU32(ImGuiCol_Text), kMapCatalog[i].name);
                    ImGui::PopID();
                }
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
        if (bigButton("退出游戏")) doClick([&] { actions.confirmExit(false); });
        if (bigButton("退出桌面")) doClick([&] { actions.confirmExit(true); });
    }
    // ---------------- 重新开始确认 ----------------
    else if (ctx.state == RESTART_CONFIRM) {
        const int choice = confirmPage("确认重新开始", "当前对局进度将不会被保存",
                                       "返回", "重新开始");
        if (choice == 1) doClick([&] { actions.goState(PAUSED); });
        if (choice == 2) doClick([&] { actions.startMatch(); });
    }
    // ---------------- 退出确认 ----------------
    else if (ctx.state == EXIT_CONFIRM) {
        const int choice = confirmPage("确认退出游戏", ctx.exitReturnState == MAIN_MENU ? "" : "当前对局进度将不会被保存", "返回", "退出");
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
        DrawPageHeader(imGuiUI_, dl, wp, ws,
                       "SYSTEM / CONFIGURATION", "设置",
                       "操作 · 显示 · 瞄准 · 音频", "ESC  返回");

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
        ImGui::SetCursorPos(ImVec2((ws.x - navigationW) * 0.5f, UI(126.0f)));
        ImGui::BeginChild("##settingsNavigation", ImVec2(navigationW, UI(36.0f)), false,
                          ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        if (ImGui::BeginTabBar("##settingsSections")) {
            for (int i = 0; i < 5; ++i) {
                if (Controls::Field(imGuiUI_, ImGui::BeginTabItem(sections[i]), Controls::FieldShape::Tab)) {
                    settingsSection = i;
                    if (i != 4) {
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

        const bool twoColumns = settingsSection < 2 && ws.x >= UI(1050.0f) && ws.x / ws.y >= 1.5f;
        const float panelW = std::min(UI(twoColumns ? 1200.0f : 700.0f), ws.x - UI(120.0f));
        const float panelX = ImGui::GetWindowPos().x + (ws.x - panelW) * 0.5f;
        const float colGap = UI(20.0f);
        const float colW = twoColumns ? (panelW - colGap) * 0.5f : panelW;
        const float labelX = UI(28.0f);
        const float fieldX = UI(170.0f);
        const float fieldW = colW - fieldX - UI(26.0f);
        const float rowH   = UI(44.0f);
        const float header = UI(62.0f);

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
            cdl->AddRectFilled(ImVec2(x + UI(22.0f), y + UI(16.0f)),
                               ImVec2(x + UI(26.0f), y + UI(38.0f)), accent, UI(2.0f));
            DrawImGuiText(imGuiUI_, title, x + UI(34.0f), y + UI(12.0f), 236, 242, 250, 255, 19);
            if (tag) {
                DrawImGuiText(imGuiUI_, tag, x + UI(34.0f), y + UI(36.0f), 116, 136, 156, 220, 12);
            }
            ImGui::PushID(static_cast<int>(section));
            ImGui::SetCursorScreenPos(ImVec2(x + colW - UI(114), y + UI(17)));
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
            leftY += drawCard(leftX, leftY, "操作", "INPUT & DISPLAY", 8, UI(40),
                              IM_COL32(130, 158, 180, 255), SettingsSection::InputDisplay, [&](float x, float y) {
                rowLabel(x, y, 5, "BOT 难度");
                ImGui::SetCursorScreenPos(rowPos(x, y, 5));
                ImGui::SetNextItemWidth(fieldW);
                const char* difficultyNames[] = { "简单", "普通", "困难", "专家" };
                Controls::Field(imGuiUI_, ImGui::Combo("##botDifficulty", &ctx.settings->botDifficulty, difficultyNames, 4));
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
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("0 表示不限帧");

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
                const char* scaleLabels[] = { "100%（最清晰）", "75%", "50%" };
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
                Controls::Field(imGuiUI_, ImGui::Checkbox("单机 LLM 教练", &ctx.settings->singlePlayerLlm), Controls::FieldShape::Square);
                const char* displayHint = ctx.displayError.empty()
                    ? (ctx.isFullscreen ? "全屏下请用渲染缩放调清晰度" : "帧率上限设为 0 表示不限帧")
                    : ctx.displayError.c_str();
                DrawImGuiText(imGuiUI_, displayHint, x + UI(28), y + header + rowH * 8,
                              155, 174, 190, 255, 13);
            }) + UI(16.0f);

            if (!twoColumns) rightY = leftY;
            rightY += drawCard(rightX, rightY, "视野 / 开镜", "VISION & SCOPE", 5, 0.0f,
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
                if (Controls::Field(imGuiUI_, ImGui::Checkbox("开镜准星随移动扩散", &crossDyn), Controls::FieldShape::Square)) {
                    actions.setScopeCrossDynamic(crossDyn);
                }

            }) + UI(16.0f);

        } else if (settingsSection == 1) {
            leftY += drawCard(leftX, leftY, "准星", "CROSSHAIR", 6, 0.0f,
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
                if (Controls::Field(imGuiUI_, ImGui::Checkbox("动态准星（随移动扩散）", &dyn), Controls::FieldShape::Square)) actions.setCrosshairDynamic(dyn);

            }) + UI(16.0f);

            if (!twoColumns) rightY = leftY;
            rightY += drawCard(rightX, rightY, "瞄准线", "AIM LINE", 9, 0.0f,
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
            leftY += drawCard(leftX, leftY, "雷达", "RADAR", 6, 0.0f,
                               IM_COL32(130, 158, 180, 255), SettingsSection::Radar, [&](float x, float y) {
                ImGui::SetCursorScreenPos(rowPos(x, y, 0));
                bool pc = ctx.radarPlayerCentered;
                if (Controls::Field(imGuiUI_, ImGui::Checkbox("玩家居中", &pc), Controls::FieldShape::Square)) actions.setRadarPlayerCentered(pc);

                ImGui::SetCursorScreenPos(rowPos(x, y, 1));
                bool rwp = ctx.radarRotateWithPlayer;
                if (Controls::Field(imGuiUI_, ImGui::Checkbox("随玩家旋转", &rwp), Controls::FieldShape::Square)) actions.setRadarRotateWithPlayer(rwp);

                ImGui::SetCursorScreenPos(rowPos(x, y, 2));
                bool blend = ctx.radarBlendBg;
                if (Controls::Field(imGuiUI_, ImGui::Checkbox("半透明背景", &blend), Controls::FieldShape::Square)) actions.setRadarBlendBg(blend);

                rowLabel(x, y, 3, "背景透明度");
                ImGui::SetCursorScreenPos(rowPos(x, y, 3));
                ImGui::SetNextItemWidth(fieldW);
                int alpha = ctx.radarBgAlpha;
                ImGui::BeginDisabled(!ctx.radarBlendBg);
                if (Controls::Field(imGuiUI_, ImGui::SliderInt("##radarAlpha", &alpha, 0, 255))) actions.setRadarBgAlpha(alpha);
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
            }) + UI(16.0f);

        } else if (settingsSection == 4) {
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
            leftY += drawCard(leftX, leftY, "键位", nullptr, GameActionCount + 2, 0.0f,
                IM_COL32(130, 158, 180, 255), SettingsSection::Bindings, [&](float x, float y) {
                for (int i = 0; i < GameActionCount; ++i) {
                    ImGui::PushID(i);
                    rowLabel(x, y, i, ActionNames[i]);
                    ImGui::SetCursorScreenPos(rowPos(x, y, i));
                    const std::string label = input.captureAction == i ? "按键或鼠标按钮…" : bindings.keys[i].Label();
                    ImGui::BeginDisabled(input.conflictAction >= 0);
                    if (Controls::Button(imGuiUI_, label.c_str(), ImVec2(fieldW, UI(30)), Controls::Finish::Smoke, input.captureAction == i) && input.captureAction < 0) {
                        input.captureAction = i;
                        input.captureKey = true;
                        input.capturedInput = {};
                    }
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                rowLabel(x, y, GameActionCount, "Esc 取消捕获");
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
            leftY += drawCard(leftX, leftY, "音频", "VOLUME & SOUNDTRACK", 6, 0.0f,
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
                if (Controls::Button(imGuiUI_, ctx.muted ? "已静音 · 点击恢复" : "静音",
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
        if (settingsSection==2) preview(2,leftX,leftY);
        ImGui::SetCursorScreenPos(ImVec2(panelX, std::max(leftY, rightY)));
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
        ImGui::EndChild();

        // ---- 页脚 ----
        ImGui::SetCursorScreenPos(ImVec2(wp.x + UI(72.0f), wp.y + vpH - UI(64.0f)));
        if (Controls::Button(imGuiUI_, "返回", ImVec2(UI(150.0f), UI(42.0f)))) {
            doClick([&] { actions.goState(ctx.settingsReturnState); });
        }

        DrawImGuiTextRight(imGuiUI_, "所有改动即时生效并自动保存",
                           wp.x + ws.x - UI(72.0f), wp.y + vpH - UI(46.0f),
                           112, 132, 152, 210, 12);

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

    const int count = std::max(1, ctx.mapOverlayCount);
    const float cardW = UI(250.0f);
    const float cardH = UI(336.0f);
    const float gap = UI(20.0f);
    const float totalW = count * cardW + (count - 1) * gap;
    const float startX = wp.x + (ws.x - totalW) * 0.5f;
    const float cardY = wp.y + UI(146.0f);
    const int a255 = static_cast<int>(fade * 255.0f);

    DrawImGuiTextCentered(imGuiUI_, ctx.mapOverlayTitle.c_str(), wp.y + UI(42.0f),
                          240, 246, 255, a255, 32);
    DrawImGuiTextCentered(imGuiUI_, ctx.mapOverlaySubtitle.c_str(), wp.y + UI(86.0f),
                          170, 196, 212, a255, 18);

    for (int i = 0; i < count; ++i) {
        const ImVec2 cp(startX + i * (cardW + gap), cardY);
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

        const float pad = UI(10.0f);
        const ImVec2 img0(cp.x + pad, cp.y + pad);
        const ImVec2 img1(cp2.x - pad, cp.y + UI(166.0f));
        if (i < 8 && ctx.mapOverlayPreviews[i]) {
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

        if (i < 8) {
            DrawImGuiText(imGuiUI_, ctx.mapOverlayNames[i].c_str(),
                          cp.x + pad + UI(2.0f), cp.y + UI(184.0f),
                          236, 242, 250, a255, 23);
            DrawImGuiText(imGuiUI_, ctx.mapOverlayTaglines[i].c_str(),
                          cp.x + pad + UI(2.0f), cp.y + UI(220.0f),
                          156, 182, 202, a255, 14);
        }
        if (selected) {
            dl->AddRectFilled(ImVec2(cp.x + pad, cp2.y - UI(34.0f)),
                              ImVec2(cp.x + pad + UI(58.0f), cp2.y - UI(14.0f)),
                              IM_COL32(235, 190, 85, static_cast<int>(235 * fade)), UI(4.0f));
            DrawImGuiText(imGuiUI_, "已选", cp.x + pad + UI(12.0f), cp2.y - UI(32.0f),
                          20, 24, 30, a255, 14);
        }
    }

    const float btnW = UI(180.0f), btnH = UI(42.0f);
    const float btnY = cardY + cardH + UI(24.0f);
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
        const ImVec2 cp(startX + idx * (cardW + gap), cardY);
        const ImVec2 img0(cp.x + UI(10.0f), cp.y + UI(10.0f));
        const ImVec2 img1(cp.x + cardW - UI(10.0f), cp.y + UI(166.0f));
        if (idx < 8 && ctx.mapOverlayPreviews[idx]) {
            dl->AddImage(reinterpret_cast<ImTextureID>(ctx.mapOverlayPreviews[idx]), img0, img1);
        } else {
            dl->AddRectFilled(img0, img1, IM_COL32(28, 38, 50, 255), UI(6.0f));
        }
        if (actions.setMapPreviewRect) {
            actions.setMapPreviewRect(img0.x, img0.y, img1.x, img1.y);
        }
        return;
    }

    DrawImGuiTextCentered(imGuiUI_, "← → 切换地图      Enter 开始      Esc 返回",
                          btnY + btnH + UI(18.0f), 130, 154, 176,
                          static_cast<int>(235 * fade), 14);

    if (interactive) {
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) && ctx.mapOverlaySelected > 0) {
            if (actions.selectMapChoice) actions.selectMapChoice(ctx.mapOverlaySelected - 1);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) && ctx.mapOverlaySelected + 1 < count) {
            if (actions.selectMapChoice) actions.selectMapChoice(ctx.mapOverlaySelected + 1);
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

    // 左侧标题（加暗底阴影提高在亮色 3D 场景中的可读性）
    const char* kind = ctx.focusChicken ? "小鸡定制" : (ctx.focusObject == 0 ? "T" : "CT");
    dl->AddRectFilled(ImVec2(wp.x + UI(40.0f), wp.y + UI(32.0f)),
                      ImVec2(wp.x + UI(310.0f), wp.y + UI(108.0f)),
                      IM_COL32(8, 12, 18, static_cast<int>(165.0f * open)), UI(8.0f));
    dl->AddRectFilled(ImVec2(wp.x + UI(40.0f), wp.y + ws.y - UI(66.0f)),
                      ImVec2(wp.x + UI(350.0f), wp.y + ws.y - UI(30.0f)),
                      IM_COL32(8, 12, 18, static_cast<int>(165.0f * open)), UI(6.0f));
    DrawImGuiText(imGuiUI_, kind, wp.x + UI(54.0f), wp.y + UI(40.0f), 246, 222, 162, 255, 24);
    DrawImGuiText(imGuiUI_, "左键选择 · Esc 或中心返回", wp.x + UI(54.0f), wp.y + UI(74.0f), 196, 214, 230, 245, 15);
    DrawImGuiText(imGuiUI_, "数字 1-N / 方向键 / Enter 均可操作", wp.x + UI(54.0f), wp.y + ws.y - UI(58.0f), 186, 202, 218, 235, 14);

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
        style.centerSubtitle = "选类别 · 点中心退出";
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
        loadoutSelGroup_    = WeaponDB::LoadoutGroup::StartingPistol;
        loadoutSelSlot_     = 0;
        loadoutNotice_.clear();
        loadoutNoticeErr_   = false;
        loadoutConfirmExit_ = false;
        loadoutPageOpen_    = true;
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

    DrawPageHeader(imGuiUI_, dl, wp, ws,
                   "PRE-MATCH / LOADOUT", "武器配装",
                   "配置 T 与 CT 各 15 个局内商店槽位", "ESC  返回大厅");

    struct DragPayload {
        bool                   fromCandidate;
        bool                   isTerrorist;
        WeaponDB::LoadoutGroup group;
        int                    slotIdx;
        WeaponId               weapon;
    };

    const bool hasUnsaved = (loadoutDraft_ != loadoutBaseline_);
    WeaponDB::TeamLoadout& activeLoadout = loadoutEditT_ ? loadoutDraft_.t : loadoutDraft_.ct;

    // ---- 顶部阵营切换 ----
    const float marginX = std::max(UI(44.0f), ws.x * 0.045f);
    const float contentW = ws.x - marginX * 2.0f;
    const float topBarY = wp.y + UI(132.0f);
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

        if (hasUnsaved) {
            DrawImGuiTextRight(imGuiUI_, "● 有未保存的改动",
                               wp.x + marginX + contentW, topBarY + UI(10.0f),
                               244, 204, 118, 255, 15);
        }
    }

    // ---- 主体两区：左/中 15 槽位，右 候选区（底部操作栏恒定可见）----
    const float bodyTop = topBarY + UI(54.0f);
    const float footerH = UI(84.0f);
    const float bodyH   = std::max(UI(260.0f), (wp.y + ws.y - footerH) - bodyTop);
    const float colGap  = UI(18.0f);
    const float candW   = std::clamp(contentW * 0.34f, UI(270.0f), UI(420.0f));
    const float slotAreaW = std::max(UI(360.0f), contentW - candW - colGap);

    auto drawWeaponIcon = [&](ImDrawList* idl, const char* iconPath, const ImVec2& box0,
                              const ImVec2& box1, bool dimmed) {
        SDL_Texture* tex = (weaponIconCache_ && iconPath && iconPath[0])
                         ? weaponIconCache_->GetBuy(iconPath) : nullptr;
        const float bw = box1.x - box0.x;
        const float bh = box1.y - box0.y;
        if (tex) {
            int tw = 0, th = 0;
            if (SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th) == 0 && tw > 0 && th > 0) {
                const float fit = std::min(bw / static_cast<float>(tw), bh / static_cast<float>(th));
                const ImVec2 sz(tw * fit, th * fit);
                const ImVec2 p0(box0.x + (bw - sz.x) * 0.5f, box0.y + (bh - sz.y) * 0.5f);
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

    // 左区：15 个槽位
    ImGui::SetCursorScreenPos(ImVec2(wp.x + marginX, bodyTop));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.055f, 0.070f, 0.090f, 0.78f));
    ImGui::BeginChild("##loadoutSlots", ImVec2(slotAreaW, bodyH), true);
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
                                err = "不可跨阵营放置武器";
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
        renderGroup("起始手枪", loadoutEditT_ ? "T 固定为 Glock-18" : "CT 可切换 USP-S / P2000",
                    WeaponDB::LoadoutGroup::StartingPistol, 1, 1);
        renderGroup("手枪", "共 4 个手枪槽位",
                    WeaponDB::LoadoutGroup::Pistol, 4, std::min(4, cols5));
        renderGroup("中型武器", "冲锋枪 · 霰弹枪 · 机枪（共 5 位）",
                    WeaponDB::LoadoutGroup::Midtier, 5, cols5);
        renderGroup("步枪", "步枪与狙击枪共用 5 位",
                    WeaponDB::LoadoutGroup::Rifle, 5, cols5);
    }
    ImGui::EndChild();

    // 右区：当前选中槽位候选武器（独立滚动）
    ImGui::SetCursorScreenPos(ImVec2(wp.x + marginX + slotAreaW + colGap, bodyTop));
    ImGui::BeginChild("##loadoutCandidates", ImVec2(candW, bodyH), true);
    {
        ImDrawList* cdl = ImGui::GetWindowDrawList();
        const float availW = ImGui::GetContentRegionAvail().x;
        const char* grpName = (loadoutSelGroup_ == WeaponDB::LoadoutGroup::StartingPistol) ? "起始手枪"
                            : (loadoutSelGroup_ == WeaponDB::LoadoutGroup::Pistol)         ? "手枪"
                            : (loadoutSelGroup_ == WeaponDB::LoadoutGroup::Midtier)        ? "中型武器"
                                                                                           : "步枪/狙击枪";
        char titleBuf[64];
        std::snprintf(titleBuf, sizeof(titleBuf), "可用候选 · %s #%d", grpName, loadoutSelSlot_ + 1);
        const ImVec2 tPos = ImGui::GetCursorScreenPos();
        DrawImGuiText(imGuiUI_, titleBuf, tPos.x, tPos.y, 240, 214, 150, 255, 17);
        DrawImGuiText(imGuiUI_, "点击替换/互换，或拖放至左侧槽位",
                      tPos.x, tPos.y + UI(24.0f), 146, 168, 190, 225, 13);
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

            const float rowH = UI(68.0f);
            const bool clicked = ImGui::InvisibleButton("##cand", ImVec2(availW, rowH));
            const bool hovered = ImGui::IsItemHovered();
            const ImVec2 p0 = ImGui::GetItemRectMin();
            const ImVec2 p1 = ImGui::GetItemRectMax();

            const Controls::State st{ hovered, hovered && ImGui::IsItemActive(), inThisSlot, false };
            Controls::Surface(imGuiUI_, cdl, p0, p1, Controls::Finish::Smoke, st, 0.90f, UI(6.0f));

            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
                const DragPayload payload{ true, loadoutEditT_, loadoutSelGroup_, -1, wid };
                ImGui::SetDragDropPayload("PE_LOADOUT_ITEM", &payload, sizeof(payload));
                ImGui::Text("%s ($%d)", def.name, def.price);
                ImGui::EndDragDropSource();
            }

            drawWeaponIcon(cdl, def.iconPath,
                           ImVec2(p0.x + UI(10.0f), p0.y + UI(8.0f)),
                           ImVec2(p0.x + UI(92.0f), p1.y - UI(8.0f)), false);

            DrawImGuiText(imGuiUI_, def.name, p0.x + UI(104.0f), p0.y + UI(12.0f),
                          inThisSlot ? 248 : 232, inThisSlot ? 216 : 238, inThisSlot ? 140 : 244, 255, 16);

            char subBuf[64];
            if (inThisSlot) std::snprintf(subBuf, sizeof(subBuf), "$%d · 当前槽位", def.price);
            else if (equipped) std::snprintf(subBuf, sizeof(subBuf), "$%d · 已在 #%d（点击互换）", def.price, eqSlot + 1);
            else std::snprintf(subBuf, sizeof(subBuf), "$%d · 点击装备", def.price);

            DrawImGuiText(imGuiUI_, subBuf, p0.x + UI(104.0f), p0.y + UI(36.0f),
                          equipped ? 156 : 204, equipped ? 212 : 186, equipped ? 172 : 122, 235, 13);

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

        // 提示：显示其它阵营专属或跨组武器不可放置的原因，供用户查阅
        ImGui::Dummy(ImVec2(0.0f, UI(8.0f)));
        ImGui::Separator();
        DrawImGuiText(imGuiUI_, "规则说明", ImGui::GetCursorScreenPos().x,
                      ImGui::GetCursorScreenPos().y + UI(6.0f), 156, 178, 200, 235, 13);
        ImGui::Dummy(ImVec2(0.0f, UI(24.0f)));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.62f, 0.70f, 0.78f, 0.90f));
        ImGui::TextWrapped("• 禁止跨组、跨阵营或重复占用多个槽位。\n• 步枪与狙击枪共享 5 个步枪槽位。\n• 选择本组已有武器会自动互换位置。");
        ImGui::PopStyleColor();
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

    // ---- 底部始终可见的操作区 ----
    const float footerY = wp.y + ws.y - UI(64.0f);
    ImGui::SetCursorScreenPos(ImVec2(wp.x + marginX, footerY));
    if (Controls::Button(imGuiUI_, "恢复本阵营默认", ImVec2(UI(180.0f), UI(42.0f)))) {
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
        if (hasUnsaved) {
            loadoutConfirmExit_ = true;
            ImGui::OpenPopup("未保存的配装更改");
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
    if (ImGui::BeginPopupModal("未保存的配装更改", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
        ImGui::TextWrapped("当前 T / CT 武器配装存在尚未保存的修改，离开前要如何处理？");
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
    DrawImGuiTextCentered(imGuiUI_, "爆破模式 · 选择本局战场", wp.y + UI(88.0f),
                          150, 178, 200, 255, 18);
    dl->AddRectFilled(ImVec2(centerX - UI(70.0f), wp.y + UI(120.0f)),
                      ImVec2(centerX + UI(70.0f), wp.y + UI(123.0f)),
                      IM_COL32(230, 185, 80, 220), 1.5f);

    // ---------- 地图卡片 ----------
    const float cardW = UI(340.0f);
    const float cardH = UI(372.0f);
    const float gap = UI(30.0f);
    const float totalW = kMapCatalogCount * cardW + (kMapCatalogCount - 1) * gap;
    const float startX = wp.x + (vpW - totalW) * 0.5f;
    const float cardY = wp.y + UI(158.0f);

    for (int i = 0; i < kMapCatalogCount; ++i) {
        const MapEntry& m = kMapCatalog[i];
        const ImVec2 cp(startX + i * (cardW + gap), cardY);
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
        const float pad = UI(12.0f);
        const ImVec2 img0(cp.x + pad, cp.y + pad);
        const ImVec2 img1(cp2.x - pad, cp.y + UI(178.0f));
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

        // 地图名
        DrawImGuiText(imGuiUI_, m.name, cp.x + pad + 2.0f, cp.y + 192.0f,
                      236, 242, 250, 255, 24);
        // 一句话描述
        DrawImGuiText(imGuiUI_, m.tagline, cp.x + pad + 2.0f, cp.y + 228.0f,
                      150, 176, 196, 255, 15);

        // 元信息：包点 / 区域
        char meta[96];
        snprintf(meta, sizeof(meta), "包点 %d    战术区域 %d", m.bombSites, m.areas);
        DrawImGuiText(imGuiUI_, meta, cp.x + pad + 2.0f, cp.y + 258.0f,
                      130, 160, 185, 255, 14);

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
    const float btnY = cardY + cardH + UI(34.0f);
    const float btnW = UI(190.0f);
    const float btnH = UI(44.0f);

    ImGui::SetCursorScreenPos(ImVec2(centerX - btnW - UI(14.0f), btnY));
    if (Controls::Button(imGuiUI_, "开始对局", ImVec2(btnW, btnH), Controls::Finish::Champagne)) {
        if (actions.playClick) actions.playClick();
        if (actions.startMatchOnMap) actions.startMatchOnMap(ctx.selected);
    }

    ImGui::SetCursorScreenPos(ImVec2(centerX + UI(14.0f), btnY));
    if (Controls::Button(imGuiUI_, "返回主菜单", ImVec2(btnW, btnH))) {
        if (actions.playClick) actions.playClick();
        if (actions.goState) actions.goState(MAIN_MENU);
    }

    // ---------- 快捷键提示 ----------
    char hint[128];
    snprintf(hint, sizeof(hint), "← → 切换地图      Enter 开始      Esc 返回      (%d / %d)",
             ctx.selected + 1, kMapCatalogCount);
    DrawImGuiTextCentered(imGuiUI_, hint, btnY + btnH + UI(18.0f), 118, 142, 164, 235, 15);

    // ---------- 键盘操作 ----------
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) && ctx.selected > 0) {
        if (actions.selectMap) actions.selectMap(ctx.selected - 1);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) && ctx.selected < kMapCatalogCount - 1) {
        if (actions.selectMap) actions.selectMap(ctx.selected + 1);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
        if (actions.startMatchOnMap) actions.startMatchOnMap(ctx.selected);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        if (actions.goState) actions.goState(MAIN_MENU);
    }

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

void GameUI::DrawHistory(const HistoryCtx& ctx, const Actions& actions) {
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

    const int count = ctx.records ? static_cast<int>(ctx.records->size()) : 0;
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

    char sub[128];
    snprintf(sub, sizeof(sub), "最近 %d 场对局 · 最多保留 50 场", count);
    DrawPageHeader(imGuiUI_, dl, wp, ws, "CS2D / MATCH LOG", "历史记录", sub, "ESC  返回");

    const float panelW = std::min(UI(1000.0f), ws.x - UI(120.0f));
    const float panelX = wp.x + (ws.x - panelW) * 0.5f;
    float y = wp.y + UI(146.0f);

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

    // ---- 列表 ----
    const float listH = std::max(UI(200.0f), (wp.y + vpH - UI(86.0f)) - y);
    ImGui::SetCursorScreenPos(ImVec2(panelX, y));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.047f, 0.063f, 0.082f, 0.94f));
    ImGui::BeginChild("##historyList", ImVec2(panelW, listH), false, 0);
    dl = ImGui::GetWindowDrawList();

    const float rowH = UI(56.0f);
    const float colX[8] = {
        UI(22.0f), UI(200.0f), UI(330.0f), UI(450.0f),
        UI(560.0f), UI(660.0f), UI(740.0f), panelW - UI(112.0f)
    };

    if (count == 0) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        DrawImGuiText(imGuiUI_, "还没有对局记录", p.x + panelW * 0.5f - UI(80.0f),
                      p.y + UI(110.0f), 150, 170, 190, 255, 20);
        DrawImGuiText(imGuiUI_, "完成一场比赛后，结果会整理在这里",
                      p.x + panelW * 0.5f - UI(120.0f), p.y + UI(146.0f),
                      110, 130, 150, 220, 14);
        ImGui::Dummy(ImVec2(panelW, UI(220.0f)));
    } else {
        // 表头
        {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            dl->AddRectFilled(ImVec2(p.x, p.y), ImVec2(p.x + panelW, p.y + UI(36.0f)),
                              IM_COL32(9, 14, 20, 220));
            dl->AddLine(ImVec2(p.x, p.y + UI(36.0f)), ImVec2(p.x + panelW, p.y + UI(36.0f)),
                        IM_COL32(58, 76, 94, 140));
            const char* heads[8] = { "时间", "模式", "地图", "比分", "K / D", "回合", "时长", "结果" };
            for (int c = 0; c < 8; ++c) {
                DrawImGuiText(imGuiUI_, heads[c], p.x + colX[c], p.y + UI(10.0f),
                              118, 138, 158, 255, 12);
            }
            ImGui::Dummy(ImVec2(panelW, UI(36.0f)));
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

            if ((i % 2) == 0) {
                dl->AddRectFilled(p, ImVec2(p.x + panelW, p.y + rowH), IM_COL32(255, 255, 255, 6));
            }
            dl->AddRectFilled(ImVec2(p.x, p.y + UI(12.0f)),
                              ImVec2(p.x + UI(3.0f), p.y + rowH - UI(12.0f)), accent);
            dl->AddLine(ImVec2(p.x, p.y + rowH), ImVec2(p.x + panelW, p.y + rowH),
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
                const char* label = MatchHistory::ResultLabel(r.result);
                const float pillW = UI(64.0f), pillH = UI(26.0f);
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

            ImGui::PushID(i);
            if (ImGui::InvisibleButton("##record", ImVec2(panelW,rowH))) ImGui::OpenPopup("战绩详情");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("查看结算详情");
            if (ImGui::BeginPopup("战绩详情")) {
                ImGui::Text("%s   %s   %s",r.time.c_str(),MatchHistory::MapLabel(r.mapId),MatchHistory::ModeLabel(r.modeId));
                ImGui::Text("T  %d : %d  CT    %s    %d 回合    %s",r.scoreT,r.scoreCT,
                    r.abandoned ? "提前离开" : MatchHistory::ResultLabel(r.result),r.rounds,dur);
                if (r.players.empty()) ImGui::TextDisabled("此旧记录仅保存了汇总数据");
                else {
                    ImGui::Text("获胜阵营  %s     玩家阵营  %s",r.winner==1?"T":r.winner==2?"CT":"—",
                        r.playerTeam==1?"T":r.playerTeam==2?"CT":"—");
                    int best=0;
                    for (const auto& p : r.players) best=std::max(best,p.kills);
                    for (const auto& p : r.players) {
                        ImGui::Text("%s  %s%s%s    %d / %d    $%d   %s",p.team==1?"T":"CT",p.name.c_str(),
                            p.local?" (你)":"",best>0 && p.kills==best?"  MVP":"",p.kills,p.deaths,p.money,p.alive?"存活":"阵亡");
                    }
                    ImGui::Separator();
                    ImGui::Text("接管 BOT 期间   %d 击杀   %d 死亡",r.takeoverKills,r.takeoverDeaths);
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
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

    if (count > 0) {
        char foot[96];
        snprintf(foot, sizeof(foot), "共 %d 场 · 胜率 %.0f%%", count, winRate);
        DrawImGuiText(imGuiUI_, foot, wp.x + ws.x - UI(72.0f) - UI(190.0f),
                      wp.y + vpH - UI(46.0f), 112, 132, 152, 210, 12);
    }

    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        if (actions.goState) actions.goState(MAIN_MENU);
    }

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

// 购买失败码 → 中文文案（契约 v1 第 3 节：执行期失败也必须显示对应原因）
static const char* BuyCodeText(Presentation::BuyCode code) {
    switch (code) {
        case Presentation::BuyCode::Ok:                return "";
        case Presentation::BuyCode::InvalidItem:       return "该物品不可购买";
        case Presentation::BuyCode::PlayerDead:        return "阵亡状态下无法购买";
        case Presentation::BuyCode::WindowClosed:      return "当前不是购买阶段";
        case Presentation::BuyCode::OutsideBuyZone:    return "不在购买区内";
        case Presentation::BuyCode::TeamRestricted:    return "本阵营无法购买该武器";
        case Presentation::BuyCode::NotInLoadout:      return "未配装";
        case Presentation::BuyCode::InsufficientFunds: return "余额不足";
        case Presentation::BuyCode::InventoryFull:     return "投掷物已满 4 个";
        case Presentation::BuyCode::ItemLimitReached:  return "该投掷物已达本轮购买或携带上限";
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
                si.disabledReason = "该类别在赛前配装中未配置武器";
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
            buyFlashText_ = "只能发放主武器和副武器";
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
            const std::string remStr = "购买剩余 " + std::to_string(sec) + " 秒";
            drawShadowText(remStr.c_str(), balP0.x + UI(16.0f), balP0.y + UI(46.0f),
                           sec <= 10 ? 239 : 156, sec <= 10 ? 119 : 176, sec <= 10 ? 102 : 194, 255, 14);
        } else {
            drawShadowText("死斗模式 · 购买区可用", balP0.x + UI(16.0f), balP0.y + UI(46.0f),
                           156, 176, 194, 255, 14);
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

        const char* statusTxt = (hoveredBuyItem->availability == Presentation::BuyCode::Ok)
                              ? "状态: 可购买（左键成交）"
                              : BuyCodeText(hoveredBuyItem->availability);
        const bool okSt = (hoveredBuyItem->availability == Presentation::BuyCode::Ok);
        drawShadowText(statusTxt, c0.x + UI(16.0f), c0.y + UI(136.0f),
                       okSt ? 145 : 239, okSt ? 222 : 138, okSt ? 175 : 124, 255, 14);

        if (hoveredBuyItem->refundAmount > 0) {
            char refBuf[64];
            std::snprintf(refBuf, sizeof(refBuf), "右键退一件 +$%d（可退 %d）",
                          hoveredBuyItem->refundAmount, hoveredBuyItem->refundQuantity);
            drawShadowText(refBuf, c0.x + UI(16.0f), c0.y + UI(166.0f), 146, 206, 250, 255, 13);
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
    } else if (hoveredBuyItem && hoveredBuyItem->request.kind == Presentation::BuyKind::Weapon &&
               (WeaponDB::Get(hoveredBuyItem->request.weapon).slot == WeaponSlotKind::Primary ||
                WeaponDB::Get(hoveredBuyItem->request.weapon).slot == WeaponSlotKind::Secondary) &&
               !ctx.dropBinding.empty()) {
        bottomMsg = ctx.dropBinding + " + 左键发枪";
        bottomOk = true;
    } else if (!wideScreen && hoveredBuyItem) {
        bottomMsg = hoveredBuyItem->name + " $" + std::to_string(hoveredBuyItem->price);
        if (hoveredBuyItem->availability != Presentation::BuyCode::Ok) {
            bottomMsg += " · " + std::string(BuyCodeText(hoveredBuyItem->availability));
        } else {
            bottomMsg += " · 左键购买";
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
        ? "携带 C4 · 负责下包\n拿到炸弹后按住 E 在包点安装"
        : "进攻方 · 歼灭全部敌人\n与队友配合清点，注意保存经济";
    const char* ctDesc = ctx.bombMode
        ? "阻止下包 / 拆除 C4\n在包点按住 E 拆弹"
        : "防守方 · 歼灭全部敌人\n卡点等待，注意对手的进攻方向";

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
    const float h = UI(400.0f);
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
    ImFont* titleFont = imGuiUI_ ? imGuiUI_->GetFont(static_cast<int>(UI(28.0f))) : nullptr;
    if (titleFont) ImGui::PushFont(titleFont);
    const float titleW = ImGui::CalcTextSize(title).x;
    ImGui::SetCursorPos(ImVec2((w - titleW) * 0.5f, UI(20.0f)));
    ImGui::TextColored(ImVec4(0.96f, 0.93f, 0.82f, 1.0f), "%s", title);
    if (titleFont) ImGui::PopFont();

    if (!ctx.mapName.empty()) {
        const std::string sub = "地图：" + ctx.mapName;
        const float subW = ImGui::CalcTextSize(sub.c_str()).x;
        ImGui::SetCursorPos(ImVec2((w - subW) * 0.5f, UI(62.0f)));
        ImGui::TextDisabled("%s", sub.c_str());
    }

    const float btnW = (w - UI(72.0f)) * 0.5f;
    const float btnH = UI(112.0f);
    const float btnY = UI(124.0f);

    auto sideCard = [&](int side, const char* name, const char* role,
                        const char* desc, ImVec4 accent, float x) {
        ImGui::SetCursorPos(ImVec2(x, btnY));
        ImGui::BeginGroup();
        ImGui::TextColored(accent, "%s", name);
        ImGui::TextDisabled("%s", role);
        ImGui::TextWrapped("%s", desc);
        ImGui::Dummy(ImVec2(0.0f, UI(16.0f)));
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
    sideCard(0, "T  恐怖分子", ctx.bombMode ? "进攻方 · 携带 C4" : "T 方 · 团队协作",
             ctx.bombMode ? "拿到炸弹后按住 E 在包点安装" : "与队友配合，歼灭全部敌人",
             accentFor(Team::T), UI(24.0f));
    sideCard(1, "CT  反恐精英", ctx.bombMode ? "防守方 · 拆除 C4" : "CT 方 · 团队协作",
             ctx.bombMode ? "阻止下包，或在包点按住 E 拆弹" : "与队友配合，歼灭全部敌人",
             accentFor(Team::CT), UI(24.0f) + btnW + UI(24.0f));

    const float rndW = UI(190.0f);
    const float rndH = UI(40.0f);
    ImGui::SetCursorPos(ImVec2((w - rndW) * 0.5f, UI(304.0f)));
    if (Controls::Button(imGuiUI_, "随机分配", ImVec2(rndW, rndH))) {
        if (actions.playClick) actions.playClick();
        if (actions.chooseSide) actions.chooseSide(-1);
    }

    ImGui::SetCursorPos(ImVec2(0.0f, h - UI(26.0f)));
    const char* hint = "选择后将重建首回合（不重新加载地图）";
    const float hintW = ImGui::CalcTextSize(hint).x;
    ImGui::SetCursorPosX((w - hintW) * 0.5f);
    ImGui::TextDisabled("%s", hint);

    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

// ============================================================================
// 对局结算页（参照 CS 的赛后记分板）
// - 背景：对局画面压暗（不切黑），与阵营弹窗同一套"半透明遮罩"语言
// - 页面切换动画：由 Engine 的全局 0.9s 黑场软切负责（和其它页面完全一致）
// ============================================================================
void GameUI::DrawMatchEnd(const MatchEndCtx& ctx, const Actions& actions) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();

    // 背景压暗：对局画面仍在背后（与阵营弹窗同一套遮罩语言）
    ImGui::GetBackgroundDrawList()->AddRectFilled(
        vp->WorkPos, ImVec2(vp->WorkPos.x + vp->WorkSize.x,
                            vp->WorkPos.y + vp->WorkSize.y),
        IM_COL32(4, 7, 10, 196));

    const float w = std::min(UI(760.0f), vp->WorkSize.x - UI(40.0f));
    const float h = std::min(UI(600.0f), vp->WorkSize.y - UI(40.0f));
    ImGui::SetNextWindowPos(
        ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f,
               vp->WorkPos.y + vp->WorkSize.y * 0.5f),
        ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.043f, 0.059f, 0.078f, 0.98f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.90f, 0.72f, 0.30f, 0.85f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, UI(12.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, UI(1.5f));
    ImGui::Begin("##matchEnd", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings);

    const auto teamColor = [](Team t) {
        const SDL_Color c = GetTeamVisualStyle(t).accent;
        return ImVec4(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, 1.0f);
    };

    // ---- 标题 ----
    ImFont* titleFont = imGuiUI_ ? imGuiUI_->GetFont(static_cast<int>(UI(26.0f))) : nullptr;
    if (titleFont) ImGui::PushFont(titleFont);
    {
        const char* title = "比赛结束";
        const float tw = ImGui::CalcTextSize(title).x;
        ImGui::SetCursorPos(ImVec2((w - tw) * 0.5f, UI(14.0f)));
        ImGui::TextColored(Palette::Text(), "%s", title);
    }
    if (titleFont) ImGui::PopFont();

    // ---- 胜方 + 比分 + 地图 ----
    {
        const char* verdict = (ctx.winner == 1) ? "恐怖分子胜利"
                            : (ctx.winner == 2) ? "反恐精英胜利" : "平局";
        const ImVec4 vc = (ctx.winner == 1) ? teamColor(Team::T)
                        : (ctx.winner == 2) ? teamColor(Team::CT)
                                            : Palette::TextDim();
        const float vw = ImGui::CalcTextSize(verdict).x;
        ImGui::SetCursorPos(ImVec2((w - vw) * 0.5f, UI(50.0f)));
        ImGui::TextColored(vc, "%s", verdict);

        char score[64];
        snprintf(score, sizeof(score), "%d : %d", ctx.scoreT, ctx.scoreCT);
        if (titleFont) ImGui::PushFont(titleFont);
        const float sw = ImGui::CalcTextSize(score).x;
        ImGui::SetCursorPos(ImVec2((w - sw) * 0.5f, UI(72.0f)));
        ImGui::TextColored(Palette::Accent(), "%s", score);
        if (titleFont) ImGui::PopFont();

        char sub[192];
        if (!ctx.mapName.empty()) {
            snprintf(sub, sizeof(sub), "%s   ·   %d 回合", ctx.mapName.c_str(),
                     ctx.roundCount);
        } else {
            snprintf(sub, sizeof(sub), "%d 回合", ctx.roundCount);
        }
        const float subW = ImGui::CalcTextSize(sub).x;
        ImGui::SetCursorPos(ImVec2((w - subW) * 0.5f, UI(116.0f)));
        ImGui::TextColored(Palette::TextFaint(), "%s", sub);
    }

    // ---- 两张队表（上下排列，参照 CS 记分板）----
    {
        std::vector<InGameCtx::ScoreRowView> tRows, ctRows;
        for (const auto& r : ctx.rows) {
            if (r.team == 1) tRows.push_back(r);
            else if (r.team == 2) ctRows.push_back(r);
        }
        auto byScore = [](const InGameCtx::ScoreRowView& a,
                          const InGameCtx::ScoreRowView& b) {
            if (a.kills != b.kills) return a.kills > b.kills;
            if (a.deaths != b.deaths) return a.deaths < b.deaths;
            return a.name < b.name;
        };
        std::sort(tRows.begin(), tRows.end(), byScore);
        std::sort(ctRows.begin(), ctRows.end(), byScore);

        int mvpKills = 0;
        for (const auto& r : ctx.rows) mvpKills = std::max(mvpKills, r.kills);

        const float x      = UI(28.0f);
        const float tableW = w - UI(56.0f);
        const float colName  = tableW * 0.60f;
        const float colKills = tableW * 0.20f;
        const float rowH     = UI(24.0f);

        float y = UI(140.0f);
        auto drawTeam = [&](Team team, const char* label,
                            const std::vector<InGameCtx::ScoreRowView>& rows) {
            char head[64];
            snprintf(head, sizeof(head), "%s   比分 %d", label,
                     team == Team::T ? ctx.scoreT : ctx.scoreCT);
            ImGui::SetCursorPos(ImVec2(x, y));
            ImGui::TextColored(teamColor(team), "%s", head);
            y += UI(20.0f);
            ImGui::SetCursorPos(ImVec2(x, y));
            ImGui::TextColored(Palette::TextFaint(), "%s", "名称");
            ImGui::SameLine(x + colName);
            ImGui::TextColored(Palette::TextFaint(), "%s", "击杀");
            ImGui::SameLine(x + colName + colKills);
            ImGui::TextColored(Palette::TextFaint(), "%s", "死亡");
            y += rowH;

            for (const auto& r : rows) {
                const bool isMvp = (r.kills > 0 && r.kills == mvpKills);
                const ImVec4 nameCol = r.isPlayer ? Palette::Accent()
                                      : (r.alive ? Palette::Text()
                                                 : Palette::TextDim());
                ImGui::SetCursorPos(ImVec2(x, y));
                // 玩家名本身可能已经是"你"，避免出现"你（你）"
                const bool nameHasSelf = r.name.find("你") != std::string::npos;
                ImGui::TextColored(nameCol, "%s%s%s", isMvp ? "★ " : "",
                                   r.name.c_str(),
                                   (r.isPlayer && !nameHasSelf) ? "（你）" : "");
                ImGui::SameLine(x + colName);
                ImGui::TextColored(r.isPlayer ? Palette::Accent() : Palette::Text(),
                                   "%d", r.kills);
                ImGui::SameLine(x + colName + colKills);
                ImGui::TextColored(Palette::TextDim(), "%d", r.deaths);
                y += rowH;
            }
            y += UI(10.0f);
        };

        drawTeam(Team::T, "T", tRows);
        drawTeam(Team::CT, "CT", ctRows);
    }

    // ---- 底部按钮 ----
    {
        const float btnW = UI(170.0f);
        const float btnH = UI(42.0f);
        const float gap  = UI(16.0f);
        const float totalW = btnW * 2.0f + gap;
        const float bx = (w - totalW) * 0.5f;
        const float by = h - UI(92.0f);

        ImGui::SetCursorPos(ImVec2(bx, by));
        if (Controls::Button(imGuiUI_, "返回主菜单", ImVec2(btnW, btnH))) {
            if (actions.playClick) actions.playClick();
            if (actions.goState) actions.goState(MAIN_MENU);
        }

        ImGui::SetCursorPos(ImVec2(bx + btnW + gap, by));
        if (Controls::Button(imGuiUI_, "再来一局", ImVec2(btnW, btnH), Controls::Finish::Champagne)) {
            if (actions.playClick) actions.playClick();
            if (actions.startMatch) actions.startMatch();
        }

        if (ctx.takeoverKills || ctx.takeoverDeaths) {
            ImGui::SetCursorPos(ImVec2(UI(28), by-UI(24)));
            ImGui::Text("接管 BOT 期间   %d 击杀   %d 死亡",ctx.takeoverKills,ctx.takeoverDeaths);
        }
        const char* hint = "Esc 返回主菜单";
        const float hintW = ImGui::CalcTextSize(hint).x;
        ImGui::SetCursorPos(ImVec2((w - hintW) * 0.5f, h - UI(30.0f)));
        ImGui::TextColored(Palette::TextFaint(), "%s", hint);
    }

    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

void GameUI::DrawLoadingOverlay(const char* title, const char* subtitle) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0,0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::Begin("##loadingOverlay", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
        ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);
    const float cx = vp->WorkPos.x + vp->WorkSize.x * 0.5f;
    const float cy = vp->WorkPos.y + vp->WorkSize.y * 0.5f;

    DrawImGuiTextCentered(imGuiUI_, title, cy - UI(20.0f),
                          232, 238, 234, 255, 24);
    DrawImGuiTextCentered(imGuiUI_, subtitle, cy + UI(18.0f),
                          145, 170, 190, 240, 15);

    // 缓慢扫过的金色细线，避免黑屏看起来像卡死
    const float barW = UI(210.0f);
    const float barX = cx - barW * 0.5f;
    const float barY = cy + UI(44.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(barX, barY), ImVec2(barX + barW, barY + UI(3.0f)),
                      IM_COL32(255, 255, 255, 26), UI(2.0f));

    const float segW = UI(64.0f);
    const float p = std::fmod(static_cast<float>(ImGui::GetTime()) * 0.65f, 1.0f);
    const float segX = barX + (barW + segW) * p - segW;
    const float x0 = std::max(barX, segX);
    const float x1 = std::min(barX + barW, segX + segW);
    if (x1 > x0) {
        dl->AddRectFilled(ImVec2(x0, barY), ImVec2(x1, barY + UI(3.0f)),
                          IM_COL32(230, 185, 80, 220), UI(2.0f));
    }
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
                           bool originalColors = false) {
        SDL_Texture *texture = nullptr;
        if (weaponIconCache_) {
            texture = originalColors ? weaponIconCache_->GetBuy(path) : weaponIconCache_->GetHud(path);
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
        const float w = std::min(UI(560), vpW * .56f), x = (vpW - w) * .5f, y = UI(12), h = UI(76);
        fg->AddRectFilled(ImVec2(x - UI(3), y + UI(3)), ImVec2(x + w + UI(3), y + h + UI(5)),
                          IM_COL32(0, 0, 0, 50), UI(10));
        Palette::DrawGlassPanel(fg, ImVec2(x, y), ImVec2(x + w, y + h), Palette::GlassTint(IM_COL32(15, 19, 25, 225)), UI(8));
        fg->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), IM_COL32(255, 255, 255, 27), UI(8));
        const bool deathmatch = ctx.playerTeam == Team::None;
        if (deathmatch) {
            const std::string title = "死斗   " + std::to_string(ctx.kills) + " 击杀";
            DrawImGuiTextCentered(imGuiUI, title.c_str(), y + UI(15), 231, 237, 242, 255, 27);
        } else {
            auto team = [&](Team id, int score, int alive, bool right) {
                const auto accent = GetTeamVisualStyle(id).accent;
                const float left = right ? x + w * .72f : x + UI(18);
                const float scoreX = right ? x + w * .62f : x + w * .30f;
                DrawImGuiText(imGuiUI, id == Team::T ? "TERRORISTS" : "COUNTER-T", left, y + UI(12), accent.r,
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
                ctx.bombPlanted ? static_cast<int>(std::ceil(ctx.bombTimer)) : ctx.roundRemainingSec;
            snprintf(timer, sizeof(timer), "%02d:%02d", std::max(0, remaining) / 60,
                     std::max(0, remaining) % 60);
            const bool urgent = ctx.bombPlanted || (remaining <= 10 && remaining > 0);
            DrawImGuiTextCentered(imGuiUI, timer, y + UI(8), urgent ? 242 : 232, urgent ? 123 : 239,
                                  urgent ? 105 : 245, 255, 28);
        }
        const char *phases[] = {"热身", "冻结", "购买", "交战"};
        const std::string subtitle = deathmatch ? "自由交战"
                                                : "第 " + std::to_string(ctx.roundNumber) + " 回合 · " +
                                                      phases[std::clamp(ctx.roundPhase, 0, 3)];
        DrawImGuiTextCentered(imGuiUI, subtitle.c_str(), y + UI(49), 145, 164, 179, 255, 13);
    }

    // ---- 左上角雷达下方：教练计划 ----
    if (!ctx.death.active && !ctx.bombSpectating && !ctx.coachReason.empty()) {
        char buf[256];
        snprintf(buf, sizeof(buf), "教练: %s", ctx.coachReason.c_str());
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

    // 屏幕中央提示：回合开始 / 回合胜负（带淡出）
    if (!ctx.announcement.empty() && ctx.announcementAlpha > 0.0f) {
        const Uint8 a = static_cast<Uint8>(std::clamp(ctx.announcementAlpha, 0.0f, 1.0f) * 255.0f);
        DrawImGuiTextCentered(imGuiUI, ctx.announcement.c_str(), ImGui::GetIO().DisplaySize.y * 0.36f, 255,
                              236, 150, a, 34);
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
        for (const auto& entry : ctx.killFeed) {
            const float yTarget = nextKillY;
            auto* storage = ImGui::GetStateStorage();
            const ImGuiID key = ImGui::GetID(("kill-" + std::to_string(entry.id)).c_str());
            const float oldY = storage->GetFloat(key, yTarget - UI(8));
            const float y = oldY + (yTarget - oldY) * (1 - std::exp(-ImGui::GetIO().DeltaTime * 20));
            storage->SetFloat(key, y);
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
    if (ctx.showScoreboard) {
        const ImGuiViewport *vp = ImGui::GetMainViewport();
        const float w = std::min(UI(760.0f), vp->WorkSize.x - UI(40.0f));
        const float h = std::min(UI(560.0f), vp->WorkSize.y - UI(40.0f));
        ImGui::SetNextWindowPos(
            ImVec2(vp->WorkPos.x + (vp->WorkSize.x - w) * 0.5f, vp->WorkPos.y + (vp->WorkSize.y - h) * 0.5f),
            ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.043f, 0.059f, 0.078f, 0.30f));
        ImGui::Begin("##Scoreboard", nullptr,
                     ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar |
                         ImGuiWindowFlags_AlwaysVerticalScrollbar);

        Palette::DrawGlassPanel(ImGui::GetBackgroundDrawList(), ImGui::GetWindowPos(),
            ImVec2(ImGui::GetWindowPos().x + w, ImGui::GetWindowPos().y + h),
            Palette::GlassTint(IM_COL32(15,19,25,220)), UI(6));

        // 顶部分数
        const ImVec2 top = ImGui::GetCursorScreenPos();
        const float band = ImGui::GetContentRegionAvail().x;
        auto* board = ImGui::GetWindowDrawList();
        board->AddRectFilledMultiColor(top,{top.x+band,top.y+UI(44)},IM_COL32(111,48,38,230),
            IM_COL32(31,61,100,235),IM_COL32(22,39,60,220),IM_COL32(61,36,33,220));
        ImGui::SetCursorScreenPos({top.x+UI(12),top.y+UI(11)});
        ImGui::Text("T   %d",ctx.scoreT);
        ImGui::SameLine(band*.43f);
        ImGui::TextUnformatted("对局战绩");
        ImGui::SameLine(band-UI(68));
        ImGui::Text("%d   CT",ctx.scoreCT);
        ImGui::SetCursorScreenPos({top.x,top.y+UI(48)});
        ImGui::Separator();

        // 列宽（设计基准，随 UI 缩放）
        const float colName = UI(210.0f);
        const float colKill = UI(80.0f);
        const float colDeath = UI(80.0f);
        const float colMoney = UI(110.0f);
        const float colState = UI(90.0f);

        auto drawHeaderRow = [&]() {
            ImGui::TextColored(Palette::TextFaint(), "%s", "名称");
            ImGui::SameLine(colName);
            ImGui::TextColored(Palette::TextFaint(), "%s", "击杀");
            ImGui::SameLine(colName + colKill);
            ImGui::TextColored(Palette::TextFaint(), "%s", "死亡");
            ImGui::SameLine(colName + colKill + colDeath);
            ImGui::TextColored(Palette::TextFaint(), "%s", "余额");
            ImGui::SameLine(colName + colKill + colDeath + colMoney);
            ImGui::TextColored(Palette::TextFaint(), "%s", "状态");
        };

        // 收集两队并按击杀数排序（同分按死亡数少优先）
        std::vector<InGameCtx::ScoreRowView> tRows, ctRows;
        for (const auto &r : ctx.scoreRows) {
            if (r.team == 1)
                tRows.push_back(r);
            else if (r.team == 2)
                ctRows.push_back(r);
        }
        auto byScore = [](const InGameCtx::ScoreRowView &a, const InGameCtx::ScoreRowView &b) {
            if (a.kills != b.kills)
                return a.kills > b.kills;
            if (a.deaths != b.deaths)
                return a.deaths < b.deaths;
            return a.name < b.name;
        };
        std::sort(tRows.begin(), tRows.end(), byScore);
        std::sort(ctRows.begin(), ctRows.end(), byScore);

        auto drawTeam = [&](const char *label, const std::vector<InGameCtx::ScoreRowView> &rows,
                            ImVec4 color) {
            ImGui::Spacing();
            ImGui::TextColored(color, "%s", label);
            ImGui::Separator();
            drawHeaderRow();
            int stripe = 0;
            for (const auto &r : rows) {
                const ImVec2 pos = ImGui::GetCursorScreenPos();
                const float height = ImGui::GetTextLineHeightWithSpacing();
                if (r.isPlayer || stripe++%2==0) board->AddRectFilled(pos,{pos.x+band,pos.y+height},
                    r.isPlayer ? IM_COL32(84,142,118,65) : IM_COL32(175,195,211,13), UI(2));
                const ImVec4 c = r.alive ? Palette::Text() : Palette::TextFaint();
                ImGui::TextColored(r.isPlayer ? Palette::Ally() : c, "%s%s", r.name.c_str(),
                                   r.isPlayer ? "（你）" : "");
                ImGui::SameLine(colName);
                ImGui::TextColored(c, "%d", r.kills);
                ImGui::SameLine(colName + colKill);
                ImGui::TextColored(c, "%d", r.deaths);
                ImGui::SameLine(colName + colKill + colDeath);
                ImGui::TextColored(c, "$%d", r.money);
                ImGui::SameLine(colName + colKill + colDeath + colMoney);
                if (r.alive) {
                    ImGui::TextColored(Palette::Ally(), "%s", "存活");
                } else {
                    ImGui::TextColored(Palette::Danger(), "%s", "阵亡");
                }
            }
        };

        drawTeam("T", tRows, ImVec4(0.95f, 0.72f, 0.30f, 1.0f));
        drawTeam("CT", ctRows, ImVec4(0.42f, 0.72f, 0.95f, 1.0f));

        ImGui::End();
        ImGui::PopStyleColor();
    }

    if (!ctx.death.active && !ctx.bombSpectating) {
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
            if (grenades.empty()) rows.push_back({"", "grenade-row", controls[GameAction::Slot4].Label(), 1, false, 3});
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
                DrawImGuiText(imGuiUI, item.binding.c_str(), x + UI(10), y + UI(20), 119, 139, 154, alpha, 12);
                const float cellW = (w - UI(44)) / std::max(4, static_cast<int>(grenades.size()));
                for (size_t i = 0; i < grenades.size(); ++i) {
                    const auto& grenade = *grenades[i];
                    const float left = x + UI(32) + cellW * i;
                    if (grenade.selected) {
                        fg->AddRectFilled(ImVec2(left, y + UI(5)), ImVec2(left + cellW - UI(3), y + h - UI(5)),
                                          IM_COL32(102,134,153,55), UI(4));
                        fg->AddLine(ImVec2(left + UI(6), y + h - UI(5)),
                                    ImVec2(left + cellW - UI(9), y + h - UI(5)), IM_COL32(166,210,232,alpha), UI(2));
                    }
                    weaponImage(grenade.icon, left + UI(5), y + UI(8), cellW - UI(13), UI(35),
                                static_cast<int>((grenade.selected ? 255 : 190) * row.alpha), true);
                    if (!grenade.binding.empty()) {
                        const auto key = FitHudText(imGuiUI, grenade.binding, cellW - UI(8), 10);
                        DrawImGuiText(imGuiUI, key.c_str(), left + UI(5), y + UI(41), 220, 230, 238, alpha, 10);
                    }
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
                        static_cast<int>((item.selected ? 255 : 185) * row.alpha), true);
            fg->PushClipRect(ImVec2(x + UI(123), y), ImVec2(x + w - UI(12), y + rowH), true);
            DrawImGuiText(imGuiUI, FitHudText(imGuiUI, item.name, UI(122), 14).c_str(), x + UI(125),
                          y + UI(9), item.selected ? 238 : 165, item.selected ? 243 : 176,
                          item.selected ? 248 : 187, alpha, 14);
            fg->PopClipRect();
            DrawImGuiText(imGuiUI, FitHudText(imGuiUI, item.binding, UI(21), 12).c_str(), x + UI(10),
                          y + UI(11), 119, 139, 154, alpha * 235 / 255, 12);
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
        const float moneyY = vpH - UI(24) - UI(44);
        const bool buying = ctx.roundPhase == 1 || ctx.roundPhase == 2;
        const float pulse = buying ? .75f + .25f * std::sin(static_cast<float>(ImGui::GetTime()) * 3) : .55f;
        fg->AddLine(ImVec2(x + UI(12), moneyY), ImVec2(x + w - UI(12), moneyY), IM_COL32(235,192,106,static_cast<int>(70*pulse)));
        const std::string money = "$" + std::to_string(ctx.money);
        DrawImGuiText(imGuiUI, money.c_str(), x + UI(125), moneyY + UI(10),
            244, buying ? 210 : 191, buying ? 126 : 103, static_cast<Uint8>(190 + 65*pulse), 24);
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
                DrawImGuiTextCentered(imGuiUI, "自由视角 · 队友共享视野", yBase - UI(4.0f),
                                      255, 225, 140, 255, 20);
                if (ctx.showSpectatorHints)
                    DrawImGuiTextCentered(imGuiUI,
                                          (keyName(GameAction::Spectate) + " 回到队友视角 · " +
                                       keyName(GameAction::Forward) + keyName(GameAction::Left) +
                                       keyName(GameAction::Back) + keyName(GameAction::Right) + " 移动镜头")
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
                                       " 切换 BOT" + (ctx.canTakeOver ? " · " + keyName(GameAction::Interact) + " 接管" : ""))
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
                imGuiUI, ctx.bombIntel ? "C4 掉落在已知位置（地图有标记）" : "C4 掉在地上 · 靠近可拾取",
                yBase, 255, 150, 110, 255, 16);
        } else if (ctx.hasC4) {
            if (ctx.plantProgress > 0.0f) {
                char buf[64];
                snprintf(buf, sizeof(buf), "正在安装 C4 … %d%%",
                         static_cast<int>(ctx.plantProgress * 100.0f));
                DrawImGuiTextCentered(imGuiUI, buf, yBase, 255, 190, 90, 255, 18);
            } else {
                DrawImGuiTextCentered(
                    imGuiUI, ("你携带 C4 · 在包点按住 " + keyName(GameAction::Interact) + " 安装").c_str(),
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
    auto* draw = ImGui::GetForegroundDrawList();
    const float w = ImGui::GetIO().DisplaySize.x, h = ImGui::GetIO().DisplaySize.y;
    const float perimeter = 2*(w+h);
    const float spread = std::min(w,h)*.15f;
    const float depth = std::min(w,h)*.08f;
    auto edgePosition = [&](float distance) {
        if (distance < w) return ImVec2(distance,0);
        distance -= w;
        if (distance < h) return ImVec2(w,distance);
        distance -= h;
        if (distance < w) return ImVec2(w-distance,h);
        return ImVec2(0,h-(distance-w));
    };
    auto strength = [&](float distance) {
        float total = 0;
        for (const auto& hit : hits) {
            if (hit.remaining <= 0) continue;
            const float dx=std::cos(hit.angle), dy=std::sin(hit.angle);
            const float reach=std::min(w*.5f/std::max(std::abs(dx),.0001f),h*.5f/std::max(std::abs(dy),.0001f));
            const float x=w*.5f+dx*reach, y=h*.5f+dy*reach;
            float target=0;
            if (y < .1f) target=x;
            else if (x > w-.1f) target=w+y;
            else if (y > h-.1f) target=w+h+(w-x);
            else target=2*w+h+(h-y);
            const float delta=std::remainder(distance-target,perimeter)/spread;
            const float fade=std::clamp(hit.remaining/.2f,0.0f,1.0f);
            total += 140*std::exp(-4.5f*delta*delta)*fade*fade;
        }
        return std::min(total,160.0f);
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

void GameUI::DrawCombatHints(const KeyBindings &bindings) {
    const HudScale hudScale;
    const auto *viewport = ImGui::GetMainViewport();
    const GameAction actions[] = {GameAction::Fire,     GameAction::Scope,      GameAction::Reload,
                                  GameAction::Interact, GameAction::Stealth,    GameAction::Buy,
                                  GameAction::Drop,     GameAction::QuickSwitch};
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
