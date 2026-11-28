#pragma once

namespace CharacterFrames {
constexpr int Width = 512;
constexpr int Columns = 6;
constexpr int Rows = 2;
constexpr int Impact = 3;
constexpr int Falling = 4;
constexpr int Dead = 5;
constexpr float ImpactSeconds = .30f;
constexpr float FallSeconds = .45f;
constexpr float FinalHoldSeconds = 1.05f;
constexpr float AnimationSeconds = ImpactSeconds + FallSeconds + FinalHoldSeconds;
constexpr float CorpseSeconds = 2.0f;

inline int Row(int spriteKey) {
    return spriteKey == 0 ? 0 : 1;
}

inline int LiveColumn(int weaponSlot) {
    if (weaponSlot == 1 || weaponSlot == 4) return 1;
    if (weaponSlot == 2 || weaponSlot == 3) return 2;
    return 0;
}

inline int Column(int weaponSlot, bool dead, float deathTimer) {
    if (!dead) return LiveColumn(weaponSlot);
    if (deathTimer < ImpactSeconds) return Impact;
    if (deathTimer < ImpactSeconds + FallSeconds) return Falling;
    return Dead;
}
}
