#include "AreaControlMap.hpp"
#include "CS2DWorld.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>

namespace {

bool SameNoCase(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) return false;
    }
    return true;
}

bool RectsNear(const ObjectDef& a, const ObjectDef& b, float margin) {
    return !(a.x + a.width + margin < b.x ||
             b.x + b.width + margin < a.x ||
             a.y + a.height + margin < b.y ||
             b.y + b.height + margin < a.y);
}

bool AreasAdjacent(const AreaBelief& a, const AreaBelief& b, float margin) {
    if (a.maxX + margin < b.minX || b.maxX + margin < a.minX ||
        a.maxY + margin < b.minY || b.maxY + margin < a.minY) {
        return false;
    }
    for (const auto& ra : a.rects) {
        for (const auto& rb : b.rects) {
            if (RectsNear(ra, rb, margin)) return true;
        }
    }
    return false;
}

bool IsDangerStatus(AreaStatus s) {
    return s == AreaStatus::Unknown ||
           s == AreaStatus::EnemyHeld ||
           s == AreaStatus::Contested;
}

} // namespace

void AreaControlMap::Build(const CS2DWorld* world) {
    areas_.clear();
    siteAreaIdxA_ = -1;
    siteAreaIdxB_ = -1;
    if (!world) return;

    const auto& srcAreas = world->GetAreas();
    areas_.reserve(srcAreas.size());
    for (const auto& sa : srcAreas) {
        AreaBelief b;
        b.name = sa.name;
        b.rects = sa.rects;
        if (!sa.rects.empty()) {
            float sumW = 0.0f, cx = 0.0f, cy = 0.0f;
            b.minX = 1e9f; b.minY = 1e9f;
            b.maxX = -1e9f; b.maxY = -1e9f;
            for (const auto& r : sa.rects) {
                const float w = std::max(1.0f, r.width * r.height);
                cx += (r.x + r.width * 0.5f) * w;
                cy += (r.y + r.height * 0.5f) * w;
                sumW += w;
                b.minX = std::min(b.minX, r.x);
                b.minY = std::min(b.minY, r.y);
                b.maxX = std::max(b.maxX, r.x + r.width);
                b.maxY = std::max(b.maxY, r.y + r.height);
            }
            if (sumW > 0.0f) {
                b.cx = cx / sumW;
                b.cy = cy / sumW;
            }
        }
        areas_.push_back(std::move(b));
    }

    // 自动构建无向区域邻接图
    const int n = static_cast<int>(areas_.size());
    for (int i = 0; i < n; ++i) {
        for (int j = i + 1; j < n; ++j) {
            if (AreasAdjacent(areas_[i], areas_[j], kAdjacencyMarginPx)) {
                areas_[i].neighbors.push_back(j);
                areas_[j].neighbors.push_back(i);
            }
        }
    }

    // 绑定 A / B 包点所属区域索引
    for (const auto& bs : world->GetBombSites()) {
        int idx = FindAreaIndexByName(bs.area);
        if (idx < 0) idx = FindAreaIndexAt(bs.cx, bs.cy);
        if (bs.name == "A") siteAreaIdxA_ = idx;
        else if (bs.name == "B") siteAreaIdxB_ = idx;
    }

    Reset();
}

void AreaControlMap::Reset() {
    for (auto& a : areas_) {
        a.status = AreaStatus::Unknown;
        a.threat = 0.5f;
        a.lastClearedSec = -999.0f;
        a.lastEnemySec   = -999.0f;
        a.allyCount      = 0;
    }
}

int AreaControlMap::FindAreaIndexByName(const std::string& name) const {
    if (name.empty()) return -1;
    for (int i = 0; i < static_cast<int>(areas_.size()); ++i) {
        if (SameNoCase(areas_[i].name, name)) return i;
    }
    return -1;
}

int AreaControlMap::FindAreaIndexAt(float x, float y) const {
    for (int i = 0; i < static_cast<int>(areas_.size()); ++i) {
        const auto& a = areas_[i];
        if (x < a.minX || x > a.maxX || y < a.minY || y > a.maxY) continue;
        for (const auto& r : a.rects) {
            if (x >= r.x && x <= r.x + r.width && y >= r.y && y <= r.y + r.height) {
                return i;
            }
        }
    }
    return -1;
}

