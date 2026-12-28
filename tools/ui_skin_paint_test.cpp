#undef NDEBUG
#include "Graphics/SkinPaint.hpp"
#include <cassert>
#include <cstdio>
#include <set>

int main() {
    using namespace Skin;
    Surface ref(SDL_CreateRGBSurfaceWithFormat(0, W, H, 32, SDL_PIXELFORMAT_RGBA32), SDL_FreeSurface);
    assert(ref);
    SDL_FillRect(ref.get(), nullptr, SDL_MapRGBA(ref->format, 60, 60, 60, 255));
    SDL_Rect gap{130, 0, 2, H}, band{310, 0, 2, H};
    SDL_FillRect(ref.get(), &gap, 0);
    SDL_FillRect(ref.get(), &band, SDL_MapRGBA(ref->format, 150, 120, 70, 255));

    std::vector<Paint> layer(W * H);
    std::vector<int> area;
    Mark seed{Region, 1, 100, 128, 0, 64, 24, 220, 55, 99};
    flood(layer.data(), seed, *ref, area);
    assert(area.size() == 178 * H && !layer[0].on && !layer[312].on);
    for (int i = 0; i < H; ++i) layer[170 + i * W] = {{0, 0, 0}, true};
    seed.r = 12;
    flood(layer.data(), seed, *ref, area);
    assert(area.size() == 139 * H && layer[155].rgb[0] == 220);
    seed.x = 65;
    flood(layer.data(), seed, *ref, area);
    assert(area.empty());

    Design d;
    PaintCache cache;
    seed.x = 100;
    seed.size = 128;
    d.marks.push_back(seed);
    cache.render(d, ref.get());
    assert(!cache.pixels[W*H].on && cache.pixels[W*H+312].on);
    d.marks.push_back({Brush, 2, 100, 128, 100, 128, 32, 55, 70, 90});
    cache.render(d, ref.get());
    assert(cache.pixels[2*W*H+64*W+200].on);
    d.marks.pop_back();
    cache.render(d, ref.get());
    assert(!cache.pixels[2*W*H+64*W+200].on);
    auto result = compose(d, ref.get(), false, &cache);
    assert(guidePixel(*result, 130, 0)[3] == 0);
    assert(guidePixel(*result, 0, 0)[0] == 60);

    std::set<std::vector<bool>> silhouettes;
    for (int tool = Star; tool < Region; ++tool) {
        std::vector<bool> mask;
        for (int y = -32; y < 32; ++y)
            for (int x = -32; x < 32; ++x)
                mask.push_back(decalMask(tool, x/32.f, y/32.f));
        const auto coverage = std::count(mask.begin(), mask.end(), true);
        assert(coverage > 50 && coverage < 3800);
        assert(silhouettes.insert(mask).second);
    }
    std::printf("PASS alpha, ink boundaries, tolerance, undo, %zu distinct decals\n", silhouettes.size());
}
