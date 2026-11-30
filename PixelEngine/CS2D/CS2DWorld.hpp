#pragma once
#include <cstdint>
#include "CS2DTypes.hpp"
#include "ActorCollision.hpp"
#include <vector>
#include <string>
#include <unordered_map>
#include <optional>

// ============================================================================
// CS2DWorld —— CS2D 运行时世界：
//   - 碰撞网格（基于 object layer 矩形 或 tile 属性）
//   - 图片层背景
//   - 实体出生点列表
// ============================================================================
class CS2DWorld {
public:
    // 碰撞类型枚举（逐 tile 记录）
    enum class CellType : uint8_t {
        Empty      = 0,   // 可通行
        Solid      = 1,   // 完全阻挡
        Penetrable = 2,   // 子弹可穿透但实体不可通过
        Damage     = 3,   // 伤害地形
    };

    struct SpawnPoint {
        float x = 0.0f;
        float y = 0.0f;
        bool  isCT = false;
        bool  teamSpecific = false;   // true: spawn_t/spawn_ct 指定；false: 通用 SpawnPoint
    };

    CS2DWorld() = default;

    // 从解析后的 CS2DMapData 构建运行时数据
    bool Build(const CS2DMapData& data);
    std::uint64_t Revision() const { return revision_; }

    // 碰撞查询
    bool IsSolid(int tileRow, int tileCol) const;
    bool IsBlockingPlayer(int tileRow, int tileCol) const;
    bool IsBlockingBullet(int tileRow, int tileCol) const;
    int  GetDamageAt(int tileRow, int tileCol) const;

    // 将世界坐标映射到瓦片坐标
    void WorldToTile(float worldX, float worldY, int& outRow, int& outCol) const;

    // 访问器
    int  GetMapWidth()      const { return mapWidth_; }
    int  GetMapHeight()     const { return mapHeight_; }
    int  GetTileWidth()     const { return tileWidth_; }
    int  GetTileHeight()    const { return tileHeight_; }
    float GetMapPixelW()    const { return static_cast<float>(mapWidth_  * tileWidth_); }
    float GetMapPixelH()    const { return static_cast<float>(mapHeight_ * tileHeight_); }
    float GetImageW()       const { return imageWidth_; }
    float GetImageH()       const { return imageHeight_; }

    const std::string& GetBackgroundImagePath() const { return backgroundImagePath_; }
    bool               HasBackgroundImage()     const { return !backgroundImagePath_.empty(); }

    const std::vector<CellType>& GetCollisionGrid() const { return collisionGrid_; }

    const std::vector<std::string>&      GetVisibleLayerNames() const { return visibleLayerNames_; }
    const std::vector<std::vector<int>>& GetVisibleLayerData()  const { return visibleLayerData_; }

    const std::vector<SpawnPoint>&  GetSpawnPoints()  const { return spawnPoints_; }

    // ---- 目标物 / 购买区（来自 Entities 层对象，Phase 4/5 使用）----
    // 一个包点（A/B）可以由多个矩形组成；按 Tiled 的 bomb_site 对象层聚合。
    struct BombSiteDef {
        std::string name;                 // "A" / "B"（展示与选点用）
        std::string area;                 // 所属战术区域名，如 A_Site / B_Site
        std::vector<ObjectDef> rects;     // 该包点的所有矩形
        float cx = 0.0f, cy = 0.0f;       // 代表点：面积最大矩形的中心，保证在包点内部
        float minX = 0.0f, minY = 0.0f;   // 包围盒
        float maxX = 0.0f, maxY = 0.0f;

        bool Contains(float x, float y) const {
            for (const auto& r : rects) {
                if (x >= r.x && x <= r.x + r.width &&
                    y >= r.y && y <= r.y + r.height) return true;
            }
            return false;
        }
    };

    const std::vector<BombSiteDef>& GetBombSites()  const { return bombSites_; }
    const std::vector<ObjectDef>& GetBuyZones()   const { return buyZones_; }

