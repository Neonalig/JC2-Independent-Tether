#include "PlayerLookup.h"
#include "WireList.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <cstring>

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
constexpr unsigned kReleaseTetherAction = 0x50;

using NativeAim = void(__thiscall*)(void*);
using NativeCanFire = bool(__thiscall*)(void*, const void*);
using NativeFire = void(__thiscall*)(void*, const void*);
using NativeImpact = void(__thiscall*)(void*, void*, void*, void*);
using NativeActionUpdate = bool(__thiscall*)(void*, const void*, void*, float);
using NativeInput = const void*(__thiscall*)(void*, unsigned);
using NativeWireUpdate = void(__thiscall*)(jc2::Wire*, float, const void*);

BYTE* image;
HANDLE logFile = INVALID_HANDLE_VALUE;
bool loggingEnabled = true;
volatile LONG initialized;
volatile LONG observed;
volatile LONG gameplayInstall;
volatile LONG gameThread;
SRWLOCK wireLock = SRWLOCK_INIT;
thread_local bool scoped;
void* nextAim;
void* nextCanFire;
void* nextFire;
void* nextImpact;
void* nextFireUpdate;
void* nextWireUpdate;
std::atomic<bool> gestureReady{false};
std::atomic<void*> pendingRelease{nullptr};
std::atomic<jc2::Wire*> pendingWireTrace{nullptr};

struct Vec3
{
    float x, y, z;

    bool operator==(const Vec3& other) const
    {
        return x == other.x && y == other.y && z == other.z;
    }
};

struct GrappleGesture
{
    const void* character;
    void* device;
    void* action;
    void* firstAnchor;
    Vec3 firstAim;
    bool firing;
};

SRWLOCK gestureLock = SRWLOCK_INIT;
GrappleGesture gesture{};

enum class GrappleMode : unsigned
{
    AlignShot = 1,
    LaunchShot = 2,
    GroundFlight = 3,
    GroundShot = 4,
    WallShot = 5,
    WallFlight = 6,
    Attached = 8,
    DirectFlight = 10
};

struct ReleasedGrapple
{
    const void* character;
    void* device;
    void* first;
    void* second;
};

ReleasedGrapple releasedGrapple{};

enum Trace : LONG
{
    UnreadablePlayer = 1 << 0,
    LocalAvailability = 1 << 1,
    LocalFire = 1 << 2,
    LocalImpact = 1 << 3,
    Overlap = 1 << 4,
    LocalFireUpdate = 1 << 5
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

private:
    void* device{};
    jc2::PausedWire saved{};
    bool impact{};
};

const void* CharacterFromInterface(const void* interface)
{
    return interface ? static_cast<const BYTE*>(interface) - 0xf0 : nullptr;
}

const void* CharacterFromReference(const void* reference)
{
    return CharacterFromInterface(Field<const void*>(reference));
}

unsigned InputPhase(void* input, unsigned action)
{
    if (!input)
        return 0;
    const auto* state = reinterpret_cast<NativeInput>(Address(0x984140))(input, action);
    return state ? Field<BYTE>(state, 3) & 7 : 0;
}

