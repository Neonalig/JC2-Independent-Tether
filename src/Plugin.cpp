#include "PlayerLookup.h"
#include "WireList.h"

#include <Windows.h>

#include <cstdint>
#include <cstdio>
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
constexpr std::uint32_t kAim = 0x5df870;
constexpr std::uint32_t kCanFire = 0x660720;
constexpr std::uint32_t kFire = 0x79dcb0;
constexpr std::uint32_t kImpact = 0x63f150;

using NativeAim = void(__thiscall*)(void*);
using NativeCanFire = bool(__thiscall*)(void*, const void*);
using NativeFire = void(__thiscall*)(void*, const void*);
using NativeImpact = void(__thiscall*)(void*, void*, void*, void*);

BYTE* image;
HANDLE logFile = INVALID_HANDLE_VALUE;
bool loggingEnabled = true;
volatile LONG initialized;
volatile LONG observed;
volatile LONG gameplayInstall;
volatile LONG gameThread;
thread_local bool scoped;

enum Trace : LONG
{
    UnreadablePlayer = 1 << 0,
    OffThread = 1 << 1,
    LocalImpact = 1 << 2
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

struct Callback
{
    std::uint32_t slot;
    std::uint32_t original;
    void* replacement;
};

bool InstallCallbacks(const Callback* callbacks, std::size_t count)
{
    constexpr std::size_t kMaxCallbacks = 4;
    DWORD protections[kMaxCallbacks]{};
    if (count > kMaxCallbacks)
        return false;

    std::size_t opened = 0;
    for (; opened < count; ++opened)
    {
        const auto& entry = callbacks[opened];
        auto* slot = Address(entry.slot);
        MEMORY_BASIC_INFORMATION region{};
        if (Field<const void*>(slot) != Address(entry.original) ||
            !VirtualQuery(slot, &region, sizeof(region)) ||
            region.AllocationBase != image || region.Type != MEM_IMAGE ||
            (region.Protect != PAGE_READONLY && region.Protect != PAGE_READWRITE) ||
            !VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &protections[opened]))
            break;
    }

    std::size_t installed = 0;
    if (opened == count)
    {
        for (; installed < count; ++installed)
        {
            const auto& entry = callbacks[installed];
            auto* slot = reinterpret_cast<void* volatile*>(Address(entry.slot));
            if (InterlockedCompareExchangePointer(slot, entry.replacement, Address(entry.original)) !=
                Address(entry.original))
                break;
        }
    }

    const bool ready = installed == count;
    if (!ready)
    {
        while (installed > 0)
        {
            const auto& entry = callbacks[--installed];
            auto* slot = reinterpret_cast<void* volatile*>(Address(entry.slot));
            InterlockedCompareExchangePointer(slot, Address(entry.original), entry.replacement);
        }
    }

    while (opened > 0)
    {
        --opened;
        DWORD ignored;
        VirtualProtect(Address(callbacks[opened].slot), sizeof(void*), protections[opened], &ignored);
    }
    return ready;
}

enum class ScopeKind { Aim, Availability, Fire, Impact };

