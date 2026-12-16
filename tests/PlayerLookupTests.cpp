#include "PlayerLookup.h"
#include "Grip.h"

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
    alignas(void*) std::byte device[0x2ae]{};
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

    using jc2::ChooseGripShot;
    using jc2::GripShot;
    if (ChooseGripShot(2, 0) != GripShot::Wait || ChooseGripShot(3, 159) != GripShot::Wait ||
        ChooseGripShot(1, 94) != GripShot::Native || ChooseGripShot(0, 93) != GripShot::Native ||
        ChooseGripShot(3, 160) != GripShot::Tether || ChooseGripShot(3, 300) != GripShot::Tether)
        return 10;

    int calls = 0;
    const auto release = [&](void* grip) {
        if (grip != device + 0x270 || device[0x2ad] != std::byte{1})
            calls = -10;
        ++calls;
        device[0x28c] = std::byte{};
    };
    int releases = 0;
    const auto detach = [&](void* current) {
        if (current == device)
            ++releases;
        SetField(device, 0x128, static_cast<const void*>(nullptr));
    };
    SetField(device, 0x128, player + 0);
    if (jc2::ReleaseWallWire(device, character, detach) || !jc2::ReleaseWallWire(device, player, detach) ||
        jc2::ReleaseWallWire(device, player, detach) || releases != 1)
        return 9;
    SetField(device, 0x128, player + 0);
    device[0x2ad] = std::byte{1};
    if (jc2::ReleaseMovingGrip(device, release) != jc2::GripRelease::Static || calls)
        return 5;
    device[0x28c] = std::byte{1};
    SetField(device, 0x294, player + 0);
    if (jc2::ReleaseWallWire(device, player, detach) || releases != 1 ||
        jc2::ReleaseMovingGrip(device, release) != jc2::GripRelease::Incomplete || calls)
        return 6;
    SetField(device, 0x2a4, character + 0);
    if (jc2::ReleaseMovingGrip(device, release) != jc2::GripRelease::Released ||
        calls != 1 || device[0x2ad] != std::byte{})
        return 7;
    if (jc2::ReleaseMovingGrip(device, release) != jc2::GripRelease::Static || calls != 1)
        return 8;
    return 0;
}
