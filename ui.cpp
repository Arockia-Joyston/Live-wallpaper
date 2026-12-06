#include "ui.h"

#include "resource.h"

#include <commdlg.h>
#include <wchar.h>
#include <windowsx.h>

namespace {

HWND dialog;
const wchar_t* chosenVideo;
HWND engineTip;
bool adapterAvailable = true;

constexpr const wchar_t* kFitNames[] = {L"Fill", L"Fit", L"Stretch", L"Center"};
constexpr const wchar_t* kFpsNames[] = {L"15 fps", L"24 fps", L"30 fps", L"60 fps"};
constexpr const wchar_t* kResolutionNames[] = {L"Auto", L"100%", L"75%", L"50%"};
constexpr wchar_t kVolumeClass[] = L"Lumen.Volume";

void SendCommand(HWND window, UiCommand command, LPARAM value = 0) {
    const HWND owner = GetWindow(window, GW_OWNER);
    if (owner) SendMessageW(owner, kUiCommandMessage, static_cast<WPARAM>(command), value);
}

void ChangeVolume(HWND slider, int value) {
    SendCommand(GetParent(slider), UiCommand::VolumeChanged, value < 0 ? 0 : value > 100 ? 100 : value);
}

void MoveVolumeThumb(HWND slider, int x) {
    RECT client{};
    if (GetClientRect(slider, &client) && client.right > 8) {
        ChangeVolume(slider, MulDiv(x - 4, 100, client.right - 8));
    }
}

LRESULT CALLBACK VolumeProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    const int value = static_cast<int>(GetWindowLongPtrW(window, GWLP_USERDATA));
    switch (message) {
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        const HDC dc = BeginPaint(window, &paint);
        RECT client{};
        if (dc && GetClientRect(window, &client)) {
            FillRect(dc, &client, GetSysColorBrush(COLOR_3DFACE));
            const LONG y = client.bottom / 2;
            const LONG x = 4 + MulDiv(client.right - 8, value, 100);
            const RECT track{4, y - 1, client.right - 4, y + 1};
            const RECT thumb{x - 3, y - 5, x + 4, y + 5};
            FillRect(dc, &track, GetSysColorBrush(COLOR_3DSHADOW));
            FillRect(dc, &thumb, GetSysColorBrush(IsWindowEnabled(window) ? COLOR_HIGHLIGHT : COLOR_GRAYTEXT));
            if (GetFocus() == window) DrawFocusRect(dc, &client);
        }
        EndPaint(window, &paint);
        return 0;
    }
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS;
    case WM_LBUTTONDOWN:
        SetFocus(window);
        SetCapture(window);
        MoveVolumeThumb(window, GET_X_LPARAM(lParam));
        return 0;
    case WM_MOUSEMOVE:
        if (GetCapture() == window) MoveVolumeThumb(window, GET_X_LPARAM(lParam));
        return 0;
    case WM_LBUTTONUP:
        if (GetCapture() == window) ReleaseCapture();
        MoveVolumeThumb(window, GET_X_LPARAM(lParam));
        return 0;
    case WM_KEYDOWN:
        switch (wParam) {
        case VK_LEFT: case VK_DOWN: ChangeVolume(window, value - 1); return 0;
        case VK_RIGHT: case VK_UP: ChangeVolume(window, value + 1); return 0;
        case VK_PRIOR: ChangeVolume(window, value + 10); return 0;
        case VK_NEXT: ChangeVolume(window, value - 10); return 0;
        case VK_HOME: ChangeVolume(window, 0); return 0;
        case VK_END: ChangeVolume(window, 100); return 0;
        }
        break;
    case WM_ENABLE:
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void BrowseVideo(HWND window) {
    auto* path = static_cast<wchar_t*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                kVideoPathChars * sizeof(wchar_t)));
    if (!path) return;
    OPENFILENAMEW picker{};
    picker.lStructSize = sizeof(picker);
    picker.hwndOwner = window;
    picker.lpstrFilter = L"MP4 video (*.mp4)\0*.mp4\0";
    picker.lpstrFile = path;
    picker.nMaxFile = kVideoPathChars;
    picker.lpstrTitle = L"Choose a local MP4 wallpaper";
    picker.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST |
                   OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    if (GetOpenFileNameW(&picker)) {
        chosenVideo = path;
        SendCommand(window, UiCommand::ChangeVideo);
        chosenVideo = nullptr;
    } else if (CommDlgExtendedError()) {
        SetDlgItemTextW(window, IDC_NOTICE, L"Windows could not open the file picker.");
    }
    HeapFree(GetProcessHeap(), 0, path);
}

