#include "RetractionAudio.h"

#include <Windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <xaudio2.h>

#include <algorithm>
#include <cstring>
#include <cwchar>
#include <vector>

namespace jc2
{
namespace
{
using Microsoft::WRL::ComPtr;

struct Clip
{
    std::vector<BYTE> pcm;
    WAVEFORMATEX format{};
};

struct BankSample
{
    DWORD index;
    const char* name;
    DWORD offset;
    DWORD size;
};

constexpr DWORD GrappleBank = 0x4b0c000;
constexpr BankSample Reel{24, "Reel_loop_01.wav", 0x53c00, 16928};
constexpr BankSample Break{32, "grappling_detatch_dual_03.wav", 0x750e0, 9728};
Clip reelClip, breakClip;
IXAudio2SourceVoice* motor{};
IXAudio2SourceVoice* snap{};
bool initialized;
UINT32 frameOffset{};

bool ReadAt(HANDLE file, DWORD offset, void* data, DWORD size)
{
    LARGE_INTEGER pos{};
    pos.QuadPart = offset;
    DWORD bytesRead{};
    return SetFilePointerEx(file, pos, nullptr, FILE_BEGIN) &&
           ReadFile(file, data, size, &bytesRead, nullptr) && bytesRead == size;
}

bool DecodeGrappleSample(LPCWSTR archivePath, const BankSample& sample, Clip& clip)
{
    const HANDLE archive = CreateFileW(archivePath, GENERIC_READ, FILE_SHARE_READ, nullptr,
                                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (archive == INVALID_HANDLE_VALUE)
        return false;
    DWORD header[4]{};
    char name[30]{};
    DWORD storedSize{};
    const DWORD sampleHeader = GrappleBank + 48 + sample.index * 80;
    std::vector<BYTE> encoded(sample.size);
    const bool read = ReadAt(archive, GrappleBank, header, sizeof(header)) &&
        std::memcmp(header, "FSB4", 4) == 0 && header[1] == 34 && header[2] == 2736 &&
        sample.offset + sample.size <= header[3] &&
        ReadAt(archive, sampleHeader + 2, name, sizeof(name)) &&
        std::strncmp(name, sample.name, sizeof(name)) == 0 &&
        ReadAt(archive, sampleHeader + 36, &storedSize, sizeof(storedSize)) && storedSize == sample.size &&
        ReadAt(archive, GrappleBank + 48 + header[2] + sample.offset, encoded.data(), sample.size);
    CloseHandle(archive);
    if (!read)
        return false;

    ComPtr<IStream> memory;
    memory.Attach(SHCreateMemStream(encoded.data(), sample.size));
    ComPtr<IMFByteStream> stream;
    if (!memory || FAILED(MFCreateMFByteStreamOnStream(memory.Get(), &stream)))
        return false;
    ComPtr<IMFAttributes> attributes;
    if (SUCCEEDED(stream.As(&attributes)))
    {
        attributes->SetString(MF_BYTESTREAM_ORIGIN_NAME, L"grapple.mp3");
        attributes->SetString(MF_BYTESTREAM_CONTENT_TYPE, L"audio/mpeg");
    }

    ComPtr<IMFSourceReader> reader;
    ComPtr<IMFMediaType> type;
    constexpr auto Audio = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    if (FAILED(MFCreateSourceReaderFromByteStream(stream.Get(), nullptr, &reader)) ||
        FAILED(MFCreateMediaType(&type)) ||
        FAILED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio)) ||
        FAILED(type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM)) ||
        FAILED(reader->SetCurrentMediaType(Audio, nullptr, type.Get())) ||
        FAILED(reader->GetCurrentMediaType(Audio, &type)))
        return false;
    WAVEFORMATEX* format{};
    UINT32 formatSize{};
    if (FAILED(MFCreateWaveFormatExFromMFMediaType(type.Get(), &format, &formatSize)))
        return false;
    clip.format = *format;
    CoTaskMemFree(format);
    if (clip.format.wFormatTag != WAVE_FORMAT_PCM || clip.format.nBlockAlign == 0)
        return false;