jc2::WireList ReadWireList(const void* device)
{
    __try
    {
        return {Field<jc2::WireNode*>(device, 0x120), Field<unsigned>(device, 0x124)};
    }
    __except (jc2::AccessFault(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return {};
    }
}

class WireScope
{
public:
    WireScope(const jc2::Player& player, const void* owner, ScopeKind kind)
    {
        if (!player.device || player.character != owner || scoped)
            return;
        if (GetCurrentThreadId() != static_cast<DWORD>(InterlockedCompareExchange(&gameThread, 0, 0)))
        {
            LogOnce(OffThread, "Grapple callback ran outside the player controller thread. Using native behavior.\r\n");
            return;
        }

        scoped = true;
        device = player.device;
        saved = jc2::PausePair(ReadWireList(device), Address(kWireVtable));
        if (kind == ScopeKind::Fire)
        {
            Log(saved.wire ? "Grapple pressed with a live tether.\r\n"
                           : "Grapple pressed with no live tether.\r\n");
        }
        else if (kind == ScopeKind::Impact)
        {
            impact = true;
            LogOnce(LocalImpact, "Entered the local player's grapple impact callback.\r\n");
        }
    }

    ~WireScope()
    {
        if (!device)
            return;

        if (saved.wire)
        {
            const auto player = LocalPlayer();
            const auto result = player.device == device
                ? jc2::ResumePair(ReadWireList(device), saved, Address(kWireVtable))
                : jc2::ResumeResult::Changed;
            if (result == jc2::ResumeResult::Replaced)
                Log("Replaced the previous tether.\r\n");
            else if (result == jc2::ResumeResult::Preserved && impact)
                Log("Preserved the live tether through grapple impact.\r\n");
            else if (result == jc2::ResumeResult::Changed)
                Log("The native wire changed before it could be restored.\r\n");
        }
        scoped = false;
    }

    WireScope(const WireScope&) = delete;
    WireScope& operator=(const WireScope&) = delete;

private:
    void* device{};
    jc2::PausedWire saved{};
    bool impact{};
};

const void* CharacterFromInterface(const void* interface)
{
    return interface ? static_cast<const BYTE*>(interface) - 0xf0 : nullptr;
}

bool __fastcall CanFire(void* action, void*, const void* characterInterface)
{
    const WireScope scope(LocalPlayer(), CharacterFromInterface(characterInterface), ScopeKind::Availability);
    return reinterpret_cast<NativeCanFire>(Address(kCanFire))(action, characterInterface);
}

void __fastcall Fire(void* action, void*, const void* characterReference)
{
    const WireScope scope(LocalPlayer(), CharacterFromInterface(Field<const void*>(characterReference)),
                          ScopeKind::Fire);
    reinterpret_cast<NativeFire>(Address(kFire))(action, characterReference);
}

void __fastcall Impact(void* hook, void*, void* hit, void* object, void* contact)
{
    const WireScope scope(LocalPlayer(), Field<const void*>(hook, 0xe4), ScopeKind::Impact);
    reinterpret_cast<NativeImpact>(Address(kImpact))(hook, hit, object, contact);
}

void __fastcall UpdateAim(void* controller, void*)
{
    const auto nativeAim = reinterpret_cast<NativeAim>(Address(kAim));
    const auto player = LocalPlayer();
    const auto* owner = Field<const void*>(controller, 0x40);
    if (player.device && owner == player.character &&
        InterlockedCompareExchange(&gameplayInstall, 1, 0) == 0)
    {
        InterlockedExchange(&gameThread, static_cast<LONG>(GetCurrentThreadId()));
        const Callback callbacks[]{
            {0xec3ae4, kCanFire, reinterpret_cast<void*>(&CanFire)},
            {0xec3aec, kFire, reinterpret_cast<void*>(&Fire)},
            {0xeba87c, kImpact, reinterpret_cast<void*>(&Impact)},
        };
        const bool ready = InstallCallbacks(callbacks, ARRAYSIZE(callbacks));
        InterlockedExchange(&gameplayInstall, ready ? 2 : -1);
        Log(ready ? "Gameplay callbacks attached on the player controller thread.\r\n"
                  : "Gameplay callback slots are unavailable. Using native grapple behavior.\r\n");
    }

    if (InterlockedCompareExchange(&gameplayInstall, 0, 0) != 2)
    {
        nativeAim(controller);
        return;
    }
    const WireScope scope(player, owner, ScopeKind::Aim);
    nativeAim(controller);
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

    return true;
}

DWORD WINAPI WaitForPlayer(void*)
{
    void* previousDevice = nullptr;
    for (;;)
    {
        const auto player = LocalPlayer();
        if (player.device && player.device == previousDevice)
            break;
        previousDevice = player.device;
        Sleep(50);
    }

    const Callback aim{0xe4cd68, kAim, reinterpret_cast<void*>(&UpdateAim)};
    Log(InstallCallbacks(&aim, 1)
        ? "Live player found. Waiting for the native player controller update.\r\n"
        : "Independent Tether: player controller callback slot is unavailable.\r\n");
    return 0;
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

    Log("Independent Tether 0.1.3 preview: waiting for a live player controller.\r\n");
    const HANDLE worker = CreateThread(nullptr, 0, WaitForPlayer, nullptr, 0, nullptr);
    if (worker)
        CloseHandle(worker);
    else
        Log("Independent Tether: could not start the player readiness check.\r\n");
}