template<size_t N> void AddChoices(HWND window, int control, const wchar_t* const (&choices)[N]) {
    for (const wchar_t* name : choices) {
        SendDlgItemMessageW(window, control, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
    }
}

bool ChangeChoice(HWND window, WPARAM code, UiCommand command) {
    if (HIWORD(code) != CBN_SELCHANGE) return false;
    const LRESULT index = SendDlgItemMessageW(window, LOWORD(code), CB_GETCURSEL, 0, 0);
    if (index >= 0) SendCommand(window, command, index);
    return true;
}

void CloseAdapterTooltip() {
    if (engineTip) {
        DestroyWindow(engineTip);
        engineTip = nullptr;
    }
}

bool OverUnavailableAdapter(HWND window, LPARAM point, RECT& control) {
    if (adapterAvailable || !GetWindowRect(GetDlgItem(window, IDC_ENGINE_GPU), &control)) return false;
    POINT screen{GET_X_LPARAM(point), GET_Y_LPARAM(point)};
    return ClientToScreen(window, &screen) && PtInRect(&control, screen);
}

void OpenAdapterTooltip(HWND window, const RECT& control) {
    if (engineTip) return;
    constexpr wchar_t reason[] = L"An approved integrated GPU must drive every active monitor.";
    const HDC dc = GetDC(window);
    if (!dc) return;
    const auto font = reinterpret_cast<HFONT>(SendMessageW(window, WM_GETFONT, 0, 0));
    const HGDIOBJ old = font ? SelectObject(dc, font) : nullptr;
    SIZE size{};
    const BOOL measured = GetTextExtentPoint32W(dc, reason, ARRAYSIZE(reason) - 1, &size);
    if (old && old != HGDI_ERROR) SelectObject(dc, old);
    ReleaseDC(window, dc);
    if (!measured) return;
    RECT work{};
    const int width = size.cx + 16;
    int x = control.left;
    int y = control.bottom + 4;
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
        if (x + width > work.right) x = work.right - width;
        if (y + size.cy + 10 > work.bottom) y = control.top - size.cy - 12;
    }
    engineTip = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"STATIC", reason,
                                 WS_POPUP | WS_BORDER | SS_CENTER | SS_CENTERIMAGE,
                                 x, y, width, size.cy + 10, window, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (engineTip) {
        SendMessageW(engineTip, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        ShowWindow(engineTip, SW_SHOWNOACTIVATE);
    }
}

INT_PTR CALLBACK SettingsProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_INITDIALOG:
        AddChoices(window, IDC_PROFILE, kProfileNames);
        AddChoices(window, IDC_FIT, kFitNames);
        AddChoices(window, IDC_FPS, kFpsNames);
        AddChoices(window, IDC_RESOLUTION, kResolutionNames);
        EnableWindow(GetDlgItem(window, IDC_MUTE), FALSE);
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_PROFILE:
            return ChangeChoice(window, wParam, UiCommand::ProfileChanged);
        case IDC_FIT:
            return ChangeChoice(window, wParam, UiCommand::FitChanged);
        case IDC_FPS:
            return ChangeChoice(window, wParam, UiCommand::FpsChanged);
        case IDC_RESOLUTION:
            return ChangeChoice(window, wParam, UiCommand::ResolutionChanged);
        case IDC_CHANGE_VIDEO:
            BrowseVideo(window);
            return TRUE;
        case IDC_CLEAR_VIDEO:
            SendCommand(window, UiCommand::ClearVideo);
            return TRUE;
        case IDC_ENGINE_AUTO:
        case IDC_ENGINE_CPU:
        case IDC_ENGINE_GPU:
            if (HIWORD(wParam) != BN_CLICKED) return FALSE;
            SendCommand(window, UiCommand::EngineChanged, LOWORD(wParam) - IDC_ENGINE_AUTO);
            return TRUE;
        case IDC_MUTE:
            SendCommand(window, UiCommand::MuteChanged, IsDlgButtonChecked(window, IDC_MUTE) == BST_CHECKED);
            return TRUE;
        case IDC_AUTOSTART:
            SendCommand(window, UiCommand::StartWithWindowsChanged,
                        IsDlgButtonChecked(window, IDC_AUTOSTART) == BST_CHECKED);
            return TRUE;
        case IDC_REMOVE_REGISTRY:
            SendCommand(window, UiCommand::RemoveRegistry);
            return TRUE;
        case IDCANCEL:
            DestroyWindow(window);
            return TRUE;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(window);
        return TRUE;
    case WM_MOUSEMOVE: {
        RECT control{};
        if (OverUnavailableAdapter(window, lParam, control)) {
            if (!engineTip) {
                TRACKMOUSEEVENT track{sizeof(track), TME_HOVER | TME_LEAVE, window, HOVER_DEFAULT};
                TrackMouseEvent(&track);
            }
        } else {
            CloseAdapterTooltip();
        }
        break;
    }
    case WM_MOUSEHOVER: {
        RECT control{};
        if (OverUnavailableAdapter(window, lParam, control)) OpenAdapterTooltip(window, control);
        return TRUE;
    }
    case WM_MOUSELEAVE:
    case WM_KILLFOCUS:
        CloseAdapterTooltip();
        break;
    case WM_NCDESTROY:
        engineTip = nullptr;
        dialog = nullptr;
        break;
    }
    return FALSE;
}

} // namespace

