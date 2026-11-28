#pragma once

namespace CharacterFrames {
constexpr int Width = 512;
constexpr int Columns = 6;
constexpr int Rows = 2;
constexpr int Hurt = 3;
constexpr int Falling = 4;
constexpr int Dead = 5;
constexpr float HurtSeconds = .13f;
constexpr float FallSeconds = .18f;
constexpr float CorpseSeconds = 2.0f;

inline int Row(int spriteKey) {
    return spriteKey == 0 ? 0 : 1;
}

inline int LiveColumn(int weaponSlot, bool hurt) {
    if (hurt) return Hurt;
    if (weaponSlot == 1 || weaponSlot == 4) return 1;
    if (weaponSlot == 2 || weaponSlot == 3) return 2;
    return 0;
}

inline int Column(int weaponSlot, bool hurt, bool dead, float deathTimer) {
    return dead ? (deathTimer < FallSeconds ? Falling : Dead) : LiveColumn(weaponSlot, hurt);
}
}
