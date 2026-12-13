#pragma once

#include <cstddef>
#include <cstdint>

namespace jc2
{
constexpr std::size_t kEndpointSize = 0x5c;
constexpr unsigned kMaxWireNodes = 64;

struct Wire
{
    const void* vtable;
    std::byte reserved04[0x0c];
    float life;
    std::byte reserved14[0x10];
    const std::byte* endpointsBegin;
    const std::byte* endpointsEnd;

    bool IsLivePair() const
    {
        const auto begin = reinterpret_cast<std::uintptr_t>(endpointsBegin);
        const auto end = reinterpret_cast<std::uintptr_t>(endpointsEnd);
        return life > 0 && begin != 0 && end - begin == 2 * kEndpointSize;
    }
};

struct WireNode
{
    WireNode* next;
    WireNode* previous;
    Wire* wire;
};

static_assert(offsetof(Wire, life) == 0x10);
static_assert(offsetof(Wire, endpointsBegin) == 0x24);
static_assert(offsetof(WireNode, wire) == 8);

inline unsigned FinishAttachment(WireNode* sentinel, unsigned count, const void* wireVtable,
                                 bool accepted)
{
    if (!sentinel || count == 0 || count > kMaxWireNodes)
        return 0;

    auto* node = sentinel->previous;
    if (!node || node == sentinel || !node->wire ||
        node->wire->vtable != wireVtable || !node->wire->IsLivePair())
        return 0;

    if (!accepted)
    {
        node->wire->life = 0;
        return 0;
    }

    Wire* livePairs[kMaxWireNodes];
    unsigned liveCount = 0;
    for (unsigned index = 0; index < count; ++index)
    {
        if (!node || node == sentinel || !node->wire || node->wire->vtable != wireVtable)
            return 0;

        if (node->wire->IsLivePair())
            livePairs[liveCount++] = node->wire;

        node = node->previous;
    }
    if (node != sentinel)
        return 0;

    for (unsigned index = 1; index < liveCount; ++index)
        livePairs[index]->life = 0;

    return liveCount;
}
}
