#pragma once
#include "StudioDocument.hpp"
#include "SkinPaint.hpp"

namespace Skin {
class Studio : private StudioDocument {
    using Tex = std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)>;
    static Tex makeTexture(SDL_Renderer *r, SDL_Surface *s) { return Tex(texture(r, s), SDL_DestroyTexture); }
    Surface base{nullptr, SDL_FreeSurface}, top{nullptr, SDL_FreeSurface}, finished{nullptr, SDL_FreeSurface};
    Tex hud{nullptr, SDL_DestroyTexture}, held{nullptr, SDL_DestroyTexture};
    std::vector<Tex> samples, tiles;
    PaintCache painted;
    std::vector<Tex> decals;
    Tex highlight{nullptr, SDL_DestroyTexture};
    Mark highlighted{};
    bool highlightValid = false;
    std::vector<int> region;
    bool reloadTiles = false;
    std::vector<Entry> collection;
    int page = 0, folder = 0;
    float zoom = 1, panX = 0, panY = 0;
    bool tilted = true, light = false, comparing = false, dragPan = false;
    Byte remembered[3] = {220, 240, 255};
    double lastEdit = 0;
    static constexpr ImU32 paper = IM_COL32(236, 240, 241, 255), dim = IM_COL32(161, 173, 185, 255),
                           line = IM_COL32(54, 63, 73, 255), gold = IM_COL32(239, 196, 127, 255),
                           black = IM_COL32(21, 24, 28, 255), bg = IM_COL32(22, 27, 34, 255),
                           field = IM_COL32(33, 40, 49, 255), mute = IM_COL32(101, 116, 131, 255),
                           hover = IM_COL32(49, 59, 70, 255);
    ImDrawList *dl = nullptr;
    ImGuiUI *ui = nullptr;
    ImVec2 origin;
    float s = 1, Wd = 1600, Ht = 960, R = 1260, bottom = 760;
    ImVec2 p(float x, float y) const { return {origin.x + x * s, origin.y + y * s}; }
    void at(float x, float y) { ImGui::SetCursorScreenPos(p(x, y)); }
    static ImU32 packed(unsigned rgb) { return IM_COL32(rgb >> 16, (rgb >> 8) & 255, rgb & 255, 255); }
    void box(float x, float y, float w, float h, ImU32 c, float round = 6) {
        dl->AddRectFilled(p(x, y), p(x + w, y + h), c, round * s);
    }
    void outline(float x, float y, float w, float h, ImU32 c, float round = 6, float weight = 1) {
        dl->AddRect(p(x, y), p(x + w, y + h), c, round * s, 0, weight * s);
    }
    void rule(float x, float y, float X, float Y, ImU32 c = line, float weight = 1) {
        dl->AddLine(p(x, y), p(X, Y), c, std::max(1.f, s * weight));
    }
    void text(float x, float y, const std::string &str, ImU32 c = paper, float fs = 17, float anchor = 0) {
        ImFont *f = ui->GetFont(int(fs * 1.13f));
        float width = anchor ? f->CalcTextSizeA(fs * s, FLT_MAX, 0, str.c_str()).x : 0;
        auto a = p(x, y - fs * .5f);
        a.x -= width * anchor;
        dl->AddText(f, fs * s, a, c, str.c_str());
    }
    bool hit(const char *id, float x, float y, float w, float h) {
        at(x, y);
        bool click = ImGui::InvisibleButton(id, {w * s, h * s});
        if (ImGui::IsItemHovered())
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        return click;
    }
    bool button(const char *id, float x, float y, float w, float h, bool chosen = false, bool main = false) {
        bool click = hit(id, x, y, w, h), hot = ImGui::IsItemHovered();
        box(x, y, w, h, main ? (hot ? paper : gold) : chosen ? IM_COL32(63, 53, 41, 255) : hot ? hover : field);
        if (chosen)
            outline(x, y, w, h, gold);
        text(x + w * .5f, y + h * .5f, id, main ? black : chosen ? gold : paper, 17, .5f);
        return click;
    }
    void image(SDL_Texture *t, float x, float y, float w, float h, float a = 0, ImU32 tint = IM_COL32_WHITE,
               bool fit = true) {
        if (!t)
            return;
        int tw = 0, th = 0;
        if (SDL_QueryTexture(t, nullptr, nullptr, &tw, &th))
            return;
        if (fit) {
            bool vertical = th > tw;
            float f = std::min(w / (vertical ? th : tw), h / (vertical ? tw : th));
            w = tw * f;
            h = th * f;
            if (vertical)
                a += 1.57079633f;
        }
        float c = std::cos(a), q = std::sin(a);
        auto point = [&](float u, float v) { return p(x + c * u - q * v, y + q * u + c * v); };
        dl->AddImageQuad((ImTextureID)t, point(-w / 2, -h / 2), point(w / 2, -h / 2), point(w / 2, h / 2),
                         point(-w / 2, h / 2), {0, 0}, {1, 0}, {1, 1}, {0, 1}, tint);
    }
    enum Icon { Undo = 20, Redo, Eye, Back, Fit, Layers, Folder, Plus, Minus, Tick, Chevron, StarIcon, Edit };
    void icon(int kind, float x, float y, ImU32 col, float k = 1) {
        auto point = [&](float u, float v) { return p(x + u * k, y + v * k); };
        auto path = [&](std::initializer_list<ImVec2> pts, bool loop = false) {
            for (auto a : pts)
                dl->PathLineTo(point(a.x, a.y));
            dl->PathStroke(col, loop ? ImDrawFlags_Closed : 0, std::max(1.f, 1.8f * s * k));
        };
        auto circle = [&](float u, float v, float r) {
            dl->AddCircle(point(u, v), r * s * k, col, 28, 1.7f * s * k);
        };
        switch (kind) {
        case Edit:
        case Pen:
            path({{-9, 9}, {-7, 3}, {5, -9}, {9, -5}, {-3, 7}}, true);
            path({{2, -6}, {6, -2}});
            break;
        case Rubber:
            path({{-10, 3}, {2, -9}, {10, -1}, {1, 8}, {-5, 8}}, true);
            path({{-5, -2}, {4, 7}, {10, 7}});
            break;
        case Bucket:
            path({{-10, 1}, {0, -9}, {9, 0}, {-1, 10}}, true);
            path({{-8, -10}, {0, -2}});
            path({{-8, 2}, {7, 2}});
            circle(9, 8, 1.6f);
            break;
        case Fade:
            for (int i = 0; i < 6; i++)
                dl->AddRectFilled(point(-10 + i * 3.4f, -8), point(-6.6f + i * 3.4f, 8),
                                  (col & 0xffffff) | ((50u + 40u * i) << 24));
            break;
        case Pattern:
            for (float a : {-5.f, 1.f, 7.f})
                path({{a - 5, 8}, {a + 3, -8}});
            break;
        case Select:
            path({{-8, -10}, {10, 0}, {2, 2}, {-2, 10}}, true);
            path({{2, 2}, {8, 9}});
            break;
        case Picker:
            path({{-10, 10}, {-8, 4}, {2, -6}, {6, -2}, {-4, 8}}, true);
            path({{-1, -8}, {8, 1}});
            circle(6, -6, 3);
            break;
        case Hand:
            path({{-6, 7},
                  {-11, -1},
                  {-9, -3},
                  {-5, 1},
                  {-5, -8},
                  {-2, -8},
                  {-2, -3},
                  {-2, -11},
                  {1, -11},
                  {1, -3},
                  {1, -9},
                  {5, -9},
                  {5, -2},
                  {5, -6},
                  {9, -6},
                  {9, 4},
                  {5, 10},
                  {-3, 10}},
                 true);
            break;
        case StarIcon:
        case Decal:
            for (int i = 0; i < 10; i++) {
                float a = i * .62831853f, r = i % 2 ? 5 : 11;
                dl->PathLineTo(point(std::sin(a) * r, -std::cos(a) * r));
            }
            dl->PathStroke(col, ImDrawFlags_Closed, 1.8f * s * k);
            break;
        case Undo:
        case Redo: {
            float dir = kind == Undo ? 1 : -1;
            path({{-4 * dir, -10}, {-10 * dir, -4}, {-4 * dir, 2}});
            dl->AddBezierCubic(point(-10 * dir, -4), point(13 * dir, -7), point(14 * dir, 10), point(-1, 8),
                               col, 2 * s * k);
            break;
        }
        case Eye:
            for (float j : {-1.f, 1.f})
                dl->AddBezierCubic(point(-11, 0), point(-5, 9 * j), point(5, 9 * j), point(11, 0), col,
                                   1.6f * s * k);
            circle(0, 0, 3);
            break;
        case Back:
            path({{4, -9}, {-5, 0}, {4, 9}});
            break;
        case Chevron:
            path({{-6, -3}, {0, 3}, {6, -3}});
            break;
        case Tick:
            path({{-7, 0}, {-2, 5}, {7, -5}});
            break;
        case Plus:
            path({{0, -7}, {0, 7}});
            [[fallthrough]];
        case Minus:
            path({{-7, 0}, {7, 0}});
            break;
        case Folder:
            path({{-10, -7}, {-2, -7}, {1, -4}, {10, -4}, {10, 8}, {-10, 8}}, true);
            break;
        case Fit:
            for (float a : {-1.f, 1.f})
                for (float b : {-1.f, 1.f})
                    path({{a * 4, b * 9}, {a * 9, b * 9}, {a * 9, b * 4}});
            break;
        }
    }
    bool symbol(int kind, float x, float y, const char *tip, bool enabled = true) {
        ImGui::PushID(kind);
        bool clicked = hit("##icon", x - 20, y - 20, 40, 40);
        if (ImGui::IsItemHovered()) {
            box(x - 19, y - 19, 38, 38, hover);
            ImGui::SetTooltip("%s", tip);
        }
        icon(kind, x, y, enabled ? paper : mute, .9f);
        ImGui::PopID();
        return clicked && enabled;
    }
    void fitView() {
        zoom = 1;
        panX = panY = 0;
    }
    void refresh() {
        if (reload) {
            base = source(d, false);
            top = source(d, true);
            samples.clear();
            for (int i = 0; i < 6; i++) {
                auto a = themed(d, i);
                samples.push_back(makeTexture(ui->renderer, compose(a, base.get(), false).get()));
            }
            fitView();
            reload = false;
        }
        highlightValid = false;
        painted.render(d, base.get());
        finished = compose(d, base.get(), false, &painted);
        auto h = compose(d, top.get(), true, &painted);
        auto update = [&](Tex &tex, SDL_Surface *src) {
            if (!src) {
                tex.reset();
                return;
            }
            int w = 0, h = 0;
            // The driver's preferred format for static textures may swap R and B.
            if (!tex || SDL_QueryTexture(tex.get(), nullptr, nullptr, &w, &h) || w != src->w || h != src->h) {
                tex.reset(SDL_CreateTexture(ui->renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING,
                                            src->w, src->h));
                if (tex) {
                    SDL_SetTextureScaleMode(tex.get(), SDL_ScaleModeLinear);
                    SDL_SetTextureBlendMode(tex.get(), SDL_BLENDMODE_BLEND);
                }
            }
            if (tex && SDL_UpdateTexture(tex.get(), nullptr, src->pixels, src->pitch))
                tex.reset();
            if (!tex)
                notify("无法更新画布预览");
        };
        update(hud, finished.get());
        update(held, h.get());
        dirty = false;
        lastEdit = ImGui::GetTime();
    }

