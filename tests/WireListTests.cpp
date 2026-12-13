#include "WireList.h"

int main()
{
    const int vtable = 0;
    std::byte endpoints[2 * jc2::kEndpointSize]{};
    jc2::Wire tether{&vtable, {}, 20, {}, endpoints, endpoints + sizeof(endpoints)};
    jc2::Wire attempt{&vtable, {}, 20, {}, endpoints, endpoints + jc2::kEndpointSize};
    jc2::WireNode sentinel{}, oldNode{}, newNode{};
    sentinel = {&oldNode, &newNode, nullptr};
    oldNode = {&newNode, &sentinel, &tether};
    newNode = {&sentinel, &oldNode, &attempt};

    const auto saved = jc2::PausePair({&sentinel, 2}, &vtable);
    if (saved.wire != &tether || tether.life != 0 || attempt.life != 20)
        return 1;

    attempt.endpointsEnd = endpoints + sizeof(endpoints);
    attempt.life = 0;
    if (jc2::ResumePair({&sentinel, 2}, saved, &vtable) != jc2::ResumeResult::Preserved ||
        tether.life != 20)
        return 2;

    const auto pending = jc2::PausePair({&sentinel, 2}, &vtable);
    attempt.life = 20;
    if (jc2::ResumePair({&sentinel, 2}, pending, &vtable) != jc2::ResumeResult::Replaced ||
        tether.life != 0 || attempt.life != 20)
        return 3;

    const auto recycled = jc2::PausePair({&sentinel, 2}, &vtable);
    attempt.endpointsEnd = endpoints + jc2::kEndpointSize;
    if (jc2::ResumePair({&sentinel, 2}, recycled, &vtable) != jc2::ResumeResult::Changed ||
        attempt.life != 0)
        return 4;

    tether.life = 20;
    attempt.life = 20;
    attempt.endpointsEnd = endpoints + sizeof(endpoints);
    if (jc2::PausePair({&sentinel, 2}, &vtable).wire || tether.life != 20 || attempt.life != 20)
        return 5;

    attempt.endpointsBegin = reinterpret_cast<const std::byte*>(UINTPTR_MAX - jc2::kEndpointSize + 1);
    attempt.endpointsEnd = reinterpret_cast<const std::byte*>(jc2::kEndpointSize);
    if (attempt.IsLivePair() || jc2::FindLivePair({&sentinel, 2}, &vtable) != &oldNode)
        return 6;

    return 0;
}
