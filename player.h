#pragma once

#include "settings.h"
#include "render_igpu.h"

constexpr UINT kPlayerMessage = WM_APP + 4;

enum class PlayerState { Idle, Opening, Playing, Failed };

struct PlayerView {
    PlayerState state = PlayerState::Idle;
    HRESULT error = S_OK;
    UINT width = 0;
    UINT height = 0;
    UINT fps = 0;
    bool hasFrame = false;
    bool tooHeavy = false;
    bool wantsGpuTargets = false;
    bool integrated = false;
    bool mixedEngines = false;
    bool audio = false;
    GpuNotice gpuNotice = GpuNotice::None;
    UINT effectiveFps = 0;
    Resolution effectiveResolution = Resolution::Auto;
    wchar_t adapter[128]{};
    bool deepIdle = false;
    bool partialFailure = false;
};

struct PlayerRoute {
    DesktopTarget display;
    const wchar_t* path;
    bool primary;
};

bool ConfigurePlayer(HWND controller, const Settings& settings, bool paused, bool resumeIntegrated = false,
                     bool limitFps = false, bool resetGpuCooldown = false);
bool ConfigurePlayers(HWND controller, const Settings& settings, const PlayerRoute* routes, UINT count,
                      bool paused, bool resumeIntegrated, bool limitFps, bool resetGpuCooldown = false);
void SetPlayerPolicy(bool paused, bool limitFps);
void RequestPlayerDeepIdle();
void SetPlayerAudio(bool muted, UINT volume);
void SetPlayerTargets(DesktopTarget* targets, UINT count);
PlayerView ReadPlayerView();
bool PaintPlayerFrame(HDC dc, const RECT& area, LONG width, LONG height, HMONITOR monitor = nullptr);
bool PlayerHasFrame(HMONITOR monitor);
bool PlayerUsesCpuOn(HMONITOR monitor);
HBITMAP CapturePlayerPreview(const wchar_t* path);
bool StopPlayer();