bool ReleaseTetherPressed(const void* character)
{
    __try
    {
        const auto* inputManager = Field<const void*>(Address(0x1196074));
        if (!inputManager)
            return false;
        const unsigned context = Field<unsigned>(inputManager, 0x164);
        if (context == 2 || context == 3)
            return false;

        const auto* manager = Field<const void*>(Address(kPlayerManager));
        const auto* entry = manager ? Field<const void*>(manager, 0x3570) : nullptr;
        if (!entry || Field<const void*>(entry, 0x48) != character)
            return false;
        const auto* input = Field<const void*>(entry, 0x188);
        return input && InputPhase(Field<void*>(input, 4), kReleaseTetherAction) == 2;
    }
    __except (jc2::AccessFault(GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return false;
    }
}

void*& TargetSlot(void* device)
{
    return *reinterpret_cast<void**>(static_cast<BYTE*>(device) + 0x214);
}

Vec3 AnchorPosition(const void* anchor)
{
    using Position = void(__thiscall*)(const void*, Vec3*);
    Vec3 point{};
    reinterpret_cast<Position>(Address(0x5eb3f0))(anchor, &point);
    return point;
}

void PrepareAnchor(void* anchor)
{
    struct ShapeRef
    {
        void* object;
        void* control;
    };

    struct alignas(16) Transform
    {
        float values[16];
    };

    using ResolveShape = void(__thiscall*)(const void*, ShapeRef*);
    using ReleaseShape = void(__thiscall*)(ShapeRef*);
    using ShapeTransform = void(__thiscall*)(void*, Transform*, bool);
    using Invert = void(__thiscall*)(Transform*);
    using TransformPoint = void(__cdecl*)(Vec3*, const Vec3*, const Transform*);

    auto* shape = static_cast<BYTE*>(anchor) + 0x20;
    ShapeRef strong{};
    reinterpret_cast<ResolveShape>(Address(0x6d4a10))(shape, &strong);
    if (strong.object)
    {
        // Aim targets carry an entity-local point. The wire renderer also reads a shape-local point.
        BYTE entityAnchor[jc2::kEndpointSize];
        std::memcpy(entityAnchor, anchor, sizeof(entityAnchor));
        std::memset(entityAnchor + 0x20, 0, sizeof(ShapeRef));
        const auto world = AnchorPosition(entityAnchor);
        Transform transform{};
        const auto* vtable = Field<const void*>(strong.object);
        Field<ShapeTransform>(vtable, 0x38)(strong.object, &transform, true);
        reinterpret_cast<Invert>(Address(0x4d00e0))(&transform);
        auto* local = reinterpret_cast<Vec3*>(static_cast<BYTE*>(anchor) + 0x14);
        reinterpret_cast<TransformPoint>(Address(0x4d8970))(local, &world, &transform);
    }
    reinterpret_cast<ReleaseShape>(Address(0x555bb0))(&strong);
}

void* TakeTarget(void* device)
{
    using ResolveTarget = void(__thiscall*)(void*);
    auto& target = TargetSlot(device);
    if (!target)
        reinterpret_cast<ResolveTarget>(Address(0x76f1d0))(device);
    auto* anchor = target;
    target = nullptr;
    if (anchor)
        PrepareAnchor(anchor);
    return anchor;
}

void* SampleTarget(void* device)
{
    auto& slot = TargetSlot(device);
    auto* saved = slot;
    slot = nullptr;
    auto* anchor = TakeTarget(device);
    slot = saved;
    return anchor;
}

void DestroyTarget(void* target)
{
    if (!target)
        return;
    using Destroy = void(__thiscall*)(void*);
    using Free = void(__cdecl*)(void*);
    reinterpret_cast<Destroy>(Address(0x5fc140))(target);
    reinterpret_cast<Free>(Address(0x440350))(target);
}

bool SeparateAnchors(void* first, void* second)
{
    if (!second)
        return false;
    const auto a = AnchorPosition(first);
    const auto b = AnchorPosition(second);
    const float x = a.x - b.x;
    const float y = a.y - b.y;
    const float z = a.z - b.z;
    const float distance = x * x + y * y + z * z;
    return std::isfinite(distance) && distance > Field<float>(Address(0xeba07c));
}

bool ConnectAnchors(void* device, void* first, void* second)
{
    using Allocate = void*(__cdecl*)(std::size_t);
    using Construct = jc2::Wire*(__thiscall*)(void*, float);
    using Append = void(__thiscall*)(jc2::Wire*, void*, float, bool);
    using Delete = void(__thiscall*)(jc2::Wire*, unsigned);
    using MakeNode = jc2::WireNode*(__thiscall*)(void*, jc2::WireNode*, jc2::WireNode*, jc2::Wire**);
    using IncrementCount = void(__thiscall*)(void*, unsigned);

    auto* list = static_cast<BYTE*>(device) + 0x11c;
    auto* sentinel = Field<jc2::WireNode*>(list, 4);
    if (!sentinel || !sentinel->previous || Field<unsigned>(list, 8) >= jc2::kMaxWireNodes)
        return false;

    auto* storage = reinterpret_cast<Allocate>(Address(0x444ae0))(0x50);
    if (!storage)
        return false;
    auto* wire = reinterpret_cast<Construct>(Address(0x686690))(storage, Field<float>(device, 0xd8));
    const auto append = reinterpret_cast<Append>(Address(0x83dc00));
    const auto strength = Field<float>(device, 0xdc);
    append(wire, first, strength, false);
    append(wire, second, strength, true);
    if (!wire->IsLivePair())
    {
        reinterpret_cast<Delete>(Address(0x56b250))(wire, 1);
        return false;
    }

    auto* previous = sentinel->previous;
    auto* node = reinterpret_cast<MakeNode>(Address(0x933960))(list, sentinel, previous, &wire);
    if (!node)
    {
        reinterpret_cast<Delete>(Address(0x56b250))(wire, 1);
        return false;
    }
    jc2::PausePair(ReadWireList(device), Address(kWireVtable));
    reinterpret_cast<IncrementCount>(Address(0x4784e0))(list, 1);
    sentinel->previous = node;
    previous->next = node;
    if (loggingEnabled && nextWireUpdate)
        pendingWireTrace.store(wire);
    return true;
}

void __fastcall UpdateWire(jc2::Wire* wire, void*, float dt, const void* bounds)
{
    auto* expected = wire;
    const bool trace = pendingWireTrace.compare_exchange_strong(expected, nullptr);
    reinterpret_cast<NativeWireUpdate>(nextWireUpdate)(wire, dt, bounds);
    if (trace)
    {
        char message[160];
        const auto begin = Field<std::uintptr_t>(wire, 0x34);
        const auto end = Field<std::uintptr_t>(wire, 0x38);
        const auto points = begin && end >= begin ? (end - begin) / sizeof(Vec3) : 0;
        std::snprintf(message, sizeof(message), "First tether tick produced %u render points. Tether is %s.\r\n",
                      static_cast<unsigned>(points), wire->IsLivePair() ? "live" : "expired");
        Log(message);
    }
}

Vec3* PlayerAim(const void* character)
{
    auto* aim = Field<BYTE*>(character, 0xa34);
    return aim ? reinterpret_cast<Vec3*>(aim + 0x44) : nullptr;
}

Vec3* ControllerAim(const void* character)
{
    const auto* manager = Field<const void*>(Address(kPlayerManager));
    const auto* entry = manager ? Field<const void*>(manager, 0x3570) : nullptr;
    if (!entry || Field<const void*>(entry, 0x48) != character)
        return nullptr;
    auto* aim = Field<BYTE*>(entry, 0x184);
    return aim ? reinterpret_cast<Vec3*>(aim + 0x44) : nullptr;
}

bool IsLaunchMode(GrappleMode mode)
{
    return mode == GrappleMode::AlignShot || mode == GrappleMode::LaunchShot ||
           mode == GrappleMode::GroundShot || mode == GrappleMode::WallShot || mode == GrappleMode::Attached;
}

bool FireNativeShot(NativeActionUpdate native, const jc2::Player& player, Vec3 firstAim,
                    void* action, const void* reference, void* input, float dt)
{
    const WireScope scope(player, player.character, ScopeKind::Aim);
    auto& mode = *reinterpret_cast<GrappleMode*>(static_cast<BYTE*>(action) + 0x38);
    if (mode == GrappleMode::Attached)
    {
        using Detach = void(__thiscall*)(void*);
        reinterpret_cast<Detach>(Address(0x7504b0))(player.device);
        mode = GrappleMode::GroundShot;
    }

    auto* aim = PlayerAim(player.character);
    if (!aim || !std::isfinite(firstAim.x) || !std::isfinite(firstAim.y) || !std::isfinite(firstAim.z))
        return native(action, reference, input, dt);

    auto* controllerAim = ControllerAim(player.character);
    const Vec3 liveControllerAim = controllerAim ? *controllerAim : Vec3{};
    const Vec3 liveAim = *aim;
    if (controllerAim)
        *controllerAim = firstAim;
    *aim = firstAim;
    const bool finished = native(action, reference, input, dt);
    if (mode == GrappleMode::GroundFlight || mode == GrappleMode::WallFlight || mode == GrappleMode::DirectFlight)
        Log("The stock grapple action entered projectile flight.\r\n");
    if (*aim == firstAim)
        *aim = liveAim;
    if (controllerAim && *controllerAim == firstAim)
        *controllerAim = liveControllerAim;
    return finished;
}

bool __fastcall CanFire(void* action, void*, const void* characterInterface)
{
    const WireScope scope(LocalPlayer(), CharacterFromInterface(characterInterface), ScopeKind::Availability);
    return reinterpret_cast<NativeCanFire>(nextCanFire)(action, characterInterface);
}

void __fastcall Fire(void* action, void*, const void* characterReference)
{
    const auto player = LocalPlayer();
    const auto* owner = CharacterFromReference(characterReference);
    const WireScope scope(player, owner, ScopeKind::Fire);
    const auto native = reinterpret_cast<NativeFire>(nextFire);
    if (!gestureReady.load() || !player.device || player.character != owner)
    {
        native(action, characterReference);
        return;
    }

    if (!TryAcquireSRWLockExclusive(&gestureLock))
    {
        Log("Skipped a grapple press while the previous gesture was being processed.\r\n");
        return;
    }

    DestroyTarget(gesture.firstAnchor);
    gesture = {};
    const bool busy = TargetSlot(player.device) != nullptr;
    native(action, characterReference);
    const auto* aim = PlayerAim(player.character);
    if (aim && Field<BYTE>(action, 0x31) && !Field<BYTE>(action, 0x33))
    {
        auto* anchor = busy ? SampleTarget(player.device) : TakeTarget(player.device);
        gesture = {player.character, player.device, action, anchor, *aim, false};
        Log(gesture.firstAnchor ? "Grapple held. Captured the first anchor without firing.\r\n"
                                : "Grapple held with no valid first anchor.\r\n");
    }
    ReleaseSRWLockExclusive(&gestureLock);
}

bool __fastcall UpdateFire(void* action, void*, const void* characterReference, void* input, float dt)
{
    const auto native = reinterpret_cast<NativeActionUpdate>(nextFireUpdate);
    const auto player = LocalPlayer();
    if (!player.device || player.character != CharacterFromReference(characterReference))
        return native(action, characterReference, input, dt);

    LogOnce(LocalFireUpdate, "The native grapple action update is dispatching local input.\r\n");
    if (!TryAcquireSRWLockExclusive(&gestureLock))
        return false;

    if (gesture.action != action || gesture.character != player.character || gesture.device != player.device)
    {
        ReleaseSRWLockExclusive(&gestureLock);
        return native(action, characterReference, input, dt);
    }

    if (Field<BYTE>(action, 0x33))
    {
        DestroyTarget(gesture.firstAnchor);
        gesture = {};
        ReleaseSRWLockExclusive(&gestureLock);
        return native(action, characterReference, input, dt);
    }

    if (gesture.firing)
    {
        const auto aim = gesture.firstAim;
        const bool launching = IsLaunchMode(Field<GrappleMode>(action, 0x38));
        if (!launching)
            gesture = {};
        ReleaseSRWLockExclusive(&gestureLock);
        return launching ? FireNativeShot(native, player, aim, action, characterReference, input, dt)
                         : native(action, characterReference, input, dt);
    }

    const unsigned phase = InputPhase(input, Field<unsigned>(action, 0x24));
    if (!input || phase == 2 || phase == 3 || releasedGrapple.first)
    {
        ReleaseSRWLockExclusive(&gestureLock);
        return false;
    }

    auto* first = gesture.firstAnchor;
    auto* second = first ? SampleTarget(player.device) : nullptr;
    if (!first || !SeparateAnchors(first, second))
    {
        Log(!first ? "No first tether anchor. Firing the native grapple on release.\r\n"
                   : second ? "Both tether samples matched. Firing the native grapple on release.\r\n"
                            : "No second tether anchor. Firing the native grapple on release.\r\n");
        const auto aim = gesture.firstAim;
        gesture.firstAnchor = nullptr;
        gesture.firing = true;
        DestroyTarget(second);
        DestroyTarget(first);
        ReleaseSRWLockExclusive(&gestureLock);
        return FireNativeShot(native, player, aim, action, characterReference, input, dt);
    }
    releasedGrapple = {player.character, player.device, first, second};
    gesture = {};
    ReleaseSRWLockExclusive(&gestureLock);

    using Finish = void(__thiscall*)(void*, const void*, void*);
    reinterpret_cast<Finish>(Address(0x5fbff0))(action, player.character, player.device);
    return true;
}

void CommitGrapple(const jc2::Player& player)
{
    if (scoped || !TryAcquireSRWLockExclusive(&wireLock))
        return;
    if (!TryAcquireSRWLockExclusive(&gestureLock))
    {
        ReleaseSRWLockExclusive(&wireLock);
        return;
    }
    const auto released = releasedGrapple;
    releasedGrapple = {};
    if (gesture.action && (gesture.device != player.device || gesture.character != player.character))
    {
        DestroyTarget(gesture.firstAnchor);
        gesture = {};
    }
    ReleaseSRWLockExclusive(&gestureLock);

    scoped = true;
    if (released.first && released.device == player.device && released.character == player.character)
    {
        if (ConnectAnchors(player.device, released.first, released.second))
            Log("Grapple released. Created a wire with two endpoints.\r\n");
        else
            Log("The game could not create a tether. Kept the existing lines.\r\n");
    }
    DestroyTarget(released.second);
    DestroyTarget(released.first);
    scoped = false;
    ReleaseSRWLockExclusive(&wireLock);
}

void __fastcall Impact(void* hook, void*, void* hit, void* object, void* contact)
{
    const WireScope scope(LocalPlayer(), Field<const void*>(hook, 0xe4), ScopeKind::Impact);
    reinterpret_cast<NativeImpact>(nextImpact)(hook, hit, object, contact);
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
        };
        const bool ready = InstallCallbacks(callbacks, ARRAYSIZE(callbacks));
        if (ready)
        {
            const Callback fireUpdate{
                "Fire update", 0xec3af0, 0x61d6b0, reinterpret_cast<void*>(&UpdateFire), &nextFireUpdate};
            const bool installed = InstallCallbacks(&fireUpdate, 1);
            gestureReady.store(installed);
            Log(installed ? "Grapple release dispatcher attached.\r\n"
                          : "The grapple release dispatcher slot is unavailable.\r\n");
            if (installed && loggingEnabled)
            {
                const Callback wireUpdate{
                    "Wire update", 0xeba9d4, 0x6a72e0, reinterpret_cast<void*>(&UpdateWire), &nextWireUpdate};
                InstallCallbacks(&wireUpdate, 1);
            }
        }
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
        if (ReleaseTetherPressed(owner))
            pendingRelease.store(player.device);
        if (pendingRelease.load() && !scoped && TryAcquireSRWLockExclusive(&wireLock))
        {
            if (pendingRelease.exchange(nullptr) == player.device)
            {
                // Expiring a completed pair leaves the separate Rico wire alone.
                const auto released = jc2::PausePair(ReadWireList(player.device), Address(kWireVtable));
                Log(released.wire ? "Released the completed tether with the keybind.\r\n"
                                  : "Release Tether pressed with no live tether.\r\n");
            }
            ReleaseSRWLockExclusive(&wireLock);
        }
    }
    {
        const WireScope scope(player, owner, ScopeKind::Aim);
        nativeAim(controller);
    }
    if (player.device && owner == player.character)
    {
        const auto current = LocalPlayer();
        if (current.character == owner && current.device == player.device)
            CommitGrapple(current);
    }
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

    const Callback aim{"Aim", 0xe4cd68, kAim, reinterpret_cast<void*>(&UpdateAim), &nextAim};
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

    Log("Independent Tether 0.1.9 preview: waiting for a live player controller.\r\n");
    const HANDLE worker = CreateThread(nullptr, 0, WaitForPlayer, nullptr, 0, nullptr);
    if (worker)
        CloseHandle(worker);
    else
        Log("Independent Tether: could not start the player readiness check.\r\n");
}
