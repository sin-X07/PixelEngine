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

const Pose& Get(int sprite, int slot) {
    static const auto poses = [] {
        std::array<std::array<Pose, CharacterFrames::LiveColumns>, CharacterFrames::Rows> result{};
        auto* body = LoadSheet("assets/cs2d/sprites/player_sheet.png");
        auto* head = LoadSheet("assets/cs2d/sprites/player_sheet_head.png");
        constexpr int width = CharacterFrames::Width;
        constexpr int atlasWidth = width * CharacterFrames::Columns;
        for (int row = 0; row < CharacterFrames::Rows; ++row) {
            for (int column = 0; column < CharacterFrames::LiveColumns; ++column) {
                auto& pose = result[row][column];
                const auto alphaAt = [&](const unsigned char* pixels, int x, int y) {
                    return pixels[((row * width + y) * atlasWidth + column * width + x) * 4 + 3];
                };
                if (body) {
                    pose.bodyAlpha.resize(width * width);
                    for (int y = 0; y < width; ++y) {
                        for (int x = 0; x < width; ++x) {
                            const auto alpha = alphaAt(body,x,y);
                            pose.bodyAlpha[y*width+x] = alpha;
                            if (alpha < AlphaCutoff) continue;
                            pose.bodyLeft = std::min(pose.bodyLeft,x);
                            pose.bodyTop = std::min(pose.bodyTop,y);
                            pose.bodyRight = std::max(pose.bodyRight,x+1);
                            pose.bodyBottom = std::max(pose.bodyBottom,y+1);
                        }
                    }
                }
                for (int y = 0; y < Resolution; ++y) {
                    for (int x = 0; x < Resolution; ++x) {
                        const Vec2 local{(x + .5f) / Resolution - .5f,
                                         (y + .5f) / Resolution - .5f};
                        const unsigned char alpha = body
                            ? alphaAt(body, (2 * x + 1) * width / (2 * Resolution),
                                           (2 * y + 1) * width / (2 * Resolution))
                            : 0;
                        pose.alpha[y * Resolution + x] = alpha;
                        if (alpha >= AlphaCutoff) pose.samples.push_back(local);
                    }
                }
                if (!head) continue;
                pose.headAlpha.resize(width * width);
                double sumX = 0, sumY = 0;
                int count = 0;
                for (int y = 0; y < width; ++y) {
                    for (int x = 0; x < width; ++x) {
                        // Head is a strict subset of the actual drawn character.
                        const auto alpha = pose.BodyAt(x,y) ? alphaAt(head, x, y) : 0;
                        pose.headAlpha[y * width + x] = alpha;
                        if (alpha < AlphaCutoff) continue;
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
    return poses[CharacterFrames::Row(sprite)][CharacterFrames::LiveColumn(slot)];
}

namespace {
// Clip the complete segment to the exact sprite-pixel bounds, then traverse
// every crossed pixel cell in order. Unlike distance sampling this cannot
// skip a thin finger, the edge of a helmet, or a short disjoint silhouette.
template<class PixelAt>
std::optional<float> MaskIntersection(Vec2 start, Vec2 end, Vec2 center,
                                      float size, float aim, int left, int top,
                                      int right, int bottom, PixelAt pixelAt) {
    if (left >= right || top >= bottom || size <= 1e-6f) return std::nullopt;
    constexpr double width = HitResolution;
    const double angle = static_cast<double>(aim) + 1.5707963267948966;
    const double c = std::cos(angle), s = std::sin(angle);
    const double fx = (static_cast<double>(start.x) - center.x) / size;
    const double fy = (static_cast<double>(start.y) - center.y) / size;
    const double sx = (static_cast<double>(end.x) - start.x) / size;
    const double sy = (static_cast<double>(end.y) - start.y) / size;
    const double x = (fx*c + fy*s + .5)*width, y = (-fx*s + fy*c + .5)*width;
    const double dx = (sx*c + sy*s)*width, dy = (-sx*s + sy*c)*width;
    double entry = 0.0, exit = 1.0;
    const auto clip = [&](double origin, double delta, int lo, int hi) {
        if (std::abs(delta) < 1e-12) return origin >= lo && origin < hi;
        double first = (lo-origin)/delta, last = (hi-origin)/delta;
        if (first > last) std::swap(first,last);
        entry = std::max(entry,first);
        exit = std::min(exit,last);
        return entry <= exit;
    };
    if (!clip(x,dx,left,right) || !clip(y,dy,top,bottom)) return std::nullopt;

    const double inf = std::numeric_limits<double>::infinity();
    const int stepX = dx > 1e-12 ? 1 : dx < -1e-12 ? -1 : 0;
    const int stepY = dy > 1e-12 ? 1 : dy < -1e-12 ? -1 : 0;
    const auto cellAt = [&](double origin, double delta, int lo, int hi) {
        double position = origin + delta*entry;
        if (delta < 0) position = std::nextafter(position,-inf);
        return std::clamp(static_cast<int>(std::floor(position)),lo,hi-1);
    };
    int col = cellAt(x,dx,left,right), row = cellAt(y,dy,top,bottom);
    double nextX = stepX == 0 ? inf : (col + (stepX > 0) - x)/dx;
    double nextY = stepY == 0 ? inf : (row + (stepY > 0) - y)/dy;
    const double strideX = stepX == 0 ? inf : std::abs(1.0/dx);
    const double strideY = stepY == 0 ? inf : std::abs(1.0/dy);
    while (entry <= exit && col >= left && col < right && row >= top && row < bottom) {
        if (pixelAt(col,row)) return static_cast<float>(std::clamp(entry,0.0,1.0));
        if (stepX == 0 && stepY == 0) break;
        // A true grid-corner crossing enters the diagonal pixel, not one of
        // the two cells touched only at that isolated mathematical corner.
        if (std::abs(nextX-nextY) <= 1e-12) {
            entry = std::min(nextX,nextY);
            nextX += strideX; nextY += strideY;
            col += stepX; row += stepY;
        } else if (nextX < nextY) {
            entry = nextX; nextX += strideX; col += stepX;
        } else {
            entry = nextY; nextY += strideY; row += stepY;
        }
    }
    return std::nullopt;
}
} // namespace

std::optional<float> BodyIntersection(const Pose& pose, Vec2 start, Vec2 end, Vec2 center,
                                      float size, float aim) {
    return MaskIntersection(start,end,center,size,aim,pose.bodyLeft,pose.bodyTop,
                            pose.bodyRight,pose.bodyBottom,[&](int x,int y){return pose.BodyAt(x,y);});
}

std::optional<float> HeadIntersection(const Pose& pose, Vec2 start, Vec2 end, Vec2 center,
                                      float size, float aim) {
    return MaskIntersection(start,end,center,size,aim,pose.headLeft,pose.headTop,
                            pose.headRight,pose.headBottom,[&](int x,int y){return pose.HeadAt(x,y);});
}

} // namespace BodyGeometry
