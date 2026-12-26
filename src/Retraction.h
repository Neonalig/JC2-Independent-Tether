#pragma once

#include "RetractionAudio.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace jc2
{
inline bool DestroyedAnchor(unsigned destroyed, float maximum, float health)
{
    return destroyed == 1 && std::isfinite(maximum) && maximum > 0 && std::isfinite(health) && health <= 0;
}

/// <summary>Tracks damage separately at each end of the completed tether.</summary>
struct AnchorDamage
{
    const void* wire{};
    const void* endpoints{};
    unsigned generation{};
    bool intact[2]{};
    bool reported[2]{};

    void Select(const void* pair, const void* first, unsigned serial)
    {
        if (wire != pair || endpoints != first || generation != serial)
            *this = {pair, first, serial};
    }

    bool Broken(unsigned end, bool destroyed)
    {
        // Detached parts can still point to their destroyed parent when the hook lands.
        if (!destroyed)
            intact[end] = true;
        return destroyed && intact[end];
    }
};

struct StatuePull
{
    const void* wire;
    const void* endpoint;
    const void* component;
    const void* link;
    std::uint32_t time;
    float magnitude;
    bool statue;

    bool Matches(const void* pair, const void* anchor, const void* part, const void* reference,
                 std::uint32_t now) const
    {
        return wire && wire == pair && endpoint == anchor && component == part && link && link == reference &&
               now - time <= 500 && std::isfinite(magnitude) && magnitude > 0;
    }
};

inline bool CanBreakStatue(unsigned destroyed, unsigned invulnerable, float maximum, float health)
{
    return !destroyed && !invulnerable && std::isfinite(maximum) && std::isfinite(health) &&
           health > 0 && health <= maximum;
}

/// <summary>Returns a damage amount that brings <paramref name="health"/> to zero through one entry of a
/// damage filter table, or 0 when the entry ignores that damage type.</summary>
/// <remarks>An entry holds a threshold, a multiplier and a bypass code. Code 9 passes the amount unchanged.</remarks>
inline float LethalDamage(float threshold, float multiplier, unsigned bypass, float health)
{
    if (!std::isfinite(health) || health <= 0)
        return 0;
    if (bypass == 9)
        return health + 1.0f;
    if (!std::isfinite(threshold) || !std::isfinite(multiplier) || multiplier <= 0)
        return 0;
    const float amount = health / multiplier + std::max(threshold, 0.0f) + 1.0f;
    return std::isfinite(amount) ? amount : 0;
}

/// <summary>Follows a toppled statue until it comes to rest after a fall.</summary>
struct StatueFall
{
    enum class State { Falling, Landed, TimedOut };

    static constexpr float kMinimumDrop = 0.75f;
    static constexpr float kRestSpeed = 0.6f;
    static constexpr std::uint32_t kRestTime = 150;
    static constexpr std::uint32_t kTimeout = 6000;

    Point start{};
    Point last{};
    std::uint32_t began{};
    std::uint32_t sampled{};
    std::uint32_t resting{};
    bool moved{};

    void Begin(Point origin, std::uint32_t now)
    {
        *this = {};
        start = last = origin;
        began = sampled = now;
    }

    /// <remarks>Times are milliseconds from GetTickCount. A statue lands once it has dropped or slid
    /// <see cref="kMinimumDrop"/> metres and then moves slower than <see cref="kRestSpeed"/> metres per
    /// second for <see cref="kRestTime"/> milliseconds.</remarks>
    State Update(Point position, std::uint32_t now)
    {
        const std::uint32_t step = now - sampled;
        if (step > 0)
        {
            const float dx = position.x - last.x, dy = position.y - last.y, dz = position.z - last.z;
            const float speed = std::sqrt(dx * dx + dy * dy + dz * dz) * 1000.0f / static_cast<float>(step);
            const float sx = position.x - start.x, sy = position.y - start.y, sz = position.z - start.z;
            moved = moved || sx * sx + sy * sy + sz * sz >= kMinimumDrop * kMinimumDrop;
            resting = moved && std::isfinite(speed) && speed < kRestSpeed ? resting + step : 0;
            last = position;
            sampled = now;
        }
        if (moved && resting >= kRestTime)
            return State::Landed;
        return now - began >= kTimeout ? State::TimedOut : State::Falling;
    }
};

inline float StatueImpulse(float magnitude, float mass)
{
    // Scale the pull to the statue's mass and bound the change in speed.
    if (!std::isfinite(mass) || mass <= 0)
        return magnitude;
    return std::min(magnitude * std::clamp(mass / 500.0f, 1.0f, 16.0f), mass * 12.0f);
}

inline bool UseInitialTug(bool enabled, bool statueTug, bool firstStatue, bool secondStatue)
{
    return firstStatue || secondStatue ? statueTug : enabled;
}

inline Point TugImpulse(Point from, Point toward, float magnitude)
{
    const Point delta{toward.x - from.x, toward.y - from.y, toward.z - from.z};
    const float length = std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
    if (!std::isfinite(length) || length <= 0 || !std::isfinite(magnitude) || magnitude <= 0)
        return {};
    const float scale = magnitude / length;
    return {delta.x * scale, delta.y * scale, delta.z * scale};
}

struct Retraction
{
    static constexpr float kMinimumLength = 0.65f;
    static constexpr float kRampTime = 1.75f;
    static constexpr float kSnapTime = 2.0f;
    static constexpr float kTugInterval = 0.25f;
    static constexpr float kFinalPulse = 8.0f;

    float elapsed{};
    float stalled{};
    float closestDistance{};
    float nextTug = kTugInterval;

    void Begin(float distance)
    {
        *this = {};
        closestDistance = distance;
    }

    float Shorten(float distance, float limit, float dt, bool hasConstraint,
                  float maxSpeed = 12.0f, float strength = 1.0f)
    {
        elapsed += dt;
        const float speed = maxSpeed * std::min(1.0f / 3.0f + elapsed * 5.0f / 6.0f, 1.0f);
        const float tension = strength * (1.0f + 2.0f * Strain());
        const float shorter = std::min(limit, std::max({kMinimumLength, distance - tension, limit - speed * dt}));
        const float previousStall = stalled;
        if (distance <= closestDistance - 0.06f)
        {
            closestDistance = distance;
            stalled = 0;
        }
        else if (!hasConstraint || shorter <= kMinimumLength || distance >= shorter - 0.02f)
        {
            stalled += dt;
        }
        else
        {
            stalled = 0;
        }
        if (stalled == 0)
            nextTug = kTugInterval;
        // Give the solver a final pull and a quarter second to respond before releasing the wire.
        if (hasConstraint && stalled >= kRampTime && previousStall < kRampTime && distance > kMinimumLength)
            return std::min(shorter, std::max(kMinimumLength, shorter - std::min(strength, 1.0f)));
        return shorter;
    }

    float Strain() const { return std::min(stalled / kRampTime, 1.0f); }
    float TakeTug(float distance)
    {
        if (distance <= kMinimumLength || stalled < nextTug || nextTug > kRampTime)
            return 0;
        const float pulse = nextTug == kRampTime ? kFinalPulse : 2.0f * nextTug / kRampTime;
        nextTug += kTugInterval;
        return pulse;
    }

    bool ShouldSnap() const { return stalled >= kSnapTime; }
};
}
