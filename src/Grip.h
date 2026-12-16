#pragma once

#include "PlayerLookup.h"

namespace jc2
{
inline bool GripReady(const void* device)
{
    // Native teardown dereferences both rigid bodies on moving grips.
    return !Field<BYTE>(device, 0x28c) ||
           (Field<const void*>(device, 0x294) && Field<const void*>(device, 0x2a4));
}

template<class Release>
bool ReleaseWallWire(void* device, const void* original, Release release)
{
    if (!original || Field<const void*>(device, 0x128) != original || !GripReady(device))
        return false;
    release(device);
    return true;
}

enum class GripRelease { Static, Released, Incomplete };

template<class Release>
GripRelease ReleaseMovingGrip(void* device, Release release)
{
    auto* bytes = static_cast<BYTE*>(device);
    if (!bytes[0x28c])
        return GripRelease::Static;

    if (!GripReady(device))
        return GripRelease::Incomplete;

    release(bytes + 0x270);
    bytes[0x2ad] = 0;
    return GripRelease::Released;
}
}
