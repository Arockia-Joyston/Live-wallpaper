#include <windows.h>
#include <shellapi.h>
#include <windowsx.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <mferror.h>
#include <ole2.h>
#include <dbt.h>

#include "desktop.h"
#include "gpu_select.h"
#include "player.h"
#include "render_cpu.h"
#include "resource.h"
#include "rules.h"
#include "settings.h"
#include "ui.h"
#include "tray_drop.h"

namespace {

// Keep the existing channel so the previous executable and Motile share one instance.
constexpr wchar_t kControllerClass[] = L"Lumen.Wallpaper.Controller";
constexpr wchar_t kInstanceName[] = L"Local\\Lumen.Wallpaper.Instance";
constexpr wchar_t kReadyName[] = L"Local\\Lumen.Wallpaper.Ready";
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kDesktopRefreshMessage = WM_APP + 3;
constexpr UINT kTrayIcon = 1;
constexpr UINT_PTR kClickTimer = 1;
constexpr UINT_PTR kDeepIdleTimer = 2;
constexpr ULONGLONG kDeepIdleMs = 60000;
constexpr UINT kStartupTimeout = 5000;
constexpr GUID kMonitorInterface{0xe6f07b5f, 0xee97, 0x4a90, {0xb0, 0x76, 0x33, 0xf5, 0x7b, 0xf4, 0xea, 0xa7}};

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
    bool topologyChanged;
    bool desktopAttached;
    bool desktopAttempted;
    bool desktopExposed;
    bool gpuTargetsSent;
    bool potentialIntegratedDisplay;
    bool deepIdleTimer;
    bool deepIdleRequested;
    ULONGLONG pauseStarted;
    RuleDecision power;
    PlayerView playback;
    DisplayOutput displays[kMaxDisplays];
    UINT displayCount;
    HDEVNOTIFY monitorNotifications;
    bool hasSelection;
    const wchar_t* warning = L"";
};

App app{};

const wchar_t* Status() {
    if (app.paused) return L"Paused: Manual";
    switch (app.power.reason) {
    case PauseReason::Locked: return L"Paused: Session locked";
    case PauseReason::DisplayOff: return L"Paused: Display off or lid closed";
    case PauseReason::Remote: return L"Paused: Remote session";
    case PauseReason::ListedApp: return L"Paused: Listed app is running";
    case PauseReason::Gaming: return L"Paused: Gaming or presentation";
    case PauseReason::Covered: return L"Paused: Desktop covered";
    case PauseReason::BatterySaver: return L"Paused: Battery Saver";
    case PauseReason::Battery: return L"Paused: On battery";
    case PauseReason::None: break;
    }
    if (app.playback.state == PlayerState::Opening) return L"Opening video";
    return app.desktopAttached && app.playback.hasFrame ? L"Playing" : L"Idle";
}

bool IsPaused() { return app.paused || app.power.reason != PauseReason::None; }

void SyncDeepIdleTimer(HWND window, bool newVideo = false) {
    const bool shouldPause = IsPaused() && app.hasSelection;
    if (!shouldPause || newVideo) {
        app.pauseStarted = 0;
        app.deepIdleRequested = false;
    }
    if ((!shouldPause || newVideo || !(app.settings.power.rules & PauseDeepIdle)) && app.deepIdleTimer) {
        KillTimer(window, kDeepIdleTimer);
        app.deepIdleTimer = false;
    }
    if (!shouldPause) return;
    const ULONGLONG now = GetTickCount64();
    if (!app.pauseStarted) app.pauseStarted = now ? now : 1;
    if (!(app.settings.power.rules & PauseDeepIdle) || app.deepIdleTimer || app.deepIdleRequested) return;
    const ULONGLONG elapsed = now >= app.pauseStarted ? now - app.pauseStarted : 0;
    if (elapsed >= kDeepIdleMs) {
        app.deepIdleRequested = true;
        RequestPlayerDeepIdle();
        return;
    }
    app.deepIdleTimer = SetTimer(window, kDeepIdleTimer, static_cast<UINT>(kDeepIdleMs - elapsed), nullptr) != 0;
}

