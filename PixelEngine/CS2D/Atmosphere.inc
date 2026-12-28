// Shared by the main camera and the scope. No random stream or per-frame simulation state.
void CS2DRenderer::BakeShade() {
    shadeAttempted_ = true;
    const int cols = world_->GetMapWidth(), rows = world_->GetMapHeight();
    if (cols <= 0 || rows <= 0)
        return;
    const int samples = std::clamp(1536 / std::max(rows, cols), 1, 4);
    const int w = cols * samples, h = rows * samples;
    if (w > 2048 || h > 2048)
        return;
    SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
    if (!surface)
        return;
    for (int j = 0; j < h; ++j) {
        auto *row = reinterpret_cast<Uint32 *>(static_cast<Uint8 *>(surface->pixels) + surface->pitch * j);
        for (int i = 0; i < w; ++i) {
            const int x = i / samples, y = j / samples;
            if (world_->IsSolid(y, x)) {
                row[i] = SDL_MapRGBA(surface->format, 14, 19, 27, 0);
                continue;
            }
            const float u = (i % samples + .5f) / samples, v = (j % samples + .5f) / samples;
            const float contact = (1 - u) * world_->IsSolid(y, x - 1) + u * world_->IsSolid(y, x + 1) +
                                  (1 - v) * world_->IsSolid(y - 1, x) + v * world_->IsSolid(y + 1, x);
            // Trace towards the same upper-left key light used for live silhouettes.
            float shade = 0;
            for (int k = 1; k <= 6; ++k) {
                if (world_->IsSolid(int(std::floor(y + v - k * .225f)), int(std::floor(x + u - k * .153f)))) {
                    shade = 62.f - 6 * k;
                    break;
                }
            }
            row[i] = SDL_MapRGBA(surface->format, 14, 19, 27, Uint8(std::min(107.f, contact * 35 + shade)));
        }
    }
    shadeTex_ = SDL_CreateTextureFromSurface(renderer_, surface);
    SDL_FreeSurface(surface);
    if (!shadeTex_)
        return;
    SDL_SetTextureBlendMode(shadeTex_, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(shadeTex_, SDL_ScaleModeLinear);
}

void CS2DRenderer::DrawAtmosphere(float clock, int quality) {
    effectsQuality_ = quality;
    if (!world_ || !renderer_ || quality <= 0 || zoom_ <= 0)
        return;
    if (!shadeAttempted_)
        BakeShade();
    if (shadeTex_) {
        SDL_FRect area{-cameraX_ * zoom_, -cameraY_ * zoom_, world_->GetMapPixelW() * zoom_,
                       world_->GetMapPixelH() * zoom_};
        SDL_SetTextureAlphaMod(shadeTex_, quality == 2 ? 255 : 182);
        SDL_RenderCopyF(renderer_, shadeTex_, nullptr, &area);
    }
    // Fixed world cells keep moving particles coherent as the camera pans.
    constexpr float cell = 36.f;
    const int x0 = std::max(0, int(cameraX_ / cell) - 1), y0 = std::max(0, int(cameraY_ / cell) - 1);
    const int x1 = int(std::min(world_->GetMapPixelW(), cameraX_ + viewW_ / zoom_) / cell) + 1;
    const int y1 = int(std::min(world_->GetMapPixelH(), cameraY_ + viewH_ / zoom_) / cell) + 1;
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    auto stroke = [&](float x, float y, float dx, float dy, SDL_Color color) {
        SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
        const float sx = (x - cameraX_) * zoom_, sy = (y - cameraY_) * zoom_;
        SDL_RenderDrawLineF(renderer_, sx, sy, sx + dx * zoom_, sy + dy * zoom_);
    };
    auto ground = [&](float x, float y) {
        int r, c;
        world_->WorldToTile(x, y, r, c);
        return !world_->IsBlockingPlayer(r, c);
    };
    int budget = quality == 2 ? 480 : 180;
    for (int j = y0; j < y1 && budget > 0; ++j)
        for (int i = x0; i < x1 && budget > 0; ++i) {
            const float seed = SmokeHash(i + 7, j), phase = SmokeHash(i, j + 19);
            if (quality == 1 && seed < .55f)
                continue;
            --budget;
            const float x = (i + .16f + .68f * seed) * cell, y = (j + .17f + phase * .66f) * cell;
            if (!ground(x, y))
                continue;
            const auto env = EnvironmentAudio::At(*world_, x, y);
            const bool green = env.profile == AmbientProfile::Green;
            const bool wet = green && !env.enclosed && env.surface != FootstepSurface::Grass;
            const bool metal = env.surface == FootstepSurface::Metal;
            const float wave = .5f + .5f * std::sin(1.8f * clock + phase * 29 + cameraX_ * .012f);
            if (quality == 2 && (metal || (wet && seed > .52f))) {
                // Discontinuous highlights along seams and shallow pools.
                for (int n = 0; n < 5; ++n) {
                    const float u = SmokeHash(i + n, j + 1);
                    const float dx = (u - .5f) * 8, dy = (n - 2) * (metal ? .42f : .77f);
                    const float length = (metal ? 7.f : 4.f) * u + 1;
                    if (ground(x + dx - length * .5f, y + dy) && ground(x + dx + length * .5f, y + dy))
                        stroke(x + dx - length * .5f, y + dy, length, -.12f,
                               {197, 227, 242, Uint8((19 + 60 * wave) * u)});
                }
            }
            if (env.enclosed)
                continue;
            if (green) {
                float t = std::fmod(clock * (1.6f + seed) + phase * 8, 1.f);
                if (t < .77f) {
                    const float px = x + (t - .77f) * 5, py = y + (t - .77f) * 24;
                    if (ground(px, py) && !EnvironmentAudio::At(*world_, px, py).enclosed)
                        stroke(px, py, -.69f, 3.3f, {205, 226, 244, Uint8(33 + 47 * phase)});
                } else if (wet && quality == 2) {
                    const float u = (t - .77f) / .23f;
                    for (int side : {-1, 1})
                        stroke(x + side * u * 1.6f, y - .52f * std::sin(3.14f * u), side * .72f, -.18f,
                               {224, 239, 248, Uint8(144 * (1 - u))});
                }
            }
            if (green && seed > .39f)
                continue;
            const float u = std::fmod(clock * (.20f + .08f * phase) + seed * 8, 1.f);
            const float px = x + 14 * (u - .5f), py = y + std::sin(u * 8 + phase * 5) * 1.7f + u * 3;
            if (!ground(px, py))
                continue;
            const float opacity = std::sin(3.141593f * u);
            if (green) {
                const float width = 1.7f * std::sin(10 * u + phase);
                stroke(px, py, width, .73f, {112, 98, 42, Uint8(178 * opacity)});
                stroke(px, py - .19f, width * .72f, .53f, {195, 174, 88, Uint8(158 * opacity)});
            } else {
                bool dry = env.profile == AmbientProfile::Dry;
                stroke(px, py, .34f + phase * .56f, -.18f, {249, 227, 185, Uint8((dry ? 133 : 72) * opacity)});
            }
        }
}

void CS2DRenderer::CastShadow(SDL_Texture *tex, const SDL_Rect *src, SDL_FRect dst, float angle, Uint8 alpha) {
    if (effectsQuality_ == 0 || !alpha)
        return;
    const float x = cameraX_ + (dst.x + dst.w * .5f) / zoom_, y = cameraY_ + (dst.y + dst.h * .5f) / zoom_;
    if (visibilityFilter_ && !visibilityFilter_(x, y))
        return;
    SDL_SetTextureColorMod(tex, 12, 17, 23);
    dst.x += .79f * zoom_;
    dst.y += 1.18f * zoom_;
    SDL_SetTextureAlphaMod(tex, Uint8(alpha * .38f));
    MaskedCopy(tex, src, dst, angle);
    SDL_SetTextureColorMod(tex, 255, 255, 255);
    SDL_SetTextureAlphaMod(tex, alpha);
}

void CS2DRenderer::MuzzleLight(float x, float y, float angle, float strength) {
    if (!effectsQuality_ || strength <= 0 || (visibilityFilter_ && !visibilityFilter_(x, y)))
        return;
    const float radius = effectsQuality_ == 2 ? 15.f : 10.f;
    const int steps = effectsQuality_ == 2 ? 32 : 16;
    SDL_Vertex v[32 * 3];
    int n = 0;
    const float power = std::min(1.f, strength);
    const SDL_Vertex center{
        {(x - cameraX_) * zoom_, (y - cameraY_) * zoom_}, {255, 190, 92, Uint8(104 * power)}, {}};
    SDL_Vertex prev{};
    bool lastVisible = false;
    for (int i = 0; i <= steps; ++i) {
        const float a = 6.2831853f * i / steps;
        const float r = radius * (.78f + .22f * std::cos(angle - a));
        const float dx = r * std::cos(a), dy = r * std::sin(a);
        float f = std::clamp(vis_.FirstBulletWallFraction(x, y, x + dx, y + dy), 0.f, 1.f);
        // Stop at the near wall face. Light remains warm there and fades to zero in open space.
        const float t = f * .985f, px = x + t * dx, py = y + t * dy;
        const bool visible = !visibilityFilter_ || visibilityFilter_(px, py);
        SDL_Vertex edge{{(px - cameraX_) * zoom_, (py - cameraY_) * zoom_},
                        {255, 154, 65, Uint8(114 * power * (1 - f))},
                        {}};
        if (lastVisible && visible) {
            v[n++] = center;
            v[n++] = prev;
            v[n++] = edge;
        }
        lastVisible = visible;
        prev = edge;
    }
    if (n) {
        SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
        SDL_RenderGeometry(renderer_, nullptr, v, n, nullptr, 0);
    }
}
