#include <windows.h>
#include <shellapi.h>
#include <windowsx.h>
#include <stdlib.h>
#include <wchar.h>
#include <mferror.h>

#include "desktop.h"
#include "gpu_select.h"
#include "player.h"
#include "settings.h"
#include "ui.h"

namespace {

constexpr wchar_t kControllerClass[] = L"Lumen.Wallpaper.Controller";
constexpr wchar_t kInstanceName[] = L"Local\\Lumen.Wallpaper.Instance";
constexpr wchar_t kReadyName[] = L"Local\\Lumen.Wallpaper.Ready";
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kDesktopRefreshMessage = WM_APP + 3;
constexpr UINT kTrayIcon = 1;
constexpr UINT_PTR kClickTimer = 1;
constexpr UINT kStartupTimeout = 5000;

enum class Request : WPARAM { Start, Settings, Pause, Resume, Exit, Invalid, PausedSettings };
enum MenuId : UINT { Pause = 1, Mute, Next, Open, Eco, Balanced, Quality, Autostart, Exit };

struct App {
    HINSTANCE instance;
    Settings settings;
    HICON icons[3];
    UINT taskbarCreated;
    UINT requestMessage;
    bool paused;
    bool trayPresent;
    bool trayVersion4;
    bool suppressRelease;
    bool clickPending;
    bool desktopUnavailable;
    bool desktopRefreshQueued;
    bool desktopAttached;
    bool desktopAttempted;
    bool desktopExposed;
    bool gpuTargetsSent;
    bool potentialIntegratedDisplay;
    PlayerView playback;
    const wchar_t* warning = L"";
};

App app{};

HICON CreateLumenIcon(int size) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = size;
    info.bmiHeader.biHeight = -size;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* buffer = nullptr;
    const HBITMAP color = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &buffer, nullptr, 0);
    if (!color) return nullptr;

    auto* pixels = static_cast<DWORD*>(buffer);
    BYTE transparent[48 * 6]{};
    const int maskStride = ((size + 15) / 16) * 2;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            int red = 0, green = 0, blue = 0, alpha = 0;
            for (int dy = 0; dy < 4; ++dy) {
                for (int dx = 0; dx < 4; ++dx) {
                    const int sx = ((8 * x + 2 * dx + 1) * 128) / (8 * size);
                    const int sy = ((8 * y + 2 * dy + 1) * 128) / (8 * size);
                    const int ox = sx - 64;
                    const int oy = sy - 64;
                    if (ox * ox + oy * oy > 59 * 59) continue;
                    const bool play = sx >= 48 && sx <= 88 && 40 * abs(oy) <= 24 * (88 - sx);
                    red += play ? 15 : 108 + (61 - 108) * sx / 127;
                    green += play ? 17 : 123 + (214 - 123) * sx / 127;
                    blue += play ? 21 : 255 + (198 - 255) * sx / 127;
                    alpha += 255;
                }
            }
            pixels[y * size + x] = (static_cast<DWORD>(alpha / 16) << 24) |
                                   (static_cast<DWORD>(red / 16) << 16) |
                                   (static_cast<DWORD>(green / 16) << 8) | static_cast<DWORD>(blue / 16);
            if (alpha == 0) transparent[y * maskStride + x / 8] |= static_cast<BYTE>(0x80 >> (x % 8));
        }
    }
    const HBITMAP mask = CreateBitmap(size, size, 1, 1, transparent);
    HICON icon = nullptr;
    if (mask) {
        ICONINFO iconInfo{};
        iconInfo.fIcon = TRUE;
        iconInfo.hbmMask = mask;
        iconInfo.hbmColor = color;
        icon = CreateIconIndirect(&iconInfo);
        DeleteObject(mask);
    }
    DeleteObject(color);
    return icon;
}

const wchar_t* Status() {
    if (app.paused) return L"Paused: Manual";
    if (app.playback.state == PlayerState::Opening) return L"Opening video";
    return app.desktopAttached && app.playback.hasFrame ? L"Playing" : L"Idle";
}

