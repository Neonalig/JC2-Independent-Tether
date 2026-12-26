#include "JC2Settings.h"
#include "JC2Controls.h"
#include "JC2Callbacks.h"
#include "JC2GameplayPatches.h"
#include "JC2Gameplay.h"
#include "JC2Grapple.h"
#include "JC2Workers.h"
#include "JC2Logging.h"
#include "PlayerLookup.h"
#include "Grip.h"
#include "Retraction.h"
#include "RetractionAudio.h"
#include "Statues.h"
#include "WireList.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <cstring>
#include <iterator>
#include <limits>

namespace
{
constexpr std::uint32_t kPreferredBase = 0x400000;
constexpr DWORD kImageSize = 0x10d2000;
constexpr std::uint32_t kPlayerManager = 0x118fb24;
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
constexpr jc2::Control kCancelReel{kCrouchAction, kLeftControlKey, VK_LCONTROL};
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
jc2::logging::Live tetherLog;
jc2::LiveSettings liveSettings{"jc2.independent-tether"};
bool settingsPending;
std::atomic<bool> retractionEnabled{true};
std::atomic<bool> cancelReelEnabled{true};
std::atomic<bool> reelWeaponsEnabled{true};
std::atomic<bool> reelWeaponsInstalled{};
std::atomic<bool> initialTug{true};
std::atomic<bool> statueTug{};
std::atomic<bool> structurePull{};
bool cancelReelPressed;
bool leftControlHeld;
unsigned cancelReelKey = UINT_MAX;
std::atomic<float> retractSpeed{12.0f};
std::atomic<float> retractStrength{1.0f};
std::filesystem::path settingsPath;
volatile LONG initialized;
volatile LONG observed;
volatile LONG gameplayInstall;
volatile LONG timingInstall;
volatile LONG gameThread;
SRWLOCK wireLock = SRWLOCK_INIT;
std::atomic<unsigned> pairGeneration{};
jc2::AnchorDamage anchorDamage;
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
std::atomic<DWORD> flightTimeout{1200};
std::atomic<const void*> deliveredWire{nullptr};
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
    RetractInteraction = 1 << 9,
    IncompleteGrip = 1 << 10
};

BYTE* Address(std::uint32_t virtualAddress)
{
    return image + (virtualAddress - kPreferredBase);
}

using jc2::Field;

void Log(const char* message)
{
    tetherLog.Write(message);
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

/// <summary>Reads the settings that apply without a restart.</summary>
/// <returns>True when any value changed.</returns>
bool ReadLiveSettings(const wchar_t* config)
{
    const bool retraction = GetPrivateProfileIntW(L"Tether", L"Retraction", 1, config) != 0;
    const bool cancel = GetPrivateProfileIntW(L"Tether", L"CancelReel", 1, config) != 0;
    const bool weapons = GetPrivateProfileIntW(L"Tether", L"ReelWeapons", 1, config) != 0;
    const bool logging = jc2::logging::Enabled(config, L"Tether");
    const bool tug = GetPrivateProfileIntW(L"Tether", L"InitialTug", 1, config) != 0;
    const bool statue = !retraction || GetPrivateProfileIntW(L"Tether", L"StatueTug", 0, config) != 0;
    const bool structures = GetPrivateProfileIntW(L"Tether", L"StructurePull", 0, config) != 0;
    const float speed = ReadTetherFloat(config, L"RetractionSpeed", 12.0f, 0.25f, 40.0f);
    const float strength = ReadTetherFloat(config, L"RetractionStrength", 1.0f, 0.1f, 4.0f);
    bool changed = retractionEnabled.exchange(retraction) != retraction;
    changed |= cancelReelEnabled.exchange(cancel) != cancel;
    changed |= reelWeaponsEnabled.exchange(weapons) != weapons;
    changed |= tetherLog.Enabled() != logging;
    tetherLog.Enable(logging);
    changed |= initialTug.exchange(tug) != tug;
    changed |= statueTug.exchange(statue) != statue;
    changed |= structurePull.exchange(structures) != structures;
    changed |= retractSpeed.exchange(speed) != speed;
    changed |= retractStrength.exchange(strength) != strength;
    return changed;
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
    const auto config = jc2::SettingsFile(std::filesystem::path(path).parent_path(), "jc2.independent-tether", L"JC2IndependentTether.ini");
    settingsPath = config;
    if (wcscpy_s(filename, capacity, L"IndependentTether.log") == 0)
        tetherLog.Begin(path, jc2::logging::Enabled(config.c_str(), L"Tether"));
    ReadLiveSettings(config.c_str());
}

const jc2::ControlsV2* controls{};

/// <summary>A key binding read from the current profile at most twice a second.</summary>
/// <remarks>Player controller thread only. Key Mapping changes only from menus.</remarks>
struct CachedKey
{
    unsigned action;
    unsigned fallback;
    unsigned key{jc2::unbound};
    ULONGLONG readAt{};
    bool read{};

    unsigned Get()
    {
        const auto now = GetTickCount64();
        if (!read || now - readAt >= 500)
        {
            key = controls->boundKey(action, fallback);
            readAt = now;
            read = true;
        }
        return key;
    }
};

CachedKey retractKey{kRetractTetherAction, jc2::unbound};
CachedKey releaseKey{kReleaseTetherAction, jc2::unbound};
CachedKey cancelKey{kCancelReel.action, kCancelReel.defaultKey};

bool InteractionUsesTetherKey(CachedKey& binding)
{
    return controls->occupied(binding.Get(), nullptr);
}

void LogOnce(Trace trace, const char* message)
{
    if (tetherLog.Enabled() && !(InterlockedOr(&observed, trace) & trace))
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
        auto* target = Field<void*>(slot);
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
                LogCallback(entry, "chained to another mod's hook", *entry.next, 0);
        }
    }
    return ready;
}

enum class ScopeKind { Aim, Availability, Fire, Impact };

