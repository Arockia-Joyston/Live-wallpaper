#pragma once

#include "settings.h"
#include "desktop.h"
#include <shellapi.h>

constexpr UINT kUiCommandMessage = WM_APP + 2;

enum class UiCommand : WPARAM {
    ProfileChanged, MuteChanged, StartWithWindowsChanged, RemoveRegistry,
    ChangeVideo, ClearVideo, FpsChanged, ResolutionChanged, FitChanged, EngineChanged, VolumeChanged, PowerChanged,
    SelectLibraryVideo, RemoveLibraryVideo, AddLibraryVideo, MonitorModeChanged, MonitorVideoChanged
};

constexpr UINT kPreviewMessage = WM_APP + 8;

bool OpenSettings(HINSTANCE instance, HWND controller, HICON smallIcon, HICON largeIcon,
                  const Settings& settings, const wchar_t* status, const wchar_t* warning);
void RefreshSettings(const Settings& settings, const wchar_t* status, const wchar_t* warning);
void RefreshDisplayOptions(bool perMonitor, const DisplayOutput* outputs, UINT count);
void CloseSettings();
void HandlePreviewReady();
bool AcceptWallpaperDrop(HWND controller, HDROP files);
bool AttachWallpaperDrop(HWND window, HWND controller);
void DetachWallpaperDrop(HWND window);
bool HandleSettingsMessage(MSG& message);
const wchar_t* ChosenVideoPath();
const PowerOptions* ChosenPowerOptions();
void RefreshVideoDetails(UINT width, UINT height, UINT fps, const wchar_t* engine, bool audio,
                         bool integratedAvailable, UINT effectiveFps, Resolution effectiveResolution, bool deepIdle);
