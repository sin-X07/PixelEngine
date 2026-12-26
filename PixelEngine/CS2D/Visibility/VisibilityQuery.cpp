#include "VisibilityQuery.hpp"

#include "../CS2DWorld.hpp"

#include <cmath>
#include <limits>

// ============================================================================
// 视线与瞄准线共用挡弹网格 DDA，直接访问穿过的格子并返回精确入格交点。
// ============================================================================
float VisibilityQuery::FirstBulletWallFraction(float fromX, float fromY, float toX, float toY) const {
    if (!world_) return 1.0f;
    int row = 0, col = 0;
    world_->WorldToTile(fromX, fromY, row, col);
    if (world_->IsBlockingBullet(row, col)) return 0.0f;
    const float dx = toX - fromX, dy = toY - fromY;
    const float infinity = std::numeric_limits<float>::infinity();
    const int stepX = dx > 0.0f ? 1 : -1, stepY = dy > 0.0f ? 1 : -1;
    const float tileW = static_cast<float>(world_->GetTileWidth());
    const float tileH = static_cast<float>(world_->GetTileHeight());
    const float deltaX = dx != 0.0f ? tileW / std::abs(dx) : infinity;
    const float deltaY = dy != 0.0f ? tileH / std::abs(dy) : infinity;
    float nextX = dx != 0.0f ? ((col + (stepX > 0 ? 1 : 0)) * tileW - fromX) / dx : infinity;
    float nextY = dy != 0.0f ? ((row + (stepY > 0 ? 1 : 0)) * tileH - fromY) / dy : infinity;
    while (std::min(nextX, nextY) <= 1.0f) {
        const float entry = std::min(nextX, nextY);
        const bool crossX = nextX <= nextY;
        const bool crossY = nextY <= nextX;
        if (crossX && world_->IsBlockingBullet(row, col + stepX)) return std::max(0.0f, entry);
        if (crossY && world_->IsBlockingBullet(row + stepY, col)) return std::max(0.0f, entry);
        if (crossX) { col += stepX; nextX += deltaX; }
        if (crossY) { row += stepY; nextY += deltaY; }
        if (crossX && crossY && world_->IsBlockingBullet(row, col)) return std::max(0.0f, entry);
    }
    return 1.0f;
}

bool VisibilityQuery::HasLineOfSight(float fromX, float fromY, float toX, float toY) const {
    if (!world_) return false;

    const float dx = toX - fromX, dy = toY - fromY;
    if (dx * dx + dy * dy < 1.0f) return true;
    int row = 0, col = 0;
    world_->WorldToTile(toX, toY, row, col);
    return !world_->IsBlockingBullet(row, col) &&
        FirstBulletWallFraction(fromX, fromY, toX, toY) >= 1.0f;
}

// ============================================================================
// 可见度：[0,1]，距离因子 × 扇形因子，再乘墙体遮挡（遮挡为 0/1）
// ============================================================================
float VisibilityQuery::ComputeVisibility(float playerX, float playerY, float aimAngle,
                                        float targetX, float targetY) const {
    if (!world_) return 0.0f;

    const float deltaX = targetX - playerX;
    const float deltaY = targetY - playerY;
    const float distSq = deltaX * deltaX + deltaY * deltaY;

    // 1) 距离因子：优先用预计算平方距离拒斥/直通，仅在窄软边缘环内才调用 sqrt
    float distFactor = 1.0f;
    if (distanceLimited_) {
        if (distSq >= radiusSq_) return 0.0f;
        if (fullyLitRadius_ <= 0.0f || distSq > fullyLitRadiusSq_) {
            const float dist = std::sqrt(distSq);
            if (dist >= radius_) return 0.0f;
            if (dist > fullyLitRadius_) {
                float blend = (dist - fullyLitRadius_) / kSoftEdge;
                blend = blend * blend * (3.0f - 2.0f * blend);
                distFactor = 1.0f - blend;
                if (distFactor <= 0.0f) return 0.0f;
            }
        }
    }

    // 2) 角度因子：使用预计算 cosInner_/cosOuter_ + 点积快速判定，仅在柔和边缘调用 atan2
    float coneFactor = 1.0f;
    if (coneDeg_ < 359.9f && distSq > 1e-8f) {
        constexpr float kPi = 3.14159265f;
        constexpr float kTwoPi = 6.28318531f;

        const float cosAim = std::cos(aimAngle);
        const float sinAim = std::sin(aimAngle);
        const float dot = deltaX * cosAim + deltaY * sinAim;

        bool needExactAngle = true;
        if (outerHalfRad_ < kPi) {
            if ((cosOuter_ >= 0.0f && (dot <= 0.0f || dot * dot <= distSq * cosOuter_ * cosOuter_)) ||
                (cosOuter_ < 0.0f && dot < 0.0f && dot * dot >= distSq * cosOuter_ * cosOuter_)) {
                return 0.0f;
            }
        }
        if (halfConeRad_ > 0.0f) {
            if ((cosInner_ >= 0.0f && dot > 0.0f && dot * dot >= distSq * cosInner_ * cosInner_) ||
                (cosInner_ < 0.0f && (dot >= 0.0f || dot * dot <= distSq * cosInner_ * cosInner_))) {
                coneFactor = 1.0f;
                needExactAngle = false;
            }
        }

        if (needExactAngle) {
            const float targetAngle = std::atan2(deltaY, deltaX);
            float diff = targetAngle - aimAngle;
            while (diff > kPi)  diff -= kTwoPi;
            while (diff < -kPi) diff += kTwoPi;

            const float absDiff = std::abs(diff);
            if (absDiff <= halfConeRad_) {
                coneFactor = 1.0f;
            } else if (absDiff < outerHalfRad_) {
                float blend = (absDiff - halfConeRad_) / angleSoftRad_;
                blend = blend * blend * (3.0f - 2.0f * blend);
                coneFactor = 1.0f - blend;
            } else {
                return 0.0f;
            }
            if (coneFactor <= 0.0f) return 0.0f;
        }
    }

    // 3) 遮挡
    if (!HasLineOfSight(playerX, playerY, targetX, targetY)) return 0.0f;

    return std::min(distFactor, coneFactor);
}

