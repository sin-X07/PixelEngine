#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace RoomResponse {
struct Gains {
    int left, right;
    float attenuation;
};

inline Gains Position(float dx, float dy, float full, float range) {
    const float distance = std::hypot(dx, dy);
    const float pan = .89f * dx / std::max(distance, 52.f);
    const float t = std::clamp((distance - full) / std::max(1.f, range - full), 0.f, 1.f);
    // Preserve centre level and the original hard cutoff. Retain a quiet far ear.
    return {int(255 * std::sqrt(std::min(1.f, 1 - pan))), int(255 * std::sqrt(std::min(1.f, 1 + pan))),
            (1 - t) * (1 - .17f * t)};
}

// Interleaved signed stereo PCM. All processing happens before playback on the main thread.
inline std::vector<int16_t> Render(const int16_t *in, int frames, int hz, bool indoor, bool blocked) {
    if (frames <= 0 || !in || hz < 8000 || hz > 192000 || frames > hz * 6)
        return {};
    const int tail = indoor ? hz * 145 / 1000 : 0;
    std::vector<int16_t> out((frames + tail) * 2);
    float low[2] = {}, damped[2] = {};
    constexpr int delayMs[] = {19, 32, 53, 79, 117};
    constexpr float gain[] = {.135f, .102f, .076f, .048f, .026f};
    int delays[5];
    for (int i = 0; i < 5; ++i)
        delays[i] = hz * delayMs[i] / 1000;
    for (int i = 0; i < frames + tail; ++i)
        for (int channel = 0; channel < 2; ++channel) {
            const float direct = i < frames ? in[2 * i + channel] : 0;
            low[channel] += .24f * (direct - low[channel]);
            float sample = blocked ? .74f * low[channel] : direct;
            if (indoor) {
                float reflection = 0;
                for (int k = 0; k < 5; ++k) {
                    const int j = i - delays[k] - channel * (k % 2 == 0 ? hz / 500 : -hz / 500);
                    if (j >= 0 && j < frames)
                        reflection += gain[k] * in[2 * j + (channel ^ (k & 1))];
                }
                damped[channel] += (blocked ? .14f : .38f) * (reflection - damped[channel]);
                sample = .86f * sample + (blocked ? .63f : 1.f) * damped[channel];
            }
            out[2 * i + channel] = static_cast<int16_t>(std::clamp(sample, -32768.f, 32767.f));
        }
    return out;
}
} // namespace RoomResponse