    for (;;)
    {
        DWORD flags{};
        ComPtr<IMFSample> decoded;
        if (FAILED(reader->ReadSample(Audio, 0, nullptr, &flags, nullptr, &decoded)) ||
            (flags & MF_SOURCE_READERF_ERROR))
            return false;
        if (decoded)
        {
            ComPtr<IMFMediaBuffer> pcm;
            BYTE* bytes{};
            DWORD length{};
            if (FAILED(decoded->ConvertToContiguousBuffer(&pcm)) ||
                FAILED(pcm->Lock(&bytes, nullptr, &length)))
                return false;
            clip.pcm.insert(clip.pcm.end(), bytes, bytes + length);
            pcm->Unlock();
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
            return clip.pcm.size() >= clip.format.nBlockAlign;
    }
}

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

    wchar_t archive[MAX_PATH];
    const DWORD pathLength = GetModuleFileNameW(nullptr, archive, ARRAYSIZE(archive));
    if (!pathLength || pathLength >= ARRAYSIZE(archive))
        return;
    auto* filename = std::wcsrchr(archive, L'\\');
    if (!filename || wcscpy_s(filename + 1, ARRAYSIZE(archive) - (filename + 1 - archive),
                              L"archives_win32\\pc0.arc") != 0 ||
        FAILED(MFStartup(MF_VERSION)))
        return;
    const bool loaded = DecodeGrappleSample(archive, Reel, reelClip) &&
                        DecodeGrappleSample(archive, Break, breakClip);
    MFShutdown();
    if (!loaded)
        return;

    const auto library = LoadLibraryExW(L"xaudio2_9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library)
        return;
    using CreateAudio = HRESULT(WINAPI*)(IXAudio2**, UINT32, XAUDIO2_PROCESSOR);
    const auto proc = GetProcAddress(library, "XAudio2Create");
    CreateAudio create{};
    std::memcpy(&create, &proc, sizeof(create));
    IXAudio2* engine{};
    if (!create || FAILED(create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR)))
    {
        FreeLibrary(library);
        return;
    }

    IXAudio2MasteringVoice* output{};
    if (FAILED(engine->CreateMasteringVoice(&output)) ||
        FAILED(engine->CreateSourceVoice(&motor, &reelClip.format)) ||
        FAILED(engine->CreateSourceVoice(&snap, &breakClip.format)))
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
    motor->Start();
    snap->Start();
}

void Queue(IXAudio2SourceVoice* voice, const Clip& clip, UINT32 begin = 0, UINT32 frames = 0)
{
    XAUDIO2_BUFFER buffer{};
    buffer.pAudioData = clip.pcm.data();
    buffer.AudioBytes = static_cast<UINT32>(clip.pcm.size());
    buffer.PlayBegin = begin;
    buffer.PlayLength = frames;
    voice->SubmitSourceBuffer(&buffer);
}
}

bool PlayRetractionAudio(float strain, bool snapped)
{
    if (!initialized && (strain >= 0 || snapped))
        Initialize();
    if (!motor)
        return !initialized;
    if (snapped || strain < 0)
    {
        motor->SetVolume(0);
        motor->FlushSourceBuffers();
        frameOffset = 0;
        if (snapped)
            Queue(snap, breakClip);
        return true;
    }

    motor->SetFrequencyRatio(1.0f + 0.85f * strain);
    motor->SetVolume(0.65f + 0.35f * strain);
    XAUDIO2_VOICE_STATE state{};
    motor->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
    const UINT32 totalFrames = static_cast<UINT32>(reelClip.pcm.size() / reelClip.format.nBlockAlign);
    UINT32 remaining = reelClip.format.nSamplesPerSec / 10;
    while (state.BuffersQueued < 2 && remaining)
    {
        const UINT32 frames = std::min(remaining, totalFrames - frameOffset);
        Queue(motor, reelClip, frameOffset, frames);
        frameOffset = (frameOffset + frames) % totalFrames;
        remaining -= frames;
        ++state.BuffersQueued;
    }
    return true;
}
}
