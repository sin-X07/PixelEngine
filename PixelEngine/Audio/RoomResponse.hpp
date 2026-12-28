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

// Screen axes stay fixed when the player turns. Fade the angle only within
// one body width so a nearby runner still has a distinct side.
inline Gains FootstepPosition(float dx, float dy, float range, float transmission) {
    auto gains = Position(dx, dy, 24.f, range);
    const float pan = dx / std::max(14.f, std::hypot(dx, dy));
    gains.left = int(255 * (1 - .78f * std::max(0.f, pan)));
    gains.right = int(255 * (1 + .78f * std::min(0.f, pan)));
    gains.attenuation *= transmission;
    return gains;
}

// One filter per mixer channel. Only the mixer thread touches the history
// during playback. No allocation, map access or shared sample edits here.
struct FootstepFilter {
    std::array<int16_t, 128> history{};
    int delay = 0, farEar = 0, cursor = 0;
    float low[2]{}, tone[2]{};
    float wallAlpha = 1, toneAlpha = 1, shelf = 0, body = 1;

    FootstepFilter() = default;
    FootstepFilter(float dx, float dy, float transmission, int hz, bool bassHeavy = false) {
        const float distance = std::max(14.f, std::hypot(dx, dy));
        farEar = dx > 0 ? 0 : 1;
        delay = std::min(int(history.size()), int(std::round(.00055f * hz * std::abs(dx) / distance)));
        // Above sounds brighter, below softer. A wall also removes the sharp attack.
        // Stone and wood have very little energy above 1 kHz. Shape their
        // midrange, keeping the overall level close in both directions.
        const float vertical = dy / distance;
        shelf = vertical > 0 ? -.62f * vertical : -(bassHeavy ? .44f : .2f) * vertical;
        body = 1 + (bassHeavy ? .17f : .06f) * vertical;
        toneAlpha = 1 - std::exp(-6.2831853f * (bassHeavy ? 320.f : 1450.f) / hz);
        if (transmission < 1) {
            const float cutoff = (bassHeavy ? 260.f : 550.f) + 15500.f * std::pow(transmission, 5.f);
            wallAlpha = 1 - std::exp(-6.2831853f * cutoff / hz);
        }
    }
    void process(int16_t* pcm, int frames) {
        for (int i = 0; i < frames; ++i, pcm += 2) {
            for (int ear = 0; ear < 2; ++ear) {
                low[ear] += wallAlpha * (pcm[ear] - low[ear]);
                tone[ear] += toneAlpha * (low[ear] - tone[ear]);
                const float sample = body * tone[ear] + (1 + shelf) * (low[ear] - tone[ear]);
                pcm[ear] = static_cast<int16_t>(std::clamp(sample, -32768.f, 32767.f));
            }
            if (delay) {
                std::swap(pcm[farEar], history[cursor]);
                if (++cursor == delay) cursor = 0;
            }
        }
    }
};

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
