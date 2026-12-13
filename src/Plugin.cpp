#include "PlayerLookup.h"
#include "WireList.h"

#include <Windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace
{
constexpr std::uint32_t kPreferredBase = 0x400000;
constexpr DWORD kTimestamp = 0x4c1b5791;
constexpr DWORD kImageSize = 0x10d2000;
constexpr std::uint32_t kPlayerManager = 0x118fb24;
constexpr std::uint32_t kCharacterVtable = 0xeb881c;
constexpr std::uint32_t kDeviceVtable = 0xeba968;
constexpr std::uint32_t kWireVtable = 0xeba9c8;
constexpr std::uint32_t kHasPair = 0x5e0cb0;
constexpr std::uint32_t kReleasePairs = 0x570730;
constexpr std::uint32_t kFindGrappleTarget = 0x76f1d0;
constexpr std::uint32_t kClearGrappleTarget = 0x84cbb0;
constexpr std::uint32_t kSendAction = 0x73f7f0;
constexpr std::uint32_t kAppendSite = 0x538cfd;
constexpr BYTE kAppendBytes[]{0x89, 0x5f, 0x04, 0x8b, 0x53, 0x04, 0x89, 0x1a};

using HasPair = bool(__thiscall*)(void*);
using ReleasePairs = void(__thiscall*)(void*);
using ChangeGrappleTarget = void(__thiscall*)(void*);
using SendAction = bool(__thiscall*)(void*, const void*, unsigned);

BYTE* image;
HANDLE logFile = INVALID_HANDLE_VALUE;
bool loggingEnabled = true;
volatile LONG initialized;
volatile LONG observed;

enum Trace : LONG
{
    AimCheck = 1 << 0,
    CanFireCheck = 1 << 1,
    Fire = 1 << 2,
    Impact = 1 << 3,
    DualHook = 1 << 4,
    WireAppend = 1 << 5,
    UnreadablePlayer = 1 << 6
};

BYTE* Address(std::uint32_t virtualAddress)
{
    return image + (virtualAddress - kPreferredBase);
}

using jc2::Field;

void Log(const char* message)
{
    if (!loggingEnabled)
        return;
    if (logFile == INVALID_HANDLE_VALUE)
    {
        OutputDebugStringA(message);
        return;
    }
    SYSTEMTIME time;
    GetLocalTime(&time);
    char line[256];
    const int length = std::snprintf(line, sizeof(line), "[%02u:%02u:%02u.%03u] %s",
                                     unsigned(time.wHour), unsigned(time.wMinute),
                                     unsigned(time.wSecond), unsigned(time.wMilliseconds), message);
    if (length > 0 && length < static_cast<int>(sizeof(line)))
    {
        DWORD written;
        WriteFile(logFile, line, static_cast<DWORD>(length), &written, nullptr);
    }
}

void LoadSettings()
{
    wchar_t path[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (length == 0 || length >= ARRAYSIZE(path))
        return;
    auto* filename = std::wcsrchr(path, L'\\');
    if (!filename)
        return;
    ++filename;
    const size_t capacity = ARRAYSIZE(path) - (filename - path);
    if (wcscpy_s(filename, capacity, L"JC2IndependentTether.ini") != 0)
        return;
    loggingEnabled = GetPrivateProfileIntW(L"Tether", L"Logging", 1, path) != 0;
    if (loggingEnabled && wcscpy_s(filename, capacity, L"JC2IndependentTether.log") == 0)
    {
        logFile = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    }
}

void LogOnce(Trace trace, const char* message)
{
    if (loggingEnabled && !(InterlockedOr(&observed, trace) & trace))
        Log(message);
}

jc2::Player LocalPlayer()
{
    const auto player = jc2::FindPlayer(Address(kPlayerManager), Address(kCharacterVtable),
                                        Address(kDeviceVtable));
    if (player.unreadable)
        LogOnce(UnreadablePlayer, "Player state was unreadable. Using native grapple behavior.\r\n");
    return player;
}

bool IsPlayerDevice(const void* device)
{
    return device && device == LocalPlayer().device;
}

bool __fastcall HasPairForAim(void* device, void*)
{
    LogOnce(AimCheck, "Entered the grapple aim check.\r\n");
    return reinterpret_cast<HasPair>(Address(kHasPair))(device) && !IsPlayerDevice(device);
}

bool __fastcall HasPairForCanFire(void* device, void*)
{
    LogOnce(CanFireCheck, "Entered the grapple availability check.\r\n");
    return reinterpret_cast<HasPair>(Address(kHasPair))(device) && !IsPlayerDevice(device);
}

bool __fastcall HasPairOnPress(void* device, void*)
{
    LogOnce(Fire, "Entered the grapple press hook.\r\n");
    const bool hasPair = reinterpret_cast<HasPair>(Address(kHasPair))(device);
    if (!IsPlayerDevice(device))
        return hasPair;

    Log(hasPair ? "Grapple pressed with a live tether. Bypassed tether release.\r\n"
                : "Grapple pressed with no live tether.\r\n");
    return false;
}

void __fastcall ReleasePairsOnImpact(void* device, void*)
{
    LogOnce(Impact, "Entered the hook impact release check.\r\n");
    if (!IsPlayerDevice(device))
    {
        reinterpret_cast<ReleasePairs>(Address(kReleasePairs))(device);
        return;
    }

    if (loggingEnabled && reinterpret_cast<HasPair>(Address(kHasPair))(device))
        Log("Preserved the live tether during hook impact.\r\n");
}

bool __fastcall DispatchDualHook(void* character, void*, const void* action, unsigned layer)
{
    LogOnce(DualHook, "Entered the Dual-Hook release hook.\r\n");
    const auto sendAction = reinterpret_cast<SendAction>(Address(kSendAction));
    const auto player = LocalPlayer();
    if (character == player.character && player.device)
    {
        // Resolve the second target before entering the dual-hook action.
        auto* device = player.device;
        const bool hadTarget = Field<const void*>(device, 0x214) != nullptr;
        reinterpret_cast<ChangeGrappleTarget>(Address(kFindGrappleTarget))(device);
        if (!Field<const void*>(device, 0x214))
        {
            Log("Released grapple with no second target.\r\n");
            return false;
        }
        const bool dispatched = sendAction(character, action, layer);
        if (!dispatched && !hadTarget)
            reinterpret_cast<ChangeGrappleTarget>(Address(kClearGrappleTarget))(device);
        Log(dispatched ? "Released grapple at a second target.\r\n"
                       : "Released grapple, but the game rejected Dual-Hook.\r\n");
        return dispatched;
    }
    return sendAction(character, action, layer);
}

void __cdecl FinishWire(void* device, unsigned accepted)
{
    LogOnce(WireAppend, "Entered the native wire insertion hook.\r\n");
    if (!IsPlayerDevice(device))
        return;

    const unsigned livePairs = jc2::FinishAttachment(Field<jc2::WireNode*>(device, 0x120),
                                                     Field<unsigned>(device, 0x124),
                                                     Address(kWireVtable), accepted != 0);
    if (livePairs > 1)
        Log("Replaced the previous tether.\r\n");
    else if (livePairs == 1)
        Log("Completed a tether.\r\n");
    else
        Log("The hook impact did not complete a tether.\r\n");
}

void __declspec(naked) AppendWireHook()
{
    // The native branch after the list splice consumes the attachment check in ZF.
    __asm
    {
        mov [edi + 4], ebx
        mov edx, [ebx + 4]
        mov [edx], ebx
        pushfd
        pushad
        setnz al
        movzx eax, al
        mov ebx, esp
        sub esp, 527
        and esp, -16
        fxsave [esp]
        push eax
        push esi
        call FinishWire
        add esp, 8
        fxrstor [esp]
        mov esp, ebx
        popad
        popfd
        ret
    }
}

struct Patch
{
    std::uint32_t site;
    std::uint32_t original;
    std::uintptr_t replacement;
};

const Patch patches[]{
    {0x66077a, kHasPair, reinterpret_cast<std::uintptr_t>(&HasPairForCanFire)},
    {0x764cf9, kHasPair, reinterpret_cast<std::uintptr_t>(&HasPairForAim)},
    {0x79dd5a, kHasPair, reinterpret_cast<std::uintptr_t>(&HasPairOnPress)},
    {0x53999c, kReleasePairs, reinterpret_cast<std::uintptr_t>(&ReleasePairsOnImpact)},
    {0x61dfe8, kSendAction, reinterpret_cast<std::uintptr_t>(&DispatchDualHook)},
    {kAppendSite, 0, reinterpret_cast<std::uintptr_t>(&AppendWireHook)},
};

SIZE_T PatchSize(const Patch& patch)
{
    return patch.original ? 5 : sizeof(kAppendBytes);
}

bool SupportedImage()
{
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < static_cast<LONG>(sizeof(*dos)) ||
        dos->e_lfanew > 0x1000 - static_cast<LONG>(sizeof(IMAGE_NT_HEADERS32)))
        return false;

    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(image + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC ||
        nt->FileHeader.TimeDateStamp != kTimestamp || nt->OptionalHeader.SizeOfImage != kImageSize)
        return false;

    for (const auto& patch : patches)
    {
        const auto* call = Address(patch.site);
        if (!patch.original)
        {
            if (std::memcmp(call, kAppendBytes, sizeof(kAppendBytes)) != 0)
                return false;
            continue;
        }
        std::uint32_t displacement;
        std::memcpy(&displacement, call + 1, sizeof(displacement));
        if (*call != 0xe8 || patch.site + 5 + displacement != patch.original)
            return false;
    }
    return true;
}

bool Install()
{
    DWORD protections[ARRAYSIZE(patches)];
    unsigned unlocked = 0;
    for (const auto& patch : patches)
    {
        if (!VirtualProtect(Address(patch.site), PatchSize(patch), PAGE_EXECUTE_READWRITE,
                            &protections[unlocked]))
            break;
        ++unlocked;
    }

    const bool ready = unlocked == ARRAYSIZE(patches);
    if (ready)
    {
        for (const auto& patch : patches)
        {
            auto* call = Address(patch.site);
            const auto displacement = static_cast<std::uint32_t>(
                patch.replacement - reinterpret_cast<std::uintptr_t>(call + 5));
            if (!patch.original)
            {
                *call = 0xe8;
                std::memset(call + 5, 0x90, sizeof(kAppendBytes) - 5);
            }
            std::memcpy(call + 1, &displacement, sizeof(displacement));
            FlushInstructionCache(GetCurrentProcess(), call, PatchSize(patch));
        }
    }
    while (unlocked > 0)
    {
        --unlocked;
        DWORD ignored;
        const auto& patch = patches[unlocked];
        VirtualProtect(Address(patch.site), PatchSize(patch), protections[unlocked], &ignored);
    }
    return ready;
}
}

extern "C" __declspec(dllexport) void __cdecl InitializeASI()
{
    if (InterlockedExchange(&initialized, 1) != 0)
        return;

    LoadSettings();
    image = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    if (!image || !SupportedImage())
    {
        Log("Independent Tether: unsupported executable or overlapping patch.\r\n");
        return;
    }

    Log(Install() ? "Independent Tether 0.1.2 preview: hooks installed.\r\n"
                  : "Independent Tether: could not change code protection.\r\n");
}
