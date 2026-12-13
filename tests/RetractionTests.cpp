#include "Retraction.h"

int main()
{
    jc2::Retraction reel;
    reel.Begin(10.0f);
    float distance = 10.0f;
    float limit = 10.0f;
    for (int i = 0; i < 25; ++i)
    {
        const auto shorter = reel.Shorten(distance, limit, 0.02f, true);
        if (!(shorter < limit))
            return 1;
        distance = limit = shorter;
    }
    if (reel.Strain() != 0)
        return 2;

    reel.Begin(10.0f);
    float previous = 0;
    for (int i = 0; i < 56; ++i)
    {
        reel.Shorten(10.0f, 10.0f, 0.03125f, false);
        const float strain = reel.Strain();
        if (!(strain > previous))
            return 3;
        previous = strain;
    }
    if (reel.Strain() != 1 || reel.ShouldSnap())
        return 4;
    for (int i = 0; i < 8; ++i)
        reel.Shorten(10.0f, 10.0f, 0.03125f, false);
    if (!reel.ShouldSnap())
        return 9;

    reel.Begin(10.0f);
    limit = 10.0f;
    for (int i = 0; i < 45; ++i)
        limit = reel.Shorten(10.0f, limit, 0.05f, true);
    if (limit != 9.0f || !reel.ShouldSnap())
        return 5;

    reel.Begin(0.70f);
    limit = 0.70f;
    for (int i = 0; i < 45; ++i)
        limit = reel.Shorten(i % 2 ? 0.69f : 0.71f, limit, 0.05f, true);
    if (limit != jc2::Retraction::kMinimumLength || !reel.ShouldSnap())
        return 6;

    reel.Begin(0.05f);
    for (int i = 0; i < 45; ++i)
        reel.Shorten(0.05f, limit, 0.05f, true);
    if (!reel.ShouldSnap())
        return 10;

    reel.Begin(4.0f);
    limit = 6.0f;
    for (int i = 0; i < 64; ++i)
        limit = reel.Shorten(4.0f, limit, 0.03125f, true, 0.25f);
    if (reel.Strain() != 0 || !(limit < 6.0f))
        return 11;

    jc2::Retraction slow, fast;
    slow.Begin(10.0f);
    fast.Begin(10.0f);
    if (slow.Shorten(10.0f, 10.0f, 0.05f, true, 2.0f) <=
        fast.Shorten(10.0f, 10.0f, 0.05f, true, 20.0f))
        return 7;

    jc2::Retraction soft, firm;
    soft.Begin(10.0f);
    firm.Begin(10.0f);
    if (soft.Shorten(10.0f, 10.0f, 0.05f, true, 40.0f, 0.2f) <=
        firm.Shorten(10.0f, 10.0f, 0.05f, true, 40.0f, 2.0f))
        return 8;
    return 0;
}
