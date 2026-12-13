#pragma once

#include <algorithm>

namespace jc2
{
struct Retraction
{
    static constexpr float kMinimumLength = 0.65f;
    static constexpr float kRampTime = 1.75f;
    static constexpr float kSnapTime = 2.0f;

    float elapsed{};
    float stalled{};
    float closestDistance{};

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
        return shorter;
    }

    float Strain() const { return std::min(stalled / kRampTime, 1.0f); }
    bool ShouldSnap() const { return stalled >= kSnapTime; }
};
}
