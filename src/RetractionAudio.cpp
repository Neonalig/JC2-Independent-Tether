#include "RetractionAudio.h"

#include <Windows.h>
#include <xaudio2.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace jc2
{
namespace
{
constexpr unsigned SampleRate = 24000;
constexpr float Pi = 3.14159265f;
IXAudio2SourceVoice* motor{};
IXAudio2SourceVoice* snap{};
bool initialized;
std::array<std::int16_t, SampleRate / 10> motorSamples;
std::array<std::int16_t, SampleRate / 5> snapSamples;

void Initialize()
{
    initialized = true;
    const struct ComApartment
    {
        HRESULT status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ~ComApartment()
        {
            if (SUCCEEDED(status))
                CoUninitialize();
        }
    } apartment;
    if (FAILED(apartment.status) && apartment.status != RPC_E_CHANGED_MODE)
        return;
    const auto library = LoadLibraryExW(L"xaudio2_9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library)
        return;
    using CreateAudio = HRESULT(WINAPI*)(IXAudio2**, UINT32, XAUDIO2_PROCESSOR);
    const auto proc = GetProcAddress(library, "XAudio2Create");
    CreateAudio create{};
    static_assert(sizeof(create) == sizeof(proc));
    std::memcpy(&create, &proc, sizeof(create));
    IXAudio2* engine{};
    if (!create || FAILED(create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR)))
    {
        FreeLibrary(library);
        return;
    }

    IXAudio2MasteringVoice* output{};
    const WAVEFORMATEX format{WAVE_FORMAT_PCM, 1, SampleRate, SampleRate * 2, 2, 16, 0};
    if (FAILED(engine->CreateMasteringVoice(&output)) ||
        FAILED(engine->CreateSourceVoice(&motor, &format)) ||
        FAILED(engine->CreateSourceVoice(&snap, &format)))
    {
        if (motor)
            motor->DestroyVoice();
        if (output)
            output->DestroyVoice();
        motor = nullptr;
        engine->Release();
        FreeLibrary(library);
        return;
    }

    for (unsigned i = 0; i < motorSamples.size(); ++i)
    {
        const float t = static_cast<float>(i) / SampleRate;
        const float pulse = 0.6f + 0.35f * std::cos(2 * Pi * 60 * t);
        motorSamples[i] = static_cast<std::int16_t>(
            pulse * (1800 * std::sin(2 * Pi * 440 * t) + 1100 * std::sin(2 * Pi * 630 * t)));
    }
    std::uint32_t noise = 7369;
    for (unsigned i = 0; i < snapSamples.size(); ++i)
    {
        const float t = static_cast<float>(i) / SampleRate;
        noise = noise * 1664525u + 1013904223u;
        const float crack = static_cast<float>(noise >> 16) / 32768.0f - 1.0f;
        snapSamples[i] = static_cast<std::int16_t>(11000 * crack * std::exp(-58 * t) +
                                                   4400 * std::sin(2 * Pi * 220 * t) * std::exp(-27 * t));
    }
    motor->Start();
    snap->Start();
}

template <std::size_t Count>
void Queue(IXAudio2SourceVoice* voice, const std::array<std::int16_t, Count>& samples)
{
    XAUDIO2_BUFFER buffer{};
    buffer.pAudioData = reinterpret_cast<const BYTE*>(samples.data());
    buffer.AudioBytes = static_cast<UINT32>(sizeof(samples));
    voice->SubmitSourceBuffer(&buffer);
}
}

void PlayRetractionAudio(float strain, bool snapped)
{
    if (!initialized && (strain >= 0 || snapped))
        Initialize();
    if (!motor)
        return;
    if (snapped || strain < 0)
    {
        motor->SetVolume(0);
        motor->FlushSourceBuffers();
        if (snapped)
            Queue(snap, snapSamples);
        return;
    }
    motor->SetFrequencyRatio(0.85f + 1.25f * strain);
    motor->SetVolume(0.56f + 0.44f * strain);
    XAUDIO2_VOICE_STATE state{};
    motor->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
    if (state.BuffersQueued < 2)
        Queue(motor, motorSamples);
}
}