const wchar_t* SettingsWarning() {
    if (*app.warning) return app.warning;
    if (app.desktopUnavailable) return L"Motile could not attach to the Windows desktop.";
    if (app.playback.partialFailure) return L"A display's video could not play. Its static wallpaper is visible.";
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
        return L"No approved integrated GPU drives an active video group. Using CPU playback.";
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

bool UpdateDisplays() {
    DisplayOutput latest[kMaxDisplays]{};
    const UINT count = ReadDisplays(latest);
    bool changed = count != app.displayCount;
    for (UINT i = 0; i < count && !changed; ++i) {
        const auto& previous = app.displays[i];
        changed = previous.monitor != latest[i].monitor || previous.identity != latest[i].identity ||
                  previous.primary != latest[i].primary || !EqualRect(&previous.bounds, &latest[i].bounds);
    }
    memcpy(app.displays, latest, count * sizeof(latest[0]));
    app.displayCount = count;
    return changed;
}

bool ConfigureWallpaper(HWND window, bool resumeIntegrated, bool resetGpuCooldown) {
    PlayerRoute routes[kMaxDisplays]{};
    wchar_t* overrides[kMaxDisplays]{};
    app.hasSelection = !app.displayCount && app.settings.videoPath[0] != L'\0';
    for (UINT i = 0; i < app.displayCount; ++i) {
        const auto& output = app.displays[i];
        const wchar_t* path = app.settings.videoPath;
        if (app.settings.perMonitor) {
            auto& local = overrides[i];
            local = static_cast<wchar_t*>(HeapAlloc(GetProcessHeap(), 0, kVideoPathChars * sizeof(wchar_t)));
            if (local && ReadMonitorVideo(output.identity, local, kVideoPathChars) && FindLibraryVideo(local) < kLibraryCapacity) path = local;
        }
        app.hasSelection |= *path != L'\0';
        routes[i] = {{nullptr, output.monitor, static_cast<UINT>(output.bounds.right - output.bounds.left),
                      static_cast<UINT>(output.bounds.bottom - output.bounds.top), false}, path, output.primary};
    }
    app.power = EvaluateRules(app.hasSelection);
    const bool configured = ConfigurePlayers(window, app.settings, routes, app.displayCount, IsPaused(),
                                             resumeIntegrated, app.power.limitFps, resetGpuCooldown);
    for (auto* local : overrides) if (local) HeapFree(GetProcessHeap(), 0, local);
    return configured;
}

void RestartPlayback(HWND window, bool sameVideo = true, bool resetGpuCooldown = false) {
    const bool resumeIntegrated = sameVideo && app.playback.integrated && app.settings.engine == RenderEngine::Integrated;
    DetachDesktop();
    app.desktopAttached = false;
    app.desktopAttempted = false;
    app.desktopExposed = false;
    app.gpuTargetsSent = false;
    app.desktopUnavailable = false;
    const bool configured = ConfigureWallpaper(window, resumeIntegrated, resetGpuCooldown || !sameVideo);
    app.playback = configured ? PlayerView{app.hasSelection ? PlayerState::Opening : PlayerState::Idle} : PlayerView{PlayerState::Failed, E_FAIL};
    SyncDeepIdleTimer(window, true);
}

void UpdateSettingsVideoDetails() {
    const auto& playback = app.playback;
    const bool available = app.potentialIntegratedDisplay && playback.gpuNotice != GpuNotice::NoAdapter;
    wchar_t engine[144]{};
    if (playback.integrated && playback.mixedEngines) swprintf_s(engine, L"%ls + CPU", playback.adapter);
    else wcscpy_s(engine, playback.integrated ? playback.adapter : L"CPU only");
    RefreshVideoDetails(playback.width, playback.height, playback.fps, engine, playback.audio,
                        available, playback.effectiveFps, playback.effectiveResolution, playback.deepIdle);
}

void QueueDesktopRefresh(HWND window, bool topology = false) {
    app.topologyChanged |= topology;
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
    swprintf_s(data.szTip, L"Motile \u2014 %ls", Status());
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
    RefreshDisplayOptions(app.settings.perMonitor, app.displays, app.displayCount);
    UpdateSettingsVideoDetails();
}

bool ShowSettings(HWND window) {
    const bool opened = OpenSettings(app.instance, window, app.icons[1], app.icons[2], app.settings, Status(), SettingsWarning());
    if (opened) { RefreshDisplayOptions(app.settings.perMonitor, app.displays, app.displayCount); UpdateSettingsVideoDetails(); }
    return opened;
}

void SendDesktopTargets() {
    UINT count = 0;
    DesktopTarget* targets = app.desktopAttached ? CopyDesktopTargets(count) : nullptr;
    app.gpuTargetsSent = true;
    SetPlayerTargets(targets, count);
}

void ApplyRules(HWND window) {
    const RuleDecision previous = app.power;
    const bool wasPaused = IsPaused();
    app.power = EvaluateRules(app.hasSelection);
    if (app.desktopAttached && SetDesktopCoverage(app.power.covered)) SendDesktopTargets();
    SetPlayerPolicy(IsPaused(), app.power.limitFps);
    if (wasPaused && !IsPaused() && app.desktopUnavailable) RestartPlayback(window);
    SyncDeepIdleTimer(window);
    if (previous.reason != app.power.reason || previous.limitFps != app.power.limitFps) Refresh(window);
}

void SetPaused(HWND window, bool paused) {
    if (app.paused == paused) return;
    app.paused = paused;
    SetPlayerPolicy(IsPaused(), app.power.limitFps);
    if (!IsPaused() && app.desktopUnavailable) RestartPlayback(window);
    SyncDeepIdleTimer(window);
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
        app.desktopAttached = AttachDesktop(app.instance, PaintPlayerFrame, false, window);
        app.desktopUnavailable = !app.desktopAttached;
        if (app.desktopAttached) {
            SetDesktopCoverage(app.power.covered);
            SendDesktopTargets();
        }
    } else if (!app.playback.hasFrame && !app.playback.wantsGpuTargets && app.desktopAttached) {
        DetachDesktop();
        app.desktopAttached = false;
        app.desktopExposed = false;
        app.desktopAttempted = false;
        app.gpuTargetsSent = false;
    }
    if (app.playback.wantsGpuTargets && !app.gpuTargetsSent) {
        SendDesktopTargets();
    }
    if (app.desktopAttached) {
        const bool revealed = RevealDesktop(PlayerHasFrame);
        app.desktopExposed = revealed && app.playback.hasFrame;
        if (!revealed) { DetachDesktop(); app.desktopAttached = false; app.desktopUnavailable = true; }
        else if (app.playback.hasFrame) RepaintDesktop(PlayerUsesCpuOn);
    }
    if (before.state != app.playback.state || before.error != app.playback.error || before.width != app.playback.width ||
        before.height != app.playback.height || before.fps != app.playback.fps || before.tooHeavy != app.playback.tooHeavy ||
        before.integrated != app.playback.integrated || before.mixedEngines != app.playback.mixedEngines ||
        before.audio != app.playback.audio || before.gpuNotice != app.playback.gpuNotice ||
        before.effectiveFps != app.playback.effectiveFps || before.effectiveResolution != app.playback.effectiveResolution ||
        before.deepIdle != app.playback.deepIdle || before.partialFailure != app.playback.partialFailure ||
        wasAttached != app.desktopAttached || wasUnavailable != app.desktopUnavailable) {
        Refresh(window);
    }
}

