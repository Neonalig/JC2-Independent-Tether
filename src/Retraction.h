#pragma once

#include <algorithm>

namespace jc2
{
struct Retraction
{
    float elapsed{};
    float stalled{};
    float bestDistance{};

    void Begin(float distance)
    {
        *this = {};
        bestDistance = distance;
    }

    float Shorten(float distance, float limit, float dt, bool hasConstraint,
                  float maxSpeed = 12.0f, float strength = 1.0f)
    {
        constexpr float minimum = 0.65f;
        elapsed += dt;
        const float speed = maxSpeed * std::min(1.0f / 3.0f + elapsed * 5.0f / 6.0f, 1.0f);
        const float shorter = std::max({minimum, distance - strength, limit - speed * dt});
        if (distance <= minimum + 0.15f || distance <= bestDistance - 0.12f)
        {
            bestDistance = distance;
            stalled = 0;
        }
        else if (!hasConstraint || distance > shorter + 0.35f * strength)
        {
            stalled += dt;
        }
        else
        {
            stalled = 0;
        }
        return std::min(limit, shorter);
    }

    float Strain() const { return std::min(stalled / 1.25f, 1.0f); }
};
}
