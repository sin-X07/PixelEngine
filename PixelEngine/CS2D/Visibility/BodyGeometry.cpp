#include "BodyGeometry.hpp"
#include "../../Core/PathUtils.hpp"

#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STB_IMAGE_IMPLEMENTATION
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstringop-overflow"
#endif
#include "../../ThirdParty/stb/stb_image.h"
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <limits>

namespace BodyGeometry {
namespace {

unsigned char* LoadSheet(const char* path) {
    std::vector<uint8_t> bytes;
    if (!PathUtils::ReadFileBytes(PathUtils::ResolveProjectFile(path), bytes) || bytes.empty())
        return nullptr;
    int width = 0, height = 0, channels = 0;
    auto* pixels = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()),
                                         &width, &height, &channels, 4);
    if (width == CharacterFrames::Width * CharacterFrames::Columns &&
        height == CharacterFrames::Width * CharacterFrames::Rows) return pixels;
    stbi_image_free(pixels);
    return nullptr;
}

} // namespace

const Pose& Get(int sprite, int slot, bool hurt) {
    static const auto poses = [] {
        std::array<std::array<Pose, CharacterFrames::Hurt + 1>, CharacterFrames::Rows> result{};
        auto* body = LoadSheet("assets/cs2d/sprites/player_sheet.png");
        auto* head = LoadSheet("assets/cs2d/sprites/player_sheet_head.png");
        constexpr int width = CharacterFrames::Width;
        constexpr int atlasWidth = width * CharacterFrames::Columns;
        for (int row = 0; row < CharacterFrames::Rows; ++row) {
            for (int column = 0; column <= CharacterFrames::Hurt; ++column) {
                auto& pose = result[row][column];
                const auto alphaAt = [&](const unsigned char* pixels, int x, int y) {
                    return pixels[((row * width + y) * atlasWidth + column * width + x) * 4 + 3];
                };
                for (int y = 0; y < Resolution; ++y) {
                    for (int x = 0; x < Resolution; ++x) {
                        const Vec2 local{(x + .5f) / Resolution - .5f,
                                         (y + .5f) / Resolution - .5f};
                        const unsigned char alpha = body
                            ? alphaAt(body, (2 * x + 1) * width / (2 * Resolution),
                                           (2 * y + 1) * width / (2 * Resolution))
                            : (local.x * local.x + local.y * local.y < .16f ? 255 : 0);
                        pose.alpha[y * Resolution + x] = alpha;
                        if (alpha >= 32) pose.samples.push_back(local);
                    }
                }
                if (!head) continue;
                pose.headAlpha.resize(width * width);
                double sumX = 0, sumY = 0;
                int count = 0;
                for (int y = 0; y < width; ++y) {
                    for (int x = 0; x < width; ++x) {
                        const auto alpha = alphaAt(head, x, y);
                        pose.headAlpha[y * width + x] = alpha;
                        if (alpha < 32) continue;
                        pose.headLeft = std::min(pose.headLeft, x);
                        pose.headTop = std::min(pose.headTop, y);
                        pose.headRight = std::max(pose.headRight, x + 1);
                        pose.headBottom = std::max(pose.headBottom, y + 1);
                        sumX += x + .5;
                        sumY += y + .5;
                        ++count;
                    }
                }
                if (count) pose.headCenter = {static_cast<float>(sumX / count / width - .5),
                                             static_cast<float>(sumY / count / width - .5)};
            }
        }
        stbi_image_free(body);
        stbi_image_free(head);
        return result;
    }();
    return poses[CharacterFrames::Row(sprite)][CharacterFrames::LiveColumn(slot, hurt)];
}

std::optional<float> HeadIntersection(const Pose& pose, Vec2 start, Vec2 end, Vec2 center,
                                      float size, float aim) {
    if (pose.headLeft >= pose.headRight || size <= 0) return std::nullopt;
    constexpr float width = CharacterFrames::Width;
    const auto from = ToLocal(start, center, size, aim);
    const auto to = ToLocal(end, center, size, aim);
    const float x = (from.x + .5f) * width, y = (from.y + .5f) * width;
    const float dx = (to.x - from.x) * width, dy = (to.y - from.y) * width;
    float entry = 0, exit = 1;
    const auto clip = [&](float origin, float delta, int lo, int hi) {
        if (delta == 0) return origin >= lo && origin < hi;
        float first = (lo - origin) / delta, last = (hi - origin) / delta;
        if (first > last) std::swap(first, last);
        entry = std::max(entry, first);
        exit = std::min(exit, last);
        return entry <= exit;
    };
    if (!clip(x, dx, pose.headLeft, pose.headRight) ||
        !clip(y, dy, pose.headTop, pose.headBottom)) return std::nullopt;

    const float infinity = std::numeric_limits<float>::infinity();
    const int stepX = dx >= 0 ? 1 : -1, stepY = dy >= 0 ? 1 : -1;
    const auto cellAt = [&](float origin, float delta, int lo, int hi) {
        float position = origin + delta * entry;
        if (delta < 0) position = std::nextafter(position, -infinity);
        return std::clamp(static_cast<int>(std::floor(position)), lo, hi - 1);
    };
    int col = cellAt(x, dx, pose.headLeft, pose.headRight);
    int row = cellAt(y, dy, pose.headTop, pose.headBottom);
    float nextX = dx == 0 ? infinity : (col + (stepX > 0) - x) / dx;
    float nextY = dy == 0 ? infinity : (row + (stepY > 0) - y) / dy;
    const float strideX = dx == 0 ? infinity : std::abs(1 / dx);
    const float strideY = dy == 0 ? infinity : std::abs(1 / dy);
    while (entry <= exit) {
        if (pose.HeadAt(col, row)) return entry;
        if (nextX < nextY) {
            entry = nextX;
            nextX += strideX;
            col += stepX;
        } else {
            entry = nextY;
            nextY += strideY;
            row += stepY;
        }
    }
    return std::nullopt;
}

} // namespace BodyGeometry