const wchar_t* SettingsWarning() {
    if (*app.warning) return app.warning;
    if (app.desktopUnavailable) return L"Lumen could not attach to the Windows desktop.";
    if (app.playback.state == PlayerState::Failed) {
        switch (app.playback.error) {
        case HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND):
        case HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND):
            return L"Video file not found. Choose another MP4.";
        case HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME):
            return L"Choose an MP4 file on a local drive.";
        case HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND):
        case HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND):
            return L"Windows Media Foundation is unavailable.";
        case MF_E_TOPO_CODEC_NOT_FOUND:
        case MF_E_INVALIDMEDIATYPE:
            return L"This video could not be decoded. Choose an H.264 MP4.";
        default:
            return L"This video could not be opened or played. Choose another H.264 MP4.";
        }
    }
    switch (app.playback.gpuNotice) {
    case GpuNotice::NoAdapter:
        return L"No approved integrated GPU drives every active monitor. Using CPU playback.";
    case GpuNotice::Decoder:
        return L"Integrated hardware decoding could not be verified for this video. Using CPU playback.";
    case GpuNotice::Device:
        return L"The integrated GPU could not present this video. Using CPU playback.";
    case GpuNotice::Cooldown:
        return L"Integrated playback can be retried after one minute. Using CPU playback.";
    case GpuNotice::None:
        break;
    }
    if (app.playback.width > 1920 || app.playback.height > 1080 || app.playback.fps > 30 || app.playback.tooHeavy) {
        return L"Try 720p or 1080p, 30 fps, H.264, no audio, at 6 Mbps or less.";
    }
    if (app.settings.profile == Profile::Eco) return L"Eco mode works best with a 30 fps H.264 MP4.";
    return L"";
}

void RestartPlayback(HWND window, bool sameVideo = true) {
    const bool resumeIntegrated = sameVideo && app.playback.integrated && app.settings.engine == RenderEngine::Integrated;
    DetachDesktop();
    app.desktopAttached = false;
    app.desktopAttempted = false;
    app.desktopExposed = false;
    app.gpuTargetsSent = false;
    app.desktopUnavailable = false;
    app.playback = {app.settings.videoPath[0] ? PlayerState::Opening : PlayerState::Idle};
    if (!ConfigurePlayer(window, app.settings, app.paused, resumeIntegrated)) {
        app.playback = {PlayerState::Failed, E_FAIL};
    }
}

void UpdateSettingsVideoDetails() {
    const auto& playback = app.playback;
    const bool available = app.potentialIntegratedDisplay && playback.gpuNotice != GpuNotice::NoAdapter;
    RefreshVideoDetails(playback.width, playback.height, playback.fps,
                        playback.integrated ? playback.adapter : L"CPU only", playback.integrated,
                        available, playback.effectiveFps, playback.effectiveResolution);
}

void QueueDesktopRefresh(HWND window) {
    if (!app.desktopRefreshQueued) {
        app.desktopRefreshQueued = PostMessageW(window, kDesktopRefreshMessage, 0, 0) != FALSE;
    }
}

void ApplyPowerProfile() {
    const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    if (!kernel) return;
    #pragma warning(suppress: 4191)
    const auto processInfo = reinterpret_cast<decltype(&SetProcessInformation)>(GetProcAddress(kernel, "SetProcessInformation"));
    if (!processInfo) return;
    PROCESS_POWER_THROTTLING_STATE power{};
    power.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    power.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    power.StateMask = app.settings.profile == Profile::Eco ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0;
    processInfo(GetCurrentProcess(), ProcessPowerThrottling, &power, sizeof(power));
}

NOTIFYICONDATAW TrayData(HWND window) {
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = window;
    data.uID = kTrayIcon;
    return data;
}

