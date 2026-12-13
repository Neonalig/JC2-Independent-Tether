#include "RetractionAudio.h"

#include <Windows.h>

#include <algorithm>

namespace jc2
{
namespace
{
constexpr char kReelEvent[] = "Parachute/grappling_hook/grappling_reel_loop";
constexpr unsigned kInfoOnly = 4;
constexpr unsigned kPitchOctaves = 1;

struct EventInfo
{
    int unused[4];
    int activeInstances;
    int remaining[27];
};

template<class Function>
Function Export(const char* name)
{
    return reinterpret_cast<Function>(GetProcAddress(GetModuleHandleW(L"fmod_event.dll"), name));
}

struct EventApi
{
    int (WINAPI* getEvent)(void*, const char*, unsigned, void**);
    int (WINAPI* getInfo)(void*, int*, const char**, EventInfo*);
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
        return getEvent && getInfo && getParameter && setValue && setPosition && setPitch && setEventVolume &&
               getChannelGroup && getGroupVolume && setGroupVolume && start && stop;
    }
};

void* currentSystem;
void* reel;

bool UpdateReel(const EventApi& api, void* event, const Point& position, float strain)
{
    if (api.setPosition(event, &position, nullptr, nullptr) != 0 ||
        api.setPitch(event, 0.75f * strain, kPitchOctaves) != 0 ||
        api.setEventVolume(event, 1.0f) != 0)
        return false;
    if (strain == 0.0f)
        return true;

    // FMOD caps event gain at unity. Apply the boost to this instance's channel group.
    void* group{};
    float volume{};
    return api.getChannelGroup(event, &group) == 0 && group &&
           api.getGroupVolume(group, &volume) == 0 &&
           api.setGroupVolume(group, std::min(1.0f, volume * (1.0f + 2.0f * strain))) == 0;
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

bool PlayRetractionAudio(void* eventSystem, const Point& position, float strain, bool snapped)
{
    if (eventSystem != currentSystem)
    {
        currentSystem = eventSystem;
        reel = nullptr;
    }
    if (!eventSystem)
        return strain < 0.0f && !snapped;
    if (!reel && strain < 0.0f && !snapped)
        return true;

    static const HMODULE mixer = GetModuleHandleW(L"fmodex.dll");
    static const EventApi api{
        Export<decltype(EventApi::getEvent)>("_FMOD_EventSystem_GetEvent@16"),
        Export<decltype(EventApi::getInfo)>("_FMOD_Event_GetInfo@16"),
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
        return !snapped || Snap(api, eventSystem, position);
    }

    if (reel)
    {
        if (UpdateReel(api, reel, position, strain))
            return true;
        api.stop(reel, 1);
        reel = nullptr;
    }

    // This event has one voice. Rico's own reel takes precedence when both are reeling.
    void* description{};
    EventInfo info{};
    if (api.getEvent(eventSystem, kReelEvent, kInfoOnly, &description) != 0 || !description ||
        api.getInfo(description, nullptr, nullptr, &info) != 0)
        return false;
    if (info.activeInstances > 0)
        return true;

    void* event{};
    void* parameter{};
    if (api.getEvent(eventSystem, kReelEvent, 0, &event) != 0 ||
        !event || api.getParameter(event, "speed", &parameter) != 0 || !parameter)
        return false;
    SetFocus(api, event);
    // Keep the audible reel mix and raise the pitch of the whole loop as tension builds.
    if (api.setValue(parameter, 18.0f) != 0 || !UpdateReel(api, event, position, 0.0f) ||
        api.start(event) != 0)
        return false;
    reel = event;
    return true;
}
}
