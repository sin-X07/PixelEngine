// Loadout preview shares the in-match skinning, grip positions and outfit palette.
void GameUI::DrawOperatorBody(const Actions &actions, ImVec2 origin, ImVec2 size) {
    if (!weaponIconCache_ || !imGuiUI_)
        return;
    auto &kit = loadoutEditT_ ? loadoutDraft_.t : loadoutDraft_.ct;
    const int team = int(loadoutEditT_);
    Operators::Style style = Operators::Style::unpack(kit.uniform);
    auto *dl = ImGui::GetWindowDrawList();
    const float x = origin.x, y = origin.y, w = size.x, h = size.y;
    const float gap = UI(16), pad = UI(26), left = w * .53f, r = x + left + gap, rw = w - left - gap;
    const ImU32 line = IM_COL32(179, 200, 223, 42), ink = IM_COL32(239, 242, 246, 255);
    const ImU32 muted = IM_COL32(160, 176, 195, 255), gold = IM_COL32(244, 207, 142, 255);
    auto text = [&](float a, float b, const char *s, int px, ImU32 color, float align = 0) {
        ImGui::PushFont(imGuiUI_->GetFont(px));
        ImVec2 dim = ImGui::CalcTextSize(s);
        dl->AddText({a - align * dim.x, b - dim.y * .5f}, color, s);
        ImGui::PopFont();
    };
    auto changed = [&]() {
        if (actions.playClick)
            actions.playClick();
        loadoutNotice_.clear();
    };
    auto button = [&](const char *id, ImVec2 pos, ImVec2 extent, bool active) {
        ImGui::SetCursorScreenPos(pos);
        bool clicked = ImGui::InvisibleButton(id, extent, ImGuiButtonFlags_EnableNav);
        bool hover = ImGui::IsItemHovered() || ImGui::IsItemFocused();
        ImVec2 corner{pos.x + extent.x, pos.y + extent.y};
        dl->AddRectFilled(pos, corner,
                          active  ? IM_COL32(62, 53, 41, 240)
                          : hover ? IM_COL32(45, 55, 67, 250)
                                  : IM_COL32(29, 36, 45, 245),
                          UI(6));
        dl->AddRect(pos, corner, active ? gold : hover ? muted : line, UI(6), 0, active ? UI(1.75f) : UI(1));
        if (clicked)
            changed();
        return clicked;
    };
    auto &art = weaponIconCache_->operatorArt;
    auto *renderer = imGuiUI_->renderer;
    const char *suits[2][6] = {{"深海", "玄武", "冰川", "苔原", "钴蓝", "岩脊"},
                               {"赤沙", "烟灰", "风蚀", "荒原", "铁锈", "戈壁"}};
    dl->AddRectFilled({x, y}, {x + left, y + h}, IM_COL32(13, 20, 28, 248), UI(9));
    dl->AddRectFilled({r, y}, {r + rw, y + h}, IM_COL32(18, 24, 32, 247), UI(9));
    dl->AddRect({r, y}, {r + rw, y + h}, line, UI(9));
    dl->PushClipRect({x, y}, {x + left, y + h}, true);
    const float cx = x + left * .5f, cy = y + h * .49f;
    const float radius = std::min(left * .435f, h * .393f);
    for (int i = 30; i > 0; --i)
        dl->AddCircleFilled({cx, cy}, radius * (i / 20.f),
                            team ? IM_COL32(202, 143, 89, 4) : IM_COL32(103, 167, 219, 4), 80);
    for (int i = -6; i <= 6; ++i) {
        float offset = i * radius / 4;
        dl->AddLine({x, cy + offset}, {x + left, cy + offset}, IM_COL32(171, 198, 219, 10));
        dl->AddLine({cx + offset, y}, {cx + offset, y + h}, IM_COL32(171, 198, 219, 10));
    }
    dl->AddCircle({cx, cy}, radius, line, 112);
    for (int i = 0; i < 72; i++) {
        float a = i * Operators::pi / 36, dx = std::cos(a), dy = std::sin(a);
        float inner = radius - UI(i % 9 ? 5 : 14);
        dl->AddLine({cx + inner * dx, cy + inner * dy}, {cx + radius * dx, cy + radius * dy},
                    i % 9 ? line : muted);
    }
    const char *actionsList[] = {"待机", "移动", "射击", "换弹", "检视", "投掷", "受击", "倒地"};
    const float bw = (left - 2 * pad - 7 * UI(7)) / 8, bh = std::min(h * .079f, UI(45));
    ImGui::PushID("operatorMotion");
    for (int i = 0; i < 8; ++i) {
        ImVec2 pos{x + pad + i * (bw + UI(7)), y + h - bh - UI(20)};
        if (button(actionsList[i], pos, {bw, bh}, operatorAction_ == i)) {
            operatorAction_ = i;
            operatorStart_ = ImGui::GetTime();
        }
        text(pos.x + bw * .5f, pos.y + bh * .5f, actionsList[i], 17, operatorAction_ == i ? gold : ink, .5f);
    }
    ImGui::PopID();
    const float sec = float(ImGui::GetTime() - operatorStart_);
    const float t = std::fmod(sec, 2.85f);
    const int action = operatorAction_;
    const bool knife = action == 4;
    const int slot = knife ? 2 : (action == 5 && t < 1) ? 3 : 0;
    const WeaponId id = knife ? WeaponId::Knife : slot == 3 ? WeaponId::GrenadeHE : kit.rifles[1];
    const auto &gun = WeaponDB::Get(id);
    Presentation::WeaponMotion m;
    Operators::Motion b;
    b.clock = sec;
    b.phase = sec * 12;
    b.direction = {std::sin(sec * 1.45f), -std::cos(sec * 1.45f)};
    if (action == 1) {
        m.pace = b.pace = .92f;
        m.stride = b.phase;
        b.turnLag = .2f * std::sin(sec * 3);
    }
    if (knife)
        m.inspect = std::max(0.f, Presentation::WeaponMotion::inspectionDuration - t);
    if (action == 5) {
        b.pin = t;
        b.released = t < 1 ? 2 : t - 1;
        if (t >= 1)
            m.equipped = std::min(1.f, b.released / .30f);
    }
    if (action == 6) {
        b.hit(1, 1);
        b.impact = std::fmod(sec, 1.05f);
    }
    if (action == 7) {
        b.hit(1, -.2f);
        b.hp = 0;
    }
    float reload = action == 3 ? std::min(.999f, t / 2.6f) : 0;
    float kick = action == 2 ? Presentation::ShotFeedback::Sample(gun, std::fmod(sec, .29f)).kick : 0;
    auto pose = Presentation::SamplePose(m, gun, kit.knife, 0, 0, 0, reload, 0, kick, false);
    auto body = Operators::sample(b, m, 0, team, slot, gun, 0, reload, 0, kick, 0, false, action == 7, t,
                                  style.code(), pose);
    const int col = CharacterFrames::LiveColumn(slot);
    auto frame = art.frame(renderer, body, team, col, 0, 416, false);
    const float turn = .40f + .13f * std::sin(sec * .88f) + body.deathAngle;
    const float unit = radius * (1.24f + body.fall * .32f) / 512.f;
    auto quad = [&](SDL_Texture *tex, float X, float Y, float width, float height, float angle, float v0,
                    float v1, ImU32 tint) {
        if (!tex)
            return;
        auto vertex = [&](float a, float b) {
            Operators::Point z = Operators::Point{a * width, b * height}.rotate(angle);
            return ImVec2{X + z.x, Y + z.y};
        };
        dl->AddImageQuad((ImTextureID)tex, vertex(-.5f, -.5f), vertex(.5f, -.5f), vertex(.5f, .5f),
                         vertex(-.5f, .5f), {0, v0}, {1, v0}, {1, v1}, {0, v1}, tint);
    };
    const float side = Operators::Canvas::extent * unit;
    quad(frame.texture, cx + UI(8), cy + UI(13), side, side, turn, 0, 1.f / 3, IM_COL32(0, 0, 0, 137));
    quad(frame.texture, cx, cy, side, side, turn, 0, 1.f / 3, IM_COL32_WHITE);
    if (!body.dead && !body.followThrough) {
        const auto grip = Operators::grip(col, team);
        const bool custom = knife && kit.knife;
        const float len = custom      ? Knives::Get(kit.knife).length
                          : knife     ? 9.f
                          : slot == 3 ? 4.4f
                                      : Tuning::PrimaryDrawSize;
        float extension =
            knife ? len * (custom ? .5f - Knives::Get(kit.knife).grip : Tuning::MeleeGripToCenterMul) : 0;
        const float factor = 512.f / Tuning::PlayerSize;
        auto xy = (Operators::Point{512 * grip.right + pose.side * factor,
                                    -512 * grip.forward - (pose.slide - 1.55f * kick) * factor} +
                   Operators::Point{0, -extension * factor}.rotate(pose.turn))
                      .rotate(turn);
        std::string path = custom ? Knives::Get(kit.knife).Held() : gun.spritePath;
        auto it = loadoutArt_.find(std::string(team ? "t/" : "ct/") + path);
        SDL_Texture *tex =
            it == loadoutArt_.end() ? nullptr : weaponIconCache_->skins.get(renderer, it->second, true);
        if (!tex)
            tex = weaponIconCache_->Get(path);
        int tw = 0, th = 0;
        if (tex && !SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th) && tw > 0 && th > 0) {
            float scale = len * unit * factor / std::max(tw, th);
            float angle = turn + pose.turn - Operators::pi * .5f +
                          (custom ? 0 : gun.degOffset * Tuning::DegreesToRadians);
            quad(tex, cx + xy.x * unit, cy + xy.y * unit, tw * scale, th * scale, angle, 0, 1, IM_COL32_WHITE);
        }
        quad(frame.texture, cx, cy, side, side, turn, 2.f / 3, 1, IM_COL32_WHITE);
    }
    text(x + pad, y + UI(33), team ? "T   /   荒漠斥候" : "CT   /   海岸卫队", 20, ink);
    text(x + left - pad, y + UI(33), suits[team][style.suit], 18, gold, 1);
    dl->PopClipRect();
    dl->AddRect({x, y}, {x + left, y + h}, line, UI(9));

    const float ex = r + pad, ew = rw - 2 * pad, space = UI(12);
    text(ex, y + h * .062f, "作战服", 23, ink);
    const float cw = (ew - 2 * space) / 3, ch = (h * .452f - space) * .5f;
    for (int i = 0; i < 6; ++i) {
        const ImVec2 at{ex + (i % 3) * (cw + space), y + h * .116f + (i / 3) * (ch + space)};
        if (button(suits[team][i], at, {cw, ch}, style.suit == i))
            style.suit = i;
        auto tile = art.thumbnail(renderer, team, i);
        const float thumb = std::min(cw * 1.12f, ch * 1.05f);
        const auto swatch = Operators::Paint::palette(i, team);
        dl->AddRectFilledMultiColor(at, {at.x + cw, at.y + ch}, IM_COL32(swatch.r, swatch.g, swatch.b, 95),
                                    IM_COL32(swatch.r, swatch.g, swatch.b, 48), 0, 0);
        quad(tile.texture, at.x + cw * .5f, at.y + ch * .395f, thumb, thumb, 0, 0, 1.f / 3, IM_COL32_WHITE);
        text(at.x + cw * .5f, at.y + ch * .86f, suits[team][i], 18, style.suit == i ? gold : ink, .5f);
    }
    dl->AddLine({ex, y + h * .612f}, {ex + ew, y + h * .612f}, line);
    auto row = [&](int index, const char *title, int &choice, const char **items, int count) {
        const float yy = y + h * (.651f + index * .115f), hh = std::min(h * .083f, UI(49));
        const float offset = std::min(ew * .23f, UI(127)), gw = (ew - offset - (count - 1) * space) / count;
        text(ex, yy + hh * .5f, title, 19, muted);
        ImGui::PushID(title);
        for (int i = 0; i < count; i++) {
            ImVec2 a{ex + offset + i * (gw + space), yy};
            if (button(items[i], a, {gw, hh}, choice == i))
                choice = i;
            text(a.x + gw * .5f, yy + hh * .5f, items[i], 17, choice == i ? gold : ink, .5f);
        }
        ImGui::PopID();
    };
    const char *head[] = {"原色", "石墨", "雪灰", "铜棕"};
    const char *badges[] = {"无", "尖峰", "三线", "菱形"};
    const char *gloves[] = {"原色", team ? "黑皮" : "沙色"};
    row(0, team ? "头巾" : "头盔", style.gear, head, 4);
    row(1, "臂章", style.badge, badges, 4);
    row(2, "手套", style.gloves, gloves, 2);
    kit.uniform = style.code();
}
