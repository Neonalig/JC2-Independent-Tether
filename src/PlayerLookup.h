#pragma once

#include <Windows.h>

#include <cstddef>

namespace jc2
{
template <typename T>
T Field(const void* object, std::size_t offset = 0)
{
    return *reinterpret_cast<const T*>(static_cast<const BYTE*>(object) + offset);
}

struct Player
{
    const void* character;
    void* device;
    bool unreadable;
};

inline Player FindPlayer(const void* managerSlot, const void* characterVtable, const void* deviceVtable)
{
    __try
    {
        const auto* manager = Field<const void*>(managerSlot);
        const auto* player = manager ? Field<const void*>(manager, 0x3570) : nullptr;
        const auto* character = player ? Field<const void*>(player, 0x48) : nullptr;
        if (!character || Field<const void*>(character) != characterVtable ||
            !(Field<float>(character, 0xe8) > 0))
            return {};

        const auto* actions = Field<const void*>(character, 0x484);
        auto* device = actions ? Field<void*>(actions, 0xd0) : nullptr;
        if (!device || Field<const void*>(device) != deviceVtable ||
            Field<const void*>(device, 0x1f4) != character)
            return {};

        return {character, device, false};
    }
    __except ((GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ||
               GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR) ? EXCEPTION_EXECUTE_HANDLER
                                                               : EXCEPTION_CONTINUE_SEARCH)
    {
        return {nullptr, nullptr, true};
    }
}
}
