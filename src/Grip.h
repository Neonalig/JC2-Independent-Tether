#pragma once

#include "PlayerLookup.h"

namespace jc2
{
enum class GripRelease { Static, Released, Incomplete };

template<class Release>
GripRelease ReleaseMovingGrip(void* device, Release release)
{
    auto* bytes = static_cast<BYTE*>(device);
    if (!bytes[0x28c])
        return GripRelease::Static;

    // The native grip teardown dereferences both rigid bodies.
    if (!Field<const void*>(device, 0x294) || !Field<const void*>(device, 0x2a4))
        return GripRelease::Incomplete;

    release(bytes + 0x270);
    bytes[0x2ad] = 0;
    return GripRelease::Released;
}
}