void SetTrayTooltip(NOTIFYICONDATAW& data) {
    swprintf_s(data.szTip, L"Lumen \u2014 %ls", Status());
}

bool AddTrayIcon(HWND window) {
    auto data = TrayData(window);
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    data.uCallbackMessage = kTrayMessage;
    data.hIcon = app.icons[0] ? app.icons[0] : LoadIconW(nullptr, IDI_APPLICATION);
    SetTrayTooltip(data);
    app.trayPresent = Shell_NotifyIconW(NIM_ADD, &data) || Shell_NotifyIconW(NIM_MODIFY, &data);
    if (!app.trayPresent) return false;
    data.uVersion = NOTIFYICON_VERSION_4;
    app.trayVersion4 = Shell_NotifyIconW(NIM_SETVERSION, &data) != FALSE;
    return true;
}

void Refresh(HWND window) {
    if (app.trayPresent) {
        auto data = TrayData(window);
        data.uFlags = NIF_TIP | NIF_SHOWTIP;
        SetTrayTooltip(data);
        if (!Shell_NotifyIconW(NIM_MODIFY, &data)) AddTrayIcon(window);
    } else {
        AddTrayIcon(window);
    }
    RefreshSettings(app.settings, Status(), SettingsWarning());
    UpdateSettingsVideoDetails();
}

bool ShowSettings(HWND window) {
    const bool opened = OpenSettings(app.instance, window, app.icons[1], app.icons[2], app.settings, Status(), SettingsWarning());
    if (opened) UpdateSettingsVideoDetails();
    return opened;
}

void SetPaused(HWND window, bool paused) {
    if (app.paused == paused) return;
    app.paused = paused;
    SetPlayerPaused(paused);
    if (!paused && app.desktopUnavailable) RestartPlayback(window);
    Refresh(window);
}

bool RelaunchForCpu(HWND window) {
    const wchar_t* path = ExecutablePath();
    if (!*path) return false;
    const SIZE_T size = wcslen(path) + 64;
    auto* command = static_cast<wchar_t*>(HeapAlloc(GetProcessHeap(), 0, size * sizeof(wchar_t)));
    if (!command) return false;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    const bool started = swprintf_s(command, size, L"\"%ls\" --cpu-relaunch %lu %u", path,
                                    GetCurrentProcessId(), app.paused ? 1u : 0u) >= 0 &&
                         CreateProcessW(path, command, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &child);
    HeapFree(GetProcessHeap(), 0, command);
    if (!started) return false;
    AllowSetForegroundWindow(child.dwProcessId);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    DestroyWindow(window);
    return true;
}

void UpdatePlayback(HWND window) {
    const PlayerView before = app.playback;
    const bool wasAttached = app.desktopAttached;
    const bool wasUnavailable = app.desktopUnavailable;
    app.playback = ReadPlayerView();
    if ((app.playback.hasFrame || app.playback.wantsGpuTargets) && !app.desktopAttempted) {
        app.desktopAttempted = true;
        app.desktopAttached = AttachDesktop(app.instance, PaintPlayerFrame, app.playback.hasFrame);
        app.desktopExposed = app.desktopAttached && app.playback.hasFrame;
        app.desktopUnavailable = !app.desktopAttached;
    } else if (!app.playback.hasFrame && !app.playback.wantsGpuTargets && app.desktopAttached) {
        DetachDesktop();
        app.desktopAttached = false;
        app.desktopExposed = false;
        app.desktopAttempted = false;
    }
    if (app.playback.wantsGpuTargets && !app.gpuTargetsSent) {
        UINT count = 0;
        DesktopTarget* targets = app.desktopAttached ? CopyDesktopTargets(count) : nullptr;
        app.gpuTargetsSent = true;
        SetPlayerTargets(targets, count);
    }
    if (app.desktopAttached && app.playback.hasFrame) {
        if (!app.desktopExposed) {
            app.desktopExposed = RevealDesktop();
            if (!app.desktopExposed) { DetachDesktop(); app.desktopAttached = false; app.desktopUnavailable = true; }
        }
        if (!app.playback.integrated) RepaintDesktop();
    }
    if (before.state != app.playback.state || before.error != app.playback.error || before.width != app.playback.width ||
        before.height != app.playback.height || before.fps != app.playback.fps || before.tooHeavy != app.playback.tooHeavy ||
        before.integrated != app.playback.integrated || before.gpuNotice != app.playback.gpuNotice ||
        before.effectiveFps != app.playback.effectiveFps || before.effectiveResolution != app.playback.effectiveResolution ||
        wasAttached != app.desktopAttached || wasUnavailable != app.desktopUnavailable) {
        Refresh(window);
    }
}

