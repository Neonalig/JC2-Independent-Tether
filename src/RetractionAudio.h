#pragma once

namespace jc2
{
struct Point
{
    float x, y, z;
};

bool PlayRetractionAudio(void* eventSystem, const Point& position, float strain, bool snapped,
                         void (*log)(const char*));
}