bool SelectVideo(HWND window, const wchar_t* path) {
    if (!SaveVideo(app.settings, path)) return false;
    RestartPlayback(window, false);
    return true;
}

bool ImportVideo(HWND window, bool select) {
    const wchar_t* path = ChosenVideoPath();
    if (!path) return false;
    const DWORD attributes = IsLocalMp4Path(path) ? GetFileAttributesW(path) : INVALID_FILE_ATTRIBUTES;
    const bool local = attributes != INVALID_FILE_ATTRIBUTES &&
        !(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN |
                        FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS));
    const bool preserve = select && app.settings.videoPath[0] && FindLibraryVideo(app.settings.videoPath) < kLibraryCapacity;
    bool saved = local && (!preserve || AddLibraryVideo(app.settings.videoPath)) && AddLibraryVideo(path);
    if (saved && select) {
        const wchar_t* stored = LibraryVideo(FindLibraryVideo(path));
        if (stored && wcscmp(stored, app.settings.videoPath)) saved = SelectVideo(window, stored);
    }
    app.warning = saved ? L"" : local ? L"Could not add the video. Check the library and motile.ini." :
                                        L"Choose an available MP4 on a local drive.";
    Refresh(window);
    if (!saved) ShowSettings(window);
    return saved;
}

void ExecuteUiCommand(HWND window, UiCommand command, LPARAM value) {
    bool saved;
    bool restart = false;
    bool sameVideo = true;
    bool resetCooldown = false;
    switch (command) {
    case UiCommand::ProfileChanged: {
        if (value < 0 || value > static_cast<LPARAM>(Profile::Quality)) return;
        const Profile beforeProfile = app.settings.profile;
        const UINT beforeFps = app.settings.fps;
        const Resolution beforeResolution = app.settings.resolution;
        saved = SaveProfile(app.settings, static_cast<Profile>(value));
        app.warning = saved ? L"" : L"Motile could not save the performance profile.";
        restart = beforeProfile != app.settings.profile || beforeFps != app.settings.fps || beforeResolution != app.settings.resolution;
        if (saved || restart) {
            ApplyPowerProfile();
            ChangeRules(app.settings.power);
            ApplyRules(window);
        }
        break;
    }
    case UiCommand::SelectLibraryVideo: {
        const wchar_t* path = LibraryVideo(static_cast<UINT>(value));
        if (!path) return;
        saved = (!app.settings.videoPath[0] || FindLibraryVideo(app.settings.videoPath) == kLibraryCapacity ||
                 AddLibraryVideo(app.settings.videoPath)) && AddLibraryVideo(path) && SelectVideo(window, path);
        app.warning = saved ? L"" : L"Motile could not select the video.";
        break;
    }
    case UiCommand::RemoveLibraryVideo: {
        const UINT slot = static_cast<UINT>(value);
        if (!LibraryVideo(slot)) return;
        const bool wasDefault = FindLibraryVideo(app.settings.videoPath) == slot;
        saved = RemoveLibraryVideo(slot) && (!wasDefault || SaveVideo(app.settings, L""));
        app.warning = saved ? L"" : L"Motile could not remove the video from the library.";
        restart = saved && (wasDefault || app.settings.perMonitor);
        sameVideo = !wasDefault;
        resetCooldown = saved && app.settings.perMonitor;
        break;
    }
    case UiCommand::ClearVideo:
        saved = (!app.settings.videoPath[0] || FindLibraryVideo(app.settings.videoPath) == kLibraryCapacity ||
                 AddLibraryVideo(app.settings.videoPath)) && SelectVideo(window, L"");
        app.warning = saved ? L"" : L"Motile could not clear the video path.";
        break;
    case UiCommand::FpsChanged:
        if (value < 0 || static_cast<UINT_PTR>(value) >= ARRAYSIZE(kFrameRates)) return;
        saved = SaveFps(app.settings, kFrameRates[value]);
        app.warning = saved ? L"" : L"Motile could not save the frame rate cap.";
        restart = saved;
        break;
    case UiCommand::ResolutionChanged:
        if (value < 0 || static_cast<UINT_PTR>(value) >= ARRAYSIZE(kResolutions)) return;
        saved = SaveResolution(app.settings, kResolutions[value]);
        app.warning = saved ? L"" : L"Motile could not save the Lite resolution.";
        restart = saved;
        break;
    case UiCommand::FitChanged:
        if (value < 0 || value > static_cast<LPARAM>(FitMode::Center)) return;
        saved = SaveFit(app.settings, static_cast<FitMode>(value));
        app.warning = saved ? L"" : L"Motile could not save the fit mode.";
        restart = saved;
        break;
    case UiCommand::MuteChanged:
        saved = SaveMute(app.settings, value != 0);
        if (saved) SetPlayerAudio(app.settings.muted, app.settings.volume);
        app.warning = saved ? L"" : L"Motile could not save the mute setting.";
        break;
    case UiCommand::VolumeChanged:
        if (value < 0 || value > 100) return;
        saved = SaveVolume(app.settings, static_cast<UINT>(value));
        if (saved) SetPlayerAudio(app.settings.muted, app.settings.volume);
        app.warning = saved ? L"" : L"Motile could not save the volume setting.";
        break;
    case UiCommand::EngineChanged:
        if (value < 0 || value > static_cast<LPARAM>(RenderEngine::Integrated)) return;
        if (static_cast<RenderEngine>(value) == app.settings.engine) return;
        saved = SaveEngine(app.settings, static_cast<RenderEngine>(value));
        app.warning = saved ? L"" : L"Motile could not save the render engine.";
        sameVideo = false;
        if (saved && app.settings.engine == RenderEngine::Cpu) {
            DetachDesktop();
            const bool stopped = StopPlayer();
            if (!stopped || GpuLibrariesResident()) {
                if (RelaunchForCpu(window)) return;
                app.playback = {};
                app.desktopAttached = false;
                app.desktopExposed = false;
                app.warning = L"CPU-only mode was saved. Reopen Motile to start a clean playback process.";
                Refresh(window);
                return;
            }
        }
        restart = saved;
        break;
    case UiCommand::PowerChanged: {
        const PowerOptions* power = ChosenPowerOptions();
        if (!power) return;
        saved = SavePowerOptions(app.settings, *power);
        app.warning = saved ? L"" : L"Motile could not save the Smart pause settings.";
        if (saved) {
            ChangeRules(app.settings.power);
            ApplyRules(window);
        }
        break;
    }
    case UiCommand::StartWithWindowsChanged:
        saved = SetStartWithWindows(value != 0);
        app.warning = saved ? L"" : L"Motile could not change Windows startup.";
        break;
    case UiCommand::MonitorModeChanged:
        saved = SaveMonitorMode(app.settings, value != 0);
        app.warning = saved ? L"" : L"Motile could not save the display mode.";
        restart = saved;
        resetCooldown = saved;
        break;
    case UiCommand::MonitorVideoChanged: {
        const UINT display = LOWORD(value);
        const UINT video = HIWORD(value);
        const wchar_t* path = video == kLibraryCapacity ? L"" : LibraryVideo(video);
        if (display >= app.displayCount || !path || !app.settings.perMonitor) return;
        saved = SaveMonitorVideo(app.displays[display].identity, path);
        app.warning = saved ? L"" : L"Motile could not save the monitor wallpaper.";
        restart = saved;
        resetCooldown = saved;
        break;
    }
    case UiCommand::RemoveRegistry: {
        const bool runRemoved = SetStartWithWindows(false);
        const bool preferenceRemoved = RemoveGpuPreference(ExecutablePath());
        saved = runRemoved && preferenceRemoved;
        app.warning = saved ? L"Motile's registry entries were removed." : L"Motile could not remove all registry entries.";
        break;
    }
    default:
        return;
    }
    if (restart) RestartPlayback(window, sameVideo, resetCooldown);
    Refresh(window);
    if (!saved) ShowSettings(window);
}

