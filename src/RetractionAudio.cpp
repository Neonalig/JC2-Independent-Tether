#include "RetractionAudio.h"

#include <Windows.h>

namespace jc2
{
namespace
{
constexpr char kReelEvent[] = "Parachute/grappling_hook/grappling_reel_loop";
constexpr unsigned kInfoOnly = 4;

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
    int (WINAPI* start)(void*);
    int (WINAPI* stop)(void*, int);

    bool Available() const
    {
        return getEvent && getInfo && getParameter && setValue && setPosition && start && stop;
    }
};

void* currentSystem;
void* reel;
void* speed;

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
        speed = nullptr;
    }
    if (!eventSystem)
        return strain < 0.0f && !snapped;
    if (!reel && strain < 0.0f && !snapped)
        return true;

    static const EventApi api{
        Export<decltype(EventApi::getEvent)>("_FMOD_EventSystem_GetEvent@16"),
        Export<decltype(EventApi::getInfo)>("_FMOD_Event_GetInfo@16"),
        Export<decltype(EventApi::getParameter)>("_FMOD_Event_GetParameter@12"),
        Export<decltype(EventApi::setValue)>("_FMOD_EventParameter_SetValue@8"),
        Export<decltype(EventApi::setPosition)>("_FMOD_Event_Set3DAttributes@16"),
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
        speed = nullptr;
        return !snapped || Snap(api, eventSystem, position);
    }

    // The stock event's speed parameter mixes its reel layers on a 0-80 scale.
    const float reelSpeed = 18.0f + 62.0f * strain;
    if (reel)
    {
        if (api.setPosition(reel, &position, nullptr, nullptr) == 0 && api.setValue(speed, reelSpeed) == 0)
            return true;
        api.stop(reel, 1);
        reel = nullptr;
        speed = nullptr;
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
    api.setPosition(event, &position, nullptr, nullptr);
    SetFocus(api, event);
    if (api.setValue(parameter, reelSpeed) != 0 || api.start(event) != 0)
        return false;
    reel = event;
    speed = parameter;
    return true;
}
}
