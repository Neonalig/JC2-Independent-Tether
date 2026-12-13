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

    if (jc2::FinishAttachment(&sentinel, 2, &vtable, true) != 0 ||
        tether.life != 20 || attempt.life != 20)
        return 1;

    attempt.endpointsEnd = endpoints + sizeof(endpoints);
    if (jc2::FinishAttachment(&sentinel, 2, &vtable, false) != 0 ||
        tether.life != 20 || attempt.life != 0)
        return 2;

    attempt.life = 20;
    if (jc2::FinishAttachment(&sentinel, 1, &vtable, true) != 0 ||
        tether.life != 20 || attempt.life != 20)
        return 3;

    if (jc2::FinishAttachment(&sentinel, 2, &vtable, true) != 2 ||
        tether.life != 0 || attempt.life != 20)
        return 4;

    if (jc2::FinishAttachment(&sentinel, 2, &vtable, true) != 1 || attempt.life != 20)
        return 5;

    return 0;
}