void ExecuteUiCommand(HWND window, UiCommand command, LPARAM value) {
    bool saved;
    bool restart = false;
    bool sameVideo = true;
    switch (command) {
    case UiCommand::ProfileChanged:
        if (value < 0 || value > static_cast<LPARAM>(Profile::Quality)) return;
        saved = SaveProfile(app.settings, static_cast<Profile>(value));
        app.warning = saved ? L"" : L"Lumen could not save the performance profile.";
        if (saved) ApplyPowerProfile();
        restart = saved;
        break;
    case UiCommand::ChangeVideo: {
        const wchar_t* path = ChosenVideoPath();
        if (!path) return;
        saved = SaveVideo(app.settings, path);
        sameVideo = false;
        app.warning = saved ? L"" : L"Lumen could not save the video path.";
        restart = saved;
        break;
    }
    case UiCommand::ClearVideo:
        saved = SaveVideo(app.settings, L"");
        sameVideo = false;
        app.warning = saved ? L"" : L"Lumen could not clear the video path.";
        restart = saved;
        break;
    case UiCommand::FpsChanged:
        if (value < 0 || static_cast<UINT_PTR>(value) >= ARRAYSIZE(kFrameRates)) return;
        saved = SaveFps(app.settings, kFrameRates[value]);
        app.warning = saved ? L"" : L"Lumen could not save the frame rate cap.";
        restart = saved;
        break;
    case UiCommand::ResolutionChanged:
        if (value < 0 || static_cast<UINT_PTR>(value) >= ARRAYSIZE(kResolutions)) return;
        saved = SaveResolution(app.settings, kResolutions[value]);
        app.warning = saved ? L"" : L"Lumen could not save the Lite resolution.";
        restart = saved;
        break;
    case UiCommand::FitChanged:
        if (value < 0 || value > static_cast<LPARAM>(FitMode::Center)) return;
        saved = SaveFit(app.settings, static_cast<FitMode>(value));
        app.warning = saved ? L"" : L"Lumen could not save the fit mode.";
        restart = saved;
        break;
    case UiCommand::MuteChanged:
        saved = SaveMute(app.settings, value != 0);
        if (saved) SetPlayerAudio(app.settings.muted, app.settings.volume);
        app.warning = saved ? L"" : L"Lumen could not save the mute setting.";
        break;
    case UiCommand::VolumeChanged:
        if (value < 0 || value > 100) return;
        saved = SaveVolume(app.settings, static_cast<UINT>(value));
        if (saved) SetPlayerAudio(app.settings.muted, app.settings.volume);
        app.warning = saved ? L"" : L"Lumen could not save the volume setting.";
        break;
    case UiCommand::EngineChanged:
        if (value < 0 || value > static_cast<LPARAM>(RenderEngine::Integrated)) return;
        if (static_cast<RenderEngine>(value) == app.settings.engine) return;
        saved = SaveEngine(app.settings, static_cast<RenderEngine>(value));
        app.warning = saved ? L"" : L"Lumen could not save the render engine.";
        sameVideo = false;
        if (saved && app.settings.engine == RenderEngine::Cpu) {
            DetachDesktop();
            const bool stopped = StopPlayer();
            if (!stopped || GpuLibrariesResident()) {
                if (RelaunchForCpu(window)) return;
                app.playback = {};
                app.desktopAttached = false;
                app.desktopExposed = false;
                app.warning = L"CPU-only mode was saved. Reopen Lumen to start a clean playback process.";
                Refresh(window);
                return;
            }
        }
        restart = saved;
        break;
    case UiCommand::StartWithWindowsChanged:
        saved = SetStartWithWindows(value != 0);
        app.warning = saved ? L"" : L"Lumen could not change Windows startup.";
        break;
    case UiCommand::RemoveRegistry: {
        const bool runRemoved = SetStartWithWindows(false);
        const bool preferenceRemoved = RemoveGpuPreference(ExecutablePath());
        saved = runRemoved && preferenceRemoved;
        app.warning = saved ? L"Lumen's registry entries were removed." : L"Lumen could not remove all registry entries.";
        break;
    }
    default:
        return;
    }
    if (restart) RestartPlayback(window, sameVideo);
    Refresh(window);
    if (!saved) ShowSettings(window);
}

