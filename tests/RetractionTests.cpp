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
    for (int i = 0; i < 40; ++i)
    {
        reel.Shorten(10.0f, 10.0f, 0.03125f, false);
        const float strain = reel.Strain();
        if (!(strain > previous))
            return 3;
        previous = strain;
    }
    if (reel.Strain() != 1)
        return 4;

    reel.Begin(10.0f);
    limit = 10.0f;
    for (int i = 0; i < 38; ++i)
        limit = reel.Shorten(10.0f, limit, 0.05f, true);
    if (limit != 9.0f || reel.Strain() != 1)
        return 5;

    reel.Begin(0.70f);
    for (int i = 0; i < 40; ++i)
        limit = reel.Shorten(0.70f, 0.70f, 0.05f, true);
    if (limit < 0.65f || reel.Strain() != 0)
        return 6;
    return 0;
}
