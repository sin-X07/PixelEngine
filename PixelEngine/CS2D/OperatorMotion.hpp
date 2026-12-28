#pragma once
#include "WeaponMotion.hpp"
#include "OperatorStyle.hpp"
#include "CharacterFrames.hpp"
#include "Tuning.hpp"

namespace Operators {
using Presentation::EaseMotion;
constexpr float pi = 3.14159265f;
struct Point {
    float x = 0, y = 0;
    Point operator+(Point b) const { return {x + b.x, y + b.y}; }
    Point operator-(Point b) const { return {x - b.x, y - b.y}; }
    Point operator*(float a) const { return {x * a, y * a}; }
    Point normal() const { return {-y, x}; }
    float dot(Point p) const { return x * p.x + y * p.y; }
    float length() const { return std::sqrt(dot(*this)); }
    Point unit() const { return *this * (1 / std::max(.001f, length())); }
    Point rotate(float a) const {
        return {x * std::cos(a) - y * std::sin(a), x * std::sin(a) + y * std::cos(a)};
    }
};
inline Point mix(Point a, Point b, float t) {
    return a + (b - a) * t;
}
inline float pulse(float age, float seconds) {
    if (age < 0 || age >= seconds)
        return 0;
    const float t = age / seconds;
    return EaseMotion(t / .18f) * (1 - EaseMotion((t - .18f) / .82f));
}

// Timers advance in one place, never during a render or a second scope pass.
struct Motion {
    float clock = 0, phase = 0, pace = 0, turnLag = 0, lastAim = 0, settling = 0;
    float impact = 2, released = 2, pin = 2, trigger = 2, hipLag = 0;
    Point direction{0, -1}, velocity{}, strike{0, 1};
    int hp = -1;
    bool tracking = false;
    void hit(float x, float y) {
        impact = 0;
        strike = std::hypot(x, y) > .01f ? Point{-x, -y}.unit() : Point{0, 1};
    }
    void advance(float dt, float vx, float vy, float aim, int health, bool alive, int slot) {
        if (alive && !tracking && hp >= 0)
            *this = {};
        dt = std::clamp(dt, 0.f, .2f);
        impact = std::min(2.f, impact + dt);
        released = std::min(2.f, released + dt);
        trigger = std::min(2.f, trigger + dt);
        if (slot != 3)
            pin = 2;
        else if (pin < 1)
            pin = std::min(.9f, pin + dt);
        if (hp > health && hp > 0 && impact > .22f)
            hit(std::cos(aim), std::sin(aim));
        hp = health;
        if (!alive) {
            tracking = false;
            return;
        }
        if (!tracking) {
            lastAim = aim;
            tracking = true;
        }
        float twist = std::remainder(aim - lastAim, 2 * pi);
        lastAim = aim;
        turnLag = std::clamp((turnLag + twist) * std::exp(-dt * 13), -.7f, .7f);
        hipLag = std::clamp((hipLag + twist) * std::exp(-dt * 7), -1.f, 1.f);
        clock = std::fmod(clock + dt, 240.f);
        const float speed = std::min(160.f, std::hypot(vx, vy));
        const float k = 1 - std::exp(-dt * 19);
        if (speed > 1.f)
            direction = Point{vx, vy}.unit();
        const float target = std::min(1.f, speed / 116.f);
        settling = std::max(0.f, settling - dt * 5.4f);
        if (target < .06f && pace > .47f && velocity.length() > 30)
            settling = std::max(settling, pace);
        velocity = mix(velocity, {vx, vy}, k);
        pace += (target - pace) * k;
        // One cycle covers two footfalls. The same phase continues through strafing.
        phase = std::fmod(phase + dt * speed * pi / Tuning::FootstepStride, 2 * pi);
    }
};

struct Arm {
    Point shoulder, elbow, hand;
};
// Solve the elbow on the outside of the torso. Projected limb length varies with foreshortening.
inline Arm solve(Point shoulder, Point goal, float side, float reach) {
    const Point line = goal - shoulder;
    const Point unit = line.length() > .01f ? line.unit() : Point{0, -1};
    float d = std::clamp(line.length(), 38.f, reach);
    const float bend = std::min(83.f, std::sqrt(std::max(0.f, reach * reach - d * d)) * .36f);
    Point elbow = shoulder + unit * (d * .49f) + unit.normal() * (bend * side);
    return {shoulder, elbow, shoulder + unit * d};
}
struct Pose {
    bool active = false, dead = false, followThrough = false;
    int actor = 0, style = 0;
    float breath = 0, torso = 0, helmet = 0, gear = 0, fall = 0, age = 0, deathAngle = 0;
    float deathScale = 1, opacity = 1, weight = 0, impact = 0;
    Point chest{}, head{}, bag{}, foot[2]{}, knee[2]{};
    float footAngle[2]{};
    Arm arm[2]{};
};
struct Grip {
    float forward, right;
};
inline Grip grip(int column, int team) {
    if (column == 2)
        return {Tuning::MeleeGripForwardMul, Tuning::MeleeGripRightMul};
    if (column == 1)
        return {.42f, team ? .10f : 0.f};
    return {.35f, 0.f};
}

inline Pose sample(const Motion &state, const Presentation::WeaponMotion &motion, int actor, int team, int slot,
                   const WeaponDef &weapon, float aim, float reload, float swing, float kick, float scoped,
                   bool reduced, bool dead, float deathTimer, int style, Presentation::WeaponPose &gun) {
    Pose p;
    p.active = true;
    p.actor = actor;
    p.style = style;
    p.dead = dead;
    const float sign = (actor % 2) ? -1.f : 1.f;
    const float amount = reduced ? .26f : 1.f;
    const float scale = 512.f / Tuning::PlayerSize;
    const auto local = [&](Point w) { return w.rotate(-aim - pi * .5f); };
    Point force = local(state.strike);
    if (dead) {
        p.age = std::max(0.f, deathTimer);
        p.fall = EaseMotion((p.age - .045f) / .39f);
        // Direction is derived only from already received impulses, never from hidden attackers.
        float side = state.hp >= 0 ? force.x : sign * .62f;
        float angle = state.hp >= 0 ? std::atan2(-force.x, force.y) : sign * .62f;
        p.deathAngle = angle * p.fall + side * .26f * std::sin(pi * p.fall);
        p.deathScale = 1 + (CharacterFrames::CorpseScale - 1) * p.fall;
        p.opacity = 1 - EaseMotion((p.age - (CharacterFrames::CorpseSeconds - .43f)) / .43f);
    }
    const bool blade = slot == 2, throwable = slot == 3;
    const int col = CharacterFrames::LiveColumn(slot);
    const float pace = state.pace, step = std::sin(state.phase), wave = std::cos(state.phase);
    const float breath = std::sin(state.clock * (team ? 2.24f : 1.94f) + actor * 1.835f);
    const float still = 1 - .75f * scoped;
    const float cycle = 1 - motion.inspect / Presentation::WeaponMotion::inspectionDuration;
    const float inspect = EaseMotion(cycle / .19f) * (1 - EaseMotion((cycle - .76f) / .24f));
    const float equip = 1 - EaseMotion(motion.equipped);
    const float lift = EaseMotion(reload / .22f) * (1 - EaseMotion((reload - .73f) / .27f));
    const float impact = pulse(state.impact, .26f);
    const float windup =
        throwable ? (state.pin < 1 ? EaseMotion(state.pin / .18f) : EaseMotion(motion.equipped) * .72f) : 0;
    const float release = pulse(state.released, .31f);
    p.followThrough = state.released < .19f;
    const float slash = blade ? std::sin(std::clamp(swing, 0.f, 1.f) * pi) : 0;
    const float recoil = std::max(kick, pulse(state.trigger, .145f) * .65f);
    Point travel = local(state.direction);
    const float brake = std::sin(pi * state.settling);
    p.weight = pace;
    p.impact = impact;
    p.breath = amount * breath * still * (1 - pace * .65f);
    p.torso = amount * (-state.turnLag * .29f + pace * (step * .128f + travel.x * .14f) +
                        force.x * impact * .21f + slash * .17f + lift * .13f - windup * .19f + release * .24f);
    p.chest = (travel * (pace * 11 + brake * 12) + force * (impact * 18) +
               Point{step * pace * 6, 10 * recoil * Presentation::WeaponWeight(weapon) + breath * 2.8f}) *
              amount;
    p.helmet = -state.turnLag * .034f * amount;
    p.head = {0, 0}; // Fixed head centre and aim anchor.
    p.bag =
        p.chest +
        Point{-state.hipLag * 14 - pace * wave * 9, pace * std::cos(2 * state.phase) * 6 - brake * 8} * amount;
    p.gear = amount * (-state.hipLag * .18f + pace * wave * .12f + impact * force.x * .18f);
    // Overhead projection: the boot stays under its own hip when strafing.
    // Let most of the knee lift disappear behind the torso.
    const float gait = pace * (reduced ? .55f : 1.f);
    const Point swingRange{travel.x * 36.f, travel.y * 68.f};
    for (int i = 0; i < 2; i++) {
        const float side = i ? 1.f : -1.f;
        const float liftFoot = std::max(0.f, -wave * side) * gait;
        const Point hip{256 + side * 58, 362};
        p.foot[i] = hip + Point{side * (10 + 7 * gait + 6 * liftFoot), 49 - 8 * liftFoot}
                        + swingRange * (step * side * gait);
        p.knee[i] = mix(hip, p.foot[i], .56f) + Point{side * 17, -27 - liftFoot * 19};
        p.footAngle[i] = side * .16f + travel.x * gait * .44f - state.hipLag * amount * .26f;
    }
    // One common anchor drives the renderer, palms and the magazine hand.
    gun.side += amount * (step * pace * .29f - state.turnLag * .42f + impact * force.x * .34f);
    gun.slide += amount * (p.breath * .095f + brake * .31f - .46f * impact - .53f * equip);
    gun.turn += amount * (.031f * pace * step - .085f * state.turnLag + .086f * impact * force.x);
    if (throwable) {
        gun.slide += 2.4f - windup * 1.18f;
        gun.side += windup * .91f;
        gun.turn += windup * .84f;
    }
    if (blade) {
        gun.slide += slash * 1.25f + inspect * .84f;
        gun.side += slash * .57f + inspect * 1.15f;
    }
    Grip anchor = grip(col, team);
    Point centre{256 + 512 * anchor.right + scale * gun.side,
                 256 - 512 * anchor.forward - scale * (gun.slide - 1.55f * kick)};
    Point right = centre, left = centre;
    const Point barrel{std::sin(gun.turn), -std::cos(gun.turn)};
    if (col == 2) {
        left = {220 - step * pace * 27, 59 + pace * 40 + impact * 35 + inspect * 46};
        right = centre;
    } else if (col == 1) {
        left = centre + Point{-18, 8};
        right = centre + Point{17, 4};
    } else {
        right = centre - barrel * 57 + Point{8, 0};
        const float support = weapon.cls == WeaponClass::SMG      ? 30.f
                              : weapon.cls == WeaponClass::Sniper ? 57.f
                                                                  : 42.f;
        left = centre + barrel * support + Point{-10, 0};
    }
    if (reload > 0 && col != 2) {
        const float t = gun.magTravel;
        const Point mag = centre + Point{20 + 124 * t, 22}.rotate(gun.turn);
        left = mix(left, mag, lift);
    }
    if (state.released < .31f) {
        right = mix(right, {417, 46}, release);
        left = mix(left, {101, 199}, release);
    }
    if (dead) {
        const float t = EaseMotion(p.age / .19f);
        left = mix(left, {39, 202}, t);
        right = mix(right, {469, 186}, t);
    }
    const float base = team ? 8.f : 0.f;
    for (int i = 0; i < 2; ++i) {
        const float side = i ? 1.f : -1.f;
        Point s = Point{(team && col == 1) ? 303.f : 256.f, 340} +
                  Point{side * (105 + base), team ? 5.f : 0.f}.rotate(p.torso) + p.chest;
        if (col == 2)
            s = s + Point{-24 * side, -36};
        if (i == 1 && col == 2)
            s = mix({268, 425}, {357, 311}, release) + p.chest;
        p.arm[i] =
            solve(s, i ? right : left, side, col == 2 && i == 1 && !dead && release == 0 ? 215.f : 345.f);
    }
    return p;
}
} // namespace Operators
