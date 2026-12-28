#pragma once
#include "ShotFeedback.hpp"
#include <cmath>

namespace Presentation {
inline float EaseMotion(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}
inline float WeaponWeight(const WeaponDef &gun) {
    switch (gun.cls) {
    case WeaponClass::Pistol:
        return .66f;
    case WeaponClass::SMG:
        return .8f;
    case WeaponClass::Sniper:
        return 1.38f;
    case WeaponClass::MachineGun:
        return 1.48f;
    case WeaponClass::Shotgun:
        return 1.2f;
    case WeaponClass::Melee:
        return .58f;
    default:
        return 1.f;
    }
}

// One clock per actor. Both scope passes sample the same pose without advancing it.
struct WeaponMotion {
    WeaponId weapon = WeaponId::None;
    float equipped = 1, stride = 0, pace = 0, lagX = 0, lagY = 0, swingAge = 1;
    static constexpr float inspectionDuration = 2.35f;
    float inspect = 0;
    void update(WeaponId id, float vx, float vy, float dt, bool busy) {
        if (weapon != id) {
            equipped = weapon == WeaponId::None ? 1 : 0;
            weapon = id;
            inspect = 0;
            swingAge = 1;
        }
        if (busy)
            inspect = 0;
        const float weight = WeaponWeight(WeaponDB::Get(id));
        equipped = std::min(1.f, equipped + dt / (.14f + .16f * weight));
        swingAge = std::min(1.f, swingAge + dt);
        inspect = std::max(0.f, inspect - dt);
        const float speed = std::min(1.f, std::hypot(vx, vy) / 115.f);
        stride = std::fmod(stride + dt * speed * 15.2f, 6.2831853f);
        pace += (speed - pace) * (1 - std::exp(-16 * dt));
        const float k = 1 - std::exp(-dt * 15 / weight);
        lagX += (std::clamp(vx / 120.f, -1.f, 1.f) - lagX) * k;
        lagY += (std::clamp(vy / 120.f, -1.f, 1.f) - lagY) * k;
    }
};

struct WeaponPose {
    float slide = 0, side = 0, turn = 0, magTravel = 0, magAlpha = 0;
    bool shell = false;
};

inline WeaponPose SamplePose(const WeaponMotion &motion, const WeaponDef &gun, int knife, float aim, float vx,
                             float vy, float reload, float swing, float kick, bool reduced) {
    WeaponPose pose;
    const bool melee = gun.cls == WeaponClass::Melee;
    const float weight = WeaponWeight(gun);
    float c = std::cos(aim), s = std::sin(aim);
    float dx = motion.lagX - std::clamp(vx / 120.f, -1.f, 1.f);
    float dy = motion.lagY - std::clamp(vy / 120.f, -1.f, 1.f);
    float amount = reduced ? .18f : 1.f;
    pose.slide =
        amount * (.22f * motion.pace * std::sin(2 * motion.stride) + .56f * weight * (dx * c + dy * s));
    pose.side = amount * (.28f * motion.pace * std::sin(motion.stride) + .5f * weight * (-dx * s + dy * c));
    pose.turn = pose.side * .085f - kick * .052f * amount;
    const float draw = 1 - EaseMotion(motion.equipped);
    pose.slide -= draw * (melee ? .36f : 1.65f) * weight;
    pose.turn += amount * draw * (melee ? (knife == 1 ? 3.8f : knife == 4 ? -2.7f : 1.35f) : .66f);
    if (melee) {
        const float t = 1 - std::clamp(swing, 0.f, 1.f);
        float arc = std::sin(t * 3.141593f);
        pose.turn += arc * (knife == 4 || knife == 18 ? -1.35f : knife == 1 ? .98f : .71f);
        pose.slide += arc * (knife == 2 || knife == 12 ? .92f : .4f);
    }
    if (reload > 0 && reload < 1 && !melee) {
        const float tilt = EaseMotion(reload / .22f) * (1 - EaseMotion((reload - .74f) / .26f));
        pose.turn += tilt * .61f;
        pose.slide -= tilt * 1.35f;
        pose.shell =
            (gun.cls == WeaponClass::Shotgun && gun.id != WeaponId::MAG7) || gun.id == WeaponId::R8Revolver;
        const float t = pose.shell ? std::fmod(reload * 4.f, 1.f) : reload;
        pose.magTravel = pose.shell ? 1 - EaseMotion(t)
                                    : EaseMotion((t - .14f) / .24f) * (1 - EaseMotion((t - .47f) / .29f));
        pose.magAlpha = tilt * (pose.shell ? std::sin(3.141593f * t)
                                           : 1 - .95f * std::exp(-1000 * (t - .425f) * (t - .425f)));
    }
    if (motion.inspect > 0) {
        float t = 1 - motion.inspect / WeaponMotion::inspectionDuration;
        float lift = EaseMotion(t / .18f) * (1 - EaseMotion((t - .78f) / .22f));
        pose.turn += amount * lift * (melee ? 1.f : -.66f);
        if (melee && !reduced) {
            if (knife == 1)
                pose.turn += 6.2831853f * (EaseMotion(t / .29f) + EaseMotion((t - .58f) / .33f));
            else if (knife == 4 || knife == 3 || knife == 18)
                pose.turn -= 6.2831853f * EaseMotion((t - .12f) / .48f);
            else
                pose.turn += .48f * lift * std::sin(7 * t + knife * .49f);
        }
    }
    return pose;
}

// Events are retained only on the local client, never on an authoritative actor.
struct Ejection {
    WeaponId weapon = WeaponId::None;
    float x = 0, y = 0, angle = 0, age = 0, seed = 0;
};
} // namespace Presentation
