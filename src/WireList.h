#pragma once

#include <Windows.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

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
        return life > 0 && begin != 0 && end > begin && end - begin == 2 * kEndpointSize;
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

struct WireList
{
    WireNode* sentinel;
    unsigned count;
};

struct PausedWire
{
    WireNode* sentinel;
    WireNode* node;
    Wire* wire;
    const std::byte* endpointsBegin;
    const std::byte* endpointsEnd;
    LONG life;
};

enum class ResumeResult
{
    NoPair,
    Preserved,
    Replaced,
    Changed
};

inline bool AccessFault(DWORD code)
{
    return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR;
}

inline WireNode* FindLivePair(WireList list, const void* wireVtable)
{
    if (!list.sentinel || list.count == 0 || list.count > kMaxWireNodes)
        return nullptr;

    __try
    {
        WireNode* live = nullptr;
        auto* node = list.sentinel->previous;
        for (unsigned index = 0; index < list.count; ++index)
        {
            if (!node || node == list.sentinel || !node->wire || node->wire->vtable != wireVtable)
                return nullptr;
            if (node->wire->IsLivePair())
            {
                if (live)
                    return nullptr;
                live = node;
            }
            node = node->previous;
        }
        return node == list.sentinel ? live : nullptr;
    }
    __except (AccessFault(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return nullptr;
    }
}

inline PausedWire PausePair(WireList list, const void* wireVtable)
{
    __try
    {
        auto* live = FindLivePair(list, wireVtable);
        if (!live)
            return {};
        auto* wire = live->wire;
        const float life = wire->life;
        if (!(life > 0))
            return {};
        PausedWire saved{list.sentinel, live, wire, wire->endpointsBegin, wire->endpointsEnd, 0};
        std::memcpy(&saved.life, &life, sizeof(life));
        auto* bits = reinterpret_cast<volatile LONG*>(&wire->life);
        if (InterlockedCompareExchange(bits, 0, saved.life) != saved.life)
            return {};

        return saved;
    }
    __except (AccessFault(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return {};
    }
}

inline ResumeResult ResumePair(WireList list, const PausedWire& saved, const void* wireVtable)
{
    if (!saved.wire)
        return ResumeResult::NoPair;
    if (list.sentinel != saved.sentinel || list.count > kMaxWireNodes)
        return ResumeResult::Changed;

    __try
    {
        bool present = false;
        bool replaced = false;
        auto* node = list.sentinel->previous;
        for (unsigned index = 0; index < list.count; ++index)
        {
            if (!node || node == list.sentinel || !node->wire || node->wire->vtable != wireVtable)
                return ResumeResult::Changed;
            if (node == saved.node && node->wire == saved.wire)
                present = true;
            else if (node->wire->IsLivePair())
                replaced = true;
            node = node->previous;
        }
        if (node != list.sentinel)
            return ResumeResult::Changed;
        if (replaced)
            return ResumeResult::Replaced;
        if (!present || saved.wire->endpointsBegin != saved.endpointsBegin ||
            saved.wire->endpointsEnd != saved.endpointsEnd)
            return ResumeResult::Changed;

        auto* bits = reinterpret_cast<volatile LONG*>(&saved.wire->life);
        return InterlockedCompareExchange(bits, saved.life, 0) == 0
            ? ResumeResult::Preserved : ResumeResult::Changed;
    }
    __except (AccessFault(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return ResumeResult::Changed;
    }
}
}
