#pragma once

#include "ControlMaterial.hpp"
#include <initializer_list>

namespace MainMenu {

// All foreground colours inherit the lobby's fade during 3D focus.
inline ImU32 Ink(int r, int g, int b, int a = 255) {
    return ImGui::GetColorU32(IM_COL32(r, g, b, a));
}

inline void DrawBrand(ImDrawList* dl, ImVec2 pos) {
    // Slanted CS2D lettering, drawn at canvas resolution without an extra font atlas.
    auto letter = [&](float x, ImU32 color, std::initializer_list<ImVec2> points) {
        for (const auto& p : points)
            dl->PathLineTo({pos.x + UI(x + p.x + (52 - p.y) * .18f), pos.y + UI(p.y)});
        dl->PathFillConcave(color);
    };
    const ImU32 white = Ink(249, 249, 244), gold = Ink(249, 196, 108);
    letter(0, white, {{10,0},{45,0},{45,12},{15,12},{15,40},{45,40},{45,52},
                      {10,52},{0,42},{0,10}});
    letter(50, white, {{9,0},{45,0},{45,12},{14,12},{14,20},{36,20},{45,29},
                       {45,43},{36,52},{0,52},{0,40},{31,40},{31,32},{9,32},{0,23},{0,9}});
    letter(100, gold, {{0,0},{36,0},{45,9},{45,23},{36,32},{14,32},{14,40},
                       {45,40},{45,52},{0,52},{0,29},{9,20},{31,20},{31,12},{0,12}});
    letter(150, gold, {{0,0},{35,0},{46,11},{46,41},{35,52},{0,52},{0,40},
                       {31,40},{31,12},{0,12}});
    letter(150, gold, {{0,11},{15,11},{15,41},{0,41}});
}

enum class Icon { Loadout, History, Settings, Exit, Scene };

inline void DrawIcon(ImDrawList* dl, Icon icon, ImVec2 center, float size, ImU32 color) {
    const float unit = size / 24.f;
    const float stroke = std::max(1.f, unit * 1.65f);
    auto at = [&](float x, float y) {
        return ImVec2(center.x + (x - 12) * unit, center.y + (y - 12) * unit);
    };
    auto line = [&](std::initializer_list<ImVec2> points) {
        for (const auto& p : points) dl->PathLineTo(at(p.x, p.y));
        dl->PathStroke(color, ImDrawFlags_None, stroke);
    };
    switch (icon) {
    case Icon::Loadout:
        line({{2,6},{22,6},{22,11},{10,11},{7,20},{2,20},{5,11},{2,11},{2,6}});
        line({{9,15},{14,15},{15,11}});
        line({{6,6},{6,9}});
        break;
    case Icon::History:
        dl->PathArcTo(center, 9 * unit, -2.57f, 2.52f, 32);
        dl->PathStroke(color, ImDrawFlags_None, stroke);
        line({{2,3},{2,9},{8,9}});
        line({{12,6},{12,12},{16,15}});
        break;
    case Icon::Settings:
        for (int y : {6, 12, 18}) {
            const float x = y == 12 ? 16.f : 8.f;
            line({{2.f, float(y)}, {x - 2, float(y)}});
            line({{x + 2, float(y)}, {22.f, float(y)}});
            dl->AddCircle(at(x, float(y)), 2 * unit, color, 12, stroke);
        }
        break;
    case Icon::Exit:
        dl->PathArcTo(center, 9 * unit, -.94f, 4.08f, 32);
        dl->PathStroke(color, ImDrawFlags_None, stroke);
        line({{12,1},{12,12}});
        break;
    case Icon::Scene:
        dl->AddRect(at(2,4), at(22,20), color, unit * 2, 0, stroke);
        line({{2,17},{8,11},{12,15},{15,12},{22,19}});
        dl->AddCircleFilled(at(16,8), unit * 1.5f, color);
        break;
    }
}

inline void Label(ImGuiUI* ui, const char* text, ImVec2 left, int size, ImU32 color) {
    ImGui::PushFont(ui ? ui->GetFont(size) : nullptr);
    ImGui::GetWindowDrawList()->AddText({left.x, left.y - ImGui::GetFontSize() * .5f}, color, text);
    ImGui::PopFont();
}

inline void Chevron(ImDrawList* dl, ImVec2 center, float half, ImU32 color, bool up = false) {
    for (int i : {-1, 0, 1}) {
        const float x = (i == 0 ? .5f : -.5f) * half;
        const float y = i * half;
        dl->PathLineTo({center.x + (up ? y : x), center.y + (up ? -x : y)});
    }
    dl->PathStroke(color, ImDrawFlags_None, std::max(1.f, UI(2.4f)));
}

inline bool Mode(ImGuiUI* ui, ImVec2 pos, ImVec2 size, const char* title, const char* detail,
                 bool primary) {
    ImGui::SetCursorScreenPos(pos);
    const bool clicked = ImGui::InvisibleButton(title, size, ImGuiButtonFlags_EnableNav);
    const auto state = Controls::ItemState();
    const bool lit = state.hover;
    const ImRect box(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    const ImVec2 a = box.Min, b = box.Max;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float cut = UI(primary ? 24 : 16);
    const ImVec2 edge[] = {a, {b.x,a.y}, {b.x,b.y-cut}, {b.x-cut,b.y}, {a.x,b.y}};
    const ImU32 start = primary ? IM_COL32(255,218,151,255) : IM_COL32(24,35,45,255);
    const ImU32 end = primary ? IM_COL32(225,162,75,255) : IM_COL32(46,62,74,255);
    const int first = dl->VtxBuffer.Size;
    dl->AddConvexPolyFilled(edge, 5, Ink(255,255,255,primary ? 255 : 232));
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, first, dl->VtxBuffer.Size, a, b,
        state.down ? end : start, state.down ? start : end);
    if (lit) dl->AddConvexPolyFilled(edge, 5, Ink(255,246,220,30));
    dl->AddPolyline(edge, 5, Ink(255,241,207,lit ? 230 : 78), ImDrawFlags_Closed, std::max(1.f, UI(1)));

    const float cy = box.GetCenter().y + (state.down ? UI(2) : 0);
    const float x = a.x + UI(32);
    const ImU32 ink = primary ? Ink(34,29,23) : Ink(249,250,250);
    Label(ui, title, {x, cy - UI(primary ? 17 : 15)}, primary ? 34 : 28, ink);
    Label(ui, detail, {x, cy + UI(primary ? 24 : 20)}, 23,
          primary ? Ink(80,58,28) : Ink(199,212,222));
    const ImVec2 arrow(b.x - UI(lit ? 42 : 48), cy);
    if (primary) {
        const ImU32 marking = Ink(92,56,15,45);
        dl->AddCircle(arrow, UI(29), marking, 48, UI(1.5f));
        for (const ImVec2 dir : {ImVec2(0,1), ImVec2(0,-1), ImVec2(1,0), ImVec2(-1,0)})
            dl->AddLine({arrow.x + dir.x*UI(24), cy + dir.y*UI(24)},
                        {arrow.x + dir.x*UI(35), cy + dir.y*UI(35)}, marking, UI(2));
    }
    Chevron(dl, arrow, UI(primary ? 10 : 8), ink);
    ImGui::RenderNavCursor(box, ImGui::GetItemID());
    return clicked;
}

inline bool Shortcut(ImGuiUI* ui, ImVec2 pos, ImVec2 size, Icon icon, const char* text) {
    ImGui::SetCursorScreenPos(pos);
    const bool clicked = ImGui::InvisibleButton(text, size, ImGuiButtonFlags_EnableNav);
    const auto state = Controls::ItemState();
    const bool lit = state.hover;
    const ImRect box(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool side = icon == Icon::Loadout || icon == Icon::History;
    if (side || lit)
        dl->AddRectFilled(box.Min, box.Max, Ink(13,22,31,lit ? 240 : 214), UI(4));
    const float cy = box.GetCenter().y + (state.down ? UI(2) : 0);
    const ImU32 color = lit ? Ink(255,210,134) : Ink(241,244,246);
    DrawIcon(dl, icon, {box.Min.x + UI(side ? 36 : 24), cy}, UI(side ? 29 : 23), color);
    Label(ui, text, {box.Min.x + UI(side ? 68 : 46), cy}, side ? 28 : 23, color);
    if (side || icon == Icon::Scene)
        Chevron(dl, {box.Max.x - UI(side ? 28 : 19), cy}, UI(6), color, icon == Icon::Scene);
    ImGui::RenderNavCursor(box, ImGui::GetItemID());
    return clicked;
}

} // namespace MainMenu
