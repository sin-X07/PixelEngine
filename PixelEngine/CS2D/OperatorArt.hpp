#pragma once
#include "OperatorMotion.hpp"
#include "../Core/PathUtils.hpp"
#include <SDL2/SDL.h>
#include <SDL_image.h>
#include <memory>
#include <vector>

namespace Operators {
struct Pixel {
    Uint8 r = 0, g = 0, b = 0, a = 0;
};
static_assert(sizeof(Pixel) == 4);

struct Source {
    std::vector<Pixel> cells;
    bool load(bool t) {
        const auto path = PathUtils::ResolveProjectFile(t ? "assets/cs2d/sprites/operator_dune.png"
                                                          : "assets/cs2d/sprites/operator_coast.png");
        auto *original = IMG_Load(path.c_str());
        if (!original)
            return false;
        auto *surface = SDL_ConvertSurfaceFormat(original, SDL_PIXELFORMAT_RGBA32, 0);
        SDL_FreeSurface(original);
        if (!surface)
            return false;
        if (surface->w == 1536 && surface->h == 1024) {
            cells.resize(6 * 512 * 512);
            for (int i = 0; i < 6; ++i)
                for (int y = 0; y < 512; ++y) {
                    auto line = reinterpret_cast<const Pixel *>(static_cast<const Uint8 *>(surface->pixels) +
                                                                (y + i / 3 * 512) * surface->pitch);
                    std::copy_n(line + i % 3 * 512, 512, cells.data() + (512 * i + y) * 512);
                }
        }
        SDL_FreeSurface(surface);
        return !cells.empty();
    }
};

struct Paint {
    Style style;
    int team;
    // Palette grades retain seams, abrasion, light and the team-specific helmet / scarf silhouette.
    static Pixel tint(Pixel c, Pixel color, float coverage) {
        const float l = (c.r * 2 + c.g * 5 + c.b) / 840.f;
        const float hot = std::max(0.f, l - 1.28f) * 85.f;
        auto tone = [&](float a, float b) {
            return Uint8(std::clamp(a + (b * l + hot - a) * coverage, 0.f, 255.f));
        };
        return {tone(c.r, color.r), tone(c.g, color.g), tone(c.b, color.b), c.a};
    }
    static float headMask(float x, float y, bool t) {
        const float u = (x - (t ? 262 : 265)) / (t ? 116.f : 141.f),
                    v = (y - (t ? 202 : 179)) / (t ? 142.f : 149.f);
        return std::clamp((1.03f - u * u - v * v) * 6.f, 0.f, 1.f);
    }
    static Pixel palette(int suit, int team) {
        constexpr Pixel color[2][6] = {
            {{54, 93, 124}, {63, 73, 85}, {129, 153, 167}, {77, 107, 89}, {56, 91, 140}, {106, 95, 86}},
            {{151, 97, 65}, {81, 71, 67}, {181, 154, 118}, {108, 112, 74}, {131, 65, 55}, {148, 114, 87}}};
        return color[team][suit];
    }
    static float print(int x, int y, int size) {
        unsigned hash = unsigned(x / size) * 2370233u + unsigned(y / size) * 7219973u;
        hash = (hash ^ (hash >> 13)) * 0x85ebca6bu;
        return float((hash >> 23) & 255) / 255.f;
    }
    Pixel apply(Pixel c, int part, int x, int y, float shade) const {
        const auto &s = style;
        const float head = part == 0 ? headMask(x, y, team) : (part == 5 && y < 90 ? 1.f : 0.f);
        const bool hand = part == 2 && y < 158;
        if (s.suit && !hand && head < 1) {
            auto color = palette(s.suit, team);
            if (s.suit == 2 || s.suit == 3 || s.suit == 5) {
                float value = print(x, y, 35) * .45f + print(x, y, 17) * .35f + print(x, y, 9) * .2f;
                shade *= value < .32f ? .66f : value < .49f ? .86f : value < .68f ? 1.07f : 1.26f;
            }
            c = tint(c, color, (1 - head) * (part == 4 ? .6f : .89f));
        }
        if (head > 0 && s.gear) {
            constexpr Pixel tones[] = {{}, {60, 66, 74}, {165, 174, 175}, {155, 102, 59}};
            c = tint(c, tones[s.gear], .77f * head);
        }
        if (hand && s.gloves)
            c = tint(c, team ? Pixel{57, 55, 51} : Pixel{160, 134, 96}, .93f);
        // The wider scarf hides the upper sleeve. Put that team's patch below the elbow.
        const int patchY = y - (team ? 317 : 163);
        if (s.badge && part == (team ? 2 : 1) && std::abs(patchY) <= 47 && x >= 207 && x <= 301) {
            const int dx = std::abs(x - 254);
            bool mark = s.badge == 1   ? std::abs(patchY + 24 - dx * 2 / 3) < 9
                        : s.badge == 2 ? ((dx < 7 || std::abs(dx - 22) < 6) && std::abs(patchY) < 25)
                                       : std::abs(dx + std::abs(patchY) - 26) < 6;
            c = tint(c, Pixel{50, 59, 63}, .94f);
            if (mark)
                c = {222, 188, 123, c.a};
        }
        auto mul = [&](int v) { return Uint8(std::min(255.f, v * shade)); };
        return {mul(c.r), mul(c.g), mul(c.b), c.a};
    }
};

// The three planes are rendered once into a streaming texture. They use the same per-pixel
// visibility filter as the player and weapon. The last plane places the fingers over the grip.
struct Canvas {
    static constexpr int extent = 704;
    int n;
    const Source &art;
    Paint paint;
    Pixel *pixels;
    int plane;
    float unit;
    static void over(Pixel &dst, Pixel src) {
        if (src.a >= 245 || !dst.a) {
            dst = src;
            return;
        }
        const int remain = dst.a * (255 - src.a) / 255;
        const int a = src.a + remain;
        if (!a)
            return;
        auto mix = [&](int d, int s) { return Uint8((d * remain + s * src.a) / a); };
        dst = {mix(dst.r, src.r), mix(dst.g, src.g), mix(dst.b, src.b), Uint8(a)};
    }
    // The bone's local vertical axis joins uvPivot to the destination joint.
    void stamp(int part, SDL_Rect bounds, Point uvPivot, Point joint, float xs, float ys, float angle,
               float shade, int layer = 0, bool headOnly = false) {
        if (std::abs(xs) < .01f || std::abs(ys) < .01f)
            return;
        const float c = std::cos(angle), s = std::sin(angle);
        const Point ux{c * xs, s * xs}, uy{-s * ys, c * ys};
        const auto centre =
            joint + ux * (bounds.x + bounds.w * .5f - uvPivot.x) + uy * (bounds.y + bounds.h * .5f - uvPivot.y);
        const float ex = (std::abs(ux.x) * bounds.w + std::abs(uy.x) * bounds.h) * .5f;
        const float ey = (std::abs(ux.y) * bounds.w + std::abs(uy.y) * bounds.h) * .5f;
        int x0 = std::max(0, int((centre.x + 96 - ex) / unit)),
            y0 = std::max(0, int((centre.y + 96 - ey) / unit));
        int x1 = std::min(n, 1 + int((centre.x + 96 + ex) / unit)),
            y1 = std::min(n, 1 + int((centre.y + 96 + ey) / unit));
        const Pixel *source = art.cells.data() + part * 512 * 512;
        for (int y = y0; y < y1; ++y) {
            const float dx = (x0 + .5f) * unit - 96 - joint.x, dy = (y + .5f) * unit - 96 - joint.y;
            float u = uvPivot.x + (dx * c + dy * s) / xs, v = uvPivot.y + (dy * c - dx * s) / ys;
            for (int x = x0; x < x1; ++x, u += unit * c / xs, v -= unit * s / ys) {
                if (u < bounds.x || v < bounds.y || u >= bounds.x + bounds.w || v >= bounds.y + bounds.h)
                    continue;
                int ix = int(u), iy = int(v);
                Pixel src = source[iy * 512 + ix];
                // Treat the nearly opaque interior as solid. Preserve the antialiased perimeter.
                if (src.a >= 240)
                    src.a = 255;
                if (src.a < 8)
                    continue;
                if (headOnly)
                    src.a = Uint8(src.a * Paint::headMask(u, v, paint.team));
                if (!src.a)
                    continue;
                over(pixels[layer * plane + y * n + x], paint.apply(src, part, ix, iy, shade));
            }
        }
    }
    void bone(int part, SDL_Rect bounds, Point uv, float length, Point start, Point end, float width,
              float shade) {
        const Point d = end - start;
        stamp(part, bounds, uv, start, width, d.length() / length, std::atan2(-d.x, d.y), shade);
    }
    void draw(const Pose &p, int column) {
        const bool t = paint.team;
        const float blend = p.dead ? EaseMotion((p.fall - .22f) / .48f) : 0;
        if (blend > 0) {
            // The compact overhead pose tips over and settles onto the full length prone figure.
            const float squash = std::sin(pi * p.fall);
            stamp(5, {106, 6, 300, 501}, {256, 258}, {256, 256}, 1.04f - .11f * squash, 1.06f - .32f * squash,
                  0, .92f, blend >= 1 ? 0 : 2);
            if (blend >= 1)
                return;
        }
        const float width = t ? 1.055f : 1.f;
        const float shake = p.impact * .18f;
        const Point crown = column == 1   ? (t ? Point{302, 312} : Point{251, 291})
                            : column == 2 ? Point{246, 281}
                                          : (t ? Point{233, 282} : Point{250, 311});
        const Point pivot = t ? Point{262, 202} : Point{265, 179};
        const float sx = (t ? .67f : .61f) + p.breath * .007f;
        const float sy = column == 2 ? .71f : (t ? .69f : .644f);
        for (int i = 0; i < 2; ++i) {
            const float side = i ? 1.f : -1.f;
            const Point hip = crown + Point{side * 53, 52};
            Point knee = p.knee[i], foot = p.foot[i];
            float mirror = i ? 1.f : -1.f;
            const float x = t ? 265.f : 259.f;
            bone(3, {176, 10, 178, 253}, {x, 42}, 186, hip, knee, mirror * .65f, .72f);
            bone(3, {176, 222, 178, 176}, {x, 228}, 142, knee, foot, mirror * .67f, .77f);
            stamp(3, {190, 357, 162, 154}, {x, 389}, foot, mirror * .79f, .59f, p.footAngle[i], .84f);
        }
        // Hanging pack lags behind the shoulder girdle.
        stamp(4, {60, 6, 390, 504}, {255, 249}, crown + Point{0, 109} + p.bag, .475f, .302f, p.torso + p.gear,
              .81f);
        for (int i = 0; i < 2; ++i) {
            const auto &limb = p.arm[i];
            const float mirror = (i ? 1.f : -1.f) * width;
            bone(1, {138, 4, 240, 505}, {256, 420}, -338, limb.shoulder, limb.elbow, mirror * .477f, .94f);
            const auto axis = limb.hand - limb.elbow;
            const float angle = std::atan2(axis.x, -axis.y);
            // Independent glove pivot keeps hand size constant when the arm folds back.
            bone(2, {155, 114, 202, 392}, {252, 445}, -354, limb.elbow, limb.hand, mirror * .48f, 1.f);
            stamp(2, {155, 5, 202, 179}, {252, 88}, limb.hand, mirror * .437f, .415f, angle, 1.04f);
            if (!p.dead && (i == 1 || (column == 0 && limb.hand.y < 110)))
                stamp(2, {189, 35, 130, 75}, {252, 88}, limb.hand, mirror * .437f, .415f, angle, 1.04f, 2);
        }
        const Point follow = p.chest * .52f;
        stamp(0, {0, 0, 512, 512}, pivot, crown + follow, sx, sy + p.breath * .009f, p.torso, 1 - shake);
        stamp(0, {91, 18, 340, 356}, pivot, crown + p.head, sx, sy, p.helmet, 1.02f, 0, true);
        if (blend > 0) {
            for (int i = 0; i < plane; i++) {
                Pixel &a = pixels[i];
                Pixel &b = pixels[i + 2 * plane];
                const float wa = a.a * (1 - blend), wb = b.a * blend, total = wa + wb;
                if (total < 1) {
                    a = {};
                    continue;
                }
                const auto lerp = [&](int x, int y) { return Uint8((x * wa + y * wb) / total); };
                a = {lerp(a.r, b.r), lerp(a.g, b.g), lerp(a.b, b.b), Uint8(total)};
            }
        }
    }
    void contour(int radius) {
        for (int y = 1; y < n - 1; ++y)
            for (int x = 1; x < n - 1; ++x) {
                const int idx = y * n + x;
                if (pixels[idx].a >= 90)
                    continue;
                for (int r = 1; r <= radius; ++r) {
                    if (((x + r < n && pixels[idx + r].a > 90) || (x >= r && pixels[idx - r].a > 90) ||
                         (y + r < n && pixels[idx + n * r].a > 90) || (y >= r && pixels[idx - n * r].a > 90))) {
                        pixels[plane + idx] = {255, 255, 255, 222};
                        break;
                    }
                }
            }
    }
};
struct Frame {
    SDL_Texture *texture = nullptr;
    int n = 0;
    int cachedTeam = -1;
    SDL_Rect area(int plane = 0) const { return {0, plane * n, n, n}; }
};
class Art {
    std::array<std::shared_ptr<Source>, 2> source_{};
    std::array<bool, 2> tried_{};
    std::vector<Pixel> scratch_;
    std::array<Frame, 12> bank_{};

public:
    Art() = default;
    Art(const Art &) = delete;
    Art &operator=(const Art &) = delete;
    ~Art() { clear(); }
    void clear() {
        for (auto &f : bank_) {
            if (f.texture)
                SDL_DestroyTexture(f.texture);
            f = {};
        }
        source_ = {};
        tried_ = {};
    }
    bool load(int team) {
        if (team < 0 || team > 1)
            return false;
        static std::weak_ptr<Source> shared[2];
        if (!tried_[team]) {
            tried_[team] = true;
            auto &atlas = source_[team];
            atlas = shared[team].lock();
            if (!atlas) {
                auto src = std::make_shared<Source>();
                if (!src->load(team != 0)) {
                    // A missing atlas must never make the player invisible.
                    SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "Missing operator atlas %d", team);
                    src->cells.resize(6 * 512 * 512);
                    for (int part = 0; part < 6; ++part) {
                        const Pixel c = team ? Pixel{143, 83, 55, 255} : Pixel{66, 97, 126, 255};
                        for (int y = 0; y < 512; ++y)
                            for (int x = 0; x < 512; ++x) {
                                const float dx = (x - 256) / (part == 0 ? 225.f : 90.f), dy = (y - 256) / 242.f;
                                if (dx * dx + dy * dy < 1)
                                    src->cells[(part * 512 + y) * 512 + x] = c;
                            }
                    }
                }
                shared[team] = src;
                atlas = std::move(src);
            }
        }
        return bool(source_[team]);
    }
    Frame thumbnail(SDL_Renderer *r, int team, int suit) {
        if (suit < 0 || suit >= Style::suits)
            return {};
        auto &tile = bank_[1 + suit];
        if (tile.cachedTeam == team && tile.texture)
            return tile;
        Pose dummy;
        dummy.dead = true;
        dummy.fall = 1;
        dummy.style = suit;
        auto output = frame(r, dummy, team, 0, 1 + suit, 160, false);
        if (output.texture)
            tile.cachedTeam = team;
        return output;
    }
    Frame frame(SDL_Renderer *r, const Pose &pose, int team, int column, int index, int n, bool outline) {
        if (!r || index < 0 || index >= int(bank_.size()) || !load(team))
            return {};
        auto &f = bank_[index];
        f.cachedTeam = -1;
        if (f.n != n || !f.texture) {
            if (f.texture)
                SDL_DestroyTexture(f.texture);
            f = {SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, n, n * 3), n};
            if (f.texture) {
                SDL_SetTextureBlendMode(f.texture, SDL_BLENDMODE_BLEND);
                SDL_SetTextureScaleMode(f.texture, SDL_ScaleModeLinear);
            }
        }
        if (!f.texture)
            return {};
        scratch_.assign(3 * n * n, Pixel{});
        Canvas image{n,     *source_[team],           {Style::unpack(pose.style), team}, scratch_.data(),
                     n * n, float(Canvas::extent) / n};
        image.draw(pose, column);
        if (outline && !pose.dead)
            image.contour(std::max(1, n / 46));
        if (SDL_UpdateTexture(f.texture, nullptr, scratch_.data(), n * int(sizeof(Pixel))) < 0)
            return {};
        return f;
    }
};
} // namespace Operators
