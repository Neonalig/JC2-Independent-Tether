#include "PlayerLookup.h"

#include <cstring>

template <typename T>
void SetField(std::byte* object, std::size_t offset, T value)
{
    std::memcpy(object + offset, &value, sizeof(value));
}

int main()
{
    alignas(void*) std::byte manager[0x3574]{};
    alignas(void*) std::byte player[0x4c]{};
    alignas(void*) std::byte character[0x488]{};
    alignas(void*) std::byte actions[0xd4]{};
    alignas(void*) std::byte device[0x1f8]{};
    const int characterVtable = 0;
    const int deviceVtable = 0;
    const void* managerSlot = manager;

    if (jc2::FindPlayer(&managerSlot, &characterVtable, &deviceVtable).device)
        return 1;

    SetField(manager, 0x3570, player + 0);
    SetField(player, 0x48, character + 0);
    SetField(character, 0, &characterVtable);
    SetField(character, 0xe8, 100.0f);
    SetField(character, 0x484, actions + 0);
    SetField(actions, 0xd0, device + 0);
    SetField(device, 0, &deviceVtable);
    SetField(device, 0x1f4, character + 0);

    const auto found = jc2::FindPlayer(&managerSlot, &characterVtable, &deviceVtable);
    if (found.character != character || found.device != device || found.unreadable)
        return 2;

    auto* unavailable = VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_NOACCESS);
    if (!unavailable)
        return 3;
    SetField(player, 0x48, unavailable);
    const auto loading = jc2::FindPlayer(&managerSlot, &characterVtable, &deviceVtable);
    VirtualFree(unavailable, 0, MEM_RELEASE);
    if (loading.character || loading.device || !loading.unreadable)
        return 4;

    return 0;
}