bool OpenSettings(HINSTANCE instance, HWND controller, HICON smallIcon, HICON largeIcon,
                  const Settings& settings, const wchar_t* status, const wchar_t* warning) {
    if (!dialog) {
        WNDCLASSW volume{};
        volume.hInstance = instance;
        volume.lpfnWndProc = VolumeProc;
        volume.lpszClassName = kVolumeClass;
        if (!RegisterClassW(&volume) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        dialog = CreateDialogParamW(instance, MAKEINTRESOURCEW(IDD_SETTINGS), controller, SettingsProc, 0);
        if (!dialog) {
            MessageBoxW(controller, L"Lumen could not open its settings window.", L"Lumen", MB_OK | MB_ICONWARNING);
            return false;
        }
        SendMessageW(dialog, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
        SendMessageW(dialog, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(largeIcon));
    }
    RefreshSettings(settings, status, warning);
    ShowWindow(dialog, IsIconic(dialog) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(dialog);
    return true;
}

void RefreshSettings(const Settings& settings, const wchar_t* status, const wchar_t* warning) {
    if (!dialog) return;
    SetDlgItemTextW(dialog, IDC_STATUS, status);
    SetDlgItemTextW(dialog, IDC_NOTICE, warning);
    const wchar_t* filename = wcsrchr(settings.videoPath, L'\\');
    SetDlgItemTextW(dialog, IDC_VIDEO_NAME, filename ? filename + 1 : settings.videoPath[0] ? settings.videoPath : L"Choose an MP4 wallpaper");
    EnableWindow(GetDlgItem(dialog, IDC_CLEAR_VIDEO), settings.videoPath[0] != L'\0');
    SendDlgItemMessageW(dialog, IDC_PROFILE, CB_SETCURSEL, static_cast<WPARAM>(settings.profile), 0);
    SendDlgItemMessageW(dialog, IDC_FIT, CB_SETCURSEL, static_cast<WPARAM>(settings.fit), 0);
    for (UINT i = 0; i < ARRAYSIZE(kFrameRates); ++i) {
        if (kFrameRates[i] == settings.fps) SendDlgItemMessageW(dialog, IDC_FPS, CB_SETCURSEL, i, 0);
    }
    for (UINT i = 0; i < ARRAYSIZE(kResolutions); ++i) {
        if (kResolutions[i] == settings.resolution) SendDlgItemMessageW(dialog, IDC_RESOLUTION, CB_SETCURSEL, i, 0);
    }
    CheckDlgButton(dialog, IDC_MUTE, settings.muted ? BST_CHECKED : BST_UNCHECKED);
    CheckRadioButton(dialog, IDC_ENGINE_AUTO, IDC_ENGINE_GPU, IDC_ENGINE_AUTO + static_cast<int>(settings.engine));
    const HWND slider = GetDlgItem(dialog, IDC_VOLUME);
    if (GetWindowLongPtrW(slider, GWLP_USERDATA) != settings.volume) {
        SetWindowLongPtrW(slider, GWLP_USERDATA, settings.volume);
        InvalidateRect(slider, nullptr, FALSE);
    }
    CheckDlgButton(dialog, IDC_AUTOSTART, StartsWithWindows() ? BST_CHECKED : BST_UNCHECKED);
}

void CloseSettings() {
    if (dialog) DestroyWindow(dialog);
}

bool HandleSettingsMessage(MSG& message) {
    return dialog && IsDialogMessageW(dialog, &message);
}

const wchar_t* ChosenVideoPath() { return chosenVideo; }

void RefreshVideoDetails(UINT width, UINT height, UINT fps, const wchar_t* engine, bool audio,
                         bool integratedAvailable, UINT effectiveFps, Resolution effectiveResolution) {
    if (!dialog) return;
    wchar_t details[190];
    if (width && height) {
        swprintf_s(details, L"%u x %u, %u fps%ls", width, height, fps, audio ? L"" : L" \u00b7 Video only");
        SetDlgItemTextW(dialog, IDC_VIDEO_DETAILS, details);
    } else {
        SetDlgItemTextW(dialog, IDC_VIDEO_DETAILS, L"");
    }
    if (effectiveFps && effectiveResolution != Resolution::Auto) {
        swprintf_s(details, L"%ls \u00b7 %u fps cap \u00b7 %u%%", engine, effectiveFps, static_cast<UINT>(effectiveResolution));
        SetDlgItemTextW(dialog, IDC_ACTIVE_ENGINE, details);
    } else {
        SetDlgItemTextW(dialog, IDC_ACTIVE_ENGINE, engine);
    }
    EnableWindow(GetDlgItem(dialog, IDC_MUTE), audio);
    EnableWindow(GetDlgItem(dialog, IDC_VOLUME), audio);
    EnableWindow(GetDlgItem(dialog, IDC_ENGINE_GPU), integratedAvailable);
    adapterAvailable = integratedAvailable;
    if (adapterAvailable) CloseAdapterTooltip();
}
