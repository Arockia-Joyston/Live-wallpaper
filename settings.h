#pragma once

#include <windows.h>

enum class Profile : UINT { Eco, Balanced, Quality };
enum class Resolution : UINT { Auto, Full = 100, Medium = 75, Low = 50 };
enum class FitMode : UINT { Fill, Fit, Stretch, Center };
enum class RenderEngine : UINT { Auto, Cpu, Integrated };

constexpr DWORD kVideoPathChars = 32768;
constexpr UINT kFrameRates[] = {15, 24, 30, 60};
constexpr Resolution kResolutions[] = {Resolution::Auto, Resolution::Full, Resolution::Medium, Resolution::Low};

struct Settings {
    Profile profile = Profile::Balanced;
    Resolution resolution = Resolution::Auto;
    UINT fps = 30;
    bool muted = true;
    FitMode fit = FitMode::Fill;
    RenderEngine engine = RenderEngine::Auto;
    UINT volume = 100;
    wchar_t videoPath[kVideoPathChars]{};
};

constexpr const wchar_t* kProfileNames[] = {L"Eco", L"Balanced", L"Quality"};

struct VideoTuning {
    UINT fps;
    Resolution resolution;
    RenderEngine engine;
};

Resolution EffectiveResolution(const Settings& settings);
VideoTuning LoadVideoTuning(const Settings& settings);
bool SaveVideoTuning(const Settings& settings, const VideoTuning& tuned);

bool LoadSettings(Settings& settings);
bool SaveProfile(Settings& settings, Profile profile);
bool SaveMute(Settings& settings, bool muted);
bool SaveVideo(Settings& settings, const wchar_t* path);
bool SaveFps(Settings& settings, UINT fps);
bool SaveResolution(Settings& settings, Resolution resolution);
bool SaveFit(Settings& settings, FitMode fit);
bool SaveEngine(Settings& settings, RenderEngine engine);
bool SaveVolume(Settings& settings, UINT volume);

const wchar_t* ExecutablePath();
bool StartsWithWindows();
bool SetStartWithWindows(bool enabled);