UINT NextWallpaper() {
    const UINT active = FindLibraryVideo(app.settings.videoPath);
    for (UINT offset = 1; offset <= kLibraryCapacity; ++offset) {
        const UINT slot = ((active == kLibraryCapacity ? kLibraryCapacity - 1 : active) + offset) % kLibraryCapacity;
        if (LibraryVideo(slot)) return slot;
    }
    return kLibraryCapacity;
}

void ExecuteMenu(HWND window, UINT item) {
    switch (item) {
    case Pause:
        SetPaused(window, !app.paused);
        break;
    case Mute:
        ExecuteUiCommand(window, UiCommand::MuteChanged, !app.settings.muted);
        break;
    case Next: {
        const UINT slot = NextWallpaper();
        if (slot != FindLibraryVideo(app.settings.videoPath) && slot < kLibraryCapacity)
            ExecuteUiCommand(window, UiCommand::SelectLibraryVideo, slot);
        break;
    }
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
    AppendMenuW(menu, MF_STRING | (NextWallpaper() == FindLibraryVideo(app.settings.videoPath) ? MF_GRAYED : 0),
                Next, L"&Next wallpaper");
    AppendMenuW(menu, MF_STRING, Open, L"&Open Motile");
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
        RefreshTrayDrop();
        QueueDesktopRefresh(window);
        return 0;
    }
    if (message == app.requestMessage) return ExecuteRequest(window, static_cast<Request>(wParam));
    switch (message) {
    case kTrayMessage:
        HandleTray(window, wParam, lParam);
        return 0;
    case kUiCommandMessage:
        if (static_cast<UiCommand>(wParam) == UiCommand::ChangeVideo || static_cast<UiCommand>(wParam) == UiCommand::AddLibraryVideo)
            return ImportVideo(window, static_cast<UiCommand>(wParam) == UiCommand::ChangeVideo);
        ExecuteUiCommand(window, static_cast<UiCommand>(wParam), lParam);
        return 0;
    case kPreviewMessage:
        HandlePreviewReady();
        return 0;
    case kDesktopRefreshMessage:
        app.desktopRefreshQueued = false;
        app.potentialIntegratedDisplay = HasPotentialIntegratedDisplay();
        if (app.topologyChanged) {
            app.topologyChanged = false;
            UpdateDisplays();
            RestartPlayback(window, true, true);
        } else {
            DetachDesktop();
            app.desktopAttached = false;
            app.desktopExposed = false;
            app.desktopAttempted = false;
            app.gpuTargetsSent = false;
            app.desktopUnavailable = false;
            UpdatePlayback(window);
        }
        ApplyRules(window);
        Refresh(window);
        return 0;
    case kPlayerMessage:
        UpdatePlayback(window);
        return 0;
    case kDesktopOrderMessage:
        if (app.desktopAttached && !RestackDesktop()) QueueDesktopRefresh(window);
        return 0;
    case WM_SETTINGCHANGE:
        if (wParam == SPI_SETDESKWALLPAPER && app.desktopAttached && !RestackDesktop()) QueueDesktopRefresh(window);
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        RefreshTrayDrop();
        QueueDesktopRefresh(window, true);
        return 0;
    case WM_DEVICECHANGE:
        if (wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE) QueueDesktopRefresh(window, true);
        return TRUE;
    case kRulesMessage:
        ApplyRules(window);
        return 0;
    case kProcessWatchMessage:
        QueueRules();
        return 0;
    case WM_POWERBROADCAST:
        HandleRulePower(wParam, lParam);
        return TRUE;
    case WM_WTSSESSION_CHANGE:
        HandleRuleSession(wParam);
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
        if (wParam == kDeepIdleTimer) {
            KillTimer(window, kDeepIdleTimer);
            app.deepIdleTimer = false;
            SyncDeepIdleTimer(window);
            return 0;
        }
        break;
    case WM_ENDSESSION:
        if (wParam) DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        if (app.monitorNotifications) UnregisterDeviceNotification(app.monitorNotifications);
        StopTrayDrop();
        KillTimer(window, kClickTimer);
        KillTimer(window, kDeepIdleTimer);
        StopRules();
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
    struct OleScope {
        HRESULT initialized = OleInitialize(nullptr);
        ~OleScope() { if (SUCCEEDED(initialized)) OleUninitialize(); }
    } ole;
    const bool settingsLoaded = LoadSettings(app.settings);
    MigrateLegacyStartup();
    app.potentialIntegratedDisplay = HasPotentialIntegratedDisplay();
    ApplyPowerProfile();
    if (!powerPreference) app.warning = L"Motile could not set the Windows power-saving GPU preference.";
    if (!settingsLoaded) app.warning = L"Motile could not save motile.ini.";
    app.paused = request == Request::Pause || request == Request::PausedSettings;
    constexpr int iconSizes[] = {16, 32, 48};
    for (UINT i = 0; i < ARRAYSIZE(iconSizes); ++i) {
        app.icons[i] = static_cast<HICON>(LoadImageW(app.instance, MAKEINTRESOURCEW(IDI_MOTILE), IMAGE_ICON,
                                                   iconSizes[i], iconSizes[i], 0));
    }

    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = ControllerProc;
    windowClass.hInstance = app.instance;
    windowClass.lpszClassName = kControllerClass;
    windowClass.hIcon = app.icons[1];
    if (!RegisterClassW(&windowClass)) return 1;
    const HWND window = CreateWindowExW(WS_EX_TOOLWINDOW, kControllerClass, L"Motile", WS_POPUP,
                                        0, 0, 0, 0, nullptr, nullptr, app.instance, nullptr);
    if (!window) return 1;
    StartRules(window, app.settings.power);
    UpdateDisplays();
    DEV_BROADCAST_DEVICEINTERFACE_W monitors{};
    monitors.dbcc_size = sizeof(monitors);
    monitors.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    monitors.dbcc_classguid = kMonitorInterface;
    app.monitorNotifications = RegisterDeviceNotificationW(window, &monitors, DEVICE_NOTIFY_WINDOW_HANDLE);
    const bool tray = AddTrayIcon(window);
    if (tray) StartTrayDrop(app.instance, window, kTrayIcon);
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
        if (existing) result = ForwardRequest(ready, request);
        else { result = RunPrimary(ready, request); ReleaseLibrary(); }
        CloseHandle(ready);
    }
    CloseHandle(mutex);
    for (HICON icon : app.icons) {
        if (icon) DestroyIcon(icon);
    }
    return result;
}
