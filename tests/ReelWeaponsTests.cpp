#include "../src/Plugin.cpp"

namespace
{
void WriteCall(DWORD site, const void* target)
{
    BYTE* at = Address(site);
    at[0] = 0xe8;
    const auto displacement = static_cast<std::int32_t>(reinterpret_cast<const BYTE*>(target) - (at + 5));
    std::memcpy(at + 1, &displacement, sizeof(displacement));
}

void ResetSelector()
{
    *reinterpret_cast<void**>(Address(kReelUpdateSlot)) = Address(kReelUpdate);
    for (int site = 0; site < ReelSiteCount; ++site)
        WriteCall(kReelSites[site], Address(kReelStock[site]));
    reelWeaponsInstalled = false;
}

bool Calls(DWORD site, const void* target)
{
    return CallTarget(site, 0) == target;
}
}

int main()
{
    image = static_cast<BYTE*>(VirtualAlloc(nullptr, kImageSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!image)
        return 1;
    auto** slot = reinterpret_cast<void**>(Address(kReelUpdateSlot));

    ResetSelector();
    if (!InstallReelWeapons() || !reelWeaponsInstalled || *slot != reinterpret_cast<void*>(&UpdateReel) ||
        nextReelUpdate != Address(kReelUpdate) || reelNext[EquipSite] != Address(kReelStock[EquipSite]) ||
        !Calls(kReelSites[EquipSite], reinterpret_cast<const void*>(&EquipReelWeapon)))
        return 2;

    // Another mod's hooks at the slot and a call site stay reachable.
    ResetSelector();
    BYTE* otherUpdate = image + 0x100;
    BYTE* otherEquip = image + 0x200;
    *slot = otherUpdate;
    WriteCall(kReelSites[EquipSite], otherEquip);
    if (!InstallReelWeapons() || *slot != reinterpret_cast<void*>(&UpdateReel) || nextReelUpdate != otherUpdate ||
        reelNext[EquipSite] != otherEquip || reelNext[FirePermission] != Address(kReelStock[FirePermission]))
        return 3;

    VirtualFree(image, 0, MEM_RELEASE);
    return 0;
}
