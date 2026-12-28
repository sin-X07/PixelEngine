#pragma once
#include <cstdint>

namespace Operators {
// Each team owns one bounded appearance code. Zero always means the default team outfit.
struct Style {
    int suit = 0, gear = 0, badge = 0, gloves = 0;
    static constexpr int suits = 6;
    static constexpr bool valid(int n) { return n >= 0 && n < 256 && (n & 7) < suits; }
    static constexpr Style unpack(int n) {
        if (!valid(n))
            return {};
        return {n & 7, (n >> 3) & 3, (n >> 5) & 3, (n >> 7) & 1};
    }
    constexpr std::uint8_t code() const {
        return suit >= 0 && suit < suits && gear >= 0 && gear < 4 && badge >= 0 && badge < 4 && gloves >= 0 &&
                       gloves < 2
                   ? std::uint8_t(suit + gear * 8 + badge * 32 + gloves * 128)
                   : 0;
    }
};
} // namespace Operators
