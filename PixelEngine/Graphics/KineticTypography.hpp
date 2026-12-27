#pragma once

// Presentation-only timing and geometry for the split/masked title language.
// The owning match/streak clock drives this, never wall-clock time or RNG.
#include "../ThirdParty/imgui/imgui.h"
#include <algorithm>
#include <cmath>
#include <string_view>

namespace KineticTypography {

inline float Smooth(float x) {
    x = std::clamp(x, 0.f, 1.f);
    return x * x * (3.f - 2.f * x);
}
inline float EaseOut(float x) {
    x = 1.f - std::clamp(x, 0.f, 1.f);
    return 1.f - x*x*x;
}

struct Pose {
    float apertureX = 1.f;
    float apertureY = 1.f;
    float displacement = 0.f;
    float seam = 0.f;
    float opacity = 1.f;
    float scan = 0.f;
    float energy = 0.f;
    bool fragmented = false;
};

inline constexpr float EntrySeconds = .36f;
inline constexpr float ExitSeconds = .28f;

inline float AnnouncementLifetime(std::string_view text) {
    // Existing SimEvent presentation holds: RoundStart 2.0 s, RoundEnd 2.4 s.
    return text == "Terrorists Win" || text == "Counter-Terrorists Win" ? 2.4f : 2.f;
}

inline Pose Sample(float elapsed, float lifetime, bool playExit = true) {
    const float duration = std::max(.001f, lifetime);
    const float age = std::clamp(elapsed, 0.f, duration);
    const float enterTime = std::min(EntrySeconds, duration * .42f);
    const float exitTime = std::min(ExitSeconds, duration * .34f);
    const float enter = EaseOut(age / enterTime);
    const float open = Smooth((age / enterTime - .12f) / .80f);
    const float leave = playExit ? Smooth((age - (duration - exitTime)) / exitTime) : 0.f;
    const float activate = Smooth(age / std::min(.085f, enterTime));
    Pose p;
    p.apertureX = (.12f + .88f * enter) * (1.f - .72f * leave);
    p.apertureY = (.10f + .90f * open) * (1.f - .90f * leave);
    p.displacement = (1.f - enter) + .60f * leave;
    p.seam = (1.f - Smooth(age / enterTime)) + .45f * leave;
    p.opacity = activate * (1.f - leave);
    p.scan = Smooth(age / enterTime);
    p.energy = std::max(1.f - Smooth(age / enterTime), leave) * p.opacity;
    p.fragmented = age < enterTime || leave > .001f;
    return p;
}

inline ImU32 Fade(ImU32 color, float alpha) {
    const ImU32 a = static_cast<ImU32>(std::clamp(alpha, 0.f, 1.f) *
        static_cast<float>((color >> IM_COL32_A_SHIFT) & 255u) + .5f);
    return (color & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
}

struct Layout {
    ImVec2 textPos{};
    ImVec2 textSize{};
    float fontSize = 0.f;
    float halfPlate = 0.f;
};

// Width is expressed in final viewport pixels; this is also valid for narrow
// windows and when render scale and display/UI scale differ.
inline Layout Fit(ImFont* font, float fontSize, const char* text,
                  float cx, float y, float availableWidth, float unit) {
    Layout l;
    const float room = std::max(1.f, availableWidth);
    const float maxText = std::max(1.f, room - 38.f*unit);
    l.fontSize = std::max(1.f, fontSize);
    l.textSize = font->CalcTextSizeA(l.fontSize, 100000.f, 0.f, text);
    if (l.textSize.x > maxText) {
        l.fontSize *= maxText / l.textSize.x;
        l.textSize = font->CalcTextSizeA(l.fontSize, 100000.f, 0.f, text);
    }
    l.textPos = {cx - l.textSize.x * .5f, y};
    l.halfPlate = std::min(room * .5f, (l.textSize.x + 84.f*unit)*.5f);
    return l;
}

// Three separately clipped strips are translated by opposing offsets while a
// horizontal aperture opens. The settled pose emits one uninterrupted glyph
// run, so stems never suffer fractional-pixel seams during the reading hold.
inline void Draw(ImDrawList* dl, ImFont* font, float fontSize, const char* text,
                 float cx, float y, float availableWidth, float unit,
                 ImU32 ink, ImU32 accent, const Pose& pose, float alpha = 1.f,
                 bool framed = false) {
    if (!dl || !font || !text || !*text) return;
    unit = std::max(.1f, unit);
    alpha = std::clamp(alpha, 0.f, 1.f) * pose.opacity;
    if (alpha <= .005f) return;
    const auto l = Fit(font, fontSize, text, cx, y, availableWidth, unit);
    const float h = l.textSize.y;
    const float mid = y + h*.53f;
    const float gap = unit * 3.5f * pose.seam;
    const float offset = unit * std::min(26.f, l.fontSize/unit*.67f) * pose.displacement;
    const float halfClip = std::min(availableWidth*.5f,
        (l.textSize.x*.5f + 13.f*unit + offset) * pose.apertureX);
    const float clipH = (h*.5f + gap + 5.f*unit) * pose.apertureY;
    const ImVec2 clipMin(cx - halfClip, mid - clipH);
    const ImVec2 clipMax(cx + halfClip, mid + clipH);
    const float plateHalf = l.halfPlate * pose.apertureX;
    const float detail = pose.energy * std::clamp(alpha,0.f,1.f);

    if (framed) {
        const float padding = 11.f*unit;
        const float top = y - padding, bottom = y + h + padding;
        const float left = cx - plateHalf, right = cx + plateHalf;
        // Thin-cut metal/glass ribbon instead of an opaque modal panel.
        dl->AddRectFilledMultiColor({left,top}, {cx,bottom},
            Fade(IM_COL32(14,21,29,24),alpha),Fade(IM_COL32(12,20,28,222),alpha),
            Fade(IM_COL32(8,13,20,231),alpha),Fade(IM_COL32(14,21,29,24),alpha));
        dl->AddRectFilledMultiColor({cx,top}, {right,bottom},
            Fade(IM_COL32(12,20,28,222),alpha),Fade(IM_COL32(14,21,29,24),alpha),
            Fade(IM_COL32(14,21,29,24),alpha),Fade(IM_COL32(8,13,20,231),alpha));
        const float edge = std::max(1.f, 1.25f*unit);
        const float arm = std::min(21.f*unit,plateHalf*.45f);
        auto bracket = [&](float x, float dir) {
            dl->AddLine({x,top}, {x+dir*arm,top}, Fade(accent,alpha*.88f), edge);
            dl->AddLine({x,top}, {x,bottom}, Fade(accent,alpha*.62f), edge);
            dl->AddLine({x,bottom}, {x+dir*arm,bottom}, Fade(accent,alpha*.88f), edge);
        };
        bracket(left,1.f); bracket(right,-1.f);
        dl->AddLine({cx - plateHalf*.60f,bottom},{cx + plateHalf*.60f,bottom},
            Fade(accent,alpha*.82f),edge);
        // A restrained scanning highlight, present only in transition.
        if (detail > .01f) {
            const float sw = std::min(60.f*unit,plateHalf*.65f);
            const float scanX = left + (right-left)*pose.scan;
            const float a = std::max(left, scanX-sw), b = std::min(right,scanX+sw);
            if (a < b) dl->AddRectFilled({a,bottom-3.f*unit},{b,bottom},
                Fade(accent,detail*.70f));
        }
    }

    const ImU32 color = Fade(ink,alpha);
    if (!pose.fragmented) {
        const ImVec4 fineClip(cx-availableWidth*.5f,y-4.f*unit,
                              cx+availableWidth*.5f,y+h+4.f*unit);
        dl->AddText(font,l.fontSize,{l.textPos.x,y+unit},Fade(IM_COL32(2,6,9,190),alpha),text,
                    nullptr,0.f,&fineClip);
        dl->AddText(font,l.fontSize,l.textPos,color,text,nullptr,0.f,&fineClip);
        return;
    }
    if (clipMax.x <= clipMin.x || clipMax.y <= clipMin.y) return;
    auto slice = [&](float start, float end, float dx, float dy) {
        const ImVec4 r(clipMin.x,std::max(clipMin.y,y+h*start+dy),
                       clipMax.x,std::min(clipMax.y,y+h*end+dy));
        if (r.w <= r.y) return;
        const ImVec2 at(l.textPos.x+dx,y+dy);
        // Short offset accent echo in the active sliced frames; not a
        // full-screen flash and never present once the title has settled.
        if (detail > .01f)
            dl->AddText(font,l.fontSize,{at.x-dx*.25f,at.y},Fade(accent,detail*.38f),
                        text,nullptr,0.f,&r);
        dl->AddText(font,l.fontSize,at,color,text,nullptr,0.f,&r);
    };
    slice(-.12f,.43f,-offset,-gap);
    slice(.43f,.61f,offset*.36f,0.f);
    slice(.61f,1.12f,offset,gap);
    if (detail > .01f) {
        // The hairline visually joins the displaced glyphs at the aperture.
        dl->AddLine({clipMin.x,mid},{clipMax.x,mid},Fade(accent,detail*.50f),
                    std::max(1.f,unit));
    }
}

} // namespace KineticTypography
