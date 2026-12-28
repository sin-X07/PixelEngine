#pragma once
#include "GameUI.hpp"
#include "MainMenu.hpp"
#include <cmath>
#include <cstdio>

namespace MainMenu {
inline void MusicPlayer(ImGuiUI* ui, const GameUI::MenuCtx& ctx, const GameUI::Actions& actions, ImVec2 pos) {
    const int count = std::clamp(ctx.musicTrackCount, 0, 8);
    if (!count || !ctx.musicTrackLabels[0]) return;
    const int index = std::clamp(ctx.musicTrack, 0, count - 1);
    const bool muted = ctx.muted || ctx.masterVolume==0;
    const bool silentMusic = !muted && ctx.musicVolume==0;
    const bool showPlay = ctx.musicPaused || silentMusic;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const auto white = Ink(247,248,247), amber = Ink(255,201,116), soft = Ink(199,214,225);
    auto at = [pos](float x, float y) { return ImVec2(pos.x + UI(x), pos.y + UI(y)); };
    const auto button = [&](const char* id, float x, float y, float w, float h, const char* hint) {
        ImGui::SetCursorScreenPos(at(x,y));
        bool clicked = ImGui::InvisibleButton(id, {UI(w), UI(h)});
        if (ImGui::IsItemHovered()) {
            dl->AddRectFilled(at(x,y), at(x+w,y+h), Ink(255,255,255,22), UI(4));
            if (hint) ImGui::SetTooltip("%s", hint);
        }
        return clicked;
    };
    ImGui::PushID("lobbyRadio");
    dl->AddRectFilled(pos, at(464,138), Ink(8,17,26,202), UI(8));
    dl->AddLine(at(19,0), at(88,0), amber, UI(2));
    for (int i=0;i<5;++i) {
        float amp = showPlay || muted ? 2 :
            4 + 7 * std::abs(std::sin(8 * ctx.musicPosition + 1.3f * i));
        dl->AddRectFilled(at(20+5*i,31-amp), at(23+5*i,31+amp), amber);
    }
    if (button("playlist",50,9,254,44,"打开歌单")) ImGui::OpenPopup("tracks");
    Label(ui,ctx.musicTrackLabels[index],at(57,31),23,white);
    Chevron(dl,at(288,31),UI(5),soft,true);
    ImGui::SetNextWindowPos(at(0,58),ImGuiCond_Appearing);
    if (ImGui::BeginPopup("tracks")) {
        ImGui::SeparatorText("大厅歌单");
        for (int i=0;i<count;++i) {
            if (ImGui::Selectable(ctx.musicTrackLabels[i],i==index,0,{UI(298),UI(35)}) && actions.setMusicTrack)
                actions.setMusicTrack(i);
        }
        ImGui::EndPopup();
    }
    for (int dir : {-1,1}) {
        float x = 384 + dir*49;
        if (button(dir<0?"prev":"next",x-21,9,42,44,dir<0?"上一首":"下一首") && actions.setMusicTrack)
            actions.setMusicTrack((index+count+dir)%count);
        dl->AddTriangleFilled(at(x-7*dir,22),at(x-7*dir,40),at(x+6*dir,31),white);
        dl->AddLine(at(x+8*dir,22),at(x+8*dir,40),white,UI(3));
    }
    if (button("play",362,9,44,44,silentMusic?"开启音乐（40%）":ctx.musicPaused?"播放":"暂停")) {
        if (silentMusic && actions.setMusicVolume) actions.setMusicVolume(40);
        if ((!silentMusic || ctx.musicPaused) && actions.toggleMusic) actions.toggleMusic();
    }
    dl->AddCircleFilled(at(384,31),UI(20),amber,32);
    const auto dark = Ink(19,25,31);
    if (showPlay) dl->AddTriangleFilled(at(379,21),at(379,41),at(394,31),dark);
    else for (float x : {377.f,386.f}) dl->AddRectFilled(at(x,23),at(x+5,39),dark);
    auto slider = [&](const char* id,float x,float y,float w,float fraction,ImU32 color,auto changed) {
        ImGui::SetCursorScreenPos(at(x,y-12));
        ImGui::InvisibleButton(id,{UI(w),UI(24)});
        bool hot = ImGui::IsItemActive() || ImGui::IsItemHovered();
        if (ImGui::IsItemActive()) {
            fraction = std::clamp((ImGui::GetIO().MousePos.x-at(x,y).x)/UI(w),0.f,1.f);
            changed(fraction);
        }
        float end=x+w*std::clamp(fraction,0.f,1.f);
        dl->AddRectFilled(at(x,y-2),at(x+w,y+2),Ink(154,175,191,96),UI(2));
        dl->AddRectFilled(at(x,y-2),at(end,y+2),color,UI(2));
        dl->AddCircleFilled(at(end,y),UI(hot?6:4),color);
    };
    slider("seek",22,69,420,ctx.musicDuration>0 ? ctx.musicPosition/ctx.musicDuration : 0,amber,
           [&](float p) { if (actions.seekMusic) actions.seekMusic(p); });
    const int t = std::max(0,int(ctx.musicPosition)), length = std::max(0,int(ctx.musicDuration));
    char stamp[40];
    std::snprintf(stamp,sizeof(stamp),"%02d:%02d  /  %02d:%02d",t/60,t%60,length/60,length%60);
    Label(ui,stamp,at(20,108),19,soft);
    if (button("repeat",154,90,98,36,"切换循环方式") && actions.toggleRepeat) actions.toggleRepeat();
    Label(ui,ctx.repeatMusic?"单曲循环":"列表循环",at(164,108),19,ctx.repeatMusic?amber:soft);
    char volume[32];
    std::snprintf(volume,sizeof(volume),"音乐 %d",ctx.musicVolume);
    Label(ui,muted?"总静音":volume,at(261,108),19,muted||!ctx.musicVolume?amber:soft);
    slider("volume",350,108,92,ctx.musicVolume*.01f,white,
           [&](float p) { if (actions.setMusicVolume) actions.setMusicVolume(int(std::round(100*p))); });
    ImGui::PopID();
}
} // namespace MainMenu