void ExecuteMenu(HWND window, UINT item) {
    switch (item) {
    case Pause:
        SetPaused(window, !app.paused);
        break;
    case Mute:
        ExecuteUiCommand(window, UiCommand::MuteChanged, !app.settings.muted);
        break;
    case Eco:
    case Balanced:
    case Quality:
        ExecuteUiCommand(window, UiCommand::ProfileChanged, item - Eco);
        break;
    case Autostart:
        ExecuteUiCommand(window, UiCommand::StartWithWindowsChanged, !StartsWithWindows());
        break;
    case Open:
        ShowSettings(window);
        break;
    case Exit:
        DestroyWindow(window);
        break;
    }
}

void ShowTrayMenu(HWND window, POINT point) {
    const HMENU menu = CreatePopupMenu();
    if (!menu) return;
    const HMENU profiles = CreatePopupMenu();
    if (!profiles) {
        DestroyMenu(menu);
        return;
    }
    for (UINT i = 0; i < ARRAYSIZE(kProfileNames); ++i) {
        const UINT flags = i == static_cast<UINT>(app.settings.profile) ? MF_CHECKED : MF_UNCHECKED;
        AppendMenuW(profiles, MF_STRING | flags, Eco + i, kProfileNames[i]);
    }
    AppendMenuW(menu, MF_STRING, Pause, app.paused ? L"&Resume" : L"&Pause");
    AppendMenuW(menu, MF_STRING, Mute, app.settings.muted ? L"&Unmute" : L"&Mute");
    AppendMenuW(menu, MF_STRING | MF_GRAYED, Next, L"&Next wallpaper");
    AppendMenuW(menu, MF_STRING, Open, L"&Open Lumen");
    if (!AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(profiles), L"Performance pro&file")) {
        DestroyMenu(profiles);
    }
    AppendMenuW(menu, MF_STRING | (StartsWithWindows() ? MF_CHECKED : MF_UNCHECKED),
                Autostart, L"&Start with Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, Exit, L"E&xit");
    SetMenuDefaultItem(menu, Open, FALSE);
    SetForegroundWindow(window);
    const auto item = static_cast<UINT>(TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                                       point.x, point.y, window, nullptr));
    PostMessageW(window, WM_NULL, 0, 0);
    DestroyMenu(menu);
    if (item != 0) {
        ExecuteMenu(window, item);
    } else if (app.trayPresent) {
        auto data = TrayData(window);
        Shell_NotifyIconW(NIM_SETFOCUS, &data);
    }
}

