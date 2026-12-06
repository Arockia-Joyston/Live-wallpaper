#pragma once

#include "settings.h"

constexpr UINT kUiCommandMessage = WM_APP + 2;

enum class UiCommand : WPARAM {
    ProfileChanged, MuteChanged, StartWithWindowsChanged, RemoveRegistry,
    ChangeVideo, ClearVideo, FpsChanged, ResolutionChanged, FitChanged, EngineChanged, VolumeChanged
};

bool OpenSettings(HINSTANCE instance, HWND controller, HICON smallIcon, HICON largeIcon,
                  const Settings& settings, const wchar_t* status, const wchar_t* warning);
void RefreshSettings(const Settings& settings, const wchar_t* status, const wchar_t* warning);
void CloseSettings();
bool HandleSettingsMessage(MSG& message);
const wchar_t* ChosenVideoPath();
void RefreshVideoDetails(UINT width, UINT height, UINT fps, const wchar_t* engine, bool audio,
                         bool integratedAvailable, UINT effectiveFps, Resolution effectiveResolution);
