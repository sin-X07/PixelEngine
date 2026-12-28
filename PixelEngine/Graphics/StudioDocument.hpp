#pragma once
#include "../Storage/SkinLibrary.hpp"
#include "ImGuiUI.hpp"
#include <deque>
#include <cstdio>

namespace Skin {
// The editor writes the same bounded PXS data used by the match and network.
class StudioDocument {
protected:
    enum Mode { Pen, Rubber, Bucket, Fade, Pattern, Decal, Select, Picker, Hand };
    static constexpr const char *themes[] = {"原始外观", "潮汐", "熔岩", "极光", "荒漠迷彩", "夜航"};
    struct Snapshot {
        Design art;
        std::string name;
        int preset;
    };
    Design d;
    char title[49] = "未命名";
    std::deque<Snapshot> undo, redo;
    int preset = 0, layer = 1, active = -1;
    Mode mode = Pen;
    int pattern = Stripes, shape = Star, brush = 16, spacing = 24, stamp = 40, angle = 0;
    int tolerance = 24;
    bool wholeLayer = false;
    unsigned ink = 0x46d6c0;
    bool dirty = true, reload = true, draftPending = false;
    std::string message;
    double messageUntil = 0;
    static bool same(const Design &a, const Design &b) { return a.weapon == b.weapon && a.knife == b.knife; }
    static std::string draftPath(const Design &a) {
        return "drafts/" + std::to_string(int(a.weapon)) + "_" + Knives::Get(a.knife).key + ".pxs";
    }
    static unsigned rgb(const Byte *c) { return (c[0] << 16) | (c[1] << 8) | c[2]; }
    static void setColor(Byte *p, unsigned c) {
        p[0] = Byte(c >> 16);
        p[1] = Byte(c >> 8);
        p[2] = Byte(c);
    }
    static Mark mark(int tool, int z, int x, int y, int size, unsigned c) {
        return {Byte(tool), Byte(z),    Byte(x),       Byte(y),      Byte(x),
                Byte(y),    Byte(size), Byte(c >> 16), Byte(c >> 8), Byte(c)};
    }
    static Design themed(Design a, int i) {
        a.marks.clear();
        a.finish = 0;
        a.opacity[0] = 225;
        if (!i)
            return a;
        constexpr unsigned pairs[][2] = {{0, 0},
                                         {0x06253f, 0x41e8cd},
                                         {0x551024, 0xff8736},
                                         {0x5033ad, 0xf2a0e1},
                                         {0x3f4537, 0xc3ab7a},
                                         {0x112135, 0x32587a}};
        setColor(a.secondary, pairs[i][1]);
        auto m = mark(i == 4 ? Camo : Gradient, 0, 32, 128, 24, pairs[i][0]);
        m.endX = 225;
        a.marks.push_back(m);
        a.finish = i == 5 ? 2 : i == 4 ? 0 : 1;
        if (i == 1 || i == 2 || i == 5) {
            int x = i == 1 ? 128 : 92;
            for (int j = 0; j < 2; j++) {
                auto stripe = mark(Brush, 0, x + 15 * j, 0, j ? 4 : 11, i == 5 ? 0xf3b85b : 0xf9ead0);
                stripe.endX -= 15;
                stripe.endY = 255;
                a.marks.push_back(stripe);
            }
        }
        return a;
    }
    void notify(std::string s) {
        message = std::move(s);
        messageUntil = ImGui::GetTime() + 2.6;
    }
    void change() {
        dirty = draftPending = true;
        preset = -1;
    }
    Snapshot snap() const { return {d, title, preset}; }
    void checkpoint() {
        if (undo.size() >= 80)
            undo.pop_front();
        undo.push_back(snap());
        redo.clear();
    }
    void replace(const Design &art, const std::string &name, int index) {
        reload |= !same(d, art);
        d = art;
        std::snprintf(title, sizeof(title), "%s", name.c_str());
        active = -1;
        change();
        preset = index;
    }
    void history(bool back) {
        auto &src = back ? undo : redo;
        if (src.empty())
            return;
        (back ? redo : undo).push_back(snap());
        auto state = std::move(src.back());
        src.pop_back();
        replace(state.art, state.name, state.preset);
    }
    Entry current() const { return {title, decode(d.encode())}; }
    bool stash() {
        if (!draftPending)
            return true;
        auto e = current();
        if (!validName(e.name))
            e.name = "未命名";
        if (!write(draftPath(d), e)) {
            notify("草稿保存失败，请检查目录");
            return false;
        }
        draftPending = false;
        return true;
    }
    void switchTo(Design a, bool t) {
        if (!stash())
            return;
        auto e = read(location(draftPath(a)));
        if (!e.art || !same(*e.art, a))
            e = read(location(slotPath(t, a.weapon, a.knife)));
        if (e.art && same(*e.art, a))
            replace(*e.art, e.name, -1);
        else
            replace(a, "未命名", 0);
        draftPending = false;
        undo.clear();
        redo.clear();
        layer = 1;
        reload = true;
    }
    bool store(bool share = false, bool copy = false) {
        auto e = current();
        if (copy)
            e.name = "副本 " + std::to_string(list().size() + 1);
        if (!validName(e.name)) {
            notify("请填写作品名称，名称中不能含 #");
            return false;
        }
        if (!save(e, share)) {
            notify("保存失败，请检查目录");
            return false;
        }
        if (copy) {
            std::snprintf(title, sizeof(title), "%s", e.name.c_str());
            draftPending = true;
        }
        notify(share ? "已导出到 studio/exchange" : copy ? "已保存副本" : "已保存到作品库");
        return true;
    }
    void setMode(Mode next) {
        if (next == Pen && (layer == 0 || mode == Decal || (mode == Select && active >= 0)))
            layer = 1;
        mode = next;
        if (next != Select)
            active = -1;
        if (next == Decal)
            layer = 2;
        if (next == Fade || next == Pattern)
            layer = 0;
    }
    void select(int i) {
        active = i;
        if (i < 0)
            return;
        auto m = d.marks[i];
        layer = m.layer;
        stamp = m.size;
        angle = m.endX;
        ink = (m.r << 16) | (m.g << 8) | m.b;
    }
    void duplicate() {
        if (active < 0)
            return;
        if (d.marks.size() >= MaxMarks) {
            notify("作品容量已满，可撤销或清空图层");
            return;
        }
        checkpoint();
        auto m = d.marks[active];
        m.x = Byte(m.x > 230 ? m.x - 22 : m.x + 22);
        d.marks.push_back(m);
        select(int(d.marks.size() - 1));
        change();
    }
    void removeSelected() {
        if (active < 0)
            return;
        checkpoint();
        d.marks.erase(d.marks.begin() + active);
        active = -1;
        change();
    }
    void clearLayer() {
        checkpoint();
        active = -1;
        d.marks.erase(std::remove_if(d.marks.begin(), d.marks.end(), [&](auto &m) { return m.layer == layer; }),
                      d.marks.end());
        change();
    }
    int lastX = 0, lastY = 0, offsetX = 0, offsetY = 0, stroke = -1;
    void paint(int x, int y, bool start, float aspect) {
        if (start) {
            stroke = -1;
            lastX = x;
            lastY = y;
            if (mode == Select) {
                select(-1);
                for (int z = 2; z >= 0; --z)
                    for (int i = int(d.marks.size()) - 1; i >= 0; --i) {
                        auto &m = d.marks[i];
                        if (m.layer == z && d.opacity[z] && isDecal(m.tool) &&
                            std::hypot(2.f * (x - m.x), .5f * aspect * (y - m.y)) <= m.size * .5f + 2) {
                            select(i);
                            offsetX = m.x - x;
                            offsetY = m.y - y;
                            return;
                        }
                    }
                return;
            }
            if (!d.opacity[layer]) {
                notify("当前图层已隐藏，请先打开图层");
                return;
            }
            if (mode == Bucket && !wholeLayer)
                return;
            if (mode == Bucket || mode == Fade || mode == Pattern)
                clearLayer();
            else if (d.marks.size() >= MaxMarks) {
                notify("作品容量已满，可撤销或清空图层");
                return;
            } else
                checkpoint();
        }
        if (mode == Select) {
            if (active < 0)
                return;
            auto &m = d.marks[active];
            int px = std::clamp(x + offsetX, 0, 255), py = std::clamp(y + offsetY, 0, 255);
            if (m.x == px && m.y == py)
                return;
            if (stroke < 0) {
                checkpoint();
                stroke = active;
            }
            m.x = Byte(px);
            m.y = Byte(py);
            change();
            return;
        }
        if (!start && (stroke < 0 || (mode <= Rubber && x == lastX && y == lastY)))
            return;
        if (!start && mode >= Bucket) {
            auto &m = d.marks[stroke];
            if (mode == Fade) {
                m.endX = x;
                m.endY = y;
            } else if (mode == Decal) {
                m.x = x;
                m.y = y;
            } else
                return;
            change();
            return;
        }
        if (!start) {
            int ax = lastX - d.marks[stroke].x, ay = lastY - d.marks[stroke].y, bx = x - lastX, by = y - lastY;
            if (ax * bx + ay * by >= 0 && std::abs(ax * by - ay * bx) <= std::hypot(ax + bx, ay + by)) {
                d.marks[stroke].endX = x;
                d.marks[stroke].endY = y;
                lastX = x;
                lastY = y;
                change();
                return;
            }
        }
        if (d.marks.size() >= MaxMarks) {
            notify("作品容量已满，可撤销或清空图层");
            return;
        }
        int kind = mode == Pattern ? pattern : mode == Decal ? shape : int(mode);
        auto m = mark(kind, layer, lastX, lastY,
                      mode == Decal     ? stamp
                      : mode == Pattern ? spacing
                                        : brush,
                      ink);
        m.endX = mode == Decal ? angle : x;
        m.endY = y;
        d.marks.push_back(m);
        lastX = x;
        lastY = y;
        stroke = int(d.marks.size() - 1);
        if (mode == Decal)
            active = stroke;
        change();
    }
};
} // namespace Skin