void HandleTray(HWND window, WPARAM wParam, LPARAM lParam) {
    const UINT id = app.trayVersion4 ? HIWORD(lParam) : static_cast<UINT>(wParam);
    if (id != kTrayIcon) return;
    const UINT event = app.trayVersion4 ? LOWORD(lParam) : static_cast<UINT>(lParam);
    switch (event) {
    case WM_LBUTTONDOWN:
        app.suppressRelease = false;
        break;
    case WM_LBUTTONUP:
        if (!app.suppressRelease) {
            app.clickPending = SetTimer(window, kClickTimer, GetDoubleClickTime(), nullptr) != 0;
            if (!app.clickPending) SetPaused(window, !app.paused);
        }
        app.suppressRelease = false;
        break;
    case WM_LBUTTONDBLCLK:
        KillTimer(window, kClickTimer);
        app.clickPending = false;
        app.suppressRelease = true;
        ShowSettings(window);
        break;
    case NIN_KEYSELECT:
        ShowSettings(window);
        break;
    case WM_CONTEXTMENU:
    case WM_RBUTTONUP: {
        if (event == WM_RBUTTONUP && app.trayVersion4) break;
        POINT point{GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam)};
        if (!app.trayVersion4 || (point.x == -1 && point.y == -1)) GetCursorPos(&point);
        ShowTrayMenu(window, point);
        break;
    }
    }
}

bool ExecuteRequest(HWND window, Request request) {
    switch (request) {
    case Request::Start:
    case Request::Settings:
        return ShowSettings(window);
    case Request::Pause:
    case Request::Resume:
        SetPaused(window, request == Request::Pause);
        return true;
    case Request::Exit:
        return DestroyWindow(window) != FALSE;
    default:
        return false;
    }
}