void AreaControlMap::OnEnemySeen(int areaIdx, float now) {
    if (areaIdx < 0 || areaIdx >= static_cast<int>(areas_.size())) return;
    auto& a = areas_[static_cast<size_t>(areaIdx)];
    a.lastEnemySec = std::max(a.lastEnemySec, now);
    a.threat = 1.0f;
    a.status = (a.allyCount > 0) ? AreaStatus::Contested : AreaStatus::EnemyHeld;
}

void AreaControlMap::OnEnemySeenAt(float x, float y, float now) {
    OnEnemySeen(FindAreaIndexAt(x, y), now);
}

void AreaControlMap::OnEnemySound(int areaIdx, float now) {
    if (areaIdx < 0 || areaIdx >= static_cast<int>(areas_.size())) return;
    auto& a = areas_[static_cast<size_t>(areaIdx)];
    a.lastEnemySec = std::max(a.lastEnemySec, now);
    a.threat = std::max(a.threat, 0.80f);
    a.status = (a.allyCount > 0) ? AreaStatus::Contested : AreaStatus::EnemyHeld;
}

void AreaControlMap::OnEnemySoundAt(float x, float y, float now) {
    OnEnemySound(FindAreaIndexAt(x, y), now);
}

void AreaControlMap::OnAllyDied(int areaIdx, float now) {
    if (areaIdx < 0 || areaIdx >= static_cast<int>(areas_.size())) return;
    auto& a = areas_[static_cast<size_t>(areaIdx)];
    a.lastEnemySec = std::max(a.lastEnemySec, now);
    a.threat = std::max(a.threat, 0.90f);
    a.status = (a.allyCount > 0) ? AreaStatus::Contested : AreaStatus::EnemyHeld;
}

void AreaControlMap::OnAllyDiedAt(float x, float y, float now) {
    OnAllyDied(FindAreaIndexAt(x, y), now);
}

void AreaControlMap::Update(float dt, float now,
                            const std::vector<int>& allyCounts,
                            const std::vector<std::uint8_t>& observedClear) {
    const int n = static_cast<int>(areas_.size());
    if (n == 0) return;

    // 第一遍：按当前帧己方驻守 / 视野排点 / 近期敌情更新即时状态
    for (int i = 0; i < n; ++i) {
        auto& a = areas_[static_cast<size_t>(i)];
        const int allies = (i < static_cast<int>(allyCounts.size())) ? allyCounts[static_cast<size_t>(i)] : 0;
        const bool seenClear = (i < static_cast<int>(observedClear.size())) && (observedClear[static_cast<size_t>(i)] != 0);
        a.allyCount = allies;

        const float enemyAge = now - a.lastEnemySec;
        if (enemyAge <= kFreshEnemySec) {
            a.status = (allies > 0) ? AreaStatus::Contested : AreaStatus::EnemyHeld;
            a.threat = std::max(a.threat, 0.80f);
        } else if (allies > 0) {
            a.status = AreaStatus::Controlled;
            a.threat = 0.0f;
            a.lastClearedSec = now;
        } else if (seenClear) {
            a.status = AreaStatus::Cleared;
            a.threat = 0.0f;
            a.lastClearedSec = now;
        } else if (a.status == AreaStatus::EnemyHeld || a.status == AreaStatus::Contested) {
            // 敌情逐步衰减：超过 kEnemyDecaySec 无人复查则退回 Unknown
            const float decay = std::exp(-dt / 18.0f);
            a.threat = std::max(0.50f, a.threat * decay);
            if (enemyAge >= kEnemyDecaySec) {
                a.status = AreaStatus::Unknown;
                a.threat = 0.55f;
            }
        } else if (a.status == AreaStatus::Controlled) {
            // 队友刚离开此区域，转为 Cleared
            a.status = AreaStatus::Cleared;
            a.threat = 0.0f;
            a.lastClearedSec = now;
        }
    }

    // 第二遍：邻区威胁回潮（快照上一遍状态，确保更新顺序无关、100% 确定性）
    std::vector<AreaStatus> prevStatus(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) prevStatus[static_cast<size_t>(i)] = areas_[static_cast<size_t>(i)].status;

    for (int i = 0; i < n; ++i) {
        auto& a = areas_[static_cast<size_t>(i)];
        if (a.status != AreaStatus::Cleared) continue;
        if (now - a.lastClearedSec < kClearHoldSec) continue;

        bool hasDangerNeighbor = false;
        for (int nb : a.neighbors) {
            if (nb >= 0 && nb < n && IsDangerStatus(prevStatus[static_cast<size_t>(nb)])) {
                hasDangerNeighbor = true;
                break;
            }
        }
        if (hasDangerNeighbor) {
            a.threat = std::min(0.50f, a.threat + kCreepRatePerSec * dt);
            if (a.threat >= 0.45f) {
                a.status = AreaStatus::Unknown;
                a.threat = 0.50f;
            }
        }
    }
}

