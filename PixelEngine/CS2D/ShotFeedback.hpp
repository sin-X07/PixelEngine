#pragma once
#include "Weapons/WeaponDef.hpp"
#include <algorithm>

namespace Presentation {

// Visual impulse only. No sampling from the simulation's spread RNG.
struct ShotFeedback {
    float kick = 0;       // rearward travel in world units
    float flash = 0;

    static ShotFeedback Sample(const WeaponDef& gun, float age) {
        if (age < 0 || age >= .12f) return {};
        const bool suppressed = gun.id == WeaponId::USP_S || gun.id == WeaponId::M4A1S ||
                                gun.id == WeaponId::MP5SD;
        float power = 1.f;
        switch (gun.cls) {
            case WeaponClass::SMG: power = .60f; break;
            case WeaponClass::Pistol:
                power = gun.id == WeaponId::Deagle || gun.id == WeaponId::R8Revolver ? 1.12f : .70f;
                break;
            case WeaponClass::Rifle: power = gun.id == WeaponId::AK47 ? 1.14f : .93f; break;
            case WeaponClass::Sniper: power = 1.42f; break;
            case WeaponClass::Shotgun: power = 1.32f; break;
            case WeaponClass::MachineGun: power = 1.05f; break;
            default: return {};
        }
        // Leave a dark interval between shots, even for the fastest automatics.
        const float cycle = std::clamp(gun.cooldown * .94f, .055f, .12f);
        const float u = std::min(1.f, age / cycle);
        const float travel = (1.f - u) * (1.f - u) * (1.f + 2.f * u);
        const float flame = std::max(0.f, 1.f - age / (cycle * .44f));
        return {power * travel, power * flame * (suppressed ? .24f : 1.f)};
    }
};

} // namespace Presentation
