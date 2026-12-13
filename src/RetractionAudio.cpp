#include "RetractionAudio.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>

namespace jc2
{
namespace
{
constexpr char kReelProject[] = "TetherMod";
constexpr char kReelEvent[] = "TetherMod/grappling_hook/grappling_reel_loop";
constexpr unsigned kPitchOctaves = 1;
constexpr unsigned kPlaying = 8;
constexpr DWORD kGrappleProjectOffset = 0x68e800;
constexpr DWORD kGrappleProjectSize = 0x5000;

struct LoadInfo
{
    unsigned size;
    unsigned defaults[2];
    unsigned memoryLength;
};

template<class Function>
Function Export(const char* name)
{
    return reinterpret_cast<Function>(GetProcAddress(GetModuleHandleW(L"fmod_event.dll"), name));
}

struct EventApi
{
    int (WINAPI* getEvent)(void*, const char*, unsigned, void**);
    int (WINAPI* getProject)(void*, const char*, void**);
    int (WINAPI* loadProject)(void*, const char*, LoadInfo*, void**);
    int (WINAPI* getState)(void*, unsigned*);
    int (WINAPI* getListener)(void*, int, Point*, Point*, Point*, Point*);
    int (WINAPI* getParameter)(void*, const char*, void**);
    int (WINAPI* setValue)(void*, float);
    int (WINAPI* setPosition)(void*, const Point*, const Point*, const Point*);
    int (WINAPI* setPitch)(void*, float, unsigned);
    int (WINAPI* setEventVolume)(void*, float);
    int (WINAPI* getChannelGroup)(void*, void**);
    int (WINAPI* getGroupVolume)(void*, float*);
    int (WINAPI* setGroupVolume)(void*, float);
    int (WINAPI* start)(void*);
    int (WINAPI* stop)(void*, int);