bool AreaControlMap::IsSiteSafeToPlant(const std::string& site) const {
    const int idx = (site == "A" || site == "a") ? siteAreaIdxA_
                  : (site == "B" || site == "b") ? siteAreaIdxB_ : -1;
    if (idx < 0 || idx >= static_cast<int>(areas_.size())) return false;
    const auto& s = areas_[static_cast<size_t>(idx)];
    if (s.status != AreaStatus::Controlled && s.status != AreaStatus::Cleared) {
        return false;
    }
    // 若直连入口存在 4 秒内高威胁（目击 1.0 / 阵亡 0.9 / 枪声 0.8）且无人控住，判定不安全
    for (int nb : s.neighbors) {
        if (nb < 0 || nb >= static_cast<int>(areas_.size())) continue;
        const auto& na = areas_[static_cast<size_t>(nb)];
        if ((na.status == AreaStatus::EnemyHeld || na.status == AreaStatus::Contested) &&
            na.threat >= 0.80f) {
            return false;
        }
    }
    return true;
}

std::vector<int> AreaControlMap::GetFrontierAreas() const {
    std::vector<int> out;
    const int n = static_cast<int>(areas_.size());
    for (int i = 0; i < n; ++i) {
        const auto& a = areas_[static_cast<size_t>(i)];
        if (a.status != AreaStatus::Controlled && a.status != AreaStatus::Cleared) continue;
        for (int nb : a.neighbors) {
            if (nb >= 0 && nb < n && IsDangerStatus(areas_[static_cast<size_t>(nb)].status)) {
                out.push_back(i);
                break;
            }
        }
    }
    return out;
}

std::vector<int> AreaControlMap::GetSuspectAreas(int maxCount) const {
    std::vector<int> idx;
    const int n = static_cast<int>(areas_.size());
    idx.reserve(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        if (IsDangerStatus(areas_[static_cast<size_t>(i)].status)) {
            idx.push_back(i);
        }
    }
    std::stable_sort(idx.begin(), idx.end(), [&](int a, int b) {
        const auto& aa = areas_[static_cast<size_t>(a)];
        const auto& bb = areas_[static_cast<size_t>(b)];
        if (std::abs(aa.threat - bb.threat) > 0.02f) return aa.threat > bb.threat;
        if (std::abs(aa.lastClearedSec - bb.lastClearedSec) > 0.5f) {
            return aa.lastClearedSec < bb.lastClearedSec;
        }
        return a < b;
    });
    if (maxCount > 0 && static_cast<int>(idx.size()) > maxCount) {
        idx.resize(static_cast<size_t>(maxCount));
    }
    return idx;
}

std::string AreaControlMap::BuildCompactSummary() const {
    std::vector<std::string> ctrl, cleared, contested, enemy;
    for (const auto& a : areas_) {
        switch (a.status) {
            case AreaStatus::Controlled: ctrl.push_back(a.name); break;
            case AreaStatus::Cleared:    cleared.push_back(a.name); break;
            case AreaStatus::Contested:  contested.push_back(a.name); break;
            case AreaStatus::EnemyHeld:  enemy.push_back(a.name); break;
            default: break;
        }
    }
    auto joinTop = [](const std::vector<std::string>& v, size_t lim) {
        std::string s;
        const size_t k = std::min(v.size(), lim);
        for (size_t i = 0; i < k; ++i) {
            if (i) s += ',';
            s += v[i];
        }
        return s.empty() ? std::string("无") : s;
    };
    auto siteLabel = [&](int idx) -> const char* {
        if (idx < 0 || idx >= static_cast<int>(areas_.size())) return "未知";
        const auto st = areas_[static_cast<size_t>(idx)].status;
        if (st == AreaStatus::Controlled || st == AreaStatus::Cleared) return "安全";
        if (st == AreaStatus::Contested) return "交火";
        if (st == AreaStatus::EnemyHeld) return "敌控";
        return "未知";
    };

    std::ostringstream o;
    o << "控图: 已占=" << joinTop(ctrl, 3)
      << " 交火=" << joinTop(contested, 2)
      << " 敌控=" << joinTop(enemy, 3)
      << " 包点=A:" << siteLabel(siteAreaIdxA_)
      << "/B:" << siteLabel(siteAreaIdxB_);
    return o.str();
}
