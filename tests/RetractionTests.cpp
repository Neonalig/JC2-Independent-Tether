#include "Retraction.h"
#include "Statues.h"

int main()
{
    int wire{}, endpoint{}, component{}, link{}, other{};
    jc2::AnchorDamage damage;
    for (unsigned head = 0; head < 2; ++head)
    {
        const unsigned vehicle = 1 - head;
        for (unsigned tick = 0; tick < 600; ++tick)
        {
            damage.Select(&wire, &endpoint, head);
            if (damage.Broken(head, true) || damage.Broken(vehicle, false))
                return 40;
        }
        if (!damage.Broken(vehicle, true))
            return 41;
    }
    damage.Select(&other, &endpoint, 1);
    if (damage.Broken(0, true) || damage.Broken(0, false) || !damage.Broken(0, true))
        return 42;
    damage.Select(&other, &component, 1);
    if (damage.Broken(0, true))
        return 43;
    const jc2::StatuePull request{&wire, &endpoint, &component, &link, 0xfffffff0u, 4000};
    if (!request.Matches(&wire, &endpoint, &component, &link, 10) ||
        request.Matches(&other, &endpoint, &component, &link, 10) ||
        request.Matches(&wire, &other, &component, &link, 10) ||
        request.Matches(&wire, &endpoint, &other, &link, 10) ||
        request.Matches(&wire, &endpoint, &component, &other, 10) ||
        request.Matches(&wire, &endpoint, &component, &link, 500))
        return 22;
    if (!jc2::CanBreakStatue(0, 0, 100, 100) || jc2::CanBreakStatue(1, 0, 100, 50) ||
        jc2::CanBreakStatue(0, 1, 100, 50) || jc2::CanBreakStatue(0, 0, 100, 0) ||
        jc2::CanBreakStatue(0, 0, 100, 200) || jc2::CanBreakStatue(0, 0, INFINITY, 50))
        return 23;
    if (!jc2::DestroyedAnchor(1, 100, 0) || !jc2::DestroyedAnchor(1, 100, -1) ||
        jc2::DestroyedAnchor(0, 100, 0) || jc2::DestroyedAnchor(1, 100, 1) || jc2::DestroyedAnchor(1, 0, 0))
        return 20;
    if (jc2::StatueImpulse(4000, 2000) != 16000 || jc2::StatueImpulse(4000, 10) != 120 ||
        jc2::StatueImpulse(4000, 0) != 4000 || jc2::StatueImpulse(4000, 50000) != 64000)
        return 21;
    if (jc2::LethalDamage(0, 1, 0, 100) <= 100 || jc2::LethalDamage(50, 1, 0, 100) <= 150 ||
        jc2::LethalDamage(0, 0.5f, 0, 100) <= 200 || jc2::LethalDamage(0, 0, 9, 100) <= 100 ||
        jc2::LethalDamage(0, 0, 0, 100) != 0 || jc2::LethalDamage(0, 1, 0, 0) != 0 ||
        jc2::LethalDamage(INFINITY, 1, 0, 100) != 0)
        return 24;
    {
        using State = jc2::StatueFall::State;
        jc2::StatueFall fall;
        fall.Begin({0, 10, 0}, 1000);
        if (fall.Update({0, 10, 0}, 1500) != State::Falling)
            return 25;
        if (fall.Update({0, 8, 0}, 1600) != State::Falling || fall.Update({0, 7.99f, 0}, 1700) != State::Falling)
            return 26;
        if (fall.Update({0, 7.99f, 0}, 1800) != State::Landed)
            return 27;
        fall.Begin({0, 10, 0}, 1000);
        if (fall.Update({0, 10, 0}, 1000 + jc2::StatueFall::kTimeout) != State::TimedOut)
            return 28;
    }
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
    if (!(limit >= 6.0f && limit < 6.1f) || !reel.ShouldSnap())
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
    for (bool enabled : {false, true})
    {
        for (bool statue : {false, true})
        {
            if (jc2::UseInitialTug(enabled, statue, true, false) != statue ||
                jc2::UseInitialTug(enabled, statue, false, true) != statue ||
                jc2::UseInitialTug(enabled, statue, true, true) != statue ||
                jc2::UseInitialTug(enabled, statue, false, false) != enabled)
                return 12;
        }
    }

    const auto pull = jc2::TugImpulse({1, 2, 3}, {4, -2, 3}, 10);
    const auto reverse = jc2::TugImpulse({4, -2, 3}, {1, 2, 3}, 10);
    if (pull.x != 6 || pull.y != -8 || pull.z != 0 || reverse.x != -6 || reverse.y != 8 ||
        jc2::TugImpulse({}, {}, 10).x != 0)
        return 13;

    for (bool constrained : {false, true})
    {
        reel.Begin(26.26f);
        limit = 26.26f;
        int tugs = 0;
        float lastPulse = 0;
        for (int i = 0; i < 64; ++i)
        {
            limit = reel.Shorten(26.26f, limit, 0.03125f, constrained);
            const float pulse = reel.TakeTug(26.26f);
            if (pulse > 0)
            {
                if (pulse <= lastPulse || reel.ShouldSnap() || reel.TakeTug(26.26f) != 0)
                    return 17;
                lastPulse = pulse;
                ++tugs;
            }
        }
        if (tugs != 7 || lastPulse != jc2::Retraction::kFinalPulse || !reel.ShouldSnap())
            return 14;
        reel.Shorten(26, limit, 0.03125f, constrained);
        if (reel.TakeTug(26) || reel.Strain() != 0 || reel.ShouldSnap())
            return 15;
        for (int i = 0; i < 8; ++i)
            limit = reel.Shorten(26, limit, 0.03125f, constrained);
        if (!reel.TakeTug(26))
            return 16;
    }
    if (!jc2::AtStatue(-15731.25f, -2448.96f) || !jc2::AtStatue(-15680.69f, -2723.08f) ||
        !jc2::AtStatue(-15051.19f, -1909.28f) || jc2::AtStatue(-15737.30f, -2478.40f))
        return 18;
    for (int fps : {20, 30, 60, 144})
    {
        reel.Begin(12);
        limit = 12;
        int bursts = 0;
        for (int frame = 0; frame < fps * 2 && !reel.ShouldSnap(); ++frame)
        {
            const auto old = limit;
            limit = reel.Shorten(12, limit, 1.0f / fps, true);
            if (old - limit >= 0.95f)
                ++bursts;
        }
        if (bursts != 1)
            return 19;
    }
    return 0;
}