void TraceCallback(ScopeKind kind)
{
    if (kind == ScopeKind::Aim || !tetherLog.Enabled())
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
    bool statue;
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
const void* launchWire{};
std::atomic<DWORD> wallTapAt{};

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
float stockImpulse{};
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

bool IsGameClass(const void* component, DWORD token)
{
    __try
    {
        using Token = const void*(__cdecl*)();
        using IsClass = bool(__thiscall*)(const void*, const void*);
        const auto isClass = reinterpret_cast<IsClass>(NativeMethod(component, 8));
        return isClass && isClass(component, reinterpret_cast<Token>(Address(token))());
    }
    __except (jc2::AccessFault(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return false;
    }
}

bool IsDamageable(const void* component)
{
    return IsGameClass(component, 0x7db010);
}

// Wire ticks and hook contacts can run off the player thread. Only the player
// thread can dispatch the damage callbacks that replace a destroyed prop.
SRWLOCK statueLock = SRWLOCK_INIT;
jc2::StatuePull statuePulls[2]{};

constexpr DWORD kDamageableToken = 0x6945c0;
constexpr DWORD kDamageControlToken = 0x6ca7a0;
constexpr DWORD kRigidObjectToken = 0x525bb0;

/// <summary>A strong reference taken from one of JC2's weak object links.</summary>
struct SharedRef
{
    const BYTE* owner;
    void* control;
};

void LockLink(const void* link, SharedRef& shared)
{
    using Lock = SharedRef*(__thiscall*)(const void*, SharedRef*);
    reinterpret_cast<Lock>(Address(0x6d4a10))(link, &shared);
}

void ReleaseLink(SharedRef& shared)
{
    using Release = void(__thiscall*)(SharedRef*);
    reinterpret_cast<Release>(Address(0x555bb0))(&shared);
    shared = {};
}

bool IsRigidProp(const BYTE* component)
{
    return (Field<const void*>(component) == Address(0xe3234c) && Field<const void*>(component - 4) == Address(0xebcf04)) ||
           IsGameClass(component, kRigidObjectToken);
}

bool DestroyedOwner(const BYTE* owner)
{
    return jc2::DestroyedAnchor(Field<BYTE>(owner, 0x40), Field<float>(owner, 0xe4), Field<float>(owner, 0xe8));
}

/// <summary>Checks that a rigid part's damage owner is a CDamageable or a CDamageControl.</summary>
bool IsDamageReceiver(const BYTE* owner)
{
    return IsGameClass(owner + 4, kDamageableToken) || IsGameClass(owner + 4, kDamageControlToken);
}

/// <summary>Finds a damage type and amount that destroy <paramref name="owner"/> through its damage filter.</summary>
/// <remarks>Tries rigid impact (5), physics push (2), then explosion (3). Returns 0 when all three are filtered.</remarks>
float LethalDamage(const BYTE* owner, int& type)
{
    using Scale = float(__thiscall*)(const void*, int, float);
    const float health = Field<float>(owner, 0xe8);
    for (const int candidate : {5, 2, 3})
    {
        const auto* entry = owner + 0x78 + candidate * 0xc;
        const float amount = jc2::LethalDamage(Field<float>(entry), Field<float>(entry, 4), Field<WORD>(entry, 8), health);
        if (tetherLog.Enabled())
        {
            char message[180];
            std::snprintf(message, sizeof(message), "Damage type %d filter: threshold %.1f, multiplier %.2f, bypass %u, mode %u.\r\n",
                          candidate, Field<float>(entry), Field<float>(entry, 4), Field<WORD>(entry, 8), Field<WORD>(entry, 10));
            Log(message);
        }
        if (amount > 0 && reinterpret_cast<Scale>(Address(0x843800))(owner, candidate, amount) >= health)
        {
            type = candidate;
            return amount;
        }
    }
    return 0;
}

void LogGeometryStage(const char* when, const BYTE* geometry)
{
    if (!tetherLog.Enabled())
        return;
    const auto* begin = Field<const BYTE*>(geometry, 0xcc);
    const auto* end = Field<const BYTE*>(geometry, 0xd0);
    char message[160];
    std::snprintf(message, sizeof(message), "Geometry %p %s at stage %u of %d.\r\n", geometry, when,
                  Field<WORD>(geometry, 0x140), begin && end >= begin ? static_cast<int>((end - begin) / 8) : -1);
    Log(message);
}

bool DestroyReceiver(const BYTE* object, const BYTE* owner, const char* what);

/// <summary>Destroys the remaining stages of the CGeometryObject that owns a destroyed CDamageControl.</summary>
/// <remarks>The last stage is the rubble model. Stops when a stage does not advance.</remarks>
void FinishGeometry(const BYTE* control)
{
    SharedRef geometry{};
    LockLink(control + 0x11c, geometry);
    __try
    {
        const auto* geo = geometry.owner;
        if (!geo || !geometry.control || Field<const void*>(geo) != Address(0xec178c))
        {
            if (geo)
                Log("The destroyed damage control has no supported geometry owner.\r\n");
            return;
        }
        LogGeometryStage("after the first hit", geo);
        for (int step = 0; step < 8; ++step)
        {
            const auto* begin = Field<const BYTE*>(geo, 0xcc);
            const auto* end = Field<const BYTE*>(geo, 0xd0);
            const unsigned stage = Field<WORD>(geo, 0x140);
            if (!begin || end < begin || stage + 1 >= static_cast<unsigned>((end - begin) / 8))
                break;
            SharedRef next{};
            LockLink(begin + stage * 8, next);
            const bool live = next.owner && next.control && next.owner != control &&
                              Field<const void*>(next.owner) == Address(0xec1854) && !Field<BYTE>(next.owner, 0x40);
            if (live)
                DestroyReceiver(nullptr, next.owner, "geometry stage");
            ReleaseLink(next);
            if (!live || Field<WORD>(geo, 0x140) == stage)
                break;
        }
        LogGeometryStage("finished", geo);
    }
    __finally
    {
        ReleaseLink(geometry);
    }
}

/// <summary>Applies lethal damage to a damage receiver the way a stock impact would.</summary>
/// <param name="object">The rigid object that took the hit, or null for a geometry stage.</param>
bool DestroyReceiver(const BYTE* object, const BYTE* owner, const char* what)
{
    const auto* damage = NativeMethod(owner, 0x54);
    const float health = Field<float>(owner, 0xe8);
    char message[220];
    if ((damage != Address(0x68d3e0) && damage != Address(0x6dc9b0) && damage != Address(0x681480)) ||
        !jc2::CanBreakStatue(Field<BYTE>(owner, 0x40), Field<BYTE>(owner, 0x41), Field<float>(owner, 0xe4), health))
    {
        if (tetherLog.Enabled())
        {
            std::snprintf(message, sizeof(message),
                          "Skipped a protected or unsupported %s owner (vtable %08lX, destroyed %d, invulnerable %d, health %.1f/%.1f).\r\n",
                          what, Field<DWORD>(owner) - reinterpret_cast<DWORD>(image) + kPreferredBase,
                          Field<BYTE>(owner, 0x40), Field<BYTE>(owner, 0x41), health, Field<float>(owner, 0xe4));
            Log(message);
        }
        return false;
    }
    int type{};
    const float amount = LethalDamage(owner, type);
    if (!(amount > 0))
    {
        if (tetherLog.Enabled())
        {
            std::snprintf(message, sizeof(message), "The %s ignores impact, physics and explosion damage.\r\n", what);
            Log(message);
        }
        return false;
    }
    using Damage = float(__thiscall*)(const void*, float, int, int, int);
    const float dealt = reinterpret_cast<Damage>(damage)(owner, amount, type, -1, 1);
    if (dealt > 0 && object)
    {
        using Update = void(__thiscall*)(const void*);
        reinterpret_cast<Update>(Address(0x878d40))(object + 4);
    }
    if (tetherLog.Enabled())
    {
        std::snprintf(message, sizeof(message),
                      "Destroying the %s: type %d damage %.1f dealt %.1f, health %.1f to %.1f (destroyed %d, flags %08lX).\r\n",
                      what, type, amount, dealt, health, Field<float>(owner, 0xe8), Field<BYTE>(owner, 0x40),
                      Field<DWORD>(owner) == reinterpret_cast<DWORD>(Address(0xec1854)) ? Field<DWORD>(owner, 0xf0) : 0ul);
        Log(message);
    }
    if (object && Field<const void*>(owner) == Address(0xec1854) && DestroyedOwner(owner))
        FinishGeometry(owner);
    return DestroyedOwner(owner);
}

/// <summary>A toppled statue that shatters once it lands.</summary>
struct FallingStatue
{
    const BYTE* component;
    const BYTE* owner;
    SharedRef shared;
    jc2::StatueFall fall;
};

FallingStatue fallingStatues[2]{};

void StartFall(const BYTE* component, const void* link, bool linked)
{
    for (const auto& slot : fallingStatues)
        if (slot.component == component)
            return;
    auto& slot = fallingStatues[fallingStatues[0].component != nullptr];
    if (slot.component)
        ReleaseLink(slot.shared);
    slot = {};
    LockLink(link, slot.shared);
    if (!slot.shared.owner)
    {
        ReleaseLink(slot.shared);
        Log("The statue lost its damage owner before it fell.\r\n");
        return;
    }
    slot.component = component;
    slot.owner = linked ? slot.shared.owner : slot.shared.owner - 4;
    slot.fall.Begin(Field<Point>(component, 0x70), GetTickCount());
    Log("The statue broke loose. Waiting for it to land.\r\n");
}

/// <summary>Destroys each tracked statue once it lands or its fall times out.</summary>
/// <remarks>Player controller thread only.</remarks>
void UpdateFallingStatues()
{
    for (auto& slot : fallingStatues)
    {
        if (!slot.component)
            continue;
        bool done = true;
        __try
        {
            if (!IsRigidProp(slot.component) || DestroyedOwner(slot.owner))
                Log("The falling statue was destroyed or unloaded before it landed.\r\n");
            else
            {
                const auto position = Field<Point>(slot.component, 0x70);
                const auto state = slot.fall.Update(position, GetTickCount());
                done = state != jc2::StatueFall::State::Falling;
                if (done)
                {
                    if (tetherLog.Enabled())
                    {
                        char message[200];
                        std::snprintf(message, sizeof(message),
                                      "The statue %s after %lu ms at (%.2f, %.2f, %.2f), %.2f m below its pedestal.\r\n",
                                      state == jc2::StatueFall::State::Landed ? "landed" : "stopped falling",
                                      GetTickCount() - slot.fall.began, position.x, position.y, position.z,
                                      slot.fall.start.y - position.y);
                        Log(message);
                    }
                    DestroyReceiver(slot.component - 4, slot.owner, "statue");
                }
            }
        }
        __except (jc2::AccessFault(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
        {
            Log("Lost the falling statue to an access fault.\r\n");
        }
        if (done)
        {
            ReleaseLink(slot.shared);
            slot = {};
        }
    }
}

const BYTE* PropLink(const BYTE* component)
{
    // The explicit link points to a damage receiver. The immediate parent
    // used by JC2's health check at 0x51e704 points to a component instead.
    const auto* link = component - 4 + 0xd4;
    return Field<const void*>(link, 4) ? link : component + 0x14;
}

bool AnchorBroke(unsigned end, bool destroyed, const char* reason)
{
    const bool broken = anchorDamage.Broken(end, destroyed);
    if (destroyed && !broken && !anchorDamage.reported[end] && tetherLog.Enabled())
    {
        anchorDamage.reported[end] = true;
        char message[160];
        std::snprintf(message, sizeof(message), "Kept anchor %u. %s at attachment.\r\n", end + 1, reason);
        Log(message);
    }
    return broken;
}

bool CheckRigidProp(const jc2::Wire* wire, const std::byte* endpoint, const BYTE* component, jc2::StatuePull pull,
                    unsigned end)
{
    const auto* link = PropLink(component);
    const bool linked = link != component + 0x14;
    if (!Field<const void*>(link, 4))
        return false;
    // Pin the weak damage link across the destruction callbacks.
    SharedRef shared{};
    LockLink(link, shared);
    bool destroyed = linked && !shared.control && AnchorBroke(end, true, "The damage link had expired");
    __try
    {
        const bool requested = pull.Matches(wire, endpoint, component, shared.control, GetTickCount());
        const auto* owner = shared.owner ? (linked ? shared.owner : shared.owner - 4) : nullptr;
        if (owner && IsDamageReceiver(owner))
        {
            if (requested)
                anchorDamage.Broken(end, DestroyedOwner(owner));
            if (requested && pull.statue)
                StartFall(component, link, linked);
            else if (requested)
                DestroyReceiver(component - 4, owner, "structure");
            destroyed = AnchorBroke(end, DestroyedOwner(owner), "The parent was already destroyed");
        }
        else if (requested && tetherLog.Enabled())
        {
            char message[120];
            std::snprintf(message, sizeof(message), "The anchor's damage owner is not damageable (vtable %08lX).\r\n",
                          owner ? Field<DWORD>(owner) - reinterpret_cast<DWORD>(image) + kPreferredBase : 0ul);
            Log(message);
        }
    }
    __finally
    {
        ReleaseLink(shared);
    }
    return destroyed;
}

bool DestroyedEndpoint(const jc2::Wire* wire, const std::byte* endpoint, jc2::StatuePull pull, unsigned end)
{
    __try
    {
        const auto* component = Field<const BYTE*>(endpoint);
        if (!component)
            return false;
        if (IsRigidProp(component))
            return CheckRigidProp(wire, endpoint, component, pull, end);
        // Characters and vehicles inherit CDamageable, separate from CDamageableObject.
        return IsGameClass(component, 0x6945c0) &&
               AnchorBroke(end, DestroyedOwner(component - 4), "The object was already destroyed");
    }
    __except (jc2::AccessFault(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return false;
    }
}

bool IsStatue(const void* component, Point hit)
{
    if (!component || Field<const void*>(component) != Address(0xe3234c))
        return false;
    // CSimpleRigidObject stores its world transform at component + 0x40.
    const auto origin = Field<Point>(component, 0x70);
    return jc2::AtStatue(origin.x, origin.z) && jc2::AtStatue(hit.x, hit.z);
}

void QueuePull(const jc2::StatuePull& request)
{
    const auto* wire = static_cast<const jc2::Wire*>(request.wire);
    AcquireSRWLockExclusive(&statueLock);
    statuePulls[request.endpoint != wire->endpointsBegin] = request;
    ReleaseSRWLockExclusive(&statueLock);
}

void PullAnchor(const jc2::Wire* wire, const std::byte* endpoint, Point from, Point toward, float magnitude, bool finalPulse,
                bool hasConstraint)
{
    const auto* component = Field<const BYTE*>(endpoint);
    if (!component)
        return;
    const auto* object = component - 4;
    const bool statue = IsStatue(component, from);
    if (statue && finalPulse && IsRigidProp(component))
    {
        const auto* link = Field<const void*>(PropLink(component), 4);
        if (link)
            QueuePull({wire, endpoint, component, link, GetTickCount(), magnitude, true});
        else
            Log("The statue has no linked damageable object.\r\n");
    }
    void* body = nullptr;
    if (Field<const void*>(component) == Address(0xe3234c))
        body = Field<void*>(object, 0x90);
    else if (IsDamageable(component))
    {
        const unsigned stage = Field<BYTE>(object, 0x194);
        if (stage < 4)
            body = Field<void*>(object, 0x140 + stage * 0x14);
    }
    else
        return;

    if (statue)
    {
        const auto* reference = Field<const void*>(endpoint, 0x24);
        auto* contact = Field<void*>(endpoint, 0x20);
        if (reference && Field<LONG>(reference, 4) > 0 && contact && NativeMethod(contact, 8) == Address(0x9ac380))
            body = contact;
    }
    if (!body || NativeMethod(body, 0x88) != Address(0x98f6e0) || !Field<const void*>(body, 0x10))
    {
        if (finalPulse)
            Log("No supported rigid body at the tether anchor.\r\n");
        return;
    }
    using Dynamic = bool(__thiscall*)(void*);
    const bool movable = reinterpret_cast<Dynamic>(Address(0x98f6e0))(body);
    if (finalPulse && !statue && !movable && IsRigidProp(component))
    {
        const auto* link = Field<const void*>(PropLink(component), 4);
        if (!structurePull)
            Log("Pull Down Structures is disabled. The fixed anchor keeps its health.\r\n");
        else if (link)
        {
            Log("Requesting destruction of the fixed structure at the anchor.\r\n");
            QueuePull({wire, endpoint, component, link, GetTickCount(), magnitude, false});
        }
        else
            Log("The fixed anchor has no linked damage owner.\r\n");
    }
    float mass = 0;
    if (statue && movable && NativeMethod(body, 8) == Address(0x9ac380))
    {
        using Mass = float(__thiscall*)(void*);
        mass = reinterpret_cast<Mass>(Address(0x9ac380))(body);
        magnitude = jc2::StatueImpulse(magnitude, mass);
        // Pull across the pedestal instead of driving the statue into its base.
        toward.y = std::max(toward.y, from.y);
    }
    const auto impulse = jc2::TugImpulse(from, toward, magnitude);
    if (!impulse.x && !impulse.y && !impulse.z)
        return;
    const auto* link = Field<const void*>(body, 0x24);
    const bool breakable = link && Field<LONG>(link, 4) > 0 && NativeMethod(body, 0x8c) == Address(0x9aa830);
    if (tetherLog.Enabled())
    {
        char message[160];
        std::snprintf(message, sizeof(message), "%s %.1f at the anchor (statue %d, movable %d, breakable %d, statue mass %.1f, height %.2f).\r\n",
                      finalPulse ? "Final pull" : "Pull", magnitude, statue, movable, breakable, mass, from.y);
        Log(message);
    }
    if (movable && (!hasConstraint || breakable || statue))
    {
        using ApplyImpulse = void(__thiscall*)(void*, const Point*, const Point*);
        reinterpret_cast<ApplyImpulse>(Address(0x9c00e0))(body, &impulse, &from);
    }
    // A fixed body ignores point impulses. JC2 forwards impacts to its breakable part separately.
    if (breakable && finalPulse)
    {
        using ImpactPart = void(__thiscall*)(void*, int);
        reinterpret_cast<ImpactPart>(Address(0x9a29e0))(static_cast<BYTE*>(body) + 0x1c,
                                                      static_cast<int>(std::min(magnitude, 32000.0f)));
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
    auto* limit = module ? NativeLengthLimit(module) : nullptr;
    if (!limit || !std::isfinite(*limit) || *limit <= 0)
    {
        module = Field<void*>(first, 0x28);
        limit = module ? NativeLengthLimit(module) : nullptr;
    }
    const bool hasConstraint = limit && std::isfinite(*limit) && *limit > 0;
    if (!retractionStarted)
    {
        retraction.Begin(distance);
        retractLimit = hasConstraint ? *limit : distance;
        retractionStarted = true;
        if (tetherLog.Enabled())
        {
            const auto componentType = [](const std::byte* endpoint) {
                const auto* component = Field<const void*>(endpoint);
                return component ? Field<DWORD>(component) - reinterpret_cast<DWORD>(image) + kPreferredBase : 0u;
            };
            char message[200];
            std::snprintf(message, sizeof(message),
                          "Retracting at %.2f m (limit %.2f m, types %08lX/%08lX, impulse %.2f).\r\n",
                          distance, hasConstraint ? *limit : 0, componentType(first), componentType(second), stockImpulse);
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
    const float pulse = retraction.TakeTug(distance);
    if (pulse > 0)
    {
        const float magnitude = stockImpulse * pulse * retractStrength;
        const bool finalPulse = pulse == jc2::Retraction::kFinalPulse;
        PullAnchor(wire, first, a, b, magnitude, finalPulse, hasConstraint);
        if (wire->IsLivePair() && wire->endpointsBegin == first)
            PullAnchor(wire, second, b, a, magnitude, finalPulse, hasConstraint);
    }
    if (retraction.ShouldSnap())
    {
        InterlockedExchange(reinterpret_cast<volatile LONG*>(&wire->life), 0);
        retractSnap.store(true);
        retractionStarted = false;
        if (tetherLog.Enabled())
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
    if (!tetherLog.Enabled())
        return;
    char message[200];
    std::snprintf(message, sizeof(message),
                  "JC2 ended the tether %s after %.2f s of retraction (closest %.2f m, %.2f s stalled).\r\n",
                  observedAt, retraction.elapsed, retraction.closestDistance, retraction.stalled);
    Log(message);
}

void __fastcall WireTick(void* wire, void*, float dt, void* bounds)
{
    const jc2::HandlerScope handler("IndependentTether::WireTick");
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
    return FlightKeepsPivot(GetModuleHandleW(L"Wingsuit.asi"), "JC2WingsuitKeepsGrapplePivot", player, wire);
}

void __fastcall AnimationEvent(void* observer, void*, const void* event, const void* context)
{
    const jc2::HandlerScope handler("IndependentTether::AnimationEvent");
    const auto native = reinterpret_cast<NativeAnimationEvent>(nextAnimationEvent);
    const auto* owner = static_cast<BYTE*>(observer) - 0x38;
    const auto* observerBytes = static_cast<BYTE*>(observer);
    const auto wallAction = wallShotAction.load();
    using SameEvent = bool(__cdecl*)(const void*, const void*);
    if (event && wallAction && owner == grappleOwner.load())
    {
        const auto sameEvent = reinterpret_cast<SameEvent>(Address(0x4e5be0));
        // A held shot has already hit. The jump must not launch another projectile or cable.
        if (wallReelStarted.load() &&
            (sameEvent(event, observerBytes + 0x910) || sameEvent(event, observerBytes + 0x928)))
        {
            Log("Skipped a duplicate launch cue while reeling to the held anchor.\r\n");
            return;
        }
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
        if (IsDamageable(component))
            return "damageable object";
        return "world object";
    }
    __except (jc2::AccessFault(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return "unknown object";
    }
}

struct VehicleTrace
{
    const void* device{};
    const void* wire{};
    DWORD attached{};
    unsigned movement{};
    bool fromGrip{};
    bool sampled{};
    DWORD nextSample{};
};

thread_local VehicleTrace vehicleTrace;

void TraceVehicleWire(const jc2::Player& player)
{
    if (!vehicleTrace.wire)
        return;
    const auto age = GetTickCount() - vehicleTrace.attached;
    const bool attached = player.device == vehicleTrace.device && ActiveWire(player.device) == vehicleTrace.wire;
    const auto movement = MovementState(player.character);
    const bool sample = vehicleTrace.fromGrip && !vehicleTrace.sampled && age >= 500;
    if (attached && vehicleTrace.fromGrip && age < 220 && age >= vehicleTrace.nextSample)
    {
        vehicleTrace.nextSample = age + 30;
        char detail[192];
        std::snprintf(detail, sizeof(detail),
                      "Reel +%lu ms: state %08X, pose %u, reel %u, life %.3f, wire age %.3f, distance %.2f, grip %p.\r\n",
                      age, movement, Field<unsigned>(player.character, 0xa74), Field<unsigned>(player.device, 0x0c),
                      Field<float>(vehicleTrace.wire, 0x10), Field<float>(vehicleTrace.wire, 8),
                      Field<float>(player.device, 0x20c), Field<const void*>(player.device, 0x210));
        Log(detail);
    }
    if (attached && movement == vehicleTrace.movement && !sample && age < 3000)
        return;
    if (sample)
        vehicleTrace.sampled = true;
    const auto rico = Field<Point>(player.character, 0x18c);
    char message[180];
    std::snprintf(message, sizeof(message),
                  "%s wire %p %s after %lu ms, movement %08X, Rico at (%.2f, %.2f, %.2f).\r\n",
                  vehicleTrace.fromGrip ? "Reel" : "Vehicle",
                  vehicleTrace.wire, attached ? "active" : "ended", age, movement, rico.x, rico.y, rico.z);
    Log(message);
    vehicleTrace.movement = movement;
    if (!attached || age >= 3000)
        vehicleTrace = {};
}

void LogAnchor(const char* label, const char* kind, const void* object, const Point& hit, const void* character)
{
    if (!tetherLog.Enabled())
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
        launchWire = ActiveWire(player.device);
        if (SendCharacterEvent(player.character, 0x1196f64, 0)) // ACT_REELED_FIRE_HOOK
        {
            replayWire.store(wire);
            // Mode 5 releases the previous cable at takeoff, before the hook-hit event.
            const auto release = reinterpret_cast<ReleaseWire>(Address(0x7504b0));
            if (jc2::ReleaseWallWire(player.device, launchWire, release))
            {
                launchWire = ActiveWire(player.device) == launchWire ? launchWire : nullptr;
                Log("Requested the previous wall wire release at takeoff.\r\n");
            }
            else
                Log("Wall launch accepted without a releasable original wire.\r\n");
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
        if (tetherLog.Enabled() && movement != lastWallLaunchState)
        {
            char message[118];
            std::snprintf(message, sizeof(message), "Wall grapple launch entered movement state %08lX.\r\n",
                          static_cast<unsigned long>(movement));
            Log(message);
            lastWallLaunchState = movement;
        }
        const auto* active = ActiveWire(player.device);
        if (active && active != launchWire)
        {
            Log("A new wire took priority over the parked wall grapple.\r\n");
            if (active == parkedAnchor.wire)
            {
                parkedAnchor = {};
                parkedDevice = nullptr;
            }
            else
                DestroyParkedAnchor();
            wallReelStarted.store(0);
            wallShotAction.store(nullptr);
            return;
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

    // Follow the native release order without sending detach events into the new reel.
    using ReleaseGrip = void(__thiscall*)(void*);
    const auto grip = jc2::ReleaseMovingGrip(player.device, reinterpret_cast<ReleaseGrip>(Address(0x5f7d60)));
    if (grip == jc2::GripRelease::Incomplete)
    {
        if (!started)
            wallReelStarted.store(GetTickCount());
        replayWire.store(wire);
        LogOnce(IncompleteGrip, "Waiting for the moving grapple grip to finish initializing.\r\n");
        return;
    }
    if (grip == jc2::GripRelease::Released)
        Log("Released the moving grapple grip before switching wires.\r\n");
    if (ActiveWire(player.device))
    {
        using RemoveWire = void(__thiscall*)(void*);
        reinterpret_cast<RemoveWire>(Address(0x766090))(player.device);
    }
    if (waitingForHook)
    {
        // The native wall-flight action clears the launch pose on entering the wait state.
        if (Field<const void*>(player.device, 0x210))
        {
            reinterpret_cast<ReleaseWire>(Address(0x59aef0))(player.device);
            Log("Cleared the previous static grip before the new reel.\r\n");
        }
        *reinterpret_cast<unsigned*>(static_cast<BYTE*>(const_cast<void*>(player.character)) + 0xa74) = 0;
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
        if (!accepted || ActiveWire(player.device) != wire)
        {
            Log("The movement layer removed the parked wire during the reel transition.\r\n");
            return;
        }
        if (tetherLog.Enabled())
        {
            vehicleTrace = {player.device, wire, GetTickCount(), MovementState(player.character), true};
            const auto rico = Field<Point>(player.character, 0x18c);
            char message[156];
            std::snprintf(message, sizeof(message),
                          "Parked hook accepted. Movement %08X, reel %u, wire %p, life %.3f. Rico at (%.2f, %.2f, %.2f).\r\n",
                          vehicleTrace.movement, Field<unsigned>(player.device, 0x0c), wire,
                          Field<float>(wire, 0x10), rico.x, rico.y, rico.z);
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
    const auto parachute = GetModuleHandleW(L"ParachuteImprovements.asi");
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
    if (tetherLog.Enabled())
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
            // A tap has already committed to a single anchor. Deliver the hit in its native movement frame.
            if (releasedBeforeContact.load() && !wallShotAction.load() &&
                GetCurrentThreadId() == static_cast<DWORD>(InterlockedCompareExchange(&gameThread, 0, 0)))
            {
                const auto player = LocalPlayer();
                const auto parachute = GetModuleHandleW(L"ParachuteImprovements.asi");
                if (player.device == grappleImpactDevice && player.character == grappleOwner.load() &&
                    !WingsuitKeepsPivot(player, wire) &&
                    !FlightKeepsPivot(parachute, "JC2WingsuitKeepsGrapplePivot", player, wire) &&
                    !FlightKeepsPivot(parachute, "JC2ParachuteKeepsGrapplePivot", player, wire))
                {
                    deliveredWire.store(wire);
                    Log("Grapple was released in flight. Sending the reel at impact.\r\n");
                    return reinterpret_cast<NativeEvent>(next)(layer, event);
                }
            }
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
    const jc2::HandlerScope handler("IndependentTether::UpperBodyEvent");
    return DispatchHookEvent(layer, event, nextUpperBodyEvent);
}

bool __fastcall MovementEvent(void* layer, void*, const void* event)
{
    const jc2::HandlerScope handler("IndependentTether::MovementEvent");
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

    cancelReelKey = cancelKey.Get();
    cancelReelPressed = InputPhase(input, kCrouchAction) == 2 || (cancelReelKey == kLeftControlKey && pressed);
}

bool WantsReelCancel()
{
    const auto own = [](const char* text, unsigned length) {
        return length == sizeof(kCancelReelPrompt) - 1 && std::memcmp(text, kCancelReelPrompt, length) == 0;
    };
    if (cancelReelKey == UINT_MAX || controls->occupied(cancelReelKey, own))
        return false;
    if (cancelReelPressed)
    {
        cancelReelPressed = false;
        return true;
    }
    controls->prompt(kCancelReel, kCancelReelPrompt);
    return false;
}

bool CanCancelPlayerWire(const jc2::Player& player, const jc2::Wire* wire)
{
    return wire && wire->vtable == Address(kWireVtable) && wire->IsLivePair() &&
           wire != deferredWire.load() && wire != dualShotWire.load() && wire != parkedAnchor.wire &&
           !IsCompletedPair(ReadWireList(player.device), wire);
}

bool IsReeling(unsigned movement)
{
    return std::any_of(std::begin(kReelStates), std::end(kReelStates),
        [movement](std::uint32_t state) { return movement == Field<unsigned>(Address(state)); });
}

bool LocalReel(const BYTE* owner)
{
    return reelWeaponsInstalled && reelWeaponsEnabled && owner && jc2::ReadGameplayState(image).Active() &&
        LocalPlayer().character == owner && IsReeling(MovementState(owner));
}

/// Reel selector call sites, in the order InstallReelWeapons patches them.
enum ReelSite { FirePermission, SwitchPermission, SelectPermission, EquipSite, ReelSiteCount };
constexpr DWORD kReelSites[ReelSiteCount]{0x5dd4b7, 0x5dd561, 0x5dd802, 0x5dd81c};
constexpr DWORD kReelStock[ReelSiteCount]{0x605b80, 0x6ff620, 0x80f930, 0x54bce0};
/// Callee each reel hook forwards to: the stock function, or another mod's hook found at the site.
void* reelNext[ReelSiteCount]{};
void* nextReelUpdate{};

template<ReelSite Site>
bool __fastcall ReelPermission(BYTE* owner, void*)
{
    using Check = bool(__thiscall*)(BYTE*);
    return LocalReel(owner) || reinterpret_cast<Check>(reelNext[Site])(owner);
}

bool __fastcall EquipReelWeapon(BYTE* owner, void*, unsigned slot, bool force)
{
    using Equip = bool(__thiscall*)(BYTE*, unsigned, bool);
    const auto equip = reinterpret_cast<Equip>(reelNext[EquipSite]);
    const bool reelSlot = slot >= 1 && slot <= 4 && LocalReel(owner);
    const bool equipped = equip(owner, slot, force || reelSlot);
    if (reelSlot && equipped)
        Log("Accepted a weapon switch during the reel.\r\n");
    return equipped;
}

using ReelUpdate = bool(__thiscall*)(BYTE*, BYTE* const*, BYTE*, float);
constexpr DWORD kReelUpdate = 0x6b8890;
constexpr DWORD kReelUpdateSlot = 0xec7850;

bool __fastcall UpdateReel(BYTE* reel, void*, BYTE* const* actor, BYTE* input, float dt)
{
    using UpdateSelector = void(__thiscall*)(BYTE*, BYTE*, BYTE*);
    auto* owner = actor && *actor ? *actor - 0xf0 : nullptr;
    // The active pull already updates the selector.
    if (input && Field<unsigned>(reel, 0x34) != 1 && LocalReel(owner) &&
        Field<BYTE*>(owner, 0x484) && Field<BYTE*>(owner, 0xa34))
    {
        for (const unsigned action : {0x72u, 0x73u, 0x74u, 0x75u, 0x11u, 0x12u})
        {
            if (InputPhase(input, action) != 2)
                continue;
            reinterpret_cast<UpdateSelector>(Address(0x5dd210))(reel + 0x54, owner, input);
            Log("Forwarded weapon input to the native reel selector.\r\n");
            break;
        }
    }
    return reinterpret_cast<ReelUpdate>(nextReelUpdate)(reel, actor, input, dt);
}

/// Returns the callee of the CALL or JMP at a site, or the stock callee when the site holds another instruction.
void* CallTarget(DWORD site, DWORD stock)
{
    const BYTE* bytes = Address(site);
    if (bytes[0] != 0xe8 && bytes[0] != 0xe9)
        return Address(stock);
    std::int32_t displacement{};
    std::memcpy(&displacement, bytes + 1, sizeof(displacement));
    return const_cast<BYTE*>(bytes) + 5 + displacement;
}

void LogChain(const char* name, DWORD site, const void* target)
{
    char line[160];
    std::snprintf(line, sizeof(line), "%s at %08lX already leads to %p. Chained to it.\r\n", name,
                  static_cast<unsigned long>(site), target);
    Log(line);
}

bool InstallReelWeapons()
{
    auto** slot = reinterpret_cast<void**>(Address(kReelUpdateSlot));
    auto* hook = reinterpret_cast<void*>(&UpdateReel);
    auto* current = *slot;
    if (current != Address(kReelUpdate))
        LogChain("Reel update callback", kReelUpdateSlot, current);
    nextReelUpdate = current;
    for (int site = 0; site < ReelSiteCount; ++site)
    {
        reelNext[site] = CallTarget(kReelSites[site], kReelStock[site]);
        if (reelNext[site] != Address(kReelStock[site]))
            LogChain("Reel selector call", kReelSites[site], reelNext[site]);
    }
    if (!jc2::ReplaceCallback(slot, current, hook))
        return false;
    // These calls belong to the stock selector, so movement permissions elsewhere stay intact.
    jc2::Patch calls[]{
        {kReelSites[FirePermission], reinterpret_cast<const void*>(&ReelPermission<FirePermission>), 0xe8, {}, 5},
        {kReelSites[SwitchPermission], reinterpret_cast<const void*>(&ReelPermission<SwitchPermission>), 0xe8, {}, 5},
        {kReelSites[SelectPermission], reinterpret_cast<const void*>(&ReelPermission<SelectPermission>), 0xe8, {}, 5},
        {kReelSites[EquipSite], reinterpret_cast<const void*>(&EquipReelWeapon), 0xe8, {}, 5},
    };
    jc2::HookTiming timing;
    if (!jc2::WriteGameplayPatches(image, calls, true, timing))
    {
        jc2::ReplaceCallback(slot, hook, current);
        return false;
    }
    reelWeaponsInstalled = true;
    return true;
}

// ReleaseWire may leave the reel state active until the next movement update.
struct ReelDrop
{
    const void* owner{};
    const void* wire{};
    DWORD started{};

    void Update(const jc2::Player& player)
    {
        if (!owner)
            return;
        const auto* active = ActiveWire(player.device);
        if (player.character != owner || GetTickCount() - started > 350 || (active && active != wire) ||
            !Field<const void*>(owner, 0x48c))
        {
            owner = nullptr;
            return;
        }
        const auto state = MovementState(owner);
        if (IsReeling(state))
            return;
        owner = nullptr;
        const auto falling = GetModuleHandleW(L"FallingControl.asi");
        using Resume = void(__cdecl*)(const void*);
        const auto resume = falling ? reinterpret_cast<Resume>(GetProcAddress(falling, "JC2ResumeReelFall")) : nullptr;
        char message[128];
        std::snprintf(message, sizeof(message), "Reel release entered state %08X. Falling Control support %u.\r\n",
                      state, resume ? 1u : 0u);
        Log(message);
        if (resume)
            resume(player.character);
    }
};

void UpdateNativeReelCancel(const jc2::Player& player)
{
    static ReelDrop drop;
    drop.Update(player);
    if (cancelReelKey == UINT_MAX || !Field<const void*>(player.character, 0x48c))
        return;
    const auto* wire = static_cast<const jc2::Wire*>(ActiveWire(player.device));
    if (!CanCancelPlayerWire(player, wire) || WingsuitKeepsPivot(player, wire))
        return;

    const bool reeling = IsReeling(MovementState(player.character));
    using InParachute = bool(__thiscall*)(const void*);
    const bool canopy = reinterpret_cast<InParachute>(Address(0x76fc30))(player.character);
    if ((reeling || canopy) && WantsReelCancel())
    {
        reinterpret_cast<ReleaseWire>(Address(0x7504b0))(player.device);
        if (!canopy)
        {
            drop = {player.character, wire, GetTickCount()};
            drop.Update(player);
        }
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
        stockImpulse = wire ? Field<float>(player.device, 0xe4) : 0;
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
    const jc2::HandlerScope handler("IndependentTether::UpdateFire");
    const auto native = reinterpret_cast<NativeUpdateFire>(nextFireUpdate);
    if (grappleAction.load() != action)
        return native(action, reference, input, dt);

    const auto player = LocalPlayer();
    if (!player.device || player.character != grappleOwner.load() ||
        player.character != CharacterFromInterface(Field<const void*>(reference)))
        return native(action, reference, input, dt);

    auto& mode = *reinterpret_cast<unsigned*>(static_cast<BYTE*>(action) + 0x38);
    const auto phase = InputPhase(input, Field<unsigned>(action, 0x24));
    if (mode == FireFromWall && !Field<BYTE>(action, 0x33))
    {
        const DWORD now = GetTickCount();
        const auto shot = jc2::ChooseGripShot(phase, now - grapplePressedAt.load());
        if (shot == jc2::GripShot::Wait)
            return false;
        if (shot == jc2::GripShot::Native)
        {
            // Let JC2 own the jump, projectile, impact and reel as one action.
            grappleAction.store(nullptr);
            if (tetherLog.Enabled())
                wallTapAt.store(now);
            Log("Wall tap. Using the native wall launch and impact.\r\n");
            return native(action, reference, input, dt);
        }
        grapplePressedAt.store(now);
        Log("Wall hold. Firing the first tether anchor.\r\n");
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
        (!wire && GetTickCount() - grapplePressedAt.load() < flightTimeout.load())))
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
        if (deliveredWire.exchange(nullptr) != wire)
            replayWire.store(wire);
        return true;
    }
    return native(action, reference, input, dt);
}

bool __fastcall CanFire(void* action, void*, const void* characterInterface)
{
    const jc2::HandlerScope handler("IndependentTether::CanFire");
    const WireScope scope(LocalPlayer(), CharacterFromInterface(characterInterface), ScopeKind::Availability);
    return reinterpret_cast<NativeCanFire>(nextCanFire)(action, characterInterface);
}

void __fastcall Fire(void* action, void*, const void* characterReference)
{
    const jc2::HandlerScope handler("IndependentTether::Fire");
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
        deliveredWire.store(nullptr);
        flightTimeout.store(jc2::PlayerGrappleRange(owner).FlightTimeout());
        wallTapAt.store(0);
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
    const bool trace = tetherLog.Enabled() && local && hit;
    const auto* expected = dualShotWire.load();
    const auto* hitObject = local && hit && object ? Field<const void*>(object) : nullptr;
    const auto position = local && hit ? Field<Point>(hit) : Point{};
    const bool statueHit = hitObject && hit && IsStatue(static_cast<const BYTE*>(hitObject) + 4, position);
    const auto* kind = trace ? (statueHit ? "Baby Panay statue" : AnchorKind(hitObject)) : nullptr;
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
    const bool joining = local && expected && before == expected;
    bool firstStatue = false;
    if (joining)
    {
        AcquireSRWLockShared(&firstAnchorContactLock);
        firstStatue = firstAnchorContact.wire == before && firstAnchorContact.statue;
        ReleaseSRWLockShared(&firstAnchorContactLock);
    }
    const bool statuePair = joining && (firstStatue || statueHit);
    const bool tug = jc2::UseInitialTug(initialTug, statueTug, firstStatue, statueHit);
    if (joining && (!tug || statuePair))
    {
        // A statue gets its own pulse after both anchors join. Avoid a second impulse on the other end.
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
            SaveFirstAnchorContact({hit ? landedWire : nullptr, position, hitObject == nullptr, statueHit});
            deferredWire.store(landedWire);
            if (!releasedBeforeContact.load())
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
    const bool completed = local && before && !after.wire &&
                           IsCompletedPair(ReadWireList(player.device), before);
    if (completed)
        ++pairGeneration;
    if (completed && statuePair)
    {
        Log(tug ? "Tugging the statue on attachment.\r\n" : "The statue is waiting for manual retraction.\r\n");
        if (tug)
        {
            const auto* wire = static_cast<const jc2::Wire*>(before);
            const auto* first = wire->endpointsBegin;
            const auto* second = first + jc2::kEndpointSize;
            Point a{}, b{};
            if (ReadEndpointPosition(first, a) && ReadEndpointPosition(second, b))
            {
                const float magnitude = Field<float>(player.device, 0xe4) * jc2::Retraction::kFinalPulse;
                if (firstStatue)
                    PullAnchor(wire, first, a, b, magnitude, true, false);
                if (statueHit && wire->IsLivePair() && wire->endpointsBegin == first)
                    PullAnchor(wire, second, b, a, magnitude, true, false);
            }
        }
    }
    if (trace)
    {
        if (completed)
            LogAnchor("Second anchor", kind, hitObject, position, owner);
        else if (expected && before == expected && !after.wire)
        {
            Log("The stock second shot ended without a completed pair.\r\n");
        }
        else if (!grappleImpactDevice && after.wire && after.wire != before)
            LogAnchor("Player grapple", kind, hitObject, position, owner);
    }
    if (trace && controllerThread && after.wire && after.wire != before)
    {
        const DWORD tap = wallTapAt.exchange(0);
        const bool fromGrip = tap && GetTickCount() - tap < flightTimeout.load() + 1000;
        if (fromGrip || !std::strcmp(kind, "vehicle"))
            vehicleTrace = {player.device, after.wire, GetTickCount(), MovementState(owner), fromGrip};
    }
    landedWire = previousWire;
    grappleImpactDevice = previousDevice;
}

void __fastcall Impact(void* hook, void*, void* hit, void* object, void* contact)
{
    const jc2::HandlerScope handler("IndependentTether::Impact");
    ProcessHookContact(hook, hit, object, [&] {
        reinterpret_cast<NativeImpact>(nextImpact)(hook, hit, object, contact);
    });
}

void __fastcall WorldImpact(void* hook, void*, void* hit)
{
    const jc2::HandlerScope handler("IndependentTether::WorldImpact");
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

/// <summary>Applies settings saved in the Mods menu once the player is not reeling or retracting.</summary>
/// <remarks>Player controller thread only.</remarks>
void RefreshSettings(const jc2::Player& player)
{
    settingsPending |= liveSettings.Changed();
    if (!settingsPending || settingsPath.empty() || retractWire.load() || IsReeling(MovementState(player.character)))
        return;
    settingsPending = false;
    if (!ReadLiveSettings(settingsPath.c_str()) || !tetherLog.Enabled())
        return;
    char message[320];
    std::snprintf(message, sizeof(message),
                  "Applied saved settings: retraction %d, cancel reel %d, reel weapons %d, initial tug %d, statue tug %d, "
                  "pull down structures %d, speed %.2f, strength %.2f.\r\n",
                  retractionEnabled.load(), cancelReelEnabled.load(), reelWeaponsEnabled.load(), initialTug.load(),
                  statueTug.load(), structurePull.load(), retractSpeed.load(), retractStrength.load());
    Log(message);
}

void __fastcall UpdateAim(void* controller, void*)
{
    const jc2::HandlerScope handler("IndependentTether::UpdateAim");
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
        const jc2::HandlerScope next("IndependentTether::NextAim");
        nativeAim(controller);
        return;
    }
    if (player.device && owner == player.character)
    {
        AttachReleaseTiming(owner);
        ReplayHookHit(player);
        TraceVehicleWire(player);
        if (parkedAnchor.wire && (parkedDevice != player.device ||
            (!wallShotAction.load() && parkedAnchor.wire != dualShotWire.load() &&
             parkedAnchor.wire != replayWire.load() && parkedAnchor.wire != deferredWire.load())))
            DestroyParkedAnchor();
        auto* input = TetherInput(owner);
        const bool onGameThread = GetCurrentThreadId() ==
            static_cast<DWORD>(InterlockedCompareExchange(&gameThread, 0, 0));
        if (onGameThread)
        {
            RefreshSettings(player);
            UpdateFallingStatues();
            if (cancelReelEnabled)
                SampleReelCancel(input);
        }
        const bool detachPressed = InputPhase(input, kReleaseTetherAction) == 2;
        const bool releaseBlocked = detachPressed && InteractionUsesTetherKey(releaseKey);
        if (releaseBlocked)
            LogOnce(ReleaseInteraction, "A native HUD interaction took priority over Release Tether.\r\n");
        else if (detachPressed)
            pendingRelease.store(player.device);
        if (retractionEnabled && onGameThread)
        {
            const auto phase = InputPhase(input, kRetractTetherAction);
            const bool retractHeld = phase == 2 || phase == 3;
            const bool retractBlocked = retractHeld && InteractionUsesTetherKey(retractKey);
            if (retractBlocked)
                LogOnce(RetractInteraction, "A native HUD interaction took priority over Retract Tether.\r\n");
            SelectRetraction(player, (!detachPressed || releaseBlocked) && retractHeld && !retractBlocked);
            if (!jc2::PlayRetractionAudio(TetherSoundSystem(), Field<Point>(owner, 0x18c), retractSound.load(),
                                         retractSnap.exchange(false), &Log))
                LogOnce(MissingGrappleAudio, "Could not start or update the native grapple sound event.\r\n");
        }
        if (onGameThread && !scoped && TryAcquireSRWLockExclusive(&wireLock))
        {
            const bool manual = pendingRelease.exchange(nullptr) == player.device;
            const auto list = ReadWireList(player.device);
            const auto* node = jc2::FindLivePair(list, Address(kWireVtable));
            if (node && node->wire != ActiveWire(player.device))
            {
                const auto* wire = node->wire;
                const auto* first = wire->endpointsBegin;
                anchorDamage.Select(wire, first, pairGeneration.load());
                AcquireSRWLockExclusive(&statueLock);
                const jc2::StatuePull pulls[]{statuePulls[0], statuePulls[1]};
                statuePulls[0] = statuePulls[1] = {};
                ReleaseSRWLockExclusive(&statueLock);
                const std::byte* destroyed = !manual && DestroyedEndpoint(wire, first, pulls[0], 0) ? first : nullptr;
                if (!manual && IsCompletedPair(ReadWireList(player.device), wire) && wire->endpointsBegin == first &&
                    DestroyedEndpoint(wire, first + jc2::kEndpointSize, pulls[1], 1) && !destroyed)
                    destroyed = first + jc2::kEndpointSize;
                Point snapAt = Field<Point>(owner, 0x18c);
                if (destroyed && wire->IsLivePair() && wire->endpointsBegin == first)
                    ReadEndpointPosition(destroyed, snapAt);
                const auto current = ReadWireList(player.device);
                if ((manual || destroyed) && jc2::FindLivePair(current, Address(kWireVtable)) == node &&
                    node->wire == wire && wire->endpointsBegin == first &&
                    jc2::PausePair(current, Address(kWireVtable)).wire)
                {
                    Log(manual ? "Released the completed tether.\r\n" : destroyed == first ?
                        "Released the tether after the first anchor broke.\r\n" :
                        "Released the tether after the second anchor broke.\r\n");
                    // Stock plays the dual-hook detach when a tether breaks. A destroyed anchor breaks it here instead.
                    if (destroyed)
                        Log(jc2::PlayRetractionAudio(TetherSoundSystem(), snapAt, -1.0f, true, &Log)
                            ? "Played the tether snap at the destroyed anchor.\r\n"
                            : "Could not play the tether snap at the destroyed anchor.\r\n");
                }
            }
            else
                anchorDamage = {};
            ReleaseSRWLockExclusive(&wireLock);
        }
    }
    const WireScope scope(player, owner, ScopeKind::Aim);
    if (cancelReelEnabled && scope.Acquired() && !localImpactRunning.load() &&
        GetCurrentThreadId() == static_cast<DWORD>(InterlockedCompareExchange(&gameThread, 0, 0)))
    {
        const jc2::HandlerScope cancel("IndependentTether::ReelCancel");
        UpdateNativeReelCancel(player);
    }
    {
        const jc2::HandlerScope next("IndependentTether::NextAim");
        nativeAim(controller);
    }
    if (player.device && owner == player.character)
    {
        const jc2::HandlerScope preview("IndependentTether::WirePreview");
        UpdateWirePreview(player);
    }
}


bool WaitForPlayer()
{
    static const void* previousDevice{};
    const auto player = LocalPlayer();
    if (!player.device || player.device != previousDevice)
    {
        previousDevice = player.device;
        return true;
    }

    controls = jc2::GetControlsV2();
    if (!controls)
    {
        Log("Independent Tether requires Asset Composition 0.11.0 or later.\r\n");
        return false;
    }
    const Callback aim[]{{"Aim", 0xe4cd68, kAim, reinterpret_cast<void*>(&UpdateAim), &nextAim}};
    Log(InstallCallbacks(aim)
        ? "Live player found. Waiting for the native player controller update.\r\n"
        : "Independent Tether: player controller callback slot is unavailable.\r\n");
    Log(InstallReelWeapons() ? "Reel weapon switching attached.\r\n"
                             : "Could not write the reel weapon selector hooks.\r\n");
    return false;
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
    Log("Independent Tether " JC2_TETHER_VERSION ": waiting for a live player controller.\r\n");
    const auto schedule = jc2::WorkerScheduler();
    if (!schedule)
    {
        Log("Independent Tether requires Asset Composition 0.11.0 or later.\r\n");
        return;
    }
    if (!initialTug)
        Log("The initial tug is disabled for non-statue tethers.\r\n");
    Log(statueTug ? "Statues tug on attachment.\r\n" : "Statues require manual retraction.\r\n");
    Log(retractionEnabled ? "Tether retraction is enabled.\r\n" : "Tether retraction is disabled in the INI.\r\n");
    Log(cancelReelEnabled ? "Cancel Reel uses the Crouch binding.\r\n" : "Cancel Reel is disabled in the INI.\r\n");
    if (!schedule("IndependentTether::WaitForPlayer", WaitForPlayer, 50))
        Log("Could not schedule the player readiness check.\r\n");
}
