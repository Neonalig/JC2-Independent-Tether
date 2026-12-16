#pragma once

#include "RetractionAudio.h"

#include <algorithm>
#include <cmath>

namespace jc2
{
inline bool UseInitialTug(bool enabled, bool firstDamageable, bool secondDamageable)
{
    return enabled || firstDamageable || secondDamageable;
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
    static constexpr float kTugInterval = 0.5f;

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
        const float shorter = std::min(limit, std::max({kMinimumLength, distance - strength, limit - speed * dt}));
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
        return shorter;
    }

    float Strain() const { return std::min(stalled / kRampTime, 1.0f); }
    bool TakeTug(float distance)
    {
        if (distance <= kMinimumLength || stalled < nextTug)
            return false;
        nextTug += kTugInterval;
        return true;
    }

    bool ShouldSnap(bool damageable = false) const { return !damageable && stalled >= kSnapTime; }
};
}
