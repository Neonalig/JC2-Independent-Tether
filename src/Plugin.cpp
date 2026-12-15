#include "PlayerLookup.h"
#include "Retraction.h"
#include "RetractionAudio.h"
#include "WireList.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <cstring>
#include <iterator>
#include <limits>

namespace
{
constexpr std::uint32_t kPreferredBase = 0x400000;
constexpr DWORD kTimestamp = 0x4c1b5791;
constexpr DWORD kImageSize = 0x10d2000;
constexpr std::uint32_t kPlayerManager = 0x118fb24;
constexpr std::uint32_t kHudManager = 0x118fc20;
constexpr std::uint32_t kInputDevices = 0x1196074;
constexpr std::uint32_t kCharacterVtable = 0xeb881c;
constexpr std::uint32_t kDeviceVtable = 0xeba968;
constexpr std::uint32_t kWireVtable = 0xeba9c8;
constexpr std::uint32_t kAim = 0x5df870;
constexpr std::uint32_t kCanFire = 0x660720;
constexpr std::uint32_t kFire = 0x79dcb0;
constexpr std::uint32_t kImpact = 0x63f150;
constexpr unsigned kRetractTetherAction = 0x4f;
constexpr unsigned kReleaseTetherAction = 0x50;
constexpr unsigned kCrouchAction = 0x24;
constexpr unsigned kLeftControlKey = 53;
constexpr char kCancelReelPrompt[] = "Cancel Reel";
constexpr std::uint32_t kReelStates[]{
    0x1196a5c, // S_REEL_START
    0x11967c4, // S_REEL_FLIGHT
    0x1196660, // S_REEL_TO_SO
    0x1196f38, // S_STUNT_REEL_FLIGHT
    0x1196a68, // S_LADDER_REEL_TO_LADDER
};

using NativeAim = void(__thiscall*)(void*);
using NativeCanFire = bool(__thiscall*)(void*, const void*);
using NativeFire = void(__thiscall*)(void*, const void*);
using NativeImpact = void(__thiscall*)(void*, void*, void*, void*);
using NativeWorldImpact = void(__thiscall*)(void*, void*);
using NativeUpdateFire = bool(__thiscall*)(void*, const void*, void*, float);
using NativeEvent = bool(__thiscall*)(void*, const void*);
using NativeInput = const void*(__thiscall*)(void*, unsigned);
using CharacterEvent = bool(__thiscall*)(const void*, const void*, unsigned);
using NativeAnimationEvent = void(__thiscall*)(void*, const void*, const void*);
using ReleaseWire = void(__thiscall*)(void*);
using KeepPivot = bool(__cdecl*)(const void*, const void*, const void*);

BYTE* image;
HANDLE logFile = INVALID_HANDLE_VALUE;
bool loggingEnabled = false;
bool retractionEnabled = true;
bool cancelReelEnabled = true;
bool initialTug = true;
bool cancelReelPressed;
bool leftControlHeld;
unsigned cancelReelKey = UINT_MAX;
float retractSpeed = 12.0f;
float retractStrength = 1.0f;
volatile LONG initialized;
volatile LONG observed;
volatile LONG gameplayInstall;
volatile LONG timingInstall;
volatile LONG gameThread;
SRWLOCK wireLock = SRWLOCK_INIT;
thread_local bool scoped;
void* nextAim;
void* nextCanFire;
void* nextFire;
void* nextImpact;
void* nextWorldImpact;
void* nextFireUpdate;
void* nextUpperBodyEvent;
void* nextMovementEvent;
void* nextAnimationEvent;
void* nextWireTick;
std::atomic<bool> releaseLogicReady{false};
std::atomic<void*> grappleAction{nullptr};
std::atomic<void*> wallShotAction{nullptr};
std::atomic<const void*> grappleOwner{nullptr};
std::atomic<DWORD> grapplePressedAt{0};
std::atomic<bool> releasedBeforeContact{false};
std::atomic<const void*> deferredWire{nullptr};
std::atomic<const void*> replayWire{nullptr};
std::atomic<const void*> dualShotWire{nullptr};
std::atomic<DWORD> wallReelStarted{0};
std::atomic<void*> pendingRelease{nullptr};
std::atomic<bool> localImpactRunning{false};
thread_local void* grappleImpactDevice;
thread_local const void* landedWire;
thread_local bool checkingDualEvent;
thread_local const void* wallShotOwner;
thread_local const void* pivotReleaseOwner;

enum FireMode : unsigned
{
    GroundFlight = 3,
    FireUpperBody = 4,
    FireFromWall = 5,
    WallFlight = 6,
    Attached = 8,
    AimSecond = 9,
    HoldFirst = 10
};

enum Trace : LONG
{
    UnreadablePlayer = 1 << 0,
    LocalAvailability = 1 << 1,
    LocalFire = 1 << 2,
    LocalImpact = 1 << 3,
    Overlap = 1 << 4,
    WaitingForLayers = 1 << 5,
    MissingGrappleAudio = 1 << 6,
    InvalidAnchor = 1 << 7,
    ReleaseInteraction = 1 << 8,
    RetractInteraction = 1 << 9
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

float ReadTetherFloat(const wchar_t* path, const wchar_t* key, float fallback, float low, float high)
{
    wchar_t value[48]{};
    const auto length = GetPrivateProfileStringW(L"Tether", key, L"", value, ARRAYSIZE(value), path);
    if (!length || length >= ARRAYSIZE(value) - 1)
        return fallback;
    wchar_t* end{};
    const float number = std::wcstof(value, &end);
    if (end == value)
        return fallback;
    while (*end == L' ' || *end == L'\t')
        ++end;
    return !*end && std::isfinite(number) ? std::clamp(number, low, high) : fallback;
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
    retractionEnabled = GetPrivateProfileIntW(L"Tether", L"Retraction", 1, path) != 0;
    cancelReelEnabled = GetPrivateProfileIntW(L"Tether", L"CancelReel", 1, path) != 0;
    initialTug = GetPrivateProfileIntW(L"Tether", L"InitialTug", 1, path) != 0;
    retractSpeed = ReadTetherFloat(path, L"RetractionSpeed", 12.0f, 0.25f, 40.0f);
    retractStrength = ReadTetherFloat(path, L"RetractionStrength", 1.0f, 0.1f, 4.0f);
    loggingEnabled = GetPrivateProfileIntW(L"Tether", L"Logging", 0, path) != 0;
    if (loggingEnabled && wcscpy_s(filename, capacity, L"JC2IndependentTether.log") == 0)
    {
        logFile = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    }
}

bool RedirectCall(std::uint32_t site, std::uint32_t original, const void* replacement)
{
    auto* instruction = Address(site);
    const auto operand = reinterpret_cast<std::uintptr_t>(instruction + 1);
    const LONG expected = static_cast<LONG>(original - (site + 5));
    if (operand % alignof(LONG) || *instruction != 0xe8 || Field<LONG>(instruction, 1) != expected)
        return false;
    DWORD previous{};
    if (!VirtualProtect(instruction, 5, PAGE_EXECUTE_READWRITE, &previous))
        return false;
    const LONG displacement = static_cast<LONG>(reinterpret_cast<std::uintptr_t>(replacement) -
                                                reinterpret_cast<std::uintptr_t>(instruction + 5));
    const bool installed = InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(operand),
                                                      displacement, expected) == expected;
    if (installed)
        FlushInstructionCache(GetCurrentProcess(), instruction, 5);
    DWORD ignored{};
    VirtualProtect(instruction, 5, previous, &ignored);
    return installed;
}

struct KeyBinding
{
    unsigned action;
    unsigned key;
};

int BindingCount(const KeyBinding* begin, const KeyBinding* end)
{
    const auto first = reinterpret_cast<std::uintptr_t>(begin);
    const auto last = reinterpret_cast<std::uintptr_t>(end);
    if (!first || first % alignof(KeyBinding) || first >= last || (last - first) % sizeof(KeyBinding) ||
        last - first > 1024 * sizeof(KeyBinding))
        return 0;
    return static_cast<int>((last - first) / sizeof(KeyBinding));
}

bool AddTetherBinding(void* bindings, KeyBinding fallback, const char* occupied)
{
    const auto* begin = Field<const KeyBinding*>(bindings, 4);
    const auto* end = Field<const KeyBinding*>(bindings, 8);
    const int count = BindingCount(begin, end);
    if (!count || count == 1024)
        return false;

    bool keyUsed = false;
    for (auto* binding = begin; binding != end; ++binding)
    {
        if (binding->action == fallback.action)
            return false;
        keyUsed |= binding->key == fallback.key;
    }
    if (keyUsed)
    {
        Log(occupied);
        return false;
    }

    using Append = void(__thiscall*)(void*, const KeyBinding*);
    reinterpret_cast<Append>(Address(0x982820))(bindings, &fallback);
    return BindingCount(Field<const KeyBinding*>(bindings, 4), Field<const KeyBinding*>(bindings, 8)) == count + 1;
}

void SeedTetherBindings()
{
    auto* devices = Field<BYTE*>(Address(kInputDevices));
    if (!devices)
        return;
    auto* bindings = devices + 0x168;
    const int count = BindingCount(Field<const KeyBinding*>(bindings, 4), Field<const KeyBinding*>(bindings, 8));
    if (!count || count == 1024)
        return;

    static volatile LONG considered;
    if (InterlockedExchange(&considered, 1))
        return;

    const bool releaseAdded = AddTetherBinding(bindings, {kReleaseTetherAction, 'V' - 'A'},
        "V is already bound in this profile. Use Asset Composition to bind Release Tether.\r\n");
    const bool retractAdded = retractionEnabled && AddTetherBinding(bindings, {kRetractTetherAction, 'B' - 'A'},
        "B is already bound in this profile. Use Asset Composition to bind Retract Tether.\r\n");
    if (!releaseAdded && !retractAdded)
        return;

    using Sort = void(__cdecl*)(const KeyBinding*, const KeyBinding*, int);
    const auto* begin = Field<const KeyBinding*>(bindings, 4);
    const auto* end = Field<const KeyBinding*>(bindings, 8);
    reinterpret_cast<Sort>(Address(0x548e60))(begin, end, BindingCount(begin, end));
    if (auto* events = Field<void*>(Address(0x118fb78)))
    {
        using Send = void(__thiscall*)(void*, const void*, const void*);
        reinterpret_cast<Send>(Address(0x976f60))(events, Address(0xe43864), Address(0xe4409c));
    }
    if (releaseAdded)
        Log("Added the default V binding for Release Tether to this session.\r\n");
    if (retractAdded)
        Log("Added the default B binding for Retract Tether to this session.\r\n");
}

const char* HudLabel(const BYTE* label, unsigned& length)
{
    length = Field<unsigned>(label, 0x14);
    const auto capacity = Field<unsigned>(label, 0x18);
    if (!length || capacity < 15 || length > capacity)
        return nullptr;
    return capacity == 15 ? reinterpret_cast<const char*>(label + 4) : Field<const char*>(label, 4);
}

bool HudUsesKey(const BYTE* buttons, unsigned key, const char* ignore = nullptr)
{
    // The HUD draws the published buffer while gameplay fills the other buffer.
    for (unsigned slot = 0; slot < 6; ++slot)
    {
        for (unsigned buffer = 0; buffer < 2; ++buffer)
        {
            if (Field<unsigned>(buttons, 0x10 + slot * 8 + buffer * 4) != key)
                continue;
            const auto* label = buttons + 0x70 + slot * 0x38 + buffer * 0x1c;
            unsigned length;
            const auto* text = HudLabel(label, length);
            if (text && !(length == 2 && std::memcmp(text, "-1", 2) == 0) &&
                !(ignore && length == std::strlen(ignore) && std::memcmp(text, ignore, length) == 0))
                return true;
        }
    }
    return false;
}

bool InteractionUsesTetherKey(unsigned action)
{
    __try
    {
        const auto* devices = Field<const BYTE*>(Address(kInputDevices));
        const auto* hud = Field<const BYTE*>(Address(kHudManager));
        if (!devices || !hud)
            return false;

        const auto* begin = Field<const KeyBinding*>(devices, 0x16c);
        const auto* end = Field<const KeyBinding*>(devices, 0x170);
        const auto count = BindingCount(begin, end);
        for (int index = 0; index < count; ++index)
        {
            const auto& binding = begin[index];
            if (binding.action == action && binding.key != UINT_MAX && HudUsesKey(hud + 0x1c0, binding.key))
                return true;
        }
        return false;
    }
    __except (jc2::AccessFault(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return false;
    }
}

const char* __fastcall TetherKeyLabel(void* ui, void*, const char* action)
{
    if (action && (std::strcmp(action, "DEC_GRAPPLE_DISTANCE") == 0 || std::strcmp(action, "DETACH_GRAPPLE") == 0))
        SeedTetherBindings();
    using GetKeyLabel = const char*(__thiscall*)(void*, const char*);
    return reinterpret_cast<GetKeyLabel>(Address(0x621080))(ui, action);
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
    const char* name;
    std::uint32_t slot;
    std::uint32_t original;
    void* replacement;
    void** next;
};

bool IsConfiguratorCallback(const void* target)
{
    MEMORY_BASIC_INFORMATION code{};
    const auto configurator = GetModuleHandleW(L"JC2AdvancedConfiguratorCore.dll");
    if (!target || !configurator || !VirtualQuery(target, &code, sizeof(code)) ||
        code.AllocationBase != configurator || code.State != MEM_COMMIT)
        return false;

    return code.Protect == PAGE_EXECUTE || code.Protect == PAGE_EXECUTE_READ ||
           code.Protect == PAGE_EXECUTE_READWRITE || code.Protect == PAGE_EXECUTE_WRITECOPY;
}

void LogCallback(const Callback& entry, const char* message, const void* target, DWORD detail)
{
    char line[160];
    std::snprintf(line, sizeof(line), "%s callback at %08lX: %s (target %p, detail %lu).\r\n",
                  entry.name, static_cast<unsigned long>(entry.slot), message, target, detail);
    Log(line);
}

template <std::size_t Capacity>
bool InstallCallbacks(const Callback (&callbacks)[Capacity], std::size_t count = Capacity)
{
    DWORD protections[Capacity]{};

    std::size_t opened = 0;
    for (; opened < count; ++opened)
    {
        const auto& entry = callbacks[opened];
        auto* slot = Address(entry.slot);
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(slot, &region, sizeof(region)) || region.AllocationBase != image ||
            region.Type != MEM_IMAGE || region.State != MEM_COMMIT ||
            (region.Protect != PAGE_READONLY && region.Protect != PAGE_READWRITE &&
             region.Protect != PAGE_WRITECOPY))
        {
            LogCallback(entry, "expected a non-executable image page", nullptr, region.Protect);
            break;
        }

        auto* target = Field<void*>(slot);
        if (target != Address(entry.original) && !IsConfiguratorCallback(target))
        {
            LogCallback(entry, "unrecognized callback", target, 0);
            break;
        }
        if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &protections[opened]))
        {
            LogCallback(entry, "could not open slot for writing", target, GetLastError());
            break;
        }
        *entry.next = target;
    }

    std::size_t installed = 0;
    if (opened == count)
    {
        for (; installed < count; ++installed)
        {
            const auto& entry = callbacks[installed];
            auto* slot = reinterpret_cast<void* volatile*>(Address(entry.slot));
            auto* previous = InterlockedCompareExchangePointer(slot, entry.replacement, *entry.next);
            if (previous != *entry.next)
            {
                LogCallback(entry, "slot changed during installation", previous, 0);
                break;
            }
        }
    }

    const bool ready = installed == count;
    if (!ready)
    {
        while (installed > 0)
        {
            const auto& entry = callbacks[--installed];
            auto* slot = reinterpret_cast<void* volatile*>(Address(entry.slot));
            InterlockedCompareExchangePointer(slot, *entry.next, entry.replacement);
        }
    }

    while (opened > 0)
    {
        --opened;
        DWORD ignored;
        VirtualProtect(Address(callbacks[opened].slot), sizeof(void*), protections[opened], &ignored);
    }
    if (ready)
    {
        for (std::size_t index = 0; index < count; ++index)
        {
            const auto& entry = callbacks[index];
            if (*entry.next != Address(entry.original))
                LogCallback(entry, "chained Advanced Configurator", *entry.next, 0);
        }
    }
    return ready;
}

