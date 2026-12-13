#pragma once

namespace jc2
{
struct Point
{
    float x, y, z;
};

bool PlayRetractionAudio(void* eventSystem, const Point& position, float strain, bool snapped,
                         bool playerHasGrapple, void (*log)(const char*));
}
