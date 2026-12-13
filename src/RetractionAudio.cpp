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
constexpr unsigned kPlaying = 8;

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
        return getEvent && getInfo && getState && getListener && getParameter && setValue &&
               setPosition && setPitch && setEventVolume &&
               getChannelGroup && getGroupVolume && setGroupVolume && start && stop;
    }
};

void* currentSystem;
void* reel;
bool waitingForPlayerReel;
bool lostReel;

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
                         bool playerHasGrapple, void (*log)(const char*))
{
    if (eventSystem != currentSystem)
    {
        currentSystem = eventSystem;
        reel = nullptr;
    }
    if (!eventSystem)
        return strain < 0.0f && !snapped;
    if (!reel && strain < 0.0f && !snapped)
    {
        waitingForPlayerReel = lostReel = false;
        return true;
    }

    static const HMODULE mixer = GetModuleHandleW(L"fmodex.dll");
    static const EventApi api{
        Export<decltype(EventApi::getEvent)>("_FMOD_EventSystem_GetEvent@16"),
        Export<decltype(EventApi::getInfo)>("_FMOD_Event_GetInfo@16"),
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
        waitingForPlayerReel = lostReel = false;
        return !snapped || Snap(api, eventSystem, position);
    }

    Point listener{};
    if (api.getListener(eventSystem, 0, &listener, nullptr, nullptr, nullptr) != 0)
        listener = position;
    if (reel)
    {
        unsigned state{};
        if (api.getState(reel, &state) == 0 && (state & kPlaying) &&
            api.setPosition(reel, &listener, nullptr, nullptr) == 0 && UpdateReel(api, reel, strain))
            return true;
        api.stop(reel, 1);
        reel = nullptr;
        if (!lostReel)
        {
            log("FMOD stopped the tether reel before release. Trying to reacquire it.\r\n");
            lostReel = true;
        }
    }

    // Give the single native voice to Rico's reel only while he has a player grapple.
    if (playerHasGrapple)
    {
        void* description{};
        EventInfo info{};
        if (api.getEvent(eventSystem, kReelEvent, kInfoOnly, &description) != 0 || !description ||
            api.getInfo(description, nullptr, nullptr, &info) != 0)
            return false;
        if (info.activeInstances > 0)
        {
            if (!waitingForPlayerReel)
                log("The tether reel is waiting for Rico's native grapple reel.\r\n");
            waitingForPlayerReel = true;
            return true;
        }
    }

    void* event{};
    void* parameter{};
    if (api.getEvent(eventSystem, kReelEvent, 0, &event) != 0 ||
        !event || api.getParameter(event, "speed", &parameter) != 0 || !parameter)
        return false;
    SetFocus(api, event);
    // Keep the audible reel mix and raise the pitch of the whole loop as tension builds.
    if (api.setPosition(event, &listener, nullptr, nullptr) != 0 ||
        api.setValue(parameter, 18.0f) != 0 || !UpdateReel(api, event, strain) ||
        api.start(event) != 0)
        return false;
    reel = event;
    if (!lostReel)
        log("Started the native tether reel at the listener.\r\n");
    waitingForPlayerReel = false;
    return true;
}
}