LRESULT CALLBACK ControllerProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == app.taskbarCreated) {
        AddTrayIcon(window);
        QueueDesktopRefresh(window);
        return 0;
    }
    if (message == app.requestMessage) return ExecuteRequest(window, static_cast<Request>(wParam));
    switch (message) {
    case kTrayMessage:
        HandleTray(window, wParam, lParam);
        return 0;
    case kUiCommandMessage:
        ExecuteUiCommand(window, static_cast<UiCommand>(wParam), lParam);
        return 0;
    case kDesktopRefreshMessage:
        app.desktopRefreshQueued = false;
        app.potentialIntegratedDisplay = HasPotentialIntegratedDisplay();
        RestartPlayback(window);
        Refresh(window);
        return 0;
    case kPlayerMessage:
        UpdatePlayback(window);
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        QueueDesktopRefresh(window);
        return 0;
    case WM_TIMER:
        if (wParam == kClickTimer) {
            KillTimer(window, kClickTimer);
            if (app.clickPending) {
                app.clickPending = false;
                SetPaused(window, !app.paused);
            }
            return 0;
        }
        break;
    case WM_ENDSESSION:
        if (wParam) DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        KillTimer(window, kClickTimer);
        DetachDesktop();
        StopPlayer();
        CloseSettings();
        if (app.trayPresent) {
            auto data = TrayData(window);
            Shell_NotifyIconW(NIM_DELETE, &data);
            app.trayPresent = false;
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

Request ParseRequest() {
    int count = 0;
    wchar_t** args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args) return Request::Invalid;
    Request request = Request::Invalid;
    if (count == 1) request = Request::Start;
    if (count == 2) {
        if (lstrcmpiW(args[1], L"--settings") == 0) request = Request::Settings;
        if (lstrcmpiW(args[1], L"--pause") == 0) request = Request::Pause;
        if (lstrcmpiW(args[1], L"--resume") == 0) request = Request::Resume;
        if (lstrcmpiW(args[1], L"--exit") == 0) request = Request::Exit;
    }
    if (count == 4 && lstrcmpW(args[1], L"--cpu-relaunch") == 0 &&
        (lstrcmpW(args[3], L"0") == 0 || lstrcmpW(args[3], L"1") == 0)) {
        wchar_t* end = nullptr;
        const DWORD previous = wcstoul(args[2], &end, 10);
        if (previous && end != args[2] && !*end && previous != GetCurrentProcessId()) {
            const HANDLE old = OpenProcess(SYNCHRONIZE, FALSE, previous);
            if (!old || WaitForSingleObject(old, kStartupTimeout) == WAIT_OBJECT_0) {
                request = args[3][0] == L'1' ? Request::PausedSettings : Request::Settings;
            }
            if (old) CloseHandle(old);
        }
    }
    LocalFree(args);
    return request;
}

int ForwardRequest(HANDLE ready, Request request) {
    if (WaitForSingleObject(ready, kStartupTimeout) != WAIT_OBJECT_0) return 1;
    const HWND other = FindWindowW(kControllerClass, nullptr);
    if (!other) return 1;
    if (request == Request::Start || request == Request::Settings) {
        DWORD process = 0;
        GetWindowThreadProcessId(other, &process);
        if (process != 0) AllowSetForegroundWindow(process);
    }
    DWORD_PTR result = 0;
    const LRESULT sent = SendMessageTimeoutW(other, app.requestMessage, static_cast<WPARAM>(request), 0,
                                             SMTO_ABORTIFHUNG | SMTO_BLOCK, kStartupTimeout, &result);
    return sent && result ? 0 : 1;
}

int RunPrimary(HANDLE ready, Request request) {
    if (!ResetEvent(ready)) return 1;
    const bool powerPreference = SetPowerSavingGpuPreference(ExecutablePath());
    const bool settingsLoaded = LoadSettings(app.settings);
    app.potentialIntegratedDisplay = HasPotentialIntegratedDisplay();
    ApplyPowerProfile();
    if (!powerPreference) app.warning = L"Lumen could not set the Windows power-saving GPU preference.";
    if (!settingsLoaded) app.warning = L"Lumen could not save lumen.ini.";
    app.paused = request == Request::Pause || request == Request::PausedSettings;
    app.icons[0] = CreateLumenIcon(16);
    app.icons[1] = CreateLumenIcon(32);
    app.icons[2] = CreateLumenIcon(48);

    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = ControllerProc;
    windowClass.hInstance = app.instance;
    windowClass.lpszClassName = kControllerClass;
    if (!RegisterClassW(&windowClass)) return 1;
    const HWND window = CreateWindowExW(WS_EX_TOOLWINDOW, kControllerClass, L"Lumen", WS_POPUP,
                                        0, 0, 0, 0, nullptr, nullptr, app.instance, nullptr);
    if (!window) return 1;
    const bool tray = AddTrayIcon(window);
    RestartPlayback(window);
    if (!SetEvent(ready)) {
        DestroyWindow(window);
        return 1;
    }
    if ((!tray || request == Request::Settings || request == Request::PausedSettings) && !ShowSettings(window) && !tray) {
        DestroyWindow(window);
        return 1;
    }

    MSG message{};
    BOOL gotMessage;
    while ((gotMessage = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        if (!HandleSettingsMessage(message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (IsWindow(window)) DestroyWindow(window);
    return gotMessage < 0 ? 1 : static_cast<int>(message.wParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    const Request request = ParseRequest();
    if (request == Request::Invalid) return 2;
    app.instance = instance;
    app.taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    app.requestMessage = RegisterWindowMessageW(L"Lumen.Wallpaper.Request");
    if (!app.taskbarCreated || !app.requestMessage) return 1;

    const HANDLE mutex = CreateMutexW(nullptr, FALSE, kInstanceName);
    if (!mutex) return 1;
    const bool existing = GetLastError() == ERROR_ALREADY_EXISTS;
    if (!existing && request == Request::Exit) {
        CloseHandle(mutex);
        return 0;
    }
    const HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, kReadyName);
    int result = 1;
    if (ready) {
        result = existing ? ForwardRequest(ready, request) : RunPrimary(ready, request);
        CloseHandle(ready);
    }
    CloseHandle(mutex);
    for (HICON icon : app.icons) {
        if (icon) DestroyIcon(icon);
    }
    return result;
}