    bool Available() const
    {
        return getEvent && getProject && loadProject && getState && getListener && getParameter && setValue &&
               setPosition && setPitch && setEventVolume &&
               getChannelGroup && getGroupVolume && setGroupVolume && start && stop;
    }
};

void* currentSystem;
void* reel;
DWORD reelStarted;
bool lostReel;

std::array<char, kGrappleProjectSize> ReadGrappleProject()
{
    WCHAR path[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (!length || length >= ARRAYSIZE(path))
        return {};
    auto* filename = std::wcsrchr(path, L'\\');
    if (!filename || wcscpy_s(filename + 1, ARRAYSIZE(path) - (filename + 1 - path),
                              L"archives_win32\\pc0.arc") != 0)
        return {};

    const HANDLE archive = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (archive == INVALID_HANDLE_VALUE)
        return {};
    LARGE_INTEGER offset{};
    offset.QuadPart = kGrappleProjectOffset;
    std::array<char, kGrappleProjectSize> project{};
    DWORD read{};
    const bool loaded = SetFilePointerEx(archive, offset, nullptr, FILE_BEGIN) &&
        ReadFile(archive, project.data(), kGrappleProjectSize, &read, nullptr) && read == kGrappleProjectSize;
    CloseHandle(archive);
    constexpr char header[] = "FEV1\0\0;\0\x34\x05\0\0\x54\x06\0\0\x0a\0\0\0Parachute";
    if (!loaded || std::memcmp(project.data(), header, sizeof(header)) != 0)
        return {};
    std::uint64_t fingerprint = 0xcbf29ce484222325;
    for (const unsigned char value : project)
        fingerprint = (fingerprint ^ value) * 0x100000001b3;
    if (fingerprint != 0x8052724a4fea8248)
        return {};

    // Rename the project in memory. Its stock events and wave-bank references stay intact.
    std::memcpy(project.data() + sizeof(header) - sizeof(kReelProject), kReelProject, sizeof(kReelProject));
    return project;
}

bool HaveReelProject(const EventApi& api, void* system)
{
    void* project{};
    if (api.getProject(system, kReelProject, &project) == 0 && project)
        return true;
    static const auto data = ReadGrappleProject();
    LoadInfo info{sizeof(LoadInfo), {}, kGrappleProjectSize};
    return data[0] && api.loadProject(system, data.data(), &info, &project) == 0 && project;
}

bool UpdateReel(const EventApi& api, void* event, float strain)
{
    if (api.setPitch(event, 0.75f * strain, kPitchOctaves) != 0 ||
        api.setEventVolume(event, 1.0f) != 0)
        return false;
    if (strain == 0.0f)
        return true;

    // FMOD caps event gain at unity. Apply the boost to this instance's channel group.
    void* group{};
    float volume{};
    if (api.getChannelGroup(event, &group) == 0 && group &&
        api.getGroupVolume(group, &volume) == 0)
        api.setGroupVolume(group, std::min(1.0f, volume * (1.0f + 2.0f * strain)));
    return true;
}

void SetFocus(const EventApi& api, void* event)
{
    void* focus{};
    if (api.getParameter(event, "focus", &focus) == 0 && focus)
        api.setValue(focus, 1.0f);
}

bool Snap(const EventApi& api, void* system, const Point& position)
{
    void* event{};
    if (api.getEvent(system, "Parachute/grappling_hook/grappling_detatch_dual", 0, &event) != 0 || !event)
        return false;
    api.setPosition(event, &position, nullptr, nullptr);
    SetFocus(api, event);
    return api.start(event) == 0;
}
}

bool PlayRetractionAudio(void* eventSystem, const Point& position, float strain, bool snapped,
                         void (*log)(const char*))
{
    if (eventSystem != currentSystem)
    {
        currentSystem = eventSystem;
        reel = nullptr;
    }
    if (!eventSystem)
        return strain < 0.0f && !snapped;
    if (!std::isfinite(strain))
        strain = -1.0f;
    if (!reel && strain < 0.0f && !snapped)
    {
        lostReel = false;
        return true;
    }

    static const HMODULE mixer = GetModuleHandleW(L"fmodex.dll");
    static const EventApi api{
        Export<decltype(EventApi::getEvent)>("_FMOD_EventSystem_GetEvent@16"),
        Export<decltype(EventApi::getProject)>("_FMOD_EventSystem_GetProject@12"),
        Export<decltype(EventApi::loadProject)>("_FMOD_EventSystem_Load@16"),
        Export<decltype(EventApi::getState)>("_FMOD_Event_GetState@8"),
        Export<decltype(EventApi::getListener)>("_FMOD_EventSystem_Get3DListenerAttributes@24"),
        Export<decltype(EventApi::getParameter)>("_FMOD_Event_GetParameter@12"),
        Export<decltype(EventApi::setValue)>("_FMOD_EventParameter_SetValue@8"),
        Export<decltype(EventApi::setPosition)>("_FMOD_Event_Set3DAttributes@16"),
        Export<decltype(EventApi::setPitch)>("_FMOD_Event_SetPitch@12"),
        Export<decltype(EventApi::setEventVolume)>("_FMOD_Event_SetVolume@8"),
        Export<decltype(EventApi::getChannelGroup)>("_FMOD_Event_GetChannelGroup@8"),
        reinterpret_cast<decltype(EventApi::getGroupVolume)>(GetProcAddress(mixer, "FMOD_ChannelGroup_GetVolume")),
        reinterpret_cast<decltype(EventApi::setGroupVolume)>(GetProcAddress(mixer, "FMOD_ChannelGroup_SetVolume")),
        Export<decltype(EventApi::start)>("_FMOD_Event_Start@4"),
        Export<decltype(EventApi::stop)>("_FMOD_Event_Stop@8")
    };
    if (!api.Available())
        return false;
    if (strain < 0.0f || snapped)
    {
        if (reel)
            api.stop(reel, 1);
        reel = nullptr;
        lostReel = false;
        return !snapped || Snap(api, eventSystem, position);
    }

    Point listener{};
    if (api.getListener(eventSystem, 0, &listener, nullptr, nullptr, nullptr) != 0)
        listener = position;
    if (reel)
    {
        unsigned state{};
        if (api.getState(reel, &state) == 0 &&
            ((state & kPlaying) || GetTickCount() - reelStarted < 120))
        {
            api.setPosition(reel, &listener, nullptr, nullptr);
            return UpdateReel(api, reel, strain);
        }
        api.stop(reel, 1);
        reel = nullptr;
        if (!lostReel)
        {
            log("FMOD stopped the tether reel before release. Trying to reacquire it.\r\n");
            lostReel = true;
        }
    }

    void* event{};
    void* parameter{};
    if (!HaveReelProject(api, eventSystem) || api.getEvent(eventSystem, kReelEvent, 0, &event) != 0 ||
        !event || api.getParameter(event, "speed", &parameter) != 0 || !parameter)
        return false;
    SetFocus(api, event);
    // Keep the audible reel mix and raise the pitch of the whole loop as tension builds.
    if (api.setPosition(event, &listener, nullptr, nullptr) != 0 ||
        api.setValue(parameter, 18.0f) != 0 || !UpdateReel(api, event, strain) ||
        api.start(event) != 0)
        return false;
    reel = event;
    reelStarted = GetTickCount();
    if (!lostReel)
        log("Started the independent voice for the stock grapple reel.\r\n");
    return true;
}
}
