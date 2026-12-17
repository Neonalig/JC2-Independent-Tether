#include "../src/Plugin.cpp"

namespace
{
void ResetSelector()
{
    *reinterpret_cast<void**>(Address(kReelUpdateSlot)) = Address(kReelUpdate);
    constexpr BYTE calls[][5]{
        {0xe8, 0xc4, 0x86, 0x02, 0}, {0xe8, 0xba, 0x20, 0x12, 0},
        {0xe8, 0x29, 0x21, 0x23, 0}, {0xe8, 0xbf, 0xe4, 0xf6, 0xff},
    };
    constexpr DWORD addresses[]{0x5dd4b7, 0x5dd561, 0x5dd802, 0x5dd81c};
    for (size_t i = 0; i < std::size(addresses); ++i)
        std::memcpy(Address(addresses[i]), calls[i], sizeof(calls[i]));
    reelWeaponsInstalled = false;
}
}

int main()
{
    image = static_cast<BYTE*>(VirtualAlloc(nullptr, kImageSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!image)
        return 1;
    auto** slot = reinterpret_cast<void**>(Address(kReelUpdateSlot));

    ResetSelector();
    *Address(0x5dd81c) = 0x90;
    if (InstallReelWeapons() || reelWeaponsInstalled || *Address(0x5dd4b8) != 0xc4 ||
        *slot != Address(kReelUpdate))
        return 2;

    ResetSelector();
    *slot = image;
    if (InstallReelWeapons() || reelWeaponsInstalled || *Address(0x5dd4b8) != 0xc4 || *slot != image)
        return 3;

    ResetSelector();
    if (!InstallReelWeapons() || !reelWeaponsInstalled || *slot != reinterpret_cast<void*>(&UpdateReel))
        return 4;

    VirtualFree(image, 0, MEM_RELEASE);
    return 0;
}