// ============================================================================
// 多观察者并集：观战自由视角「队友视锥并集」的唯一实现。
//
// 语义 = max(各观察者 ComputeVisibility)：
//   * 任一观察者看得见即 > 0（并集点亮）；
//   * 只有一名观察者时与单观察者版本逐值相同（无行为漂移）；
//   * 空列表 = 完全不可见（0），调用方据此回退到「按自己」。
// 顺序：先算完全可见（==1）就短路，避免多观察者时逐像素代价 ×N。
// ============================================================================
float VisibilityQuery::ComputeVisibilityUnion(const Observer* observers, std::size_t count,
                                             float targetX, float targetY) const {
    if (!world_ || !observers || count == 0) return 0.0f;
    float best = 0.0f;
    for (std::size_t i = 0; i < count; ++i) {
        const float vis = ComputeVisibility(observers[i].x, observers[i].y,
                                            observers[i].angle, targetX, targetY);
        if (vis > best) {
            best = vis;
            if (best >= 1.0f) return 1.0f;   // 已完全可见，无需再看其他观察者
        }
    }
    return best;
}

VisibilityQuery::Sight VisibilityQuery::ComputeSmokeSight(
    const Observer* observers, std::size_t count, const std::vector<SmokeField::Volume>& smoke,
    float targetX, float targetY) const {
    if (smoke.empty()) {
        const float visible = ComputeVisibilityUnion(observers, count, targetX, targetY);
        return {visible, visible, 1.0f};
    }
    Sight sight;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& observer = observers[i];
        const float geometry = ComputeVisibility(observer.x, observer.y, observer.angle, targetX, targetY);
        sight.geometry = std::max(sight.geometry, geometry);
        const SmokeField::Ray ray(observer.x, observer.y, targetX, targetY);
        float transmission = 1.0f;
        for (const auto& cloud : smoke) {
            transmission *= ray.Transmission(cloud);
            if (transmission <= 0.0f) break;
        }
        sight.smokeTransmission = std::max(sight.smokeTransmission, transmission);
        sight.throughSmoke = std::max(sight.throughSmoke, geometry * transmission);
        if (sight.throughSmoke >= 1.0f) break;
    }
    return sight;
}

// ============================================================================
// 视口换算（原 CS2DRenderer::UpdateCamera 的两段公式，抽出来给无头仿真复用）
// ============================================================================
float VisibilityQuery::BaseZoomForViewport(int viewportW, int viewportH) {
    const float minView = static_cast<float>(std::min(viewportW, viewportH));
    const float fitZoom = minView / (2.0f * Tuning::VisionRadius) * kBaseZoomScale;
    return std::clamp(fitZoom, 0.6f, 3.0f);
}

float VisibilityQuery::RadiusForViewport(int, int, float) {
    // PIX-20: preserve the former 1728x1080 reference view, independently
    // of the actual viewport, aspect ratio and camera zoom.
    static const float radius = [] {
        const float zoom = BaseZoomForViewport(1728, 1080);
        const float halfW = 864.0f / zoom;
        const float halfH = 540.0f / zoom;
        return std::clamp(std::sqrt(halfW * halfW + halfH * halfH) + kSoftEdge,
                          Tuning::VisionRadius, kMaxRadius);
    }();
    return radius;
}
