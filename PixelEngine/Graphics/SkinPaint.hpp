#pragma once
#include "../CS2D/Weapons/Skin.hpp"
#include "DecalShapes.hpp"
#include "../Core/PathUtils.hpp"
#include <SDL_image.h>
#include <map>

namespace Skin {
using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)>;
inline Surface source(const Design &d, bool held) {
    Surface raw(IMG_Load(PathUtils::ResolveAppPath("assets/" + d.path(held)).c_str()), SDL_FreeSurface);
    return Surface(raw ? SDL_ConvertSurfaceFormat(raw.get(), SDL_PIXELFORMAT_RGBA32, 0) : nullptr,
                   SDL_FreeSurface);
}
// Normalized artwork coordinates are shared across the two views. Original
// alpha, fine luminance detail and specular highlights come from each view.
constexpr int W = 512, H = 128;
struct Paint {
    Byte rgb[3] = {};
    bool on = false;
};
inline const Byte *guidePixel(const SDL_Surface &guide, int x, int y) {
    const int gx = (2 * x + 1) * guide.w / (2 * W), gy = (2 * y + 1) * guide.h / (2 * H);
    return static_cast<const Byte *>(guide.pixels) + gy * guide.pitch + gx * 4;
}

// Replay on the HUD reference even when rendering the narrower held view.
// Empty pixels use the photograph. Painted pixels use the flat ink on the
// chosen layer, so an outline stays a barrier even at maximum tolerance.
inline void flood(Paint *layer, const Mark &m, const SDL_Surface &guide, std::vector<int> &queue) {
    queue.clear();
    int seed = m.endY * W + 2 * m.x + m.endX;
    const auto *sample = guidePixel(guide, seed % W, seed / W);
    if (sample[3] < 32)
        return;
    const Paint original = layer[seed];
    const auto *target = original.on ? original.rgb : sample;
    std::vector<Byte> seen(W * H);
    auto visit = [&](int i) {
        if (seen[i])
            return;
        seen[i] = 1;
        if (layer[i].on != original.on)
            return;
        auto *raw = guidePixel(guide, i % W, i / W);
        if (raw[3] < 32)
            return;
        const auto *color = original.on ? layer[i].rgb : raw;
        for (int j = 0; j < 3; j++)
            if (std::abs(int(color[j]) - target[j]) > (2 * m.size - 1))
                return;
        layer[i] = {{m.r, m.g, m.b}, true};
        queue.push_back(i);
    };
    visit(seed);
    for (size_t pos = 0; pos < queue.size(); pos++) {
        int i = queue[pos];
        if (i % W)
            visit(i - 1);
        if (i % W < W - 1)
            visit(i + 1);
        if (i >= W)
            visit(i - W);
        if (i < W * (H - 1))
            visit(i + W);
    }
}
inline void applyMarks(std::vector<Paint> &paint, const Design &d, float aspect, const SDL_Surface *guide,
                       size_t first = 0) {
    std::vector<int> queue;
    for (size_t index = first; index < d.marks.size(); ++index) {
        const auto &m = d.marks[index];
        if (m.tool == Region) {
            if (guide)
                flood(paint.data() + W * H * m.layer, m, *guide, queue);
            continue;
        }
        float cx = m.x * 2, cy = m.y * .5f, r = m.size * .5f;
        float dx = (m.endX - m.x) * 2, dy = (m.endY - m.y) * .5f;
        int l = 0, t = 0, w = W, h = H;
        if (m.tool <= Erase || isDecal(m.tool)) {
            if (isDecal(m.tool))
                dx = dy = 0;
            l = std::max(0, int(cx + std::min(0.f, dx) - r));
            t = std::max(0, int(cy + std::min(0.f, dy) - r / aspect));
            w = std::min(W, int(cx + std::max(0.f, dx) + r + 2));
            h = std::min(H, int(cy + std::max(0.f, dy) + r / aspect + 2));
        }
        dy *= aspect;
        float angle = m.endX * .024543693f, cs = std::cos(angle), sn = std::sin(angle);
        for (int y = t; y < h; y++)
            for (int x = l; x < w; x++) {
                float u = x - cx, v = (y - cy) * aspect, mix = 0;
                const float f = std::clamp((u * dx + v * dy) / std::max(.01f, dx * dx + dy * dy), 0.f, 1.f);
                if (m.tool <= Erase && (u - f * dx) * (u - f * dx) + (v - f * dy) * (v - f * dy) > r * r)
                    continue;
                if (m.tool == Gradient)
                    mix = (dx || dy) ? f : x / 511.f;
                if (m.tool == Stripes)
                    mix = ((x + y / 2) / std::max(4, int(m.size) / 2)) % 2;
                if (m.tool == Camo)
                    mix =
                        std::sin(x * .087f + y * .06f) + std::cos(y * .19f) + std::cos(x * .13f - y * .03f) > 0;
                if (isDecal(m.tool) && !decalMask(m.tool, (u * cs + v * sn) / r, (v * cs - u * sn) / r))
                    continue;
                auto &px = paint[(m.layer * H + y) * W + x];
                px.on = m.tool != Erase;
                Byte color[] = {m.r, m.g, m.b};
                for (int i = 0; i < 3; i++)
                    px.rgb[i] = Byte(color[i] * (1 - mix) + d.secondary[i] * mix);
            }
    }
}
struct PaintCache {
    Design previous;
    std::vector<Paint> pixels;
    void render(const Design &d, const SDL_Surface *guide) {
        if (!guide) {
            pixels.clear();
            return;
        }
        size_t n = previous.marks.size();
        if (pixels.empty() || d.weapon != previous.weapon || d.knife != previous.knife || d.marks.size() < n ||
            std::memcmp(d.secondary, previous.secondary, 3) ||
            (n && std::memcmp(previous.marks.data(), d.marks.data(), n * sizeof(Mark)))) {
            pixels.assign(W * H * 3, Paint{});
            n = 0;
        }
        applyMarks(pixels, d, std::max(.05f, 4.f * guide->h / guide->w), guide, n);
        previous = d;
    }
};
inline Surface compose(const Design &d, SDL_Surface *src, bool held, const PaintCache *cache = nullptr) {
    Surface dst(src ? SDL_ConvertSurfaceFormat(src, SDL_PIXELFORMAT_RGBA32, 0) : nullptr, SDL_FreeSurface);
    if (!dst)
        return dst;
    if (d.marks.empty())
        return dst;
    PaintCache temp;
    if (!cache) {
        auto guide = held ? source(d, false) : Surface(nullptr, SDL_FreeSurface);
        temp.render(d, held ? guide.get() : src);
        cache = &temp;
    }
    if (cache->pixels.empty())
        return dst;
    const auto &paint = cache->pixels;
    const bool vertical = held && !d.knife && src->h > src->w;
    // Filter the same mask in the studio and in matches. Interpolate coverage as
    // well as colour so that transparent neighbours cannot produce dark fringes.
    const float scaleU = float(W) / (vertical ? src->h : src->w);
    const float scaleV = float(H) / (vertical ? src->w : src->h);
    bool used[3] = {};
    for (const auto &m : d.marks)
        used[m.layer] = d.opacity[m.layer] != 0;
    for (int y = 0; y < src->h; y++)
        for (int x = 0; x < src->w; x++) {
            auto p = (Byte *)dst->pixels + y * dst->pitch + x * 4;
            if (!p[3])
                continue;
            float fx = std::min(float(W - 1), (vertical ? src->h - y - 1 : x) * scaleU);
            float fy = std::min(float(H - 1), (vertical ? x : y) * scaleV);
            int u = int(fx), v = int(fy);
            float du = fx - u, dv = fy - v;
            int right = u + 1 < W ? 1 : 0, below = v + 1 < H ? W : 0;
            float lum = (p[0] * .24f + p[1] * .65f + p[2] * .11f) / 255;
            float light = .36f + lum * .87f;
            if (d.finish == 1)
                light += .17f * std::cos(.035f * u + .1f * v) + .05f * std::cos(v * 3.8f);
            if (d.finish == 2)
                light *= ((u / 4 + v / 4) % 2) ? .76f : 1.f;
            for (int z = 0; z < 3; z++) {
                if (!used[z])
                    continue;
                const Paint *c = &paint[(z * H + v) * W + u];
                const auto &b = c[right], &e = c[below], &f = c[right + below];
                if (!(c->on || b.on || e.on || f.on))
                    continue;
                float k = d.opacity[z] / 255.f;
                float k0 = c->on ? k * (1 - du) * (1 - dv) : 0, k1 = b.on ? k * du * (1 - dv) : 0;
                float k2 = e.on ? k * (1 - du) * dv : 0, k3 = f.on ? k * du * dv : 0;
                float a = k0 + k1 + k2 + k3;
                for (int i = 0; i < 3; i++) {
                    float ink = k0 * c->rgb[i] + k1 * b.rgb[i] + k2 * e.rgb[i] + k3 * f.rgb[i];
                    p[i] = Byte(std::clamp(p[i] * (1 - a) + ink * light + a * 40 * lum * lum, 0.f, 255.f));
                }
            }
        }
    return dst;
}
inline SDL_Texture *texture(SDL_Renderer *r, SDL_Surface *s) {
    auto tex = s ? SDL_CreateTextureFromSurface(r, s) : nullptr;
    if (tex) {
        SDL_SetTextureScaleMode(tex, SDL_ScaleModeLinear);
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    }
    return tex;
}
struct Cache {
    std::map<std::pair<std::uint64_t, bool>, SDL_Texture *> items;
    SDL_Texture *get(SDL_Renderer *r, const Ref &d, bool held) {
        if (!d || d->marks.empty())
            return nullptr;
        const auto k = std::make_pair(d->version, held);
        auto it = items.find(k);
        if (it != items.end())
            return it->second;
        if (items.size() >= 96)
            return nullptr;
        auto src = source(*d, held);
        return items[k] = texture(r, compose(*d, src.get(), held).get());
    }
    void clear() {
        for (auto &item : items)
            SDL_DestroyTexture(item.second);
        items.clear();
    }
};
} // namespace Skin