    // ---- 战术区域（Tiled 组图层 "site" 下的每个对象层 = 一个命名区域）----
    struct AreaDef {
        std::string name;
        std::vector<ObjectDef> rects;
    };
    const std::vector<AreaDef>& GetAreas() const { return areas_; }
    // 返回 (x,y) 所在区域名；未命中返回空串
    std::string FindAreaAt(float x, float y) const;
    // 返回 (x,y) 所在包点；未命中返回 nullptr
    const BombSiteDef* FindBombSiteAt(float x, float y) const;
    // 区域名列表（给 LLM prompt 用）
    std::vector<std::string> AreaNames() const;

    // 指定阵营的出生点；无专属点时回退到全部出生点
    std::vector<const SpawnPoint*> SpawnsForTeam(bool isCT) const;

    const CS2DMapData* GetMapData() const { return mapData_ ? &*mapData_ : nullptr; }

    // 检查世界坐标矩形是否与任何固体瓦片碰撞
    bool CheckRectCollision(float x, float y, float w, float h) const;

    template <typename Visitor>
    void VisitPlayerObstacles(const ActorCollision::Bounds& area, Visitor&& visit) const {
        if (exactMovement_ && !exactRects_.empty()) {
            for (const auto& rect : exactRects_) {
                if (area.Overlaps({rect.x, rect.y, rect.x + rect.w, rect.y + rect.h}))
                    visit(rect.x, rect.y, rect.w, rect.h, rect.cornerMask);
            }
            return;
        }

        const int left = std::max(0, static_cast<int>(std::floor(area.left / tileWidth_)));
        const int right = std::min(mapWidth_ - 1, static_cast<int>(std::floor(area.right / tileWidth_)));
        const int top = std::max(0, static_cast<int>(std::floor(area.top / tileHeight_)));
        const int bottom = std::min(mapHeight_ - 1, static_cast<int>(std::floor(area.bottom / tileHeight_)));
        for (int row = top; row <= bottom; ++row)
            for (int col = left; col <= right; ++col)
                if (IsBlockingPlayer(row, col)) {
                    const bool topFree=!IsBlockingPlayer(row-1,col), bottomFree=!IsBlockingPlayer(row+1,col);
                    const bool leftFree=!IsBlockingPlayer(row,col-1), rightFree=!IsBlockingPlayer(row,col+1);
                    const unsigned mask=(leftFree&&topFree) | ((rightFree&&topFree)<<1) |
                        ((rightFree&&bottomFree)<<2) | ((leftFree&&bottomFree)<<3);
                    visit(col*tileWidth_,row*tileHeight_,tileWidth_,tileHeight_,mask);
                }
    }

private:
    std::uint64_t revision_ = 0;
    int mapWidth_     = 0;
    int mapHeight_    = 0;
    int tileWidth_    = 8;
    int tileHeight_   = 8;

    std::optional<CS2DMapData> mapData_;

    // 图片层背景
    std::string backgroundImagePath_;
    int         imageWidth_  = 0;
    int         imageHeight_ = 0;

    // 碰撞网格 (row * mapWidth_ + col)
    std::vector<CellType> collisionGrid_;

    // center 模式：移动碰撞直接用原始矩形（像素级），不再经过 8px 网格。
    // 这样既不会"空气墙"（网格外扩），也不会"人物嵌进墙"（网格内缩）。
    struct CollisionRect { float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f; unsigned cornerMask = 0; };
    std::vector<CollisionRect> exactRects_;
    bool exactMovement_ = false;
    std::vector<int>      damageGrid_;

    // 可见渲染层数据（tile layers）
    std::vector<std::string>       visibleLayerNames_;
    std::vector<std::vector<int>>  visibleLayerData_;

    // 实体出生点
    std::vector<SpawnPoint>  spawnPoints_;

    // 目标物 / 购买区
    std::vector<BombSiteDef> bombSites_;
    std::vector<AreaDef>     areas_;
    std::vector<ObjectDef>   buyZones_;
};
