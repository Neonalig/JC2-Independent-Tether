#include "ReleaseBinding.h"
#include "ReleaseSettings.h"

#include <Windows.h>
#include <CommCtrl.h>
#include <Xinput.h>

#include <atomic>
#include <cstdint>
#include <cwchar>

namespace jc2
{
namespace
{
constexpr wchar_t kSection[] = L"Controls";
constexpr wchar_t kReleaseKey[] = L"ReleaseKey";
constexpr wchar_t kReleaseModifiers[] = L"ReleaseModifiers";
constexpr wchar_t kReleaseGamepad[] = L"ReleaseGamepad";
constexpr unsigned kModifierFlags = HOTKEYF_SHIFT | HOTKEYF_CONTROL | HOTKEYF_ALT;
constexpr unsigned kMenuKey = VK_F10;
constexpr unsigned kPadButtons = 0xf3ff;

struct ControllerChoice
{
    WORD mask;
    const wchar_t* name;
};

constexpr ControllerChoice kControllerChoices[] = {
    {0, L"Disabled"},
    {XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB, L"LS + RS"},
};

std::atomic<std::uint32_t> binding{VK_F9};
std::atomic<bool> settingsOpen{false};
wchar_t settingsPath[MAX_PATH];

bool KeyDown(int key)
{
    return (GetAsyncKeyState(key) & 0x8000) != 0;
}

bool ReleaseDown(std::uint32_t value)
{
    const auto key = LOBYTE(value);
    if (key && KeyDown(key))
    {
        const unsigned modifiers = (KeyDown(VK_SHIFT) ? HOTKEYF_SHIFT : 0u) |
                                   (KeyDown(VK_CONTROL) ? HOTKEYF_CONTROL : 0u) |
                                   (KeyDown(VK_MENU) ? HOTKEYF_ALT : 0u);
        if (modifiers == (HIBYTE(value) & kModifierFlags))
            return true;
    }

    const auto mask = HIWORD(value);
    if (mask)
    {
        XINPUT_STATE state{};
        for (DWORD index = 0; index < XUSER_MAX_COUNT; ++index)
        {
            if (XInputGetState(index, &state) == ERROR_SUCCESS && (state.Gamepad.wButtons & mask) == mask)
                return true;
        }
    }
    return false;
}

bool WriteSetting(const wchar_t* name, unsigned value)
{
    wchar_t text[12];
    swprintf_s(text, L"%u", value);
    return WritePrivateProfileStringW(kSection, name, text, settingsPath) != FALSE;
}

void AddControllerChoice(HWND combo, const wchar_t* name, WORD mask, WORD current)
{
    const LRESULT item = SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
    if (item < 0)
        return;
    SendMessageW(combo, CB_SETITEMDATA, static_cast<WPARAM>(item), mask);
    if (mask == current)
        SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(item), 0);
}

INT_PTR CALLBACK SettingsDialog(HWND window, UINT message, WPARAM wParam, LPARAM)
{
    switch (message)
    {
    case WM_INITDIALOG:
    {
        const auto current = binding.load();
        SendDlgItemMessageW(window, IDC_RELEASE_KEY, HKM_SETHOTKEY, LOWORD(current), 0);
        const HWND combo = GetDlgItem(window, IDC_RELEASE_GAMEPAD);
        for (const auto& choice : kControllerChoices)
            AddControllerChoice(combo, choice.name, choice.mask, HIWORD(current));
        if (SendMessageW(combo, CB_GETCURSEL, 0, 0) == CB_ERR)
        {
            wchar_t name[24];
            swprintf_s(name, L"Custom (0x%04X)", static_cast<unsigned>(HIWORD(current)));
            AddControllerChoice(combo, name, HIWORD(current), HIWORD(current));
        }
        return TRUE;
    }
    case WM_CLOSE:
        EndDialog(window, IDCANCEL);
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDC_CLEAR_RELEASE_KEY:
            SendDlgItemMessageW(window, IDC_RELEASE_KEY, HKM_SETHOTKEY, 0, 0);
            return TRUE;
        case IDOK:
        {
            const auto hotkey = static_cast<WORD>(SendDlgItemMessageW(window, IDC_RELEASE_KEY, HKM_GETHOTKEY, 0, 0));
            const auto key = LOBYTE(hotkey);
            if (key == kMenuKey)
            {
                SetDlgItemTextW(window, IDC_SAVE_STATUS, L"F10 opens settings.");
                return TRUE;
            }
            const unsigned flags = HIBYTE(hotkey) & kModifierFlags;
            const HWND combo = GetDlgItem(window, IDC_RELEASE_GAMEPAD);
            const LRESULT selected = SendMessageW(combo, CB_GETCURSEL, 0, 0);
            const auto mask = selected < 0 ? 0u : static_cast<unsigned>(
                SendMessageW(combo, CB_GETITEMDATA, static_cast<WPARAM>(selected), 0)) & kPadButtons;
            if (!WriteSetting(kReleaseKey, key) || !WriteSetting(kReleaseModifiers, flags) ||
                !WriteSetting(kReleaseGamepad, mask))
            {
                SetDlgItemTextW(window, IDC_SAVE_STATUS, L"Could not save the controls.");
                return TRUE;
            }
            binding.store(MAKELONG(MAKEWORD(key, flags), mask));
            EndDialog(window, IDOK);
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(window, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

DWORD WINAPI OpenSettings(void*)
{
    const INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_HOTKEY_CLASS};
    HMODULE module;
    if (InitCommonControlsEx(&controls) &&
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                           reinterpret_cast<LPCWSTR>(settingsPath), &module))
    {
        DialogBoxParamW(module, MAKEINTRESOURCEW(IDD_RELEASE_SETTINGS), nullptr, &SettingsDialog, 0);
        settingsOpen.store(false);
        FreeLibraryAndExitThread(module, 0);
    }
    settingsOpen.store(false);
    return 0;
}
}

void LoadReleaseBinding(const wchar_t* iniPath)
{
    if (wcscpy_s(settingsPath, iniPath) != 0)
        return;
    const unsigned key = GetPrivateProfileIntW(kSection, kReleaseKey, VK_F9, settingsPath);
    const unsigned flags = GetPrivateProfileIntW(kSection, kReleaseModifiers, 0, settingsPath) & kModifierFlags;
    const unsigned mask = GetPrivateProfileIntW(kSection, kReleaseGamepad, 0, settingsPath) & kPadButtons;
    const unsigned validKey = key <= 0xfe && key != kMenuKey ? key : VK_F9;
    binding.store(MAKELONG(MAKEWORD(validKey, flags), mask));
}

bool PollReleaseBinding()
{
    static ULONGLONG previousTick;
    static bool armed;
    static bool wasReleaseDown;
    static bool wasMenuDown;

    DWORD foregroundProcess = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foregroundProcess);
    if (foregroundProcess != GetCurrentProcessId() || settingsOpen.load())
    {
        armed = false;
        return false;
    }

    const auto now = GetTickCount64();
    // A suspended player update must sample neutral input before accepting another press.
    if (now - previousTick > 250)
        armed = false;
    previousTick = now;

    const bool releaseDown = ReleaseDown(binding.load());
    const bool menuDown = KeyDown(kMenuKey);
    const bool releasePressed = armed && releaseDown && !wasReleaseDown;
    const bool menuPressed = armed && menuDown && !wasMenuDown;
    wasReleaseDown = releaseDown;
    wasMenuDown = menuDown;
    armed = armed || (!releaseDown && !menuDown);

    if (menuPressed && *settingsPath)
    {
        armed = false;
        if (!settingsOpen.exchange(true))
        {
            const HANDLE thread = CreateThread(nullptr, 0, &OpenSettings, nullptr, 0, nullptr);
            if (thread)
                CloseHandle(thread);
            else
                settingsOpen.store(false);
        }
        return false;
    }
    return releasePressed;
}
}