    void openGallery(int tab, bool show = true) {
        folder = tab;
        page = 0;
        reloadTiles = true;
        collection.clear();
        if (tab < 2) {
            int n = tab ? int(WeaponId::Negev) - 1 : Knives::count - 1;
            for (int j = 0; j < n; j++) {
                Design a;
                if (tab) {
                    a.knife = 0;
                    a.weapon = WeaponId(j + 2);
                } else
                    a.knife = j + 1;
                if (auto art = decode(a.encode()))
                    collection.push_back({a.name(), art});
            }
        } else
            collection = list(tab == 3);
        if (show)
            ImGui::OpenPopup("##library");
    }
    void gallery(bool side) {
        ImGui::SetNextWindowPos(p(Wd / 2, Ht / 2), ImGuiCond_Always, {.5f, .5f});
        ImGui::SetNextWindowSize({1000 * s, 715 * s});
        ImGui::PushStyleColor(ImGuiCol_PopupBg, bg);
        if (ImGui::BeginPopupModal("##library", nullptr,
                                   ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings)) {
            auto old = origin;
            origin = ImGui::GetWindowPos();
            dl = ImGui::GetWindowDrawList();
            auto tab = [&](int i, float x, const char *label) {
                if (button(label, x, 24, 126, 40, folder == i))
                    openGallery(i, false);
            };
            tab(0, 28, "近战武器");
            tab(1, 164, "枪械");
            tab(2, 300, "我的作品");
            tab(3, 436, "导入作品");
            if (button("关闭", 878, 24, 94, 40) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                ImGui::CloseCurrentPopup();
            text(30, 94,
                 folder == 3   ? "从游戏目录 studio/exchange 载入 .pxs 作品"
                 : folder == 2 ? "点击作品继续编辑，保存时保留原版本"
                               : "选择装备，自动恢复上次的草稿",
                 dim);
            int count = int(collection.size()), pages = std::max(1, (count + 11) / 12);
            if (!count)
                text(500, 350, folder == 2 ? "还没有收藏的作品" : "暂未找到可导入的作品", dim, 22, .5f);
            // Keep all submitted textures alive until the frame has been presented.
            if (reloadTiles) {
                tiles.clear();
                reloadTiles = false;
            }
            for (int i = 0; i < 12 && page * 12 + i < count; i++) {
                auto &e = collection[page * 12 + i];
                float x = 28 + (i % 3) * 318, y = 121 + (i / 3) * 127;
                if (i >= int(tiles.size())) {
                    auto raw = source(*e.art, false);
                    tiles.push_back(makeTexture(ui->renderer, compose(*e.art, raw.get(), false).get()));
                }
                ImGui::PushID(i);
                bool choose = hit("##entry", x, y, 308, 117);
                bool hot = ImGui::IsItemHovered();
                box(x, y, 308, 117, hot ? hover : field);
                if (hot || (folder < 2 && same(d, *e.art)))
                    outline(x, y, 308, 117, gold);
                image(tiles[i].get(), x + 154, y + 44, 258, 65);
                dl->PushClipRect(p(x + 4, y), p(x + 304, y + 117), true);
                text(x + 154, y + 94, e.name, paper, 17, .5f);
                dl->PopClipRect();
                if (hot && folder >= 2)
                    ImGui::SetTooltip("%s  /  %s", e.name.c_str(), e.art->name());
                if (choose) {
                    if (folder < 2)
                        switchTo(*e.art, side);
                    else if (stash()) {
                        if (!same(*e.art, d))
                            switchTo(*e.art, side);
                        checkpoint();
                        replace(*e.art, e.name, -1);
                        notify(folder == 2 ? "已打开收藏" : "已导入作品，保存后加入收藏");
                    }
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PopID();
            }
            if (button("上一页", 334, 650, 104, 39) && page) {
                --page;
                reloadTiles = true;
            }
            text(500, 670, std::to_string(page + 1) + " / " + std::to_string(pages), dim, 17, .5f);
            if (button("下一页", 562, 650, 104, 39) && page + 1 < pages) {
                ++page;
                reloadTiles = true;
            }
            if (folder >= 2 && button("刷新", 877, 650, 95, 39))
                openGallery(folder, false);
            ImGui::EndPopup();
            origin = old;
            dl = ImGui::GetWindowDrawList();
        }
        ImGui::PopStyleColor();
    }
    void keys(bool &close) {
        auto &io = ImGui::GetIO();
        if (io.WantTextInput || ImGui::IsAnyItemActive() ||
            ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
            return;
        auto key = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };
        if (io.KeyCtrl) {
            if (key(ImGuiKey_Z))
                history(!io.KeyShift);
            if (key(ImGuiKey_Y))
                history(false);
            if (key(ImGuiKey_S))
                store();
            if (key(ImGuiKey_D))
                duplicate();
            return;
        }
        if (key(ImGuiKey_Escape))
            close = true;
        if (key(ImGuiKey_Delete))
            removeSelected();
        if (key(ImGuiKey_0))
            fitView();
        if (key(ImGuiKey_B))
            setMode(Pen);
        if (key(ImGuiKey_E))
            setMode(Rubber);
        if (key(ImGuiKey_G))
            setMode(Fade);
        if (key(ImGuiKey_V))
            setMode(Select);
        if (key(ImGuiKey_I))
            setMode(Picker);
        if (key(ImGuiKey_LeftBracket))
            brush = std::max(2, brush - 2);
        if (key(ImGuiKey_RightBracket))
            brush = std::min(128, brush + 2);
    }
    void header(bool &side, int &knife, bool &equip, bool &close) {
        box(0, 0, Wd, 78, bg, 0);
        rule(0, 77, Wd, 77);
        if (symbol(Back, 33, 39, "返回配装  Esc"))
            close = true;
        text(64, 38, "皮肤工坊", paper, 25);
        rule(191, 21, 191, 57);
        if (hit("##model", 213, 17, 191, 44))
            openGallery(d.knife ? 0 : 1);
        box(213, 17, 191, 44, ImGui::IsItemHovered() ? hover : field);
        text(231, 39, d.name(), paper, 18);
        icon(Chevron, 382, 39, dim);
        float titleX = std::min(Wd * .5f - 142, Wd - 850);
        at(titleX, 20);
        ImGui::SetNextItemWidth(203 * s);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, bg);
        if (ImGui::InputTextWithHint("##title", "作品名称", title, sizeof(title))) {
            draftPending = true;
            lastEdit = ImGui::GetTime();
        }
        ImGui::PopStyleColor();
        if (!ImGui::IsItemActive()) {
            auto width = ImGui::CalcTextSize(title).x / s;
            icon(Edit, titleX + std::min(width + 27, 213.f), 39, dim, .78f);
        }
        if (hit("##works", Wd - 550, 17, 120, 44))
            openGallery(2);
        icon(Folder, Wd - 527, 39, dim);
        text(Wd - 506, 39, "作品库", ImGui::IsItemHovered() ? gold : paper, 18);
        if (button("保存", Wd - 426, 17, 80, 44))
            store();
        if (button("更多", Wd - 337, 17, 70, 44))
            ImGui::OpenPopup("##more");
        if (ImGui::BeginPopup("##more")) {
            if (ImGui::MenuItem("保存副本"))
                store(false, true);
            if (ImGui::MenuItem("导出作品"))
                store(true);
            ImGui::Separator();
            if (ImGui::MenuItem(side ? "卸下 T 涂装" : "卸下 CT 涂装")) {
                std::error_code ec;
                bool removed = fs::remove(location(slotPath(side, d.weapon, d.knife)), ec);
                notify(ec ? "卸下失败" : removed ? "已卸下涂装，收藏已保留" : "当前没有装配涂装");
            }
            ImGui::EndPopup();
        }
        if (button("CT", Wd - 243, 19, 48, 40, !side))
            side = false;
        if (button("T", Wd - 192, 19, 42, 40, side))
            side = true;
        if (button("保存并配装", Wd - 139, 17, 120, 44, false, true) && store()) {
            if (write(slotPath(side, d.weapon, d.knife), current())) {
                knife = d.knife;
                equip = true;
                notify(side ? "已配装到 T" : "已配装到 CT");
            } else
                notify("作品已保存，配装失败");
        }
    }
    void tools() {
        box(0, 78, 94, Ht - 78, bg, 0);
        rule(93, 78, 93, Ht);
        constexpr Mode modes[] = {Select, Pen, Rubber, Bucket, Fade, Pattern, Decal, Picker, Hand};
        const char *labels[] = {"选择", "画笔", "橡皮", "填色", "渐变", "纹样", "贴纸", "取色", "平移"};
        const char *tips[] = {"移动或修改贴纸  V",
                              "画笔  B  /  [ ] 调整大小",
                              "橡皮  E",
                              "填充相邻颜色",
                              "拖动设置渐变方向  G",
                              "在图层上应用纹样",
                              "点击或拖动放置贴纸",
                              "从画面取色  I",
                              "平移画布  /  空格拖动"};
        for (int i = 0; i < 9; i++) {
            float y = 101 + i * 78 + (i >= 3 ? 15 : 0) + (i >= 7 ? 15 : 0);
            if (i == 3 || i == 7)
                rule(22, y - 12, 72, y - 12);
            if (hit(labels[i], 11, y, 71, 71))
                setMode(modes[i]);
            bool hot = ImGui::IsItemHovered(), chosen = mode == modes[i];
            if (hot)
                ImGui::SetTooltip("%s", tips[i]);
            if (hot || chosen)
                box(11, y, 71, 71, chosen ? IM_COL32(65, 55, 42, 255) : field, 9);
            if (chosen)
                box(11, y + 19, 3, 33, gold);
            auto c = chosen ? gold : hot ? paper : dim;
            icon(modes[i], 46, y + 23, c, 1.1f);
            text(46, y + 52, labels[i], c, 16, .5f);
        }
        dl->AddCircleFilled(p(46, Ht - 55), 18 * s, packed(ink));
        dl->AddCircle(p(46, Ht - 55), 21 * s, line, 40, 2 * s);
        if (hit("##pick", 22, Ht - 79, 48, 48))
            ImGui::OpenPopup("##quickColor");
        picker("##quickColor", false);
    }
    void applyInk(unsigned c, bool tail, bool start) {
        if (tail) {
            if (start)
                checkpoint();
            setColor(d.secondary, c);
            change();
        } else {
            ink = c;
            if (mode == Select && active >= 0) {
                if (start)
                    checkpoint();
                auto &m = d.marks[active];
                m.r = c >> 16;
                m.g = c >> 8;
                m.b = c;
                change();
            }
        }
    }
    void picker(const char *id, bool tail) {
        if (ImGui::BeginPopup(id)) {
            auto c = packed(tail ? rgb(d.secondary) : ink);
            ImVec4 v = ImGui::ColorConvertU32ToFloat4(c);
            ImGui::SetNextItemWidth(258 * s);
            if (ImGui::ColorPicker3("##picker", &v.x,
                                    ImGuiColorEditFlags_DisplayHex | ImGuiColorEditFlags_NoSidePreview))
                applyInk((unsigned(v.x * 255 + .5f) << 16) | (unsigned(v.y * 255 + .5f) << 8) |
                             unsigned(v.z * 255 + .5f),
                         tail, !pickerEditing);
            pickerEditing = ImGui::IsAnyItemActive();
            ImGui::EndPopup();
        }
    }
    bool pickerEditing = false;
    bool slider(const char *id, float y, int &v, int lo, int hi, const char *unit = "", bool edit = false) {
        text(R + 24, y, id, dim, 16);
        auto x = R + 107;
        hit(id, x - 4, y - 14, 150, 28);
        if (ImGui::IsItemActivated())
            sliderChanged = false;
        bool dragging = ImGui::IsItemActive();
        int prev = v;
        if (dragging) {
            float f = std::clamp((ImGui::GetIO().MousePos.x - p(x, 0).x) / (142 * s), 0.f, 1.f);
            v = int(std::round(lo + f * (hi - lo)));
        }
        float t = 142.f * (v - lo) / (hi - lo);
        box(x, y - 2, 142, 4, line);
        box(x, y - 2, t, 4, gold);
        dl->AddCircleFilled(p(x + t, y), s * (dragging ? 8 : 6), paper, 20);
        text(Wd - 24, y, std::to_string(v) + unit, paper, 16, 1);
        if (edit && v != prev && !sliderChanged) {
            checkpoint();
            sliderChanged = true;
        }
        return prev != v;
    }
    bool sliderChanged = false;

    void chooseDecal() {
        if (decals.empty()) {
            constexpr int n = 72;
            Surface icon(SDL_CreateRGBSurfaceWithFormat(0, n, n, 32, SDL_PIXELFORMAT_RGBA32), SDL_FreeSurface);
            if (!icon)
                return;
            for (int shapeId = Star; shapeId < Region; shapeId++) {
                for (int y = 0; y < n; y++)
                    for (int x = 0; x < n; x++) {
                        auto *pixel = (Byte *)icon->pixels + y * icon->pitch + x * 4;
                        pixel[0] = pixel[1] = pixel[2] = 255;
                        pixel[3] = decalMask(shapeId, (x + .5f - n / 2) / 35, (y + .5f - n / 2) / 35) ? 255 : 0;
                    }
                decals.push_back(makeTexture(ui->renderer, icon.get()));
            }
        }
        const int current = shape - Star;
        if (hit("##chooseDecal", R + 24, 141, 292, 40))
            ImGui::OpenPopup("##shapes");
        box(R + 24, 141, 292, 40, ImGui::IsItemHovered() ? hover : field);
        image(decals[current].get(), R + 47, 161, 25, 25, 0, packed(ink));
        text(R + 72, 161, decalNames[current], paper, 17);
        text(Wd - 60, 161, "更换", dim, 16, 1);
        icon(Chevron, Wd - 43, 161, dim, .8f);
        ImGui::SetNextWindowPos(p(Wd - 24, 188), ImGuiCond_Always, {1, 0});
        ImGui::SetNextWindowSize({353 * s, 251 * s});
        if (ImGui::BeginPopup("##shapes", ImGuiWindowFlags_NoScrollbar)) {
            auto old = origin;
            origin = ImGui::GetWindowPos();
            dl = ImGui::GetWindowDrawList();
            for (int i = 0; i < Region - Star; ++i) {
                float x = 15 + 54 * (i % 6), y = 16 + 55 * (i / 6);
                if (hit(decalNames[i], x, y, 49, 49)) {
                    shape = Star + i;
                    ImGui::CloseCurrentPopup();
                }
                bool hot = ImGui::IsItemHovered();
                if (hot)
                    ImGui::SetTooltip("%s", decalNames[i]);
                box(x, y, 49, 49, hot ? hover : field);
                if (i + Star == shape)
                    outline(x, y, 49, 49, gold);
                image(decals[i].get(), x + 24.5f, y + 24.5f, 29, 29, 0, i + Star == shape ? gold : paper);
            }
            ImGui::EndPopup();
            origin = old;
            dl = ImGui::GetWindowDrawList();
        }
    }
    void properties() {
        box(R, 78, 340, Ht - 78, bg, 0);
        rule(R, 78, R, Ht);
        const char *names[] = {"画笔", "橡皮",     "填色", "双色渐变", "纹样",
                               "贴纸", "选择贴纸", "取色", "平移画布"};
        text(R + 24, 115, active >= 0 ? "调整贴纸" : names[mode], paper, 21);
        if (mode == Select || mode == Decal) {
            if (active >= 0) {
                if (button("复制贴纸", R + 24, 145, 139, 34))
                    duplicate();
                if (button("删除贴纸", R + 175, 145, 139, 34))
                    removeSelected();
            } else if (mode == Select)
                text(R + 24, 163, "点击画布中的贴纸以选中", dim, 16);
            else
                chooseDecal();
            if (mode == Decal || active >= 0) {
                bool resize = slider("大小", 204, stamp, 1, 128, "", active >= 0);
                int deg = int(std::round(angle * 360.f / 256));
                bool rotate = slider("角度", 239, deg, 0, 359, "°", active >= 0);
                if (rotate)
                    angle = int(deg * 256.f / 360 + .5f) % 256;
                if (active >= 0 && (rotate || resize)) {
                    d.marks[active].size = stamp;
                    d.marks[active].endX = angle;
                    change();
                }
            }
        } else if (mode == Pen || mode == Rubber) {
            box(R + 24, 145, 292, 56, IM_COL32(13, 18, 24, 255));
            float radius = std::min(18.f, 2 + brush * .33f);
            for (int i = 0; i < 214; i++) {
                float u = i / 213.f;
                dl->AddCircleFilled(p(R + 64 + i, 174 - 8 * std::sin(6.28f * u)),
                                    (1 + radius * std::sin(3.14159f * u)) * s, mode == Pen ? packed(ink) : dim,
                                    16);
            }
            slider("笔刷大小", 231, brush, 2, 128);
        } else if (mode == Pattern) {
            if (button("斜纹", R + 24, 151, 141, 39, pattern == Stripes))
                pattern = Stripes;
            if (button("迷彩", R + 175, 151, 141, 39, pattern == Camo))
                pattern = Camo;
            if (pattern == Stripes)
                slider("条纹间距", 226, spacing, 8, 128);
            else
                text(R + 24, 226, "点击画布应用双色迷彩", dim);
        } else if (mode == Bucket) {
            if (button("相邻区域", R + 24, 145, 141, 39, !wholeLayer))
                wholeLayer = false;
            if (button("整层", R + 175, 145, 141, 39, wholeLayer))
                wholeLayer = true;
            if (wholeLayer)
                text(R + 24, 223, "将替换当前图层的全部内容", dim, 16);
            else {
                slider("容差", 214, tolerance, 1, 128);
                text(R + 24, 247, "容差越高，填色范围越广", dim, 15);
            }
        } else if (mode == Fade) {
            dl->AddRectFilledMultiColor(p(R + 24, 149), p(R + 316, 197), packed(ink), packed(rgb(d.secondary)),
                                        packed(rgb(d.secondary)), packed(ink));
            text(R + 24, 230, "拖动设置渐变方向", dim, 16);
        } else {
            text(R + 24, 165, mode == Hand ? "拖动查看局部细节" : "点击武器表面吸取颜色", dim);
            text(R + 24, 206, mode == Hand ? "按 0 恢复全图" : "取色后自动切换到画笔", dim);
        }
        rule(R + 24, 268, Wd - 24, 268);
        text(R + 24, 302, "颜色", paper, 19);
        auto chip = [&](float x, bool tail) {
            unsigned c = tail ? rgb(d.secondary) : ink;
            const char *popup = tail ? "##tail" : "##mainColor";
            if (hit(tail ? "##b" : "##a", x, 284, 112, 36))
                ImGui::OpenPopup(popup);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", tail ? "第二色  /  右键色板选择" : "主色  /  点击输入色值");
            box(x, 284, 112, 36, field);
            box(x + 7, 291, 22, 22, packed(c), 4);
            char hex[12];
            std::snprintf(hex, sizeof(hex), "#%06X", c);
            text(x + 35, 302, hex, dim, 15);
            picker(popup, tail);
        };
        if (mode == Fade || mode == Pattern) {
            chip(R + 86, false);
            chip(R + 204, true);
        } else
            chip(R + 204, false);
        constexpr unsigned palette[] = {0xf5eee0, 0xe5c389, 0xf69051, 0xe45144, 0xcf4979, 0xa078eb,
                                        0x6079ec, 0x399ce4, 0x192029, 0x68768b, 0x945839, 0x792538,
                                        0x485338, 0x7ebe5e, 0x46d6c0, 0x107689};
        for (int i = 0; i < 16; i++) {
            float x = R + 39 + 37.25f * (i % 8), y = 352 + (i / 8) * 40;
            ImGui::PushID(i);
            bool pick = hit("##swatch", x - 17, y - 17, 34, 34), hot = ImGui::IsItemHovered();
            if (pick)
                applyInk(palette[i], false, true);
            if (hot && (mode == Fade || mode == Pattern)) {
                ImGui::SetTooltip("右键设为第二色");
                if (ImGui::IsMouseClicked(1))
                    applyInk(palette[i], true, true);
            }
            dl->AddCircleFilled(p(x, y), 14 * s, packed(palette[i]), 28);
            dl->AddCircle(p(x, y), ink == palette[i] ? 17 * s : 14 * s,
                          ink == palette[i] ? paper
                          : hot             ? gold
                                            : line,
                          28, 1.6f * s);
            ImGui::PopID();
        }
        text(R + 24, 449, "材质", paper, 19);
        for (int i = 0; i < 3; i++) {
            auto x = R + 24 + i * 99;
            if (button(i == 0   ? "缎面"
                       : i == 1 ? "拉丝"
                                : "碳纤",
                       x, 478, 94, 39, d.finish == i) &&
                i != d.finish) {
                checkpoint();
                d.finish = Byte(i);
                change();
            }
        }
        rule(R + 24, 542, Wd - 24, 542);
        text(R + 24, 576, "图层", paper, 19);
        if (hit("##clear", Wd - 115, 555, 90, 38))
            clearLayer();
        text(Wd - 24, 576, "清空本层", ImGui::IsItemHovered() ? gold : dim, 16, 1);
        for (int i = 0; i < 3; i++) {
            int z = 2 - i;
            float y = 603 + i * 48;
            ImGui::PushID(z);
            if (hit("##layer", R + 18, y, 253, 43)) {
                layer = z;
                active = -1;
            }
            bool hot = ImGui::IsItemHovered();
            if (z == layer || hot)
                box(R + 17, y, 306, 43, z == layer ? IM_COL32(49, 49, 47, 255) : field);
            if (z == layer)
                box(R + 17, y + 8, 3, 27, gold);
            int count = 0;
            unsigned c = 0;
            for (auto &m : d.marks)
                if (m.layer == z) {
                    ++count;
                    c = (m.r << 16) | (m.g << 8) | m.b;
                }
            if (count)
                box(R + 32, y + 10, 32, 23, packed(c), 4);
            else
                outline(R + 32, y + 10, 32, 23, mute, 4);
            text(R + 80, y + 22, z == 2 ? "贴花" : z == 1 ? "细节" : "底色", z == layer ? gold : paper, 17);
            text(R + 244, y + 22, count ? std::to_string(int(std::round(d.opacity[z] / 2.55))) + "%" : "空",
                 dim, 15, 1);
            if (hit("##visible", R + 266, y, 50, 43)) {
                checkpoint();
                if (d.opacity[z]) {
                    remembered[z] = d.opacity[z];
                    d.opacity[z] = 0;
                } else
                    d.opacity[z] = remembered[z];
                change();
            }
            icon(Eye, R + 291, y + 22, d.opacity[z] ? dim : mute, .85f);
            if (!d.opacity[z])
                rule(R + 282, y + 31, R + 300, y + 13, dim, 1.6f);
            ImGui::PopID();
        }
        int a = int(std::round(d.opacity[layer] / 2.55));
        if (slider("不透明度", 772, a, 0, 100, "%", true)) {
            d.opacity[layer] = Byte(std::round(a * 2.55f));
            change();
        }
        rule(R + 24, 805, Wd - 24, 805);
        text(R + 24, 838, "手持预览", paper, 19);
        text(Wd - 24, 838, "俯视", dim, 16, 1);
    }
    void themesBar() {
        box(94, bottom, R - 94, Ht - bottom, bg, 0);
        rule(94, bottom, R, bottom);
        text(121, bottom + 34, "快速配色", paper, 20);
        text(228, bottom + 34, "替换底色，保留细节与贴纸", dim, 16);
        if (draftPending || !undo.empty() || preset < 0)
            text(R - 26, bottom + 34, draftPending ? "正在保存草稿" : "草稿已保存", dim, 15, 1);
        float step = (R - 134) / 6;
        for (int i = 0; i < 6; i++) {
            float x = 119 + i * step, w = step - 11, y = bottom + 64;
            ImGui::PushID(i);
            if (hit("##preset", x, y, w, 111)) {
                auto next = themed(d, i);
                for (auto &m : d.marks)
                    if (m.layer != 0)
                        next.marks.push_back(m);
                if (next.marks.size() > MaxMarks)
                    notify("图层记录过多，无法应用配色");
                else {
                    checkpoint();
                    d = std::move(next);
                    active = -1;
                    change();
                    preset = i;
                    if (layer == 0)
                        layer = 1;
                }
            }
            bool hot = ImGui::IsItemHovered(), on = i == preset;
            box(x, y, w, 111, on ? IM_COL32(50, 47, 42, 255) : hot ? hover : field, 8);
            if (on || hot)
                outline(x, y, w, 111, on ? gold : dim, 8, 1.5f);
            if (on)
                icon(Tick, x + w - 16, y + 15, gold, .8f);
            if (i < int(samples.size()))
                image(samples[i].get(), x + w / 2, y + 45, w - 26, 50, -.13f);
            text(x + w / 2, y + 89, themes[i], on ? gold : paper, 16, .5f);
            ImGui::PopID();
        }
    }

    void previewRegion(float u, float v) {
        // Use the two endpoint bytes to retain the exact 512 x 128 seed.
        int x = int(u * W), y = int(v * H);
        Mark m = mark(Region, layer, x / 2, y * 2, tolerance, ink);
        m.endX = x % 2;
        m.endY = y;
        if (highlightValid && !std::memcmp(&m, &highlighted, sizeof(m)))
            return;
        highlighted = m;
        highlightValid = true;
        const auto first = painted.pixels.begin() + layer * W * H;
        std::vector<Paint> scratch(first, first + W * H);
        flood(scratch.data(), m, *base, region);
        if (region.empty())
            return;
        if (!highlight) {
            highlight.reset(
                SDL_CreateTexture(ui->renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, W, H));
            if (!highlight)
                return;
            SDL_SetTextureBlendMode(highlight.get(), SDL_BLENDMODE_BLEND);
            SDL_SetTextureScaleMode(highlight.get(), SDL_ScaleModeLinear);
        }
        std::vector<Byte> mask(W * H * 4);
        for (int pos : region) {
            auto *pixel = mask.data() + 4 * pos;
            pixel[0] = m.r;
            pixel[1] = m.g;
            pixel[2] = m.b;
            pixel[3] = 168;
        }
        if (SDL_UpdateTexture(highlight.get(), nullptr, mask.data(), W * 4))
            highlight.reset();
    }
    void commitRegion() {
        if (!d.opacity[layer]) {
            notify("请先显示当前图层");
            return;
        }
        if (region.empty()) {
            notify("请点击装备表面");
            return;
        }
        const auto* pixels = painted.pixels.data() + layer * W * H;
        if (std::all_of(region.begin(), region.end(), [&](int i) {
                return pixels[i].on && rgb(pixels[i].rgb) == ink;
            })) return;
        if (d.marks.size() >= MaxMarks || std::count_if(d.marks.begin(), d.marks.end(), [](const Mark &m) {
                                              return m.tool == Region;
                                          }) >= int(MaxRegions)) {
            notify("作品容量已满，可撤销或清空图层");
            return;
        }
        checkpoint();
        d.marks.push_back(highlighted);
        change();
    }
    void canvas() {
        const float cx = (R + 94) / 2, cy = (78 + bottom) / 2;
        const float width = R - 94, height = bottom - 78;
        // Soft work light behind the sprite. This is drawn in the same 2D pass as the tools.
        box(94, 78, width, height, light ? IM_COL32(172, 179, 181, 255) : IM_COL32(14, 19, 25, 255), 0);
        dl->PushClipRect(p(95, 78), p(R, bottom), true);
        if (!light) {
            for (int i = 44; i > 0; --i) {
                float f = i / 44.f;
                dl->AddEllipseFilled(p(cx, cy), {width * s * .67f * f, height * s * .82f * f},
                                     IM_COL32(74, 102, 118, 4), 0, 64);
            }
        }
        for (int i = -int(width / 60); i <= int(width / 60); i++)
            for (int j = -int(height / 60); j <= int(height / 60); j++)
                dl->AddCircleFilled(p(cx + 30 * i, cy + 30 * j), .88f * s,
                                    light ? IM_COL32(22, 33, 44, 55) : IM_COL32(155, 190, 205, 48), 8);
        auto fg = light ? black : dim;
        if (symbol(Undo, 135, 121, "撤销  Ctrl+Z", !undo.empty()))
            history(true);
        if (symbol(Redo, 182, 121, "重做  Ctrl+Y", !redo.empty()))
            history(false);
        if (button(light ? "深色背景" : "浅色背景", R - 356, 102, 110, 38))
            light = !light;
        if (button(tilted ? "水平" : "倾斜", R - 237, 102, 76, 38))
            tilted = !tilted;
        hit("##compare", R - 152, 102, 127, 38);
        comparing = ImGui::IsItemActive();
        box(R - 152, 102, 127, 38, comparing ? gold : ImGui::IsItemHovered() ? hover : field);
        icon(Eye, R - 131, 121, comparing ? black : dim, .84f);
        text(R - 111, 121, "按住对比", comparing ? black : paper, 16);
        if (symbol(Minus, R - 222, bottom - 40, "缩小"))
            zoom = std::max(.65f, zoom / 1.25f);
        if (symbol(Plus, R - 112, bottom - 40, "放大"))
            zoom = std::min(6.f, zoom * 1.25f);
        if (symbol(Fit, R - 52, bottom - 40, "适应画布  0"))
            fitView();
        if (reload)
            refresh();
        if (!base) {
            text(cx, cy, "无法加载底图", fg, 20, .5f);
            dl->PopClipRect();
            return;
        }
        float aspect = float(base->h) / base->w;
        float a = tilted ? -.22f : 0, cosA = std::cos(a), sinA = std::sin(a);
        float size = std::min((width - 114) / (cosA - std::abs(sinA) * .1f),
                              (height - 184) / (cosA * aspect + std::abs(sinA)));
        auto &io = ImGui::GetIO();
        float mx = (io.MousePos.x - origin.x) / s, my = (io.MousePos.y - origin.y) / s;
        at(95, 154);
        ImGui::InvisibleButton("##canvas", {(width - 1) * s, (height - 142) * s},
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle |
                                   ImGuiButtonFlags_MouseButtonRight);
        bool hot = ImGui::IsItemHovered(), down = ImGui::IsItemActive();
        if (hot && !down && io.MouseWheel != 0) {
            float next = std::clamp(zoom * std::pow(1.17f, io.MouseWheel), .65f, 6.f);
            panX = mx - cx - (mx - cx - panX) * next / zoom;
            panY = my - cy - (my - cy - panY) * next / zoom;
            zoom = next;
        }
        if (ImGui::IsItemActivated())
            dragPan = mode == Hand || ImGui::IsKeyDown(ImGuiKey_Space) || io.MouseDown[1] || io.MouseDown[2];
        if (down && dragPan) {
            panX += io.MouseDelta.x / s;
            panY += io.MouseDelta.y / s;
        }
        float w = size * zoom, h = w * aspect;
        panX = std::clamp(panX, -.49f * w, .49f * w);
        panY = std::clamp(panY, -.4f * height, .4f * height);
        float x = cx + panX, y = cy + panY;
        float u = .5f + ((mx - x) * cosA + (my - y) * sinA) / w;
        float v = .5f + ((my - y) * cosA - (mx - x) * sinA) / h;
        bool inside = u >= 0 && v >= 0 && u < 1 && v < 1;
        bool showRegion = mode == Bucket && !wholeLayer && hot && inside && !io.KeyAlt &&
                          !ImGui::IsKeyDown(ImGuiKey_Space) && !(down && dragPan);
        if (showRegion)
            previewRegion(u, v);
        bool start = ImGui::IsItemActivated();
        if (start) {
            painting = inside && !dragPan;
            transforming = false;
        }
        auto point = [&](int tx, int ty) {
            float rx = (tx / 256.f - .5f) * w, ry = (ty / 256.f - .5f) * h;
            return p(x + cosA * rx - sinA * ry, y + sinA * rx + cosA * ry);
        };
        // Grab either end of the selection ring. Store deltas from the actual
        // press so the decal does not jump when grabbing off centre.
        if (mode == Select && active >= 0 && !comparing) {
            auto &m = d.marks[active];
            auto loc = point(m.x, m.y);
            float dx = (io.MousePos.x - loc.x) / s, dy = (io.MousePos.y - loc.y) / s;
            float radius = std::max(17.f, m.size * w / 1024 + 5);
            float theta = m.endX * (IM_PI / 128);
            float dist = std::hypot(dx, dy), direction = std::atan2(dy, dx);
            if (hot && !io.KeyAlt &&
                std::hypot(std::abs(dx * std::cos(theta) + dy * std::sin(theta)) - radius,
                           dy * std::cos(theta) - dx * std::sin(theta)) < 10) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
                if (!down)
                    ImGui::SetTooltip("拖动缩放和旋转贴纸");
                if (start && !dragPan) {
                    painting = false;
                    transforming = true;
                    transformed = false;
                    grabDistance = dist;
                    grabAngle = direction - theta;
                    grabSize = m.size;
                }
            }
            if (down && transforming && io.MouseDown[0]) {
                int nextSize = std::clamp(int(std::round(grabSize + (dist - grabDistance) * 1024 / w)), 1, 128);
                int nextAngle = Byte(int(std::round((direction - grabAngle) * 128 / IM_PI)));
                if (nextSize != m.size || nextAngle != m.endX) {
                    if (!transformed)
                        checkpoint();
                    transformed = true;
                    m.size = stamp = nextSize;
                    m.endX = angle = nextAngle;
                    change();
                }
            }
        }
        int px = std::clamp(int(u * 256 + .5f), 0, 255), py = std::clamp(int(v * 256 + .5f), 0, 255);
        if (down && painting && io.MouseDown[0]) {
            if (mode == Picker || (start && io.KeyAlt)) {
                if (finished && inside) {
                    auto *pixel = (Byte *)finished->pixels + int(v * finished->h) * finished->pitch +
                                  int(u * finished->w) * 4;
                    if (pixel[3]) {
                        ink = rgb(pixel);
                        setMode(Pen);
                    } else
                        notify("请在武器表面取色");
                }
                painting = false;
            } else if (mode == Bucket && !wholeLayer) {
                if (start && inside) {
                    previewRegion(u, v);
                    commitRegion();
                }
                painting = false;
            } else if (inside || mode == Select || mode == Fade || mode == Decal)
                paint(px, py, start, 4 * aspect);
            else
                painting = false;
        }
        if (ImGui::IsItemDeactivated() && painting && mode == Decal && active >= 0)
            mode = Select;
        if (dirty)
            refresh();
        auto *art = comparing ? samples[0].get() : hud.get();
        dl->PushClipRect(p(95, 151), p(R, bottom - 62), true);
        image(art, x + 2, y + 10, w, h, a, IM_COL32(0, 0, 0, 52), false);
        image(art, x, y, w, h, a, IM_COL32_WHITE, false);
        if (showRegion && !down && d.opacity[layer] && highlightValid && !region.empty())
            image(highlight.get(), x, y, w, h, a, IM_COL32_WHITE, false);
        if (hot && inside && !down && mode == Decal && !decals.empty()) {
            float diameter = stamp * w / 512;
            image(decals[shape - Star].get(), mx, my, diameter, diameter, a + angle * IM_PI / 128,
                  (packed(ink) & 0xffffffu) | (185u << 24), false);
        }
        if (active >= 0 && !comparing) {
            auto m = d.marks[active];
            auto loc = point(m.x, m.y);
            float r = std::max(17.f, m.size * w / 1024 + 5) * s;
            dl->AddCircle(loc, r, IM_COL32(0, 0, 0, 160), 48, 3 * s);
            dl->AddCircle(loc, r, gold, 48, 1.4f * s);
            float theta = m.endX * (IM_PI / 128);
            for (float sign : {-1.f, 1.f}) {
                ImVec2 grip{loc.x + r * sign * std::cos(theta), loc.y + r * sign * std::sin(theta)};
                dl->AddCircleFilled(grip, 6 * s, black);
                dl->AddCircleFilled(grip, 4.5f * s, gold);
            }
        }
        if (down && painting && mode == Fade && stroke >= 0) {
            auto &m = d.marks[stroke];
            auto lo = point(m.x, m.y), hi = point(m.endX, m.endY);
            dl->AddLine(lo, hi, paper, 1.5f * s);
            dl->AddCircleFilled(lo, 5 * s, paper);
            dl->AddCircleFilled(hi, 5 * s, paper);
        }
        if (hot && inside && (mode == Pen || mode == Rubber || mode == Decal)) {
            float r = std::max(2.f, (mode == Decal ? stamp : brush) * w / 1024) * s;
            dl->AddCircle(io.MousePos, r, black, 48, 3 * s);
            dl->AddCircle(io.MousePos, r, paper, 48, 1.4f * s);
        }
        dl->PopClipRect();
        if (hot && (mode == Hand || ImGui::IsKeyDown(ImGuiKey_Space) || (down && dragPan)))
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        const char *hints[] = {"拖动绘制    /    Alt 取色",
                               "拖动擦除当前图层",
                               wholeLayer ? "点击替换整层颜色" : "点击填充高亮区域",
                               "拖动设置渐变",
                               "点击替换整层纹样",
                               "点击放置贴纸",
                               "选中并拖动贴纸",
                               "点击取色",
                               "拖动平移"};
        if (ImGui::GetTime() < messageUntil)
            text(125, bottom - 40, message, light ? black : gold, 16);
        else
            text(125, bottom - 40, std::string(hints[mode]) + "      ·      滚轮缩放    空格拖动", fg, 16);
        text(R - 167, bottom - 40, std::to_string(int(zoom * 100 + .5f)) + "%", light ? black : paper, 17, .5f);
        dl->PopClipRect();
        image(held.get(), R + 170, (Ht + 860) / 2, 286, Ht - 885);
    }
    bool painting = false, transforming = false, transformed = false;
    float grabDistance = 0, grabAngle = 0, grabSize = 0;

public:
    explicit Studio(int k, bool t = false) {
        Design start;
        start.knife = k ? k : 1;
        switchTo(start, t);
    }
    void focusKnife(int k, bool t) {
        if (k && d.knife != k) {
            Design a;
            a.knife = k;
            switchTo(a, t);
        }
    }
    bool draw(ImGuiUI &display, bool &side, int &knife, bool &equip) {
        ui = &display;
        dl = ImGui::GetWindowDrawList();
        auto *vp = ImGui::GetMainViewport();
        origin = vp->WorkPos;
        s = std::min(vp->WorkSize.x / 1280.f, vp->WorkSize.y / 960.f);
        Wd = vp->WorkSize.x / s;
        Ht = vp->WorkSize.y / s;
        R = Wd - 340;
        bottom = Ht - 197;
        ImGui::PushFont(display.GetFont(19));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {9 * s, 9 * s});
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6 * s);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 10 * s);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, field);
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, hover);
        ImGui::PushStyleColor(ImGuiCol_PopupBg, bg);
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, hover);
        bool close = false;
        keys(close);
        if (reload)
            refresh();
        header(side, knife, equip, close);
        tools();
        properties();
        themesBar();
        canvas();
        gallery(side);
        if (close || (!ImGui::IsAnyItemActive() && ImGui::GetTime() - lastEdit > .55)) {
            if (!stash()) {
                close = false;
                lastEdit = ImGui::GetTime();
            }
        }
        ImGui::PopStyleColor(4);
        ImGui::PopStyleVar(3);
        ImGui::PopFont();
        return close;
    }
};
} // namespace Skin