enum class ScopeKind { Aim, Availability, Fire, Impact };

void TraceCallback(ScopeKind kind)
{
    if (kind == ScopeKind::Aim || !loggingEnabled)
        return;

    const Trace trace = kind == ScopeKind::Fire ? LocalFire :
                        kind == ScopeKind::Impact ? LocalImpact : LocalAvailability;
    if (InterlockedOr(&observed, trace) & trace)
        return;

    const char* name = kind == ScopeKind::Fire ? "Fire" :
                       kind == ScopeKind::Impact ? "Impact" : "Availability";
    char message[128];
    std::snprintf(message, sizeof(message), "%s callback for Rico on thread %lu (controller %lu).\r\n",
                  name, GetCurrentThreadId(),
                  static_cast<DWORD>(InterlockedCompareExchange(&gameThread, 0, 0)));
    Log(message);
}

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

bool IsCompletedPair(jc2::WireList list, const void* wire)
{
    if (!list.sentinel || list.count > jc2::kMaxWireNodes)
        return false;
    __try
    {
        const auto* node = list.sentinel->previous;
        for (unsigned index = 0; node && node != list.sentinel && index < list.count; ++index)
        {
            if (node->wire == wire)
                return node->wire->vtable == Address(kWireVtable) && node->wire->IsLivePair();
            node = node->previous;
        }
    }
    __except (jc2::AccessFault(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
    }
    return false;
}

class WireScope
{
public:
    WireScope(const jc2::Player& player, const void* owner, ScopeKind kind)
    {
        if (!player.device || player.character != owner)
            return;
        TraceCallback(kind);
        if (scoped)
            return;
        if (!TryAcquireSRWLockExclusive(&wireLock))
        {
            LogOnce(Overlap, "Player grapple callbacks overlapped. Keeping the existing wire scope.\r\n");
            return;
        }

        // An impact can arrive while another native callback is waiting for the physics job.
        scoped = true;
        device = player.device;
        saved = jc2::PausePair(ReadWireList(device), Address(kWireVtable));
        if (kind == ScopeKind::Fire)
        {
            Log(saved.wire ? "Grapple pressed with a live tether.\r\n"
                           : "Grapple pressed with no live tether.\r\n");
        }
        if (kind == ScopeKind::Impact)
            impact = true;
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
        ReleaseSRWLockExclusive(&wireLock);
    }

    WireScope(const WireScope&) = delete;
    WireScope& operator=(const WireScope&) = delete;
    bool Acquired() const { return device != nullptr; }

private:
    void* device{};
    jc2::PausedWire saved{};
    bool impact{};
};

const void* CharacterFromInterface(const void* interface)
{
    return interface ? static_cast<const BYTE*>(interface) - 0xf0 : nullptr;
}

unsigned InputPhase(void* input, unsigned action)
{
    const auto* state = input ? reinterpret_cast<NativeInput>(Address(0x984140))(input, action) : nullptr;
    return state ? Field<BYTE>(state, 3) & 7 : 0;
}

const void* ActiveWire(const void* device)
{
    return Field<const void*>(device, 0x128);
}

bool SendCharacterEvent(const void* character, std::uint32_t event, unsigned layer)
{
    return reinterpret_cast<CharacterEvent>(Address(0x73f7f0))(character, Address(event), layer);
}

unsigned MovementState(const void* character)
{
    using StateToken = const unsigned*(__thiscall*)(const void*, unsigned);
    return *reinterpret_cast<StateToken>(Address(0x7f5240))(character, 0);
}

using jc2::Point;

const void* NativeMethod(const void* object, unsigned slot)
{
    if (!object)
        return nullptr;
    const auto* table = Field<const BYTE*>(object);
    MEMORY_BASIC_INFORMATION region{};
    if (!VirtualQuery(table, &region, sizeof(region)) || region.AllocationBase != image ||
        region.State != MEM_COMMIT || region.Protect != PAGE_READONLY)
        return nullptr;
    const auto* method = Field<const void*>(table, slot);
    if (!VirtualQuery(method, &region, sizeof(region)) || region.AllocationBase != image ||
        region.State != MEM_COMMIT || region.Protect != PAGE_EXECUTE_READ)
        return nullptr;
    return method;
}

bool HasPositionSource(const void* endpoint)
{
    __try
    {
        const auto* object = Field<const void*>(endpoint);
        if (object && !NativeMethod(object, 8))
            return false;
        const auto* bodyReference = Field<const void*>(endpoint, 0x24);
        if (bodyReference && Field<LONG>(bodyReference, 4) > 0)
            return NativeMethod(Field<const void*>(endpoint, 0x20), 0x38) != nullptr;
        if (object)
            return true;
        const auto* worldReference = Field<const void*>(endpoint, 0x58);
        return !worldReference || Field<LONG>(worldReference, 4) <= 0 ||
               NativeMethod(Field<const void*>(endpoint, 0x54), 8) != nullptr;
    }
    __except (jc2::AccessFault(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return false;
    }
}

bool ReadEndpointPosition(const void* endpoint, Point& result)
{
    if (HasPositionSource(endpoint))
    {
        constexpr float unset = std::numeric_limits<float>::quiet_NaN();
        result = {unset, unset, unset};
        using Position = Point*(__thiscall*)(const void*, Point*);
        reinterpret_cast<Position>(Address(0x5eb3f0))(endpoint, &result);
        if (std::isfinite(result.x) && std::isfinite(result.y) && std::isfinite(result.z))
            return true;
    }
    LogOnce(InvalidAnchor, "Skipped an optional wire update because its native anchor was invalid.\r\n");
    return false;
}

struct FirstAnchorContact
{
    const void* wire;
    Point position;
    bool world;
};

SRWLOCK firstAnchorContactLock = SRWLOCK_INIT;
FirstAnchorContact firstAnchorContact{};

void SaveFirstAnchorContact(const FirstAnchorContact& contact)
{
    AcquireSRWLockExclusive(&firstAnchorContactLock);
    firstAnchorContact = contact;
    ReleaseSRWLockExclusive(&firstAnchorContactLock);
}

struct PlayerWire
{
    const void* wire{};
    unsigned reelState{};
    float distance{};
};

// Only the player controller thread owns the parked wire.
PlayerWire parkedAnchor{};
void* parkedDevice{};
unsigned lastWallLaunchState{};

struct WirePreview
{
    void* device{};
    const void* wallWire{};
    Point points[2]{};
};

SRWLOCK previewLock = SRWLOCK_INIT;
WirePreview wirePreview{};

void UpdateWirePreview(const jc2::Player& player)
{
    WirePreview next;
    if (parkedAnchor.wire && parkedDevice == player.device && wallShotAction.load())
    {
        const auto* wire = static_cast<const jc2::Wire*>(parkedAnchor.wire);
        if (wire->IsLivePair())
        {
            const auto* endpoints = wire->endpointsBegin;
            if (ReadEndpointPosition(endpoints, next.points[0]) &&
                ReadEndpointPosition(endpoints + jc2::kEndpointSize, next.points[1]))
            {
                next.device = player.device;
                next.wallWire = ActiveWire(player.device);
            }
        }
    }
    AcquireSRWLockExclusive(&previewLock);
    wirePreview = next;
    ReleaseSRWLockExclusive(&previewLock);
}

SRWLOCK retractionLock = SRWLOCK_INIT;
std::atomic<const jc2::Wire*> retractWire{};
const std::byte* retractEndpoints{};
jc2::Retraction retraction;
float retractLimit{};
bool retractionStarted{};
std::atomic<float> retractSound{-1.0f};
std::atomic<bool> retractSnap{false};

float* NativeLengthLimit(void* module)
{
    __try
    {
        const auto* data = Field<const void*>(module, 4);
        if (!data || Field<const void*>(data) != Address(0xfae41c))
            return nullptr;
        const auto* commands = Field<const unsigned*>(data, 0x34);
        auto* parameters = Field<float*>(data, 0x28);
        // CGrapplingConstraintModule builds two pivots, a linear axis, then its length limit.
        if (!commands || !parameters || reinterpret_cast<std::uintptr_t>(parameters) % alignof(LONG) ||
            Field<unsigned>(data, 0x38) < 6 || Field<unsigned>(data, 0x2c) < 4 ||
            commands[0] != 1 || commands[1] != 2 || commands[2] != 5 ||
            commands[3] != 0 || commands[4] != 0x10 || commands[5] != 0)
            return nullptr;
        auto* limit = parameters + 13;
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(limit, &region, sizeof(region)) || region.State != MEM_COMMIT ||
            (region.Protect != PAGE_READWRITE && region.Protect != PAGE_WRITECOPY))
            return nullptr;
        return limit;
    }
    __except (jc2::AccessFault(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return nullptr;
    }
}

void UpdateRetraction(jc2::Wire* wire, float dt)
{
    const auto* first = wire->endpointsBegin;
    if (first != retractEndpoints || !wire->IsLivePair() || !std::isfinite(dt) || !(dt > 0))
        return;
    const auto* second = first + jc2::kEndpointSize;
    Point a{}, b{};
    if (!ReadEndpointPosition(first, a) || !ReadEndpointPosition(second, b))
    {
        retractSound.store(-1.0f);
        return;
    }
    const float x = a.x - b.x;
    const float y = a.y - b.y;
    const float z = a.z - b.z;
    const float distance = std::sqrt(x * x + y * y + z * z);
    if (!std::isfinite(distance))
        return;
    auto* module = Field<void*>(second, 0x28);
    if (!module)
        module = Field<void*>(first, 0x28);
    auto* limit = module ? NativeLengthLimit(module) : nullptr;
    const bool hasConstraint = limit && std::isfinite(*limit) && *limit > 0;
    if (!retractionStarted)
    {
        retraction.Begin(distance);
        retractLimit = hasConstraint ? *limit : distance;
        retractionStarted = true;
        if (loggingEnabled)
        {
            char message[150];
            std::snprintf(message, sizeof(message), "Started retracting the completed tether at %.2f m (constraint limit %.2f m).\r\n",
                          distance, hasConstraint ? *limit : 0);
            Log(message);
        }
    }
    if (hasConstraint)
        retractLimit = std::min(retractLimit, *limit);
    retractLimit = retraction.Shorten(distance, retractLimit, std::min(dt, 0.05f),
                                     hasConstraint, retractSpeed, retractStrength);
    if (hasConstraint && retractLimit < *limit)
    {
        // Stock wire maintenance uses a separate rest length for its vehicle rules.
        LONG bits;
        std::memcpy(&bits, &retractLimit, sizeof(bits));
        InterlockedExchange(reinterpret_cast<volatile LONG*>(limit), bits);
        if (const auto* constraint = Field<const void*>(module))
        {
            using ActivateBody = void(__thiscall*)(void*);
            const auto activate = reinterpret_cast<ActivateBody>(Address(0xb78770));
            if (auto* body = Field<void*>(constraint, 0x14))
                activate(body);
            if (auto* body = Field<void*>(constraint, 0x18))
                activate(body);
        }
    }
    retractSound.store(retraction.Strain());
    if (retraction.ShouldSnap())
    {
        InterlockedExchange(reinterpret_cast<volatile LONG*>(&wire->life), 0);
        retractSnap.store(true);
        retractionStarted = false;
        if (loggingEnabled)
        {
            char message[160];
            std::snprintf(message, sizeof(message), "The tether snapped after %.2f s stalled at %.2f m (solver limit %.2f m).\r\n",
                          retraction.stalled, distance, hasConstraint ? retractLimit : 0);
            Log(message);
        }
    }
}

void LogStockRetractionEnd(const char* observedAt)
{
    if (!loggingEnabled)
        return;
    char message[200];
    std::snprintf(message, sizeof(message),
                  "JC2 ended the tether %s after %.2f s of retraction (closest %.2f m, %.2f s stalled).\r\n",
                  observedAt, retraction.elapsed, retraction.closestDistance, retraction.stalled);
    Log(message);
}

void __fastcall WireTick(void* wire, void*, float dt, void* bounds)
{
    using NativeWireTick = void(__thiscall*)(void*, float, void*);
    auto* tether = static_cast<jc2::Wire*>(wire);
    const bool wasLive = retractionEnabled && tether == retractWire.load() && tether->IsLivePair();
    reinterpret_cast<NativeWireTick>(nextWireTick)(wire, dt, bounds);
    if (retractionEnabled && tether == retractWire.load() && TryAcquireSRWLockExclusive(&retractionLock))
    {
        if (tether == retractWire.load())
        {
            if (wasLive && !tether->IsLivePair() && retractionStarted)
            {
                LogStockRetractionEnd("during the wire update");
                retractionStarted = false;
                retractSound.store(-1.0f);
            }
            else
                UpdateRetraction(tether, dt);
        }
        ReleaseSRWLockExclusive(&retractionLock);
    }
    if (!wallShotAction.load() || !TryAcquireSRWLockShared(&previewLock))
        return;
    auto preview = wirePreview;
    ReleaseSRWLockShared(&previewLock);
    if (wire != preview.wallWire || !preview.device)
        return;

    struct LinePoints
    {
        void* allocator;
        const Point* begin;
        const Point* end;
        const Point* capacity;
    };
    const LinePoints line{nullptr, preview.points, preview.points + 2, preview.points + 2};
    using SubmitLine = void(__thiscall*)(void*, const LinePoints*, const void*);
    reinterpret_cast<SubmitLine>(Address(0x7de2e0))(preview.device, &line, nullptr);
}

PlayerWire ReadPlayerWire(const void* device)
{
    return {ActiveWire(device), Field<unsigned>(device, 0x0c), Field<float>(device, 0x20c)};
}

void SetPlayerWire(void* device, const PlayerWire& wire)
{
    auto* base = static_cast<BYTE*>(device);
    *reinterpret_cast<unsigned*>(base + 0x0c) = wire.reelState;
    *reinterpret_cast<float*>(base + 0x20c) = wire.distance;
    InterlockedExchangePointer(reinterpret_cast<void* volatile*>(base + 0x128), const_cast<void*>(wire.wire));
}

void DestroyParkedAnchor()
{
    if (parkedAnchor.wire)
    {
        using DeleteWire = void(__thiscall*)(const void*, unsigned);
        reinterpret_cast<DeleteWire>(Address(0x56b250))(parkedAnchor.wire, 1);
    }
    parkedAnchor = {};
    parkedDevice = nullptr;
}

bool IsWallGrip(const void* character)
{
    const auto movement = MovementState(character);
    return movement == Field<unsigned>(Address(0x11970bc)) ||
           movement == Field<unsigned>(Address(0x1196e08));
}

bool FlightKeepsPivot(HMODULE module, const char* name, const jc2::Player& player, const void* wire)
{
    const auto query = module ? reinterpret_cast<KeepPivot>(GetProcAddress(module, name)) : nullptr;
    return query && query(player.character, player.device, wire);
}

bool WingsuitKeepsPivot(const jc2::Player& player, const void* wire)
{
    return FlightKeepsPivot(GetModuleHandleW(L"JC2Wingsuit.asi"), "JC2WingsuitKeepsGrapplePivot", player, wire);
}

void __fastcall AnimationEvent(void* observer, void*, const void* event, const void* context)
{
    const auto native = reinterpret_cast<NativeAnimationEvent>(nextAnimationEvent);
    const auto* owner = static_cast<BYTE*>(observer) - 0x38;
    const auto* observerBytes = static_cast<BYTE*>(observer);
    const auto wallAction = wallShotAction.load();
    using SameEvent = bool(__cdecl*)(const void*, const void*);
    if (event && wallAction && owner == grappleOwner.load())
    {
        const auto sameEvent = reinterpret_cast<SameEvent>(Address(0x4e5be0));
        const auto player = LocalPlayer();
        if (player.device && player.character == owner && IsWallGrip(owner))
        {
            if (sameEvent(event, observerBytes + 0x924) && !wallReelStarted.load())
            {
                auto& grip = *reinterpret_cast<void**>(static_cast<BYTE*>(player.device) + 0x210);
                auto& movement = *reinterpret_cast<unsigned*>(static_cast<BYTE*>(observer) + 0xa3c);
                auto* saved = grip;
                const auto movementMode = movement;
                grip = nullptr;
                native(observer, event, context);
                grip = saved;
                movement = movementMode;
                return;
            }
            if (sameEvent(event, observerBytes + 0x928) && grappleAction.load() == wallAction &&
                !deferredWire.load() && GetCurrentThreadId() ==
                    static_cast<DWORD>(InterlockedCompareExchange(&gameThread, 0, 0)))
            {
                auto* device = static_cast<BYTE*>(player.device);
                const auto wall = ReadPlayerWire(device);
                auto& aimTarget = *reinterpret_cast<void**>(device + 0x214);
                auto* savedTarget = aimTarget;
                const auto targetFlags = device[8];
                const auto* previousOwner = wallShotOwner;
                wallShotOwner = owner;
                aimTarget = nullptr;
                SetPlayerWire(device, {});
                native(observer, event, context);
                SetPlayerWire(device, wall);
                aimTarget = savedTarget;
                device[8] = targetFlags;
                wallShotOwner = previousOwner;
                if (Field<const void*>(device, 0x12c))
                    Log("Created the stock flight cable for the wall shot.\r\n");
                return;
            }
        }
    }
    native(observer, event, context);
}

float DistanceSquared(const Point& a, const Point& b)
{
    const float x = a.x - b.x;
    const float y = a.y - b.y;
    const float z = a.z - b.z;
    return x * x + y * y + z * z;
}

const void* LocalAimSensor()
{
    const auto* manager = Field<const void*>(Address(kPlayerManager));
    const auto* entry = manager ? Field<const void*>(manager, 0x3570) : nullptr;
    return entry ? Field<const void*>(entry, 0x184) : nullptr;
}

const char* AnchorKind(const void* object)
{
    if (!object)
        return "world geometry";
    __try
    {
        using ClassToken = const void*(__cdecl*)();
        using IsClass = bool(__thiscall*)(const void*, const void*);
        const auto* component = static_cast<const BYTE*>(object) + 4;
        const auto isClass = reinterpret_cast<IsClass>(NativeMethod(component, 8));
        if (!isClass)
            return "unknown object";
        if (isClass(component, reinterpret_cast<ClassToken>(Address(0x5265b0))()))
            return "vehicle";
        if (isClass(component, reinterpret_cast<ClassToken>(Address(0x56aec0))()))
            return "character";
        return "world object";
    }
    __except (jc2::AccessFault(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return "unknown object";
    }
}

void LogAnchor(const char* label, const char* kind, const void* object, const Point& hit, const void* character)
{
    if (!loggingEnabled)
        return;
    const auto rico = Field<Point>(character, 0x18c);
    char message[256];
    std::snprintf(message, sizeof(message),
                  "%s attached to %s (%p) at (%.2f, %.2f, %.2f). Rico at (%.2f, %.2f, %.2f).\r\n",
                  label, kind, object, hit.x, hit.y, hit.z, rico.x, rico.y, rico.z);
    Log(message);
}

void ReplayParkedHook(const jc2::Player& player, const void* wire)
{
    const auto started = wallReelStarted.load();
    const auto movement = MovementState(player.character);
    const bool waitingForHook = movement == Field<unsigned>(Address(0x1196be4)); // S_REELED_WAIT_FOR_HOOK
    if (!started && IsWallGrip(player.character))
    {
        wallReelStarted.store(GetTickCount());
        lastWallLaunchState = movement;
        if (SendCharacterEvent(player.character, 0x1196f64, 0)) // ACT_REELED_FIRE_HOOK
        {
            replayWire.store(wire);
            Log("The movement layer accepted the stock wall grapple launch.\r\n");
            return;
        }
        Log("The movement layer rejected the stock wall grapple launch.\r\n");
        DestroyParkedAnchor();
        wallReelStarted.store(0);
        wallShotAction.store(nullptr);
        return;
    }
    if (started)
    {
        if (loggingEnabled && movement != lastWallLaunchState)
        {
            char message[118];
            std::snprintf(message, sizeof(message), "Wall grapple launch entered movement state %08lX.\r\n",
                          static_cast<unsigned long>(movement));
            Log(message);
            lastWallLaunchState = movement;
        }
        if (GetTickCount() - started >= 1500)
        {
            Log("The stock wall grapple did not accept the parked anchor before timing out.\r\n");
            DestroyParkedAnchor();
            wallReelStarted.store(0);
            wallShotAction.store(nullptr);
            return;
        }
        if (!waitingForHook)
        {
            replayWire.store(wire);
            return;
        }
    }

    // Remove the old wire without sending a detach event into the new grapple state.
    if (ActiveWire(player.device))
    {
        using RemoveWire = void(__thiscall*)(void*);
        reinterpret_cast<RemoveWire>(Address(0x766090))(player.device);
    }
    SetPlayerWire(player.device, parkedAnchor);
    if (auto* state = Field<BYTE*>(player.character, 0xa34))
        state[0x2b4] = waitingForHook;
    const bool accepted = SendCharacterEvent(player.character, 0x1196b7c, 0);
    if (accepted || ActiveWire(player.device) != wire)
    {
        parkedAnchor = {};
        parkedDevice = nullptr;
        wallShotAction.store(nullptr);
        wallReelStarted.store(0);
        if (!accepted)
        {
            Log("The movement layer removed the parked wire during the reel transition.\r\n");
            return;
        }
        if (loggingEnabled)
        {
            const auto rico = Field<Point>(player.character, 0x18c);
            char message[156];
            std::snprintf(message, sizeof(message),
                          "The movement layer accepted the parked hook and started the reel. Rico at (%.2f, %.2f, %.2f).\r\n",
                          rico.x, rico.y, rico.z);
            Log(message);
        }
        return;
    }

    // A rejected reel must stay out of the normal wire update.
    SetPlayerWire(player.device, {});
    if (!started)
        wallReelStarted.store(GetTickCount());
    replayWire.store(wire);
}

void ReplayHookHit(const jc2::Player& player)
{
    const auto* wire = replayWire.exchange(nullptr);
    if (!wire || player.character != grappleOwner.load())
    {
        wallReelStarted.store(0);
        return;
    }
    if (parkedDevice == player.device && parkedAnchor.wire == wire)
    {
        ReplayParkedHook(player, wire);
        return;
    }
    if (ActiveWire(player.device) != wire)
    {
        wallReelStarted.store(0);
        return;
    }
    const auto parachute = GetModuleHandleW(L"JC2ParachuteMomentumFix.asi");
    if (WingsuitKeepsPivot(player, wire) ||
        FlightKeepsPivot(parachute, "JC2WingsuitKeepsGrapplePivot", player, wire))
    {
        wallReelStarted.store(0);
        Log("Grapple released. Leaving the fixed wire attached for wingsuit flight.\r\n");
        return;
    }

    if (FlightKeepsPivot(parachute, "JC2ParachuteKeepsGrapplePivot", player, wire))
    {
        wallReelStarted.store(0);
        Log("Grapple released. Leaving the fixed wire attached for parachute rope grappling.\r\n");
        return;
    }

    const auto started = wallReelStarted.load();
    const auto movement = MovementState(player.character);
    using InWallState = bool(__thiscall*)(const void*);
    if (auto* state = Field<BYTE*>(player.character, 0xa34))
        state[0x2b4] = reinterpret_cast<InWallState>(Address(0x7ebc20))(player.character);
    if (SendCharacterEvent(player.character, 0x1196b7c, 0))
    {
        wallReelStarted.store(0);
        Log("Grapple released. The movement layer accepted the native reel.\r\n");
        return;
    }
    if (started && GetTickCount() - started < 1500)
    {
        replayWire.store(wire);
        return;
    }
    if (!started && (movement == Field<unsigned>(Address(0x11970bc)) ||
                     movement == Field<unsigned>(Address(0x1196e08))))
    {
        // Drop from the current grip before reeling toward the hook that already landed.
        wallReelStarted.store(GetTickCount());
        if (SendCharacterEvent(player.character, 0x1196830, 0))
        {
            replayWire.store(wire);
            Log("Grapple released. Leaving the wall to reel toward the first anchor.\r\n");
            return;
        }
    }
    wallReelStarted.store(0);
    if (loggingEnabled)
    {
        char message[112];
        std::snprintf(message, sizeof(message), "Grapple released. Movement state %08X rejected the native reel.\r\n",
                      movement);
        Log(message);
    }
}

bool DispatchHookEvent(void* layer, const void* event, void* next)
{
    const auto* keepPose = pivotReleaseOwner ? pivotReleaseOwner : wallShotOwner;
    if (keepPose && ((event == Address(0x1196650) && layer == Field<void*>(keepPose, 0x48c)) ||
                     (event == Address(0x1196bc8) && layer == Field<void*>(keepPose, 0x49c))))
    {
        if (pivotReleaseOwner)
            Log(event == Address(0x1196650) ? "Kept movement pose during pivot release.\r\n" :
                                              "Kept upper-body pose during pivot release.\r\n");
        return true;
    }
    if (grappleImpactDevice && grappleAction.load() && event == Address(0x1196b7c))
    {
        if (const auto* wire = ActiveWire(grappleImpactDevice))
        {
            landedWire = wire;
            return true;
        }
    }
    const bool handled = reinterpret_cast<NativeEvent>(next)(layer, event);
    if (wallShotOwner && event == Address(0x1196f2c) && layer == Field<void*>(wallShotOwner, 0x49c))
        Log(handled ? "The stock upper-body shot started from the wall.\r\n"
                    : "The upper-body layer rejected the stock shot from the wall.\r\n");
    if (checkingDualEvent && event == Address(0x119652c))
        Log(handled ? "The upper-body layer accepted the stock dual grapple.\r\n"
                    : "The upper-body layer rejected the stock dual grapple.\r\n");
    return handled;
}

bool __fastcall UpperBodyEvent(void* layer, void*, const void* event)
{
    return DispatchHookEvent(layer, event, nextUpperBodyEvent);
}

bool __fastcall MovementEvent(void* layer, void*, const void* event)
{
    return DispatchHookEvent(layer, event, nextMovementEvent);
}

Callback EventCallback(const void* character, unsigned offset, void* replacement, void** next)
{
    __try
    {
        const auto* layer = Field<const void*>(character, offset);
        const auto* method = NativeMethod(layer, 0);
        if (!method)
            return {};
        const auto base = reinterpret_cast<std::uintptr_t>(image);
        const auto location = reinterpret_cast<std::uintptr_t>(Field<const void*>(layer)) - base;
        const auto target = reinterpret_cast<std::uintptr_t>(method) - base;
        if (location >= kImageSize - sizeof(void*) || location % alignof(void*))
            return {};
        return {"Hook hit event", kPreferredBase + location, kPreferredBase + target, replacement, next};
    }
    __except (jc2::AccessFault(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return {};
    }
}

void* TetherInput(const void* character)
{
    const auto* manager = Field<const void*>(Address(kPlayerManager));
    const auto* entry = manager ? Field<const void*>(manager, 0x3570) : nullptr;
    if (!entry || Field<const void*>(entry, 0x48) != character)
        return nullptr;
    const auto* input = Field<const void*>(entry, 0x188);
    const auto* devices = Field<const void*>(Address(kInputDevices));
    if (!input || !devices)
        return nullptr;
    const auto context = Field<unsigned>(devices, 0x164);
    return context != 2 && context != 3 ? Field<void*>(input, 4) : nullptr;
}

unsigned CrouchKey()
{
    const auto* devices = Field<const void*>(Address(kInputDevices));
    const auto* begin = devices ? Field<const KeyBinding*>(devices, 0x16c) : nullptr;
    const auto* end = devices ? Field<const KeyBinding*>(devices, 0x170) : nullptr;
    const auto count = BindingCount(begin, end);
    for (int index = 0; index < count; ++index)
    {
        if (begin[index].action == kCrouchAction)
            return begin[index].key;
    }
    return kLeftControlKey;
}

void SampleReelCancel(void* input)
{
    const bool held = (GetAsyncKeyState(VK_LCONTROL) & 0x8000) != 0;
    const bool pressed = held && !leftControlHeld;
    leftControlHeld = held;
    cancelReelPressed = false;
    cancelReelKey = UINT_MAX;
    DWORD foregroundProcess = 0;
    if (!input || !GetWindowThreadProcessId(GetForegroundWindow(), &foregroundProcess) ||
        foregroundProcess != GetCurrentProcessId())
        return;

    cancelReelKey = CrouchKey();
    cancelReelPressed = InputPhase(input, kCrouchAction) == 2 || (cancelReelKey == kLeftControlKey && pressed);
}

bool WantsReelCancel()
{
    using AssignString = void*(__thiscall*)(void*, const char*);
    auto* hud = Field<BYTE*>(Address(kHudManager));
    auto* buttons = hud ? hud + 0x1c0 : nullptr;
    const auto assign = Field<AssignString>(Address(0xd93264));
    if (cancelReelKey == UINT_MAX || (buttons && HudUsesKey(buttons, cancelReelKey, kCancelReelPrompt)))
        return false;
    if (cancelReelPressed)
    {
        cancelReelPressed = false;
        return true;
    }
    if (!buttons || !assign)
        return false;

    const auto buffer = buttons[0] & 1;
    unsigned* emptyKey = nullptr;
    BYTE* emptyLabel = nullptr;
    for (unsigned slot = 0; slot < 6; ++slot)
    {
        auto* key = reinterpret_cast<unsigned*>(buttons + 0x10 + slot * 8 + buffer * 4);
        auto* label = buttons + 0x70 + slot * 0x38 + buffer * 0x1c;
        unsigned length;
        const auto* text = HudLabel(label, length);
        if (*key == cancelReelKey && text && length == sizeof(kCancelReelPrompt) - 1 &&
            std::memcmp(text, kCancelReelPrompt, length) == 0)
            return false;
        if (!emptyKey && *key == UINT_MAX && text && length == 2 && std::memcmp(text, "-1", 2) == 0)
        {
            emptyKey = key;
            emptyLabel = label;
        }
    }
    if (emptyKey)
    {
        assign(emptyLabel, kCancelReelPrompt);
        *emptyKey = cancelReelKey;
    }
    return false;
}

bool CanCancelPlayerWire(const jc2::Player& player, const jc2::Wire* wire)
{
    return wire && wire->vtable == Address(kWireVtable) && wire->IsLivePair() &&
           wire != deferredWire.load() && wire != dualShotWire.load() && wire != parkedAnchor.wire &&
           !IsCompletedPair(ReadWireList(player.device), wire);
}

void UpdateNativeReelCancel(const jc2::Player& player)
{
    if (cancelReelKey == UINT_MAX || !Field<const void*>(player.character, 0x48c))
        return;
    const auto* wire = static_cast<const jc2::Wire*>(ActiveWire(player.device));
    if (!CanCancelPlayerWire(player, wire) || WingsuitKeepsPivot(player, wire))
        return;

    const unsigned movement = MovementState(player.character);
    const bool reeling = std::any_of(std::begin(kReelStates), std::end(kReelStates),
        [movement](std::uint32_t state) { return movement == Field<unsigned>(Address(state)); });
    using InParachute = bool(__thiscall*)(const void*);
    const bool canopy = reinterpret_cast<InParachute>(Address(0x76fc30))(player.character);
    if ((reeling || canopy) && WantsReelCancel())
    {
        reinterpret_cast<ReleaseWire>(Address(0x7504b0))(player.device);
        Log(canopy ? "Cancelled the parachute grapple reel.\r\n" : "Cancelled the native grapple reel.\r\n");
    }
}

void SelectRetraction(const jc2::Player& player, bool held)
{
    const jc2::Wire* wire = nullptr;
    const std::byte* endpoints = nullptr;
    if (held && TryAcquireSRWLockExclusive(&wireLock))
    {
        const auto* node = jc2::FindLivePair(ReadWireList(player.device), Address(kWireVtable));
        if (node && node->wire != ActiveWire(player.device))
        {
            wire = node->wire;
            endpoints = wire->endpointsBegin;
        }
        ReleaseSRWLockExclusive(&wireLock);
    }
    else if (held)
        return;

    if (!TryAcquireSRWLockExclusive(&retractionLock))
        return;
    if (wire != retractWire || endpoints != retractEndpoints)
    {
        if (held && !wire && retractionStarted)
            LogStockRetractionEnd("before the controller update");
        retractWire = wire;
        retractEndpoints = endpoints;
        retractionStarted = false;
        retractSound.store(-1.0f);
    }
    ReleaseSRWLockExclusive(&retractionLock);
}

bool HaveSecondAnchor(void* device, const jc2::Wire* wire)
{
    using ClearTarget = void(__thiscall*)(void*);
    using ResolveTarget = void(__thiscall*)(void*);
    const auto clearTarget = reinterpret_cast<ClearTarget>(Address(0x84cbb0));
    clearTarget(device);
    reinterpret_cast<ResolveTarget>(Address(0x76f1d0))(device);
    const auto* target = Field<const BYTE*>(device, 0x214);
    if (!wire)
    {
        Log("Grapple release found no attached first anchor.\r\n");
        return false;
    }
    const float samePoint = Field<float>(Address(0xeba07c));
    if (!target)
    {
        const auto* aim = LocalAimSensor();
        const float fraction = aim ? Field<float>(aim, 0x18) : 1.0f;
        if (!(fraction >= 0 && fraction < 1))
        {
            Log("Grapple release found no second anchor in the crosshair ray.\r\n");
            return false;
        }
        // The first endpoint can lose its native object reference between impact and release.
        AcquireSRWLockShared(&firstAnchorContactLock);
        const auto contact = firstAnchorContact;
        ReleaseSRWLockShared(&firstAnchorContactLock);
        if (contact.wire != wire)
        {
            Log("Grapple release found no recorded first impact for the crosshair ray.\r\n");
            return false;
        }
        // The straight aim ray and the travelling hook can hit slightly different points on static geometry.
        constexpr float worldContactToleranceSquared = 0.5f * 0.5f;
        const auto tolerance = contact.world ? worldContactToleranceSquared : samePoint;
        if (DistanceSquared(contact.position, Field<Point>(aim, 0x44)) > tolerance)
        {
            Log("The crosshair ray hit a distinct surface. Using the stock second shot.\r\n");
            return true;
        }
        Log("The crosshair ray hit the first anchor again.\r\n");
        return false;
    }
    bool distinct = false;
    __try
    {
        const auto* first = wire->endpointsBegin;
        if (first)
            distinct = Field<const void*>(first) != Field<const void*>(target) ||
                       DistanceSquared(Field<Point>(first, 8), Field<Point>(target, 8)) > samePoint;
    }
    __except (jc2::AccessFault(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        LogOnce(InvalidAnchor, "Skipped a second grapple shot because its native anchor was unreadable.\r\n");
    }
    if (!distinct)
    {
        Log("Grapple release found no distinct second anchor.\r\n");
        clearTarget(device);
    }
    return distinct;
}

bool __fastcall UpdateFire(void* action, void*, const void* reference, void* input, float dt)
{
    const auto native = reinterpret_cast<NativeUpdateFire>(nextFireUpdate);
    if (grappleAction.load() != action)
        return native(action, reference, input, dt);

    const auto player = LocalPlayer();
    if (!player.device || player.character != grappleOwner.load() ||
        player.character != CharacterFromInterface(Field<const void*>(reference)))
        return native(action, reference, input, dt);

    auto& mode = *reinterpret_cast<unsigned*>(static_cast<BYTE*>(action) + 0x38);
    if (mode == FireFromWall && !Field<BYTE>(action, 0x33))
    {
        const auto* previousOwner = wallShotOwner;
        wallShotOwner = player.character;
        // The wall launch moves Rico. The upper-body launch only fires and aims the hook.
        wallShotAction.store(action);
        mode = FireUpperBody;
        const bool finished = native(action, reference, input, dt);
        wallShotOwner = previousOwner;
        if (finished)
            grappleAction.store(nullptr);
        return finished;
    }
    if (mode == GroundFlight || mode == WallFlight)
        mode = HoldFirst;

    const auto phase = InputPhase(input, Field<unsigned>(action, 0x24));
    if (!Field<BYTE>(action, 0x33) && (phase == 2 || phase == 3))
    {
        const bool finished = native(action, reference, input, dt);
        if (finished)
        {
            grappleAction.store(nullptr);
            deferredWire.store(nullptr);
            wallShotAction.store(nullptr);
        }
        return finished;
    }

    const bool cancelled = Field<BYTE>(action, 0x33) != 0;
    const bool aiming = !cancelled && (mode == HoldFirst || mode == AimSecond);
    const auto* wire = deferredWire.load();
    if (aiming && !wire && !releasedBeforeContact.exchange(true))
        Log("Grapple released before impact. Waiting for the first anchor to reel.\r\n");
    if (aiming && (localImpactRunning.load() ||
        (!wire && GetTickCount() - grapplePressedAt.load() < 1200)))
        return false;

    if (aiming && wire && !releasedBeforeContact.load() &&
        HaveSecondAnchor(player.device, static_cast<const jc2::Wire*>(wire)))
    {
        if (mode == HoldFirst)
        {
            using StartAim = void(__thiscall*)(void*, unsigned);
            reinterpret_cast<StartAim>(Address(0x735700))(static_cast<BYTE*>(player.device) + 0x218, 3);
            mode = AimSecond;
        }
        // The stock dual action needs the upper-body hook-hit transition.
        Log("Grapple released with a second anchor. Running the stock dual-hook action.\r\n");
        dualShotWire.store(wire);
        checkingDualEvent = true;
        const bool finished = native(action, reference, input, dt);
        checkingDualEvent = false;
        if (!finished)
            return false;
        grappleAction.store(nullptr);
        deferredWire.store(nullptr);
        return true;
    }

    const bool wallShot = wallShotAction.load() == action;
    grappleAction.store(nullptr);
    deferredWire.store(nullptr);
    dualShotWire.store(nullptr);
    if (!wire)
        wallShotAction.store(nullptr);
    if (!cancelled && !wire && (mode == HoldFirst || mode == AimSecond))
        Log("Grapple released before a first anchor attached.\r\n");
    if (!cancelled && (mode == AimSecond || wire || (wallShot && mode == HoldFirst)))
    {
        if (wire)
            Log("Grapple released with one anchor. Committing to the player grapple.\r\n");
        using Finish = void(__thiscall*)(void*, const void*, void*);
        reinterpret_cast<Finish>(Address(0x5fbff0))(action, player.character, player.device);
        replayWire.store(wire);
        return true;
    }
    return native(action, reference, input, dt);
}

bool __fastcall CanFire(void* action, void*, const void* characterInterface)
{
    const WireScope scope(LocalPlayer(), CharacterFromInterface(characterInterface), ScopeKind::Availability);
    return reinterpret_cast<NativeCanFire>(nextCanFire)(action, characterInterface);
}

void __fastcall Fire(void* action, void*, const void* characterReference)
{
    const auto player = LocalPlayer();
    const auto* owner = CharacterFromInterface(Field<const void*>(characterReference));
    const WireScope scope(player, owner, ScopeKind::Fire);
    reinterpret_cast<NativeFire>(nextFire)(action, characterReference);
    if (releaseLogicReady.load() && player.device && player.character == owner &&
        Field<BYTE>(action, 0x31) && !Field<BYTE>(action, 0x33))
    {
        replayWire.store(nullptr);
        dualShotWire.store(nullptr);
        wallShotAction.store(nullptr);
        wallReelStarted.store(0);
        deferredWire.store(nullptr);
        grapplePressedAt.store(GetTickCount());
        releasedBeforeContact.store(false);
        grappleOwner.store(owner);
        grappleAction.store(action);
    }
}

template <typename NativeContact>
void ProcessHookContact(void* hook, const void* hit, const void* object, NativeContact nativeContact)
{
    const auto player = LocalPlayer();
    const auto* owner = Field<const void*>(hook, 0xe4);
    const WireScope scope(player, owner, ScopeKind::Impact);
    const bool local = player.device && owner == player.character;
    const bool trace = loggingEnabled && local && hit;
    const auto* expected = dualShotWire.load();
    const auto* hitObject = local && hit && object ? Field<const void*>(object) : nullptr;
    const auto* kind = trace ? AnchorKind(hitObject) : nullptr;
    const auto position = local && hit ? Field<Point>(hit) : Point{};
    auto* previousDevice = grappleImpactDevice;
    const auto* previousWire = landedWire;
    auto* firstAction = grappleAction.load();
    landedWire = nullptr;
    grappleImpactDevice = firstAction && player.character == owner && owner == grappleOwner.load() && !deferredWire.load()
        ? player.device : nullptr;
    const bool controllerThread = local && GetCurrentThreadId() ==
        static_cast<DWORD>(InterlockedCompareExchange(&gameThread, 0, 0));
    const bool firstFromWall = controllerThread && grappleImpactDevice && firstAction == wallShotAction.load();
    const bool secondFromWall = controllerThread && expected && parkedDevice == player.device &&
                                expected == parkedAnchor.wire;
    if (local && expected && wallShotAction.load() && !controllerThread)
        Log("The second wall-shot contact arrived off the player controller thread.\r\n");
    if (grappleImpactDevice || secondFromWall)
        localImpactRunning.store(true);
    PlayerWire wall;
    if (firstFromWall || secondFromWall)
    {
        wall = ReadPlayerWire(player.device);
        SetPlayerWire(player.device, secondFromWall ? parkedAnchor : PlayerWire{});
        if (secondFromWall)
            Log("Completing the stock second contact with the parked first anchor.\r\n");
    }
    const auto* before = local ? ActiveWire(player.device) : nullptr;
    if (!initialTug && local && expected && before == expected)
    {
        // The stock impact reads this device value for non-character anchors.
        auto& impulse = *reinterpret_cast<float*>(static_cast<BYTE*>(player.device) + 0xe4);
        struct RestoreImpulse
        {
            float& value;
            float saved;
            ~RestoreImpulse() { value = saved; }
        } restore{impulse, impulse};
        impulse = 0;
        nativeContact();
    }
    else
        nativeContact();
    const auto after = local ? ReadPlayerWire(player.device) : PlayerWire{};
    if (firstFromWall || secondFromWall)
    {
        SetPlayerWire(player.device, wall);
        if (firstFromWall)
            DestroyParkedAnchor();
        parkedAnchor = after;
        parkedDevice = after.wire ? player.device : nullptr;
        if (firstFromWall && after.wire)
            Log("Parked the first anchor with the original wall wire still active.\r\n");
    }
    if (grappleImpactDevice)
    {
        if (landedWire && grappleAction.load() == firstAction)
        {
            using ClearTarget = void(__thiscall*)(void*);
            reinterpret_cast<ClearTarget>(Address(0x84cbb0))(grappleImpactDevice);
            SaveFirstAnchorContact({hit ? landedWire : nullptr, position, hitObject == nullptr});
            deferredWire.store(landedWire);
            Log("The first hook landed. Waiting for Grapple release before reeling.\r\n");
            if (trace)
                LogAnchor("First anchor", kind, hitObject, position, owner);
        }
        else if (grappleAction.load() == firstAction)
            Log("The first hook hit without attaching an anchor.\r\n");
    }
    if (grappleImpactDevice || secondFromWall)
        localImpactRunning.store(false);
    if (before && before == expected && !after.wire)
    {
        dualShotWire.compare_exchange_strong(expected, nullptr);
        wallShotAction.store(nullptr);
    }
    if (trace)
    {
        if (before && !after.wire && IsCompletedPair(ReadWireList(player.device), before))
            LogAnchor("Second anchor", kind, hitObject, position, owner);
        else if (expected && before == expected && !after.wire)
        {
            Log("The stock second shot ended without a completed pair.\r\n");
        }
        else if (!grappleImpactDevice && after.wire && after.wire != before)
            LogAnchor("Player grapple", kind, hitObject, position, owner);
    }
    landedWire = previousWire;
    grappleImpactDevice = previousDevice;
}

void __fastcall Impact(void* hook, void*, void* hit, void* object, void* contact)
{
    ProcessHookContact(hook, hit, object, [&] {
        reinterpret_cast<NativeImpact>(nextImpact)(hook, hit, object, contact);
    });
}

void __fastcall WorldImpact(void* hook, void*, void* hit)
{
    ProcessHookContact(hook, hit, nullptr, [&] {
        reinterpret_cast<NativeWorldImpact>(nextWorldImpact)(hook, hit);
    });
}

void AttachReleaseTiming(const void* owner)
{
    if (InterlockedCompareExchange(&timingInstall, 0, 0) != 0)
        return;
    const Callback callbacks[]{
        {"Fire update", 0xec3af0, 0x61d6b0, reinterpret_cast<void*>(&UpdateFire), &nextFireUpdate},
        {"Grapple animation event", 0xe3aadc, 0x55cdc0, reinterpret_cast<void*>(&AnimationEvent), &nextAnimationEvent},
        EventCallback(owner, 0x48c, reinterpret_cast<void*>(&MovementEvent), &nextMovementEvent),
        EventCallback(owner, 0x49c, reinterpret_cast<void*>(&UpperBodyEvent), &nextUpperBodyEvent),
    };
    if (!callbacks[2].slot || !callbacks[3].slot)
    {
        LogOnce(WaitingForLayers, "Waiting for the native hook-hit animation layers.\r\n");
        return;
    }
    if (InterlockedCompareExchange(&timingInstall, 1, 0) != 0)
        return;
    const auto count = callbacks[2].slot == callbacks[3].slot ? 3u : 4u;
    const bool installed = InstallCallbacks(callbacks, count);
    releaseLogicReady.store(installed);
    Log(installed ? "Stock grapple release handling attached.\r\n"
                  : "Stock release callbacks are unavailable. Keeping the original input timing.\r\n");
}

void* TetherSoundSystem()
{
    __try
    {
        const auto* sound = Field<const void*>(Address(0x12a2b38));
        return sound && Field<const void*>(sound) == Address(0xf09e1c) ? Field<void*>(sound, 0xd0) : nullptr;
    }
    __except (jc2::AccessFault(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return nullptr;
    }
}

void __fastcall UpdateAim(void* controller, void*)
{
    const auto nativeAim = reinterpret_cast<NativeAim>(nextAim);
    const auto player = LocalPlayer();
    const auto* owner = Field<const void*>(controller, 0x40);
    if (player.device && owner == player.character &&
        InterlockedCompareExchange(&gameplayInstall, 1, 0) == 0)
    {
        InterlockedExchange(&gameThread, static_cast<LONG>(GetCurrentThreadId()));
        const Callback callbacks[]{
            {"Availability", 0xec3ae4, kCanFire, reinterpret_cast<void*>(&CanFire), &nextCanFire},
            {"Fire", 0xec3aec, kFire, reinterpret_cast<void*>(&Fire), &nextFire},
            {"Impact", 0xeba87c, kImpact, reinterpret_cast<void*>(&Impact), &nextImpact},
            {"World impact", 0xeba878, 0xa3b0b0, reinterpret_cast<void*>(&WorldImpact), &nextWorldImpact},
            {"Wire update", 0xeba9d4, 0x6a72e0, reinterpret_cast<void*>(&WireTick), &nextWireTick},
        };
        const bool ready = InstallCallbacks(callbacks);
        InterlockedExchange(&gameplayInstall, ready ? 2 : -1);
        Log(ready ? "Gameplay callbacks attached on the player controller thread.\r\n"
                  : "Gameplay callback slots are unavailable. Using native grapple behavior.\r\n");
    }

    if (InterlockedCompareExchange(&gameplayInstall, 0, 0) != 2)
    {
        nativeAim(controller);
        return;
    }
    if (player.device && owner == player.character)
    {
        AttachReleaseTiming(owner);
        ReplayHookHit(player);
        if (parkedAnchor.wire && (parkedDevice != player.device ||
            (!wallShotAction.load() && parkedAnchor.wire != dualShotWire.load() &&
             parkedAnchor.wire != replayWire.load() && parkedAnchor.wire != deferredWire.load())))
            DestroyParkedAnchor();
        auto* input = TetherInput(owner);
        const bool onGameThread = GetCurrentThreadId() ==
            static_cast<DWORD>(InterlockedCompareExchange(&gameThread, 0, 0));
        if (onGameThread)
        {
            SeedTetherBindings();
            if (cancelReelEnabled)
                SampleReelCancel(input);
        }
        const bool detachPressed = InputPhase(input, kReleaseTetherAction) == 2;
        const bool releaseBlocked = detachPressed && InteractionUsesTetherKey(kReleaseTetherAction);
        if (releaseBlocked)
            LogOnce(ReleaseInteraction, "A native HUD interaction took priority over Release Tether.\r\n");
        else if (detachPressed)
            pendingRelease.store(player.device);
        if (retractionEnabled && onGameThread)
        {
            const auto phase = InputPhase(input, kRetractTetherAction);
            const bool retractHeld = phase == 2 || phase == 3;
            const bool retractBlocked = retractHeld && InteractionUsesTetherKey(kRetractTetherAction);
            if (retractBlocked)
                LogOnce(RetractInteraction, "A native HUD interaction took priority over Retract Tether.\r\n");
            SelectRetraction(player, (!detachPressed || releaseBlocked) && retractHeld && !retractBlocked);
            if (!jc2::PlayRetractionAudio(TetherSoundSystem(), Field<Point>(owner, 0x18c), retractSound.load(),
                                         retractSnap.exchange(false), &Log))
                LogOnce(MissingGrappleAudio, "Could not start or update the native grapple sound event.\r\n");
        }
        if (pendingRelease.load() && !scoped && TryAcquireSRWLockExclusive(&wireLock))
        {
            if (pendingRelease.exchange(nullptr) == player.device &&
                jc2::PausePair(ReadWireList(player.device), Address(kWireVtable)).wire)
                Log("Released the completed tether.\r\n");
            ReleaseSRWLockExclusive(&wireLock);
        }
    }
    const WireScope scope(player, owner, ScopeKind::Aim);
    if (cancelReelEnabled && scope.Acquired() && !localImpactRunning.load() &&
        GetCurrentThreadId() == static_cast<DWORD>(InterlockedCompareExchange(&gameThread, 0, 0)))
        UpdateNativeReelCancel(player);
    nativeAim(controller);
    if (player.device && owner == player.character)
        UpdateWirePreview(player);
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

    const Callback aim[]{{"Aim", 0xe4cd68, kAim, reinterpret_cast<void*>(&UpdateAim), &nextAim}};
    Log(InstallCallbacks(aim)
        ? "Live player found. Waiting for the native player controller update.\r\n"
        : "Independent Tether: player controller callback slot is unavailable.\r\n");
    return 0;
}
}

extern "C" __declspec(dllexport) bool __cdecl JC2WantsWingsuitReelCancel(const void* owner, const void* device,
                                                                       const void* wire)
{
    if (!cancelReelEnabled || !wire || !device ||
        GetCurrentThreadId() != static_cast<DWORD>(InterlockedCompareExchange(&gameThread, 0, 0)))
        return false;

    const auto player = LocalPlayer();
    if (player.character != owner || player.device != device || ActiveWire(device) != wire ||
        !CanCancelPlayerWire(player, static_cast<const jc2::Wire*>(wire)) || !WantsReelCancel())
        return false;

    Log("Cancelled the wingsuit grapple reel.\r\n");
    return true;
}

extern "C" __declspec(dllexport) bool __cdecl JC2ReleasePivotKeepingPose(const void* owner, void* device,
                                                                         const void* wire)
{
    if (!releaseLogicReady.load() || !wire || !device || pivotReleaseOwner ||
        GetCurrentThreadId() != static_cast<DWORD>(InterlockedCompareExchange(&gameThread, 0, 0)))
        return false;

    const auto player = LocalPlayer();
    if (player.character != owner || player.device != device || ActiveWire(device) != wire)
        return false;

    // Keep native cable, sound and device cleanup. Only the synchronous detach events need filtering.
    pivotReleaseOwner = owner;
    reinterpret_cast<ReleaseWire>(Address(0x7504b0))(device);
    pivotReleaseOwner = nullptr;
    return true;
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

    Log("Independent Tether " JC2_TETHER_VERSION ": waiting for a live player controller.\r\n");
    if (!RedirectCall(0xa3739f, 0x621080, reinterpret_cast<const void*>(&TetherKeyLabel)))
        Log("The Controls default binding hook was unavailable.\r\n");
    if (!initialTug)
        Log("The stock initial tug is disabled for non-character anchors.\r\n");
    Log(retractionEnabled ? "Tether retraction is enabled.\r\n" : "Tether retraction is disabled in the INI.\r\n");
    Log(cancelReelEnabled ? "Cancel Reel uses the Crouch binding.\r\n" : "Cancel Reel is disabled in the INI.\r\n");
    const HANDLE worker = CreateThread(nullptr, 0, WaitForPlayer, nullptr, 0, nullptr);
    if (worker)
        CloseHandle(worker);
    else
        Log("Independent Tether: could not start the player readiness check.\r\n");
}
