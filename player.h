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
    GpuNotice gpuNotice = GpuNotice::None;
    UINT effectiveFps = 0;
    Resolution effectiveResolution = Resolution::Auto;
    wchar_t adapter[128]{};
};

bool ConfigurePlayer(HWND controller, const Settings& settings, bool paused, bool resumeIntegrated = false);
void SetPlayerPaused(bool paused);
void SetPlayerAudio(bool muted, UINT volume);
void SetPlayerTargets(DesktopTarget* targets, UINT count);
PlayerView ReadPlayerView();
bool PaintPlayerFrame(HDC dc, const RECT& area, LONG width, LONG height);
bool StopPlayer();
